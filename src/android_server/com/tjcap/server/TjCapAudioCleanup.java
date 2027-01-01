package com.tjcap.server;

import android.media.AudioManager;
import android.os.Looper;
import android.system.Os;

import java.lang.reflect.Method;
import java.util.HashMap;
import java.util.List;

/**
 * Detached {@code setsid()} watchdog process that restores Android audio strategy routing
 * even if the parent server process is abruptly killed (e.g. USB cable unplugged mid-game
 * while in-game voice chat is active).
 */
public final class TjCapAudioCleanup {
    private TjCapAudioCleanup() {
    }

    public static void main(String[] args) {
        try {
            Os.setsid();
        } catch (Throwable ignored) {
        }

        HashMap<Integer, Object> strategies = new HashMap<>();
        AudioManager audioManager = null;
        Method removePreferredMethod = null;

        try {
            if (Looper.getMainLooper() == null) {
                Looper.prepareMainLooper();
            }
            try {
                Class<?> workarounds = Class.forName("com.genymobile.scrcpy.Workarounds");
                workarounds.getMethod("apply").invoke(null);
            } catch (Throwable ignored) {
            }

            audioManager = TjCapAudioRoutingGuard.obtainAudioManager();
            Class<?> stratCls = Class.forName("android.media.audiopolicy.AudioProductStrategy");
            Method byId = stratCls.getDeclaredMethod("getAudioProductStrategyWithId", int.class);
            byId.setAccessible(true);
            removePreferredMethod = AudioManager.class.getDeclaredMethod(
                    "removePreferredDeviceForStrategy", stratCls);
            removePreferredMethod.setAccessible(true);

            for (String a : args) {
                try {
                    int id = Integer.parseInt(a.trim());
                    Object s = byId.invoke(null, id);
                    if (s != null) {
                        strategies.put(id, s);
                    }
                } catch (Throwable ignored) {
                }
            }
        } catch (Throwable ignored) {
        }

        // A positive strategy ID records ownership, its complement relinquishes it.
        java.util.Set<Integer> owned = new java.util.HashSet<>();
        java.io.DataInputStream input = new java.io.DataInputStream(System.in);
        try {
            while (true) {
                int change = input.readInt();
                if (change >= 0) owned.add(change);
                else owned.remove(~change);
            }
        } catch (java.io.IOException eof) {
            // Parent exited or was killed.
        }
        if (audioManager != null && removePreferredMethod != null) {
            for (int id : owned) {
                Object strat = strategies.get(id);
                if (strat == null) continue;
                try {
                    Method get = AudioManager.class.getDeclaredMethod("getPreferredDevicesForStrategy",
                            Class.forName("android.media.audiopolicy.AudioProductStrategy"));
                    get.setAccessible(true);
                    List<?> devices = (List<?>) get.invoke(audioManager, strat);
                    if (devices == null || devices.size() != 1) continue;
                    Object device = devices.get(0);
                    int type = (Integer) device.getClass().getMethod("getType").invoke(device);
                    if (type == android.media.AudioDeviceInfo.TYPE_REMOTE_SUBMIX)
                        removePreferredMethod.invoke(audioManager, strat);
                } catch (Throwable ignored) {
                }
            }
        }
        System.exit(0);
    }
}
