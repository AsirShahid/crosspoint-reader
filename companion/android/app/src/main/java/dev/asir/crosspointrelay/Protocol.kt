package dev.asir.crosspointrelay

import java.io.ByteArrayOutputStream
import java.util.UUID

/**
 * The reader's GATT protocol (docs/ble-sync.md in the firmware repository).
 *
 * Messages are UTF-8 JSON split into frames. Byte 0 of a frame: bit 7 marks the last frame of the
 * message, bits 0-6 count frames from 0 (mod 128). The rest of the frame is the next slice.
 */
object Protocol {
    // 1: progress relay only. 2 adds streamed book transfer (docs/ble-book-transfer.md in the
    // firmware repository). The reader accepts either and upgrades itself from our hello.
    const val VERSION = 2
    // Version 1 readers ignore the transfer messages; the app falls back to the progress relay.
    const val MIN_VERSION = 1
    val SERVICE: UUID = UUID.fromString("15775fd0-4c21-4d3d-bb7c-43f7af860001")
    val INFO: UUID = UUID.fromString("15775fd0-4c21-4d3d-bb7c-43f7af860002")
    val TX: UUID = UUID.fromString("15775fd0-4c21-4d3d-bb7c-43f7af860003") // reader -> phone (notify)
    val RX: UUID = UUID.fromString("15775fd0-4c21-4d3d-bb7c-43f7af860004") // phone -> reader (write)
    val CCCD: UUID = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb")

    const val PREFERRED_MTU = 247
    const val MAX_MESSAGE = 4096
    /**
     * Payload bytes per transfer chunk. A chunk message is a small JSON envelope plus base64, and
     * base64 grows 3 bytes to 4, so this stays well under MAX_MESSAGE at every MTU.
     */
    const val CHUNK_BYTES = 1024
    private const val LAST = 0x80
    private const val INDEX_MASK = 0x7F

    /** Splits a message into frames that fit one ATT write at this MTU. */
    fun frames(message: String, mtu: Int): List<ByteArray> {
        val bytes = message.toByteArray(Charsets.UTF_8)
        val chunk = (minOf(mtu, PREFERRED_MTU) - 3 - 1).coerceAtLeast(1)
        val out = ArrayList<ByteArray>()
        var offset = 0
        var index = 0
        do {
            val len = minOf(chunk, bytes.size - offset)
            val last = offset + len >= bytes.size
            val frame = ByteArray(len + 1)
            frame[0] = ((index and INDEX_MASK) or (if (last) LAST else 0)).toByte()
            System.arraycopy(bytes, offset, frame, 1, len)
            out += frame
            offset += len
            index++
        } while (offset < bytes.size)
        return out
    }

    /** Joins notification frames back into messages. Not thread-safe: one per connection. */
    class Reassembler {
        private val buffer = ByteArrayOutputStream()
        private var nextIndex = 0
        private var broken = false

        /** Returns the finished message when this frame was its last one. */
        fun accept(frame: ByteArray): String? {
            if (frame.isEmpty()) return null
            val header = frame[0].toInt() and 0xFF
            val index = header and INDEX_MASK
            val last = (header and LAST) != 0
            if (index != nextIndex) {
                if (index == 0) {
                    // The previous message was abandoned; this frame starts a new one. Index 0 where
                    // 0 is expected is a new message or the 7-bit count wrapping inside a long one.
                    buffer.reset()
                    broken = false
                } else {
                    broken = true
                }
            }
            nextIndex = (index + 1) and INDEX_MASK
            if (!broken) {
                if (buffer.size() + frame.size - 1 > MAX_MESSAGE) broken = true
                else buffer.write(frame, 1, frame.size - 1)
            }
            if (!last) return null
            val done = if (broken) null else buffer.toString(Charsets.UTF_8.name())
            buffer.reset()
            broken = false
            nextIndex = 0
            return done
        }
    }
}
