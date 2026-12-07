@file:OptIn(ExperimentalMaterial3Api::class)

package dev.asir.crosspointrelay

import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.List as ListIcon
import androidx.compose.material.icons.filled.CheckCircle
import androidx.compose.material.icons.filled.Clear
import androidx.compose.material.icons.filled.Refresh
import androidx.compose.material.icons.filled.Search
import androidx.compose.material.icons.filled.Warning
import androidx.compose.material.icons.filled.Settings as SettingsIcon
import androidx.compose.material3.Button
import androidx.compose.material3.Card
import androidx.compose.material3.CardDefaults
import androidx.compose.material3.Checkbox
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.ExperimentalMaterial3Api
import androidx.compose.material3.FilterChip
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Icon
import androidx.compose.material3.IconButton
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.NavigationBar
import androidx.compose.material3.NavigationBarItem
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Scaffold
import androidx.compose.material3.SegmentedButton
import androidx.compose.material3.SegmentedButtonDefaults
import androidx.compose.material3.SingleChoiceSegmentedButtonRow
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.dynamicDarkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.graphics.vector.path
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import java.text.SimpleDateFormat
import java.util.Calendar
import java.util.Date
import java.util.Locale

/*
 * The screens. Everything here is drawn from the values passed in and reports taps through the
 * callbacks, with no access to settings, the network or Bluetooth, so each screen can be rendered
 * in a test exactly as the phone shows it.
 */

enum class Tab(val label: String) { BOOKS("Books"), ACTIVITY("Activity"), SETUP("Setup") }

@Composable
fun RelayTheme(dynamic: Boolean = true, content: @Composable () -> Unit) {
    val context = LocalContext.current
    val scheme = if (dynamic) runCatching { dynamicDarkColorScheme(context) }.getOrDefault(darkColorScheme()) else darkColorScheme()
    MaterialTheme(colorScheme = scheme, content = content)
}

@Composable
fun RelayScaffold(tab: Tab, onTab: (Tab) -> Unit, content: @Composable (Tab) -> Unit) {
    Scaffold(
        bottomBar = {
            NavigationBar {
                Tab.entries.forEach { t ->
                    NavigationBarItem(
                        selected = t == tab,
                        onClick = { onTab(t) },
                        icon = {
                            Icon(
                                when (t) {
                                    Tab.BOOKS -> BookIcon
                                    Tab.ACTIVITY -> Icons.AutoMirrored.Filled.ListIcon
                                    Tab.SETUP -> Icons.Filled.SettingsIcon
                                },
                                contentDescription = null,
                            )
                        },
                        label = { Text(t.label) },
                    )
                }
            }
        },
    ) { padding ->
        // A phone column on a phone; the same column centred on an unfolded or tablet screen.
        Box(Modifier.fillMaxSize().padding(padding), contentAlignment = Alignment.TopCenter) {
            Box(Modifier.widthIn(max = 720.dp).fillMaxSize()) { content(tab) }
        }
    }
}

// ---------------------------------------------------------------------------------------- Books

@Composable
fun BooksScreen(
    state: LibraryState,
    signedIn: Boolean,
    live: Live?,
    query: String,
    onQuery: (String) -> Unit,
    filter: BookFilter,
    onFilter: (BookFilter) -> Unit,
    sort: BookSort,
    onSort: (BookSort) -> Unit,
    onMode: (ShelfMode) -> Unit,
    onPick: (ids: List<String>, picked: Boolean) -> Unit,
    onRefresh: () -> Unit,
    onOpenSetup: () -> Unit,
    now: Long = System.currentTimeMillis(),
    onStop: (() -> Unit)? = null,
) {
    val library = state.library
    val shown = remember(library, filter, query, sort) { library?.shown(filter, query, sort).orEmpty() }
    val picks = library?.mode == ShelfMode.PICKS

    LazyColumn(Modifier.fillMaxSize().padding(horizontal = 16.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
        item {
            ScreenTitle("Books") {
                if (signedIn) {
                    if (state.loading) {
                        CircularProgressIndicator(Modifier.padding(12.dp).size(22.dp), strokeWidth = 2.dp)
                    } else {
                        IconButton(onClick = onRefresh) { Icon(Icons.Filled.Refresh, contentDescription = "Reload") }
                    }
                }
            }
        }
        if (!signedIn) {
            item {
                Notice(
                    "Sign in first",
                    "Your books come from your sync server. Add its login on the Setup tab and they show up here.",
                    "Open Setup",
                    onOpenSetup,
                )
            }
            return@LazyColumn
        }
        state.error?.let { item { Problem(it, "Try again", onRefresh) } }
        if (library == null) {
            if (state.error == null) item { Text("Loading your books...", color = MaterialTheme.colorScheme.onSurfaceVariant) }
            return@LazyColumn
        }
        item { ShelfCard(library, onMode, now) }
        // The reader fixes its list when a sync starts, so a pick made now would otherwise look ignored.
        if (live != null) item { LiveCard(live, "Changes to your picks apply to the next Sync Books, not the one running.", onStop) }
        item {
            OutlinedTextField(
                query, onQuery, Modifier.fillMaxWidth(),
                placeholder = { Text("Search title or author") },
                leadingIcon = { Icon(Icons.Filled.Search, contentDescription = null) },
                trailingIcon = {
                    if (query.isNotEmpty()) {
                        IconButton(onClick = { onQuery("") }) { Icon(Icons.Filled.Clear, contentDescription = "Clear search") }
                    }
                },
                singleLine = true,
            )
        }
        item {
            ChipRow("Show") {
                Chip("All ${library.books.size}", filter == BookFilter.ALL) { onFilter(BookFilter.ALL) }
                if (picks) Chip("Picked ${library.picked.size}", filter == BookFilter.PICKED) { onFilter(BookFilter.PICKED) }
                Chip("Waiting ${library.waiting.size}", filter == BookFilter.WAITING) { onFilter(BookFilter.WAITING) }
                Chip("Sent ${library.sent.size}", filter == BookFilter.SENT) { onFilter(BookFilter.SENT) }
            }
        }
        item {
            ChipRow("Sort") { BookSort.entries.forEach { s -> Chip(s.label, sort == s) { onSort(s) } } }
        }
        // Ticking a whole search result or filter at once; with nothing narrowed, "Everything" does that.
        if (picks && shown.isNotEmpty() && (query.isNotBlank() || filter != BookFilter.ALL)) {
            item {
                Row(horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                    TextButton(onClick = { onPick(shown.map { it.id }, true) }) { Text("Pick these ${shown.size}") }
                    TextButton(onClick = { onPick(shown.map { it.id }, false) }) { Text("Unpick these") }
                }
            }
        }
        if (shown.isEmpty()) {
            item {
                Text(
                    when (filter) {
                        BookFilter.WAITING -> "Nothing is waiting. Every book meant for the reader has been sent."
                        BookFilter.SENT -> "Nothing has been sent to the reader yet."
                        BookFilter.PICKED -> "You have not picked any books yet."
                        BookFilter.ALL -> if (query.isBlank()) "The server has no books." else "No book matches \"${query.trim()}\"."
                    },
                    Modifier.padding(vertical = 12.dp),
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            }
        }
        items(shown, key = { it.id }) { book ->
            BookRow(book, picks, library.wanted(book), now) { onPick(listOf(book.id), it) }
            HorizontalDivider(color = MaterialTheme.colorScheme.outlineVariant.copy(alpha = 0.4f))
        }
        item { Spacer(Modifier.height(16.dp)) }
    }
}

@Composable
private fun ShelfCard(library: Library, onMode: (ShelfMode) -> Unit, now: Long) {
    val picks = library.mode == ShelfMode.PICKS
    Card(Modifier.fillMaxWidth()) {
        Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
            Text("What your reader gets", style = MaterialTheme.typography.titleMedium)
            SingleChoiceSegmentedButtonRow(Modifier.fillMaxWidth()) {
                SegmentedButton(!picks, { onMode(ShelfMode.ALL) }, SegmentedButtonDefaults.itemShape(0, 2)) { Text("Everything") }
                SegmentedButton(picks, { onMode(ShelfMode.PICKS) }, SegmentedButtonDefaults.itemShape(1, 2)) { Text("Only my picks") }
            }
            val wanted = library.wanted
            Text(
                when {
                    !picks -> "All ${wanted.size} books, ${totalSizeText(wanted)}"
                    wanted.isEmpty() -> "Nothing picked yet. Tick the books you want below."
                    else -> "${wanted.size} picked, ${totalSizeText(wanted)}"
                },
                style = MaterialTheme.typography.bodyLarge,
            )
            if (wanted.isNotEmpty()) {
                val waiting = library.waiting
                Text(
                    "${wanted.size - waiting.size} sent, ${waiting.size} waiting" +
                        (if (waiting.isNotEmpty()) " (${totalSizeText(waiting)})" else ""),
                    style = MaterialTheme.typography.bodyMedium,
                )
            }
            val reader = library.reader
            Text(
                if (reader == null) {
                    "The reader has not asked for its books yet."
                } else {
                    "The reader last asked for its books ${whenText(reader.at, now)} over ${viaText(reader.via)}" +
                        (reader.firmware?.let { " (firmware $it)" } ?: "") + "."
                },
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
            val waitingBytes = library.waiting.sumOf { it.bytes }
            // No-break spaces keep "about 7 h 50 min" on one line instead of splitting after the 7.
            val overWifi = wifiTimeText(waitingBytes).replace(' ', '\u00A0')
            val overBluetooth = bluetoothTimeText(waitingBytes).replace(' ', '\u00A0')
            Text(
                "Fetch them on the reader: Settings > Connectivity > Sync Books." + when {
                    waitingBytes <= 0 -> ""
                    overWifi == overBluetooth -> " The waiting books take $overWifi either way."
                    else -> " The waiting books take $overWifi over Wi-Fi and $overBluetooth over Bluetooth."
                },
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
        }
    }
}

@Composable
private fun BookRow(book: Book, picks: Boolean, wanted: Boolean, now: Long, onPicked: (Boolean) -> Unit) {
    Row(
        Modifier.fillMaxWidth().clickable(enabled = picks) { onPicked(!book.picked) }.padding(vertical = 6.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        if (picks) Checkbox(checked = book.picked, onCheckedChange = onPicked)
        Column(Modifier.weight(1f).padding(start = if (picks) 0.dp else 4.dp, end = 8.dp)) {
            Text(book.title, style = MaterialTheme.typography.bodyLarge, maxLines = 2, overflow = TextOverflow.Ellipsis)
            val detail = listOf(book.author, sizeText(book.bytes)).filter { it.isNotEmpty() }.joinToString(" · ")
            if (detail.isNotEmpty()) {
                Text(
                    detail, style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant, maxLines = 1, overflow = TextOverflow.Ellipsis,
                )
            }
        }
        val sentAt = book.sentAt
        if (sentAt != null) {
            Column(horizontalAlignment = Alignment.End) {
                Text(
                    if (book.sentConfirmed) "Sent" else "Sent?",
                    style = MaterialTheme.typography.labelLarge, color = MaterialTheme.colorScheme.primary,
                )
                Text(
                    if (book.sentConfirmed) listOf(shortWhenText(sentAt, now), viaText(book.sentVia)).filter { it.isNotEmpty() }.joinToString(", ")
                    else "not confirmed",
                    style = MaterialTheme.typography.labelSmall, color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            }
        } else if (wanted) {
            Text("Waiting", style = MaterialTheme.typography.labelLarge, color = MaterialTheme.colorScheme.tertiary)
        }
    }
}

/** One line of chips behind a short label, scrolling sideways when it does not fit. */
@Composable
private fun ChipRow(label: String, chips: @Composable () -> Unit) {
    Row(verticalAlignment = Alignment.CenterVertically) {
        Text(
            label, Modifier.width(44.dp), style = MaterialTheme.typography.labelLarge,
            color = MaterialTheme.colorScheme.onSurfaceVariant,
        )
        Row(Modifier.weight(1f).horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            chips()
        }
    }
}

@Composable
private fun Chip(label: String, selected: Boolean, onClick: () -> Unit) {
    FilterChip(selected = selected, onClick = onClick, label = { Text(label) })
}

// ------------------------------------------------------------------------------------- Activity

@Composable
fun ActivityScreen(entries: List<SyncLog.Entry>, live: Live?, now: Long = System.currentTimeMillis(), onStop: (() -> Unit)? = null) {
    LazyColumn(Modifier.fillMaxSize().padding(horizontal = 16.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
        item { ScreenTitle("Activity") }
        if (live != null) item { LiveCard(live, onStop = onStop) }
        if (entries.isEmpty()) {
            item {
                Text(
                    "Nothing yet. Every book and reading position that passes through this phone is listed here.",
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            }
        }
        var lastDay = ""
        entries.forEach { entry ->
            val day = dayText(entry.at, now)
            if (day != lastDay) {
                lastDay = day
                item {
                    Text(
                        day, Modifier.padding(top = 10.dp), style = MaterialTheme.typography.titleSmall,
                        color = MaterialTheme.colorScheme.primary,
                    )
                }
            }
            item {
                Row(Modifier.fillMaxWidth().padding(vertical = 4.dp)) {
                    Text(
                        timeText(entry.at), Modifier.width(76.dp), style = MaterialTheme.typography.bodySmall,
                        color = MaterialTheme.colorScheme.onSurfaceVariant,
                    )
                    Text(
                        entry.text, Modifier.weight(1f), style = MaterialTheme.typography.bodyMedium,
                        color = if (entry.ok) MaterialTheme.colorScheme.onSurface else MaterialTheme.colorScheme.error,
                    )
                }
            }
        }
        item { Spacer(Modifier.height(16.dp)) }
    }
}

// ---------------------------------------------------------------------------------------- Setup

data class SetupUi(
    val serverUrl: String,
    val username: String,
    val signedIn: Boolean,
    /** The result of the last Save and check, or empty. */
    val loginStatus: String,
    val readerPaired: Boolean,
    /** The reader's name when paired. */
    val readerLabel: String,
    val pairStatus: String,
    val appVersion: String,
)

@Composable
fun SetupScreen(
    ui: SetupUi,
    onSaveLogin: (url: String, username: String, password: String) -> Unit,
    onPair: () -> Unit,
    onConnect: () -> Unit,
    onForget: () -> Unit,
) {
    var url by remember { mutableStateOf(ui.serverUrl) }
    var user by remember { mutableStateOf(ui.username) }
    var password by remember { mutableStateOf("") }
    // Signed in: the form stays folded away until asked for.
    var editing by remember { mutableStateOf(!ui.signedIn) }

    LazyColumn(Modifier.fillMaxSize().padding(horizontal = 16.dp), verticalArrangement = Arrangement.spacedBy(12.dp)) {
        item { ScreenTitle("Setup") }
        item {
            Section("1. Sync server") {
                if (ui.signedIn) StatusLine(true, "Signed in as ${ui.username}", ui.serverUrl.removePrefix("https://"))
                else StatusLine(false, "Not signed in", "The same login the reader uses for CrossPoint Sync.")
                if (editing || !ui.signedIn) {
                    OutlinedTextField(
                        url, { url = it }, Modifier.fillMaxWidth(), label = { Text("Server address") },
                        singleLine = true, keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Uri),
                    )
                    OutlinedTextField(user, { user = it }, Modifier.fillMaxWidth(), label = { Text("Username") }, singleLine = true)
                    OutlinedTextField(
                        password, { password = it }, Modifier.fillMaxWidth(),
                        label = { Text(if (ui.signedIn) "New password (leave empty to keep)" else "Password") },
                        singleLine = true, visualTransformation = PasswordVisualTransformation(),
                        keyboardOptions = KeyboardOptions(keyboardType = KeyboardType.Password),
                    )
                    Button(onClick = {
                        onSaveLogin(url, user, password)
                        password = ""
                        editing = false
                    }) { Text("Save and check") }
                } else {
                    OutlinedButton(onClick = { editing = true }) { Text("Change login") }
                }
                if (ui.loginStatus.isNotEmpty()) Text(ui.loginStatus, style = MaterialTheme.typography.bodySmall)
            }
        }
        item {
            Section("2. Reader") {
                if (ui.readerPaired) StatusLine(true, "Paired with ${ui.readerLabel}", "This app wakes by itself when the reader asks for it.")
                else StatusLine(false, "No reader paired", "Needed only for syncing without Wi-Fi.")
                if (!ui.readerPaired) {
                    Step(1, "On the reader open Settings > Connectivity > CrossPoint Sync and set Sync Connection to Phone (Bluetooth).")
                    Step(2, "Open a book, open the reader menu and choose Sync Progress. The reader shows \"Waiting for phone...\".")
                    Step(3, "Tap Pair reader below and choose CrossPoint.")
                }
                Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    if (ui.readerPaired) {
                        Button(onClick = onConnect) { Text("Connect now") }
                        OutlinedButton(onClick = onPair) { Text("Pair again") }
                    } else {
                        Button(onClick = onPair) { Text("Pair reader") }
                    }
                }
                if (ui.readerPaired) TextButton(onClick = onForget) { Text("Forget this reader") }
                if (ui.pairStatus.isNotEmpty()) Text(ui.pairStatus, style = MaterialTheme.typography.bodySmall)
            }
        }
        item {
            Section("How syncing works") {
                Fact("On Wi-Fi", "The reader syncs by itself and this phone is not involved. On the reader: Settings > Connectivity > CrossPoint Sync > Sync Connection > Wi-Fi.")
                Fact("Without Wi-Fi", "Set Sync Connection to Phone (Bluetooth). Your reading position goes through this app, and so can a few books, slowly.")
                Fact("Books", "Choose them on the Books tab, then run Settings > Connectivity > Sync Books on the reader. It fetches what is not on its card yet.")
                Fact("Reader updates", "These always need Wi-Fi: Settings > System > Check for Updates.")
            }
        }
        item {
            Text(
                "CrossPoint Relay ${ui.appVersion}", Modifier.padding(bottom = 16.dp),
                style = MaterialTheme.typography.labelSmall, color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
        }
    }
}

// --------------------------------------------------------------------------------------- Shared

@Composable
private fun ScreenTitle(title: String, action: @Composable () -> Unit = {}) {
    Row(Modifier.fillMaxWidth().padding(top = 12.dp), verticalAlignment = Alignment.CenterVertically) {
        Text(title, Modifier.weight(1f), style = MaterialTheme.typography.headlineMedium)
        action()
    }
}

@Composable
private fun LiveCard(live: Live, note: String? = null, onStop: (() -> Unit)? = null) {
    Card(Modifier.fillMaxWidth(), colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.primaryContainer)) {
        Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            val title = live.title
            Text(
                if (title != null) "Sending $title" else "Reader connected" + (if (live.firmware.isNotEmpty()) " (firmware ${live.firmware})" else ""),
                style = MaterialTheme.typography.titleMedium, maxLines = 2, overflow = TextOverflow.Ellipsis,
            )
            if (title != null) {
                val total = live.totalBytes
                if (total != null && total > 0) {
                    LinearProgressIndicator(
                        progress = { (live.sentBytes.toFloat() / total).coerceIn(0f, 1f) },
                        modifier = Modifier.fillMaxWidth(),
                    )
                    Text("${sizeText(live.sentBytes).ifEmpty { "0 KB" }} of ${sizeText(total)}", style = MaterialTheme.typography.bodySmall)
                } else {
                    LinearProgressIndicator(Modifier.fillMaxWidth())
                }
            }
            if (note != null) Text(note, style = MaterialTheme.typography.bodySmall)
            // The reader ignores Back and Power during a Bluetooth sync, so this is the way out.
            if (onStop != null) OutlinedButton(onClick = onStop) { Text("Stop") }
        }
    }
}

@Composable
private fun Section(title: String, content: @Composable () -> Unit) {
    Card(Modifier.fillMaxWidth()) {
        Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(10.dp)) {
            Text(title, style = MaterialTheme.typography.titleMedium)
            content()
        }
    }
}

@Composable
private fun StatusLine(ok: Boolean, text: String, detail: String) {
    Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
        Icon(
            if (ok) Icons.Filled.CheckCircle else Icons.Filled.Warning, contentDescription = null,
            tint = if (ok) MaterialTheme.colorScheme.primary else MaterialTheme.colorScheme.tertiary,
        )
        Column {
            Text(text, style = MaterialTheme.typography.bodyLarge)
            if (detail.isNotEmpty()) {
                Text(detail, style = MaterialTheme.typography.bodySmall, color = MaterialTheme.colorScheme.onSurfaceVariant)
            }
        }
    }
}

@Composable
private fun Step(number: Int, text: String) {
    Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
        Text("$number.", style = MaterialTheme.typography.bodyMedium, fontWeight = FontWeight.Bold)
        Text(text, style = MaterialTheme.typography.bodyMedium)
    }
}

@Composable
private fun Fact(lead: String, text: String) {
    Column {
        Text(lead, style = MaterialTheme.typography.bodyMedium, fontWeight = FontWeight.Bold)
        Text(text, style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onSurfaceVariant)
    }
}

@Composable
private fun Notice(title: String, text: String, action: String, onAction: () -> Unit) {
    Section(title) {
        Text(text, style = MaterialTheme.typography.bodyMedium)
        Button(onClick = onAction) { Text(action) }
    }
}

@Composable
private fun Problem(text: String, action: String, onAction: () -> Unit) {
    Card(Modifier.fillMaxWidth(), colors = CardDefaults.cardColors(containerColor = MaterialTheme.colorScheme.errorContainer)) {
        Column(Modifier.padding(16.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
            Text(text, style = MaterialTheme.typography.bodyMedium, color = MaterialTheme.colorScheme.onErrorContainer)
            OutlinedButton(onClick = onAction) { Text(action) }
        }
    }
}

/** A book, for the Books tab: the Material "book" glyph, which is not in the core icon set. */
private val BookIcon: ImageVector by lazy {
    ImageVector.Builder("Book", 24.dp, 24.dp, 24f, 24f).apply {
        path(fill = SolidColor(Color.Black)) {
            moveTo(18f, 2f)
            horizontalLineTo(6f)
            curveToRelative(-1.1f, 0f, -2f, 0.9f, -2f, 2f)
            verticalLineToRelative(16f)
            curveToRelative(0f, 1.1f, 0.9f, 2f, 2f, 2f)
            horizontalLineToRelative(12f)
            curveToRelative(1.1f, 0f, 2f, -0.9f, 2f, -2f)
            verticalLineTo(4f)
            curveToRelative(0f, -1.1f, -0.9f, -2f, -2f, -2f)
            close()
            moveTo(6f, 4f)
            horizontalLineToRelative(5f)
            verticalLineToRelative(8f)
            lineToRelative(-2.5f, -1.5f)
            lineTo(6f, 12f)
            verticalLineTo(4f)
            close()
        }
    }.build()
}

// ----------------------------------------------------------------------------------------- Time

private fun sameDay(a: Long, b: Long): Boolean {
    val ca = Calendar.getInstance().apply { timeInMillis = a }
    val cb = Calendar.getInstance().apply { timeInMillis = b }
    return ca.get(Calendar.YEAR) == cb.get(Calendar.YEAR) && ca.get(Calendar.DAY_OF_YEAR) == cb.get(Calendar.DAY_OF_YEAR)
}

internal fun timeText(atMillis: Long): String = SimpleDateFormat("h:mm a", Locale.getDefault()).format(Date(atMillis))

/** "Today", "Yesterday" or "Dec 6": the heading a day's entries sit under. */
internal fun dayText(atMillis: Long, now: Long): String = when {
    sameDay(atMillis, now) -> "Today"
    sameDay(atMillis, now - 86_400_000L) -> "Yesterday"
    else -> SimpleDateFormat("MMM d", Locale.getDefault()).format(Date(atMillis))
}

/** A moment as a phrase: "today at 10:16 PM", "yesterday at 9:02 AM", "on Dec 6". [atSeconds] is epoch seconds. */
internal fun whenText(atSeconds: Long, now: Long): String {
    val at = atSeconds * 1000
    return when {
        sameDay(at, now) -> "today at ${timeText(at)}"
        sameDay(at, now - 86_400_000L) -> "yesterday at ${timeText(at)}"
        else -> "on " + SimpleDateFormat("MMM d", Locale.getDefault()).format(Date(at))
    }
}

/** The same moment in a few characters, for a list row: "10:16 PM" today, otherwise "Dec 6". */
internal fun shortWhenText(atSeconds: Long, now: Long): String {
    val at = atSeconds * 1000
    return if (sameDay(at, now)) timeText(at) else SimpleDateFormat("MMM d", Locale.getDefault()).format(Date(at))
}
