package com.zombieos.zsharp.mobile

import java.io.File
import java.io.IOException
import java.io.InputStream
import java.net.CookieHandler
import java.net.HttpURLConnection
import java.net.SocketTimeoutException
import java.net.URL
import java.security.MessageDigest
import java.util.Locale
import java.util.concurrent.TimeUnit
import javax.net.ssl.HttpsURLConnection

internal val packageVerification: PackageVerification? = StoreVerification

/**
 * SIGNED is a locator, not a digital signature. Only matching the exact official
 * bytes over verified HTTPS authorizes the private copy for offline playback.
 */
internal object StoreVerification : PackageVerification {
    private const val MAX_SIDE_BYTES = 4096
    private const val MAX_ARCHIVE = 32L * 1024 * 1024 * 1024
    private const val BLOCK = 64 * 1024
    private val sha256 = Regex("[a-fA-F0-9]{64}")
    private val project = Regex(
        """https://shop[.]zombieos[.]com(?::443)?/(project|projects[.]html)[?]v=([A-Za-z0-9_][A-Za-z0-9_.-]{0,254})%([0-9]{1,10}(?:[.][0-9]{1,10}){2,3})"""
    )
    private data class Sidecar(val sha: String, val route: String, val name: String, val version: String)

    @Throws(IOException::class)
    override fun verify(archive: File, signed: InputStream): String =
        verify(archive, signed) { url -> url.openConnection() as HttpsURLConnection }

    // Only the transport is substituted by host tests. The URL and checks stay identical.
    internal fun verify(archive: File, signed: InputStream, open: (URL) -> HttpsURLConnection): String =
        checking("Could not verify this package with the Z# Store.") {
            val (sha, route, name, version) = readSidecar(signed)
            if (savedDigest(archive) != sha) throw IOException("The package does not match its SHA-256.")
            val size = archive.length()
            // Never attach a process-wide cookie jar to a store request or share its response cookies.
            if (CookieHandler.getDefault() != null) throw IOException("Store verification requires a cookie-free connection.")
            val url = if (route == "projects.html") {
                // The public page is HTML. Resolve its slug against the store's official catalog.
                fetch(StoreCatalog.projectUrl(name), "application/json", open) { response ->
                    StoreCatalog.downloadUrl(response, name, version, sha, size)
                }
            } else {
                URL("https://shop.zombieos.com/project?v=${name}%25${version}")
            }
            val start = System.nanoTime()
            fetch(url, "application/octet-stream", open) { response ->
                val length = response.contentLengthLong
                if (length >= 0 && length != size) throw IOException("The Z# Store copy has a different size.")
                response.inputStream.use { remote ->
                    archive.inputStream().use { local -> compare(local, remote, size, sha, start) }
                }
            }
            sha
        }

    private fun <T> fetch(url: URL, accept: String, open: (URL) -> HttpsURLConnection,
                          read: (HttpsURLConnection) -> T): T {
        val connection = open(url)
        try {
            connection.instanceFollowRedirects = false
            connection.useCaches = false
            connection.connectTimeout = 10_000
            connection.readTimeout = 20_000
            connection.requestMethod = "GET"
            connection.setRequestProperty("Accept", accept)
            connection.setRequestProperty("Accept-Encoding", "identity")
            if (connection.responseCode != HttpURLConnection.HTTP_OK || connection.url.toString() != url.toString()) {
                throw IOException("The Z# Store did not return the requested release directly.")
            }
            if (connection.contentEncoding?.equals("identity", ignoreCase = true) == false ||
                connection.getHeaderField("Content-Range") != null) {
                throw IOException("The Z# Store returned an encoded or partial response.")
            }
            return read(connection)
        } finally {
            connection.disconnect()
        }
    }

    @Throws(IOException::class)
    override fun savedDigest(archive: File): String =
        checking("Could not verify the package.") { digestFile(archive) }

    private inline fun <T> checking(message: String, action: () -> T): T = try {
        action()
    } catch (timeout: SocketTimeoutException) {
        throw IOException("The Z# Store verification timed out. Please try again.", timeout)
    } catch (error: IOException) {
        if (error.javaClass == IOException::class.java && !error.message.isNullOrEmpty()) throw error
        throw IOException(message, error)
    } catch (error: Exception) {
        throw IOException(message, error)
    }

    private fun readSidecar(input: InputStream): Sidecar {
        val bytes = ByteArray(MAX_SIDE_BYTES + 1)
        var count = 0
        while (count < bytes.size) {
            val n = input.read(bytes, count, bytes.size - count)
            if (n < 0) break
            if (n == 0) throw IOException("Could not read the SIGNED file.")
            count += n
        }
        if (count > MAX_SIDE_BYTES) throw IOException("The SIGNED file exceeds 4 KiB.")
        val lines = String(bytes, 0, count, Charsets.UTF_8).removePrefix("\uFEFF")
            .replace("\r\n", "\n").removeSuffix("\n").split('\n')
        val sha = lines.singleOrNull { it.startsWith("SHA=") }?.substring(4)
        val target = lines.singleOrNull { it.startsWith("URL=") }?.substring(4)
        if (lines.size != 2 || sha == null || !sha256.matches(sha) || target == null) {
            throw IOException("Expected two lines in SIGNED, SHA=<64 hexadecimal digits> and URL=<store link>.")
        }
        val match = project.matchEntire(target) ?: throw IOException("Invalid Z# Store package URL in SIGNED.")
        val (route, name, version) = match.destructured
        if (version.split('.').any { it.toLong() > 0xffffffffL }) throw IOException("Invalid package version in SIGNED.")
        return Sidecar(sha.lowercase(Locale.ROOT), route, name, version)
    }

    private fun digestFile(archive: File): String {
        val size = archive.length()
        if (!archive.isFile || size !in 1..MAX_ARCHIVE) throw IOException("Missing, empty or oversized package.")
        val digest = MessageDigest.getInstance("SHA-256")
        archive.inputStream().use { file ->
            val buffer = ByteArray(BLOCK)
            var remaining = size
            while (remaining > 0) {
                val n = file.read(buffer, 0, minOf(remaining, BLOCK.toLong()).toInt())
                if (n <= 0) throw IOException("The local package is incomplete.")
                digest.update(buffer, 0, n)
                remaining -= n
            }
            if (file.read() != -1) throw IOException("The local package changed during verification.")
        }
        return digest.digest().joinToString("") { "%02x".format(Locale.ROOT, it) }
    }

    private fun matches(digest: MessageDigest, sha: String): Boolean {
        val expected = ByteArray(32) { i -> sha.substring(i * 2, i * 2 + 2).toInt(16).toByte() }
        return MessageDigest.isEqual(expected, digest.digest())
    }

    private fun compare(local: InputStream, remote: InputStream, size: Long, sha: String, start: Long) {
        val digest = MessageDigest.getInstance("SHA-256")
        val a = ByteArray(BLOCK)
        val b = ByteArray(BLOCK)
        var remaining = size
        val limit = TimeUnit.MINUTES.toNanos(15)
        fun checkDeadline() {
            if (System.nanoTime() - start > limit) throw SocketTimeoutException()
            if (Thread.currentThread().isInterrupted) throw IOException("Store verification cancelled.")
        }
        while (remaining > 0) {
            val length = minOf(remaining, BLOCK.toLong()).toInt()
            var offset = 0
            while (offset < length) {
                checkDeadline()
                val n = remote.read(b, offset, length - offset)
                if (n <= 0) throw IOException("The Z# Store copy is incomplete.")
                offset += n
            }
            offset = 0
            while (offset < length) {
                val n = local.read(a, offset, length - offset)
                if (n <= 0) throw IOException("The local package changed during verification.")
                offset += n
            }
            // Both tails on the final partial block still contain matching bytes from the prior block.
            if (!a.contentEquals(b)) throw IOException("The package differs from the Z# Store copy.")
            digest.update(b, 0, length)
            remaining -= length
        }
        checkDeadline()
        if (remote.read() != -1 || local.read() != -1 || !matches(digest, sha)) {
            throw IOException("The Z# Store copy does not match this package.")
        }
        checkDeadline()
    }
}
