package com.example.usbdisplay

import android.content.Context
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.Path
import android.view.View

class MouseCursorView(context: Context) : View(context) {
    private val fill = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = android.graphics.Color.WHITE
        style = Paint.Style.FILL
    }
    private val outline = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = android.graphics.Color.BLACK
        style = Paint.Style.STROKE
        strokeWidth = 2f * resources.displayMetrics.density
        strokeJoin = Paint.Join.ROUND
    }
    private val cursorWidth = 20f * resources.displayMetrics.density
    private val cursorHeight = 28f * resources.displayMetrics.density
    private var x = 0f
    private var y = 0f
    private var positioned = false

    init {
        importantForAccessibility = IMPORTANT_FOR_ACCESSIBILITY_NO
    }

    fun updatePosition(normalizedX: Float, normalizedY: Float) {
        x = normalizedX.coerceIn(0f, 1f) * width
        y = normalizedY.coerceIn(0f, 1f) * height
        positioned = true
        invalidate()
    }

    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)
        if (!positioned) return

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
