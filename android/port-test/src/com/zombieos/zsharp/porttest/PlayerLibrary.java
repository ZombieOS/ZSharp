package com.zombieos.zsharp.porttest;

import java.io.FilterInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.math.BigInteger;
import java.nio.charset.StandardCharsets;
import java.nio.file.DirectoryStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.util.ArrayList;
import java.util.Comparator;
import java.util.List;
import java.util.Locale;
import java.util.regex.Pattern;

final class PlayerLibrary {
    private static final Pattern SHORTCUT_ID = Pattern.compile("[12]-[a-z0-9_]{1,255}");
    private final Path directory;

    PlayerLibrary(Path filesDirectory) {
        directory = filesDirectory.resolve("packages");
    }

    Path findPackage(String id) {
        if (id == null || !SHORTCUT_ID.matcher(id).matches()) return null;
        String extension = id.charAt(0) == '1' ? ".zapp" : ".zgame";
        String name = id;
        if (name.length() + extension.length() > 255) {
            byte[] hash = PlayerPackage.sha256().digest(id.getBytes(StandardCharsets.US_ASCII));
            name = String.format(Locale.ROOT, "hashed-%064x", new BigInteger(1, hash));
        }
        return directory.resolve(name + extension);
    }

    Path prepareImport() throws IOException {
        Files.createDirectories(directory);
        return Files.createTempFile(directory, "import-", ".tmp");
    }

    Path restoreImport(String name) {
        if (name == null || !name.matches("import-[0-9]+\\.tmp")) return null;
        return directory.resolve(name);
    }

    private PlayerPackage metadata(Path archive) throws IOException {
        try (InputStream stream = Files.newInputStream(archive)) {
            return PlayerPackage.readMetadata(stream);
        }
    }

    PlayerPackage storeImport(Path archive) throws IOException {
        PlayerPackage info = metadata(archive);
        Files.move(archive, findPackage(info.shortcutId()),
            StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
        return info;
    }

    List<PlayerPackage> entries() throws IOException {
        List<PlayerPackage> packages = new ArrayList<>();
        if (!Files.isDirectory(directory)) return packages;
        try (DirectoryStream<Path> files = Files.newDirectoryStream(directory)) {
            for (Path file : files) {
                if (!PlayerPackage.hasPackageExtension(file.getFileName().toString())) continue;
                try {
                    PlayerPackage info = metadata(file);
                    if (file.equals(findPackage(info.shortcutId()))) packages.add(info);
                } catch (IOException ignored) {
                    // Ignore the unreadable archive while listing other saved packages.
                }
            }
        }
        packages.sort(Comparator.comparing(item -> item.name, String.CASE_INSENSITIVE_ORDER));
        return packages;
    }

    static InputStream copyWhileReading(InputStream stream, OutputStream archive) {
        return new FilterInputStream(stream) {
            @Override public int read() throws IOException {
                int value = in.read();
                if (value >= 0) archive.write(value);
                return value;
            }

            @Override public int read(byte[] bytes, int offset, int length) throws IOException {
                int read = in.read(bytes, offset, length);
                if (read > 0) archive.write(bytes, offset, read);
                return read;
            }
        };
    }
}
