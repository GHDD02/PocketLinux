package com.pocketlinux.app;

import java.io.File;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;

public final class LogTailTest {
    public static void main(String[] args) throws Exception {
        File file = File.createTempFile("session", ".log");
        try (RandomAccessFile log = new RandomAccessFile(file, "rw")) {
            assert LogTail.lastLine(file).isEmpty();
            log.writeBytes("first line");
            assert LogTail.lastLine(file).equals("first line");
            log.seek(3L * 1024 * 1024 * 1024);
            log.write("\nРабочий стол готов\r\n\n".getBytes(StandardCharsets.UTF_8));
            assert LogTail.lastLine(file).equals("Рабочий стол готов");
            log.writeBytes("x".repeat(9000));
            assert LogTail.lastLine(file).length() == 8192;
        } finally {
            file.delete();
        }
        System.out.println("LogTailTest PASS");
    }
}
