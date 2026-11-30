package com.example.usbdisplay

import java.io.BufferedInputStream
import java.io.BufferedOutputStream
import java.io.IOException
import java.net.InetSocketAddress
import java.net.Socket
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.concurrent.Executors

/**
 * Connects to the PC through the `adb reverse` tunnel (127.0.0.1:port on the tablet) and keeps
 * retrying every second, so unplugging/replugging the cable or restarting the PC service just works.
 */
class Connection(private val port: Int, private val listener: Listener) {

    interface Listener {
        fun onState(text: String)
        fun onConfig(cfg: StreamConfig)
        fun onVideo(data: ByteArray, key: Boolean)
        fun onRtt(ms: Double)
        fun onDisconnected()
    }

    @Volatile private var running = false
    @Volatile private var out: BufferedOutputStream? = null
    @Volatile private var socket: Socket? = null
    private var thread: Thread? = null
    // Writes are funneled through one thread so the UI thread never blocks on the socket.
    private val writer = Executors.newSingleThreadExecutor()

    fun start(screenW: Int, screenH: Int, hz: Int) {
        if (running) return
        running = true
        thread = Thread({ loop(screenW, screenH, hz) }, "usb-display-net").also { it.start() }
    }

    fun stop() {
        running = false
        try { socket?.close() } catch (_: IOException) {}
        thread?.interrupt()
    }

    private fun loop(screenW: Int, screenH: Int, hz: Int) {
        while (running) {
            val s = Socket()
            try {
                listener.onState("Connecting to PC…")
                s.connect(InetSocketAddress("127.0.0.1", port), 1500)
                s.tcpNoDelay = true
                socket = s
                val inp = BufferedInputStream(s.getInputStream(), 256 * 1024)
                val o = BufferedOutputStream(s.getOutputStream())
                out = o
                // codec mask: bit0 H.264, bit1 HEVC. The PC decides; we advertise both.
                Protocol.writeFrame(
                    o, Protocol.HELLO, 0, nowUs(), Protocol.helloPayload(screenW, screenH, hz, 0b11)
                )
                listener.onState("Connected")
                readLoop(inp, o)
            } catch (e: IOException) {
                // connection refused (PC not running / tunnel missing), reset, EOF...
            } finally {
                out = null
                try { s.close() } catch (_: IOException) {}
                listener.onDisconnected()
            }
            if (!running) break
            listener.onState("Waiting for PC (is adb reverse set up?)…")
            try { Thread.sleep(1000) } catch (_: InterruptedException) { break }
        }
    }

    private fun readLoop(inp: BufferedInputStream, o: BufferedOutputStream) {
        val scratch = ByteArray(Protocol.HEADER_SIZE)
        var buf = ByteArray(256 * 1024)
        var lastPing = 0L
        while (running) {
            val h = Protocol.readHeader(inp, scratch) ?: return
            if (h.length > buf.size) buf = ByteArray(h.length)
            if (!Protocol.readFully(inp, buf, h.length)) return
            when (h.type) {
                Protocol.CONFIG -> listener.onConfig(StreamConfig.parse(buf.copyOf(h.length)))
                Protocol.VIDEO -> listener.onVideo(buf.copyOf(h.length), (h.flags and Protocol.FLAG_KEY) != 0)
                Protocol.PING -> synchronized(o) {
                    Protocol.writeFrame(o, Protocol.PONG, 0, nowUs(), buf.copyOf(h.length))
                }
                Protocol.PONG -> if (h.length == 8) {
                    val t0 = ByteBuffer.wrap(buf, 0, 8).order(ByteOrder.LITTLE_ENDIAN).long
                    listener.onRtt((nowUs() - t0) / 1000.0)
                }
            }
            val t = nowUs()
            if (t - lastPing > 1_000_000) {
                lastPing = t
                val p = ByteBuffer.allocate(8).order(ByteOrder.LITTLE_ENDIAN).putLong(t).array()
                synchronized(o) { Protocol.writeFrame(o, Protocol.PING, 0, t, p) }
            }
        }
    }

    /** Asks the PC for a fresh keyframe (after decoder reset or dropped input). */
    fun requestIdr() = send(Protocol.REQ_IDR, ByteArray(0))

    fun sendTouch(events: ByteArray, count: Int) {
        val payload = ByteArray(1 + events.size)
        payload[0] = count.toByte()
        System.arraycopy(events, 0, payload, 1, events.size)
        send(Protocol.TOUCH, payload)
    }

    private fun send(type: Int, payload: ByteArray) {
        val o = out ?: return
        writer.execute {
            try {
                synchronized(o) { Protocol.writeFrame(o, type, 0, nowUs(), payload) }
            } catch (_: IOException) {
                try { socket?.close() } catch (_: IOException) {}  // read loop will notice and reconnect
            }
        }
    }

    private fun nowUs() = System.nanoTime() / 1000
}
