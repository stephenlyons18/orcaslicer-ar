// OrcaSlicer AR's render thread: OpenXR session, one GL context for everything. The engine draws its scene straight into
// each eye's image, the app's screens arrive as a SurfaceTexture on a floating panel, and rays from hands or controllers
// become the engine's picks and drags (ar_room.h). Results go to ArActivity as the engine's JSON.
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <android/asset_manager_jni.h>
#include <android/native_window_jni.h>
#include <jni.h>
#include <condition_variable>
#include <sstream>
#include <thread>
#include "ar_room.h"

#ifndef GL_TEXTURE_EXTERNAL_OES
#define GL_TEXTURE_EXTERNAL_OES 0x8D65
#endif

namespace {
JavaVM* gVm = nullptr; jobject gActivity = nullptr;
std::thread gThread; std::atomic<bool> gRun{false};
int gPanelW = 0, gPanelH = 0;
// the 3D view in the app's window: its surface comes and goes with the screens (UI thread); the render thread draws into it
struct { std::mutex m; std::condition_variable taken; ANativeWindow* window = nullptr; int w = 0, h = 0; bool changed = false; } gView;
std::atomic<bool> gRedraw{false}; std::atomic<int> gEdit{-1};    // gEdit: the UI asks for 0 the room, 1 the window

struct App : ArRoom {
    JNIEnv* env = nullptr;
    EGLDisplay dpy = EGL_NO_DISPLAY; EGLContext ctx = EGL_NO_CONTEXT; EGLSurface pbuffer = EGL_NO_SURFACE;
    jmethodID mAttach = nullptr, mUpdate = nullptr, mPointer = nullptr, mRoom = nullptr, mResult = nullptr, mExit = nullptr, mSecond = nullptr, mEditing = nullptr, mDrawn = nullptr, mKey = nullptr, mHints = nullptr, mAway = nullptr;
    // the window's 3D view
    EGLConfig config = nullptr; EGLSurface view = EGL_NO_SURFACE; ANativeWindow* viewWindow = nullptr; int viewW = 0, viewH = 0; bool viewStale = true, animating = false;

    void room(Room kind, const std::string& json) override {
        jstring s = env->NewStringUTF(json.c_str());
        env->CallVoidMethod(gActivity, mRoom, (jint)kind, s); env->DeleteLocalRef(s);
    }
    void key(int code, const std::string& text) override {
        jstring s = env->NewStringUTF(text.c_str()); env->CallVoidMethod(gActivity, mKey, (jint)code, s); env->DeleteLocalRef(s);
    }
    void panelPointer(int action, float x, float y, float amount) override { env->CallVoidMethod(gActivity, mPointer, (jint)action, x, y, amount); }
    void panelSecond(int action, float x, float y) override { env->CallVoidMethod(gActivity, mSecond, (jint)action, x, y); }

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
        mKey = env->GetMethodID(c, "onKey", "(ILjava/lang/String;)V"); mAway = env->GetMethodID(c, "onXrAway", "()V"); mHints = env->GetMethodID(c, "onHints", "(Z)V");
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
        renderer.init(); orca_ar_gl_created(); hook(); ia.onEditInWindow = [](bool on) { gEdit = on; }; ia.onHints = [this](bool on) { env->CallVoidMethod(gActivity, mHints, (jboolean)on); }; makePanel(); loadModels();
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
extern "C" JNIEXPORT void JNICALL Java_org_orcaport_mobile_ar_ArActivity_nativeHints(JNIEnv*, jobject, jboolean on) { gHints = on ? 1 : 0; }
extern "C" JNIEXPORT void JNICALL Java_org_orcaport_mobile_ar_ArActivity_nativeControl(JNIEnv*, jobject, jfloat x, jfloat y, jfloat w, jfloat h) {
    std::lock_guard<std::mutex> l(gControlLock); gControl[0] = x; gControl[1] = y; gControl[2] = w; gControl[3] = h;
}
extern "C" JNIEXPORT void JNICALL Java_org_orcaport_mobile_ar_ArActivity_nativeMulti(JNIEnv*, jobject, jint mode) { gMulti = mode; }
extern "C" JNIEXPORT void JNICALL Java_org_orcaport_mobile_ar_ArActivity_nativeEdit(JNIEnv*, jobject, jboolean window) { gEdit = window ? 1 : 0; }
extern "C" JNIEXPORT void JNICALL Java_org_orcaport_mobile_ar_ArActivity_nativeStop(JNIEnv* e, jobject) {
    if (!gRun.exchange(false)) return;
    if (gThread.joinable()) gThread.join();
    e->DeleteGlobalRef(gActivity); gActivity = nullptr;
}
