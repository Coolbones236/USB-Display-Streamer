package com.obinyxlabs.usbdisplay

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Assert.fail
import org.junit.Test
import java.nio.ByteBuffer
import java.nio.ByteOrder
import javax.crypto.AEADBadTagException

class ProtocolTest {

    @Test
    fun parseHexTokenHandlesWhitespaceAndValidation() {
        val valid = "  0123456789abcdefABCDEF0123456789\r\n"
        val parsed = Protocol.parseHexToken(valid)
        assertNotNull(parsed)
        assertEquals(Protocol.TOKEN_BYTES, parsed!!.size)
        assertEquals(0x01.toByte(), parsed[0])
        assertEquals(0x89.toByte(), parsed[15])
        assertEquals("0123... (16B/32hex)", Protocol.maskToken(parsed))

        assertNull(Protocol.parseHexToken(null))
        assertNull(Protocol.parseHexToken(""))
        assertNull(Protocol.parseHexToken("0123"))
        assertNull(Protocol.parseHexToken("zzzzzzzzzzzzzzzzzzzzzzzzzzzzzzzz"))
        assertEquals("<missing>", Protocol.maskToken(null))
    }

    @Test
    fun helloPayloadIncludesOptionalToken() {
        val withoutToken = Protocol.helloPayload(2560, 1600, 90, 0x03, null)
        assertEquals(7, withoutToken.size)

        val token = ByteArray(Protocol.TOKEN_BYTES) { it.toByte() }
        val withToken = Protocol.helloPayload(2560, 1600, 90, 0x03, token)
        assertEquals(7 + Protocol.TOKEN_BYTES, withToken.size)
        val bb = ByteBuffer.wrap(withToken).order(ByteOrder.LITTLE_ENDIAN)
        assertEquals(2560, bb.short.toInt() and 0xFFFF)
        assertEquals(1600, bb.short.toInt() and 0xFFFF)
        assertEquals(90, bb.short.toInt() and 0xFFFF)
        assertEquals(0x03, bb.get().toInt() and 0xFF)
        val extracted = ByteArray(Protocol.TOKEN_BYTES)
        bb.get(extracted)
        assertArrayEquals(token, extracted)
    }

    @Test
    fun rejectInfoParsesAllStructuredCodes() {
        val payload = byteArrayOf(Protocol.ERR_BAD_TOKEN.toByte()) +
            "wrong pairing token".toByteArray(Charsets.UTF_8)
        val info = RejectInfo.parse(payload)
        assertEquals(Protocol.ERR_BAD_TOKEN, info.code)
        assertEquals("ERR_BAD_TOKEN", info.codeName)
        assertEquals("ERR_BAD_TOKEN: wrong pairing token", info.formatBanner())

        val displayInit = RejectInfo.parse(byteArrayOf(Protocol.ERR_DISPLAY_INIT.toByte()))
        assertEquals("ERR_DISPLAY_INIT", displayInit.formatBanner())

        val empty = RejectInfo.parse(ByteArray(0))
        assertEquals("ERR_UNKNOWN", empty.codeName)
    }

    @Test
    fun streamConfigRoundTrips() {
        val buf = ByteBuffer.allocate(13).order(ByteOrder.LITTLE_ENDIAN)
            .put(1.toByte())
            .putShort(2560.toShort())
            .putShort(1600.toShort())
            .putShort(90.toShort())
            .putInt(20000)
            .putShort(27183.toShort())
            .array()
        val cfg = StreamConfig.parse(buf)
        assertTrue(cfg.hevc)
        assertEquals(2560, cfg.width)
        assertEquals(1600, cfg.height)
        assertEquals(90, cfg.fps)
        assertEquals(20000, cfg.bitrateKbps)
        assertEquals(27183, cfg.port)
    }

    @Test
    fun aesGcmRoundTripsAndRejectsTampering() {
        val token = Protocol.parseHexToken("00112233445566778899aabbccddeeff")!!
        val salt = ByteArray(Protocol.CRYPTO_SALT_BYTES) { (it + 1).toByte() }
        val key = Protocol.deriveSessionKey(token, salt)
        assertEquals(Protocol.TOKEN_BYTES, key.size)

        val plain = Protocol.encodeFrame(Protocol.PING, 0, 123456L, ByteArray(8) { it.toByte() })
        val cipher = Protocol.aesGcmEncrypt(key, 0, 42L, plain)
        assertEquals(plain.size + 16, cipher.size)
        assertFalse(plain.contentEquals(cipher.copyOf(plain.size)))

        val decrypted = Protocol.aesGcmDecrypt(key, 0, 42L, cipher)
        assertArrayEquals(plain, decrypted)

        // Flip a bit and confirm GCM tag verification fails.
        val tampered = cipher.copyOf()
        tampered[0] = (tampered[0].toInt() xor 0x01).toByte()
        try {
            Protocol.aesGcmDecrypt(key, 0, 42L, tampered)
            fail("Expected AEADBadTagException on tampered ciphertext")
        } catch (_: AEADBadTagException) {
            // expected
        }
    }
}
