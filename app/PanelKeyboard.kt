package org.orcaport.mobile.ar

import android.text.InputType
import android.util.Log
import android.view.KeyEvent
import android.view.View
import android.view.ViewGroup
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.ExtractedTextRequest
import android.view.inputmethod.InputConnection
import android.webkit.WebView
import androidx.compose.runtime.Composable
import androidx.compose.runtime.remember
import androidx.compose.ui.ExperimentalComposeUiApi
import androidx.compose.ui.platform.InterceptPlatformTextInput
import androidx.compose.ui.platform.PlatformTextInputInterceptor
import kotlinx.coroutines.awaitCancellation

/**
 * Typing on the headset. Android's own keyboard does not come to a window on a virtual display, and not every headset has
 * one. So the keyboard is ours (native/ar/keyboard.h): it appears in front of the window while a field there takes text, and
 * what it types goes in through the field's input connection, as from any Android keyboard. All on the UI thread.
 */
class PanelKeyboard(private val show: (layout: Int) -> Unit) {
    private var to: InputConnection? = null
    private var info = EditorInfo()
    private var page: WebView? = null            // `to` belongs to this web page, not to a Compose field

    private fun open(c: InputConnection, i: EditorInfo) {
        to = c; info = i
        val kind = i.inputType and InputType.TYPE_MASK_CLASS
        show(if (kind == InputType.TYPE_CLASS_NUMBER || kind == InputType.TYPE_CLASS_PHONE) NUMBER else TEXT)
    }
    private fun close(c: InputConnection?) { if (c != null && c === to) { to = null; page = null; show(HIDDEN) } }

    @OptIn(ExperimentalComposeUiApi::class)
    @Composable
    fun Around(content: @Composable () -> Unit) {
        val catch = remember {
            PlatformTextInputInterceptor { request, _ ->
                val i = EditorInfo(); val c = request.createInputConnection(i)
                open(c, i)
                try { awaitCancellation() } finally { close(c); c.closeConnection() }
            }
        }
        InterceptPlatformTextInput(catch, content)
    }

    /** A press on the window has ended: is the field now one of a web page (the setup wizard, a printer's own page)? */
    fun afterTouch(root: View) {
        if (to != null && page == null) return
        val web = editing(root)
        if (web == null) { if (page != null) close(to); return }
        val i = EditorInfo(); val c = web.onCreateInputConnection(i) ?: return
        page = web; open(c, i)
    }
    private fun editing(v: View): WebView? {
        if (v is WebView) return if (v.isShown && v.onCheckIsTextEditor()) v else null
        if (v is ViewGroup) for (k in v.childCount - 1 downTo 0) editing(v.getChildAt(k))?.let { return it }
        return null
    }

    /** From a real keyboard: to the field that is being typed in. False: there is none. */
    fun real(e: KeyEvent): Boolean {
        val c = to ?: return false; val h = c.handler
        return if (h != null) h.post { c.sendKeyEvent(e) } else c.sendKeyEvent(e)
    }

    /** From the keyboard: Keyboard::Code and the text of a key. */
    fun key(code: Int, text: String) {
        val c = to ?: return
        val h = c.handler                         // a web page's connection has a thread of its own
        if (h != null) h.post { type(c, code, text) } else type(c, code, text)
        if (code == HIDE) show(HIDDEN)
    }
    private fun type(c: InputConnection, code: Int, text: String) {
        fun press(key: Int) { c.sendKeyEvent(KeyEvent(KeyEvent.ACTION_DOWN, key)); c.sendKeyEvent(KeyEvent(KeyEvent.ACTION_UP, key)) }
        when (code) {
            TYPE -> c.commitText(text, 1)
            // (by the connection's own means: a key press sent through it needs Android's keyboard to be the active one)
            BACK -> if (!c.getSelectedText(0).isNullOrEmpty()) c.commitText("", 1) else c.deleteSurroundingTextInCodePoints(1, 0)
            LEFT, RIGHT -> c.getExtractedText(ExtractedTextRequest(), 0)?.let { t ->
                val from = t.selectionStart; val to = t.selectionEnd
                val at = if (from != to) (if (code == LEFT) minOf(from, to) else maxOf(from, to)) else (from + if (code == LEFT) -1 else 1).coerceIn(0, t.text?.length ?: 0)
                c.setSelection(t.startOffset + at, t.startOffset + at)
            }
            CLEAR -> {
                val n = c.getExtractedText(ExtractedTextRequest(), 0)?.text?.length ?: 10000
                c.beginBatchEdit(); c.finishComposingText(); c.setSelection(0, n); c.commitText("", 1); c.endBatchEdit()
            }
            ENTER -> {
                val action = info.imeOptions and EditorInfo.IME_MASK_ACTION
                val lines = info.inputType and InputType.TYPE_TEXT_FLAG_MULTI_LINE != 0 && info.imeOptions and EditorInfo.IME_FLAG_NO_ENTER_ACTION != 0
                if (lines) c.commitText("\n", 1)
                else if (page != null) press(KeyEvent.KEYCODE_ENTER)
                else c.performEditorAction(if (action == EditorInfo.IME_ACTION_UNSPECIFIED || action == EditorInfo.IME_ACTION_NONE) EditorInfo.IME_ACTION_DONE else action)
            }
        }
        Log.i("orca-ar", "typed ${if (code == TYPE) "a character" else NAMES.getOrElse(code) { "$code" }}")      // never what: it may be a password
    }

    private companion object {
        const val HIDDEN = 0; const val TEXT = 1; const val NUMBER = 2                                            // Keyboard::Layout
        const val TYPE = 0; const val BACK = 1; const val ENTER = 2; const val LEFT = 3; const val RIGHT = 4; const val CLEAR = 5; const val HIDE = 6
        val NAMES = listOf("", "back", "enter", "left", "right", "clear", "hide")
    }
}
