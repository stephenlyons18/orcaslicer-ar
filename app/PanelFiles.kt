package org.orcaport.mobile.ar

import android.app.Activity
import android.content.ActivityNotFoundException
import android.content.ClipData
import android.content.Context
import android.content.Intent
import android.net.Uri
import android.provider.DocumentsContract
import android.provider.DocumentsContract.Document
import android.text.format.DateFormat
import android.text.format.Formatter
import android.util.Log
import android.widget.Toast
import androidx.activity.ComponentActivity
import androidx.activity.result.ActivityResultLauncher
import androidx.activity.result.ActivityResultRegistry
import androidx.activity.result.ActivityResultRegistryOwner
import androidx.activity.result.contract.ActivityResultContract
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.material3.Text
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.DialogProperties
import androidx.core.app.ActivityOptionsCompat
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import org.orcaport.mobile.DataFolderProvider
import org.orcaport.mobile.prepare.PanelButton
import org.orcaport.mobile.ui.*
import java.io.File
import java.io.IOException
import java.util.Date

/** The "Models" folder of this app, which a computer reaches over USB; a place for files that needs nobody's permission.
 *  In Android/media: what a computer copies into Android/data belongs to somebody else, and the app may not read it. */
class ModelsProvider : DataFolderProvider() {
    override val base: File get() = folder(context!!)
    override val title get() = "OrcaSlicer AR models"
    override val summary get() = "Models"

    companion object { @Suppress("DEPRECATION") fun folder(c: Context) = File(c.externalMediaDirs.firstOrNull() ?: c.filesDir, "Models").apply { mkdirs() } }
}

/**
 * Choosing files on the headset, inside the app's window. Android's own file window is another app: it takes the wearer out of
 * the room, and on some headsets never gives an answer to an immersive app. It is needed once, to allow a folder; after that
 * the folder is listed here. The app's screens ask for files as on a phone; this answers in the system's place.
 */
class PanelFiles(private val activity: ComponentActivity) : ActivityResultRegistryOwner {
    private enum class Kind { One, Many, Save, Folder }
    private class Ask(val code: Int, val kind: Kind, val name: String, val system: () -> Unit)
    private class Entry(val uri: Uri, val id: String, val name: String, val dir: Boolean, val size: Long, val time: Long)

    private var ask by mutableStateOf<Ask?>(null)
    private var asked = 0
    init { ModelsProvider.folder(activity) }        // there from the start: made by a computer it would not be ours to read
    private val own: Uri = DocumentsContract.buildTreeDocumentUri(activity.packageName + ".models", "root")

    override val activityResultRegistry: ActivityResultRegistry = object : ActivityResultRegistry() {
        override fun <I, O> onLaunch(requestCode: Int, contract: ActivityResultContract<I, O>, input: I, options: ActivityOptionsCompat?) {
            val system = { inSystem(contract, input) { dispatchResult(requestCode, it) } }
            val kind = when (contract) {
                is ActivityResultContracts.OpenMultipleDocuments -> Kind.Many
                is ActivityResultContracts.OpenDocument -> Kind.One
                is ActivityResultContracts.CreateDocument -> Kind.Save
                is ActivityResultContracts.OpenDocumentTree -> Kind.Folder
                else -> return system()
            }
            ask = Ask(requestCode, kind, if (kind == Kind.Save) input as String else "", system)
            Log.i(TAG, "file window: $kind")
        }
    }

    /** the same question to another app, as a phone would ask it */
    private fun <I, O> inSystem(contract: ActivityResultContract<I, O>, input: I, then: (O) -> Unit) {
        var l: ActivityResultLauncher<I>? = null
        l = activity.activityResultRegistry.register("panel-files-${asked++}", contract) { l?.unregister(); then(it) }
        try { l.launch(input) } catch (e: ActivityNotFoundException) {
            l.unregister(); Toast.makeText(activity, "This headset has no file window of its own.", Toast.LENGTH_LONG).show(); then(contract.parseResult(Activity.RESULT_CANCELED, null))
        }
    }

    private fun answer(uris: List<Uri>) {
        val a = ask ?: return; ask = null
        val i = Intent()
        if (a.kind == Kind.Many && uris.isNotEmpty()) i.clipData = ClipData(null, arrayOf("*/*"), ClipData.Item(uris[0])).apply { for (u in uris.drop(1)) addItem(ClipData.Item(u)) }
        else i.data = uris.firstOrNull()
        Log.i(TAG, "file window: ${uris.size} chosen")
        activityResultRegistry.dispatchResult(a.code, if (uris.isEmpty()) Activity.RESULT_CANCELED else Activity.RESULT_OK, i)
    }

    private fun allowed(): List<Uri> = listOf(own) + activity.contentResolver.persistedUriPermissions.filter { it.isReadPermission && DocumentsContract.isTreeUri(it.uri) }.map { it.uri }
    private fun label(tree: Uri) = if (tree == own) "Models (this app)" else DocumentsContract.getTreeDocumentId(tree).substringAfterLast(':').ifEmpty { "Storage" }

    private fun list(tree: Uri, id: String): List<Entry> {
        val all = mutableListOf<Entry>()
        activity.contentResolver.query(DocumentsContract.buildChildDocumentsUriUsingTree(tree, id), arrayOf(Document.COLUMN_DOCUMENT_ID, Document.COLUMN_DISPLAY_NAME,
            Document.COLUMN_MIME_TYPE, Document.COLUMN_SIZE, Document.COLUMN_LAST_MODIFIED), null, null, null).let { it ?: throw IOException("no access") }.use { c ->
            while (c.moveToNext()) all += Entry(DocumentsContract.buildDocumentUriUsingTree(tree, c.getString(0)), c.getString(0), c.getString(1) ?: continue,
                c.getString(2) == Document.MIME_TYPE_DIR, if (c.isNull(3)) 0 else c.getLong(3), if (c.isNull(4)) 0 else c.getLong(4))
        }
        return all.sortedWith(compareBy<Entry> { !it.dir }.thenBy { if (it.dir) it.name.lowercase() else "" }.thenByDescending { it.time })       // folders, then the newest file
    }

    /** Beside the app's main screen, in the PanelWindowHost. */
    @Composable
    fun Window() {
        val a = ask ?: return
        key(a) { Chooser(a) }
    }

    @Composable
    private fun Chooser(a: Ask) {
        var places by remember { mutableStateOf(allowed()) }
        var tree by remember { mutableStateOf(last.takeIf { it in places } ?: own) }
        val way = remember(tree) { mutableStateListOf(DocumentsContract.getTreeDocumentId(tree) to label(tree)) }
        var entries by remember { mutableStateOf<List<Entry>?>(null) }; var problem by remember { mutableStateOf<String?>(null) }
        val chosen = remember(tree) { mutableStateListOf<Uri>() }
        var name by remember { mutableStateOf(a.name) }; var replace by remember { mutableStateOf<Entry?>(null) }
        val here = way.last().first
        LaunchedEffect(tree, here) {
            entries = null; problem = null; last = tree
            withContext(Dispatchers.IO) { runCatching { list(tree, here) } }.onSuccess { entries = it }.onFailure { entries = emptyList(); problem = "This folder cannot be read: ${it.message}" }
        }
        fun save(onto: Entry?) {
            val u = runCatching { onto?.uri ?: DocumentsContract.createDocument(activity.contentResolver, DocumentsContract.buildDocumentUriUsingTree(tree, here), "application/octet-stream", name.trim().replace('/', '_')) }
            u.getOrNull()?.let { answer(listOf(it)) } ?: run { problem = "The file cannot be saved here: ${u.exceptionOrNull()?.message ?: "refused"}" }
        }
        val c = desk()
        Dialog({ answer(emptyList()) }, DialogProperties(usePlatformDefaultWidth = false)) {
            Column(Modifier.width(900.dp).height(600.dp).background(c.panel, RoundedCornerShape(6.dp)).padding(20.dp), Arrangement.spacedBy(12.dp)) {
                Text(when (a.kind) { Kind.Save -> "Save as"; Kind.Folder -> "Choose a folder"; Kind.Many -> "Open files"; Kind.One -> "Open a file" }, style = deskText(18, FontWeight.Bold))
                Row(Modifier.weight(1f), Arrangement.spacedBy(16.dp)) {
                    Column(Modifier.width(230.dp), Arrangement.spacedBy(6.dp)) {
                        for (p in places) Line(label(p), p == tree) { tree = p }
                        Line("+ Allow a folder of the headset…", false) {
                            inSystem(ActivityResultContracts.OpenDocumentTree(), null) { u ->
                                if (u != null) runCatching { activity.contentResolver.takePersistableUriPermission(u, Intent.FLAG_GRANT_READ_URI_PERMISSION or Intent.FLAG_GRANT_WRITE_URI_PERMISSION) }
                                places = allowed(); if (u != null && u in places) tree = u
                            }
                        }
                        if (a.kind != Kind.Folder) Line("Use the headset's file window…", false) { ask = null; a.system() }
                        Spacer(Modifier.weight(1f))
                        Text("Folders are allowed in the headset's own file window, once. Android does not give the whole Download folder: make a folder inside it.", style = deskText(12, color = c.textDim))
                    }
                    Column(Modifier.weight(1f).fillMaxHeight().border(1.dp, c.border, RoundedCornerShape(4.dp)).padding(8.dp)) {
                        Row(verticalAlignment = Alignment.CenterVertically) {
                            for ((i, w) in way.withIndex()) {
                                if (i > 0) Text("›", Modifier.padding(horizontal = 4.dp), style = deskText(14, color = c.textDim))
                                Text(w.second, Modifier.clickable(enabled = i < way.size - 1) { while (way.size > i + 1) way.removeAt(way.size - 1) }.padding(6.dp), style = deskText(14, FontWeight.Bold), maxLines = 1)
                            }
                        }
                        problem?.let { Text(it, Modifier.padding(8.dp), style = deskText(13, color = OrcaColors.warning)) }
                        val list = entries
                        if (list == null) Text("Loading…", Modifier.padding(8.dp), style = deskText(13, color = c.textDim))
                        else if (list.isEmpty() && problem == null) Text(if (tree == own) "Nothing here yet. From a computer, over USB, copy models into\nAndroid/media/${activity.packageName}/Models" else "This folder is empty.", Modifier.padding(8.dp), style = deskText(13, color = c.textDim))
                        else LazyColumn(Modifier.weight(1f)) {
                            items(list.orEmpty(), { it.id }) { e ->
                                val on = e.uri in chosen
                                Row(Modifier.fillMaxWidth().heightIn(min = 44.dp).background(if (on) c.header else c.panel).clickable(enabled = e.dir || a.kind != Kind.Folder) {
                                    if (e.dir) { chosen.clear(); way += e.id to e.name }
                                    else when (a.kind) { Kind.One -> answer(listOf(e.uri)); Kind.Many -> if (on) chosen -= e.uri else chosen += e.uri; Kind.Save -> name = e.name; Kind.Folder -> {} }
                                }.padding(horizontal = 8.dp), Arrangement.spacedBy(10.dp), Alignment.CenterVertically) {
                                    if (a.kind == Kind.Many && !e.dir) DeskCheck(on) { if (on) chosen -= e.uri else chosen += e.uri }
                                    Text(if (e.dir) e.name + "/" else e.name, Modifier.weight(1f), style = deskText(14, if (e.dir) FontWeight.Bold else FontWeight.Normal), maxLines = 1, overflow = TextOverflow.Ellipsis)
                                    if (!e.dir) Text(Formatter.formatShortFileSize(activity, e.size), style = deskText(12, color = c.textDim))
                                    if (e.time > 0) Text(DateFormat.getMediumDateFormat(activity).format(Date(e.time)), style = deskText(12, color = c.textDim))
                                }
                            }
                        }
                    }
                }
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                    if (a.kind == Kind.Save) { Text("Name", style = deskText(14)); BasicTextField(name, { name = it }, Modifier.width(420.dp).border(1.dp, c.border, RoundedCornerShape(4.dp)).padding(10.dp), singleLine = true, textStyle = deskText(14), cursorBrush = SolidColor(c.accent)) }
                    Spacer(Modifier.weight(1f))
                    PanelButton("Cancel") { answer(emptyList()) }
                    when (a.kind) {
                        Kind.Save -> PanelButton("Save", primary = true, enabled = name.isNotBlank() && entries != null) { val old = entries?.firstOrNull { !it.dir && it.name == name.trim() }; if (old != null) replace = old else save(null) }
                        Kind.Many -> PanelButton(if (chosen.size > 1) "Open ${chosen.size} files" else "Open", primary = true, enabled = chosen.isNotEmpty()) { answer(chosen.toList()) }
                        // Android allows whole folders only, not the ones inside them
                        Kind.Folder -> PanelButton("Use ${label(tree)}", primary = true) { answer(listOf(tree)) }
                        Kind.One -> {}
                    }
                }
            }
        }
        replace?.let { old ->
            org.orcaport.mobile.prepare.DeskDialog("Replace the file?", { replace = null }, { replace = null; save(old) }, "Replace", "Cancel") { Text("${old.name} exists already.", style = deskText(14)) }
        }
    }

    @Composable
    private fun Line(text: String, on: Boolean, onClick: () -> Unit) =
        Text(text, Modifier.fillMaxWidth().background(if (on) desk().header else desk().panel, RoundedCornerShape(4.dp)).clickable(onClick = onClick).padding(10.dp), style = deskText(14), maxLines = 2)

    private companion object { const val TAG = "orca-ar"; var last: Uri? = null }
}
