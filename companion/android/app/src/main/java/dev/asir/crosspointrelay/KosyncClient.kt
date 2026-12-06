package dev.asir.crosspointrelay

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
}
