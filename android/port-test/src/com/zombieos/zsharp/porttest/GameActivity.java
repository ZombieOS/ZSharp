package com.zombieos.zsharp.porttest;

import android.content.Intent;
import dalvik.system.BaseDexClassLoader;

import java.nio.charset.StandardCharsets;
import java.nio.file.Path;
import java.nio.file.Paths;

import org.libsdl.app.SDLActivity;

public class GameActivity extends SDLActivity {
    static final String ROOT = "zsharp.packageRoot";
    static final String ID = "zsharp.projectId";
    static final String VERSION = "zsharp.packageVersion";
    static final String KIND = "zsharp.packageKind";
    static final String ERROR = "zsharp.launchError";
    static final String STAGING_PREFIX = "zpackage-";

    @Override
    protected String[] getLibraries() {
        return new String[] {"SDL3", "zsharp_android_vm"};
    }

    @Override
    protected String getMainSharedObject() {
        ClassLoader loader = getClassLoader();
        if (loader instanceof BaseDexClassLoader) {
            String library = ((BaseDexClassLoader) loader).findLibrary("zsharp_android_vm");
            if (library != null) return library;
        }
        return super.getMainSharedObject();
    }

    @Override
    protected String[] getArguments() {
        Intent intent = getIntent();
        String root = intent.getStringExtra(ROOT);
        String id = intent.getStringExtra(ID);
        String version = intent.getStringExtra(VERSION);
        int kind = intent.getIntExtra(KIND, 0);
        if (root == null || id == null || version == null ||
            (kind != PlayerPackage.APP && kind != PlayerPackage.GAME)) return new String[0];
        return new String[] {root, id, version, Integer.toString(kind)};
    }

    // Called once from the SDL thread if package startup fails.
    public final void reportLaunchError(byte[] message) {
        setResult(RESULT_CANCELED, new Intent().putExtra(ERROR, new String(message, StandardCharsets.UTF_8)));
    }

    public final void reportLaunchSuccess() {
        setResult(RESULT_OK);
    }

    @Override
    public void onBackPressed() {
        finish();
    }

    @Override
    protected void onDestroy() {
        boolean removePackage = isFinishing();
        super.onDestroy();
        String root = getIntent().getStringExtra(ROOT);
        if (!removePackage || root == null) return;
        Path directory = Paths.get(root);
        if (getCacheDir().toPath().equals(directory.getParent()) &&
            directory.getFileName().toString().startsWith(STAGING_PREFIX)) {
            new Thread(() -> MainActivity.removeExtractedPackage(directory),
                "zsharp-package-cleanup").start();
        }
    }
}
