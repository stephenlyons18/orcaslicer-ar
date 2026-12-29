#include "grab.h"

namespace ar {
using namespace oxr;

static constexpr float kPi = 3.14159265358979f;
static float wrap(float a) { while (a > kPi) a -= 2 * kPi; while (a < -kPi) a += 2 * kPi; return a; }
static V3 flat(V3 v) { return {v.x, v.y, 0}; }

bool PinchFilter::update(float s, bool tracked, float dt) {
    if (!tracked) {   // a hand that appears already pinched does not grab, but a short dropout does not let go
        if (on && (lost += dt) <= kLostGrace) return on;
        on = armed = false; t = 0;
        return false;
    }
    lost = 0;
    if (on) { if (s <= kRelease) { on = false; t = 0; } return on; }
    if (s < kPress) { t = 0; if (s <= kRelease) armed = true; return false; }
    if (armed && (t += dt) >= kHold) on = true;
    return on;
}

void ObjectGrab::rebase(const GrabHand hands[2]) {
    base = cur;
    shared = shared || (held[0] && held[1]);
    for (int i = 0; i < 2; ++i) start[i] = at(hands[i]);
    const V3 d = flat(hands[1].bed - hands[0].bed);
    span0 = len(hands[1].bed - hands[0].bed); ang0 = std::atan2(d.y, d.x); scale0 = 1;
    scaling = turning = false;
}

ObjectGrab::Event ObjectGrab::finish() {
    const bool changed = ph == Phase::Changed;
    ph = Phase::Idle; held[0] = held[1] = false;
    return changed ? Event::Commit : Event::Release;
}

ObjectGrab::Event ObjectGrab::update(const GrabHand hands[2], V3 pivot, float viewScale, float dt) {
    bool fresh[2];
    for (int i = 0; i < 2; ++i) { const bool p = hands[i].tracked && hands[i].pinch; fresh[i] = p && !prev[i]; prev[i] = p; }

    if (ph == Phase::Idle) {
        for (int i = 0; i < 2; ++i) held[i] = fresh[i] && hands[i].onObject;
        if (!held[0] && !held[1]) return Event::None;
        cur = GrabDelta{}; piv = pivot; moving = shared = false; lost = 0; ph = Phase::Holding;
        rebase(hands);
        return Event::Begin;
    }

    // a hand out of sight: hold still, and end where it was if it does not come back
    for (int i = 0; i < 2; ++i) if (held[i] && !hands[i].tracked) {
        lost += dt;
        return lost > kLostGrace ? finish() : Event::None;
    }
    if (lost > 0) {                       // it came back: go on from here, without a jump to the new position
        lost = 0;
        rebase(hands);
    }

    bool now[2];
    for (int i = 0; i < 2; ++i) now[i] = held[i] ? hands[i].pinch : fresh[i];   // the second hand may pinch anywhere
    if (!now[0] && !now[1]) return finish();
    if (now[0] != held[0] || now[1] != held[1]) { held[0] = now[0]; held[1] = now[1]; rebase(hands); return Event::None; }

    const float toBed = 1.f / std::max(viewScale, 1e-6f);
    const bool both = held[0] && held[1]; const GrabHand& one = hands[held[0] ? 0 : 1];
    V3 travel = both ? (hands[0].bed + hands[1].bed - start[0] - start[1]) * 0.5f : at(one) - start[held[0] ? 0 : 1];
    travel = flat(travel);
    const float slack = !both && one.ray && !shared ? std::max(kMoveStart, one.slack) : kMoveStart;
    if (!moving && len(travel) > slack) {
        moving = true;                    // start from the threshold, not with a jump over it
        const V3 skip = norm(travel) * slack;
        for (V3& s : start) s = s + skip;
        travel = travel - skip;
    }
    if (moving) cur.move = base.move + travel * toBed;

    if (both) {
        const V3 d = flat(hands[1].bed - hands[0].bed);
        const float span = len(hands[1].bed - hands[0].bed);
        if (span0 >= kMinSpan && span >= kMinSpan) {
            const float ratio = span / span0;
            if (!scaling && std::fabs(ratio - 1) > kScaleStart) { scaling = true; scale0 = ratio > 1 ? 1 + kScaleStart : 1 - kScaleStart; }
            if (scaling) cur.scale = base.scale * ratio / scale0;
        }
        if (len(d) >= kMinSpan) {         // hands one above the other have no direction on the plate
            const float a = wrap(std::atan2(d.y, d.x) - ang0);
            if (!turning && span0 >= kMinSpan && std::fabs(a) > kYawStart) { turning = true; ang0 = wrap(ang0 + (a > 0 ? kYawStart : -kYawStart)); }
            if (turning) cur.yaw = wrap(base.yaw + wrap(std::atan2(d.y, d.x) - ang0));
        }
    }
    if (moving || scaling || turning) ph = Phase::Changed;
    return Event::None;
}
}  // namespace ar
