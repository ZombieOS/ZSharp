package com.zombieos.zsharp.mobile

import android.app.Activity
import android.widget.LinearLayout

internal val packageVerification: PackageVerification? = null

/** Store installers deliver player upgrades through their own update mechanism. */
internal object PlayerUpdates {
    const val OFFER_SHORTCUT_ON_IMPORT = false

    @JvmStatic
    @Suppress("UNUSED_PARAMETER")
    fun attach(activity: Activity, layout: LinearLayout, checkOnStart: Boolean) = Unit
}
