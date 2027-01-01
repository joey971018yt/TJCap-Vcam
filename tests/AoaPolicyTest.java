package com.tjcap.android.companion;

import java.io.ByteArrayInputStream;
import java.nio.ByteBuffer;

public final class AoaPolicyTest {
    public static void main(String[] args) throws Exception {
        for (int mask = 0; mask < 8; ++mask) {
            byte[] frame = ByteBuffer.allocate(24).putInt(AoaProtocol.MAGIC)
                    .put(AoaProtocol.VERSION).put(AoaProtocol.CMD_START_STREAM)
                    .putShort((short) 60).putInt(1920).putInt(8000000)
                    .put((byte) (mask & 1)).array();
            AoaProtocol.StartConfig cfg = new AoaProtocol.StartConfig();
            if (AoaProtocol.parseControlFrame(frame, cfg) != AoaProtocol.CMD_START_STREAM
                    || cfg.maxDim != 1920 || cfg.enableAudio != ((mask & 1) != 0))
                throw new AssertionError("START flags " + mask);
            if (AoaProtocol.allowAudio((mask & 2) != 0, cfg.enableAudio, (mask & 4) != 0) != (mask == 7))
                throw new AssertionError("Audio consent " + mask);
            frame[0] = 0;
            if (AoaProtocol.parseControlFrame(frame, cfg) != 0)
                throw new AssertionError("Invalid header accepted");
        }
        if (AoaProtocol.readExact(new ByteArrayInputStream(new byte[23]), new byte[24], 24))
            throw new AssertionError("Truncated control accepted");
        System.out.println("AOA policy and control framing passed");
    }
}
