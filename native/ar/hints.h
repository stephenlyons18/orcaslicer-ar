// The short hints beside a hand or controller: what it could do with what it is at. Each is shown once the hand has rested there a
// moment, goes again by itself, and is not shown any more once its owner has done it a few times. No GL, no engine (tests/hints_test.cpp).
#pragma once
#include <array>
#include <string>

namespace ar {

enum class Spot { None, Window, Bar, Keys, Bed, BedHeld, BedTilted, ObjectFar, ObjectNear, ObjectHeld, ObjectPole, Handle, CutPlane, Face, Brush, Layers, Print, Count };

/** `bare`: a hand, no controller; `grip`: the controller has one; `menu`: and a button for the menu. Two lines at most. */
inline std::string hintText(Spot s, bool bare, bool grip = true, bool menu = true) {
    const std::string pinch = bare ? "Pinch" : "Trigger", hold = bare ? "Fist" : grip ? "Grip" : "Trigger";
    switch (s) {
        case Spot::Window:     return pinch + (bare ? " or touch: press" : " or tap: press");
        case Spot::Bar:        return pinch + " and move: the window comes along";
        case Spot::Bed:        return hold + ": move, turn and tilt the bed";
        case Spot::BedHeld:    return bare ? "The other fist too: larger, smaller" : (grip ? "The other grip too: larger, smaller\nStick: turn and size" : "The other trigger too: larger, smaller\nStick: turn and size");
        case Spot::BedTilted:  return hold + ": move the bed\nLAY FLAT: level again";
        case Spot::ObjectFar:  return pinch + (bare ? " and move: slide it, raise: lift it\nMiddle finger pinch: menu" : menu ? " and move: slide it, raise: lift it\nB or Y: menu" : " and move: slide it, raise: lift it");
        case Spot::ObjectNear: return bare ? "Pinch or fist: pick it up" : grip ? "Trigger or grip: pick it up" : "Trigger: pick it up";
        case Spot::ObjectHeld: return bare ? "The other hand too: larger, smaller" : "The other trigger too: larger, smaller\nStick: turn and size";
        case Spot::ObjectPole: return bare ? "" : "Stick: nearer, further, turn";
        case Spot::Handle:     return pinch + " and pull";
        case Spot::CutPlane:   return pinch + " and move: place and tilt the cut";
        case Spot::Face:       return pinch + ": this side goes on the bed";
        case Spot::Brush:      return pinch + " and draw: paint";
        case Spot::Layers:     return pinch + " and move up or down: this height";
        case Spot::Print:      return bare ? "Pinch and move up or down: layers" : "Trigger and move up or down: layers\nStick: one by one";
        default:               return "";
    }
}

class Hints {
public:
    static constexpr float kRest = 0.45f, kShow = 5.f; static constexpr int kLearned = 3;
    bool on = true;
    /** Every frame for each hand: where it is, and whether it is doing it (pressed, holding). The hint to show, or None. */
    Spot update(int hand, Spot at, bool doing, float dt) {
        H& h = hands[hand]; int& done = did[(size_t)at];
        if (at != h.at) { h = {}; h.at = at; }
        if (at == Spot::None || at == Spot::Count) return Spot::None;
        const bool held = at == Spot::BedHeld || at == Spot::ObjectHeld || at == Spot::ObjectPole;    // (these are about what comes next: seen often enough is learned)
        if (!held && doing && !h.doing) ++done;
        h.doing = doing; h.rest += dt;
        if (!held && doing) { h.rest = kRest + kShow; return Spot::None; }                              // it does it: nothing more to say
        if (!on || done >= kLearned || h.rest < kRest || h.rest > kRest + kShow) return Spot::None;
        if (held && !h.told) { h.told = true; if (++h.seen && ++shown[(size_t)at] > kLearned) done = kLearned; }
        return done >= kLearned ? Spot::None : at;
    }
    /** Switched on again: everything is explained again. */
    void set(bool want) { on = want; if (want) { did = {}; shown = {}; } }
private:
    struct H { Spot at = Spot::None; float rest = 0; bool doing = false, told = false; int seen = 0; } hands[2];
    std::array<int, (size_t)Spot::Count + 1> did{}, shown{};
};

}  // namespace ar
