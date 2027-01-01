package com.zombieos.zsharp.mobile

import android.util.JsonReader
import android.util.JsonToken
import java.io.ByteArrayInputStream
import java.io.ByteArrayOutputStream
import java.io.IOException
import java.io.InputStreamReader
import java.net.HttpURLConnection
import java.net.URL
import java.nio.charset.CodingErrorAction
import java.nio.file.Files
import java.nio.file.Path
import java.nio.file.StandardCopyOption
import java.security.MessageDigest
import java.security.NoSuchAlgorithmException
import java.util.concurrent.TimeUnit

/** Reads the release feed over HTTPS and stages a digest-checked APK. */
internal class PlayerUpdate private constructor(
    @JvmField val packageName: String,
    @JvmField val versionCode: Long,
    @JvmField val versionName: String,
    private val url: URL,
    private val sha256: ByteArray,
    private val size: Long
) {
    @Throws(IOException::class)
    fun download(targetDirectory: Path): Path {
        Files.createDirectories(targetDirectory)
        val partial = Files.createTempFile(targetDirectory, "update-", ".part")
        try {
            val ready = partial.resolveSibling(partial.fileName.toString().removeSuffix(".part") + ".apk")
            downloadTo(partial)
            return Files.move(partial, ready, StandardCopyOption.ATOMIC_MOVE)
        } finally {
            Files.deleteIfExists(partial)
        }
    }

    private fun downloadTo(partial: Path) {
        val started = System.nanoTime()
        val connection = open(url, "application/vnd.android.package-archive")
        try {
            val responseLength = connection.contentLengthLong
            if (responseLength >= 0 && responseLength != size) {
                throw IOException("The player update size does not match the feed.")
            }
            val digest = try {
                MessageDigest.getInstance("SHA-256")
            } catch (ex: NoSuchAlgorithmException) {
                throw IllegalStateException("SHA-256 is unavailable", ex)
            }
            val buffer = ByteArray(64 * 1024)
            var remaining = size
            connection.inputStream.use { input ->
                Files.newOutputStream(partial).use { output ->
                    while (remaining > 0) {
                        val count = input.read(buffer, 0, minOf(remaining, buffer.size.toLong()).toInt())
                        checkTimeLimit(started, 300)
                        if (count < 0) throw IOException("The player update download was incomplete.")
                        output.write(buffer, 0, count)
                        digest.update(buffer, 0, count)
                        remaining -= count
                    }
                    if (input.read() != -1) throw IOException("The player update exceeds its listed size.")
                }
            }
            if (!MessageDigest.isEqual(sha256, digest.digest())) {
                throw IOException("The player update failed its SHA-256 check.")
            }
        } finally {
            connection.disconnect()
        }
    }

    companion object {
        const val PHONE = "com.zombieos.zsharp.player"
        const val VR = "com.zombieos.zsharp.vrplayer"

        private const val ORIGIN = "https://downloads.zsharp.zombieos.com/"
        private const val MANIFEST = "android/players.json"
        private const val MAX_MANIFEST_BYTES = 32 * 1024
        private const val MAX_APK_BYTES = 128L * 1024 * 1024
        private val DIGEST = Regex("[0-9a-f]{64}")
        private val INTEGER = Regex("0|[1-9][0-9]*")

        // The installed player always uses ORIGIN. Inject an origin for local tests.
        @JvmStatic
        @JvmOverloads
        @Throws(IOException::class)
        fun check(packageName: String, installedVersionCode: Long, origin: URL = URL(ORIGIN)): PlayerUpdate? {
            apkName(packageName)
            if (installedVersionCode < 1) throw IOException("Invalid installed player version.")
            val started = System.nanoTime()
            val connection = open(URL(origin, MANIFEST), "application/json")
            try {
                connection.inputStream.use { input ->
                    if (connection.contentLengthLong > MAX_MANIFEST_BYTES) {
                        throw IOException("The player update feed is too large.")
                    }
                    val body = ByteArrayOutputStream()
                    val buffer = ByteArray(4096)
                    while (true) {
                        val count = input.read(buffer)
                        if (count < 0) break
                        checkTimeLimit(started, 20)
                        if (count > MAX_MANIFEST_BYTES - body.size()) {
                            throw IOException("The player update feed is too large.")
                        }
                        body.write(buffer, 0, count)
                    }
                    return parse(body.toByteArray(), packageName, origin)?.takeIf {
                        it.versionCode > installedVersionCode
                    }
                }
            } finally {
                connection.disconnect()
            }
        }

        private fun open(url: URL, accept: String): HttpURLConnection {
            val connection = url.openConnection() as HttpURLConnection
            connection.connectTimeout = 8_000
            connection.readTimeout = 12_000
            connection.useCaches = false
            connection.instanceFollowRedirects = false
            connection.setRequestProperty("Accept", accept)
            connection.setRequestProperty("Accept-Encoding", "identity")
            var ok = false
            try {
                val status = connection.responseCode
                if (status != HttpURLConnection.HTTP_OK) {
                    throw IOException("The player update server returned HTTP $status.")
                }
                val encoding = connection.contentEncoding
                if (encoding != null && !encoding.equals("identity", ignoreCase = true)) {
                    throw IOException("The player update server used an unsupported encoding.")
                }
                ok = true
                return connection
            } finally {
                if (!ok) connection.disconnect()
            }
        }

        private fun parse(bytes: ByteArray, selected: String, origin: URL): PlayerUpdate? {
            val decoder = Charsets.UTF_8.newDecoder().onMalformedInput(CodingErrorAction.REPORT)
                .onUnmappableCharacter(CodingErrorAction.REPORT)
            try {
                JsonReader(InputStreamReader(ByteArrayInputStream(bytes), decoder)).use { json ->
                    json.isLenient = false
                    var update: PlayerUpdate? = null
                    val keys = json.readFields { key ->
                        when (key) {
                            "schema" -> if (json.number() != 1L) throw IOException("Unsupported player update schema.")
                            "players" -> json.readFields { player ->
                                val candidate = parsePlayer(json, player, apkName(player), origin)
                                if (selected == player) update = candidate
                            }
                            else -> throw IOException("Unknown player update feed field.")
                        }
                    }
                    if ("schema" !in keys || "players" !in keys || json.peek() != JsonToken.END_DOCUMENT) {
                        throw IOException("Invalid player update feed.")
                    }
                    return update
                }
            } catch (ex: IllegalStateException) {
                throw IOException("Invalid player update feed.", ex)
            } catch (ex: NumberFormatException) {
                throw IOException("Invalid player update feed.", ex)
            }
        }

        private fun parsePlayer(json: JsonReader, packageName: String, apkName: String, origin: URL): PlayerUpdate {
            var code = 0L
            var size = 0L
            var name = ""
            var url = ""
            var sha = ""
            json.readFields { key ->
                when (key) {
                    "versionCode" -> code = json.number()
                    "versionName" -> name = json.text()
                    "url" -> url = json.text()
                    "sha256" -> sha = json.text()
                    "size" -> size = json.number()
                    else -> throw IOException("Unknown player release field.")
                }
            }
            if (code !in 1L..Int.MAX_VALUE.toLong() || size !in 1L..MAX_APK_BYTES ||
                !validVersionName(name) || !DIGEST.matches(sha)
            ) {
                throw IOException("Invalid player release fields.")
            }
            val expected = URL(origin, "android/releases/$code/$apkName")
            if (expected.toExternalForm() != url) {
                throw IOException("The player release URL does not match its official path.")
            }
            val expectedDigest = ByteArray(32) { i -> sha.substring(i * 2, i * 2 + 2).toInt(16).toByte() }
            return PlayerUpdate(packageName, code, name, expected, expectedDigest, size)
        }

        private fun validVersionName(name: String): Boolean =
            name.length <= 128 && name.any { it > ' ' } &&
                name.none { it.isISOControl() || it.category == CharCategory.FORMAT }

        private inline fun JsonReader.readFields(read: (String) -> Unit): Set<String> {
            val keys = HashSet<String>()
            beginObject()
            while (hasNext()) {
                val key = nextName()
                if (!keys.add(key)) throw IOException("Duplicate player update field.")
                read(key)
            }
            endObject()
            return keys
        }

        private fun JsonReader.number(): Long {
            if (peek() != JsonToken.NUMBER) throw IOException("Expected a player update number.")
            val value = nextString()
            if (!INTEGER.matches(value)) throw IOException("Expected a nonnegative integer.")
            return value.toLong()
        }

        private fun JsonReader.text(): String {
            if (peek() != JsonToken.STRING) throw IOException("Expected player update text.")
            return nextString()
        }

        private fun apkName(packageName: String): String = when (packageName) {
            PHONE -> "ZSharp-Android-Player.apk"
            VR -> "ZSharp-Standalone-VR-Player.apk"
            else -> throw IOException("Unknown player package.")
        }

        private fun checkTimeLimit(started: Long, seconds: Long) {
            if (System.nanoTime() - started > TimeUnit.SECONDS.toNanos(seconds)) {
                throw IOException("The player update request timed out.")
            }
        }
    }
}
