package org.orcaport.mobile.ar

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import org.json.JSONArray
import org.json.JSONObject
import org.orcaport.mobile.AppState
import org.orcaport.mobile.MainTab
import org.orcaport.mobile.engine.jobj
import org.orcaport.mobile.prepare.DeskDialog
import org.orcaport.mobile.prepare.PanelButton
import org.orcaport.mobile.ui.*

/** Printing the sliced plate on the connected printer. Nothing moves or heats before the user has seen the printer, the plate and each
 *  filament, and said yes to them; bambu_commands.h checks once more against what the printer says, right before anything is sent. */
object Printing {
    class Ask(val plate: Int, val name: String, val job: JSONObject)
    var asked by mutableStateOf<Ask?>(null)
    var busy by mutableStateOf(false); private set                 // from the yes until the printer says it started: never two at once
    var given by mutableStateOf(false); private set                // the start is on its way: too late to cancel here

    fun ask(app: AppState) {
        val plate = app.project.optInt("current_plate"); Sending.tell(""); app.tab = MainTab.Device
        app.call("bambu.job", jobj("plate" to plate)) { job ->
            app.call("slice.gcode_name", jobj("plate" to plate)) { asked = Ask(plate, (it as? String ?: "plate.gcode").removeSuffix(".gcode") + ".gcode.3mf", job as JSONObject) }
        }
    }

    /** Sends the file and starts it, once. Never tries a start again by itself: the printer may have taken the first one. */
    suspend fun run(app: AppState, ctx: android.content.Context, p: SavedPrinter, code: String, a: Ask, order: JSONObject) {
        if (busy || Sending.running != null) return Sending.tell("Another plate is being sent. ${a.name} was not started.")
        busy = true; given = false; Sending.fresh(); try { go(app, ctx, p, code, a, order) } finally { busy = false }
    }
    private suspend fun go(app: AppState, ctx: android.content.Context, p: SavedPrinter, code: String, a: Ask, order: JSONObject) {
        // the question may have stood there for a while: what was said yes to is what goes out, or nothing
        val now = runCatching { app.engine.call("bambu.job", jobj("plate" to a.plate)) as JSONObject }.getOrNull()
        if (now?.toString() != a.job.toString()) return Sending.tell("The plate was changed after the question. Nothing was sent. Ask for the print again.")
        val file = Sending.send(app, ctx, p, code, Sending.Job(a.plate, a.name)) ?: return
        Sending.tell("$file is on ${p.name}. Starting it…"); repeat(20) { if (!Sending.stop) delay(250) }      // a P1S takes a start right after the upload and does nothing
        if (Sending.stop) return Sending.tell("Cancelled. $file is on ${p.name}, nothing was started.")
        given = true; val old = Bambu.status?.optString("refused_id")
        val why = Bambu.order(p, "start", order.put("file", file).put("title", file.removeSuffix(".gcode.3mf")))
        if (why.isNotEmpty()) return Sending.tell("$file is on ${p.name}, but it was not started. $why")
        repeat(60) { Bambu.status?.takeIf { it.optString("refused_id") != old }?.optString("refused")?.takeIf { it.isNotEmpty() }?.let { return Sending.tell("${p.name} refuses to start: $it") }; if (Bambu.status?.optString("state") in STARTED) return Sending.tell("${p.name} prints $file."); delay(500) }
        Sending.tell("${p.name} did not say that it started. Look at the printer before you try again.")
    }
    private val STARTED = setOf("PREPARE", "RUNNING", "SLICING")
}

/** The places a filament can come from: the slots of each AMS, and the spool beside the printer. nozzle: the one it leads to, 1 the left. */
private class Spool(val tray: Int, val label: String, val type: String, val color: Color, val nozzle: Int = 0) { val holder get() = tray == 254 || tray == 253 }
private fun spools(s: JSONObject?): List<Spool> {
    val trays = s?.optJSONArray("trays") ?: JSONArray()
    return List(trays.length()) { trays.getJSONObject(it) }.filter { it.optString("type").isNotEmpty() }.map { t ->
        val id = t.optInt("id"); val type = t.optString("type"); Spool(id, (if (id >= 128) "AMS HT ${id - 127}" else "AMS ${'A' + id / 4}${id % 4 + 1}") + ": $type", type, rgba(t.optString("color")), t.optInt("nozzle"))
    } + (if (s?.has("spool_left") == true) listOf(253, 254) else listOf(254)).map { id -> val t = s?.optJSONObject(if (id == 253) "spool_left" else "spool"); val type = t?.optString("type").orEmpty(); Spool(id, "${if (s?.has("spool_left") != true) "Spool holder" else if (id == 253) "Left spool holder" else "Right spool holder"}: ${type.ifEmpty { "not known" }}", type, rgba(t?.optString("color").orEmpty()), if (id == 253) 1 else 0) }
}
/** What the printer has loaded, for "Sync filaments with AMS". */
internal fun loaded(s: JSONObject?): JSONArray = JSONArray().also { l ->
    val trays = s?.optJSONArray("trays") ?: JSONArray()
    for (t in List(trays.length()) { trays.getJSONObject(it) } + listOfNotNull(s?.optJSONObject("spool"))) if (t.optString("type").isNotEmpty()) {
        val id = t.optInt("id"); l.put(JSONObject(t.toString()).put("name", if (id == 254) "Spool holder" else if (id >= 128) "AMS HT ${id - 127}" else "AMS ${'A' + id / 4}${id % 4 + 1}"))
    }
}
private fun colour(s: String): Color = s.removePrefix("#").take(6).toLongOrNull(16)?.let { Color((it or 0xFF000000L).toInt()) } ?: Color.Transparent
private fun apart(a: Color, b: Color) = (a.red - b.red).let { it * it } + (a.green - b.green).let { it * it } + (a.blue - b.blue).let { it * it }

@Composable
private fun Dot(c: Color) = Box(Modifier.size(18.dp).background(c, CircleShape).border(1.dp, desk().border, CircleShape))

@Composable
internal fun PrintDialog(app: AppState, p: SavedPrinter, profile: String, a: Printing.Ask, code: () -> String?) {
    val ctx = androidx.compose.ui.platform.LocalContext.current; val c = desk(); val status = Bambu.status; val from = spools(status)
    val feeds = a.job.getJSONArray("feeds"); val used = (0 until feeds.length()).filter { feeds.getJSONObject(it).optBoolean("used") }
    // with two nozzles the slice says which one prints a filament (1 the left, 2 the right): only what leads there is offered
    val nozzles = a.job.getJSONArray("nozzles"); val two = nozzles.length() == 2; val flows = a.job.optJSONArray("flows") ?: JSONArray()
    fun side(i: Int): Int = feeds.getJSONObject(i).optInt("side")
    fun reach(i: Int): List<Spool> = if (two) from.filter { it.nozzle == 2 - side(i) } else from
    // proposed: the spool of that type with the nearest colour. Without one the user has to choose
    val chosen = remember(a) { mutableStateMapOf<Int, Int>() }
    fun tray(i: Int): Int = chosen[i] ?: feeds.getJSONObject(i).let { f -> reach(i).filter { it.type == f.optString("type") }.minByOrNull { apart(it.color, colour(f.optString("colour"))) + if (it.holder) 1f else 0f }?.tray ?: -1 }
    var level by remember(a) { mutableStateOf(true) }; var film by remember(a) { mutableStateOf(false) }; var bed by remember(a) { mutableStateOf(false) }
    val order = JSONObject().put("plate", a.plate + 1).put("nozzles", nozzles).put("leveling", level).put("timelapse", film)
        .put("flows", flows).put("extruders", a.job.opt("extruders")).put("switch", a.job.opt("switch")).put("hardness", a.job.opt("hardness"))
        .put("feeds", JSONArray().also { l -> for (i in 0 until feeds.length()) l.put(JSONObject().put("used", i in used).put("type", feeds.getJSONObject(i).optString("type")).put("side", side(i)).put("hardness", feeds.getJSONObject(i).opt("hardness")).put("tray", if (i in used) tray(i) else -1)) })
    val why = when {
        a.job.optString("model") != profile -> "The plate is sliced for a ${a.job.optString("model")}, ${p.name} is a $profile."
        Printing.busy || Sending.running != null -> "Another plate is being sent. Wait for it, or cancel it."
        Bambu.state != Bambu.State.Connected -> "Not connected to ${p.name}."
        else -> Bambu.order(p, "check", order).ifEmpty { if (!bed) "Confirm the plate first." else "" }
    }
    DeskDialog("Print on ${p.name}?", { Printing.asked = null }, ok@{
        val k = code(); if (why.isNotEmpty() || k == null) return@ok
        Printing.asked = null; app.scope.launch { Printing.run(app, ctx, p, k, a, order) }
    }, "Print now", "Cancel") {
        val minutes = (a.job.optDouble("time", 0.0) / 60).toInt()
        Text("Plate ${a.plate + 1}: ${a.name}", style = deskText(14, FontWeight.Bold))
        Text("${if (minutes >= 60) "${minutes / 60} h ${minutes % 60} min" else "$minutes min"}, ${"%.1f".format(a.job.optDouble("weight", 0.0))} g, ${if (two) "left ${nozzles.optDouble(0)} mm ${tr(flows.optString(0))}, right ${nozzles.optDouble(1)} mm ${tr(flows.optString(1))}" else "${nozzles.optDouble(0)} mm nozzle"}", style = deskText(14, color = c.textDim))
        for (i in used) feeds.getJSONObject(i).let { f ->
            Row(Modifier.fillMaxWidth(), Arrangement.spacedBy(10.dp), Alignment.CenterVertically) {
                Dot(colour(f.optString("colour"))); Text("${i + 1}  ${f.optString("name").substringBefore(" @").ifEmpty { f.optString("type") }}${if (two) ", ${tr(if (side(i) == 1) "Left Nozzle" else "Right Nozzle")}" else ""}", Modifier.weight(1f), style = deskText(14))
                val here = reach(i); val now = here.indexOfFirst { it.tray == tray(i) }; if (now >= 0) Dot(here[now].color)
                DeskChoice(here.map { it.label }, now, Modifier.width(210.dp), display = if (now < 0) "Choose a spool" else null) { chosen[i] = here[it].tray }
            }
        }
        Check(bed, "The ${a.job.optString("bed").ifEmpty { "right plate" }} is on the bed, and it is empty") { bed = it }
        Check(level, "Level the bed first") { level = it }
        Check(film, "Record a time-lapse") { film = it }
        Text(why.ifEmpty { "The printer heats up and starts as soon as the file is there." }, style = deskText(14, FontWeight.Bold, if (why.isEmpty()) c.text else OrcaColors.warning))
    }
}

@Composable
private fun Check(on: Boolean, label: String, change: (Boolean) -> Unit) = Row(horizontalArrangement = Arrangement.spacedBy(10.dp), verticalAlignment = Alignment.CenterVertically) { DeskCheck(on, onChange = change); Text(label, style = deskText(14)) }

/** Pause at once; going on and stopping only after a question that names the printer and what it prints. */
@Composable
internal fun PrintControls(p: SavedPrinter, code: () -> String?) {
    val s = Bambu.status ?: return; val state = s.optString("state"); var asking by remember { mutableStateOf("") }; var problem by remember(state) { mutableStateOf("") }
    val job = s.optString("job").ifEmpty { "this print" }
    if (state in setOf("RUNNING", "PAUSE", "PREPARE", "SLICING")) Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
        if (state == "RUNNING") PanelButton("Pause") { problem = Bambu.order(p, "pause") }
        if (state == "PAUSE") PanelButton("Go on") { asking = "resume" }
        PanelButton("Stop the print") { asking = "stop" }
        if (s.optBoolean("can_skip") && state in setOf("RUNNING", "PAUSE")) PanelButton("Skip objects") { asking = "skip" }
    }
    val refused = s.optString("refused"); if (refused.isNotEmpty()) Text("${p.name} refuses: $refused", style = deskText(14, color = OrcaColors.warning))
    if (problem.isNotEmpty()) Text(problem, style = deskText(14, color = OrcaColors.warning))
    if (asking == "skip") SkipDialog(p, code) { asking = "" }
    else if (asking.isNotEmpty()) DeskDialog(if (asking == "stop") "Stop $job on ${p.name}?" else "Go on with $job on ${p.name}?", { asking = "" }, { problem = Bambu.order(p, asking); asking = "" }, if (asking == "stop") "Stop it" else "Go on", "Cancel") {
        Text(if (asking == "stop") "A stopped print cannot be continued." else "The printer heats up again and moves.", style = deskText(14))
    }
}
