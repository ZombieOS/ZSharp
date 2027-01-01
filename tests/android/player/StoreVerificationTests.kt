package com.zombieos.zsharp.mobile

import java.io.ByteArrayInputStream
import java.io.IOException
import java.io.InputStream
import java.net.CookieHandler
import java.net.CookieManager
import java.net.SocketTimeoutException
import java.net.URL
import java.nio.file.Files
import java.security.MessageDigest
import java.security.cert.Certificate
import javax.net.ssl.HttpsURLConnection

object StoreVerificationTests {
    internal fun localStore(data: ByteArray) = object : PackageVerification by StoreVerification {
        override fun verify(archive: java.io.File, signed: InputStream): String =
            StoreVerification.verify(archive, signed) { Copy(it, data) }
    }

    private const val BASE = "https://shop.zombieos.com/project?v="
    private const val TARGET = "MyPackage%1.0.0.0"

    // No live store calls. Exercise both the HTTP checks and arbitrarily fragmented response streams.
    private class Copy(url: URL, private val data: ByteArray) : HttpsURLConnection(url) {
        var status = 200
        var length = data.size.toLong()
        var encoding: String? = null
        var range: String? = null
        var stopped = false
        var closed = false
        var timeout = false
        var requestedBody = false
        override fun connect() = Unit
        override fun disconnect() { stopped = true }
        override fun usingProxy() = false
        override fun getCipherSuite() = "test"
        override fun getLocalCertificates(): Array<Certificate>? = null
        override fun getServerCertificates(): Array<Certificate> = emptyArray()
        override fun getHeaderField(name: String?) = if (name == "Content-Range") range else null
        override fun getContentLengthLong() = length
        override fun getContentEncoding() = encoding
        override fun getResponseCode(): Int {
            check(!instanceFollowRedirects && !useCaches && requestMethod == "GET")
            check(connectTimeout > 0 && readTimeout > 0 && getRequestProperty("Accept-Encoding") == "identity")
            check(getRequestProperty("Cookie") == null && getRequestProperty("Authorization") == null)
            return status
        }

        override fun getInputStream(): InputStream {
            requestedBody = true
            return object : ByteArrayInputStream(data) {
                override fun read(b: ByteArray, off: Int, len: Int): Int {
                    if (timeout) throw SocketTimeoutException()
                    return super.read(b, off, minOf(len, 257))
                }
                override fun close() { closed = true }
            }
        }
    }

    private inline fun rejects(block: () -> Unit) {
        try {
            block()
            error("Expected verification failure")
        } catch (error: IOException) {
            check(!error.message.isNullOrBlank())
        }
    }

    private fun testCatalog(archive: java.io.File, bytes: ByteArray, sha: String) {
        val api = "https://zos-store-api.zos-store-api.workers.dev/"
        val lookup = "${api}?action=public-project&id=MyPackage"
        val release = "11c7769e-4871-492c-8de1-d81605b805cb"
        val download = "${api}?action=download&project=MyPackage&release=$release"
        val published = """
            {"ok":true,"data":{
              "id":"MyPackage","status":"published","version":"0.0.1",
              "sha256":"$sha","fileSize":${bytes.size},"supportedPlatforms":["Android"],
              "releaseId":"$release","downloadUrl":"$download"
            }}
        """.trimIndent()

        fun runCheck(
            json: String = published, version: String = "0.0.1", catalogStatus: Int = 200,
            expectDownload: Boolean = false, downloadStatus: Int = 200, body: ByteArray = bytes
        ): String {
            val signed = "SHA=$sha\nURL=https://shop.zombieos.com/projects.html?v=MyPackage%$version\n"
            val catalog = Copy(URL(lookup), json.toByteArray()).apply { status = catalogStatus }
            val binary = Copy(URL(download), body).apply { status = downloadStatus }
            var calls = 0
            try {
                return StoreVerification.verify(archive, signed.byteInputStream()) { requested ->
                    val response = when (calls++) {
                        0 -> catalog
                        1 -> binary
                        else -> throw AssertionError("Unexpected extra request")
                    }
                    if (requested.toExternalForm() != response.url.toExternalForm()) {
                        throw AssertionError("Unexpected catalog or download URL")
                    }
                    response
                }
            } finally {
                check(calls == if (expectDownload) 2 else 1)
                check(catalog.stopped && (!catalog.requestedBody || catalog.closed))
                if (expectDownload) check(binary.stopped && (!binary.requestedBody || binary.closed))
            }
        }
        check(runCheck(expectDownload = true) == sha)
        check(runCheck(published.replace("0.0.1", "1.2.3.4"), "1.2.3.4", expectDownload = true) == sha)
        for (invalid in listOf(
            "<html>Not a project</html>", published.replace("true", "false"),
            published.replace("published", "draft"), published.replace("MyPackage", "OtherPackage"),
            published.replace("Android", "Windows"), published.replace("0.0.1", "0.0.2"),
            published.replace(sha, "0".repeat(64)), published.replace(bytes.size.toString(), "1"),
            published.replace(release, "invalid"), published.replace(download, download.dropLast(1) + "c"),
            published.replace(api, "https://example.invalid/"), published.replace(download, "$download&extra=1")
        )) rejects { runCheck(invalid) }
        rejects { runCheck(catalogStatus = 302) }
        rejects { runCheck(expectDownload = true, downloadStatus = 302) }
        rejects { runCheck(expectDownload = true, body = bytes.copyOf().apply { this[0]++ }) }
        println("PASS: Android catalog metadata, version, approved download URL and verified content")
    }

    @JvmStatic
    fun main(args: Array<String>) {
        check(isVerificationFile("SIGNED"))
        check(isVerificationFile("SIGNED.bin"))
        for (name in listOf(null, "", "signed.bin", "SIGNED.bin.bin", "SIGNED.txt", "game.bin", "SIGNED.bin ")) {
            check(!isVerificationFile(name)) { "Unexpected verification filename: $name" }
        }
        println("PASS: Android picker accepts only SIGNED and SIGNED.bin as verification files")
        val bytes = ByteArray(2 * 65536 + 13) { (it * 43).toByte() }
        val sha = MessageDigest.getInstance("SHA-256").digest(bytes).joinToString("") { "%02x".format(it) }
        val archive = Files.createTempFile("zsharp-store-", ".zgame").toFile()
        val sidecar = "SHA=$sha\nURL=$BASE$TARGET\n"
        val url = URL(BASE + "MyPackage%251.0.0.0")
        fun verify(response: Copy, descriptor: String = sidecar): String {
            try {
                return StoreVerification.verify(archive, descriptor.byteInputStream()) {
                    check(it.toExternalForm() == url.toExternalForm())
                    response
                }
            } finally {
                check(response.stopped && (!response.requestedBody || response.closed))
            }
        }
        fun offlineReject(descriptor: String) {
            rejects {
                StoreVerification.verify(archive, descriptor.byteInputStream()) {
                    throw AssertionError("Local failure should precede network access")
                }
            }
        }
        try {
            archive.writeBytes(bytes)
            check(packageVerification === StoreVerification)
            check(verify(Copy(url, bytes)) == sha)
            check(StoreVerification.verify(archive, "SHA=$sha\nURL=${BASE}MyPackage%0.0.1\n".byteInputStream()) {
                check(it.toExternalForm() == "${BASE}MyPackage%250.0.1")
                Copy(it, bytes)
            } == sha)
            if ("--catalog" in args) testCatalog(archive, bytes, sha)
            check(verify(Copy(url, bytes).apply { length = -1 }, "\uFEFFURL=$BASE$TARGET\r\nSHA=${sha.uppercase()}") == sha)
            val major251 = URL(BASE + "MyPackage%25251.0.0.0")
            check(StoreVerification.verify(archive, sidecar.replace("%1.", "%251.").byteInputStream()) {
                check(it.toExternalForm() == major251.toExternalForm())
                Copy(it, bytes)
            } == sha)
            check(verify(Copy(url, bytes), sidecar.replace(".com/", ".com:443/")) == sha)
            check(StoreVerification.savedDigest(archive) == sha)
            for (bad in listOf(
                "", "SHA=$sha", "URL=$BASE$TARGET", sidecar + "SHA=$sha", sidecar + "URL=$BASE$TARGET",
                sidecar + "unexpected", sidecar.replace(sha, "0".repeat(64)), sidecar.replace(sha, sha.drop(1)),
                sidecar.replace(sha, "X".repeat(64)), sidecar + " ".repeat(4096), sidecar + "\u0000"
            )) offlineReject(bad)
            for (invalid in listOf(
                "http://shop.zombieos.com/project?v=$TARGET", "https://shop.zombieos.com.example/project?v=$TARGET",
                "https://other@shop.zombieos.com/project?v=$TARGET", "https://shop.zombieos.com:8443/project?v=$TARGET",
                "https://shop.zombieos.com/other?v=$TARGET", "$BASE$TARGET#more", "$BASE$TARGET&next=1",
                "$BASE../pkg%1.0.0.0", "$BASE%1.2.3.4", "${BASE}x%1.2", "${BASE}x%1.2.3.4.5",
                "${BASE}x%1.2.3.4294967296", "${BASE}x%1.2.4294967296",
                "${BASE}x%1.2.3.4%20", "${BASE}x%1.2.3.4\rURL=x", "$BASE$TARGET "
            )) offlineReject("SHA=$sha\nURL=$invalid")
            val original = CookieHandler.getDefault()
            try {
                CookieHandler.setDefault(CookieManager())
                offlineReject(sidecar)
            } finally {
                CookieHandler.setDefault(original)
            }
            for (code in listOf(206, 301, 302, 307, 308, 401, 404, 500)) {
                val error = Copy(url, bytes).apply { status = code }
                rejects { verify(error) }
                check(!error.requestedBody)
            }
            rejects { verify(Copy(url, bytes).apply { range = "bytes 0-1/2" }) }
            rejects { verify(Copy(url, bytes).apply { encoding = "gzip" }) }
            rejects { verify(Copy(url, bytes).apply { length++ }) }
            rejects { verify(Copy(url, bytes).apply { timeout = true }) }
            rejects { verify(Copy(url, bytes.copyOf(bytes.size - 1)).apply { length = -1 }) }
            rejects { verify(Copy(url, bytes + 0).apply { length = -1 }) }
            val changed = bytes.copyOf().apply { this[lastIndex]++ }
            rejects { verify(Copy(url, changed)) }
            rejects {
                StoreVerification.verify(archive, sidecar.byteInputStream()) {
                    archive.writeBytes(changed)
                    Copy(it, changed)
                }
            }
            offlineReject(sidecar)
            check(StoreVerification.savedDigest(archive) != sha)
            archive.writeBytes(byteArrayOf())
            offlineReject(sidecar)
            println("PASS: SIGNED parsing, local SHA, official URL, HTTPS controls, exact bytes and offline recheck")
        } finally {
            Files.deleteIfExists(archive.toPath())
        }
    }
}
