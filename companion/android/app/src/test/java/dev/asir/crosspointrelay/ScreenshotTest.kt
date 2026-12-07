package dev.asir.crosspointrelay

import androidx.compose.runtime.Composable
import com.github.takahirom.roborazzi.captureRoboImage
import org.junit.Test
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import org.robolectric.annotation.GraphicsMode

/**
 * Renders every screen to a PNG (app/build/outputs/roborazzi) with the real layout code, so a
 * change can be looked at before it is installed. The build server has no phone or emulator; this
 * is how the screens get seen at all. Sizes: a Pixel-class phone, and the unfolded inner screen.
 */
@RunWith(RobolectricTestRunner::class)
@GraphicsMode(GraphicsMode.Mode.NATIVE)
@Config(sdk = [34], qualifiers = "w412dp-h915dp-420dpi")
class ScreenshotTest {
    // 2026-12-06 22:20 in the test JVM's zone; the sample times below sit shortly before it.
    private val now = 1796613600_000L

    private fun book(n: Int, title: String, author: String, bytes: Long, picked: Boolean = false, sentAt: Long? = null,
                     via: String? = null, confirmed: Boolean = true) =
        Book("id$n", title, author, bytes, picked, sentAt, via, confirmed)

    private val books = listOf(
        book(1, "Children of Memory", "Adrian Tchaikovsky", 930581, picked = true, sentAt = 1796613413, via = "phone"),
        book(2, "Children of Ruin", "Adrian Tchaikovsky", 567414, picked = true),
        book(3, "Children of Time", "Adrian Tchaikovsky", 617200, picked = true, sentAt = 1796527000, via = "wifi"),
        book(4, "Ageless: The New Science of Getting Older Without Getting Old", "Andrew Steele", 4812000),
        book(5, "Wind and Truth", "Brandon Sanderson", 46451917, picked = true),
        book(6, "The Three-Body Problem", "Cixin Liu", 520328, sentAt = 1796440000, via = "wifi"),
        book(7, "Atomic Habits", "James Clear", 1312000),
        book(8, "Red Rising", "Pierce Brown", 415710, picked = true, sentAt = 1796613000, via = "phone", confirmed = false),
        book(9, "Project Hail Mary", "Andy Weir", 1204000),
        book(10, "The Code Breaker", "Walter Isaacson", 51800000),
    )
    private val reader = ReaderSeen(1796613300, "wifi", "CrossPoint-ESP32-2.1.0-ble.4")

    private fun shot(name: String, content: @Composable () -> Unit) =
        captureRoboImage("build/outputs/roborazzi/$name.png") { RelayTheme(dynamic = false) { content() } }

    @Composable
    private fun Books(library: Library?, live: Live? = null, signedIn: Boolean = true, error: String? = null,
                      filter: BookFilter = BookFilter.ALL, query: String = "", sort: BookSort = BookSort.AUTHOR) {
        RelayScaffold(Tab.BOOKS, {}) {
            BooksScreen(LibraryState(library, error = error), signedIn, live, query, {}, filter, {}, sort, {}, {}, { _, _ -> }, {}, {}, now, onStop = if (live != null) ({}) else null)
        }
    }

    @Test
    fun booksSmallestFirst() = shot("10-books-smallest-first") { Books(Library(ShelfMode.PICKS, books, reader), sort = BookSort.SMALLEST) }

    @Test
    fun booksPicks() = shot("1-books-picks") { Books(Library(ShelfMode.PICKS, books, reader)) }

    @Test
    fun booksEverything() = shot("2-books-everything") { Books(Library(ShelfMode.ALL, books, reader)) }

    @Test
    fun booksSending() = shot("3-books-sending") {
        Books(Library(ShelfMode.PICKS, books, reader), live = Live("2.1.0-ble.4", "Children of Ruin", 262144, 567414), filter = BookFilter.WAITING)
    }

    @Test
    fun booksSignedOut() = shot("4-books-signed-out") { Books(null, signedIn = false) }

    @Test
    fun booksError() = shot("5-books-error") { Books(null, error = "Could not load your books: server unreachable") }

    @Test
    fun activity() = shot("6-activity") {
        RelayScaffold(Tab.ACTIVITY, {}) {
            ActivityScreen(
                listOf(
                    SyncLog.Entry(now - 4 * 60_000, true, "Sent Children of Memory (908 KB in 3 min 12s)"),
                    SyncLog.Entry(now - 8 * 60_000, true, "Told the reader which 5 books it should have"),
                    SyncLog.Entry(now - 9 * 60_000, true, "Saved your place in Children of Time (42.1%)"),
                    SyncLog.Entry(now - 3 * 3_600_000, false, "Sending Wind and Truth stopped at 1.2 MB: the Bluetooth link stopped"),
                    SyncLog.Entry(now - 26 * 3_600_000, true, "Gave the reader the saved place: 18.0%, last from CrossPoint"),
                    SyncLog.Entry(now - 27 * 3_600_000, true, "Paired with CrossPoint (AA:BB:CC:DD:EE:FF)"),
                ),
                live = null, now = now,
            )
        }
    }

    private fun setup(signedIn: Boolean, paired: Boolean) = SetupUi(
        serverUrl = "https://crosspoint.asir.dev", username = if (signedIn) "asir" else "", signedIn = signedIn,
        loginStatus = if (signedIn) "Login works" else "", readerPaired = paired, readerLabel = "CrossPoint",
        pairStatus = "", appVersion = "0.4.0",
    )

    @Test
    fun setupDone() = shot("7-setup-done") {
        RelayScaffold(Tab.SETUP, {}) { SetupScreen(setup(signedIn = true, paired = true), { _, _, _ -> }, {}, {}, {}) }
    }

    @Test
    fun setupNew() = shot("8-setup-new") {
        RelayScaffold(Tab.SETUP, {}) { SetupScreen(setup(signedIn = false, paired = false), { _, _, _ -> }, {}, {}, {}) }
    }

    @Test
    @Config(sdk = [34], qualifiers = "w840dp-h900dp-420dpi")
    fun booksUnfolded() = shot("9-books-unfolded") { Books(Library(ShelfMode.PICKS, books, reader)) }
}
