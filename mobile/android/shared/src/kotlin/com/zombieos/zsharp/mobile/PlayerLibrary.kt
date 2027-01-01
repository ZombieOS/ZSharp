package com.zombieos.zsharp.mobile

import java.io.FilterInputStream
import java.io.IOException
import java.io.InputStream
import java.io.OutputStream
import java.math.BigInteger
import java.nio.file.Files
import java.nio.file.Path
import java.nio.file.StandardCopyOption
import java.util.Locale

class PlayerLibrary internal constructor(
    filesDirectory: Path,
    private val verification: PackageVerification? = null,
    private val sourceMetadata: ((ByteArray, Int) -> PlayerPackage)? = null
) {
    private val directory = filesDirectory.resolve("packages")
    private val receipts = filesDirectory.resolve("store-receipts")

    fun findPackage(id: String?): Path? {
        if (id == null || !SHORTCUT_ID.matches(id)) return null
        val extension = if (id[0] == '1') ".zapp" else ".zgame"
        val name = if (id.length + extension.length > 255) {
            val hash = PlayerPackage.sha256().digest(id.toByteArray(Charsets.US_ASCII))
            String.format(Locale.ROOT, "hashed-%064x", BigInteger(1, hash))
        } else id
        return directory.resolve(name + extension)
    }

    @Throws(IOException::class)
    fun prepareImport(kind: Int = 0): Path {
        Files.createDirectories(directory)
        // A source ZIP has no app/game kind header. Keep that information even if
        // Android recreates the launcher during play, without listing unfinished imports.
        val suffix = when (kind) {
            PlayerPackage.APP -> ".zapp.tmp"
            PlayerPackage.GAME -> ".zgame.tmp"
            else -> ".tmp"
        }
        return Files.createTempFile(directory, "import-", suffix)
    }

    fun restoreImport(name: String?): Path? {
        if (name == null || !IMPORT_NAME.matches(name)) return null
        return directory.resolve(name)
    }

    // Never reopen the document provider after verification. The provider can change
    // its response between opens. Only the private copy can be extracted or installed.
    internal fun stageVerified(source: InputStream, signed: InputStream, kind: Int = 0): Pair<Path, String> {
        val verifier = verification ?: throw IOException("Store verification unavailable.")
        val path = stageArchive(source, kind)
        try {
            return path to verifier.verify(path.toFile(), signed)
        } catch (error: Exception) {
            Files.deleteIfExists(path)
            throw error
        }
    }

    internal fun stageArchive(source: InputStream, kind: Int): Path {
        val path = prepareImport(kind)
        var keep = false
        try {
            Files.newOutputStream(path).use { output ->
                val buffer = ByteArray(64 * 1024)
                var total = 0L
                while (true) {
                    val count = source.read(buffer)
                    if (count == -1) break
                    total += count
                    if (count == 0 || total > 32L * 1024 * 1024 * 1024) {
                        throw IOException("Invalid or oversized package.")
                    }
                    output.write(buffer, 0, count)
                }
            }
            keep = true
            return path
        } finally {
            if (!keep) Files.deleteIfExists(path)
        }
    }

    fun openSaved(id: String): InputStream {
        val archive = findPackage(id) ?: throw IOException("Invalid library item.")
        if (verification != null) {
            val receipt = receipts.resolve(verification.savedDigest(archive.toFile()))
            if (!Files.isRegularFile(receipt) || Files.size(receipt) != id.length.toLong() ||
                String(Files.readAllBytes(receipt), Charsets.US_ASCII) != id) {
                throw IOException("Missing or mismatched store verification. Import this package again.")
            }
        }
        return Files.newInputStream(archive)
    }

    private fun metadata(archive: Path): PlayerPackage =
        Files.newInputStream(archive).buffered().use { stream ->
            if (sourceMetadata != null && PlayerPackage.isSource(stream)) {
                val kind = PlayerPackage.sourceKind(archive.fileName.toString().removeSuffix(".tmp"))
                SourceArchive.readMetadata(archive, kind, sourceMetadata)
            } else PlayerPackage.readMetadata(stream)
        }

    @Throws(IOException::class)
    fun storeImport(archive: Path, verifiedSha: String? = null): PlayerPackage {
        val info = metadata(archive)
        val target = findPackage(info.shortcutId()) ?: throw IOException("Invalid package project ID.")
        if (verification != null) {
            if (verifiedSha == null || !Regex("[a-f0-9]{64}").matches(verifiedSha)) {
                throw IOException("Missing store verification.")
            }
            Files.createDirectories(receipts)
            // Key each receipt by content. An interrupted replacement leaves the
            // previous archive and its receipt usable until the atomic move succeeds.
            val temp = Files.createTempFile(receipts, "receipt-", ".tmp")
            try {
                Files.write(temp, info.shortcutId().toByteArray(Charsets.US_ASCII))
                Files.move(temp, receipts.resolve(verifiedSha), StandardCopyOption.ATOMIC_MOVE,
                    StandardCopyOption.REPLACE_EXISTING)
            } finally {
                Files.deleteIfExists(temp)
            }
        }
        Files.move(archive, target, StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING)
        return info
    }

    @Throws(IOException::class)
    fun entries(): List<PlayerPackage> {
        if (!Files.isDirectory(directory)) return emptyList()
        val packages = mutableListOf<PlayerPackage>()
        Files.newDirectoryStream(directory).use { files ->
            for (file in files) {
                if (!PlayerPackage.hasPackageExtension(file.fileName.toString())) continue
                try {
                    val info = metadata(file)
                    if (file == findPackage(info.shortcutId())) packages.add(info)
                } catch (_: IOException) {
                    // An unreadable archive should not hide the rest of the library.
                }
            }
        }
        packages.sortWith(compareBy(String.CASE_INSENSITIVE_ORDER) { it.name })
        return packages
    }

    companion object {
        private val SHORTCUT_ID = Regex("[12]-[a-z0-9_]{1,255}")
        private val IMPORT_NAME = Regex("import-[0-9]+(?:\\.zapp|\\.zgame)?\\.tmp")

        @JvmStatic
        fun copyWhileReading(stream: InputStream, archive: OutputStream): InputStream =
            object : FilterInputStream(stream) {
                override fun read(): Int {
                    val value = stream.read()
                    if (value >= 0) archive.write(value)
                    return value
                }

                override fun read(bytes: ByteArray, offset: Int, length: Int): Int {
                    val read = stream.read(bytes, offset, length)
                    if (read > 0) archive.write(bytes, offset, read)
                    return read
                }
            }
    }
}
