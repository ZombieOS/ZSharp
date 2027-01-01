package com.zombieos.zsharp.mobile

import java.io.IOException
import java.nio.file.Files
import java.nio.file.Path
import java.nio.file.Paths
import java.util.zip.CRC32
import java.util.zip.ZipEntry
import java.util.zip.ZipOutputStream

object SourceArchiveTests {
    private const val COMMENT = "ZSHARP-UNBYTECODED-1"
    private const val SETTINGS = "project.zsettings"
    private val settings = "zsharp = type.settings\n".toByteArray()
    private val script = "zsharp = type.script\n".toByteArray()

    private fun write(root: Path, vararg files: Pair<String, ByteArray>,
                      marker: String = COMMENT, stored: Boolean = true): Path {
        val archive = Files.createTempFile(root, "source-", ".tmp")
        ZipOutputStream(Files.newOutputStream(archive)).use { zip ->
            zip.setComment(marker)
            for ((name, bytes) in files) {
                val entry = ZipEntry(name)
                if (stored) {
                    entry.method = ZipEntry.STORED
                    entry.size = bytes.size.toLong()
                    entry.crc = CRC32().apply { update(bytes) }.value
                }
                zip.putNextEntry(entry)
                zip.write(bytes)
                zip.closeEntry()
            }
        }
        return archive
    }

    private fun metadata(bytes: ByteArray, kind: Int): PlayerPackage {
        check(settings.contentEquals(bytes))
        return PlayerPackage("fixture", "1.2.3.4", "Test", kind, true)
    }

    private fun reject(action: () -> Unit) {
        try {
            action()
            error("Source package should have failed")
        } catch (_: IOException) { }
    }

    private fun testLibrary(root: Path, sample: Path) {
        val original = Files.readAllBytes(sample)
        val sha = PlayerPackage.sha256().digest(original).joinToString("") { "%02x".format(it) }
        val signed = "SHA=$sha\nURL=https://shop.zombieos.com/project?v=fixture%1.2.3.4\n"
        check(PlayerPackage.sourceKind("MyGame.ZGAME") == PlayerPackage.GAME)
        check(PlayerPackage.sourceKind("App.zapp") == PlayerPackage.APP)
        for (invalid in listOf(null, "raw.zip", "test.zapp.bin", "signed.bin", "dlc.zdlc", "mod.zmod")) {
            check(PlayerPackage.sourceKind(invalid) == 0)
        }
        val verified = PlayerLibrary(root, StoreVerificationTests.localStore(original), ::metadata)
        val offline = PlayerLibrary(root, StoreVerification, ::metadata)
        val development = PlayerLibrary(root.resolve("dev"), null, ::metadata)
        for (kind in listOf(PlayerPackage.APP, PlayerPackage.GAME)) {
            val (archive, receipt) = verified.stageVerified(original.inputStream(), signed.byteInputStream(), kind)
            check(verified.restoreImport(archive.fileName.toString()) == archive)
            val info = verified.storeImport(archive, receipt)
            val shortcut = info.shortcutId()
            check(info.source && info.kind == kind && offline.entries().any { it.shortcutId() == shortcut })
            offline.openSaved(shortcut).buffered().use { input ->
                check(PlayerPackage.isSource(input) && original.contentEquals(input.readBytes()))
            }
            val local = development.stageArchive(original.inputStream(), kind)
            check(development.storeImport(local).shortcutId() == shortcut)
            check(development.entries().any { it.kind == kind && it.source })
            Files.write(checkNotNull(offline.findPackage(shortcut)), original + 0.toByte())
            reject { offline.openSaved(shortcut).close() }
        }
        check(verified.restoreImport("import-123.zmod.tmp") == null)
        reject { verified.stageVerified(original.inputStream(), "".byteInputStream(), PlayerPackage.APP) }
        println("PASS: source import, verification, saved app/game identity, shortcuts and offline hash recheck.")
    }

    @JvmStatic
    fun main(args: Array<String>) {
        val root = Files.createTempDirectory("zsharp-source-packages-")
        try {
            val project = SETTINGS to settings
            val main = "Scripts/Main.zsharp" to script
            val sample = write(root, project, main, "Assets/Empty" to byteArrayOf())
            testLibrary(root, sample)
            val library = SourceArchive.readMetadata(sample, PlayerPackage.APP, ::metadata)
            check(library.source && library.kind == PlayerPackage.APP)
            val directory = Files.createTempDirectory(root, "app-")
            val info = SourceArchive.extract(sample, directory, PlayerPackage.APP, ::metadata)
            check(info.shortcutId() == library.shortcutId() && info.source)
            check(Files.readAllBytes(directory.resolve(main.first)).contentEquals(script))
            reject { SourceArchive.extract(sample, directory, PlayerPackage.APP, ::metadata) }
            reject { SourceArchive.readMetadata(sample, PlayerPackage.MOD, ::metadata) }
            val excluded = "Scripts/Other.zsharp zsharp-exclude-build=(Android)".toByteArray()
            val universal = write(root, main, project, ".zattributes" to excluded,
                "C/a.zc.dll" to script, "C/a.zc.sxr.so" to script)
            val game = Files.createTempDirectory(root, "game-")
            check(SourceArchive.extract(universal, game, PlayerPackage.GAME, ::metadata).kind == PlayerPackage.GAME)
            check(Files.readAllBytes(game.resolve(".zattributes")).contentEquals(excluded))
            check(!Files.exists(game.resolve("C")))
            fun rejected(file: Path) = reject {
                SourceArchive.extract(file, Files.createTempDirectory(root, "invalid-"), PlayerPackage.APP, ::metadata)
            }
            for (name in listOf("../escaped", "/absolute", "a//b", "folder/../b", "bad\\name",
                    "C:/test", "CON.txt", "tail. ", ".zsharp-bytecode/hidden", "Script.ZBC", "nest.zgame",
                    ".ZSharp-Targets/Android.zgame", ".ztemp/staged", "foo.dll", "folder/lib.so", "data.DEX",
                    "a.APK", "Scripts/MAIN.zsharp", "PROJECT.ZSETTINGS")) {
                rejected(write(root, project, main, name to script))
            }
            check(!Files.exists(root.resolve("escaped")))
            rejected(write(root, main))
            rejected(write(root, project, main, marker = "regular zip"))
            rejected(write(root, project, main, stored = false))
            rejected(write(root, SETTINGS to ByteArray(1024 * 1024 + 1), main))
            rejected(write(root, project, "a.zsharp" to byteArrayOf(97, 0, 98)))
            val corrupt = Files.readAllBytes(sample)
            val payload = 30 + SETTINGS.length
            corrupt[payload]++
            Files.write(sample, corrupt)
            reject { SourceArchive.readMetadata(sample, PlayerPackage.APP, ::metadata) }
            corrupt[payload]--
            corrupt[payload + settings.size + 30 + main.first.length]++
            Files.write(sample, corrupt)
            rejected(sample)
            Files.write(sample, corrupt.copyOf(corrupt.size - 1))
            rejected(sample)
            println("PASS: ZIP source apps, universal games, metadata, CRC, format, path and payload checks.")

            for (argument in args) {
                val source = Paths.get(argument)
                val kind = if (argument.endsWith(".zgame")) PlayerPackage.GAME else PlayerPackage.APP
                val target = Files.createTempDirectory(root, "desktop-")
                val extracted = SourceArchive.extract(source, target, kind) { bytes, type ->
                    check(bytes.isNotEmpty())
                    PlayerPackage("fixture", "1.2.3.4", "Test", type, true)
                }
                check(extracted.kind == kind && extracted.source && Files.isRegularFile(target.resolve(SETTINGS)))
                println("PASS: extracted ${source.fileName} as source without running it.")
            }
        } finally {
            PlayerPackage.deleteTree(root)
        }
    }
}
