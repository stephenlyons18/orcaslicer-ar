#include "interaction.h"
#include <algorithm>
#include <cstdio>
#include "canvas.h"
#include "hand_shape.h"

namespace oxr {

static const V3 kAt{0.30f, 0.70f, 1.f}, kHeld{0.35f, 0.88f, 0.55f};      // at something; holding it. The same for hands, controllers, rays, buttons and the bed
static V3 forward(const Pose& p) { return rotate(p.rot, V3{0, 0, -1}); }
static Pose unscaled(const Pose& p) { return Pose{p.pos, p.rot, 1}; }
static const float kTrueScale = 0.001f;              // scene mm -> world m
static const float kBadgeW = 1.10f, kBadgeH = 0.06f; static const int kBadgePx = 2000;   // badge size (m), pixels per metre
static const int kBadgeBtnW[8] = {270, 316, 220, 384, 96, 96, 130, 170};           // its buttons (px): real size, passthrough, volume, where to edit, smaller, larger, flat, hints
static const float kBarH = 0.045f, kBarGap = 0.008f;                             // the bar over the window (m)
static const float kBedReach = 0.06f, kBedOver = 0.07f, kBedUnder = 0.10f, kBedEdge = 0.025f;       // m beside, over and under the bed where a hand is at it
static Q facing(V3 from, V3 to) {                      // yaw-only rotation whose +Z points from `to` back to `from`
    V3 d = from - to; d.y = 0; if (len(d) < 1e-4f) d = {0, 0, 1};
    d = norm(d); return axisAngle({0, 1, 0}, std::atan2(d.x, d.z));
}

/** Ray against a w x h rectangle centred on `rect` (local X right, Y up): distance and 0..1 coordinates (v down). */
static bool rectRay(const Pose& aim, const Pose& rect, float w, float h, float* t, float* u, float* v, bool clamp) {
    V3 n = rotate(rect.rot, {0, 0, 1}), d = forward(aim);
    float den = dot(d, n); if (std::fabs(den) < 1e-5f) return false;
    float tt = dot(rect.pos - aim.pos, n) / den; if (tt <= 0) return false;
    V3 local = rotate(conj(rect.rot), aim.pos + d * tt - rect.pos);
    float uu = local.x / w + 0.5f, vv = 0.5f - local.y / h;
    if (!clamp && (uu < 0 || uu > 1 || vv < 0 || vv > 1)) return false;
    *t = tt; *u = std::max(0.f, std::min(1.f, uu)); *v = std::max(0.f, std::min(1.f, vv));
    return true;
}

bool Interaction::hasScene() const {
    V3 a, b; return host.on ? (host.bounds && host.bounds(&a, &b)) : !scene.empty();
}
V3 Interaction::sceneMin() const { V3 a, b; if (host.on) { if (host.bounds && host.bounds(&a, &b)) return a; return {}; } return scene.min; }
V3 Interaction::sceneMax() const { V3 a, b; if (host.on) { if (host.bounds && host.bounds(&a, &b)) return b; return {}; } return scene.max; }
/** What the model stands on and scales about: the build plate's centre (the origin), or the host's plate (the middle of
 *  its floor), else the scene's centre. */
static V3 anchorOf(const Interaction& ia) {
    if (ia.plate) return V3{};
    V3 a = ia.sceneMin(), b = ia.sceneMax();
    return ia.host.on ? V3{(a.x + b.x) / 2, (a.y + b.y) / 2, a.z} : (a + b) * 0.5f;
}

void Interaction::placeModel(const Pose& head) {
    V3 f = forward(head); f.y = 0; f = len(f) > 1e-3f ? norm(f) : V3{0, 0, -1};
    V3 right = cross(f, V3{0, 1, 0});
    float yaw = std::atan2(-f.x, -f.z);
    // the scene is Z-up, OpenXR is Y-up: turn the model upright, then face the viewer
    Q upright = axisAngle({1, 0, 0}, -1.5707963f);
    if (host.on) {
        // the plate on a table in front of the viewer, below the window, at its real size (a print is small)
        if (!hasScene()) return;
        V3 target = head.pos + f * 0.62f + V3{0, -0.48f, 0};
        model = {V3{}, qnorm(axisAngle({0, 1, 0}, yaw) * upright), kTrueScale};
        model.pos = target - apply(model, anchorOf(*this));
        placedEmpty = false; placeHead = head; placed = true;
        hover[0] = hover[1] = {};
        return;
    }
    if (panel.sheets.empty()) {
        if (scene.empty()) return;
        // to the right of the UI panel, ~40 cm across
        float r = std::max(scene.radius(), 1e-3f);
        V3 target = head.pos + f * 0.75f + right * 0.32f + V3{0, -0.2f, 0};
        model = {V3{}, qnorm(axisAngle({0, 1, 0}, yaw) * upright), 0.2f / r};
        model.pos = target - apply(model, scene.center());
    } else {
        // the origin on a table in front of the viewer, below the tool bars, everything within ~28 cm of it
        model = {head.pos + f * 0.75f + V3{0, -0.42f, 0}, qnorm(axisAngle({0, 1, 0}, yaw) * upright), 1};
        fitScale();
    }
    placedEmpty = scene.empty(); placeHead = head; placed = true;
    hover[0] = hover[1] = {};
    if (!hostSelection) selected.clear();
}

void Interaction::fitScale() {
    // everything within ~28 cm of the origin, which stays put
    float reach = 100;
    if (!scene.empty()) {
        reach = 1e-3f;
        for (int k = 0; k < 8; ++k) reach = std::max(reach, len(V3{k & 1 ? scene.max.x : scene.min.x, k & 2 ? scene.max.y : scene.min.y, k & 4 ? scene.max.z : scene.min.z}));
    }
    model.scale = 0.28f / reach;
}

float Interaction::plateRadius() const {
    float rxy = 0;
    if (!scene.empty()) for (int k = 0; k < 4; ++k)
        rxy = std::max(rxy, std::hypot(k & 1 ? scene.max.x : scene.min.x, k & 2 ? scene.max.y : scene.min.y));
    // 15 to 30 cm in the room: a parts table, not a floor (a part reaching past it overhangs; it stays clear of the bars).
    // At true size a small part keeps a small plate (from 5 cm), so it does not vanish on it.
    float sc = std::max(model.scale, 1e-9f), r = std::max(std::min(rxy * 1.15f, 0.30f / sc), (realSize() ? 0.05f : 0.15f) / sc);
    float g = 1; while (g * 10 < r / 8) g *= 10;                     // round up to whole grid cells (a stable size)
    float step = r / 8 <= g ? g : r / 8 <= 2 * g ? 2 * g : r / 8 <= 5 * g ? 5 * g : 10 * g;
    return std::ceil(r / step) * step;
}

float Interaction::plateGrid() const {
    float r = plateRadius(), g = 1; while (g * 10 < r / 8) g *= 10;
    return r / 8 <= g ? g : r / 8 <= 2 * g ? 2 * g : r / 8 <= 5 * g ? 5 * g : 10 * g;
}

Pose Interaction::platePose() const {                                 // on the XY plane at the origin, 2 mm under the model
    return {apply(model, V3{}) - rotate(model.rot, V3{0, 0, 0.002f}), model.rot, 1};
}

bool Interaction::atBed(V3 p, bool edgeOnly) const {
    if (!hasScene() || inWindow) return false;
    const V3 l = apply(inverse(model), p), a = sceneMin(), b = sceneMax(); const float mm = 1 / std::max(model.scale, 1e-9f), r = kBedReach * mm;
    if (edgeOnly) { const float in = kBedEdge * mm; if (l.x > a.x + in && l.x < b.x - in && l.y > a.y + in && l.y < b.y - in) return false; }
    return l.x > a.x - r && l.x < b.x + r && l.y > a.y - r && l.y < b.y + r && l.z > a.z - kBedUnder * mm && l.z < a.z + kBedOver * mm;
}

void Interaction::resize(int step) {
    static const float sizes[] = {0.25f, 0.33f, 0.5f, 0.75f, 1, 1.5f, 2, 3, 4};
    const float now = model.scale / kTrueScale; float want = 1;
    if (step > 0) { want = sizes[8]; for (int i = 8; i >= 0; --i) if (sizes[i] > now * 1.02f) want = sizes[i]; }
    if (step < 0) { want = sizes[0]; for (int i = 0; i < 9; ++i) if (sizes[i] < now * 0.98f) want = sizes[i]; }
    const V3 c = apply(model, anchorOf(*this)); model.pos = c + (model.pos - c) * (want / now); model.scale = kTrueScale * want;
    bedHold.again();
}

// ---- the bar over the window

float Interaction::barWidth() const { return panel.badgeSheet >= 0 && panel.badgeSheet < (int)panel.sheets.size() ? panel.sheets[panel.badgeSheet].w / panel.sheets[panel.badgeSheet].pxPerM : panel.width; }
Pose Interaction::barPose() const {
    Pose p{panel.pose.pos, panel.pose.rot, 1}; float h = panel.height;
    if (panel.badgeSheet >= 0 && panel.badgeSheet < (int)panel.sheets.size()) { const Sheet& s = panel.sheets[panel.badgeSheet]; p = sheetPose(s); h = s.h / s.pxPerM; }
    p.pos = apply(p, V3{0, h / 2 + kBarGap + kBarH / 2, 0});
    return p;
}
bool Interaction::barRay(const Pose& aim, float* t) const { float u, v; return panel.visible && rectRay(aim, barPose(), barWidth(), kBarH, t, &u, &v, false); }
bool Interaction::atBar(V3 p) const {
    if (!panel.visible) return false;
    const Pose b = barPose(); const V3 l = rotate(conj(b.rot), p - b.pos);
    return std::fabs(l.x) < barWidth() / 2 + 0.02f && l.y > -kBarH / 2 && l.y < kBarH / 2 + 0.04f && std::fabs(l.z) < 0.05f;
}
void Interaction::drawBar(Renderer& r, const M4& vp) {
    const bool hot = barHot || windowHold.on; GLuint& tex = barTex[hot];
    if (!r.alive(tex)) {
        const int W = (int)(barWidth() * 1400), H = (int)(kBarH * 1400); Canvas c(W, H);
        if (hot) c.rect(0, 0, W, H, 42, 111, 201, H / 2.f); else c.rect(0, 0, W, H, 40, 46, 54, H / 2.f);
        const std::string t = "HOLD HERE TO MOVE THE WINDOW"; const int tw = Canvas::textWidth(t, 2), x = (W - tw) / 2; c.text(x, (H - 32) / 2, t, 2, 225, 230, 236);
        for (int k = -1; k <= 1; ++k) for (int side : {x - 190, x + tw + 30}) c.rect(side, H / 2 + k * 11 - 2, side + 160, H / 2 + k * 11 + 2, 150, 160, 172);
        tex = r.makeTexture(W, H, c.px.data());
    }
    r.drawPanel(tex, false, barPose(), barWidth(), kBarH, kBarH / 2, vp);
}

std::string Interaction::scaleText() const {
    return realSize() ? "1:1" : std::to_string((int)std::lround(model.scale / kTrueScale * 100)) + "%";
}

Pose Interaction::badgePose() const {                                  // hangs under the panel's (badge sheet's) right-hand corner
    Pose p{panel.pose.pos, panel.pose.rot, 1}; float w = panel.width, h = panel.height;
    if (panel.badgeSheet >= 0 && panel.badgeSheet < (int)panel.sheets.size()) { const Sheet& s = panel.sheets[panel.badgeSheet]; p = sheetPose(s); w = s.w / s.pxPerM; h = s.h / s.pxPerM; }
    p.pos = apply(p, V3{w / 2 - kBadgeW / 2, -h / 2 - 0.018f - kBadgeH / 2, 0});
    return p;
}

int Interaction::badgeLeft(int b) const {                               // from the right: where to edit, larger, real size, smaller, volume, passthrough, hints, flat; -1: not there
    if ((b == 1 && !passthroughAvailable) || (b == 6 && level())) return -1;
    int x = (int)(kBadgeW * kBadgePx);
    if (b == 3 && !onEditInWindow) return -1;
    for (int k : {3, 5, 0, 4, 2, 1, 7, 6}) { x -= 16 + kBadgeBtnW[k]; if (k == b) return x; }
    return -1;
}
V3 Interaction::badgeButton(int b) const { return apply(badgePose(), V3{(badgeLeft(b) + kBadgeBtnW[b] / 2.f) / kBadgePx - kBadgeW / 2, 0, 0}); }

int Interaction::badgeButtonAt(float u) const {
    if (u < 0) return 6;                                               // (the button at the bed)
    const float x = u * kBadgeW * kBadgePx;
    for (int b = 0; b < 8; ++b) if (badgeLeft(b) >= 0 && x >= badgeLeft(b) && x <= badgeLeft(b) + kBadgeBtnW[b]) return b;
    return -1;
}

void Interaction::placePanel(const Pose& head) {
    V3 f = forward(head); f.y = 0; f = len(f) > 1e-3f ? norm(f) : V3{0, 0, -1};
    if (!panel.sheets.empty()) {                                     // the sheets surround the viewer, each in its place
        panel.pose = {head.pos, facing(head.pos, head.pos + f), 1};
        for (Sheet& s : panel.sheets) s.local = s.home;
        return;
    }
    V3 right = cross(f, V3{0, 1, 0});
    V3 c = head.pos + f * 0.95f - right * 0.42f + V3{0, -0.12f, 0};
    panel.pose = {c, facing(head.pos, c), 1};
    // tilt back a little, like a drafting table
    panel.pose.rot = qnorm(panel.pose.rot * axisAngle({1, 0, 0}, -0.12f));
}

bool Panel::solid(float px, float py) const {
    if (mask.empty()) return true;
    int cx = (int)(px / maskScale), cy = (int)(py / maskScale);
    for (int y = cy - 1; y <= cy + 1; ++y) for (int x = cx - 1; x <= cx + 1; ++x)
        if (x >= 0 && y >= 0 && x < maskW && y < maskH && mask[(size_t)y * maskW + x] > 24) return true;
    return false;
}

Sheet Panel::popupSheet(size_t i) const {
    Sheet p; p.x = popups[4 * i]; p.y = popups[4 * i + 1]; p.w = popups[4 * i + 2]; p.h = popups[4 * i + 3];
    int best = -1; float most = 0;
    for (int k = 0; k < (int)sheets.size(); ++k) {
        const Sheet& s = sheets[k];
        float ox = std::min(p.x + p.w, s.x + s.w) - std::max(p.x, s.x), oy = std::min(p.y + p.h, s.y + s.h) - std::max(p.y, s.y);
        if (ox > 0 && oy > 0 && ox * oy > most) { most = ox * oy; best = k; }
    }
    if (best < 0) return p;
    const Sheet& s = sheets[best]; p.pxPerM = s.pxPerM;
    // kept inside that sheet where it fits (a menu dropping from the bars lands at the top of the view area)
    float x = std::max(s.x, std::min(p.x, s.x + s.w - p.w)), y = std::max(s.y, std::min(p.y, s.y + s.h - p.h));
    if (p.w > s.w) x = s.x; if (p.h > s.h) y = s.y;                  // too big: from its top-left corner
    V3 off{((x + p.w / 2) - (s.x + s.w / 2)) / s.pxPerM, ((s.y + s.h / 2) - (y + p.h / 2)) / s.pxPerM, 0.012f * (1 + i)};
    p.local = compose(s.local, Pose{off, Q{}, 1});
    return p;
}

bool Interaction::panelRay(const Pose& aim, float* t, float* px, float* py, bool clamp, int* sheet) const {
    if (!panel.visible) return false;
    if (panel.sheets.empty()) {
        float u, v; if (!rectRay(aim, panel.pose, panel.width, panel.height, t, &u, &v, clamp)) return false;
        *px = u * panel.pxW; *py = v * panel.pxH;
        return true;
    }
    // a drag stays on the sheet it started on; otherwise the nearest sheet with something drawn where the ray meets it
    bool hit = false; int ns = (int)panel.sheets.size(), np = (int)panel.popups.size() / 4;
    auto inPopup = [&](float x, float y) { for (int k = 0; k < np; ++k) { const float* r = &panel.popups[4 * k];
        if (x >= r[0] && y >= r[1] && x < r[0] + r[2] && y < r[1] + r[3]) return true; } return false; };
    for (int i = 0; i < ns + np; ++i) {
        if (clamp && i != pointerSheet) continue;
        Sheet s = i < ns ? panel.sheets[i] : panel.popupSheet(i - ns); float tt, u, v;
        if (!rectRay(aim, sheetPose(s), s.w / s.pxPerM, s.h / s.pxPerM, &tt, &u, &v, clamp) || (hit && tt >= *t)) continue;
        float x = s.x + u * s.w, y = s.y + v * s.h;
        if (!clamp && (!panel.solid(x, y) || (i < ns && inPopup(x, y)))) continue;
        hit = true; *t = tt; *px = x; *py = y; if (sheet) *sheet = i;
    }
    return hit;
}

void Interaction::panelChanged(Renderer& r) {
    uiDirty = true;
    if (!uiLayers && !panel.sheets.empty() && panel.tex && !r.regenerateCopies) panel.sharp = r.mipmappedCopy(panel.tex, panel.external, panel.pxW, panel.pxH, panel.sharp);
}

std::vector<Interaction::UiQuad> Interaction::uiQuads() const {
    std::vector<UiQuad> out;
    if (!panel.visible) return out;
    for (const Sheet& s : panel.sheets) out.push_back({sheetPose(s), s.w / s.pxPerM, s.h / s.pxPerM, s.x, s.y, s.w, s.h, false});
    for (size_t k = 0; k < panel.popups.size() / 4; ++k) { Sheet s = panel.popupSheet(k);
        out.push_back({sheetPose(s), s.w / s.pxPerM, s.h / s.pxPerM, s.x, s.y, s.w, s.h, true}); }
    return out;
}

std::vector<V3> Interaction::uiCursors() const {
    std::vector<V3> out;
    for (int i = 0; i < 2; ++i) if (last[i].active && target[i].panel) out.push_back(last[i].aim.pos + forward(last[i].aim) * target[i].t);
    return out;
}

void Interaction::updateMask(Renderer& r) {
    if (!panel.seeThrough || !panel.tex) return;
    panel.maskW = panel.pxW / Panel::maskScale; panel.maskH = panel.pxH / Panel::maskScale;
    r.readAlpha(panel.tex, panel.external, panel.maskW, panel.maskH, panel.mask);
}

bool Interaction::badgeRay(const Pose& aim, float* t, float* u) const {
    float v; return panel.visible && (hasScene() || plate) && rectRay(aim, badgePose(), kBadgeW, kBadgeH, t, u, &v, false);
}

Interaction::Target Interaction::aimAt(const Pose& aim, int hand) const {
    Target out;
    if (host.on && host.hit && hand >= 0) {
        V3 o, d; modelRay(aim, &o, &d);
        bool thing = false; float t = host.hit(hand, o, d, &thing);
        if (t >= 0) { out.t = t * model.scale; out.elem = {0, 'F', 1}; out.point = o + d * t; out.thing = thing; }
    } else if (!scene.empty()) {
        Pose inv = inverse(model);
        V3 o = apply(inv, aim.pos), d = norm(rotate(inv.rot, forward(aim)));
        Hit f = scene.pick(o, d);
        float maxT = f.mesh >= 0 ? f.t * 1.01f + 1e-3f / model.scale : 1e30f;
        Hit e = scene.pickEdge(o, d, 0.012f, maxT);                     // edges win within ~0.7 degrees
        Hit h = e.mesh >= 0 ? e : f;
        if (h.mesh >= 0) { out.t = h.t * model.scale; out.elem = {h.mesh, e.mesh >= 0 ? 'E' : 'F', h.face}; out.point = h.point; }
    }
    float t, px, py;
    int sh = -1;
    // the UI's surfaces are drawn over the model, so what is on them wins wherever the ray meets them
    if (panelRay(aim, &t, &px, &py, false, &sh) && (t < out.t || panel.seeThrough)) { out = {}; out.panel = true; out.t = t; out.px = px; out.py = py; out.sheet = sh; }
    if (badgeRay(aim, &t, &px) && t < out.t) { out = {}; out.badge = true; out.t = t; out.px = px; }
    if (float u, v; levelShown && !inWindow && rectRay(aim, levelAt, kLevelW, kLevelH, &t, &u, &v, false) && t < out.t) { out = {}; out.badge = true; out.t = t; out.px = -1; }
    if (!out.panel && !out.badge && barRay(aim, &t) && t < out.t) { out = {}; out.bar = true; out.t = t; }
    float ku, kv;
    if (keyboard.visible && rectRay(aim, keyboardPose(), keyboard.w, keyboard.h, &t, &ku, &kv, false)) {     // (drawn over everything)
        out = {}; out.keys = true; out.t = t; out.ku = ku; out.kv = kv;
    }
    return out;
}

void Interaction::modelRay(const Pose& aim, V3* o, V3* d) const {
    Pose inv = inverse(model); *o = apply(inv, aim.pos); *d = norm(rotate(inv.rot, forward(aim)));
}

float Interaction::depthMm(int hand, const Pose& aim) const {
    if (target[hand].elem.valid()) return target[hand].t / model.scale;
    V3 o, d; modelRay(aim, &o, &d); return std::max(len(sceneCenter() - o), 1.f);
}

bool Interaction::pokeAt(V3 tip, float* depth, Pose* aim) const {
    // the window (popups first: they are in front) whose face the fingertip is at, from 4 cm behind it to 5 cm in front
    if (!panel.visible) return false;
    auto at = [&](const Pose& p, float w, float h) {
        V3 l = rotate(conj(p.rot), tip - p.pos);
        if (std::fabs(l.x) > w / 2 || std::fabs(l.y) > h / 2 || l.z < -0.04f || l.z > 0.05f) return false;
        V3 n = rotate(p.rot, {0, 0, 1});
        *depth = l.z; *aim = Pose{tip + n * 0.08f, lookRot(n * -1.f), 1};
        return true;
    };
    if (keyboard.visible && at(keyboardPose(), keyboard.w, keyboard.h)) return true;
    if (levelShown && !inWindow && at(levelAt, kLevelW, kLevelH)) return true;
    if ((hasScene() || plate) && at(badgePose(), kBadgeW, kBadgeH)) return true;
    if (panel.sheets.empty()) return at(panel.pose, panel.width, panel.height);
    for (size_t k = panel.popups.size() / 4; k-- > 0;) { Sheet s = panel.popupSheet(k); if (at(sheetPose(s), s.w / s.pxPerM, s.h / s.pxPerM)) return true; }
    float best = 1e9f; Pose a; float d;
    for (const Sheet& s : panel.sheets) if (at(sheetPose(s), s.w / s.pxPerM, s.h / s.pxPerM) && std::fabs(*depth) < best) { best = std::fabs(*depth); a = *aim; d = *depth; }
    if (best > 1e8f) return false;
    *aim = a; *depth = d; return true;
}

void Interaction::handInput(HandInput hands[2], float dt) {
    for (int i = 0; i < 2; ++i) {
        HandInput& h = hands[i];
        if (!h.active) { poke[i] = {}; steadyAim[i].reset(); continue; }
        if (h.hand) { handGestures(h, headPose, i == 0, gest[i], dt); h.aim = steadyAim[i].update(h.aim, h.closing, gest[i].pinch, dt); }
        else steadyAim[i].reset();
        // the index finger, or the front of a controller, at a window: it touches it, as on a touch screen, no ray (hold.h: Poke). Not while it
        // is closed or holds something: then it only happens to be there
        const V3 tip = h.hand ? h.joints[JIndexTip].pos : h.aim.pos, finger = h.hand ? norm(h.joints[JIndexTip].pos - h.joints[JIndexProx].pos) : forward(h.aim);
        const bool busy = (h.hand ? gest[i].pinch || gest[i].fist : h.select > 0.35f || h.squeeze > 0.35f) || bedHold.holding(i) || (windowHold.on && windowHold.hand == i) || viewHand == i || thingHeld[i] || (pointerHand == i && !poke[i].touching);
        float d = 1; Pose aim; const bool at = !busy && pokeAt(tip, &d, &aim);
        const V3 n = at ? forward(aim) * -1.f : V3{0, 0, 1}; bool touched = poke[i].update(at, !busy, d, tip, n, finger);
        if (at) {
            // (the surface has something there to touch; and a controller's ray goes on until it is as near as a finger)
            const Target t = aimAt(aim, -1); if (!t.panel && !t.keys && !t.badge) { poke[i] = {}; touched = false; if (h.hand) continue; }
            else if (h.hand || touched || (d < 0.03f && dot(finger, n) < -Poke::kFacing)) { h.aim = aim; h.select = touched ? 1.f : 0.f; h.poke = true; h.context = false; }
        }
    }
}

/** Is what a ray meets where its owner looks? What you do not see you do not press. */
bool Interaction::inView(const Target& t, const Pose& aim) const {
    const V3 to = aim.pos + forward(aim) * t.t - headPose.pos; return dot(norm(to), forward(headPose)) > 0.42f;      // 65 degrees aside
}

void Interaction::update(const HandInput in[2], float dt) {
    HandInput hands[2] = {in[0], in[1]};
    handInput(hands, dt);
    if (placedEmpty && hasScene()) placeModel(placeHead);
    bool trig[2], squeeze[2], host = (bool)onViewport;
    const auto holds = [this](int i) { return bedHold.holding(i) || (windowHold.on && windowHold.hand == i); };
    for (int i = 0; i < 2; ++i) {
        // a grip or fist that closes at an object holds it, as a pinch there does
        HandInput& h = hands[i]; squeeze[i] = gripButton[i].update(h.active ? h.noGrip ? h.select : h.squeeze : 0);
        if (squeeze[i] && !prevSqueeze[i] && !h.noGrip && seen[i] && freeHands[i].near && !holds(i) && gripTakes && gripTakes()) gripPress[i] = true;
        if (h.active && !squeeze[i]) gripPress[i] = false;
        if (gripPress[i] && h.active) h.select = 1;
    }
    for (int i = 0; i < 2; ++i) {
        const HandInput& h = hands[i];
        const bool down = h.active && h.select > (prevTrig[i] || stale[i] ? 0.35f : 0.55f);
        if (h.active) stale[i] = down && (stale[i] || !seen[i]);
        seen[i] = h.active; trig[i] = down && !stale[i]; const bool press = trig[i] && !prevTrig[i];
        FreeHand& f = freeHands[i]; f.tracked = h.active; f.bare = h.hand; f.noContext = h.noContext; f.noGrip = h.noGrip; f.stick = h.stickY; f.stickX = h.stickX; f.aim = h.aim; f.grip = unscaled(h.grip);
        f.at = h.hand ? (h.joints[JThumbTip].pos + h.joints[JIndexTip].pos) * 0.5f : h.aim.pos;
        // where the fingers met stays with the palm until they are open: opening them must not drag along what they hold
        if (h.hand && press) pinchAt[i] = apply(inverse(h.grip), f.at);
        else if (h.hand && h.active && (trig[i] || prevTrig[i])) f.at = apply(h.grip, pinchAt[i]);
        if (!h.active || h.poke || inWindow || pointerHand == i || secondHand == i || holds(i)) f.near = false;
        else if (press) f.near = onNear && onNear(i, f.at);                              // where the fingers met
        else if (!trig[i]) { const bool was = f.near; f.near = onNear && (onNear(i, f.at) || (h.hand && onNear(i, h.joints[JIndexTip].pos))); if (f.near && !was) feel(hands, i, 0.15f); }
        target[i] = h.active && !h.noRay && !f.near ? aimAt(h.aim, i) : Target{};
        if (h.active && !f.near && !h.poke && (atBar(f.at) || atBar(h.grip.pos))) { target[i] = {}; target[i].bar = true; target[i].t = 0; }
        if (!h.poke && surfaceOf(target[i]) && !holds(i) && pointerHand != i && !inView(target[i], h.aim)) target[i] = {};
        // a ray that has only just swept onto a button presses nothing: the press counts once it has been there a moment
        if (press && !h.poke && target[i].t > 0 && surfaceOf(target[i]) && (surfaceOf(target[i]) != hand_[i].where || hand_[i].still < 0.05f)) { trig[i] = false; offWindows[i] = false; f.pinch = false; hover[i] = {}; prevStick[i] = h.context; continue; }
        if (press) offWindows[i] = !target[i].panel && !target[i].badge && !target[i].keys && !target[i].bar;
        f.pinch = down && offWindows[i];                       // (stale too: what it held goes on after a short dropout)
        hover[i] = (target[i].panel || host) ? ElemRef{} : target[i].elem;
        // everything back in front of the viewer: only when the button is held, a brush against it moves nothing
        menuT[i] = h.active && h.menu ? menuT[i] + dt : 0; if (menuT[i] <= 0) menuDone[i] = false;
        if (!menuDone[i] && (h.menuHeld || menuT[i] > (h.hand ? 1e9f : 0.5f)) && onMenu) { menuDone[i] = true; feel(hands, i, 0.6f); onMenu(); }
        if (h.active && h.context && !prevStick[i]) {
            // B / Y: a right click, on the window or on what the ray points at in the room
            if (target[i].panel) { if (onPanelPointer) onPanelPointer(PanelRightClick, target[i].px, target[i].py); }
            else if (onContextMenu) { V3 o, d; modelRay(h.aim, &o, &d); onContextMenu(o, d); }
        }
        prevStick[i] = h.active && h.context;
    }
    // ---- the app's view: a pressed trigger off the panel is a finger on it, a ray pointing into the scene a hovering mouse
    if (host) {
        if (viewHand >= 0) {
            int i = viewHand; V3 o, d; modelRay(hands[i].aim, &o, &d);
            if (trig[i] && hands[i].active) onViewport(1, o, d, 0);
            else { onViewport(2, o, d, 0); viewHand = -1; }
        }
        if (viewHand < 0 && pointerHand < 0) for (int i : {1, 0})
            if (trig[i] && !prevTrig[i] && !target[i].panel && !target[i].badge && !target[i].bar && !target[i].keys && !holds(i) && !(hands[i].noGrip && !freeHands[i].near && atBed(freeHands[i].at, true))) {
                V3 o, d; modelRay(hands[i].aim, &o, &d); viewHand = i; viewHover = false;
                if (target[i].elem.valid()) feel(hands, i, 0.3f);
                onViewport(0, o, d, depthMm(i, hands[i].aim)); break;
            }
        int hv = -1;
        if (viewHand < 0) for (int i : {1, 0}) if (hands[i].active && !trig[i] && !target[i].panel && !target[i].badge && !target[i].bar && !target[i].keys && !holds(i)) { hv = i; break; }
        if (hv >= 0) { V3 o, d; modelRay(hands[hv].aim, &o, &d); onViewport(3, o, d, depthMm(hv, hands[hv].aim)); viewHover = true; }
        else if (viewHover && viewHand < 0) { onViewport(4, V3{}, V3{}, 0); viewHover = false; }
        if (onHands) onHands(dt);
    }
    // ---- the keyboard: each hand types for itself
    if (onKeyboard) for (int i = 0; i < 2; ++i) {
        const bool over = keyboard.visible && target[i].keys; if (over) { keysU[i] = target[i].ku; keysV[i] = target[i].kv; }
        if (over && trig[i] && !prevTrig[i]) { keysDown[i] = true; feel(hands, i, 0.3f); onKeyboard(i, 0, keysU[i], keysV[i]); }
        else if (keysDown[i]) { if (trig[i] && over) onKeyboard(i, 1, keysU[i], keysV[i]); else { keysDown[i] = false; onKeyboard(i, 2, keysU[i], keysV[i]); } }
        else if (over) onKeyboard(i, 3, keysU[i], keysV[i]);
        else if (keysOver[i]) onKeyboard(i, 4, 0, 0);
        keysOver[i] = over;
    }
    // ---- the panel: one touch pointer, owned by the hand that pressed
    if (pointerHand >= 0) {
        int i = pointerHand; float t, px, py;
        if (!trig[i] || !hands[i].active) { if (onPanelPointer) onPanelPointer(PanelUp, hoverX, hoverY); pointerHand = -1; }
        else if (panelRay(hands[i].aim, &t, &px, &py, true, &pointerSheet)) { hoverX = px; hoverY = py; if (onPanelPointer) onPanelPointer(PanelMove, px, py); }
    }
    if (secondHand >= 0) {
        const int i = secondHand; float t, px, py;
        const bool on = trig[i] && pointerHand >= 0;              // the first finger lifted: both do, or its touch would jump to this one
        if (on && panelRay(hands[i].aim, &t, &px, &py, true, &secondSheet)) { secondX = px; secondY = py; }
        if (onPanelSecond) onPanelSecond(on ? PanelMove : PanelUp, secondX, secondY);
        if (!on) secondHand = -1;
    } else if (pointerHand >= 0 && onPanelSecond) {
        const int i = 1 - pointerHand;
        if (trig[i] && !prevTrig[i] && target[i].panel && !holds(i)) {
            secondHand = i; secondX = target[i].px; secondY = target[i].py; secondSheet = target[i].sheet; feel(hands, i, 0.3f); onPanelSecond(PanelDown, secondX, secondY);
        }
    }
    if (pointerHand < 0) {
        for (int i : {1, 0}) if (trig[i] && !prevTrig[i] && target[i].panel && !holds(i)) {
            pointerHand = i; hoverX = target[i].px; hoverY = target[i].py; pointerSheet = target[i].sheet;
            if (onPanelPointer) onPanelPointer(PanelDown, hoverX, hoverY);
            feel(hands, i, 0.3f);
            break;
        }
    }
    int hv = pointerHand >= 0 ? pointerHand : (target[1].panel ? 1 : target[0].panel ? 0 : -1);
    if (pointerHand < 0) {
        if (hv >= 0) {
            if (hv != hoverHand || std::fabs(target[hv].px - hoverX) + std::fabs(target[hv].py - hoverY) > 0.5f) {
                hoverX = target[hv].px; hoverY = target[hv].py; if (onPanelPointer) onPanelPointer(PanelHover, hoverX, hoverY);
            }
            if (std::fabs(hands[hv].stickY) > 0.2f && onPanelPointer) onPanelPointer(PanelScroll, hoverX, hands[hv].stickY * dt * 12.f);
        } else if (hoverHand >= 0 && onPanelPointer) onPanelPointer(PanelLeave, hoverX, hoverY);
    }
    hoverHand = hv;

    // ---- the window, by its bar; the bed, by a hand that closes at it
    const int badgeSheet = panel.badgeSheet; const bool sheet = badgeSheet >= 0 && badgeSheet < (int)panel.sheets.size();
    for (int i = 0; i < 2; ++i) if (!windowHold.on && target[i].bar && ((trig[i] && !prevTrig[i]) || (squeeze[i] && !prevSqueeze[i] && seen[i])) && !bedHold.holding(i)) {
        windowHold.begin(i, unscaled(hands[i].aim), unscaled(hands[i].grip), target[i].t, sheet ? sheetPose(panel.sheets[badgeSheet]) : panel.pose, headPose.pos);
        feel(hands, i, 0.6f);
    }
    if (windowHold.on) {
        const int i = windowHold.hand; Pose w = sheet ? sheetPose(panel.sheets[badgeSheet]) : panel.pose;
        if (windowHold.update(hands[i].active, trig[i] || squeeze[i], unscaled(hands[i].aim), unscaled(hands[i].grip), headPose.pos, w, dt)) {
            w.scale = 1; if (sheet) panel.sheets[badgeSheet].local = compose(inverse(Pose{panel.pose.pos, panel.pose.rot, 1}), w); else panel.pose = w;
        } else feel(hands, i, 0.3f);
    }
    HoldHand hh[2]; bool hot = false;
    for (int i = 0; i < 2; ++i) {
        const HandInput& h = hands[i]; hh[i].tracked = h.active; hh[i].grip = unscaled(h.grip); hh[i].closed = squeeze[i] && !gripPress[i];
        hh[i].at = h.active && !h.poke && !freeHands[i].near && !target[i].bar && !holds(i) && pointerHand != i && viewHand != i && (atBed(freeHands[i].at, h.noGrip) || (!h.noGrip && atBed(h.grip.pos)));
        hot = hot || hh[i].at;
    }
    if (hot && !bedHot) for (int i = 0; i < 2; ++i) if (hh[i].at) feel(hands, i, 0.15f);
    bedHot = hot;
    const bool held[2] = {bedHold.holding(0), bedHold.holding(1)};
    bedHold.update(hh, model, kTrueScale, dt);
    if (levelling) {                                                   // back to level, about its middle, in a moment
        if (bedHold.holding() || level()) levelling = false;
        const V3 c = apply(model, anchorOf(*this)); const Q to = levelled(model.rot), all = qnorm(to * conj(model.rot)), step = tiltOf(model.rot) < 0.02f ? all : slerpFrom(all, 1 - std::exp(-dt * 12));
        if (levelling) { model.pos = c + rotate(step, model.pos - c); model.rot = qnorm(step * model.rot); }
    }
    for (int i = 0; i < 2; ++i) if (bedHold.holding(i) != held[i]) feel(hands, i, held[i] ? 0.3f : 0.6f);

    for (int i = 0; i < 2; ++i) {
        const HandInput& h = hands[i];
        const bool trigStart = trig[i] && !prevTrig[i];
        if (trigStart && pointerHand != i) {
            triggerT[i] = 0; triggerStart[i] = h.aim.pos;
            triggerOnModel[i] = !target[i].panel && !target[i].badge && !target[i].keys && !target[i].bar; triggerOnBadge[i] = target[i].badge;
        }
        if (trig[i]) triggerT[i] += dt;
        // a short trigger press that did not move = click: pick what the ray is on
        if (!host && !trig[i] && prevTrig[i] && triggerOnModel[i] && triggerT[i] < 0.35f && len(h.aim.pos - triggerStart[i]) < 0.02f) {
            ElemRef e = target[i].panel ? ElemRef{} : target[i].elem;
            if (onPick) onPick(e, target[i].point);
            if (!hostSelection) {
                auto it = std::find(selected.begin(), selected.end(), e);
                if (!e.valid()) selected.clear(); else if (it != selected.end()) selected.erase(it); else selected.push_back(e);
            }
            triggerOnModel[i] = false;
        }
        if (!trig[i] && prevTrig[i] && triggerOnBadge[i]) {
            int b = target[i].badge ? badgeButtonAt(target[i].px) : -1;
            if (b == 0) resize(0); else if (b == 4) resize(-1); else if (b == 5) resize(1); else if (b == 1) passthrough = !passthrough; else if (b == 2) volume = !volume; else if (b == 6) levelBed(); else if (b == 7) { hintsOn = !hintsOn; if (onHints) onHints(hintsOn); } else if (b == 3 && onEditInWindow) onEditInWindow(!inWindow);
            if (b >= 0) feel(hands, i, 0.3f);
            triggerOnBadge[i] = false;
        }
        prevTrig[i] = trig[i]; prevSqueeze[i] = squeeze[i];
        // the thumbstick of a hand that holds the bed resizes and turns it
        if (h.active && bedHold.holding(i) && (std::fabs(h.stickX) > 0.2f || std::fabs(h.stickY) > 0.2f)) {
            const V3 c = apply(model, anchorOf(*this)); const float sy = h.stickY * std::fabs(h.stickY), sx = h.stickX * std::fabs(h.stickX);   // eased: a light push is slow
            const float want = std::min(std::max(model.scale * std::exp(sy * dt * 1.2f), BedHold::kMin * kTrueScale), BedHold::kMax * kTrueScale), k = want / model.scale;
            const Q turn = axisAngle(rotate(model.rot, V3{0, 0, 1}), -sx * dt * 1.5f);      // (on the spot, like a turntable, however it is tilted)
            model.rot = qnorm(turn * model.rot); model.scale = want; model.pos = c + rotate(turn, (model.pos - c) * k); bedHold.again();
        }
    }
    badgeHot = target[1].badge ? badgeButtonAt(target[1].px) : target[0].badge ? badgeButtonAt(target[0].px) : -1;
    barHot = target[0].bar || target[1].bar;
    last[0] = hands[0]; last[1] = hands[1];
    whatHandsDo(hands, trig, squeeze, dt);
}

void Interaction::render(Renderer& r, const M4& vp, V3 eye) {
    viewer = eye; bool handsDrawn = false;
    r.upload(scene);
    Lines l;
    bool room = passthroughAvailable && passthrough;               // the real room shows: no floor grid
    r.seeThrough = room;
    for (int x = -10; x <= 10 && !room; ++x) {                        // 4 m floor grid, 20 cm cells
        V3 c = (x == 0) ? V3{0.32f, 0.36f, 0.42f} : V3{0.22f, 0.25f, 0.29f};
        l.add({x * 0.2f, 0, -2}, {x * 0.2f, 0, 2}, c); l.add({-2, 0, x * 0.2f}, {2, 0, x * 0.2f}, c);
    }
    ElemRef hv = onViewport ? hostHover : hover[1].valid() ? hover[1] : hover[0];
    if (!scene.empty()) r.drawScene(scene, model, vp, eye, hv, selected, fade);
    if (host.on && host.draw && hasScene() && !inWindow) {
        r.drawLines(l, vp); l = Lines{};                                       // the floor first: the scene is drawn over it
        // the app's scene for this eye, in model units (mm): the eye's view of the model, without the model's scale
        float s = std::max(model.scale, 1e-9f);
        Pose e{this->eye.pose.pos, this->eye.pose.rot, 1};
        Pose em = compose(inverse(e), Pose{model.pos, model.rot, 1});          // eye <- model (m, unscaled)
        em.pos = em.pos * (1 / s);                                             // mm
        M4 proj = projectionFov(this->eye.left, this->eye.right, this->eye.up, this->eye.down, this->eye.nearM / s, this->eye.farM / s);
        host.draw(fromPose(em), proj, this->eye, this->eye.nearM / s, this->eye.farM / s);
        // the hands among what it drew, by its depth; then its depth goes: the rest is drawn over it
        float n = this->eye.nearM / s, f = this->eye.farM / s; if (host.depthRange) host.depthRange(&n, &f);
        const M4 same = mul(projectionFov(this->eye.left, this->eye.right, this->eye.up, this->eye.down, n * s, f * s), viewFrom(e));
        drawRays(r, same, false); drawHands(r, same, eye, false); handsDrawn = true;
        glDepthMask(GL_TRUE); glClear(GL_DEPTH_BUFFER_BIT);
    }
    if (host.on && hasScene() && !inWindow && (bedHot || bedHold.holding())) {
        // a hand could take hold of the bed now, or holds it: its outline lights up
        const V3 a = sceneMin(), b = sceneMax(); const V3 c = bedHold.holding() ? kHeld : kAt; const float mm = 0.001f / model.scale;
        for (int k = 0; k < 3; ++k) { const float o = (4 + k) * mm, z = a.z + 1.5f * mm; const V3 q[4] = {{a.x - o, a.y - o, z}, {b.x + o, a.y - o, z}, {b.x + o, b.y + o, z}, {a.x - o, b.y + o, z}};
            for (int n = 0; n < 4; ++n) l.add(apply(model, q[n]), apply(model, q[(n + 1) % 4]), c); }
    }
    if (plate) {
        // the build plate: a see-through disc with a grid (bolder every 5 cells) and a rim, then the axes from the origin.
        // The texture depends only on how many cells reach the rim (and the rim's highlight), so zooming reuses a few.
        float R = plateRadius(), g = plateGrid(); int cells = (int)std::lround(R / g);
        int key = cells; GLuint& plateTex = plateTexs[key];
        if (!r.alive(plateTex)) {
            const int N = 512; Canvas c(N, N); float band = std::max(0.1f * cells, 0.6f), px = 2.f * cells / N;   // in cells
            for (int y = 0; y < N; ++y) for (int x = 0; x < N; ++x) {
                float mx = (x + 0.5f) * px - cells, my = cells - (y + 0.5f) * px, rr = std::hypot(mx, my);
                if (rr > cells) continue;
                uint8_t* p = &c.px[(y * N + x) * 4];
                auto set = [&](int r_, int g_, int b_, int a) { p[0] = r_; p[1] = g_; p[2] = b_; p[3] = a; };
                if (rr > cells - band) { set(78, 88, 100, 190); continue; }
                set(34, 39, 46, 120);
                auto on = [&](float v, float step, float w) { float m = std::fabs(std::fmod(std::fabs(v) + step / 2, step) - step / 2); return m < w * px; };
                if (on(mx, 5, 1.2f) || on(my, 5, 1.2f)) set(150, 160, 172, 190);
                else if (on(mx, 1, 0.7f) || on(my, 1, 0.7f)) set(105, 115, 128, 160);
            }
            plateTex = r.makeTexture(N, N, c.px.data());
        }
        float w = 2 * R * model.scale;
        r.drawPanel(plateTex, false, platePose(), w, w, w / 2, vp);
        {   // the grid spacing, lying on the rim nearest the viewer's side of the model (its -Y edge)
            char lab[32]; std::snprintf(lab, sizeof lab, g < 1000 ? "GRID %g MM" : "GRID %g M", g < 1000 ? g : g / 1000);
            auto it = labelTex.find(lab);
            if (it == labelTex.end()) {
                int W = Canvas::textWidth(lab, 2) + 16, H = 36; Canvas cv(W, H); cv.text(8, 2, lab, 2, 235, 238, 242);
                it = labelTex.emplace(lab, std::make_pair(r.makeTexture(W, H, cv.px.data()), std::make_pair(W, H))).first;
            }
            float band = std::max(0.1f * cells, 0.6f) * g * model.scale, lh = band * 0.55f, lw = lh * it->second.second.first / it->second.second.second;
            Pose lp = platePose(); lp.pos = lp.pos + rotate(model.rot, V3{0, -(R * model.scale - band / 2), 0.0005f});
            r.drawPanel(it->second.first, false, lp, lw, lh, 0, vp);
        }
        Lines ax;
        ax.add(apply(model, {0, 0, 0}), apply(model, {R, 0, 0}), {0.90f, 0.30f, 0.30f});
        ax.add(apply(model, {0, 0, 0}), apply(model, {0, R, 0}), {0.35f, 0.80f, 0.35f});
        ax.add(apply(model, {0, 0, 0}), apply(model, {0, 0, 0.35f * R}), {0.35f, 0.55f, 0.95f});
        r.drawLines(ax, vp);
    }
    r.drawLines(l, vp);
    // what the app's view draws over the model: always on top, as on a screen
    glDisable(GL_DEPTH_TEST);
    if (sketchVisible && sketchTex) {
        V3 c[4]; for (int k = 0; k < 4; ++k) c[k] = apply(model, sketchCorners[k]);
        V3 ax = c[1] - c[0], ay = c[0] - c[3]; float w = len(ax), h = len(ay);
        if (w > 1e-6f && h > 1e-6f) {
            V3 x = ax * (1 / w), y = norm(ay - x * oxr::dot(ay, x)), z = cross(x, y);
            r.drawPanel(sketchTex, false, Pose{(c[0] + c[2]) * 0.5f, fromBasis(x, y, z), 1}, w, h, 0, vp);
        }
    }
    if (sketchVisible && sketchLabelTex) for (const SketchLabel& L : sketchLabels) {
        // a dp is ~0.075 degrees: about 3x a phone's, readable at arm's length
        V3 p = apply(model, L.at); float dist = std::max(len(eye - p), 0.05f), k = 0.0013f * dist;
        V3 z = norm(eye - p), x = norm(cross(V3{0, 1, 0}, z)); if (len(x) < 0.5f) x = {1, 0, 0}; V3 y = cross(z, x);
        r.drawPanel(sketchLabelTex, false, Pose{p + x * (L.cx * k) - y * (L.cy * k), fromBasis(x, y, z), 1}, L.w * k, L.h * k, 0, vp, 1, L.uv, true, true);
    }
    if (!overlay.lines.empty()) {
        Lines ol; const auto& v = overlay.lines;
        for (size_t i = 0; i + 8 < v.size(); i += 9) ol.add(apply(model, {v[i], v[i + 1], v[i + 2]}), apply(model, {v[i + 3], v[i + 4], v[i + 5]}), {v[i + 6], v[i + 7], v[i + 8]});
        r.drawLines(ol, vp);
    }
    {   // dots, by size
        const auto& v = overlay.dots; std::map<int, std::vector<float>> bySize;
        for (size_t i = 0; i + 6 < v.size(); i += 7) { V3 p = apply(model, {v[i], v[i + 1], v[i + 2]}); bySize[(int)v[i + 6]].insert(bySize[(int)v[i + 6]].end(), {p.x, p.y, p.z, v[i + 3], v[i + 4], v[i + 5]}); }
        for (auto& [sz, pts] : bySize) r.drawDots(pts, sz * 1.5f, vp);
    }
    glDisable(GL_DEPTH_TEST);                                           // (drawDots turns it back on)
    if (labelTex.size() > 256) { for (auto& [k, t] : labelTex) glDeleteTextures(1, &t.first); labelTex.clear(); }
    if (labelTex.size() > 200) { for (auto& [t, tex] : labelTex) glDeleteTextures(1, &tex.first); labelTex.clear(); }
    for (const auto* list : {&overlay.names, &overlay.labels, &overlay.hints}) for (auto& [p0, text] : *list) {                         // text labels: billboards, under 2 degrees tall
        auto it = labelTex.find(text);
        if (it == labelTex.end()) {
            std::string t = text.substr(0, 48); int W = Canvas::textWidth(t, 2) + 24, H = 44;
            Canvas cv(W, H); cv.rect(0, 0, W, H, 34, 39, 45, 10); cv.text(12, 6, t, 2, 235, 238, 242);
            it = labelTex.emplace(text, std::make_pair(r.makeTexture(W, H, cv.px.data()), std::make_pair(W, H))).first;
        }
        V3 p = apply(model, p0); float dist = std::max(len(eye - p), 0.05f);
        V3 z = norm(eye - p), x = norm(cross(V3{0, 1, 0}, z)); if (len(x) < 0.5f) x = {1, 0, 0}; V3 y = cross(z, x);
        float h = 0.03f * dist, w = h * it->second.second.first / it->second.second.second;
        r.drawPanel(it->second.first, false, Pose{p + x * (w * 0.5f + 0.012f * dist) + y * (h * 0.7f), fromBasis(x, y, z), 1}, w, h, h * 0.25f, vp);
    }
    glEnable(GL_DEPTH_TEST);
    if (panel.visible && panel.tex && !panel.sheets.empty() && !uiLayers) {
        // the UI's surfaces: drawn over the model (as windows over a 3D view), see-through where the UI draws nothing; an
        // opaque window is a thing in the room (what stands in front of it hides it)
        if (panel.seeThrough) glDisable(GL_DEPTH_TEST);
        size_t np = panel.popups.size() / 4;
        for (size_t k = 0; k < np && k < 4; ++k) { const float* p = &panel.popups[4 * k];
            r.holes.insert(r.holes.end(), {p[0] / panel.pxW, p[1] / panel.pxH, (p[0] + p[2]) / panel.pxW, (p[1] + p[3]) / panel.pxH}); }
        auto draw = [&](const Sheet& s) {
            // half a pixel in from the edges, so filtering does not bleed the neighbouring part of the image in
            float uv[4] = {(s.x + 0.5f) / panel.pxW, (s.y + 0.5f) / panel.pxH, (s.w - 1) / panel.pxW, (s.h - 1) / panel.pxH};
            if (panel.sharp) r.drawPanel(panel.sharp, false, sheetPose(s), s.w / s.pxPerM, s.h / s.pxPerM, 0, vp, 1, uv, panel.seeThrough, panel.external);
            else r.drawPanel(panel.tex, panel.external, sheetPose(s), s.w / s.pxPerM, s.h / s.pxPerM, 0, vp, 1, uv, panel.seeThrough);
        };
        for (const Sheet& s : panel.sheets) draw(s);
        r.holes.clear();
        for (size_t k = 0; k < np; ++k) draw(panel.popupSheet(k));
        glEnable(GL_DEPTH_TEST);
    } else if (panel.visible && panel.tex && panel.sheets.empty()) {
        // a dark back plate with a slim border, then the UI itself
        static GLuint plate = 0;
        if (!plate) { const unsigned char px[4] = {14, 17, 21, 255}; plate = r.makeTexture(1, 1, px); }
        Pose back = panel.pose; back.pos = back.pos - rotate(back.rot, {0, 0, 0.004f});
        r.drawPanel(plate, false, back, panel.width + 0.02f, panel.height + 0.02f, 0.03f, vp);
        r.drawPanel(panel.tex, panel.external, panel.pose, panel.width, panel.height, 0.022f, vp);
    }
    if (keyboard.visible && keyboard.tex) r.drawPanel(keyboard.tex, false, keyboardPose(), keyboard.w, keyboard.h, 0.012f, vp, 1, nullptr, true);
    if (panel.visible) drawBar(r, vp);
    if (panel.visible && (hasScene() || plate)) {
        // the badge: "BED 1:1   [PASSTHROUGH] [VOLUME] [-] [REAL SIZE] [+] [EDIT IN WINDOW]"
        const std::string ratio = scaleText(); const bool real = realSize();
        std::string key = ratio + "|" + std::to_string(badgeHot) + (level() ? "" : "F") + (hintsOn ? "H" : "h") + (passthroughAvailable ? passthrough ? "R" : "r" : "") + (volume ? "V" : "v") + (inWindow ? "W" : "w");
        if (key != badgeDrawn || !r.alive(badgeTex)) {
            int W = (int)(kBadgeW * kBadgePx), H = (int)(kBadgeH * kBadgePx);
            Canvas c(W, H); c.rect(0, 0, W, H, 14, 17, 21);
            c.text(28, (H - 48) / 2, "BED", 3, 138, 150, 163);
            if (real) c.text(116, (H - 64) / 2, "1:1", 4, 110, 200, 140); else c.text(116, (H - 64) / 2, ratio, 4, 235, 238, 242);
            auto pill = [&](int x0, int bw, const std::string& label, bool on, bool hot) {
                // on: filled blue; off: outlined grey
                if (on) c.rect(x0, 14, x0 + bw, H - 14, hot ? 58 : 42, hot ? 125 : 111, hot ? 221 : 201, (H - 28) / 2);
                else { c.rect(x0, 14, x0 + bw, H - 14, hot ? 96 : 70, hot ? 104 : 78, hot ? 114 : 88, (H - 28) / 2);
                       c.rect(x0 + 3, 17, x0 + bw - 3, H - 17, 14, 17, 21, (H - 34) / 2); }
                c.text(x0 + (bw - Canvas::textWidth(label, 3)) / 2, (H - 48) / 2, label, 3, 255, 255, 255);
            };
            pill(badgeLeft(4), kBadgeBtnW[4], "-", false, badgeHot == 4);
            pill(badgeLeft(0), kBadgeBtnW[0], "REAL SIZE", real, badgeHot == 0);
            pill(badgeLeft(5), kBadgeBtnW[5], "+", false, badgeHot == 5);
            if (passthroughAvailable) pill(badgeLeft(1), kBadgeBtnW[1], "PASSTHROUGH", passthrough, badgeHot == 1);
            pill(badgeLeft(2), kBadgeBtnW[2], "VOLUME", volume, badgeHot == 2);
            pill(badgeLeft(7), kBadgeBtnW[7], "HINTS", hintsOn, badgeHot == 7); if (!level()) pill(badgeLeft(6), kBadgeBtnW[6], "FLAT", true, badgeHot == 6);
            if (onEditInWindow) pill(badgeLeft(3), kBadgeBtnW[3], inWindow ? "EDIT IN ROOM" : "EDIT IN WINDOW", true, badgeHot == 3);
            badgeTex = r.makeTexture(W, H, c.px.data(), r.alive(badgeTex) ? badgeTex : 0); badgeDrawn = key;
        }
        r.drawPanel(badgeTex, false, badgePose(), kBadgeW, kBadgeH, kBadgeH / 2, vp);
    }
    if (levelShown && !inWindow && hasScene()) {
        const bool hot = badgeHot == 6; GLuint& tex = levelTex[hot];
        if (!r.alive(tex)) { const int W = 400, H = 128; Canvas c(W, H); c.rect(0, 0, W, H, hot ? 58 : 42, hot ? 125 : 111, hot ? 221 : 201, H / 2); c.text((W - Canvas::textWidth("LAY FLAT", 5)) / 2, (H - 80) / 2, "LAY FLAT", 5, 255, 255, 255); tex = r.makeTexture(W, H, c.px.data()); }
        r.drawPanel(tex, false, levelAt, kLevelW, kLevelH, kLevelH / 2, vp);
    }
    if (cardTex && last[0].active) {                                   // info card floats above the left hand, facing it
        Pose p = unscaled(last[0].grip);
        p.pos = p.pos + rotate(p.rot, {0, 0.09f, -0.02f}); p.rot = qnorm(p.rot * axisAngle({1, 0, 0}, -0.6f));
        float w = 0.16f; r.drawPanel(cardTex, false, p, w, w * cardH / std::max(cardW, 1), 0.01f, vp);
    }
    if (!handsDrawn) { drawRays(r, vp, false); drawHands(r, vp, eye, false); }
    if (!pointersSeparate) renderPointers(r, vp, eye);
}

bool Interaction::setModel(const std::string& name, const std::vector<uint8_t>& glb) {
    GltfModel* m = name == "touch-plus-left" ? &ctrlModel[0] : name == "touch-plus-right" ? &ctrlModel[1] : nullptr;
    if (!m) return false;
    *m = GltfModel{}; std::string err;
    if (!m->load(glb, &err)) { std::fprintf(stderr, "orcaxr: model %s: %s\n", name.c_str(), err.c_str()); return false; }
    return true;
}

void Interaction::whatHandsDo(const HandInput hands[2], const bool trig[2], const bool squeeze[2], float dt) {
    for (int i = 0; i < 2; ++i) {
        const HandInput& h = hands[i]; const Target& t = target[i]; HandState& s = hand_[i]; const FreeHand& f = freeHands[i];
        const bool bed = h.active && !h.poke && !f.near && (bedHold.holding(i) || (!t.panel && !t.keys && !t.badge && !t.bar && (atBed(f.at, h.noGrip) || (!h.noGrip && atBed(h.grip.pos)))));
        s.at = !h.active ? At::Nothing : bedHold.holding(i) ? At::Bed : windowHold.on && windowHold.hand == i ? At::Bar : t.keys ? At::Keys : t.panel || pointerHand == i || secondHand == i ? At::Window : t.badge ? At::Badge : t.bar ? At::Bar
             : thingHeld[i] || f.near || t.thing ? At::Thing : bed ? At::Bed : At::Nothing;
        const bool closed = trig[i] || squeeze[i];
        s.doing = s.at == At::Nothing ? Doing::Free : thingHeld[i] || bedHold.holding(i) || (windowHold.on && windowHold.hand == i) || (closed && (s.at != At::Bed || h.noGrip)) ? Doing::Holding : Doing::At;
        const int where = surfaceOf(t); s.still = where == s.where ? s.still + dt : 0; s.where = where;
        // the button it is at is the app's to tell: until then none
        if (s.at != At::Window || !t.panel) control[i] = {};
        if (h.active && h.hand) { limbMesh(handLimbs(h), h.joints[JWrist].pos, h.joints[JMiddleMeta].pos - h.joints[JWrist].pos, handTris[i]); ++handVersion[i]; }
        // a controller we have no model of: a grip of no maker, never another maker's controller in your hand
        else if (h.active) { const V3 a = h.grip.pos, d = rotate(h.grip.rot, V3{0, 0, 1}); limbMesh({{a - d * 0.045f, a + d * 0.05f, 0.017f, 0.014f}}, a - d, d, handTris[i]); ++handVersion[i]; }
    }
}

void Interaction::drawRays(Renderer& r, const M4& vp, bool windows) {
    Lines l; std::vector<float> dots;
    for (int i = 0; i < 2; ++i) {
        const HandInput& h = last[i]; if (!h.active) continue;
        const Target& t = target[i]; const bool hit = t.panel || t.elem.valid() || t.bar || t.keys || t.badge; const Doing now = hand_[i].doing;
        const V3 lit = now == Doing::Holding ? kHeld : now == Doing::At ? kAt : V3{0.62f, 0.68f, 0.75f};
        if (!h.noRay && !h.poke && !freeHands[i].near) {
            // it starts a little ahead of a bare hand, and ends where it meets something
            const float far = hit ? t.t : h.hand ? 0.8f : 1.5f; const V3 f = forward(h.aim), end = h.aim.pos + f * std::max(0.f, far - 0.002f);
            l.add(h.aim.pos + f * (h.hand ? 0.06f : 0.f), end, lit);
            if (hit && !(windows && uiLayers && t.panel)) for (float c : {end.x, end.y, end.z, lit.x, lit.y, lit.z}) dots.push_back(c);
        } else if (windows && h.poke && !uiLayers && t.panel) { const V3 p = h.aim.pos + forward(h.aim) * t.t, c = poke[i].touching ? kHeld : kAt; for (float v : {p.x, p.y, p.z, c.x, c.y, c.z}) dots.push_back(v); }
    }
    if (windows) {   // the button a hand is at: a frame around it
        for (int i = 0; i < 2; ++i) if (control[i].w > 0 && last[i].active && target[i].panel && target[i].sheet >= 0) {
            const int ns = (int)panel.sheets.size(); if (target[i].sheet >= ns + (int)panel.popups.size() / 4) continue;
            const Sheet s = target[i].sheet < ns ? panel.sheets[target[i].sheet] : panel.popupSheet(target[i].sheet - ns); const Control& c = control[i]; const Pose at = sheetPose(s);
            const float x0 = std::max(c.x, s.x), y0 = std::max(c.y, s.y), x1 = std::min(c.x + c.w, s.x + s.w), y1 = std::min(c.y + c.h, s.y + s.h); if (x1 <= x0 || y1 <= y0) continue;
            const V3 col = hand_[i].doing == Doing::Holding ? kHeld : kAt;
            const auto world = [&](float x, float y) { return apply(at, V3{(x - s.x - s.w / 2) / s.pxPerM, (s.y + s.h / 2 - y) / s.pxPerM, 0.0015f}); };
            for (int k = 0; k < 4; ++k) { const float o = (k - 1) * 0.0006f * s.pxPerM; const V3 q[4] = {world(x0 - o, y0 - o), world(x1 + o, y0 - o), world(x1 + o, y1 + o), world(x0 - o, y1 + o)};
                for (int n = 0; n < 4; ++n) l.add(q[n], q[(n + 1) % 4], col); }
        }
        glEnable(GL_STENCIL_TEST); glStencilMask(0); glStencilFunc(GL_EQUAL, 1, 1);
    }
    r.drawLines(l, vp); r.drawDots(dots, 14.f, vp); glDisable(GL_STENCIL_TEST); glStencilMask(0xFF);
}

/** The windows as depth, and bit 1 of the stencil where they are: what is drawn over them afterwards stays within them. */
void Interaction::windowsDepth(Renderer& r, const M4& vp) {
    if (!r.alive(plainTex)) { const unsigned char px[4] = {255, 255, 255, 255}; plainTex = r.makeTexture(1, 1, px); }
    glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LEQUAL); glDepthMask(GL_TRUE); glStencilMask(0xFF); glClearStencil(0); glClear(GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE); glEnable(GL_STENCIL_TEST); glStencilFunc(GL_ALWAYS, 1, 1); glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
    const auto at = [&](const Pose& p, float w, float h) { r.drawPanel(plainTex, false, p, w, h, 0, vp); glEnable(GL_DEPTH_TEST); };
    if (panel.visible) {
        if (panel.sheets.empty()) at(panel.pose, panel.width, panel.height); else for (const UiQuad& q : uiQuads()) at(q.pose, q.w, q.h);
        if (levelShown && !inWindow) at(levelAt, kLevelW, kLevelH);
        at(barPose(), barWidth(), kBarH); if (hasScene() || plate) at(badgePose(), kBadgeW, kBadgeH);
    }
    if (keyboard.visible) at(keyboardPose(), keyboard.w, keyboard.h);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE); glDisable(GL_STENCIL_TEST); glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
}

void Interaction::drawHands(Renderer& r, const M4& vp, V3 eye, bool windows) {
    if (!windows) { glStencilMask(0xFF); glClearStencil(0); glClear(GL_STENCIL_BUFFER_BIT); }
    const bool room = passthroughAvailable && passthrough;
    // over the windows only a hand that is seen near one
    const auto byWindow = [&](V3 p) {
        const Pose look{eye, lookRot(norm(p - eye)), 1}; const auto on = [&](const Pose& q, float w, float ht) { float t, u, v; const V3 l = rotate(conj(q.rot), p - q.pos); return rectRay(look, q, w + 0.5f, ht + 0.5f, &t, &u, &v, false) || (std::fabs(l.z) < 0.25f && std::fabs(l.x) < w / 2 + 0.25f && std::fabs(l.y) < ht / 2 + 0.25f); };
        if (keyboard.visible && on(keyboardPose(), keyboard.w, keyboard.h)) return true;
        if (!panel.visible) return false;
        if (panel.sheets.empty()) return on(panel.pose, panel.width, panel.height);
        for (const Sheet& s : panel.sheets) if (on(sheetPose(s), s.w / s.pxPerM, s.h / s.pxPerM)) return true;
        return false;
    };
    for (int i = 0; i < 2; ++i) {
        const HandInput& h = last[i]; if (!h.active || (!h.hand && !showControllers) || (windows && !byWindow(h.grip.pos))) continue;
        const Doing now = hand_[i].doing; V3 color = now == Doing::Holding ? kHeld : now == Doing::At ? kAt : V3{0.95f, 0.97f, 1.f};
        if (now == Doing::At && h.hand && h.closing > 0.3f) color = lerp(kAt, kHeld, std::min(1.f, (h.closing - 0.3f) / 0.7f) * 0.7f);      // nearly a pinch
        // its shape, in whatever colours and masks are set
        const bool own = !h.hand && hasDeviceModel && hasDeviceModel(i), model = own || (!h.hand && touchModel[i]);     // (of neither: the grip whatHandsDo made)
        if (!model) {
            if (handTris[i].empty()) continue;
            const size_t pieces = handTris[i].size() / (8 * kLimbRings * kLimbAround); const bool fresh = !r.alive(handMesh[i]);
            r.uploadMesh(handMesh[i], handTris[i], handVersion[i], 8); if (fresh || handMesh[i].indices != (int)pieces * (kLimbRings - 1) * kLimbAround * 6) r.uploadIndices(handMesh[i], limbTriangles(pieces));
        }
        const auto shape = [&] {
            if (!model) { r.fadeUv = true; r.drawMesh(handMesh[i], identity(), vp, eye, V3{0.86f, 0.88f, 0.92f}, 1.f, 0); r.fadeUv = false; }
            else if (own) deviceModel(r, i, vp, eye); else ctrlModel[i].draw(r, h.grip, vp, eye, [&](const std::string& v) {     // its trigger, grip, stick and buttons moving as they are used
                if (v == "xr_standard_trigger_pressed") return h.select;
                if (v == "xr_standard_squeeze_pressed") return h.squeeze;
                if (v == "xr_standard_thumbstick_xaxis_pressed") return (h.stickX + 1) / 2;
                if (v == "xr_standard_thumbstick_yaxis_pressed") return (1 - h.stickY) / 2;     // (WebXR: up is -1)
                if (v == "a_button_pressed" || v == "x_button_pressed") return h.menu ? 1.f : 0.f;
                if (v == "b_button_pressed" || v == "y_button_pressed") return h.context ? 1.f : 0.f;
                return 0.f;
            });
        };
        const float line = std::max(0.0012f, 0.0032f * len(h.grip.pos - eye)); const int in = windows ? 1 : 0, mask = 2 << i;
        const auto shell = [&](const M4& m) { if (!model) { r.fadeUv = true; r.drawMesh(handMesh[i], identity(), m, eye, V3{1, 1, 1}, 1.f, 0); r.fadeUv = false; } else if (own) deviceShell(r, i, m, eye); else ctrlModel[i].drawShell(r, h.grip, m, eye); };
        // the line: the surface pushed out and seen from behind, so it also runs between the fingers
        const float away = 1 + 0.006f / std::max(len(h.grip.pos - eye), 0.1f); M4 behind = identity(); for (int k = 0; k < 3; ++k) behind.m[5 * k] = away;      // (larger about the eye: the same picture, farther off)
        behind.m[12] = eye.x * (1 - away); behind.m[13] = eye.y * (1 - away); behind.m[14] = eye.z * (1 - away); const M4 far = mul(vp, behind);
        const auto around = [&] { glEnable(GL_CULL_FACE); glCullFace(GL_FRONT); r.grow = line; shell(far); r.grow = 0; glDisable(GL_CULL_FACE); };
        glEnable(GL_STENCIL_TEST); glEnable(GL_DEPTH_TEST); r.flat = true;
        glStencilMask(mask); glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
        // 1. where something hides it: only a faint line, so it is never lost
        glDepthFunc(GL_GREATER); glDepthMask(GL_FALSE); glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE); glStencilFunc(GL_EQUAL, in | mask, 1); shell(vp);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE); glEnable(GL_BLEND); glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        r.flatColor = color; r.flatAlpha = 0.4f; glStencilFunc(GL_EQUAL, in, 1 | mask); glStencilOp(GL_KEEP, GL_KEEP, GL_INVERT); around();
        // 2. its own depth, and where it is seen
        // (a model's parts move, its shell does not: its parts bring their own depth, below)
        glDepthFunc(GL_LEQUAL); glDepthMask(GL_TRUE); glStencilMask(0); glStencilFunc(GL_EQUAL, in, 1);
        if (!model) { glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE); shape(); glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE); }
        // 3. itself. In your room you see your own hand where nothing drawn is behind it; over what is drawn a light copy of it stands in
        r.flat = false; glDepthMask(model ? GL_TRUE : GL_FALSE);
        if (room && !windows) { r.fill = 0.55f; r.fillOverOnly = true; } else r.fill = room ? 0.6f : 1.f;
        shape(); r.fill = 1; r.fillOverOnly = false;
        // 4. the line around it
        r.flat = true; r.flatColor = color; r.flatAlpha = 1; glEnable(GL_BLEND); glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA); glDepthMask(GL_TRUE);
        around();
        r.flat = false; glDisable(GL_BLEND); glDepthMask(GL_TRUE); glDisable(GL_STENCIL_TEST); glStencilMask(0xFF); glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
    }
}

/** What a hand could do here, beside it: small, over everything, never between the hand and what it is at. */
void Interaction::drawHints(Renderer& r, const M4& vp, V3 eye) {
    glDisable(GL_DEPTH_TEST);
    for (int i = 0; i < 2; ++i) {
        const std::string& text = handHint[i]; if (text.empty() || !last[i].active) continue;
        auto it = hintTex.find(text);
        if (it == hintTex.end()) {
            std::vector<std::string> rows(1); for (char c : text) if (c == '\n') rows.emplace_back(); else rows.back() += c;
            int wide = 0; for (const std::string& s : rows) wide = std::max(wide, Canvas::textWidth(s, 2));
            const int W = wide + 32, H = 16 + 40 * (int)rows.size(); Canvas cv(W, H); cv.rect(0, 0, W, H, 24, 28, 34, 14);
            for (size_t k = 0; k < rows.size(); ++k) { const size_t c = rows[k].find(':'); int x = 16; const int y = 12 + 40 * (int)k;      // the control itself stands out
                if (c != std::string::npos) { cv.text(x, y, rows[k].substr(0, c), 2, 120, 190, 255); x += Canvas::textWidth(rows[k].substr(0, c), 2); cv.text(x, y, rows[k].substr(c), 2, 235, 238, 242); } else cv.text(x, y, rows[k], 2, 235, 238, 242); }
            it = hintTex.emplace(text, std::make_pair(r.makeTexture(W, H, cv.px.data()), std::make_pair(W, H))).first;
        }
        const V3 p = last[i].hand ? last[i].joints[JWrist].pos : last[i].grip.pos; const float dist = std::max(len(eye - p), 0.25f);
        const V3 x = rotate(headPose.rot, V3{1, 0, 0}), y = rotate(headPose.rot, V3{0, 1, 0}), z = cross(x, y); const float k = 0.00042f * dist, w = it->second.second.first * k, h = it->second.second.second * k;
        // below the wrist and outwards: the fingers and what they reach for stay in view
        r.drawPanel(it->second.first, false, Pose{p - y * (0.05f + h / 2) + x * ((i ? 1.f : -1.f) * w * 0.3f), fromBasis(x, y, z), 1}, w, h, h * 0.12f, vp);
    }
    glEnable(GL_DEPTH_TEST);
}

void Interaction::renderPointers(Renderer& r, const M4& vp, V3 eye) {
    windowsDepth(r, vp); drawRays(r, vp, true); drawHands(r, vp, eye, true); drawHints(r, vp, eye);
}

}  // namespace oxr
