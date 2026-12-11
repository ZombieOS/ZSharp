package com.zombieos.zsharp.porttest;

import android.util.JsonReader;
import android.util.JsonToken;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.CodingErrorAction;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.HashSet;
import java.util.Set;
import java.util.concurrent.TimeUnit;

/** Reads the release feed over HTTPS and stages a digest-checked APK. */
final class PlayerUpdate {
    static final String PHONE = "com.zombieos.zsharp.player";
    static final String VR = "com.zombieos.zsharp.vrplayer";

    private static final String ORIGIN = "https://downloads.zsharp.zombieos.com/";
    private static final String MANIFEST = "android/players.json";
    private static final int MAX_MANIFEST_BYTES = 32 * 1024;
    private static final long MAX_APK_BYTES = 128L * 1024 * 1024;

    final String packageName;
    final long versionCode;
    final String versionName;
    private final URL url;
    private final byte[] sha256;
    private final long size;

    private PlayerUpdate(String packageName, long versionCode, String versionName,
                         URL url, byte[] sha256, long size) {
        this.packageName = packageName;
        this.versionCode = versionCode;
        this.versionName = versionName;
        this.url = url;
        this.sha256 = sha256;
        this.size = size;
    }

    static PlayerUpdate check(String packageName, long installedVersionCode) throws IOException {
        return check(packageName, installedVersionCode, new URL(ORIGIN));
    }

    // The installed player always uses ORIGIN. Inject an origin for local tests.
    static PlayerUpdate check(String packageName, long installedVersionCode, URL origin)
        throws IOException {
        apkName(packageName);
        if (installedVersionCode < 1) throw new IOException("Invalid installed player version.");
        long started = System.nanoTime();
        HttpURLConnection connection = open(new URL(origin, MANIFEST), "application/json");
        try (InputStream input = connection.getInputStream();
             ByteArrayOutputStream body = new ByteArrayOutputStream()) {
            if (connection.getContentLengthLong() > MAX_MANIFEST_BYTES)
                throw new IOException("The player update feed is too large.");
            byte[] buffer = new byte[4096];
            for (int count; (count = input.read(buffer)) != -1;) {
                checkTimeLimit(started, 20);
                if (count > MAX_MANIFEST_BYTES - body.size())
                    throw new IOException("The player update feed is too large.");
                body.write(buffer, 0, count);
            }
            PlayerUpdate update = parse(body.toByteArray(), packageName, origin);
            return update != null && update.versionCode > installedVersionCode ? update : null;
        } finally {
            connection.disconnect();
        }
    }

    Path download(Path targetDirectory) throws IOException {
        Files.createDirectories(targetDirectory);
        Path partial = Files.createTempFile(targetDirectory, "update-", ".part");
        String name = partial.getFileName().toString();
        Path ready = partial.resolveSibling(name.substring(0, name.length() - ".part".length()) + ".apk");
        try {
            downloadTo(partial);
            Files.move(partial, ready, StandardCopyOption.ATOMIC_MOVE);
            return ready;
        } finally {
            Files.deleteIfExists(partial);
        }
    }

    private void downloadTo(Path partial) throws IOException {
        long started = System.nanoTime();
        HttpURLConnection connection = open(url, "application/vnd.android.package-archive");
        try {
            long responseLength = connection.getContentLengthLong();
            if (responseLength >= 0 && responseLength != size)
                throw new IOException("The player update size does not match the feed.");
            MessageDigest digest = sha256();
            byte[] buffer = new byte[64 * 1024];
            long remaining = size;
            try (InputStream input = connection.getInputStream();
                 OutputStream output = Files.newOutputStream(partial)) {
                while (remaining > 0) {
                    int count = input.read(buffer, 0, (int) Math.min(remaining, buffer.length));
                    checkTimeLimit(started, 300);
                    if (count < 0) throw new IOException("The player update download was incomplete.");
                    output.write(buffer, 0, count);
                    digest.update(buffer, 0, count);
                    remaining -= count;
                }
                if (input.read() != -1)
                    throw new IOException("The player update exceeds its listed size.");
            }
            if (!MessageDigest.isEqual(sha256, digest.digest()))
                throw new IOException("The player update failed its SHA-256 check.");
        } finally {
            connection.disconnect();
        }
    }

    private static HttpURLConnection open(URL url, String accept) throws IOException {
        HttpURLConnection connection = (HttpURLConnection) url.openConnection();
        connection.setConnectTimeout(8_000);
        connection.setReadTimeout(12_000);
        connection.setUseCaches(false);
        connection.setInstanceFollowRedirects(false);
        connection.setRequestProperty("Accept", accept);
        connection.setRequestProperty("Accept-Encoding", "identity");
        boolean ok = false;
        try {
            int status = connection.getResponseCode();
            if (status != HttpURLConnection.HTTP_OK)
                throw new IOException("The player update server returned HTTP " + status + ".");
            String encoding = connection.getContentEncoding();
            if (encoding != null && !encoding.equalsIgnoreCase("identity"))
                throw new IOException("The player update server used an unsupported encoding.");
            ok = true;
            return connection;
        } finally {
            if (!ok) connection.disconnect();
        }
    }

    private static PlayerUpdate parse(byte[] bytes, String selected, URL origin) throws IOException {
        try (JsonReader json = new JsonReader(new InputStreamReader(new ByteArrayInputStream(bytes),
                 StandardCharsets.UTF_8.newDecoder().onMalformedInput(CodingErrorAction.REPORT)
                     .onUnmappableCharacter(CodingErrorAction.REPORT)))) {
            json.setLenient(false);
            boolean schema = false, players = false;
            PlayerUpdate update = null;
            Set<String> keys = new HashSet<>();
            json.beginObject();
            while (json.hasNext()) {
                switch (uniqueName(json, keys)) {
                    case "schema":
                        if (number(json) != 1) throw new IOException("Unsupported player update schema.");
                        schema = true;
                        break;
                    case "players":
                        update = parsePlayers(json, selected, origin);
                        players = true;
                        break;
                    default:
                        throw new IOException("Unknown player update feed field.");
                }
            }
            json.endObject();
            if (!schema || !players || json.peek() != JsonToken.END_DOCUMENT)
                throw new IOException("Invalid player update feed.");
            return update;
        } catch (IllegalStateException | NumberFormatException ex) {
            throw new IOException("Invalid player update feed.", ex);
        }
    }

    private static PlayerUpdate parsePlayers(JsonReader json, String selected, URL origin)
        throws IOException {
        Set<String> keys = new HashSet<>();
        PlayerUpdate update = null;
        json.beginObject();
        while (json.hasNext()) {
            String key = uniqueName(json, keys);
            PlayerUpdate candidate = parsePlayer(json, key, apkName(key), origin);
            if (selected.equals(key)) update = candidate;
        }
        json.endObject();
        return update;
    }

    private static PlayerUpdate parsePlayer(JsonReader json, String packageName, String apkName, URL origin)
        throws IOException {
        long code = 0, size = 0;
        String name = null, url = null, sha = null;
        Set<String> keys = new HashSet<>();
        json.beginObject();
        while (json.hasNext()) {
            switch (uniqueName(json, keys)) {
                case "versionCode": code = number(json); break;
                case "versionName": name = text(json); break;
                case "url": url = text(json); break;
                case "sha256": sha = text(json); break;
                case "size": size = number(json); break;
                default: throw new IOException("Unknown player release field.");
            }
        }
        json.endObject();
        if (code < 1 || code > Integer.MAX_VALUE || size < 1 || size > MAX_APK_BYTES ||
            !validVersionName(name) || sha == null || !sha.matches("[0-9a-f]{64}")) {
            throw new IOException("Invalid player release fields.");
        }
        URL expected = new URL(origin, "android/releases/" + code + "/" + apkName);
        if (!expected.toExternalForm().equals(url))
            throw new IOException("The player release URL does not match its official path.");
        byte[] expectedDigest = new byte[32];
        for (int i = 0; i < expectedDigest.length; ++i)
            expectedDigest[i] = (byte) Integer.parseInt(sha.substring(i * 2, i * 2 + 2), 16);
        return new PlayerUpdate(packageName, code, name, expected, expectedDigest, size);
    }

    private static boolean validVersionName(String name) {
        if (name == null || name.length() > 128 || name.trim().isEmpty()) return false;
        for (int i = 0; i < name.length(); ++i) {
            char ch = name.charAt(i);
            if (Character.isISOControl(ch) || Character.getType(ch) == Character.FORMAT) return false;
        }
        return true;
    }

    private static String uniqueName(JsonReader json, Set<String> keys) throws IOException {
        String name = json.nextName();
        if (!keys.add(name)) throw new IOException("Duplicate player update field.");
        return name;
    }

    private static long number(JsonReader json) throws IOException {
        if (json.peek() != JsonToken.NUMBER) throw new IOException("Expected a player update number.");
        String value = json.nextString();
        if (!value.matches("0|[1-9][0-9]*")) throw new IOException("Expected a nonnegative integer.");
        return Long.parseLong(value);
    }

    private static String text(JsonReader json) throws IOException {
        if (json.peek() != JsonToken.STRING) throw new IOException("Expected player update text.");
        return json.nextString();
    }

    private static String apkName(String packageName) throws IOException {
        if (PHONE.equals(packageName)) return "ZSharp-Android-Player.apk";
        if (VR.equals(packageName)) return "ZSharp-Standalone-VR-Player.apk";
        throw new IOException("Unknown player package.");
    }

    private static void checkTimeLimit(long started, int seconds) throws IOException {
        if (System.nanoTime() - started > TimeUnit.SECONDS.toNanos(seconds))
            throw new IOException("The player update request timed out.");
    }

    private static MessageDigest sha256() {
        try {
            return MessageDigest.getInstance("SHA-256");
        } catch (NoSuchAlgorithmException ex) {
            throw new IllegalStateException("SHA-256 is unavailable", ex);
        }
    }
}
