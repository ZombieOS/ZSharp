package com.zombieos.zsharp.mobile

import java.io.BufferedInputStream
import java.io.DataInputStream
import java.io.IOException
import java.io.InputStream
import java.io.OutputStream
import java.nio.ByteBuffer
import java.nio.charset.CharacterCodingException
import java.nio.file.FileVisitResult
import java.nio.file.Files
import java.nio.file.Path
import java.nio.file.SimpleFileVisitor
import java.nio.file.StandardOpenOption
import java.nio.file.attribute.BasicFileAttributes
import java.nio.file.attribute.DosFileAttributeView
import java.security.DigestInputStream
import java.security.MessageDigest
import java.security.NoSuchAlgorithmException
import java.util.Locale

class PlayerPackage internal constructor(
    @JvmField val id: String,
    @JvmField val version: String,
    @JvmField val name: String,
    @JvmField val kind: Int,
    @JvmField val source: Boolean = false
) {
    fun shortcutId() = "$kind-$id"

    companion object {
        const val APP = 1
        const val GAME = 2
        const val MOD = 4
        const val DLC = 5

        private val MAGIC = "ZSPKG1\r\n".toByteArray(Charsets.US_ASCII)
        internal fun isSource(stream: BufferedInputStream): Boolean {
            stream.mark(4)
            return try {
                stream.read() == 0x50 && stream.read() == 0x4b && stream.read() == 3 && stream.read() == 4
            } finally {
                stream.reset()
            }
        }

        internal fun sourceKind(filename: String?): Int = when {
            filename == null -> 0
            filename.endsWith(".zapp", ignoreCase = true) -> APP
            filename.endsWith(".zgame", ignoreCase = true) -> GAME
            else -> 0
        }
        private val PROJECT_ID = Regex("[a-z0-9_]{1,255}")
        private const val STARTUP = ".zsharp-bytecode/startup.zbc"
        private const val MODULES = ".zsharp-bytecode/modules/"
        private const val TARGETS = ".zsharp-targets"
        private const val QUEST_PAYLOAD = "$TARGETS/SXR.zgame"
        private const val ANDROID_PAYLOAD = "$TARGETS/Android.zgame"
        private const val MAX_PACKAGE_BYTES = 32L * 1024 * 1024 * 1024
        private const val MAX_FILES = 100_000
        private const val MAX_PATH_BYTES = 4095

        @JvmStatic
        fun hasPackageExtension(filename: String): Boolean {
            val lower = filename.lowercase(Locale.ROOT)
            return lower.endsWith(".zapp") || lower.endsWith(".zgame")
        }

        @JvmStatic
        fun hasImportExtension(filename: String): Boolean {
            val lower = filename.lowercase(Locale.ROOT)
            return hasPackageExtension(lower) || lower.endsWith(".zmod") || lower.endsWith(".zdlc")
        }

        @JvmStatic
        @Throws(IOException::class)
        fun readKind(stream: BufferedInputStream): Int {
            stream.mark(MAGIC.size + 8)
            try {
                return readKind(DataInputStream(stream))
            } finally {
                stream.reset()
            }
        }

        @JvmStatic
        @JvmOverloads
        @Throws(IOException::class)
        fun extract(stream: InputStream, destination: Path, quest: Boolean = false,
                    play: Boolean = false): PlayerPackage =
            extract(DataInputStream(BufferedInputStream(stream)), destination, quest, null, play)

        private fun extract(
            input: DataInputStream,
            destination: Path?,
            quest: Boolean,
            enclosing: PlayerPackage?,
            play: Boolean
        ): PlayerPackage {
            val header = readHeader(input)
            if (enclosing != null && (header.kind != enclosing.kind ||
                    header.id != enclosing.id || header.version != enclosing.version)) {
                throw IOException("The target game does not match the outer package identity.")
            }
            val entries = readU32(input)
            if (entries == 0L || entries > MAX_FILES) throw IOException("Invalid package entry count.")

            val expected = ByteArray(32)
            val buffer = ByteArray(64 * 1024)
            val digest = sha256()
            var total = 0L
            var hasStartup = false
            var hasSettings = false
            var hasModules = false
            var hasQuestPayload = false
            var selectedPayload = false

            repeat(entries.toInt()) { entry ->
                val relative = readText(input, MAX_PATH_BYTES)
                if (!safePath(relative)) throw IOException("Unsafe package path.")
                val size = java.lang.Long.reverseBytes(input.readLong())
                if (size < 0 || size > MAX_PACKAGE_BYTES - total) {
                    throw IOException("The package exceeds the size limit.")
                }
                total += size
                input.readFully(expected)
                digest.reset()
                if (isTargetPath(relative)) {
                    val questPayload = relative == QUEST_PAYLOAD
                    val androidPayload = relative == ANDROID_PAYLOAD
                    val validPosition = (questPayload && entry == 0) ||
                        (androidPayload && (entry == 0 || (entry == 1 && hasQuestPayload)))
                    if (enclosing != null || header.kind != GAME || !validPosition) {
                        throw IOException("Invalid placement of a reserved package target.")
                    }
                    val matchesPlayer = if (quest) questPayload else androidPayload
                    val payload = DigestInputStream(EntryContents(input, size), digest)
                    extract(DataInputStream(payload), if (matchesPlayer) destination else null, quest, header, play)
                    hasQuestPayload = hasQuestPayload || questPayload
                    selectedPayload = selectedPayload || matchesPlayer
                } else {
                    if (destination == null || selectedPayload) {
                        // Validate all payloads, but extract files only for the selected player.
                        readEntry(input, size, buffer, digest, null)
                    } else {
                        if (play && relative.substringAfterLast('.', "").lowercase(Locale.ROOT) in PLAY_BLOCKED) {
                            throw IOException("This package contains an unsupported executable for Z# Player.")
                        }
                        val target = destination.resolve(relative)
                        Files.createDirectories(target.parent)
                        Files.newOutputStream(target, StandardOpenOption.CREATE_NEW).use { output ->
                            // This descriptor stays writable while later opens see a read-only module.
                            if (isQuestModule(relative) && !target.toFile().setReadOnly()) {
                                throw IOException("Could not protect native module: $relative")
                            }
                            readEntry(input, size, buffer, digest, output)
                        }
                    }
                    hasStartup = hasStartup || relative == STARTUP
                    hasSettings = hasSettings || relative == "project.zsettings"
                    hasModules = hasModules || (relative.startsWith(MODULES) && relative.endsWith(".zsharp.zbc"))
                }
                if (!MessageDigest.isEqual(expected, digest.digest())) {
                    throw IOException("Package file failed its SHA-256 check: $relative")
                }
            }
            if (input.read() != -1) throw IOException("Unexpected bytes after the package files.")
            if (!hasStartup || !hasSettings || !hasModules) {
                throw IOException("Rebuild this package with the Z# Generation 2 desktop packager.")
            }
            return header
        }

        private fun readEntry(
            input: DataInputStream,
            size: Long,
            buffer: ByteArray,
            digest: MessageDigest,
            output: OutputStream?
        ) {
            var remaining = size
            while (remaining > 0) {
                val chunk = minOf(remaining, buffer.size.toLong()).toInt()
                input.readFully(buffer, 0, chunk)
                digest.update(buffer, 0, chunk)
                output?.write(buffer, 0, chunk)
                remaining -= chunk
            }
        }

        private val PLAY_BLOCKED = setOf("apk", "aab", "jar", "dex", "class", "so")

        private fun isTargetPath(path: String) =
            path.equals(TARGETS, ignoreCase = true) || path.startsWith("$TARGETS/", ignoreCase = true)

        private fun isQuestModule(path: String) =
            path.endsWith(".zc.sxr.so") || path.endsWith(".zcpp.sxr.so")

        @JvmStatic
        @Throws(IOException::class)
        fun readMetadata(stream: InputStream): PlayerPackage = readHeader(DataInputStream(stream))

        private fun readKind(input: DataInputStream): Int {
            val magic = ByteArray(MAGIC.size)
            input.readFully(magic)
            if (!magic.contentEquals(MAGIC) || readU32(input) != 1L) {
                throw IOException("Choose a bytecoded Z# package.")
            }
            return when (val kind = readU32(input).toInt()) {
                APP, GAME, MOD, DLC -> kind
                else -> throw IOException("Choose an app, game, or game add-on package.")
            }
        }

        private fun readHeader(input: DataInputStream): PlayerPackage {
            val kind = readKind(input)
            if (kind != APP && kind != GAME) throw IOException("Choose a Z# app or game package.")
            val version = "${readU32(input)}.${readU32(input)}.${readU32(input)}.${readU32(input)}"
            val id = readText(input, 255)
            if (!PROJECT_ID.matches(id)) throw IOException("Invalid package project ID.")
            val name = readText(input, 1024 * 1024)
            return PlayerPackage(id, version, if (name.all { it <= ' ' }) id else name, kind)
        }

        @JvmStatic
        @Throws(IOException::class)
        fun deleteTree(directory: Path) {
            Files.walkFileTree(directory, object : SimpleFileVisitor<Path>() {
                override fun visitFile(file: Path, attrs: BasicFileAttributes): FileVisitResult {
                    // Windows requires clearing the DOS read-only flag before deleting a native module.
                    if (isQuestModule(file.fileName.toString()) &&
                        "posix" !in file.fileSystem.supportedFileAttributeViews()) {
                        Files.getFileAttributeView(file, DosFileAttributeView::class.java)?.setReadOnly(false)
                    }
                    Files.delete(file)
                    return FileVisitResult.CONTINUE
                }

                override fun postVisitDirectory(dir: Path, error: IOException?): FileVisitResult {
                    if (error != null) throw error
                    Files.delete(dir)
                    return FileVisitResult.CONTINUE
                }
            })
        }

        private fun readU32(input: DataInputStream): Long =
            Integer.toUnsignedLong(Integer.reverseBytes(input.readInt()))

        private fun readText(input: DataInputStream, maxBytes: Int): String {
            val length = readU32(input)
            if (length > maxBytes) throw IOException("Invalid package text length.")
            val bytes = ByteArray(length.toInt())
            input.readFully(bytes)
            try {
                return Charsets.UTF_8.newDecoder().decode(ByteBuffer.wrap(bytes)).toString()
            } catch (error: CharacterCodingException) {
                throw IOException("Package text must be UTF-8.", error)
            }
        }

        private fun safePath(path: String): Boolean {
            if (path.isEmpty() || '\\' in path || ':' in path) return false
            val parts = path.split('/')
            if (parts.size > 128) return false
            return parts.all { part ->
                part.isNotEmpty() && !part.endsWith('.') && !part.endsWith(' ') && part.none { it < ' ' }
            }
        }

        @JvmStatic
        fun sha256(): MessageDigest = try {
            MessageDigest.getInstance("SHA-256")
        } catch (error: NoSuchAlgorithmException) {
            throw IllegalStateException("Android requires SHA-256.", error)
        }
    }

    // Bound a nested package to exactly the bytes declared by its enclosing entry.
    private class EntryContents(
        private val input: DataInputStream,
        private var remaining: Long
    ) : InputStream() {
        override fun read(): Int {
            if (remaining == 0L) return -1
            val value = input.readUnsignedByte()
            remaining--
            return value
        }

        override fun read(bytes: ByteArray, offset: Int, length: Int): Int {
            if (length == 0) return 0
            if (remaining == 0L) return -1
            val count = minOf(remaining, length.toLong()).toInt()
            input.readFully(bytes, offset, count)
            remaining -= count
            return count
        }
    }
}
