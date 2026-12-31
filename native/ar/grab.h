// Grabbing an object on the build plate with one or two hands (or controllers): pinch strengths and hand positions in,
// one object transform out. No OpenXR, GL or engine here, so it runs in the host tests (tests/grab_test.cpp).
//
//   one hand   slides the object over the plate: held in the hand, or at the end of its ray
//   two hands  also scale it (apart / together) and turn it about the plate's vertical axis
//   raised     (kLiftStart) it comes off the plate: from then on it follows the hand in every direction and turns with the
//              wrist, two hands scale and turn it freely. It takes off smoothly, from where it stands
//   thumbstick of the hand that holds it: left / right turns it about the vertical, up / down makes it larger / smaller
//
// A grab ends as ONE result, so it becomes one undo step. Until a threshold is passed nothing changes at all: a pinch
// that only selects never nudges the object.
#pragma once
#include "../xr/hold.h"
#include "../xr/xmath.h"

namespace ar {
using oxr::V3; using oxr::Q; using oxr::Pose;

/** Pinch strength (0..1) to pressed / released: separate thresholds, and a new press must last a moment. */
class PinchFilter {
public:
    static constexpr float kPress = 0.8f, kRelease = 0.4f, kHold = 0.05f;   // kHold in seconds
    static constexpr float kLostGrace = 0.3f;     // s a held pinch outlives lost tracking (ObjectGrab uses the same)
    bool update(float strength, bool tracked, float dt);
    bool pressed() const { return on; }
private:
    bool on = false, armed = false; float t = 0, lost = 0;   // armed: seen released since tracking began
};

struct GrabHand {
    bool tracked = false;
    bool pinch = false;       // PinchFilter's result, or a controller's trigger
    bool onObject = false;    // pointing at (or touching) the object
    V3 bed;                   // hand position in the plate's frame: mm of the real room, Z up
    bool ray = false;         // it holds the object from a distance: `point` moves it, until a second hand joins
    V3 point;                 // where its ray meets the height it took hold at (same frame as bed)
    float slack = 0;          // mm that point may wander before anything moves (a steady hand's ray wanders more far away)
    Q rot;                    // how the hand is turned (plate frame)
    bool pole = false;        // it holds the object like at the end of a stick: `bed` and `rot` are that end's, and it is in the air
    float turn = 0, grow = 0; // the thumbstick, -1..1: turn about the vertical, larger
};

/** About `pivot` (plate frame): p' = pivot + move + Rz(yaw) * scale * (p - pivot). */
struct GrabDelta { V3 move; float yaw = 0, scale = 1; };

class ObjectGrab {
public:
    static constexpr float kMoveStart = 8.f;      // mm of hand travel in the room before anything moves
    static constexpr float kScaleStart = 0.05f;   // two hands: 5 % ...
    static constexpr float kYawStart = 0.09f;     // ... or about 5 degrees before they scale / turn
    static constexpr float kMinSpan = 40.f;       // hands closer than this (mm) cannot scale: the ratio is too jumpy
    static constexpr float kLostGrace = PinchFilter::kLostGrace;   // s without tracking before the grab ends where it was
    static constexpr float kLiftStart = 30.f;     // mm the hands rise before the object leaves the plate
    static constexpr float kTiltStart = 0.12f;    // taken in the air: about 7 degrees (or kMoveStart) before it follows
    static constexpr float kStick = 0.25f;        // a thumbstick pushed less does nothing
    static constexpr float kEase = 0.045f;        // s; takes the tremble out while it is in the air
    static constexpr float kMinScale = 0.02f, kMaxScale = 50.f;    // of one grab
    enum class Phase { Idle, Holding, Changed };  // Holding: grabbed, thresholds not passed yet
    enum class Event { None, Begin, Commit, Release };   // Release: ended with nothing changed

    /** `viewScale`: size of the plate in the room / its real size. `pivot`: the object's centre on the plate. */
    Event update(const GrabHand hands[2], V3 pivot, float viewScale, float dt);
    Phase phase() const { return ph; }
    const GrabDelta& delta() const { return cur; }
    /** Set before update(). mayLift: it can leave the plate. aloft: it hangs in the air already, when it is taken. */
    bool mayLift = false, aloft = false;
    bool lifted() const { return up; }
    /** The whole result as one transform (mm on the plate), about this pivot: delta(), then what happened in the air. */
    Pose pose(V3 pivot) const {
        const Q q = oxr::axisAngle({0, 0, 1}, cur.yaw);
        return oxr::compose(air, Pose{pivot + cur.move - oxr::rotate(q, pivot * cur.scale), q, cur.scale});
    }
    float scale() const { return cur.scale * air.scale; }
    V3 pivot() const { return piv; }
    int hands() const { return held[0] + held[1]; }
    /** Something else took the press (a handle of an open tool): forget it. */
    void cancel() { ph = Phase::Idle; held[0] = held[1] = up = false; }
private:
    Phase ph = Phase::Idle;
    GrabDelta cur, base;                 // base: the result when the hands holding it last changed
    V3 piv, start[2];
    bool held[2] = {false, false}, prev[2] = {false, false};
    bool moving = false, scaling = false, turning = false;
    bool shared = false;                 // both hands had it: from then on it follows hands, not rays
    float lost = 0, span0 = 0, scale0 = 1, ang0 = 0;
    bool up = false, loose = false, pole[2] = {false, false};      // in the air; there it follows (thresholds passed)
    Pose air, airWant, airBase, from;    // since it left the plate: shown, wanted, when the hands last changed, and their frame then (mm on the plate)
    V3 line; Q roll, last[2];            // two hands: their line, and how far it and the wrists turned the frame
    Pose frame(const GrabHand hands[2], float toBed) const;
    void lift(const GrabHand hands[2], float toBed);
    void follow(const GrabHand hands[2], float toBed, float dt);
    V3 at(const GrabHand& h) const { return h.ray && !shared ? h.point : h.bed; }
    void rebase(const GrabHand hands[2]);
    Event finish();
};
}  // namespace ar
