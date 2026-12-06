package dev.asir.crosspointrelay

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class ProtocolTest {
    private fun roundTrip(message: String, mtu: Int): String? {
        val r = Protocol.Reassembler()
        var out: String? = null
        for (f in Protocol.frames(message, mtu)) out = r.accept(f) ?: out
        return out
    }

    @Test
    fun smallMessageIsOneFrameWithLastBit() {
        val frames = Protocol.frames("""{"t":"bye"}""", 247)
        assertEquals(1, frames.size)
        assertEquals(0x80, frames[0][0].toInt() and 0xFF)
    }

    @Test
    fun framesFitTheMtuAndCount() {
        val msg = "x".repeat(1000)
        val frames = Protocol.frames(msg, 23) // 19 payload bytes per frame
        assertTrue(frames.all { it.size <= 23 - 3 })
        assertEquals((1000 + 18) / 19, frames.size)
        frames.forEachIndexed { i, f ->
            assertEquals(i and 0x7F, f[0].toInt() and 0x7F)
            assertEquals(i == frames.lastIndex, (f[0].toInt() and 0x80) != 0)
        }
    }

    @Test
    fun roundTripsAcrossMtusAndUtf8() {
        val msg = """{"t":"res","id":7,"s":200,"b":{"progress":"/body/DocFragment[12]/body/p[3]/text().0","percentage":0.4251,"device":"Café ✓"}}"""
        for (mtu in listOf(23, 50, 185, 247, 517)) assertEquals(msg, roundTrip(msg, mtu))
    }

    @Test
    fun indexWrapsPast127() {
        val msg = "y".repeat(19 * 200) // 200 frames at MTU 23: the 7-bit index wraps once
        assertEquals(200, Protocol.frames(msg, 23).size)
        assertEquals(msg, roundTrip(msg, 23))
    }

    @Test
    fun oversizedMessageIsDroppedNotTruncated() {
        assertNull(roundTrip("q".repeat(Protocol.MAX_MESSAGE + 1), 247))
    }

    @Test
    fun lostFrameDropsTheMessageAndNextOneStillWorks() {
        val r = Protocol.Reassembler()
        val frames = Protocol.frames("a".repeat(100), 23)
        frames.forEachIndexed { i, f -> if (i != 2) assertNull(r.accept(f)) }
        val next = """{"t":"bye"}"""
        var got: String? = null
        for (f in Protocol.frames(next, 23)) got = r.accept(f) ?: got
        assertEquals(next, got)
    }

    @Test
    fun relayOnlyAllowsProgressPaths() {
        val c = KosyncClient(object : Login {
            override val serverUrl = "https://example.invalid"
            override val username = "u"
            override val authKey = "k"
            override val inboxToken = "t"
            override val hasInboxToken = true
            override val hasLogin = true
        })
        assertTrue(c.allowed("GET", "/syncs/progress/abc123?position_kinds=locator,percentage"))
        assertTrue(c.allowed("PUT", "/syncs/progress"))
        assertTrue(c.allowed("GET", "/users/auth"))
        assertEquals(false, c.allowed("PUT", "/users/create"))
        assertEquals(false, c.allowed("GET", "/api/v1/bookmarks/abc"))
        assertEquals(false, c.allowed("DELETE", "/syncs/progress"))
    }

    @Test
    fun aChunkStaysInsideOneMessageAtEveryMtu() {
        // base64 grows 3 bytes to 4, plus the small JSON envelope around it.
        val chunk = ByteArray(Protocol.CHUNK_BYTES) { 'x'.code.toByte() }
        val encoded = android.util.Base64.encodeToString(chunk, android.util.Base64.NO_WRAP)
        // Generous fixed widths for id and offset: {"t":"data","id":N,"o":M,"d":""}
        val envelope = """{"t":"data","id":4294967295,"o":4294967295,"d":""}""".length
        assertTrue(
            "chunk message must fit MAX_MESSAGE (was ${encoded.length + envelope})",
            encoded.length + envelope < Protocol.MAX_MESSAGE,
        )
    }

    @Test
    fun protocolAdvertisesTransferSupport() {
        // The reader enables book transfer only for a phone that says v2 in its hello.
        assertEquals(2, Protocol.VERSION)
    }
}
