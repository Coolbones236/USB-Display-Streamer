package com.example.usbdisplay

import android.app.Activity
import android.content.Context
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.util.DisplayMetrics
import android.view.Gravity
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.View
import android.view.WindowInsets
import android.view.WindowInsetsController
import android.view.WindowManager
import android.view.inputmethod.InputMethodManager
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.InputConnection
import android.view.inputmethod.InputConnectionWrapper
import android.widget.FrameLayout
import android.widget.Button
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.TextView
import java.util.concurrent.ExecutorService
import java.util.concurrent.Executors
import java.util.concurrent.RejectedExecutionException
import java.util.concurrent.atomic.AtomicLong

class MainActivity : Activity(), Connection.Listener, SurfaceHolder.Callback {

    private val ui = Handler(Looper.getMainLooper())

    private lateinit var root: FrameLayout
    private lateinit var surfaceView: SurfaceView
    private lateinit var mouseCursor: MouseCursorView
    private lateinit var overlay: TextView
    private lateinit var conn: Connection
    private lateinit var decoder: VideoDecoder
    private lateinit var input: InputSender
    private lateinit var keyboardField: EditText
    private lateinit var controls: LinearLayout
    private lateinit var pill: Button
    private lateinit var modeButton: Button
    private lateinit var connectionButton: Button
    private lateinit var hudExpanded: LinearLayout
    private lateinit var hudCollapsed: Button
    private lateinit var hudStatus: TextView
    private lateinit var inputForwardingButton: Button

    @Volatile private var state = "Waiting for PC..."
    @Volatile private var rttMs = Double.NaN
    private val bytesWindow = AtomicLong(0)
    @Volatile private var cfg: StreamConfig? = null
    private var statsVisible = false
    private var lastRendered = 0
    private var lastTick = System.nanoTime()
    @Volatile private var lastStallRequest = 0L
    @Volatile private var decoderStartNs = 0L
    private var keyboardVisible = false
    private var surfaceWidth = 0
    private var surfaceHeight = 0
    @Volatile private var activityResumed = false
    private val heldModifiers = mutableSetOf<Int>()
    private val decoderWorker: ExecutorService = Executors.newSingleThreadExecutor {
        Thread(it, "usb-display-decoder-control").apply { isDaemon = true }
    }
    private val connectionWorker: ExecutorService = Executors.newSingleThreadExecutor {
        Thread(it, "usb-display-connection-control").apply { isDaemon = true }
    }
    private val hudAutoCollapse = Runnable { setHudExpanded(false) }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        window.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_NOTHING)
        if (android.os.Build.VERSION.SDK_INT >= 28) {
            window.attributes = window.attributes.apply {
                layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES
            }
        }

        root = FrameLayout(this).apply { setBackgroundColor(Color.BLACK) }
        surfaceView = SurfaceView(this)
        root.addView(surfaceView, FrameLayout.LayoutParams(-1, -1, Gravity.CENTER))
        mouseCursor = MouseCursorView(this)
        root.addView(mouseCursor, FrameLayout.LayoutParams(-1, -1, Gravity.CENTER))
        overlay = TextView(this).apply {
            setTextColor(Color.WHITE)
            background = GradientDrawable().apply {
                setColor(0xB3000000.toInt())
                cornerRadius = 12f * resources.displayMetrics.density
            }
            typeface = Typeface.MONOSPACE
            textSize = 12f
            val padding = (10 * resources.displayMetrics.density).toInt()
            setPadding(padding, padding / 2, padding, padding / 2)
            isClickable = false
            isFocusable = false
            isFocusableInTouchMode = false
        }
        val hudInset = (12 * resources.displayMetrics.density).toInt()
        root.addView(overlay, FrameLayout.LayoutParams(-2, -2, Gravity.TOP or Gravity.END).apply {
            setMargins(hudInset, hudInset, hudInset, hudInset)
        })
        keyboardField = createKeyboardField()
        root.addView(keyboardField, FrameLayout.LayoutParams(1, 1, Gravity.TOP or Gravity.START))
        buildControls()
        setContentView(root)
        root.addOnLayoutChangeListener { _, left, top, right, bottom, oldLeft, oldTop, oldRight, oldBottom ->
            if (left != oldLeft || top != oldTop || right != oldRight || bottom != oldBottom) {
                cfg?.let { fitSurface(it) }
            }
        }
        goImmersive()

        val port = intent.getIntExtra("port", 27183).takeIf { it in 1..65535 } ?: 27183
        conn = Connection(port, this)
        decoder = VideoDecoder { conn.requestIdr() }
        input = InputSender(conn, mouseCursor::updatePosition)
        surfaceView.holder.addCallback(this)
        surfaceView.setOnTouchListener { v, e -> input.onTouch(v, e) }
        surfaceView.setOnHoverListener { v, e -> input.onHover(v, e) }
        buildHud()
    }

    override fun onResume() {
        super.onResume()
        activityResumed = true
        goImmersive()
        val dm = DisplayMetrics()
        @Suppress("DEPRECATION") windowManager.defaultDisplay.getRealMetrics(dm)
        @Suppress("DEPRECATION") val hz = windowManager.defaultDisplay.refreshRate.toInt().coerceAtLeast(1)
        submitConnection {
            if (activityResumed) conn.start(dm.widthPixels, dm.heightPixels, hz)
        }
        val surface = surfaceView.holder.surface
        submitDecoder {
            if (activityResumed && surface.isValid) {
                decoder.setSurface(surface)
                decoderStartNs = System.nanoTime()
            }
        }
        resetHudAutoCollapse()
        ui.post(statsTick)
    }

    override fun onPause() {
        activityResumed = false
        super.onPause()
        ui.removeCallbacks(statsTick)
        ui.removeCallbacks(hudAutoCollapse)
        releaseModifiers()
        submitConnection { conn.stop() }
        submitDecoder { decoder.setSurface(null) }
        (getSystemService(Context.INPUT_METHOD_SERVICE) as InputMethodManager).hideSoftInputFromWindow(keyboardField.windowToken, 0)
        keyboardVisible = false
    }

    override fun onDestroy() {
        ui.removeCallbacks(hudAutoCollapse)
        submitDecoder { decoder.release() }
        decoderWorker.shutdown()
        connectionWorker.shutdown()
        super.onDestroy()
    }

    override fun dispatchTouchEvent(event: MotionEvent): Boolean {
        if (event.actionMasked == MotionEvent.ACTION_DOWN && ::hudExpanded.isInitialized) {
            noteHudActivity()
        }
        return super.dispatchTouchEvent(event)
    }

    // Volume keys toggle the diagnostics overlay (a touch gesture would be forwarded to Windows).
    override fun onKeyDown(keyCode: Int, event: KeyEvent): Boolean {
        if (keyCode == KeyEvent.KEYCODE_VOLUME_UP || keyCode == KeyEvent.KEYCODE_VOLUME_DOWN) {
            statsVisible = !statsVisible
            return true
        }
        return super.onKeyDown(keyCode, event)
    }

    private fun goImmersive() {
        if (android.os.Build.VERSION.SDK_INT >= 30) {
            window.setDecorFitsSystemWindows(false)
            window.insetsController?.let {
                it.hide(WindowInsets.Type.systemBars())
                it.systemBarsBehavior = WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
            }
        } else {
            @Suppress("DEPRECATION")
            root.systemUiVisibility = View.SYSTEM_UI_FLAG_FULLSCREEN or View.SYSTEM_UI_FLAG_HIDE_NAVIGATION or
                View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY or View.SYSTEM_UI_FLAG_LAYOUT_STABLE or
                View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN or View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
        }
    }

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (hasFocus) goImmersive()
    }

    // --- SurfaceHolder.Callback ---
    override fun surfaceCreated(holder: SurfaceHolder) {
        val surface = holder.surface
        submitDecoder {
            if (activityResumed) {
                decoder.setSurface(surface)
                decoderStartNs = System.nanoTime()
                conn.requestIdr(force = true)
            }
        }
    }
    override fun surfaceChanged(holder: SurfaceHolder, f: Int, w: Int, h: Int) {
        if (w != surfaceWidth || h != surfaceHeight) {
            surfaceWidth = w
            surfaceHeight = h
            val surface = holder.surface
            submitDecoder {
                if (activityResumed) {
                    decoder.setSurface(surface)
                    decoderStartNs = System.nanoTime()
                    conn.requestIdr(force = true)
                }
            }
        }
    }
    override fun surfaceDestroyed(holder: SurfaceHolder) {
        submitDecoder { decoder.setSurface(null) }
    }

    // --- Connection.Listener (network thread) ---
    override fun onState(text: String) {
        state = text
        if (text == "Connected") rttMs = Double.NaN
    }

    override fun onConfig(cfg: StreamConfig) {
        this.cfg = cfg
        lastStallRequest = 0L
        ui.post { fitSurface(cfg) }
        // Configure here, on the network thread, so the decoder exists before the first
        // VIDEO frame (the keyframe) is read. Posting it elsewhere raced and lost that frame.
        if (activityResumed) {
            decoderStartNs = System.nanoTime()
            decoder.configure(cfg)
        }
    }

    override fun onVideo(data: ByteArray, key: Boolean) {
        bytesWindow.addAndGet(data.size.toLong())
        decoder.feed(data, key)
    }

    override fun onRtt(ms: Double) { rttMs = ms }

    override fun onCursor(cursor: CursorUpdate) {
        ui.post {
            mouseCursor.updateCursor(cursor)
            if (cursor.visible) input.updateRemotePosition(cursor.x, cursor.y)
        }
    }

    override fun onDisconnected() {
        ui.post {
            releaseModifiers()
            overlay.visibility = View.VISIBLE
        }
    }

    /** Letterbox the SurfaceView to the video aspect so normalized touch == normalized video coords. */
    private fun fitSurface(c: StreamConfig) {
        val rw = root.width
        val rh = root.height
        if (c.width <= 0 || c.height <= 0) return
        if (rw == 0 || rh == 0) { root.post { fitSurface(c) }; return }
        val scale = minOf(rw.toFloat() / c.width, rh.toFloat() / c.height)
        val width = (c.width * scale).toInt()
        val height = (c.height * scale).toInt()
        mouseCursor.setVideoScale(scale)
        surfaceView.layoutParams = FrameLayout.LayoutParams(width, height, Gravity.CENTER)
        mouseCursor.layoutParams = FrameLayout.LayoutParams(width, height, Gravity.CENTER)
    }

    private val statsTick = object : Runnable {
        override fun run() {
            val now = System.nanoTime()
            val secs = (now - lastTick) / 1e9
            lastTick = now
            val rendered = decoder.renderedFrames.get()
            val fps = (rendered - lastRendered) / secs
            lastRendered = rendered
            val mbps = bytesWindow.getAndSet(0) * 8 / secs / 1e6
            val connected = state == "Connected"
            val nowNs = System.nanoTime()
            val lastFrame = decoder.lastOutputNs.takeIf { it != 0L } ?: decoderStartNs
            // Silence is normal for an unchanged desktop; restart only if video input stops
            // producing output. Before the first input arrives, just ask for a keyframe.
            val lastInput = decoder.lastInputNs
            val stalled = decoder.lastOutputNs == 0L ||
                (lastInput > decoder.lastOutputNs && nowNs - decoder.lastOutputNs > 1_000_000_000L)
            if (connected && stalled && lastFrame != 0L && nowNs - lastFrame > 1_000_000_000L &&
                nowNs - lastStallRequest > 1_000_000_000L) {
                lastStallRequest = nowNs
                if (lastInput == 0L) {
                    conn.requestIdr()
                } else {
                    decoderStartNs = nowNs
                    submitDecoder {
                        if (activityResumed) decoder.recover()
                    }
                }
            }
            overlay.visibility = if (statsVisible || !connected) View.VISIBLE else View.GONE
            overlay.text = buildString {
                if (connected) {
                    val c = cfg
                    append("${c?.width ?: "--"}x${c?.height ?: "--"} ${if (c?.hevc == true) "HEVC" else "H.264"}")
                    append("\n%.1f FPS  %.1f Mbps  RTT ".format(fps, mbps))
                    append(if (rttMs.isFinite()) "%.1f ms".format(rttMs) else "--")
                } else append(state)
            }
            modeButton.text = "Mode: ${input.mode.name.lowercase().replaceFirstChar { it.uppercase() }}"
            connectionButton.text = if (conn.isRunning) "Disconnect" else "Connect"
            updateHud(fps)
            ui.postDelayed(this, 250)
        }
    }

    private fun buildControls() {
        controls = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(8, 8, 8, 8)
            setBackgroundColor(0xCC202020.toInt())
            visibility = View.GONE
        }
        modeButton = button("Mode: Touch") {
            input.mode = when (input.mode) {
                InputMode.TOUCH -> InputMode.TRACKPAD
                InputMode.TRACKPAD -> InputMode.STYLUS
                InputMode.STYLUS -> InputMode.TOUCH
            }
        }
        controls.addView(modeButton)
        controls.addView(button("Keyboard") { toggleKeyboard() })
        controls.addView(button("Telemetry") { statsVisible = !statsVisible })
        val keys = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
        listOf(
            "Esc" to KeyEvent.KEYCODE_ESCAPE, "Tab" to KeyEvent.KEYCODE_TAB,
            "Ctrl" to KeyEvent.KEYCODE_CTRL_LEFT, "Alt" to KeyEvent.KEYCODE_ALT_LEFT,
            "Win" to KeyEvent.KEYCODE_META_LEFT, "Del" to KeyEvent.KEYCODE_FORWARD_DEL,
        ).forEach { (label, key) -> keys.addView(button(label) { sendShortcut(key) }) }
        listOf(
            "←" to KeyEvent.KEYCODE_DPAD_LEFT, "↑" to KeyEvent.KEYCODE_DPAD_UP,
            "↓" to KeyEvent.KEYCODE_DPAD_DOWN, "→" to KeyEvent.KEYCODE_DPAD_RIGHT,
        ).forEach { (label, key) -> keys.addView(button(label) { sendShortcut(key) }) }
        controls.addView(keys)
        connectionButton = button("Connect") {
            if (conn.isRunning) {
                releaseModifiers()
                state = "Disconnected"
                overlay.visibility = View.VISIBLE
                connectionButton.text = "Connect"
                submitConnection { conn.stop() }
            } else {
                state = "Connecting..."
                val width = displayWidth()
                val height = displayHeight()
                val hz = displayRefreshRate()
                submitConnection {
                    if (activityResumed) conn.start(width, height, hz)
                }
            }
        }
        controls.addView(connectionButton)

        pill = button("USB") { controls.visibility = if (controls.visibility == View.VISIBLE) View.GONE else View.VISIBLE }
        val pillParams = FrameLayout.LayoutParams(-2, -2, Gravity.BOTTOM or Gravity.END).apply {
            setMargins(16, 16, 16, 16)
        }
        root.addView(pill, pillParams)
        root.addView(controls, FrameLayout.LayoutParams(-2, -2, Gravity.BOTTOM or Gravity.END).apply {
            setMargins(16, 16, 16, 64)
        })
        var downRawX = 0f
        var downRawY = 0f
        var downTranslationX = 0f
        var downTranslationY = 0f
        var dragging = false
        pill.setOnTouchListener { view, event ->
            when (event.actionMasked) {
                android.view.MotionEvent.ACTION_DOWN -> {
                    downRawX = event.rawX
                    downRawY = event.rawY
                    downTranslationX = view.translationX
                    downTranslationY = view.translationY
                    dragging = false
                    true
                }
                android.view.MotionEvent.ACTION_MOVE -> {
                    val dx = event.rawX - downRawX
                    val dy = event.rawY - downRawY
                    if (kotlin.math.abs(dx) + kotlin.math.abs(dy) > 8f) dragging = true
                    if (dragging) {
                        view.translationX = downTranslationX + dx
                        view.translationY = downTranslationY + dy
                    }
                    true
                }
                android.view.MotionEvent.ACTION_UP -> {
                    if (!dragging) view.performClick()
                    true
                }
                else -> true
            }
        }
    }

    private fun buildHud() {
        val padding = (8 * resources.displayMetrics.density).toInt()
        val pillBackground = GradientDrawable().apply {
            setColor(0xD91B1E24.toInt())
            cornerRadius = 24 * resources.displayMetrics.density
        }
        hudExpanded = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            background = pillBackground
            setPadding(padding, 0, padding / 2, 0)
        }
        hudStatus = TextView(this).apply {
            setTextColor(Color.WHITE)
            textSize = 12f
            maxLines = 1
            minWidth = (150 * resources.displayMetrics.density).toInt()
            setPadding(padding, padding, padding, padding)
        }
        hudExpanded.addView(hudStatus)
        inputForwardingButton = hudButton("Touch/stylus: ON") {
            input.forwardingEnabled = !input.forwardingEnabled
            updateHud(0.0)
        }
        hudExpanded.addView(inputForwardingButton)
        hudExpanded.addView(hudButton("Reconnect") { reconnect() })
        hudExpanded.addView(hudButton("−") { setHudExpanded(false) })
        root.addView(hudExpanded, FrameLayout.LayoutParams(-2, -2, Gravity.TOP or Gravity.START).apply {
            val inset = (12 * resources.displayMetrics.density).toInt()
            setMargins(inset, inset, inset, inset)
        })
        hudCollapsed = hudButton("●") { setHudExpanded(true) }.apply {
            background = pillBackground
            alpha = 0.65f
        }
        root.addView(hudCollapsed, FrameLayout.LayoutParams(-2, -2, Gravity.TOP or Gravity.START).apply {
            val inset = (12 * resources.displayMetrics.density).toInt()
            setMargins(inset, inset, inset, inset)
        })
        setHudExpanded(true)
    }

    private fun hudButton(label: String, onClick: () -> Unit): Button =
        Button(this).apply {
            text = label
            textSize = 11f
            minHeight = (40 * resources.displayMetrics.density).toInt()
            setPadding(8, 2, 8, 2)
            setTextColor(Color.WHITE)
            setOnClickListener {
                onClick()
                noteHudActivity()
            }
        }

    private fun setHudExpanded(expanded: Boolean) {
        if (!::hudExpanded.isInitialized) return
        hudExpanded.visibility = if (expanded) View.VISIBLE else View.GONE
        hudCollapsed.visibility = if (expanded) View.GONE else View.VISIBLE
        if (expanded) resetHudAutoCollapse() else ui.removeCallbacks(hudAutoCollapse)
    }

    private fun noteHudActivity() {
        if (::hudExpanded.isInitialized && hudExpanded.visibility == View.VISIBLE) {
            resetHudAutoCollapse()
        }
    }

    private fun resetHudAutoCollapse() {
        ui.removeCallbacks(hudAutoCollapse)
        ui.postDelayed(hudAutoCollapse, 4_000)
    }

    private fun updateHud(fps: Double) {
        if (!::hudStatus.isInitialized || !::inputForwardingButton.isInitialized) return
        val connected = state == "Connected"
        val config = cfg
        hudStatus.text = when {
            connected && config != null ->
                "Streaming ${config.width}x${config.height} @ %.0f FPS".format(fps)
            connected -> "Streaming"
            !conn.isRunning || state == "Disconnected" -> "Disconnected"
            else -> "Connecting"
        }
        inputForwardingButton.text = if (input.forwardingEnabled) {
            "Touch/stylus: ON"
        } else {
            "Touch/stylus: OFF"
        }
        hudCollapsed.setTextColor(
            when {
                connected -> 0xFF3DD68C.toInt()
                !conn.isRunning || state == "Disconnected" -> 0xFFFF5C6C.toInt()
                else -> 0xFFF5B342.toInt()
            }
        )
    }

    private fun reconnect() {
        state = "Connecting..."
        updateHud(0.0)
        val width = displayWidth()
        val height = displayHeight()
        val hz = displayRefreshRate()
        submitConnection {
            conn.stop()
            if (activityResumed) conn.start(width, height, hz)
        }
    }

    private fun submitDecoder(action: () -> Unit) {
        try {
            decoderWorker.execute(action)
        } catch (_: RejectedExecutionException) {
            // The activity is already shutting down.
        }
    }

    private fun submitConnection(action: () -> Unit) {
        try {
            connectionWorker.execute(action)
        } catch (_: RejectedExecutionException) {
            // The activity is already shutting down.
        }
    }

    private fun button(label: String, onClick: () -> Unit): Button =
        Button(this).apply {
            text = label
            textSize = 12f
            setPadding(6, 2, 6, 2)
            setOnClickListener { onClick() }
        }

    private fun sendShortcut(androidKey: Int) {
        val vk = when (androidKey) {
            KeyEvent.KEYCODE_ESCAPE -> 0x1B
            KeyEvent.KEYCODE_TAB -> 0x09
            KeyEvent.KEYCODE_CTRL_LEFT -> 0x11
            KeyEvent.KEYCODE_ALT_LEFT -> 0x12
            KeyEvent.KEYCODE_META_LEFT -> 0x5B
            KeyEvent.KEYCODE_FORWARD_DEL -> 0x2E
            KeyEvent.KEYCODE_DPAD_LEFT -> 0x25
            KeyEvent.KEYCODE_DPAD_UP -> 0x26
            KeyEvent.KEYCODE_DPAD_RIGHT -> 0x27
            KeyEvent.KEYCODE_DPAD_DOWN -> 0x28
            else -> return
        }
        if (vk == 0x11 || vk == 0x12 || vk == 0x5B) {
            if (heldModifiers.remove(vk)) input.sendKey(vk, false)
            else {
                heldModifiers.add(vk)
                input.sendKey(vk, true)
            }
        } else {
            input.sendKey(vk, true)
            input.sendKey(vk, false)
        }
    }

    private fun releaseModifiers() {
        heldModifiers.forEach { input.sendKey(it, false) }
        heldModifiers.clear()
    }

    private fun toggleKeyboard() {
        val imm = getSystemService(Context.INPUT_METHOD_SERVICE) as InputMethodManager
        if (keyboardVisible) {
            imm.hideSoftInputFromWindow(keyboardField.windowToken, 0)
            keyboardVisible = false
        } else {
            keyboardField.requestFocus()
            imm.showSoftInput(keyboardField, InputMethodManager.SHOW_IMPLICIT)
            keyboardVisible = true
        }
    }

    private fun createKeyboardField(): EditText = object : EditText(this) {
        init {
            alpha = 0.01f
            isFocusable = true
            isFocusableInTouchMode = true
            setSingleLine(true)
            inputType = android.text.InputType.TYPE_CLASS_TEXT or android.text.InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS or
                // Stops keyboards holding back a word until space: each letter is sent as typed.
                android.text.InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD
            imeOptions = EditorInfo.IME_ACTION_NONE or EditorInfo.IME_FLAG_NO_EXTRACT_UI
        }

        override fun onCreateInputConnection(outAttrs: EditorInfo): InputConnection? {
            val base = super.onCreateInputConnection(outAttrs) ?: return null
            return object : InputConnectionWrapper(base, false) {
                override fun commitText(text: CharSequence?, newCursorPosition: Int): Boolean {
                    text?.forEach(input::sendUnicode)
                    return super.commitText(text, newCursorPosition)
                }

                override fun setComposingText(text: CharSequence?, newCursorPosition: Int): Boolean =
                    super.setComposingText(text, newCursorPosition)

                override fun deleteSurroundingText(beforeLength: Int, afterLength: Int): Boolean {
                    repeat(beforeLength.coerceAtMost(32)) {
                        input.sendKey(0x08, true)
                        input.sendKey(0x08, false)
                    }
                    return super.deleteSurroundingText(beforeLength, afterLength)
                }

                override fun sendKeyEvent(event: KeyEvent): Boolean = sendKeyboardEvent(event)
            }
        }

        private fun sendKeyboardEvent(event: KeyEvent): Boolean {
            val vk = androidKeyToWindows(event.keyCode)
            if (vk != null && isModifier(vk)) {
                input.sendKey(vk, event.action == KeyEvent.ACTION_DOWN)
                return true
            }
            if (event.action == KeyEvent.ACTION_DOWN) {
                if (vk != null) {
                    input.sendKey(vk, true)
                    input.sendKey(vk, false)
                } else {
                    val codePoint = event.unicodeChar
                    if (codePoint != 0) Character.toChars(codePoint).forEach(input::sendUnicode)
                }
            }
            return true
        }

        override fun onKeyDown(keyCode: Int, event: KeyEvent): Boolean = sendKeyboardEvent(event)
        override fun onKeyUp(keyCode: Int, event: KeyEvent): Boolean = sendKeyboardEvent(event)
    }

    private fun androidKeyToWindows(keyCode: Int): Int? = when (keyCode) {
        KeyEvent.KEYCODE_ESCAPE -> 0x1B
        KeyEvent.KEYCODE_TAB -> 0x09
        KeyEvent.KEYCODE_DEL -> 0x08
        KeyEvent.KEYCODE_FORWARD_DEL -> 0x2E
        KeyEvent.KEYCODE_ENTER -> 0x0D
        KeyEvent.KEYCODE_DPAD_LEFT -> 0x25
        KeyEvent.KEYCODE_DPAD_UP -> 0x26
        KeyEvent.KEYCODE_DPAD_RIGHT -> 0x27
        KeyEvent.KEYCODE_DPAD_DOWN -> 0x28
        KeyEvent.KEYCODE_CTRL_LEFT -> 0x11
        KeyEvent.KEYCODE_ALT_LEFT -> 0x12
        KeyEvent.KEYCODE_META_LEFT -> 0x5B
        KeyEvent.KEYCODE_SHIFT_LEFT, KeyEvent.KEYCODE_SHIFT_RIGHT -> 0x10
        else -> null
    }

    private fun isModifier(vk: Int) = vk == 0x10 || vk == 0x11 || vk == 0x12 || vk == 0x5B

    @Suppress("DEPRECATION")
    private fun displayWidth(): Int = DisplayMetrics().also { windowManager.defaultDisplay.getRealMetrics(it) }.widthPixels
    @Suppress("DEPRECATION")
    private fun displayHeight(): Int = DisplayMetrics().also { windowManager.defaultDisplay.getRealMetrics(it) }.heightPixels
    @Suppress("DEPRECATION")
    private fun displayRefreshRate(): Int = windowManager.defaultDisplay.refreshRate.toInt().coerceAtLeast(1)
}
