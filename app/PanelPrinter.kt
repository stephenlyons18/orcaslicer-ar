package org.orcaport.mobile.ar

import android.content.Context
import android.net.wifi.WifiManager
import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import android.util.Base64
import android.util.Log
import androidx.annotation.Keep
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.text.input.VisualTransformation
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.json.JSONArray
import org.json.JSONObject
import org.orcaport.mobile.AppState
import org.orcaport.mobile.MainTab
import org.orcaport.mobile.engine.jobj
import org.orcaport.mobile.prepare.DeskDialog
import org.orcaport.mobile.prepare.PanelButton
import org.orcaport.mobile.ui.*
import java.io.File
import java.net.DatagramPacket
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.MulticastSocket
import java.security.KeyStore
import javax.crypto.Cipher
import javax.crypto.KeyGenerator
import javax.crypto.SecretKey
import javax.crypto.spec.GCMParameterSpec

/** native/printer/jni.cpp: the client of a Bambu printer on the local network. What it says arrives on its own thread. */
object Bambu {
    fun interface Progress { @Keep fun at(part: Double): Boolean }                      // false: stop
    @JvmStatic external fun probe(host: String, roots: ByteArray): ByteArray
    @JvmStatic external fun connect(host: String, serial: String, code: String, pins: Array<String>)
    @JvmStatic external fun disconnect()
    @JvmStatic external fun upload(host: String, serial: String, code: String, pins: Array<String>, file: String, name: ByteArray, progress: Progress): ByteArray

    /** A start, pause, resume or stop, or only the check of a start: what the printer last said decides (bambu_commands.h). Empty: done, else why not. */
    @JvmStatic private external fun order(serial: String, what: ByteArray): ByteArray
    fun order(p: SavedPrinter, act: String, job: JSONObject = JSONObject()): String = JSONObject(String(order(p.serial, JSONObject(job.toString()).put("act", act).toString().toByteArray()))).optString("text")

    enum class State { Off, Connecting, Connected, Waiting, Failed }
    var state by mutableStateOf(State.Off); private set
    var problem by mutableStateOf(""); private set
    var status by mutableStateOf<JSONObject?>(null); private set

    @Keep @JvmStatic fun onState(s: Int, error: ByteArray) {
        Log.i("orca-ar", "printer ${State.entries[s]}")            // never its address, number or code
        state = State.entries[s]; problem = JSONObject(String(error)).optString("text"); if (state != State.Connected) status = null      // never an old state as if it were now
    }
    @Keep @JvmStatic fun onReport(json: ByteArray) { if (status == null) Log.i("orca-ar", "printer reports"); status = JSONObject(String(json)) }
}

/** A printer the user connected to. The access code is not in here: see [PrinterStore.code]. */
class SavedPrinter(val serial: String, val host: String, val name: String, val pins: List<String>)

/** One printer for each printer profile. The access codes are encrypted with a key that never leaves the headset's key store. */
class PrinterStore(ctx: Context) {
    private val prefs = ctx.getSharedPreferences("bambu", Context.MODE_PRIVATE)

    fun get(profile: String): SavedPrinter? = prefs.getString("printer:$profile", null)?.let { JSONObject(it) }?.let { o ->
        SavedPrinter(o.getString("serial"), o.getString("host"), o.getString("name"), o.getJSONArray("pins").let { a -> List(a.length()) { a.getString(it) } })
    }
    fun put(profile: String, p: SavedPrinter, code: String) {
        val c = Cipher.getInstance("AES/GCM/NoPadding").apply { init(Cipher.ENCRYPT_MODE, key()) }
        val sealed = c.iv + c.doFinal(code.toByteArray())
        prefs.edit().putString("printer:$profile", JSONObject().put("serial", p.serial).put("host", p.host).put("name", p.name).put("pins", JSONArray(p.pins)).toString())
            .putString("code:$profile", Base64.encodeToString(sealed, Base64.NO_WRAP)).apply()
    }
    /** null: there is none, or the key is gone (then it has to be typed again) */
    fun code(profile: String): String? = runCatching {
        val b = Base64.decode(prefs.getString("code:$profile", null) ?: return null, Base64.NO_WRAP)
        String(Cipher.getInstance("AES/GCM/NoPadding").apply { init(Cipher.DECRYPT_MODE, key(), GCMParameterSpec(128, b, 0, 12)) }.doFinal(b, 12, b.size - 12))
    }.getOrNull()
    fun forget(profile: String) = prefs.edit().remove("printer:$profile").remove("code:$profile").apply()

    private fun key(): SecretKey {
        val ks = KeyStore.getInstance("AndroidKeyStore").apply { load(null) }
        (ks.getKey(ALIAS, null) as? SecretKey)?.let { return it }
        return KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, "AndroidKeyStore").apply {
            init(KeyGenParameterSpec.Builder(ALIAS, KeyProperties.PURPOSE_ENCRYPT or KeyProperties.PURPOSE_DECRYPT)
                .setBlockModes(KeyProperties.BLOCK_MODE_GCM).setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE).setKeySize(256).build())
        }.generateKey()
    }
    private companion object { const val ALIAS = "orca-ar-printers" }
}

/** Sending the sliced plate: it is stored on the printer, nothing is printed. */
object Sending {
    var asked by mutableStateOf<Job?>(null)                 // waits for the user's yes
    var running by mutableStateOf<Job?>(null); private set
    var part by mutableFloatStateOf(0f); private set
    var said by mutableStateOf(""); private set
    @Volatile var stop = false; private set
    class Job(val plate: Int, val name: String)

    /** The print button. The plate is asked for again when it is sent: only a slice of the plate as it is then goes out. */
    fun ask(app: AppState) {
        val plate = app.project.optInt("current_plate"); said = ""; app.tab = MainTab.Device
        app.call("slice.gcode_name", jobj("plate" to plate)) { asked = Job(plate, (it as? String ?: "plate.gcode").removeSuffix(".gcode") + ".gcode.3mf") }
    }
    fun cancel() { stop = true }
    /** The file's name on the printer, or null: [said] tells why */
    suspend fun send(app: AppState, ctx: Context, p: SavedPrinter, code: String, job: Job): String? {
        if (running != null) { said = "Another plate is being sent. ${job.name} was not sent."; return null }
        var stored: String? = null
        running = job; part = 0f; said = ""; if (!Printing.busy) stop = false; val dir = File(ctx.cacheDir, "send"); val f = File(dir, "plate.gcode.3mf")
        said = try {
            withContext(Dispatchers.IO) { dir.deleteRecursively(); dir.mkdirs() }
            app.engine.call("project.export_sliced", jobj("path" to f.path, "plate" to job.plate))
            val r = withContext(Dispatchers.IO) { JSONObject(String(Bambu.upload(p.host, p.serial, code, p.pins.toTypedArray(), f.path, job.name.toByteArray()) { part = it.toFloat(); !stop })) }
            Log.i("orca-ar", "sending ended: ${r.optInt("why")}")
            if (r.optInt("why") == 0) stored = r.optString("name")
            if (r.optInt("why") == 0) "${r.optString("name")} is on ${p.name}. Start it on the printer's screen." else r.optString("text")
        } catch (e: Exception) { e.message ?: "It could not be sent." } finally { running = null; withContext(Dispatchers.IO + kotlinx.coroutines.NonCancellable) { dir.deleteRecursively() } }
        return stored
    }
    fun tell(text: String) { said = text }
    fun fresh() { stop = false }
}

private class Heard(val host: String, val serial: String, val name: String)

/** Printers in LAN mode announce themselves on UDP port 2021 every few seconds. */
private suspend fun listen(ctx: Context, found: (Heard) -> Unit) = withContext(Dispatchers.IO) {
    val lock = (ctx.applicationContext.getSystemService(Context.WIFI_SERVICE) as WifiManager).createMulticastLock("orca-ar").apply { setReferenceCounted(false) }
    runCatching {
        lock.acquire()
        MulticastSocket(null).use { s ->
            s.reuseAddress = true; s.soTimeout = 500; s.bind(InetSocketAddress(2021)); val b = ByteArray(2048)
            runCatching { @Suppress("DEPRECATION") s.joinGroup(InetAddress.getByName("239.255.255.250")) }      // some send to this group, some to everybody
            while (isActive) {
                val p = DatagramPacket(b, b.size); try { s.receive(p) } catch (e: java.net.SocketTimeoutException) { continue }
                val head = String(b, 0, p.length).lines().mapNotNull { l -> l.indexOf(':').takeIf { it > 0 }?.let { l.take(it).trim().lowercase() to l.substring(it + 1).trim() } }.toMap()
                if ("bambulab" !in (head["nt"] ?: "")) continue
                val serial = head["usn"].orEmpty()
                withContext(Dispatchers.Main) { found(Heard(p.address.hostAddress ?: return@withContext, serial, head["devname.bambu.com"] ?: serial)) }
            }
        }
    }
    runCatching { lock.release() }
}

/** The Device tab for a Bambu printer: connecting to it in the local network, and what it is doing. */
@Composable
fun PrinterPanel(app: AppState, profile: String) {
    val ctx = androidx.compose.ui.platform.LocalContext.current; val store = remember { PrinterStore(ctx) }
    var saved by remember(profile) { mutableStateOf(store.get(profile)) }; var again by remember { mutableIntStateOf(0) }; var edit by remember(profile) { mutableStateOf(false) }
    val p = saved
    // connected while its profile is chosen, also with another tab open (AppState outlives this screen)
    LaunchedEffect(profile, saved, again) {
        val code = p?.let { store.code(profile) }
        withContext(Dispatchers.IO) { if (p != null && code != null) Bambu.connect(p.host, p.serial, code, p.pins.toTypedArray()) else Bambu.disconnect() }
    }
    Box(Modifier.fillMaxSize().background(desk().header).padding(24.dp).verticalScroll(rememberScrollState()), Alignment.TopCenter) {
        Column(Modifier.width(720.dp).background(desk().panel, RoundedCornerShape(6.dp)).padding(20.dp), Arrangement.spacedBy(14.dp)) {
            if (p == null || edit || store.code(profile) == null) Connect(profile, p) { q, code -> store.put(profile, q, code); saved = q; edit = false; again++ }
            else Connected(p, { again++ }, { edit = true }) { store.forget(profile); saved = null }
            if (p != null && !edit) PrintControls(p)
            Sending.running?.let { j ->
                Text("Sending ${j.name}", style = deskText(14, FontWeight.Bold))
                LinearProgressIndicator(progress = { Sending.part }, Modifier.fillMaxWidth(), color = OrcaColors.accent); PanelButton("Cancel") { Sending.cancel() }
            }
            if (Printing.busy && Sending.running == null && !Printing.given) PanelButton("Cancel") { Sending.cancel() }
            if (Sending.said.isNotEmpty()) Text(Sending.said, style = deskText(14))
            if ((Sending.asked != null || Printing.asked != null) && p == null) Text("Connect to your printer first, then send the plate.", style = deskText(14, color = OrcaColors.warning))
        }
    }
    Printing.asked?.let { a -> if (p != null) PrintDialog(app, p, profile, a) { store.code(profile) } }
    val job = Sending.asked
    if (job != null && p != null) DeskDialog("Send to ${p.name}?", { Sending.asked = null }, {
        Sending.asked = null; val code = store.code(profile)
        if (code == null) Sending.tell("The access code is not known any more. Connect to ${p.name} again.")
        else if (Printing.busy) Sending.tell("A print is being started. ${job.name} was not sent.")
        else app.scope.launch { Sending.send(app, ctx, p, code, job) }
    }, "Send", "Cancel") { Text("Plate ${job.plate + 1} is stored on the printer as ${job.name}. Nothing is printed.", style = deskText(14)) }
}

@Composable
private fun Connect(profile: String, old: SavedPrinter?, done: (SavedPrinter, String) -> Unit) {
    val ctx = androidx.compose.ui.platform.LocalContext.current; val scope = rememberCoroutineScope(); val c = desk()
    var host by remember { mutableStateOf(old?.host ?: "") }; var code by remember { mutableStateOf("") }; var show by remember { mutableStateOf(false) }
    var busy by remember { mutableStateOf(false) }; var problem by remember { mutableStateOf("") }; var who by remember { mutableStateOf<JSONObject?>(null) }; var sure by remember(who) { mutableStateOf(false) }
    val heard = remember { mutableStateListOf<Heard>() }
    LaunchedEffect(Unit) { listen(ctx) { h -> if (heard.none { it.serial == h.serial && it.host == h.host }) { heard.removeAll { it.serial == h.serial }; heard += h } } }
    Text("Connect to your $profile", style = deskText(18, FontWeight.Bold))
    Text("On the printer's screen, turn on LAN Only mode and Developer mode. Its IP address and access code are shown there.", style = deskText(14, color = c.textDim))
    for (h in heard) Row(Modifier.fillMaxWidth().border(1.dp, if (h.host == host) OrcaColors.accent else c.border, RoundedCornerShape(4.dp)).clickable { host = h.host; who = null }.padding(12.dp), Arrangement.spacedBy(12.dp)) {
        Text(h.name, Modifier.weight(1f), style = deskText(14, FontWeight.Bold)); Text(h.host, style = deskText(14, color = c.textDim))
    }
    Field("IP address", host, numbers = true) { host = it.trim(); who = null; problem = "" }
    val w = who
    if (w == null) PanelButton(if (busy) "Looking…" else "Look for it", primary = true, enabled = host.isNotBlank() && !busy) {
        busy = true; problem = ""
        scope.launch {
            val at = host
            val r = withContext(Dispatchers.IO) { JSONObject(String(Bambu.probe(at, File(ctx.filesDir, "resources/cert/printer.cer").takeIf { it.isFile }?.readBytes() ?: ByteArray(0)))) }
            busy = false; if (host != at) return@launch; if (r.optInt("why") != 0) problem = r.optString("text") else who = r
        }
    } else {
        // the code goes only to a printer the user has seen the number of
        Text("Serial number ${w.optString("serial")}", style = deskText(16, FontWeight.Bold))
        Text(if (w.optBoolean("genuine")) "Bambu Lab confirms this number. Is it the one on your printer's screen?" else "Nobody confirms this number. Go on only if it is the one on your printer's screen.",
            style = deskText(14, color = if (w.optBoolean("genuine")) c.textDim else OrcaColors.warning))
        val model = w.optString("model")
        if (model.isNotEmpty() && model != profile) Text("This number belongs to a $model, not to a $profile. Choose the printer's own profile first: a plate sliced for another printer can damage it.", style = deskText(14, FontWeight.Bold, OrcaColors.warning))
        if (model.isEmpty()) Row(horizontalArrangement = Arrangement.spacedBy(10.dp), verticalAlignment = Alignment.CenterVertically) {
            DeskCheck(sure) { sure = it }; Text("This app does not know which model this number belongs to. It is a $profile", style = deskText(14, FontWeight.Bold, OrcaColors.warning))
        }
        Field("Access code", code, hidden = !show) { code = it.trim() }
        Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
            PanelButton("It is my printer: connect", primary = true, enabled = code.isNotEmpty() && (if (model.isEmpty()) sure else model == profile)) {
                val serial = w.optString("serial"); val pins = w.getJSONArray("pins").let { a -> List(a.length()) { a.getString(it) } }
                done(SavedPrinter(serial, host, heard.firstOrNull { it.serial == serial }?.name ?: profile, pins), code)
            }
            PanelButton(if (show) "Hide the code" else "Show the code") { show = !show }
            PanelButton("Another printer") { who = null; code = "" }
        }
    }
    if (problem.isNotEmpty()) Text(problem, style = deskText(14, color = OrcaColors.warning))
}

@Composable
private fun Connected(p: SavedPrinter, retry: () -> Unit, change: () -> Unit, forget: () -> Unit) {
    val c = desk(); var asking by remember { mutableStateOf(false) }; val s = Bambu.status
    Row(Modifier.fillMaxWidth(), Arrangement.spacedBy(12.dp), Alignment.CenterVertically) {
        Text(p.name, Modifier.weight(1f), style = deskText(18, FontWeight.Bold))
        PanelButton("Forget this printer") { asking = true }
    }
    Text(when (Bambu.state) {
        Bambu.State.Connected -> "Connected"
        Bambu.State.Connecting -> "Connecting to ${p.host}…"
        Bambu.State.Waiting -> "The connection is lost; trying again. ${Bambu.problem}"
        Bambu.State.Failed -> Bambu.problem
        Bambu.State.Off -> "Not connected"
    }, style = deskText(14, color = if (Bambu.state == Bambu.State.Connected || Bambu.state == Bambu.State.Connecting) c.textDim else OrcaColors.warning))
    if (Bambu.state != Bambu.State.Connected) Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
        if (Bambu.state == Bambu.State.Failed || Bambu.state == Bambu.State.Off) PanelButton("Try again", primary = true, onClick = retry)
        PanelButton("Change address or code", onClick = change)
    }
    if (s != null && s.optString("state").isNotEmpty()) {
        val job = s.optString("job")
        Text(when (s.optString("state")) { "RUNNING" -> "Printing"; "PAUSE" -> "Paused"; "FINISH" -> "Finished"; "FAILED" -> "Stopped"; "PREPARE" -> "Preparing"; "SLICING" -> "Slicing"; "IDLE" -> "Ready"; else -> s.optString("state") }
            + if (job.isEmpty()) "" else ": $job", style = deskText(16, FontWeight.Bold))
        if (s.optString("state") in setOf("RUNNING", "PAUSE", "PREPARE") && s.has("percent")) {
            LinearProgressIndicator(progress = { (s.optDouble("percent") / 100).toFloat().coerceIn(0f, 1f) }, Modifier.fillMaxWidth(), color = OrcaColors.accent)
            Text(listOfNotNull("${s.optInt("percent")} %", if (s.has("layer") && s.optInt("layers") > 0) "layer ${s.optInt("layer")} of ${s.optInt("layers")}" else null,
                if (s.has("minutes_left")) s.optInt("minutes_left").let { if (it >= 60) "${it / 60} h ${it % 60} min left" else "$it min left" } else null).joinToString("   "), style = deskText(14))
        }
        fun heat(now: String, want: String) = if (!s.has(now)) null else "${s.optDouble(now).toInt()} °C" + if (s.optDouble(want, 0.0) > 0) " of ${s.optDouble(want).toInt()}" else ""
        Row(horizontalArrangement = Arrangement.spacedBy(28.dp)) {
            for ((label, value) in listOf("Nozzle" to heat("nozzle", "nozzle_target"), "Bed" to heat("bed", "bed_target"), "Chamber" to heat("chamber", ""), "Firmware" to s.optString("firmware").ifEmpty { null }))
                if (value != null) Column { Text(label, style = deskText(12, color = c.textDim)); Text(value, style = deskText(14)) }
        }
        val trays = s.optJSONArray("trays") ?: JSONArray()
        if (trays.length() > 0 || s.has("spool")) Row(horizontalArrangement = Arrangement.spacedBy(16.dp)) {
            for (t in List(trays.length()) { trays.getJSONObject(it) } + listOfNotNull(s.optJSONObject("spool")?.takeIf { it.optString("type").isNotEmpty() }))
                Row(Modifier.border(if (t.optInt("id") == s.optInt("tray_now", 255)) 2.dp else 1.dp, if (t.optInt("id") == s.optInt("tray_now", 255)) OrcaColors.accent else c.border, RoundedCornerShape(4.dp)).padding(8.dp), Arrangement.spacedBy(8.dp), Alignment.CenterVertically) {
                    Box(Modifier.size(18.dp).background(rgba(t.optString("color")), CircleShape).border(1.dp, c.border, CircleShape))
                    Text(t.optString("type").ifEmpty { "empty" }, style = deskText(13))
                }
        }
        val hms = s.optJSONArray("hms") ?: JSONArray()
        for (i in 0 until hms.length()) Text("The printer reports ${hms.getString(i)}: see its screen", style = deskText(14, color = OrcaColors.warning))
    }
    if (asking) DeskDialog("Forget ${p.name}?", { asking = false }, { asking = false; forget() }, "Forget", "Cancel") { Text("Its address and access code are removed from this headset.", style = deskText(14)) }
}

/** RRGGBBAA, as the printer writes it */
internal fun rgba(s: String): Color = s.toLongOrNull(16)?.takeIf { s.length == 8 }?.let { Color(((it shr 8) or 0xFF000000L).toInt()) } ?: Color.Transparent

@Composable
private fun Field(label: String, value: String, hidden: Boolean = false, numbers: Boolean = false, change: (String) -> Unit) {
    val c = desk()
    Row(Modifier.fillMaxWidth(), Arrangement.spacedBy(12.dp), Alignment.CenterVertically) {
        Text(label, Modifier.width(120.dp), style = deskText(14))
        BasicTextField(value, change, Modifier.width(320.dp).border(1.dp, c.border, RoundedCornerShape(4.dp)).padding(10.dp), singleLine = true, textStyle = deskText(14).copy(color = c.text),
            keyboardOptions = KeyboardOptions(autoCorrectEnabled = false, keyboardType = if (numbers) KeyboardType.Decimal else KeyboardType.Password),
            cursorBrush = SolidColor(OrcaColors.accent), visualTransformation = if (hidden) PasswordVisualTransformation() else VisualTransformation.None)
    }
}
