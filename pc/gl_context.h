// An OpenGL context without a window that the engine can draw with (ES 3 shaders) and an OpenXR runtime can take. Two ways, and
// what the runtime offers decides (docs/PC.md): EGL with OpenGL ES 3, as on a headset; GLX with a desktop context that takes ES shaders.
#pragma once
#include <dlfcn.h>
#include <string>
#include "../native/xr/xr_session.h"

struct GlContext {
    oxr::PlatformInit at; bool glx = false;

    bool makeEgl(std::string* error) {
        const EGLint want[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
        const EGLint attrs[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE}, size[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE}; EGLint n = 0;
        at = {}; at.display = eglGetDisplay(EGL_DEFAULT_DISPLAY); glx = false;
        using Platform = EGLDisplay (*)(EGLenum, void*, const EGLint*);           // no desktop running: Mesa draws without one (EGL_PLATFORM_SURFACELESS_MESA)
        if (!eglInitialize(at.display, nullptr, nullptr)) if (Platform p = (Platform)eglGetProcAddress("eglGetPlatformDisplayEXT")) at.display = p(0x31DD, EGL_DEFAULT_DISPLAY, nullptr);
        if (!eglInitialize(at.display, nullptr, nullptr) || !eglBindAPI(EGL_OPENGL_ES_API) || !eglChooseConfig(at.display, want, &at.config, 1, &n) || n < 1) { *error = "EGL has no OpenGL ES 3"; return false; }
        at.context = eglCreateContext(at.display, at.config, EGL_NO_CONTEXT, attrs); surface = eglCreatePbufferSurface(at.display, at.config, size);
        if (at.context == EGL_NO_CONTEXT || !eglMakeCurrent(at.display, surface, surface, at.context)) { *error = "EGL makes no OpenGL ES 3 context"; drop(); return false; }
        return true;
    }

    /** X11 and GLX are loaded here, so a PC without them still starts. */
    bool makeGlx(std::string* error) {
        at = {}; glx = true;
        void *x = dlopen("libX11.so.6", RTLD_NOW | RTLD_GLOBAL), *g = dlopen("libGLX.so.0", RTLD_NOW | RTLD_GLOBAL); if (!g) g = dlopen("libGL.so.1", RTLD_NOW | RTLD_GLOBAL);
        if (!x || !g) { *error = "no X11 or GLX"; return false; }
        const auto fn = [](void* lib, const char* name, auto& f) { f = reinterpret_cast<std::decay_t<decltype(f)>>(dlsym(lib, name)); return f != nullptr; };
        struct Visual { void* visual; unsigned long id; };      // the head of XVisualInfo
        int (*threads)(); Display* (*open)(const char*); int (*screen)(Display*); int (*xfree)(void*); void (*(*address)(const unsigned char*))();
        GLXFBConfig* (*choose)(Display*, int, const int*, int*); Visual* (*visual)(Display*, GLXFBConfig); GLXDrawable (*buffer)(Display*, GLXFBConfig, const int*);
        if (!fn(x, "XInitThreads", threads) || !fn(x, "XOpenDisplay", open) || !fn(x, "XDefaultScreen", screen) || !fn(x, "XFree", xfree) || !fn(x, "XCloseDisplay", closeDisplay) ||
            !fn(g, "glXGetProcAddressARB", address) || !fn(g, "glXChooseFBConfig", choose) || !fn(g, "glXGetVisualFromFBConfig", visual) || !fn(g, "glXCreatePbuffer", buffer) ||
            !fn(g, "glXMakeContextCurrent", current) || !fn(g, "glXDestroyContext", destroyContext)) { *error = "no GLX 1.3"; return false; }
        threads();                                               // the runtime uses the display in threads of its own
        if (!(at.xDisplay = open(nullptr))) { *error = "no X display"; return false; }
        const int want[] = {0x8011, 1 /* GLX_RENDER_TYPE: RGBA */, 0x8010, 5 /* GLX_DRAWABLE_TYPE: window, pbuffer */, 8, 8, 9, 8, 10, 8, 11, 8 /* red to alpha */, 5, 1 /* GLX_DOUBLEBUFFER */, 0}; int n = 0;
        GLXFBConfig* all = choose(at.xDisplay, screen(at.xDisplay), want, &n); if (!all || n < 1) { *error = "GLX has no RGBA configuration"; drop(); return false; }
        at.fbConfig = all[0]; xfree(all); if (Visual* v = visual(at.xDisplay, at.fbConfig)) { at.visual = (uint32_t)v->id; xfree(v); }
        const int size[] = {0x8041, 16, 0x8040, 16, 0 /* GLX_PBUFFER_WIDTH, HEIGHT */}; at.drawable = buffer(at.xDisplay, at.fbConfig, size);
        using Create = GLXContext (*)(Display*, GLXFBConfig, GLXContext, int, const int*);
        const int attrs[] = {0x2091, 4, 0x2092, 5 /* 4.5: the ES 3.1 shaders are in it */, 0x9126, 2 /* compatibility profile: as in ES, vertex array 0 exists */, 0};
        if (Create create = (Create)address((const unsigned char*)"glXCreateContextAttribsARB")) at.glx = create(at.xDisplay, at.fbConfig, nullptr, 1, attrs);
        if (!at.glx || !current(at.xDisplay, at.drawable, at.drawable, at.glx)) { *error = "GLX makes no OpenGL 4.5 context"; drop(); return false; }
        return true;
    }

    void drop() {
        if (glx) {
            if (at.glx) { current(at.xDisplay, 0, 0, nullptr); destroyContext(at.xDisplay, at.glx); }
            if (at.xDisplay) closeDisplay(at.xDisplay);
        } else if (at.display != EGL_NO_DISPLAY) {
            eglMakeCurrent(at.display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            if (surface != EGL_NO_SURFACE) eglDestroySurface(at.display, surface);
            if (at.context != EGL_NO_CONTEXT) eglDestroyContext(at.display, at.context);
            surface = EGL_NO_SURFACE;
        }
        at = {};
    }
private:
    EGLSurface surface = EGL_NO_SURFACE;
    int (*closeDisplay)(Display*) = nullptr; int (*current)(Display*, GLXDrawable, GLXDrawable, GLXContext) = nullptr; void (*destroyContext)(Display*, GLXContext) = nullptr;
};
