package com.zombieos.zsharp.mobile

import java.io.IOException
import java.io.InputStream
import java.io.OutputStream
import java.io.RandomAccessFile
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.nio.file.Files
import java.nio.file.LinkOption
import java.nio.file.Path
import java.nio.file.StandardOpenOption
import java.util.Locale
import java.util.zip.CRC32
import java.util.zip.ZipEntry
import java.util.zip.ZipFile
import java.util.zip.ZipInputStream

/** Source companions emitted by the desktop --unbytecode packager. */
internal object SourceArchive {
    private const val COMMENT = "ZSHARP-UNBYTECODED-1"
    private const val SETTINGS = "project.zsettings"
    private const val MAX_SETTINGS = 1024 * 1024
    private const val MAX_SCRIPT = 16 * 1024 * 1024
    private const val MAX_DIRECTORY = 16 * 1024 * 1024
    private val reserved = setOf(".zsharp-bytecode", ".zsharp-targets", ".zsharp-package-complete", ".ztemp")
    private val devices = Regex("con|prn|aux|nul|conin[$]|conout[$]|com[1-9]|lpt[1-9]")
    private val blocked = setOf(
        "zbc", "zapp", "zgame", "zpackage", "zmod", "zdlc", "zgo",
        "apk", "aab", "jar", "dex", "class", "so", "exe", "dll", "dylib", "pyd", "wasm"
    )
    private val otherTarget = Regex(".*[.](?:zc|zcpp|zryp)[.](?:dll|dylib|so|sxr[.]so)")

    private fun invalid(): Nothing = throw IOException("Invalid Z# source package. Rebuild it with --unbytecode.")

    // ZIP32 with the exact Z# comment. Bound the directory before ZipFile loads it.
    private inline fun <T> withArchive(archive: Path, read: (ZipFile, Long) -> T): T {
        val tail = ByteArray(22 + COMMENT.length)
        val offset = Files.size(archive) - tail.size
        if (offset < 0) invalid()
        RandomAccessFile(archive.toFile(), "r").use { file ->
            file.seek(offset)
            file.readFully(tail)
        }
        val end = ByteBuffer.wrap(tail).order(ByteOrder.LITTLE_ENDIAN)
        val count = end.getShort(10).toInt() and 0xffff
        val size = end.getInt(12)
        val directory = Integer.toUnsignedLong(end.getInt(16))
        if (end.getInt(0) != 0x06054b50 || end.getInt(4) != 0 || count == 0 ||
            end.getShort(8) != end.getShort(10) || size !in (46 * count)..MAX_DIRECTORY ||
            directory + size != offset || end.getShort(20).toInt() != COMMENT.length ||
            String(tail, 22, COMMENT.length, Charsets.US_ASCII) != COMMENT) invalid()
        try {
            return ZipFile(archive.toFile()).use { zip ->
                if (zip.size() != count) invalid()
                read(zip, directory)
            }
        } catch (error: IllegalArgumentException) {
            throw IOException("Invalid source package encoding or path.", error)
        }
    }

    private fun checkPath(name: String) {
        if (name.length > 4095 || name.toByteArray().size > 4095 ||
            name.any { it < ' ' || it in ":\\*?\"<>|" }) invalid()
        val parts = name.split('/')
        if (parts.size > 128) invalid()
        for (part in parts) {
            if (part.isEmpty() || part.endsWith('.') || part.endsWith(' ') || part.toByteArray().size > 255 ||
                part in reserved || devices.matches(part.substringBefore('.'))) {
                throw IOException("Unsafe or reserved path in source package.")
            }
        }
    }

    private fun checkEntry(entry: ZipEntry) {
        if (entry.method != ZipEntry.STORED || entry.size !in 0..0xffffffffL ||
            entry.size != entry.compressedSize || entry.crc < 0 || entry.isDirectory) invalid()
    }

    private fun settings(zip: ZipFile, kind: Int, metadata: (ByteArray, Int) -> PlayerPackage): PlayerPackage {
        if (kind != PlayerPackage.APP && kind != PlayerPackage.GAME) invalid()
        val entry = zip.getEntry(SETTINGS) ?: throw IOException("Missing project.zsettings in source package.")
        checkEntry(entry)
        if (entry.size !in 1..MAX_SETTINGS.toLong()) invalid()
        val bytes = ByteArray(entry.size.toInt())
        zip.getInputStream(entry).use { input ->
            java.io.DataInputStream(input).readFully(bytes)
            if (input.read() != -1 || 0.toByte() in bytes ||
                CRC32().apply { update(bytes) }.value != entry.crc) invalid()
        }
        return metadata(bytes, kind)
    }

    fun readMetadata(archive: Path, kind: Int, metadata: (ByteArray, Int) -> PlayerPackage): PlayerPackage =
        withArchive(archive) { zip, _ -> settings(zip, kind, metadata) }

    fun extract(archive: Path, destination: Path, kind: Int,
                metadata: (ByteArray, Int) -> PlayerPackage): PlayerPackage {
        // The launcher supplies a fresh private directory. No links or previous files may be present.
        if (!Files.isDirectory(destination, LinkOption.NOFOLLOW_LINKS) ||
            Files.newDirectoryStream(destination).use { it.iterator().hasNext() }) {
            throw IOException("Source extraction requires an empty staging directory.")
        }
        val buffer = ByteArray(64 * 1024)
        val seen = HashSet<String>()
        return withArchive(archive) { zip, directory ->
            val info = settings(zip, kind, metadata)
            val entries = zip.entries()
            var offset = 0L
            ZipInputStream(Files.newInputStream(archive).buffered()).use { input ->
                // Check local and directory entries agree. Stream each file, never recreate ZIP links.
                while (entries.hasMoreElements()) {
                    val expected = entries.nextElement()
                    val entry = input.nextEntry ?: invalid()
                    checkEntry(entry)
                    checkEntry(expected)
                    if (entry.name != expected.name || entry.size != expected.size || entry.crc != expected.crc) invalid()
                    offset += 30L + entry.name.toByteArray().size + (entry.extra?.size ?: 0) + entry.size
                    if (offset > directory) invalid()
                    val lower = entry.name.lowercase(Locale.ROOT)
                    checkPath(lower)
                    if (!seen.add(lower)) throw IOException("Duplicate path in source package.")
                    val script = lower.endsWith(".zsharp")
                    val settings = lower.substringAfterLast('/') == SETTINGS
                    if ((script && entry.size > MAX_SCRIPT) || (settings && entry.size > MAX_SETTINGS)) invalid()
                    // Universal source games carry other platforms' modules alongside .zattributes.
                    if (kind == PlayerPackage.GAME && otherTarget.matches(lower)) {
                        copyEntry(input, entry, buffer, null, false)
                    } else {
                        if (lower.substringAfterLast('.', "") in blocked) {
                            throw IOException("Source packages cannot include bytecode, executables or nested packages.")
                        }
                        val target = destination.resolve(entry.name)
                        Files.createDirectories(target.parent)
                        Files.newOutputStream(target, StandardOpenOption.CREATE_NEW).use { output ->
                            copyEntry(input, entry, buffer, output, script || settings)
                        }
                    }
                }
                if (offset != directory || seen.size != zip.size() || SETTINGS !in seen) invalid()
            }
            info
        }
    }

    private fun copyEntry(input: InputStream, entry: ZipEntry, buffer: ByteArray, output: OutputStream?, text: Boolean) {
        val crc = CRC32()
        var remaining = entry.size
        while (remaining > 0) {
            val count = input.read(buffer, 0, minOf(remaining, buffer.size.toLong()).toInt())
            if (count <= 0) invalid()
            if (text && (0 until count).any { buffer[it] == 0.toByte() }) {
                throw IOException("Source text contains a NUL byte.")
            }
            crc.update(buffer, 0, count)
            output?.write(buffer, 0, count)
            remaining -= count
        }
        if (input.read() != -1 || crc.value != entry.crc) invalid()
    }
}
