// OrcaSlicer AR's render thread: OpenXR session, one GL context for everything. The engine draws its scene straight into
// each eye's image, the app's screens arrive as a SurfaceTexture on a floating panel, and rays from hands or controllers
// become the engine's picks and drags. Results go to ArActivity as the engine's JSON; this side never interprets them.
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <android/asset_manager_jni.h>
#include <android/log.h>
#include <android/native_window_jni.h>
#include <jni.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#include "../engine/orca_ar.h"
#include "../xr/xr_session.h"
#include "grab.h"
#include "keyboard.h"

#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "orca-ar", __VA_ARGS__)
#ifndef GL_TEXTURE_EXTERNAL_OES
#define GL_TEXTURE_EXTERNAL_OES 0x8D65
#endif
#ifndef GL_FRAMEBUFFER_SRGB_EXT
#define GL_FRAMEBUFFER_SRGB_EXT 0x8DB9
#endif
using namespace oxr;

namespace {
constexpr float  kDragStart = 0.012f;      // radians the ray turns (or metres the hand moves) before a press is a drag
constexpr float  kLongPress = 0.7f;       // s a press on the empty plate rests before it opens the menu, as on a touch screen
constexpr float  kReach = 12.f;            // mm in the room: a hand this close to an object is at it
constexpr float  kEdge = 15.f, kScrubStart = 3.f;         // mm in the room: a hand this close to the shown print's top takes hold of it; how far it moves before that follows
constexpr float  kPutDown = 15.f, kReelUp = 0.10f;         // mm in the room: let go this low, a held object stands on the bed; m a hand rises before what its ray holds leaves the bed
constexpr float  kBrushReach = 15.f, kToolReach = 40.f;   // mm in the room: a hand painting a surface; working a tool's handles
constexpr float  kRepeatAfter = 0.45f, kRepeatEvery = 0.08f;   // s: a held key
constexpr double kPixelAngle = 0.0012;     // size of a gizmo "pixel" as seen from the eye, radians

JavaVM* gVm = nullptr; jobject gActivity = nullptr;
std::thread gThread; std::atomic<bool> gRun{false};
int gPanelW = 0, gPanelH = 0;
// the 3D view in the app's window: its surface comes and goes with the screens (UI thread); the render thread draws into it
struct { std::mutex m; std::condition_variable taken; ANativeWindow* window = nullptr; int w = 0, h = 0; bool changed = false; } gView;
std::mutex gStatusLock; std::string gStatus;       // what the app is busy with, shown over the plate
struct Tool { std::string name; float x, y, w, h; };       // a button of the window's toolbar, px on the panel
std::mutex gToolsLock; std::vector<Tool> gTools; std::atomic<int> gToolsSeen{0};
std::atomic<bool> gRedraw{false}; std::atomic<int> gMulti{0}; std::atomic<int> gEdit{-1}, gKeyboard{-1};    // gMulti: "Select multiple objects" is 0 off, 1 on, 2 on and takes out; gEdit: the UI asks for 0 the room, 1 the window

struct App {
    JNIEnv* env = nullptr;
    Interaction ia; Renderer renderer; Headset headset;
    EGLDisplay dpy = EGL_NO_DISPLAY; EGLContext ctx = EGL_NO_CONTEXT; EGLSurface pbuffer = EGL_NO_SURFACE;
    jmethodID mAttach = nullptr, mUpdate = nullptr, mPointer = nullptr, mRoom = nullptr, mResult = nullptr, mExit = nullptr, mSecond = nullptr, mEditing = nullptr, mDrawn = nullptr, mKey = nullptr, mAway = nullptr;
    bool srgbControl = false, havePlate = false;
    V3 plateMin, plateMax; double eyeDistance = 700;
    float hoverX = 0, hoverY = 0;
    // the window's 3D view
    EGLConfig config = nullptr; EGLSurface view = EGL_NO_SURFACE; ANativeWindow* viewWindow = nullptr; int viewW = 0, viewH = 0; bool viewStale = true, animating = false;
    // an object in the hands: grab.h says how far it went, turned and grew, the engine shows that, and does it once at the end
    ar::ObjectGrab hold; int holder = -1, holdObj = -1, holdInst = 0; bool holdable = false, holding = false, felt = false, sized = false;
    V3 holdPoint, holdPivot; float holdHeight = 0, takeWait = 0, pressed_s = 0; double holdSize[3] = {}, holdScale = 1;
    OrcaArLift lift{}; bool lifting = false, tookFloating = false, wasUp = false; float pole = 0, poleHand = 0; V3 takenAt;   // off the bed: what the engine says of it; at the end of a ray: how far along it (m)
    int airObj = -1, airInst = 0; bool hanging = false, knowsTwo = false;                                           // let go in the air: it stays there
    // a tool in the hand: what the press started
    enum Work { Nothing, Painting, Cutting, Layering, Scrubbing } work = Nothing; int workHand = 0; Pose cutHand;
    double brushAt[3] = {}, brushNormal[3] = {}, brushRadius = 0; bool brushShown = false;
    double scrubHand = 0, scrubTop = 0; bool scrubbed = false; float stickHeld = 0, scrubTold = 0; int scrubLayer = -1;      // the print's top layer, and the hand that holds it
    V3 layerPoint, layerFacing; double layerZ = -1; std::string workLabel; float labelsAge = 1; int connectorsSeen = 0, printSeen = 0;
    ar::Keyboard keys; GLuint keysTex = 0; int keyLit[2] = {-1, -1}; bool keyDown[2] = {}; float keyHeld[2] = {}; bool keysStale = false; float frameTime = 0;
    // the ray's press on the scene
    bool pressed = false, dragging = false, selectSent = false, framing = false; V3 pressO, pressD, frameFrom, frameTo; std::string pressHit;
    float engineMs = 0, engineLongest = 0; int frames = 0;

    enum Room { Tap = 0, Menu = 1, Moved = 2, Grab = 3, Framed = 4 };   // ArActivity.onRoom
    void room(Room kind, const std::string& json) {
        jstring s = env->NewStringUTF(json.c_str());
        env->CallVoidMethod(gActivity, mRoom, (jint)kind, s); env->DeleteLocalRef(s);
    }
    template <class F> static std::string text(F call) {
        std::vector<char> buf(4096); int n = call(buf.data(), (int)buf.size());
        return n < (int)buf.size() ? std::string(buf.data()) : std::string("null");   // never pass on cut JSON
    }
    void ray(V3 o, V3 d) {
        const double oo[3] = {o.x, o.y, o.z}, dd[3] = {d.x, d.y, d.z};
        orca_ar_set_ray(oo, dd, eyeDistance, eyeDistance * kPixelAngle);
    }

    /** The ray in the room, plate frame (mm): 0 press 1 drag 2 release 3 hover 4 leave 5 cancel. */
    void pointer(int action, V3 o, V3 d) {
        if (ia.inWindow) return;
        const int by = std::max(0, ia.viewportHand());
        if (action <= 2) eyeRay(by, &o, &d);
        if (work != Nothing) { if (action == 2 || action == 5) endWork(); return; }     // (hands() moves it)
        if (action == 0 && startWork(by)) return;
        if (action == 0) {
            ray(o, d); pressed = true; dragging = selectSent = framing = false; pressed_s = 0; pressO = o; pressD = norm(d);
            const bool holds = orca_ar_tool() <= ORCA_AR_PLACING;
            pressHit = ia.freeHands[by].near && holds ? touched(ia.freeHands[by].at) : text([](char* b, int n) { return orca_ar_pick(b, n); });
            takeUp(by, holds);
        } else if (holdable && !dragging) {               // hold() decides: a tap, a move, or a tool's handle
            if (action == 2 || action == 5) pressed = false;
        } else if (framing) {
            onBed(o, d, &frameTo);                        // (past the horizon: it stays where it was)
            if (action == 2 || action == 5) { pressed = framing = false; if (action == 2) framed(); }
        } else if (action == 1 && pressed) {
            const float turned = len(cross(pressD, norm(d))), moved = len(o - pressO) * ia.model.scale;
            if (!dragging && turned < kDragStart && moved < kDragStart) return;
            if (!dragging) {
                // "Select multiple objects" is on: a pull over the empty bed draws a frame around what to select, or to take out
                if (gMulti && !hit(pressHit) && orca_ar_tool() <= ORCA_AR_PLACING && onBed(pressO, pressD, &frameFrom)) { frameTo = frameFrom; framing = true; return; }
                ray(pressO, pressD);                      // from where it was pressed, so what is held does not slip
                dragging = orca_ar_drag_start() == 1;
                // nothing to drag there yet: select what was pressed, and try again once that has arrived
                if (!dragging && !selectSent) { selectSent = true; room(Grab, pressHit); }
            }
            ray(o, d);
            if (dragging) orca_ar_drag_move();
        } else if (action == 2 && pressed) {
            pressed = false;
            if (dragging) { ray(o, d); orca_ar_drag_move(); room(Moved, text([](char* b, int n) { return orca_ar_drag_end(b, n); })); }
            else if (!selectSent) { ray(pressO, pressD); room(Tap, pressHit); }
            dragging = false;
        } else if (action == 5 && pressed) {              // called off (a second hand joined): what was moved so far stays
            pressed = false;
            if (dragging) room(Moved, text([](char* b, int n) { return orca_ar_drag_end(b, n); }));
            dragging = false;
        }
    }
    /** Where a ray meets the bed's plane, at most a few beds away. */
    bool onBed(V3 o, V3 d, V3* at) const {
        if (d.z > -0.02f || o.z <= 0) return false;
        const V3 p = o + d * (-o.z / d.z), mid = (plateMin + plateMax) * 0.5f; if (len(v3(p.x - mid.x, p.y - mid.y, 0)) > 6 * len(plateMax - plateMin)) return false;
        *at = v3(p.x, p.y, 0); return true;
    }
    void framed() {
        char b[180]; std::snprintf(b, sizeof b, "{\"min\":[%.2f,%.2f],\"max\":[%.2f,%.2f],\"remove\":%s}", std::min(frameFrom.x, frameTo.x), std::min(frameFrom.y, frameTo.y), std::max(frameFrom.x, frameTo.x), std::max(frameFrom.y, frameTo.y), gMulti == 2 ? "true" : "false");
        LOG("a frame %s", b); room(Framed, b);
    }
    void showFrame() {
        if (!framing) return;
        const V3 color = gMulti == 2 ? V3{0.88f, 0.28f, 0.28f} : V3{0.f, 0.59f, 0.53f};
        const float step = 0.0006f / ia.model.scale;       // a band of thin lines: one alone is hard to see
        const V3 lo = v3(std::min(frameFrom.x, frameTo.x), std::min(frameFrom.y, frameTo.y), 0.6f), hi = v3(std::max(frameFrom.x, frameTo.x), std::max(frameFrom.y, frameTo.y), 0.6f);
        for (int n = 0; n < 5; ++n) {
            const float g = n * step; const V3 c[4] = {v3(lo.x - g, lo.y - g, 0.6f), v3(hi.x + g, lo.y - g, 0.6f), v3(hi.x + g, hi.y + g, 0.6f), v3(lo.x - g, hi.y + g, 0.6f)};
            for (int k = 0; k < 4; ++k) { const V3 a = c[k], e = c[(k + 1) % 4]; auto& l = ia.overlay.lines; l.insert(l.end(), {a.x, a.y, a.z, e.x, e.y, e.z, color.x, color.y, color.z}); }
        }
    }
    std::string touched(V3 at) {
        const V3 p = apply(inverse(ia.model), at); const double a[3] = {p.x, p.y, p.z}, reach = kReach * 0.001 / ia.model.scale;
        return text([&](char* b, int n) { return orca_ar_touch(a, reach, b, n); });
    }
    static bool hit(const std::string& json) { return json.find("\"hit\":true") != std::string::npos; }
    static double number(const std::string& json, const char* key, int item = 0) {   // "key":1.5 or the item-th of "key":[...]
        size_t p = json.find(std::string("\"") + key + "\":"); if (p == std::string::npos) return 0;
        p += std::strlen(key) + 3; if (json[p] == '[') ++p;
        while (item-- > 0) { p = json.find(',', p); if (p == std::string::npos) return 0; ++p; }
        return std::strtod(json.c_str() + p, nullptr);
    }

    /** A hand at what it works on points at it from the viewer's eye: a tool's handle is then taken where the fingers are seen. */
    void eyeRay(int i, V3* o, V3* d) const {
        if (!ia.freeHands[i].near) return;
        const Pose inv = inverse(ia.model); *o = apply(inv, ia.headPose.pos); *d = norm(apply(inv, ia.freeHands[i].at) - *o);
    }
    struct BrushRay { double o[3], d[3], from = 0, to = 1e30; };
    BrushRay brushRay(int i) const {
        const Pose inv = inverse(ia.model); const auto& f = ia.freeHands[i];
        V3 o = apply(inv, f.aim.pos), d = norm(rotate(inv.rot, rotate(f.aim.rot, V3{0, 0, -1}))); BrushRay r;
        if (f.near) { eyeRay(i, &o, &d); const double t = len(apply(inv, f.at) - o), reach = kBrushReach * 0.001 / ia.model.scale; r.from = std::max(0., t - reach); r.to = t + reach; }
        const V3 v[2] = {o, d}; for (int k = 0; k < 2; ++k) { double* p = k ? r.d : r.o; p[0] = v[k].x; p[1] = v[k].y; p[2] = v[k].z; }
        return r;
    }
    void handPose(int i, double m[16]) const {                 // rigid, plate frame (mm), column by column
        const Pose inv = inverse(ia.model), &g = ia.freeHands[i].grip; const V3 p = apply(inv, ia.freeHands[i].at);
        const V3 c[3] = {rotate(inv.rot, rotate(g.rot, {1, 0, 0})), rotate(inv.rot, rotate(g.rot, {0, 1, 0})), rotate(inv.rot, rotate(g.rot, {0, 0, 1}))};
        for (int k = 0; k < 3; ++k) { m[4 * k] = c[k].x; m[4 * k + 1] = c[k].y; m[4 * k + 2] = c[k].z; m[4 * k + 3] = 0; }
        m[12] = p.x; m[13] = p.y; m[14] = p.z; m[15] = 1;
    }
    /** Is the hand at something it can work on? Then that goes before what its ray points at. */
    bool nearWork(V3 at) {
        if (ia.inWindow) return false;
        const V3 p = apply(inverse(ia.model), at); const double a[3] = {p.x, p.y, p.z}, mm = 0.001 / ia.model.scale; const int tool = orca_ar_tool();
        double lo[3], hi[3];
        auto around = [&](double reach) {
            if (!orca_ar_selection_box(lo, hi)) return false;
            for (int k = 0; k < 3; ++k) if (a[k] < lo[k] - reach || a[k] > hi[k] + reach) return false;
            return true;
        };
        switch (tool) {
            case ORCA_AR_NO_TOOL: return hit(touched(at));
            case ORCA_AR_PLACING: return hit(touched(at)) || around(kToolReach * mm);
            case ORCA_AR_CUT:     return orca_ar_cut_near(a, kReach * mm) || around(kToolReach * mm);
            case ORCA_AR_PREVIEW: {
                if (!orca_ar_preview_box(lo, hi)) return false;
                for (int k = 0; k < 3; ++k) if (a[k] < lo[k] - kBrushReach * mm || a[k] > hi[k] + kBrushReach * mm) return false;
                return true;
            }
            case ORCA_AR_BRUSH: case ORCA_AR_LAYERS: case ORCA_AR_OTHER_TOOL: return around(kBrushReach * mm);
            default: return false;
        }
    }
    /** A press that a tool in the hand takes: the brush on the object, the cut plane. */
    bool startWork(int i) {
        const int tool = orca_ar_tool(); const auto& f = ia.freeHands[i]; workHand = i;
        if (tool == ORCA_AR_BRUSH) {
            const BrushRay r = brushRay(i); if (!orca_ar_brush_paints()) return false;
            if (!orca_ar_brush_at(r.o, r.d, r.from, r.to, brushAt, brushNormal, &brushRadius)) return false;   // beside it: an ordinary press
            work = Painting; orca_ar_brush_stroke(0, r.o, r.d, r.from, r.to);
        } else if (tool == ORCA_AR_CUT) {
            const V3 p = apply(inverse(ia.model), f.at); const double a[3] = {p.x, p.y, p.z};
            if (!f.near || !orca_ar_cut_near(a, kReach * 0.001 / ia.model.scale)) return false;                // from afar: its handles, by ray
            double m[16]; handPose(i, m); work = Cutting; orca_ar_cut_hold(0, m);
        } else if (tool == ORCA_AR_LAYERS) {
            V3 o, d; aimAt(i, &o, &d); double lo[3], hi[3]; if (!orca_ar_selection_box(lo, hi)) return false;
            if (!f.near) {                                                                                      // by ray: along the height through the point it met
                ray(o, d); const std::string at = text([](char* b, int n) { return orca_ar_pick(b, n); }); if (!hit(at)) return false;
                layerPoint = v3((float)number(at, "point", 0), (float)number(at, "point", 1), (float)number(at, "point", 2));
                layerFacing = v3(d.x, d.y, 0); if (len(layerFacing) < 0.05f) return false; layerFacing = norm(layerFacing);
            }
            work = Layering; layerZ = layerAt(i, lo[2]); orca_ar_layers(0, layerZ);
        } else if (tool == ORCA_AR_PREVIEW) {
            double lo[3], hi[3], top = 0; if (!orca_ar_preview_box(lo, hi)) return false;
            if (!f.near) {
                V3 o, d; aimAt(i, &o, &d); const double t = meets(o, d, lo, hi); if (t <= 0) return false;
                layerPoint = o + d * (float)t; layerFacing = v3(d.x, d.y, 0); if (len(layerFacing) < 0.05f) return false; layerFacing = norm(layerFacing);
            }
            if (!orca_ar_preview_top(ORCA_AR_TOP_READ, 0, &scrubLayer, &top)) return false;
            // at the top edge: that is taken hold of, and nothing jumps; elsewhere the print is shown up to there
            scrubHand = layerAt(i, 0); const bool edge = std::fabs(scrubHand - top) < kEdge * 0.001 / ia.model.scale; scrubTop = edge ? top : scrubHand; scrubbed = false; stickHeld = scrubTold = 0;
            if (!edge) { top = scrubHand; orca_ar_preview_top(ORCA_AR_TOP_PUT, 0, &scrubLayer, &top); }
            work = Scrubbing; scrubLabel();
        } else return false;
        ia.objectHeld = true; return true;
    }
    void moveWork() {
        if (work == Nothing || !ia.freeHands[workHand].tracked) return;                 // out of sight: it stays where it was
        if (work == Painting) { const BrushRay r = brushRay(workHand); orca_ar_brush_stroke(1, r.o, r.d, r.from, r.to); }
        else if (work == Scrubbing) scrub();
        else if (work == Layering) { double lo[3], hi[3]; if (orca_ar_selection_box(lo, hi)) { layerZ = layerAt(workHand, lo[2]); orca_ar_layers(1, layerZ); } }
        else { double m[16]; handPose(workHand, m); orca_ar_cut_hold(1, m); cutLabel(); }
    }
    void aimAt(int i, V3* o, V3* d) const {
        const Pose inv = inverse(ia.model); const auto& f = ia.freeHands[i];
        *o = apply(inv, f.aim.pos); *d = norm(rotate(inv.rot, rotate(f.aim.rot, V3{0, 0, -1}))); eyeRay(i, o, d);
    }
    double layerAt(int i, double foot) const {                  // the height a hand is at: its fingertips, or its ray at the object
        if (ia.freeHands[i].near) return std::max(0., apply(inverse(ia.model), ia.freeHands[i].at).z - foot);
        V3 o, d; aimAt(i, &o, &d); const float along = oxr::dot(d, layerFacing); if (along < 0.02f) return std::max(0., layerZ);
        return std::max(0., (double)(o + d * (oxr::dot(layerPoint - o, layerFacing) / along)).z - foot);
    }
    /** How far along a ray meets a box from outside; 0: it does not. */
    static double meets(V3 o, V3 d, const double lo[3], const double hi[3]) {
        const float oo[3] = {o.x, o.y, o.z}, dd[3] = {d.x, d.y, d.z}; double in = 0, out = 1e9;
        for (int k = 0; k < 3; ++k) {
            if (std::fabs(dd[k]) < 1e-6f) { if (oo[k] < lo[k] || oo[k] > hi[k]) return 0; continue; }
            const double a = (lo[k] - oo[k]) / dd[k], b = (hi[k] - oo[k]) / dd[k]; in = std::max(in, std::min(a, b)); out = std::min(out, std::max(a, b));
        }
        return in < out ? in : 0;
    }
    /** The print's top layer follows the hand that holds it; the stick of that hand goes layer by layer. */
    void scrub() {
        const double h = layerAt(workHand, 0), slack = kScrubStart * 0.001 / ia.model.scale; const float stick = ia.freeHands[workHand].stick; const int was = scrubLayer; double z = 0;
        if (std::fabs(stick) > 0.5f) {
            const bool first = stickHeld == 0; stickHeld += frameTime;
            if (first || stickHeld > kRepeatAfter) { if (!first) stickHeld -= kRepeatEvery; orca_ar_preview_top(ORCA_AR_TOP_STEP, stick > 0 ? 1 : -1, &scrubLayer, &z); scrubTop = z; }
            scrubHand = h; scrubbed = false;                   // the hand takes over again once it moves
        } else {
            stickHeld = 0;
            if (!scrubbed && std::fabs(h - scrubHand) > slack) { scrubbed = true; scrubHand += h > scrubHand ? slack : -slack; }     // an unsteady hand changes nothing
            if (scrubbed) { z = std::max(0., scrubTop + h - scrubHand); orca_ar_preview_top(ORCA_AR_TOP_PUT, 0, &scrubLayer, &z); }
        }
        if (scrubLayer != was) scrubLabel();
        if ((scrubTold += frameTime) > 0.1f && scrubLayer != was) { scrubTold = 0; int l; orca_ar_preview_top(ORCA_AR_TOP_TELL, 0, &l, &z); }
    }
    void scrubLabel() {
        double lo[3], hi[3], z; int layer; const int n = orca_ar_preview_top(ORCA_AR_TOP_READ, 0, &layer, &z); if (!n || !orca_ar_preview_box(lo, hi)) return;
        char b[64]; std::snprintf(b, sizeof b, "layer %d of %d, %.2f mm", layer + 1, n, z); ia.overlay.labels = {{v3((float)hi[0], (float)(lo[1] + hi[1]) / 2, (float)z), b}};
    }
    /** Variable layer height: the band at the height a hand is at, and the layer height there. */
    void showLayers() {
        if (orca_ar_tool() != ORCA_AR_LAYERS || ia.inWindow) { if (layerZ >= 0) { layerZ = -1; orca_ar_layers(3, -1); ia.overlay.labels.clear(); } return; }
        double lo[3], hi[3]; if (!orca_ar_selection_box(lo, hi)) return;
        if (work != Layering) {
            double z = -1;
            for (int i = 1; i >= 0 && z < 0; --i) {
                const auto& f = ia.freeHands[i]; if (!f.tracked) continue;
                if (f.near) { z = layerAt(i, lo[2]); continue; }
                V3 o, d; aimAt(i, &o, &d); if (const double t = meets(o, d, lo, hi); t > 0) z = o.z + d.z * t - lo[2];
            }
            if (std::fabs(z - layerZ) > 0.05) { layerZ = z; orca_ar_layers(3, z); }
        }
        ia.overlay.labels.clear(); if (layerZ < 0) return;
        const double z = std::min(layerZ, hi[2] - lo[2]), h = orca_ar_layer_height(z); char b[64]; if (h <= 0) return;
        std::snprintf(b, sizeof b, "%.2f mm layers", h); ia.overlay.labels = {{v3((float)hi[0], (float)(lo[1] + hi[1]) / 2, (float)(lo[2] + z)), b}};
    }
    /** Names and measured values: in the window they are beside the 3D view, here where they belong. */
    void stand(float dt) {
        if ((labelsAge += dt) < 0.25f) return;
        { int l; double z; const int n = orca_ar_preview_top(ORCA_AR_TOP_READ, 0, &l, &z); if (n != printSeen) { printSeen = n; if (n) LOG("a print of %d layers", n); } }
        const int c = orca_ar_cut_connectors(); if (c != connectorsSeen) { connectorsSeen = c; LOG("connectors: %d", c); }
        labelsAge = 0; const int n = ia.inWindow ? 0 : orca_ar_labels(); if (n < 0) return;
        ia.overlay.names.clear();
        for (int i = 0; i < n; ++i) { double at[3]; char t[128]; if (orca_ar_label(i, at, t, sizeof t) >= 0) ia.overlay.names.push_back({v3((float)at[0], (float)at[1], (float)at[2]), t}); }
        { std::lock_guard<std::mutex> l(gStatusLock); if (!gStatus.empty() && !ia.inWindow) ia.overlay.names.push_back({v3((plateMin.x + plateMax.x) / 2, (plateMin.y + plateMax.y) / 2, plateMax.z * 0.5f), gStatus}); }
        std::string all; for (auto& [p, t] : ia.overlay.names) all += (all.empty() ? "" : ", ") + t;
        if (all != workLabel) { workLabel = all; LOG("labels: %s", all.c_str()); }
    }
    /** The window's toolbar once more, at the edge of the bed nearest to the viewer: the same buttons, large enough for a fingertip, the
     *  options of the open tool beside them, a question or message over them. A little lower than the bed, so a hand that reaches for the bed passes above them. */
    void bench(float dt) {
        std::vector<Sheet>& sheets = ia.panel.sheets; ia.overlay.hints.clear();
        if (gToolsSeen != toolsSeen) { std::lock_guard<std::mutex> l(gToolsLock); toolsSeen = gToolsSeen; tools = gTools; toolsStill = 0; }
        if (ia.inWindow || !havePlate || tools.empty()) { if (sheets.size() > 1 && ia.pointerSheetIndex() < 1) sheets.resize(1); return; }
        static const char* const first[] = {"Add", "Add plate", "Auto orient", "Arrange all objects", "Select multiple objects", "Add instance", "Remove instance", "Split to objects", "Split to parts", "Variable layer height"};
        Sheet row[5]; const Sheet window = sheets[0]; bool any[5] = {};           // upper row, lower row, undo and redo, options, a question
        for (const Tool& t : tools) {
            const int r = t.name == "dialog" ? 4 : t.name == "options" ? 3 : t.name == "Undo" || t.name == "Redo" ? 2 : std::any_of(std::begin(first), std::end(first), [&](const char* n) { return t.name == n; }) ? 0 : 1;
            Sheet& s = row[r]; if (!any[r]) { s.x = t.x; s.y = t.y; s.w = t.w; s.h = t.h; any[r] = true; continue; }
            const float x2 = std::max(s.x + s.w, t.x + t.w), y2 = std::max(s.y + s.h, t.y + t.h); s.x = std::min(s.x, t.x); s.y = std::min(s.y, t.y); s.w = x2 - s.x; s.h = y2 - s.y;
        }
        // the side of the bed: the one nearest to the head, and another only when that is clearly nearer
        const V3 mid = (plateMin + plateMax) * 0.5f, half = (plateMax - plateMin) * 0.5f, eye = apply(inverse(ia.model), ia.headPose.pos) - mid;
        const V3 sides[4] = {{0, -1, 0}, {1, 0, 0}, {0, 1, 0}, {-1, 0, 0}}; const float reach = std::max(std::hypot(eye.x, eye.y), 1.f);
        const auto nearer = [&](int i) { return (eye.x * sides[i].x + eye.y * sides[i].y) / reach; };
        if (ia.pointerSheetIndex() < 1) for (int i = 0; i < 4; ++i) if (nearer(i) > nearer(benchSide) + 0.2f) { benchSide = i; toolsStill = 0; }
        const V3 out = norm(rotate(ia.model.rot, sides[benchSide])), up = norm(rotate(ia.model.rot, V3{0, 0, 1}));
        const V3 z = norm(out * 0.64f + up * 0.77f), y = norm(up * 0.64f - out * 0.77f), x = cross(y, z);
        V3 edge = mid + V3{sides[benchSide].x * half.x, sides[benchSide].y * half.y, 0}; edge.z = plateMin.z;
        const V3 top = apply(ia.model, edge) + out * 0.07f - up * 0.03f; const Pose base{ia.panel.pose.pos, ia.panel.pose.rot, 1}, back = inverse(base);
        const float icon = 0.025f, gap = 0.005f; const float size = any[1] ? row[1].h : any[0] ? row[0].h : 1; float at = 0, wide = 0;
        std::vector<Sheet> now = {window}; const auto put = [&](Sheet s, float right, float down) { s.local = s.home = compose(back, Pose{top + x * right - y * down, fromBasis(x, y, z), 1}); now.push_back(s); };
        for (int r : {0, 1}) if (any[r]) { row[r].pxPerM = size / icon; wide = std::max(wide, row[r].w / row[r].pxPerM); }
        for (int r : {0, 1}) if (any[r]) {
            const float w = row[r].w / row[r].pxPerM, h = row[r].h / row[r].pxPerM; put(row[r], r == 0 ? (w - wide) / 2 : 0, at + h / 2);
            if (r == 0 && any[2]) { row[2].pxPerM = row[2].h / h; put(row[2], (wide - row[2].w / row[2].pxPerM) / 2, at + h / 2); }
            at += h + gap;
        }
        if (any[3]) { Sheet& o = row[3]; o.pxPerM = window.pxPerM * 1.4f; put(o, -(wide + o.w / o.pxPerM) / 2 - 0.02f, at - gap - o.h / o.pxPerM / 2); }
        if (any[4] && row[4].w < window.w * 0.5f && row[4].h < window.h * 0.75f) { Sheet& d = row[4]; d.pxPerM = window.pxPerM * 1.4f; put(d, 0, -0.03f - d.h / d.pxPerM / 2); }      // (a large one stays in the window)
        sheets = now;
        const auto place = [&](const Tool& t, V3* p) { for (size_t k = 1; k < sheets.size(); ++k) { const Sheet& s = sheets[k]; const float u = t.x + t.w / 2, v = t.y + t.h / 2;
            if (u > s.x && v > s.y && u < s.x + s.w && v < s.y + s.h) { *p = apply(compose(base, s.local), V3{(u - s.x - s.w / 2) / s.pxPerM, (s.y + s.h / 2 - v) / s.pxPerM, 0}); return true; } } return false; };
        // the name of the button a hand points at or is about to touch, over both rows
        for (int i = 0; i < 2; ++i) { float px, py; int s; if (!ia.pointsAt(i, &s, &px, &py) || s < 1) continue;
            for (const Tool& t : tools) { V3 p; if (t.name != "options" && t.name != "dialog" && px >= t.x && py >= t.y && px < t.x + t.w && py < t.y + t.h && place(t, &p)) ia.overlay.hints.push_back({apply(inverse(ia.model), top + x * dot(p - top, x) + y * 0.008f), t.name}); } }
        if (toolsStill < 0.5f && (toolsStill += dt) >= 0.5f) {            // (a line of the log holds 1024 characters)
            std::string l; int n = 0; char b[160];
            for (const Tool& t : tools) { V3 p; if (!place(t, &p)) continue; std::snprintf(b, sizeof b, "; %s at %.4f %.4f %.4f", t.name.c_str(), p.x, p.y, p.z); l += b; if (++n % 12 == 0) { LOG("tools %d%s", n / 12, l.c_str()); l.clear(); } }
            LOG("tools %d%s", 0, l.c_str());
        }
    }
    std::vector<Tool> tools; int toolsSeen = 0, benchSide = 0; float toolsStill = 0;

    /** Where the plane is, beside it, while it is held. */
    void cutLabel() {
        double c[3], n[3]; char b[96]; if (!orca_ar_cut_plane(c, n)) return;
        const double tilt = std::acos(std::min(1., std::fabs(n[2]))) * 57.29578;
        if (tilt < 0.05) std::snprintf(b, sizeof b, "%.1f mm high", c[2]); else std::snprintf(b, sizeof b, "tilted %.0f\xC2\xB0", tilt);
        double lo[3], hi[3]; if (!orca_ar_selection_box(lo, hi)) return;
        ia.overlay.labels = {{v3((float)c[0], (float)c[1], (float)hi[2] + 8), b}};
    }
    void endWork() {
        if (work == Painting) { orca_ar_brush_stroke(2, nullptr, nullptr, 0, 0); }
        else if (work == Scrubbing) {
            int l; double z; const int n = orca_ar_preview_top(ORCA_AR_TOP_TELL, 0, &l, &z); ia.overlay.labels.clear(); LOG("top layer %d of %d at %.2f mm", l + 1, n, z);
        }
        else if (work == Layering) { orca_ar_layers(2, layerZ); LOG("layer heights changed at %.1f mm", layerZ); }
        else if (work == Cutting) { 
            orca_ar_cut_hold(2, nullptr); room(Moved, "{\"gizmo\":\"cut\"}"); ia.overlay.labels.clear();
            double c[3], n[3]; if (orca_ar_cut_plane(c, n)) LOG("cut plane at %.2f %.2f %.2f, facing %.3f %.3f %.3f", c[0], c[1], c[2], n[0], n[1], n[2]);
        }
        work = Nothing; ia.objectHeld = false;
    }
    /** The brush's outline where it would paint, at its real size. */
    void showBrush() {
        brushShown = false; ia.overlay.lines.clear();
        if (ia.inWindow || orca_ar_tool() != ORCA_AR_BRUSH) return;
        for (int i : {work == Painting ? workHand : 1, work == Painting ? workHand : 0}) {
            const auto& f = ia.freeHands[i]; if (!f.tracked || brushShown) continue;
            const BrushRay r = brushRay(i); if (!orca_ar_brush_at(r.o, r.d, r.from, r.to, brushAt, brushNormal, &brushRadius)) continue;
            brushShown = true;
            const V3 c = v3((float)brushAt[0], (float)brushAt[1], (float)brushAt[2]), n = v3((float)brushNormal[0], (float)brushNormal[1], (float)brushNormal[2]);
            const V3 u = norm(cross(n, std::fabs(n.z) < 0.9f ? V3{0, 0, 1} : V3{1, 0, 0})), v = cross(n, u); const float rad = brushRadius > 0 ? (float)brushRadius : 1.f;
            V3 last;
            for (int k = 0; k <= 32; ++k) {
                const float a = k * 6.2831853f / 32; const V3 p = c + n * 0.15f + u * (rad * std::cos(a)) + v * (rad * std::sin(a));
                if (k) { auto& l = ia.overlay.lines; l.insert(l.end(), {last.x, last.y, last.z, p.x, p.y, p.z, 0.1f, 0.1f, 0.1f}); }
                last = p;
            }
        }
    }

    /** A press on an object: it may become a hold. */
    void takeUp(int hand, bool holds) {
        holdable = holds && hit(pressHit); holding = felt = sized = lifting = wasUp = false; pole = 0; if (hand >= 0) takenAt = ia.freeHands[hand].at; poleHand = hand >= 0 ? ia.freeHands[hand].aim.pos.y : 0; holder = hand; takeWait = 0; ia.objectHeld = holdable;
        holdObj = (int)number(pressHit, "obj"); holdInst = (int)number(pressHit, "inst"); holdHeight = (float)number(pressHit, "point", 2);
        holdPoint = v3((float)number(pressHit, "point", 0), (float)number(pressHit, "point", 1), holdHeight);
        tookFloating = holdable && orca_ar_floats(holdObj, holdInst);
    }
    void letGo() { holdable = holding = false; holder = -1; ia.objectHeld = false; ia.overlay.labels.clear(); }

    /** The hold becomes real: the object is selected (first select it, then ask again), unless a tool's handle is in front of it. */
    void take(float dt) {
        if ((takeWait -= dt) > 0) return;
        takeWait = 0.1f;
        int kind = orca_ar_movable(holdObj, holdInst) ? 2 : 0;
        const int touching = kind;
        if (!ia.freeHands[holder].near || orca_ar_tool() == ORCA_AR_PLACING) { ray(pressO, pressD); kind = orca_ar_drag_start(); }   // a handle goes first
        if (ia.freeHands[holder].near && kind != 1) kind = touching;
        if (kind == 1 && pressed) { dragging = true; hold.cancel(); letGo(); return; }
        if (kind == 0) { if (!selectSent) { selectSent = true; room(Grab, pressHit); } return; }
        double mn[3], mx[3];
        if (kind != 2 || !orca_ar_selection_box(mn, mx)) return;
        { const M4 one = identity(); double d[16]; for (int k = 0; k < 16; ++k) d[k] = one.m[k]; if (!orca_ar_lift(d, 0, &lift)) return; }      // may it leave the bed?
        holdPivot = v3((float)(mn[0] + mx[0]) / 2, (float)(mn[1] + mx[1]) / 2, (float)mn[2]); holding = true;   // it grows from the plate up
    }
    void holdMatrix(double m[16]) const {        // p' = pivot + move + Rz(yaw) scale (p - pivot), column by column
        const ar::GrabDelta& g = hold.delta(); const double c = std::cos(g.yaw) * g.scale, s = std::sin(g.yaw) * g.scale, x = holdPivot.x, y = holdPivot.y, z = holdPivot.z;
        const double r[16] = {c, s, 0, 0, -s, c, 0, 0, 0, 0, g.scale, 0, x + g.move.x - (c * x - s * y), y + g.move.y - (s * x + c * y), z - g.scale * z, 1};
        std::copy(r, r + 16, m);
    }
    /** Held off the bed (or taken where it hung). The engine shows it, and where it stands for the slicer. */
    void carry(bool done, float view) {
        const M4 m = fromPose(hold.pose(holdPivot)); double d[16]; for (int k = 0; k < 16; ++k) d[k] = m.m[k];
        if (!orca_ar_lift(d, hold.lifted(), &lift)) return;
        const bool air = lift.whole && (lift.height * view > kPutDown || !lift.over), up = hold.lifted() && air;
        if (up != wasUp) { wasUp = up; for (int i = 0; i < 2; ++i) if (ia.freeHands[i].pinch && !ia.freeHands[i].bare) headset.vibrate(i, 0.4f, 0.012f); if (up) LOG("object off the bed"); }
        double lo[3], hi[3]; if (!sized) sized = orca_ar_selection_size(holdSize, &holdScale);
        const float s = hold.scale(); char b[160]; int n = 0;
        if (std::fabs(s - 1) > 1e-3f && sized) n = std::snprintf(b, sizeof b, "%.1f x %.1f x %.1f mm  %.0f%%  ", holdSize[0] * s, holdSize[1] * s, holdSize[2] * s, holdScale * s * 100);
        if (!lift.whole) { if (!n) std::snprintf(b, sizeof b, "moved"); }
        else if (!lift.over) std::snprintf(b + n, sizeof b - n, "not over the bed: it keeps its place there");
        else if (air) std::snprintf(b + n, sizeof b - n, "%.0f mm over the bed", lift.height);
        else std::snprintf(b + n, sizeof b - n, "on the bed");
        if (orca_ar_selection_box(lo, hi)) { const V3 top = apply(hold.pose(holdPivot), v3((float)(lo[0] + hi[0]) / 2, (float)(lo[1] + hi[1]) / 2, (float)(lo[2] + hi[2]) / 2)); ia.overlay.labels = {{top + v3(0, 0, len(v3((float)(hi[0] - lo[0]), (float)(hi[1] - lo[1]), (float)(hi[2] - lo[2]))) * 0.5f * s + 5), b}};
            if (hold.hands() == 2) knowsTwo = true; else if (!knowsTwo && up) ia.overlay.labels.push_back({top - v3(0, 0, len(v3((float)(hi[0] - lo[0]), (float)(hi[1] - lo[1]), (float)(hi[2] - lo[2]))) * 0.5f * s + 12), "hold it with the other hand too: resize, turn"}); }
        if (!done) return;
        const bool stays = air && orca_ar_tool() == ORCA_AR_NO_TOOL;          // a tool works on it where it stands
        LOG("object let go: %s, %.1f mm high, scaled %.3f", !lift.whole ? "moved" : stays ? "in the air" : "on the bed", lift.height, s);
        if (lift.changed) {
            char c[640]; int k = std::snprintf(c, sizeof c, "{\"matrix\":[");
            for (int i = 0; i < 16; ++i) k += std::snprintf(c + k, sizeof c - k, "%s%.9g", i ? "," : "", lift.commit[i]);
            const Q q = hold.pose(holdPivot).rot;
            std::snprintf(c + k, sizeof c - k, "],\"name\":\"%s\"}", std::fabs(s - 1) > 1e-3f ? "Gizmo-Scale" : std::fabs(q.w) < 0.99999f ? "Gizmo-Rotate" : "Gizmo-Move"); room(Moved, c);
        } else orca_ar_preview_selection(nullptr);
        if (lift.whole) orca_ar_float(stays, !lift.changed);
        hanging = stays; airObj = holdObj; airInst = holdInst;
    }
    /** What hangs in the air goes back to the bed when something works on the bed. */
    void settle() {
        if (!hanging || holdable) return;
        if (!ia.inWindow && orca_ar_tool() == ORCA_AR_NO_TOOL && orca_ar_floats(airObj, airInst)) return;
        hanging = false; orca_ar_float(0, 1); LOG("object back on the bed");
    }
    void holdLabel() {
        if (!sized) sized = orca_ar_selection_size(holdSize, &holdScale);
        const ar::GrabDelta& g = hold.delta(); char b[96]; int n = 0;
        if (g.scale != 1 && sized) n = std::snprintf(b, sizeof b, "%.1f x %.1f x %.1f mm  %.0f%%", holdSize[0] * g.scale, holdSize[1] * g.scale, holdSize[2] * g.scale, holdScale * g.scale * 100);
        if (g.yaw != 0) n += std::snprintf(b + n, sizeof b - n, "%s%+.0f deg", n ? "  " : "", g.yaw * 57.29578f);
        if (!n) std::snprintf(b, sizeof b, "X %+.1f  Y %+.1f mm", g.move.x, g.move.y);
        ia.overlay.labels = {{holdPivot + g.move + v3(0, 0, (float)holdSize[2] * g.scale + 5), b}};
    }

    // ---- the keyboard
    void keyboard(int layout) {
        keys.show((ar::Keyboard::Layout)layout); keysStale = true; for (int i = 0; i < 2; ++i) { keyLit[i] = -1; keyDown[i] = false; }
        Floater& f = ia.keyboard; f.visible = layout != ar::Keyboard::Hidden; if (!f.visible) { LOG("keyboard away"); return; }
        LOG("keyboard for %s", layout == ar::Keyboard::Number ? "numbers" : "text");
    }
    void keyboardTouch(int hand, int action, float u, float v, float dt) {
        const int k = action == 4 ? -1 : keys.at(u, v); const bool down = action <= 1;
        if (k != keyLit[hand] || down != keyDown[hand]) keysStale = true;
        const bool moved = k != keyLit[hand]; keyLit[hand] = k; keyDown[hand] = down;
        if (action == 0) keyHeld[hand] = 0;
        else if (action == 1 && !moved && keys.repeats(k) && (keyHeld[hand] += dt) > kRepeatAfter) keyHeld[hand] -= kRepeatEvery;
        else return;
        std::string t; ar::Keyboard::Code c; if (!keys.press(k, &t, &c)) return;
        jstring s = env->NewStringUTF(t.c_str()); env->CallVoidMethod(gActivity, mKey, (jint)c, s); env->DeleteLocalRef(s);
    }
    void drawKeyboard() {
        if (const int k = gKeyboard.exchange(-1); k >= 0 && k != keys.layout()) keyboard(k);
        Floater& f = ia.keyboard; if (!f.visible) return;
        // below the window, nearer and leaning back like a desk's; it goes where the window goes
        const bool sheet = !ia.panel.sheets.empty(); const float h = sheet ? ia.panel.sheets[0].h / ia.panel.sheets[0].pxPerM : ia.panel.height;
        const Pose below{{0, -h / 2 - 0.05f - keys.height() * 0.35f, 0.18f}, axisAngle({1, 0, 0}, -0.7f), 1}; f.local = sheet ? compose(ia.panel.sheets[0].local, below) : below;
        if (!keysStale) return;
        keysStale = false; const oxr::Canvas c = keys.draw(keyLit, keyDown); keysTex = renderer.makeTexture(c.w, c.h, c.px.data(), keysTex); f.tex = keysTex; f.w = keys.width(); f.h = keys.height();
    }

    /** Every frame, after pointer(). */
    void hands(float dt) {
        frameTime = dt; moveWork(); showBrush(); showFrame(); showLayers(); settle(); stand(dt); bench(dt);
        const float view = ia.model.scale * 1000; const Pose inv = inverse(ia.model); ar::GrabHand g[2];
        for (int i = 0; i < 2; ++i) {
            const Interaction::FreeHand& f = ia.freeHands[i];
            g[i].tracked = f.tracked; g[i].pinch = f.pinch; g[i].onObject = holdable && i == holder; g[i].bed = apply(inv, f.at) * view;
            if (f.tracked) g[i].rot = qnorm(inv.rot * f.grip.rot);
            const auto pushed = [](float v) { return std::fabs(v) > 0.5f; };
            if (i == holder && holdable && g[i].pinch) { g[i].turn = f.stickX; if (f.near) g[i].grow = f.stick; }
            if (i != holder || !holdable || f.near) continue;
            if (!f.tracked) { g[i].ray = pole <= 0; g[i].pole = pole > 0; g[i].point = holdPoint * view; continue; }
            // from a distance: the stick brings it nearer or further away, and a hand that rises lifts it. Then it hangs on the ray like on a pole
            if (pole <= 0 && g[i].pinch && orca_ar_tool() <= ORCA_AR_PLACING && (pushed(f.stick) || f.aim.pos.y - poleHand > kReelUp)) { pole = std::max(0.1f, len(apply(ia.model, holdPoint) - f.aim.pos)); LOG("held on a pole of %.2f m", pole); }
            if (pole > 0) {
                if (pushed(f.stick)) pole = std::clamp(pole * std::exp(f.stick * 1.6f * dt), 0.12f, 4.f);
                g[i].pole = true; g[i].bed = apply(inv, f.aim.pos + rotate(f.aim.rot, V3{0, 0, -pole})) * view; g[i].rot = qnorm(inv.rot * f.aim.rot); continue;
            }
            // held from a distance: the point it took hold of follows the ray over the plate
            const V3 o = apply(inv, f.aim.pos), d = norm(rotate(inv.rot, rotate(f.aim.rot, V3{0, 0, -1})));
            const float t = std::fabs(d.z) > 0.02f ? (holdHeight - o.z) / d.z : -1;
            if (f.tracked && t > 0 && t * view < 4000) {
                // (a ray almost along the plate reaches far: not further than half a plate past its edge)
                const V3 p = o + d * t, m = (plateMax - plateMin) * 0.5f; g[i].slack = kDragStart * t * view / std::fabs(d.z);
                holdPoint = v3(std::clamp(p.x, plateMin.x - m.x, plateMax.x + m.x), std::clamp(p.y, plateMin.y - m.y, plateMax.y + m.y), p.z);
            }
            g[i].ray = true; g[i].point = holdPoint * view;
        }
        hold.mayLift = holdable && orca_ar_tool() <= ORCA_AR_PLACING; hold.aloft = tookFloating;
        const auto e = hold.update(g, V3{}, view, dt); using E = ar::ObjectGrab::Event; using P = ar::ObjectGrab::Phase;
        // a press that rests opens the menu: on the empty plate, and on an object for a controller that has no button for it
        const bool rests = holdable ? ia.freeHands[holder].noContext && len(ia.freeHands[holder].at - takenAt) < kDragStart && !holding && e == E::None && hold.phase() == P::Holding && hold.hands() == 1 : !hit(pressHit);
        if (pressed && rests && !dragging && !selectSent && !framing && (pressed_s += dt) > kLongPress && ia.viewportHand() >= 0) {
            ray(pressO, pressD);
            // on a tool's handle it takes hold of that: who aims for a moment before turning a ring wants no menu
            dragging = orca_ar_tool() != ORCA_AR_NO_TOOL && orca_ar_drag_start() == 1; pressed = dragging;
            if (holdable) { hold.cancel(); letGo(); }
            if (!dragging) room(Menu, pressHit);
        }
        if (!holdable) return;
        const bool changed = hold.phase() == P::Changed;
        if (!holding && e == E::None && (changed || hold.hands() == 2)) { take(dt); if (!holdable) return; }
        if (holding && (changed || e == E::Commit)) {
            if (hold.lifted() || tookFloating) { carry(e == E::Commit, view); if (e == E::Commit) letGo(); return; }
            double m[16]; holdMatrix(m); orca_ar_preview_selection(m); holdLabel();
            if (!felt) { felt = true; for (int i = 0; i < 2; ++i) if (g[i].pinch && !ia.freeHands[i].bare) headset.vibrate(i, 0.4f, 0.012f); }
            if (e == E::Commit) {
                const ar::GrabDelta& d = hold.delta(); char b[640]; int n = std::snprintf(b, sizeof b, "{\"matrix\":[");
                for (int k = 0; k < 16; ++k) n += std::snprintf(b + n, sizeof b - n, "%s%.9g", k ? "," : "", m[k]);
                std::snprintf(b + n, sizeof b - n, "],\"name\":\"%s\"}", d.scale != 1 ? "Gizmo-Scale" : d.yaw != 0 ? "Gizmo-Rotate" : "Gizmo-Move");
                LOG("object moved %.1f %.1f, turned %.1f, scaled %.3f", d.move.x, d.move.y, d.yaw * 57.29578f, d.scale); room(Moved, b);
            }
        }
        if (e == E::Release && ia.freeHands[holder].tracked && !selectSent) room(Tap, pressHit);
        if (e == E::Commit || e == E::Release || hold.phase() == P::Idle) letGo();
    }
    void contextMenu(V3 o, V3 d) { if (pressed || ia.inWindow) return; ray(o, d); room(Menu, text([](char* b, int n) { return orca_ar_pick(b, n); })); }

    void drawScene(const M4& view, const EyeView& e) {
        OrcaArEye c{};
        for (int i = 0; i < 16; ++i) c.view[i] = view.m[i];
        c.tan_lrud[0] = std::tan(e.left); c.tan_lrud[1] = std::tan(e.right); c.tan_lrud[2] = std::tan(e.up); c.tan_lrud[3] = std::tan(e.down);
        c.width = e.w; c.height = e.h;
        const V3 mid = (plateMin + plateMax) * 0.5f, eye = apply(inverse(ia.model), e.pose.pos);
        if (e.index == 0) eyeDistance = std::max(1.f, len(eye - v3(mid.x, mid.y, 0)));
        c.distance = eyeDistance; c.mm_per_px = eyeDistance * kPixelAngle;
        const auto t0 = std::chrono::steady_clock::now();
        if (srgbControl) glDisable(GL_FRAMEBUFFER_SRGB_EXT);          // the engine's colours are already encoded
        orca_ar_show_volume(ia.volume);
        orca_ar_draw_eye(&c, e.index == 0);
        if (srgbControl) glEnable(GL_FRAMEBUFFER_SRGB_EXT);
        const float ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
        engineMs += ms; engineLongest = std::max(engineLongest, ms);   // (one long eye freezes the view: an average hides it)
        // GL state as our own renderer expects it
        glBindFramebuffer(GL_FRAMEBUFFER, e.fbo); glViewport(0, 0, e.w, e.h);
        glBindVertexArray(0); glUseProgram(0); glActiveTexture(GL_TEXTURE0);
        glDisable(GL_CULL_FACE); glDisable(GL_STENCIL_TEST); glDisable(GL_POLYGON_OFFSET_FILL); glDisable(GL_SCISSOR_TEST); glDisable(GL_BLEND);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE); glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LEQUAL); glDepthMask(GL_TRUE);
        glClear(GL_DEPTH_BUFFER_BIT);                                  // (its depth range is not ours: near and far differ)
    }

    void hook() {
        ia.host.on = true; ia.plate = false; ia.hostSelection = true;
        ia.host.bounds = [this](V3* a, V3* b) {
            double mn[3], mx[3];
            if (orca_ar_plate_box(mn, mx)) {                           // busy engine: the last one stays
                plateMin = v3((float)mn[0], (float)mn[1], 0); plateMax = v3((float)mx[0], (float)mx[1], std::min((float)mx[2], 1.f)); havePlate = true;
            }
            *a = plateMin; *b = plateMax; return havePlate;
        };
        // how long the ray is drawn: to the plate. (Exact picking walks every triangle: only on a press.)
        ia.host.hit = [this](V3 o, V3 d) {
            if (!havePlate || ia.inWindow || std::fabs(d.z) < 1e-6f) return -1.f;
            const float t = -o.z / d.z; const V3 p = o + d * t;
            return t > 0 && p.x >= plateMin.x && p.x <= plateMax.x && p.y >= plateMin.y && p.y <= plateMax.y ? t : -1.f;
        };
        ia.host.draw = [this](const M4& v, const M4&, const EyeView& e, float, float) { drawScene(v, e); };
        ia.onViewport = [this](int action, V3 o, V3 d, float) { pointer(action, o, d); };
        ia.onNear = [this](V3 at) { return nearWork(at); };
        ia.gripTakes = [] { const int t = orca_ar_tool(); return t == ORCA_AR_NO_TOOL || t == ORCA_AR_PLACING; };
        ia.onHands = [this](float dt) { hands(dt); };
        ia.onKeyboard = [this](int hand, int action, float u, float v) { keyboardTouch(hand, action, u, v, frameTime); };
        ia.onContextMenu = [this](V3 o, V3 d) { contextMenu(o, d); };
        ia.onPanelPointer = [this](int action, float x, float y) {
            const float amount = action == PanelScroll ? y : 0;
            if (action != PanelScroll) { hoverX = x; hoverY = y; }
            env->CallVoidMethod(gActivity, mPointer, (jint)action, hoverX, hoverY, amount);
        };
        ia.onPanelSecond = [this](int action, float x, float y) { env->CallVoidMethod(gActivity, mSecond, (jint)action, x, y); };
        ia.onEditInWindow = [](bool on) { gEdit = on; };
        ia.onHaptic = [this](int hand, float strength, float seconds) { headset.vibrate(hand, strength, seconds); };
        ia.onMenu = [this] { headset.placeAgain(); };   // everything back in front of you
        headset.onPlaced = [this](const Pose& head) { ia.placePanel(head); };
    }

    void makePanel() {
        GLuint tex = 0; glGenTextures(1, &tex); glBindTexture(GL_TEXTURE_EXTERNAL_OES, tex);
        for (GLenum f : {GL_TEXTURE_MIN_FILTER, GL_TEXTURE_MAG_FILTER}) glTexParameteri(GL_TEXTURE_EXTERNAL_OES, f, GL_LINEAR);
        for (GLenum w : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T}) glTexParameteri(GL_TEXTURE_EXTERNAL_OES, w, GL_CLAMP_TO_EDGE);
        Panel& p = ia.panel; const float width = 1.1f;
        p.tex = tex; p.external = true; p.pxW = gPanelW; p.pxH = gPanelH; p.width = width; p.height = width * gPanelH / gPanelW; p.visible = true;
        Sheet s; s.w = (float)gPanelW; s.h = (float)gPanelH; s.pxPerM = gPanelW / width;
        s.local = s.home = Pose{V3{0, 0.06f, -1.1f}, axisAngle({1, 0, 0}, -0.08f), 1};
        p.sheets = {s}; p.badgeSheet = 0;
        env->CallVoidMethod(gActivity, mAttach, (jint)tex);
    }

    void loadModels() {
        jclass c = env->GetObjectClass(gActivity);
        jobject am = env->CallObjectMethod(gActivity, env->GetMethodID(c, "getAssets", "()Landroid/content/res/AssetManager;"));
        AAssetManager* mgr = am ? AAssetManager_fromJava(env, am) : nullptr;
        for (const char* n : {"touch-plus-left", "touch-plus-right"}) {
            AAsset* a = mgr ? AAssetManager_open(mgr, (std::string("models/") + n + ".glb").c_str(), AASSET_MODE_BUFFER) : nullptr;
            if (!a) { LOG("no model %s", n); continue; }
            const uint8_t* b = (const uint8_t*)AAsset_getBuffer(a);
            if (b) ia.setModel(n, std::vector<uint8_t>(b, b + AAsset_getLength(a)));
            AAsset_close(a);
        }
    }

    bool start(std::string* error) {
        jclass c = env->GetObjectClass(gActivity);
        mAttach = env->GetMethodID(c, "attachPanel", "(I)V"); mUpdate = env->GetMethodID(c, "updatePanel", "()Z");
        mKey = env->GetMethodID(c, "onKey", "(ILjava/lang/String;)V"); mAway = env->GetMethodID(c, "onXrAway", "()V");
        mPointer = env->GetMethodID(c, "panelPointer", "(IFFF)V"); mRoom = env->GetMethodID(c, "onRoom", "(ILjava/lang/String;)V");
        mResult = env->GetMethodID(c, "onXrResult", "(ZLjava/lang/String;)V"); mExit = env->GetMethodID(c, "onXrExit", "()V");
        mSecond = env->GetMethodID(c, "panelSecond", "(IFF)V"); mEditing = env->GetMethodID(c, "onEditing", "(Z)V"); mDrawn = env->GetMethodID(c, "onWindowDrawn", "()V");
        dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        const EGLint want[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT | EGL_WINDOW_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
            EGL_DEPTH_SIZE, 24, EGL_STENCIL_SIZE, 8, EGL_SAMPLES, 0, EGL_NONE};   // depth, stencil: the window's 3D view
        const EGLint attrs[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE}, pb[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
        EGLConfig cfg = nullptr; EGLint n = 0;
        if (!eglInitialize(dpy, nullptr, nullptr) || !eglChooseConfig(dpy, want, &cfg, 1, &n) || n < 1) { *error = "No OpenGL ES 3"; return false; }
        config = cfg; ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, attrs); pbuffer = eglCreatePbufferSurface(dpy, cfg, pb);
        if (ctx == EGL_NO_CONTEXT || !eglMakeCurrent(dpy, pbuffer, pbuffer, ctx)) { *error = "No OpenGL ES 3 context"; return false; }
        const char* ext = (const char*)glGetString(GL_EXTENSIONS); srgbControl = ext && std::strstr(ext, "GL_EXT_sRGB_write_control");
        LOG("GL %s; sRGB write control %d", (const char*)glGetString(GL_RENDERER), srgbControl);
        PlatformInit p; p.vm = gVm; p.activity = gActivity; p.display = dpy; p.config = cfg; p.context = ctx;
        if (!headset.create(p, "OrcaSlicer AR", error)) return false;
        renderer.init(); orca_ar_gl_created(); hook(); makePanel(); loadModels();
        return true;
    }

    /** Where the scene is edited: the room, or the app's window. What is held is let go where it is. */
    void editIn(bool window) {
        if (window == ia.inWindow) return;
        if (holding) orca_ar_preview_selection(nullptr);
        endWork(); hold.cancel(); if (dragging) pointer(5, V3{}, V3{});
        letGo(); pressed = dragging = false; ia.inWindow = window; viewStale = true;
        orca_ar_window(window, viewW, viewH);
        env->CallVoidMethod(gActivity, mEditing, (jboolean)window);
    }

    /** The 3D view in the app's window, after the headset's frame: only when it changed, at most every other frame. */
    void drawWindow() {
        const int ask = gEdit.exchange(-1); if (ask >= 0) editIn(ask);
        {
            std::lock_guard<std::mutex> l(gView.m);
            if (gView.changed) {
                if (view != EGL_NO_SURFACE) eglDestroySurface(dpy, view);
                if (viewWindow) ANativeWindow_release(viewWindow);
                view = EGL_NO_SURFACE; viewWindow = gView.window; gView.window = nullptr; gView.changed = false; viewStale = true; viewW = gView.w; viewH = gView.h;
                if (viewWindow) {
                    EGLint format = 0; eglGetConfigAttrib(dpy, config, EGL_NATIVE_VISUAL_ID, &format); ANativeWindow_setBuffersGeometry(viewWindow, 0, 0, format);
                    view = eglCreateWindowSurface(dpy, config, viewWindow, nullptr);
                    if (view == EGL_NO_SURFACE) LOG("no surface for the window's 3D view: %x", eglGetError());
                    if (ia.inWindow) orca_ar_window(1, viewW, viewH);
                }
                gView.taken.notify_all();
            }
        }
        static bool odd = false; odd = !odd;
        if (view == EGL_NO_SURFACE || !odd) return;
        if (!(ia.inWindow ? gRedraw.exchange(false) || animating || viewStale : viewStale)) return;
        if (!eglMakeCurrent(dpy, view, view, ctx)) return;
        eglSwapInterval(dpy, 0);                                // never wait for the window in the headset's loop
        const bool started = havePlate;
        if (ia.inWindow && started) animating = orca_ar_draw_window();
        else { glBindFramebuffer(GL_FRAMEBUFFER, 0); glDisable(GL_SCISSOR_TEST); glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE); glClearColor(0.33f, 0.33f, 0.35f, 1); glClear(GL_COLOR_BUFFER_BIT); }
        viewStale = ia.inWindow && !started;
        eglSwapBuffers(dpy, view); eglMakeCurrent(dpy, pbuffer, pbuffer, ctx);
        if (ia.inWindow) env->CallVoidMethod(gActivity, mDrawn);
    }

    // another printer's bed, or another plate, takes the place of the last one: their origins differ (a corner, or the middle)
    void keepPlace() {
        static V3 last; static bool had = false; const V3 c = v3((plateMin.x + plateMax.x) / 2, (plateMin.y + plateMax.y) / 2, 0);
        if (!havePlate || ia.grabbing()) return;
        if (had && !headset.needsPlacement && len(c - last) > 1e-3f) ia.recentre(last, c);
        last = c; had = true;
    }

    // where the plate came to rest, for the log (tests/sim_scenarios.py reads it)
    void where() {
        static Pose said; const V3 c = apply(ia.model, v3((plateMin.x + plateMax.x) / 2, (plateMin.y + plateMax.y) / 2, 0)), x = rotate(ia.model.rot, {1, 0, 0}); const Pose now{c, ia.model.rot, ia.model.scale};
        if (!havePlate || headset.needsPlacement || ia.grabbing() || (len(now.pos - said.pos) < 5e-4f && std::fabs(now.scale / said.scale - 1) < 1e-3f && std::fabs(now.rot.x * said.rot.x + now.rot.y * said.rot.y + now.rot.z * said.rot.z + now.rot.w * said.rot.w) > 0.99999f)) return;
        said = now; LOG("plate at %.3f %.3f %.3f, turned %.1f, scale %.4f", c.x, c.y, c.z, std::atan2(-x.z, x.x) * 57.29578f, ia.model.scale * 1000);
    }

    // the selected objects' box once it changed and nobody holds them, for the log
    void whatIsSelected() {
        static double said[6]; double b[6] = {};
        if (holding) return;
        orca_ar_selection_box(b, b + 3); double off = 0; for (int i = 0; i < 6; ++i) off = std::max(off, std::fabs(b[i] - said[i]));
        if (off > 0.005) { std::copy(b, b + 6, said); LOG("selected from %.2f %.2f %.2f to %.2f %.2f %.2f", b[0], b[1], b[2], b[3], b[4], b[5]); }
    }

    void stats() {
        static auto since = std::chrono::steady_clock::now();
        const float s = std::chrono::duration<float>(std::chrono::steady_clock::now() - since).count();
        if (s < 1) return;
        LOG("fps %.0f, missed %d, engine %.1f ms a frame, longest eye %.0f", headset.framesDone / s, headset.framesLate, engineMs / std::max(1, headset.framesDone), engineLongest);
        headset.framesDone = headset.framesLate = 0; engineMs = engineLongest = 0; since = std::chrono::steady_clock::now();
    }

    void run() {
        std::string err; const bool ok = start(&err);
        jstring s = env->NewStringUTF(ok ? headset.systemName.c_str() : err.c_str());
        env->CallVoidMethod(gActivity, mResult, (jboolean)ok, s); env->DeleteLocalRef(s);
        bool quit = false, here = false;
        while (ok && gRun && !quit) {
            headset.pollEvents(&quit);
            if (here && !headset.focused()) env->CallVoidMethod(gActivity, mAway);
            here = headset.focused();
            if (env->CallBooleanMethod(gActivity, mUpdate)) ia.panelChanged(renderer);
            drawKeyboard();
            if (headset.running()) { headset.frame(ia, renderer); keepPlace(); where(); whatIsSelected(); drawWindow(); stats(); }
            else { drawWindow(); std::this_thread::sleep_for(std::chrono::milliseconds(10)); }
            if (env->ExceptionCheck()) { env->ExceptionDescribe(); env->ExceptionClear(); }
        }
        headset.destroy();
        eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (view != EGL_NO_SURFACE) eglDestroySurface(dpy, view);
        if (viewWindow) ANativeWindow_release(viewWindow);
        if (pbuffer != EGL_NO_SURFACE) eglDestroySurface(dpy, pbuffer);
        if (ctx != EGL_NO_CONTEXT) eglDestroyContext(dpy, ctx);
        if (quit) env->CallVoidMethod(gActivity, mExit);
    }
};
}  // namespace

extern "C" JNIEXPORT void JNICALL Java_org_orcaport_mobile_ar_ArActivity_nativeStart(JNIEnv* e, jobject self, jint w, jint h) {
    if (gRun.exchange(true)) return;
    e->GetJavaVM(&gVm); gActivity = e->NewGlobalRef(self); gPanelW = w; gPanelH = h;
    gThread = std::thread([] {
        JNIEnv* env = nullptr; gVm->AttachCurrentThread(&env, nullptr);
        { App app; app.env = env; app.run(); }
        gVm->DetachCurrentThread();
    });
}
extern "C" JNIEXPORT void JNICALL Java_org_orcaport_mobile_ar_ArActivity_nativeView(JNIEnv* e, jobject, jobject surface, jint w, jint h) {
    std::unique_lock<std::mutex> l(gView.m);
    if (gView.window) ANativeWindow_release(gView.window);      // one that was never taken
    gView.window = surface ? ANativeWindow_fromSurface(e, surface) : nullptr; gView.w = w; gView.h = h; gView.changed = true;
    if (!surface && gRun) gView.taken.wait_for(l, std::chrono::milliseconds(500), [] { return !gView.changed; });   // it must not be drawn into after this
}
extern "C" JNIEXPORT void JNICALL Java_org_orcaport_mobile_ar_ArActivity_nativeRedraw(JNIEnv*, jobject) { gRedraw = true; }
extern "C" JNIEXPORT void JNICALL Java_org_orcaport_mobile_ar_ArActivity_nativeStatus(JNIEnv* env, jobject, jstring s) {
    const char* c = env->GetStringUTFChars(s, nullptr); { std::lock_guard<std::mutex> l(gStatusLock); gStatus = c; } env->ReleaseStringUTFChars(s, c);
}
extern "C" JNIEXPORT void JNICALL Java_org_orcaport_mobile_ar_ArActivity_nativeTools(JNIEnv* env, jobject, jfloatArray at, jstring names) {
    std::vector<float> v(env->GetArrayLength(at)); env->GetFloatArrayRegion(at, 0, (jsize)v.size(), v.data());
    const char* c = env->GetStringUTFChars(names, nullptr); std::istringstream in(c); env->ReleaseStringUTFChars(names, c);
    std::vector<Tool> t; std::string n; for (size_t i = 0; i + 3 < v.size() && std::getline(in, n); i += 4) t.push_back({n, v[i], v[i + 1], v[i + 2], v[i + 3]});
    std::lock_guard<std::mutex> l(gToolsLock); gTools = std::move(t); ++gToolsSeen;
}
extern "C" JNIEXPORT void JNICALL Java_org_orcaport_mobile_ar_ArActivity_nativeKeyboard(JNIEnv*, jobject, jint layout) { gKeyboard = layout; }
extern "C" JNIEXPORT void JNICALL Java_org_orcaport_mobile_ar_ArActivity_nativeMulti(JNIEnv*, jobject, jint mode) { gMulti = mode; }
extern "C" JNIEXPORT void JNICALL Java_org_orcaport_mobile_ar_ArActivity_nativeEdit(JNIEnv*, jobject, jboolean window) { gEdit = window ? 1 : 0; }
extern "C" JNIEXPORT void JNICALL Java_org_orcaport_mobile_ar_ArActivity_nativeStop(JNIEnv* e, jobject) {
    if (!gRun.exchange(false)) return;
    if (gThread.joinable()) gThread.join();
    e->DeleteGlobalRef(gActivity); gActivity = nullptr;
}
