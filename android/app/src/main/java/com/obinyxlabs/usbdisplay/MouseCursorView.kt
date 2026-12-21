package com.obinyxlabs.usbdisplay

import android.content.Context
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Path
import android.graphics.RectF
import android.view.View

class MouseCursorView(context: Context) : View(context) {
    private val fill = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.WHITE
        style = Paint.Style.FILL
    }
    private val outline = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = Color.BLACK
        style = Paint.Style.STROKE
        strokeWidth = 2f * resources.displayMetrics.density
        strokeJoin = Paint.Join.ROUND
    }
    private val cursorWidth = 20f * resources.displayMetrics.density
    private val cursorHeight = 28f * resources.displayMetrics.density
    private val cursorBitmapPaint = Paint(Paint.FILTER_BITMAP_FLAG)
    private var fallbackX = 0f
    private var fallbackY = 0f
    private var fallbackVisible = false
    private var fallbackPending = false
    private var remoteX = 0f
    private var remoteY = 0f
    private var remoteVisible = false
    private var shape: Bitmap? = null
    private var hotX = 0f
    private var hotY = 0f
    private var videoScale = 1f

    init {
        importantForAccessibility = IMPORTANT_FOR_ACCESSIBILITY_NO
    }

    fun updatePosition(normalizedX: Float, normalizedY: Float) {
        fallbackX = normalizedX.coerceIn(0f, 1f) * width
        fallbackY = normalizedY.coerceIn(0f, 1f) * height
        fallbackVisible = true
        fallbackPending = true
        invalidate()
    }

    fun setVideoScale(scale: Float) {
        videoScale = scale
        invalidate()
    }

    fun clear() {
        fallbackVisible = false
        fallbackPending = false
        remoteVisible = false
        shape = null
        invalidate()
    }

    fun updateCursor(cursor: CursorUpdate) {
        remoteX = cursor.x * width
        remoteY = cursor.y * height
        remoteVisible = cursor.visible
        if (!fallbackPending || cursor.visible) {
            fallbackX = remoteX
            fallbackY = remoteY
        }
        if (cursor.visible) fallbackPending = false
        if (cursor.shapeChanged) {
            val rgba = cursor.rgba
            shape = if (rgba == null) null else {
                val pixels = IntArray(cursor.width * cursor.height) { i ->
                    val offset = i * 4
                    ((rgba[offset + 3].toInt() and 0xFF) shl 24) or
                        ((rgba[offset].toInt() and 0xFF) shl 16) or
                        ((rgba[offset + 1].toInt() and 0xFF) shl 8) or
                        (rgba[offset + 2].toInt() and 0xFF)
                }
                Bitmap.createBitmap(pixels, cursor.width, cursor.height, Bitmap.Config.ARGB_8888)
            }
            hotX = cursor.hotX.toFloat()
            hotY = cursor.hotY.toFloat()
        }
        invalidate()
    }

    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)
        if (fallbackPending && fallbackVisible) {
            drawFallback(canvas, fallbackX, fallbackY)
        } else if (remoteVisible) {
            val bitmap = shape
            if (bitmap != null) {
                val left = remoteX - hotX * videoScale
                val top = remoteY - hotY * videoScale
                canvas.drawBitmap(
                    bitmap, null,
                    RectF(left, top, left + bitmap.width * videoScale, top + bitmap.height * videoScale),
                    cursorBitmapPaint
                )
            }
            else drawFallback(canvas, remoteX, remoteY)
        }
    }

    private fun drawFallback(canvas: Canvas, x: Float, y: Float) {
        val cursor = Path().apply {
            moveTo(x, y)
            lineTo(x, y + cursorHeight)
            lineTo(x + cursorWidth * 0.28f, y + cursorHeight * 0.72f)
            lineTo(x + cursorWidth * 0.48f, y + cursorHeight)
            lineTo(x + cursorWidth * 0.66f, y + cursorHeight * 0.91f)
            lineTo(x + cursorWidth * 0.47f, y + cursorHeight * 0.65f)
            lineTo(x + cursorWidth, y + cursorHeight * 0.62f)
            close()
        }
        canvas.drawPath(cursor, fill)
        canvas.drawPath(cursor, outline)
    }
}
