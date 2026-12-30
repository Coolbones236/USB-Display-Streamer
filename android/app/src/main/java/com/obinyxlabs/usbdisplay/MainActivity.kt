package com.obinyxlabs.usbdisplay

import android.app.Activity
import android.app.AlertDialog
import android.content.Context
import android.content.Intent
import android.content.pm.ActivityInfo
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.util.DisplayMetrics
import android.util.Log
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
import android.widget.Toast
import java.util.concurrent.ExecutorService
import java.util.concurrent.Executors
import java.util.concurrent.RejectedExecutionException
import java.util.concurrent.atomic.AtomicLong

class MainActivity : Activity(), Connection.Listener, SurfaceHolder.Callback {

    companion object {
        // Obinyx Labs - Obsidian & Amethyst Design System (60-30-10)
        private const val COLOR_OBSIDIAN_PANEL = 0xEE141115.toInt()
        private const val COLOR_OBSIDIAN_PILL = 0xF0141115.toInt()
        private const val COLOR_ONYX_TRANSLUCENT = 0xEC25283D.toInt()
        private const val COLOR_NIGHTSHADE = 0xFF2F1847.toInt()
        private const val COLOR_NIGHTSHADE_TRANSLUCENT = 0xF02F1847.toInt()
        private const val COLOR_AMETHYST = 0xFF744FC6.toInt()
        private const val COLOR_AMETHYST_HOVER = 0xFF8A68D8.toInt()
        private const val COLOR_AMETHYST_HIGHLIGHT = 0xFFC4B5FD.toInt()
        private const val COLOR_BORDER_SUBTLE = 0xFF3E455C.toInt()
        private const val COLOR_BORDER_DEPTH = 0xFF6846A2.toInt()
        private const val COLOR_DIVIDER = 0xFF353952.toInt()
        private const val COLOR_QUARTZ = 0xFFF4F5F7.toInt()
        private const val COLOR_STATUS_GREEN = 0xFF4ADE80.toInt()
        private const val COLOR_STATUS_AMBER = 0xFFF59E0B.toInt()
        private const val COLOR_STATUS_RED = 0xFFF87171.toInt()
        private const val COLOR_DANGER_BG = 0xFF34141D.toInt()
    }

    private val ui = Handler(Looper.getMainLooper())

    private lateinit var root: FrameLayout
    private lateinit var surfaceView: SurfaceView
    private lateinit var mouseCursor: MouseCursorView
    private lateinit var overlay: TextView
    private lateinit var conn: Connection
    private lateinit var decoder: VideoDecoder
    private lateinit var audioPlayer: AudioPlayer
    private lateinit var input: InputSender
    private lateinit var keyboardField: EditText
    private lateinit var controls: LinearLayout
    private lateinit var pill: Button
    private lateinit var modeButton: Button
    private lateinit var audioButton: Button
    private lateinit var orientationButton: Button
    private lateinit var hostButton: Button
    private lateinit var connectionButton: Button
    private var orientationMode = 0  // 0 = Landscape, 1 = Auto, 2 = Portrait
    private lateinit var hudExpanded: LinearLayout
    private lateinit var hudCollapsed: Button
    private lateinit var hudDot: TextView
    private lateinit var hudStatus: TextView
    private lateinit var inputForwardingButton: Button
    private var lastOverlayBorderColor = 0
    private var lastConnRunningVisual: Boolean? = null
    private var lastKeepScreenOn: Boolean? = null
    private var lastOverlayText = ""
    private var lastHudText = ""
    private var lastHudDotColor = 0
    private var lastTouchLabel = ""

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
    private val modifierButtons = mutableMapOf<Int, Button>()
    private val decoderWorker: ExecutorService = Executors.newSingleThreadExecutor {
        Thread(it, "usb-display-decoder-control").apply { isDaemon = true }
    }
    private val connectionWorker: ExecutorService = Executors.newSingleThreadExecutor {
        Thread(it, "usb-display-connection-control").apply { isDaemon = true }
    }
    private val hudAutoCollapse = Runnable { setHudExpanded(false) }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        // Only hold FLAG_KEEP_SCREEN_ON while actively streaming (managed dynamically in updateKeepScreenOn).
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
            setTextColor(COLOR_QUARTZ)
            background = makeCardBackground(COLOR_OBSIDIAN_PANEL, COLOR_BORDER_SUBTLE, 12f)
            typeface = Typeface.MONOSPACE
            textSize = 11.5f
            elevation = dp(6f).toFloat()
            setPadding(dp(12f), dp(7f), dp(12f), dp(7f))
            isClickable = false
            isFocusable = false
            isFocusableInTouchMode = false
        }
        val hudInset = dp(12f)
        root.addView(overlay, FrameLayout.LayoutParams(-2, -2, Gravity.TOP or Gravity.END).apply {
            setMargins(hudInset, hudInset, hudInset, hudInset)
        })
        keyboardField = createKeyboardField()
        root.addView(keyboardField, FrameLayout.LayoutParams(1, 1, Gravity.TOP or Gravity.START))

        val host = resolveHost(intent)
        val port = resolvePort(intent)
        val token = resolvePairingToken(intent)
        conn = Connection(host, port, token, this)
        decoder = VideoDecoder(decoderWorker) { conn.requestIdr() }
        audioPlayer = AudioPlayer()
        input = InputSender(conn, mouseCursor::updatePosition)

        buildControls()
        applyOrientationMode(getSharedPreferences("usb_display", Context.MODE_PRIVATE).getInt("orientation_mode", 0), save = false)
        setContentView(root)
        root.addOnLayoutChangeListener { _, left, top, right, bottom, oldLeft, oldTop, oldRight, oldBottom ->
            if (left != oldLeft || top != oldTop || right != oldRight || bottom != oldBottom) {
                cfg?.let { fitSurface(it) }
            }
        }
        goImmersive()

        surfaceView.holder.addCallback(this)
        surfaceView.setOnTouchListener { v, e -> input.onTouch(v, e) }
        surfaceView.setOnHoverListener { v, e -> input.onHover(v, e) }
        buildHud()
    }

    override fun onNewIntent(newIntent: Intent) {
        super.onNewIntent(newIntent)
        setIntent(newIntent)
        val host = resolveHost(newIntent)
        val port = resolvePort(newIntent)
        val token = resolvePairingToken(newIntent)
        state = "Waiting for PC..."
        conn.updateEndpoint(host, port, token)
        updateHostButtonLabel()
        if (activityResumed) reconnect()
    }

    private fun resolveHost(src: Intent?): String {
        val prefs = getSharedPreferences("usb_display", Context.MODE_PRIVATE)
        val extraHost = src?.getStringExtra("host")?.trim()
        if (!extraHost.isNullOrEmpty()) {
            prefs.edit().putString("host", extraHost).commit()
            return extraHost
        }
        return prefs.getString("host", "127.0.0.1")?.ifBlank { "127.0.0.1" } ?: "127.0.0.1"
    }

    private fun resolvePort(src: Intent?): Int {
        val prefs = getSharedPreferences("usb_display", Context.MODE_PRIVATE)
        val extraPort = src?.getIntExtra("port", -1) ?: -1
        if (extraPort in 1..65535) {
            prefs.edit().putInt("port", extraPort).commit()
            return extraPort
        }
        return prefs.getInt("port", 27183).takeIf { it in 1..65535 } ?: 27183
    }

    private fun resolvePairingToken(src: Intent?): ByteArray? {
        val prefs = getSharedPreferences("usb_display", Context.MODE_PRIVATE)
        val rawExtra = src?.getStringExtra("token")
        if (rawExtra != null) {
            val cleanedExtra = rawExtra.replace("\r", "").replace("\n", "").trim()
            val parsedExtra = Protocol.parseHexToken(cleanedExtra)
            if (parsedExtra != null) {
                prefs.edit().putString("pairing_token", cleanedExtra.lowercase()).commit()
                Log.i("UsbDisplay", "Persisted pairing token from launch intent (${Protocol.maskToken(parsedExtra)})")
                return parsedExtra
            } else {
                Log.w("UsbDisplay", "Ignoring invalid pairing token in launch intent (len=${cleanedExtra.length})")
            }
        }
        val saved = prefs.getString("pairing_token", null)?.replace("\r", "")?.replace("\n", "")?.trim()
        val parsedSaved = Protocol.parseHexToken(saved)
        if (parsedSaved == null) {
            Log.w("UsbDisplay", "No valid pairing token in intent or SharedPreferences")
        }
        return parsedSaved
    }

    override fun onResume() {
        super.onResume()
        activityResumed = true
        goImmersive()
        val width = displayWidth()
        val height = displayHeight()
        val hz = displayRefreshRate()
        submitConnection {
            if (activityResumed) conn.start(width, height, hz)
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
        updateKeepScreenOn(false)
        ui.removeCallbacks(statsTick)
        ui.removeCallbacks(hudAutoCollapse)
        releaseModifiers()
        input.releaseTrackpadDrag()
        audioPlayer.reset()
        submitConnection { conn.stop() }
        submitDecoder { decoder.setSurface(null) }
        (getSystemService(Context.INPUT_METHOD_SERVICE) as InputMethodManager).hideSoftInputFromWindow(keyboardField.windowToken, 0)
        keyboardVisible = false
    }

    override fun onDestroy() {
        ui.removeCallbacks(hudAutoCollapse)
        audioPlayer.release()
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

    // Volume keys toggle the diagnostics overlay; physical/Bluetooth keyboards forward directly.
    override fun onKeyDown(keyCode: Int, event: KeyEvent): Boolean {
        if (keyCode == KeyEvent.KEYCODE_VOLUME_UP || keyCode == KeyEvent.KEYCODE_VOLUME_DOWN) {
            statsVisible = !statsVisible
            return true
        }
        if (forwardHardwareKey(keyCode, event, down = true)) return true
        return super.onKeyDown(keyCode, event)
    }

    override fun onKeyUp(keyCode: Int, event: KeyEvent): Boolean {
        if (forwardHardwareKey(keyCode, event, down = false)) return true
        return super.onKeyUp(keyCode, event)
    }

    private fun forwardHardwareKey(keyCode: Int, event: KeyEvent, down: Boolean): Boolean {
        if (!::input.isInitialized || !input.forwardingEnabled) return false
        if (event.deviceId <= 0 || keyboardVisible) return false
        if (keyCode == KeyEvent.KEYCODE_BACK || keyCode == KeyEvent.KEYCODE_HOME ||
            keyCode == KeyEvent.KEYCODE_POWER || keyCode == KeyEvent.KEYCODE_APP_SWITCH ||
            keyCode == KeyEvent.KEYCODE_VOLUME_MUTE) {
            return false
        }
        val vk = androidKeyToWindows(keyCode)
        if (vk != null) {
            input.sendKey(vk, down)
            return true
        }
        if (down) {
            val codePoint = event.unicodeChar
            if (codePoint != 0) {
                Character.toChars(codePoint).forEach(input::sendUnicode)
                return true
            }
        }
        return false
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

    override fun onAudio(chunk: AudioChunk) {
        bytesWindow.addAndGet(chunk.pcm.size.toLong())
        audioPlayer.submit(chunk)
    }

    override fun onRtt(ms: Double) { rttMs = ms }

    override fun onCursor(cursor: CursorUpdate) {
        ui.post {
            mouseCursor.updateCursor(cursor)
            if (cursor.visible) input.updateRemotePosition(cursor.x, cursor.y)
        }
    }

    override fun onDisconnected() {
        audioPlayer.reset()
        ui.post {
            updateKeepScreenOn(false)
            releaseModifiers()
            input.releaseTrackpadDrag()
            mouseCursor.clear()
            overlay.visibility = View.VISIBLE
        }
    }

    private fun updateKeepScreenOn(keepOn: Boolean) {
        if (lastKeepScreenOn == keepOn) return
        lastKeepScreenOn = keepOn
        if (keepOn) {
            window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        } else {
            window.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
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
            // A still desktop sends no video, so silence alone is not a stall. Ask for a keyframe
            // only if nothing was ever shown, or video arrived after the last picture.
            val lastInput = decoder.lastInputNs
            val stalled = decoder.lastOutputNs == 0L ||
                (lastInput > decoder.lastOutputNs && nowNs - lastInput > 1_000_000_000L)
            if (connected && stalled && lastFrame != 0L && nowNs - lastFrame > 1_000_000_000L &&
                nowNs - lastStallRequest > 1_000_000_000L) {
                lastStallRequest = nowNs
                conn.requestIdr()
            }
            updateKeepScreenOn(connected)
            val showOverlay = statsVisible || !connected
            val desiredVisibility = if (showOverlay) View.VISIBLE else View.GONE
            if (overlay.visibility != desiredVisibility) {
                overlay.visibility = desiredVisibility
            }
            if (showOverlay) {
                val rejected = state.startsWith("Rejected:") || state.startsWith("ERR_")
                val desiredBorder = when {
                    connected -> COLOR_BORDER_DEPTH
                    rejected -> COLOR_STATUS_RED
                    else -> COLOR_STATUS_AMBER
                }
                if (desiredBorder != lastOverlayBorderColor) {
                    lastOverlayBorderColor = desiredBorder
                    overlay.background = makeCardBackground(COLOR_OBSIDIAN_PANEL, desiredBorder, 12f)
                }
                val nextOverlayText = buildString {
                    if (connected) {
                        val c = cfg
                        append("${c?.width ?: "--"}x${c?.height ?: "--"} ${if (c?.hevc == true) "HEVC" else "H.264"}")
                        append("\n%.1f FPS  %.1f Mbps  dec %.1f ms  RTT ".format(fps, mbps, decoder.decodeMs))
                        append(if (rttMs.isFinite()) "%.1f ms".format(rttMs) else "--")
                    } else append(state)
                }
                if (nextOverlayText != lastOverlayText) {
                    lastOverlayText = nextOverlayText
                    overlay.text = nextOverlayText
                }
            }
            if (controls.visibility == View.VISIBLE) {
                val nextMode = "Mode: ${input.mode.name.lowercase().replaceFirstChar { it.uppercase() }}"
                if (modeButton.text != nextMode) modeButton.text = nextMode
                val nextAudio = if (audioPlayer.muted) "Audio: OFF" else "Audio: ON"
                if (audioButton.text != nextAudio) audioButton.text = nextAudio
                val runningNow = conn.isRunning
                val nextConnText = if (runningNow) "Disconnect" else "Connect"
                if (connectionButton.text != nextConnText) connectionButton.text = nextConnText
                if (lastConnRunningVisual != runningNow) {
                    lastConnRunningVisual = runningNow
                    connectionButton.background = if (runningNow) {
                        makeCardBackground(COLOR_DANGER_BG, COLOR_STATUS_RED, 10f)
                    } else {
                        makeGradientBackground(COLOR_AMETHYST, COLOR_NIGHTSHADE, COLOR_AMETHYST_HOVER, 10f)
                    }
                    connectionButton.setTextColor(
                        if (runningNow) COLOR_STATUS_RED else COLOR_QUARTZ
                    )
                }
            }
            updateHud(fps)
            // Poll at 1 Hz when telemetry & expanded HUD are hidden to avoid idle GPU redraws.
            val activeUi = statsVisible || (::hudExpanded.isInitialized && hudExpanded.visibility == View.VISIBLE)
            ui.postDelayed(this, if (activeUi) 500L else 1000L)
        }
    }

    private fun dp(value: Float): Int = (value * resources.displayMetrics.density).toInt()

    private fun makeCardBackground(fillColor: Int, strokeColor: Int, cornerDp: Float, strokeDp: Float = 1f): GradientDrawable =
        GradientDrawable().apply {
            setColor(fillColor)
            cornerRadius = cornerDp * resources.displayMetrics.density
            setStroke(dp(strokeDp).coerceAtLeast(1), strokeColor)
        }

    private fun makeGradientBackground(
        startColor: Int,
        endColor: Int,
        strokeColor: Int,
        cornerDp: Float,
        strokeDp: Float = 1f
    ): GradientDrawable =
        GradientDrawable(GradientDrawable.Orientation.TL_BR, intArrayOf(startColor, endColor)).apply {
            cornerRadius = cornerDp * resources.displayMetrics.density
            setStroke(dp(strokeDp).coerceAtLeast(1), strokeColor)
        }

    private fun buildControls() {
        val gap = dp(6f)
        controls = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(12f), dp(12f), dp(12f), dp(12f))
            background = makeGradientBackground(
                COLOR_ONYX_TRANSLUCENT,
                COLOR_NIGHTSHADE_TRANSLUCENT,
                COLOR_BORDER_DEPTH,
                16f
            )
            elevation = dp(12f).toFloat()
            visibility = View.GONE
        }

        val drawerHeader = TextView(this).apply {
            text = "OBINYX LABS // USB DISPLAY"
            textSize = 10f
            typeface = Typeface.create(Typeface.MONOSPACE, Typeface.BOLD)
            setTextColor(COLOR_AMETHYST_HOVER)
            setPadding(dp(2f), 0, dp(2f), dp(8f))
        }
        controls.addView(drawerHeader)

        fun addGridRow(left: View, right: View) {
            val row = LinearLayout(this).apply {
                orientation = LinearLayout.HORIZONTAL
            }
            row.addView(left, LinearLayout.LayoutParams(0, -2, 1f).apply { marginEnd = gap })
            row.addView(right, LinearLayout.LayoutParams(0, -2, 1f))
            controls.addView(row, LinearLayout.LayoutParams(-1, -2).apply { bottomMargin = gap })
        }

        modeButton = button("Mode: Touch") {
            input.mode = when (input.mode) {
                InputMode.TOUCH -> InputMode.TRACKPAD
                InputMode.TRACKPAD -> InputMode.STYLUS
                InputMode.STYLUS -> InputMode.TOUCH
            }
        }
        audioButton = button("Audio: ON") {
            audioPlayer.muted = !audioPlayer.muted
            audioButton.text = if (audioPlayer.muted) "Audio: OFF" else "Audio: ON"
        }
        orientationButton = button("Rotate: Landscape") {
            applyOrientationMode((orientationMode + 1) % 3, save = true)
        }
        hostButton = button("Host: USB (:27183)") { showHostDialog() }
        updateHostButtonLabel()
        val keyboardButton = button("Keyboard") { toggleKeyboard() }
        val telemetryButton = button("Telemetry") { statsVisible = !statsVisible }

        addGridRow(modeButton, audioButton)
        addGridRow(orientationButton, hostButton)
        addGridRow(keyboardButton, telemetryButton)

        // Subtle divider before shortcut keycaps
        controls.addView(View(this).apply {
            setBackgroundColor(COLOR_DIVIDER)
        }, LinearLayout.LayoutParams(-1, dp(1f).coerceAtLeast(1)).apply {
            topMargin = dp(2f)
            bottomMargin = dp(8f)
        })

        fun addKeyRow(items: List<Pair<String, Int>>) {
            val row = LinearLayout(this).apply { orientation = LinearLayout.HORIZONTAL }
            items.forEachIndexed { idx, (label, key) ->
                val btn = keyButton(label) { sendShortcut(key) }
                when (key) {
                    KeyEvent.KEYCODE_CTRL_LEFT -> modifierButtons[0x11] = btn
                    KeyEvent.KEYCODE_ALT_LEFT -> modifierButtons[0x12] = btn
                    KeyEvent.KEYCODE_META_LEFT -> modifierButtons[0x5B] = btn
                }
                row.addView(btn, LinearLayout.LayoutParams(0, dp(34f), 1f).apply {
                    if (idx < items.lastIndex) marginEnd = dp(4f)
                })
            }
            controls.addView(row, LinearLayout.LayoutParams(-1, -2).apply { bottomMargin = dp(5f) })
        }

        addKeyRow(
            listOf(
                "Esc" to KeyEvent.KEYCODE_ESCAPE, "Tab" to KeyEvent.KEYCODE_TAB,
                "Ctrl" to KeyEvent.KEYCODE_CTRL_LEFT, "Alt" to KeyEvent.KEYCODE_ALT_LEFT,
                "Win" to KeyEvent.KEYCODE_META_LEFT, "Del" to KeyEvent.KEYCODE_FORWARD_DEL,
            )
        )
        addKeyRow(
            listOf(
                "←" to KeyEvent.KEYCODE_DPAD_LEFT, "↑" to KeyEvent.KEYCODE_DPAD_UP,
                "↓" to KeyEvent.KEYCODE_DPAD_DOWN, "→" to KeyEvent.KEYCODE_DPAD_RIGHT,
            )
        )
        updateModifierHighlights()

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
        controls.addView(connectionButton, LinearLayout.LayoutParams(-1, dp(38f)).apply {
            topMargin = dp(4f)
        })

        pill = Button(this).apply {
            text = "USB"
            textSize = 12f
            isAllCaps = false
            typeface = Typeface.create(Typeface.SANS_SERIF, Typeface.BOLD)
            setTextColor(COLOR_QUARTZ)
            background = makeGradientBackground(
                COLOR_ONYX_TRANSLUCENT,
                COLOR_NIGHTSHADE_TRANSLUCENT,
                COLOR_AMETHYST,
                20f,
                1.5f
            )
            elevation = dp(10f).toFloat()
            minWidth = dp(58f)
            minHeight = dp(38f)
            setPadding(dp(14f), dp(6f), dp(14f), dp(6f))
            setOnClickListener {
                val show = controls.visibility != View.VISIBLE
                controls.visibility = if (show) View.VISIBLE else View.GONE
                if (show) {
                    val runningNow = conn.isRunning
                    connectionButton.text = if (runningNow) "Disconnect" else "Connect"
                    lastConnRunningVisual = null
                    ui.removeCallbacks(statsTick)
                    ui.post(statsTick)
                }
            }
        }
        val pillParams = FrameLayout.LayoutParams(-2, -2, Gravity.BOTTOM or Gravity.END).apply {
            setMargins(dp(14f), dp(14f), dp(14f), dp(14f))
        }
        root.addView(pill, pillParams)
        root.addView(controls, FrameLayout.LayoutParams(dp(336f), -2, Gravity.BOTTOM or Gravity.END).apply {
            setMargins(dp(14f), dp(14f), dp(14f), dp(62f))
        })
        var downRawX = 0f
        var downRawY = 0f
        var downTranslationX = 0f
        var downTranslationY = 0f
        var dragging = false
        pill.setOnTouchListener { view, event ->
            when (event.actionMasked) {
                MotionEvent.ACTION_DOWN -> {
                    downRawX = event.rawX
                    downRawY = event.rawY
                    downTranslationX = view.translationX
                    downTranslationY = view.translationY
                    dragging = false
                    true
                }
                MotionEvent.ACTION_MOVE -> {
                    val dx = event.rawX - downRawX
                    val dy = event.rawY - downRawY
                    if (kotlin.math.abs(dx) + kotlin.math.abs(dy) > 8f) dragging = true
                    if (dragging) {
                        view.translationX = downTranslationX + dx
                        view.translationY = downTranslationY + dy
                    }
                    true
                }
                MotionEvent.ACTION_UP -> {
                    if (!dragging) view.performClick()
                    true
                }
                else -> true
            }
        }
    }

    private fun applyOrientationMode(mode: Int, save: Boolean) {
        orientationMode = mode.coerceIn(0, 2)
        requestedOrientation = when (orientationMode) {
            1 -> ActivityInfo.SCREEN_ORIENTATION_FULL_USER
            2 -> ActivityInfo.SCREEN_ORIENTATION_SENSOR_PORTRAIT
            else -> ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE
        }
        if (::orientationButton.isInitialized) {
            orientationButton.text = when (orientationMode) {
                1 -> "Rotate: Auto"
                2 -> "Rotate: Portrait"
                else -> "Rotate: Landscape"
            }
        }
        if (save) {
            getSharedPreferences("usb_display", Context.MODE_PRIVATE)
                .edit().putInt("orientation_mode", orientationMode).commit()
        }
    }

    private fun updateHostButtonLabel() {
        if (!::hostButton.isInitialized) return
        val h = conn.currentHost
        val p = conn.currentPort
        hostButton.text = if (h == "127.0.0.1") "Host: USB (:$p)" else "Host: $h:$p"
    }

    private fun showHostDialog() {
        val prefs = getSharedPreferences("usb_display", Context.MODE_PRIVATE)
        val container = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            val pad = dp(18f)
            setPadding(pad, dp(10f), pad, dp(4f))
        }
        fun fieldLabel(text: String) = TextView(this).apply {
            this.text = text
            textSize = 10.5f
            typeface = Typeface.create(Typeface.MONOSPACE, Typeface.BOLD)
            setTextColor(COLOR_AMETHYST_HOVER)
            setPadding(0, dp(8f), 0, dp(2f))
        }
        val hostInput = EditText(this).apply {
            hint = "127.0.0.1 (USB) or PC LAN IP"
            setText(conn.currentHost)
            setSingleLine(true)
        }
        val portInput = EditText(this).apply {
            hint = "27183"
            setText(conn.currentPort.toString())
            inputType = android.text.InputType.TYPE_CLASS_NUMBER
            setSingleLine(true)
        }
        val savedToken = prefs.getString("pairing_token", "") ?: ""
        val tokenInput = EditText(this).apply {
            hint = "32-hex token (Copy Pairing Token on PC)"
            setText(savedToken)
            typeface = Typeface.MONOSPACE
            textSize = 13f
            setSingleLine(true)
            inputType = android.text.InputType.TYPE_CLASS_TEXT or
                android.text.InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS or
                android.text.InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD
        }
        container.addView(fieldLabel("PC HOST ADDRESS"))
        container.addView(hostInput)
        container.addView(fieldLabel("TCP PORT"))
        container.addView(portInput)
        container.addView(fieldLabel("PAIRING TOKEN (32 HEX)"))
        container.addView(tokenInput)

        AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
            .setTitle("PC Connection Target")
            .setView(container)
            .setPositiveButton("Connect") { _, _ ->
                val newHost = hostInput.text.toString().trim().ifBlank { "127.0.0.1" }
                val newPort = portInput.text.toString().trim().toIntOrNull()
                    ?.takeIf { it in 1..65535 } ?: conn.currentPort
                val tokenText = tokenInput.text.toString().replace("\r", "").replace("\n", "").trim()
                val editor = prefs.edit().putString("host", newHost).putInt("port", newPort)
                val updatedToken = when {
                    tokenText.isEmpty() -> {
                        editor.remove("pairing_token")
                        null
                    }
                    else -> {
                        val parsed = Protocol.parseHexToken(tokenText)
                        if (parsed != null) {
                            editor.putString("pairing_token", tokenText.lowercase())
                            parsed
                        } else {
                            Toast.makeText(
                                this,
                                "Invalid pairing token (must be 32 hex chars); keeping previous token",
                                Toast.LENGTH_LONG
                            ).show()
                            resolvePairingToken(null)
                        }
                    }
                }
                editor.commit()
                conn.updateEndpoint(newHost, newPort, updatedToken)
                updateHostButtonLabel()
                reconnect()
            }
            .setNeutralButton("Reset to USB") { _, _ ->
                prefs.edit().putString("host", "127.0.0.1").commit()
                conn.updateEndpoint("127.0.0.1", conn.currentPort, resolvePairingToken(null))
                updateHostButtonLabel()
                reconnect()
            }
            .setNegativeButton("Cancel", null)
            .show()
    }

    private fun buildHud() {
        hudExpanded = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            background = makeGradientBackground(
                COLOR_ONYX_TRANSLUCENT,
                COLOR_NIGHTSHADE_TRANSLUCENT,
                COLOR_BORDER_DEPTH,
                22f
            )
            elevation = dp(8f).toFloat()
            setPadding(dp(12f), dp(4f), dp(6f), dp(4f))
        }
        hudDot = TextView(this).apply {
            text = "●"
            textSize = 11f
            setTextColor(COLOR_STATUS_AMBER)
            setPadding(0, 0, dp(6f), 0)
        }
        hudExpanded.addView(hudDot)
        hudStatus = TextView(this).apply {
            setTextColor(COLOR_QUARTZ)
            textSize = 12f
            typeface = Typeface.create(Typeface.SANS_SERIF, Typeface.BOLD)
            maxLines = 1
            setPadding(0, dp(6f), dp(10f), dp(6f))
        }
        hudExpanded.addView(hudStatus)
        inputForwardingButton = hudButton("Touch: ON") {
            input.forwardingEnabled = !input.forwardingEnabled
            updateHud(0.0)
        }
        hudExpanded.addView(inputForwardingButton, LinearLayout.LayoutParams(-2, dp(32f)).apply {
            marginEnd = dp(4f)
        })
        hudExpanded.addView(hudButton("Reconnect") { reconnect() }, LinearLayout.LayoutParams(-2, dp(32f)).apply {
            marginEnd = dp(4f)
        })
        hudExpanded.addView(hudButton("−") { setHudExpanded(false) }, LinearLayout.LayoutParams(dp(32f), dp(32f)))
        root.addView(hudExpanded, FrameLayout.LayoutParams(-2, -2, Gravity.TOP or Gravity.START).apply {
            val inset = dp(12f)
            setMargins(inset, inset, inset, inset)
        })
        hudCollapsed = Button(this).apply {
            text = "●"
            textSize = 13f
            isAllCaps = false
            background = makeCardBackground(COLOR_OBSIDIAN_PILL, COLOR_BORDER_DEPTH, 18f)
            elevation = dp(6f).toFloat()
            alpha = 0.84f
            setPadding(0, 0, 0, 0)
            setOnClickListener { setHudExpanded(true) }
        }
        root.addView(hudCollapsed, FrameLayout.LayoutParams(dp(36f), dp(36f), Gravity.TOP or Gravity.START).apply {
            val inset = dp(12f)
            setMargins(inset, inset, inset, inset)
        })
        setHudExpanded(true)
    }

    private fun hudButton(label: String, onClick: () -> Unit): Button =
        Button(this).apply {
            text = label
            textSize = 11f
            isAllCaps = false
            typeface = Typeface.create(Typeface.SANS_SERIF, Typeface.BOLD)
            setTextColor(COLOR_QUARTZ)
            background = makeCardBackground(COLOR_OBSIDIAN_PILL, COLOR_BORDER_SUBTLE, 14f)
            minWidth = 0
            minimumWidth = 0
            minHeight = 0
            minimumHeight = 0
            setPadding(dp(10f), 0, dp(10f), 0)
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
        val rejected = state.startsWith("Rejected:") || state.startsWith("ERR_")
        val config = cfg
        if (hudExpanded.visibility == View.VISIBLE) {
            val nextHudText = when {
                connected && config != null ->
                    "Streaming ${config.width}x${config.height} @ %.0f FPS".format(fps)
                connected -> "Streaming"
                !conn.isRunning || state == "Disconnected" -> "Disconnected"
                rejected -> state.substringBefore(" —").take(52)
                else -> "Connecting"
            }
            if (nextHudText != lastHudText) {
                lastHudText = nextHudText
                hudStatus.text = nextHudText
            }
            val nextTouch = if (input.forwardingEnabled) "Touch: ON" else "Touch: OFF"
            if (nextTouch != lastTouchLabel) {
                lastTouchLabel = nextTouch
                inputForwardingButton.text = nextTouch
            }
        }
        val dotColor = when {
            connected -> COLOR_STATUS_GREEN
            rejected || !conn.isRunning || state == "Disconnected" -> COLOR_STATUS_RED
            else -> COLOR_STATUS_AMBER
        }
        if (dotColor != lastHudDotColor) {
            lastHudDotColor = dotColor
            hudCollapsed.setTextColor(dotColor)
            if (::hudDot.isInitialized) hudDot.setTextColor(dotColor)
        }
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
            isAllCaps = false
            typeface = Typeface.create(Typeface.SANS_SERIF, Typeface.BOLD)
            setTextColor(COLOR_QUARTZ)
            background = makeCardBackground(COLOR_OBSIDIAN_PILL, COLOR_BORDER_SUBTLE, 10f)
            minHeight = dp(36f)
            minimumHeight = dp(36f)
            setPadding(dp(10f), dp(4f), dp(10f), dp(4f))
            setOnClickListener { onClick() }
        }

    private fun keyButton(label: String, onClick: () -> Unit): Button =
        Button(this).apply {
            text = label
            textSize = 11.5f
            isAllCaps = false
            typeface = Typeface.create(Typeface.SANS_SERIF, Typeface.BOLD)
            setTextColor(COLOR_QUARTZ)
            background = makeCardBackground(COLOR_OBSIDIAN_PILL, COLOR_BORDER_SUBTLE, 8f)
            minWidth = 0
            minimumWidth = 0
            minHeight = 0
            minimumHeight = 0
            setPadding(dp(2f), 0, dp(2f), 0)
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
            updateModifierHighlights()
        } else {
            input.sendKey(vk, true)
            input.sendKey(vk, false)
        }
    }

    private fun updateModifierHighlights() {
        modifierButtons.forEach { (vk, btn) ->
            val held = vk in heldModifiers
            btn.background = if (held) {
                makeCardBackground(COLOR_AMETHYST, COLOR_AMETHYST_HIGHLIGHT, 8f)
            } else {
                makeCardBackground(COLOR_OBSIDIAN_PILL, COLOR_BORDER_SUBTLE, 8f)
            }
            btn.setTextColor(COLOR_QUARTZ)
        }
    }

    private fun releaseModifiers() {
        heldModifiers.forEach { input.sendKey(it, false) }
        heldModifiers.clear()
        updateModifierHighlights()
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

    private fun displayWidth(): Int =
        if (android.os.Build.VERSION.SDK_INT >= 30) {
            windowManager.currentWindowMetrics.bounds.width()
        } else {
            @Suppress("DEPRECATION")
            DisplayMetrics().also { windowManager.defaultDisplay.getRealMetrics(it) }.widthPixels
        }

    private fun displayHeight(): Int =
        if (android.os.Build.VERSION.SDK_INT >= 30) {
            windowManager.currentWindowMetrics.bounds.height()
        } else {
            @Suppress("DEPRECATION")
            DisplayMetrics().also { windowManager.defaultDisplay.getRealMetrics(it) }.heightPixels
        }

    private fun displayRefreshRate(): Int =
        if (android.os.Build.VERSION.SDK_INT >= 30) {
            (display?.refreshRate ?: 60f).toInt().coerceAtLeast(1)
        } else {
            @Suppress("DEPRECATION")
            windowManager.defaultDisplay.refreshRate.toInt().coerceAtLeast(1)
        }
}
