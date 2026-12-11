package com.zombieos.zsharp.porttest;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.Context;
import android.content.pm.ProviderInfo;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;

import java.io.File;
import java.io.FileNotFoundException;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.util.List;
import java.util.regex.Pattern;

public final class UpdateApkProvider extends ContentProvider {
    static final String APK_MIME = "application/vnd.android.package-archive";
    static final Pattern VERIFIED_NAME = Pattern.compile(
        "install-[0-9a-f]{8}-(?:[0-9a-f]{4}-){3}[0-9a-f]{12}\\.apk");

    static String authority(Context context) {
        return context.getPackageName() + ".updates";
    }

    static Path directory(Context context) {
        return context.getCacheDir().toPath().resolve("player-updates");
    }

    static boolean isEnabled(Context context) {
        ProviderInfo provider = context.getPackageManager().resolveContentProvider(authority(context), 0);
        return provider != null && !provider.exported && provider.grantUriPermissions &&
            context.getPackageName().equals(provider.packageName) &&
            UpdateApkProvider.class.getName().equals(provider.name);
    }

    static Uri uriFor(Context context, Path file) {
        String name = file.getFileName().toString();
        if (!directory(context).equals(file.getParent()) || !VERIFIED_NAME.matcher(name).matches()) {
            throw new IllegalArgumentException("Invalid update file");
        }
        return new Uri.Builder().scheme("content").authority(authority(context)).appendPath(name).build();
    }

    @Override
    public boolean onCreate() {
        return true;
    }

    private File resolve(Uri uri) {
        Context context = getContext();
        List<String> segments = uri.getPathSegments();
        if (context == null || !"content".equals(uri.getScheme()) ||
            !authority(context).equals(uri.getAuthority()) || uri.getQuery() != null ||
            uri.getFragment() != null || segments.size() != 1 ||
            !VERIFIED_NAME.matcher(segments.get(0)).matches()) {
            return null;
        }
        Path file = directory(context).resolve(segments.get(0));
        return Files.isRegularFile(file, LinkOption.NOFOLLOW_LINKS) ? file.toFile() : null;
    }

    @Override
    public ParcelFileDescriptor openFile(Uri uri, String mode) throws FileNotFoundException {
        File file = resolve(uri);
        if (file == null || !"r".equals(mode)) throw new FileNotFoundException("No readable update");
        return ParcelFileDescriptor.open(file, ParcelFileDescriptor.MODE_READ_ONLY);
    }

    @Override
    public String getType(Uri uri) {
        return resolve(uri) == null ? null : APK_MIME;
    }

    @Override
    public Cursor query(Uri uri, String[] projection, String selection,
                        String[] selectionArgs, String order) {
        String[] columns = projection == null ?
            new String[] {OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE} : projection;
        MatrixCursor cursor = new MatrixCursor(columns, 1);
        File file = resolve(uri);
        if (file == null) return cursor;
        Object[] row = new Object[columns.length];
        for (int i = 0; i < columns.length; i++) {
            if (OpenableColumns.DISPLAY_NAME.equals(columns[i])) row[i] = "ZSharp-Player-Update.apk";
            if (OpenableColumns.SIZE.equals(columns[i])) row[i] = file.length();
        }
        cursor.addRow(row);
        return cursor;
    }

    @Override
    public Uri insert(Uri uri, ContentValues values) {
        throw new UnsupportedOperationException("Read-only update");
    }

    @Override
    public int update(Uri uri, ContentValues values, String selection, String[] selectionArgs) {
        throw new UnsupportedOperationException("Read-only update");
    }

    @Override
    public int delete(Uri uri, String selection, String[] selectionArgs) {
        throw new UnsupportedOperationException("Read-only update");
    }
}
