// Host tests of the grab gestures: that they fire, and that they stay quiet on near misses. Run: tests/run.sh
#include <cstdio>
#include "../native/ar/grab.h"
using namespace ar; using namespace oxr;
static int failed = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++failed; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)
static bool near(float a, float b, float e = 1e-3f) { return std::fabs(a - b) < e; }
static const float dt = 1 / 72.f;
using E = ObjectGrab::Event; using P = ObjectGrab::Phase;

struct Rig {
    ObjectGrab g; GrabHand h[2]; float view = 1;
    Rig() { h[0].tracked = h[1].tracked = true; h[0].bed = {0, 0, 0}; h[1].bed = {100, 0, 0}; }
    E step() { return g.update(h, {10, 20, 0}, view, dt); }
    void both() { h[0].pinch = h[0].onObject = true; step(); h[1].pinch = true; step(); }
};

static void pinch() {
    PinchFilter f;
    f.update(0, true, dt);
    for (int i = 0; i < 100; ++i) CHECK(!f.update(0.7f, true, dt));              // a relaxed, half-closed hand
    f.update(0, true, dt); CHECK(!f.update(1, true, dt)); CHECK(!f.update(0, true, dt));   // one noisy frame
    for (int i = 0; i < 6; ++i) f.update(1, true, dt);
    CHECK(f.pressed()); CHECK(f.update(0.5f, true, dt));                          // loosening a little keeps hold
    CHECK(!f.update(0.3f, true, dt));
    PinchFilter late; for (int i = 0; i < 50; ++i) CHECK(!late.update(1, true, dt));   // appeared already pinched
}
static void quiet() {
    { Rig r; r.h[0].pinch = true; CHECK(r.step() == E::None); r.h[0].onObject = true; CHECK(r.step() == E::None); }  // pinched in the air, swept over it
    { Rig r; r.h[0].onObject = true; for (int i = 0; i < 20; ++i) CHECK(r.step() == E::None); }                      // only pointing
    { Rig r; r.h[0].pinch = r.h[0].onObject = true; CHECK(r.step() == E::Begin);                                     // a select with a tremor
      for (int i = 0; i < 40; ++i) { r.h[0].bed.x = i % 2 ? 5.f : -5.f; r.step(); }
      CHECK(r.g.phase() == P::Holding && len(r.g.delta().move) == 0);
      r.h[0].pinch = false; CHECK(r.step() == E::Release); }
    { Rig r; r.both(); r.h[0].bed.x = -2; r.h[1].bed.x = 102; r.step(); CHECK(r.g.delta().scale == 1 && r.g.phase() == P::Holding); }  // 4 % apart
}
static void move() {
    Rig r; r.h[0].pinch = r.h[0].onObject = true; r.step();
    float last = 0, jump = 0;
    for (int i = 1; i <= 58; ++i) { r.h[0].bed.x = (float)i; r.step(); jump = std::max(jump, r.g.delta().move.x - last); last = r.g.delta().move.x; }
    CHECK(near(last, 50)); CHECK(jump < 1.01f);                                   // starts smoothly after the 8 mm
    r.h[0].bed.z = 200; r.step(); CHECK(near(r.g.delta().move.z, 0));             // stays on the plate
    r.h[0].pinch = false; CHECK(r.step() == E::Commit); CHECK(r.step() == E::None);   // exactly one commit
    CHECK(near(r.g.delta().move.x, 50) && r.g.delta().scale == 1 && r.g.delta().yaw == 0);
    Rig half; half.view = 0.5f; half.h[0].pinch = half.h[0].onObject = true; half.step();
    half.h[0].bed.x = 58; half.step(); CHECK(near(half.g.delta().move.x, 100));   // plate shown at half size
}
static void scaleAndTurn() {
    { Rig r; r.both(); r.h[0].bed.x = -55; r.h[1].bed.x = 155; r.step();          // 210 % of the span, 5 % threshold
      CHECK(near(r.g.delta().scale, 2)); CHECK(len(r.g.delta().move) < 1e-3f && r.g.delta().yaw == 0);
      r.h[1].pinch = false; CHECK(r.step() == E::None); CHECK(near(r.g.delta().scale, 2));   // one hand lets go: no jump
      r.h[0].pinch = false; CHECK(r.step() == E::Commit); }
    { Rig r; r.both(); r.h[0].bed = {50, -50, 0}; r.h[1].bed = {50, 50, 0}; r.step();
      CHECK(near(r.g.delta().yaw, 1.570796f - ObjectGrab::kYawStart)); CHECK(r.g.delta().scale == 1); }
    { Rig r; r.h[1].bed = {10, 0, 0}; r.both(); r.h[1].bed = {200, 0, 0}; r.step(); CHECK(r.g.delta().scale == 1); }   // hands began touching
}
static void trackingLoss() {
    Rig r; r.h[0].pinch = r.h[0].onObject = true; r.step(); r.h[0].bed.x = 58; r.step();
    r.h[0].tracked = false; r.h[0].bed = {900, 900, 900};
    for (int i = 0; i < 10; ++i) CHECK(r.step() == E::None);
    CHECK(near(r.g.delta().move.x, 50));
    r.h[0].tracked = true; r.h[0].bed = {300, 0, 0}; r.step(); CHECK(near(r.g.delta().move.x, 50));      // back elsewhere: no jump
    r.h[0].bed.x = 310; r.step(); CHECK(near(r.g.delta().move.x, 60));
    r.h[0].tracked = false; int commits = 0; for (int i = 0; i < 60; ++i) commits += r.step() == E::Commit;
    CHECK(commits == 1); CHECK(near(r.g.delta().move.x, 60));
}
// the filter and the grab together, as the app runs them: a short loss of tracking must not drop the object
static void lossThroughFilter() {
    Rig r; PinchFilter f; auto run = [&](float s, bool tr) { r.h[0].tracked = tr; r.h[0].pinch = f.update(s, tr, dt); return r.step(); };
    r.h[0].onObject = true; run(0, true); for (int i = 0; i < 6; ++i) run(1, true);
    CHECK(r.g.phase() == P::Holding); r.h[0].bed.x = 58; run(1, true); CHECK(near(r.g.delta().move.x, 50));
    for (int i = 0; i < 5; ++i) CHECK(run(1, false) == E::None);
    CHECK(run(1, true) == E::None); CHECK(r.g.phase() == P::Changed);
}
static void rays() {
    Rig r; GrabHand& a = r.h[0]; a.pinch = a.onObject = a.ray = true; a.slack = 20; r.step();
    a.bed.x = 500; r.step(); CHECK(r.g.phase() == P::Holding);                    // the hand itself does not count, its ray does
    a.point.x = 19; r.step(); CHECK(r.g.phase() == P::Holding);                   // a steady ray's wander, far away
    a.point.x = 70; r.step(); CHECK(near(r.g.delta().move.x, 50) && r.g.phase() == P::Changed);
    a.bed = {0, 0, 0}; r.h[1].pinch = true; r.step(); CHECK(r.g.hands() == 2 && near(r.g.delta().move.x, 50));   // the second hand: no jump
    a.point.x = 900; r.step(); CHECK(near(r.g.delta().move.x, 50));               // now both hands count, no ray
    a.bed.x = -55; r.h[1].bed.x = 155; r.step(); CHECK(near(r.g.delta().scale, 2));
    r.h[1].pinch = false; r.step(); CHECK(r.g.hands() == 1 && near(r.g.delta().move.x, 50));   // back to one, and it stays with the hand
    a.point.x = -900; r.step(); CHECK(near(r.g.delta().move.x, 50)); a.bed.x = -45; r.step(); CHECK(near(r.g.delta().move.x, 60));
    a.pinch = false; CHECK(r.step() == E::Commit); CHECK(r.g.hands() == 0);
    Rig c; c.h[0].pinch = c.h[0].onObject = true; c.step(); c.h[0].bed.x = 58; c.step(); c.g.cancel();   // a tool's handle took it
    CHECK(c.g.phase() == P::Idle); for (int k = 0; k < 5; ++k) CHECK(c.step() == E::None);
}
static Q about(V3 axis, float a) { return axisAngle(axis, a); }
static V3 at(const Rig& r, V3 p) { return apply(r.g.pose({10, 20, 0}), p); }      // where a point of the object is shown
static void settle(Rig& r, int n = 60) { for (int i = 0; i < n; ++i) r.step(); }
static bool same(V3 a, V3 b, float e = 0.05f) { return len(a - b) < e; }
static Rig lifted(float extra = 0) {     // one hand, raised by the threshold and a little
    Rig r; r.g.mayLift = true; r.h[0].pinch = r.h[0].onObject = true; r.step();
    for (int i = 1; i <= 31; ++i) { r.h[0].bed.z = (float)i; r.step(); }
    r.h[0].bed.z += extra; settle(r); return r;
}
static void lifting() {
    { Rig r; r.g.mayLift = true; r.h[0].pinch = r.h[0].onObject = true; r.step();                                    // a hand's rise and fall while it slides the object
      for (int i = 0; i < 100; ++i) { r.h[0].bed = {(float)i, 0, 25.f * std::sin(i * 0.2f)}; r.step(); }
      CHECK(!r.g.lifted() && near(r.g.pose({10, 20, 0}).pos.z, 0) && near(r.g.delta().move.x, 91)); }
    { Rig r; r.h[0].pinch = r.h[0].onObject = true; r.step(); r.h[0].bed.z = 200; settle(r); CHECK(!r.g.lifted() && r.g.phase() == P::Holding); }     // where nothing may leave the plate
    { Rig r = lifted(); CHECK(r.g.lifted() && r.g.phase() == P::Changed); CHECK(same(at(r, {0, 0, 0}), {0, 0, 0}, 1.1f));       // it takes off from where it stood
      r.h[0].bed = r.h[0].bed + V3{100, -50, 200}; float last = 0, jump = 0;
      for (int i = 0; i < 60; ++i) { r.step(); const float z = at(r, {0, 0, 0}).z; jump = std::max(jump, z - last); last = z; }
      CHECK(jump < 60); CHECK(same(at(r, {0, 0, 0}), {100, -50, 200}, 1.1f)); r.h[0].pinch = false; CHECK(r.step() == E::Commit); CHECK(r.step() == E::None); }
    { Rig r = lifted(); const V3 hand = r.h[0].bed; r.h[0].rot = about({1, 0, 0}, 1.570796f); settle(r);               // the wrist turns it, about the hand
      const V3 p = at(r, hand); CHECK(same(p, hand, 1.1f)); const V3 q = at(r, hand + V3{0, 50, 0}); CHECK(same(q, hand + V3{0, 0, 50}, 1.1f)); CHECK(near(r.g.scale(), 1)); }
    { Rig h; h.view = 0.5f; h.g.mayLift = true; h.h[0].pinch = h.h[0].onObject = true; h.step(); h.h[0].bed.z = 31; settle(h); h.h[0].bed.z = 81; settle(h);
      CHECK(near(at(h, {0, 0, 0}).z, 100, 0.1f)); }                                                                    // plate shown at half size
}
static void twoHandsInTheAir() {
    Rig r = lifted(100); const V3 before = at(r, {0, 0, 0}); r.h[1].bed = r.h[0].bed + V3{100, 0, 0}; r.h[1].pinch = true; settle(r);
    CHECK(r.g.hands() == 2 && same(at(r, {0, 0, 0}), before)); const V3 mid = (r.h[0].bed + r.h[1].bed) * 0.5f, on = apply(inverse(r.g.pose({10, 20, 0})), mid);
    r.h[0].bed.x -= 2; r.h[1].bed.x += 2; settle(r); CHECK(near(r.g.scale(), 1));                                     // 4 % apart: not meant
    r.h[0].bed.x = mid.x - 105; r.h[1].bed.x = mid.x + 105; settle(r); CHECK(near(r.g.scale(), 2, 0.01f)); CHECK(same(at(r, on), mid));   // it grows between the hands
    const V3 out = at(r, on + V3{10, 0, 0}); CHECK(same(out, mid + V3{20, 0, 0}));
    for (int i = 1; i <= 40; ++i) { const float a = i * 1.570796f / 40; const V3 d{105 * std::cos(a), 0, 105 * std::sin(a)}; r.h[0].bed = mid - d; r.h[1].bed = mid + d; r.step(); }     // one hand over the other: on its side
    settle(r); CHECK(same(at(r, on + V3{10, 0, 0}), mid + V3{0, 0, 20}, 0.3f));
    for (int i = 1; i <= 40; ++i) { r.h[0].rot = r.h[1].rot = about({0, 0, 1}, i * 0.8f / 40); r.step(); }               // both wrists roll: about the line between them
    settle(r); CHECK(same(at(r, on + V3{0, 10, 0}), mid + V3{-20 * std::sin(0.8f), 20 * std::cos(0.8f), 0}, 0.3f));
    const V3 held = at(r, {0, 0, 0}); r.h[1].pinch = false; r.step(); r.step(); CHECK(same(at(r, {0, 0, 0}), held, 0.3f)); CHECK(near(r.g.scale(), 2, 0.01f));      // one lets go: no jump
    r.h[0].bed.z += 10; settle(r); CHECK(same(at(r, {0, 0, 0}), held + V3{0, 0, 10}, 0.3f));
    Rig p; p.g.mayLift = true; p.both(); for (int i = 0; i < 40; ++i) { p.h[0].bed.z = p.h[1].bed.z = (float)i; p.step(); } CHECK(p.g.lifted());     // both hands raise it
}
static void takenInTheAir() {
    Rig r; r.g.mayLift = r.g.aloft = true; r.h[0].pinch = r.h[0].onObject = true; r.step();                           // a tap, with a tremor
    for (int i = 0; i < 60; ++i) { r.h[0].bed = {i % 2 ? 3.f : -3.f, 0, i % 3 ? 2.f : -2.f}; r.h[0].rot = about({0, 1, 0}, i % 2 ? 0.05f : -0.05f); r.step(); }
    CHECK(r.g.phase() == P::Holding); r.h[0].pinch = false; CHECK(r.step() == E::Release);
    Rig m; m.g.mayLift = m.g.aloft = true; m.h[0].pinch = m.h[0].onObject = true; m.step();
    for (int i = 1; i <= 60; ++i) { m.h[0].bed.z = -(float)i; m.step(); } settle(m); CHECK(m.g.phase() == P::Changed && near(at(m, {0, 0, 0}).z, -51, 1.5f));      // it follows at once, no need to raise it first
    // the hand drops out and comes back elsewhere: no jump
    const V3 was = at(m, {0, 0, 0}); m.h[0].tracked = false; for (int i = 0; i < 10; ++i) CHECK(m.step() == E::None);
    m.h[0].tracked = true; m.h[0].bed = {500, 400, 300}; m.h[0].rot = about({1, 1, 0}, 1); settle(m); CHECK(same(at(m, {0, 0, 0}), was)); m.h[0].bed.x = 520; settle(m); CHECK(same(at(m, {0, 0, 0}), was + V3{20, 0, 0}));
}
static void sticksAndPoles() {
    { Rig r = lifted(50); const V3 hand = r.h[0].bed, on = apply(inverse(r.g.pose({10, 20, 0})), hand); r.h[0].grow = 0.2f; settle(r); CHECK(near(r.g.scale(), 1));      // a stick that rests beside its middle
      r.h[0].grow = 1; settle(r, 72); CHECK(near(r.g.scale(), std::exp(0.9f), 0.05f)); CHECK(same(at(r, on), hand, 0.1f)); r.h[0].grow = -1; settle(r, 72); CHECK(near(r.g.scale(), 1, 0.05f));
      r.h[0].grow = 0; r.h[0].turn = 1; settle(r, 36); r.h[0].turn = 0; settle(r); const V3 d = at(r, on + V3{10, 0, 0}) - hand; CHECK(near(std::atan2(d.y, d.x), -0.9f, 0.05f) && near(d.z, 0, 0.05f)); }
    { Rig r; r.h[0].pinch = r.h[0].onObject = true; r.step(); r.h[0].grow = 1; settle(r, 36); r.h[0].grow = 0;                        // on the plate it stays on it
      CHECK(r.g.phase() == P::Changed && near(r.g.scale(), std::exp(0.45f), 0.03f) && near(at(r, {10, 20, 0}).z, 0)); r.h[0].pinch = false; CHECK(r.step() == E::Commit); }
    { Rig r; r.g.mayLift = true; GrabHand& a = r.h[0]; a.pinch = a.onObject = a.ray = true; a.slack = 20; r.step(); a.point.x = 70; r.step(); CHECK(near(r.g.delta().move.x, 50));   // by ray, then on a pole
      const V3 was = at(r, {0, 0, 0}); a.ray = false; a.pole = true; a.bed = {300, 900, 10}; settle(r); CHECK(r.g.lifted() && same(at(r, {0, 0, 0}), was)); a.bed.z = 110; settle(r); CHECK(same(at(r, {0, 0, 0}), was + V3{0, 0, 100})); }
}
int main() {
    lifting(); twoHandsInTheAir(); takenInTheAir(); sticksAndPoles();
    rays(); pinch(); quiet(); move(); scaleAndTurn(); trackingLoss(); lossThroughFilter();
    std::printf("%d checks, %d failed\n", checks, failed);
    return failed != 0;
}
