package com.zombieos.zsharp.mobile

import android.app.Activity
import android.app.AlertDialog
import android.app.Application
import android.content.ActivityNotFoundException
import android.content.ClipData
import android.content.ComponentName
import android.content.Intent
import android.content.pm.PackageInfo
import android.content.pm.PackageManager
import android.content.pm.Signature
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.provider.Settings
import android.util.Log
import android.widget.Button
import android.widget.LinearLayout
import java.io.IOException
import java.nio.file.Files
import java.nio.file.Path
import java.nio.file.StandardCopyOption
import java.util.UUID
import java.util.concurrent.TimeUnit
import kotlin.concurrent.thread

internal val packageVerification: PackageVerification? = null

internal class PlayerUpdates private constructor(private val activity: Activity) :
    Application.ActivityLifecycleCallbacks {

    companion object {
        const val OFFER_SHORTCUT_ON_IMPORT = true
        private const val TAG = "ZSharpUpdates"
        private const val CHECK = "Check for updates"
        private const val INSTALL = "Install downloaded update"

        @JvmStatic
        fun attach(activity: Activity, layout: LinearLayout, checkOnStart: Boolean) {
            if (!UpdateApkProvider.isEnabled(activity)) return
            val flow = PlayerUpdates(activity)
            layout.addView(flow.button)
            activity.application.registerActivityLifecycleCallbacks(flow)
            if (checkOnStart) flow.check(false)
        }

        @Suppress("DEPRECATION")
        private fun versionCode(info: PackageInfo): Long =
            if (Build.VERSION.SDK_INT >= 28) info.longVersionCode else Integer.toUnsignedLong(info.versionCode)

        @Suppress("DEPRECATION")
        private fun signers(info: PackageInfo): Array<Signature>? =
            if (Build.VERSION.SDK_INT >= 28) info.signingInfo?.apkContentsSigners else info.signatures

        private fun discard(file: Path?) {
            if (file == null) return
            try {
                Files.deleteIfExists(file)
            } catch (error: IOException) {
                Log.d(TAG, "Could not remove temporary update", error)
            }
        }
    }

    private var resumed = false
    private var working = false
    private var waitingForSettings = false
    private var offer: PlayerUpdate? = null
    private var notice: String? = null
    private var readyFile: Path? = null
    private val button = Button(activity).apply {
        text = CHECK
        setOnClickListener {
            val file = readyFile
            if (file != null && Files.isRegularFile(file)) requestInstall() else check(true)
        }
    }

    private fun usable(): Boolean = !activity.isFinishing && !activity.isDestroyed

    private fun setWorking(active: Boolean, label: String) {
        working = active
        button.isEnabled = !active
        button.text = label
    }

    private fun check(manual: Boolean) {
        if (working) return
        setWorking(true, "Checking for updates…")
        thread(name = "zsharp-update-check") {
            var update: PlayerUpdate? = null
            var message: String? = null
            try {
                val installed = activity.packageManager.getPackageInfo(activity.packageName, 0)
                update = PlayerUpdate.check(activity.packageName, versionCode(installed))
                if (update == null && manual) message = "Your Z# Player is up to date."
            } catch (error: Exception) {
                if (error !is IOException && error !is PackageManager.NameNotFoundException &&
                    error !is SecurityException
                ) throw error
                if (manual) message = "Could not check for updates. Check your connection and try again."
                Log.d(TAG, "Update check unavailable", error)
            }
            activity.runOnUiThread {
                if (!usable()) return@runOnUiThread
                offer = update
                notice = message
                setWorking(false, CHECK)
                present()
            }
        }
    }

    private fun present() {
        if (!usable() || !resumed) return
        val update = offer
        if (update != null) {
            offer = null
            AlertDialog.Builder(activity).setTitle("Z# Player update available")
                .setMessage("Version " + update.versionName + " is ready to download.")
                .setNegativeButton("Later", null)
                .setPositiveButton("Download update") { _, _ -> download(update) }
                .show()
        } else {
            val message = notice ?: return
            notice = null
            AlertDialog.Builder(activity).setTitle("Z# Player updates")
                .setMessage(message).setPositiveButton(android.R.string.ok, null).show()
        }
    }

    private fun download(update: PlayerUpdate) {
        if (working) return
        setWorking(true, "Downloading update…")
        thread(name = "zsharp-update-download") {
            var downloaded: Path? = null
            try {
                val directory = UpdateApkProvider.directory(activity)
                Files.createDirectories(directory)
                pruneOldFiles(directory)
                downloaded = update.download(directory)
                validateApk(update, downloaded)
                val verified = directory.resolve("install-" + UUID.randomUUID() + ".apk")
                Files.move(downloaded, verified, StandardCopyOption.ATOMIC_MOVE)
                activity.runOnUiThread {
                    if (!usable()) {
                        discard(verified)
                        return@runOnUiThread
                    }
                    discard(readyFile)
                    readyFile = verified
                    setWorking(false, INSTALL)
                    if (resumed) requestInstall()
                }
            } catch (error: Exception) {
                if (error !is IOException && error !is PackageManager.NameNotFoundException &&
                    error !is SecurityException
                ) throw error
                discard(downloaded)
                Log.w(TAG, "Update could not be downloaded or verified", error)
                activity.runOnUiThread {
                    if (!usable()) return@runOnUiThread
                    notice = "The update could not be downloaded or verified. Check your connection and try again."
                    setWorking(false, CHECK)
                    present()
                }
            }
        }
    }

    @Suppress("DEPRECATION")
    private fun validateApk(update: PlayerUpdate, downloaded: Path) {
        val packages = activity.packageManager
        val flags = if (Build.VERSION.SDK_INT >= 28) {
            PackageManager.GET_SIGNING_CERTIFICATES
        } else {
            PackageManager.GET_SIGNATURES
        }
        val installed = packages.getPackageInfo(activity.packageName, flags)
        val archive = packages.getPackageArchiveInfo(downloaded.toString(), flags)
        if (archive == null || activity.packageName != update.packageName ||
            update.packageName != archive.packageName || versionCode(archive) != update.versionCode ||
            versionCode(archive) <= versionCode(installed) || update.versionName != archive.versionName
        ) {
            throw IOException("Update APK identity or version does not match")
        }
        val expected = signers(installed)
        val actual = signers(archive)
        if (expected.isNullOrEmpty() || actual == null ||
            expected.size != actual.size || expected.toSet() != actual.toSet()
        ) {
            throw IOException("Update APK signer does not match the installed player")
        }
    }

    @Suppress("DEPRECATION")
    private fun requestInstall() {
        val verified = readyFile ?: return
        if (!resumed || !usable()) return
        if (!Files.isRegularFile(verified)) {
            readyFile = null
            setWorking(false, CHECK)
            notice = "The downloaded APK is no longer available. Check for updates again."
            present()
            return
        }
        val uri = UpdateApkProvider.uriFor(activity, verified)
        var installer = Intent(Intent.ACTION_INSTALL_PACKAGE, uri)
        if (!chooseSystemInstaller(installer)) {
            installer = Intent(Intent.ACTION_VIEW).setDataAndType(uri, UpdateApkProvider.APK_MIME)
            if (!chooseSystemInstaller(installer)) {
                unavailableInstaller()
                return
            }
        }
        if (activity.packageManager.canRequestPackageInstalls()) {
            openInstaller(installer, uri)
            return
        }
        AlertDialog.Builder(activity).setTitle("Android installation permission")
            .setMessage("Allow installs from Z# Player in Android settings, then return here to continue.")
            .setNegativeButton("Later", null)
            .setPositiveButton("Open Android settings") { _, _ ->
                val settings = Intent(
                    Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES,
                    Uri.fromParts("package", activity.packageName, null)
                )
                try {
                    waitingForSettings = true
                    activity.startActivity(settings)
                } catch (error: RuntimeException) {
                    if (error !is ActivityNotFoundException && error !is SecurityException) throw error
                    waitingForSettings = false
                    unavailableInstaller()
                }
            }.show()
    }

    private fun openInstaller(installer: Intent, uri: Uri) {
        installer.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
        installer.clipData = ClipData.newRawUri("Verified Z# update", uri)
        try {
            activity.startActivity(installer)
            readyFile = null
            setWorking(false, CHECK)
        } catch (error: RuntimeException) {
            if (error !is ActivityNotFoundException && error !is SecurityException) throw error
            unavailableInstaller()
        }
    }

    private fun chooseSystemInstaller(intent: Intent): Boolean {
        val flags = PackageManager.MATCH_DEFAULT_ONLY or PackageManager.MATCH_SYSTEM_ONLY
        for (result in activity.packageManager.queryIntentActivities(intent, flags)) {
            val info = result.activityInfo ?: continue
            if (info.exported) {
                intent.component = ComponentName(info.packageName, info.name)
                return true
            }
        }
        return false
    }

    private fun unavailableInstaller() {
        if (!usable() || !resumed) return
        AlertDialog.Builder(activity).setTitle("Android installer unavailable")
            .setMessage("Save the verified APK and install it using your usual sideload method.")
            .setNegativeButton("Later", null)
            .setPositiveButton("Save APK") { _, _ -> saveVerifiedApk() }.show()
    }

    private fun saveVerifiedApk() {
        val verified = readyFile ?: return
        if (working) return
        setWorking(true, "Saving update…")
        thread(name = "zsharp-update-export") {
            var partial: Path? = null
            val message = try {
                val destination = activity.getExternalFilesDir("updates")?.toPath()
                    ?: throw IOException("External storage is unavailable")
                Files.createDirectories(destination)
                partial = Files.createTempFile(destination, "ZSharp-Player-Update-", ".part")
                val apk = partial.resolveSibling(partial.fileName.toString().removeSuffix(".part") + ".apk")
                Files.copy(verified, partial, StandardCopyOption.REPLACE_EXISTING)
                Files.move(partial, apk, StandardCopyOption.ATOMIC_MOVE)
                "Saved the verified APK to $apk."
            } catch (error: Exception) {
                if (error !is IOException && error !is SecurityException) throw error
                discard(partial)
                Log.w(TAG, "Could not save the verified APK", error)
                "Could not save the APK. Check that your device has enough space and try again."
            }
            activity.runOnUiThread {
                if (!usable()) return@runOnUiThread
                notice = message
                setWorking(false, INSTALL)
                present()
            }
        }
    }

    private fun pruneOldFiles(directory: Path) {
        val cutoff = System.currentTimeMillis() - TimeUnit.DAYS.toMillis(2)
        try {
            Files.newDirectoryStream(directory, "install-*.apk").use { files ->
                for (file in files) {
                    if (UpdateApkProvider.VERIFIED_NAME.matcher(file.fileName.toString()).matches() &&
                        Files.getLastModifiedTime(file).toMillis() < cutoff
                    ) discard(file)
                }
            }
        } catch (error: IOException) {
            Log.d(TAG, "Could not remove old updates", error)
        }
    }

    override fun onActivityCreated(target: Activity, state: Bundle?) = Unit
    override fun onActivityStarted(target: Activity) = Unit
    override fun onActivityStopped(target: Activity) = Unit
    override fun onActivitySaveInstanceState(target: Activity, state: Bundle) = Unit

    override fun onActivityResumed(target: Activity) {
        if (target !== activity) return
        resumed = true
        activity.window.decorView.post {
            if (!resumed || !usable()) return@post
            if (waitingForSettings) {
                waitingForSettings = false
                if (activity.packageManager.canRequestPackageInstalls()) requestInstall()
            }
            present()
        }
    }

    override fun onActivityPaused(target: Activity) {
        if (target === activity) resumed = false
    }

    override fun onActivityDestroyed(target: Activity) {
        if (target !== activity) return
        activity.application.unregisterActivityLifecycleCallbacks(this)
        discard(readyFile)
    }
}
