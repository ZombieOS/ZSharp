package com.zombieos.zsharp.mobile

import android.content.ContentProvider
import android.content.ContentValues
import android.content.Context
import android.database.Cursor
import android.database.MatrixCursor
import android.net.Uri
import android.os.ParcelFileDescriptor
import android.provider.OpenableColumns
import java.io.File
import java.io.FileNotFoundException
import java.nio.file.Files
import java.nio.file.LinkOption
import java.nio.file.Path
import java.util.regex.Pattern

class UpdateApkProvider : ContentProvider() {
    companion object {
        const val APK_MIME = "application/vnd.android.package-archive"
        @JvmField
        val VERIFIED_NAME: Pattern = Pattern.compile(
            "install-[0-9a-f]{8}-(?:[0-9a-f]{4}-){3}[0-9a-f]{12}\\.apk"
        )

        @JvmStatic
        fun authority(context: Context): String = context.packageName + ".updates"

        @JvmStatic
        fun directory(context: Context): Path = context.cacheDir.toPath().resolve("player-updates")

        @JvmStatic
        fun isEnabled(context: Context): Boolean {
            val provider = context.packageManager.resolveContentProvider(authority(context), 0) ?: return false
            return !provider.exported && provider.grantUriPermissions &&
                context.packageName == provider.packageName && UpdateApkProvider::class.java.name == provider.name
        }

        @JvmStatic
        fun uriFor(context: Context, file: Path): Uri {
            val name = file.fileName.toString()
            require(directory(context) == file.parent && VERIFIED_NAME.matcher(name).matches()) {
                "Invalid update file"
            }
            return Uri.Builder().scheme("content").authority(authority(context)).appendPath(name).build()
        }
    }

    override fun onCreate(): Boolean = true

    private fun resolve(uri: Uri): File? {
        val context = context ?: return null
        val name = uri.pathSegments.singleOrNull() ?: return null
        if (uri.scheme != "content" || uri.authority != authority(context) ||
            uri.query != null || uri.fragment != null || !VERIFIED_NAME.matcher(name).matches()
        ) return null
        val file = directory(context).resolve(name)
        return if (Files.isRegularFile(file, LinkOption.NOFOLLOW_LINKS)) file.toFile() else null
    }

    @Throws(FileNotFoundException::class)
    override fun openFile(uri: Uri, mode: String): ParcelFileDescriptor {
        val file = resolve(uri)
        if (file == null || mode != "r") throw FileNotFoundException("No readable update")
        return ParcelFileDescriptor.open(file, ParcelFileDescriptor.MODE_READ_ONLY)
    }

    override fun getType(uri: Uri): String? = if (resolve(uri) == null) null else APK_MIME

    override fun query(
        uri: Uri,
        projection: Array<out String>?,
        selection: String?,
        selectionArgs: Array<out String>?,
        sortOrder: String?
    ): Cursor {
        val columns = projection ?: arrayOf(OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE)
        val cursor = MatrixCursor(columns, 1)
        val file = resolve(uri) ?: return cursor
        cursor.addRow(Array<Any?>(columns.size) { i ->
            when (columns[i]) {
                OpenableColumns.DISPLAY_NAME -> "ZSharp-Player-Update.apk"
                OpenableColumns.SIZE -> file.length()
                else -> null
            }
        })
        return cursor
    }

    override fun insert(uri: Uri, values: ContentValues?): Uri =
        throw UnsupportedOperationException("Read-only update")

    override fun update(uri: Uri, values: ContentValues?, selection: String?, selectionArgs: Array<out String>?): Int =
        throw UnsupportedOperationException("Read-only update")

    override fun delete(uri: Uri, selection: String?, selectionArgs: Array<out String>?): Int =
        throw UnsupportedOperationException("Read-only update")
}
