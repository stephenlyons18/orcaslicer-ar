// Host tests of the hints beside the hands, and of the hand's shape that the line around it is drawn from. Run: tests/run.sh
#include <cstdio>
#include "../native/ar/hints.h"
#include "../native/xr/hand_shape.h"
#include "../native/xr/hands.h"
using namespace ar;
static int failed = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { ++failed; std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)
static const float dt = 1 / 72.f;

static void hints() {
    const auto frames = [](Hints& h, int hand, Spot s, bool doing, float seconds) { int n = 0; for (float t = 0; t < seconds; t += dt) n += h.update(hand, s, doing, dt) == s; return n; };
    { Hints h; CHECK(frames(h, 1, Spot::ObjectNear, false, 0.3f) == 0); frames(h, 1, Spot::None, false, 0.1f); CHECK(frames(h, 1, Spot::ObjectNear, false, 0.3f) == 0); }   // passing by
    { Hints h; CHECK(frames(h, 1, Spot::ObjectNear, false, 2) > 72); CHECK(frames(h, 1, Spot::ObjectNear, false, 5) < 5 * 72); CHECK(frames(h, 1, Spot::ObjectNear, false, 5) == 0); }     // resting there, and it goes by itself
    { Hints h; frames(h, 0, Spot::Bed, false, 1); CHECK(frames(h, 0, Spot::Bed, true, 1) == 0); CHECK(frames(h, 0, Spot::Bed, false, 1) == 0); }                                      // it is being done
    { Hints h; for (int k = 0; k < Hints::kLearned; ++k) { frames(h, 1, Spot::Window, false, 1); frames(h, 1, Spot::Window, true, 0.2f); frames(h, 1, Spot::None, false, 0.1f); }
      CHECK(frames(h, 1, Spot::Window, false, 3) == 0); CHECK(frames(h, 1, Spot::Bed, false, 2) > 0); h.set(true);           // learned: quiet; the others are not
      frames(h, 1, Spot::None, false, 0.1f); CHECK(frames(h, 1, Spot::Window, false, 3) > 0); }                                                                                          // switched on again: explained again
    { Hints h; h.set(false); for (int s = 1; s < (int)Spot::Count; ++s) CHECK(frames(h, 1, Spot(s), false, 2) == 0); }                                                                    // switched off
    { Hints h; int shown = 0; for (int k = 0; k < 8; ++k) { shown += frames(h, 1, Spot::ObjectHeld, true, 1.5f) > 0; frames(h, 1, Spot::None, false, 0.2f); } CHECK(shown == Hints::kLearned); }     // while it holds: what the other hand could do
    // hands and controllers are told the same things, each in its own words; nothing is too long to read at a glance
    for (int s = 1; s < (int)Spot::Count; ++s) for (int grip = 0; grip < 2; ++grip) {
        const std::string a = hintText(Spot(s), true), b = hintText(Spot(s), false, grip); if (Spot(s) != Spot::ObjectPole && Spot(s) != Spot::Keys) { CHECK(!a.empty()); CHECK(!b.empty()); }
        for (const std::string& t : {a, b}) { size_t line = 0, rows = 1; for (char c : t) { if (c == '\n') { line = 0; ++rows; } else ++line; CHECK(line <= 46); CHECK(c == '\n' || (c >= 32 && c < 127)); } CHECK(rows <= 2); }
        CHECK(a.find("rigger") == std::string::npos && a.find("Stick") == std::string::npos && b.find("inch") == std::string::npos && b.find("ist:") == std::string::npos); if (!grip) CHECK(b.find("rip") == std::string::npos);
    }
}

static void shape() {
    using namespace oxr;
    for (bool left : {false, true}) for (float fist : {0.f, 1.f}) for (float pinch : {0.f, 1.f}) {
        HandInput h; syntheticHand(h, Pose{{0.2f, 1.2f, -0.4f}, lookRot({0.2f, -0.2f, -1}), 1}, left, pinch, fist);
        const std::vector<Limb> l = handLimbs(h); CHECK(l.size() > 20);
        for (const Limb& k : l) CHECK(k.ra > 0.003f && k.ra < 0.04f && k.rb > 0.003f && k.rb < 0.04f);
        std::vector<float> v, t; limbMesh(l, h.joints[JWrist].pos, h.joints[JMiddleMeta].pos - h.joints[JWrist].pos, v); const std::vector<uint16_t> tri = limbTriangles(l.size());
        CHECK(v.size() == l.size() * kLimbRings * kLimbAround * 8 && v.size() < 20000);
        for (uint16_t i : tri) { CHECK((size_t)i * 8 < v.size()); t.insert(t.end(), v.begin() + i * 8, v.begin() + i * 8 + 8); }
        int in = 0, n = 0; float solid = 0;
        for (size_t i = 0; i < t.size(); i += 24) {                         // every side faces outwards, as its corners say
            const V3 a{t[i], t[i + 1], t[i + 2]}, b{t[i + 8], t[i + 9], t[i + 10]}, c{t[i + 16], t[i + 17], t[i + 18]}, f = cross(b - a, c - a), m{t[i + 3] + t[i + 11] + t[i + 19], t[i + 4] + t[i + 12] + t[i + 20], t[i + 5] + t[i + 13] + t[i + 21]};
            if (len(f) < 1e-10f) continue;
            ++n; in += dot(f, m) < 0; for (int k = 0; k < 24; ++k) CHECK(std::isfinite(t[i + k])); solid = std::max(solid, t[i + 6]);
            CHECK(len(a - h.joints[JPalm].pos) < 0.25f);
        }
        CHECK(n > 1000 && in == 0 && solid == 1);
        // the skin is where the joints are: every fingertip lies within its own finger, close to the end
        for (int tip : {JThumbTip, JIndexTip, JMiddleTip, JRingTip, JLittleTip}) { float d = 1; for (const Limb& k : l) { const V3 ab = k.b - k.a; const float u = std::min(1.f, std::max(0.f, dot(h.joints[tip].pos - k.a, ab) / std::max(1e-9f, dot(ab, ab)))); d = std::min(d, len(h.joints[tip].pos - (k.a + ab * u)) - (k.ra + (k.rb - k.ra) * u)); } CHECK(d < 0.001f && d > -0.02f); }
    }
    HandInput none; CHECK(handLimbs(none).empty());                         // all joints in one place: nothing to draw
}

int main() { hints(); shape(); std::printf("%d checks, %d failed\n", checks, failed); return failed != 0; }
