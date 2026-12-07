package dev.asir.crosspointrelay

import android.app.Application
import android.app.NotificationChannel
import android.app.NotificationManager
import android.content.Context
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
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

    /** True (the default) sends every book the server lists, as protocol 2 always did. */
    var sendAllBooks: Boolean
        get() = prefs.getBoolean("sendAllBooks", true)
        set(v) = prefs.edit().putBoolean("sendAllBooks", v).apply()

    /** Ids of the books ticked in the picker; only used while [sendAllBooks] is off. */
    var chosenBookIds: Set<String>
        get() = runCatching {
            val arr = JSONArray(prefs.getString("chosenBookIds", "[]"))
            (0 until arr.length()).map { arr.getString(it) }.toSet()
        }.getOrDefault(emptySet())
        set(v) = prefs.edit().putString("chosenBookIds", JSONArray(v.toList()).toString()).apply()

    fun bookChoice() = BookPlan.Choice(sendAllBooks, chosenBookIds)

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
