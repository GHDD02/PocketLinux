package com.pocketlinux.app;

import com.sun.net.httpserver.HttpServer;
import java.io.IOException;
import java.net.InetSocketAddress;
import java.nio.file.Files;
import java.nio.file.Path;
import java.security.MessageDigest;
import java.util.Arrays;
import java.util.HexFormat;
import java.util.concurrent.atomic.AtomicInteger;

public final class ImageDownloadTest {
    private static final ImageDownload.Progress QUIET = (n, total, stage) -> { };

    public static void main(String[] args) throws Exception {
        byte[] image = new byte[2_500_000];
        new java.util.Random(13).nextBytes(image);
        String hash = HexFormat.of().formatHex(MessageDigest.getInstance("SHA-256").digest(image));
        Path part = Files.createTempDirectory("download").resolve("image.part");
        AtomicInteger requests = new AtomicInteger();
        HttpServer server = HttpServer.create(new InetSocketAddress("127.0.0.1", 0), 0);
        String base = "http://127.0.0.1:" + server.getAddress().getPort();
        server.createContext("/", response -> {
            requests.incrementAndGet();
            String path = response.getRequestURI().getPath();
            String range = response.getRequestHeaders().getFirst("Range");
            int offset = range == null || path.equals("/ignore") ? 0
                    : Integer.parseInt(range.substring(6, range.length() - 1));
            if (offset > 0) {
                int start = path.equals("/invalid") ? 0 : offset;
                response.getResponseHeaders().set("Content-Range", "bytes " + start + "-"
                        + (image.length - 1) + "/" + image.length);
            }
            response.getResponseHeaders().set("Connection", "close");
            boolean cut = path.equals("/cut") && offset == 0;
            response.sendResponseHeaders(offset == 0 ? 200 : 206, cut ? 0 : image.length - offset);
            try (var body = response.getResponseBody()) {
                int amount = cut ? 180000 : image.length - offset;
                body.write(image, offset, amount);
            } catch (IOException expected) {
                // Incomplete response or client cancellation.
            } finally {
                response.close();
            }
        });
        server.start();
        try {
            ImageDownload first = new ImageDownload(base + "/cut", image.length, hash);
            first.fetch(part.toFile(), QUIET);
            assert requests.get() == 2 && Arrays.equals(Files.readAllBytes(part), image);
            first.fetch(part.toFile(), QUIET);
            assert requests.get() == 2 : "complete image was downloaded again";
            Files.write(part, new byte[33]);
            try {
                new ImageDownload(base + "/invalid", image.length, hash).fetch(part.toFile(), QUIET);
                throw new AssertionError("incorrect Content-Range accepted");
            } catch (IOException expected) {
                assert Files.size(part) == 33;
            }
            new ImageDownload(base + "/ignore", image.length, hash).fetch(part.toFile(), QUIET);
            assert Arrays.equals(Files.readAllBytes(part), image);
            Files.write(part, new byte[image.length]);
            try {
                first.fetch(part.toFile(), QUIET);
                throw new AssertionError("corrupt data accepted");
            } catch (IOException expected) {
                assert !Files.exists(part);
            }
            ImageDownload pause = new ImageDownload(base + "/ok", image.length, hash);
            try {
                pause.fetch(part.toFile(), (done, all, status) -> {
                    if (done > 0) pause.cancel();
                });
                throw new AssertionError("cancelled download succeeded");
            } catch (IOException expected) {
                assert Files.size(part) > 0 && Files.size(part) < image.length;
            }
            new ImageDownload(base + "/ok", image.length, hash).fetch(part.toFile(), QUIET);
            assert Arrays.equals(Files.readAllBytes(part), image);
            System.out.println("ImageDownloadTest PASS (drop, resume, cached, wrong range, 200, corruption, cancel)");
        } finally {
            server.stop(0);
        }
    }
}
