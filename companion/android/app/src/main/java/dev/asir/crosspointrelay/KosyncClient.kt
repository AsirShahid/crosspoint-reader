package dev.asir.crosspointrelay

import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import org.json.JSONArray
import org.json.JSONObject
import org.json.JSONTokener
import java.net.HttpURLConnection
import java.net.URL

/**
 * Performs the reader's KOSync calls against the configured server with the stored login.
 * Only the progress endpoints (and the login check) are relayed: the reader can never reach
 * anything else through the phone.
 */
class KosyncClient(private val settings: Login) {
    data class Response(val status: Int, val body: Any?)

    companion object {
        /** Far above a real library listing (about 60 KB for 150 books) and a hard stop on a runaway answer. */
        const val MAX_MANIFEST_BYTES = 2 * 1024 * 1024
    }

    fun allowed(method: String, path: String): Boolean = when (method) {
        "GET" -> path.startsWith("/syncs/progress/") || path == "/users/auth"
        "PUT" -> path == "/syncs/progress"
        else -> false
    }

    /** status: the HTTP code; 0 when the server could not be reached; -2 for a refused request. */
    fun call(method: String, path: String, body: String?): Response {
        if (!allowed(method, path) || path.contains("..")) return Response(-2, null)
        if (!settings.hasLogin) return Response(401, null)
        return try {
            val conn = URL(settings.serverUrl + path).openConnection() as HttpURLConnection
            conn.requestMethod = method
            conn.connectTimeout = 10_000
            conn.readTimeout = 15_000
            conn.setRequestProperty("Accept", "application/vnd.koreader.v1+json")
            conn.setRequestProperty("x-auth-user", settings.username)
            conn.setRequestProperty("x-auth-key", settings.authKey)
            conn.setRequestProperty("User-Agent", "CrossPointRelay/${BuildConfig.VERSION_NAME}")
            if (body != null) {
                conn.doOutput = true
                conn.setRequestProperty("Content-Type", "application/json")
                conn.outputStream.use { it.write(body.toByteArray(Charsets.UTF_8)) }
            }
            val code = conn.responseCode
            val stream = if (code in 200..399) conn.inputStream else conn.errorStream
            val text = stream?.bufferedReader()?.use { it.readText() }.orEmpty()
            conn.disconnect()
            Response(code, parseJson(text))
        } catch (e: Exception) {
            Response(0, null)
        }
    }

    private fun parseJson(text: String): Any? {
        if (text.isBlank()) return null
        return runCatching {
            when (val v = JSONTokener(text).nextValue()) {
                is JSONObject, is JSONArray -> v
                else -> null
            }
        }.getOrNull()
    }

    /**
     * One JSON call to the book service under /inbox/, as text. status 0: server unreachable;
     * -1: the answer was larger than [MAX_MANIFEST_BYTES]. Only the fixed paths below go through
     * here; nothing the reader sends chooses the path.
     */
    private fun inbox(method: String, path: String, body: String?): Pair<Int, String?> {
        if (!settings.hasLogin) return 401 to null
        return try {
            val conn = URL(settings.serverUrl + path).openConnection() as HttpURLConnection
            conn.requestMethod = method
            conn.connectTimeout = 10_000
            conn.readTimeout = 30_000
            conn.setRequestProperty("x-auth-user", settings.username)
            conn.setRequestProperty("x-auth-key", settings.authKey)
            conn.setRequestProperty("User-Agent", "CrossPointRelay/${BuildConfig.VERSION_NAME}")
            if (body != null) {
                conn.doOutput = true
                conn.setRequestProperty("Content-Type", "application/json")
                conn.outputStream.use { it.write(body.toByteArray(Charsets.UTF_8)) }
            }
            val code = conn.responseCode
            if (code !in 200..299) {
                conn.disconnect()
                return code to null
            }
            val out = java.io.ByteArrayOutputStream()
            conn.inputStream.use { stream ->
                val buf = ByteArray(8192)
                while (true) {
                    val n = stream.read(buf)
                    if (n <= 0) break
                    out.write(buf, 0, n)
                    if (out.size() > MAX_MANIFEST_BYTES) {
                        conn.disconnect()
                        return -1 to null
                    }
                }
            }
            conn.disconnect()
            code to out.toString(Charsets.UTF_8.name())
        } catch (e: Exception) {
            0 to null
        }
    }

    /**
     * The books the reader is meant to have (/inbox/manifest), as text, for answering the reader's
     * plan request. The server has already narrowed it to the user's choice.
     */
    suspend fun fetchManifest(): Pair<Int, String?> = withContext(Dispatchers.IO) { inbox("GET", "/inbox/manifest", null) }

    /** Every book with its choice and sent state, for the Books screen. */
    suspend fun fetchLibrary(): Pair<Int, Library?> = withContext(Dispatchers.IO) {
        val (status, text) = inbox("GET", "/inbox/library", null)
        status to text?.let { Library.parse(it) }
    }

    /** Saves which books the reader gets. Returns the HTTP status (0: unreachable). */
    suspend fun putShelf(mode: ShelfMode, ids: Collection<String>): Int = withContext(Dispatchers.IO) {
        val body = JSONObject()
            .put("mode", if (mode == ShelfMode.PICKS) "chosen" else "all")
            .put("ids", JSONArray(ids.toList()))
        inbox("PUT", "/inbox/shelf", body.toString()).first
    }

    /** Tells the server a book was handed to the reader over Bluetooth, so every device sees it as sent. */
    suspend fun reportSent(id: String, bytes: Long): Int = withContext(Dispatchers.IO) {
        inbox("PUT", "/inbox/sent", JSONObject().put("id", id).put("bytes", bytes).toString()).first
    }

    /**
     * Opens a book-transfer stream (protocol 2): GET a path under /inbox/, handing each body chunk
     * to [onChunk] as it arrives so a large book never has to sit in memory on the phone.
     *
     * Uses the same x-auth-user/x-auth-key headers as a progress call, so no separate inbox token is
     * needed. [onMeta] runs before the body flows, so the reader learns the status and
     * Content-Length ahead of the first chunk. Both callbacks are suspend: they write to the BLE link.
     *
     * Returns the HTTP status, or 0 when the server was unreachable and -2 for a refused request.
     * Only GETs under /inbox/ are relayed: the reader can never use the phone as a general proxy.
     */
    suspend fun stream(
        path: String,
        onMeta: suspend (status: Int, length: Long?) -> Unit,
        onChunk: suspend (bytes: ByteArray) -> Boolean,
    ): Int = withContext(Dispatchers.IO) {
        if (!settings.hasLogin) return@withContext 401
        if (!path.startsWith("/inbox/") || path.contains("..") || path.length > 200) return@withContext -2
        try {
            val conn = URL(settings.serverUrl + path).openConnection() as HttpURLConnection
            conn.requestMethod = "GET"
            conn.connectTimeout = 10_000
            conn.readTimeout = 60_000
            conn.setRequestProperty("x-auth-user", settings.username)
            conn.setRequestProperty("x-auth-key", settings.authKey)
            conn.setRequestProperty("User-Agent", "CrossPointRelay/${BuildConfig.VERSION_NAME}")
            val code = conn.responseCode
            val length = conn.getHeaderField("Content-Length")?.toLongOrNull()
            onMeta(code, length)
            if (code !in 200..299) {
                conn.disconnect()
                return@withContext code
            }
            conn.inputStream.use { stream ->
                val buf = ByteArray(Protocol.CHUNK_BYTES)
                while (true) {
                    val n = stream.read(buf)
                    if (n <= 0) break
                    if (!onChunk(if (n == buf.size) buf.copyOf() else buf.copyOf(n))) {
                        conn.disconnect()
                        return@withContext -1  // the reader stopped accepting: abort the download
                    }
                }
            }
            conn.disconnect()
            code
        } catch (e: Exception) {
            0
        }
    }
}
