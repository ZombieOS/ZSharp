package com.zombieos.zsharp.mobile

object PlayNotificationTests {
    private const val PLAYER = "com.zombieos.zsharp.mobile"

    @JvmStatic
    fun main(args: Array<String>) {
        fun evaluate(
            reported: String? = PLAYER, installed: Long = 11, available: Int? = 12,
            last: Int = 0, optedIn: Boolean = true, enabled: Boolean = true
        ) = PlayNotificationPolicy.evaluate(PLAYER, reported, installed, available, last, optedIn, enabled)

        val none = PlayNotificationPolicy(false, false)
        val inAppOnly = PlayNotificationPolicy(true, false)
        val inAppAndNotification = PlayNotificationPolicy(true, true)
        check(evaluate(reported = null) == none)
        check(evaluate(reported = "$PLAYER.development") == none)
        check(evaluate(available = null) == none)
        check(evaluate(available = 11) == none)
        check(evaluate(available = 10) == none)
        check(evaluate(installed = 0) == none)
        check(evaluate(installed = 1L shl 32) == none)
        check(evaluate(available = -1) == none)
        check(evaluate(optedIn = false) == inAppOnly)
        check(evaluate(enabled = false) == inAppOnly)
        check(evaluate(last = 12) == inAppOnly)
        check(evaluate(last = 13) == inAppOnly)
        check(evaluate() == inAppAndNotification)
        check(evaluate(last = 12, available = 13) == inAppAndNotification)
        println("PASS: Play availability, package, version, opt-in, permission and notification deduplication")
    }
}
