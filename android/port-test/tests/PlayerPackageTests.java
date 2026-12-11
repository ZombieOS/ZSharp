package com.zombieos.zsharp.porttest;

import java.io.BufferedInputStream;
import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.DataOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.nio.file.attribute.DosFileAttributeView;
import java.nio.file.attribute.PosixFileAttributeView;
import java.nio.file.attribute.PosixFilePermission;
import java.util.Arrays;

public final class PlayerPackageTests {
    private static final byte[] DATA = "fixture-data".getBytes(StandardCharsets.UTF_8);
    private static final String[] MODULES = {
        "project.zsettings", "Scripts/Main.zsharp",
        ".zsharp-bytecode/startup.zbc", ".zsharp-bytecode/modules/Scripts/Main.zsharp.zbc"
    };
    private static final String SXR = ".zsharp-targets/SXR.zgame";
    private static final String ANDROID = ".zsharp-targets/Android.zgame";

    public static void main(String[] args) throws Exception {
        Path root = Files.createTempDirectory("zsharp-player-package-tests-");
        try {
            Path valid = Files.createDirectory(root.resolve("valid"));
            byte[] game = packedFixture(PlayerPackage.GAME, false, MODULES);
            PlayerPackage result = PlayerPackage.extract(new ByteArrayInputStream(game), valid);
            if (!"fixture".equals(result.id) || !"1.2.3.4".equals(result.version) ||
                !"Player Package Fixture".equals(result.name) || result.kind != PlayerPackage.GAME)
                throw new AssertionError("Bad game metadata");
            Path appDirectory = Files.createDirectory(root.resolve("app"));
            byte[] app = packedFixture(PlayerPackage.APP, false, MODULES);
            result = PlayerPackage.extract(new ByteArrayInputStream(app), appDirectory);
            if (result.kind != PlayerPackage.APP) throw new AssertionError("Bad app package kind");
            for (String file : MODULES) {
                if (!Arrays.equals(DATA, Files.readAllBytes(valid.resolve(file))))
                    throw new AssertionError("Bad data: " + file);
            }

            rejects(root, "wrong-kind", packedFixture(3, false, MODULES));
            for (int kind : new int[] {PlayerPackage.MOD, PlayerPackage.DLC}) {
                byte[] addon = packedFixture(kind, false, "project.zsettings");
                try (BufferedInputStream input = new BufferedInputStream(new ByteArrayInputStream(addon))) {
                    if (PlayerPackage.readKind(input) != kind || input.read() != 'Z')
                        throw new AssertionError("Add-on probe changed the archive stream");
                }
                rejects(root, "addon-is-not-runnable-" + kind, addon);
            }
            rejects(root, "bad-digest", packedFixture(PlayerPackage.GAME, true, MODULES));
            rejects(root, "missing-module", packedFixture(PlayerPackage.APP, false, Arrays.copyOf(MODULES, 3)));
            rejects(root, "incomplete", Arrays.copyOf(game, game.length - 1));
            rejects(root, "trailing-data", Arrays.copyOf(game, game.length + 1));
            rejects(root, "parent-path", packedFixture(PlayerPackage.GAME, false, "../escaped.txt"));
            rejects(root, "windows-path", packedFixture(PlayerPackage.GAME, false, "C:\\invalid.txt"));
            rejects(root, "duplicate-path", packedFixture(PlayerPackage.APP, false, "asset.txt", "asset.txt"));
            rejects(root, "path-conflict", packedFixture(PlayerPackage.APP, false, "asset.txt", "asset.txt/image.png"));
            testReadOnlyNativeModule(root);
            if (Files.exists(root.resolve("escaped.txt"))) throw new AssertionError("Unsafe extraction");
            if (!PlayerPackage.hasPackageExtension("demo.ZAPP") ||
                !PlayerPackage.hasPackageExtension("demo.zgame") ||
                PlayerPackage.hasPackageExtension("demo.zapp.zip") ||
                PlayerPackage.hasPackageExtension("demo.zmod") ||
                PlayerPackage.hasPackageExtension("demo.zdlc") ||
                !PlayerPackage.hasImportExtension("demo.ZMOD") ||
                !PlayerPackage.hasImportExtension("demo.ZDLC") ||
                PlayerPackage.hasImportExtension("demo.zdlc.zip")) {
                throw new AssertionError("Wrong package library or import filter");
            }
            System.out.println("PASS: app and game package extraction, metadata, integrity, and invalid packages.");
            testLibrary(root, app, game);
            testUniversal(root, game);
            for (String argument : args) {
                boolean quest = argument.startsWith("--quest=");
                if (quest) argument = argument.substring("--quest=".length());
                Path artifact = Paths.get(argument);
                Path built = Files.createTempDirectory(root, "desktop-package-");
                try (InputStream input = Files.newInputStream(artifact)) {
                    PlayerPackage desktopPackage = PlayerPackage.extract(input, built, quest);
                    int expectedKind = argument.endsWith(".zapp") ? PlayerPackage.APP : PlayerPackage.GAME;
                    if (desktopPackage.kind != expectedKind) throw new AssertionError("Wrong desktop package kind");
                }
                try (InputStream bytecode = Files.newInputStream(built.resolve(".zsharp-bytecode/startup.zbc"))) {
                    if (bytecode.read() != 'Z' || bytecode.read() != 'S' ||
                        bytecode.read() != 'B' || bytecode.read() != 'C') {
                        throw new AssertionError("Packaged startup is missing the bytecode header");
                    }
                }
                System.out.println("PASS: extracted " + artifact.getFileName() + " with player bytecode.");
            }
        } finally {
            PlayerPackage.deleteTree(root);
        }
    }

    private static void testReadOnlyNativeModule(Path root) throws Exception {
        testReadOnlyNativeModule(root, "C/Probe.zc.sxr.so", "-c");
        testReadOnlyNativeModule(root, "Cpp/Probe.zcpp.sxr.so", "-cpp");
    }

    private static void testReadOnlyNativeModule(Path root, String module, String label) throws Exception {
        String[] paths = Arrays.copyOf(MODULES, MODULES.length + 1);
        paths[MODULES.length] = module;
        Path destination = Files.createDirectory(root.resolve("native-module" + label));
        PlayerPackage.extract(new ByteArrayInputStream(packedFixture(PlayerPackage.GAME, false, paths)), destination);
        Path extracted = destination.resolve(module);
        if (!Arrays.equals(DATA, Files.readAllBytes(extracted))) {
            throw new AssertionError("Native module contents changed");
        }
        PosixFileAttributeView posix = Files.getFileAttributeView(extracted, PosixFileAttributeView.class);
        if (posix != null) {
            for (PosixFilePermission permission : posix.readAttributes().permissions()) {
                if (permission.name().endsWith("_WRITE")) {
                    throw new AssertionError("Native module was left writable");
                }
            }
        } else {
            DosFileAttributeView dos = Files.getFileAttributeView(extracted, DosFileAttributeView.class);
            if (dos != null && !dos.readAttributes().isReadOnly()) {
                throw new AssertionError("Native module was left writable");
            }
        }
        PlayerPackage.deleteTree(destination);
        if (Files.exists(destination)) throw new AssertionError("Native module could not be cleaned up");
        rejects(root, "native-module-bad-digest" + label, packedFixture(PlayerPackage.GAME, true, module));
        System.out.println("PASS: protected native module extraction, integrity failure, and cleanup.");
    }

    private static void testUniversal(Path root, byte[] legacy) throws Exception {
        String questOnly = "Quest/Only.txt";
        String desktopOnly = "Desktop/Only.txt";
        String[] questFiles = Arrays.copyOf(MODULES, MODULES.length + 1);
        questFiles[MODULES.length] = questOnly;
        byte[] quest = packedFixture(PlayerPackage.GAME, false, questFiles);
        byte[] universal = universalFixture(quest, SXR, true, false, false, desktopOnly);

        Path oldQuest = Files.createDirectory(root.resolve("quest-legacy"));
        PlayerPackage.extract(new ByteArrayInputStream(legacy), oldQuest, true);
        if (!Files.exists(oldQuest.resolve(MODULES[0]))) throw new AssertionError("Quest rejected a legacy game");
        Path phone = Files.createDirectory(root.resolve("phone-universal"));
        Path headset = Files.createDirectory(root.resolve("quest-universal"));
        PlayerPackage androidResult = PlayerPackage.extract(new ByteArrayInputStream(universal), phone);
        ByteArrayOutputStream saved = new ByteArrayOutputStream();
        PlayerPackage questResult = PlayerPackage.extract(
            PlayerLibrary.copyWhileReading(new ByteArrayInputStream(universal), saved), headset, true);
        if (!Arrays.equals(universal, saved.toByteArray()) ||
            !androidResult.shortcutId().equals(questResult.shortcutId()) ||
            !Files.isRegularFile(phone.resolve(desktopOnly)) || Files.exists(phone.resolve(SXR)) ||
            Files.exists(phone.resolve(questOnly)) || Files.exists(headset.resolve(desktopOnly)) ||
            !Files.isRegularFile(headset.resolve(questOnly)) || Files.exists(headset.resolve(SXR))) {
            throw new AssertionError("Wrong files selected in universal package");
        }

        byte[] wrongKind = packedFixture(PlayerPackage.APP, false, questFiles);
        byte[] wrongId = packedFixtureFor("mismatch", 4, PlayerPackage.GAME, false, questFiles);
        byte[] wrongVersion = packedFixtureFor("fixture", 5, PlayerPackage.GAME, false, questFiles);
        rejectsQuest(root, "quest-wrong-kind", universalFixture(wrongKind, SXR, true, false, false));
        rejectsQuest(root, "quest-wrong-id", universalFixture(wrongId, SXR, true, false, false));
        rejectsQuest(root, "quest-wrong-version", universalFixture(wrongVersion, SXR, true, false, false));
        rejectsQuest(root, "quest-nested", universalFixture(universal, SXR, true, false, false));
        rejectsQuest(root, "quest-misplaced", universalFixture(quest, SXR, false, false, false));
        rejectsQuest(root, "quest-reserved-case",
            universalFixture(quest, ".ZSHARP-TARGETS/SXR.zgame", true, false, false));
        rejectsQuest(root, "quest-inner-truncated",
            universalFixture(Arrays.copyOf(quest, quest.length - 1), SXR, true, false, false));
        rejectsQuest(root, "quest-inner-trailing",
            universalFixture(Arrays.copyOf(quest, quest.length + 1), SXR, true, false, false));
        rejectsQuest(root, "quest-inner-invalid-digest",
            universalFixture(packedFixture(PlayerPackage.GAME, true, questFiles), SXR, true, false, false));
        rejectsQuest(root, "quest-outer-invalid-digest", universalFixture(quest, SXR, true, true, false));
        rejectsQuest(root, "quest-desktop-invalid-digest", universalFixture(quest, SXR, true, false, true));
        rejects(root, "phone-outer-invalid-digest", universalFixture(quest, SXR, true, true, false));
        rejects(root, "phone-unused-quest-wrong-id", universalFixture(wrongId, SXR, true, false, false));
        testAndroidPayload(root, quest);
        System.out.println("PASS: universal game selection, legacy fallback, import copy, nesting, identity, and integrity.");
    }

    private static void testAndroidPayload(Path root, byte[] quest) throws Exception {
        String androidOnly = "Android/Only.txt";
        String desktopOnly = "Desktop/Only.txt";
        String questOnly = "Quest/Only.txt";
        String[] assets = Arrays.copyOf(MODULES, MODULES.length + 1);
        assets[MODULES.length] = androidOnly;
        byte[] android = packedFixture(PlayerPackage.GAME, false, assets);
        byte[] universal = twoPayloadFixture(SXR, quest, ANDROID, android, false, desktopOnly);
        Path phone = Files.createDirectory(root.resolve("phone-with-android-payload"));
        Path headset = Files.createDirectory(root.resolve("headset-with-android-payload"));
        ByteArrayOutputStream saved = new ByteArrayOutputStream();
        PlayerPackage phoneResult = PlayerPackage.extract(
            PlayerLibrary.copyWhileReading(new ByteArrayInputStream(universal), saved), phone);
        PlayerPackage headsetResult = PlayerPackage.extract(new ByteArrayInputStream(universal), headset, true);
        if (!Arrays.equals(universal, saved.toByteArray()) ||
            !phoneResult.shortcutId().equals(headsetResult.shortcutId()) ||
            !Files.isRegularFile(phone.resolve(androidOnly)) || !Files.isRegularFile(headset.resolve(questOnly)) ||
            Files.exists(phone.resolve(questOnly)) || Files.exists(headset.resolve(androidOnly)) ||
            Files.exists(phone.resolve(desktopOnly)) || Files.exists(headset.resolve(desktopOnly)) ||
            Files.exists(phone.resolve(ANDROID)) || Files.exists(headset.resolve(ANDROID))) {
            throw new AssertionError("Wrong files selected in universal package containing both targets");
        }
        byte[] noQuest = universalFixture(android, ANDROID, true, false, false, desktopOnly);
        Path onePhone = Files.createDirectory(root.resolve("android-payload-only"));
        Path fallback = Files.createDirectory(root.resolve("quest-fallback"));
        PlayerPackage.extract(new ByteArrayInputStream(noQuest), onePhone);
        PlayerPackage.extract(new ByteArrayInputStream(noQuest), fallback, true);
        if (!Files.isRegularFile(onePhone.resolve(androidOnly)) || Files.exists(onePhone.resolve(desktopOnly)) ||
            !Files.isRegularFile(fallback.resolve(desktopOnly)) || Files.exists(fallback.resolve(androidOnly))) {
            throw new AssertionError("Android-only target did not preserve the Quest fallback");
        }

        byte[] wrongKind = packedFixture(PlayerPackage.APP, false, assets);
        byte[] wrongVersion = packedFixtureFor("fixture", 5, PlayerPackage.GAME, false, assets);
        rejects(root, "android-wrong-kind", twoPayloadFixture(SXR, quest, ANDROID, wrongKind, false, desktopOnly));
        rejectsQuest(root, "quest-unused-android-wrong-version",
            twoPayloadFixture(SXR, quest, ANDROID, wrongVersion, false, desktopOnly));
        rejects(root, "android-nested", twoPayloadFixture(SXR, quest, ANDROID, noQuest, false, desktopOnly));
        rejects(root, "android-duplicate", twoPayloadFixture(ANDROID, android, ANDROID, android, false, desktopOnly));
        rejects(root, "android-quest-out-of-order", twoPayloadFixture(ANDROID, android, SXR, quest, false, desktopOnly));
        rejects(root, "android-case", universalFixture(android, ".zsharp-targets/android.zgame", true, false, false));
        rejects(root, "android-misplaced", universalFixture(android, ANDROID, false, false, false));
        rejects(root, "android-truncated",
            universalFixture(Arrays.copyOf(android, android.length - 1), ANDROID, true, false, false));
        rejects(root, "android-trailing",
            universalFixture(Arrays.copyOf(android, android.length + 1), ANDROID, true, false, false));
        rejects(root, "android-outer-invalid-digest",
            twoPayloadFixture(SXR, quest, ANDROID, android, true, desktopOnly));
        rejectsQuest(root, "quest-unused-android-invalid-digest",
            twoPayloadFixture(SXR, quest, ANDROID, android, true, desktopOnly));
    }

    private static void testLibrary(Path root, byte[] app, byte[] game) throws Exception {
        PlayerLibrary library = new PlayerLibrary(Files.createDirectory(root.resolve("private")));
        Path temporaryApp = library.prepareImport();
        Path extracted = Files.createDirectory(root.resolve("imported-app"));
        try (OutputStream copy = Files.newOutputStream(temporaryApp)) {
            PlayerPackage.extract(PlayerLibrary.copyWhileReading(new ByteArrayInputStream(app), copy), extracted);
        }
        if (!temporaryApp.equals(library.restoreImport(temporaryApp.getFileName().toString()))) {
            throw new AssertionError("Cannot restore a pending import");
        }
        if (!Arrays.equals(app, Files.readAllBytes(temporaryApp)) || !library.entries().isEmpty()) {
            throw new AssertionError("Wrong archive data or unfinished archive exposed");
        }
        PlayerPackage savedApp = library.storeImport(temporaryApp);
        Path temporaryGame = library.prepareImport();
        Files.write(temporaryGame, game);
        PlayerPackage savedGame = library.storeImport(temporaryGame);
        if (!"1-fixture".equals(savedApp.shortcutId()) || !"2-fixture".equals(savedGame.shortcutId()) ||
            library.entries().size() != 2 ||
            library.findPackage("../asset") != null || library.findPackage("1-../asset") != null ||
            library.restoreImport("../import-123.tmp") != null) {
            throw new AssertionError("Unsafe or unstable shortcut identity");
        }
        Path reopened = Files.createDirectory(root.resolve("reopened-app"));
        try (InputStream input = Files.newInputStream(library.findPackage(savedApp.shortcutId()))) {
            if (PlayerPackage.extract(input, reopened).kind != PlayerPackage.APP) {
                throw new AssertionError("Shortcut reopened the wrong package kind");
            }
        }
        Path replacement = library.prepareImport();
        Files.write(replacement, app);
        if (!savedApp.shortcutId().equals(library.storeImport(replacement).shortcutId()) ||
            library.entries().size() != 2) throw new AssertionError("Duplicate after re-import");
        char[] longPid = new char[255];
        Arrays.fill(longPid, 'x');
        Path longId = library.findPackage("2-" + new String(longPid));
        if (longId == null || !longId.getFileName().toString().startsWith("hashed-") ||
            longId.getFileName().toString().length() > 255 ||
            !longId.getFileName().toString().endsWith(".zgame")) {
            throw new AssertionError("A long project ID does not fit in a package filename");
        }
        System.out.println("PASS: private archive copy, stable shortcut IDs, replay and replacement.");
    }

    private static void rejects(Path root, String name, byte[] data) throws IOException {
        rejects(root, name, data, false);
    }

    private static void rejectsQuest(Path root, String name, byte[] data) throws IOException {
        rejects(root, name, data, true);
    }

    private static void rejects(Path root, String name, byte[] data, boolean quest) throws IOException {
        Path directory = Files.createDirectory(root.resolve(name));
        try {
            PlayerPackage.extract(new ByteArrayInputStream(data), directory, quest);
            throw new AssertionError("Accepted invalid " + name + " package");
        } catch (IOException expected) {
            // The picker reports extraction errors and deletes the staging directory.
        }
    }

    private static byte[] packedFixture(int kind, boolean corrupt, String... paths) throws Exception {
        return packedFixtureFor("fixture", 4, kind, corrupt, paths);
    }

    private static byte[] packedFixtureFor(String id, int patch, int kind, boolean corrupt,
                                            String... paths) throws IOException {
        ByteArrayOutputStream bytes = new ByteArrayOutputStream();
        try (DataOutputStream out = new DataOutputStream(bytes)) {
            writeHeader(out, id, patch, kind, paths.length);
            for (String path : paths) writeEntry(out, path, DATA, corrupt);
        }
        return bytes.toByteArray();
    }

    private static byte[] universalFixture(byte[] quest, String target, boolean targetFirst,
                                            boolean corruptTarget, boolean corruptDesktop,
                                            String... extra) throws IOException {
        ByteArrayOutputStream bytes = new ByteArrayOutputStream();
        try (DataOutputStream out = new DataOutputStream(bytes)) {
            writeHeader(out, "fixture", 4, PlayerPackage.GAME, MODULES.length + extra.length + 1);
            if (targetFirst) writeEntry(out, target, quest, corruptTarget);
            for (String path : MODULES) writeEntry(out, path, DATA, corruptDesktop);
            for (String path : extra) writeEntry(out, path, DATA, corruptDesktop);
            if (!targetFirst) writeEntry(out, target, quest, corruptTarget);
        }
        return bytes.toByteArray();
    }

    private static byte[] twoPayloadFixture(String first, byte[] firstData, String second, byte[] secondData,
                                            boolean corruptSecond, String extra) throws IOException {
        ByteArrayOutputStream bytes = new ByteArrayOutputStream();
        try (DataOutputStream out = new DataOutputStream(bytes)) {
            writeHeader(out, "fixture", 4, PlayerPackage.GAME, MODULES.length + 3);
            writeEntry(out, first, firstData, false);
            writeEntry(out, second, secondData, corruptSecond);
            for (String path : MODULES) writeEntry(out, path, DATA, false);
            writeEntry(out, extra, DATA, false);
        }
        return bytes.toByteArray();
    }

    private static void writeHeader(DataOutputStream out, String id, int patch,
                                    int kind, int entries) throws IOException {
        out.write("ZSPKG1\r\n".getBytes(StandardCharsets.US_ASCII));
        out.writeInt(Integer.reverseBytes(1));
        out.writeInt(Integer.reverseBytes(kind));
        for (int part = 1; part <= 3; part++) out.writeInt(Integer.reverseBytes(part));
        out.writeInt(Integer.reverseBytes(patch));
        writeText(out, id);
        writeText(out, "Player Package Fixture");
        out.writeInt(Integer.reverseBytes(entries));
    }

    private static void writeEntry(DataOutputStream out, String path, byte[] data,
                                   boolean corrupt) throws IOException {
        writeText(out, path);
        out.writeLong(Long.reverseBytes(data.length));
        out.write(corrupt ? new byte[32] : PlayerPackage.sha256().digest(data));
        out.write(data);
    }

    private static void writeText(DataOutputStream out, String text) throws IOException {
        byte[] value = text.getBytes(StandardCharsets.UTF_8);
        out.writeInt(Integer.reverseBytes(value.length));
        out.write(value);
    }
}
