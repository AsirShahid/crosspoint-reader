package dev.asir.crosspointrelay

import android.annotation.SuppressLint
import android.bluetooth.BluetoothDevice
import android.bluetooth.BluetoothGatt
import android.bluetooth.BluetoothGattCallback
import android.bluetooth.BluetoothGattCharacteristic
import android.bluetooth.BluetoothGattDescriptor
import android.bluetooth.BluetoothProfile
import android.content.Context
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull
import org.json.JSONObject

/**
 * One relay session with the reader: connect, subscribe, say hello, then answer the reader's
 * requests until it says bye or the link drops. Android allows one GATT operation at a time, so
 * every write waits for its callback before the next.
 */
@SuppressLint("MissingPermission") // BLUETOOTH_CONNECT is checked before a session starts.
class RelaySession(
    private val context: Context,
    private val device: BluetoothDevice,
    private val client: KosyncClient,
    /** Which books the reader may be sent (protocol 3 plan). Read at each request, so a change in the app applies at once. */
    private val bookChoice: () -> BookPlan.Choice = { BookPlan.Choice(true, emptySet()) },
) {
    sealed interface Op {
        data class Connection(val status: Int, val state: Int) : Op
        data class Mtu(val mtu: Int, val status: Int) : Op
        data class Services(val status: Int) : Op
        data class DescriptorWrite(val status: Int) : Op
        data class Write(val status: Int) : Op
    }

    data class Outcome(val ok: Boolean, val summary: String, val synced: Int)

    private val ops = Channel<Op>(Channel.UNLIMITED)
    private val messages = Channel<String?>(Channel.UNLIMITED) // null: link dropped
    private val reassembler = Protocol.Reassembler()
    private var mtu = 23
    private var gatt: BluetoothGatt? = null
    private var rx: BluetoothGattCharacteristic? = null

    private val callback = object : BluetoothGattCallback() {
        override fun onConnectionStateChange(g: BluetoothGatt, status: Int, newState: Int) {
            ops.trySend(Op.Connection(status, newState))
            if (newState == BluetoothProfile.STATE_DISCONNECTED) messages.trySend(null)
        }

        override fun onMtuChanged(g: BluetoothGatt, mtu: Int, status: Int) {
            ops.trySend(Op.Mtu(mtu, status))
        }

        override fun onServicesDiscovered(g: BluetoothGatt, status: Int) {
            ops.trySend(Op.Services(status))
        }

        override fun onDescriptorWrite(g: BluetoothGatt, d: BluetoothGattDescriptor, status: Int) {
            ops.trySend(Op.DescriptorWrite(status))
        }

        override fun onCharacteristicWrite(g: BluetoothGatt, c: BluetoothGattCharacteristic, status: Int) {
            ops.trySend(Op.Write(status))
        }

        override fun onCharacteristicChanged(g: BluetoothGatt, c: BluetoothGattCharacteristic, value: ByteArray) {
            if (c.uuid != Protocol.TX) return
            synchronized(reassembler) { reassembler.accept(value) }?.let { messages.trySend(it) }
        }
    }

    private suspend inline fun <reified T : Op> await(timeoutMs: Long): T? = withTimeoutOrNull(timeoutMs) {
        while (true) {
            val op = ops.receive()
            if (op is T) return@withTimeoutOrNull op
            if (op is Op.Connection && op.state == BluetoothProfile.STATE_DISCONNECTED) return@withTimeoutOrNull null
        }
        @Suppress("UNREACHABLE_CODE")
        null
    }

    suspend fun run(): Outcome {
        var synced = 0
        try {
            val g = device.connectGatt(context, false, callback, BluetoothDevice.TRANSPORT_LE)
                ?: return Outcome(false, "Could not open a Bluetooth connection", 0)
            gatt = g
            val conn = await<Op.Connection>(15_000)
            if (conn == null || conn.state != BluetoothProfile.STATE_CONNECTED || conn.status != BluetoothGatt.GATT_SUCCESS) {
                return Outcome(false, "Reader did not accept the connection", 0)
            }
            g.requestConnectionPriority(BluetoothGatt.CONNECTION_PRIORITY_HIGH)
            if (g.requestMtu(Protocol.PREFERRED_MTU)) {
                await<Op.Mtu>(5_000)?.let { if (it.status == BluetoothGatt.GATT_SUCCESS) mtu = it.mtu }
            }
            if (!g.discoverServices()) return Outcome(false, "Service discovery failed to start", 0)
            val services = await<Op.Services>(10_000)
            if (services?.status != BluetoothGatt.GATT_SUCCESS) return Outcome(false, "Service discovery failed", 0)
            val service = g.getService(Protocol.SERVICE) ?: return Outcome(false, "Not a CrossPoint reader", 0)
            val tx = service.getCharacteristic(Protocol.TX) ?: return Outcome(false, "Reader is missing TX", 0)
            rx = service.getCharacteristic(Protocol.RX) ?: return Outcome(false, "Reader is missing RX", 0)

            g.setCharacteristicNotification(tx, true)
            val cccd = tx.getDescriptor(Protocol.CCCD) ?: return Outcome(false, "Reader is missing CCCD", 0)
            if (g.writeDescriptor(cccd, BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE) != BluetoothGatt.GATT_SUCCESS) {
                return Outcome(false, "Could not subscribe", 0)
            }
            if (await<Op.DescriptorWrite>(5_000)?.status != BluetoothGatt.GATT_SUCCESS) {
                return Outcome(false, "Subscription refused", 0)
            }

            val hello = JSONObject().put("t", "hello").put("v", Protocol.VERSION).put("app", BuildConfig.VERSION_NAME)
            if (!send(hello.toString())) return Outcome(false, "Could not greet the reader", 0)

            var firmware = "?"
            while (true) {
                // The reader asks within seconds of the hello; a long silence means it is gone.
                val message = withTimeoutOrNull(60_000) { messages.receive() }
                    ?: return Outcome(synced > 0, if (synced > 0) "Link ended after $synced call(s)" else "Reader went quiet", synced)
                val msg = runCatching { JSONObject(message) }.getOrNull() ?: continue
                when (msg.optString("t")) {
                    "hello" -> firmware = msg.optString("fw", "?")
                    "req" -> {
                        if (handleRequest(msg)) synced++
                    }
                    "get" -> {
                        if (handleGet(msg)) synced++
                    }
                    "plan" -> {
                        if (handlePlan(msg)) synced++
                    }
                    "bye" -> return Outcome(true, "Synced with reader $firmware ($synced call(s))", synced)
                }
            }
        } finally {
            gatt?.let {
                it.disconnect()
                it.close()
            }
            gatt = null
        }
    }

    /** Forwards one request and answers the reader. True when the server accepted it. */
    private suspend fun handleRequest(msg: JSONObject): Boolean {
        val id = msg.optLong("id")
        val method = msg.optString("m")
        val path = msg.optString("p")
        val body = msg.opt("b")?.takeIf { it != JSONObject.NULL }?.toString()
        val response = withContext(Dispatchers.IO) { client.call(method, path, body) }
        val reply = JSONObject().put("t", "res").put("id", id).put("s", response.status)
        reply.put("b", response.body ?: JSONObject.NULL)
        val ok = send(reply.toString())
        SyncLog.add(response.status in 200..299 && ok, describe(method, body, response))
        return ok && response.status in 200..299
    }

    /**
     * Streams one book (protocol 2): the reader asked for [msg]'s path; fetch it with the reader's
     * inbox token and push it back in chunks as it arrives, so the book never sits in the phone's
     * memory. The reader writes a .part file and only keeps the book when the closing "end" byte
     * count matches, so a dropped link loses nothing. True when the book was fully delivered.
     */
    private suspend fun handleGet(msg: JSONObject): Boolean {
        val id = msg.optLong("id")
        val path = msg.optString("p")
        var offset = 0L
        val startedAt = System.currentTimeMillis()
        var accepted = false
        var metaSent = false

        val status = client.stream(
            path,
            onMeta = { code, length ->
                val meta = JSONObject().put("t", "meta").put("id", id).put("s", code)
                meta.put("len", length ?: JSONObject.NULL)
                metaSent = send(meta.toString())
                accepted = metaSent && code in 200..299
            },
            onChunk = { chunk ->
                if (!accepted) {
                    false
                } else {
                    val chunkMsg = JSONObject()
                        .put("t", "data").put("id", id).put("o", offset)
                        .put("d", android.util.Base64.encodeToString(chunk, android.util.Base64.NO_WRAP))
                    val sent = send(chunkMsg.toString())
                    if (sent) offset += chunk.size
                    sent
                }
            },
        )

        if (status !in 200..299 || !accepted) {
            // The reader learns the failure from "meta" when that got through; only send "err" when it
            // did not, so no unread message is left in its inbox for the next request to trip over.
            if (!metaSent) {
                send(JSONObject().put("t", "err").put("id", id).put("s", status).toString())
            }
            SyncLog.add(false, "Book transfer failed: HTTP $status at ${offset / 1024} KB")
            return false
        }

        val ended = send(JSONObject().put("t", "end").put("id", id).put("n", offset).toString())
        val seconds = ((System.currentTimeMillis() - startedAt) / 1000).coerceAtLeast(1)
        SyncLog.add(ended, "Sent ${path.substringAfterLast('/')} (${offset / 1024} KB in ${seconds}s)")
        return ended
    }

    /**
     * Answers a plan request (protocol 3): fetches the library listing, keeps only the books the
     * user chose in the app (or all of them), and streams that manifest back with the same
     * meta/data/end messages a book uses. The reader then diffs it against the SD card as usual.
     * True when the plan was delivered.
     */
    private suspend fun handlePlan(msg: JSONObject): Boolean {
        val id = msg.optLong("id")
        val (status, manifest) = client.fetchManifest()
        val plan = manifest?.takeIf { status in 200..299 }?.let { BookPlan.build(it, bookChoice()) }
        if (plan == null) {
            val failure = if (status in 200..299) -3 else status // -3: the server's answer was not a manifest
            send(JSONObject().put("t", "err").put("id", id).put("s", failure).toString())
            SyncLog.add(false, "Book plan failed: " + if (failure == -3) "server sent no library list" else "HTTP $status")
            return false
        }
        val bytes = plan.toByteArray(Charsets.UTF_8)
        val count = BookPlan.entries(plan).size
        val choice = bookChoice()
        val sent = sendBytes(id, bytes)
        SyncLog.add(
            sent,
            if (choice.sendAll) "Told the reader about all $count books" else "Told the reader about $count chosen book(s)",
        )
        return sent
    }

    /** meta, data chunks, end: an in-memory body sent under [id] the way a streamed book is. */
    private suspend fun sendBytes(id: Long, bytes: ByteArray): Boolean {
        if (!send(JSONObject().put("t", "meta").put("id", id).put("s", 200).put("len", bytes.size.toLong()).toString())) {
            return false
        }
        var offset = 0
        while (offset < bytes.size) {
            val n = minOf(Protocol.CHUNK_BYTES, bytes.size - offset)
            val chunk = JSONObject().put("t", "data").put("id", id).put("o", offset.toLong())
                .put("d", android.util.Base64.encodeToString(bytes, offset, n, android.util.Base64.NO_WRAP))
            if (!send(chunk.toString())) return false
            offset += n
        }
        return send(JSONObject().put("t", "end").put("id", id).put("n", bytes.size.toLong()).toString())
    }

    private fun describe(method: String, body: String?, response: KosyncClient.Response): String {
        val status = when (response.status) {
            0 -> "server unreachable"
            -2 -> "refused (not a progress call)"
            else -> "HTTP ${response.status}"
        }
        return when (method) {
            "PUT" -> {
                val o = body?.let { runCatching { JSONObject(it) }.getOrNull() }
                val pct = o?.optDouble("percentage", Double.NaN) ?: Double.NaN
                val title = o?.optJSONObject("metadata")?.optString("title").orEmpty()
                val what = buildString {
                    append("Uploaded ")
                    if (!pct.isNaN()) append("%.1f%%".format(pct * 100))
                    if (title.isNotEmpty()) append(" of ").append(title)
                }
                "$what: $status"
            }
            else -> {
                val o = response.body as? JSONObject
                val pct = o?.optDouble("percentage", Double.NaN) ?: Double.NaN
                val from = o?.optString("device").orEmpty()
                if (response.status in 200..299 && !pct.isNaN()) {
                    "Fetched %.1f%%".format(pct * 100) + (if (from.isNotEmpty()) " (last from $from)" else "")
                } else if (response.status == 404 || response.status == 204) {
                    "No stored progress for this book"
                } else {
                    "Fetch progress: $status"
                }
            }
        }
    }

    private suspend fun send(message: String): Boolean {
        val g = gatt ?: return false
        val characteristic = rx ?: return false
        for (frame in Protocol.frames(message, mtu)) {
            var started = false
            // The stack refuses a write while the previous one is still in flight; retry briefly.
            for (attempt in 0 until 20) {
                val rc = g.writeCharacteristic(characteristic, frame, BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT)
                if (rc == BluetoothGatt.GATT_SUCCESS) {
                    started = true
                    break
                }
                kotlinx.coroutines.delay(25)
            }
            if (!started) return false
            if (await<Op.Write>(5_000)?.status != BluetoothGatt.GATT_SUCCESS) return false
        }
        return true
    }
}
