package com.zombieos.zsharp.mobile

import android.app.Activity
import android.app.AlertDialog
import android.content.ActivityNotFoundException
import android.content.Intent
import android.content.pm.ShortcutInfo
import android.content.pm.ShortcutManager
import android.graphics.drawable.Icon
import android.net.Uri
import android.os.Bundle
import android.provider.OpenableColumns
import android.util.Log
import android.widget.Button
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import java.io.EOFException
import java.io.File
import java.io.IOException
import java.io.InputStream
import java.nio.file.Files
import java.nio.file.Path
import kotlin.concurrent.thread
import kotlin.math.roundToInt

open class MainActivity : Activity() {
    companion object {
        private const val TAG = "ZSharpPlayer"
        private const val PICK_PACKAGE = 1
        private const val PLAY_PACKAGE = 2
        private const val PICK_SIGNED = 3
        private const val VERIFY_FILES = "Choose one package and one file named SIGNED or SIGNED.bin."
        private const val WAITING_FOR_SIGNED = "waitingForSigned"
        private const val PENDING_SHA = "pendingSha"
        private const val OPEN_SAVED_PACKAGE = "com.zombieos.zsharp.OPEN_SAVED_PACKAGE"
        private const val SHORTCUT_ID = "packageId"
        private const val PENDING_IMPORT = "pendingImport"
        private const val QUEST_PLAYER = "com.zombieos.zsharp.vrplayer"
        private const val MAX_ADDON_BYTES = 32L * 1024 * 1024 * 1024

        @JvmStatic
        private external fun installGameAddon(archive: String, filesDirectory: String): ByteArray?

        private fun discardImport(archive: Path?) {
            if (archive == null) return
            try {
                Files.deleteIfExists(archive)
            } catch (error: IOException) {
                Log.w(TAG, "Could not remove an unfinished import", error)
            }
        }

        fun removeExtractedPackage(root: Path?) {
            if (root == null) return
            try {
                PlayerPackage.deleteTree(root)
            } catch (error: IOException) {
                Log.w(TAG, "Could not remove temporary package files", error)
            }
        }
    }

    private lateinit var status: TextView
    private lateinit var pick: Button
    private lateinit var libraryButton: Button
    private lateinit var library: PlayerLibrary
    private var pendingImport: Path? = null
    private var pendingSha: String? = null
    private var waitingForSigned: Uri? = null
    private var pendingPin: PlayerPackage? = null
    private var pendingShortcut: String? = null
    private var resumed = false

    override fun onCreate(state: Bundle?) {
        super.onCreate(state)
        library = PlayerLibrary(filesDir.toPath(), packageVerification,
            if (packageName == QUEST_PLAYER) null else SourceMetadata::read)
        pendingImport = library.restoreImport(state?.getString(PENDING_IMPORT))
        pendingSha = state?.getString(PENDING_SHA)
        waitingForSigned = state?.getString(WAITING_FOR_SIGNED)?.let { Uri.parse(it) }
        val layout = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            val padding = (24 * resources.displayMetrics.density).roundToInt()
            setPadding(padding, padding, padding, padding)
        }
        layout.addView(TextView(this).apply {
            text = applicationInfo.loadLabel(packageManager)
            textSize = 24f
        })
        status = TextView(this).apply {
            text = if (packageVerification == null) "Choose a Z# app, game, or game add-on."
                else "$VERIFY_FILES Verification downloads the full package again from the Z# Store."
            textSize = 16f
        }
        layout.addView(status)
        pick = Button(this).apply {
            text = if (packageVerification == null) "Open package" else "Verify and open package"
            setOnClickListener { pickPackage() }
        }
        layout.addView(pick)
        libraryButton = Button(this).apply {
            text = "Library"
            setOnClickListener { showLibrary() }
        }
        layout.addView(libraryButton)
        PlayerUpdates.attach(this, layout, state == null)
        setContentView(ScrollView(this).apply {
            fitsSystemWindows = true
            addView(layout)
        })
        receiveShortcut(intent)
        if (pendingImport != null) setBusy(true)
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        receiveShortcut(intent)
        openPendingShortcut()
    }

    override fun onPostResume() {
        super.onPostResume()
        resumed = true
        pendingPin?.let {
            pendingPin = null
            offerShortcut(it)
        }
        openPendingShortcut()
    }

    override fun onPause() {
        resumed = false
        super.onPause()
    }

    override fun onSaveInstanceState(state: Bundle) {
        super.onSaveInstanceState(state)
        pendingImport?.let { state.putString(PENDING_IMPORT, it.fileName.toString()) }
        pendingSha?.let { state.putString(PENDING_SHA, it) }
        waitingForSigned?.let { state.putString(WAITING_FOR_SIGNED, it.toString()) }
    }

    protected open fun gameActivityClass(): Class<out GameActivity> = GameActivity::class.java

    private fun selectedDocuments(data: Intent?): List<Uri> {
        val clip = data?.clipData ?: return listOfNotNull(data?.data)
        if (clip.itemCount !in 1..2) return emptyList()
        return List(clip.itemCount) { clip.getItemAt(it).uri ?: return emptyList() }
    }

    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        when (requestCode) {
            PLAY_PACKAGE -> {
                setBusy(false)
                data?.getStringExtra(GameActivity.ERROR)?.let { status.text = it }
                finishImport(resultCode == RESULT_OK)
                openPendingShortcut()
            }
            PICK_PACKAGE -> {
                if (resultCode != RESULT_OK) return
                val uris = selectedDocuments(data)
                if (packageVerification == null) {
                    val uri = uris.singleOrNull() ?: return
                    startPlayback(sourceName = { displayName(uri) }) { contentResolver.openInputStream(uri) }
                } else when (uris.size) {
                    1 -> {
                        waitingForSigned = uris.single()
                        AlertDialog.Builder(this)
                            .setMessage("Select the other file to continue. You need the package and either SIGNED or SIGNED.bin.")
                            .setPositiveButton("Choose file") { _, _ -> pickPackage(PICK_SIGNED) }
                            .setNegativeButton(android.R.string.cancel) { _, _ -> waitingForSigned = null }
                            .setOnCancelListener { waitingForSigned = null }
                            .show()
                    }
                    2 -> verifySelection(uris[0], uris[1])
                    else -> status.text = VERIFY_FILES
                }
            }
            PICK_SIGNED -> {
                val first = waitingForSigned
                waitingForSigned = null
                if (resultCode != RESULT_OK || first == null) return
                val second = selectedDocuments(data).singleOrNull()
                if (second == null) status.text = VERIFY_FILES
                else verifySelection(first, second)
            }
        }
    }

    private fun setBusy(busy: Boolean) {
        pick.isEnabled = !busy
        libraryButton.isEnabled = !busy
    }

    private fun receiveShortcut(request: Intent?) {
        if (request?.action != OPEN_SAVED_PACKAGE) return
        pendingShortcut = request.getStringExtra(SHORTCUT_ID)
        setIntent(Intent(this, MainActivity::class.java))
    }

    private fun openPendingShortcut() {
        if (!resumed || !pick.isEnabled) return
        val id = pendingShortcut ?: return
        pendingShortcut = null
        openSavedPackage(id)
    }

    private fun openSavedPackage(id: String) {
        val file = library.findPackage(id)
        if (file == null || !Files.isRegularFile(file)) {
            status.text = "This package is unavailable. Open the package again to restore it."
            return
        }
        startPlayback(saved = file) { library.openSaved(id) }
    }

    private fun showLibrary() {
        setBusy(true)
        thread(name = "zsharp-library") {
            val packages = try {
                library.entries()
            } catch (error: IOException) {
                reportImportError(error)
                return@thread
            }
            runOnUiThread {
                if (!isFinishing && !isDestroyed) {
                    setBusy(false)
                    if (pendingShortcut != null) openPendingShortcut() else listPackages(packages)
                }
            }
        }
    }

    private fun listPackages(packages: List<PlayerPackage>) {
        if (packages.isEmpty()) {
            status.text = "Open an app or game to add it to your library."
            return
        }
        val labels = packages.map {
            it.name + if (it.kind == PlayerPackage.APP) " (.zapp)" else " (.zgame)"
        }.toTypedArray()
        AlertDialog.Builder(this).setTitle("Library")
            .setItems(labels) { _, index -> showPackageActions(packages[index]) }
            .setNegativeButton(android.R.string.cancel, null)
            .show()
    }

    private fun showPackageActions(info: PlayerPackage) {
        val dialog = AlertDialog.Builder(this).setTitle(info.name)
            .setPositiveButton("Open") { _, _ -> openSavedPackage(info.shortcutId()) }
            .setNegativeButton(android.R.string.cancel, null)
        withShortcutManager(info) { shortcuts, pinned ->
            val action = if (pinned) "Update shortcut" else "Pin to home screen"
            dialog.setNeutralButton(action) { _, _ -> pinShortcut(info, shortcuts, pinned, explicit = true) }
        }
        dialog.show()
    }

    private fun withShortcutManager(info: PlayerPackage, action: (ShortcutManager, Boolean) -> Unit) {
        val shortcuts = getSystemService(ShortcutManager::class.java) ?: return
        try {
            if (shortcuts.isRequestPinShortcutSupported) {
                action(shortcuts, shortcuts.pinnedShortcuts.any { it.id == info.shortcutId() })
            }
        } catch (error: RuntimeException) {
            if (error !is IllegalStateException && error !is SecurityException) throw error
            Log.w(TAG, "Shortcuts unavailable on this launcher", error)
        }
    }

    private fun offerShortcut(info: PlayerPackage) {
        withShortcutManager(info) { manager, pinned ->
            if (pinned || !getPreferences(MODE_PRIVATE).getBoolean(info.shortcutId(), false)) {
                pinShortcut(info, manager, pinned, explicit = false)
            }
        }
    }

    private fun pinShortcut(info: PlayerPackage, manager: ShortcutManager, update: Boolean, explicit: Boolean) {
        val id = info.shortcutId()
        try {
            val open = Intent(this, MainActivity::class.java).setAction(OPEN_SAVED_PACKAGE)
                .addFlags(Intent.FLAG_ACTIVITY_CLEAR_TOP or Intent.FLAG_ACTIVITY_SINGLE_TOP)
                .putExtra(SHORTCUT_ID, id)
            val iconId = applicationInfo.icon.takeIf { it != 0 } ?: android.R.drawable.sym_def_app_icon
            val length = info.name.codePointCount(0, info.name.length).coerceAtMost(50)
            val label = info.name.substring(0, info.name.offsetByCodePoints(0, length))
            val shortcut = ShortcutInfo.Builder(this, id)
                .setShortLabel(label)
                .setIntent(open)
                .setIcon(Icon.createWithResource(this, iconId))
                .build()
            val handled = if (update) manager.updateShortcuts(listOf(shortcut))
                else manager.requestPinShortcut(shortcut, null)
            if (handled && !update) getPreferences(MODE_PRIVATE).edit().putBoolean(id, true).apply()
            if (!handled && explicit) status.text = "The launcher could not save this shortcut. You can open it from the library."
        } catch (error: RuntimeException) {
            if (error !is IllegalArgumentException && error !is IllegalStateException &&
                error !is SecurityException) throw error
            if (explicit) status.text = "The launcher could not save this shortcut. You can open it from the library."
            Log.w(TAG, "Could not save shortcut", error)
        }
    }

    private fun finishImport(success: Boolean) {
        val archive = pendingImport ?: return
        pendingImport = null
        val sha = pendingSha
        pendingSha = null
        try {
            if (success) {
                val saved = library.storeImport(archive, sha)
                if (PlayerUpdates.OFFER_SHORTCUT_ON_IMPORT) {
                    if (resumed) offerShortcut(saved) else pendingPin = saved
                }
            }
        } catch (error: IOException) {
            status.text = "The package played, but could not be saved to the library."
            Log.w(TAG, "Could not save package", error)
        } finally {
            discardImport(archive)
        }
    }

    private fun pickPackage(request: Int = PICK_PACKAGE) {
        if (request == PICK_PACKAGE) waitingForSigned = null
        val picker = Intent(Intent.ACTION_OPEN_DOCUMENT)
            .setType("*/*")
            .addCategory(Intent.CATEGORY_OPENABLE)
            .putExtra(Intent.EXTRA_ALLOW_MULTIPLE, packageVerification != null && request == PICK_PACKAGE)
        try {
            startActivityForResult(picker, request)
        } catch (_: ActivityNotFoundException) {
            if (packageVerification == null) pickLocalPackage()
            else status.text = "A document picker is required to select a package and its SIGNED file."
        }
    }

    private fun displayName(uri: Uri): String? {
        if (uri.scheme != "content") throw IOException("Choose files through the document picker.")
        return contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)
            ?.use { if (it.moveToFirst()) it.getString(0) else null }
    }

    private fun verifySelection(first: Uri, second: Uri) {
        status.text = "Verifying package with the Z# Store…"
        setBusy(true)
        thread(name = "zsharp-store-import") {
            fun open(uri: Uri) = contentResolver.openInputStream(uri) ?: throw IOException("Could not open document.")
            var staged: Path? = null
            try {
                val firstName = displayName(first)
                val secondName = displayName(second)
                val a = isVerificationFile(firstName)
                if (a == isVerificationFile(secondName)) throw IOException(VERIFY_FILES)
                val kind = PlayerPackage.sourceKind(if (a) secondName else firstName)
                val (archive, sha) = open(if (a) first else second).use { signed ->
                    open(if (a) second else first).use { source ->
                        library.stageVerified(source, signed, kind).also { staged = it.first }
                    }
                }
                if (isFinishing || isDestroyed) return@thread
                staged = null // extractPackage owns the private copy from here.
                extractPackage({ Files.newInputStream(archive) }, verified = archive, sha = sha)
            } catch (error: Exception) {
                reportImportError(error)
            } finally {
                discardImport(staged)
            }
        }
    }

    private fun pickLocalPackage() {
        val folder = getExternalFilesDir(null)?.resolve("games")
        if (folder == null || (!folder.isDirectory && !folder.mkdirs())) {
            status.text = "The device has no document picker or local package folder."
            return
        }
        val packages = folder.listFiles { file ->
            file.isFile && PlayerPackage.hasImportExtension(file.name)
        }
        if (packages.isNullOrEmpty()) {
            status.text = "Copy a .zapp, .zgame, .zmod, or .zdlc to ${folder.absolutePath} and open the picker again."
            return
        }
        packages.sort()
        val labels = packages.map(File::getName).toTypedArray()
        AlertDialog.Builder(this).setTitle("Open a local package")
            .setItems(labels) { _, index ->
                startPlayback(sourceName = { packages[index].name }) { Files.newInputStream(packages[index].toPath()) }
            }
            .setNegativeButton(android.R.string.cancel, null)
            .show()
    }

    private fun startPlayback(saved: Path? = null, sourceName: () -> String? = { null },
                              selected: () -> InputStream?) {
        status.text = "Checking package files…"
        setBusy(true)
        thread(name = "zsharp-package-import") { extractPackage(selected, saved, sourceName) }
    }

    private fun extractPackage(selected: () -> InputStream?, saved: Path? = null,
                               sourceName: () -> String? = { null },
                               verified: Path? = null, sha: String? = null) {
        val save = saved == null
        var directory: Path? = null
        var archive: Path? = verified
        val (root, info) = try {
            if (packageVerification != null && save && (verified == null || sha == null)) {
                throw IOException("A verified Z# Store package is required.")
            }
            val opened = selected() ?: throw IOException("Could not open the selected package.")
            opened.buffered().use { stream ->
                val quest = packageName == QUEST_PLAYER
                if (!quest && PlayerPackage.isSource(stream)) {
                    val staged = verified ?: saved
                    val name = staged?.fileName?.toString()?.removeSuffix(".tmp") ?: sourceName()
                    val kind = PlayerPackage.sourceKind(name)
                    if (kind == 0) throw IOException("A Z# source archive must be named .zapp or .zgame.")
                    val file = staged ?: library.stageArchive(stream, kind).also { archive = it }
                    val root = Files.createTempDirectory(cacheDir.toPath(), GameActivity.STAGING_PREFIX)
                    directory = root
                    return@use root to SourceArchive.extract(file, root, kind, SourceMetadata::read)
                }
                val kind = PlayerPackage.readKind(stream)
                if (kind == PlayerPackage.MOD || kind == PlayerPackage.DLC) {
                    if (!save) throw IOException("Add-ons must be imported through the package picker.")
                    val message = try {
                        importGameAddon(stream, kind)
                    } finally {
                        discardImport(verified)
                    }
                    runOnUiThread {
                        if (!isFinishing && !isDestroyed) {
                            setBusy(false)
                            status.text = message
                            openPendingShortcut()
                        }
                    }
                    return
                }
                val root = Files.createTempDirectory(cacheDir.toPath(), GameActivity.STAGING_PREFIX)
                directory = root
                val info = if (save && verified == null) {
                    val pending = library.prepareImport()
                    archive = pending
                    Files.newOutputStream(pending).use { copy ->
                        PlayerPackage.extract(PlayerLibrary.copyWhileReading(stream, copy), root, quest)
                    }
                } else {
                    PlayerPackage.extract(stream, root, quest, play = packageVerification != null)
                }
                root to info
            }
        } catch (error: Exception) {
            discardImport(archive)
            removeExtractedPackage(directory)
            reportImportError(error)
            return
        }
        runOnUiThread { launchPackage(root, info, archive, sha) }
    }

    private fun reportImportError(error: Exception) {
        val message = when (error) {
            is EOFException -> "The package is incomplete."
            is IOException -> error.message
            else -> "Could not read the selected files."
        }
        runOnUiThread {
            if (!isFinishing && !isDestroyed) {
                setBusy(false)
                status.text = "Could not open package. $message"
            }
        }
    }

    private fun importGameAddon(stream: InputStream, kind: Int): String {
        try {
            System.loadLibrary("SDL3")
            System.loadLibrary("zsharp_android_vm")
        } catch (error: UnsatisfiedLinkError) {
            throw IOException("Could not load the add-on installer.", error)
        }
        val extension = if (kind == PlayerPackage.MOD) ".zmod" else ".zdlc"
        val staging = Files.createTempFile(cacheDir.toPath(), "zaddon-", extension)
        try {
            Files.newOutputStream(staging).use { output ->
                val buffer = ByteArray(64 * 1024)
                var written = 0L
                while (true) {
                    val count = stream.read(buffer)
                    if (count == -1) break
                    written += count
                    if (written > MAX_ADDON_BYTES) throw IOException("The add-on exceeds the size limit.")
                    output.write(buffer, 0, count)
                }
            }
            val result = try {
                installGameAddon(staging.toString(), filesDir.canonicalPath)
            } catch (error: UnsatisfiedLinkError) {
                throw IOException("This player does not support add-on installation.", error)
            }
            if (result == null || result.size < 2) throw IOException("Could not verify the add-on.")
            val message = String(result, 1, result.size - 1, Charsets.UTF_8)
            if (result[0].toInt() != 1) throw IOException(message)
            return message
        } finally {
            discardImport(staging)
        }
    }

    private fun launchPackage(root: Path, info: PlayerPackage, archive: Path?, sha: String?) {
        if (isFinishing || isDestroyed) {
            thread(name = "zsharp-package-cleanup") {
                discardImport(archive)
                removeExtractedPackage(root)
            }
            return
        }
        val launch = Intent(this, gameActivityClass())
            .putExtra(GameActivity.ROOT, root.toString())
            .putExtra(GameActivity.ID, info.id)
            .putExtra(GameActivity.VERSION, info.version)
            .putExtra(GameActivity.KIND, info.kind)
            .putExtra(GameActivity.SOURCE, info.source)
        status.text = info.name
        pendingImport = archive
        pendingSha = sha
        startActivityForResult(launch, PLAY_PACKAGE)
    }
}
