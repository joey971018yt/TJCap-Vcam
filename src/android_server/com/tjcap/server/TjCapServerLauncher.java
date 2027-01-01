package com.tjcap.server;

import android.os.Build;
import android.os.Looper;

import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.util.Arrays;

/**
 * Lightweight Android server entry wrapper for TJCap.
 *
 * Delegates directly to {@code com.genymobile.scrcpy.Server.main(String[])} while running
 * {@link TjCapAudioRoutingGuard} on Android 13+ (API 33+) so in-game voice chat
 * ({@code AudioManager.MODE_IN_COMMUNICATION}) stays routed to {@code REMOTE_SUBMIX} instead
 * of jumping back to the phone speaker and muting the PC capture stream.
 */
public final class TjCapServerLauncher {
    private static final String GUARD_ARG_PREFIX = "--tjcap-audio-guard=";

    private TjCapServerLauncher() {
    }

    public static void main(String[] args) throws Throwable {
        String guardMode = "off";
        int serverArgStart = 0;

        while (serverArgStart < args.length) {
            String arg = args[serverArgStart];
            if (arg.startsWith(GUARD_ARG_PREFIX)) {
                guardMode = arg.substring(GUARD_ARG_PREFIX.length()).trim().toLowerCase();
                serverArgStart++;
            } else if ("--".equals(arg)) {
                serverArgStart++;
                break;
            } else {
                break;
            }
        }

        final String[] scrcpyArgs = (serverArgStart == 0)
                ? args
                : Arrays.copyOfRange(args, serverArgStart, args.length);

        final String activeMode = guardMode;
        if ("submix".equals(activeMode) || "media".equals(activeMode) || "monitor".equals(activeMode)) {
            if (Build.VERSION.SDK_INT >= 33) {
                startGuardAsync(activeMode);
            } else if ("submix".equals(activeMode)) {
                System.err.println(
                        "[TJCap-AudioGuard] Android API " + Build.VERSION.SDK_INT +
                        " (< 33) does not grant shell MODIFY_AUDIO_ROUTING; in-game mic routing lock requires Android 13+.");
                System.err.flush();
            }
        }

        try {
            Class<?> serverClass = Class.forName("com.genymobile.scrcpy.Server");
            Method mainMethod = serverClass.getMethod("main", String[].class);
            mainMethod.invoke(null, (Object) scrcpyArgs);
        } catch (InvocationTargetException e) {
            Throwable cause = e.getCause();
            if (cause != null) {
                throw cause;
            }
            throw e;
        }
    }

    private static void startGuardAsync(final String mode) {
        Thread initThread = new Thread(new Runnable() {
            @Override
            public void run() {
                try {
                    // Wait until scrcpy Server.main() has prepared the main Looper and Workarounds.apply().
                    long deadline = System.currentTimeMillis() + 5000L;
                    while (Looper.getMainLooper() == null && System.currentTimeMillis() < deadline) {
                        Thread.sleep(40L);
                    }
                    // Give AudioDirectCapture / AudioPlaybackCapture a brief moment to open its AudioRecord.
                    Thread.sleep(220L);
                    TjCapAudioRoutingGuard guard = new TjCapAudioRoutingGuard(mode);
                    guard.start();
                } catch (Throwable t) {
                    System.err.println("[TJCap-AudioGuard] Init failed (non-fatal): " + t);
                    System.err.flush();
                }
            }
        }, "tjcap-audio-guard-init");
        initThread.setDaemon(true);
        initThread.start();
    }
}
