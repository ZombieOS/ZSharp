package com.zombieos.zsharp.mobile

/** A missing or unconfirmed Play result must never trigger an update alert. */
internal data class PlayNotificationPolicy(val showUpdate: Boolean, val postAlert: Boolean) {
    companion object {
        fun evaluate(
            packageName: String,
            reportedPackage: String?,
            installedCode: Long,
            availableCode: Int?,
            lastAlertCode: Int,
            optedIn: Boolean,
            notificationsEnabled: Boolean
        ): PlayNotificationPolicy {
            if (packageName != reportedPackage || installedCode <= 0 ||
                availableCode == null || availableCode <= installedCode
            ) return PlayNotificationPolicy(false, false)
            return PlayNotificationPolicy(true, optedIn && notificationsEnabled && availableCode > lastAlertCode)
        }
    }
}
