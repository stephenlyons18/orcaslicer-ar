// OrcaSlicer AR's render thread: OpenXR session, one GL context for everything. The engine draws its scene straight into
// each eye's image, the app's screens arrive as a SurfaceTexture on a floating panel, and rays from hands or controllers
// become the engine's picks and drags. Results go to ArActivity as the engine's JSON; this side never interprets them.
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <android/asset_manager_jni.h>
#include <android/log.h>
#include <jni.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <string>
#include <thread>
#include <vector>
#include "../engine/orca_ar.h"
#include "../xr/xr_session.h"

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
constexpr double kPixelAngle = 0.0012;     // size of a gizmo "pixel" as seen from the eye, radians

JavaVM* gVm = nullptr; jobject gActivity = nullptr;
std::thread gThread; std::atomic<bool> gRun{false};
int gPanelW = 0, gPanelH = 0;

struct App {
    JNIEnv* env = nullptr;
    Interaction ia; Renderer renderer; Headset headset;
    EGLDisplay dpy = EGL_NO_DISPLAY; EGLContext ctx = EGL_NO_CONTEXT; EGLSurface pbuffer = EGL_NO_SURFACE;
    jmethodID mAttach = nullptr, mUpdate = nullptr, mPointer = nullptr, mRoom = nullptr, mResult = nullptr, mExit = nullptr;
    bool srgbControl = false, havePlate = false;
    V3 plateMin, plateMax; double eyeDistance = 700;
    float hoverX = 0, hoverY = 0;
    // the ray's press on the scene
    bool pressed = false, dragging = false, selectSent = false; V3 pressO, pressD; std::string pressHit;
    float engineMs = 0, engineLongest = 0; int frames = 0;

    enum Room { Tap = 0, Menu = 1, Moved = 2, Grab = 3 };   // ArActivity.onRoom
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
        if (action == 0) {
            ray(o, d); pressed = true; dragging = selectSent = false; pressO = o; pressD = norm(d);
            pressHit = text([](char* b, int n) { return orca_ar_pick(b, n); });
        } else if (action == 1 && pressed) {
            const float turned = len(cross(pressD, norm(d))), moved = len(o - pressO) * ia.model.scale;
            if (!dragging && turned < kDragStart && moved < kDragStart) return;
            if (!dragging) {
                ray(pressO, pressD);                      // from where it was pressed, so what is held does not slip
                dragging = orca_ar_drag_start();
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
    void contextMenu(V3 o, V3 d) { if (pressed) return; ray(o, d); room(Menu, text([](char* b, int n) { return orca_ar_pick(b, n); })); }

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
            if (!havePlate || std::fabs(d.z) < 1e-6f) return -1.f;
            const float t = -o.z / d.z; const V3 p = o + d * t;
            return t > 0 && p.x >= plateMin.x && p.x <= plateMax.x && p.y >= plateMin.y && p.y <= plateMax.y ? t : -1.f;
        };
        ia.host.draw = [this](const M4& v, const M4&, const EyeView& e, float, float) { drawScene(v, e); };
        ia.onViewport = [this](int action, V3 o, V3 d, float) { pointer(action, o, d); };
        ia.onContextMenu = [this](V3 o, V3 d) { contextMenu(o, d); };
        ia.onPanelPointer = [this](int action, float x, float y) {
            const float amount = action == PanelScroll ? y : 0;
            if (action != PanelScroll) { hoverX = x; hoverY = y; }
            env->CallVoidMethod(gActivity, mPointer, (jint)action, hoverX, hoverY, amount);
        };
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
        mPointer = env->GetMethodID(c, "panelPointer", "(IFFF)V"); mRoom = env->GetMethodID(c, "onRoom", "(ILjava/lang/String;)V");
        mResult = env->GetMethodID(c, "onXrResult", "(ZLjava/lang/String;)V"); mExit = env->GetMethodID(c, "onXrExit", "()V");
        dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        const EGLint want[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
        const EGLint attrs[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE}, pb[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
        EGLConfig cfg = nullptr; EGLint n = 0;
        if (!eglInitialize(dpy, nullptr, nullptr) || !eglChooseConfig(dpy, want, &cfg, 1, &n) || n < 1) { *error = "No OpenGL ES 3"; return false; }
        ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, attrs); pbuffer = eglCreatePbufferSurface(dpy, cfg, pb);
        if (ctx == EGL_NO_CONTEXT || !eglMakeCurrent(dpy, pbuffer, pbuffer, ctx)) { *error = "No OpenGL ES 3 context"; return false; }
        const char* ext = (const char*)glGetString(GL_EXTENSIONS); srgbControl = ext && std::strstr(ext, "GL_EXT_sRGB_write_control");
        LOG("GL %s; sRGB write control %d", (const char*)glGetString(GL_RENDERER), srgbControl);
        PlatformInit p; p.vm = gVm; p.activity = gActivity; p.display = dpy; p.config = cfg; p.context = ctx;
        if (!headset.create(p, "OrcaSlicer AR", error)) return false;
        renderer.init(); orca_ar_gl_created(); hook(); makePanel(); loadModels();
        return true;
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
        static Pose said; const V3 c = apply(ia.model, (plateMin + plateMax) * 0.5f), x = rotate(ia.model.rot, {1, 0, 0}); const Pose now{c, ia.model.rot, ia.model.scale};
        if (!havePlate || headset.needsPlacement || ia.grabbing() || (len(now.pos - said.pos) < 5e-4f && std::fabs(now.scale / said.scale - 1) < 1e-3f && std::fabs(now.rot.x * said.rot.x + now.rot.y * said.rot.y + now.rot.z * said.rot.z + now.rot.w * said.rot.w) > 0.99999f)) return;
        said = now; LOG("plate at %.3f %.3f %.3f, turned %.1f, scale %.4f", c.x, c.y, c.z, std::atan2(-x.z, x.x) * 57.29578f, ia.model.scale * 1000);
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
        bool quit = false;
        while (ok && gRun && !quit) {
            headset.pollEvents(&quit);
            if (env->CallBooleanMethod(gActivity, mUpdate)) ia.panelChanged(renderer);
            if (headset.running()) { headset.frame(ia, renderer); keepPlace(); where(); stats(); }
            else std::this_thread::sleep_for(std::chrono::milliseconds(10));
            if (env->ExceptionCheck()) { env->ExceptionDescribe(); env->ExceptionClear(); }
        }
        headset.destroy();
        eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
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
extern "C" JNIEXPORT void JNICALL Java_org_orcaport_mobile_ar_ArActivity_nativeStop(JNIEnv* e, jobject) {
    if (!gRun.exchange(false)) return;
    if (gThread.joinable()) gThread.join();
    e->DeleteGlobalRef(gActivity); gActivity = nullptr;
}
