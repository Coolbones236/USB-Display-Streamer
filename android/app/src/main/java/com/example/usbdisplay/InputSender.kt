package com.example.usbdisplay

import android.view.MotionEvent
import android.view.View
import java.nio.ByteBuffer
import java.nio.ByteOrder

/**
 * Converts MotionEvents into the 16-byte wire events. Coordinates are normalized to the SurfaceView,
 * which is sized to exactly match the video aspect ratio, so (0,0)-(1,1) maps to the virtual monitor.
 */
class InputSender(
    private val conn: Connection,
    private val onMouseMove: (Float, Float) -> Unit,
) {

    fun onTouch(v: View, e: MotionEvent): Boolean {
        val w = v.width.toFloat().coerceAtLeast(1f)
        val h = v.height.toFloat().coerceAtLeast(1f)
        val masked = e.actionMasked
        val out = ByteBuffer.allocate(16 * e.pointerCount).order(ByteOrder.LITTLE_ENDIAN)
        var n = 0

        fun add(i: Int, action: Int) {
            val tool = when (e.getToolType(i)) {
                MotionEvent.TOOL_TYPE_STYLUS -> Protocol.TOOL_STYLUS
                MotionEvent.TOOL_TYPE_ERASER -> Protocol.TOOL_ERASER
                MotionEvent.TOOL_TYPE_MOUSE -> Protocol.TOOL_MOUSE
                else -> Protocol.TOOL_FINGER
            }
            val barrel = if (e.buttonState and MotionEvent.BUTTON_STYLUS_PRIMARY != 0) 1 else 0
            out.put(e.getPointerId(i).toByte()).put(action.toByte()).put(tool.toByte()).put(barrel.toByte())
            out.putFloat((e.getX(i) / w).coerceIn(0f, 1f))
            out.putFloat((e.getY(i) / h).coerceIn(0f, 1f))
            out.putFloat(e.getPressure(i).coerceIn(0f, 1f))
            if (tool == Protocol.TOOL_MOUSE) {
                onMouseMove((e.getX(i) / w).coerceIn(0f, 1f), (e.getY(i) / h).coerceIn(0f, 1f))
            }
            n++
        }

        when (masked) {
            MotionEvent.ACTION_DOWN, MotionEvent.ACTION_POINTER_DOWN -> add(e.actionIndex, Protocol.ACTION_DOWN)
            MotionEvent.ACTION_UP, MotionEvent.ACTION_POINTER_UP -> add(e.actionIndex, Protocol.ACTION_UP)
            MotionEvent.ACTION_CANCEL -> for (i in 0 until e.pointerCount) add(i, Protocol.ACTION_CANCEL)
            MotionEvent.ACTION_MOVE -> for (i in 0 until e.pointerCount) add(i, Protocol.ACTION_MOVE)
            else -> return false
        }
        if (n > 0) conn.sendTouch(out.array().copyOf(16 * n), n)
        return true
    }

    /** Stylus hover (pen near the glass but not touching). */
    fun onHover(v: View, e: MotionEvent): Boolean {
        if (e.actionMasked != MotionEvent.ACTION_HOVER_MOVE) return false
        val tool = when (e.getToolType(0)) {
            MotionEvent.TOOL_TYPE_STYLUS -> Protocol.TOOL_STYLUS
            MotionEvent.TOOL_TYPE_MOUSE -> Protocol.TOOL_MOUSE
            else -> return false
        }
        val w = v.width.toFloat().coerceAtLeast(1f)
        val h = v.height.toFloat().coerceAtLeast(1f)
        if (tool == Protocol.TOOL_MOUSE) {
            onMouseMove((e.x / w).coerceIn(0f, 1f), (e.y / h).coerceIn(0f, 1f))
        }
        val b = ByteBuffer.allocate(16).order(ByteOrder.LITTLE_ENDIAN)
        b.put(e.getPointerId(0).toByte()).put(Protocol.ACTION_HOVER.toByte())
            .put(tool.toByte()).put(0)
        b.putFloat((e.x / w).coerceIn(0f, 1f)).putFloat((e.y / h).coerceIn(0f, 1f)).putFloat(0f)
        conn.sendTouch(b.array(), 1)
        return true
    }
}
