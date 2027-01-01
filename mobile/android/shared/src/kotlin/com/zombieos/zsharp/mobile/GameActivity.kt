package com.zombieos.zsharp.mobile

import android.content.Intent
import dalvik.system.BaseDexClassLoader
import java.nio.file.Paths
import kotlin.concurrent.thread
import org.libsdl.app.SDLActivity

open class GameActivity : SDLActivity() {
    companion object {
        const val ROOT = "zsharp.packageRoot"
        const val ID = "zsharp.projectId"
        const val VERSION = "zsharp.packageVersion"
        const val KIND = "zsharp.packageKind"
        const val SOURCE = "zsharp.sourcePackage"
        const val ERROR = "zsharp.launchError"
        const val STAGING_PREFIX = "zpackage-"
    }

    override fun getLibraries(): Array<String> = arrayOf("SDL3", "zsharp_android_vm")

    override fun getMainSharedObject(): String =
        (classLoader as? BaseDexClassLoader)?.findLibrary("zsharp_android_vm")
            ?: super.getMainSharedObject()

    override fun getArguments(): Array<String> {
        val root = intent.getStringExtra(ROOT) ?: return emptyArray()
        val id = intent.getStringExtra(ID) ?: return emptyArray()
        val version = intent.getStringExtra(VERSION) ?: return emptyArray()
        val kind = intent.getIntExtra(KIND, 0)
        if (kind != PlayerPackage.APP && kind != PlayerPackage.GAME) return emptyArray()
        val arguments = arrayOf(root, id, version, kind.toString())
        return if (intent.getBooleanExtra(SOURCE, false)) arguments + "source" else arguments
    }

    // The SDL thread calls these methods through JNI.
    fun reportLaunchError(message: ByteArray) {
        setResult(RESULT_CANCELED, Intent().putExtra(ERROR, String(message, Charsets.UTF_8)))
    }

    fun reportLaunchSuccess() {
        setResult(RESULT_OK)
    }

    @Suppress("OVERRIDE_DEPRECATION")
    override fun onBackPressed() {
        finish()
    }

    override fun onDestroy() {
        val removePackage = isFinishing
        super.onDestroy()
        if (!removePackage) return
        val directory = Paths.get(intent.getStringExtra(ROOT) ?: return)
        if (directory.parent == cacheDir.toPath() &&
            directory.fileName.toString().startsWith(STAGING_PREFIX)) {
            thread(name = "zsharp-package-cleanup") {
                MainActivity.removeExtractedPackage(directory)
            }
        }
    }
}
