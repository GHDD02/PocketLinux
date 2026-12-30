package com.pocketlinux.app;

import java.io.File;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;

/** Read the last diagnostic without loading a potentially hours-long session log. */
final class LogTail {
    static String lastLine(File file) throws IOException {
        try (RandomAccessFile log = new RandomAccessFile(file, "r")) {
            long length = log.length();
            int count = (int) Math.min(length, 8192L);
            byte[] tail = new byte[count];
            log.seek(length - count);
            log.readFully(tail);
            String text = new String(tail, StandardCharsets.UTF_8).trim();
            return text.substring(text.lastIndexOf('\n') + 1);
        }
    }
}
