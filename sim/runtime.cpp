// A simulated headset: an OpenXR runtime for the Android emulator. The app is the unchanged APK; its OpenXR loader finds
// this library through RuntimeBroker.java as it would find a real headset's. tools/sim.py moves the head and hands and takes
// pictures over a local socket. It is stricter than real runtimes: whatever the specification forbids is kept in the report.
// What it cannot tell: comfort, real speed, real cameras and tracking, and quirks of a vendor's runtime.
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <android/log.h>
#include <jni.h>
#include <sys/socket.h>
#include <sys/system_properties.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#define XR_USE_PLATFORM_ANDROID
#define XR_USE_GRAPHICS_API_OPENGL_ES
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include <openxr/openxr_loader_negotiation.h>
#include "../native/xr/hands.h"
#include "../native/xr/interaction.h"          // HandInput
#include "controller_paths.h"                  // generated: kControllerPaths, from tests/data/controller_paths.txt

#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "orcasim", __VA_ARGS__)
using namespace oxr;

namespace {
using Lock = std::unique_lock<std::mutex>;

/** The kinds of headset, by what they offer. "quest3s" follows Meta's documentation; it was not recorded from one. */
struct Device {
    const char *name, *runtime, *system; std::vector<const char*> exts; std::vector<XrEnvironmentBlendMode> blend;
    std::vector<const char*> controllers;      // the profiles it can report, best first
    bool stage; uint32_t w, h, maxLayers; float hz;
};
const std::vector<const char*> kBase{XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME, XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME};
std::vector<const char*> with(std::vector<const char*> more) { more.insert(more.begin(), kBase.begin(), kBase.end()); return more; }
const std::vector<Device> kDevices{
    {"quest3s", "Simulated Quest 3S", "Simulated Quest 3S",
     with({XR_KHR_ANDROID_THREAD_SETTINGS_EXTENSION_NAME, XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME, XR_FB_PASSTHROUGH_EXTENSION_NAME,
           XR_FB_COMPOSITION_LAYER_SETTINGS_EXTENSION_NAME, XR_EXT_HAND_TRACKING_EXTENSION_NAME, XR_FB_HAND_TRACKING_AIM_EXTENSION_NAME,
           XR_EXT_HAND_INTERACTION_EXTENSION_NAME, XR_META_TOUCH_CONTROLLER_PLUS_EXTENSION_NAME, XR_FB_TOUCH_CONTROLLER_PRO_EXTENSION_NAME}),
     {XR_ENVIRONMENT_BLEND_MODE_OPAQUE}, {"/interaction_profiles/meta/touch_controller_plus", "/interaction_profiles/oculus/touch_controller"}, true, 1680, 1760, 16, 72},
    {"blend", "Simulated generic runtime", "Headset with standard blending and hands",
     with({XR_EXT_HAND_TRACKING_EXTENSION_NAME, XR_EXT_HAND_INTERACTION_EXTENSION_NAME, "XR_KHR_generic_controller", XR_EXT_UUID_EXTENSION_NAME,
           XR_EXT_RENDER_MODEL_EXTENSION_NAME, XR_EXT_INTERACTION_RENDER_MODEL_EXTENSION_NAME}),
     {XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND, XR_ENVIRONMENT_BLEND_MODE_OPAQUE}, {"/interaction_profiles/khr/generic_controller"}, true, 1728, 1728, 16, 90},
    {"vr", "Simulated minimal runtime", "VR-only headset, simplest controllers, no floor", with({}),
     {XR_ENVIRONMENT_BLEND_MODE_OPAQUE}, {"/interaction_profiles/khr/simple_controller"}, false, 1440, 1600, 16, 72},
};
const char* const kHandProfile = "/interaction_profiles/ext/hand_interaction_ext";

struct ActionSet { std::string name; bool attached = false; };
struct Action { ActionSet* set; std::string name; XrActionType type; std::vector<XrPath> sub; std::map<XrPath, float> was; };
struct Space { Action* action = nullptr; int hand = -1; bool grip = false; XrReferenceSpaceType ref = XR_REFERENCE_SPACE_TYPE_MAX_ENUM; Pose offset; bool model = false; };
struct Swapchain { int w, h; int64_t format; std::vector<GLuint> images; int next = 0; int acquired = -1; bool waited = false, everReleased = false; int last = 0; };
struct Tracker { int hand; };
struct Hand {
    enum Mode { Off, Controller, Bare } mode = Off;
    Pose aim{V3{0, 1.2f, -0.3f}, Q{}, 1};      // where a controller points from, or a palm
    std::map<std::string, float> value;        // trigger, squeeze, stickx, sticky, pinch, fist, middle, or a button's path ("a/click")
    bool tracked = true; V3 rayDir{0, 0, -1};
};

struct Sim {
    std::mutex m; std::condition_variable cv;
    const Device* dev = &kDevices[0];
    std::set<std::string> on;                                   // enabled extensions
    std::vector<std::string> paths{""}; std::map<std::string, XrPath> pathIds;
    std::map<std::string, std::string> known;                   // "profile left|right component" -> type
    std::map<std::string, std::vector<XrActionSuggestedBinding>> bindings;
    std::deque<XrSessionState> states; bool profileEvent = false, modelEvent = false, modelsKnown = false; int assets = 0; XrSessionState state = XR_SESSION_STATE_UNKNOWN;
    bool instance = false, session = false, begun = false, attached = false, requirements = false, passthroughOn = false, exitAsked = false;
    int waits = 0, begins = 0; long frames = 0, haptics = 0, skipped = 0; double workMs = 0; int64_t nextFrame = 0, workStart = 0; XrTime lastPredicted = 0;
    Pose head{V3{0, 1.6f, 0}, Q{}, 1}; bool headTracked = true, unworn = false; Hand hand[2];
    std::vector<std::string> broken; std::map<std::string, int> brokenCount;
    std::string layersText;                                     // the last frame's layers, for tools/sim.py
    std::string calls;                                          // notable calls the app made
    // compositor
    EGLDisplay dpy = EGL_NO_DISPLAY; EGLContext appCtx = EGL_NO_CONTEXT, ctx = EGL_NO_CONTEXT; EGLSurface pb = EGL_NO_SURFACE;
    GLuint progRoom = 0, progQuad = 0, vao = 0, fbo = 0, out = 0; int outW = 0, outH = 0;
    int shotEye = -1; bool shotDone = false; std::vector<uint8_t> shot;
};
Sim S;

int64_t now() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000000LL + t.tv_nsec; }
void bad(const std::string& what) { if (!S.brokenCount[what]++) { S.broken.push_back(what); LOG("NOT ALLOWED: %s", what.c_str()); } }
XrResult no(XrResult r, const std::string& what) { bad(what); return r; }
bool enabled(const char* e) { return S.on.count(e) != 0; }
bool offered(const char* e) { for (auto x : S.dev->exts) if (!std::strcmp(x, e)) return true; return false; }
std::string pathText(XrPath p) { return p > 0 && p < S.paths.size() ? S.paths[p] : std::string(); }
int handOf(XrPath p) { const std::string s = pathText(p); return s.rfind("/user/hand/left", 0) == 0 ? 0 : s.rfind("/user/hand/right", 0) == 0 ? 1 : -1; }
XrPosef toXr(const Pose& p) { XrPosef o; o.orientation = {p.rot.x, p.rot.y, p.rot.z, p.rot.w}; o.position = {p.pos.x, p.pos.y, p.pos.z}; return o; }
Pose fromXr(const XrPosef& p) { return {V3{p.position.x, p.position.y, p.position.z}, Q{p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w}, 1}; }
void checkPose(const XrPosef& p, const char* where) {
    const float n = p.orientation.x * p.orientation.x + p.orientation.y * p.orientation.y + p.orientation.z * p.orientation.z + p.orientation.w * p.orientation.w;
    if (!(std::fabs(n - 1) < 0.02f) || !std::isfinite(p.position.x + p.position.y + p.position.z)) bad(std::string("a pose that is not valid: ") + where);
}
/** Two-call idiom. */
template <class T, class F> XrResult list(uint32_t cap, uint32_t* n, T* out, size_t count, F fill) {
    *n = (uint32_t)count; if (!cap) return XR_SUCCESS; if (cap < count) return XR_ERROR_SIZE_INSUFFICIENT;
    for (size_t i = 0; i < count; ++i) fill(out[i], i);
    return XR_SUCCESS;
}

// ---- the profile each hand reports, and what its buttons say
std::string profileOf(int h) {
    if (!S.attached) return "";
    const Hand& x = S.hand[h];
    if (x.mode == Hand::Bare) return S.bindings.count(kHandProfile) ? kHandProfile : "";
    if (x.mode == Hand::Controller) for (auto c : S.dev->controllers) if (S.bindings.count(c)) return c;
    return "";
}
float component(const Hand& h, const std::string& c, int axis) {
    auto v = [&](const char* n) { auto it = h.value.find(n); return it == h.value.end() ? 0.f : it->second; };
    if (c.rfind("trigger/", 0) == 0 || c.rfind("select/", 0) == 0) return v("trigger");
    if (c.rfind("squeeze/", 0) == 0) return v("squeeze");
    if (c == "thumbstick" || c == "trackpad") return v(axis ? "sticky" : "stickx");
    if (c.rfind("aim_activate_ext/", 0) == 0 || c.rfind("pinch_ext/", 0) == 0) return v("pinch");
    if (c.rfind("grasp_ext/", 0) == 0) return v("fist");
    return v(c.c_str());
}
bool actionValue(Action* a, XrPath sub, float out[2]) {
    bool active = false; out[0] = out[1] = 0;
    for (int h = 0; h < 2; ++h) {
        if (sub != XR_NULL_PATH && handOf(sub) != h) continue;
        auto it = S.bindings.find(profileOf(h)); if (it == S.bindings.end()) continue;
        for (auto& b : it->second) if ((Action*)b.action == a && handOf(b.binding) == h) {
            active = true; const std::string full = pathText(b.binding); const size_t i = full.find("/input/"); if (i == std::string::npos) continue;
            for (int k = 0; k < 2; ++k) { const float v = S.state == XR_SESSION_STATE_FOCUSED ? component(S.hand[h], full.substr(i + 7), k) : 0; if (std::fabs(v) > std::fabs(out[k])) out[k] = v; }
        }
    }
    return active;
}
HandInput joints(int h) {
    HandInput in; const Hand& x = S.hand[h]; auto v = [&](const char* n) { auto it = x.value.find(n); return it == x.value.end() ? 0.f : it->second; };
    syntheticHand(in, x.aim, h == 0, v("pinch"), v("fist"), v("middle"), 0.25f);
    return in;
}
/** Where a space is in the stage (its floor is y = 0). */
bool locate(const Space* s, Pose* p) {
    Pose base; bool ok = true;
    if (s->model) { const Hand& h = S.hand[s->hand]; ok = h.mode == Hand::Controller && h.tracked && S.state == XR_SESSION_STATE_FOCUSED; base = h.aim; }
    else if (s->action) {
        const Hand& h = S.hand[s->hand]; ok = h.tracked && !profileOf(s->hand).empty() && S.state == XR_SESSION_STATE_FOCUSED;
        base = h.aim;
        if (h.mode == Hand::Bare) base = s->grip ? h.aim : Pose{h.aim.pos + h.rayDir * 0.05f, lookRot(h.rayDir), 1};
        else if (s->grip) base = compose(h.aim, Pose{V3{0, -0.03f, 0.05f}, axisAngle({1, 0, 0}, 0.6f), 1});   // a Touch grip leans back from its ray
    } else if (s->ref == XR_REFERENCE_SPACE_TYPE_VIEW) { base = S.head; ok = S.headTracked; }
    else if (s->ref == XR_REFERENCE_SPACE_TYPE_LOCAL) base = Pose{V3{0, 1.6f, 0}, Q{}, 1};
    *p = compose(base, s->offset); return ok;
}

// ---- the compositor: a room for the cameras to see, the layers over it; one eye, only when a picture was asked for
const char* kQuadV = R"(#version 300 es
uniform mat4 mvp; uniform vec4 uv; uniform bool full; out vec2 t;
void main(){ vec2 c=vec2(gl_VertexID&1,gl_VertexID>>1); t=uv.xy+c*uv.zw; gl_Position=full?vec4(c*2.-1.,0,1):mvp*vec4(c-.5,0,1); })";
const char* kQuadF = R"(#version 300 es
precision highp float; uniform sampler2D s; uniform bool opaque; in vec2 t; out vec4 o; void main(){ o=texture(s,t); if(opaque) o.a=1.; })";
const char* kRoomF = R"(#version 300 es
precision highp float; in vec2 t; out vec4 o; uniform vec4 lrud; uniform mat4 cam;
void main(){ vec3 d=normalize(mat3(cam)*vec3(mix(lrud.x,lrud.y,t.x),mix(lrud.w,lrud.z,t.y),-1.)), p=cam[3].xyz;
 vec3 lo=vec3(-2.2,0,-2.8),hi=vec3(2.2,2.5,1.6),a=(mix(lo,hi,step(0.,d))-p)/d; float k=min(a.x,min(a.y,a.z)); vec3 q=p+d*k,c;
 if(k==a.y&&d.y<0.){ vec2 b=q.xz*vec2(7.,1.1); b.y+=fract(floor(b.x)*.37); vec2 f=fract(b); c=vec3(.42,.27,.16)*(.8+.3*fract(sin(dot(floor(b),vec2(12.9,78.2)))*43758.5)); if(f.x<.03||f.y<.006)c*=.5; }
 else if(k==a.y) c=vec3(.75); else { c=(k==a.z)?vec3(.55,.60,.62):vec3(.48,.53,.56); if(q.y<.1)c=vec3(.8);
  if(k==a.z&&d.z<0.&&abs(q.x-1.1)<.45&&abs(q.y-1.5)<.55) c=(abs(q.x-1.1)<.41&&abs(q.y-1.5)<.51)?vec3(.55,.75,.95):vec3(.9);
  if(k==a.z&&d.z<0.&&abs(q.x+1.2)<.5&&abs(q.y-1.6)<.35) c=vec3(.7,.35,.25)*(.6+.4*sin(q.x*14.)*sin(q.y*11.)); }
 o=vec4(pow(c,vec3(2.2))*(1.-.05*k),1); })";
GLuint program(const char* vs, const char* fs) {
    auto sh = [](GLenum t, const char* s) { GLuint x = glCreateShader(t); glShaderSource(x, 1, &s, nullptr); glCompileShader(x); GLint ok = 0; glGetShaderiv(x, GL_COMPILE_STATUS, &ok);
        if (!ok) { char l[512]; glGetShaderInfoLog(x, 512, nullptr, l); LOG("simulator shader: %s", l); } return x; };
    GLuint p = glCreateProgram(); glAttachShader(p, sh(GL_VERTEX_SHADER, vs)); glAttachShader(p, sh(GL_FRAGMENT_SHADER, fs)); glLinkProgram(p); return p;
}
struct Current {                                                // our own context for a moment (a runtime leaves the app's alone)
    EGLSurface d, r; EGLContext c; bool ok;
    Current() { d = eglGetCurrentSurface(EGL_DRAW); r = eglGetCurrentSurface(EGL_READ); c = eglGetCurrentContext(); ok = eglMakeCurrent(S.dpy, S.pb, S.pb, S.ctx); }
    ~Current() { eglMakeCurrent(S.dpy, d, r, c); }
};
const float kFov[4] = {-0.90f, 0.78f, 0.80f, -0.86f};          // the left eye's left, right, up, down; the right eye mirrors it
XrFovf fovOf(int eye) { return eye ? XrFovf{-kFov[1], -kFov[0], kFov[2], kFov[3]} : XrFovf{kFov[0], kFov[1], kFov[2], kFov[3]}; }
Pose eyeOf(int eye) { return compose(S.head, Pose{V3{eye ? 0.0315f : -0.0315f, 0, 0}, Q{}, 1}); }

void compose_(const XrFrameEndInfo* ei, int eye) {
    glFlush(); Current cur; if (!cur.ok) { LOG("simulator: no context"); return; }
    if (!S.progQuad) { S.progQuad = program(kQuadV, kQuadF); S.progRoom = program(kQuadV, kRoomF); glGenVertexArrays(1, &S.vao); glGenFramebuffers(1, &S.fbo); }
    const int w = (int)S.dev->w, h = (int)S.dev->h;
    if (S.outW != w || S.outH != h) { if (S.out) glDeleteTextures(1, &S.out); glGenTextures(1, &S.out); glBindTexture(GL_TEXTURE_2D, S.out); glTexStorage2D(GL_TEXTURE_2D, 1, GL_SRGB8_ALPHA8, w, h); S.outW = w; S.outH = h; }
    glBindFramebuffer(GL_FRAMEBUFFER, S.fbo); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, S.out, 0);
    glViewport(0, 0, w, h); glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT); glBindVertexArray(S.vao); glDisable(GL_DEPTH_TEST); glDisable(GL_CULL_FACE);
    const XrFovf f = fovOf(eye); const Pose ep = eyeOf(eye); const M4 vp = mul(projectionFov(f.angleLeft, f.angleRight, f.angleUp, f.angleDown, 0.02f, 50), viewFrom(ep));
    auto room = [&] {
        glUseProgram(S.progRoom); glDisable(GL_BLEND); const M4 c = fromPose(ep);
        glUniform1i(glGetUniformLocation(S.progRoom, "full"), 1); glUniform4f(glGetUniformLocation(S.progRoom, "uv"), 0, 0, 1, 1);
        glUniform4f(glGetUniformLocation(S.progRoom, "lrud"), std::tan(f.angleLeft), std::tan(f.angleRight), std::tan(f.angleUp), std::tan(f.angleDown));
        glUniformMatrix4fv(glGetUniformLocation(S.progRoom, "cam"), 1, GL_FALSE, c.m); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    };
    auto image = [&](const XrSwapchainSubImage& si, XrCompositionLayerFlags flags, const M4* mvp) {
        Swapchain* sc = (Swapchain*)si.swapchain; const XrRect2Di& r = si.imageRect;
        const bool blend = flags & XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
        glUseProgram(S.progQuad); glEnable(GL_BLEND);
        if (flags & XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT) glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA); else glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, sc->images[sc->last]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glUniform1i(glGetUniformLocation(S.progQuad, "opaque"), !blend); glUniform1i(glGetUniformLocation(S.progQuad, "full"), !mvp);
        glUniform4f(glGetUniformLocation(S.progQuad, "uv"), (float)r.offset.x / sc->w, (float)r.offset.y / sc->h, (float)r.extent.width / sc->w, (float)r.extent.height / sc->h);
        if (mvp) glUniformMatrix4fv(glGetUniformLocation(S.progQuad, "mvp"), 1, GL_FALSE, mvp->m);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    };
    if (ei->environmentBlendMode != XR_ENVIRONMENT_BLEND_MODE_OPAQUE) room();
    for (uint32_t i = 0; i < ei->layerCount; ++i) {
        const XrCompositionLayerBaseHeader* l = ei->layers[i];
        if (l->type == XR_TYPE_COMPOSITION_LAYER_PASSTHROUGH_FB) { if (S.passthroughOn) room(); }
        else if (l->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION) image(((const XrCompositionLayerProjection*)l)->views[eye].subImage, l->layerFlags, nullptr);
        else if (l->type == XR_TYPE_COMPOSITION_LAYER_QUAD) {
            auto* q = (const XrCompositionLayerQuad*)l; Pose sp; locate((Space*)q->space, &sp);
            M4 size = identity(); size.m[0] = q->size.width; size.m[5] = q->size.height;
            const M4 mvp = mul(vp, mul(fromPose(compose(sp, fromXr(q->pose))), size)); image(q->subImage, l->layerFlags, &mvp);
        }
    }
    S.shot.resize((size_t)w * h * 4); glPixelStorei(GL_PACK_ALIGNMENT, 1);
    // in strips: after one read of the whole picture the emulator passes every later GL call on slowly, until the app restarts
    for (int y = 0; y < h; y += 16) glReadPixels(0, y, w, std::min(16, h - y), GL_RGBA, GL_UNSIGNED_BYTE, S.shot.data() + (size_t)y * w * 4);
    while (GLenum e = glGetError()) LOG("simulator GL error %x", e);
}

// ---- the socket: one command a line, one answer (see tools/sim.py)
std::string status() {
    std::ostringstream o; auto str = [](const std::string& s) { std::string r = "\""; for (char c : s) { if (c == '"' || c == '\\') r += '\\'; r += c; } return r + "\""; };
    o << "{\"device\":" << str(S.dev->name) << ",\"session\":" << S.session << ",\"state\":" << (int)S.state << ",\"frames\":" << S.frames << ",\"workMs\":" << (S.frames ? S.workMs / S.frames : 0)
      << ",\"passthrough\":" << S.passthroughOn << ",\"haptics\":" << S.haptics << ",\"profiles\":[" << str(profileOf(0)) << "," << str(profileOf(1)) << "],\"layers\":[" << S.layersText << "],\"calls\":" << str(S.calls) << ",\"broken\":[";
    for (size_t i = 0; i < S.broken.size(); ++i) o << (i ? "," : "") << str(S.broken[i] + " (x" + std::to_string(S.brokenCount[S.broken[i]]) + ")");
    o << "]}"; return o.str();
}
void setAim(int i, V3 target) {                                // points hand i's ray at a place
    Hand& h = S.hand[i];
    if (h.mode == Hand::Bare) { h.rayDir = norm(target - shoulderPoint(S.head, i == 0)); h.aim = palmForRay(S.head, i == 0, h.rayDir); }
    else { h.rayDir = norm(target - h.aim.pos); h.aim.rot = lookRot(h.rayDir); }
}
std::string command(const std::string& line, bool* picture) {
    std::istringstream in(line); std::string c, who; in >> c; Lock l(S.m);
    auto hand = [&] { in >> who; return who == "R" ? 1 : 0; }; auto vec = [&] { V3 v; in >> v.x >> v.y >> v.z; return v; };
    if (c == "status") return status();
    if (c == "clear") { S.broken.clear(); S.brokenCount.clear(); S.frames = 0; S.workMs = 0; S.haptics = 0; return "ok"; }
    if (c == "head") { const V3 p = vec(); float yaw = 0, pitch = 0; in >> yaw >> pitch; S.head = {p, qnorm(axisAngle({0, 1, 0}, yaw) * axisAngle({1, 0, 0}, pitch)), 1}; return "ok"; }
    if (c == "mode") { const int i = hand(); std::string m; in >> m; S.hand[i].mode = m == "hand" ? Hand::Bare : m == "controller" ? Hand::Controller : Hand::Off; S.hand[i].value.clear(); S.profileEvent = true; return "ok"; }
    if (c == "at") { const int i = hand(); S.hand[i].aim.pos = vec(); return "ok"; }               // a controller's place
    if (c == "aim") { const int i = hand(); setAim(i, vec()); return "ok"; }
    if (c == "palm") { const int i = hand(); const V3 p = vec(), d = vec(); S.hand[i].aim = {p, lookRot(norm(d)), 1}; S.hand[i].rayDir = norm(d); return "ok"; }
    if (c == "tip") { const int i = hand(); const V3 p = vec(), d = vec(); S.hand[i].aim = palmForTip(i == 0, p, norm(d)); S.hand[i].rayDir = norm(d); return "ok"; }
    if (c == "pinch") {                                        // a bare hand whose thumb and index finger meet at this place
        const int i = hand(); const V3 p = vec(), d = vec(); Pose at{p, lookRot(norm(d)), 1}; HandInput h; syntheticHand(h, at, i == 0, 1, 0, 0, 0.25f);
        at.pos = at.pos + p - (h.joints[JThumbTip].pos + h.joints[JIndexTip].pos) * 0.5f; S.hand[i].aim = at; S.hand[i].rayDir = norm(d); return "ok";
    }
    if (c == "set") { const int i = hand(); std::string n; float v = 0; in >> n >> v; S.hand[i].value[n] = v; return "ok"; }
    if (c == "track") { const int i = hand(); int v = 1; in >> v; S.hand[i].tracked = v; return "ok"; }
    if (c == "focus") { int v = 1; in >> v; if (S.begun) S.states.push_back(v ? XR_SESSION_STATE_FOCUSED : XR_SESSION_STATE_VISIBLE); return "ok"; }
    if (c == "worn") {                                         // taken off: the session stops; put on again: it may start
        int v = 1; in >> v; S.unworn = !v;
        if (!v && S.begun) { S.states.push_back(XR_SESSION_STATE_VISIBLE); S.states.push_back(XR_SESSION_STATE_SYNCHRONIZED); S.states.push_back(XR_SESSION_STATE_STOPPING); }
        else if (v && !S.begun && S.session) S.states.push_back(XR_SESSION_STATE_READY);
        return "ok";
    }
    if (c == "exit") { S.exitAsked = true; if (S.begun) S.states.push_back(XR_SESSION_STATE_STOPPING); return "ok"; }
    if (c == "shot") {
        int eye = 0; in >> eye; S.shotDone = false; S.shotEye = eye;
        if (!S.cv.wait_for(l, std::chrono::seconds(20), [] { return S.shotDone; })) { S.shotEye = -1; return "error no frame arrived"; }
        std::vector<uint8_t> e; e.reserve(S.shot.size() * 9 / 8);        // no newline bytes: adb on Windows would change them
        for (uint8_t b : S.shot) if (b == 10 || b == 27) { e.push_back(27); e.push_back(b == 10 ? 1 : 2); } else e.push_back(b);
        S.shot.swap(e);
        *picture = true; return "shot " + std::to_string(S.outW) + " " + std::to_string(S.outH) + " " + std::to_string(S.shot.size());
    }
    return "error unknown command " + c;
}
void serve() {
    // in the app's own folder: "adb root" may open it there, other apps may not
    char pkg[128] = ""; if (FILE* f = std::fopen("/proc/self/cmdline", "r")) { if (!std::fgets(pkg, sizeof pkg, f)) pkg[0] = 0; std::fclose(f); }
    int s = socket(AF_UNIX, SOCK_STREAM, 0); sockaddr_un a{}; a.sun_family = AF_UNIX; std::snprintf(a.sun_path, sizeof a.sun_path, "/data/data/%s/orcasim", pkg); unlink(a.sun_path);
    if (bind(s, (sockaddr*)&a, sizeof a) || listen(s, 1)) { LOG("no control socket: %s", std::strerror(errno)); return; }
    LOG("control socket open");
    auto all = [](int c, const void* p, size_t n) { const char* b = (const char*)p; while (n) { ssize_t k = send(c, b, n, MSG_NOSIGNAL); if (k <= 0) return false; b += k; n -= (size_t)k; } return true; };
    for (;;) {
        const int c = accept(s, nullptr, nullptr); if (c < 0) continue;
        std::string buf; char tmp[512]; ssize_t n; bool alive = true;
        while (alive && (n = read(c, tmp, sizeof tmp)) > 0) {
            buf.append(tmp, (size_t)n);
            for (size_t e; alive && (e = buf.find('\n')) != std::string::npos;) {
                const std::string line = buf.substr(0, e); buf.erase(0, e + 1); bool picture = false;
                const std::string r = command(line, &picture) + "\n"; alive = all(c, r.data(), r.size()) && (!picture || all(c, S.shot.data(), S.shot.size()));
            }
        }
        close(c);
    }
}

// ================================================================ the OpenXR functions the app may call
#define API static XRAPI_ATTR XrResult XRAPI_CALL
#define SESSION if (!S.session || h != (XrSession)&S.session) return no(XR_ERROR_HANDLE_INVALID, std::string(__func__) + " without a session")

API xrEnumerateInstanceExtensionProperties_(const char*, uint32_t cap, uint32_t* n, XrExtensionProperties* p) {
    char v[PROP_VALUE_MAX] = ""; __system_property_get("debug.orcasim.device", v);
    for (auto& d : kDevices) if (!std::strcmp(d.name, v)) S.dev = &d;
    return list(cap, n, p, S.dev->exts.size(), [](XrExtensionProperties& e, size_t i) { std::strcpy(e.extensionName, S.dev->exts[i]); e.extensionVersion = 1; });
}
API xrCreateInstance_(const XrInstanceCreateInfo* ci, XrInstance* out) {
    Lock l(S.m); if (S.instance) return no(XR_ERROR_LIMIT_REACHED, "a second instance");
    S.on.clear();
    for (uint32_t i = 0; i < ci->enabledExtensionCount; ++i) {
        if (!offered(ci->enabledExtensionNames[i])) return no(XR_ERROR_EXTENSION_NOT_PRESENT, std::string("enabled an extension this headset has not got: ") + ci->enabledExtensionNames[i]);
        if (!S.on.insert(ci->enabledExtensionNames[i]).second) bad(std::string("enabled twice: ") + ci->enabledExtensionNames[i]);
    }
    if (!enabled(XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME)) return no(XR_ERROR_INITIALIZATION_FAILED, "XR_KHR_android_create_instance is required on Android");
    bool activity = false; for (auto* x = (const XrBaseInStructure*)ci->next; x; x = x->next) if (x->type == XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR) activity = ((const XrInstanceCreateInfoAndroidKHR*)x)->applicationActivity;
    if (!activity) return no(XR_ERROR_INITIALIZATION_FAILED, "no activity given");
    if (S.known.empty()) { std::istringstream in(kControllerPaths); for (std::string line; std::getline(in, line);) { std::istringstream f(line); std::string p, h, c, t; if (line[0] != '#' && f >> p >> h >> c >> t) S.known[p + " " + h + " " + c] = t; } }
    static bool serving = false; if (!serving) { serving = true; std::thread(serve).detach(); }
    S.instance = true; *out = (XrInstance)&S.instance; LOG("instance for %s on %s", ci->applicationInfo.applicationName, S.dev->system);
    return XR_SUCCESS;
}
API xrDestroyInstance_(XrInstance) { Lock l(S.m); if (S.session) bad("the instance went before its session"); S.instance = false; S.bindings.clear(); return XR_SUCCESS; }
API xrGetInstanceProperties_(XrInstance, XrInstanceProperties* p) { std::strcpy(p->runtimeName, S.dev->runtime); p->runtimeVersion = 1; return XR_SUCCESS; }
API xrResultToString_(XrInstance, XrResult r, char b[XR_MAX_RESULT_STRING_SIZE]) { std::snprintf(b, XR_MAX_RESULT_STRING_SIZE, "XrResult %d", (int)r); return XR_SUCCESS; }
API xrPollEvent_(XrInstance, XrEventDataBuffer* e) {
    Lock l(S.m);
    if (e->type != XR_TYPE_EVENT_DATA_BUFFER) bad("xrPollEvent: the buffer's type was not reset");
    if (!S.states.empty()) {
        auto* s = (XrEventDataSessionStateChanged*)e; *s = {XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED}; s->session = (XrSession)&S.session; s->state = S.state = S.states.front(); s->time = now(); S.states.pop_front();
        if (S.state == XR_SESSION_STATE_FOCUSED) S.profileEvent = true;
        return XR_SUCCESS;
    }
    if (S.profileEvent && S.attached && S.session) { S.profileEvent = false; auto* s = (XrEventDataInteractionProfileChanged*)e; *s = {XR_TYPE_EVENT_DATA_INTERACTION_PROFILE_CHANGED}; s->session = (XrSession)&S.session; return XR_SUCCESS; }
    if (S.modelEvent && S.session) { S.modelEvent = false; auto* s = (XrEventDataInteractionRenderModelsChangedEXT*)e; *s = {XR_TYPE_EVENT_DATA_INTERACTION_RENDER_MODELS_CHANGED_EXT}; return XR_SUCCESS; }
    return XR_EVENT_UNAVAILABLE;
}
API xrGetSystem_(XrInstance, const XrSystemGetInfo* gi, XrSystemId* id) { if (gi->formFactor != XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY) return XR_ERROR_FORM_FACTOR_UNSUPPORTED; *id = 1; return XR_SUCCESS; }
API xrGetSystemProperties_(XrInstance, XrSystemId, XrSystemProperties* p) {
    std::strcpy(p->systemName, S.dev->system); p->systemId = 1; p->graphicsProperties = {4096, 4096, S.dev->maxLayers}; p->trackingProperties = {XR_TRUE, XR_TRUE};
    for (auto* x = (XrBaseOutStructure*)p->next; x; x = x->next) if (x->type == XR_TYPE_SYSTEM_HAND_TRACKING_PROPERTIES_EXT) ((XrSystemHandTrackingPropertiesEXT*)x)->supportsHandTracking = XR_TRUE;
    return XR_SUCCESS;
}
API xrEnumerateEnvironmentBlendModes_(XrInstance, XrSystemId, XrViewConfigurationType, uint32_t cap, uint32_t* n, XrEnvironmentBlendMode* p) { return list(cap, n, p, S.dev->blend.size(), [](XrEnvironmentBlendMode& m, size_t i) { m = S.dev->blend[i]; }); }
API xrEnumerateViewConfigurations_(XrInstance, XrSystemId, uint32_t cap, uint32_t* n, XrViewConfigurationType* p) { return list(cap, n, p, 1, [](XrViewConfigurationType& m, size_t) { m = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO; }); }
API xrEnumerateViewConfigurationViews_(XrInstance, XrSystemId, XrViewConfigurationType, uint32_t cap, uint32_t* n, XrViewConfigurationView* p) {
    return list(cap, n, p, 2, [](XrViewConfigurationView& v, size_t) { if (v.type != XR_TYPE_VIEW_CONFIGURATION_VIEW) bad("an untyped structure: XrViewConfigurationView"); v.recommendedImageRectWidth = S.dev->w; v.recommendedImageRectHeight = S.dev->h; v.maxImageRectWidth = v.maxImageRectHeight = 4096; v.recommendedSwapchainSampleCount = 1; v.maxSwapchainSampleCount = 4; });
}
API xrStringToPath_(XrInstance, const char* s, XrPath* p) {
    Lock l(S.m); for (const char* c = s; *c; ++c) if (!std::strchr("abcdefghijklmnopqrstuvwxyz0123456789-_./", *c)) return no(XR_ERROR_PATH_FORMAT_INVALID, std::string("not a path: ") + s);
    XrPath& id = S.pathIds[s]; if (!id) { id = S.paths.size(); S.paths.push_back(s); } *p = id; return XR_SUCCESS;
}
API xrPathToString_(XrInstance, XrPath p, uint32_t cap, uint32_t* n, char* b) { Lock l(S.m); const std::string s = pathText(p); if (s.empty()) return no(XR_ERROR_PATH_INVALID, "xrPathToString of an unknown path"); *n = (uint32_t)s.size() + 1; if (!cap) return XR_SUCCESS; if (cap < *n) return XR_ERROR_SIZE_INSUFFICIENT; std::strcpy(b, s.c_str()); return XR_SUCCESS; }
API xrGetOpenGLESGraphicsRequirementsKHR_(XrInstance, XrSystemId, XrGraphicsRequirementsOpenGLESKHR* r) { r->minApiVersionSupported = XR_MAKE_VERSION(3, 0, 0); r->maxApiVersionSupported = XR_MAKE_VERSION(3, 2, 0); S.requirements = true; return XR_SUCCESS; }

API xrCreateSession_(XrInstance, const XrSessionCreateInfo* ci, XrSession* out) {
    Lock l(S.m); if (!S.requirements) return no(XR_ERROR_GRAPHICS_REQUIREMENTS_CALL_MISSING, "the graphics requirements were not asked for");
    const XrGraphicsBindingOpenGLESAndroidKHR* g = nullptr; for (auto* x = (const XrBaseInStructure*)ci->next; x; x = x->next) if (x->type == XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR) g = (const XrGraphicsBindingOpenGLESAndroidKHR*)x;
    if (!g || eglGetCurrentContext() != g->context) return no(XR_ERROR_GRAPHICS_DEVICE_INVALID, "the session's GL context is not current");
    S.dpy = g->display; S.appCtx = g->context; const EGLint a[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE}, pb[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
    S.ctx = eglCreateContext(g->display, g->config, g->context, a); S.pb = eglCreatePbufferSurface(g->display, g->config, pb);
    if (S.ctx == EGL_NO_CONTEXT || S.pb == EGL_NO_SURFACE) return no(XR_ERROR_GRAPHICS_DEVICE_INVALID, "no shared GL context");
    S.session = true; S.begun = false; S.frames = 0; S.state = XR_SESSION_STATE_UNKNOWN; S.states = {XR_SESSION_STATE_IDLE, XR_SESSION_STATE_READY};
    for (int i = 0; i < 2; ++i) { S.hand[i].mode = Hand::Controller; S.hand[i].aim = {V3{i ? 0.2f : -0.2f, 1.25f, -0.3f}, Q{}, 1}; }
    *out = (XrSession)&S.session; return XR_SUCCESS;
}
API xrDestroySession_(XrSession h) { Lock l(S.m); SESSION; if (S.begun) bad("the session was destroyed while running"); if (S.assets) bad("a model's data was never given back"); S.modelsKnown = S.modelEvent = false; S.session = S.attached = S.begun = false;
    { Current c; if (c.ok) { if (S.progQuad) glDeleteProgram(S.progQuad); if (S.progRoom) glDeleteProgram(S.progRoom); if (S.out) glDeleteTextures(1, &S.out); } S.progQuad = S.progRoom = S.out = 0; S.outW = 0; }
    eglDestroySurface(S.dpy, S.pb); eglDestroyContext(S.dpy, S.ctx); return XR_SUCCESS; }
API xrBeginSession_(XrSession h, const XrSessionBeginInfo*) { Lock l(S.m); SESSION; if (S.state != XR_SESSION_STATE_READY) return no(XR_ERROR_SESSION_NOT_READY, "xrBeginSession before READY"); S.begun = true; S.waits = S.begins = 0; S.states.push_back(XR_SESSION_STATE_SYNCHRONIZED); S.states.push_back(XR_SESSION_STATE_VISIBLE); S.states.push_back(XR_SESSION_STATE_FOCUSED); return XR_SUCCESS; }
API xrEndSession_(XrSession h) { Lock l(S.m); SESSION; if (S.state != XR_SESSION_STATE_STOPPING) return no(XR_ERROR_SESSION_NOT_STOPPING, "xrEndSession before STOPPING"); S.begun = false; S.states.push_back(XR_SESSION_STATE_IDLE); if (S.exitAsked) S.states.push_back(XR_SESSION_STATE_EXITING); return XR_SUCCESS; }
API xrRequestExitSession_(XrSession h) { Lock l(S.m); SESSION; if (!S.begun) return XR_ERROR_SESSION_NOT_RUNNING; S.exitAsked = true; S.states.push_back(XR_SESSION_STATE_STOPPING); return XR_SUCCESS; }

API xrEnumerateReferenceSpaces_(XrSession, uint32_t cap, uint32_t* n, XrReferenceSpaceType* p) { const XrReferenceSpaceType t[] = {XR_REFERENCE_SPACE_TYPE_VIEW, XR_REFERENCE_SPACE_TYPE_LOCAL, XR_REFERENCE_SPACE_TYPE_STAGE}; return list(cap, n, p, S.dev->stage ? 3 : 2, [&](XrReferenceSpaceType& x, size_t i) { x = t[i]; }); }
API xrCreateReferenceSpace_(XrSession h, const XrReferenceSpaceCreateInfo* ci, XrSpace* out) { Lock l(S.m); SESSION; checkPose(ci->poseInReferenceSpace, "reference space"); if (ci->referenceSpaceType == XR_REFERENCE_SPACE_TYPE_STAGE && !S.dev->stage) return no(XR_ERROR_REFERENCE_SPACE_UNSUPPORTED, "a stage space this headset has not got"); auto* s = new Space; s->ref = ci->referenceSpaceType; s->offset = fromXr(ci->poseInReferenceSpace); *out = (XrSpace)s; return XR_SUCCESS; }
API xrCreateActionSpace_(XrSession h, const XrActionSpaceCreateInfo* ci, XrSpace* out) {
    Lock l(S.m); SESSION; checkPose(ci->poseInActionSpace, "action space"); auto* a = (Action*)ci->action;
    if (a->type != XR_ACTION_TYPE_POSE_INPUT) return no(XR_ERROR_ACTION_TYPE_MISMATCH, "an action space of " + a->name); if (handOf(ci->subactionPath) < 0) return no(XR_ERROR_PATH_UNSUPPORTED, "an action space without a hand");
    auto* s = new Space; s->action = a; s->hand = handOf(ci->subactionPath); s->offset = fromXr(ci->poseInActionSpace);
    for (auto& [p, v] : S.bindings) for (auto& b : v) if ((Action*)b.action == a && pathText(b.binding).find("/grip/") != std::string::npos) s->grip = true;
    *out = (XrSpace)s; return XR_SUCCESS;
}
API xrDestroySpace_(XrSpace s) { delete (Space*)s; return XR_SUCCESS; }
API xrLocateSpace_(XrSpace a, XrSpace b, XrTime t, XrSpaceLocation* out) {
    Lock l(S.m); if (t <= 0) return no(XR_ERROR_TIME_INVALID, "xrLocateSpace at no time"); Pose pa, pb; const bool ok = locate((Space*)a, &pa); locate((Space*)b, &pb);
    out->pose = toXr(ok ? compose(inverse(pb), pa) : Pose{}); out->locationFlags = ok ? 15 : 0; return XR_SUCCESS;
}
API xrLocateViews_(XrSession h, const XrViewLocateInfo* li, XrViewState* vs, uint32_t cap, uint32_t* n, XrView* v) {
    Lock l(S.m); SESSION; *n = 2; if (!cap) return XR_SUCCESS; if (cap < 2) return XR_ERROR_SIZE_INSUFFICIENT;
    Pose base; locate((Space*)li->space, &base); vs->viewStateFlags = S.headTracked ? 15 : 0;
    for (int e = 0; e < 2; ++e) { if (v[e].type != XR_TYPE_VIEW) bad("an untyped structure: XrView"); v[e].pose = toXr(compose(inverse(base), eyeOf(e))); v[e].fov = fovOf(e); }
    return XR_SUCCESS;
}

API xrEnumerateSwapchainFormats_(XrSession, uint32_t cap, uint32_t* n, int64_t* p) { const int64_t f[] = {GL_SRGB8_ALPHA8, GL_RGBA8, GL_RGBA16F, GL_DEPTH24_STENCIL8}; return list(cap, n, p, 4, [&](int64_t& x, size_t i) { x = f[i]; }); }
API xrCreateSwapchain_(XrSession h, const XrSwapchainCreateInfo* ci, XrSwapchain* out) {
    Lock l(S.m); SESSION; if (ci->width > 4096 || ci->height > 4096 || !ci->width || !ci->height) return no(XR_ERROR_SWAPCHAIN_FORMAT_UNSUPPORTED, "a swapchain of an unsupported size");
    if (ci->format != GL_SRGB8_ALPHA8 && ci->format != GL_RGBA8) return no(XR_ERROR_SWAPCHAIN_FORMAT_UNSUPPORTED, "a swapchain of an unsupported format");
    auto* s = new Swapchain{(int)ci->width, (int)ci->height, ci->format, std::vector<GLuint>(3)}; Current c; glGenTextures(3, s->images.data());
    for (GLuint t : s->images) { glBindTexture(GL_TEXTURE_2D, t); glTexStorage2D(GL_TEXTURE_2D, 1, (GLenum)ci->format, s->w, s->h); } glFinish();
    *out = (XrSwapchain)s; return XR_SUCCESS;
}
API xrDestroySwapchain_(XrSwapchain x) { Lock l(S.m); auto* s = (Swapchain*)x; if (S.session) { Current c; glDeleteTextures(3, s->images.data()); } delete s; return XR_SUCCESS; }
API xrEnumerateSwapchainImages_(XrSwapchain x, uint32_t cap, uint32_t* n, XrSwapchainImageBaseHeader* p) { auto* s = (Swapchain*)x; return list(cap, n, (XrSwapchainImageOpenGLESKHR*)p, 3, [&](XrSwapchainImageOpenGLESKHR& i, size_t k) { if (i.type != XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR) bad("an untyped structure: swapchain image"); i.image = s->images[k]; }); }
API xrAcquireSwapchainImage_(XrSwapchain x, const XrSwapchainImageAcquireInfo*, uint32_t* i) { Lock l(S.m); auto* s = (Swapchain*)x; if (s->acquired >= 0) return no(XR_ERROR_CALL_ORDER_INVALID, "a second image acquired before the first was released"); s->acquired = s->next; s->next = (s->next + 1) % 3; s->waited = false; *i = (uint32_t)s->acquired; return XR_SUCCESS; }
API xrWaitSwapchainImage_(XrSwapchain x, const XrSwapchainImageWaitInfo*) { Lock l(S.m); auto* s = (Swapchain*)x; if (s->acquired < 0 || s->waited) return no(XR_ERROR_CALL_ORDER_INVALID, "waited for an image that was not acquired"); s->waited = true; return XR_SUCCESS; }
API xrReleaseSwapchainImage_(XrSwapchain x, const XrSwapchainImageReleaseInfo*) { Lock l(S.m); auto* s = (Swapchain*)x; if (s->acquired < 0 || !s->waited) return no(XR_ERROR_CALL_ORDER_INVALID, "released an image that was not waited for"); s->last = s->acquired; s->acquired = -1; s->everReleased = true; return XR_SUCCESS; }

API xrWaitFrame_(XrSession h, const XrFrameWaitInfo*, XrFrameState* fs) {
    int64_t until;
    { Lock l(S.m); SESSION; if (!S.begun) return no(XR_ERROR_SESSION_NOT_RUNNING, "xrWaitFrame while the session is not running"); const int64_t p = (int64_t)(1e9 / S.dev->hz); S.nextFrame = std::max(S.nextFrame + p, now()); until = S.nextFrame; ++S.waits; }
    const int64_t d = until - now(); if (d > 0) { timespec t{d / 1000000000LL, d % 1000000000LL}; nanosleep(&t, nullptr); }
    Lock l(S.m); fs->predictedDisplayPeriod = (XrDuration)(1e9 / S.dev->hz); fs->predictedDisplayTime = S.lastPredicted = until + fs->predictedDisplayPeriod * 2;
    fs->shouldRender = S.state == XR_SESSION_STATE_VISIBLE || S.state == XR_SESSION_STATE_FOCUSED; S.workStart = now(); return XR_SUCCESS;
}
API xrBeginFrame_(XrSession h, const XrFrameBeginInfo*) { Lock l(S.m); SESSION; if (S.begins >= S.waits) return no(XR_ERROR_CALL_ORDER_INVALID, "xrBeginFrame without xrWaitFrame"); S.begins = S.waits; return XR_SUCCESS; }
API xrEndFrame_(XrSession h, const XrFrameEndInfo* ei) {
    Lock l(S.m); SESSION; if (S.begins != S.waits || !S.begins) return no(XR_ERROR_CALL_ORDER_INVALID, "xrEndFrame without xrBeginFrame");
    for (int k = 0; k < 8; ++k) { const GLenum e = glGetError(); if (!e) break; char t[48]; std::snprintf(t, sizeof t, "a GL error 0x%x left by the app's frame", e); bad(t); }
    if (std::find(S.dev->blend.begin(), S.dev->blend.end(), ei->environmentBlendMode) == S.dev->blend.end()) return no(XR_ERROR_ENVIRONMENT_BLEND_MODE_UNSUPPORTED, "a blend mode this headset has not got");
    if (ei->displayTime != S.lastPredicted) bad("a frame for another time than predicted");
    if (ei->layerCount > S.dev->maxLayers) return no(XR_ERROR_LAYER_LIMIT_EXCEEDED, "too many layers");
    std::ostringstream o;
    auto sub = [&](const XrSwapchainSubImage& si, const char* what) {
        auto* s = (Swapchain*)si.swapchain; const XrRect2Di& r = si.imageRect;
        if (!s) { bad(std::string(what) + ": no swapchain"); return false; }
        if (r.offset.x < 0 || r.offset.y < 0 || r.extent.width <= 0 || r.extent.height <= 0 || r.offset.x + r.extent.width > s->w || r.offset.y + r.extent.height > s->h) { bad(std::string(what) + ": outside its image"); return false; }
        if (s->acquired >= 0) bad(std::string(what) + ": its image was not released"); if (!s->everReleased) { bad(std::string(what) + ": shown before anything was drawn"); return false; }
        return true;
    };
    for (uint32_t i = 0; i < ei->layerCount; ++i) {
        const XrCompositionLayerBaseHeader* b = ei->layers[i]; if (i) o << ",";
        if (b->type == XR_TYPE_COMPOSITION_LAYER_PASSTHROUGH_FB) { if (!enabled(XR_FB_PASSTHROUGH_EXTENSION_NAME)) return no(XR_ERROR_LAYER_INVALID, "a passthrough layer without its extension"); o << "{\"type\":\"room\"}"; continue; }
        if (!b->space) return no(XR_ERROR_HANDLE_INVALID, "a layer without a space");
        if (b->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION) {
            auto* p = (const XrCompositionLayerProjection*)b; if (p->viewCount != 2) return no(XR_ERROR_VALIDATION_FAILURE, "a projection layer needs both eyes");
            for (int e = 0; e < 2; ++e) { if (!sub(p->views[e].subImage, "eye image")) return XR_ERROR_VALIDATION_FAILURE; checkPose(p->views[e].pose, "eye"); }
            o << "{\"type\":\"eyes\",\"w\":" << p->views[0].subImage.imageRect.extent.width << ",\"h\":" << p->views[0].subImage.imageRect.extent.height << "}";
        } else if (b->type == XR_TYPE_COMPOSITION_LAYER_QUAD) {
            auto* q = (const XrCompositionLayerQuad*)b; if (!sub(q->subImage, "window")) return XR_ERROR_VALIDATION_FAILURE; checkPose(q->pose, "window");
            Pose sp; locate((Space*)q->space, &sp); const Pose w = compose(sp, fromXr(q->pose));      // in the stage, as every command
            o << "{\"type\":\"window\",\"pos\":[" << w.pos.x << "," << w.pos.y << "," << w.pos.z << "],\"rot\":[" << w.rot.x << "," << w.rot.y << "," << w.rot.z << "," << w.rot.w << "],\"size\":[" << q->size.width << "," << q->size.height << "],\"px\":[" << q->subImage.imageRect.extent.width << "," << q->subImage.imageRect.extent.height << "]}";
        } else return no(XR_ERROR_LAYER_INVALID, "a layer type this headset has not got: " + std::to_string(b->type));
    }
    S.layersText = o.str(); S.begins = S.waits = 0; ++S.frames; S.workMs += (double)(now() - S.workStart) / 1e6;
    if (S.shotEye >= 0 && ei->layerCount) { compose_(ei, S.shotEye); S.shotEye = -1; S.shotDone = true; S.cv.notify_all(); }
    return XR_SUCCESS;
}

API xrCreateActionSet_(XrInstance, const XrActionSetCreateInfo* ci, XrActionSet* out) { *out = (XrActionSet) new ActionSet{ci->actionSetName}; return XR_SUCCESS; }
API xrDestroyActionSet_(XrActionSet) { return XR_SUCCESS; }
API xrCreateAction_(XrActionSet as, const XrActionCreateInfo* ci, XrAction* out) {
    Lock l(S.m); auto* s = (ActionSet*)as; if (s->attached) return no(XR_ERROR_ACTIONSETS_ALREADY_ATTACHED, "an action made after its set was attached");
    if (!*ci->localizedActionName) return no(XR_ERROR_LOCALIZED_NAME_INVALID, "an action without a name"); *out = (XrAction) new Action{s, ci->actionName, ci->actionType, {ci->subactionPaths, ci->subactionPaths + ci->countSubactionPaths}, {}}; return XR_SUCCESS;
}
API xrSuggestInteractionProfileBindings_(XrInstance, const XrInteractionProfileSuggestedBinding* sb) {
    Lock l(S.m); if (S.attached) return no(XR_ERROR_ACTIONSETS_ALREADY_ATTACHED, "bindings suggested after attaching"); const std::string p = pathText(sb->interactionProfile);
    static const std::map<std::string, const char*> needs{{"/interaction_profiles/meta/touch_controller_plus", XR_META_TOUCH_CONTROLLER_PLUS_EXTENSION_NAME}, {"/interaction_profiles/facebook/touch_controller_pro", XR_FB_TOUCH_CONTROLLER_PRO_EXTENSION_NAME}, {"/interaction_profiles/khr/generic_controller", "XR_KHR_generic_controller"}, {kHandProfile, XR_EXT_HAND_INTERACTION_EXTENSION_NAME}};
    static const std::set<std::string> core{"/interaction_profiles/khr/simple_controller", "/interaction_profiles/oculus/touch_controller", "/interaction_profiles/htc/vive_controller", "/interaction_profiles/microsoft/motion_controller", "/interaction_profiles/valve/index_controller"};
    auto n = needs.find(p); if (n == needs.end() ? !core.count(p) : !enabled(n->second)) return no(XR_ERROR_PATH_UNSUPPORTED, "bindings for a controller this headset does not know: " + p);
    for (uint32_t i = 0; i < sb->countSuggestedBindings; ++i) {
        const XrActionSuggestedBinding& b = sb->suggestedBindings[i]; const std::string f = pathText(b.binding); auto* a = (Action*)b.action; const int h = handOf(b.binding);
        const size_t at = f.find("/input/"); const std::string c = at != std::string::npos ? f.substr(at + 7) : f.size() > 7 && f.find("/output/") != std::string::npos ? f.substr(f.find("/output/") + 1) : "";
        auto k = S.known.find(p + (h ? " right " : " left ") + c); if (h < 0 || k == S.known.end()) return no(XR_ERROR_PATH_UNSUPPORTED, p + " has no " + f);
        const std::string& t = k->second; const XrActionType y = a->type;
        const bool fits = t == "POSE" ? y == XR_ACTION_TYPE_POSE_INPUT : t == "VECTOR2F" ? y == XR_ACTION_TYPE_VECTOR2F_INPUT : t == "VIBRATION" ? y == XR_ACTION_TYPE_VIBRATION_OUTPUT : y == XR_ACTION_TYPE_BOOLEAN_INPUT || y == XR_ACTION_TYPE_FLOAT_INPUT;
        if (!fits) return no(XR_ERROR_PATH_UNSUPPORTED, a->name + " does not fit " + f);
    }
    S.bindings[p] = {sb->suggestedBindings, sb->suggestedBindings + sb->countSuggestedBindings}; return XR_SUCCESS;
}
API xrAttachSessionActionSets_(XrSession h, const XrSessionActionSetsAttachInfo* ai) { Lock l(S.m); SESSION; if (S.attached) return no(XR_ERROR_ACTIONSETS_ALREADY_ATTACHED, "attached twice"); for (uint32_t i = 0; i < ai->countActionSets; ++i) ((ActionSet*)ai->actionSets[i])->attached = true; S.attached = S.profileEvent = true; return XR_SUCCESS; }
API xrGetCurrentInteractionProfile_(XrSession h, XrPath top, XrInteractionProfileState* st) { std::string p; { Lock l(S.m); SESSION; if (!S.attached) return no(XR_ERROR_ACTIONSET_NOT_ATTACHED, "the profile asked before attaching"); p = profileOf(handOf(top)); } st->interactionProfile = XR_NULL_PATH; return p.empty() ? XR_SUCCESS : xrStringToPath_(XR_NULL_HANDLE, p.c_str(), &st->interactionProfile); }
API xrSyncActions_(XrSession h, const XrActionsSyncInfo*) { Lock l(S.m); SESSION; if (!S.attached) return no(XR_ERROR_ACTIONSET_NOT_ATTACHED, "actions read before attaching"); if (!S.modelsKnown && enabled(XR_EXT_INTERACTION_RENDER_MODEL_EXTENSION_NAME)) S.modelsKnown = S.modelEvent = true; return S.state == XR_SESSION_STATE_FOCUSED ? XR_SUCCESS : XR_SESSION_NOT_FOCUSED; }
template <class T> XrResult actionState(XrSession h, const XrActionStateGetInfo* gi, T* st, XrActionType want, float v[2]) {
    SESSION; auto* a = (Action*)gi->action; if (a->type != want) return no(XR_ERROR_ACTION_TYPE_MISMATCH, "the wrong kind of state asked of " + a->name);
    st->isActive = actionValue(a, gi->subactionPath, v) ? XR_TRUE : XR_FALSE; st->changedSinceLastSync = a->was[gi->subactionPath] != v[0]; a->was[gi->subactionPath] = v[0]; st->lastChangeTime = now(); return XR_SUCCESS;
}
API xrGetActionStateBoolean_(XrSession h, const XrActionStateGetInfo* gi, XrActionStateBoolean* st) { Lock l(S.m); float v[2]; const XrResult r = actionState(h, gi, st, XR_ACTION_TYPE_BOOLEAN_INPUT, v); st->currentState = r == XR_SUCCESS && v[0] > 0.5f; return r; }
API xrGetActionStateFloat_(XrSession h, const XrActionStateGetInfo* gi, XrActionStateFloat* st) { Lock l(S.m); float v[2]; const XrResult r = actionState(h, gi, st, XR_ACTION_TYPE_FLOAT_INPUT, v); st->currentState = r == XR_SUCCESS ? v[0] : 0; return r; }
API xrGetActionStateVector2f_(XrSession h, const XrActionStateGetInfo* gi, XrActionStateVector2f* st) { Lock l(S.m); float v[2] = {}; const XrResult r = actionState(h, gi, st, XR_ACTION_TYPE_VECTOR2F_INPUT, v); st->currentState = {v[0], v[1]}; return r; }
API xrGetActionStatePose_(XrSession h, const XrActionStateGetInfo* gi, XrActionStatePose* st) { Lock l(S.m); SESSION; float v[2]; st->isActive = actionValue((Action*)gi->action, gi->subactionPath, v); return XR_SUCCESS; }
API xrApplyHapticFeedback_(XrSession h, const XrHapticActionInfo* hi, const XrHapticBaseHeader* f) {
    Lock l(S.m); SESSION; if (((Action*)hi->action)->type != XR_ACTION_TYPE_VIBRATION_OUTPUT) return no(XR_ERROR_ACTION_TYPE_MISMATCH, "vibration on an input");
    auto* v = (const XrHapticVibration*)f; if (v->type != XR_TYPE_HAPTIC_VIBRATION || v->amplitude < 0 || v->amplitude > 1) return no(XR_ERROR_VALIDATION_FAILURE, "a vibration out of range"); ++S.haptics; return XR_SUCCESS;
}
API xrStopHapticFeedback_(XrSession, const XrHapticActionInfo*) { return XR_SUCCESS; }

// ---- extensions
API xrCreatePassthroughFB_(XrSession h, const XrPassthroughCreateInfoFB* ci, XrPassthroughFB* p) { Lock l(S.m); SESSION; S.passthroughOn = ci->flags & XR_PASSTHROUGH_IS_RUNNING_AT_CREATION_BIT_FB; *p = (XrPassthroughFB)&S.passthroughOn; return XR_SUCCESS; }
API xrDestroyPassthroughFB_(XrPassthroughFB) { return XR_SUCCESS; }
API xrPassthroughStartFB_(XrPassthroughFB) { Lock l(S.m); S.passthroughOn = true; return XR_SUCCESS; }
API xrPassthroughPauseFB_(XrPassthroughFB) { Lock l(S.m); S.passthroughOn = false; return XR_SUCCESS; }
API xrCreatePassthroughLayerFB_(XrSession h, const XrPassthroughLayerCreateInfoFB*, XrPassthroughLayerFB* p) { Lock l(S.m); SESSION; *p = (XrPassthroughLayerFB)&S.passthroughOn; return XR_SUCCESS; }
API xrDestroyPassthroughLayerFB_(XrPassthroughLayerFB) { return XR_SUCCESS; }
API xrCreateHandTrackerEXT_(XrSession h, const XrHandTrackerCreateInfoEXT* ci, XrHandTrackerEXT* t) { Lock l(S.m); SESSION; *t = (XrHandTrackerEXT) new Tracker{ci->hand == XR_HAND_LEFT_EXT ? 0 : 1}; return XR_SUCCESS; }
API xrDestroyHandTrackerEXT_(XrHandTrackerEXT t) { delete (Tracker*)t; return XR_SUCCESS; }
API xrLocateHandJointsEXT_(XrHandTrackerEXT t, const XrHandJointsLocateInfoEXT* li, XrHandJointLocationsEXT* out) {
    Lock l(S.m); const int i = ((Tracker*)t)->hand; const Hand& h = S.hand[i]; out->isActive = h.mode == Hand::Bare && h.tracked;
    if (out->jointCount != XR_HAND_JOINT_COUNT_EXT) return no(XR_ERROR_VALIDATION_FAILURE, "the wrong number of joints"); Pose base; locate((Space*)li->baseSpace, &base); const Pose inv = inverse(base); const HandInput in = joints(i);
    for (int k = 0; k < kHandJoints; ++k) { auto& j = out->jointLocations[k]; j.locationFlags = out->isActive ? 15 : 0; j.pose = toXr(compose(inv, Pose{in.joints[k].pos, in.joints[k].rot, 1})); j.radius = in.radii[k] > 0 ? in.radii[k] : 0.008f; }
    for (auto* x = (XrBaseOutStructure*)out->next; x; x = x->next) if (x->type == XR_TYPE_HAND_TRACKING_AIM_STATE_FB) {
        auto* a = (XrHandTrackingAimStateFB*)x; auto v = [&](const char* n) { auto it = h.value.find(n); return it == h.value.end() ? 0.f : it->second; };
        a->status = out->isActive ? XR_HAND_TRACKING_AIM_COMPUTED_BIT_FB | XR_HAND_TRACKING_AIM_VALID_BIT_FB : 0; if (v("menu") > 0.5f) a->status |= XR_HAND_TRACKING_AIM_MENU_PRESSED_BIT_FB;
        a->pinchStrengthIndex = v("pinch"); a->pinchStrengthMiddle = v("middle"); a->pinchStrengthRing = a->pinchStrengthLittle = 0; a->aimPose = toXr(compose(inv, Pose{h.aim.pos + h.rayDir * 0.05f, lookRot(h.rayDir), 1}));
    }
    return XR_SUCCESS;
}
API xrPerfSettingsSetPerformanceLevelEXT_(XrSession h, XrPerfSettingsDomainEXT d, XrPerfSettingsLevelEXT v) { Lock l(S.m); SESSION; S.calls += "performance " + std::to_string(d) + "=" + std::to_string(v) + "; "; return XR_SUCCESS; }
API xrSetAndroidApplicationThreadKHR_(XrSession h, XrAndroidThreadTypeKHR t, uint32_t) { Lock l(S.m); SESSION; S.calls += "thread role " + std::to_string(t) + "; "; return XR_SUCCESS; }

// ---- controller models: a red body, a green trigger that goes in, and a magenta part that is never to be seen
struct RenderModel { int hand; };
std::vector<uint8_t> glb() {
    static const float side[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}}; std::vector<float> v;
    for (auto& n : side) { const V3 a{n[0], n[1], n[2]}, u{n[1], n[2], n[0]}, w = cross(a, u); for (int k : {0, 1, 2, 0, 2, 3}) { const V3 p = a + u * (k == 1 || k == 2 ? 1.f : -1.f) + w * (k > 1 ? 1.f : -1.f); for (float f : {p.x, p.y, p.z, a.x, a.y, a.z}) v.push_back(f * 1.f); } }
    std::string j = R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]},{"nodes":[4]}],"nodes":[{"name":"root","children":[1,2,3]},{"name":"body","mesh":0,"scale":[0.02,0.02,0.05]},{"name":"trigger","children":[5]},{"name":"not in use","mesh":2,"scale":[0.06,0.06,0.06]},{"name":"other scene","mesh":2,"scale":[0.06,0.06,0.06]},{"name":"trigger shape","mesh":1,"scale":[0.012,0.012,0.012]}],)"
        R"("materials":[{"pbrMetallicRoughness":{"baseColorFactor":[0.9,0,0,1]}},{"pbrMetallicRoughness":{"baseColorFactor":[0,0.9,0,1]}},{"pbrMetallicRoughness":{"baseColorFactor":[0.9,0,0.9,1]}}],"meshes":[)";
    for (int i = 0; i < 3; ++i) j += std::string(i ? "," : "") + R"({"primitives":[{"attributes":{"POSITION":0,"NORMAL":1},"material":)" + std::to_string(i) + "}]}";
    j += R"(],"accessors":[{"bufferView":0,"componentType":5126,"count":36,"type":"VEC3","min":[-1,-1,-1],"max":[1,1,1]},{"bufferView":0,"byteOffset":12,"componentType":5126,"count":36,"type":"VEC3"}],"bufferViews":[{"buffer":0,"byteLength":864,"byteStride":24}],"buffers":[{"byteLength":864}]})";
    while (j.size() % 4) j += ' ';
    std::vector<uint8_t> o; auto put = [&](uint32_t x) { for (int i = 0; i < 4; ++i) o.push_back(uint8_t(x >> 8 * i)); };
    put(0x46546C67); put(2); put(uint32_t(12 + 8 + j.size() + 8 + v.size() * 4)); put(uint32_t(j.size())); put(0x4E4F534A); o.insert(o.end(), j.begin(), j.end()); put(uint32_t(v.size() * 4)); put(0x004E4942);
    const auto* b = (const uint8_t*)v.data(); o.insert(o.end(), b, b + v.size() * 4); return o;
}
API xrEnumerateInteractionRenderModelIdsEXT_(XrSession h, const XrInteractionRenderModelIdsEnumerateInfoEXT*, uint32_t cap, uint32_t* n, XrRenderModelIdEXT* out) { Lock l(S.m); SESSION; return list(cap, n, out, S.modelsKnown ? 2 : 0, [](XrRenderModelIdEXT& id, size_t i) { id = 70 + i; }); }
API xrCreateRenderModelEXT_(XrSession h, const XrRenderModelCreateInfoEXT* ci, XrRenderModelEXT* m) { Lock l(S.m); SESSION; if (ci->renderModelId != 70 && ci->renderModelId != 71) return no(XR_ERROR_RENDER_MODEL_ID_INVALID_EXT, "a model nobody named"); *m = (XrRenderModelEXT) new RenderModel{int(ci->renderModelId - 70)}; return XR_SUCCESS; }
API xrDestroyRenderModelEXT_(XrRenderModelEXT m) { Lock l(S.m); if (!S.session) bad("a model outlived its session"); delete (RenderModel*)m; return XR_SUCCESS; }
API xrGetRenderModelPropertiesEXT_(XrRenderModelEXT, const XrRenderModelPropertiesGetInfoEXT*, XrRenderModelPropertiesEXT* p) { p->cacheId = {{7}}; p->animatableNodeCount = 2; return XR_SUCCESS; }
API xrCreateRenderModelSpaceEXT_(XrSession h, const XrRenderModelSpaceCreateInfoEXT* ci, XrSpace* s) { Lock l(S.m); SESSION; auto* k = new Space; k->hand = ((RenderModel*)ci->renderModel)->hand; k->model = true; *s = (XrSpace)k; return XR_SUCCESS; }
API xrCreateRenderModelAssetEXT_(XrSession h, const XrRenderModelAssetCreateInfoEXT* ci, XrRenderModelAssetEXT* a) { { Lock l(S.m); SESSION; if (ci->cacheId.data[0] != 7) return no(XR_ERROR_RENDER_MODEL_ASSET_UNAVAILABLE_EXT, "a model's data nobody named"); ++S.assets; *a = (XrRenderModelAssetEXT)&S.assets; } usleep(300000); return XR_SUCCESS; }      // it may be slow
API xrDestroyRenderModelAssetEXT_(XrRenderModelAssetEXT) { Lock l(S.m); --S.assets; return XR_SUCCESS; }
API xrGetRenderModelAssetDataEXT_(XrRenderModelAssetEXT, const XrRenderModelAssetDataGetInfoEXT*, XrRenderModelAssetDataEXT* d) { const auto b = glb(); return list(d->bufferCapacityInput, &d->bufferCountOutput, d->buffer, b.size(), [&](uint8_t& o, size_t i) { o = b[i]; }); }
API xrGetRenderModelAssetPropertiesEXT_(XrRenderModelAssetEXT, const XrRenderModelAssetPropertiesGetInfoEXT*, XrRenderModelAssetPropertiesEXT* p) { Lock l(S.m); if (p->nodePropertyCount != 2) return no(XR_ERROR_VALIDATION_FAILURE, "the names of not all moving parts"); std::strcpy(p->nodeProperties[0].uniqueName, "trigger"); std::strcpy(p->nodeProperties[1].uniqueName, "not in use"); return XR_SUCCESS; }
API xrGetRenderModelStateEXT_(XrRenderModelEXT m, const XrRenderModelStateGetInfoEXT*, XrRenderModelStateEXT* st) {
    Lock l(S.m); if (st->nodeStateCount != 2) return no(XR_ERROR_VALIDATION_FAILURE, "the state of not all moving parts"); const float t = component(S.hand[((RenderModel*)m)->hand], "trigger/value", 0);
    st->nodeStates[0] = {toXr(Pose{V3{0, 0.03f, -0.06f + 0.04f * t}, Q{}, 1}), XR_TRUE}; st->nodeStates[1] = {toXr(Pose{}), XR_FALSE}; return XR_SUCCESS;
}
API xrGetRenderModelPoseTopLevelUserPathEXT_(XrRenderModelEXT m, const XrInteractionRenderModelTopLevelUserPathGetInfoEXT* i, XrPath* p) { Lock l(S.m); *p = XR_NULL_PATH; for (uint32_t k = 0; k < i->topLevelUserPathCount; ++k) if (handOf(i->topLevelUserPaths[k]) == ((RenderModel*)m)->hand) *p = i->topLevelUserPaths[k]; return XR_SUCCESS; }

API xrGetInstanceProcAddr_(XrInstance, const char* name, PFN_xrVoidFunction* f) {
    struct Fn { PFN_xrVoidFunction f; const char* ext; };
#define F(n) {#n, {(PFN_xrVoidFunction)n##_, nullptr}}
#define X(n, e) {#n, {(PFN_xrVoidFunction)n##_, e}}
    static const std::map<std::string, Fn> all{
        F(xrGetInstanceProcAddr), F(xrEnumerateInstanceExtensionProperties), F(xrCreateInstance), F(xrDestroyInstance), F(xrGetInstanceProperties), F(xrResultToString), F(xrPollEvent), F(xrGetSystem), F(xrGetSystemProperties),
        F(xrEnumerateEnvironmentBlendModes), F(xrEnumerateViewConfigurations), F(xrEnumerateViewConfigurationViews), F(xrStringToPath), F(xrPathToString), F(xrCreateSession), F(xrDestroySession), F(xrBeginSession), F(xrEndSession), F(xrRequestExitSession),
        F(xrEnumerateReferenceSpaces), F(xrCreateReferenceSpace), F(xrCreateActionSpace), F(xrDestroySpace), F(xrLocateSpace), F(xrLocateViews), F(xrEnumerateSwapchainFormats), F(xrCreateSwapchain), F(xrDestroySwapchain), F(xrEnumerateSwapchainImages),
        F(xrAcquireSwapchainImage), F(xrWaitSwapchainImage), F(xrReleaseSwapchainImage), F(xrWaitFrame), F(xrBeginFrame), F(xrEndFrame), F(xrCreateActionSet), F(xrDestroyActionSet), F(xrCreateAction), F(xrSuggestInteractionProfileBindings),
        F(xrAttachSessionActionSets), F(xrGetCurrentInteractionProfile), F(xrSyncActions), F(xrGetActionStateBoolean), F(xrGetActionStateFloat), F(xrGetActionStateVector2f), F(xrGetActionStatePose), F(xrApplyHapticFeedback), F(xrStopHapticFeedback),
        X(xrGetOpenGLESGraphicsRequirementsKHR, XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME), X(xrSetAndroidApplicationThreadKHR, XR_KHR_ANDROID_THREAD_SETTINGS_EXTENSION_NAME), X(xrPerfSettingsSetPerformanceLevelEXT, XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME),
        X(xrCreatePassthroughFB, XR_FB_PASSTHROUGH_EXTENSION_NAME), X(xrDestroyPassthroughFB, XR_FB_PASSTHROUGH_EXTENSION_NAME), X(xrPassthroughStartFB, XR_FB_PASSTHROUGH_EXTENSION_NAME), X(xrPassthroughPauseFB, XR_FB_PASSTHROUGH_EXTENSION_NAME),
        X(xrCreatePassthroughLayerFB, XR_FB_PASSTHROUGH_EXTENSION_NAME), X(xrDestroyPassthroughLayerFB, XR_FB_PASSTHROUGH_EXTENSION_NAME),
        X(xrCreateHandTrackerEXT, XR_EXT_HAND_TRACKING_EXTENSION_NAME), X(xrDestroyHandTrackerEXT, XR_EXT_HAND_TRACKING_EXTENSION_NAME), X(xrLocateHandJointsEXT, XR_EXT_HAND_TRACKING_EXTENSION_NAME),
        X(xrEnumerateInteractionRenderModelIdsEXT, XR_EXT_INTERACTION_RENDER_MODEL_EXTENSION_NAME), X(xrGetRenderModelPoseTopLevelUserPathEXT, XR_EXT_INTERACTION_RENDER_MODEL_EXTENSION_NAME), X(xrCreateRenderModelEXT, XR_EXT_RENDER_MODEL_EXTENSION_NAME),
        X(xrDestroyRenderModelEXT, XR_EXT_RENDER_MODEL_EXTENSION_NAME), X(xrGetRenderModelPropertiesEXT, XR_EXT_RENDER_MODEL_EXTENSION_NAME), X(xrCreateRenderModelSpaceEXT, XR_EXT_RENDER_MODEL_EXTENSION_NAME), X(xrCreateRenderModelAssetEXT, XR_EXT_RENDER_MODEL_EXTENSION_NAME),
        X(xrDestroyRenderModelAssetEXT, XR_EXT_RENDER_MODEL_EXTENSION_NAME), X(xrGetRenderModelAssetDataEXT, XR_EXT_RENDER_MODEL_EXTENSION_NAME), X(xrGetRenderModelAssetPropertiesEXT, XR_EXT_RENDER_MODEL_EXTENSION_NAME), X(xrGetRenderModelStateEXT, XR_EXT_RENDER_MODEL_EXTENSION_NAME)};
    auto it = all.find(name); *f = nullptr;
    if (it == all.end() || (it->second.ext && !enabled(it->second.ext))) return XR_ERROR_FUNCTION_UNSUPPORTED;
    *f = it->second.f; return XR_SUCCESS;
}
}  // namespace

extern "C" __attribute__((visibility("default"))) XrResult XRAPI_CALL xrNegotiateLoaderRuntimeInterface(const XrNegotiateLoaderInfo* li, XrNegotiateRuntimeRequest* rr) {
    if (!li || !rr || li->structType != XR_LOADER_INTERFACE_STRUCT_LOADER_INFO || rr->structType != XR_LOADER_INTERFACE_STRUCT_RUNTIME_REQUEST) return XR_ERROR_INITIALIZATION_FAILED;
    rr->runtimeInterfaceVersion = 1; rr->runtimeApiVersion = XR_CURRENT_API_VERSION; rr->getInstanceProcAddr = xrGetInstanceProcAddr_; LOG("the loader found the simulated headset"); return XR_SUCCESS;
}
