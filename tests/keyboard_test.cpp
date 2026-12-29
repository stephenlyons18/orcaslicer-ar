// The headset's keyboard: every key can be hit and types what it says, everything a name or a number needs can be typed.
#include "../native/ar/keyboard.h"
#include <cstdio>
#include <set>
using ar::Keyboard;

static int checks = 0, failed = 0;
#define CHECK(c, ...) do { ++checks; if (!(c)) { ++failed; std::printf("FAIL line %d: %s  ", __LINE__, #c); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static std::string press(Keyboard& k, const std::string& label, Keyboard::Code* code = nullptr) {   // at the middle of the key that says so
    for (int j = 0; j < 400; ++j) for (int i = 0; i < 400; ++i) {
        const int n = k.at((i + 0.5f) / 400, (j + 0.5f) / 400); if (n < 0 || k.key(n).label != label) continue;
        std::string t; Keyboard::Code c; const bool typed = k.press(n, &t, &c); if (code) *code = c; return typed ? t : "";
    }
    return "(no such key)";
}
static std::set<std::string> labels(const Keyboard& k) {
    std::set<std::string> all; for (int j = 0; j < 200; ++j) for (int i = 0; i < 400; ++i) { const int n = k.at((i + 0.5f) / 400, (j + 0.5f) / 200); if (n >= 0) all.insert(k.key(n).label); }
    return all;
}

int main() {
    Keyboard k; std::string t; Keyboard::Code c;
    CHECK(k.at(0.5f, 0.5f) == -1, "a hidden keyboard has no keys"); CHECK(!k.press(0, &t, &c), "nothing to press");
    k.show(Keyboard::Text); std::set<std::string> can = labels(k);
    CHECK(press(k, "a") == "a", "a"); CHECK(press(k, "SPACE") == " ", "space");
    CHECK(press(k, "SHIFT").empty(), "shift types nothing"); for (auto& l : labels(k)) can.insert(l);
    CHECK(press(k, "A") == "A", "a capital"); CHECK(press(k, "a") == "a", "only one capital");
    CHECK(press(k, "#+=").empty(), "the other page"); for (auto& l : labels(k)) can.insert(l);
    CHECK(press(k, "{") == "{", "a sign"); press(k, "ABC"); CHECK(press(k, "b") == "b", "back to the letters");
    for (char ch = 33; ch < 127; ++ch) CHECK(can.count(std::string(1, ch)), "cannot type %c", ch);
    press(k, "BACK", &c); CHECK(c == Keyboard::Back, "back"); press(k, "OK", &c); CHECK(c == Keyboard::Enter, "ok"); press(k, "HIDE", &c); CHECK(c == Keyboard::Hide, "hide");

    k.show(Keyboard::Number); can = labels(k);
    for (const char* l : {"0", "1", "2", "3", "4", "5", "6", "7", "8", "9", ".", "-", "%", "BACK", "CLEAR", "OK", "<", ">"}) CHECK(can.count(l), "no %s among the numbers", l);
    CHECK(press(k, "ABC").empty() && k.layout() == Keyboard::Text, "letters from the numbers");
    for (auto l : {Keyboard::Text, Keyboard::Number}) {
        k.show(l); CHECK(k.at(-0.01f, 0.5f) < 0 && k.at(0.5f, 1.01f) < 0 && k.at(1.01f, 0.5f) < 0, "a miss beside it types");
        const float size = k.width() / (l == Keyboard::Text ? 11.5f : 5.5f); CHECK(size > 0.05f, "a key is only %.0f mm wide", size * 1000);     // a fingertip is 15 to 20 mm
        const int lit[2] = {k.at(0.05f, 0.05f), -1}; const bool down[2] = {true, false}; const oxr::Canvas p = k.draw(lit, down); CHECK(p.w > 100 && p.h > 100 && p.px[(p.w * 20 + 20) * 4 + 1] == 150, "the pressed key is lit");
    }
    std::printf("%d checks, %d failed\n", checks, failed); return failed != 0;
}
