package com.example.usbdisplay

import java.io.InputStream
import java.io.OutputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder

/** Keep in sync with docs/protocol.md and pc/src/protocol.h. All integers little-endian. */
object Protocol {
    const val MAGIC = 0x5544
    const val HEADER_SIZE = 16
    const val MAX_PAYLOAD = 8 * 1024 * 1024

    const val HELLO = 0x01
    const val CONFIG = 0x02
    const val VIDEO = 0x03
    const val PING = 0x04
    const val PONG = 0x05
    const val REQ_IDR = 0x06
    const val TOUCH = 0x10

    const val FLAG_KEY = 1
    const val FLAG_PARAMS = 2

    const val ACTION_DOWN = 0
    const val ACTION_MOVE = 1
    const val ACTION_UP = 2
    const val ACTION_CANCEL = 3
    const val ACTION_HOVER = 4

    const val TOOL_FINGER = 0
    const val TOOL_STYLUS = 1
    const val TOOL_ERASER = 2
    const val TOOL_MOUSE = 3

    class Header(val type: Int, val flags: Int, val length: Int, val ptsUs: Long)

    fun writeFrame(out: OutputStream, type: Int, flags: Int, ptsUs: Long, payload: ByteArray) {
        val b = ByteBuffer.allocate(HEADER_SIZE + payload.size).order(ByteOrder.LITTLE_ENDIAN)
        b.putShort(MAGIC.toShort()).put(type.toByte()).put(flags.toByte())
        b.putInt(payload.size).putLong(ptsUs).put(payload)
        out.write(b.array())
        out.flush()
    }

    /** Returns null on EOF. Throws on a corrupt stream (caller drops the connection). */
    fun readHeader(inp: InputStream, scratch: ByteArray): Header? {
        if (!readFully(inp, scratch, HEADER_SIZE)) return null
        val b = ByteBuffer.wrap(scratch, 0, HEADER_SIZE).order(ByteOrder.LITTLE_ENDIAN)
        val magic = b.short.toInt() and 0xFFFF
        if (magic != MAGIC) throw java.io.IOException("bad magic 0x${magic.toString(16)}")
        val type = b.get().toInt() and 0xFF
        val flags = b.get().toInt() and 0xFF
        val len = b.int
        if (len < 0 || len > MAX_PAYLOAD) throw java.io.IOException("bad length $len")
        return Header(type, flags, len, b.long)
    }

    fun readFully(inp: InputStream, buf: ByteArray, n: Int): Boolean {
        var off = 0
        while (off < n) {
            val r = inp.read(buf, off, n - off)
            if (r < 0) return false
            off += r
        }
        return true
    }

    fun helloPayload(width: Int, height: Int, hz: Int, codecMask: Int): ByteArray =
        ByteBuffer.allocate(7).order(ByteOrder.LITTLE_ENDIAN)
            .putShort(width.toShort()).putShort(height.toShort()).putShort(hz.toShort())
            .put(codecMask.toByte()).array()
}

data class StreamConfig(
    val hevc: Boolean,
    val width: Int,
    val height: Int,
    val fps: Int,
    val bitrateKbps: Int,
) {
    companion object {
        fun parse(p: ByteArray): StreamConfig {
            val b = ByteBuffer.wrap(p).order(ByteOrder.LITTLE_ENDIAN)
            val codec = b.get().toInt()
            val w = b.short.toInt() and 0xFFFF
            val h = b.short.toInt() and 0xFFFF
            val f = b.short.toInt() and 0xFFFF
            val br = b.int
            return StreamConfig(codec == 1, w, h, f, br)
        }
    }
}
