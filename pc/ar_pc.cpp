// OrcaSlicer AR on a PC: the room in a headset of an OpenXR runtime (SteamVR, Monado, WiVRn). The loop around ar_room.h, as
// ar_app.cpp is on Android; its Java side is pc/java/.../ar/Room.java. No window of the app yet.
#include <jni.h>
#include <fstream>
#include <iterator>
#include <thread>
#include "../native/ar/ar_room.h"
#include "gl_context.h"

namespace {
std::atomic<bool> gRun{false};
struct { std::mutex m; std::string path; } gPicture;       // asked for; taken after a frame

struct App : ArRoom {
    JNIEnv* env; jobject host; GlContext gl; float told = 0;
    jmethodID mRoom, mPicture, mAway;
    App(JNIEnv* e, jobject h) : env(e), host(h) {
        jclass c = e->GetObjectClass(h); mRoom = e->GetMethodID(c, "onRoom", "(ILjava/lang/String;)V");
        mPicture = e->GetMethodID(c, "onPicture", "(Ljava/lang/String;II[B)V"); mAway = e->GetMethodID(c, "onAway", "()V");
    }

    void room(Room kind, const std::string& json) override {
        if (kind == Menu) { tell("The menus are not in the PC version yet"); return; }
        jstring s = env->NewStringUTF(json.c_str()); env->CallVoidMethod(host, mRoom, (jint)kind, s); env->DeleteLocalRef(s);
    }
    void key(int, const std::string&) override {}                          // (no window: nothing to type into, nothing to point at)
    void panelPointer(int, float, float, float) override {}
    void panelSecond(int, float, float) override {}
    void tell(const char* text) { std::lock_guard<std::mutex> l(gStatusLock); gStatus = text; told = 3; }

    void loadModels(const std::string& folder) {
        for (const char* n : {"touch-plus-left", "touch-plus-right"}) {
            std::ifstream f(folder + "/" + n + ".glb", std::ios::binary); std::vector<uint8_t> b((std::istreambuf_iterator<char>(f)), {});
            if (b.empty()) LOG("no model %s", n); else ia.setModel(n, b);
        }
    }

    bool start(const std::string& models, const std::string& only, std::string* error) {
        // EGL first: the same OpenGL ES as in a headset, and no X server needed. The runtime may offer it and still refuse it: then GLX
        bool ok = false; std::string why;
        for (const char* way : {"egl", "glx"}) {
            if (ok || (!only.empty() && only != way)) continue;
            why.clear(); if (!(way[0] == 'e' ? gl.makeEgl(&why) : gl.makeGlx(&why))) { LOG("%s: %s", way, why.c_str()); *error += std::string(way) + ": " + why + ". "; continue; }
            const char* ext = (const char*)glGetString(GL_EXTENSIONS); srgbControl = desktopGl() || (ext && std::strstr(ext, "GL_EXT_sRGB_write_control"));
            LOG("%s: %s, %s; sRGB write control %d", way, (const char*)glGetString(GL_VERSION), (const char*)glGetString(GL_RENDERER), srgbControl);
            ok = headset.create(gl.at, "OrcaSlicer AR", &why);
            if (!ok) { *error += std::string(way) + ": " + why + ". "; gl.drop(); }
        }
        if (!ok) return false;
        renderer.init(); orca_ar_gl_created(); hook(); loadModels(models);
        return true;
    }

    void picture() {
        std::string path; { std::lock_guard<std::mutex> l(gPicture.m); path.swap(gPicture.path); } if (path.empty()) return;
        const int w = headset.eyeW, h = headset.eyeH; std::vector<uint8_t> both, px((size_t)w * h * 4); GLuint fbo = 0; glGenFramebuffers(1, &fbo); glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        for (GLuint t : headset.mirrorTex) {
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t, 0);
            glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data()); both.insert(both.end(), px.begin(), px.end());
        }
        glBindFramebuffer(GL_FRAMEBUFFER, 0); glDeleteFramebuffers(1, &fbo);
        jstring s = env->NewStringUTF(path.c_str()); jbyteArray b = env->NewByteArray((jsize)both.size()); env->SetByteArrayRegion(b, 0, (jsize)both.size(), (const jbyte*)both.data());
        env->CallVoidMethod(host, mPicture, s, (jint)w, (jint)h, b); env->DeleteLocalRef(b); env->DeleteLocalRef(s);
    }

    void run() {
        bool quit = false, here = false;
        while (gRun && !quit) {
            headset.pollEvents(&quit);
            if (here && !headset.focused()) env->CallVoidMethod(host, mAway);
            here = headset.focused();
            if (told > 0 && (told -= frameTime) <= 0) { std::lock_guard<std::mutex> l(gStatusLock); gStatus.clear(); }
            if (headset.running()) { if (headset.frame(ia, renderer)) picture(); keepPlace(); where(); whatIsSelected(); stats(); }
            else std::this_thread::sleep_for(std::chrono::milliseconds(10));
            if (env->ExceptionCheck()) { env->ExceptionDescribe(); env->ExceptionClear(); }
        }
        headset.destroy(); gl.drop();
    }
};
std::string text(JNIEnv* e, jstring s) { const char* c = e->GetStringUTFChars(s, nullptr); std::string t = c; e->ReleaseStringUTFChars(s, c); return t; }
}  // namespace

/** Runs until the runtime ends the session or nativeStop. null: it did; else why there is no room. graphics: "egl", "glx" or "" for what fits. */
extern "C" JNIEXPORT jstring JNICALL Java_org_orcaport_mobile_ar_Room_nativeRun(JNIEnv* e, jobject self, jstring models, jstring graphics) {
    gRun = true; App app(e, self); std::string error;
    if (!app.start(text(e, models), text(e, graphics), &error)) return e->NewStringUTF(error.c_str());
    LOG("running on %s, %s", app.headset.runtimeName.c_str(), app.headset.systemName.c_str()); app.run();
    return nullptr;
}
extern "C" JNIEXPORT void JNICALL Java_org_orcaport_mobile_ar_Room_nativeStop(JNIEnv*, jclass) { gRun = false; }
extern "C" JNIEXPORT void JNICALL Java_org_orcaport_mobile_ar_Room_nativePicture(JNIEnv* e, jclass, jstring path) { std::string p = text(e, path); std::lock_guard<std::mutex> l(gPicture.m); gPicture.path = p; }
