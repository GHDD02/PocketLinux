package com.pocketlinux.app;

import java.io.*;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.file.Files;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.Locale;

/** One signed APK pins a single image. Only the matching file can be activated. */
final class ImageDownload {
    final URL url;
    final long size;
    final String sha;
    private volatile boolean cancelled;
    private volatile HttpURLConnection current;

    ImageDownload(String address, long size, String sha) throws IOException {
        if (size <= 0 || !sha.matches("[a-f0-9]{64}")) throw new IOException("Invalid image descriptor");
        this.url = new URL(address);
        this.size = size;
        this.sha = sha;
    }

    interface Progress {
        void show(long done, long total, String stage);
    }

    void cancel() {
        cancelled = true;
        HttpURLConnection c = current;
        if (c != null) c.disconnect();
    }

    private void check() throws InterruptedIOException {
        if (cancelled) throw new InterruptedIOException("cancelled");
    }

    private static class InvalidResponse extends IOException {
        InvalidResponse(String message) { super(message); }
    }

    /** Keep partial data across network loss, cancellation and process death. */
    void fetch(File part, Progress progress) throws IOException {
        check();
        if (part.length() > size) Files.delete(part.toPath());
        int attempts = 0;
        while (part.length() < size) {
            check();
            try {
                transfer(part, progress);
            } catch (InvalidResponse e) {
                throw e;
            } catch (IOException e) {
                check();
                if (++attempts > 5) throw e;
                progress.show(part.length(), size, "Повтор подключения " + attempts + " из 5");
                try {
                    for (int i = 0; i < (10 << (attempts - 1)); i++) {
                        check();
                        Thread.sleep(100);
                    }
                } catch (InterruptedException stopped) {
                    Thread.currentThread().interrupt();
                    throw new InterruptedIOException("interrupted");
                }
            }
        }
        check();
        progress.show(size, size, "Проверка SHA-256");
        MessageDigest hash;
        try {
            hash = MessageDigest.getInstance("SHA-256");
        } catch (NoSuchAlgorithmException e) {
            throw new IOException(e);
        }
        try (InputStream input = new FileInputStream(part)) {
            byte[] buf = new byte[256 * 1024];
            for (int n; (n = input.read(buf)) != -1;) {
                check();
                hash.update(buf, 0, n);
            }
        }
        StringBuilder actual = new StringBuilder();
        for (byte b : hash.digest()) actual.append(String.format(Locale.ROOT, "%02x", b));
        if (!sha.contentEquals(actual)) {
            Files.delete(part.toPath());
            throw new IOException("Образ повреждён. Загрузите Debian заново.");
        }
    }

    private void transfer(File part, Progress progress) throws IOException {
        long offset = part.length();
        HttpURLConnection c = (HttpURLConnection) url.openConnection();
        current = c;
        try {
            check();
            c.setRequestProperty("User-Agent", "PocketLinux");
            c.setRequestProperty("Accept-Encoding", "identity");
            if (offset > 0) c.setRequestProperty("Range", "bytes=" + offset + "-");
            c.setConnectTimeout(15000);
            c.setReadTimeout(20000);
            int code = c.getResponseCode();
            if (code == 200) offset = 0;
            else if (code == 206) {
                String range = "bytes " + offset + "-" + (size - 1) + "/" + size;
                if (!range.equals(c.getHeaderField("Content-Range")))
                    throw new InvalidResponse("Неверный диапазон данных от сервера");
            } else if (code >= 500 || code == 408 || code == 429) {
                throw new IOException("HTTP " + code);
            } else throw new InvalidResponse("Сервер загрузки Debian вернул HTTP " + code);
            long length = c.getContentLengthLong();
            if (length >= 0 && length != size - offset)
                throw new InvalidResponse("Размер образа Debian не совпадает");
            progress.show(offset, size, "Загрузка Debian 13");
            try (InputStream in = c.getInputStream();
                 OutputStream out = new BufferedOutputStream(new FileOutputStream(part, offset != 0), 256 * 1024)) {
                byte[] buf = new byte[128 * 1024];
                long last = offset;
                for (int n; (n = in.read(buf)) != -1;) {
                    check();
                    if (n > size - offset) throw new InvalidResponse("Слишком большой образ Debian");
                    out.write(buf, 0, n);
                    offset += n;
                    if (offset - last >= 1000000 || offset == size) {
                        progress.show(offset, size, "Загрузка Debian 13");
                        last = offset;
                    }
                }
            }
            if (offset != size) throw new EOFException("Соединение прервано");
        } finally {
            current = null;
            c.disconnect();
        }
    }
}
