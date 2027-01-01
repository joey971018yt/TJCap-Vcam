package com.tjcap.server;

import android.content.Context;
import android.media.AudioAttributes;
import android.media.AudioDeviceInfo;
import android.media.AudioManager;
import android.os.Build;

import java.io.OutputStream;
import java.lang.reflect.Constructor;
import java.lang.reflect.Method;
import java.util.ArrayList;
import java.util.Collections;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.Executors;
import java.util.concurrent.ScheduledExecutorService;
import java.util.concurrent.ScheduledFuture;
import java.util.concurrent.ThreadFactory;
import java.util.concurrent.TimeUnit;

/**
 * Prevents Android's AudioPolicyManager from reverting game + voice-chat audio back to the
 * phone speaker when a game enters {@link AudioManager#MODE_IN_COMMUNICATION} (turning on the
 * in-game microphone).
 *
 * On Android 13+ (API 33+), {@code com.android.shell} (UID 2000) holds
 * {@code MODIFY_AUDIO_ROUTING}. When {@code audio_source=output} ({@code REMOTE_SUBMIX}) is
 * active, this guard dynamically discovers the phone/communication and media
 * {@code AudioProductStrategy} instances and pins them to the active {@code REMOTE_SUBMIX}
 * output while {@code MODE_IN_COMMUNICATION} is active, then restores default routing on
 * {@code MODE_NORMAL}, normal exit, or abrupt USB disconnect (via {@link TjCapAudioCleanup}).
 */
final class TjCapAudioRoutingGuard {
    private static final int ROLE_OUTPUT = 2; // AudioDeviceAttributes.ROLE_OUTPUT
    private static final int NATIVE_DEVICE_OUT_REMOTE_SUBMIX = 0x8000;
    private static final int FALLBACK_PHONE_STRATEGY_ID = 15;

    private final String mode;
    private final ScheduledExecutorService executor;

    private AudioManager audioManager;
    private Class<?> audioProductStrategyClass;
    private Class<?> audioDeviceAttributesClass;
    private Method setPreferredDevicesMethod;
    private Method removePreferredDeviceMethod;
    private Method getPreferredDevicesMethod;
    private Method getDevicesForAttributesMethod;
    private Method deviceAttrGetTypeMethod;

    private final List<Object> phoneStrategies = new ArrayList<>();
    private final List<Object> mediaStrategies = new ArrayList<>();
    private final List<Integer> guardedStrategyIds = new ArrayList<>();

    private Object cachedRemoteSubmixAttr;
    private boolean overrideActive = false;
    private long lastApplyNanos = 0L;
    private final List<ScheduledFuture<?>> pendingRechecks = new ArrayList<>();

    private AudioManager.OnModeChangedListener modeListener;
    private AudioManager.OnCommunicationDeviceChangedListener commDeviceListener;

    private Process cleanupProcess;
    private java.io.DataOutputStream cleanupPipe;
    private final java.util.Set<Object> owned = new java.util.HashSet<>();
    private boolean shuttingDown;

    private void notifyWatchdog(Object strategy, boolean added) throws Exception {
        int id = (Integer) audioProductStrategyClass.getMethod("getId").invoke(strategy);
        cleanupPipe.writeInt(added ? id : ~id);
        cleanupPipe.flush();
    }

    TjCapAudioRoutingGuard(String mode) {
        this.mode = mode;
        this.executor = Executors.newSingleThreadScheduledExecutor(new ThreadFactory() {
            @Override
            public Thread newThread(Runnable r) {
                Thread t = new Thread(r, "tjcap-audio-guard");
                t.setDaemon(true);
                return t;
            }
        });
    }

    void start() {
        if (Build.VERSION.SDK_INT < 33) {
            return;
        }
        try {
            audioManager = obtainAudioManager();
            if (audioManager == null) {
                log("Unable to obtain AudioManager; guard disabled.");
                return;
            }

            if ("monitor".equals(mode)) {
                startMonitorOnly();
                return;
            }

            initReflection();
            discoverStrategies();
            if ("media".equals(mode)) {
                mediaStrategies.removeAll(phoneStrategies);
                phoneStrategies.clear();
            }
            if (phoneStrategies.isEmpty() && mediaStrategies.isEmpty()) {
                log("No eligible AudioProductStrategy found; guard disabled.");
                return;
            }

            // Wait briefly for REMOTE_SUBMIX output to come online after AudioDirectCapture starts.
            waitForRemoteSubmixDevice(1500L);
            cachedRemoteSubmixAttr = buildRemoteSubmixAttributes();
            if (cachedRemoteSubmixAttr == null) {
                log("Could not construct REMOTE_SUBMIX AudioDeviceAttributes; guard disabled.");
                return;
            }

            startDetachedCleanupWatchdog();
            registerShutdownHook();
            registerListeners();

            // Do not change user volume, even when the remote submix is muted.
            executor.schedule(new Runnable() {
                @Override
                public void run() {
                    syncRouting("startup", safeGetMode(), null, true);
                }
            }, 250L, TimeUnit.MILLISECONDS);

            log("Active (API " + Build.VERSION.SDK_INT + ", strategies=" + guardedStrategyIds + ")");
        } catch (Throwable t) {
            log("Start failed (non-fatal): " + t);
        }
    }

    private void startMonitorOnly() {
        modeListener = new AudioManager.OnModeChangedListener() {
            @Override
            public void onModeChanged(int newMode) {
                if (newMode == AudioManager.MODE_IN_COMMUNICATION) {
                    log("Detected in-game mic (MODE_IN_COMMUNICATION) under playback mode. " +
                        "If audio moves to phone speaker, switch Android audio mode to Game-Mic Submix.");
                }
            }
        };
        audioManager.addOnModeChangedListener(executor, modeListener);
        if (safeGetMode() == AudioManager.MODE_IN_COMMUNICATION) {
            log("In-game mic (MODE_IN_COMMUNICATION) is already active under playback mode.");
        }
    }

    private void initReflection() throws Exception {
        audioProductStrategyClass = Class.forName("android.media.audiopolicy.AudioProductStrategy");
        audioDeviceAttributesClass = Class.forName("android.media.AudioDeviceAttributes");
        setPreferredDevicesMethod = AudioManager.class.getDeclaredMethod(
                "setPreferredDevicesForStrategy", audioProductStrategyClass, List.class);
        setPreferredDevicesMethod.setAccessible(true);
        removePreferredDeviceMethod = AudioManager.class.getDeclaredMethod(
                "removePreferredDeviceForStrategy", audioProductStrategyClass);
        removePreferredDeviceMethod.setAccessible(true);

        try {
            getPreferredDevicesMethod = AudioManager.class.getDeclaredMethod(
                    "getPreferredDevicesForStrategy", audioProductStrategyClass);
            getPreferredDevicesMethod.setAccessible(true);
        } catch (Throwable ignored) {
            getPreferredDevicesMethod = null;
        }
        try {
            getDevicesForAttributesMethod = AudioManager.class.getDeclaredMethod(
                    "getDevicesForAttributes", AudioAttributes.class);
            getDevicesForAttributesMethod.setAccessible(true);
        } catch (Throwable ignored) {
            getDevicesForAttributesMethod = null;
        }
        try {
            deviceAttrGetTypeMethod = audioDeviceAttributesClass.getMethod("getType");
        } catch (Throwable ignored) {
            deviceAttrGetTypeMethod = null;
        }
    }

    private void discoverStrategies() {
        Map<Integer, Object> phoneMap = new LinkedHashMap<>();
        Map<Integer, Object> mediaMap = new LinkedHashMap<>();

        AudioAttributes commAttr = new AudioAttributes.Builder()
                .setUsage(AudioAttributes.USAGE_VOICE_COMMUNICATION)
                .build();
        AudioAttributes commSigAttr = new AudioAttributes.Builder()
                .setUsage(AudioAttributes.USAGE_VOICE_COMMUNICATION_SIGNALLING)
                .build();
        AudioAttributes mediaAttr = new AudioAttributes.Builder()
                .setUsage(AudioAttributes.USAGE_MEDIA)
                .build();
        AudioAttributes gameAttr = new AudioAttributes.Builder()
                .setUsage(AudioAttributes.USAGE_GAME)
                .build();

        try {
            Method getAll = audioProductStrategyClass.getMethod("getAudioProductStrategies");
            Method supports = audioProductStrategyClass.getMethod("supportsAudioAttributes", AudioAttributes.class);
            Method getId = audioProductStrategyClass.getMethod("getId");

            @SuppressWarnings("unchecked")
            List<Object> all = (List<Object>) getAll.invoke(null);
            if (all != null) {
                for (Object strat : all) {
                    if (strat == null) {
                        continue;
                    }
                    int id = ((Integer) getId.invoke(strat)).intValue();
                    boolean isPhone = Boolean.TRUE.equals(supports.invoke(strat, commAttr))
                            || Boolean.TRUE.equals(supports.invoke(strat, commSigAttr));
                    if (isPhone) {
                        phoneMap.put(id, strat);
                        continue;
                    }
                    boolean isMedia = Boolean.TRUE.equals(supports.invoke(strat, mediaAttr))
                            || Boolean.TRUE.equals(supports.invoke(strat, gameAttr));
                    if (isMedia) {
                        mediaMap.put(id, strat);
                    }
                }
            }
        } catch (Throwable t) {
            log("Dynamic AudioProductStrategy scan failed, using fallback: " + t);
        }

        if (phoneMap.isEmpty()) {
            try {
                Method byId = audioProductStrategyClass.getDeclaredMethod(
                        "getAudioProductStrategyWithId", int.class);
                byId.setAccessible(true);
                Object strat = byId.invoke(null, FALLBACK_PHONE_STRATEGY_ID);
                if (strat != null) {
                    phoneMap.put(FALLBACK_PHONE_STRATEGY_ID, strat);
                }
            } catch (Throwable t) {
                log("Fallback phone strategy lookup failed: " + t);
            }
        }

        phoneStrategies.addAll(phoneMap.values());
        mediaStrategies.addAll(mediaMap.values());
        guardedStrategyIds.addAll(phoneMap.keySet());
        for (Integer id : mediaMap.keySet()) {
            if (!guardedStrategyIds.contains(id)) {
                guardedStrategyIds.add(id);
            }
        }
    }

    private void waitForRemoteSubmixDevice(long timeoutMs) {
        long deadline = System.currentTimeMillis() + timeoutMs;
        while (System.currentTimeMillis() < deadline) {
            if (findLiveRemoteSubmixOutput() != null) {
                return;
            }
            try {
                Thread.sleep(60L);
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
                return;
            }
        }
    }

    private AudioDeviceInfo findLiveRemoteSubmixOutput() {
        try {
            AudioDeviceInfo[] outputs = audioManager.getDevices(AudioManager.GET_DEVICES_OUTPUTS);
            AudioDeviceInfo fallback = null;
            if (outputs != null) {
                for (AudioDeviceInfo dev : outputs) {
                    if (dev.getType() == AudioDeviceInfo.TYPE_REMOTE_SUBMIX) {
                        String addr = dev.getAddress();
                        if ("0".equals(addr) || addr == null || addr.isEmpty()) {
                            return dev;
                        }
                        if (fallback == null) {
                            fallback = dev;
                        }
                    }
                }
            }
            return fallback;
        } catch (Throwable ignored) {
            return null;
        }
    }

    private Object buildRemoteSubmixAttributes() {
        AudioDeviceInfo live = findLiveRemoteSubmixOutput();
        if (live != null) {
            try {
                Constructor<?> ctor = audioDeviceAttributesClass.getDeclaredConstructor(AudioDeviceInfo.class);
                ctor.setAccessible(true);
                return ctor.newInstance(live);
            } catch (Throwable ignored) {
            }
        }
        try {
            Constructor<?> ctor = audioDeviceAttributesClass.getDeclaredConstructor(
                    int.class, int.class, String.class);
            ctor.setAccessible(true);
            return ctor.newInstance(ROLE_OUTPUT, AudioDeviceInfo.TYPE_REMOTE_SUBMIX, "0");
        } catch (Throwable ignored) {
        }
        try {
            Constructor<?> ctor = audioDeviceAttributesClass.getDeclaredConstructor(int.class, String.class);
            ctor.setAccessible(true);
            return ctor.newInstance(NATIVE_DEVICE_OUT_REMOTE_SUBMIX, "0");
        } catch (Throwable t) {
            log("Failed to instantiate AudioDeviceAttributes: " + t);
            return null;
        }
    }

    private void registerListeners() {
        modeListener = new AudioManager.OnModeChangedListener() {
            @Override
            public void onModeChanged(int newMode) {
                syncRouting("mode_changed", newMode, null, false);
            }
        };
        commDeviceListener = new AudioManager.OnCommunicationDeviceChangedListener() {
            @Override
            public void onCommunicationDeviceChanged(AudioDeviceInfo device) {
                syncRouting("comm_device_changed", safeGetMode(), device, false);
            }
        };
        audioManager.addOnModeChangedListener(executor, modeListener);
        audioManager.addOnCommunicationDeviceChangedListener(executor, commDeviceListener);
    }

    private synchronized void syncRouting(String trigger, int curMode, AudioDeviceInfo commDev, boolean force) {
        if (shuttingDown || cleanupPipe == null) return;
        if (curMode == AudioManager.MODE_IN_COMMUNICATION) {
            if (!force && commDev != null && commDev.getType() == AudioDeviceInfo.TYPE_REMOTE_SUBMIX && overrideActive) {
                return;
            }
            long now = System.nanoTime();
            boolean switchedAwayFromSubmix =
                    (commDev != null && commDev.getType() != AudioDeviceInfo.TYPE_REMOTE_SUBMIX);
            if (!force && overrideActive && !switchedAwayFromSubmix && (now - lastApplyNanos) < 120_000_000L) {
                return;
            }

            // Refresh live AudioDeviceAttributes if REMOTE_SUBMIX was not ready earlier.
            Object refreshed = buildRemoteSubmixAttributes();
            if (refreshed != null) {
                cachedRemoteSubmixAttr = refreshed;
            }
            if (cachedRemoteSubmixAttr == null) {
                return;
            }

            boolean wasActive = overrideActive;
            int applied = 0;
            List<Object> targets = new ArrayList<>(phoneStrategies.size() + mediaStrategies.size());
            targets.addAll(phoneStrategies);
            targets.addAll(mediaStrategies);

            for (Object strat : targets) {
                if (owned.contains(strat) && isPinnedToRemoteSubmix(strat)) {
                    applied++;
                    continue;
                }
                if (applyStrategyToRemoteSubmix(strat, cachedRemoteSubmixAttr)) {
                    applied++;
                }
            }

            overrideActive = !owned.isEmpty();
            lastApplyNanos = System.nanoTime();

            if (!wasActive || switchedAwayFromSubmix) {
                log("In-game mic active (MODE_IN_COMMUNICATION, trigger=" + trigger +
                    ") -> locked " + applied + "/" + targets.size() + " audio strategies to REMOTE_SUBMIX.");
                scheduleDebouncedRechecks();
            }
        } else {
            cancelPendingRechecks();
            if (overrideActive) {
                releaseAllOverrides("mode=" + curMode);
                overrideActive = false;
            }
        }
    }

    private void scheduleDebouncedRechecks() {
        cancelPendingRechecks();
        final long[] delaysMs = new long[] { 180L, 520L };
        for (final long delay : delaysMs) {
            pendingRechecks.add(executor.schedule(new Runnable() {
                @Override
                public void run() {
                    int m = safeGetMode();
                    if (m != AudioManager.MODE_IN_COMMUNICATION) {
                        if (overrideActive) {
                            releaseAllOverrides("recheck_mode=" + m);
                            overrideActive = false;
                        }
                        return;
                    }
                    if (!isUsageRoutedToRemoteSubmix(AudioAttributes.USAGE_VOICE_COMMUNICATION)) {
                        syncRouting("recheck_" + delay + "ms", m, null, true);
                    }
                }
            }, delay, TimeUnit.MILLISECONDS));
        }
    }

    private void cancelPendingRechecks() {
        for (ScheduledFuture<?> f : pendingRechecks) {
            f.cancel(false);
        }
        pendingRechecks.clear();
    }

    private boolean applyStrategyToRemoteSubmix(Object strategy, Object remoteSubmixAttr) {
        try {
            // Leave existing preferences (including Bluetooth) untouched.
            if (getPreferredDevicesMethod == null || deviceAttrGetTypeMethod == null) return false;
            Object previous = getPreferredDevicesMethod.invoke(audioManager, strategy);
            if (!(previous instanceof List) || !((List<?>) previous).isEmpty()) return false;
            Object res = setPreferredDevicesMethod.invoke(
                    audioManager, strategy, Collections.singletonList(remoteSubmixAttr));
            if (!Boolean.TRUE.equals(res)) return false;
            owned.add(strategy);
            try {
                notifyWatchdog(strategy, true);
            } catch (Exception ex) {
                if (isPinnedToRemoteSubmix(strategy)) removePreferredDeviceMethod.invoke(audioManager, strategy);
                owned.remove(strategy);
                throw ex;
            }
            return true;
        } catch (Throwable t) {
            log("setPreferredDevicesForStrategy failed: " + t);
            return false;
        }
    }

    private boolean isPinnedToRemoteSubmix(Object strategy) {
        if (getPreferredDevicesMethod == null || deviceAttrGetTypeMethod == null) {
            return false;
        }
        try {
            @SuppressWarnings("unchecked")
            List<Object> devs = (List<Object>) getPreferredDevicesMethod.invoke(audioManager, strategy);
            if (devs == null || devs.size() != 1) {
                return false;
            }
            Object typeObj = deviceAttrGetTypeMethod.invoke(devs.get(0));
            return typeObj instanceof Integer && ((Integer) typeObj).intValue() == AudioDeviceInfo.TYPE_REMOTE_SUBMIX;
        } catch (Throwable ignored) {
            return false;
        }
    }

    private boolean isUsageRoutedToRemoteSubmix(int usage) {
        if (getDevicesForAttributesMethod == null || deviceAttrGetTypeMethod == null) {
            return false;
        }
        try {
            AudioAttributes attr = new AudioAttributes.Builder().setUsage(usage).build();
            @SuppressWarnings("unchecked")
            List<Object> devs = (List<Object>) getDevicesForAttributesMethod.invoke(audioManager, attr);
            if (devs == null) {
                return false;
            }
            for (Object d : devs) {
                Object typeObj = deviceAttrGetTypeMethod.invoke(d);
                if (typeObj instanceof Integer && ((Integer) typeObj).intValue() == AudioDeviceInfo.TYPE_REMOTE_SUBMIX) {
                    return true;
                }
            }
        } catch (Throwable ignored) {
        }
        return false;
    }

    private synchronized void releaseAllOverrides(String reason) {
        if ("shutdown".equals(reason)) shuttingDown = true;
        for (Object strat : new ArrayList<>(owned)) {
            try {
                if (isPinnedToRemoteSubmix(strat)
                        && !Boolean.TRUE.equals(removePreferredDeviceMethod.invoke(audioManager, strat))) continue;
                owned.remove(strat);
                notifyWatchdog(strat, false);
            } catch (Throwable error) {
                log("Route cleanup failed (" + reason + "): " + error);
            }
        }
    }

    private void startDetachedCleanupWatchdog() {
        try {
            String cp = System.getenv("CLASSPATH");
            if (cp == null || cp.isEmpty()) {
                return;
            }
            List<String> cmd = new ArrayList<>();
            cmd.add("app_process");
            cmd.add("/");
            cmd.add(TjCapAudioCleanup.class.getName());
            for (Integer id : guardedStrategyIds) {
                cmd.add(String.valueOf(id));
            }
            ProcessBuilder pb = new ProcessBuilder(cmd);
            pb.environment().put("CLASSPATH", cp);
            pb.redirectErrorStream(true);
            cleanupProcess = pb.start();
            cleanupPipe = new java.io.DataOutputStream(cleanupProcess.getOutputStream());
        } catch (Throwable t) {
            log("Could not spawn detached cleanup watchdog (non-fatal): " + t);
        }
    }

    private void registerShutdownHook() {
        Runtime.getRuntime().addShutdownHook(new Thread(new Runnable() {
            @Override
            public void run() {
                try {
                    if (audioManager != null) {
                        if (modeListener != null) {
                            audioManager.removeOnModeChangedListener(modeListener);
                        }
                        if (commDeviceListener != null) {
                            audioManager.removeOnCommunicationDeviceChangedListener(commDeviceListener);
                        }
                    }
                } catch (Throwable ignored) {
                }
                try {
                    releaseAllOverrides("shutdown");
                } catch (Throwable ignored) {
                }
                try {
                    if (cleanupPipe != null) {
                        cleanupPipe.close();
                    }
                } catch (Throwable ignored) {
                }
            }
        }, "tjcap-audio-guard-shutdown"));
    }

    private int safeGetMode() {
        try {
            return audioManager.getMode();
        } catch (Throwable ignored) {
            return AudioManager.MODE_NORMAL;
        }
    }

    static AudioManager obtainAudioManager() {
        Context fakeCtx = null;
        try {
            Class<?> fakeCls = Class.forName("com.genymobile.scrcpy.FakeContext");
            Method get = fakeCls.getMethod("get");
            fakeCtx = (Context) get.invoke(null);
        } catch (Throwable ignored) {
        }

        if (fakeCtx != null) {
            try {
                Constructor<AudioManager> ctor = AudioManager.class.getDeclaredConstructor(Context.class);
                ctor.setAccessible(true);
                return ctor.newInstance(fakeCtx);
            } catch (Throwable ignored) {
            }
            try {
                Object svc = fakeCtx.getSystemService(Context.AUDIO_SERVICE);
                if (svc instanceof AudioManager) {
                    return (AudioManager) svc;
                }
            } catch (Throwable ignored) {
            }
        }

        try {
            Constructor<AudioManager> ctor = AudioManager.class.getDeclaredConstructor();
            ctor.setAccessible(true);
            return ctor.newInstance();
        } catch (Throwable ignored) {
            return null;
        }
    }

    private static void log(String msg) {
        System.err.println("[TJCap-AudioGuard] " + msg);
        System.err.flush();
    }
}
