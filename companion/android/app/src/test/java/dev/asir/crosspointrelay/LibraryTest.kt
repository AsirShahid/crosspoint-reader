package dev.asir.crosspointrelay

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class LibraryTest {
    // The exact shape GET /inbox/library returns.
    private val json = """{"v":1,"mode":"chosen","books":[
        {"id":"A|One|One - A.epub","title":"One","author":"A","bytes":1048576,"chosen":true,
         "sent":{"at":1796613413,"via":"phone","confirmed":false,"bytes":1048576}},
        {"id":"A|Two|Two - A.epub","title":"Two","author":"A","bytes":2048,"chosen":true,"sent":null},
        {"id":"B|Three|Three - B.epub","title":"Three","author":"B","bytes":500,"chosen":false,
         "sent":{"at":1796600000,"via":"wifi","confirmed":true,"bytes":500}},
        {"id":"B|Four|Four - B.epub","title":"Four","author":"B","bytes":0,"chosen":false,"sent":null},
        {"title":"no id"}
      ],"reader":{"at":1796613300,"via":"wifi","agent":"CrossPoint-ESP32-2.1.0-ble.2","offered":2}}"""

    private val library = Library.parse(json)!!

    @Test
    fun parsesBooksModeAndReader() {
        assertEquals(ShelfMode.PICKS, library.mode)
        assertEquals(4, library.books.size) // the entry without an id is skipped
        val one = library.books[0]
        assertEquals("One", one.title)
        assertTrue(one.picked)
        assertTrue(one.sent)
        assertEquals("phone", one.sentVia)
        assertFalse(one.sentConfirmed)
        assertNull(library.books[1].sentAt)
        assertEquals("2.1.0-ble.2", library.reader!!.firmware)
        assertEquals("wifi", library.reader!!.via)
    }

    @Test
    fun notALibraryIsNull() {
        assertNull(Library.parse("<html>502 Bad Gateway</html>"))
        assertNull(Library.parse("""{"v":1}"""))
    }

    @Test
    fun aRelayAgentHasNoFirmwareVersion() {
        assertNull(ReaderSeen(1, "phone", "CrossPointRelay/0.4.0").firmware)
    }

    @Test
    fun picksModeWantsOnlyPickedBooks() {
        assertEquals(listOf("One", "Two"), library.wanted.map { it.title })
        assertEquals(listOf("Two"), library.waiting.map { it.title })
        assertEquals(listOf("One", "Three"), library.sent.map { it.title })
    }

    @Test
    fun everythingModeWantsEveryBook() {
        val all = library.withMode(ShelfMode.ALL)
        assertEquals(4, all.wanted.size)
        assertEquals(listOf("Two", "Four"), all.waiting.map { it.title })
        // The picks are kept for when the user switches back.
        assertEquals(2, all.picked.size)
    }

    @Test
    fun filtersAndSearch() {
        assertEquals(4, library.shown(BookFilter.ALL, "").size)
        assertEquals(listOf("One", "Two"), library.shown(BookFilter.PICKED, "").map { it.title })
        assertEquals(listOf("Two"), library.shown(BookFilter.WAITING, "").map { it.title })
        assertEquals(listOf("One", "Three"), library.shown(BookFilter.SENT, "").map { it.title })
        assertEquals(listOf("Four", "Three"), library.shown(BookFilter.ALL, "  b ").map { it.title }) // author match, by title within the author
        assertEquals(listOf("Three"), library.shown(BookFilter.ALL, "THREE").map { it.title })
        assertEquals(emptyList<String>(), library.shown(BookFilter.SENT, "two").map { it.title })
    }

    private fun b(title: String, author: String, bytes: Long, picked: Boolean = false) =
        Book("$author|$title", title, author, bytes, picked, null, null, true)

    private val shelf = Library(
        ShelfMode.PICKS,
        listOf(
            b("the Emperor's Soul", "brandon Sanderson", 354333, picked = true),
            b("Wind and Truth", "Brandon Sanderson", 46451917),
            b("Children of Time", "Adrian Tchaikovsky", 617200, picked = true),
            b("Zero Size", "Zed", 0),
            b("Loose File", "", 2000),
            b("Atomic Habits", "James Clear", 1312000),
            b("Children of Memory", "Adrian Tchaikovsky", 617200),
        ),
        null,
    )

    private fun titles(sort: BookSort, filter: BookFilter = BookFilter.ALL, query: String = "") =
        shelf.shown(filter, query, sort).map { it.title }

    @Test
    fun sortsByAuthorThenTitleIgnoringCaseWithAuthorlessBooksLast() {
        assertEquals(
            listOf("Children of Memory", "Children of Time", "the Emperor's Soul", "Wind and Truth", "Atomic Habits", "Zero Size", "Loose File"),
            titles(BookSort.AUTHOR),
        )
    }

    @Test
    fun sortsByTitleIgnoringCase() {
        assertEquals(
            listOf("Atomic Habits", "Children of Memory", "Children of Time", "Loose File", "the Emperor's Soul", "Wind and Truth", "Zero Size"),
            titles(BookSort.TITLE),
        )
    }

    @Test
    fun sortsBySizeBothWaysWithUnknownSizesLastAndTiesByTitle() {
        assertEquals(
            listOf("Loose File", "the Emperor's Soul", "Children of Memory", "Children of Time", "Atomic Habits", "Wind and Truth", "Zero Size"),
            titles(BookSort.SMALLEST),
        )
        assertEquals(
            listOf("Wind and Truth", "Atomic Habits", "Children of Memory", "Children of Time", "the Emperor's Soul", "Loose File", "Zero Size"),
            titles(BookSort.LARGEST),
        )
    }

    @Test
    fun sortingAppliesAfterTheFilterAndSearch() {
        assertEquals(listOf("the Emperor's Soul", "Children of Time"), titles(BookSort.SMALLEST, BookFilter.PICKED))
        assertEquals(listOf("Wind and Truth", "the Emperor's Soul"), titles(BookSort.LARGEST, query = "sanderson"))
        // With no order named the list is by author.
        assertEquals(titles(BookSort.AUTHOR), shelf.shown(BookFilter.ALL, "").map { it.title })
    }

    @Test
    fun pickingAndSendingChangeOnlyTheNamedBooks() {
        val picked = library.withPicked(listOf("B|Four|Four - B.epub", "not listed"), true)
        assertEquals(listOf("One", "Two", "Four"), picked.picked.map { it.title })
        val unpicked = picked.withPicked(listOf("A|One|One - A.epub"), false)
        assertEquals(listOf("Two", "Four"), unpicked.picked.map { it.title })
        val sent = library.withSent("A|Two|Two - A.epub", "phone", 1796620000)
        assertEquals(emptyList<String>(), sent.waiting.map { it.title })
        assertTrue(sent.books[1].sentConfirmed)
        assertEquals(1796620000L, sent.books[1].sentAt)
    }

    @Test
    fun bookIdComesBackOutOfATransferPath() {
        // What the server puts in a manifest url: quote(id, safe="").
        assertEquals(
            "Adrian Tchaikovsky|Children of Memory|Children of Memory - Adrian Tchaikovsky.epub",
            bookIdOf("/inbox/book/Adrian%20Tchaikovsky%7CChildren%20of%20Memory%7CChildren%20of%20Memory%20-%20Adrian%20Tchaikovsky.epub"),
        )
        assertEquals("C++ Primer|x.epub", bookIdOf("/inbox/book/C%2B%2B%20Primer%7Cx.epub"))
        assertEquals("a+b", bookIdOf("/inbox/book/a+b")) // a literal plus is not a space in a path
        assertNull(bookIdOf("/inbox/manifest"))
        assertNull(bookIdOf("/inbox/book/"))
        assertNotNull(bookIdOf("/inbox/book/x"))
    }

    @Test
    fun bluetoothTimeMatchesWhatWasMeasured() {
        // The two real transfers: 247 s and 150 s.
        assertEquals("about 4 min", bluetoothTimeText(930581))
        assertEquals("about 3 min", bluetoothTimeText(567414))
        assertEquals("about a minute", bluetoothTimeText(21714))
        assertEquals("about 2 min", bluetoothTimeText(354333))
        assertEquals("about 3 h 30 min", bluetoothTimeText(46_976_000))
        assertEquals("about 1 h", bluetoothTimeText(13_572_000))
        assertEquals("about 37 hours", bluetoothTimeText(498_000_000))
        assertEquals("", bluetoothTimeText(0))
    }

    @Test
    fun wifiTimeMatchesWhatWasMeasured() {
        assertEquals("about a minute", wifiTimeText(7_922_730)) // the three books that took 57 s
        assertEquals("about 6 min", wifiTimeText(46_976_000))
        assertEquals("about 1 h", wifiTimeText(498_000_000)) // the whole library
        assertEquals("", wifiTimeText(0))
    }

    @Test
    fun sizesReadNaturally() {
        assertEquals("", sizeText(0))
        assertEquals("1 KB", sizeText(100))
        assertEquals("908 KB", sizeText(930581))
        assertEquals("1.0 MB", sizeText(1048576))
        assertEquals("44.3 MB", sizeText(46451917))
        assertEquals("Wi-Fi", viaText("wifi"))
        assertEquals("Bluetooth", viaText("phone"))
    }

    @Test
    fun activityListsWifiSyncsTheServerSawNewestFirst() {
        // "Three" went over Wi-Fi at 1796600000; the reader last asked at 1796613300; the phone logged one entry between.
        val phone = SyncLog.Entry(1796606000_000, true, "Sent One (1.0 MB in 1 min)")
        val merged = withServerActivity(listOf(phone), library)
        assertEquals(3, merged.size) // Bluetooth delivery of "One" is not repeated from the server
        assertEquals("Reader asked for its books over Wi-Fi (firmware 2.1.0-ble.2)", merged[0].text)
        assertEquals(phone, merged[1])
        assertEquals("Reader fetched Three (1 KB) over Wi-Fi", merged[2].text)
        assertEquals(listOf(phone), withServerActivity(listOf(phone), null))
    }
}
