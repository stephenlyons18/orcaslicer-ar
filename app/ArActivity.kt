package org.orcaport.mobile.ar

import android.app.Presentation
import android.graphics.SurfaceTexture
import android.hardware.display.DisplayManager
import android.hardware.display.VirtualDisplay
import android.os.Bundle
import android.os.SystemClock
import android.util.Log
import android.view.InputDevice
import android.view.MotionEvent
import android.view.Surface
import android.view.WindowManager
import android.widget.TextView
import androidx.activity.ComponentActivity
import androidx.activity.compose.LocalActivityResultRegistryOwner
import androidx.activity.compose.LocalOnBackPressedDispatcherOwner
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.ui.platform.ComposeView
import androidx.lifecycle.setViewTreeLifecycleOwner
import androidx.lifecycle.setViewTreeViewModelStoreOwner
import androidx.savedstate.setViewTreeSavedStateRegistryOwner
import org.json.JSONArray
import java.util.concurrent.atomic.AtomicInteger
import org.json.JSONObject
import org.orcaport.mobile.AppState
import org.orcaport.mobile.OrcaApp
import org.orcaport.mobile.engine.jobj
import org.orcaport.mobile.prepare.GLView
import org.orcaport.mobile.ui.MainScreen
import org.orcaport.mobile.ui.OrcaTheme
import kotlin.math.abs

/**
 * The headset's activity. Orca's screens are laid out on a virtual display whose image is the floating panel; the plate
 * and its objects are drawn in the room by the render thread (native/ar/ar_app.cpp), which reports what the hands and
 * controllers do there as the same events the touch 3D view (GLView) gives.
 */
class ArActivity : ComponentActivity() {
    private external fun nativeStart(width: Int, height: Int)
    private external fun nativeStop()

    private lateinit var app: AppState
    private lateinit var panelTexture: SurfaceTexture
    private var display: VirtualDisplay? = null
    private var presentation: Presentation? = null
    private val panelFrames = AtomicInteger()   // drawn by the panel, not taken yet

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        setContentView(TextView(this).apply { text = "OrcaSlicer AR"; gravity = android.view.Gravity.CENTER })
        GLView.ar = true                       // before the first screen: the 3D view leaves the engine's renderer to us
        app = (application as OrcaApp).state
        if (!app.ready && app.startupError == null && !app.starting) { app.starting = true; app.start(this) }
        showPanel()
        nativeStart(WIDTH, HEIGHT)
    }

    override fun onStop() {
        super.onStop()
        if (app.ready) app.call("project.backup_now")
    }

    override fun onDestroy() {
        nativeStop()
        presentation?.dismiss(); display?.release(); panelTexture.release()
        super.onDestroy()
    }

    private fun showPanel() {
        panelTexture = SurfaceTexture(false).apply {
            setDefaultBufferSize(WIDTH, HEIGHT)
            setOnFrameAvailableListener { panelFrames.incrementAndGet() }
        }
        val d = getSystemService(DisplayManager::class.java).createVirtualDisplay("OrcaSlicer AR", WIDTH, HEIGHT, DENSITY,
            Surface(panelTexture), DisplayManager.VIRTUAL_DISPLAY_FLAG_OWN_CONTENT_ONLY)
        display = d
        presentation = Presentation(this, d.display).apply {
            setCancelable(false)
            val owner = this@ArActivity
            val view = ComposeView(context).apply {
                setContent {
                    CompositionLocalProvider(LocalOnBackPressedDispatcherOwner provides owner, LocalActivityResultRegistryOwner provides owner) {
                        OrcaTheme {
                            val dark = androidx.compose.foundation.isSystemInDarkTheme()
                            LaunchedEffect(dark, app.ready) { if (app.ready) app.call("app.appearance", jobj("dark" to dark)) }
                            PanelWindowHost { MainScreen(app, owner) }     // its dialogs and menus stay in this one window
                        }
                    }
                }
            }
            window!!.decorView.apply {
                setViewTreeLifecycleOwner(owner); setViewTreeViewModelStoreOwner(owner); setViewTreeSavedStateRegistryOwner(owner)
            }
            setContentView(view)
            window!!.setLayout(WindowManager.LayoutParams.MATCH_PARENT, WindowManager.LayoutParams.MATCH_PARENT)
            show()
        }
    }

    // ---- called by the render thread
    @Suppress("unused") private fun attachPanel(texture: Int) = panelTexture.attachToGLContext(texture)

    @Suppress("unused") private fun updatePanel(): Boolean {
        // each call takes one frame. Taking one of two leaves the panel a frame behind until it draws again: what you see is
        // then not what you press
        val n = panelFrames.getAndSet(0)
        if (n == 0) return false
        return runCatching { repeat(n) { panelTexture.updateTexImage() } }.onFailure { Log.w(TAG, "panel", it) }.isSuccess
    }

    private var downTime = 0L

    /** a ray or fingertip on the panel (its pixels): 0 press 1 drag 2 release 3 hover 4 leave 5 scroll 6 right click */
    @Suppress("unused") private fun panelPointer(action: Int, x: Float, y: Float, amount: Float) = runOnUiThread {
        when (action) {
            0 -> { downTime = SystemClock.uptimeMillis(); send(MotionEvent.ACTION_DOWN, x, y, finger = true) }
            1 -> send(MotionEvent.ACTION_MOVE, x, y, finger = true)
            2 -> send(MotionEvent.ACTION_UP, x, y, finger = true)
            3 -> send(MotionEvent.ACTION_HOVER_MOVE, x, y)
            4 -> send(MotionEvent.ACTION_HOVER_EXIT, x, y)
            5 -> send(MotionEvent.ACTION_SCROLL, x, y, scroll = amount)
            6 -> {
                downTime = SystemClock.uptimeMillis()
                send(MotionEvent.ACTION_DOWN, x, y, buttons = MotionEvent.BUTTON_SECONDARY); send(MotionEvent.ACTION_UP, x, y)
            }
        }
    }

    private fun send(action: Int, x: Float, y: Float, finger: Boolean = false, scroll: Float = 0f, buttons: Int = 0) {
        val root = presentation?.window?.decorView ?: return
        val now = SystemClock.uptimeMillis()
        val press = action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_MOVE || action == MotionEvent.ACTION_UP
        val p = MotionEvent.PointerProperties().apply { id = 0; toolType = if (finger) MotionEvent.TOOL_TYPE_FINGER else MotionEvent.TOOL_TYPE_MOUSE }
        val c = MotionEvent.PointerCoords().apply { this.x = x; this.y = y; pressure = if (press) 1f else 0f; setAxisValue(MotionEvent.AXIS_VSCROLL, scroll) }
        val e = MotionEvent.obtain(if (press) downTime else now, now, action, 1, arrayOf(p), arrayOf(c), 0, buttons, 1f, 1f, 0, 0,
            if (finger) InputDevice.SOURCE_TOUCHSCREEN else InputDevice.SOURCE_MOUSE, 0)
        if (press) root.dispatchTouchEvent(e) else root.dispatchGenericMotionEvent(e)
        e.recycle()
    }

    /** what a ray did to the scene, as the engine's JSON: 0 tap 1 context menu 2 a drag ended 3 pressed something to drag it */
    @Suppress("unused") private fun onRoom(kind: Int, json: String) = runOnUiThread {
        val to = GLView.arListener ?: return@runOnUiThread
        val hit = runCatching { JSONObject(json) }.getOrNull()
        when (kind) {
            0 -> hit?.let { to.onPick(it.put("x", RAY_PX).put("y", RAY_PX), false) }
            1 -> hit?.let { to.onLongPress(it, RAY_PX.toFloat(), RAY_PX.toFloat()) }
            2 -> {
                val move = runCatching { JSONArray(json) }.getOrNull()
                if (hit != null) to.onMoved(json)
                else if (move != null && abs(move.optDouble(0)) + abs(move.optDouble(1)) > 1e-6) to.onMoved(json)
            }
            // grabbing an unselected object selects it first; with a tool open a press belongs to that tool
            3 -> if (hit?.optBoolean("hit") == true && app.gizmo in MOVABLE) to.onPick(hit, false)
        }
    }

    @Suppress("unused") private fun onXrResult(ok: Boolean, message: String) {
        Log.i(TAG, if (ok) "running on $message" else "OpenXR unavailable: $message")
        if (!ok) runOnUiThread { setContentView(TextView(this).apply { text = "OrcaSlicer AR could not start: $message"; gravity = android.view.Gravity.CENTER }) }
    }

    @Suppress("unused") private fun onXrExit() = runOnUiThread { finish() }

    companion object {
        private const val TAG = "orca-ar"
        private const val WIDTH = 2560; private const val HEIGHT = 1600; private const val DENSITY = 320   // 1280 x 800 dp
        private const val RAY_PX = 500.0          // ORCA_AR_RAY_PX (native/engine/orca_ar.h)
        private val MOVABLE = setOf(null, "Move", "Rotate", "Scale")
        init { System.loadLibrary("orcacore"); System.loadLibrary("orcaar") }
    }
}
