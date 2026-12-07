package dev.asir.crosspointrelay

import android.Manifest
import android.companion.AssociationInfo
import android.companion.AssociationRequest
import android.companion.BluetoothLeDeviceFilter
import android.companion.CompanionDeviceManager
import android.bluetooth.le.ScanFilter
import android.content.IntentSender
import android.content.pm.PackageManager
import android.os.Bundle
import android.os.ParcelUuid
import androidx.activity.ComponentActivity
import androidx.activity.compose.BackHandler
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.IntentSenderRequest
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.ui.Alignment
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.Button
import androidx.compose.material3.Checkbox
import androidx.compose.material3.RadioButton
import androidx.compose.material3.Card
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.dynamicDarkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.text.DateFormat
import java.util.Date

class MainActivity : ComponentActivity() {
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        enableEdgeToEdge()
        setContent {
            val context = LocalContext.current
            MaterialTheme(colorScheme = runCatching { dynamicDarkColorScheme(context) }.getOrDefault(darkColorScheme())) {
                Surface(Modifier.fillMaxSize()) {
                    var picking by remember { mutableStateOf(false) }
                    if (picking) BookPicker(this) { picking = false } else RelayScreen(this) { picking = true }
                }
            }
        }
    }
}

private val PERMISSIONS = arrayOf(
    Manifest.permission.BLUETOOTH_SCAN,
    Manifest.permission.BLUETOOTH_CONNECT,
    Manifest.permission.POST_NOTIFICATIONS,
)

@Composable
private fun RelayScreen(activity: ComponentActivity, onPickBooks: () -> Unit) {
    val settings = remember { Settings(activity) }
    val scope = rememberCoroutineScope()
    val log by SyncLog.entries.collectAsState()

    var url by remember { mutableStateOf(settings.serverUrl) }
    var user by remember { mutableStateOf(settings.username.ifEmpty { "asir" }) }
    var password by remember { mutableStateOf("") }
    var loginStatus by remember {
        mutableStateOf(if (settings.hasLogin) "Login saved" else "Enter your crosspoint-sync login")
    }
    var readerLabel by remember { mutableStateOf(readerText(settings)) }
    var pairStatus by remember { mutableStateOf("") }
    var sendAll by remember { mutableStateOf(settings.sendAllBooks) }
    var chosenCount by remember { mutableStateOf(settings.chosenBookIds.size) }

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
        readerLabel = readerText(settings)
        pairStatus = if (armed) "Paired. The relay now wakes when the reader looks for it." else "Paired, but the background scan did not start"
        SyncLog.add(true, "Paired with ${settings.readerName} ($address)")
        // The reader that is waiting right now gets its sync straight away.
        RelayService.start(activity, address, "pairing")
    }

    fun pair() {
        val filter = BluetoothLeDeviceFilter.Builder()
            .setScanFilter(ScanFilter.Builder().setServiceUuid(ParcelUuid(Protocol.SERVICE)).build())
            .build()
        val request = AssociationRequest.Builder().addDeviceFilter(filter).setSingleDevice(true).build()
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

    LazyColumn(
        Modifier.fillMaxSize().safeDrawingPadding().padding(horizontal = 16.dp),
        verticalArrangement = Arrangement.spacedBy(12.dp),
    ) {
        item {
            Spacer(Modifier.height(8.dp))
            Text("CrossPoint Relay", style = MaterialTheme.typography.headlineSmall)
            Text(
                "Carries your X4 Pro's reading position to your sync server over Bluetooth.",
                style = MaterialTheme.typography.bodyMedium,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
        }
        item {
            Section("Sync server") {
                OutlinedTextField(url, { url = it }, Modifier.fillMaxWidth(), label = { Text("Server URL") },
                    singleLine = true, keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Uri))
                OutlinedTextField(user, { user = it }, Modifier.fillMaxWidth(), label = { Text("Username") }, singleLine = true)
                OutlinedTextField(password, { password = it }, Modifier.fillMaxWidth(),
                    label = { Text(if (settings.hasLogin) "Password (saved; type to change)" else "Password") },
                    singleLine = true, visualTransformation = PasswordVisualTransformation(),
                    keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Password))
                Button(onClick = {
                    settings.serverUrl = url
                    settings.username = user
                    if (password.isNotEmpty()) settings.authKey = Settings.md5(password)
                    password = ""
                    loginStatus = "Checking..."
                    scope.launch {
                        val r = withContext(Dispatchers.IO) { KosyncClient(settings).call("GET", "/users/auth", null) }
                        loginStatus = when (r.status) {
                            in 200..299 -> "Login works"
                            401 -> "Wrong username or password"
                            0 -> "Server unreachable"
                            else -> "Server answered HTTP ${r.status}"
                        }
                    }
                }) { Text("Save and check") }
                Text(loginStatus, style = MaterialTheme.typography.bodySmall)
            }
        }
        item {
            Section("Books for the reader") {
                Text(
                    "What Sync Books on the reader brings over Bluetooth. Books already on its SD card are skipped either way.",
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
                Row(Modifier.fillMaxWidth().clickable { sendAll = true; settings.sendAllBooks = true }, verticalAlignment = Alignment.CenterVertically) {
                    RadioButton(selected = sendAll, onClick = { sendAll = true; settings.sendAllBooks = true })
                    Text("Everything on the server")
                }
                Row(Modifier.fillMaxWidth().clickable { sendAll = false; settings.sendAllBooks = false }, verticalAlignment = Alignment.CenterVertically) {
                    RadioButton(selected = !sendAll, onClick = { sendAll = false; settings.sendAllBooks = false })
                    Text("Only the books I choose ($chosenCount chosen)")
                }
                OutlinedButton(onClick = {
                    sendAll = false
                    settings.sendAllBooks = false
                    onPickBooks()
                }) { Text("Choose books") }
            }
        }
        item {
            Section("Reader") {
                Text(readerLabel)
                Text(
                    "To pair: on the reader set Settings > Connectivity > CrossPoint Sync > Sync Connection to " +
                        "Phone (Bluetooth), open a book and choose Sync Progress. While it says Waiting for phone, " +
                        "tap Pair reader.",
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
                Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    Button(onClick = {
                        val missing = PERMISSIONS.filter { activity.checkSelfPermission(it) != PackageManager.PERMISSION_GRANTED }
                        if (missing.isEmpty()) pair() else permissions.launch(missing.toTypedArray())
                    }) { Text(if (settings.readerAddress == null) "Pair reader" else "Pair again") }
                    OutlinedButton(
                        onClick = { RelayService.start(activity, settings.readerAddress, "button") },
                        enabled = settings.readerAddress != null,
                    ) { Text("Connect now") }
                }
                if (settings.readerAddress != null) {
                    TextButton(onClick = {
                        val address = settings.readerAddress
                        @Suppress("DEPRECATION")
                        if (address != null) runCatching { cdm.stopObservingDevicePresence(address) }
                        if (settings.associationId >= 0) runCatching { cdm.disassociate(settings.associationId) }
                        Scanner.disarm(activity)
                        settings.readerAddress = null
                        settings.readerName = null
                        settings.associationId = -1
                        readerLabel = readerText(settings)
                        pairStatus = "Forgotten"
                    }) { Text("Forget reader") }
                }
                if (pairStatus.isNotEmpty()) Text(pairStatus, style = MaterialTheme.typography.bodySmall)
            }
        }
        item { Text("Activity", style = MaterialTheme.typography.titleMedium) }
        if (log.isEmpty()) {
            item { Text("Nothing relayed yet.", color = MaterialTheme.colorScheme.onSurfaceVariant) }
        }
        items(log) { entry ->
            Column(Modifier.fillMaxWidth().padding(vertical = 2.dp)) {
                Text(
                    DateFormat.getDateTimeInstance(DateFormat.SHORT, DateFormat.SHORT).format(Date(entry.at)),
                    style = MaterialTheme.typography.labelSmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
                Text(
                    (if (entry.ok) "" else "Failed: ") + entry.text,
                    style = MaterialTheme.typography.bodyMedium,
                    color = if (entry.ok) MaterialTheme.colorScheme.onSurface else MaterialTheme.colorScheme.error,
                )
            }
        }
        item { Spacer(Modifier.height(24.dp)) }
    }
}

/** Full-screen list of the server's books with a tick box each; the choice is saved as you tap. */
@Composable
private fun BookPicker(activity: ComponentActivity, onDone: () -> Unit) {
    val settings = remember { Settings(activity) }
    BackHandler(onBack = onDone)
    var entries by remember { mutableStateOf<List<BookPlan.Entry>?>(null) }
    var error by remember { mutableStateOf<String?>(null) }
    var query by remember { mutableStateOf("") }
    var chosen by remember { mutableStateOf(settings.chosenBookIds) }

    LaunchedEffect(Unit) {
        val (status, text) = KosyncClient(settings).fetchManifest()
        val parsed = text?.takeIf { status in 200..299 }?.let { BookPlan.entries(it) }
        if (parsed == null) {
            error = when (status) {
                401 -> "Sign in under Sync server first"
                0 -> "Server unreachable. Check the connection and try again"
                else -> "The server did not send a book list (HTTP $status)"
            }
        } else {
            entries = parsed
            // A tick for a book the server no longer lists would silently count as chosen.
            val known = parsed.map { it.id }.toSet()
            chosen = chosen.intersect(known)
            settings.chosenBookIds = chosen
        }
    }

    fun save(next: Set<String>) {
        chosen = next
        settings.chosenBookIds = next
    }

    val list = entries
    val shown = remember(list, query) {
        val q = query.trim().lowercase()
        if (list == null) emptyList()
        else if (q.isEmpty()) list
        else list.filter { it.title.lowercase().contains(q) || it.author.lowercase().contains(q) }
    }

    Column(Modifier.fillMaxSize().safeDrawingPadding().padding(horizontal = 16.dp)) {
        Spacer(Modifier.height(8.dp))
        Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.SpaceBetween) {
            Column {
                Text("Choose books", style = MaterialTheme.typography.headlineSmall)
                Text("${chosen.size} chosen", style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
            }
            Button(onClick = onDone) { Text("Done") }
        }
        Spacer(Modifier.height(8.dp))
        when {
            error != null -> Text(error!!, color = MaterialTheme.colorScheme.error)
            list == null -> Text("Loading the library...")
            else -> {
                OutlinedTextField(query, { query = it }, Modifier.fillMaxWidth(), label = { Text("Search title or author") }, singleLine = true)
                Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    TextButton(onClick = { save(chosen + shown.map { it.id }) }) { Text("Tick shown (${shown.size})") }
                    TextButton(onClick = { save(chosen - shown.map { it.id }.toSet()) }) { Text("Untick shown") }
                }
                LazyColumn(Modifier.fillMaxSize()) {
                    items(shown, key = { it.id }) { e ->
                        val on = e.id in chosen
                        Row(
                            Modifier.fillMaxWidth().clickable { save(if (on) chosen - e.id else chosen + e.id) },
                            verticalAlignment = Alignment.CenterVertically,
                        ) {
                            Checkbox(checked = on, onCheckedChange = { save(if (on) chosen - e.id else chosen + e.id) })
                            Column(Modifier.padding(vertical = 4.dp)) {
                                Text(e.title, style = MaterialTheme.typography.bodyMedium)
                                val detail = listOf(e.author, sizeText(e.bytes)).filter { it.isNotEmpty() }.joinToString(" · ")
                                if (detail.isNotEmpty()) {
                                    Text(detail, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
                                }
                            }
                        }
                    }
                    item { Spacer(Modifier.height(24.dp)) }
                }
            }
        }
    }
}

private fun sizeText(bytes: Long): String = when {
    bytes <= 0 -> ""
    bytes >= 1_048_576 -> "%.1f MB".format(bytes / 1_048_576.0)
    else -> "${(bytes / 1024).coerceAtLeast(1)} KB"
}

private fun readerText(settings: Settings): String =
    settings.readerAddress?.let { "Paired: ${settings.readerName ?: "CrossPoint"} ($it)" } ?: "No reader paired"

@Composable
private fun Section(title: String, content: @Composable () -> Unit) {
    Card(Modifier.fillMaxWidth()) {
        Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            Text(title, style = MaterialTheme.typography.titleMedium)
            content()
        }
    }
}
