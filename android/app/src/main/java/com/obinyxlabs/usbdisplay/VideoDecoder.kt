package com.obinyxlabs.usbdisplay

import android.media.MediaCodec
import android.media.MediaCodecInfo
import android.media.MediaFormat
import android.os.Build
import android.view.Surface
import java.util.concurrent.ExecutorService
import java.util.concurrent.RejectedExecutionException
import java.util.concurrent.atomic.AtomicInteger

/**
 * Hardware MediaCodec decoder in low-latency mode.
 * Input comes from the network thread; a separate thread drains output and renders immediately.
 */
class VideoDecoder(
    private val restartExecutor: ExecutorService? = null,
    private val onNeedKeyframe: () -> Unit,
) {

    @Volatile private var codec: MediaCodec? = null
    private var outputThread: Thread? = null
    @Volatile private var surface: Surface? = null
    @Volatile private var cfg: StreamConfig? = null
    @Volatile private var waitingForKey = true

    // Stats (read from the UI thread)
    val renderedFrames = AtomicInteger(0)
    @Volatile var decodeMs = 0.0
    @Volatile var lastOutputNs = 0L
    @Volatile var lastInputNs = 0L

    @Synchronized
    fun setSurface(s: Surface?) {
        surface = s
        if (s == null) release() else restart()
    }

    @Synchronized
    fun configure(c: StreamConfig) {
        cfg = c
        restart()
    }

    @Synchronized
    private fun restart() {
        release()
        val c = cfg ?: return
        val s = surface ?: return
        lastOutputNs = 0L
        val mime = if (c.hevc) MediaFormat.MIMETYPE_VIDEO_HEVC else MediaFormat.MIMETYPE_VIDEO_AVC
        val fmt = MediaFormat.createVideoFormat(mime, c.width, c.height)
        fmt.setInteger(MediaFormat.KEY_FRAME_RATE, c.fps)
        fmt.setInteger(
            MediaFormat.KEY_MAX_INPUT_SIZE,
            (c.width.toLong() * c.height * 2).coerceIn(2L * 1024 * 1024, Protocol.MAX_PAYLOAD.toLong()).toInt()
        )
        if (Build.VERSION.SDK_INT >= 23) {
            fmt.setInteger(MediaFormat.KEY_PRIORITY, 0)           // real-time
            fmt.setInteger(MediaFormat.KEY_OPERATING_RATE, c.fps.coerceAtLeast(1))
        }
        if (Build.VERSION.SDK_INT >= 30) {
            try {
                s.setFrameRate(c.fps.coerceAtLeast(1).toFloat(), Surface.FRAME_RATE_COMPATIBILITY_DEFAULT)
            } catch (_: Exception) {
                // Non-fatal on devices that do not support dynamic refresh rate switching.
            }
        }
        var created: MediaCodec? = null
        try {
            val mc = MediaCodec.createDecoderByType(mime)
            created = mc
            if (Build.VERSION.SDK_INT >= 30) {
                val caps = mc.codecInfo.getCapabilitiesForType(mime)
                if (caps.isFeatureSupported(MediaCodecInfo.CodecCapabilities.FEATURE_LowLatency)) {
                    fmt.setInteger(MediaFormat.KEY_LOW_LATENCY, 1)
                }
            }
            mc.configure(fmt, s, null, 0)
            mc.start()
            codec = mc
            created = null
            waitingForKey = true
            outputThread = Thread({ drain(mc) }, "usb-display-decode-out").also { it.start() }
            onNeedKeyframe()
        } catch (e: Exception) {
            codec = null
            created?.let {
                try { it.stop() } catch (_: Exception) {}
                try { it.release() } catch (_: Exception) {}
            }
            android.util.Log.e("UsbDisplay", "Unable to configure video decoder", e)
            onNeedKeyframe()
        }
    }

    @Synchronized
    fun release() {
        lastOutputNs = 0L
        val mc = codec ?: return
        codec = null
        try { mc.stop() } catch (_: Exception) {}
        try { mc.release() } catch (_: Exception) {}
        outputThread?.interrupt()
        outputThread = null
    }

    /** Called on the network thread for every VIDEO message. */
    @Synchronized
    fun feed(data: ByteArray, key: Boolean) {
        val mc = codec ?: return
        lastInputNs = System.nanoTime()
        if (!hasAnnexBStartCode(data)) {
            waitingForKey = true
            onNeedKeyframe()
            return
        }
        // After (re)start, throw away delta frames until a keyframe arrives; they can't be decoded.
        if (waitingForKey) {
            if (!key) return
            waitingForKey = false
        }
        try {
            val idx = mc.dequeueInputBuffer(8_000)  // 8 ms: if the decoder is that far behind, drop
            if (idx < 0) {
                waitingForKey = true  // we skipped a frame -> references are broken
                onNeedKeyframe()
                return
            }
            val buf = mc.getInputBuffer(idx)
            if (buf == null) {
                mc.queueInputBuffer(idx, 0, 0, 0, 0)
                return
            }
            buf.clear()
            if (data.size > buf.capacity()) {
                mc.queueInputBuffer(idx, 0, 0, 0, 0)
                waitingForKey = true
                onNeedKeyframe()
                return
            }
            buf.put(data)
            // presentationTimeUs = local arrival time, used to measure decode latency on output.
            mc.queueInputBuffer(idx, 0, data.size, System.nanoTime() / 1000, 0)
        } catch (e: Exception) {
            // codec in a bad state (e.g. surface lost); rebuild and resync
            android.util.Log.w("UsbDisplay", "Decoder input failed; restarting", e)
            restartAsync()
        }
    }

    private fun restartAsync() {
        val exec = restartExecutor
        if (exec != null) {
            try {
                exec.execute { restart() }
            } catch (_: RejectedExecutionException) {
                // Activity is shutting down; ignore restart request.
            }
        } else {
            Thread({ restart() }, "usb-display-decode-restart").apply { isDaemon = true }.start()
        }
    }

    private fun drain(mc: MediaCodec) {
        val info = MediaCodec.BufferInfo()
        while (!Thread.currentThread().isInterrupted && codec === mc) {
            try {
                // 250 ms idle timeout avoids 100 Hz CPU wakeups on a static desktop while still
                // returning immediately (0 ms added latency) whenever a decoded frame is ready.
                val idx = mc.dequeueOutputBuffer(info, 250_000)
                if (idx >= 0) {
                    if (info.size <= 0) {
                        mc.releaseOutputBuffer(idx, false)
                        continue
                    }
                    decodeMs = (System.nanoTime() / 1000 - info.presentationTimeUs) / 1000.0
                    mc.releaseOutputBuffer(idx, true)  // render right away; no vsync-aligned queuing
                    renderedFrames.incrementAndGet()
                    lastOutputNs = System.nanoTime()
                }
            } catch (e: Exception) {
                if (!Thread.currentThread().isInterrupted && codec === mc) {
                    android.util.Log.w("UsbDisplay", "Decoder output failed", e)
                    onNeedKeyframe()
                    restartAsync()
                }
                return
            }
        }
    }

    private fun hasAnnexBStartCode(data: ByteArray): Boolean {
        if (data.size < 4) return false
        for (i in 0 until minOf(data.size - 3, 8)) {
            if (data[i] == 0.toByte() && data[i + 1] == 0.toByte() &&
                (data[i + 2] == 1.toByte() || data[i + 2] == 0.toByte() && data[i + 3] == 1.toByte())
            ) return true
        }
        return false
    }
}
