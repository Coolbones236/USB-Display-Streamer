package com.obinyxlabs.usbdisplay

import android.os.Handler
import android.os.Looper
import android.view.MotionEvent
import android.view.View
import android.view.ViewConfiguration
import java.nio.ByteBuffer
import java.nio.ByteOrder
import kotlin.math.abs
import kotlin.math.atan2
import kotlin.math.cos
import kotlin.math.min
import kotlin.math.sin

enum class InputMode { TOUCH, TRACKPAD, STYLUS }

class InputSender(
    private val conn: Connection,
    private val onPointerMove: (Float, Float) -> Unit,
) {
    var mode = InputMode.TOUCH
        set(value) {
            if (field == InputMode.TRACKPAD && value != InputMode.TRACKPAD) releaseTrackpadDrag()
            field = value
        }
    @Volatile var forwardingEnabled = true
    private val ui = Handler(Looper.getMainLooper())
    private var cursorX = 0.5f
    private var cursorY = 0.5f
    private var lastX = 0f
    private var lastY = 0f
    private var lastCentroidX = 0f
    private var lastCentroidY = 0f
    private var downAt = 0L
    private var downX = 0f
    private var downY = 0f
    private var downCentroidX = 0f
    private var downCentroidY = 0f
    private var moved = false
    private var twoFingerGesture = false
    private var directScroll = false
    private var lastStylusEventMs = 0L
    private var lastTapUpAt = 0L
    private var lastTapUpX = 0f
    private var lastTapUpY = 0f
    private var trackpadDragging = false

    private fun isStylusTool(toolType: Int): Boolean =
        toolType == MotionEvent.TOOL_TYPE_STYLUS || toolType == MotionEvent.TOOL_TYPE_ERASER

    private fun shouldIgnorePointer(e: MotionEvent, pointerIndex: Int): Boolean {
        val toolType = e.getToolType(pointerIndex)
        if (isStylusTool(toolType) || toolType == MotionEvent.TOOL_TYPE_MOUSE) return false
        if (mode == InputMode.STYLUS) return true
        // Smart palm rejection in Touch mode while stylus is actively hovering/drawing.
        return lastStylusEventMs != 0L && (e.eventTime - lastStylusEventMs) in 0L..500L
    }

    private fun noteStylusActivity(e: MotionEvent) {
        for (i in 0 until e.pointerCount) {
            if (isStylusTool(e.getToolType(i))) {
                lastStylusEventMs = e.eventTime
                return
            }
        }
    }

    fun releaseTrackpadDrag() {
        if (trackpadDragging) {
            trackpadDragging = false
            sendMouse(cursorX, cursorY, Protocol.ACTION_UP, 1)
        }
    }

    fun onTouch(v: View, e: MotionEvent): Boolean {
        if (!forwardingEnabled) return true
        noteStylusActivity(e)
        return if (mode == InputMode.TRACKPAD) trackpad(v, e) else direct(v, e)
    }

    private fun direct(v: View, e: MotionEvent): Boolean {
        val w = v.width.toFloat().coerceAtLeast(1f)
        val h = v.height.toFloat().coerceAtLeast(1f)
        val allowTwoFingerScroll = mode == InputMode.TOUCH &&
            (lastStylusEventMs == 0L || e.eventTime - lastStylusEventMs > 500L)

        if (allowTwoFingerScroll && e.actionMasked == MotionEvent.ACTION_POINTER_DOWN && e.pointerCount == 2) {
            lastCentroidX = (e.getX(0) + e.getX(1)) * 0.5f
            lastCentroidY = (e.getY(0) + e.getY(1)) * 0.5f
            twoFingerDistance = kotlin.math.hypot(
                (e.getX(0) - e.getX(1)).toDouble(), (e.getY(0) - e.getY(1)).toDouble()
            ).toFloat()
        }
        if (allowTwoFingerScroll && e.actionMasked == MotionEvent.ACTION_MOVE && e.pointerCount == 2) {
            val centroidX = (e.getX(0) + e.getX(1)) * 0.5f
            val centroidY = (e.getY(0) + e.getY(1)) * 0.5f
            val dx = centroidX - lastCentroidX
            val dy = centroidY - lastCentroidY
            val centroidDelta = kotlin.math.hypot(dx.toDouble(), dy.toDouble()).toFloat()
            val distanceChange = abs(
                kotlin.math.hypot((e.getX(0) - e.getX(1)).toDouble(), (e.getY(0) - e.getY(1)).toDouble())
                    .toFloat() - twoFingerDistance
            )
            if (directScroll || (centroidDelta > 2f && centroidDelta > distanceChange)) {
                if (!directScroll) sendEvents(e, Protocol.ACTION_CANCEL, w, h)
                directScroll = true
                val centerX = (centroidX / w).coerceIn(0f, 1f)
                val centerY = (centroidY / h).coerceIn(0f, 1f)
                moveFallback(centerX, centerY)
                val scale = 40f * v.resources.displayMetrics.density
                conn.sendScroll(-dx / scale, -dy / scale, centerX, centerY)
                lastCentroidX = centroidX
                lastCentroidY = centroidY
                return true
            }
            lastCentroidX = centroidX
            lastCentroidY = centroidY
        }

        when (e.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                directScroll = false
                if (shouldIgnorePointer(e, e.actionIndex)) return true
                if (e.getToolType(0) == MotionEvent.TOOL_TYPE_FINGER) {
                    ui.postDelayed(longPress, 500)
                    longPressX = e.x / w
                    longPressY = e.y / h
                    longPressViewX = e.x
                    longPressViewY = e.y
                    longPressPointerId = e.getPointerId(0)
                }
                moveFallback(e.x / w, e.y / h)
                sendEvents(e, Protocol.ACTION_DOWN, w, h, e.actionIndex)
            }
            MotionEvent.ACTION_POINTER_DOWN -> {
                ui.removeCallbacks(longPress)
                if (shouldIgnorePointer(e, e.actionIndex)) return true
                sendEvents(e, Protocol.ACTION_DOWN, w, h, e.actionIndex)
            }
            MotionEvent.ACTION_MOVE -> {
                val slop = 8f * v.resources.displayMetrics.density
                if (kotlin.math.hypot((e.x - longPressViewX).toDouble(), (e.y - longPressViewY).toDouble()) > slop) {
                    ui.removeCallbacks(longPress)
                }
                for (i in 0 until e.pointerCount) {
                    if (!shouldIgnorePointer(e, i)) moveFallback(e.getX(i) / w, e.getY(i) / h)
                }
                if (!directScroll) sendEvents(e, Protocol.ACTION_MOVE, w, h)
            }
            MotionEvent.ACTION_UP, MotionEvent.ACTION_POINTER_UP -> {
                ui.removeCallbacks(longPress)
                if (directScroll) {
                    if (e.actionMasked == MotionEvent.ACTION_UP) directScroll = false
                } else if (!shouldIgnorePointer(e, e.actionIndex)) {
                    sendEvents(e, Protocol.ACTION_UP, w, h, e.actionIndex)
                }
            }
            MotionEvent.ACTION_CANCEL -> {
                ui.removeCallbacks(longPress)
                if (!directScroll) sendEvents(e, Protocol.ACTION_CANCEL, w, h)
                directScroll = false
            }
            else -> return false
        }
        return true
    }

    private var twoFingerDistance = 0f
    private var longPressX = 0f
    private var longPressY = 0f
    private var longPressViewX = 0f
    private var longPressViewY = 0f
    private var longPressPointerId = 0
    private val longPress = Runnable {
        sendEvent(longPressPointerId, Protocol.ACTION_CANCEL, Protocol.TOOL_FINGER, 0,
            longPressX, longPressY, 0f, 0f, 0f)
        click(longPressX, longPressY, right = true)
    }

    private fun trackpad(v: View, e: MotionEvent): Boolean {
        val w = v.width.toFloat().coerceAtLeast(1f)
        val h = v.height.toFloat().coerceAtLeast(1f)
        val tapSlop = ViewConfiguration.get(v.context).scaledTouchSlop
        when (e.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                downAt = e.eventTime
                lastX = e.x
                lastY = e.y
                downX = e.x
                downY = e.y
                moved = false
                twoFingerGesture = false
                // Double-tap-and-hold initiates a left-button drag in Trackpad mode.
                val sinceLastTap = e.eventTime - lastTapUpAt
                val nearLastTap = kotlin.math.hypot(
                    (e.x - lastTapUpX).toDouble(), (e.y - lastTapUpY).toDouble()
                ) <= tapSlop * 2.5
                if (sinceLastTap in 1L..300L && nearLastTap) {
                    trackpadDragging = true
                    sendMouse(cursorX, cursorY, Protocol.ACTION_DOWN, 1)
                }
                moveFallback(cursorX, cursorY)
                return true
            }
            MotionEvent.ACTION_POINTER_DOWN -> {
                if (trackpadDragging) releaseTrackpadDrag()
                if (e.pointerCount >= 2) {
                    twoFingerGesture = true
                    lastCentroidX = (e.getX(0) + e.getX(1)) * 0.5f
                    lastCentroidY = (e.getY(0) + e.getY(1)) * 0.5f
                    downCentroidX = lastCentroidX
                    downCentroidY = lastCentroidY
                }
                return true
            }
            MotionEvent.ACTION_MOVE -> {
                // Fingers jitter during a tap; only travel beyond the system slop counts as a move.
                if (e.pointerCount >= 2 && twoFingerGesture) {
                    val centroidX = (e.getX(0) + e.getX(1)) * 0.5f
                    val centroidY = (e.getY(0) + e.getY(1)) * 0.5f
                    val dx = centroidX - lastCentroidX
                    val dy = centroidY - lastCentroidY
                    if (abs(centroidX - downCentroidX) > tapSlop || abs(centroidY - downCentroidY) > tapSlop) {
                        moved = true
                    }
                    if (abs(dx) > 0.5f || abs(dy) > 0.5f) {
                        val scale = 40f * v.resources.displayMetrics.density
                        conn.sendScroll(-dx / scale, -dy / scale, cursorX, cursorY)
                    }
                    lastCentroidX = centroidX
                    lastCentroidY = centroidY
                } else {
                    val dx = e.x - lastX
                    val dy = e.y - lastY
                    val density = v.resources.displayMetrics.density
                    val speed = kotlin.math.hypot(dx.toDouble(), dy.toDouble()).toFloat()
                    val acceleration = 1f + min(speed / (30f * density), 2f)
                    if (abs(e.x - downX) > tapSlop || abs(e.y - downY) > tapSlop) moved = true
                    cursorX = (cursorX + dx * acceleration / w).coerceIn(0f, 1f)
                    cursorY = (cursorY + dy * acceleration / h).coerceIn(0f, 1f)
                    moveFallback(cursorX, cursorY)
                    sendMouse(cursorX, cursorY, Protocol.ACTION_MOVE, if (trackpadDragging) 1 else 0)
                    lastX = e.x
                    lastY = e.y
                }
                return true
            }
            MotionEvent.ACTION_POINTER_UP -> {
                if (!moved && twoFingerGesture) click(cursorX, cursorY, right = true)
                return true
            }
            MotionEvent.ACTION_UP -> {
                if (trackpadDragging) {
                    releaseTrackpadDrag()
                    lastTapUpAt = 0L
                } else if (!moved && !twoFingerGesture && e.eventTime - downAt < 500) {
                    click(cursorX, cursorY)
                    lastTapUpAt = e.eventTime
                    lastTapUpX = e.x
                    lastTapUpY = e.y
                } else {
                    lastTapUpAt = 0L
                }
                twoFingerGesture = false
                return true
            }
            MotionEvent.ACTION_CANCEL -> {
                releaseTrackpadDrag()
                twoFingerGesture = false
                return true
            }
        }
        return true
    }

    fun onHover(v: View, e: MotionEvent): Boolean {
        if (!forwardingEnabled) return true
        if (e.actionMasked != MotionEvent.ACTION_HOVER_MOVE &&
            e.actionMasked != MotionEvent.ACTION_BUTTON_PRESS &&
            e.actionMasked != MotionEvent.ACTION_BUTTON_RELEASE) return false
        val tool = e.getToolType(0)
        val w = v.width.toFloat().coerceAtLeast(1f)
        val h = v.height.toFloat().coerceAtLeast(1f)
        val x = (e.x / w).coerceIn(0f, 1f)
        val y = (e.y / h).coerceIn(0f, 1f)
        if (tool == MotionEvent.TOOL_TYPE_MOUSE) {
            moveFallback(x, y)
            sendMouse(x, y, Protocol.ACTION_HOVER, 0)
            return true
        }
        if (tool == MotionEvent.TOOL_TYPE_STYLUS || tool == MotionEvent.TOOL_TYPE_ERASER) {
            lastStylusEventMs = e.eventTime
            moveFallback(x, y)
            sendEvent(
                0, Protocol.ACTION_HOVER, toolFor(tool), barrel(e), x, y,
                e.getPressure(0).coerceIn(0f, 1f), tiltX(e), tiltY(e)
            )
            return true
        }
        return false
    }

    fun sendKey(keyCode: Int, down: Boolean) = conn.sendKey(Protocol.KEY_VIRTUAL, keyCode, down)

    fun updateRemotePosition(x: Float, y: Float) {
        cursorX = x.coerceIn(0f, 1f)
        cursorY = y.coerceIn(0f, 1f)
    }

    fun sendUnicode(codeUnit: Char) {
        conn.sendKey(Protocol.KEY_UNICODE, codeUnit.code, true)
        conn.sendKey(Protocol.KEY_UNICODE, codeUnit.code, false)
    }

    private fun click(x: Float, y: Float, right: Boolean = false) {
        val buttons = if (right) 2 else 1
        sendMouse(x, y, Protocol.ACTION_DOWN, buttons)
        sendMouse(x, y, Protocol.ACTION_UP, buttons)
    }

    private fun sendMouse(x: Float, y: Float, action: Int, buttons: Int) =
        sendEvent(0, action, Protocol.TOOL_MOUSE, buttons, x, y, 0f, 0f, 0f)

    private fun sendEvents(e: MotionEvent, action: Int, w: Float, h: Float, onlyIndex: Int = -1) {
        val rawIndices = if (onlyIndex >= 0) listOf(onlyIndex) else (0 until e.pointerCount).toList()
        val indices = if (action == Protocol.ACTION_CANCEL) rawIndices
                      else rawIndices.filterNot { shouldIgnorePointer(e, it) }
        if (indices.isEmpty()) return
        val buffer = ByteBuffer.allocate(Protocol.TOUCH_EVENT_SIZE * indices.size).order(ByteOrder.LITTLE_ENDIAN)
        indices.forEach { i ->
            val toolType = e.getToolType(i)
            val x = (e.getX(i) / w).coerceIn(0f, 1f)
            val y = (e.getY(i) / h).coerceIn(0f, 1f)
            val type = toolFor(toolType)
            val buttons = when (type) {
                Protocol.TOOL_STYLUS, Protocol.TOOL_ERASER -> barrel(e)
                Protocol.TOOL_MOUSE -> if (e.buttonState and MotionEvent.BUTTON_SECONDARY != 0) 2 else 1
                else -> 0
            }
            putEvent(
                buffer, e.getPointerId(i), action, type, buttons, x, y,
                e.getPressure(i).coerceIn(0f, 1f), tiltX(e, i), tiltY(e, i)
            )
            if (type == Protocol.TOOL_MOUSE) moveFallback(x, y)
        }
        conn.sendTouch(buffer.array(), indices.size)
    }

    private fun sendEvent(
        id: Int, action: Int, tool: Int, buttons: Int, x: Float, y: Float, pressure: Float, tiltX: Float, tiltY: Float
    ) {
        val buffer = ByteBuffer.allocate(Protocol.TOUCH_EVENT_SIZE).order(ByteOrder.LITTLE_ENDIAN)
        putEvent(buffer, id, action, tool, buttons, x, y, pressure, tiltX, tiltY)
        conn.sendTouch(buffer.array(), 1)
    }

    private fun putEvent(
        b: ByteBuffer, id: Int, action: Int, tool: Int, buttons: Int,
        x: Float, y: Float, pressure: Float, tiltX: Float, tiltY: Float
    ) {
        b.put(id.toByte()).put(action.toByte()).put(tool.toByte()).put(buttons.toByte())
            .putFloat(x).putFloat(y).putFloat(pressure).putFloat(tiltX).putFloat(tiltY)
    }

    private fun toolFor(tool: Int): Int = when (tool) {
        MotionEvent.TOOL_TYPE_STYLUS -> Protocol.TOOL_STYLUS
        MotionEvent.TOOL_TYPE_ERASER -> Protocol.TOOL_ERASER
        MotionEvent.TOOL_TYPE_MOUSE -> Protocol.TOOL_MOUSE
        else -> Protocol.TOOL_FINGER
    }

    private fun barrel(e: MotionEvent) =
        if (e.buttonState and MotionEvent.BUTTON_STYLUS_PRIMARY != 0) 1 else 0

    // Android gives tilt from vertical plus the direction the tip points (0 = up, +PI/2 = right).
    // Windows wants degrees of lean: +X when the pen leans right, +Y when it leans toward the user.
    private fun tiltX(e: MotionEvent, i: Int = 0) =
        axisTilt(e, i, -sin(e.getAxisValue(MotionEvent.AXIS_ORIENTATION, i)))

    private fun tiltY(e: MotionEvent, i: Int = 0) =
        axisTilt(e, i, cos(e.getAxisValue(MotionEvent.AXIS_ORIENTATION, i)))

    private fun axisTilt(e: MotionEvent, i: Int, direction: Float): Float {
        val tilt = e.getAxisValue(MotionEvent.AXIS_TILT, i)
        return Math.toDegrees(atan2(sin(tilt) * direction, cos(tilt)).toDouble()).toFloat()
            .coerceIn(-90f, 90f)
    }

    private fun moveFallback(x: Float, y: Float) {
        cursorX = x.coerceIn(0f, 1f)
        cursorY = y.coerceIn(0f, 1f)
        onPointerMove(cursorX, cursorY)
    }
}
