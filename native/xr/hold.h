// Taking hold of the bed and of the window, and steady pointing with a bare hand. No OpenXR, GL or engine here, so it runs in
// the host tests (tests/hold_test.cpp).
//
//   the bed     moves only while a hand that closed AT it stays closed: one hand carries it, turns it, and tilts it once the wrist has
//               clearly tilted; two hands also resize it. Nearly level it is level. A closed hand that arrives, or comes back into
//               view, takes nothing.
//   the window  moves only by the bar over its top edge, held by a ray or by the hand itself
#pragma once
#include "xmath.h"

namespace oxr {

/** A fingertip (or a controller's front) touching a surface. It presses only when it was seen in front of it, went in rather than along
 *  it, and points at it: a hand that comes from behind or from the side, wipes across or reaches past presses nothing. */
class Poke {
public:
    static constexpr float kIn = 0.006f, kOut = 0.012f;      // m in front: pressed; let go again
    static constexpr float kFront = 0.012f;                  // it must have been this far in front first
    static constexpr float kFacing = 0.35f;                  // how much the finger points at the surface (cosine): up to 70 degrees aside
    bool touching = false;
    /** at: it is at the surface, `d` m in front of it (negative: behind); n: the surface's normal, towards the viewer. */
    bool update(bool at, bool free, float d, V3 tip, V3 n, V3 finger) {
        if (!at || !free) { touching = armed = false; return false; }
        if (touching) { if (d > kOut) { touching = false; armed = d > kFront; from = tip; } return touching; }
        if (d > kFront) { if (!armed || d > 0.025f) from = tip; armed = true; return false; }
        if (armed && d < kIn) {
            const V3 way = tip - from; const float in = -dot(way, n), along = len(way + n * in);
            touching = in > along * 0.6f && dot(finger, n) < -kFacing; armed = false;
        }
        return touching;
    }
private:
    bool armed = false; V3 from;
};

/** How far something's up (+Z of a model that stands upright) is from straight up, rad. */
inline float tiltOf(Q rot) { const V3 up = rotate(rot, V3{0, 0, 1}); return std::acos(std::min(1.f, std::max(-1.f, up.y))); }
/** The same, standing level again: the shortest way, so it keeps facing where it did. */
inline Q levelled(Q rot) {
    const V3 up = rotate(rot, V3{0, 0, 1}), axis = cross(up, V3{0, 1, 0}); const float a = tiltOf(rot);
    if (a < 1e-5f) return rot;
    return qnorm(axisAngle(len(axis) > 1e-4f ? axis : rotate(rot, V3{1, 0, 0}), a) * rot);
}
/** A rotation as a turn about the vertical, and what is left: a tilt about a level axis (rot = tilt * turn). */
inline float turnOf(Q r) { return std::hypot(r.y, r.w) < 1e-4f ? 0.f : 2 * std::atan2(r.w < 0 ? -r.y : r.y, std::fabs(r.w)); }
inline Q slerpFrom(Q r, float k) { const V3 v{r.x, r.y, r.z}; const float s = len(v), a = 2 * std::atan2(s, r.w); return s < 1e-6f ? Q{} : axisAngle(v, a * k); }

inline float wrapAngle(float a) { while (a > 3.14159265f) a -= 6.2831853f; while (a < -3.14159265f) a += 6.2831853f; return a; }
/** How far something eased follows in dt. */
inline float follow(float dt, float seconds) { return 1 - std::exp(-dt / std::max(seconds, 1e-4f)); }

struct HoldHand {
    bool tracked = false, closed = false;
    bool at = false;                 // it is at the bed (and at nothing else to take hold of)
    Pose grip;                       // world, scale 1
};

class BedHold {
public:
    static constexpr float kMoveStart = 0.012f;    // m a hand travels before the bed follows
    static constexpr float kTurnStart = 0.26f;     // rad (15 degrees) one wrist turns before the bed does; two hands: 5 degrees
    static constexpr float kTurnStart2 = 0.09f;
    static constexpr float kTiltStart = 0.35f;     // rad (20 degrees) the hand tilts before the bed does: carrying and turning leave it level
    static constexpr float kLevel = 0.14f;         // rad (8 degrees) from level it is level
    static constexpr float kSizeStart = 0.08f;     // two hands: 8 % before the size changes, so carrying it does not
    static constexpr float kSnap = 0.05f;          // this close to real size it is real size
    static constexpr float kLostGrace = 0.3f;      // s a hand may be out of sight before it lets go
    static constexpr float kEase = 0.045f;         // s; takes the tremble out
    static constexpr float kMin = 0.25f, kMax = 4;  // sizes, of the real one

    /** `real`: the model's scale at real size. Returns true while the bed is held. */
    bool update(const HoldHand h[2], Pose& model, float real, float dt) {
        bool now[2]; bool waiting = false;
        for (int i = 0; i < 2; ++i) {
            if (!h[i].tracked) {
                if (held[i] && (lost[i] += dt) <= kLostGrace) { now[i] = true; waiting = true; } else now[i] = false;
                armed[i] = false; continue;
            }
            const bool back = lost[i] > 0; lost[i] = 0;
            now[i] = h[i].closed && (held[i] || (armed[i] && h[i].at));
            if (now[i] && back) fresh = true;                       // go on from here, without a jump
            armed[i] = !h[i].closed;                                // it closes from open, in view, at the bed; else not at all
        }
        if (now[0] != held[0] || now[1] != held[1]) fresh = true;
        held[0] = now[0]; held[1] = now[1];
        if (!held[0] && !held[1]) return false;
        if (waiting) { fresh = true; return true; }                 // out of sight: hold still
        if (fresh) { begin(h, model); fresh = false; return true; }

        const bool both = held[0] && held[1]; const V3 hand = middle(h);
        V3 way = hand - from;
        if (!moving && len(way) > kMoveStart) { moving = true; from = from + norm(way) * kMoveStart; way = hand - from; }
        if (!moving) way = {};
        const Q by = rotation(h); const float start_ = both ? kTurnStart2 : kTurnStart;
        const float d = turnOf(by); Q lean = qnorm(by * conj(axisAngle({0, 1, 0}, d))); if (lean.w < 0) lean = {-lean.x, -lean.y, -lean.z, -lean.w};
        if (!turning && std::fabs(wrapAngle(d - ang0)) > start_) { turning = true; ang0 = wrapAngle(ang0 + (wrapAngle(d - ang0) > 0 ? start_ : -start_)); }
        if (turning) turn = wrapAngle(d - ang0);
        const float leant = 2 * std::acos(std::min(1.f, lean.w));
        if (!tilting && leant > kTiltStart) { tilting = true; tilt0 = kTiltStart; }
        if (tilting) {          // (a hand that turned back to where it began gets all of its next tilt)
            tilt0 = std::min(tilt0, leant);
            tilt = slerpFrom(lean, (leant - tilt0) / std::max(leant, 1e-4f));
        }
        float size = 1;
        if (both) {
            const float r = len(h[1].grip.pos - h[0].grip.pos) / span0;
            if (!sizing && std::fabs(r - 1) > kSizeStart) { sizing = true; size0 = r > 1 ? 1 + kSizeStart : 1 - kSizeStart; }
            if (sizing) {
                size = std::min(std::max(first.scale * r / size0, kMin * real), kMax * real);
                if (std::fabs(size / real - 1) < kSnap) size = real;
                size /= first.scale;
            }
        }
        Q q = qnorm(tilt * axisAngle({0, 1, 0}, turn)); Pose want;
        want.rot = qnorm(q * first.rot);
        if (tiltOf(want.rot) < (level ? kLevel * 1.3f : kLevel)) { want.rot = levelled(want.rot); q = qnorm(want.rot * conj(first.rot)); level = true; } else level = false; want.scale = first.scale * size;
        want.pos = anchor + way + rotate(q, (first.pos - anchor) * size);
        // eased: position, turn and size together, about the hand
        const float k = follow(dt, kEase);
        model.scale = std::fabs(want.scale / model.scale - 1) < 1e-3f ? want.scale : model.scale * std::pow(want.scale / model.scale, k);
        if (dot4(model.rot, want.rot) < 0) want.rot = {-want.rot.x, -want.rot.y, -want.rot.z, -want.rot.w};
        model.rot = qnorm(Q{model.rot.x + (want.rot.x - model.rot.x) * k, model.rot.y + (want.rot.y - model.rot.y) * k,
                            model.rot.z + (want.rot.z - model.rot.z) * k, model.rot.w + (want.rot.w - model.rot.w) * k});
        model.pos = lerp(model.pos, want.pos, k);
        return true;
    }
    bool holding(int i) const { return held[i]; }
    bool holding() const { return held[0] || held[1]; }
    /** It stands level (or a hand just brought it there). */
    bool isLevel() const { return level; }
    /** Something else moved or resized the bed: go on from there. */
    void again() { fresh = true; }
    void cancel() { held[0] = held[1] = armed[0] = armed[1] = false; }

private:
    bool held[2] = {false, false}, armed[2] = {false, false}, fresh = false;
    float lost[2] = {0, 0};
    Pose first; V3 from, anchor;                 // where bed and hands were when they took hold
    bool moving = false, turning = false, tilting = false, sizing = false, level = true;
    float ang0 = 0, turn = 0, tilt0 = 0, span0 = 1, size0 = 1;
    Q tilt, grip0[2]; V3 line0;                  // how the hands were turned then, and the line between them

    static float dot4(Q a, Q b) { return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; }
    V3 middle(const HoldHand h[2]) const { return held[0] && held[1] ? (h[0].grip.pos + h[1].grip.pos) * 0.5f : h[held[0] ? 0 : 1].grip.pos; }
    /** How the hands have turned since: one wrist; or the line between both, and about that line both wrists together. */
    Q rotation(const HoldHand h[2]) const {
        const int one = held[0] ? 0 : 1;
        if (!(held[0] && held[1])) return qnorm(h[one].grip.rot * conj(grip0[one]));
        const V3 line = norm(h[1].grip.pos - h[0].grip.pos); if (len(h[1].grip.pos - h[0].grip.pos) < 0.02f || len(line0) < 0.5f) return {};
        const V3 axis = cross(line0, line); const float s = len(axis), c = dot(line0, line); const Q swing = s > 1e-5f ? axisAngle(axis, std::atan2(s, c)) : Q{};
        float twist = 0;
        for (int i = 0; i < 2; ++i) { const Q r = qnorm(conj(swing) * (h[i].grip.rot * conj(grip0[i]))); twist += wrapAngle(2 * std::atan2(dot(V3{r.x, r.y, r.z}, line0), r.w)) / 2; }
        return qnorm(swing * axisAngle(line0, twist));
    }
    void begin(const HoldHand h[2], const Pose& model) {
        first = model; from = anchor = middle(h); moving = turning = tilting = sizing = false; turn = ang0 = tilt0 = 0; tilt = {}; size0 = 1; level = tiltOf(model.rot) < kLevel;
        for (int i = 0; i < 2; ++i) grip0[i] = h[i].grip.rot;
        line0 = norm(h[1].grip.pos - h[0].grip.pos);
        span0 = std::max(len(h[1].grip.pos - h[0].grip.pos), 0.05f);
    }
};

/** The window by its bar: the point taken stays on the ray (or in the hand), the window turns to face the viewer. */
class WindowHold {
public:
    static constexpr float kStart = 0.03f;         // rad the ray turns, or 2 cm the hand travels, before it follows
    static constexpr float kStartHand = 0.02f, kEase = 0.06f;
    static constexpr float kNear = 0.45f, kFar = 3.f;   // m from the viewer
    bool on = false;
    int hand = -1;

    /** `t`: how far along the ray the bar was met; 0: the hand itself is at it. */
    void begin(int hand_, const Pose& aim, const Pose& grip, float t, const Pose& window, V3 head) {
        on = true; hand = hand_; lost = 0; ray = t > 0; far = t; aim0 = aim; grip0 = grip; moving = false; heading = yawTo(window.pos, head);
        const V3 p = ray ? aim.pos + rotate(aim.rot, V3{0, 0, -t}) : grip.pos;
        point = rotate(conj(window.rot), p - window.pos); rot0 = window.rot;
    }
    /** False: let go. */
    bool update(bool tracked, bool closed, const Pose& aim, const Pose& grip, V3 head, Pose& window, float dt) {
        if (!on) return false;
        if (!tracked) { if ((lost += dt) > BedHold::kLostGrace) on = false; return on; }
        if (!closed) return on = false;
        if (lost > 0) { begin(hand, aim, grip, far, window, head); return true; }
        const V3 d = rotate(aim.rot, V3{0, 0, -1}), d0 = rotate(aim0.rot, V3{0, 0, -1});
        if (!moving) {
            if (len(grip.pos - grip0.pos) < kStartHand && (!ray || dot(d, d0) > std::cos(kStart))) return true;
            begin(hand, aim, grip, far, window, head); moving = true;      // from here on, not with a jump over the threshold
        }
        V3 at = grip.pos;
        if (ray) {     // pushed away or pulled near by the arm, further the further it is
            const float reach = dot(grip.pos - grip0.pos, d0) * (1 + 2 * far);
            at = aim.pos + d * std::max(0.2f, far + reach);
        }
        Pose want{at, rot0, 1};
        for (int k = 0; k < 2; ++k) {      // (its turn depends on its place and the other way round)
            want.rot = qnorm(axisAngle({0, 1, 0}, wrapAngle(yawTo(want.pos, head) - heading)) * rot0);
            want.pos = at - rotate(want.rot, point);
        }
        V3 off = want.pos - head; const float l = len(off);
        if (l < kNear || l > kFar) want.pos = head + off * ((l < kNear ? kNear : kFar) / std::max(l, 1e-3f));
        const float k = follow(dt, kEase); Q a = window.rot, b = want.rot;
        if (a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w < 0) b = {-b.x, -b.y, -b.z, -b.w};
        window.pos = lerp(window.pos, want.pos, k);
        window.rot = qnorm(Q{a.x + (b.x - a.x) * k, a.y + (b.y - a.y) * k, a.z + (b.z - a.z) * k, a.w + (b.w - a.w) * k});
        return true;
    }
private:
    bool ray = false, moving = false; float far = 0, lost = 0, heading = 0; Pose aim0, grip0; V3 point; Q rot0;
    static float yawTo(V3 from, V3 to) { const V3 d = to - from; return std::atan2(d.x, d.z); }
};

/** Pressed and let go with different thresholds (a grip button, a trigger): nothing flickers in between. */
class Button {
public:
    explicit Button(float press = 0.7f, float release = 0.35f) : down(press), up(release) {}
    bool update(float v) { return on = v > (on ? up : down); }
private:
    float down, up; bool on = false;
};

/** A bare hand's ray, steadied: slow movements are smoothed much, quick ones hardly; while the fingers close it nearly rests,
 *  and a press stays where it was aimed until the hand clearly moves on. So a pinch hits what was pointed at. */
class SteadyAim {
public:
    static constexpr float kBreak = 0.03f, kBreakPos = 0.02f;      // rad / m a pressed ray turns or moves before it follows
    Pose update(const Pose& raw, float closing, bool pressed, float dt) {
        if (!known || dt <= 0) { known = true; cur = raw; resting = pressed && was; was = pressed; return cur; }
        if (pressed && !was) { resting = true; rest = raw; }
        if (!pressed) resting = false;
        was = pressed;
        const V3 f = rotate(raw.rot, V3{0, 0, -1}), c = rotate(cur.rot, V3{0, 0, -1});
        if (resting) {
            const V3 r = rotate(rest.rot, V3{0, 0, -1});
            if (len(f - r) < kBreak && len(raw.pos - rest.pos) < kBreakPos) return cur;
            resting = false;
        }
        const float off = len(f - c) + len(raw.pos - cur.pos) * 2;
        float tau = 0.09f / (1 + off * 60);                         // 0.09 s at rest, a few ms on a sweep
        if (!pressed && closing > 0.4f) tau *= 4;
        const float k = follow(dt, tau); Q b = raw.rot, a = cur.rot;
        if (a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w < 0) b = {-b.x, -b.y, -b.z, -b.w};
        cur.pos = lerp(cur.pos, raw.pos, k);
        cur.rot = qnorm(Q{a.x + (b.x - a.x) * k, a.y + (b.y - a.y) * k, a.z + (b.z - a.z) * k, a.w + (b.w - a.w) * k});
        return cur;
    }
    void reset() { known = false; }
private:
    bool known = false, was = false, resting = false; Pose cur, rest;
};

}  // namespace oxr
