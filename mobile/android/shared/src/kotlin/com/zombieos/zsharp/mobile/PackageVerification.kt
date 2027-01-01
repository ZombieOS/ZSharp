package com.zombieos.zsharp.mobile

import java.io.File
import java.io.InputStream

// Some Android downloaders append .bin to files without an extension.
internal fun isVerificationFile(name: String?) = name == "SIGNED" || name == "SIGNED.bin"

/** A successful first import returns the SHA-256 to recheck on offline launches. */
internal interface PackageVerification {
    fun verify(archive: File, signed: InputStream): String
    fun savedDigest(archive: File): String
}
