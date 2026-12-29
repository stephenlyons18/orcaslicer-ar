// Host tests of the grab gestures: that they fire, and that they stay quiet on near misses. Run: tests/run.sh
#include <cstdio>
#include "../native/ar/grab.h"
using namespace ar;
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
int main() {
    rays(); pinch(); quiet(); move(); scaleAndTurn(); trackingLoss(); lossThroughFilter();
    std::printf("%d checks, %d failed\n", checks, failed);
    return failed != 0;
}
