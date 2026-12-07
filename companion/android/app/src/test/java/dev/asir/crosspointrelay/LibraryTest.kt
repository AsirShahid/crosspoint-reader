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
        assertEquals(listOf("Three", "Four"), library.shown(BookFilter.ALL, "  b ").map { it.title }) // author match
        assertEquals(listOf("Three"), library.shown(BookFilter.ALL, "THREE").map { it.title })
        assertEquals(emptyList<String>(), library.shown(BookFilter.SENT, "two").map { it.title })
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
    fun sizesReadNaturally() {
        assertEquals("", sizeText(0))
        assertEquals("1 KB", sizeText(100))
        assertEquals("908 KB", sizeText(930581))
        assertEquals("1.0 MB", sizeText(1048576))
        assertEquals("44.3 MB", sizeText(46451917))
        assertEquals("Wi-Fi", viaText("wifi"))
        assertEquals("Bluetooth", viaText("phone"))
    }
}
