package com.tjcap.server;

import android.media.AudioManager;
import android.os.Looper;
import android.system.Os;

import java.lang.reflect.Method;
import java.util.ArrayList;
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

        List<Object> strategiesToRestore = new ArrayList<>();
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
                        strategiesToRestore.add(s);
                    }
                } catch (Throwable ignored) {
                }
            }
        } catch (Throwable ignored) {
        }

        // Block with zero CPU until the parent process exits or is killed (stdin pipe EOF).
        try {
            byte[] buf = new byte[16];
            while (System.in.read(buf) >= 0) {
                // Wait for EOF
            }
        } catch (Throwable ignored) {
        }

        if (audioManager != null && removePreferredMethod != null) {
            for (Object strat : strategiesToRestore) {
                try {
                    removePreferredMethod.invoke(audioManager, strat);
                } catch (Throwable ignored) {
                }
            }
        }
        System.exit(0);
    }
}
