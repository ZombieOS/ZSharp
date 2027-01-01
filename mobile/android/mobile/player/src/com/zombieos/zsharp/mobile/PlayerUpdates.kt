package com.zombieos.zsharp.mobile

import android.Manifest
import android.app.Activity
import android.app.Application
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.job.JobInfo
import android.app.job.JobParameters
import android.app.job.JobScheduler
import android.app.job.JobService
import android.content.ActivityNotFoundException
import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.provider.Settings
import android.util.Log
import android.view.View
import android.widget.Button
import android.widget.LinearLayout
import android.widget.Switch
import android.widget.Toast
import com.google.android.play.core.appupdate.AppUpdateInfo
import com.google.android.play.core.appupdate.AppUpdateManagerFactory
import com.google.android.play.core.install.model.UpdateAvailability
import java.util.concurrent.Executor
import java.util.concurrent.TimeUnit

/** The Play edition only asks Google Play for availability. It never downloads an APK. */
internal object PlayerUpdates {
    const val OFFER_SHORTCUT_ON_IMPORT = false
    private const val CHANNEL = "player_updates"
    private const val ALERT = 4101
    private const val ENABLED = "enabled"
    private const val ASKED = "asked_for_permission"
    private const val LAST_ALERT = "last_alert"
    private const val TAG = "ZSharpUpdates"
    private val main = Handler(Looper.getMainLooper())
    private val executor = Executor { main.post(it) }

    @JvmStatic
    @Suppress("UNUSED_PARAMETER")
    fun attach(activity: Activity, layout: LinearLayout, checkOnStart: Boolean) {
        val update = Button(activity).apply {
            text = "Update in Google Play"
            visibility = View.GONE
            setOnClickListener { launch(activity, listing(activity)) }
        }
        var pending: Runnable? = null
        fun refresh() {
            pending?.run()
            pending = check(activity) { available ->
                if (!activity.isDestroyed && !activity.isFinishing) {
                    update.visibility = if (available) View.VISIBLE else View.GONE
                }
            }
        }
        val alerts = Switch(activity).apply {
            text = "Google Play update alerts"
            setOnClickListener {
                val prefs = preferences(activity)
                prefs.edit().putBoolean(ENABLED, isChecked).apply()
                if (isChecked) {
                    if (Build.VERSION.SDK_INT >= 33 && !prefs.getBoolean(ASKED, false) &&
                        activity.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED
                    ) {
                        isChecked = false
                        prefs.edit().putBoolean(ASKED, true).apply()
                        activity.requestPermissions(arrayOf(Manifest.permission.POST_NOTIFICATIONS), ALERT)
                        return@setOnClickListener
                    }
                    if (!canNotify(activity)) {
                        isChecked = false
                        val settings = if (activity.getSystemService(NotificationManager::class.java)?.areNotificationsEnabled() == true) {
                            Intent(Settings.ACTION_CHANNEL_NOTIFICATION_SETTINGS)
                                .putExtra(Settings.EXTRA_CHANNEL_ID, CHANNEL)
                        } else Intent(Settings.ACTION_APP_NOTIFICATION_SETTINGS)
                        launch(activity, settings.putExtra(Settings.EXTRA_APP_PACKAGE, activity.packageName))
                        return@setOnClickListener
                    }
                }
                schedule(activity)
                if (isChecked) refresh()
            }
        }
        layout.addView(update)
        layout.addView(alerts)
        // Returning from the permission dialog, Play or notification settings refreshes both controls.
        activity.application.registerActivityLifecycleCallbacks(object : Application.ActivityLifecycleCallbacks {
            override fun onActivityResumed(current: Activity) {
                if (current !== activity) return
                alerts.isChecked = enabled(activity)
                schedule(activity)
                update.visibility = View.GONE
                refresh()
            }
            override fun onActivityPaused(current: Activity) {
                if (current === activity) {
                    pending?.run()
                    pending = null
                }
            }
            override fun onActivityDestroyed(current: Activity) {
                if (current === activity) current.application.unregisterActivityLifecycleCallbacks(this)
            }
            override fun onActivityCreated(current: Activity, state: Bundle?) = Unit
            override fun onActivityStarted(current: Activity) = Unit
            override fun onActivityStopped(current: Activity) = Unit
            override fun onActivitySaveInstanceState(current: Activity, state: Bundle) = Unit
        })
    }

    private fun preferences(context: Context) = context.getSharedPreferences(CHANNEL, Context.MODE_PRIVATE)

    private fun canNotify(context: Context): Boolean {
        if (Build.VERSION.SDK_INT >= 33 &&
            context.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED
        ) return false
        val manager = context.getSystemService(NotificationManager::class.java) ?: return false
        if (!manager.areNotificationsEnabled()) return false
        if (manager.getNotificationChannel(CHANNEL) == null) {
            manager.createNotificationChannel(NotificationChannel(
                CHANNEL, "Player updates", NotificationManager.IMPORTANCE_DEFAULT
            ))
        }
        return (manager.getNotificationChannel(CHANNEL)?.importance ?: 0) > NotificationManager.IMPORTANCE_NONE
    }

    fun enabled(context: Context) = preferences(context).getBoolean(ENABLED, false) && canNotify(context)

    private fun schedule(context: Context) {
        val jobs = context.getSystemService(JobScheduler::class.java) ?: return
        if (!enabled(context)) {
            jobs.cancel(ALERT)
            context.getSystemService(NotificationManager::class.java)?.cancel(ALERT)
            return
        }
        if (jobs.getPendingJob(ALERT) != null) return
        val job = JobInfo.Builder(ALERT, ComponentName(context, PlayUpdateJob::class.java))
            .setRequiredNetworkType(JobInfo.NETWORK_TYPE_ANY)
            .setPeriodic(TimeUnit.HOURS.toMillis(12))
            .setPersisted(true)
            .build()
        try {
            if (jobs.schedule(job) != JobScheduler.RESULT_SUCCESS) Log.w(TAG, "Background checks unavailable")
        } catch (error: RuntimeException) {
            Log.w(TAG, "Background checks unavailable", error)
        }
    }

    private fun listing(context: Context) = Intent(
        Intent.ACTION_VIEW, Uri.parse("market://details?id=" + context.packageName)
    ).setPackage("com.android.vending")

    private fun launch(activity: Activity, intent: Intent) {
        try {
            activity.startActivity(intent)
        } catch (error: RuntimeException) {
            if (error !is ActivityNotFoundException && error !is SecurityException) throw error
            Toast.makeText(activity, "This action is unavailable on this device.", Toast.LENGTH_SHORT).show()
        }
    }

    // Tasks and notification decisions run on the main thread so simultaneous checks cannot post twice.
    fun check(context: Context, completed: (Boolean) -> Unit): Runnable {
        val app = context.applicationContext
        var active = true
        var callback: ((Boolean) -> Unit)? = completed
        val timeout = Runnable {
            if (active) callback?.invoke(false)
            active = false
            callback = null
        }
        main.postDelayed(timeout, 30_000L)
        try {
            AppUpdateManagerFactory.create(app).appUpdateInfo.addOnCompleteListener(executor) { task ->
                if (!active) return@addOnCompleteListener
                active = false
                main.removeCallbacks(timeout)
                val info = if (task.isSuccessful) task.result else null
                callback?.invoke(info != null && handleResult(app, info))
                callback = null
            }
        } catch (error: RuntimeException) {
            Log.d(TAG, "Cannot check Google Play on this device", error)
            main.removeCallbacks(timeout)
            main.post(timeout)
        }
        return Runnable {
            active = false
            callback = null
            main.removeCallbacks(timeout)
        }
    }

    @Suppress("DEPRECATION")
    private fun handleResult(context: Context, info: AppUpdateInfo): Boolean {
        val pkg = context.packageName
        val installed = try {
            context.packageManager.getPackageInfo(pkg, 0)
        } catch (_: PackageManager.NameNotFoundException) {
            return false
        }
        val current = if (Build.VERSION.SDK_INT >= 28) installed.longVersionCode else installed.versionCode.toLong()
        val code = if (info.updateAvailability() == UpdateAvailability.UPDATE_AVAILABLE) info.availableVersionCode() else null
        val prefs = preferences(context)
        val last = prefs.getInt(LAST_ALERT, 0)
        val optedIn = prefs.getBoolean(ENABLED, false)
        val decision = PlayNotificationPolicy.evaluate(
            pkg, info.packageName(), current, code, last, optedIn, optedIn && canNotify(context)
        )
        val manager = context.getSystemService(NotificationManager::class.java) ?: return decision.showUpdate
        if (!decision.showUpdate || code != last) manager.cancel(ALERT)
        if (decision.postAlert && code != null) {
            val openPlay = PendingIntent.getActivity(context, ALERT, listing(context), PendingIntent.FLAG_IMMUTABLE)
            val notification = Notification.Builder(context, CHANNEL)
                .setSmallIcon(android.R.drawable.stat_notify_sync_noanim)
                .setContentTitle("Z# Player update available")
                .setContentText("Tap to view the update in Google Play.")
                .setContentIntent(openPlay)
                .setTimeoutAfter(TimeUnit.DAYS.toMillis(1))
                .setAutoCancel(true)
                .build()
            try {
                manager.notify(ALERT, notification)
                prefs.edit().putInt(LAST_ALERT, code).apply()
            } catch (_: SecurityException) {
                // Permission can change during a check. Keep the in-app action available.
            }
        }
        return decision.showUpdate
    }
}

class PlayUpdateJob : JobService() {
    private var cancel: Runnable? = null

    override fun onStartJob(params: JobParameters): Boolean {
        if (!PlayerUpdates.enabled(this)) return false
        cancel = PlayerUpdates.check(this) {
            cancel = null
            jobFinished(params, false)
        }
        return true
    }

    override fun onStopJob(params: JobParameters): Boolean {
        cancel?.run()
        cancel = null
        return false
    }
}
