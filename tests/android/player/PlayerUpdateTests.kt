package com.zombieos.zsharp.mobile

import com.sun.net.httpserver.HttpExchange
import com.sun.net.httpserver.HttpServer
import java.io.IOException
import java.net.InetSocketAddress
import java.net.URL
import java.nio.file.Files
import java.nio.file.Path
import java.security.MessageDigest
import java.util.Locale
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicInteger
import java.util.concurrent.atomic.AtomicReference

object PlayerUpdateTests {
    private const val PHONE = "com.zombieos.zsharp.player"
    private const val VR = "com.zombieos.zsharp.vrplayer"
    private const val PHONE_PATH = "/android/releases/2/ZSharp-Android-Player.apk"
    private const val VR_PATH = "/android/releases/3/ZSharp-Standalone-VR-Player.apk"
    private val PHONE_APK = byteArrayOf(50, 42, -7, 1, 2)
    private val VR_APK = byteArrayOf(12, 35, 40, -5)

    @JvmStatic
    fun main(args: Array<String>) {
        val manifest = AtomicReference<ByteArray>()
        val phone = AtomicReference(PHONE_APK)
        val manifestStatus = AtomicInteger(200)
        val apkStatus = AtomicInteger(200)
        val chunked = AtomicBoolean()
        val redirectVisits = AtomicInteger()
        val server = HttpServer.create(InetSocketAddress("127.0.0.1", 0), 0)
        server.createContext("/android/players.json") { request ->
            respond(request, manifestStatus.get(), manifest.get(), false)
        }
        server.createContext(PHONE_PATH) { request ->
            respond(request, apkStatus.get(), phone.get(), chunked.get())
        }
        server.createContext(VR_PATH) { request -> respond(request, 200, VR_APK, true) }
        server.createContext("/redirected") { request ->
            redirectVisits.incrementAndGet()
            respond(request, 200, PHONE_APK, false)
        }
        val temp = Files.createTempDirectory("zsharp-player-update-test-")
        server.start()
        try {
            val origin = URL("http://127.0.0.1:${server.address.port}/")
            // The stable name sorts below the first beta (2.111.0.0). Both
            // player variants must compare Android version codes instead.
            val stableFeed = feed(
                release(origin, PHONE_PATH.replace("/2/", "/11/"), PHONE_APK, 11, "2.0.0.0"),
                release(origin, VR_PATH.replace("/3/", "/11/"), VR_APK, 11, "2.0.0.0")
            )
            manifest.set(stableFeed.toByteArray())
            for (player in listOf(PHONE, VR)) {
                for (betaCode in 7L..10L) {
                    val stable = checkNotNull(PlayerUpdate.check(player, betaCode, origin))
                    check(stable.versionCode == 11L && stable.versionName == "2.0.0.0" && stable.packageName == player)
                }
                check(PlayerUpdate.check(player, 11, origin) == null)
            }
            val phoneRelease = release(origin, PHONE_PATH, PHONE_APK, 2)
            val vrRelease = release(origin, VR_PATH, VR_APK, 3)
            val current = feed(phoneRelease, vrRelease)
            manifest.set(current.toByteArray())
            val phoneUpdate = checkNotNull(PlayerUpdate.check(PHONE, 1, origin))
            val vrUpdate = checkNotNull(PlayerUpdate.check(VR, 1, origin))
            check(phoneUpdate.versionCode == 2L && phoneUpdate.packageName == PHONE && phoneUpdate.versionName == "Gen 2.2")
            check(vrUpdate.versionCode == 3L && vrUpdate.packageName == VR)
            check(PlayerUpdate.check(PHONE, 2, origin) == null)
            check(PlayerUpdate.check(VR, 25, origin) == null)
            reject { PlayerUpdate.check("com.other.app", 1, origin) }
            reject { PlayerUpdate.check(PHONE, 0, origin) }
            val first = phoneUpdate.download(temp)
            val second = phoneUpdate.download(temp)
            val vrFile = vrUpdate.download(temp)
            check(first != second && Files.readAllBytes(first).contentEquals(PHONE_APK))
            check(Files.readAllBytes(vrFile).contentEquals(VR_APK))
            Files.delete(first)
            Files.delete(second)
            Files.delete(vrFile)

            phone.set(byteArrayOf(50, 42, -7, 1, 6))
            reject { phoneUpdate.download(temp) }
            requireEmpty(temp)
            phone.set(byteArrayOf(50, 42))
            reject { phoneUpdate.download(temp) }
            requireEmpty(temp)
            chunked.set(true)
            reject { phoneUpdate.download(temp) }
            requireEmpty(temp)
            phone.set(byteArrayOf(50, 42, -7, 1, 2, 99))
            reject { phoneUpdate.download(temp) }
            requireEmpty(temp)
            apkStatus.set(302)
            reject { phoneUpdate.download(temp) }
            requireEmpty(temp)
            manifestStatus.set(302)
            reject { PlayerUpdate.check(PHONE, 1, origin) }
            check(redirectVisits.get() == 0)
            manifestStatus.set(404)
            reject { PlayerUpdate.check(PHONE, 1, origin) }
            manifestStatus.set(200)

            for (bad in listOf(
                current.replace("\"schema\":1", "\"schema\":2"),
                current.replace("\"schema\":1", "\"schema\":1,\"schema\":1"),
                current.replace("\"schema\":1,", ""),
                current.replace("\"players\":", "\"unexpected\":"),
                current.replace("\"versionCode\":2", "\"versionCode\":\"2\""),
                current.replace("\"versionCode\":2", "\"versionCode\":2.0"),
                current.replace("\"versionCode\":2", "\"versionCode\":2147483648"),
                current.replace("\"versionCode\":2", "\"versionCode\":2,\"versionCode\":2"),
                current.replace("\"size\":5", "\"size\":2147483648"),
                current.replace("\"size\":5", "\"size\":0"),
                current.replace("\"versionName\":\"Gen 2.2\"", "\"versionName\":\"Bad\\u202E\""),
                current.replace("\"versionName\":\"Gen 2.2\"", "\"versionName\":\"\""),
                current.replace(PHONE_PATH, VR_PATH),
                current.replace(PHONE_PATH, "$PHONE_PATH?redirect"),
                current.replace(PHONE_PATH, "$PHONE_PATH#fragment"),
                current.replace(origin.toString().removeSuffix("/"), "http://127.0.0.1:1"),
                current.replace(digest(PHONE_APK), digest(PHONE_APK).uppercase(Locale.ROOT)),
                current + "{}",
                current.substring(1),
                current + " ".repeat(32 * 1024)
            )) {
                manifest.set(bad.toByteArray())
                reject { PlayerUpdate.check(PHONE, 1, origin) }
            }
            val invalidUtf8 = current.toByteArray()
            invalidUtf8[current.indexOf("Gen 2.2")] = 0xff.toByte()
            manifest.set(invalidUtf8)
            reject { PlayerUpdate.check(PHONE, 1, origin) }
            manifest.set("""{"schema":1,"players":{"$VR":$vrRelease}}""".toByteArray())
            check(PlayerUpdate.check(PHONE, 1, origin) == null)
            check(PlayerUpdate.check(VR, 1, origin) != null)
            println("PASS: Android player variant, version, exact URL, redirects, size, digest, and cleanup")
        } finally {
            server.stop(0)
            Files.newDirectoryStream(temp).use { paths -> for (path in paths) Files.deleteIfExists(path) }
            Files.deleteIfExists(temp)
        }
    }

    private fun respond(request: HttpExchange, status: Int, body: ByteArray, chunked: Boolean) {
        try {
            if (status == 302) request.responseHeaders.set("Location", "/redirected")
            request.sendResponseHeaders(status, if (chunked) 0L else body.size.toLong())
            request.responseBody.write(body)
        } finally {
            request.close()
        }
    }

    private fun feed(phone: String, vr: String): String =
        """{"schema":1,"players":{"$PHONE":$phone,"$VR":$vr}}"""

    private fun release(origin: URL, path: String, bytes: ByteArray, code: Int, name: String = "Gen 2.$code"): String =
        """{"versionCode":$code,"versionName":"$name","url":"${URL(origin, path)}","sha256":"${digest(bytes)}","size":${bytes.size}}"""

    private fun digest(bytes: ByteArray): String = MessageDigest.getInstance("SHA-256").digest(bytes)
        .joinToString("") { "%02x".format(Locale.ROOT, it.toInt() and 255) }

    private fun requireEmpty(path: Path) {
        Files.newDirectoryStream(path).use { files -> check(!files.iterator().hasNext()) }
    }

    private inline fun reject(attempt: () -> Unit) {
        try {
            attempt()
            throw AssertionError("Invalid update was accepted")
        } catch (_: IOException) {
            // Rejection is the expected outcome.
        }
    }
}
