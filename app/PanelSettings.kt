package org.orcaport.mobile.ar

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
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
            list = (app.engine.call("filaments.for_slot", jobj("model" to profile, "nozzle" to (s.optString("nozzle_diameter").toDoubleOrNull() ?: 0.0), "user" to s.optBoolean("user_presets"), "ams" to unit, "slot" to if (id < 128) id % 4 else 0,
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
