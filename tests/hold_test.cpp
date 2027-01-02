// Host tests of taking hold of the bed and the window, of pinch and fist, and of the steadied ray: that they work, and that near
// misses move nothing. Run: tests/run.sh
#include <cstdio>
#include "../native/xr/hands.h"
#include "../native/xr/hold.h"
using namespace oxr;
static int failed = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++failed; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)
static const float dt = 1 / 72.f, mm = 0.001f;
static bool same(const Pose& a, const Pose& b, float e = 1e-5f) { return len(a.pos - b.pos) < e && std::fabs(a.scale - b.scale) < e * mm && len(rotate(a.rot, {1, 0, 0}) - rotate(b.rot, {1, 0, 0})) < e; }
static float yaw(const Pose& p) { const V3 x = rotate(p.rot, {1, 0, 0}); return std::atan2(-x.z, x.x); }
static float tilt(const Pose& p) { return len(rotate(p.rot, {0, 0, 1}) - V3{0, 1, 0}); }          // the bed's Z is the room's up

struct Bed {
    BedHold b; HoldHand h[2]; Pose m{{0, 1, -0.6f}, axisAngle({1, 0, 0}, -1.5707963f), mm};
    Bed() { for (int i = 0; i < 2; ++i) { h[i].tracked = true; h[i].at = true; h[i].grip.pos = {i ? 0.1f : -0.1f, 1, -0.5f}; } step(5); }
    bool step(int n = 1) { bool r = false; for (int i = 0; i < n; ++i) r = b.update(h, m, mm, dt); return r; }
    void go(int i, V3 d, int n = 30) { for (int k = 0; k < n; ++k) { h[i].grip.pos = h[i].grip.pos + d * (1.f / n); step(); } step(40); }
};

static void bedQuiet() {
    { Bed r; const Pose a = r.m; r.h[1].at = false; r.h[1].closed = true; CHECK(!r.step()); r.go(1, {0.3f, 0.2f, 0}); CHECK(same(r.m, a)); }               // closed in the air
    { Bed r; const Pose a = r.m; r.h[1].at = false; r.h[1].closed = true; r.step(3); r.h[1].at = true; CHECK(!r.step(10)); r.go(1, {0.3f, 0, 0}); CHECK(same(r.m, a)); }   // closed before it came
    { Bed r; const Pose a = r.m; r.go(1, {0.3f, 0.2f, 0}); CHECK(same(r.m, a)); }                                                                       // open
    { Bed r; const Pose a = r.m; r.h[1].closed = true; CHECK(r.step(2)); r.go(1, {0.008f, 0.006f, 0}); CHECK(same(r.m, a)); }                            // a tremble
    { Bed r; const Pose a = r.m; r.h[1].tracked = false; r.step(3); r.h[1].tracked = r.h[1].closed = true; CHECK(!r.step(5)); r.go(1, {0.3f, 0, 0}); CHECK(same(r.m, a)); }  // came into view closed
    { Bed r; const Pose a = r.m; r.h[0].at = r.h[1].at = false; r.h[0].closed = r.h[1].closed = true; r.step(3); r.go(0, {-0.2f, 0, 0}); r.go(1, {0.2f, 0, 0}); CHECK(same(r.m, a)); }   // both, far away
}
static void bedMoves() {
    Bed r; const Pose a = r.m; r.h[1].closed = true; r.step(2); r.go(1, {0.2f, 0.1f, -0.1f});
    CHECK(len(r.m.pos - a.pos - V3{0.2f, 0.1f, -0.1f}) < 0.013f); CHECK(std::fabs(yaw(r.m)) < 1e-3f); CHECK(r.m.scale == a.scale);
    // the wrist turning, rolling or nodding a little neither turns nor tips it; turned far it follows, level
    r.h[1].grip.rot = axisAngle({0, 1, 0}, 0.2f); r.step(60); CHECK(std::fabs(yaw(r.m)) < 1e-3f);
    r.h[1].grip.rot = axisAngle({1, 0, 0}, 0.33f); r.step(60); CHECK(tilt(r.m) < 1e-3f && std::fabs(yaw(r.m)) < 1e-3f);
    r.h[1].grip.rot = axisAngle({0, 0, 1}, -0.33f); r.step(60); CHECK(tilt(r.m) < 1e-3f && std::fabs(yaw(r.m)) < 1e-3f);
    r.h[1].grip.rot = axisAngle({0, 1, 0}, 0.8f); r.step(60); CHECK(std::fabs(yaw(r.m) - (0.8f - BedHold::kTurnStart)) < 0.02f && tilt(r.m) < 1e-3f);
    const Pose b = r.m; r.h[1].closed = false; CHECK(!r.step()); r.go(1, {0.3f, 0, 0}); CHECK(same(r.m, b));                                       // let go: it stays
}
static void bedTilts() {
    const float q = 1.5707963f;
    { Bed r; r.h[1].closed = true; r.step(2);                                                       // clearly nodded: it follows, less the start
      for (int i = 1; i <= 60; ++i) { r.h[1].grip.rot = axisAngle({1, 0, 0}, 0.9f * i / 60); r.step(); } r.step(60);
      CHECK(std::fabs(tiltOf(r.m.rot) - (0.9f - BedHold::kTiltStart)) < 0.02f && !r.b.isLevel()); CHECK(std::fabs(yaw(r.m)) < 0.02f); CHECK(r.m.scale == mm);
      const Pose a = r.m; r.h[1].closed = false; r.step(60); CHECK(same(r.m, a));                  // let go: it stays tilted
      // taken again and turned back to nearly level: exactly level, facing the same way
      r.h[1].closed = true; r.step(2); for (int i = 1; i <= 60; ++i) { r.h[1].grip.rot = axisAngle({1, 0, 0}, 0.9f - 0.95f * i / 60); r.step(); } r.step(60);
      CHECK(tilt(r.m) < 1e-3f && r.b.isLevel() && std::fabs(yaw(r.m)) < 0.02f); }
    { Bed r; r.h[1].closed = true; r.step(2); r.h[1].grip.rot = axisAngle({1, 0, 0}, BedHold::kTiltStart + BedHold::kLevel * 0.8f); r.step(60); CHECK(tilt(r.m) < 1e-3f); }      // nearly level is level
    { Bed r; r.h[0].closed = r.h[1].closed = true; r.step(2);                                       // two hands, one raised: it leans
      for (int k = 1; k <= 40; ++k) { const float t = 0.9f * k / 40; r.h[0].grip.pos = {-0.1f * std::cos(t), 1 - 0.1f * std::sin(t), -0.5f}; r.h[1].grip.pos = {0.1f * std::cos(t), 1 + 0.1f * std::sin(t), -0.5f}; r.step(); }
      r.step(60); CHECK(std::fabs(tiltOf(r.m.rot) - (0.9f - BedHold::kTiltStart)) < 0.02f && r.m.scale == mm); }
    { Bed r; r.h[0].closed = r.h[1].closed = true; r.step(2);                                       // two hands, both wrists nodding: it leans towards you
      r.h[0].grip.rot = r.h[1].grip.rot = axisAngle({1, 0, 0}, 0.9f); r.step(60); CHECK(std::fabs(tiltOf(r.m.rot) - (0.9f - BedHold::kTiltStart)) < 0.02f); }
    { Bed r; r.h[0].closed = r.h[1].closed = true; r.step(2); r.h[0].grip.rot = axisAngle({1, 0, 0}, 0.6f); r.step(60); CHECK(tilt(r.m) < 1e-3f); }       // only one of them: not meant
    { Bed r; r.h[1].closed = true; r.step(2); r.h[1].grip.rot = axisAngle({1, 0, 0}, 0.9f); r.step(60); const Pose a = r.m;                                   // lost and back, turned: no jump
      r.h[1].tracked = false; r.step(5); r.h[1].grip.rot = axisAngle({0, 0, 1}, 1.5f); r.h[1].tracked = true; r.step(30); CHECK(same(r.m, a, 1e-4f)); }
    // the button: level again from any side, even upside down, never turned about for it
    for (float lean : {0.3f, 1.2f, 2.5f, 3.1415926f}) for (float turn : {0.f, 1.f, -2.f}) {
        const Q flat = qnorm(axisAngle({0, 1, 0}, turn) * axisAngle({1, 0, 0}, -q)), r = levelled(qnorm(axisAngle({0.6f, 0, 0.8f}, lean) * flat));
        CHECK(tiltOf(r) < 2e-3f); if (lean < 3) CHECK(len(rotate(r, {1, 0, 0}) - rotate(flat, {1, 0, 0})) < 2e-3f); }
}
static void bedLost() {
    Bed r; r.h[1].closed = true; r.step(2); r.go(1, {0.1f, 0, 0}); const Pose a = r.m;
    r.h[1].tracked = false; CHECK(r.step(10)); CHECK(same(r.m, a));                          // a short dropout: held, still
    r.h[1].grip.pos = r.h[1].grip.pos + V3{0.4f, 0.3f, 0}; r.h[1].tracked = true; r.step(30); CHECK(same(r.m, a));   // back elsewhere: no jump
    r.go(1, {0.1f, 0, 0}); CHECK(std::fabs(r.m.pos.x - a.pos.x - 0.1f) < 0.013f);            // and on from there
    const Pose b = r.m; r.h[1].tracked = false; CHECK(!r.step(30)); r.h[1].tracked = true; CHECK(!r.step(5)); r.go(1, {0.3f, 0, 0}); CHECK(same(r.m, b));   // gone for long: let go
}
static void bedTwo() {
    { Bed r; const Pose a = r.m; r.h[0].closed = r.h[1].closed = true; r.step(2); r.go(0, {0.1f, 0, 0}, 1); r.go(1, {0.1f, 0, 0}, 1); (void)a; }
    { Bed r; r.h[0].closed = r.h[1].closed = true; r.step(2); r.go(1, {0.01f, 0, 0}); CHECK(r.m.scale == mm); }                                       // 5 %: still real size
    { Bed r; r.h[0].closed = r.h[1].closed = true; r.step(2); r.go(0, {-0.1f, 0, 0}); r.go(1, {0.1f, 0, 0});
      CHECK(std::fabs(r.m.scale / mm - 2 / (1 + BedHold::kSizeStart)) < 0.02f); CHECK(std::fabs(yaw(r.m)) < 1e-3f && tilt(r.m) < 1e-3f); const float s = r.m.scale;
      r.h[0].closed = false; r.step(2); r.go(1, {0.2f, 0, 0}); CHECK(std::fabs(r.m.scale - s) < 1e-7f); }                                            // one hand lets go: size stays
    { Bed r; r.h[0].closed = r.h[1].closed = true; r.step(2); r.go(0, {-2, 0, 0}); r.go(1, {2, 0, 0}); CHECK(std::fabs(r.m.scale / mm - BedHold::kMax) < 0.01f); }      // not without end
    { Bed r; r.m.scale = 0.9f * mm; r.h[0].closed = r.h[1].closed = true; r.step(2); r.go(1, {0.2f * (1.08f * 1.09f - 1), 0, 0}); CHECK(r.m.scale == mm); }  // near real size: exactly that
    { Bed r; r.h[0].closed = r.h[1].closed = true; r.step(2);                                                                                          // turned like a wheel
      for (int k = 1; k <= 40; ++k) { const float t = 0.6f * k / 40; r.h[0].grip.pos = {-0.1f * std::cos(t), 1, -0.5f + 0.1f * std::sin(t)}; r.h[1].grip.pos = {0.1f * std::cos(t), 1, -0.5f - 0.1f * std::sin(t)}; r.step(); }
      r.step(40); CHECK(std::fabs(yaw(r.m) - (0.6f - BedHold::kTurnStart2)) < 0.02f && r.m.scale == mm && tilt(r.m) < 1e-3f); }
}

static Pose aimAt(V3 from, V3 to) { return {from, lookRot(norm(to - from)), 1}; }
static void window() {
    const V3 head{0, 1.6f, 0}, hand{0.2f, 1.2f, -0.3f}; const Pose w0{{0, 1.6f, -1.1f}, axisAngle({1, 0, 0}, -0.08f), 1}; const V3 bar{0.1f, 2.0f, -1.1f};
    auto hold = [&](WindowHold& w, Pose& p, V3 to) { const Pose a = aimAt(hand, bar); w.begin(1, a, {hand, a.rot, 1}, len(bar - hand), p, head); for (int i = 1; i <= 40; ++i) { const Pose b = aimAt(hand, lerp(bar, to, i / 40.f)); w.update(true, true, b, {hand, b.rot, 1}, head, p, dt); } for (int i = 0; i < 60; ++i) { const Pose b = aimAt(hand, to); w.update(true, true, b, {hand, b.rot, 1}, head, p, dt); } };
    { WindowHold w; Pose p = w0; hold(w, p, bar + V3{0.02f, 0.01f, 0}); CHECK(same(p, w0)); }                                   // a tremble
    { WindowHold w; Pose p = w0; hold(w, p, bar + V3{0.5f, -0.2f, 0}); CHECK(std::fabs(p.pos.x - 0.45f) < 0.12f && p.pos.y < 1.55f);
      const V3 n = rotate(p.rot, {0, 0, 1}), d = norm(head - p.pos); CHECK(std::fabs(wrapAngle(std::atan2(n.x, n.z) - std::atan2(d.x, d.z))) < 0.05f);     // it faces the viewer
      CHECK(std::fabs(rotate(p.rot, {1, 0, 0}).y) < 1e-3f);                                                                      // and stays upright
      const Pose q = p; const Pose far = aimAt(hand, {-3, 1, -1}); CHECK(w.update(false, false, far, far, head, p, dt)); CHECK(same(p, q));      // a dropout
      w.update(true, true, far, far, head, p, dt); CHECK(same(p, q));                                                                  // back elsewhere: no jump
      CHECK(!w.update(true, false, far, far, head, p, dt)); CHECK(same(p, q)); }                                                       // let go
    { WindowHold w; Pose p = w0; const Pose a = aimAt(hand, bar); w.begin(1, a, {hand, a.rot, 1}, len(bar - hand), p, head); const V3 f = rotate(a.rot, {0, 0, -1});
      for (int i = 1; i <= 100; ++i) { const V3 h = hand + f * std::min(0.2f, i * 0.005f); w.update(true, true, {h, a.rot, 1}, {h, a.rot, 1}, head, p, dt); }
      CHECK(len(p.pos - head) > 1.4f && len(p.pos - head) <= WindowHold::kFar + 1e-3f); }                                                 // pushed away
}

struct Hand {
    HandGestures g; HandInput h; const Pose head{{0, 1.6f, 0}, Q{}, 1}; const Pose palm{{0.2f, 1.2f, -0.4f}, lookRot({0, -0.2f, -1}), 1};
    int frames(int n, float pinch, float fist, float rest = 0.25f, float sys = -1, bool steady = true, bool grasp = false) {   // frames in which it was pressed or closed
        int c = 0; for (int i = 0; i < n; ++i) { h = {}; syntheticHand(h, palm, false, pinch, fist, 0, rest); h.steady = steady; if (sys >= 0) { h.sysGestures = true; h.sysPinch = sys; h.sysGrasp = grasp; }
            handGestures(h, head, false, g, dt); c += h.select > 0.5f || h.squeeze > 0.5f; } return c; }
};
static void gestures() {
    { Hand r; r.frames(10, 0, 0); CHECK(r.frames(6, 1, 0) >= 3 && r.h.select == 1 && r.h.squeeze == 0); r.frames(6, 0, 0); CHECK(r.h.select == 0); }       // a pinch, quickly
    { Hand r; r.frames(10, 0, 0, 0.25f, 0); CHECK(r.frames(6, 1, 0, 0.25f, 1) >= 3); }                                                        // the same by the system
    { Hand r; r.frames(10, 0, 0); r.frames(30, 1, 0, 0.6f); CHECK(r.h.select == 1 && r.h.squeeze == 0); }                                      // with the other fingers curled
    { Hand r; CHECK(r.frames(200, 0, 0, 0.45f) == 0); CHECK(r.frames(200, 0.5f, 0) == 0); }                                                   // resting; nearly a pinch
    for (float f : {0.2f, 0.4f, 0.55f}) { Hand r; CHECK(r.frames(200, 0, f, 0.25f, 0, true, true) == 0); }                                      // half closed, whatever the system says
    { Hand r; r.frames(10, 0, 0, 0.25f, 0); CHECK(r.frames(60, 0, 0, 0.25f, 1) == 0); }                                                        // the system says pinch, the fingers are apart
    { Hand r; r.frames(10, 0, 0); CHECK(r.frames(1, 1, 0) + r.frames(5, 0, 0) == 0); }                                                         // one false frame
    { Hand r; r.frames(10, 0, 0); r.frames(10, 1, 0); CHECK(r.frames(2, 0, 0) == 2 && r.frames(5, 1, 0) == 5); }                              // held through a flicker
    { Hand r; r.frames(10, 0, 0); CHECK(r.frames(12, 0, 1) == 0); r.frames(10, 0, 1); CHECK(r.h.squeeze == 1 && r.h.select == 0); r.frames(10, 0, 0); CHECK(r.h.squeeze == 0); }   // a fist, after a moment
    { Hand r; r.frames(10, 0, 0); CHECK(r.frames(40, 0, 1, 0.25f, -1, false) == 0 && r.frames(40, 1, 0, 0.25f, -1, false) == 0); }             // fingers only guessed
    { Hand r; r.frames(10, 0, 0); int select = 0; for (int i = 0; i <= 20; ++i) { r.frames(1, 0, i / 20.f); select += r.h.select > 0.5f; } CHECK(select == 0); }   // closing into a fist is no pinch
}
static void steady() {
    auto pose = [](float a) { return Pose{{0.2f, 1.2f, -0.4f}, axisAngle({0, 1, 0}, a), 1}; }; auto turned = [](const Pose& p) { const V3 f = rotate(p.rot, {0, 0, -1}); return std::atan2(-f.x, -f.z); };
    { SteadyAim s; s.update(pose(0), 0, false, dt); float worst = 0; for (int i = 0; i < 100; ++i) worst = std::max(worst, std::fabs(turned(s.update(pose(i % 2 ? 0.006f : -0.006f), 0, false, dt)))); CHECK(worst < 0.003f); }
    { SteadyAim s; s.update(pose(0), 0, false, dt); Pose p; for (int i = 1; i <= 36; ++i) p = s.update(pose(i * 0.02f), 0, false, dt); CHECK(turned(p) > 0.66f); }        // a sweep is followed at once
    { SteadyAim s; s.update(pose(0), 0, false, dt); Pose p = s.update(pose(0), 1, true, dt); const float a = turned(p); for (int i = 0; i < 20; ++i) p = s.update(pose(0.02f), 1, true, dt); CHECK(turned(p) == a);   // a pressed ray rests
      for (int i = 0; i < 40; ++i) { p = s.update(pose(0.2f), 1, true, dt); }
      CHECK(std::fabs(turned(p) - 0.2f) < 0.005f); }                                          // and drags
}
/** A finger's way at a window that faces +Z at z = 0: pressed, how often, and where it was then. */
struct Touch { Poke p; V3 tip{0, 0, 0.1f}, finger{0, -0.3f, -0.95f}; int presses = 0; bool was = false; V3 at;
    bool go(V3 to, int n = 20, bool free = true) { const V3 from = tip; for (int i = 1; i <= n; ++i) { tip = lerp(from, to, i / (float)n); const bool near = std::fabs(tip.x) < 0.3f && std::fabs(tip.y) < 0.2f && tip.z > -0.04f && tip.z < 0.05f;
        const bool now = p.update(near, free, tip.z, tip, {0, 0, 1}, norm(finger)); if (now && !was) { ++presses; at = tip; } was = now; } return was; } };
static void touch() {
    { Touch t; CHECK(t.go({0, 0, -0.005f})); CHECK(t.presses == 1); CHECK(t.go({0.05f, 0, 0.008f})); CHECK(!t.go({0.05f, 0, 0.03f})); CHECK(t.go({0.05f, 0, 0.f})); CHECK(t.presses == 2); }      // pressed, dragged, let go, again
    { Touch t; CHECK(t.go({0, 0, -0.01f}, 5)); CHECK(t.presses == 1); }                                                                    // a quick tap, 2 cm a frame
    { Touch t; t.tip = {0.01f, 0.05f, 0.04f}; CHECK(t.go({0.03f, 0.03f, 0.f})); }                                                          // at a slant
    { Touch t; t.tip = {0, 0, -0.1f}; CHECK(!t.go({0, 0, 0.1f})); CHECK(t.presses == 0); }                                                  // from behind, through it
    { Touch t; t.tip = {0.4f, 0, -0.01f}; t.go({0, 0, -0.01f}); t.go({0, 0, 0.004f}); CHECK(t.presses == 0); }                              // in from the side, behind it
    { Touch t; t.tip = {0.4f, 0, 0.009f}; t.go({-0.2f, 0, -0.002f}, 40); CHECK(t.presses == 0); }                                           // wiping along it
    { Touch t; t.tip = {0.25f, 0, 0.03f}; t.go({-0.25f, 0, -0.01f}, 40); CHECK(t.presses == 0); }                                           // across it, sinking in a little
    { Touch t; t.go({0, 0, 0.008f}); t.go({0.1f, 0, 0.007f}); CHECK(t.presses == 0); }                                                      // over it
    { Touch t; t.finger = {1, 0, 0}; t.go({0, 0, -0.01f}); CHECK(t.presses == 0); }                                                        // the finger points along it: the hand reaches past
    { Touch t; t.finger = {0, 0.2f, 1}; t.go({0, 0, -0.01f}); CHECK(t.presses == 0); }                                                     // the back of the hand
    { Touch t; t.go({0, 0, -0.01f}, 20, false); CHECK(t.presses == 0); t.go({0, 0, -0.012f}, 5, true); CHECK(t.presses == 0); }             // closed or holding something; opened while it is in there
    { Touch t; t.go({0, 0, -0.005f}); t.go({0, 0, -0.06f}); CHECK(!t.was); t.go({0, 0, 0.1f}); CHECK(t.presses == 1); }                    // pushed right through, and drawn back: one press
}
static void button() { Button b; CHECK(!b.update(0.6f)); CHECK(b.update(0.8f)); CHECK(b.update(0.5f)); CHECK(!b.update(0.3f)); CHECK(!b.update(0.5f)); }

int main() {
    bedQuiet(); bedMoves(); bedTilts(); bedLost(); bedTwo(); window(); gestures(); steady(); touch(); button();
    std::printf("%d checks, %d failed\n", checks, failed); return failed != 0;
}
