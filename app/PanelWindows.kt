package org.orcaport.mobile.ar

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.ScrollState
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialogDefaults
import androidx.compose.material3.LocalContentColor
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.ProvideTextStyle
import androidx.compose.material3.Surface
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Shape
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.Layout
import androidx.compose.ui.layout.boundsInRoot
import androidx.compose.ui.layout.onGloballyPositioned
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.unit.*
import androidx.compose.ui.window.DialogProperties
import androidx.compose.ui.window.PopupPositionProvider
import androidx.compose.ui.window.PopupProperties
import org.orcaport.mobile.ui.desk

/*
 * Dialogs, menus and popups on the headset's floating panel. The panel shows one Android window; a real dialog or menu
 * would be a window of its own, which Android refuses there (a crash) and which hands and controllers could not touch.
 * So these draw into the panel, over the screen that opened them. Same names and parameters as the Compose ones, which
 * they are outside AR (no PanelWindowHost around them); patches/0006 points the app's imports here.
 */

private class PanelWindow { var locals by mutableStateOf<CompositionLocalContext?>(null); var content by mutableStateOf<@Composable () -> Unit>({}) }
private val LocalPanelWindows = staticCompositionLocalOf<MutableList<PanelWindow>?> { null }

/** Around the whole screen: where its windows are drawn, the latest on top. */
@Composable
fun PanelWindowHost(content: @Composable () -> Unit) {
    val open = remember { mutableStateListOf<PanelWindow>() }
    CompositionLocalProvider(LocalPanelWindows provides open) {
        Box(Modifier.fillMaxSize()) {
            content()
            for (w in open) key(w) { w.locals?.let { CompositionLocalProvider(it) { w.content() } } }
        }
    }
}

@Composable
private fun InPanel(host: MutableList<PanelWindow>, content: @Composable () -> Unit) {
    val w = remember { PanelWindow() }
    val locals = currentCompositionLocalContext                     // the opener's theme, density, text style
    SideEffect { w.locals = locals; w.content = content }
    DisposableEffect(host) { host += w; onDispose { host -= w } }
}

@Composable
fun Dialog(onDismissRequest: () -> Unit, properties: DialogProperties = DialogProperties(), content: @Composable () -> Unit) {
    val host = LocalPanelWindows.current
    if (host == null) { androidx.compose.ui.window.Dialog(onDismissRequest, properties, content); return }
    val dismiss by rememberUpdatedState(onDismissRequest)
    InPanel(host) {
        if (properties.dismissOnBackPress) BackHandler { dismiss() }
        val outside = properties.dismissOnClickOutside
        Box(Modifier.fillMaxSize().background(Color.Black.copy(alpha = 0.45f)).pointerInput(outside) { detectTapGestures { if (outside) dismiss() } },
            contentAlignment = Alignment.Center) {
            Box(Modifier.roomTool("dialog").pointerInput(Unit) { detectTapGestures { } }.then(if (properties.usePlatformDefaultWidth) Modifier.widthIn(max = 560.dp) else Modifier)) { content() }
        }
    }
}

@Composable
fun AlertDialog(onDismissRequest: () -> Unit, confirmButton: @Composable () -> Unit, modifier: Modifier = Modifier, dismissButton: (@Composable () -> Unit)? = null,
                icon: (@Composable () -> Unit)? = null, title: (@Composable () -> Unit)? = null, text: (@Composable () -> Unit)? = null,
                shape: Shape = RoundedCornerShape(6.dp), containerColor: Color = desk().panel, properties: DialogProperties = DialogProperties()) {
    if (LocalPanelWindows.current == null) {
        androidx.compose.material3.AlertDialog(onDismissRequest, confirmButton, modifier, dismissButton, icon, title, text, shape, containerColor, properties = properties); return
    }
    Dialog(onDismissRequest, properties) {
        Surface(modifier.widthIn(280.dp, 560.dp).padding(vertical = 24.dp), shape = shape, color = containerColor, tonalElevation = AlertDialogDefaults.TonalElevation) {
            Column(Modifier.padding(24.dp)) {
                icon?.let { Box(Modifier.padding(bottom = 16.dp).align(Alignment.CenterHorizontally)) { it() } }
                title?.let { Box(Modifier.padding(bottom = 16.dp)) { Styled(AlertDialogDefaults.titleContentColor, MaterialTheme.typography.headlineSmall, it) } }
                text?.let { Box(Modifier.weight(1f, fill = false).padding(bottom = 24.dp)) { Styled(AlertDialogDefaults.textContentColor, MaterialTheme.typography.bodyMedium, it) } }
                Row(Modifier.align(Alignment.End), Arrangement.spacedBy(8.dp)) { dismissButton?.invoke(); confirmButton() }
            }
        }
    }
}

@Composable
private fun Styled(color: Color, style: androidx.compose.ui.text.TextStyle, content: @Composable () -> Unit) =
    CompositionLocalProvider(LocalContentColor provides color) { ProvideTextStyle(style, content) }

@Composable
fun Popup(popupPositionProvider: PopupPositionProvider, onDismissRequest: (() -> Unit)? = null, properties: PopupProperties = PopupProperties(), content: @Composable () -> Unit) {
    val host = LocalPanelWindows.current
    if (host == null) { androidx.compose.ui.window.Popup(popupPositionProvider, onDismissRequest, properties, content); return }
    val dismiss by rememberUpdatedState(onDismissRequest)
    val place by rememberUpdatedState(popupPositionProvider)
    var anchor by remember { mutableStateOf<IntRect?>(null) }
    // an empty place in the opener's layout, as Compose's own popup has: its parent is what the popup hangs on
    Layout({}, Modifier.onGloballyPositioned { c -> c.parentLayoutCoordinates?.boundsInRoot()?.let { anchor = IntRect(it.left.toInt(), it.top.toInt(), it.right.toInt(), it.bottom.toInt()) } }) { _, _ -> layout(0, 0) {} }
    InPanel(host) {
        val at = anchor ?: return@InPanel
        if (onDismissRequest != null && properties.dismissOnBackPress) BackHandler { dismiss?.invoke() }
        val catches = onDismissRequest != null || properties.focusable     // else what is beside it stays usable
        Layout({ Box(if (catches) Modifier.pointerInput(Unit) { detectTapGestures { } } else Modifier) { content() } },
            Modifier.fillMaxSize().then(if (catches) Modifier.pointerInput(Unit) { detectTapGestures { dismiss?.invoke() } } else Modifier)) { m, c ->
            val p = m.first().measure(c.copy(minWidth = 0, minHeight = 0)); val size = IntSize(c.maxWidth, c.maxHeight)
            val o = place.calculatePosition(at, size, layoutDirection, IntSize(p.width, p.height))
            layout(size.width, size.height) { p.place(o.x.coerceIn(0, maxOf(0, size.width - p.width)), o.y.coerceIn(0, maxOf(0, size.height - p.height))) }
        }
    }
}

@Composable
fun Popup(alignment: Alignment = Alignment.TopStart, offset: IntOffset = IntOffset.Zero, onDismissRequest: (() -> Unit)? = null, properties: PopupProperties = PopupProperties(), content: @Composable () -> Unit) {
    if (LocalPanelWindows.current == null) { androidx.compose.ui.window.Popup(alignment, offset, onDismissRequest, properties, content); return }
    Popup(remember(alignment, offset) { object : PopupPositionProvider {
        override fun calculatePosition(anchorBounds: IntRect, windowSize: IntSize, layoutDirection: LayoutDirection, popupContentSize: IntSize) =
            anchorBounds.topLeft + alignment.align(IntSize.Zero, anchorBounds.size, layoutDirection) - alignment.align(IntSize.Zero, popupContentSize, layoutDirection) +
                IntOffset(if (layoutDirection == LayoutDirection.Ltr) offset.x else -offset.x, offset.y)
    } }, onDismissRequest, properties, content)
}

@Composable
fun DropdownMenu(expanded: Boolean, onDismissRequest: () -> Unit, modifier: Modifier = Modifier, offset: DpOffset = DpOffset.Zero, scrollState: ScrollState = rememberScrollState(),
                 content: @Composable ColumnScope.() -> Unit) {
    if (LocalPanelWindows.current == null) { androidx.compose.material3.DropdownMenu(expanded, onDismissRequest, modifier, offset, scrollState, content = content); return }
    if (!expanded) return
    val density = LocalDensity.current
    Popup(remember(offset, density) { object : PopupPositionProvider {
        // under its button, else above it, where there is more room; never off the panel (Popup keeps it on)
        override fun calculatePosition(anchorBounds: IntRect, windowSize: IntSize, layoutDirection: LayoutDirection, popupContentSize: IntSize): IntOffset {
            val dx = with(density) { offset.x.roundToPx() }; val dy = with(density) { offset.y.roundToPx() }
            val x = if (anchorBounds.left + dx + popupContentSize.width <= windowSize.width) anchorBounds.left + dx else anchorBounds.right - dx - popupContentSize.width
            val under = anchorBounds.bottom + dy; val above = anchorBounds.top - dy - popupContentSize.height
            return IntOffset(x, if (under + popupContentSize.height <= windowSize.height || (above < 0 && windowSize.height - under >= anchorBounds.top)) under else above)
        }
    } }, onDismissRequest, PopupProperties(focusable = true)) {
        Surface(shape = MaterialTheme.shapes.extraSmall, color = MaterialTheme.colorScheme.surface, tonalElevation = 3.dp, shadowElevation = 6.dp) {
            Column(modifier.padding(vertical = 8.dp).width(IntrinsicSize.Max).verticalScroll(scrollState), content = content)
        }
    }
}

/** Where the toolbar's buttons, the open tool's options and a question are on the panel (px): the headset shows them once more at the plate, within reach. */
object RoomTools {
    var report: ((FloatArray, String) -> Unit)? = null             // x y w h of each, and its name on a line of its own
    private val at = linkedMapOf<String, androidx.compose.ui.geometry.Rect>(); private var asked = false
    private val main = android.os.Handler(android.os.Looper.getMainLooper())
    internal fun put(name: String, r: androidx.compose.ui.geometry.Rect?) {
        if (report == null || at[name] == r) return
        if (r == null) at.remove(name) else at[name] = r
        if (!asked) { asked = true; main.post { asked = false; report?.invoke(at.values.flatMap { listOf(it.left, it.top, it.width, it.height) }.toFloatArray(), at.keys.joinToString("\n")) } }
    }
}

@Composable
fun Modifier.roomTool(name: String): Modifier {
    DisposableEffect(name) { onDispose { RoomTools.put(name, null) } }
    return onGloballyPositioned { RoomTools.put(name, it.boundsInRoot().takeIf { b -> b.width > 0 && b.height > 0 }) }
}
