package com.example.usbdisplay

import android.media.MediaCodec
import android.media.MediaFormat
import android.os.Build
import android.view.Surface
import java.util.concurrent.atomic.AtomicInteger

/**
 * Hardware MediaCodec decoder in low-latency mode.
 * Input comes from the network thread; a separate thread drains output and renders immediately.
 */
class VideoDecoder(private val onNeedKeyframe: () -> Unit) {

    @Volatile private var codec: MediaCodec? = null
    private var outputThread: Thread? = null
    @Volatile private var surface: Surface? = null
    @Volatile private var cfg: StreamConfig? = null
    private var waitingForKey = true

    // Stats (read from the UI thread)
    val renderedFrames = AtomicInteger(0)
    @Volatile var decodeMs = 0.0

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
        val mime = if (c.hevc) MediaFormat.MIMETYPE_VIDEO_HEVC else MediaFormat.MIMETYPE_VIDEO_AVC
        val fmt = MediaFormat.createVideoFormat(mime, c.width, c.height)
        fmt.setInteger(MediaFormat.KEY_FRAME_RATE, c.fps)
        fmt.setInteger(MediaFormat.KEY_MAX_INPUT_SIZE, 2 * 1024 * 1024)
        if (Build.VERSION.SDK_INT >= 30) fmt.setInteger(MediaFormat.KEY_LOW_LATENCY, 1)
        if (Build.VERSION.SDK_INT >= 23) {
            fmt.setInteger(MediaFormat.KEY_PRIORITY, 0)           // real-time
            fmt.setInteger(MediaFormat.KEY_OPERATING_RATE, Short.MAX_VALUE.toInt())
        }
        try {
            val mc = MediaCodec.createDecoderByType(mime)
            mc.configure(fmt, s, null, 0)
            mc.start()
            codec = mc
            waitingForKey = true
            outputThread = Thread({ drain(mc) }, "usb-display-decode-out").also { it.start() }
            onNeedKeyframe()
        } catch (e: Exception) {
            codec = null  // surface may be gone or codec unsupported; next CONFIG/surface retries
        }
    }

    @Synchronized
    fun release() {
        val mc = codec ?: return
        codec = null
        try { mc.stop() } catch (_: Exception) {}
        try { mc.release() } catch (_: Exception) {}
        outputThread?.interrupt()
        outputThread = null
    }

    /** Called on the network thread for every VIDEO message. */
    fun feed(data: ByteArray, key: Boolean) {
        val mc = codec ?: return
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
            val buf = mc.getInputBuffer(idx) ?: return
            buf.clear()
            if (data.size > buf.capacity()) { mc.queueInputBuffer(idx, 0, 0, 0, 0); return }
            buf.put(data)
            // presentationTimeUs = local arrival time, used to measure decode latency on output.
            mc.queueInputBuffer(idx, 0, data.size, System.nanoTime() / 1000, 0)
        } catch (e: Exception) {
            // codec in a bad state (e.g. surface lost); rebuild and resync
            restartAsync()
        }
    }

    private fun restartAsync() = Thread { restart() }.start()

    private fun drain(mc: MediaCodec) {
        val info = MediaCodec.BufferInfo()
        while (!Thread.currentThread().isInterrupted && codec === mc) {
            try {
                val idx = mc.dequeueOutputBuffer(info, 10_000)
                if (idx >= 0) {
                    decodeMs = (System.nanoTime() / 1000 - info.presentationTimeUs) / 1000.0
                    mc.releaseOutputBuffer(idx, true)  // render right away; no vsync-aligned queuing
                    renderedFrames.incrementAndGet()
                }
            } catch (e: Exception) {
                return
            }
        }
    }
}
