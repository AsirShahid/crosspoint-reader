package dev.asir.crosspointrelay

import org.json.JSONObject
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class BookPlanTest {
    private fun book(id: String, path: String = "A/$id/$id.epub", bytes: Long = 1000) =
        """{"id":"$id","path":"$path","source":"mirror","title":"T $id","url":"/inbox/book/$id.epub","bytes":$bytes}"""

    private fun manifest(vararg books: String) = """{"v":1,"books":[${books.joinToString(",")}]}"""

    private fun ids(plan: String): List<String> {
        val arr = JSONObject(plan).getJSONArray("books")
        return (0 until arr.length()).map { arr.getJSONObject(it).getString("id") }
    }

    @Test
    fun sendAllKeepsEveryBookInOrder() {
        val plan = BookPlan.build(manifest(book("a"), book("b"), book("c")), BookPlan.Choice(true, emptySet()))
        assertEquals(listOf("a", "b", "c"), ids(plan!!))
    }

    @Test
    fun chosenKeepsOnlyTickedBooksInManifestOrder() {
        val plan = BookPlan.build(manifest(book("a"), book("b"), book("c")), BookPlan.Choice(false, setOf("c", "a")))
        assertEquals(listOf("a", "c"), ids(plan!!))
    }

    @Test
    fun nothingChosenIsAnEmptyPlanNotEverything() {
        val plan = BookPlan.build(manifest(book("a"), book("b")), BookPlan.Choice(false, emptySet()))
        assertEquals(emptyList<String>(), ids(plan!!))
    }

    @Test
    fun aChosenIdTheServerNoLongerListsIsIgnored() {
        val plan = BookPlan.build(manifest(book("a")), BookPlan.Choice(false, setOf("a", "gone")))
        assertEquals(listOf("a"), ids(plan!!))
    }

    @Test
    fun bookObjectsPassThroughUntouched() {
        val plan = JSONObject(BookPlan.build(manifest(book("a", bytes = 4242)), BookPlan.Choice(true, emptySet()))!!)
        val b = plan.getJSONArray("books").getJSONObject(0)
        assertEquals("/inbox/book/a.epub", b.getString("url"))
        assertEquals("A/a/a.epub", b.getString("path"))
        assertEquals(4242L, b.getLong("bytes"))
        assertEquals(1, plan.getInt("v"))
    }

    @Test
    fun notAManifestGivesNull() {
        assertNull(BookPlan.build("<html>502</html>", BookPlan.Choice(true, emptySet())))
        assertNull(BookPlan.build("""{"v":1}""", BookPlan.Choice(true, emptySet())))
    }

    @Test
    fun planStaysUnderTheReadersLimits() {
        val many = (1..900).map { book("book-%04d".format(it) + "x".repeat(200)) }
        val plan = BookPlan.build(manifest(*many.toTypedArray()), BookPlan.Choice(true, emptySet()))!!
        val n = ids(plan).size
        assertTrue("capped at ${BookPlan.MAX_BOOKS} books (was $n)", n <= BookPlan.MAX_BOOKS)
        assertTrue("under the reader's 256 KiB manifest limit (was ${plan.length})", plan.length < 256 * 1024)
        assertTrue(n > 0)
        // The ones that fit are the first ones in order, never a truncated entry.
        assertEquals(many.take(n).map { JSONObject(it).getString("id") }, ids(plan))
    }

    @Test
    fun entriesReadTitleAuthorFromThePathWhenTheManifestHasNone() {
        val e = BookPlan.entries(manifest(
            """{"id":"k1","path":"Adrian Tchaikovsky/Children of Ruin/Children of Ruin.epub","title":"Children of Ruin","bytes":567414}""",
            """{"id":"k2","path":"Loose.epub"}""",
            """{"path":"no-id.epub"}""",
        ))
        assertEquals(2, e.size)
        assertEquals("Adrian Tchaikovsky", e[0].author)
        assertEquals("Children of Ruin", e[0].title)
        assertEquals(567414L, e[0].bytes)
        assertEquals("Loose", e[1].title)
        assertEquals("", e[1].author)
        assertNotNull(e[1])
    }
}
