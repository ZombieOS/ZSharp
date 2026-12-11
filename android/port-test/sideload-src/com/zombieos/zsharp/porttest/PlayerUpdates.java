package com.zombieos.zsharp.porttest;

import android.app.Activity;
import android.app.AlertDialog;
import android.app.Application;
import android.content.ActivityNotFoundException;
import android.content.ClipData;
import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.pm.ResolveInfo;
import android.content.pm.Signature;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.provider.Settings;
import android.util.Log;
import android.widget.Button;
import android.widget.LinearLayout;

import java.io.File;
import java.io.IOException;
import java.nio.file.DirectoryStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.util.Arrays;
import java.util.HashSet;
import java.util.UUID;
import java.util.concurrent.TimeUnit;

final class PlayerUpdates implements Application.ActivityLifecycleCallbacks {
    private static final String TAG = "ZSharpUpdates";
    private static final String CHECK = "Check for updates";

    private final Activity activity;
    private final Button button;
    private boolean resumed;
    private boolean working;
    private boolean waitingForSettings;
    private PlayerUpdate offer;
    private String notice;
    private Path readyFile;

    static void attach(Activity activity, LinearLayout layout, boolean checkOnStart) {
        if (!UpdateApkProvider.isEnabled(activity)) return;
        PlayerUpdates flow = new PlayerUpdates(activity);
        layout.addView(flow.button);
        activity.getApplication().registerActivityLifecycleCallbacks(flow);
        if (checkOnStart) flow.check(false);
    }

    private PlayerUpdates(Activity activity) {
        this.activity = activity;
        button = new Button(activity);
        button.setText(CHECK);
        button.setOnClickListener(view -> {
            if (readyFile != null && Files.isRegularFile(readyFile)) requestInstall();
            else check(true);
        });
    }

    private boolean usable() {
        return !activity.isFinishing() && !activity.isDestroyed();
    }

    private void working(boolean active, String label) {
        working = active;
        button.setEnabled(!active);
        button.setText(label);
    }

    private void check(boolean manual) {
        if (working) return;
        working(true, "Checking for updates…");
        new Thread(() -> {
            PlayerUpdate update = null;
            String message = null;
            try {
                PackageInfo installed = activity.getPackageManager().getPackageInfo(activity.getPackageName(), 0);
                update = PlayerUpdate.check(activity.getPackageName(), versionCode(installed));
                if (update == null && manual) message = "Your Z# Player is up to date.";
            } catch (IOException | PackageManager.NameNotFoundException | SecurityException error) {
                if (manual) message = "Could not check for updates. Check your connection and try again.";
                Log.d(TAG, "Update check unavailable", error);
            }
            PlayerUpdate result = update;
            String status = message;
            activity.runOnUiThread(() -> {
                if (!usable()) return;
                offer = result;
                notice = status;
                working(false, CHECK);
                present();
            });
        }, "zsharp-update-check").start();
    }

    private void present() {
        if (!usable() || !resumed) return;
        if (offer != null) {
            PlayerUpdate update = offer;
            offer = null;
            new AlertDialog.Builder(activity).setTitle("Z# Player update available")
                .setMessage("Version " + update.versionName + " is ready to download.")
                .setNegativeButton("Later", null)
                .setPositiveButton("Download update", (dialog, choice) -> download(update))
                .show();
        } else if (notice != null) {
            String message = notice;
            notice = null;
            new AlertDialog.Builder(activity).setTitle("Z# Player updates")
                .setMessage(message).setPositiveButton(android.R.string.ok, null).show();
        }
    }

    private void download(PlayerUpdate update) {
        if (working) return;
        working(true, "Downloading update…");
        new Thread(() -> {
            Path downloaded = null;
            try {
                Path directory = UpdateApkProvider.directory(activity);
                Files.createDirectories(directory);
                pruneOldFiles(directory);
                downloaded = update.download(directory);
                validateApk(update, downloaded);
                Path verified = directory.resolve("install-" + UUID.randomUUID() + ".apk");
                Files.move(downloaded, verified, StandardCopyOption.ATOMIC_MOVE);
                activity.runOnUiThread(() -> {
                    if (!usable()) {
                        discard(verified);
                        return;
                    }
                    discard(readyFile);
                    readyFile = verified;
                    working(false, "Install downloaded update");
                    if (resumed) requestInstall();
                });
            } catch (IOException | PackageManager.NameNotFoundException | SecurityException error) {
                discard(downloaded);
                Log.w(TAG, "Update could not be downloaded or verified", error);
                activity.runOnUiThread(() -> {
                    if (!usable()) return;
                    notice = "The update could not be downloaded or verified. Check your connection and try again.";
                    working(false, CHECK);
                    present();
                });
            }
        }, "zsharp-update-download").start();
    }

    private void validateApk(PlayerUpdate update, Path downloaded)
            throws IOException, PackageManager.NameNotFoundException {
        PackageManager packages = activity.getPackageManager();
        int flags = Build.VERSION.SDK_INT >= 28 ?
            PackageManager.GET_SIGNING_CERTIFICATES : PackageManager.GET_SIGNATURES;
        PackageInfo installed = packages.getPackageInfo(activity.getPackageName(), flags);
        PackageInfo archive = packages.getPackageArchiveInfo(downloaded.toString(), flags);
        if (archive == null || !activity.getPackageName().equals(update.packageName) ||
            !update.packageName.equals(archive.packageName) || versionCode(archive) != update.versionCode ||
            versionCode(archive) <= versionCode(installed) || !update.versionName.equals(archive.versionName)) {
            throw new IOException("Update APK identity or version does not match");
        }
        Signature[] expected = signers(installed);
        Signature[] actual = signers(archive);
        if (expected == null || expected.length == 0 || actual == null ||
            expected.length != actual.length || !new HashSet<>(Arrays.asList(expected))
                .equals(new HashSet<>(Arrays.asList(actual)))) {
            throw new IOException("Update APK signer does not match the installed player");
        }
    }

    private static long versionCode(PackageInfo info) {
        return Build.VERSION.SDK_INT >= 28 ? info.getLongVersionCode() : Integer.toUnsignedLong(info.versionCode);
    }

    private static Signature[] signers(PackageInfo info) {
        if (Build.VERSION.SDK_INT >= 28)
            return info.signingInfo != null ? info.signingInfo.getApkContentsSigners() : null;
        return info.signatures;
    }

    private void requestInstall() {
        if (readyFile == null || !resumed || !usable()) return;
        if (!Files.isRegularFile(readyFile)) {
            readyFile = null;
            working(false, CHECK);
            notice = "The downloaded APK is no longer available. Check for updates again.";
            present();
            return;
        }
        Uri uri = UpdateApkProvider.uriFor(activity, readyFile);
        Intent installer = new Intent(Intent.ACTION_INSTALL_PACKAGE, uri);
        if (!chooseSystemInstaller(installer)) {
            installer = new Intent(Intent.ACTION_VIEW).setDataAndType(uri, UpdateApkProvider.APK_MIME);
            if (!chooseSystemInstaller(installer)) {
                unavailableInstaller();
                return;
            }
        }
        if (activity.getPackageManager().canRequestPackageInstalls()) {
            openInstaller(installer, uri);
            return;
        }
        new AlertDialog.Builder(activity).setTitle("Android installation permission")
            .setMessage("Allow installs from Z# Player in Android settings, then return here to continue.")
            .setNegativeButton("Later", null)
            .setPositiveButton("Open Android settings", (dialog, choice) -> {
                Intent settings = new Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES,
                    Uri.fromParts("package", activity.getPackageName(), null));
                try {
                    waitingForSettings = true;
                    activity.startActivity(settings);
                } catch (ActivityNotFoundException | SecurityException error) {
                    waitingForSettings = false;
                    unavailableInstaller();
                }
            }).show();
    }

    private void openInstaller(Intent installer, Uri uri) {
        installer.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        installer.setClipData(ClipData.newRawUri("Verified Z# update", uri));
        try {
            activity.startActivity(installer);
            readyFile = null;
            working(false, CHECK);
        } catch (ActivityNotFoundException | SecurityException error) {
            unavailableInstaller();
        }
    }

    private boolean chooseSystemInstaller(Intent intent) {
        for (ResolveInfo result : activity.getPackageManager().queryIntentActivities(intent,
                PackageManager.MATCH_DEFAULT_ONLY | PackageManager.MATCH_SYSTEM_ONLY)) {
            if (result.activityInfo != null && result.activityInfo.exported) {
                intent.setComponent(new ComponentName(result.activityInfo.packageName, result.activityInfo.name));
                return true;
            }
        }
        return false;
    }

    private void unavailableInstaller() {
        if (!usable() || !resumed) return;
        new AlertDialog.Builder(activity).setTitle("Android installer unavailable")
            .setMessage("Save the verified APK and install it using your usual sideload method.")
            .setNegativeButton("Later", null)
            .setPositiveButton("Save APK", (dialog, choice) -> saveVerifiedApk()).show();
    }

    private void saveVerifiedApk() {
        Path verified = readyFile;
        if (verified == null || working) return;
        working(true, "Saving update…");
        new Thread(() -> {
            String message;
            Path partial = null;
            try {
                File storage = activity.getExternalFilesDir("updates");
                if (storage == null) throw new IOException("External storage is unavailable");
                Path destination = storage.toPath();
                Files.createDirectories(destination);
                partial = Files.createTempFile(destination, "ZSharp-Player-Update-", ".part");
                Path apk = partial.resolveSibling(partial.getFileName().toString().replace(".part", ".apk"));
                Files.copy(verified, partial, StandardCopyOption.REPLACE_EXISTING);
                Files.move(partial, apk, StandardCopyOption.ATOMIC_MOVE);
                message = "Saved the verified APK to " + apk + ".";
            } catch (IOException | SecurityException error) {
                discard(partial);
                message = "Could not save the APK. Check that your device has enough space and try again.";
                Log.w(TAG, "Could not save the verified APK", error);
            }
            String status = message;
            activity.runOnUiThread(() -> {
                if (!usable()) return;
                notice = status;
                working(false, "Install downloaded update");
                present();
            });
        }, "zsharp-update-export").start();
    }

    private void pruneOldFiles(Path directory) {
        long cutoff = System.currentTimeMillis() - TimeUnit.DAYS.toMillis(2);
        try (DirectoryStream<Path> files = Files.newDirectoryStream(directory, "install-*.apk")) {
            for (Path file : files) {
                if (UpdateApkProvider.VERIFIED_NAME.matcher(file.getFileName().toString()).matches() &&
                    Files.getLastModifiedTime(file).toMillis() < cutoff) discard(file);
            }
        } catch (IOException error) {
            Log.d(TAG, "Could not remove old updates", error);
        }
    }

    private static void discard(Path file) {
        if (file == null) return;
        try {
            Files.deleteIfExists(file);
        } catch (IOException error) {
            Log.d(TAG, "Could not remove temporary update", error);
        }
    }

    @Override public void onActivityCreated(Activity target, Bundle state) {}
    @Override public void onActivityStarted(Activity target) {}
    @Override public void onActivityStopped(Activity target) {}
    @Override public void onActivitySaveInstanceState(Activity target, Bundle state) {}

    @Override
    public void onActivityResumed(Activity target) {
        if (target != activity) return;
        resumed = true;
        activity.getWindow().getDecorView().post(() -> {
            if (!resumed || !usable()) return;
            if (waitingForSettings) {
                waitingForSettings = false;
                if (activity.getPackageManager().canRequestPackageInstalls()) requestInstall();
            }
            present();
        });
    }

    @Override
    public void onActivityPaused(Activity target) {
        if (target == activity) resumed = false;
    }

    @Override
    public void onActivityDestroyed(Activity target) {
        if (target != activity) return;
        activity.getApplication().unregisterActivityLifecycleCallbacks(this);
        discard(readyFile);
    }
}
