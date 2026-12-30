package com.obinyxlabs.usbdisplay

import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioTrack
import android.os.Build
import java.util.concurrent.ArrayBlockingQueue
import java.util.concurrent.TimeUnit

/**
 * Low-latency PCM16LE AudioTrack player fed from the PC's WASAPI loopback stream.
 * Runs playback on a dedicated daemon thread and drops stale chunks on jitter so audio
 * never blocks video decoding or accumulates lag.
 */
class AudioPlayer {

    @Volatile var muted = false
        set(value) {
            field = value
            if (value) {
                queue.clear()
                synchronized(lock) {
                    releaseTrackLocked()
                }
            }
        }

    private val lock = Any()
    private val queue = ArrayBlockingQueue<AudioChunk>(6)
    @Volatile private var running = true
    private var track: AudioTrack? = null
    private var activeSampleRate = 0
    private var activeChannels = 0
    private val worker = Thread({ loop() }, "usb-display-audio").apply {
        isDaemon = true
        start()
    }

    fun submit(chunk: AudioChunk) {
        if (!running || muted) return
        if (!queue.offer(chunk)) {
            queue.poll()
            queue.offer(chunk)
        }
    }

    fun reset() {
        queue.clear()
        synchronized(lock) {
            releaseTrackLocked()
        }
    }

    fun release() {
        running = false
        queue.clear()
        worker.interrupt()
        synchronized(lock) {
            releaseTrackLocked()
        }
    }

    private fun loop() {
        while (running) {
            val hasActiveTrack = synchronized(lock) { track != null }
            val chunk = try {
                if (hasActiveTrack) {
                    // Release low-latency AudioTrack after 3s of silence so the audio DSP can sleep.
                    queue.poll(3, TimeUnit.SECONDS)
                } else {
                    // Zero CPU wakeups when idle, muted, disconnected, or backgrounded.
                    queue.take()
                }
            } catch (_: InterruptedException) {
                if (!running) break
                continue
            }
            if (chunk == null) {
                synchronized(lock) { releaseTrackLocked() }
                continue
            }
            if (muted) continue
            val t = ensureTrack(chunk.sampleRate, chunk.channels) ?: continue
            try {
                t.write(chunk.pcm, 0, chunk.pcm.size, AudioTrack.WRITE_BLOCKING)
            } catch (_: Exception) {
                synchronized(lock) { releaseTrackLocked() }
            }
        }
    }

    private fun ensureTrack(sampleRate: Int, channels: Int): AudioTrack? = synchronized(lock) {
        val current = track
        if (current != null && activeSampleRate == sampleRate && activeChannels == channels) {
            if (current.playState != AudioTrack.PLAYSTATE_PLAYING && !muted) {
                try { current.play() } catch (_: Exception) {}
            }
            return@synchronized current
        }
        releaseTrackLocked()
        val channelMask = if (channels == 1) AudioFormat.CHANNEL_OUT_MONO else AudioFormat.CHANNEL_OUT_STEREO
        val minBuf = AudioTrack.getMinBufferSize(sampleRate, channelMask, AudioFormat.ENCODING_PCM_16BIT)
        if (minBuf <= 0) return@synchronized null
        val targetBuf = maxOf(minBuf, sampleRate * channels * 2 / 25)  // ~40 ms
        val attrs = AudioAttributes.Builder()
            .setUsage(AudioAttributes.USAGE_MEDIA)
            .setContentType(AudioAttributes.CONTENT_TYPE_UNKNOWN)
            .build()
        val fmt = AudioFormat.Builder()
            .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
            .setSampleRate(sampleRate)
            .setChannelMask(channelMask)
            .build()
        val builder = AudioTrack.Builder()
            .setAudioAttributes(attrs)
            .setAudioFormat(fmt)
            .setBufferSizeInBytes(targetBuf)
            .setTransferMode(AudioTrack.MODE_STREAM)
        if (Build.VERSION.SDK_INT >= 26) {
            builder.setPerformanceMode(AudioTrack.PERFORMANCE_MODE_LOW_LATENCY)
        }
        return@synchronized try {
            val created = builder.build()
            if (!muted) created.play()
            track = created
            activeSampleRate = sampleRate
            activeChannels = channels
            created
        } catch (_: Exception) {
            null
        }
    }

    private fun releaseTrackLocked() {
        val t = track ?: return
        track = null
        activeSampleRate = 0
        activeChannels = 0
        try { t.pause() } catch (_: Exception) {}
        try { t.flush() } catch (_: Exception) {}
        try { t.release() } catch (_: Exception) {}
    }
}
