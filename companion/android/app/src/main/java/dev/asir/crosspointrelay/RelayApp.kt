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
    /**
     * The reader's inbox token (INBOX_TOKEN on the server, /plugins/hermes-inbox/config.json on the
     * card). Only book transfer uses it; progress sync works without it.
     */
    val inboxToken: String
    val hasInboxToken: Boolean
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
    /** Reader inbox token, for book transfer only. Empty until the user pastes it in. */
    override var inboxToken: String
        get() = prefs.getString("inboxToken", "") ?: ""
        set(v) = prefs.edit().putString("inboxToken", v.trim()).apply()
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
    override val hasInboxToken: Boolean get() = inboxToken.isNotEmpty()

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
