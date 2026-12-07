package dev.asir.crosspointrelay

import android.Manifest
import android.bluetooth.le.ScanFilter
import android.companion.AssociationInfo
import android.companion.AssociationRequest
import android.companion.BluetoothLeDeviceFilter
import android.companion.CompanionDeviceManager
import android.content.IntentSender
import android.content.pm.PackageManager
import android.os.Bundle
import android.os.ParcelUuid
import androidx.activity.ComponentActivity
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.IntentSenderRequest
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

class MainActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        setContent { RelayTheme { RelayRoot(this) } }
    }

    override fun onResume() {
        super.onResume()
        // Coming back to the app shows what the reader fetched in the meantime.
        LibraryStore.refresh(Settings(this))
    }
}

private val PERMISSIONS = arrayOf(
    Manifest.permission.BLUETOOTH_SCAN,
    Manifest.permission.BLUETOOTH_CONNECT,
    Manifest.permission.POST_NOTIFICATIONS,
)

/** Connects the screens in Screens.kt to the settings, the server and the reader. */
@Composable
private fun RelayRoot(activity: ComponentActivity) {
    val settings = remember { Settings(activity) }
    val scope = rememberCoroutineScope()
    val log by SyncLog.entries.collectAsState()
    val library by LibraryStore.state.collectAsState()
    val live by RelayStatus.live.collectAsState()

    var tab by rememberSaveable { mutableStateOf(if (settings.hasLogin) Tab.BOOKS else Tab.SETUP) }
    var query by rememberSaveable { mutableStateOf("") }
    var filter by rememberSaveable { mutableStateOf(BookFilter.ALL) }
    var sort by rememberSaveable { mutableStateOf(settings.bookSort) }
    var signedIn by remember { mutableStateOf(settings.hasLogin) }
    var loginStatus by remember { mutableStateOf("") }
    var readerAddress by remember { mutableStateOf(settings.readerAddress) }
    var pairStatus by remember { mutableStateOf("") }

    // A session that just ended may have sent books: load what the server recorded.
    LaunchedEffect(live == null) { if (live == null) LibraryStore.refresh(settings) }
    // Opening Activity shows what the reader fetched by itself over Wi-Fi since the last look.
    LaunchedEffect(tab) { if (tab == Tab.ACTIVITY) LibraryStore.refresh(settings) }

    val cdm = remember { activity.getSystemService(CompanionDeviceManager::class.java) }

    val chooser = rememberLauncherForActivityResult(ActivityResultContracts.StartIntentSenderForResult()) { result ->
        if (result.resultCode != android.app.Activity.RESULT_OK) pairStatus = "Pairing cancelled"
    }

    fun onAssociated(info: AssociationInfo) {
        val address = info.deviceMacAddress?.toString()?.uppercase()
        if (address == null) {
            pairStatus = "The system did not report the reader's address"
            return
        }
        settings.readerAddress = address
        settings.readerName = info.displayName?.toString() ?: "CrossPoint"
        settings.associationId = info.id
        @Suppress("DEPRECATION")
        runCatching { cdm.startObservingDevicePresence(address) }
            .onFailure { SyncLog.add(false, "Presence watch failed: ${it.message}") }
        val armed = Scanner.arm(activity)
        readerAddress = address
        pairStatus = if (armed) "Paired. The app now wakes when the reader looks for it." else "Paired, but the background scan did not start"
        SyncLog.add(true, "Paired with ${settings.readerName} ($address)")
        // The reader that is waiting right now gets its sync straight away.
        RelayService.start(activity, address, "pairing")
    }

    fun pair() {
        val deviceFilter = BluetoothLeDeviceFilter.Builder()
            .setScanFilter(ScanFilter.Builder().setServiceUuid(ParcelUuid(Protocol.SERVICE)).build())
            .build()
        val request = AssociationRequest.Builder().addDeviceFilter(deviceFilter).setSingleDevice(true).build()
        pairStatus = "Looking for a reader that is waiting for its phone..."
        cdm.associate(request, activity.mainExecutor, object : CompanionDeviceManager.Callback() {
            override fun onAssociationPending(intentSender: IntentSender) {
                chooser.launch(IntentSenderRequest.Builder(intentSender).build())
            }

            override fun onAssociationCreated(associationInfo: AssociationInfo) = onAssociated(associationInfo)

            override fun onFailure(error: CharSequence?) {
                pairStatus = "Pairing failed: ${error ?: "no reader found"}"
            }
        })
    }

    val permissions = rememberLauncherForActivityResult(ActivityResultContracts.RequestMultiplePermissions()) { granted ->
        if (granted[Manifest.permission.BLUETOOTH_CONNECT] == true && granted[Manifest.permission.BLUETOOTH_SCAN] == true) pair()
        else pairStatus = "Bluetooth permission is needed to reach the reader"
    }

    fun forget() {
        val address = settings.readerAddress
        @Suppress("DEPRECATION")
        if (address != null) runCatching { cdm.stopObservingDevicePresence(address) }
        if (settings.associationId >= 0) runCatching { cdm.disassociate(settings.associationId) }
        Scanner.disarm(activity)
        settings.readerAddress = null
        settings.readerName = null
        settings.associationId = -1
        readerAddress = null
        pairStatus = "Forgotten"
    }

    fun saveLogin(url: String, username: String, password: String) {
        settings.serverUrl = url
        settings.username = username
        if (password.isNotEmpty()) settings.authKey = Settings.md5(password)
        loginStatus = "Checking..."
        scope.launch {
            val r = withContext(Dispatchers.IO) { KosyncClient(settings).call("GET", "/users/auth", null) }
            signedIn = r.status in 200..299
            loginStatus = when (r.status) {
                in 200..299 -> "Login works"
                401 -> "Wrong username or password"
                0 -> "Server unreachable"
                else -> "The server answered HTTP ${r.status}"
            }
            if (signedIn) LibraryStore.refresh(settings)
        }
    }

    RelayScaffold(tab, { tab = it }) { current ->
        when (current) {
            Tab.BOOKS -> BooksScreen(
                state = library,
                signedIn = signedIn,
                live = live,
                onStop = { RelayService.stop(activity) },
                query = query,
                onQuery = { query = it },
                filter = filter,
                onFilter = { filter = it },
                sort = sort,
                onSort = {
                    sort = it
                    settings.bookSort = it
                },
                onMode = { mode ->
                    LibraryStore.setMode(settings, mode)
                    if (mode == ShelfMode.ALL && filter == BookFilter.PICKED) filter = BookFilter.ALL
                },
                onPick = { ids, picked -> LibraryStore.setPicked(settings, ids, picked) },
                onRefresh = { LibraryStore.refresh(settings) },
                onOpenSetup = { tab = Tab.SETUP },
            )
            Tab.ACTIVITY -> ActivityScreen(withServerActivity(log, library.library), live, onStop = { RelayService.stop(activity) })
            Tab.SETUP -> SetupScreen(
                ui = SetupUi(
                    serverUrl = settings.serverUrl,
                    username = settings.username,
                    signedIn = signedIn,
                    loginStatus = loginStatus,
                    readerPaired = readerAddress != null,
                    readerLabel = settings.readerName ?: "CrossPoint",
                    pairStatus = pairStatus,
                    appVersion = BuildConfig.VERSION_NAME,
                ),
                onSaveLogin = ::saveLogin,
                onPair = {
                    val missing = PERMISSIONS.filter { activity.checkSelfPermission(it) != PackageManager.PERMISSION_GRANTED }
                    if (missing.isEmpty()) pair() else permissions.launch(missing.toTypedArray())
                },
                onConnect = { RelayService.start(activity, settings.readerAddress, "button") },
                onForget = ::forget,
            )
        }
    }
}
