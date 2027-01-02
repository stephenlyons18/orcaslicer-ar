package org.orcaport.mobile.ar

import android.app.Presentation
import android.content.Intent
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
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.platform.ComposeView
import androidx.compose.ui.semantics.SemanticsActions
import androidx.compose.ui.semantics.SemanticsNode
import androidx.compose.ui.semantics.SemanticsProperties
import androidx.compose.ui.semantics.getOrNull
import androidx.lifecycle.lifecycleScope
import androidx.lifecycle.setViewTreeLifecycleOwner
import androidx.lifecycle.setViewTreeViewModelStoreOwner
import androidx.savedstate.setViewTreeSavedStateRegistryOwner
import org.json.JSONArray
import java.util.concurrent.atomic.AtomicInteger
import org.json.JSONObject
import kotlinx.coroutines.launch
import org.orcaport.mobile.AppState
import org.orcaport.mobile.MainTab
import org.orcaport.mobile.OrcaApp
import org.orcaport.mobile.engine.jobj
import org.orcaport.mobile.prepare.GLView
import org.orcaport.mobile.ui.MainScreen
import org.orcaport.mobile.ui.OrcaTheme
import org.orcaport.mobile.ui.keyChord
import org.orcaport.mobile.ui.onKeyBeforeFocus
import org.orcaport.mobile.ui.onShortcutKey
import org.orcaport.mobile.ui.tr
import kotlin.math.abs

/**
 * The headset's activity. Orca's screens are laid out on a virtual display whose image is the floating panel; the plate
 * and its objects are drawn in the room by the render thread (native/ar/ar_app.cpp), which reports what the hands and
 * controllers do there as the same events the touch 3D view (GLView) gives.
 */
class ArActivity : ComponentActivity() {
    private external fun nativeStart(width: Int, height: Int)
    private external fun nativeStatus(text: String)
    private external fun nativeStop()
    private external fun nativeView(surface: Surface?, width: Int, height: Int)
    private external fun nativeRedraw()
    private external fun nativeEdit(inWindow: Boolean)
    private external fun nativeMulti(mode: Int)
    private external fun nativeHints(on: Boolean)
    private external fun nativeControl(x: Float, y: Float, width: Float, height: Float)
    private external fun nativeKeyboard(layout: Int)
    private external fun nativeTools(at: FloatArray, names: String)

    private lateinit var app: AppState
    private val keyboard = PanelKeyboard { nativeKeyboard(it) }
    private lateinit var files: PanelFiles
    private lateinit var panelTexture: SurfaceTexture
    private var display: VirtualDisplay? = null
    private var presentation: Presentation? = null
    private val panelFrames = AtomicInteger()   // drawn by the panel, not taken yet

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        setContentView(TextView(this).apply { text = "OrcaSlicer AR"; gravity = android.view.Gravity.CENTER })
        GLView.ar = true                       // before the first screen: the 3D view leaves the engine's renderer to us
        app = (application as OrcaApp).state; files = PanelFiles(this)
        app.printerPanel = { PrinterPanel(app, app.device.optString("model")) }; app.sendToPrinter = { Sending.ask(app) }; app.printOnPrinter = { Printing.ask(app) }; app.spools = { if (Bambu.profile == app.device.optString("model")) loaded(Bambu.status) else org.json.JSONArray() }
        if (!app.ready && app.startupError == null && !app.starting) { app.starting = true; app.start(this) }
        if (savedInstanceState == null) open(intent)
        lifecycleScope.launch {
            app.engine.host.events.collect { when (it.kind) { "backed_up" -> Log.i(TAG, "project set aside"); "slice_finished" -> Log.i(TAG, "slicing ended") } }
        }
        GLView.arHost = object : GLView.ArHost {
            override fun surface(s: Surface?, w: Int, h: Int) = nativeView(s, w, h)
            override fun redraw() = nativeRedraw()
            override fun edit(inWindow: Boolean) = nativeEdit(inWindow)
        }
        RoomTools.report = ::nativeTools
        showPanel()
        nativeEdit(prefs().getBoolean("edit_in_window", false))
        nativeHints(prefs().getBoolean("hints", true))
        nativeStart(WIDTH, HEIGHT)
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent); open(intent)
    }

    /** files from "open with" or "share"; they are loaded once the engine runs (showPanel) */
    private fun open(intent: Intent?) { if (intent != null) { app.openIntent(this, intent); given = app.pendingOpen.size } }
    private var given by mutableIntStateOf(0)

    /** A real keyboard, as MainActivity has it: a field that is typed in gets the keys, except the Ctrl and Alt shortcuts; without one they are shortcuts. */
    override fun dispatchKeyEvent(event: android.view.KeyEvent): Boolean {
        held = event.metaState
        if (event.keyCode == android.view.KeyEvent.KEYCODE_SHIFT_LEFT || event.keyCode == android.view.KeyEvent.KEYCODE_SHIFT_RIGHT) org.orcaport.mobile.engine.Native.vpShift(event.action == android.view.KeyEvent.ACTION_DOWN)
        if (event.keyCode == android.view.KeyEvent.KEYCODE_CTRL_LEFT || event.keyCode == android.view.KeyEvent.KEYCODE_CTRL_RIGHT) app.ctrlHeld = event.action == android.view.KeyEvent.ACTION_DOWN
        return app.onKeyBeforeFocus(event) || (keyChord(event) != null && keyboard.real(event)) || app.onShortcutKey(event) || super.dispatchKeyEvent(event)
    }

    override fun onStop() {
        super.onStop()
        save()
    }

    /** The unsaved project, set aside for the next start: the system may end the app at any time once it is not in front. */
    private fun save() { if (app.settled) app.call("project.backup_now") }

    override fun onDestroy() {
        nativeStop()
        GLView.arHost = null; RoomTools.report = null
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
                    CompositionLocalProvider(LocalOnBackPressedDispatcherOwner provides owner, LocalActivityResultRegistryOwner provides files) {
                        OrcaTheme {
                            val dark = androidx.compose.foundation.isSystemInDarkTheme()
                            LaunchedEffect(dark, app.ready) { if (app.ready) app.call("app.appearance", jobj("dark" to dark)) }
                            LaunchedEffect(app.settled, given, app.menuDialog) {          // after the question about an unsaved project: what is restored comes first
                                if (app.settled && given > 0 && app.menuDialog == null) { val uris = app.pendingOpen.toList(); app.pendingOpen.clear(); given = 0; app.importUris(owner, uris) }
                            }
                            LaunchedEffect(app.multiSelect, app.multiRemove) { nativeMulti(if (!app.multiSelect) 0 else if (app.multiRemove) 2 else 1) }
                            LaunchedEffect(app.slicing, app.sliceEvent, app.tab) {
                                val failed = app.tab == MainTab.Preview && app.sliceResults[app.project.optInt("current_plate")]?.optString("state") == "error"
                                nativeStatus(if (app.slicing) "${tr("Slicing")} ${app.sliceEvent?.optInt("percent") ?: 0} %" else if (failed) "Not sliced: the window says why" else "")
                            }
                            keyboard.Around { PanelWindowHost { MainScreen(app, owner); files.Window() } }     // its dialogs and menus stay in this one window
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

    /** "dumpsys activity <this activity> ui": what stands in the window and where (0..1), for the tests in tests/sim_scenarios.py. Android lets only its shell ask. */
    override fun dump(prefix: String, fd: java.io.FileDescriptor?, writer: java.io.PrintWriter, args: Array<out String>?) {
        if (args?.contains("ui") != true) return super.dump(prefix, fd, writer, args)
        fun list(n: SemanticsNode) {
            val c = n.config; val text = (c.getOrNull(SemanticsProperties.Text)?.map { it.text }.orEmpty() + listOfNotNull(c.getOrNull(SemanticsProperties.EditableText)?.text) + c.getOrNull(SemanticsProperties.ContentDescription).orEmpty() + listOfNotNull(c.getOrNull(SemanticsProperties.TestTag)?.let { "#$it" })).joinToString(" ").replace('\n', ' ')
            val b = n.boundsInRoot; if (text.isNotEmpty() && b.width > 0 && b.height > 0) writer.println("ui %.4f %.4f %.4f %.4f %s".format(java.util.Locale.ROOT, b.left / WIDTH, b.top / HEIGHT, b.right / WIDTH, b.bottom / HEIGHT, text))
            n.children.forEach(::list)
        }
        compose()?.let { list(it.semanticsOwner.unmergedRootSemanticsNode) }
    }

    private fun compose(v: android.view.View? = presentation?.window?.decorView): androidx.compose.ui.node.RootForTest? =
        v as? androidx.compose.ui.node.RootForTest ?: (v as? android.view.ViewGroup)?.let { g -> (0 until g.childCount).firstNotNullOfOrNull { compose(g.getChildAt(it)) } }

    private var lookedAt = 0L; private var control = androidx.compose.ui.geometry.Rect.Zero
    /** The button, switch or field under a ray or fingertip, for the frame that the room draws around it: looked up a few times a second. */
    private fun findControl(x: Float, y: Float) {
        val now = SystemClock.uptimeMillis(); val at = androidx.compose.ui.geometry.Offset(x, y)
        if (now - lookedAt < 60 || (control.contains(at) && now - lookedAt < 300)) return
        lookedAt = now; var found = androidx.compose.ui.geometry.Rect.Zero
        fun look(n: SemanticsNode) {
            val b = n.boundsInRoot; val c = n.config
            if (b.contains(at) && !c.contains(SemanticsProperties.Disabled) && (c.contains(SemanticsActions.OnClick) || c.contains(SemanticsActions.SetText) || c.contains(SemanticsActions.SetProgress)) && b.width < WIDTH * 0.6f) found = b
            n.children.forEach(::look)          // (what comes later lies on top, what is further in is meant)
        }
        compose()?.let { look(it.semanticsOwner.rootSemanticsNode) }
        if (found != control) { control = found; nativeControl(found.left, found.top, found.width, found.height) }
    }

    /** the button for the hints beside the hands was pressed */
    @Suppress("unused") private fun onHints(on: Boolean) = runOnUiThread { prefs().edit().putBoolean("hints", on).apply() }

    // ---- called by the render thread
    @Suppress("unused") private fun attachPanel(texture: Int) = panelTexture.attachToGLContext(texture)

    @Suppress("unused") private fun updatePanel(): Boolean {
        // each call takes one frame. Taking one of two leaves the panel a frame behind until it draws again: what you see is
        // then not what you press
        val n = panelFrames.getAndSet(0)
        if (n == 0) return false
        return runCatching { repeat(n) { panelTexture.updateTexImage() } }.onFailure { Log.w(TAG, "panel", it) }.isSuccess
    }

    private fun prefs() = getSharedPreferences("ar", MODE_PRIVATE)

    /** the scene is now edited in the window (or in the room), as asked for by either's button */
    @Suppress("unused") private fun onEditing(inWindow: Boolean) = runOnUiThread {
        if (inWindow && app.settled && app.tab != MainTab.Prepare && app.tab != MainTab.Preview) app.tab = MainTab.Prepare          // the page with the plate
        GLView.inWindow = inWindow; prefs().edit().putBoolean("edit_in_window", inWindow).apply(); Log.i(TAG, "editing in the ${if (inWindow) "window" else "room"}")
    }

    @Suppress("unused") private fun onWindowDrawn() = runOnUiThread { GLView.arListener?.onFrame() }

    @Suppress("unused") private fun onKey(code: Int, text: String) = runOnUiThread { keyboard.key(code, text) }

    private var downTime = 0L
    private var held = 0                                                // a real keyboard's Shift and Ctrl, for the window's 3D view
    private var lastX = 0f; private var lastY = 0f                      // the first finger
    private var second: MotionEvent.PointerCoords? = null

    /** the other hand on the panel, as a second finger: 0 press 1 drag 2 release */
    @Suppress("unused") private fun panelSecond(action: Int, x: Float, y: Float) = runOnUiThread {
        val at = MotionEvent.PointerCoords().apply { this.x = x; this.y = y; pressure = 1f }
        when (action) {
            0 -> { second = at; sendTwo(MotionEvent.ACTION_POINTER_DOWN or (1 shl MotionEvent.ACTION_POINTER_INDEX_SHIFT)) }
            1 -> if (second != null) { second = at; sendTwo(MotionEvent.ACTION_MOVE) }
            2 -> if (second != null) { sendTwo(MotionEvent.ACTION_POINTER_UP or (1 shl MotionEvent.ACTION_POINTER_INDEX_SHIFT)); second = null }
        }
    }

    private fun sendTwo(action: Int) {
        val root = presentation?.window?.decorView ?: return
        val ids = Array(2) { i -> MotionEvent.PointerProperties().apply { id = i; toolType = MotionEvent.TOOL_TYPE_FINGER } }
        val first = MotionEvent.PointerCoords().apply { x = lastX; y = lastY; pressure = 1f }
        val e = MotionEvent.obtain(downTime, SystemClock.uptimeMillis(), action, 2, ids, arrayOf(first, second ?: return), held, 0, 1f, 1f, 0, 0, InputDevice.SOURCE_TOUCHSCREEN, 0)
        root.dispatchTouchEvent(e); e.recycle()
    }

    /** a ray or fingertip on the panel (its pixels): 0 press 1 drag 2 release 3 hover 4 leave 5 scroll 6 right click */
    @Suppress("unused") private fun panelPointer(action: Int, x: Float, y: Float, amount: Float) = runOnUiThread {
        when (action) {
            0 -> { lastX = x; lastY = y; downTime = SystemClock.uptimeMillis(); send(MotionEvent.ACTION_DOWN, x, y, finger = true) }
            1 -> { lastX = x; lastY = y; if (second != null) sendTwo(MotionEvent.ACTION_MOVE) else send(MotionEvent.ACTION_MOVE, x, y, finger = true) }
            2 -> { second?.let { panelSecond(2, it.x, it.y) }; send(MotionEvent.ACTION_UP, x, y, finger = true)
                presentation?.window?.decorView?.let { v -> v.postDelayed({ keyboard.afterTouch(v) }, 300) }      // once the page has moved its focus
            }
            3 -> { send(MotionEvent.ACTION_HOVER_MOVE, x, y); findControl(x, y) }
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
        val e = MotionEvent.obtain(if (press) downTime else now, now, action, 1, arrayOf(p), arrayOf(c), held, buttons, 1f, 1f, 0, 0,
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
            4 -> hit?.let { app.projectCall("selection.rectangle", it) }
        }
    }

    @Suppress("unused") private fun onXrResult(ok: Boolean, message: String) {
        Log.i(TAG, if (ok) "running on $message" else "OpenXR unavailable: $message")
        if (!ok) runOnUiThread { setContentView(TextView(this).apply { text = "OrcaSlicer AR could not start: $message"; gravity = android.view.Gravity.CENTER }) }
    }

    /** the system's menu opened (the app is often quit from there), or the headset was taken off */
    @Suppress("unused") private fun onXrAway() = runOnUiThread { save() }

    @Suppress("unused") private fun onXrExit() = runOnUiThread { finish() }

    companion object {
        private const val TAG = "orca-ar"
        private const val WIDTH = 2560; private const val HEIGHT = 1600; private const val DENSITY = 320   // 1280 x 800 dp
        private const val RAY_PX = 500.0          // ORCA_AR_RAY_PX (native/engine/orca_ar.h)
        private val MOVABLE = setOf(null, "Move", "Rotate", "Scale")
        init { System.loadLibrary("orcacore"); System.loadLibrary("orcaar") }
    }
}
