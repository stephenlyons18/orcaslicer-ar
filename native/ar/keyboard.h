// The keyboard that stands in front of the window while something there takes text: the same on every headset, for a ray and
// for fingertips. This file knows its keys and draws them; the app sends what they type (ArActivity.onKey).
#pragma once
#include "../xr/canvas.h"
#include <string>
#include <vector>

namespace ar {

class Keyboard {
public:
    enum Layout { Hidden, Text, Number };
    enum Code { Type, Back, Enter, Left, Right, Clear, Hide, Shift, Symbols, Letters };   // as in ArActivity.onKey, up to Hide
    struct Key { float x, y, w; std::string label; Code code = Type; };                   // in key widths from the top left

    void show(Layout l) { layout_ = l; shift_ = false; page_ = 0; build(); }
    Layout layout() const { return layout_; }
    float width() const { return layout_ == Number ? 0.33f : 0.62f; }                     // metres
    float height() const { return width() * rows_ / columns_; }

    /** The key at a place on it (0..1 from the top left), or -1. */
    int at(float u, float v) const {
        const float x = u * columns_, y = v * rows_;
        for (int i = 0; i < (int)keys_.size(); ++i) { const Key& k = keys_[i]; if (x >= k.x && x < k.x + k.w && y >= k.y && y < k.y + 1) return i; }
        return -1;
    }
    const Key& key(int i) const { return keys_[i]; }
    /** Pressed: true when it types something (its text, or a code up to Hide). The others change the keyboard itself. */
    bool press(int i, std::string* text, Code* code) {
        if (i < 0 || i >= (int)keys_.size()) return false;
        const Key k = keys_[i]; *code = k.code; *text = k.code == Type ? (k.label == "SPACE" ? " " : k.label) : "";
        if (k.code == Shift) { shift_ = !shift_; build(); return false; }
        if (k.code == Symbols) { page_ = 1 - page_; shift_ = false; build(); return false; }
        if (k.code == Letters) { show(Text); return false; }
        if (k.code == Type && shift_ && page_ == 0) { shift_ = false; build(); }                   // for one letter
        return true;
    }
    bool repeats(int i) const { return i >= 0 && i < (int)keys_.size() && (keys_[i].code == Back || keys_[i].code == Left || keys_[i].code == Right); }

    /** Its picture. lit: the keys under the rays or fingers; down: those pressed. */
    oxr::Canvas draw(const int lit[2], const bool down[2]) const {
        const int K = 88; oxr::Canvas c((int)(columns_ * K), (int)(rows_ * K)); c.rect(0, 0, c.w, c.h, 24, 27, 31, 22);
        for (int i = 0; i < (int)keys_.size(); ++i) {
            const Key& k = keys_[i]; const bool on = lit[0] == i || lit[1] == i, held = (lit[0] == i && down[0]) || (lit[1] == i && down[1]);
            const bool own = k.code != Type; const int x = (int)(k.x * K) + 4, y = (int)(k.y * K) + 4, r = (int)((k.x + k.w) * K) - 4, b = (int)((k.y + 1) * K) - 4;
            if (held || (k.code == Shift && shift_)) c.rect(x, y, r, b, 0, 150, 136, 12);
            else if (on) c.rect(x, y, r, b, 92, 102, 114, 12);
            else if (k.code == Enter) c.rect(x, y, r, b, 0, 105, 95, 12);
            else own ? c.rect(x, y, r, b, 46, 52, 60, 12) : c.rect(x, y, r, b, 62, 69, 79, 12);
            const int s = own || k.label.size() > 1 ? 2 : 3, w = oxr::Canvas::textWidth(k.label, s); c.text((x + r - w) / 2, (y + b) / 2 - 8 * s, k.label, s, 240, 243, 246);
        }
        return c;
    }

private:
    Layout layout_ = Hidden; bool shift_ = false; int page_ = 0; float columns_ = 11.5f, rows_ = 5; std::vector<Key> keys_;

    void add(float& x, float y, const std::string& label, Code code = Type, float w = 1) { keys_.push_back({x, y, w, label, code}); x += w; }
    void line(float& x, float y, const std::string& chars) {
        for (char ch : chars) add(x, y, std::string(1, shift_ && page_ == 0 && ch >= 'a' && ch <= 'z' ? (char)(ch - 32) : ch));
    }
    void build() {
        keys_.clear(); float x = 0;
        if (layout_ == Number) {
            columns_ = 5.5f; rows_ = 4;
            line(x, 0, "789"); add(x, 0, "BACK", Back, 1.25f); add(x, 0, "CLEAR", Clear, 1.25f); x = 0;
            line(x, 1, "456-"); add(x, 1, "ABC", Letters, 1.5f); x = 0;
            line(x, 2, "123%"); add(x, 2, "HIDE", Hide, 1.5f); x = 0;
            line(x, 3, "0."); add(x, 3, "<", Left, 0.75f); add(x, 3, ">", Right, 0.75f); add(x, 3, "OK", Enter, 2);
        } else if (layout_ == Text) {
            columns_ = 11.5f; rows_ = 5; const char* rows[2][3] = {{"qwertyuiop", "asdfghjkl", "zxcvbnm,.-"}, {"!@#$%^&*()", "~`+=:;\"'\\", "[]{}<>|,.?"}};
            line(x, 0, "1234567890"); add(x, 0, "BACK", Back, 1.5f); x = 0;
            line(x, 1, rows[page_][0]); add(x, 1, "CLEAR", Clear, 1.5f); x = 0.5f;
            line(x, 2, rows[page_][1]); add(x, 2, "OK", Enter, 2); x = 0;
            if (page_ == 0) add(x, 3, "SHIFT", Shift, 1.5f); else x = 1.5f;
            line(x, 3, rows[page_][2]); x = 0;
            add(x, 4, page_ ? "ABC" : "#+=", Symbols, 1.5f); add(x, 4, "<", Left); add(x, 4, ">", Right); add(x, 4, "SPACE", Type, 4); line(x, 4, "_/"); add(x, 4, "HIDE", Hide, 2);
        }
    }
};

}  // namespace ar
