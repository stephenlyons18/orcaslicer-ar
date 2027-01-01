package org.orcaport.mobile.ar

import android.content.Intent
import android.net.Uri
import android.util.Log
import androidx.compose.foundation.layout.*
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import org.json.JSONObject
import org.orcaport.mobile.prepare.PanelButton
import org.orcaport.mobile.ui.*
import java.io.File

/**
 * What the printer's codes mean (the desktop's HMSQuery): resources/hms/hms_<language>_<series>.json, the series being the first three
 * characters of the serial number. OrcaSlicer brings some series only, and the desktop asks Bambu's server for the others. This app asks
 * nobody by itself: for those, the text counts if every series that has the code says the same, and Bambu's page opens on request.
 */
internal class Warnings(private val folder: File, private val language: String) {
    class Meaning(val text: String, val own: Boolean)          // own: from the files of this printer's series
    private val files = HashMap<String, Map<String, String>>()

    /** kind: "device_hms" (16 digits) or "device_error" (8). null: not known. */
    fun find(kind: String, code: String, series: String): Meaning? {
        for (l in listOf(language, "en").distinct()) {
            val all = folder.list { _, n -> n.startsWith("hms_${l}_") && n.endsWith(".json") }.orEmpty().map { it.removePrefix("hms_${l}_").removeSuffix(".json") }
            if (series in all) { texts(l, series, kind)[code]?.let { return Meaning(it, true) }; continue }
            val said = all.mapNotNull { texts(l, it, kind)[code] }.distinctBy { it.trim().trimEnd('.').lowercase() }
            if (said.size == 1) return Meaning(said[0], false)
        }
        return null
    }

    private fun texts(l: String, series: String, kind: String) = files.getOrPut("$l $series $kind") {
        val a = runCatching { JSONObject(File(folder, "hms_${l}_$series.json").readText()).getJSONObject("data").getJSONObject(kind).getJSONArray(l) }
            .onFailure { Log.w("orca-ar", "warning texts $l $series: $it") }.getOrNull() ?: return@getOrPut emptyMap()
        buildMap { for (i in 0 until a.length()) a.optJSONObject(i)?.let { e -> val t = e.optString("intro"); if (t.isNotBlank()) put(e.optString("ecode").uppercase(), t) } }
    }
}

/** The printer's warnings and the error it stopped with, each with its code and Bambu's page about it. */
@Composable
internal fun PrinterWarnings(p: SavedPrinter, s: JSONObject) {
    val ctx = LocalContext.current; val c = desk(); val lang = Tr.language.ifEmpty { "en" }
    val known = remember(lang) { Warnings(File(ctx.filesDir, "resources/hms"), lang) }
    val hms = s.optJSONArray("hms"); val error = s.optLong("error")
    val codes = List(hms?.length() ?: 0) { "device_hms" to hms!!.getString(it) } + if (error > 0) listOf("device_error" to "%08X".format(error).chunked(4).joinToString("-")) else emptyList()
    val found by produceState(emptyMap<String, Warnings.Meaning?>(), codes, known) {
        value = withContext(Dispatchers.IO) { codes.associate { (kind, code) -> code to known.find(kind, code.replace("-", ""), p.serial.take(3)) } }
    }
    var problem by remember(codes) { mutableStateOf("") }
    for ((kind, code) in codes) Column(Modifier.fillMaxWidth(), Arrangement.spacedBy(4.dp)) {
        val m = found[code]
        Text(m?.text ?: "The printer reports a code this app has no text for. Its screen says more.", style = deskText(14, color = OrcaColors.warning))
        Row(horizontalArrangement = Arrangement.spacedBy(10.dp), verticalAlignment = androidx.compose.ui.Alignment.CenterVertically) {
            Text(code + if (m != null && !m.own) " (the text of other Bambu printers)" else "", Modifier.weight(1f), style = deskText(13, color = c.textDim))
            if (kind == "device_hms") PanelButton("Bambu's page") {
                // the code only: neither the printer nor its serial number is named
                runCatching { ctx.startActivity(Intent(Intent.ACTION_VIEW, Uri.parse("https://e.bambulab.com/index.php?e=${code.replace("-", "")}&s=$kind&lang=$lang")).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)) }
                    .onFailure { problem = "This headset has no browser that opens it."; Log.w("orca-ar", "no browser: $it") }
            }
        }
    }
    if (problem.isNotEmpty()) Text(problem, style = deskText(14, color = OrcaColors.warning))
}
