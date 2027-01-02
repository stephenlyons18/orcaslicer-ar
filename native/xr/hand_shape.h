// A hand as a surface: its tracked joints, each as thick as the headset measured it, joined like the limbs of a glove. It fits the hand it
// was measured on, and needs no model. No GL here (tests/hand_shape_test.cpp).
#pragma once
#include <vector>
#include "hands.h"

namespace oxr {

/** One piece between two joints: a tapered tube with round ends. */
struct Limb { V3 a, b; float ra, rb; };

/** The pieces of a hand: fingers, palm, and a short end of the wrist. A headset may say nothing of a joint's thickness: then it is guessed from the hand's size. */
inline std::vector<Limb> handLimbs(const HandInput& h) {
    static const int fingers[5][5] = {{JThumbMeta, JThumbProx, JThumbDist, JThumbTip, -1}, {JIndexMeta, JIndexProx, JIndexInter, JIndexDist, JIndexTip}, {JMiddleMeta, JMiddleProx, JMiddleInter, JMiddleDist, JMiddleTip},
                                      {JRingMeta, JRingProx, JRingInter, JRingDist, JRingTip}, {JLittleMeta, JLittleProx, JLittleInter, JLittleDist, JLittleTip}};
    const float size = len(h.joints[JMiddleProx].pos - h.joints[JWrist].pos);     // ~0.09 m
    const auto radius = [&](int j) {
        const float guess = size * (j == JWrist ? 0.24f : j == JThumbProx ? 0.145f : j == JThumbTip || j == JThumbDist ? 0.115f : j == JIndexMeta || j == JMiddleMeta || j == JRingMeta || j == JLittleMeta || j == JThumbMeta ? 0.15f
                                  : j == JIndexTip || j == JMiddleTip || j == JRingTip || j == JLittleTip ? 0.075f : 0.095f);
        const float r = h.radii[j]; return r > 0.003f && r < 0.04f ? r : guess;
    };
    std::vector<Limb> out; if (size < 0.02f || size > 0.25f) return out;
    const auto add = [&](V3 a, V3 b, float ra, float rb) { out.push_back({a, b, ra, rb}); };
    for (const auto& f : fingers) for (int k = 0; k + 1 < 5 && f[k + 1] >= 0; ++k) {
        float ra = radius(f[k]), rb = radius(f[k + 1]); V3 b = h.joints[f[k + 1]].pos;
        if (k + 2 == 5 || f[k + 2] < 0) b = b - norm(b - h.joints[f[k]].pos) * rb * 0.6f;       // the tip joint is at the skin: the round end reaches just past it
        add(h.joints[f[k]].pos, b, ra, rb);
    }
    // the palm: the spaces between the four bones in it, and its root at the wrist
    for (int f = 1; f < 4; ++f) for (float t : {0.33f, 0.67f}) {
        const int a0 = fingers[f][0], a1 = fingers[f][1], b0 = fingers[f + 1][0], b1 = fingers[f + 1][1];
        add(lerp(h.joints[a0].pos, h.joints[b0].pos, t), lerp(h.joints[a1].pos, h.joints[b1].pos, t), radius(a0), radius(a1) * 0.95f);
    }
    for (int f = 0; f < 5; ++f) add(h.joints[JWrist].pos, h.joints[fingers[f][0]].pos, radius(JWrist) * 0.7f, radius(fingers[f][0]));
    add(h.joints[JThumbMeta].pos, lerp(h.joints[JIndexMeta].pos, h.joints[JIndexProx].pos, 0.45f), radius(JThumbMeta), radius(JIndexMeta) * 0.8f);       // the ball of the thumb
    return out;
}

/** Triangles of the pieces: x y z nx ny nz u v for each corner; u: how opaque (the wrist fades out). */
inline void limbMesh(const std::vector<Limb>& limbs, V3 wrist, V3 towards, std::vector<float>& out, int around = 12) {
    out.clear(); const int caps = 3; towards = norm(towards);
    for (const Limb& l : limbs) {
        const V3 d = l.b - l.a; const float n = len(d); const V3 w = n > 1e-5f ? d * (1 / n) : V3{0, 0, 1}, u = norm(cross(std::fabs(w.y) < 0.9f ? V3{0, 1, 0} : V3{1, 0, 0}, w)), v = cross(w, u);
        // rings from one pole to the other: (sine along the piece, which end)
        struct Ring { V3 c; float r, s; }; std::vector<Ring> rings;
        for (int k = 0; k <= caps; ++k) { const float a = -1.5707963f + 1.5707963f * k / caps; rings.push_back({l.a + w * (std::sin(a) * l.ra), std::cos(a) * l.ra, std::sin(a)}); }
        for (int k = 0; k <= caps; ++k) { const float a = 1.5707963f * k / caps; rings.push_back({l.b + w * (std::sin(a) * l.rb), std::cos(a) * l.rb, std::sin(a)}); }
        const auto corner = [&](const Ring& r, int k) {
            const float a = 6.2831853f * (k % around) / around; const V3 side = u * std::cos(a) + v * std::sin(a), p = r.c + side * r.r, nn = norm(side * std::sqrt(std::max(0.f, 1 - r.s * r.s)) + w * r.s);
            const float solid = std::min(1.f, std::max(0.f, dot(p - wrist, towards) / 0.02f + 0.5f));
            out.insert(out.end(), {p.x, p.y, p.z, nn.x, nn.y, nn.z, solid, 0});
        };
        for (size_t i = 0; i + 1 < rings.size(); ++i) for (int k = 0; k < around; ++k) {
            if (rings[i].r > 1e-6f) { corner(rings[i], k); corner(rings[i], k + 1); corner(rings[i + 1], k); }
            if (rings[i + 1].r > 1e-6f) { corner(rings[i], k + 1); corner(rings[i + 1], k + 1); corner(rings[i + 1], k); }
        }
    }
}

}  // namespace oxr
