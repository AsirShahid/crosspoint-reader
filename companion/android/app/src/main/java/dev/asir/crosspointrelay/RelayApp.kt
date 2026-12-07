package dev.asir.crosspointrelay

import android.app.Application
import android.app.NotificationChannel
import android.app.NotificationManager
import android.content.Context
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.security.MessageDigest

class RelayApp : Application() {
    override fun onCreate() {
        super.onCreate()
        val nm = getSystemService(NotificationManager::class.java)
        nm.createNotificationChannel(
            NotificationChannel(CHANNEL_SESSION, getString(R.string.channel_session), NotificationManager.IMPORTANCE_MIN)
        )
        SyncLog.init(this)
        // Re-arm the background scan whenever the process starts (it does not survive a force stop).
        if (Settings(this).readerAddress != null) Scanner.arm(this)
    }

    companion object {
        const val CHANNEL_SESSION = "session"
    }
}

/** What the relay needs to call the sync server. */
interface Login {
    val serverUrl: String
    val username: String
    val authKey: String
    val hasLogin: Boolean
}

/** Server login and the paired reader. App-private storage; the password itself is never kept. */
class Settings(context: Context) : Login {
    private val prefs = context.getSharedPreferences("relay", Context.MODE_PRIVATE)

    override var serverUrl: String
        get() = prefs.getString("serverUrl", DEFAULT_SERVER) ?: DEFAULT_SERVER
        set(v) = prefs.edit().putString("serverUrl", v.trim().trimEnd('/')).apply()
    override var username: String
        get() = prefs.getString("username", "") ?: ""
        set(v) = prefs.edit().putString("username", v.trim()).apply()
    /** KOSync x-auth-key: MD5 of the password, the only form KOSync servers accept. */
    override var authKey: String
        get() = prefs.getString("authKey", "") ?: ""
        set(v) = prefs.edit().putString("authKey", v).apply()
    var readerAddress: String?
        get() = prefs.getString("readerAddress", null)
        set(v) = prefs.edit().putString("readerAddress", v).apply()
    var readerName: String?
        get() = prefs.getString("readerName", null)
        set(v) = prefs.edit().putString("readerName", v).apply()
    var associationId: Int
        get() = prefs.getInt("associationId", -1)
        set(v) = prefs.edit().putInt("associationId", v).apply()

    override val hasLogin: Boolean get() = username.isNotEmpty() && authKey.isNotEmpty()

    /** The order the Books list was last left in. */
    var bookSort: BookSort
        get() = runCatching { BookSort.valueOf(prefs.getString("bookSort", "") ?: "") }.getOrDefault(BookSort.AUTHOR)
        set(v) = prefs.edit().putString("bookSort", v.name).apply()

    /**
     * Picks made in 0.3.0, which kept them on the phone. They now live on the server; these are read
     * once to move them there (see [LibraryStore.refresh]) and then dropped.
     */
    val legacyPicks: Set<String>?
        get() {
            if (prefs.getBoolean("sendAllBooks", true)) return null
            return runCatching {
                val arr = JSONArray(prefs.getString("chosenBookIds", "[]"))
                (0 until arr.length()).map { arr.getString(it) }.toSet()
            }.getOrNull()?.takeIf { it.isNotEmpty() }
        }

    fun clearLegacyPicks() = prefs.edit().remove("sendAllBooks").remove("chosenBookIds").apply()

    companion object {
        const val DEFAULT_SERVER = "https://crosspoint.asir.dev"
        fun md5(text: String): String =
            MessageDigest.getInstance("MD5").digest(text.toByteArray(Charsets.UTF_8))
                .joinToString("") { "%02x".format(it) }
    }
}

/** What the relay did, newest first, kept to the last 100 entries in a small file. */
object SyncLog {
    data class Entry(val at: Long, val ok: Boolean, val text: String)

    private const val MAX = 100
    private lateinit var file: File
    private val _entries = MutableStateFlow<List<Entry>>(emptyList())
    val entries: StateFlow<List<Entry>> = _entries

    fun init(context: Context) {
        file = File(context.filesDir, "log.json")
        _entries.value = runCatching {
            val arr = JSONArray(file.readText())
            (0 until arr.length()).map { i ->
                val o = arr.getJSONObject(i)
                Entry(o.getLong("at"), o.getBoolean("ok"), o.getString("text"))
            }
        }.getOrDefault(emptyList())
    }

    @Synchronized
    fun add(ok: Boolean, text: String) {
        val list = (listOf(Entry(System.currentTimeMillis(), ok, text)) + _entries.value).take(MAX)
        _entries.value = list
        val arr = JSONArray()
        list.forEach { arr.put(JSONObject().put("at", it.at).put("ok", it.ok).put("text", it.text)) }
        runCatching { file.writeText(arr.toString()) }
    }
}

/** What the Books screen shows: the library as last loaded, plus whether a load or save is in flight. */
data class LibraryState(
    val library: Library? = null,
    val loading: Boolean = false,
    /** A problem to show; the last good [library] stays on screen underneath it. */
    val error: String? = null,
)

/**
 * The library and the user's choice, kept for the life of the process so turning or unfolding the
 * phone does not reload it. Changes show at once and are saved to the server a moment later; a save
 * that fails puts the server's version back and says so.
 */
object LibraryStore {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)
    private val _state = MutableStateFlow(LibraryState())
    val state: StateFlow<LibraryState> = _state
    private var saveJob: Job? = null
    private var loadJob: Job? = null

    fun refresh(settings: Settings) {
        if (!settings.hasLogin) {
            _state.value = LibraryState()
            return
        }
        if (loadJob?.isActive == true) return
        _state.update { it.copy(loading = true, error = null) }
        loadJob = scope.launch {
            val client = KosyncClient(settings)
            // Picks made in 0.3.0 are moved to the server once, before the first load reads them back.
            settings.legacyPicks?.let { picks ->
                if (client.putShelf(ShelfMode.PICKS, picks) in 200..299) settings.clearLegacyPicks()
            }
            val (status, library) = client.fetchLibrary()
            // A save still waiting to go out holds newer picks than the server has.
            if (saveJob?.isActive == true && library != null) {
                _state.update { it.copy(loading = false) }
                return@launch
            }
            _state.update {
                if (library != null) LibraryState(library)
                else it.copy(loading = false, error = loadError(status))
            }
        }
    }

    fun setMode(settings: Settings, mode: ShelfMode) = change(settings) { it.withMode(mode) }

    fun setPicked(settings: Settings, ids: Collection<String>, picked: Boolean) =
        change(settings) { it.withPicked(ids, picked) }

    /** A book finished going to the reader over Bluetooth; show it without waiting for a reload. */
    fun markSent(id: String) = _state.update { s ->
        s.copy(library = s.library?.withSent(id, "phone", System.currentTimeMillis() / 1000))
    }

    private fun change(settings: Settings, edit: (Library) -> Library) {
        val current = _state.value.library ?: return
        val next = edit(current)
        _state.update { it.copy(library = next, error = null) }
        // One save for a burst of taps, and always of the latest state, so two saves cannot arrive
        // at the server in the wrong order.
        saveJob?.cancel()
        saveJob = scope.launch {
            delay(400)
            val latest = _state.value.library ?: return@launch
            val status = KosyncClient(settings).putShelf(latest.mode, latest.picked.map { it.id })
            if (status !in 200..299) {
                _state.update { it.copy(error = "Could not save your choice (" + problem(status) + "). Showing what the server has.") }
                SyncLog.add(false, "Could not save your choice (" + problem(status) + ")")
                val (_, fresh) = KosyncClient(settings).fetchLibrary()
                if (fresh != null) _state.update { it.copy(library = fresh, loading = false) }
            }
        }
    }

    private fun loadError(status: Int): String = "Could not load your books: " + problem(status)

    private fun problem(status: Int): String = when (status) {
        0 -> "server unreachable"
        401 -> "the server refused the login"
        404 -> "the server does not have this feature yet"
        -1 -> "the answer was too large"
        else -> "HTTP $status"
    }
}

/** What the relay is doing right now, for the screens and the notification. Null: no session. */
data class Live(
    /** The reader's firmware version once it has said hello; empty before that. */
    val firmware: String = "",
    /** The book being sent, or null between requests. */
    val title: String? = null,
    val sentBytes: Long = 0,
    val totalBytes: Long? = null,
)

object RelayStatus {
    private val _live = MutableStateFlow<Live?>(null)
    val live: StateFlow<Live?> = _live
    fun set(live: Live?) {
        _live.value = live
    }
    fun update(edit: (Live) -> Live) = _live.update { it?.let(edit) }
}
