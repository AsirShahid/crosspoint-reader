package dev.asir.crosspointrelay

import org.json.JSONObject

/**
 * The server's view of the library (GET /inbox/library): every book it can deliver, which of them
 * the reader is meant to have, and which have been sent.
 *
 * The choice lives on the server, not in this app, so the reader gets the same list whether it
 * syncs over Wi-Fi by itself or through the phone.
 */
data class Book(
    val id: String,
    val title: String,
    val author: String,
    val bytes: Long,
    /** Ticked by the user. Only matters while the shelf is in [ShelfMode.PICKS]. */
    val picked: Boolean,
    /** Seconds since the epoch when the book last went to the reader, or null. */
    val sentAt: Long?,
    /** "wifi" (the reader fetched it itself) or "phone" (relayed over Bluetooth). */
    val sentVia: String?,
    /** False when an older app fetched the book for the reader but never reported the hand-over. */
    val sentConfirmed: Boolean,
) {
    val sent: Boolean get() = sentAt != null
}

/** When the reader last asked the server which books it should have. */
data class ReaderSeen(val at: Long, val via: String, val agent: String) {
    /** The firmware version, when the reader asked over Wi-Fi and named itself. */
    val firmware: String? get() = agent.removePrefix("CrossPoint-ESP32-").takeIf { it != agent && it.isNotBlank() }
}

enum class ShelfMode { ALL, PICKS }

enum class BookFilter { ALL, PICKED, WAITING, SENT }

data class Library(val mode: ShelfMode, val books: List<Book>, val reader: ReaderSeen?) {
    /** True when the reader is meant to have this book. */
    fun wanted(book: Book): Boolean = mode == ShelfMode.ALL || book.picked

    val wanted: List<Book> get() = books.filter(::wanted)
    val picked: List<Book> get() = books.filter { it.picked }
    val sent: List<Book> get() = books.filter { it.sent }
    /** Meant for the reader and not sent yet: what the next Sync Books brings. */
    val waiting: List<Book> get() = books.filter { wanted(it) && !it.sent }

    fun shown(filter: BookFilter, query: String): List<Book> {
        val q = query.trim().lowercase()
        return books.filter { b ->
            when (filter) {
                BookFilter.ALL -> true
                BookFilter.PICKED -> b.picked
                BookFilter.WAITING -> wanted(b) && !b.sent
                BookFilter.SENT -> b.sent
            } && (q.isEmpty() || b.title.lowercase().contains(q) || b.author.lowercase().contains(q))
        }
    }

    fun withMode(mode: ShelfMode): Library = copy(mode = mode)

    fun withPicked(ids: Collection<String>, picked: Boolean): Library {
        val set = ids.toSet()
        return copy(books = books.map { if (it.id in set) it.copy(picked = picked) else it })
    }

    fun withSent(id: String, via: String, at: Long): Library =
        copy(books = books.map { if (it.id == id) it.copy(sentAt = at, sentVia = via, sentConfirmed = true) else it })

    companion object {
        /** Null when [json] is not a library listing. Entries without an id are skipped. */
        fun parse(json: String): Library? {
            val root = runCatching { JSONObject(json) }.getOrNull() ?: return null
            val arr = root.optJSONArray("books") ?: return null
            val books = (0 until arr.length()).mapNotNull { i ->
                val b = arr.optJSONObject(i) ?: return@mapNotNull null
                val id = b.optString("id")
                if (id.isEmpty()) return@mapNotNull null
                val sent = b.optJSONObject("sent")
                Book(
                    id = id,
                    title = b.optString("title").ifEmpty { id },
                    author = b.optString("author"),
                    bytes = b.optLong("bytes", 0L),
                    picked = b.optBoolean("chosen", false),
                    sentAt = sent?.optLong("at", 0L)?.takeIf { it > 0 },
                    sentVia = sent?.optString("via")?.takeIf { it.isNotEmpty() },
                    sentConfirmed = sent?.optBoolean("confirmed", true) ?: true,
                )
            }
            val reader = root.optJSONObject("reader")?.let {
                val at = it.optLong("at", 0L)
                if (at > 0) ReaderSeen(at, it.optString("via"), it.optString("agent")) else null
            }
            val mode = if (root.optString("mode") == "chosen") ShelfMode.PICKS else ShelfMode.ALL
            return Library(mode, books, reader)
        }
    }
}

/** The book id inside a transfer path ("/inbox/book/<percent-encoded id>"), or null for any other path. */
fun bookIdOf(path: String): String? {
    val prefix = "/inbox/book/"
    if (!path.startsWith(prefix) || path.length == prefix.length) return null
    return runCatching { java.net.URLDecoder.decode(path.substring(prefix.length).replace("+", "%2B"), "UTF-8") }.getOrNull()
}

fun sizeText(bytes: Long): String = when {
    bytes <= 0 -> ""
    bytes >= 1_048_576 -> "%.1f MB".format(bytes / 1_048_576.0)
    else -> "${(bytes / 1024).coerceAtLeast(1)} KB"
}

fun totalSizeText(books: Collection<Book>): String = sizeText(books.sumOf { it.bytes })

/** "wifi" and "phone" as the user reads them. */
fun viaText(via: String?): String = when (via) {
    "wifi" -> "Wi-Fi"
    "phone" -> "Bluetooth"
    else -> ""
}
