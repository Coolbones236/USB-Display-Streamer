package com.obinyxlabs.usbdisplay

import java.io.BufferedInputStream
import java.io.BufferedOutputStream
import java.io.IOException
import java.net.InetSocketAddress
import java.net.Socket
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicLong

/**
 * Connects to the PC over `adb reverse` (127.0.0.1:port) or an optional LAN IP and keeps
 * retrying every second, so unplugging/replugging the cable or restarting the PC service just works.
 */
class Connection(
    @Volatile private var host: String,
    @Volatile private var port: Int,
    @Volatile private var token: ByteArray?,
    private val listener: Listener,
) {

    interface Listener {
        fun onState(text: String)
        fun onConfig(cfg: StreamConfig)
        fun onVideo(data: ByteArray, key: Boolean)
        fun onAudio(chunk: AudioChunk)
        fun onCursor(cursor: CursorUpdate)
        fun onRtt(ms: Double)
        fun onDisconnected()
    }

    @Volatile private var running = false
    @Volatile private var out: BufferedOutputStream? = null
    @Volatile private var socket: Socket? = null
    @Volatile private var hasConnectedOnce = false
    @Volatile private var consecutiveRejections = 0
    private var thread: Thread? = null
    // Writes are funneled through one thread so the UI thread never blocks on the socket.
    @Volatile private var writer = Executors.newSingleThreadExecutor()
    private val lastIdrRequestUs = AtomicLong(0)
    val isRunning: Boolean get() = running
    val currentHost: String get() = host
    val currentPort: Int get() = port

    fun updateEndpoint(newHost: String, newPort: Int, newToken: ByteArray?) {
        host = newHost.ifBlank { "127.0.0.1" }
        port = newPort
        token = newToken?.copyOf()
        consecutiveRejections = 0
    }

    fun start(screenW: Int, screenH: Int, hz: Int) {
        if (running) return
        if (writer.isShutdown) writer = Executors.newSingleThreadExecutor()
        running = true
        thread = Thread({ loop(screenW, screenH, hz) }, "usb-display-net").also { it.start() }
    }

    fun stop() {
        running = false
        val pendingWriter = writer
        pendingWriter.shutdown()
        try { pendingWriter.awaitTermination(150, java.util.concurrent.TimeUnit.MILLISECONDS) }
        catch (_: InterruptedException) { Thread.currentThread().interrupt() }
        val active = socket
        out = null
        try { active?.close() } catch (_: IOException) {}
        val networkThread = thread
        networkThread?.interrupt()
        if (networkThread != null && networkThread !== Thread.currentThread()) {
            try { networkThread.join(1000) } catch (_: InterruptedException) { Thread.currentThread().interrupt() }
        }
        thread = null
        pendingWriter.shutdownNow()
    }

    private fun loop(screenW: Int, screenH: Int, hz: Int) {
        while (running) {
            val s = Socket()
            val activeHost = host
            val activePort = port
            val activeToken = token
            var receivedConfig = false
            var tcpConnected = false
            try {
                listener.onState(waitingMessage())
                socket = s
                s.connect(InetSocketAddress(activeHost, activePort), 1500)
                tcpConnected = true
                s.tcpNoDelay = true
                val inp = BufferedInputStream(s.getInputStream(), 256 * 1024)
                val o = BufferedOutputStream(s.getOutputStream())
                out = o
                Protocol.writeFrame(
                    o, Protocol.HELLO, 0, nowUs(),
                    Protocol.helloPayload(screenW, screenH, hz, Protocol.supportedCodecMask(), activeToken)
                )
                lastIdrRequestUs.set(0)
                receivedConfig = readLoop(inp, o, activePort)
                if (receivedConfig) {
                    consecutiveRejections = 0
                }
            } catch (e: IOException) {
                // connection refused (PC not running / tunnel missing), reset, EOF...
            } finally {
                if (tcpConnected && !receivedConfig) {
                    consecutiveRejections++
                } else if (!tcpConnected) {
                    consecutiveRejections = 0
                }
                if (socket === s) {
                    out = null
                    socket = null
                }
                try { s.close() } catch (_: IOException) {}
                listener.onDisconnected()
            }
            if (!running) break
            listener.onState(waitingMessage())
            try { Thread.sleep(1000) } catch (_: InterruptedException) { break }
        }
    }

    private fun waitingMessage(): String = when {
        consecutiveRejections >= 3 ->
            if (token == null) {
                "Waiting for PC... (missing pairing token: relaunch via script or enter in Host settings)"
            } else {
                "Waiting for PC... (PC closed connection: check PC console for token/codec/display status)"
            }
        hasConnectedOnce -> "Reconnecting to $host:$port..."
        host != "127.0.0.1" -> "Waiting for PC ($host:$port)..."
        else -> "Waiting for PC..."
    }

    private fun readLoop(inp: BufferedInputStream, o: BufferedOutputStream, activePort: Int): Boolean {
        val scratch = ByteArray(Protocol.HEADER_SIZE)
        var buf = ByteArray(256 * 1024)
        var lastPing = 0L
        var gotConfig = false
        while (running) {
            val h = Protocol.readHeader(inp, scratch) ?: return gotConfig
            if (h.length > buf.size) buf = ByteArray(h.length)
            if (!Protocol.readFully(inp, buf, h.length)) return gotConfig
            when (h.type) {
                Protocol.CONFIG -> try {
                    val config = StreamConfig.parse(buf.copyOf(h.length))
                    if (config.port != activePort) throw IOException("CONFIG port does not match connection")
                    gotConfig = true
                    hasConnectedOnce = true
                    consecutiveRejections = 0
                    listener.onState("Connected")
                    listener.onConfig(config)
                } catch (e: IllegalArgumentException) {
                    throw IOException("invalid CONFIG packet", e)
                }
                Protocol.VIDEO -> listener.onVideo(buf.copyOf(h.length), (h.flags and Protocol.FLAG_KEY) != 0)
                Protocol.AUDIO -> try {
                    listener.onAudio(AudioChunk.parse(buf.copyOf(h.length)))
                } catch (e: IllegalArgumentException) {
                    throw IOException("invalid AUDIO packet", e)
                }
                Protocol.CURSOR -> try {
                    listener.onCursor(CursorUpdate.parse(h.flags, buf.copyOf(h.length)))
                } catch (e: IllegalArgumentException) {
                    throw IOException("invalid cursor packet", e)
                }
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
        return gotConfig
    }

    /** Asks the PC for a fresh keyframe (after decoder reset or dropped input). */
    fun requestIdr(force: Boolean = false) {
        val now = nowUs()
        if (force) {
            lastIdrRequestUs.set(now)
            send(Protocol.REQ_IDR, ByteArray(0))
            return
        }
        while (true) {
            val previous = lastIdrRequestUs.get()
            if (now - previous < 1_000_000) return
            if (lastIdrRequestUs.compareAndSet(previous, now)) {
                send(Protocol.REQ_IDR, ByteArray(0))
                return
            }
        }
    }

    fun sendTouch(events: ByteArray, count: Int) {
        val payload = ByteArray(1 + events.size)
        payload[0] = count.toByte()
        System.arraycopy(events, 0, payload, 1, events.size)
        send(Protocol.TOUCH_EXT, payload)
    }

    fun sendScroll(x: Float, y: Float, cursorX: Float, cursorY: Float) {
        val payload = ByteBuffer.allocate(16).order(ByteOrder.LITTLE_ENDIAN)
            .putFloat(x).putFloat(y).putFloat(cursorX).putFloat(cursorY).array()
        send(Protocol.SCROLL, payload)
    }

    fun sendKey(kind: Int, code: Int, down: Boolean) {
        val payload = ByteBuffer.allocate(4).order(ByteOrder.LITTLE_ENDIAN)
            .put(kind.toByte()).putShort(code.toShort()).put(if (down) 1 else 0).array()
        send(Protocol.KEY, payload)
    }

    private fun send(type: Int, payload: ByteArray) {
        val o = out ?: return
        val target = socket ?: return
        try {
            writer.execute {
                try {
                    if (socket !== target || out !== o) return@execute
                    synchronized(o) { Protocol.writeFrame(o, type, 0, nowUs(), payload) }
                } catch (_: IOException) {
                    try { target.close() } catch (_: IOException) {}
                }
            }
        } catch (_: java.util.concurrent.RejectedExecutionException) {
            // The connection is stopping; its queued writes are no longer relevant.
        }
    }

    private fun nowUs() = System.nanoTime() / 1000
}
