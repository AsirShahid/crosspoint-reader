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

/** How the Books list is ordered. Size matters most over Bluetooth, where a small book is minutes and a large one is not practical. */
enum class BookSort(val label: String) { AUTHOR("Author"), TITLE("Title"), SMALLEST("Smallest"), LARGEST("Largest") }

data class Library(val mode: ShelfMode, val books: List<Book>, val reader: ReaderSeen?) {
    /** True when the reader is meant to have this book. */
    fun wanted(book: Book): Boolean = mode == ShelfMode.ALL || book.picked

    val wanted: List<Book> get() = books.filter(::wanted)
    val picked: List<Book> get() = books.filter { it.picked }
    val sent: List<Book> get() = books.filter { it.sent }
    /** Meant for the reader and not sent yet: what the next Sync Books brings. */
    val waiting: List<Book> get() = books.filter { wanted(it) && !it.sent }

    fun shown(filter: BookFilter, query: String, sort: BookSort = BookSort.AUTHOR): List<Book> {
        val q = query.trim().lowercase()
        val matching = books.filter { b ->
            when (filter) {
                BookFilter.ALL -> true
                BookFilter.PICKED -> b.picked
                BookFilter.WAITING -> wanted(b) && !b.sent
                BookFilter.SENT -> b.sent
            } && (q.isEmpty() || b.title.lowercase().contains(q) || b.author.lowercase().contains(q))
        }
        val byTitle = compareBy(String.CASE_INSENSITIVE_ORDER) { b: Book -> b.title }
        return matching.sortedWith(
            when (sort) {
                // Books without an author go after the ones that have one.
                BookSort.AUTHOR -> compareBy<Book> { it.author.isEmpty() }
                    .thenBy(String.CASE_INSENSITIVE_ORDER) { it.author }.then(byTitle)
                BookSort.TITLE -> byTitle.thenBy(String.CASE_INSENSITIVE_ORDER) { it.author }
                // A book whose size the server did not give goes last either way: it is neither small nor large.
                BookSort.SMALLEST -> compareBy<Book> { it.bytes <= 0 }.thenBy { it.bytes }.then(byTitle)
                BookSort.LARGEST -> compareBy<Book> { it.bytes <= 0 }.thenByDescending { it.bytes }.then(byTitle)
            },
        )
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

/**
 * How fast a book reaches the reader through this phone. Measured on the X4 Pro with a Pixel on
 * 2026-12-06: 930,581 bytes in 247 s and 567,414 bytes in 150 s, both 3.8 KB/s.
 */
const val BLUETOOTH_BYTES_PER_SECOND = 3770L

/**
 * How fast the reader downloads by itself over Wi-Fi. Measured the same night from the server's log:
 * three books, 7.9 MB, in 57 s from the reader asking for its list to the last byte.
 */
const val WIFI_BYTES_PER_SECOND = 139_000L

/** Roughly how long [bytes] take at [bytesPerSecond], in words: "about 4 min", "about 3 h 30 min", "about 37 hours". */
fun transferTimeText(bytes: Long, bytesPerSecond: Long): String {
    if (bytes <= 0) return ""
    val minutes = (bytes / bytesPerSecond + 30) / 60
    return when {
        minutes < 2 -> "about a minute"
        minutes < 60 -> "about $minutes min"
        minutes < 600 -> {
            val rounded = (minutes + 2) / 5 * 5 // to the nearest five minutes: the rate is an estimate
            "about ${rounded / 60} h" + (if (rounded % 60 != 0L) " ${rounded % 60} min" else "")
        }
        else -> "about ${(minutes + 30) / 60} hours"
    }
}

fun bluetoothTimeText(bytes: Long): String = transferTimeText(bytes, BLUETOOTH_BYTES_PER_SECOND)

fun wifiTimeText(bytes: Long): String = transferTimeText(bytes, WIFI_BYTES_PER_SECOND)

/** "wifi" and "phone" as the user reads them. */
fun viaText(via: String?): String = when (via) {
    "wifi" -> "Wi-Fi"
    "phone" -> "Bluetooth"
    else -> ""
}

/**
 * The phone log plus what the server saw the reader do by itself. A Wi-Fi Sync Books never passes
 * through this phone, so without this the Activity list would stop at the last Bluetooth transfer.
 * Books relayed over Bluetooth are already in [log], so only Wi-Fi deliveries are added.
 */
fun withServerActivity(log: List<SyncLog.Entry>, library: Library?): List<SyncLog.Entry> {
    if (library == null) return log
    val wifi = library.books.filter { it.sentVia == "wifi" && it.sentAt != null }.map {
        val size = sizeText(it.bytes)
        SyncLog.Entry(it.sentAt!! * 1000, true, "Reader fetched ${it.title}" + (if (size.isEmpty()) "" else " ($size)") + " over Wi-Fi")
    }
    val seen = library.reader?.takeIf { it.via == "wifi" }?.let {
        SyncLog.Entry(it.at * 1000, true, "Reader asked for its books over Wi-Fi" + (it.firmware?.let { f -> " (firmware $f)" } ?: ""))
    }
    return (log + wifi + listOfNotNull(seen)).sortedByDescending { it.at }
}
