package com.zombieos.zsharp.porttest;

import com.sun.net.httpserver.HttpExchange;
import com.sun.net.httpserver.HttpServer;

import java.io.IOException;
import java.net.InetSocketAddress;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.security.MessageDigest;
import java.util.Arrays;
import java.util.Iterator;
import java.util.Locale;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.concurrent.atomic.AtomicReference;
import java.util.stream.Stream;

public final class PlayerUpdateTests {
    private static final String PHONE = "com.zombieos.zsharp.player";
    private static final String VR = "com.zombieos.zsharp.vrplayer";
    private static final String PHONE_PATH = "/android/releases/2/ZSharp-Android-Player.apk";
    private static final String VR_PATH = "/android/releases/3/ZSharp-Standalone-VR-Player.apk";
    private static final byte[] PHONE_APK = { 50, 42, -7, 1, 2 };
    private static final byte[] VR_APK = { 12, 35, 40, -5 };

    public static void main(String[] args) throws Exception {
        AtomicReference<String> manifest = new AtomicReference<>();
        AtomicReference<byte[]> phone = new AtomicReference<>(PHONE_APK);
        AtomicReference<Integer> manifestStatus = new AtomicReference<>(200);
        AtomicReference<Integer> apkStatus = new AtomicReference<>(200);
        AtomicReference<Boolean> chunked = new AtomicReference<>(false);
        AtomicInteger redirectVisits = new AtomicInteger();
        HttpServer server = HttpServer.create(new InetSocketAddress("127.0.0.1", 0), 0);
        server.createContext("/android/players.json", request ->
            respond(request, manifestStatus.get(), manifest.get().getBytes(StandardCharsets.UTF_8), false));
        server.createContext(PHONE_PATH, request ->
            respond(request, apkStatus.get(), phone.get(), chunked.get()));
        server.createContext(VR_PATH, request -> respond(request, 200, VR_APK, true));
        server.createContext("/redirected", request -> {
            redirectVisits.incrementAndGet();
            respond(request, 200, PHONE_APK, false);
        });
        server.start();
        Path temp = Files.createTempDirectory("zsharp-player-update-test-");
        try {
            URL origin = new URL("http://127.0.0.1:" + server.getAddress().getPort() + "/");
            String phoneRelease = release(origin, PHONE_PATH, PHONE_APK, 2);
            String vrRelease = release(origin, VR_PATH, VR_APK, 3);
            String current = feed(phoneRelease, vrRelease);
            manifest.set(current);
            PlayerUpdate phoneUpdate = PlayerUpdate.check(PHONE, 1, origin);
            PlayerUpdate vrUpdate = PlayerUpdate.check(VR, 1, origin);
            require(phoneUpdate != null && phoneUpdate.versionCode == 2 &&
                    phoneUpdate.packageName.equals(PHONE) && phoneUpdate.versionName.equals("Gen 2.2"));
            require(vrUpdate != null && vrUpdate.versionCode == 3 && vrUpdate.packageName.equals(VR));
            require(PlayerUpdate.check(PHONE, 2, origin) == null);
            require(PlayerUpdate.check(VR, 25, origin) == null);
            reject(() -> PlayerUpdate.check("com.other.app", 1, origin));
            Path first = phoneUpdate.download(temp);
            Path second = phoneUpdate.download(temp);
            Path vrFile = vrUpdate.download(temp);
            require(!first.equals(second) && Arrays.equals(Files.readAllBytes(first), PHONE_APK));
            require(Arrays.equals(Files.readAllBytes(vrFile), VR_APK));
            Files.delete(first);
            Files.delete(second);
            Files.delete(vrFile);

            phone.set(new byte[] { 50, 42, -7, 1, 6 });
            reject(() -> phoneUpdate.download(temp));
            requireEmpty(temp);
            phone.set(new byte[] { 50, 42 });
            reject(() -> phoneUpdate.download(temp));
            requireEmpty(temp);
            chunked.set(true);
            reject(() -> phoneUpdate.download(temp));
            requireEmpty(temp);
            phone.set(new byte[] { 50, 42, -7, 1, 2, 99 });
            reject(() -> phoneUpdate.download(temp));
            requireEmpty(temp);
            apkStatus.set(302);
            reject(() -> phoneUpdate.download(temp));
            requireEmpty(temp);
            manifestStatus.set(302);
            reject(() -> PlayerUpdate.check(PHONE, 1, origin));
            require(redirectVisits.get() == 0);
            manifestStatus.set(404);
            reject(() -> PlayerUpdate.check(PHONE, 1, origin));
            manifestStatus.set(200);

            for (String bad : new String[] {
                current.replace("\"schema\":1", "\"schema\":2"),
                current.replace("\"schema\":1", "\"schema\":1,\"schema\":1"),
                current.replace("\"versionCode\":2", "\"versionCode\":\"2\""),
                current.replace("\"versionCode\":2", "\"versionCode\":2.0"),
                current.replace("\"versionCode\":2", "\"versionCode\":2147483648"),
                current.replace("\"size\":5", "\"size\":2147483648"),
                current.replace("\"versionName\":\"Gen 2.2\"", "\"versionName\":\"Bad\\u202E\""),
                current.replace("\"versionName\":\"Gen 2.2\"", "\"versionName\":\"\""),
                current.replace(PHONE_PATH, VR_PATH),
                current.replace(PHONE_PATH, PHONE_PATH + "?redirect"),
                current.replace(PHONE_PATH, PHONE_PATH + "#fragment"),
                current.replace(origin.toString().substring(0, origin.toString().length() - 1),
                                "http://127.0.0.1:1"),
                current.replace(digest(PHONE_APK), digest(PHONE_APK).toUpperCase(Locale.ROOT)),
                current + "{}",
                current.substring(1),
                current + repeatedSpace(32 * 1024),
            }) {
                manifest.set(bad);
                reject(() -> PlayerUpdate.check(PHONE, 1, origin));
            }
            manifest.set("{\"schema\":1,\"players\":{\"" + VR + "\":" + vrRelease + "}}");
            require(PlayerUpdate.check(PHONE, 1, origin) == null);
            require(PlayerUpdate.check(VR, 1, origin) != null);
            System.out.println("PASS: Android player variant, version, exact URL, redirects, size, digest, and cleanup");
        } finally {
            server.stop(0);
            try (Stream<Path> paths = Files.list(temp)) {
                for (Iterator<Path> it = paths.iterator(); it.hasNext();) Files.deleteIfExists(it.next());
            }
            Files.deleteIfExists(temp);
        }
    }

    private static void respond(HttpExchange request, int status, byte[] body, boolean chunked)
        throws IOException {
        try {
            if (status == 302) request.getResponseHeaders().set("Location", "/redirected");
            request.sendResponseHeaders(status, chunked ? 0 : body.length);
            request.getResponseBody().write(body);
        } finally {
            request.close();
        }
    }

    private static String feed(String phone, String vr) {
        return "{\"schema\":1,\"players\":{\"" + PHONE + "\":" + phone + ",\"" + VR + "\":" + vr + "}}";
    }

    private static String release(URL origin, String path, byte[] bytes, int code) throws Exception {
        return "{\"versionCode\":" + code + ",\"versionName\":\"Gen 2." + code + "\",\"url\":\"" +
               new URL(origin, path) + "\",\"sha256\":\"" + digest(bytes) + "\",\"size\":" + bytes.length + "}";
    }

    private static String digest(byte[] bytes) throws Exception {
        StringBuilder result = new StringBuilder();
        for (byte b : MessageDigest.getInstance("SHA-256").digest(bytes)) {
            result.append(String.format(Locale.ROOT, "%02x", b & 255));
        }
        return result.toString();
    }

    private static String repeatedSpace(int count) {
        char[] values = new char[count];
        Arrays.fill(values, ' ');
        return new String(values);
    }

    private static void requireEmpty(Path path) throws IOException {
        try (Stream<Path> files = Files.list(path)) {
            require(!files.findAny().isPresent());
        }
    }

    private static void require(boolean fine) {
        if (!fine) throw new AssertionError();
    }

    private static void reject(Check check) throws Exception {
        try {
            check.run();
            throw new AssertionError("Invalid update was accepted");
        } catch (IOException expected) {
            // Rejection is the expected outcome.
        }
    }

    private interface Check { void run() throws Exception; }
}
