package org.orcaport.mobile.ar

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.delay
import org.json.JSONArray
import org.json.JSONObject
import org.orcaport.mobile.AppState
import org.orcaport.mobile.engine.jobj
import org.orcaport.mobile.prepare.DeskDialog
import org.orcaport.mobile.prepare.PanelButton
import org.orcaport.mobile.ui.*

// The desktop's windows about the printer itself. What may be sent, and when, is decided in bambu_settings.h.

internal fun JSONArray?.all(): List<JSONObject> = this?.let { a -> List(a.length()) { a.getJSONObject(it) } } ?: emptyList()

/** What lies in slot [id] as the printer has it: 254 is the spool holder, 253 that of the left nozzle. */
internal fun slot(s: JSONObject, id: Int): JSONObject? = if (id == 254) s.optJSONObject("spool") else if (id == 253) s.optJSONObject("spool_left") else s.optJSONArray("trays").all().firstOrNull { it.optInt("id") == id }

/** AMSMaterialsSetting: which filament, of which colour, lies in a slot of the AMS or beside the printer. The filaments and the warnings are Orca's. */
@Composable
internal fun SlotDialog(app: AppState, p: SavedPrinter, profile: String, id: Int, name: String, close: () -> Unit) {
    val s = Bambu.status; val c = desk(); val t = s?.let { slot(it, id) }; if (s == null || t == null) { LaunchedEffect(Unit) { close() }; return }
    val tagged = t.optBoolean("tagged"); val extruder = if (id == 253) 1 else t.optInt("nozzle"); val nozzles = s.optJSONArray("nozzles").all(); val mine = nozzles.firstOrNull { it.optInt("id") == extruder }
    var list by remember { mutableStateOf<List<JSONObject>?>(null) }; var failed by remember { mutableStateOf("") }
    LaunchedEffect(id) {
        val unit = if (id >= 253) id + 1 else if (id >= 128) id else id / 4
        try {
            list = (app.engine.call("filaments.for_slot", jobj("model" to profile, "nozzle" to (mine?.optDouble("diameter")?.takeIf { it > 0 } ?: s.optString("nozzle_diameter").toDoubleOrNull() ?: 0.0), "user" to s.optBoolean("user_presets"), "ams" to unit, "slot" to if (id < 128) id % 4 else 0,
                "extruder" to extruder, "extruders" to Bambu.can(p).optInt("nozzles", 1), "flow" to mine?.optString("flow").orEmpty(), "rack" to s.optBoolean("rack"), "switch" to s.optBoolean("track_switch"))) as? JSONArray).all()
        } catch (e: Exception) { failed = e.message ?: "The filaments cannot be read." }
    }
    var chosen by remember { mutableStateOf<String?>(null) }; var color by remember { mutableStateOf(t.optString("color").takeIf { it.length == 8 && !it.endsWith("00") } ?: "") }
    var picking by remember { mutableStateOf(false) }; var clearing by remember { mutableStateOf(false) }; var said by remember { mutableStateOf("") }
    val f = list?.firstOrNull { it.optString("filament") == (chosen ?: t.optString("filament")) }
    DeskDialog("${tr("AMS Materials Setting")}: $name, ${p.name}", close, {
        said = if (tagged) { close(); "" } else Bambu.order(p, "slot", JSONObject().put("slot", id).put("filament", f?.optString("filament").orEmpty()).put("setting", f?.optString("setting").orEmpty()).put("type", f?.optString("type").orEmpty())
            .put("min", f?.optInt("min") ?: 0).put("max", f?.optInt("max") ?: 0).put("color", color).put("no", f?.optString("no").orEmpty()))
        if (said.isEmpty()) close()
    }, tr(if (tagged) "Close" else "Confirm"), if (tagged) null else tr("Close")) {
        @Composable fun Line(label: String, content: @Composable RowScope.() -> Unit) = Row(Modifier.fillMaxWidth(), Arrangement.spacedBy(10.dp), Alignment.CenterVertically) { Text(label, Modifier.width(150.dp), style = deskText(14)); content() }
        Line(tr("Filament")) {
            val all = list
            if (tagged) Text(f?.optString("name") ?: "Bambu ${t.optString("type")}", style = deskText(14, FontWeight.Bold))
            else if (all == null) Text(failed.ifEmpty { "Reading the filaments…" }, style = deskText(14, color = c.textDim))
            else DeskChoice(all.map { it.optString("name") }, all.indexOf(f), Modifier.weight(1f), all.isNotEmpty(), if (all.isEmpty()) "No filament for this printer and nozzle" else if (f == null) t.optString("type").ifEmpty { " " } else null) { chosen = all[it].optString("filament"); said = "" }
        }
        Line(tr("Color")) {
            Box(Modifier.size(34.dp).clip(CircleShape).background(rgba(color)).border(1.dp, c.border, CircleShape).clickable(enabled = !tagged) { picking = true })
            if (!tagged) PanelButton(if (color.isEmpty()) "Choose" else "Change") { picking = true }
        }
        Line(tr("Nozzle\nTemperature")) {
            val lo = if (tagged || f == null) t.optInt("temp_min") else f.optInt("min"); val hi = if (tagged || f == null) t.optInt("temp_max") else f.optInt("max")
            Text(if (hi > 0) "$lo – $hi °C" else "–", style = deskText(14))
        }
        if (tagged) Text("The printer reads this spool's tag itself, so it cannot be set.", style = deskText(14, color = c.textDim))
        else {
            if (s.optBoolean("nozzle_flows") && mine != null && mine.optString("flow").isEmpty()) Text(tr("The nozzle flow is not set. Please set the nozzle flow rate before editing the filament.\n'Device -> Print parts'"), style = deskText(14, color = OrcaColors.warning))
            f?.optString("no")?.takeIf { it.isNotEmpty() }?.let { Text(it, style = deskText(14, FontWeight.Bold, OrcaColors.warning)) }
            f?.optJSONArray("warn")?.let { w -> for (i in 0 until w.length()) Text(w.getString(i), style = deskText(14, color = OrcaColors.warning)) }
            PanelButton(tr("Reset")) { clearing = true }
        }
        if (said.isNotEmpty()) Text(tr(said), style = deskText(14, FontWeight.Bold, OrcaColors.warning))
    }
    if (picking) ColorPickerDialog(if (color.isEmpty()) null else rgba(color), { picking = false }) { hex -> color = hex.removePrefix("#").uppercase() + "FF"; picking = false; said = "" }
    if (clearing) DeskDialog("$name, ${p.name}", { clearing = false }, { clearing = false; said = Bambu.order(p, "slot_clear", JSONObject().put("slot", id)); if (said.isEmpty()) close() }, tr("Reset"), tr("Cancel")) {
        Text(tr("Are you sure you want to clear the filament information?"), style = deskText(14))
    }
}

/** The desktop's windows about the printer, one button each. */
@OptIn(ExperimentalLayoutApi::class)
@Composable
internal fun PrinterWindows(profile: String, p: SavedPrinter, s: JSONObject) {
    var open by remember(p) { mutableStateOf("") }; val options = s.optJSONArray("options").all()
    FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
        PanelButton(tr("Printer Parts")) { open = "parts" }
        if (options.any { !it.optBoolean("safety") }) PanelButton(tr("Print Options")) { open = "options" }
        if (options.any { it.optBoolean("safety") }) PanelButton(tr("Safety Options")) { open = "safety" }
        PanelButton(tr("Storage")) { open = "storage" }
        PanelButton(tr("Firmware")) { open = "firmware" }
    }
    val close = { open = "" }
    when (open) { "parts" -> PartsDialog(p, s, close); "options", "safety" -> OptionsDialog(p, options.filter { it.optBoolean("safety") == (open == "safety") }, tr(if (open == "safety") "Safety Options" else "Print Options"), close); "storage" -> StorageDialog(p, s, close); "firmware" -> FirmwareDialog(profile, p, s, close) }
}

@Composable
private fun Fact(label: String, value: String) = Row(Modifier.fillMaxWidth(), Arrangement.spacedBy(10.dp)) { Text(label, Modifier.width(150.dp), style = deskText(14, color = desk().textDim)); Text(value, style = deskText(14)) }

/** PrinterPartsDialog: the nozzles as the printer reports them. They are chosen on the printer, on the desktop too. */
@Composable
private fun PartsDialog(p: SavedPrinter, s: JSONObject, close: () -> Unit) = DeskDialog("${tr("Printer Parts")}: ${p.name}", close, close, tr("Close"), null) {
    val nozzles = s.optJSONArray("nozzles").all().sortedByDescending { it.optInt("id") }; var said by remember { mutableStateOf("") }; val reading = s.optBoolean("nozzle_reading")
    if (nozzles.isEmpty()) Text("The printer does not say which nozzle it has.", style = deskText(14))
    for (n in nozzles) {
        Text(tr(if (nozzles.size < 2) "Nozzle" else if (n.optInt("id") == 1) "Left Nozzle" else "Right Nozzle"), style = deskText(14, FontWeight.Bold))
        Fact(tr("Type"), tr(n.optString("type").ifEmpty { "Unknown" })); Fact(tr("Diameter"), n.optDouble("diameter").let { if (it > 0) "$it mm" else "–" }); if (s.optBoolean("nozzle_flows")) Fact(tr("Flow"), tr(n.optString("flow").ifEmpty { "Unknown" }))
    }
    Text(tr("Please change the nozzle settings on the printer."), style = deskText(14, color = desk().textDim))
    if (s.optBoolean("refreshes_nozzles")) PanelButton(tr(if (reading) "Refreshing" else "Refresh"), enabled = !reading) { said = Bambu.order(p, "nozzles") }
    if (said.isNotEmpty()) Text(said, style = deskText(14, FontWeight.Bold, OrcaColors.warning))
}

/** PrintOptionsDialog and SafetyOptionsDialog: the switches this printer has. They show what the printer says, so one that was pressed waits for its answer. */
@Composable
private fun OptionsDialog(p: SavedPrinter, options: List<JSONObject>, title: String, close: () -> Unit) {
    class Change(val option: JSONObject, val on: Boolean, val choice: Int)
    var said by remember { mutableStateOf("") }; var pressed by remember { mutableStateOf<JSONObject?>(null) }; var question by remember { mutableStateOf<Change?>(null) }; val c = desk()
    fun send(x: Change) { said = Bambu.order(p, "option", JSONObject().put("id", x.option.optString("id")).put("on", x.on).put("choice", x.choice)); if (said.isEmpty()) pressed = x.option }
    fun ask(x: Change) { val o = x.option; if (o.has("ask") && (if (o.has("ask_choice")) x.choice == o.optInt("ask_choice") else x.on && !o.optBoolean("on"))) question = x else send(x) }
    val waits = pressed?.let { w -> options.firstOrNull { it.optString("id") == w.optString("id") }?.toString() == w.toString() } == true
    LaunchedEffect(pressed) { if (pressed != null) { delay(3000); pressed = null } }
    DeskDialog("$title: ${p.name}", close, close, tr("Close"), null) {
        Column(Modifier.heightIn(max = 520.dp).verticalScroll(rememberScrollState()), Arrangement.spacedBy(10.dp)) {
            for (o in options) key(o.optString("id")) {
                val id = o.optString("id"); val on = o.optBoolean("on"); val free = !o.has("locked") && !(waits && pressed?.optString("id") == id); val choices = o.optJSONArray("choices")?.let { a -> List(a.length()) { tr(a.getString(it)) } }; val choice = o.optInt("choice", -1)
                if (o === options.firstOrNull { it.optString("id") in WATCHES }) { Text(tr("AI Detections"), style = deskText(14, FontWeight.Bold)); Text(tr("Printer will send assistant message or pause printing if any of the following problem is detected."), style = deskText(12, color = c.textDim)) }
                Row(Modifier.fillMaxWidth(), Arrangement.spacedBy(6.dp), Alignment.CenterVertically) {
                    if (o.optBoolean("plain")) Spacer(Modifier.width(36.dp)) else DeskCheck(on, free) { ask(Change(o, it, choice)) }
                    Text(tr(o.optString("name")), Modifier.weight(1f), style = deskText(14))
                    if (choices != null) DeskChoice(choices, choice, Modifier.width(190.dp), free && on, if (choice < 0) " " else null) { ask(Change(o, true, it)) }
                }
                val hint = listOf(o.optString("choice_name"), o.optString("hint")).filter { it.isNotEmpty() }.joinToString(" ") { tr(it) }
                if (hint.isNotEmpty()) Text(hint, Modifier.padding(start = 42.dp), style = deskText(12, color = c.textDim))
                if (!o.optBoolean("known")) Text("The printer does not say how this is set.", Modifier.padding(start = 42.dp), style = deskText(12, color = c.textDim))
                if (o.has("locked")) Text(tr(o.optString("locked")), Modifier.padding(start = 42.dp), style = deskText(12, color = OrcaColors.warning))
            }
        }
        if (said.isNotEmpty()) Text(said, style = deskText(14, FontWeight.Bold, OrcaColors.warning))
    }
    question?.let { q -> DeskDialog("${tr(q.option.optString("name"))}: ${p.name}", { question = null }, { question = null; send(q) }, tr("Confirm"), tr("Cancel")) { Text(tr(q.option.optString("ask")), style = deskText(14)) } }
}
private val WATCHES = setOf("spaghetti", "pileup", "clump", "airprint")

/** What the printer says of its storage. Its files are another matter: the desktop reads them through Bambu's network plug-in (MediaFilePanel, PrinterFileSystem). */
@Composable
private fun StorageDialog(p: SavedPrinter, s: JSONObject, close: () -> Unit) = DeskDialog("${tr("Storage")}: ${p.name}", close, close, tr("Close"), null) {
    Text(when (s.optInt("storage", -1)) { 0 -> tr("No Storage"); 1 -> "The storage is in the printer and works."; 2 -> tr("Storage Abnormal"); 3 -> "The storage can only be read."; else -> "The printer does not say." }, style = deskText(14, FontWeight.Bold))
    s.optJSONObject("film_room")?.let { r -> for ((where, name) in listOf("internal" to "Time-lapses, inside", "external" to "Time-lapses, card")) r.optJSONArray(where)?.let { a -> Fact(name, "${size(a.optDouble(0))} free" + if (a.optDouble(1) > 0) " of ${size(a.optDouble(1))}" else "") } }
    Text("The files on it cannot be listed or deleted here: the desktop does that through Bambu's own network plug-in, which does not exist for this headset. Use the printer's screen.", style = deskText(14, color = desk().textDim))
}
private fun size(kb: Double) = if (kb < 0) "–" else if (kb >= 1048576) "%.1f GB".format(kb / 1048576) else "%.0f MB".format(kb / 1024)

/** UpgradePanel's list of versions. Nothing is updated from here. */
@Composable
private fun FirmwareDialog(profile: String, p: SavedPrinter, s: JSONObject, close: () -> Unit) = DeskDialog("${tr("Firmware")}: ${p.name}", close, close, tr("Close"), null) {
    val modules = s.optJSONArray("modules").all(); if (modules.isEmpty()) Text("The printer does not say which versions it runs.", style = deskText(14))
    for (m in modules) {
        val name = m.optString("name"); val n = (name.substringAfter('/', "").toIntOrNull() ?: 0)
        Fact(m.optString("product").ifEmpty { when { name == "ota" -> profile; name == "ahb" -> "AMS HUB"; name.startsWith("n3f") -> "AMS 2 PRO-${n + 1}"; name.startsWith("n3s") -> "AMS HT-${n - 127}"; else -> "AMS-${n + 1}" } },
            m.optString("version").ifEmpty { "–" } + (if (m.optBoolean("beta")) " (${tr("Beta version")})" else "") + m.optString("new").let { if (it.isEmpty()) "" else " -> $it" })
    }
    Text("Updates are made on the printer's screen, not here.", style = deskText(14, color = desk().textDim))
}
