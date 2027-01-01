package org.orcaport.mobile.ar

import android.content.Context
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import org.json.JSONArray
import org.json.JSONObject
import org.orcaport.mobile.prepare.DeskDialog
import org.orcaport.mobile.ui.*
import org.xmlpull.v1.XmlPullParser
import java.io.File
import java.util.zip.ZipFile

/** The objects of the plate that is being printed, read from the printed file itself: only its numbers mean something to the printer.
 *  [picture]: the plate from above, each object in the colour of its number (Metadata/pick_N.png), as the desktop's Skip Objects uses it. */
internal class PrintedPlate(val job: String, val objects: List<Part>, val picture: Bitmap?) {
    class Part(val id: Int, val name: String)

    companion object {
        /** The plate, or why not. Reads the file from the printer's storage; blocks. */
        fun read(ctx: Context, p: SavedPrinter, code: String): Pair<PrintedPlate?, String> {
            val f = File(ctx.cacheDir, "printed.3mf")
            try {
                val r = JSONObject(String(Bambu.printed(p.host, p.serial, code, p.pins.toTypedArray(), f.path))); r.optString("text").takeIf { it.isNotEmpty() }?.let { return null to it }
                return ZipFile(f).use { zip -> of(zip, r.optString("job"), r.optInt("plate")) }
            } catch (e: Exception) { return null to "The printed file cannot be read." } finally { f.delete() }
        }

        private fun of(zip: ZipFile, job: String, told: Int): Pair<PrintedPlate?, String> {
            val entry = zip.getEntry("Metadata/slice_info.config") ?: return null to "The printed file does not list its objects."
            val x = android.util.Xml.newPullParser(); val plates = mutableMapOf<Int, MutableList<Part>>(); val labelled = mutableSetOf<Int>(); var index = 0; var parts = mutableListOf<Part>(); var labels = false
            zip.getInputStream(entry).use { input ->
                x.setInput(input, null)
                while (x.next() != XmlPullParser.END_DOCUMENT) when {
                    x.eventType == XmlPullParser.START_TAG && x.name == "plate" -> { index = 0; parts = mutableListOf(); labels = false }
                    x.eventType == XmlPullParser.START_TAG && x.name == "metadata" -> when (x.getAttributeValue(null, "key")) {
                        "index" -> index = x.getAttributeValue(null, "value")?.toIntOrNull() ?: 0
                        "label_object_enabled" -> labels = x.getAttributeValue(null, "value") == "true"
                    }
                    x.eventType == XmlPullParser.START_TAG && x.name == "object" -> x.getAttributeValue(null, "identify_id")?.toIntOrNull()?.let { parts += Part(it, x.getAttributeValue(null, "name").orEmpty()) }
                    x.eventType == XmlPullParser.END_TAG && x.name == "plate" -> { plates[index] = parts; if (labels) labelled += index }
                }
            }
            val plate = if (plates.size == 1) plates.keys.first() else told                     // several plates in one file: only if the printer says which
            val found = plates[plate] ?: return null to "The printer does not say which plate of the file it prints."
            if (plate !in labelled || found.isEmpty()) return null to "This print was sliced without object labels: nothing can be left out. (Process, Others: \"Label objects\")"
            val picture = zip.getEntry("Metadata/pick_$plate.png")?.let { e -> zip.getInputStream(e).use { BitmapFactory.decodeStream(it, null, BitmapFactory.Options().apply { inScaled = false; inPremultiplied = false }) } }
            return PrintedPlate(job, found, picture) to ""
        }
    }

    private val pixels = picture?.let { b -> IntArray(b.width * b.height).also { b.getPixels(it, 0, b.width, 0, 0, b.width, b.height) } }
    private fun number(c: Int) = if (c ushr 24 == 0) 0 else (c shr 16 and 0xFF) or (c and 0xFF00) or (c and 0xFF shl 16)     // red is the lowest byte
    fun at(x: Float, y: Float): Int { val b = picture ?: return 0; return number(pixels!![(y * b.height).toInt().coerceIn(0, b.height - 1) * b.width + (x * b.width).toInt().coerceIn(0, b.width - 1)]) }
    fun painted(color: (Int) -> Int): Bitmap? = picture?.let { b ->
        val known = objects.associate { it.id to color(it.id) }; Bitmap.createBitmap(IntArray(pixels!!.size) { known[number(pixels[it])] ?: 0 }, b.width, b.height, Bitmap.Config.ARGB_8888)
    }
}

/** "Skip Objects", as on the desktop: chosen in the picture or the list. What is left out cannot be brought back, so it asks, with the printer's and the objects' names. */
@Composable
internal fun SkipDialog(p: SavedPrinter, code: () -> String?, done: () -> Unit) {
    val ctx = androidx.compose.ui.platform.LocalContext.current; val c = desk(); var plate by remember { mutableStateOf<PrintedPlate?>(null) }; var said by remember { mutableStateOf("Reading the printed file from the printer…") }
    val chosen = remember { mutableStateListOf<Int>() }; var sure by remember { mutableStateOf(false) }
    LaunchedEffect(Unit) { val k = code() ?: return@LaunchedEffect run { said = "The access code is missing: connect to the printer again." }; val (got, why) = withContext(Dispatchers.IO) { PrintedPlate.read(ctx, p, k) }; plate = got; said = why }
    val gone = Bambu.status?.optJSONArray("skipped").let { a -> List(a?.length() ?: 0) { a!!.getInt(it) } }; val now = plate; val out = chosen.filter { it !in gone }
    fun label(i: Int) = now!!.objects[i].name.ifEmpty { "Object" } + if (now.objects.count { it.name == now.objects[i].name } > 1) " (${now.objects.take(i + 1).count { it.name == now.objects[i].name }})" else ""
    fun toggle(id: Int) { if (id !in gone && now!!.objects.any { it.id == id }) { if (!chosen.remove(id)) chosen += id; said = "" } }
    if (sure && now != null) return DeskDialog("Skip ${if (out.size == 1) "1 object" else "${out.size} objects"} on ${p.name}?", { sure = false }, {
        val why = Bambu.order(p, "skip", JSONObject().put("job", now.job).put("objects", JSONArray(now.objects.map { it.id })).put("skip", JSONArray(out))); sure = false
        if (why.isEmpty()) done() else said = why
    }, "Skip", "Cancel") {
        Text(now.objects.indices.filter { now.objects[it].id in out }.joinToString(", ") { label(it) }, style = deskText(14, FontWeight.Bold))
        Text("${now.job}: the printer goes on without ${if (out.size == 1) "it" else "them"}. This cannot be undone.", style = deskText(14))
    }
    DeskDialog("Skip Objects", done, { if (now == null || out.isEmpty()) said = said.ifEmpty { "Choose an object first." } else sure = true }, "Skip…", "Cancel") {
        if (now != null) {
            val shown = remember(now, out, gone) { now.painted { if (it in gone) 0xFF707070.toInt() else if (it in out) 0xFFE0532F.toInt() else 0xFF009688.toInt() }?.asImageBitmap() }
            if (shown != null) Image(shown, "The plate from above", Modifier.width(300.dp).aspectRatio(shown.width.toFloat() / shown.height).align(Alignment.CenterHorizontally).background(c.header, RoundedCornerShape(4.dp)).clip(RoundedCornerShape(4.dp))
                .pointerInput(now) { detectTapGestures { toggle(now.at(it.x / size.width, it.y / size.height)) } })
            Column(Modifier.heightIn(max = 220.dp).verticalScroll(rememberScrollState()), Arrangement.spacedBy(8.dp)) {
                now.objects.forEachIndexed { i, o ->
                    val off = o.id in gone
                    Row(Modifier.fillMaxWidth().clickable(enabled = !off) { toggle(o.id) }, Arrangement.spacedBy(10.dp), Alignment.CenterVertically) {
                        DeskCheck(off || o.id in out) { toggle(o.id) }; Text(label(i) + if (off) ": skipped" else "", style = deskText(14, color = if (off) c.textDim else c.text))
                    }
                }
            }
        }
        if (said.isNotEmpty()) Text(said, style = deskText(14, color = if (now == null) c.text else OrcaColors.warning))
    }
}
