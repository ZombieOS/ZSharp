package com.zombieos.zsharp.mobile

import android.util.JsonReader
import android.util.JsonToken
import java.io.FilterInputStream
import java.io.IOException
import java.io.InputStream
import java.io.InputStreamReader
import java.net.SocketTimeoutException
import java.net.URL
import java.util.concurrent.TimeUnit
import javax.net.ssl.HttpsURLConnection

/** The public project page loads its current release from the ZOS Store API. */
internal object StoreCatalog {
    private const val API = "https://zos-store-api.zos-store-api.workers.dev/"
    private const val MAX_BYTES = 8 * 1024 * 1024
    private val releaseId = Regex("[a-fA-F0-9]{8}-(?:[a-fA-F0-9]{4}-){3}[a-fA-F0-9]{12}")

    fun projectUrl(name: String) = URL("${API}?action=public-project&id=$name")

    fun downloadUrl(response: HttpsURLConnection, name: String, version: String, sha: String, size: Long): URL {
        if (response.contentLengthLong > MAX_BYTES) throw IOException("Store listing is too large.")
        val fields = mutableMapOf<String, String>()
        var ok = false
        var android = false
        response.inputStream.use { stream ->
            val reader = InputStreamReader(LimitedStream(stream), Charsets.UTF_8.newDecoder())
            JsonReader(reader).use { json ->
                json.isLenient = false
                json.fields { key ->
                    when (key) {
                        "ok" -> ok = json.peek() == JsonToken.BOOLEAN && json.nextBoolean()
                        "data" -> json.fields { field ->
                            when (field) {
                                "id", "version", "status", "sha256", "downloadUrl", "releaseId" ->
                                    fields[field] = json.text()
                                "fileSize" -> {
                                    if (json.peek() != JsonToken.NUMBER) invalid()
                                    fields[field] = json.nextString()
                                }
                                "supportedPlatforms" -> {
                                    json.beginArray()
                                    while (json.hasNext()) {
                                        if (json.text().equals("Android", ignoreCase = true)) android = true
                                    }
                                    json.endArray()
                                }
                                else -> json.skipValue()
                            }
                        }
                        else -> json.skipValue()
                    }
                }
                if (!ok || json.peek() != JsonToken.END_DOCUMENT) invalid()
            }
        }
        if (fields["status"] != "published" || fields["id"] != name || fields["version"] != version) {
            throw IOException("This version is not the published Z# Store release.")
        }
        if (!sha.equals(fields["sha256"], ignoreCase = true) || fields["fileSize"] != size.toString()) {
            throw IOException("The package does not match the published release.")
        }
        if (!android) throw IOException("This Z# Store release does not list Android as a supported platform.")
        val release = fields["releaseId"] ?: invalid()
        if (!releaseId.matches(release)) invalid()
        // Reconstruct the specific release URL. Never follow an arbitrary link from a listing.
        val download = "${API}?action=download&project=$name&release=$release"
        if (fields["downloadUrl"] != download) invalid()
        return URL(download)
    }

    private fun invalid(): Nothing = throw IOException("Invalid release details from the Z# Store.")

    private fun JsonReader.text(): String {
        if (peek() != JsonToken.STRING) invalid()
        return nextString()
    }

    private inline fun JsonReader.fields(read: (String) -> Unit) {
        val keys = HashSet<String>()
        beginObject()
        while (hasNext()) {
            val key = nextName()
            if (!keys.add(key) || keys.size > 128) invalid()
            read(key)
        }
        endObject()
    }

    // Listings can include embedded screenshots. Skip them while streaming, even on chunked responses.
    private class LimitedStream(source: InputStream) : FilterInputStream(source) {
        private val start = System.nanoTime()
        private var remaining = MAX_BYTES

        override fun read(bytes: ByteArray, offset: Int, length: Int): Int {
            if (System.nanoTime() - start > TimeUnit.SECONDS.toNanos(40)) throw SocketTimeoutException()
            val n = super.read(bytes, offset, minOf(length, remaining + 1))
            if (n > remaining) throw IOException("Store listing is too large.")
            if (n > 0) remaining -= n
            return n
        }

        override fun read(): Int {
            val one = ByteArray(1)
            return if (read(one, 0, 1) < 0) -1 else one[0].toInt() and 255
        }
    }
}
