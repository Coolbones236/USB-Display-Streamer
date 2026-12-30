package com.obinyxlabs.usbdisplay

import android.media.MediaCodecList
import android.media.MediaFormat
import java.io.InputStream
import java.io.OutputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.security.MessageDigest
import javax.crypto.Cipher
import javax.crypto.spec.GCMParameterSpec
import javax.crypto.spec.SecretKeySpec

/** Keep in sync with docs/protocol.md and pc/src/protocol.h. All integers little-endian. */
object Protocol {
    const val MAGIC = 0x5544
    const val HEADER_SIZE = 16
    const val TOKEN_BYTES = 16
    const val MAX_PAYLOAD = 8 * 1024 * 1024

    const val HELLO = 0x01
    const val CONFIG = 0x02
    const val VIDEO = 0x03
    const val PING = 0x04
    const val PONG = 0x05
    const val REQ_IDR = 0x06
    const val REJECT = 0x07
    const val ENC_FRAME = 0x08
    const val CRYPTO_INIT = 0x09
    const val TOUCH = 0x10

    const val FLAG_HELLO_CRYPTO = 1
    const val CIPHER_AES_128_GCM = 1
    const val CRYPTO_SALT_BYTES = 12
    const val GCM_TAG_BITS = 128

    const val ERR_BAD_TOKEN = 1
    const val ERR_CODEC_MISMATCH = 2
    const val ERR_PROTOCOL_VERSION = 3
    const val ERR_DISPLAY_INIT = 4
    const val ERR_SERVER_STOPPED = 5

    fun rejectCodeName(code: Int): String = when (code) {
        ERR_BAD_TOKEN -> "ERR_BAD_TOKEN"
        ERR_CODEC_MISMATCH -> "ERR_CODEC_MISMATCH"
        ERR_PROTOCOL_VERSION -> "ERR_PROTOCOL_VERSION"
        ERR_DISPLAY_INIT -> "ERR_DISPLAY_INIT"
        ERR_SERVER_STOPPED -> "ERR_SERVER_STOPPED"
        else -> "ERR_UNKNOWN($code)"
    }
    const val SCROLL = 0x11
    const val KEY = 0x12
    const val TOUCH_EXT = 0x14
    const val CURSOR = 0x20
    const val AUDIO = 0x21

    const val FLAG_KEY = 1
    const val FLAG_PARAMS = 2
    const val FLAG_CURSOR_SHAPE = 1
    const val TOUCH_EVENT_SIZE = 24

    const val KEY_VIRTUAL = 0
    const val KEY_UNICODE = 1

    const val ACTION_DOWN = 0
    const val ACTION_MOVE = 1
    const val ACTION_UP = 2
    const val ACTION_CANCEL = 3
    const val ACTION_HOVER = 4

    const val TOOL_FINGER = 0
    const val TOOL_STYLUS = 1
    const val TOOL_ERASER = 2
    const val TOOL_MOUSE = 3

    private val cachedCodecMask: Int by lazy {
        val decoders = MediaCodecList(MediaCodecList.REGULAR_CODECS).codecInfos
            .filterNot { it.isEncoder }
            .flatMap { info -> info.supportedTypes.map { type -> type.lowercase() } }
            .toSet()
        var mask = 0
        if (MediaFormat.MIMETYPE_VIDEO_AVC in decoders) mask = mask or 0x01
        if (MediaFormat.MIMETYPE_VIDEO_HEVC in decoders) mask = mask or 0x02
        mask
    }

    fun supportedCodecMask(): Int = cachedCodecMask

    class Header(val type: Int, val flags: Int, val length: Int, val ptsUs: Long)

    fun encodeFrame(type: Int, flags: Int, ptsUs: Long, payload: ByteArray): ByteArray {
        val b = ByteBuffer.allocate(HEADER_SIZE + payload.size).order(ByteOrder.LITTLE_ENDIAN)
        b.putShort(MAGIC.toShort()).put(type.toByte()).put(flags.toByte())
        b.putInt(payload.size).putLong(ptsUs).put(payload)
        return b.array()
    }

    fun writeFrame(out: OutputStream, type: Int, flags: Int, ptsUs: Long, payload: ByteArray) {
        out.write(encodeFrame(type, flags, ptsUs, payload))
        out.flush()
    }

    fun deriveSessionKey(token: ByteArray, salt: ByteArray): ByteArray {
        require(token.size == TOKEN_BYTES && salt.size == CRYPTO_SALT_BYTES) {
            "invalid token or salt size"
        }
        val md = MessageDigest.getInstance("SHA-256")
        md.update(token)
        md.update(salt)
        return md.digest().copyOf(TOKEN_BYTES)
    }

    fun buildGcmNonce(direction: Int, counter: Long): ByteArray =
        ByteBuffer.allocate(12).order(ByteOrder.LITTLE_ENDIAN)
            .put(direction.toByte()).put(0).put(0).put(0)
            .putLong(counter).array()

    fun aesGcmEncrypt(key: ByteArray, direction: Int, counter: Long, plain: ByteArray): ByteArray {
        val cipher = Cipher.getInstance("AES/GCM/NoPadding")
        cipher.init(
            Cipher.ENCRYPT_MODE,
            SecretKeySpec(key, "AES"),
            GCMParameterSpec(GCM_TAG_BITS, buildGcmNonce(direction, counter))
        )
        return cipher.doFinal(plain)
    }

    fun aesGcmDecrypt(key: ByteArray, direction: Int, counter: Long, cipherAndTag: ByteArray): ByteArray {
        val cipher = Cipher.getInstance("AES/GCM/NoPadding")
        cipher.init(
            Cipher.DECRYPT_MODE,
            SecretKeySpec(key, "AES"),
            GCMParameterSpec(GCM_TAG_BITS, buildGcmNonce(direction, counter))
        )
        return cipher.doFinal(cipherAndTag)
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

    fun parseHexToken(hex: String?): ByteArray? {
        val cleaned = hex?.replace("\r", "")?.replace("\n", "")?.trim() ?: return null
        if (cleaned.length != TOKEN_BYTES * 2) return null
        val out = ByteArray(TOKEN_BYTES)
        for (i in 0 until TOKEN_BYTES) {
            val hi = Character.digit(cleaned[i * 2], 16)
            val lo = Character.digit(cleaned[i * 2 + 1], 16)
            if (hi < 0 || lo < 0) return null
            out[i] = ((hi shl 4) or lo).toByte()
        }
        return out
    }

    fun maskToken(token: ByteArray?): String {
        if (token == null || token.isEmpty()) return "<missing>"
        val hexChars = "0123456789abcdef"
        val prefixBytes = minOf(token.size, 2)
        val sb = StringBuilder(prefixBytes * 2 + 16)
        for (i in 0 until prefixBytes) {
            val b = token[i].toInt() and 0xFF
            sb.append(hexChars[(b ushr 4) and 0x0F])
            sb.append(hexChars[b and 0x0F])
        }
        sb.append("... (${token.size}B/${token.size * 2}hex)")
        return sb.toString()
    }

    fun helloPayload(
        width: Int,
        height: Int,
        hz: Int,
        codecMask: Int,
        token: ByteArray? = null,
    ): ByteArray {
        val validToken = token?.takeIf { it.size == TOKEN_BYTES }
        val buf = ByteBuffer.allocate(if (validToken != null) 7 + TOKEN_BYTES else 7)
            .order(ByteOrder.LITTLE_ENDIAN)
            .putShort(width.toShort()).putShort(height.toShort()).putShort(hz.toShort())
            .put(codecMask.toByte())
        if (validToken != null) buf.put(validToken)
        return buf.array()
    }
}

data class RejectInfo(
    val code: Int,
    val codeName: String,
    val detail: String,
) {
    fun formatBanner(): String =
        if (detail.isNotEmpty()) "$codeName: $detail" else codeName

    companion object {
        fun parse(p: ByteArray): RejectInfo {
            if (p.isEmpty()) {
                return RejectInfo(0, "ERR_UNKNOWN", "empty reject payload")
            }
            val code = p[0].toInt() and 0xFF
            val detail = if (p.size > 1) {
                String(p, 1, p.size - 1, Charsets.UTF_8).trim()
            } else {
                ""
            }
            return RejectInfo(code, Protocol.rejectCodeName(code), detail)
        }
    }
}

data class StreamConfig(
    val hevc: Boolean,
    val width: Int,
    val height: Int,
    val fps: Int,
    val bitrateKbps: Int,
    val port: Int,
) {
    companion object {
        fun parse(p: ByteArray): StreamConfig {
            require(p.size == 13) { "invalid CONFIG packet size" }
            val b = ByteBuffer.wrap(p).order(ByteOrder.LITTLE_ENDIAN)
            val codec = b.get().toInt()
            val w = b.short.toInt() and 0xFFFF
            val h = b.short.toInt() and 0xFFFF
            val f = b.short.toInt() and 0xFFFF
            val br = b.int
            val port = b.short.toInt() and 0xFFFF
            require(codec in 0..1 && w > 0 && h > 0 && f > 0 && br > 0 && port in 1..65535) {
                "invalid CONFIG values"
            }
            return StreamConfig(codec == 1, w, h, f, br, port)
        }
    }
}

data class AudioChunk(
    val sampleRate: Int,
    val channels: Int,
    val pcm: ByteArray,
) {
    companion object {
        fun parse(p: ByteArray): AudioChunk {
            require(p.size > 6) { "short AUDIO packet" }
            val b = ByteBuffer.wrap(p).order(ByteOrder.LITTLE_ENDIAN)
            val sampleRate = b.int
            val channels = b.get().toInt() and 0xFF
            val bits = b.get().toInt() and 0xFF
            val pcmLen = p.size - 6
            require(
                sampleRate in 8000..192000 &&
                    channels in 1..2 &&
                    bits == 16 &&
                    pcmLen % (channels * 2) == 0
            ) { "invalid AUDIO packet" }
            return AudioChunk(sampleRate, channels, p.copyOfRange(6, p.size))
        }
    }
}

data class CursorUpdate(
    val x: Float,
    val y: Float,
    val visible: Boolean,
    val shapeChanged: Boolean,
    val width: Int,
    val height: Int,
    val hotX: Int,
    val hotY: Int,
    val rgba: ByteArray?,
) {
    companion object {
        fun parse(flags: Int, p: ByteArray): CursorUpdate {
            require(p.size >= 17) { "short CURSOR packet" }
            val b = ByteBuffer.wrap(p).order(ByteOrder.LITTLE_ENDIAN)
            val x = b.float
            val y = b.float
            val visible = b.get().toInt() != 0
            val w = b.short.toInt() and 0xFFFF
            val h = b.short.toInt() and 0xFFFF
            val hotX = b.short.toInt() and 0xFFFF
            val hotY = b.short.toInt() and 0xFFFF
            val shapeChanged = (flags and Protocol.FLAG_CURSOR_SHAPE) != 0
            require(x.isFinite() && y.isFinite() && w <= 256 && h <= 256) { "invalid CURSOR packet" }
            val pixelCount = w * h
            require(!shapeChanged || pixelCount * 4 == p.size - 17) { "invalid CURSOR bitmap size" }
            require(shapeChanged || p.size == 17) { "unexpected cursor bitmap data" }
            require((w == 0 && h == 0) || hotX < w && hotY < h) { "invalid cursor hotspot" }
            return CursorUpdate(
                x.coerceIn(0f, 1f), y.coerceIn(0f, 1f), visible, shapeChanged,
                w, h, hotX, hotY, if (shapeChanged && pixelCount > 0) p.copyOfRange(17, p.size) else null
            )
        }
    }
}
