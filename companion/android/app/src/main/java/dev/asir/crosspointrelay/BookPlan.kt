package dev.asir.crosspointrelay

import org.json.JSONArray
import org.json.JSONObject

/**
 * Protocol 3: the phone decides which books the reader gets.
 *
 * The reader's Sync Books asks the phone for a "plan" instead of the whole server manifest. The
 * plan has exactly the manifest's shape (docs/ble-book-transfer.md), so the reader's own diff
 * against the SD card, download queue and checks are unchanged: it only ever sees fewer books.
 */
object BookPlan {
    /** The reader parses a manifest into memory in one piece and refuses more than this many books. */
    const val MAX_BOOKS = 512

    /** The reader's MAX_MANIFEST_BYTES is 256 KiB; stay clear of it so a plan is never refused. */
    const val MAX_BYTES = 240 * 1024

    /** One book as the picker shows it. */
    data class Entry(val id: String, val title: String, val author: String, val bytes: Long)

    /** What to send: everything the server lists, or only the ticked ids. */
    data class Choice(val sendAll: Boolean, val ids: Set<String>)

    /** The books of a server manifest, in manifest order. Entries without an id are skipped. */
    fun entries(manifest: String): List<Entry> {
        val books = books(manifest) ?: return emptyList()
        return (0 until books.length()).mapNotNull { i ->
            val b = books.optJSONObject(i) ?: return@mapNotNull null
            val id = b.optString("id")
            if (id.isEmpty()) return@mapNotNull null
            val path = b.optString("path")
            val title = b.optString("title").ifEmpty { path.substringAfterLast('/').substringBeforeLast('.') }
            // Manifest entries carry no author field; the server lays books out as Author/Title/file.
            val author = b.optString("author").ifEmpty { if (path.contains('/')) path.substringBefore('/') else "" }
            Entry(id, title, author, b.optLong("bytes", 0L))
        }
    }

    /**
     * The plan for [choice]: the manifest with only the chosen books, each book object passed
     * through untouched (path, url, bytes), in manifest order. Capped at [MAX_BOOKS] and
     * [MAX_BYTES]; a book that would overflow either is left for the next sync, never truncated.
     * Null when [manifest] is not a manifest.
     */
    fun build(manifest: String, choice: Choice): String? {
        val books = books(manifest) ?: return null
        val out = JSONArray()
        var size = PLAN_ENVELOPE
        for (i in 0 until books.length()) {
            val b = books.optJSONObject(i) ?: continue
            val id = b.optString("id")
            if (id.isEmpty()) continue
            if (!choice.sendAll && id !in choice.ids) continue
            val cost = b.toString().length + 1
            if (out.length() >= MAX_BOOKS || size + cost > MAX_BYTES) break
            out.put(b)
            size += cost
        }
        return JSONObject().put("v", 1).put("books", out).toString()
    }

    private const val PLAN_ENVELOPE = 20 // {"v":1,"books":[]}

    private fun books(manifest: String): JSONArray? {
        val root = runCatching { JSONObject(manifest) }.getOrNull() ?: return null
        return root.optJSONArray("books")
    }
}
