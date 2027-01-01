package com.zombieos.zsharp.mobile

import java.io.ByteArrayOutputStream
import java.io.DataOutputStream
import java.io.IOException
import java.nio.file.Files
import java.nio.file.Path
import java.nio.file.Paths
import java.nio.file.attribute.DosFileAttributeView
import java.nio.file.attribute.PosixFileAttributeView

object PlayerPackageTests {
    private val DATA = "fixture-data".toByteArray()
    private val MODULES = arrayOf(
        "project.zsettings", "Scripts/Main.zsharp",
        ".zsharp-bytecode/startup.zbc", ".zsharp-bytecode/modules/Scripts/Main.zsharp.zbc"
    )
    private const val SXR = ".zsharp-targets/SXR.zgame"
    private const val ANDROID = ".zsharp-targets/Android.zgame"

    @JvmStatic
    fun main(args: Array<String>) {
        val root = Files.createTempDirectory("zsharp-player-package-tests-")
        try {
            val valid = Files.createDirectory(root.resolve("valid"))
            val game = packedFixture(PlayerPackage.GAME)
            val result = PlayerPackage.extract(game.inputStream(), valid)
            check(result.id == "fixture" && result.version == "1.2.3.4" &&
                result.name == "Player Package Fixture" && result.kind == PlayerPackage.GAME) {
                "Bad game metadata"
            }
            val appDirectory = Files.createDirectory(root.resolve("app"))
            val app = packedFixture(PlayerPackage.APP)
            check(PlayerPackage.extract(app.inputStream(), appDirectory).kind == PlayerPackage.APP) {
                "Bad app package kind"
            }
            for (file in MODULES) {
                check(DATA.contentEquals(Files.readAllBytes(valid.resolve(file)))) { "Bad data: $file" }
            }
            testInvalidPackages(root, game)
            testReadOnlyNativeModule(root, "C/Probe.zc.sxr.so", "c")
            testReadOnlyNativeModule(root, "Cpp/Probe.zcpp.sxr.so", "cpp")
            check(!Files.exists(root.resolve("escaped.txt"))) { "Unsafe extraction" }
            check(PlayerPackage.hasPackageExtension("demo.ZAPP") &&
                PlayerPackage.hasPackageExtension("demo.zgame") &&
                !PlayerPackage.hasPackageExtension("demo.zapp.zip") &&
                !PlayerPackage.hasPackageExtension("demo.zmod") &&
                !PlayerPackage.hasPackageExtension("demo.zdlc") &&
                PlayerPackage.hasImportExtension("demo.ZMOD") &&
                PlayerPackage.hasImportExtension("demo.ZDLC") &&
                !PlayerPackage.hasImportExtension("demo.zdlc.zip")) {
                "Wrong package library or import filter"
            }
            println("PASS: app and game package extraction, metadata, integrity, and invalid packages.")
            testLibrary(root, app, game)
            testVerifiedLibrary(root, app)
            testUniversal(root, game)
            for (argument in args) testDesktopPackage(root, argument)
        } finally {
            PlayerPackage.deleteTree(root)
        }
    }

    private fun testDesktopPackage(root: Path, argument: String) {
        val quest = argument.startsWith("--quest=")
        val artifact = Paths.get(argument.removePrefix("--quest="))
        val built = Files.createTempDirectory(root, "desktop-package-")
        Files.newInputStream(artifact).use { input ->
            val desktopPackage = PlayerPackage.extract(input, built, quest)
            val expectedKind = if (argument.endsWith(".zapp")) PlayerPackage.APP else PlayerPackage.GAME
            check(desktopPackage.kind == expectedKind) { "Wrong desktop package kind" }
        }
        Files.newInputStream(built.resolve(".zsharp-bytecode/startup.zbc")).use { bytecode ->
            check("ZSBC".all { bytecode.read() == it.code }) {
                "Packaged startup is missing the bytecode header"
            }
        }
        if (!quest && Files.size(artifact) <= 1024 * 1024) {
            val original = Files.readAllBytes(artifact)
            val info = PlayerPackage.readMetadata(original.inputStream())
            val sha = PlayerPackage.sha256().digest(original).joinToString("") { "%02x".format(it) }
            val signed = "SHA=$sha\nURL=https://shop.zombieos.com/project?v=${info.id}%${info.version}\n"
            val privateDir = Files.createTempDirectory(root, "store-")
            val library = PlayerLibrary(privateDir, StoreVerificationTests.localStore(original))
            val (verified, hash) = library.stageVerified(original.inputStream(), signed.byteInputStream())
            val saved = library.storeImport(verified, hash)
            library.openSaved(saved.shortcutId()).use { stream ->
                check(original.contentEquals(stream.readBytes()))
            }
        }
        println("PASS: extracted " + artifact.fileName + " with player bytecode.")
    }

    private fun testInvalidPackages(root: Path, game: ByteArray) {
        rejects(root, "wrong-kind", packedFixture(3))
        for (kind in intArrayOf(PlayerPackage.MOD, PlayerPackage.DLC)) {
            val addon = packedFixture(kind, arrayOf("project.zsettings"))
            addon.inputStream().buffered().use { input ->
                check(PlayerPackage.readKind(input) == kind && input.read() == 'Z'.code) {
                    "Add-on probe changed the archive stream"
                }
            }
            rejects(root, "addon-is-not-runnable-$kind", addon)
        }
        rejects(root, "bad-digest", packedFixture(PlayerPackage.GAME, corrupt = true))
        rejects(root, "missing-module", packedFixture(PlayerPackage.APP, MODULES.copyOfRange(0, 3)))
        rejects(root, "incomplete", game.copyOf(game.size - 1))
        rejects(root, "trailing-data", game.copyOf(game.size + 1))
        rejects(root, "invalid-id", packedFixture(PlayerPackage.GAME, id = "invalid-id"))
        rejects(root, "empty", packedFixture(PlayerPackage.GAME, emptyArray()))
        val malformedId = game.copyOf().apply {
            // Magic, format, kind, four version fields, then the project ID length.
            this[8 + 4 + 4 + 16 + 4] = 0xff.toByte()
        }
        rejects(root, "malformed-utf8", malformedId)
        val invalidPaths = mapOf(
            "parent-path" to "../escaped.txt",
            "windows-path" to "C:\\invalid.txt",
            "absolute" to "/absolute",
            "dot-path" to "part/./file",
            "empty-part" to "part//file",
            "trailing-slash" to "part/",
            "trailing-space" to "part /file",
            "trailing-dot" to "part./file",
            "control-character" to "bad\tname",
            "excessive-depth" to "x/".repeat(128) + "y",
            "excessive-length" to "x".repeat(4096)
        )
        for ((name, path) in invalidPaths) {
            rejects(root, name, packedFixture(PlayerPackage.GAME, MODULES + path))
        }
        rejects(root, "duplicate-path", packedFixture(PlayerPackage.APP, MODULES + arrayOf("asset.txt", "asset.txt")))
        rejects(root, "path-conflict", packedFixture(PlayerPackage.APP, MODULES + arrayOf("asset.txt", "asset.txt/image.png")))
    }

    private fun testReadOnlyNativeModule(root: Path, module: String, label: String) {
        val destination = Files.createDirectory(root.resolve("native-module-$label"))
        PlayerPackage.extract(packedFixture(PlayerPackage.GAME, MODULES + module).inputStream(), destination)
        val extracted = destination.resolve(module)
        check(DATA.contentEquals(Files.readAllBytes(extracted))) { "Native module contents changed" }
        val posix = Files.getFileAttributeView(extracted, PosixFileAttributeView::class.java)
        if (posix != null) {
            check(posix.readAttributes().permissions().none { it.name.endsWith("_WRITE") }) {
                "Native module was left writable"
            }
        } else {
            val dos = Files.getFileAttributeView(extracted, DosFileAttributeView::class.java)
            check(dos == null || dos.readAttributes().isReadOnly) { "Native module was left writable" }
        }
        PlayerPackage.deleteTree(destination)
        check(!Files.exists(destination)) { "Native module could not be cleaned up" }
        rejects(root, "native-module-bad-digest-$label", packedFixture(PlayerPackage.GAME, arrayOf(module), corrupt = true))
        println("PASS: protected native module extraction, integrity failure, and cleanup.")
    }

    private fun testUniversal(root: Path, legacy: ByteArray) {
        val questOnly = "Quest/Only.txt"
        val desktopOnly = "Desktop/Only.txt"
        val questFiles = MODULES + questOnly
        val quest = packedFixture(PlayerPackage.GAME, questFiles)
        val universal = universalFixture(quest, SXR, extra = desktopOnly)

        val oldQuest = Files.createDirectory(root.resolve("quest-legacy"))
        PlayerPackage.extract(legacy.inputStream(), oldQuest, true)
        check(Files.exists(oldQuest.resolve(MODULES[0]))) { "Quest rejected a legacy game" }
        val phone = Files.createDirectory(root.resolve("phone-universal"))
        val headset = Files.createDirectory(root.resolve("quest-universal"))
        val androidResult = PlayerPackage.extract(universal.inputStream(), phone)
        val saved = ByteArrayOutputStream()
        val questResult = PlayerPackage.extract(PlayerLibrary.copyWhileReading(universal.inputStream(), saved), headset, true)
        check(universal.contentEquals(saved.toByteArray()) &&
            androidResult.shortcutId() == questResult.shortcutId() &&
            Files.isRegularFile(phone.resolve(desktopOnly)) && !Files.exists(phone.resolve(SXR)) &&
            !Files.exists(phone.resolve(questOnly)) && !Files.exists(headset.resolve(desktopOnly)) &&
            Files.isRegularFile(headset.resolve(questOnly)) && !Files.exists(headset.resolve(SXR))) {
            "Wrong files selected in universal package"
        }

        val wrongKind = packedFixture(PlayerPackage.APP, questFiles)
        val wrongId = packedFixture(PlayerPackage.GAME, questFiles, id = "mismatch")
        val wrongVersion = packedFixture(PlayerPackage.GAME, questFiles, patch = 5)
        rejectsQuest(root, "quest-wrong-kind", universalFixture(wrongKind, SXR))
        rejectsQuest(root, "quest-wrong-id", universalFixture(wrongId, SXR))
        rejectsQuest(root, "quest-wrong-version", universalFixture(wrongVersion, SXR))
        rejectsQuest(root, "quest-nested", universalFixture(universal, SXR))
        rejectsQuest(root, "quest-misplaced", universalFixture(quest, SXR, targetFirst = false))
        rejectsQuest(root, "quest-reserved-case", universalFixture(quest, ".ZSHARP-TARGETS/SXR.zgame"))
        rejectsQuest(root, "quest-inner-truncated", universalFixture(quest.copyOf(quest.size - 1), SXR))
        rejectsQuest(root, "quest-inner-trailing", universalFixture(quest.copyOf(quest.size + 1), SXR))
        rejectsQuest(root, "quest-inner-invalid-digest",
            universalFixture(packedFixture(PlayerPackage.GAME, questFiles, corrupt = true), SXR))
        rejectsQuest(root, "quest-outer-invalid-digest", universalFixture(quest, SXR, corruptTarget = true))
        rejectsQuest(root, "quest-desktop-invalid-digest", universalFixture(quest, SXR, corruptDesktop = true))
        rejects(root, "phone-outer-invalid-digest", universalFixture(quest, SXR, corruptTarget = true))
        rejects(root, "phone-unused-quest-wrong-id", universalFixture(wrongId, SXR))
        testAndroidPayload(root, quest)
        println("PASS: universal game selection, legacy fallback, import copy, nesting, identity, and integrity.")
    }

    private fun testAndroidPayload(root: Path, quest: ByteArray) {
        val androidOnly = "Android/Only.txt"
        val desktopOnly = "Desktop/Only.txt"
        val questOnly = "Quest/Only.txt"
        val assets = MODULES + androidOnly
        val android = packedFixture(PlayerPackage.GAME, assets)
        val universal = twoPayloadFixture(SXR, quest, ANDROID, android, desktopOnly)
        val phone = Files.createDirectory(root.resolve("phone-with-android-payload"))
        val headset = Files.createDirectory(root.resolve("headset-with-android-payload"))
        val saved = ByteArrayOutputStream()
        val phoneResult = PlayerPackage.extract(PlayerLibrary.copyWhileReading(universal.inputStream(), saved), phone)
        val headsetResult = PlayerPackage.extract(universal.inputStream(), headset, true)
        check(universal.contentEquals(saved.toByteArray()) &&
            phoneResult.shortcutId() == headsetResult.shortcutId() &&
            Files.isRegularFile(phone.resolve(androidOnly)) && Files.isRegularFile(headset.resolve(questOnly)) &&
            !Files.exists(phone.resolve(questOnly)) && !Files.exists(headset.resolve(androidOnly)) &&
            !Files.exists(phone.resolve(desktopOnly)) && !Files.exists(headset.resolve(desktopOnly)) &&
            !Files.exists(phone.resolve(ANDROID)) && !Files.exists(headset.resolve(ANDROID))) {
            "Wrong files selected in universal package containing both targets"
        }

        val noQuest = universalFixture(android, ANDROID, extra = desktopOnly)
        val onePhone = Files.createDirectory(root.resolve("android-payload-only"))
        val fallback = Files.createDirectory(root.resolve("quest-fallback"))
        PlayerPackage.extract(noQuest.inputStream(), onePhone)
        PlayerPackage.extract(noQuest.inputStream(), fallback, true)
        check(Files.isRegularFile(onePhone.resolve(androidOnly)) && !Files.exists(onePhone.resolve(desktopOnly)) &&
            Files.isRegularFile(fallback.resolve(desktopOnly)) && !Files.exists(fallback.resolve(androidOnly))) {
            "Android-only target did not preserve the Quest fallback"
        }

        val wrongKind = packedFixture(PlayerPackage.APP, assets)
        val wrongVersion = packedFixture(PlayerPackage.GAME, assets, patch = 5)
        rejects(root, "android-wrong-kind", twoPayloadFixture(SXR, quest, ANDROID, wrongKind, desktopOnly))
        rejectsQuest(root, "quest-unused-android-wrong-version",
            twoPayloadFixture(SXR, quest, ANDROID, wrongVersion, desktopOnly))
        rejects(root, "android-nested", twoPayloadFixture(SXR, quest, ANDROID, noQuest, desktopOnly))
        rejects(root, "android-duplicate", twoPayloadFixture(ANDROID, android, ANDROID, android, desktopOnly))
        rejects(root, "android-quest-out-of-order", twoPayloadFixture(ANDROID, android, SXR, quest, desktopOnly))
        rejects(root, "android-case", universalFixture(android, ".zsharp-targets/android.zgame"))
        rejects(root, "android-misplaced", universalFixture(android, ANDROID, targetFirst = false))
        rejects(root, "android-truncated", universalFixture(android.copyOf(android.size - 1), ANDROID))
        rejects(root, "android-trailing", universalFixture(android.copyOf(android.size + 1), ANDROID))
        val corrupt = twoPayloadFixture(SXR, quest, ANDROID, android, desktopOnly, corruptSecond = true)
        rejects(root, "android-outer-invalid-digest", corrupt)
        rejectsQuest(root, "quest-unused-android-invalid-digest", corrupt)
    }

    private fun testVerifiedLibrary(root: Path, app: ByteArray) {
        val dir = Files.createDirectory(root.resolve("verified"))
        val library = PlayerLibrary(dir, StoreVerificationTests.localStore(app))
        val sha = PlayerPackage.sha256().digest(app).joinToString("") { "%02x".format(it) }
        val signed = "SHA=$sha\nURL=https://shop.zombieos.com/project?v=fixture%1.2.3.4\n"
        fun refused(action: () -> Unit) {
            try {
                action()
                error("Unexpected store approval")
            } catch (_: IOException) { }
        }
        refused { library.stageVerified(app.inputStream(), "".byteInputStream()) }
        refused { library.stageVerified((app + 1.toByte()).inputStream(), signed.byteInputStream()) }
        Files.newDirectoryStream(dir.resolve("packages")).use { check(!it.iterator().hasNext()) }
        val (archive, digest) = library.stageVerified(app.inputStream(), signed.byteInputStream())
        check(sha == digest && library.entries().isEmpty())
        refused { library.storeImport(archive) }
        val id = library.storeImport(archive, digest).shortcutId()
        val offline = PlayerLibrary(dir, StoreVerification)
        offline.openSaved(id).use { check(app.contentEquals(it.readBytes())) }
        val file = checkNotNull(library.findPackage(id))
        Files.write(file, app + 1.toByte())
        refused { offline.openSaved(id).close() }
        Files.write(file, app)
        // An interrupted upgrade can leave a second receipt before the archive swap.
        val receipts = dir.resolve("store-receipts")
        Files.write(receipts.resolve("0".repeat(64)), id.toByteArray())
        offline.openSaved(id).use { check(app.contentEquals(it.readBytes())) }
        Files.write(receipts.resolve(sha), "2-fixture".toByteArray())
        refused { offline.openSaved(id).close() }
        Files.delete(receipts.resolve(sha))
        refused { offline.openSaved(id).close() }
        for (extension in listOf("so", "DEX", "jar", "apk", "class", "aab")) {
            val foreign = packedFixture(PlayerPackage.APP, MODULES + "lib/module.$extension")
            val target = Files.createTempDirectory(root, "blocked-")
            refused { PlayerPackage.extract(foreign.inputStream(), target, play = true) }
            check(!Files.exists(target.resolve("lib/module.$extension")))
        }
        println("PASS: verified import, failed import cleanup, offline replay and executable restrictions.")
    }

    private fun testLibrary(root: Path, app: ByteArray, game: ByteArray) {
        val library = PlayerLibrary(Files.createDirectory(root.resolve("private")))
        val temporaryApp = library.prepareImport()
        val extracted = Files.createDirectory(root.resolve("imported-app"))
        Files.newOutputStream(temporaryApp).use { copy ->
            PlayerPackage.extract(PlayerLibrary.copyWhileReading(app.inputStream(), copy), extracted)
        }
        check(temporaryApp == library.restoreImport(temporaryApp.fileName.toString())) {
            "Cannot restore a pending import"
        }
        check(app.contentEquals(Files.readAllBytes(temporaryApp)) && library.entries().isEmpty()) {
            "Wrong archive data or unfinished archive exposed"
        }
        val savedApp = library.storeImport(temporaryApp)
        val temporaryGame = library.prepareImport()
        Files.write(temporaryGame, game)
        val savedGame = library.storeImport(temporaryGame)
        check(savedApp.shortcutId() == "1-fixture" && savedGame.shortcutId() == "2-fixture" &&
            library.entries().size == 2 && library.findPackage(null) == null &&
            library.findPackage("../asset") == null && library.findPackage("1-../asset") == null &&
            library.restoreImport(null) == null && library.restoreImport("../import-123.tmp") == null) {
            "Unsafe or unstable shortcut identity"
        }
        val reopened = Files.createDirectory(root.resolve("reopened-app"))
        Files.newInputStream(checkNotNull(library.findPackage(savedApp.shortcutId()))).use { input ->
            check(PlayerPackage.extract(input, reopened).kind == PlayerPackage.APP) {
                "Shortcut reopened the wrong package kind"
            }
        }
        val replacement = library.prepareImport()
        Files.write(replacement, app)
        check(savedApp.shortcutId() == library.storeImport(replacement).shortcutId() &&
            library.entries().size == 2) { "Duplicate after re-import" }
        val longId = checkNotNull(library.findPackage("2-" + "x".repeat(255)))
        val filename = longId.fileName.toString()
        check(filename.startsWith("hashed-") && filename.length <= 255 && filename.endsWith(".zgame")) {
            "A long project ID does not fit in a package filename"
        }
        println("PASS: private archive copy, stable shortcut IDs, replay and replacement.")
    }

    private fun rejectsQuest(root: Path, name: String, data: ByteArray) =
        rejects(root, name, data, quest = true)

    private fun rejects(root: Path, name: String, data: ByteArray, quest: Boolean = false) {
        val directory = Files.createDirectory(root.resolve(name))
        try {
            PlayerPackage.extract(data.inputStream(), directory, quest)
            error("Accepted invalid $name package")
        } catch (_: IOException) {
            // The picker reports extraction errors and deletes the staging directory.
        }
    }

    private fun packedFixture(
        kind: Int,
        paths: Array<String> = MODULES,
        corrupt: Boolean = false,
        id: String = "fixture",
        patch: Int = 4
    ) = fixture(paths.size, id, patch, kind) {
        for (path in paths) writeEntry(path, DATA, corrupt)
    }

    private fun universalFixture(
        data: ByteArray,
        target: String,
        targetFirst: Boolean = true,
        corruptTarget: Boolean = false,
        corruptDesktop: Boolean = false,
        extra: String? = null
    ) = fixture(MODULES.size + if (extra == null) 1 else 2) {
        if (targetFirst) writeEntry(target, data, corruptTarget)
        for (path in MODULES) writeEntry(path, DATA, corruptDesktop)
        if (extra != null) writeEntry(extra, DATA, corruptDesktop)
        if (!targetFirst) writeEntry(target, data, corruptTarget)
    }

    private fun twoPayloadFixture(
        first: String, firstData: ByteArray,
        second: String, secondData: ByteArray,
        extra: String, corruptSecond: Boolean = false
    ) = fixture(MODULES.size + 3) {
        writeEntry(first, firstData)
        writeEntry(second, secondData, corruptSecond)
        for (path in MODULES) writeEntry(path, DATA)
        writeEntry(extra, DATA)
    }

    private fun fixture(
        entries: Int,
        id: String = "fixture",
        patch: Int = 4,
        kind: Int = PlayerPackage.GAME,
        writeEntries: DataOutputStream.() -> Unit
    ): ByteArray {
        val bytes = ByteArrayOutputStream()
        DataOutputStream(bytes).use { out ->
            out.write("ZSPKG1\r\n".toByteArray(Charsets.US_ASCII))
            out.writeInt(Integer.reverseBytes(1))
            out.writeInt(Integer.reverseBytes(kind))
            for (part in 1..3) out.writeInt(Integer.reverseBytes(part))
            out.writeInt(Integer.reverseBytes(patch))
            out.writeText(id)
            out.writeText("Player Package Fixture")
            out.writeInt(Integer.reverseBytes(entries))
            out.writeEntries()
        }
        return bytes.toByteArray()
    }

    private fun DataOutputStream.writeEntry(path: String, data: ByteArray, corrupt: Boolean = false) {
        writeText(path)
        writeLong(java.lang.Long.reverseBytes(data.size.toLong()))
        write(if (corrupt) ByteArray(32) else PlayerPackage.sha256().digest(data))
        write(data)
    }

    private fun DataOutputStream.writeText(text: String) {
        val bytes = text.toByteArray()
        writeInt(Integer.reverseBytes(bytes.size))
        write(bytes)
    }
}
