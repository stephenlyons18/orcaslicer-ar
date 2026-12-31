#include "grab.h"

namespace ar {
using namespace oxr;

static constexpr float kPi = 3.14159265358979f;
static float wrap(float a) { while (a > kPi) a -= 2 * kPi; while (a < -kPi) a += 2 * kPi; return a; }
static V3 flat(V3 v) { return {v.x, v.y, 0}; }
static float dot4(Q a, Q b) { return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; }
static float angleOf(Q q) { return 2 * std::acos(std::min(1.f, std::fabs(q.w))); }
/** The smallest turn from one direction to the other. */
static Q between(V3 a, V3 b) {
    a = norm(a); b = norm(b); const float d = dot(a, b); if (d < -0.9999f) return Q{};
    const V3 c = cross(a, b); return qnorm(Q{c.x, c.y, c.z, 1 + d});
}
static Q ease(Q from, Q to, float k) {
    if (dot4(from, to) < 0) to = {-to.x, -to.y, -to.z, -to.w};
    return qnorm(Q{from.x + (to.x - from.x) * k, from.y + (to.y - from.y) * k, from.z + (to.z - from.z) * k, from.w + (to.w - from.w) * k});
}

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

/** The hands as one thing that carries: where, how turned, and (two hands) how wide. mm on the plate. */
Pose ObjectGrab::frame(const GrabHand hands[2], float toBed) const {
    if (held[0] && held[1]) return {(hands[0].bed + hands[1].bed) * (0.5f * toBed), roll, 1};
    const GrabHand& h = hands[held[0] ? 0 : 1]; return {h.bed * toBed, h.rot, 1};
}
/** From here on it goes with the hands as they are now. */
void ObjectGrab::lift(const GrabHand hands[2], float toBed) {
    up = true; line = hands[1].bed - hands[0].bed; roll = Q{}; last[0] = hands[0].rot; last[1] = hands[1].rot;
    span0 = len(line); scale0 = 1; scaling = false; airBase = airWant; from = frame(hands, toBed);
}
void ObjectGrab::follow(const GrabHand hands[2], float toBed, float dt) {
    float size = 1; const bool both = held[0] && held[1];
    if (both) {
        const V3 l = hands[1].bed - hands[0].bed; const float span = len(l);
        if (span >= kMinSpan && len(line) > 1) {
            // the line between the hands turns it, and rolling both wrists turns it about that line
            const V3 n = norm(l); float twist = 0;
            for (int i = 0; i < 2; ++i) { const Q d = hands[i].rot * conj(last[i]); twist += wrap(2 * std::atan2(dot(V3{d.x, d.y, d.z}, n), d.w)) / 2; }
            roll = qnorm(axisAngle(n, twist) * between(line, l) * roll); line = l;
            if (span0 >= kMinSpan) {
                const float ratio = span / span0;
                if (!scaling && std::fabs(ratio - 1) > kScaleStart) { scaling = true; scale0 = ratio > 1 ? 1 + kScaleStart : 1 - kScaleStart; }
                if (scaling) size = ratio / scale0;
            }
        }
        last[0] = hands[0].rot; last[1] = hands[1].rot;
    }
    Pose now = frame(hands, toBed);
    if (!loose) {
        const float far = len(now.pos - from.pos) / toBed, turned = angleOf(now.rot * conj(from.rot));
        if (far <= kMoveStart && turned <= kTiltStart && size == 1) return;     // a tap, or a hand that only holds it
        loose = true; from = now;                                               // from here, not with a jump over the threshold
    }
    size = std::clamp(airBase.scale * size, kMinScale, kMaxScale) / airBase.scale;
    now.scale = size; airWant = compose(compose(now, inverse(from)), airBase);
    const float k = oxr::follow(dt, kEase);
    air.scale *= std::pow(airWant.scale / air.scale, k); air.pos = lerp(air.pos, airWant.pos, k); air.rot = ease(air.rot, airWant.rot, k);
}

ObjectGrab::Event ObjectGrab::finish() {
    const bool changed = ph == Phase::Changed;
    ph = Phase::Idle; held[0] = held[1] = false;      // (lifted() stays readable until the next grab)
    return changed ? Event::Commit : Event::Release;
}

ObjectGrab::Event ObjectGrab::update(const GrabHand hands[2], V3 pivot, float viewScale, float dt) {
    bool fresh[2];
    for (int i = 0; i < 2; ++i) { const bool p = hands[i].tracked && hands[i].pinch; fresh[i] = p && !prev[i]; prev[i] = p; }

    if (ph == Phase::Idle) {
        for (int i = 0; i < 2; ++i) held[i] = fresh[i] && hands[i].onObject;
        if (!held[0] && !held[1]) return Event::None;
        cur = GrabDelta{}; piv = pivot; moving = shared = up = loose = false; lost = 0; ph = Phase::Holding;
        air = airWant = airBase = Pose{};
        for (int i = 0; i < 2; ++i) pole[i] = hands[i].pole;
        rebase(hands);
        return Event::Begin;
    }

    // a hand out of sight: hold still, and end where it was if it does not come back
    for (int i = 0; i < 2; ++i) if (held[i] && !hands[i].tracked) {
        lost += dt;
        return lost > kLostGrace ? finish() : Event::None;
    }
    const float toBed = 1.f / std::max(viewScale, 1e-6f);
    const auto afresh = [&] { rebase(hands); if (up) { airWant = air; lift(hands, toBed); } };
    if (lost > 0) { lost = 0; afresh(); }     // it came back: go on from here, without a jump to the new position

    bool now[2];
    for (int i = 0; i < 2; ++i) now[i] = held[i] ? hands[i].pinch : fresh[i];   // the second hand may pinch anywhere
    if (!now[0] && !now[1]) return finish();
    if (now[0] != held[0] || now[1] != held[1]) { held[0] = now[0]; held[1] = now[1]; for (int i = 0; i < 2; ++i) pole[i] = hands[i].pole; afresh(); return Event::None; }
    for (int i = 0; i < 2; ++i) if (hands[i].pole != pole[i]) { pole[i] = hands[i].pole; if (held[i]) afresh(); }

    const bool both = held[0] && held[1]; const GrabHand& one = hands[held[0] ? 0 : 1];
    if (!up && mayLift) {
        const auto high = [&](const GrabHand& h, V3 s) { return h.ray && !shared ? 0.f : h.bed.z - s.z; };
        const float rise = both ? (high(hands[0], start[0]) + high(hands[1], start[1])) / 2 : high(one, start[held[0] ? 0 : 1]);
        if ((aloft && !one.ray) || one.pole || rise > kLiftStart) { loose = !aloft || one.pole; lift(hands, toBed); if (loose) ph = Phase::Changed; }
    }
    if (up) follow(hands, toBed, dt);
    // the thumbstick of the hand that holds it, about that hand: eased, a light push is slow
    if (!both && (std::fabs(one.turn) > kStick || std::fabs(one.grow) > kStick)) {
        const auto push = [](float v) { return std::fabs(v) > kStick ? (v - (v > 0 ? kStick : -kStick)) / (1 - kStick) : 0.f; };
        const float yaw = -push(one.turn) * 1.8f * dt, size = std::exp(push(one.grow) * 0.9f * dt);
        if (up) {
            const V3 c = one.bed * toBed; const Q q = axisAngle({0, 0, 1}, yaw); const float g = std::clamp(airWant.scale * size, kMinScale, kMaxScale) / airWant.scale;
            const Pose about{c - rotate(q, c * g), q, g}; air = compose(about, air); airWant = compose(about, airWant); loose = true; lift(hands, toBed);
        } else { cur.yaw = wrap(cur.yaw + yaw); cur.scale = std::clamp(cur.scale * size, kMinScale, kMaxScale); }
        ph = Phase::Changed;
    }
    if (up) { if (loose) ph = Phase::Changed; return Event::None; }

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
