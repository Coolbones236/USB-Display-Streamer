package com.example.usbdisplay

import android.app.Activity
import android.graphics.Color
import android.graphics.Typeface
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.util.DisplayMetrics
import android.view.Gravity
import android.view.KeyEvent
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.View
import android.view.WindowInsets
import android.view.WindowInsetsController
import android.view.WindowManager
import android.widget.FrameLayout
import android.widget.TextView

class MainActivity : Activity(), Connection.Listener, SurfaceHolder.Callback {

    private val port = 27183  // must match config.ini [net] port
    private val ui = Handler(Looper.getMainLooper())

    private lateinit var root: FrameLayout
    private lateinit var surfaceView: SurfaceView
    private lateinit var mouseCursor: MouseCursorView
    private lateinit var overlay: TextView
    private lateinit var conn: Connection
    private lateinit var decoder: VideoDecoder
    private lateinit var input: InputSender

    @Volatile private var state = "Starting…"
    @Volatile private var rttMs = 0.0
    @Volatile private var bytesWindow = 0L
    private var cfg: StreamConfig? = null
    private var statsVisible = false
    private var lastRendered = 0
    private var lastTick = System.nanoTime()

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)

        root = FrameLayout(this).apply { setBackgroundColor(Color.BLACK) }
        surfaceView = SurfaceView(this)
        root.addView(surfaceView, FrameLayout.LayoutParams(-1, -1, Gravity.CENTER))
        mouseCursor = MouseCursorView(this)
        root.addView(mouseCursor, FrameLayout.LayoutParams(-1, -1, Gravity.CENTER))
        overlay = TextView(this).apply {
            setTextColor(Color.WHITE)
            setBackgroundColor(0x99000000.toInt())
            typeface = Typeface.MONOSPACE
            textSize = 13f
            setPadding(16, 8, 16, 8)
        }
        root.addView(overlay, FrameLayout.LayoutParams(-2, -2, Gravity.TOP or Gravity.START))
        setContentView(root)
        goImmersive()

        conn = Connection(port, this)
        decoder = VideoDecoder { conn.requestIdr() }
        input = InputSender(conn, mouseCursor::updatePosition)
        surfaceView.holder.addCallback(this)
        surfaceView.setOnTouchListener { v, e -> input.onTouch(v, e) }
        surfaceView.setOnHoverListener { v, e -> input.onHover(v, e) }
    }

    override fun onResume() {
        super.onResume()
        goImmersive()
        val dm = DisplayMetrics()
        @Suppress("DEPRECATION") windowManager.defaultDisplay.getRealMetrics(dm)
        @Suppress("DEPRECATION") val hz = windowManager.defaultDisplay.refreshRate.toInt()
        conn.start(dm.widthPixels, dm.heightPixels, hz)
        ui.post(statsTick)
    }

    override fun onPause() {
        super.onPause()
        ui.removeCallbacks(statsTick)
        conn.stop()
        decoder.release()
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
    override fun surfaceCreated(holder: SurfaceHolder) = decoder.setSurface(holder.surface)
    override fun surfaceChanged(holder: SurfaceHolder, f: Int, w: Int, h: Int) {}
    override fun surfaceDestroyed(holder: SurfaceHolder) = decoder.setSurface(null)

    // --- Connection.Listener (network thread) ---
    override fun onState(text: String) { state = text }

    override fun onConfig(cfg: StreamConfig) {
        this.cfg = cfg
        ui.post { fitSurface(cfg) }
        decoder.configure(cfg)
    }

    override fun onVideo(data: ByteArray, key: Boolean) {
        bytesWindow += data.size
        decoder.feed(data, key)
    }

    override fun onRtt(ms: Double) { rttMs = ms }

    override fun onDisconnected() {
        ui.post { overlay.visibility = View.VISIBLE }
    }

    /** Letterbox the SurfaceView to the video aspect so normalized touch == normalized video coords. */
    private fun fitSurface(c: StreamConfig) {
        val rw = root.width
        val rh = root.height
        if (rw == 0 || rh == 0 || c.width == 0 || c.height == 0) { root.post { fitSurface(c) }; return }
        val scale = minOf(rw.toFloat() / c.width, rh.toFloat() / c.height)
        val width = (c.width * scale).toInt()
        val height = (c.height * scale).toInt()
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
            val mbps = bytesWindow * 8 / secs / 1e6
            bytesWindow = 0
            val connected = state == "Connected"
            overlay.visibility = if (statsVisible || !connected) View.VISIBLE else View.GONE
            overlay.text = buildString {
                append(state)
                if (connected) {
                    val c = cfg
                    append("\n${c?.width}x${c?.height} @ ${c?.fps} Hz  ${if (c?.hevc == true) "HEVC" else "H.264"}")
                    append("\n%.0f fps  %.1f Mbps".format(fps, mbps))
                    append("\ndecode %.1f ms  RTT %.1f ms".format(decoder.decodeMs, rttMs))
                }
            }
            ui.postDelayed(this, 500)
        }
    }
}
