package org.orcaport.mobile.ar

import android.graphics.BitmapFactory
import android.graphics.SurfaceTexture
import android.media.MediaCodec
import android.media.MediaFormat
import android.os.SystemClock
import android.util.Log
import android.view.Surface
import android.view.TextureView
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.viewinterop.AndroidView
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.compose.LocalLifecycleOwner
import androidx.lifecycle.compose.currentStateAsState
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import org.json.JSONArray
import org.json.JSONObject
import org.orcaport.mobile.AppState
import org.orcaport.mobile.prepare.DeskDialog
import org.orcaport.mobile.prepare.PanelButton
import org.orcaport.mobile.ui.*
import java.util.concurrent.Executors

/** The picture of the printer's camera, while the Device tab is open: single JPEG pictures, or a video (H.264) decoded into the tab's own surface.
 *  Network and decoding are on the camera's thread (native/printer/bambu.cpp); nothing here waits for it but the tab when it closes. */
object PrinterCamera : TextureView.SurfaceTextureListener {
    var picture by mutableStateOf<ImageBitmap?>(null); private set
    var problem by mutableStateOf(""); private set
    var shape by mutableFloatStateOf(0f); private set               // of the video, width to height; 0: none is shown
    private val work = Executors.newSingleThreadExecutor()          // one after the other: an old "off" must not end a new camera
    private var texture: SurfaceTexture? = null; private var surface: Surface? = null; private var codec: MediaCodec? = null; private var size = 0 to 0; private var shown = 0L; private var failed = 0; private var unseen = 0

    fun show(p: SavedPrinter, code: String, roots: ByteArray, video: Boolean) { clear(); work.execute { Bambu.camera(p.host, p.serial, code, p.pins.toTypedArray(), roots, video) } }
    fun stop() { clear(); work.execute { Bambu.cameraOff(); end(); clear() } }
    private fun clear() { problem = ""; picture = null; shape = 0f; failed = 0 }

    fun picture(jpeg: ByteArray) { BitmapFactory.decodeByteArray(jpeg, 0, jpeg.size)?.let { if (picture == null) Log.i("orca-ar", "camera picture ${it.width} x ${it.height}"); picture = it.asImageBitmap() } }
    fun state(text: String) { problem = text; if (text.isNotEmpty()) { end(); picture = null; shape = 0f } }       // never an old picture as if it were now

    /** One picture of the video. Its size comes with one that needs no other. False: this headset cannot decode it. */
    @Synchronized fun video(h264: ByteArray, w: Int, h: Int): Boolean {
        val to = surface ?: return true                                 // the tab is not laid out yet
        try {
            if (w > 0 && (codec == null || size != w to h)) { end(); size = w to h; unseen = 0; codec = decoder(w, h, to) }
            val c = codec ?: return true
            var i = c.dequeueInputBuffer(WAIT); var tries = 0
            while (i < 0 && ++tries < 20) { draw(c); i = c.dequeueInputBuffer(WAIT) }
            check(i >= 0) { "the decoder is stuck" }
            c.getInputBuffer(i)!!.apply { clear(); put(h264) }; c.queueInputBuffer(i, 0, h264.size, System.nanoTime() / 1000, 0); unseen++; draw(c); check(unseen < 150) { "the decoder gives no pictures" }
        } catch (e: Exception) { Log.w("orca-ar", "camera video: $e"); end(); return ++failed < 3 }      // again with the next picture that needs no other
        return true
    }
    private fun decoder(w: Int, h: Int, to: Surface) = MediaCodec.createDecoderByType(MediaFormat.MIMETYPE_VIDEO_AVC).apply {
        try { configure(MediaFormat.createVideoFormat(MediaFormat.MIMETYPE_VIDEO_AVC, w, h).apply { setInteger(MediaFormat.KEY_MAX_INPUT_SIZE, maxOf(w * h, 1 shl 18)) }, to, null, 0); start() } catch (e: Exception) { release(); throw e }
    }
    /** Shows the newest picture that is ready and drops the ones before; some 15 in a second, for each of them makes the window draw again. */
    private fun draw(c: MediaCodec) {
        val info = MediaCodec.BufferInfo(); var newest = -1; var wait = WAIT
        while (true) {
            val i = c.dequeueOutputBuffer(info, wait); if (i == MediaCodec.INFO_TRY_AGAIN_LATER) break
            wait = 0; if (i >= 0) { if (newest >= 0) c.releaseOutputBuffer(newest, false); newest = i }
        }
        if (newest < 0) return
        val now = SystemClock.uptimeMillis(); val due = now - shown >= 60; c.releaseOutputBuffer(newest, due); failed = 0; unseen = 0
        if (due) { shown = now; if (shape == 0f) { Log.i("orca-ar", "camera picture ${size.first} x ${size.second}"); shape = size.first.toFloat() / size.second } }
    }
    @Synchronized private fun end() { runCatching { codec?.release() }; codec = null }

    @Synchronized override fun onSurfaceTextureAvailable(t: SurfaceTexture, w: Int, h: Int) { end(); surface?.release(); texture = t; surface = Surface(t) }
    @Synchronized override fun onSurfaceTextureDestroyed(t: SurfaceTexture): Boolean { if (t === texture) { end(); surface?.release(); surface = null; texture = null }; return true }
    override fun onSurfaceTextureSizeChanged(t: SurfaceTexture, w: Int, h: Int) {}
    override fun onSurfaceTextureUpdated(t: SurfaceTexture) {}
    private const val WAIT = 10_000L                                    // microseconds
}

private fun JSONObject.busy() = optString("state") in setOf("RUNNING", "PREPARE", "SLICING")
private fun JSONObject.printing() = busy() || optString("state") == "PAUSE"

@Composable
private fun Card(title: String, icon: String, modifier: Modifier = Modifier, more: @Composable RowScope.() -> Unit = {}, content: @Composable ColumnScope.() -> Unit) {
    val c = desk()
    Column(modifier.background(c.panel, RoundedCornerShape(6.dp)).clip(RoundedCornerShape(6.dp))) {
        Row(Modifier.fillMaxWidth().height(40.dp).background(c.header).padding(horizontal = 12.dp), Arrangement.spacedBy(8.dp), Alignment.CenterVertically) {
            OrcaIcon(icon, 20.dp); Text(title, Modifier.weight(1f), style = deskText(15, FontWeight.Bold)); more()
        }
        Column(Modifier.padding(12.dp), Arrangement.spacedBy(10.dp), content = content)
    }
}

/** As the desktop's Device tab: the camera and the print on the left, the controls and the AMS on the right. */
@Composable
internal fun DeviceView(app: AppState, profile: String, p: SavedPrinter, code: () -> String?, sending: @Composable ColumnScope.() -> Unit, buttons: @Composable RowScope.() -> Unit) {
    val ctx = androidx.compose.ui.platform.LocalContext.current; val on = Bambu.state == Bambu.State.Connected; val s = Bambu.status; val seen = LocalLifecycleOwner.current.lifecycle.currentStateAsState().value.isAtLeast(Lifecycle.State.STARTED)
    val camera = if (on && seen) s?.optString("camera").orEmpty() else ""      // "pictures", "video", or not
    DisposableEffect(p, camera) {
        val k = if (camera.isNotEmpty()) code() else null
        val roots = java.io.File(ctx.filesDir, "resources/cert/printer.cer").takeIf { it.isFile }?.readBytes() ?: ByteArray(0)
        if (k != null) PrinterCamera.show(p, k, roots, camera == "video")
        onDispose { PrinterCamera.stop() }
    }
    Row(Modifier.fillMaxWidth(), Arrangement.spacedBy(12.dp)) {
        Column(Modifier.weight(1.1f), Arrangement.spacedBy(12.dp)) {
            Card(p.name, "monitor_camera", more = buttons) {
                val picture = PrinterCamera.picture
                Box(Modifier.fillMaxWidth().aspectRatio(16f / 9).background(Color.Black, RoundedCornerShape(4.dp)), Alignment.Center) {
                    if (camera == "video") AndroidView({ TextureView(it).apply { surfaceTextureListener = PrinterCamera } }, Modifier.aspectRatio(PrinterCamera.shape.takeIf { it > 0 } ?: (16f / 9)).semantics { contentDescription = "Camera" })
                    if (picture != null) Image(picture, "Camera", Modifier.fillMaxSize(), contentScale = ContentScale.Fit)
                    else if (PrinterCamera.shape == 0f) Box(Modifier.fillMaxSize().background(Color.Black, RoundedCornerShape(4.dp)), Alignment.Center) {
                        val why = s?.optString("camera_why").orEmpty()
                        Text(if (!on) connection(p) else if (why.isNotEmpty()) tr(why) else PrinterCamera.problem.ifEmpty { "Waiting for the camera…" }, Modifier.padding(24.dp), style = deskText(14, color = Color.White).copy(textAlign = TextAlign.Center))
                    }
                }
            }
            Card("Printing progress", "monitor_item_print") {
                if (s == null) Text(connection(p), style = deskText(14, color = desk().textDim)) else Progress(p, s)
                PrintControls(p, code); sending()
            }
        }
        Column(Modifier.weight(1f), Arrangement.spacedBy(12.dp)) { if (s != null) Controls(app, profile, p, s) }
    }
}

internal fun connection(p: SavedPrinter) = when (Bambu.state) {
    Bambu.State.Connected -> "Waiting for the printer's status…"
    Bambu.State.Connecting -> "Connecting to ${p.host}…"
    Bambu.State.Waiting -> "The connection is lost; trying again. ${Bambu.problem}"
    Bambu.State.Failed -> Bambu.problem
    Bambu.State.Off -> "Not connected"
}

@Composable
private fun Progress(p: SavedPrinter, s: JSONObject) {
    val job = s.optString("job"); val c = desk(); val state = s.optString("state")
    Text(when (state) { "RUNNING" -> "Printing"; "PAUSE" -> "Paused"; "FINISH" -> "Finished"; "FAILED" -> "Stopped"; "PREPARE" -> "Preparing"; "SLICING" -> "Slicing"; "IDLE" -> "Ready"; else -> state }
        + if (job.isEmpty()) "" else ": $job", style = deskText(16, FontWeight.Bold))
    if (s.printing()) {
        STAGES[s.optInt("stage", -1)]?.let { Text(it, style = deskText(14, color = c.textDim)) }
        if (s.has("percent")) {
            LinearProgressIndicator(progress = { (s.optDouble("percent") / 100).toFloat().coerceIn(0f, 1f) }, Modifier.fillMaxWidth(), color = OrcaColors.accent)
            Row(Modifier.fillMaxWidth()) {
                Text("${s.optInt("percent")} %", Modifier.weight(1f), style = deskText(14, FontWeight.Bold))
                if (s.optInt("layers") > 0) Text("Layer: ${s.optInt("layer")}/${s.optInt("layers")}", Modifier.weight(1f), style = deskText(14))
                if (s.has("minutes_left")) Text(s.optInt("minutes_left").let { if (it >= 60) "-${it / 60}h${it % 60}m" else "-${it}m" }, style = deskText(14))
            }
        }
    }
    PrinterWarnings(p, s)
}

private class Question(val title: String, val text: String, val yes: String, val go: () -> Unit)

/** Everything here goes through Bambu.order: bambu_control.h decides whether it may be done now, and with which limits. What heats or moves asks first. */
@Composable
private fun Controls(app: AppState, profile: String, p: SavedPrinter, s: JSONObject) {
    val c = desk(); val can = remember(p) { Bambu.can(p) }; var said by remember(s.optString("state")) { mutableStateOf("") }; var question by remember { mutableStateOf<Question?>(null) }
    var clear by remember(p, s.optString("state")) { mutableStateOf(false) }                 // "the bed is clear" holds until the printer does something else
    fun order(act: String, vararg v: Pair<String, Any>) { said = Bambu.order(p, act, JSONObject().also { o -> v.forEach { (k, x) -> o.put(k, x) } }) }
    fun move(act: String, vararg v: Pair<String, Any>) {
        if (clear) order(act, *v)
        else question = Question("Move ${p.name}?", "The printer moves at once. Nothing may lie on the bed or be in its way, and no hand may be inside.", "It is clear: move") { clear = true; order(act, *v) }
    }
    fun heat(what: String, name: String, to: String, max: Int) {
        val t = to.trim().toDoubleOrNull()?.toInt() ?: return
        if (t !in 0..max) { said = "This printer's $name takes 0 to $max °C."; return }
        if (t == 0 && !s.printing()) order(what, "to" to 0)
        else question = Question(if (s.printing()) "Change the $name of ${p.name} to $t °C?" else "Heat the $name of ${p.name} to $t °C?",
            if (s.printing()) "It is printing ${s.optString("job").ifEmpty { "now" }}. A wrong temperature can ruin the print." else "It stays hot until you set it to 0. Do not leave it alone.", "Set $t °C") { order(what, "to" to t) }
    }
    val known = can.optBoolean("known"); val moves = known && can.optInt("nozzles") == 1; val still = moves && !s.printing()      // the same limits as in bambu_control.h
    Card("Control", "monitor_printer", more = {
        if (known && s.has("light")) Row(Modifier.clip(RoundedCornerShape(4.dp)).clickable { order("light", "on" to !s.optBoolean("light")) }.padding(6.dp), Arrangement.spacedBy(6.dp), Alignment.CenterVertically) {
            OrcaIcon(if (s.optBoolean("light")) "monitor_lamp_on" else "monitor_lamp_off", 20.dp); Text("Lamp", style = deskText(14))
        }
    }) {
        if (known && !moves) Text("The nozzles, axes and filament of a printer with two nozzles are controlled on its own screen.", style = deskText(14, color = c.textDim))
        if (!known) Text("This app does not know this printer's limits, so it cannot control it.", style = deskText(14, color = OrcaColors.warning))
        Row(Modifier.fillMaxWidth(), Arrangement.spacedBy(14.dp)) {
            Column(Modifier.weight(1f), Arrangement.spacedBy(8.dp)) {
                Heat("monitor_nozzle_temp", "Nozzle", s, "nozzle", moves) { heat("nozzle", "nozzle", it, can.optInt("nozzle_max")) }
                Heat("monitor_bed_temp", "Bed", s, "bed", known) { heat("bed", "bed", it, can.optInt("bed_max")) }
                if (s.has("chamber")) Row(Modifier.height(36.dp), Arrangement.spacedBy(8.dp), Alignment.CenterVertically) { OrcaIcon("monitor_frame_temp", 24.dp); Text("Chamber", Modifier.width(64.dp), style = deskText(14)); Text("${s.optDouble("chamber").toInt()} °C", style = deskText(14)) }
                Fan("Part fan", "fan_part", s, known) { order("fan", "fan" to "part", "to" to it) }
                if (can.optBoolean("aux")) Fan("Aux fan", "fan_aux", s, known) { order("fan", "fan" to "aux", "to" to it) }
                if (can.optBoolean("chamber")) Fan("Chamber fan", "fan_chamber", s, known) { order("fan", "fan" to "chamber", "to" to it) }
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    OrcaIcon("monitor_speed", 24.dp); Text("Speed", Modifier.width(64.dp), style = deskText(14))
                    DeskChoice(listOf("Silent (50%)", "Standard (100%)", "Sport (124%)", "Ludicrous (166%)"), s.optInt("speed", 2) - 1, Modifier.weight(1f), enabled = known && s.printing()) { order("speed", "to" to it + 1) }
                }
            }
            Column(Modifier.width(176.dp), Arrangement.spacedBy(6.dp), Alignment.CenterHorizontally) {
                // the cross of the desktop's axis wheel: 10 mm outside, 1 mm inside, home in the middle
                @Composable fun K(label: String, axis: String, mm: Int) = Key(label, still) { move("move", "axis" to axis, "mm" to mm) }
                K("Y +10", "Y", 10); K("+1", "Y", 1)
                Row(horizontalArrangement = Arrangement.spacedBy(4.dp), verticalAlignment = Alignment.CenterVertically) {
                    Column(verticalArrangement = Arrangement.spacedBy(4.dp)) { K("X -10", "X", -10); K("-1", "X", -1) }
                    Box(Modifier.size(48.dp).clip(CircleShape).background(if (still) OrcaColors.accent else c.fieldDisabled).clickable(enabled = still) { move("home") }, Alignment.Center) { OrcaIcon("monitor_axis_home_icon", 24.dp, tint = if (still) Color.White else c.textDisabled) }
                    Column(verticalArrangement = Arrangement.spacedBy(4.dp)) { K("X +10", "X", 10); K("+1", "X", 1) }
                }
                K("-1", "Y", -1); K("Y -10", "Y", -10)
            }
        }
        Row(Modifier.fillMaxWidth(), Arrangement.spacedBy(6.dp), Alignment.CenterVertically) {
            OrcaIcon("monitor_bed_up", 20.dp); Text(if (can.optBoolean("core_xy")) "Bed" else "Nozzle", Modifier.width(52.dp), style = deskText(14))
            for ((label, mm) in listOf("Up 10" to -10, "Up 1" to -1, "Down 1" to 1, "Down 10" to 10)) Key(label, still) { move("move", "axis" to "Z", "mm" to mm) }
        }
        Row(Modifier.fillMaxWidth(), Arrangement.spacedBy(6.dp), Alignment.CenterVertically) {
            OrcaIcon("monitor_extruder_up", 20.dp); Text("Extruder", Modifier.width(64.dp), style = deskText(14))
            Key("Back 10", moves && !s.busy()) { move("extrude", "mm" to -10) }; Key("Feed 10", moves && !s.busy()) { move("extrude", "mm" to 10) }
            if (s.optDouble("nozzle", 0.0) < 170) Text("needs a nozzle of 170 °C", style = deskText(12, color = c.textDim))
        }
        PrinterWindows(profile, p, s)
        if (said.isNotEmpty()) Text(said, style = deskText(14, FontWeight.Bold, OrcaColors.warning))
    }
    Filament(app, profile, p, s, moves) { title, text, yes, act, v -> question = Question(title, text, yes) { order(act, *v) } }
    question?.let { q -> DeskDialog(q.title, { question = null }, { question = null; q.go() }, q.yes, "Cancel") { Text(q.text, style = deskText(14)) } }
}

@Composable
private fun Key(label: String, enabled: Boolean, press: () -> Unit) {
    val c = desk()
    Box(Modifier.width(62.dp).height(34.dp).clip(RoundedCornerShape(4.dp)).background(if (enabled) c.field else c.fieldDisabled).border(1.dp, c.border, RoundedCornerShape(4.dp)).clickable(enabled = enabled, onClick = press), Alignment.Center) {
        Text(label, style = deskText(13, color = if (enabled) c.text else c.textDisabled), maxLines = 1)
    }
}

@Composable
private fun Heat(icon: String, label: String, s: JSONObject, key: String, enabled: Boolean, set: (String) -> Unit) = Row(Modifier.fillMaxWidth(), Arrangement.spacedBy(8.dp), Alignment.CenterVertically) {
    val target = s.optDouble("${key}_target", 0.0).toInt(); var again by remember { mutableIntStateOf(0) }
    OrcaIcon(if (target > 0) "${icon}_active" else icon, 24.dp); Text(label, Modifier.width(64.dp), style = deskText(14))
    Text(if (s.has(key)) "${s.optDouble(key).toInt()}" else "–", Modifier.width(32.dp), style = deskText(14, FontWeight.Bold)); Text("/", style = deskText(14))
    key(again, target) { DeskInput("$target", enabled, true, Modifier.weight(1f), "°C") { set(it); again++ } }      // it shows what the printer says, not what was typed
}

@Composable
private fun Fan(label: String, key: String, s: JSONObject, enabled: Boolean, set: (Int) -> Unit) = Row(Modifier.fillMaxWidth(), Arrangement.spacedBy(8.dp), Alignment.CenterVertically) {
    val now = s.optInt(key); OrcaIcon(if (now > 0) "monitor_fan_on" else "monitor_fan_off", 24.dp); Text(label, Modifier.weight(1f), style = deskText(14))
    Key("-", enabled && s.has(key) && now > 0) { set((now - 10).coerceAtLeast(0)) }; Text("$now %", Modifier.width(46.dp), style = deskText(14).copy(textAlign = TextAlign.Center)); Key("+", enabled && s.has(key) && now < 100) { set((now + 10).coerceAtMost(100)) }
}

/** The AMS: each slot with its colour and type; the chosen one is loaded, unloaded, or told what lies in it. */
@Composable
private fun Filament(app: AppState, profile: String, p: SavedPrinter, s: JSONObject, moves: Boolean, ask: (String, String, String, String, Array<Pair<String, Any>>) -> Unit) {
    val c = desk(); val trays = (s.optJSONArray("trays") ?: JSONArray()).let { t -> List(t.length()) { t.getJSONObject(it) } }; val now = s.optInt("tray_now", 255); var chosen by remember(p) { mutableIntStateOf(-1) }; var editing by remember(p) { mutableIntStateOf(-1) }
    val spool = s.optJSONObject("spool"); val left = s.optJSONObject("spool_left"); if (trays.isEmpty() && spool == null) return
    Card(if (trays.isEmpty()) "Filament" else "AMS", "ams_icon", more = {
        val air = s.optJSONArray("ams"); if (air != null && air.length() > 0) air.getJSONObject(0).let { a -> if (a.optDouble("humidity", -1.0) >= 0) Text("Humidity ${a.optInt("humidity")}/5" + if (a.optDouble("temp", -1.0) > 0) ", ${a.optInt("temp")} °C" else "", style = deskText(13, color = c.textDim)) }
    }) {
        @Composable fun Slot(name: String, t: JSONObject, id: Int) = Column(Modifier.width(74.dp).fillMaxHeight().clip(RoundedCornerShape(6.dp)).border(if (chosen == id) 2.dp else 1.dp, if (chosen == id) OrcaColors.accent else c.border, RoundedCornerShape(6.dp))
            .clickable { chosen = id }.padding(8.dp), Arrangement.spacedBy(4.dp), Alignment.CenterHorizontally) {
            Text(name, style = deskText(12, color = c.textDim)); Box(Modifier.size(34.dp).background(rgba(t.optString("color")), CircleShape).border(1.dp, c.border, CircleShape))
            Text(t.optString("type").ifEmpty { if (id < 253 && !t.optBoolean("there")) "empty" else "?" }, style = deskText(13), maxLines = 1); if (t.optInt("remain", -1) >= 0) Text("${t.optInt("remain")} %", style = deskText(12, color = c.textDim))
            Text(if (id == now) "loaded" else " ", style = deskText(12, FontWeight.Bold, OrcaColors.accent))
        }
        val slots = trays.map { t -> t.optInt("id").let { id -> Triple(if (id >= 128) "HT ${id - 127}" else "${'A' + id / 4}${id % 4 + 1}", t, id) } } + listOfNotNull(left?.let { Triple(tr("Ext-L"), it, 253) }, spool?.let { Triple(if (left != null) tr("Ext-R") else tr("Ext"), it, 254) })
        for (row in slots.chunked(6)) Row(Modifier.height(IntrinsicSize.Max), Arrangement.spacedBy(8.dp)) { for ((name, t, id) in row) Slot(name, t, id) }
        val hot = trays.firstOrNull { it.optInt("id") == chosen }; val still = moves && !s.printing() && !s.optBoolean("changing")
        Row(horizontalArrangement = Arrangement.spacedBy(10.dp), verticalAlignment = Alignment.CenterVertically) {
            PanelButton("Load", primary = true, enabled = still && hot != null && chosen != now) { ask("Load ${hot?.optString("type")} on ${p.name}?", "The nozzle heats up, and the filament that is loaded now is drawn back first.", "Load it", "load", arrayOf("tray" to chosen)) }
            PanelButton("Unload", enabled = still) { ask("Unload the filament of ${p.name}?", "The nozzle heats up and the filament is cut and drawn back.", "Unload it", "unload", emptyArray()) }
            PanelButton(tr("Edit"), enabled = slots.any { it.third == chosen }) { editing = chosen }
            if (s.optBoolean("changing")) Text("The filament is being changed…", style = deskText(14))
        }
        if (moves && s.optBoolean("changing")) Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
            PanelButton("Try again") { ask("Go on with the filament change on ${p.name}?", "The nozzle is hot and the filament moves.", "Go on", "filament", arrayOf("step" to "resume")) }
            PanelButton("Stop it") { ask("Stop the filament change on ${p.name}?", "The filament may be left half way.", "Stop it", "filament", arrayOf("step" to "abort")) }
        }
        slots.firstOrNull { it.third == editing }?.let { SlotDialog(app, p, profile, editing, it.first) { editing = -1 } }
    }
}

/** What it does while it prepares or prints: DeviceManager's get_stage_string. */
private val STAGES = mapOf(
    1 to "Auto bed leveling",
    2 to "Heatbed preheating",
    3 to "Vibration compensation",
    4 to "Changing filament",
    5 to "M400 pause",
    6 to "Paused (filament ran out)",
    7 to "Heating nozzle",
    8 to "Calibrating dynamic flow",
    9 to "Scanning bed surface",
    10 to "Inspecting first layer",
    11 to "Identifying build plate type",
    12 to "Calibrating Micro Lidar",
    13 to "Homing toolhead",
    14 to "Cleaning nozzle tip",
    15 to "Checking extruder temperature",
    16 to "Paused by the user",
    17 to "Pause (front cover fall off)",
    18 to "Calibrating the micro lidar",
    19 to "Calibrating flow ratio",
    20 to "Pause (nozzle temperature malfunction)",
    21 to "Pause (heatbed temperature malfunction)",
    22 to "Filament unloading",
    23 to "Pause (step loss)",
    24 to "Filament loading",
    25 to "Motor noise cancellation",
    26 to "Pause (AMS offline)",
    27 to "Pause (low speed of the heatbreak fan)",
    28 to "Pause (chamber temperature control problem)",
    29 to "Cooling chamber",
    30 to "Pause (G-code inserted by user)",
    31 to "Motor noise showoff",
    32 to "Pause (nozzle clumping)",
    33 to "Pause (cutter error)",
    34 to "Pause (first layer error)",
    35 to "Pause (nozzle clog)",
    36 to "Measuring motion precision",
    37 to "Enhancing motion precision",
    38 to "Measure motion accuracy",
    39 to "Nozzle offset calibration",
    40 to "High temperature auto bed leveling",
    41 to "Auto Check: Quick Release Lever",
    42 to "Auto Check: Door and Upper Cover",
    43 to "Laser Calibration",
    44 to "Auto Check: Platform",
    45 to "Confirming BirdsEye Camera location",
    46 to "Calibrating BirdsEye Camera",
    47 to "Auto bed leveling -phase 1",
    48 to "Auto bed leveling -phase 2",
    49 to "Heating chamber",
    50 to "Cooling heatbed",
    51 to "Printing calibration lines",
    52 to "Auto Check: Material",
    53 to "Live View Camera Calibration",
    54 to "Waiting for heatbed to reach target temperature",
    55 to "Auto Check: Material Position",
    56 to "Cutting Module Offset Calibration",
    57 to "Measuring Surface",
    58 to "Thermal Preconditioning for first layer optimization",
    65 to "Calibrating the detection position of nozzle clumping",
)
