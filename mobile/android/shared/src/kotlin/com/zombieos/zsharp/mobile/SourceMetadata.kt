package com.zombieos.zsharp.mobile

import java.io.IOException

/** Use the same settings parser for the launcher, library and VM. No scripts run here. */
internal object SourceMetadata {
    @JvmStatic
    private external fun parse(settings: ByteArray): ByteArray?

    fun read(settings: ByteArray, kind: Int): PlayerPackage {
        val raw = try {
            System.loadLibrary("SDL3")
            System.loadLibrary("zsharp_android_vm")
            parse(settings)
        } catch (error: UnsatisfiedLinkError) {
            throw IOException("This player cannot read source packages.", error)
        } ?: throw IOException("Invalid project.zsettings in the source package.")
        val result = raw.toString(Charsets.UTF_8)
        if (result.startsWith('\u0000')) {
            throw IOException(result.drop(1).ifEmpty { "Invalid project.zsettings." })
        }
        val fields = result.split('\u0000', limit = 3)
        if (fields.size != 3 || !fields[0].matches(Regex("[a-z0-9_]{1,255}"))) {
            throw IOException("Invalid source package identity.")
        }
        return PlayerPackage(fields[0], fields[1], fields[2].ifBlank { fields[0] }, kind, source = true)
    }
}
