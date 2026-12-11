package com.zombieos.zsharp.porttest;

import java.io.BufferedInputStream;
import java.io.DataInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.ByteBuffer;
import java.nio.charset.CharacterCodingException;
import java.nio.charset.StandardCharsets;
import java.nio.file.FileVisitResult;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.SimpleFileVisitor;
import java.nio.file.StandardOpenOption;
import java.nio.file.attribute.BasicFileAttributes;
import java.nio.file.attribute.DosFileAttributeView;
import java.security.DigestInputStream;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.Arrays;
import java.util.Locale;

final class PlayerPackage {
    static final int APP = 1;
    static final int GAME = 2;
    static final int MOD = 4;
    static final int DLC = 5;

    private static final byte[] MAGIC = "ZSPKG1\r\n".getBytes(StandardCharsets.US_ASCII);
    private static final String STARTUP = ".zsharp-bytecode/startup.zbc";
    private static final String MODULES = ".zsharp-bytecode/modules/";
    private static final String TARGETS = ".zsharp-targets";
    private static final String QUEST_PAYLOAD = TARGETS + "/SXR.zgame";
    private static final String ANDROID_PAYLOAD = TARGETS + "/Android.zgame";
    private static final long MAX_PACKAGE_BYTES = 32L * 1024 * 1024 * 1024;
    private static final int MAX_FILES = 100_000;
    private static final int MAX_PATH_BYTES = 4095;

    final String id;
    final String version;
    final String name;
    final int kind;

    private PlayerPackage(String id, String version, String name, int kind) {
        this.id = id;
        this.version = version;
        this.name = name;
        this.kind = kind;
    }

    static boolean hasPackageExtension(String filename) {
        String lower = filename.toLowerCase(Locale.ROOT);
        return lower.endsWith(".zapp") || lower.endsWith(".zgame");
    }

    static boolean hasImportExtension(String filename) {
        String lower = filename.toLowerCase(Locale.ROOT);
        return hasPackageExtension(lower) || lower.endsWith(".zmod") || lower.endsWith(".zdlc");
    }

    static int readKind(BufferedInputStream stream) throws IOException {
        stream.mark(MAGIC.length + 8);
        try {
            return readKind(new DataInputStream(stream));
        } finally {
            stream.reset();
        }
    }

    static PlayerPackage extract(InputStream stream, Path destination) throws IOException {
        return extract(stream, destination, false);
    }

    static PlayerPackage extract(InputStream stream, Path destination, boolean quest) throws IOException {
        return extract(new DataInputStream(new BufferedInputStream(stream)), destination, quest, null);
    }

    private static PlayerPackage extract(DataInputStream input, Path destination, boolean quest,
                                         PlayerPackage enclosing) throws IOException {
        PlayerPackage header = readHeader(input);
        if (enclosing != null && (header.kind != enclosing.kind ||
                !header.id.equals(enclosing.id) || !header.version.equals(enclosing.version))) {
            throw new IOException("The target game does not match the outer package identity.");
        }
        long entries = readU32(input);
        if (entries == 0 || entries > MAX_FILES) throw new IOException("Invalid package entry count.");

        byte[] expected = new byte[32];
        byte[] buffer = new byte[64 * 1024];
        MessageDigest digest = sha256();
        long total = 0;
        boolean hasStartup = false;
        boolean hasSettings = false;
        boolean hasModules = false;
        boolean hasQuestPayload = false;
        boolean selectedPayload = false;
        for (long entry = 0; entry < entries; entry++) {
            String relative = readText(input, MAX_PATH_BYTES);
            if (!safePath(relative)) throw new IOException("Unsafe package path.");
            long size = Long.reverseBytes(input.readLong());
            if (size < 0 || size > MAX_PACKAGE_BYTES - total) {
                throw new IOException("The package exceeds the size limit.");
            }
            total += size;
            input.readFully(expected);
            digest.reset();
            if (isTargetPath(relative)) {
                boolean questPayload = QUEST_PAYLOAD.equals(relative);
                boolean androidPayload = ANDROID_PAYLOAD.equals(relative);
                boolean validPosition = (questPayload && entry == 0) ||
                    (androidPayload && (entry == 0 || (entry == 1 && hasQuestPayload)));
                if (enclosing != null || header.kind != GAME || !validPosition) {
                    throw new IOException("Invalid placement of a reserved package target.");
                }
                boolean matchesPlayer = quest ? questPayload : androidPayload;
                DigestInputStream payload = new DigestInputStream(new EntryContents(input, size), digest);
                extract(new DataInputStream(payload), matchesPlayer ? destination : null, quest, header);
                hasQuestPayload |= questPayload;
                selectedPayload |= matchesPlayer;
            } else {
                if (destination == null || selectedPayload) {
                    // Keep streaming for validation and library imports, and write only the selected game.
                    readEntry(input, size, buffer, digest, null);
                } else {
                    Path target = destination.resolve(relative);
                    Files.createDirectories(target.getParent());
                    try (OutputStream output = Files.newOutputStream(target, StandardOpenOption.CREATE_NEW)) {
                        // This descriptor stays writable, while subsequent opens
                        // see the read-only mode as the library is populated.
                        if (isQuestModule(relative) && !target.toFile().setReadOnly()) {
                            throw new IOException("Could not protect native module: " + relative);
                        }
                        readEntry(input, size, buffer, digest, output);
                    }
                }
                hasStartup |= relative.equals(STARTUP);
                hasSettings |= relative.equals("project.zsettings");
                hasModules |= relative.startsWith(MODULES) && relative.endsWith(".zsharp.zbc");
            }
            if (!MessageDigest.isEqual(expected, digest.digest())) {
                throw new IOException("Package file failed its SHA-256 check: " + relative);
            }
        }
        if (input.read() != -1) throw new IOException("Unexpected bytes after the package files.");
        if (!hasStartup || !hasSettings || !hasModules) {
            throw new IOException("Rebuild this package with the Z# Generation 2 desktop packager.");
        }
        return header;
    }

    private static void readEntry(DataInputStream input, long size, byte[] buffer,
                                  MessageDigest digest, OutputStream output) throws IOException {
        for (long remaining = size; remaining > 0;) {
            int chunk = (int) Math.min(remaining, buffer.length);
            input.readFully(buffer, 0, chunk);
            digest.update(buffer, 0, chunk);
            if (output != null) output.write(buffer, 0, chunk);
            remaining -= chunk;
        }
    }

    private static boolean isTargetPath(String path) {
        return path.equalsIgnoreCase(TARGETS) ||
               path.regionMatches(true, 0, TARGETS + "/", 0, TARGETS.length() + 1);
    }

    private static boolean isQuestModule(String path) {
        return path.endsWith(".zc.sxr.so") || path.endsWith(".zcpp.sxr.so");
    }

    private static final class EntryContents extends InputStream {
        private final DataInputStream input;
        private long remaining;

        EntryContents(DataInputStream input, long size) {
            this.input = input;
            remaining = size;
        }

        @Override public int read() throws IOException {
            if (remaining == 0) return -1;
            int value = input.readUnsignedByte();
            remaining--;
            return value;
        }

        @Override public int read(byte[] bytes, int offset, int length) throws IOException {
            if (length == 0) return 0;
            if (remaining == 0) return -1;
            int actual = (int) Math.min(remaining, length);
            input.readFully(bytes, offset, actual);
            remaining -= actual;
            return actual;
        }
    }

    static PlayerPackage readMetadata(InputStream stream) throws IOException {
        return readHeader(new DataInputStream(stream));
    }

    String shortcutId() {
        return kind + "-" + id;
    }

    private static int readKind(DataInputStream input) throws IOException {
        byte[] magic = new byte[MAGIC.length];
        input.readFully(magic);
        if (!Arrays.equals(magic, MAGIC) || readU32(input) != 1) {
            throw new IOException("Choose a bytecoded Z# package.");
        }
        long kind = readU32(input);
        if (kind != APP && kind != GAME && kind != MOD && kind != DLC) {
            throw new IOException("Choose an app, game, or game add-on package.");
        }
        return (int) kind;
    }

    private static PlayerPackage readHeader(DataInputStream input) throws IOException {
        int kind = readKind(input);
        if (kind != APP && kind != GAME) throw new IOException("Choose a Z# app or game package.");
        String version = readU32(input) + "." + readU32(input) + "." + readU32(input) + "." + readU32(input);
        String id = readText(input, 255);
        if (!id.matches("[a-z0-9_]{1,255}")) throw new IOException("Invalid package project ID.");
        String name = readText(input, 1024 * 1024);
        return new PlayerPackage(id, version, name.trim().isEmpty() ? id : name, kind);
    }

    static void deleteTree(Path directory) throws IOException {
        Files.walkFileTree(directory, new SimpleFileVisitor<Path>() {
            @Override public FileVisitResult visitFile(Path file, BasicFileAttributes attributes)
                    throws IOException {
                // Android permits unlinking read-only files from writable directories.
                // Clear the DOS flag on Windows when running the extraction fixture.
                if (isQuestModule(file.getFileName().toString()) &&
                    !file.getFileSystem().supportedFileAttributeViews().contains("posix")) {
                    DosFileAttributeView dos = Files.getFileAttributeView(file, DosFileAttributeView.class);
                    if (dos != null) dos.setReadOnly(false);
                }
                Files.delete(file);
                return FileVisitResult.CONTINUE;
            }

            @Override public FileVisitResult postVisitDirectory(Path dir, IOException error)
                    throws IOException {
                if (error != null) throw error;
                Files.delete(dir);
                return FileVisitResult.CONTINUE;
            }
        });
    }

    private static long readU32(DataInputStream input) throws IOException {
        return Integer.toUnsignedLong(Integer.reverseBytes(input.readInt()));
    }

    private static String readText(DataInputStream input, int maxBytes) throws IOException {
        long length = readU32(input);
        if (length > maxBytes) throw new IOException("Invalid package text length.");
        byte[] bytes = new byte[(int) length];
        input.readFully(bytes);
        try {
            return StandardCharsets.UTF_8.newDecoder().decode(ByteBuffer.wrap(bytes)).toString();
        } catch (CharacterCodingException error) {
            throw new IOException("Package text must be UTF-8.", error);
        }
    }

    private static boolean safePath(String path) {
        if (path.isEmpty() || path.indexOf('\\') >= 0 || path.indexOf(':') >= 0) return false;
        String[] parts = path.split("/", -1);
        if (parts.length > 128) return false;
        for (String part : parts) {
            if (part.isEmpty() || part.endsWith(".") || part.endsWith(" ")) return false;
            for (int index = 0; index < part.length(); index++) {
                if (part.charAt(index) < 32) return false;
            }
        }
        return true;
    }

    static MessageDigest sha256() {
        try {
            return MessageDigest.getInstance("SHA-256");
        } catch (NoSuchAlgorithmException error) {
            throw new IllegalStateException("Android requires SHA-256.", error);
        }
    }
}
