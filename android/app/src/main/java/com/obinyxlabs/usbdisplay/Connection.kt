package com.obinyxlabs.usbdisplay

import android.util.Log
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

    companion object {
        private const val TAG = "UsbDisplay"
    }

    @Volatile private var running = false
    @Volatile private var out: BufferedOutputStream? = null
    @Volatile private var socket: Socket? = null
    @Volatile private var sessionKey: ByteArray? = null
    private val txCounter = AtomicLong(0)
    @Volatile private var hasConnectedOnce = false
    @Volatile private var consecutiveRejections = 0
    @Volatile private var lastRejectBanner: String? = null
    @Volatile private var loggedConnectRefused = false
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
        lastRejectBanner = null
        loggedConnectRefused = false
        Log.i(TAG, "Updated target endpoint: $host:$port token=${Protocol.maskToken(token)}")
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
        var backoffMs = 1000L
        while (running) {
            val s = Socket()
            val activeHost = host
            val activePort = port
            val activeToken = token
            var receivedConfig = false
            var tcpConnected = false
            var receivedReject = false
            try {
                listener.onState(waitingMessage())
                socket = s
                s.connect(InetSocketAddress(activeHost, activePort), 1500)
                tcpConnected = true
                loggedConnectRefused = false
                s.tcpNoDelay = true
                val inp = BufferedInputStream(s.getInputStream(), 256 * 1024)
                val o = BufferedOutputStream(s.getOutputStream())
                sessionKey = null
                txCounter.set(0)
                out = o
                val codecMask = Protocol.supportedCodecMask()
                Log.i(
                    TAG,
                    "TCP connected to $activeHost:$activePort; sending HELLO " +
                        "(${screenW}x${screenH}@${hz}Hz mask=0x${codecMask.toString(16)} " +
                        "token=${Protocol.maskToken(activeToken)})"
                )
                val helloFlags = if (activeToken != null) Protocol.FLAG_HELLO_CRYPTO else 0
                Protocol.writeFrame(
                    o, Protocol.HELLO, helloFlags, nowUs(),
                    Protocol.helloPayload(screenW, screenH, hz, codecMask, activeToken)
                )
                lastIdrRequestUs.set(0)
                val outcome = readLoop(inp, o, activePort, activeToken)
                receivedConfig = outcome.gotConfig
                receivedReject = outcome.gotReject
                if (receivedConfig) {
                    consecutiveRejections = 0
                    lastRejectBanner = null
                    backoffMs = 1000L
                }
            } catch (e: IOException) {
                if (tcpConnected) {
                    Log.w(TAG, "Connection error on $activeHost:$activePort: ${e.message}", e)
                } else if (!loggedConnectRefused) {
                    loggedConnectRefused = true
                    Log.w(TAG, "Waiting for PC at $activeHost:$activePort (${e.message})")
                }
            } finally {
                if (tcpConnected && !receivedConfig) {
                    consecutiveRejections++
                    if (!receivedReject) {
                        lastRejectBanner = null
                        Log.w(
                            TAG,
                            "PC closed connection before CONFIG (host=$activeHost:$activePort " +
                                "token=${Protocol.maskToken(activeToken)} attempt=$consecutiveRejections)"
                        )
                    }
                } else if (!tcpConnected) {
                    consecutiveRejections = 0
                    lastRejectBanner = null
                }
                if (socket === s) {
                    out = null
                    socket = null
                    sessionKey = null
                }
                try { s.close() } catch (_: IOException) {}
                listener.onDisconnected()
            }
            if (!running) break
            listener.onState(waitingMessage())
            try { Thread.sleep(backoffMs) } catch (_: InterruptedException) { break }
            if (!receivedConfig) {
                backoffMs = (backoffMs + 1000L).coerceAtMost(5000L)
            }
        }
    }

    private fun waitingMessage(): String {
        val reject = lastRejectBanner
        return when {
            reject != null -> "Rejected: $reject"
            consecutiveRejections >= 1 && token == null ->
                "ERR_BAD_TOKEN: no pairing token on tablet — relaunch via script or enter in Host settings"
            consecutiveRejections >= 2 ->
                "PC closed connection before CONFIG (check PC console/Activity Log)"
            hasConnectedOnce -> "Reconnecting to $host:$port..."
            host != "127.0.0.1" -> "Waiting for PC ($host:$port)..."
            else -> "Waiting for PC..."
        }
    }

    private data class ReadOutcome(val gotConfig: Boolean, val gotReject: Boolean)

    private fun writeClientFrame(o: BufferedOutputStream, type: Int, flags: Int, ptsUs: Long, payload: ByteArray) {
        synchronized(o) {
            val key = sessionKey
            if (key == null) {
                Protocol.writeFrame(o, type, flags, ptsUs, payload)
            } else {
                val plain = Protocol.encodeFrame(type, flags, ptsUs, payload)
                val cipher = Protocol.aesGcmEncrypt(key, 1, txCounter.getAndIncrement(), plain)
                Protocol.writeFrame(o, Protocol.ENC_FRAME, 0, ptsUs, cipher)
            }
        }
    }

    private fun readLoop(
        inp: BufferedInputStream,
        o: BufferedOutputStream,
        activePort: Int,
        activeToken: ByteArray?,
    ): ReadOutcome {
        val scratch = ByteArray(Protocol.HEADER_SIZE)
        var buf = ByteArray(256 * 1024)
        var lastPing = 0L
        var gotConfig = false
        var rxCounter = 0L
        while (running) {
            val h = Protocol.readHeader(inp, scratch) ?: return ReadOutcome(gotConfig, false)
            if (h.length > buf.size) buf = ByteArray(h.length)
            if (!Protocol.readFully(inp, buf, h.length)) return ReadOutcome(gotConfig, false)

            var frameType = h.type
            var frameFlags = h.flags
            var framePayload: ByteArray
            var frameLen = h.length

            if (frameType == Protocol.CRYPTO_INIT) {
                if (h.length != 1 + Protocol.CRYPTO_SALT_BYTES ||
                    (buf[0].toInt() and 0xFF) != Protocol.CIPHER_AES_128_GCM ||
                    activeToken == null
                ) {
                    throw IOException("invalid CRYPTO_INIT packet")
                }
                val salt = buf.copyOfRange(1, 1 + Protocol.CRYPTO_SALT_BYTES)
                sessionKey = Protocol.deriveSessionKey(activeToken, salt)
                txCounter.set(0)
                rxCounter = 0L
                Log.i(TAG, "LAN AES-128-GCM transport encryption active")
                continue
            }

            val key = sessionKey
            if (key != null) {
                if (frameType != Protocol.ENC_FRAME) {
                    throw IOException("received unencrypted frame on encrypted session")
                }
                val plain = try {
                    Protocol.aesGcmDecrypt(key, 0, rxCounter++, buf.copyOf(h.length))
                } catch (e: Exception) {
                    throw IOException("AES-GCM authentication/decryption failed", e)
                }
                if (plain.size < Protocol.HEADER_SIZE) {
                    throw IOException("truncated decrypted frame")
                }
                val ib = ByteBuffer.wrap(plain, 0, Protocol.HEADER_SIZE).order(ByteOrder.LITTLE_ENDIAN)
                val magic = ib.short.toInt() and 0xFFFF
                if (magic != Protocol.MAGIC) throw IOException("bad inner magic 0x${magic.toString(16)}")
                frameType = ib.get().toInt() and 0xFF
                frameFlags = ib.get().toInt() and 0xFF
                frameLen = ib.int
                if (frameLen < 0 || frameLen != plain.size - Protocol.HEADER_SIZE) {
                    throw IOException("bad inner frame length $frameLen")
                }
                framePayload = plain.copyOfRange(Protocol.HEADER_SIZE, plain.size)
            } else {
                framePayload = buf.copyOf(h.length)
            }

            when (frameType) {
                Protocol.REJECT -> {
                    val reject = RejectInfo.parse(framePayload)
                    val banner = reject.formatBanner()
                    lastRejectBanner = banner
                    Log.e(TAG, "Server rejected handshake: $banner")
                    listener.onState("Rejected: $banner")
                    return ReadOutcome(gotConfig, true)
                }
                Protocol.CONFIG -> try {
                    val config = StreamConfig.parse(framePayload)
                    if (config.port != activePort) throw IOException("CONFIG port does not match connection")
                    gotConfig = true
                    hasConnectedOnce = true
                    consecutiveRejections = 0
                    lastRejectBanner = null
                    Log.i(
                        TAG,
                        "Connected: CONFIG ${config.width}x${config.height}@${config.fps}fps " +
                            "${if (config.hevc) "HEVC" else "H.264"} ${config.bitrateKbps}kbps" +
                            if (sessionKey != null) " [AES-128-GCM]" else ""
                    )
                    listener.onState("Connected")
                    listener.onConfig(config)
                } catch (e: IllegalArgumentException) {
                    throw IOException("invalid CONFIG packet", e)
                }
                Protocol.VIDEO -> listener.onVideo(framePayload, (frameFlags and Protocol.FLAG_KEY) != 0)
                Protocol.AUDIO -> try {
                    listener.onAudio(AudioChunk.parse(framePayload))
                } catch (e: IllegalArgumentException) {
                    throw IOException("invalid AUDIO packet", e)
                }
                Protocol.CURSOR -> try {
                    listener.onCursor(CursorUpdate.parse(frameFlags, framePayload))
                } catch (e: IllegalArgumentException) {
                    throw IOException("invalid cursor packet", e)
                }
                Protocol.PING -> writeClientFrame(o, Protocol.PONG, 0, nowUs(), framePayload)
                Protocol.PONG -> if (frameLen == 8) {
                    val t0 = ByteBuffer.wrap(framePayload, 0, 8).order(ByteOrder.LITTLE_ENDIAN).long
                    listener.onRtt((nowUs() - t0) / 1000.0)
                }
            }
            val t = nowUs()
            if (t - lastPing > 1_000_000) {
                lastPing = t
                val p = ByteBuffer.allocate(8).order(ByteOrder.LITTLE_ENDIAN).putLong(t).array()
                writeClientFrame(o, Protocol.PING, 0, t, p)
            }
        }
        return ReadOutcome(gotConfig, false)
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
                    writeClientFrame(o, type, 0, nowUs(), payload)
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
