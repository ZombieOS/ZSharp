package com.zombieos.zsharp.porttest;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.content.pm.ShortcutInfo;
import android.content.pm.ShortcutManager;
import android.graphics.drawable.Icon;
import android.net.Uri;
import android.os.Bundle;
import android.util.Log;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.io.BufferedInputStream;
import java.io.EOFException;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;

public class MainActivity extends Activity {
    private static final String TAG = "ZSharpPlayer";
    private static final int PICK_PACKAGE = 1;
    private static final int PLAY_PACKAGE = 2;
    private static final String OPEN_SAVED_PACKAGE = "com.zombieos.zsharp.OPEN_SAVED_PACKAGE";
    private static final String SHORTCUT_ID = "packageId";
    private static final String PENDING_IMPORT = "pendingImport";
    private static final String QUEST_PLAYER = "com.zombieos.zsharp.vrplayer";
    private static final long MAX_ADDON_BYTES = 32L * 1024 * 1024 * 1024;
    private TextView status;
    private Button pick;
    private Button libraryButton;
    private PlayerLibrary library;
    private Path pendingImport;
    private PlayerPackage pendingPin;
    private String pendingShortcut;
    private boolean resumed;

    private interface PackageInput {
        InputStream open() throws IOException;
    }

    private static native byte[] installGameAddon(String archive, String filesDirectory);

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        library = new PlayerLibrary(getFilesDir().toPath());
        if (state != null) pendingImport = library.restoreImport(state.getString(PENDING_IMPORT));
        LinearLayout layout = new LinearLayout(this);
        layout.setOrientation(LinearLayout.VERTICAL);
        int padding = Math.round(24 * getResources().getDisplayMetrics().density);
        layout.setPadding(padding, padding, padding, padding);

        TextView title = new TextView(this);
        title.setText("Z# Player");
        title.setTextSize(24);
        layout.addView(title);

        status = new TextView(this);
        status.setText("Choose a Z# app, game, or game add-on.");
        status.setTextSize(16);
        layout.addView(status);

        pick = new Button(this);
        pick.setText("Open package");
        pick.setOnClickListener(view -> {
            Intent intent = new Intent(Intent.ACTION_OPEN_DOCUMENT);
            intent.setType("*/*");
            intent.addCategory(Intent.CATEGORY_OPENABLE);
            try {
                startActivityForResult(intent, PICK_PACKAGE);
            } catch (ActivityNotFoundException error) {
                pickLocalPackage();
            }
        });
        layout.addView(pick);
        libraryButton = new Button(this);
        libraryButton.setText("Library");
        libraryButton.setOnClickListener(view -> showLibrary());
        layout.addView(libraryButton);
        PlayerUpdates.attach(this, layout, state == null);
        setContentView(layout);
        receiveShortcut(getIntent());
        if (pendingImport != null) setBusy(true);
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        receiveShortcut(intent);
        openPendingShortcut();
    }

    @Override
    protected void onPostResume() {
        super.onPostResume();
        resumed = true;
        if (pendingPin != null) {
            pinShortcut(pendingPin, false);
            pendingPin = null;
        }
        openPendingShortcut();
    }

    @Override
    protected void onPause() {
        resumed = false;
        super.onPause();
    }

    @Override
    protected void onSaveInstanceState(Bundle state) {
        super.onSaveInstanceState(state);
        if (pendingImport != null) state.putString(PENDING_IMPORT, pendingImport.getFileName().toString());
    }

    protected Class<? extends GameActivity> gameActivityClass() {
        return GameActivity.class;
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode == PLAY_PACKAGE) {
            setBusy(false);
            if (data != null && data.hasExtra(GameActivity.ERROR)) {
                status.setText(data.getStringExtra(GameActivity.ERROR));
            }
            finishImport(resultCode == RESULT_OK);
            openPendingShortcut();
            return;
        }
        if (requestCode != PICK_PACKAGE || resultCode != RESULT_OK || data == null) return;
        Uri uri = data.getData();
        if (uri == null) return;
        startImport(() -> getContentResolver().openInputStream(uri));
    }

    private void setBusy(boolean busy) {
        pick.setEnabled(!busy);
        libraryButton.setEnabled(!busy);
    }

    private void receiveShortcut(Intent intent) {
        if (intent != null && OPEN_SAVED_PACKAGE.equals(intent.getAction())) {
            pendingShortcut = intent.getStringExtra(SHORTCUT_ID);
            setIntent(new Intent(this, MainActivity.class));
        }
    }

    private void openPendingShortcut() {
        if (!resumed || !pick.isEnabled() || pendingShortcut == null) return;
        Path file = library.findPackage(pendingShortcut);
        pendingShortcut = null;
        if (file == null || !Files.isRegularFile(file)) {
            status.setText("This shortcut's package is unavailable. Open the package again to restore it.");
            return;
        }
        startPlayback(() -> Files.newInputStream(file), false);
    }

    private void showLibrary() {
        try {
            List<PlayerPackage> packages = library.entries();
            if (packages.isEmpty()) {
                status.setText("Open an app or game to add it to your library.");
                return;
            }
            String[] labels = packages.stream().map(item -> item.name +
                (item.kind == PlayerPackage.APP ? " (.zapp)" : " (.zgame)")).toArray(String[]::new);
            new AlertDialog.Builder(this).setTitle("Library")
                .setItems(labels, (dialog, index) -> showPackageActions(packages.get(index)))
                .setNegativeButton(android.R.string.cancel, null).show();
        } catch (IOException error) {
            status.setText("Could not open the library.");
            Log.w(TAG, "Could not list saved packages", error);
        }
    }

    private void showPackageActions(PlayerPackage info) {
        ShortcutManager shortcuts = getSystemService(ShortcutManager.class);
        AlertDialog.Builder dialog = new AlertDialog.Builder(this).setTitle(info.name)
            .setPositiveButton("Open", (view, index) -> startPlayback(
                () -> Files.newInputStream(library.findPackage(info.shortcutId())), false))
            .setNegativeButton(android.R.string.cancel, null);
        if (shortcuts != null && shortcuts.isRequestPinShortcutSupported()) {
            dialog.setNeutralButton("Pin to home screen", (view, index) -> pinShortcut(info, true));
        }
        dialog.show();
    }

    private void pinShortcut(PlayerPackage info, boolean explicit) {
        ShortcutManager manager = getSystemService(ShortcutManager.class);
        if (manager == null || !manager.isRequestPinShortcutSupported()) return;
        String id = info.shortcutId();
        try {
            Intent open = new Intent(this, MainActivity.class).setAction(OPEN_SAVED_PACKAGE)
                .addFlags(Intent.FLAG_ACTIVITY_CLEAR_TOP | Intent.FLAG_ACTIVITY_SINGLE_TOP)
                .putExtra(SHORTCUT_ID, id);
            int iconId = getApplicationInfo().icon;
            String label = info.name.substring(0, info.name.offsetByCodePoints(0,
                Math.min(50, info.name.codePointCount(0, info.name.length()))));
            ShortcutInfo shortcut = new ShortcutInfo.Builder(this, id)
                .setShortLabel(label).setIntent(open)
                .setIcon(Icon.createWithResource(this, iconId == 0 ? android.R.drawable.sym_def_app_icon : iconId))
                .build();
            for (ShortcutInfo pinned : manager.getPinnedShortcuts()) {
                if (id.equals(pinned.getId())) {
                    manager.updateShortcuts(Collections.singletonList(shortcut));
                    return;
                }
            }
            if (!explicit && getPreferences(MODE_PRIVATE).getBoolean(id, false)) return;
            if (manager.requestPinShortcut(shortcut, null)) {
                getPreferences(MODE_PRIVATE).edit().putBoolean(id, true).apply();
            }
        } catch (IllegalArgumentException | IllegalStateException | SecurityException error) {
            if (explicit) status.setText("The launcher could not pin this shortcut. You can open it from the library.");
            Log.w(TAG, "Could not request shortcut pin", error);
        }
    }

    private void finishImport(boolean success) {
        Path archive = pendingImport;
        pendingImport = null;
        if (archive == null) return;
        try {
            if (success) {
                PlayerPackage saved = library.storeImport(archive);
                if (resumed) pinShortcut(saved, false);
                else pendingPin = saved;
            }
        } catch (IOException error) {
            status.setText("The package played, but could not be saved to the library.");
            Log.w(TAG, "Could not save package", error);
        } finally {
            discardImport(archive);
        }
    }

    private void pickLocalPackage() {
        File directory = getExternalFilesDir(null);
        File folder = directory == null ? null : new File(directory, "games");
        if (folder == null || (!folder.isDirectory() && !folder.mkdirs())) {
            status.setText("The device has no document picker or local package folder.");
            return;
        }
        File[] packages = folder.listFiles(file -> file.isFile() && PlayerPackage.hasImportExtension(file.getName()));
        if (packages == null || packages.length == 0) {
            status.setText("Copy a .zapp, .zgame, .zmod, or .zdlc to " +
                folder.getAbsolutePath() + " and open the picker again.");
            return;
        }
        Arrays.sort(packages);
        String[] labels = Arrays.stream(packages).map(File::getName).toArray(String[]::new);
        new AlertDialog.Builder(this).setTitle("Open a local package")
            .setItems(labels, (dialog, index) -> startImport(() -> Files.newInputStream(packages[index].toPath())))
            .setNegativeButton(android.R.string.cancel, null).show();
    }

    private void startImport(PackageInput selected) {
        startPlayback(selected, true);
    }

    private void startPlayback(PackageInput selected, boolean save) {
        status.setText("Checking package files…");
        setBusy(true);
        new Thread(() -> extractPackage(selected, save), "zsharp-package-import").start();
    }

    private void extractPackage(PackageInput selected, boolean save) {
        Path directory = null;
        Path archive = null;
        PlayerPackage selectedPackage;
        try (InputStream opened = selected.open()) {
            if (opened == null) throw new IOException("Could not open the selected package.");
            BufferedInputStream stream = new BufferedInputStream(opened);
            int kind = PlayerPackage.readKind(stream);
            if (kind == PlayerPackage.MOD || kind == PlayerPackage.DLC) {
                if (!save) throw new IOException("Add-ons must be imported through the package picker.");
                String message = importGameAddon(stream, kind);
                runOnUiThread(() -> {
                    if (!isFinishing() && !isDestroyed()) {
                        setBusy(false);
                        status.setText(message);
                        openPendingShortcut();
                    }
                });
                return;
            }
            boolean quest = QUEST_PLAYER.equals(getPackageName());
            directory = Files.createTempDirectory(getCacheDir().toPath(), GameActivity.STAGING_PREFIX);
            if (save) {
                archive = library.prepareImport();
                try (OutputStream copy = Files.newOutputStream(archive)) {
                    selectedPackage = PlayerPackage.extract(
                        PlayerLibrary.copyWhileReading(stream, copy), directory, quest);
                }
            } else {
                selectedPackage = PlayerPackage.extract(stream, directory, quest);
            }
        } catch (IOException | SecurityException error) {
            discardImport(archive);
            removeExtractedPackage(directory);
            String message = error instanceof EOFException ? "The package is incomplete." : error.getMessage();
            runOnUiThread(() -> {
                if (!isFinishing() && !isDestroyed()) {
                    setBusy(false);
                    status.setText("Could not open package. " + message);
                }
            });
            return;
        }
        Path root = directory;
        Path imported = archive;
        runOnUiThread(() -> launchPackage(root, selectedPackage, imported));
    }

    private String importGameAddon(InputStream stream, int kind) throws IOException {
        try {
            System.loadLibrary("SDL3");
            System.loadLibrary("zsharp_android_vm");
        } catch (UnsatisfiedLinkError error) {
            throw new IOException("Could not load the add-on installer.", error);
        }
        Path staging = Files.createTempFile(getCacheDir().toPath(), "zaddon-",
            kind == PlayerPackage.MOD ? ".zmod" : ".zdlc");
        try {
            try (OutputStream output = Files.newOutputStream(staging)) {
                byte[] buffer = new byte[64 * 1024];
                long written = 0;
                int count;
                while ((count = stream.read(buffer)) != -1) {
                    written += count;
                    if (written > MAX_ADDON_BYTES) throw new IOException("The add-on exceeds the size limit.");
                    output.write(buffer, 0, count);
                }
            }
            byte[] result;
            try {
                result = installGameAddon(staging.toString(), getFilesDir().getCanonicalPath());
            } catch (UnsatisfiedLinkError error) {
                throw new IOException("This player does not support add-on installation.", error);
            }
            if (result == null || result.length < 2) throw new IOException("Could not verify the add-on.");
            String message = new String(result, 1, result.length - 1, StandardCharsets.UTF_8);
            if (result[0] != 1) throw new IOException(message);
            return message;
        } finally {
            discardImport(staging);
        }
    }

    private void launchPackage(Path root, PlayerPackage selectedPackage, Path archive) {
        if (isFinishing() || isDestroyed()) {
            new Thread(() -> {
                discardImport(archive);
                removeExtractedPackage(root);
            }, "zsharp-package-cleanup").start();
            return;
        }
        Intent intent = new Intent(this, gameActivityClass())
            .putExtra(GameActivity.ROOT, root.toString())
            .putExtra(GameActivity.ID, selectedPackage.id)
            .putExtra(GameActivity.VERSION, selectedPackage.version)
            .putExtra(GameActivity.KIND, selectedPackage.kind);
        status.setText(selectedPackage.name);
        pendingImport = archive;
        startActivityForResult(intent, PLAY_PACKAGE);
    }

    private static void discardImport(Path archive) {
        if (archive == null) return;
        try {
            Files.deleteIfExists(archive);
        } catch (IOException error) {
            Log.w(TAG, "Could not remove an unfinished import", error);
        }
    }

    static void removeExtractedPackage(Path root) {
        if (root == null) return;
        try {
            PlayerPackage.deleteTree(root);
        } catch (IOException error) {
            Log.w(TAG, "Could not remove temporary package files", error);
        }
    }
}
