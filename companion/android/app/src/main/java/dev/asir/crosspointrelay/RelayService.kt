package dev.asir.crosspointrelay

import android.Manifest
import android.annotation.SuppressLint
import android.app.Notification
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.bluetooth.BluetoothManager
import android.bluetooth.le.ScanFilter
import android.bluetooth.le.ScanResult
import android.bluetooth.le.ScanSettings
import android.companion.AssociationInfo
import android.companion.CompanionDeviceService
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.content.pm.ServiceInfo
import android.graphics.drawable.Icon
import android.os.IBinder
import android.os.ParcelUuid
import android.os.SystemClock
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.launch
import kotlinx.coroutines.withTimeoutOrNull

/**
 * Runs one relay session in the foreground while the reader waits (seconds). Started by the
 * presence callback, the background scan, or the app's Connect button.
 */
class RelayService : Service() {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main)
    private var job: Job? = null

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (intent?.action == ACTION_STOP) {
            // Cancelling drops the Bluetooth link (RelaySession closes the GATT in its finally). The
            // reader keeps advertising on its summary screen, so hold off before any new session.
            val running = job?.isActive == true
            job?.cancel()
            job = null
            RelayStatus.set(null)
            lastFinishedAt = SystemClock.elapsedRealtime() + STOP_HOLD_MS - COOLDOWN_MS
            if (running) SyncLog.add(false, "Stopped from the phone")
            stopForeground(STOP_FOREGROUND_REMOVE)
            stopSelf()
            return START_NOT_STICKY
        }
        startForeground(
            NOTIFICATION_ID, notification(getString(R.string.syncing_with_reader)),
            ServiceInfo.FOREGROUND_SERVICE_TYPE_CONNECTED_DEVICE,
        )
        val settings = Settings(this)
        val address = intent?.getStringExtra(EXTRA_ADDRESS) ?: settings.readerAddress
        val reason = intent?.getStringExtra(EXTRA_REASON) ?: "?"
        val now = SystemClock.elapsedRealtime()
        when {
            job?.isActive == true -> return START_NOT_STICKY
            address == null || !settings.hasLogin || !hasConnectPermission(this) -> {
                if (address != null) SyncLog.add(false, "Reader found but the server login or Bluetooth permission is missing")
                stopSelf()
                return START_NOT_STICKY
            }
            // The reader stops advertising after "bye"; a late trigger for the same visit is not a new sync.
            now - lastFinishedAt < COOLDOWN_MS -> {
                stopSelf()
                return START_NOT_STICKY
            }
        }
        job = scope.launch {
            val manager = getSystemService(BluetoothManager::class.java)
            val device = manager.adapter.getRemoteDevice(address)
            // The notification names the book being sent and how far along it is.
            val progress = launch {
                var shown = ""
                RelayStatus.live.collect { live ->
                    val text = live?.title?.let { title ->
                        val total = live.totalBytes
                        if (total != null && total > 0) "Sending $title, ${live.sentBytes * 100 / total}%" else "Sending $title"
                    } ?: getString(R.string.syncing_with_reader)
                    if (text != shown) {
                        shown = text
                        getSystemService(NotificationManager::class.java).notify(NOTIFICATION_ID, notification(text))
                    }
                }
            }
            val outcome = withTimeoutOrNull(SESSION_LIMIT_MS) {
                RelaySession(this@RelayService, device, KosyncClient(settings)).run()
            } ?: RelaySession.Outcome(false, "Stopped after ${SESSION_LIMIT_MS / 3_600_000} hours", 0)
            progress.cancel()
            lastFinishedAt = SystemClock.elapsedRealtime()
            // Calls are logged one by one; only failures before any call need a line of their own.
            if (outcome.synced == 0) SyncLog.add(outcome.ok, "${outcome.summary} (via $reason)")
            stopForeground(STOP_FOREGROUND_REMOVE)
            stopSelf()
        }
        return START_NOT_STICKY
    }

    override fun onDestroy() {
        scope.cancel()
        super.onDestroy()
    }

    private fun notification(text: String): Notification =
        Notification.Builder(this, RelayApp.CHANNEL_SESSION)
            .setSmallIcon(R.drawable.ic_stat_sync)
            .setContentTitle(getString(R.string.app_name))
            .setContentText(text)
            .setOngoing(true)
            .addAction(
                Notification.Action.Builder(
                    Icon.createWithResource(this, R.drawable.ic_stat_sync), "Stop",
                    PendingIntent.getService(
                        this, 2, Intent(this, RelayService::class.java).setAction(ACTION_STOP),
                        PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT,
                    ),
                ).build(),
            )
            .build()

    companion object {
        private const val NOTIFICATION_ID = 1
        private const val EXTRA_ADDRESS = "address"
        private const val EXTRA_REASON = "reason"
        private const val ACTION_STOP = "dev.asir.crosspointrelay.STOP"
        private const val COOLDOWN_MS = 15_000L
        private const val STOP_HOLD_MS = 60_000L
        // A backstop, not a budget: a session ends when the reader says bye, goes quiet for a minute
        // or drops the link. This was two minutes, which cut off any book that took longer to send.
        private const val SESSION_LIMIT_MS = 4 * 3_600_000L
        @Volatile private var lastFinishedAt = -COOLDOWN_MS

        fun start(context: Context, address: String?, reason: String) {
            val intent = Intent(context, RelayService::class.java)
                .putExtra(EXTRA_ADDRESS, address)
                .putExtra(EXTRA_REASON, reason)
            runCatching { context.startForegroundService(intent) }
                .onFailure { SyncLog.add(false, "Could not start the relay ($reason): ${it.javaClass.simpleName}") }
        }

        /** Ends the running session. Safe when none is running. */
        fun stop(context: Context) {
            runCatching { context.startService(Intent(context, RelayService::class.java).setAction(ACTION_STOP)) }
        }

        fun hasConnectPermission(context: Context) =
            context.checkSelfPermission(Manifest.permission.BLUETOOTH_CONNECT) == PackageManager.PERMISSION_GRANTED
    }
}

/** The system binds this while the associated reader is in range (advertising). */
class PresenceService : CompanionDeviceService() {
    override fun onDeviceAppeared(associationInfo: AssociationInfo) {
        val address = associationInfo.deviceMacAddress?.toString()?.uppercase() ?: Settings(this).readerAddress
        RelayService.start(this, address, "presence")
    }
}

/** Results of the background scan for the reader's service UUID. */
class ScanReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        val results: List<ScanResult> = intent.getParcelableArrayListExtra(
            android.bluetooth.le.BluetoothLeScanner.EXTRA_LIST_SCAN_RESULT, ScanResult::class.java,
        ) ?: return
        val paired = Settings(context).readerAddress ?: return
        if (results.any { it.device.address.equals(paired, ignoreCase = true) }) {
            RelayService.start(context, paired, "scan")
        }
    }
}

class BootReceiver : BroadcastReceiver() {
    override fun onReceive(context: Context, intent: Intent) {
        if (Settings(context).readerAddress != null) Scanner.arm(context)
    }
}

/**
 * A filtered scan the system keeps running for us while the app is closed. It reports the reader
 * the first time its advertisement is seen again (CALLBACK_TYPE_FIRST_MATCH), in addition to the
 * companion presence callback, which can be slower to notice a reader that advertises for seconds.
 */
@SuppressLint("MissingPermission")
object Scanner {
    private const val REQUEST = 1

    private fun pendingIntent(context: Context): PendingIntent = PendingIntent.getBroadcast(
        context, REQUEST, Intent(context, ScanReceiver::class.java),
        PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_MUTABLE,
    )

    fun arm(context: Context): Boolean {
        if (context.checkSelfPermission(Manifest.permission.BLUETOOTH_SCAN) != PackageManager.PERMISSION_GRANTED) return false
        val scanner = context.getSystemService(BluetoothManager::class.java)?.adapter?.bluetoothLeScanner ?: return false
        val filter = ScanFilter.Builder().setServiceUuid(ParcelUuid(Protocol.SERVICE)).build()
        val first = ScanSettings.Builder()
            .setScanMode(ScanSettings.SCAN_MODE_LOW_POWER)
            .setCallbackType(ScanSettings.CALLBACK_TYPE_FIRST_MATCH)
            .build()
        val pi = pendingIntent(context)
        runCatching { scanner.stopScan(pi) }
        if (runCatching { scanner.startScan(listOf(filter), first, pi) }.getOrDefault(-1) == 0) return true
        // Controllers without filter offload refuse FIRST_MATCH; every match is then debounced by RelayService.
        val all = ScanSettings.Builder().setScanMode(ScanSettings.SCAN_MODE_LOW_POWER).build()
        return runCatching { scanner.startScan(listOf(filter), all, pi) }.getOrDefault(-1) == 0
    }

    fun disarm(context: Context) {
        if (context.checkSelfPermission(Manifest.permission.BLUETOOTH_SCAN) != PackageManager.PERMISSION_GRANTED) return
        val scanner = context.getSystemService(BluetoothManager::class.java)?.adapter?.bluetoothLeScanner ?: return
        runCatching { scanner.stopScan(pendingIntent(context)) }
    }
}
