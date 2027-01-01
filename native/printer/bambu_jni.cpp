// The Bambu client for the app's Kotlin (app/PanelPrinter.kt). Text goes over as UTF-8 bytes: a printer's report may hold
// characters that JNI's own strings do not take.
#include "bambu.h"
#include "bambu_commands.h"
#include "bambu_status.h"

#include <jni.h>
#include <memory>

namespace {
using json = nlohmann::json;
JavaVM* gVm = nullptr; jclass gClass = nullptr; jmethodID gState = nullptr, gReport = nullptr;
std::mutex gLock; std::unique_ptr<bambu::Link> gLink; std::unique_ptr<bambu::Camera> gCamera;
std::mutex gSeenLock; std::string gSeenOf; json gSeen = json::object();   // whose last report, and what it says; only while it is connected
void seen(const std::string& who, json s) { std::lock_guard<std::mutex> l(gSeenLock); gSeenOf = who; gSeen = std::move(s); }

#ifdef __ANDROID__
using AttachTo = JNIEnv**;                       // the PC's header has it as void**
#else
using AttachTo = void**;
#endif
struct Env {                                     // this thread's, attached for as long as it is needed
    JNIEnv* e = nullptr; bool attached = false;
    Env() { if (gVm->GetEnv((void**)&e, JNI_VERSION_1_6) == JNI_EDETACHED) attached = gVm->AttachCurrentThread((AttachTo)&e, nullptr) == JNI_OK; }
    ~Env() { if (attached) gVm->DetachCurrentThread(); }
};
jbyteArray bytes(JNIEnv* e, const std::string& s) { jbyteArray a = e->NewByteArray((jsize)s.size()); if (a) e->SetByteArrayRegion(a, 0, (jsize)s.size(), (const jbyte*)s.data()); return a; }
jbyteArray bytes(JNIEnv* e, const json& j) { return bytes(e, j.dump(-1, ' ', false, json::error_handler_t::replace)); }
std::string text(JNIEnv* e, jbyteArray a) { std::string s((size_t)e->GetArrayLength(a), 0); e->GetByteArrayRegion(a, 0, (jsize)s.size(), (jbyte*)s.data()); return s; }
std::string text(JNIEnv* e, jstring a) { const char* c = e->GetStringUTFChars(a, nullptr); std::string s = c; e->ReleaseStringUTFChars(a, c); return s; }
json told(const bambu::Error& x) { return {{"why", (int)x.why}, {"text", x.text}}; }
bambu::Printer printer(JNIEnv* e, jstring host, jstring serial, jstring code, jobjectArray pins) {
    bambu::Printer p; p.host = text(e, host); p.serial = text(e, serial); p.code = text(e, code);
    for (jsize i = 0, n = e->GetArrayLength(pins); i < n; ++i) { auto s = (jstring)e->GetObjectArrayElement(pins, i); p.pins.push_back(text(e, s)); e->DeleteLocalRef(s); }
    return p;
}
} // namespace

#define FN(type, name) extern "C" JNIEXPORT type JNICALL Java_org_orcaport_mobile_ar_Bambu_##name

FN(jbyteArray, probe)(JNIEnv* e, jclass, jstring host, jbyteArray roots) {
    bambu::Identity who; const bambu::Error x = bambu::probe(text(e, host), 8883, 990, text(e, roots), &who);
    json j = told(x); j["serial"] = who.serial; j["pins"] = who.pins; j["genuine"] = who.genuine; j["model"] = bambu::modelOf(who.serial); return bytes(e, j);
}
FN(void, connect)(JNIEnv* e, jclass c, jstring host, jstring serial, jstring code, jobjectArray pins) {
    std::lock_guard<std::mutex> l(gLock);
    if (!gClass) {
        e->GetJavaVM(&gVm); gClass = (jclass)e->NewGlobalRef(c);
        gState = e->GetStaticMethodID(c, "onState", "(I[B)V"); gReport = e->GetStaticMethodID(c, "onReport", "([B)V");
    }
    auto status = std::make_shared<bambu::Status>();     // only the link's thread uses it
    auto call = [](jmethodID m, auto... a) { Env t; if (!t.e) return; auto run = [&](auto... b) { t.e->CallStaticVoidMethod(gClass, m, b...); }; run(a(t.e)...); if (t.e->ExceptionCheck()) { t.e->ExceptionDescribe(); t.e->ExceptionClear(); } };
    gLink.reset(); const std::string who = text(e, serial);
    gLink = std::make_unique<bambu::Link>(printer(e, host, serial, code, pins),
        [call, status, who](bambu::State s, const bambu::Error& x) { if (s != bambu::State::Connected) { status->clear(); seen(who, json::object()); } call(gState, [&](JNIEnv*) { return (jint)s; }, [&](JNIEnv* t) { return bytes(t, told(x)); }); },
        [call, status, who](const std::string& r) { if (!status->report(r)) return;
            json s = status->summary(); const std::string model = bambu::modelOf(who); const bambu::Reply c = bambu::cameraOf(s, model); s["camera"] = c.line; s["camera_why"] = c.why; seen(who, s);
            s["options"] = bambu::options(s, model); s["refreshes_nozzles"] = bambu::refreshesNozzles(s, model); call(gReport, [&](JNIEnv* t) { return bytes(t, s); }); });
}
FN(void, disconnect)(JNIEnv*, jclass) { std::unique_ptr<bambu::Link> old; { std::lock_guard<std::mutex> l(gLock); old = std::move(gLink); } }
/** What the printer with this serial can do, for the panel: the same table that refuses. */
FN(jbyteArray, abilities)(JNIEnv* e, jclass, jstring serial) {
    const bambu::Abilities a = bambu::abilitiesOf(bambu::modelOf(text(e, serial)));
    return bytes(e, json{{"known", a.known}, {"nozzle_max", a.nozzleMax}, {"bed_max", a.bedMax}, {"aux", a.aux}, {"chamber", a.chamberFan}, {"nozzles", a.nozzles}, {"core_xy", a.coreXY}});
}
FN(void, camera)(JNIEnv* e, jclass, jstring host, jstring serial, jstring code, jobjectArray pins, jbyteArray roots, jboolean video) {
    std::unique_ptr<bambu::Camera> old; std::lock_guard<std::mutex> l(gLock); if (!gClass) return;      // (connect() comes first)
    static jmethodID picture = e->GetStaticMethodID(gClass, "onPicture", "([B)V"), state = e->GetStaticMethodID(gClass, "onCamera", "([B)V"), frame = e->GetStaticMethodID(gClass, "onVideo", "([BII)Z");
    const auto call = [](jmethodID m, auto make) { Env t; if (!t.e) return; jbyteArray a = make(t.e); t.e->CallStaticVoidMethod(gClass, m, a); if (t.e->ExceptionCheck()) { t.e->ExceptionDescribe(); t.e->ExceptionClear(); } t.e->DeleteLocalRef(a); };
    const auto decode = [](const std::string& h264, int w, int h) { Env t; if (!t.e) return false; jbyteArray a = bytes(t.e, h264); const bool ok = a && t.e->CallStaticBooleanMethod(gClass, frame, a, (jint)w, (jint)h); if (t.e->ExceptionCheck()) { t.e->ExceptionDescribe(); t.e->ExceptionClear(); return false; } t.e->DeleteLocalRef(a); return ok; };
    gCamera.reset(); gCamera = std::make_unique<bambu::Camera>(printer(e, host, serial, code, pins), text(e, roots),
        [call](const std::string& j) { call(picture, [&](JNIEnv* t) { return bytes(t, j); }); }, [call](const bambu::Error& x) { call(state, [&](JNIEnv* t) { return bytes(t, told(x)); }); }, video ? bambu::Camera::OnVideo(decode) : nullptr);
}
FN(void, cameraOff)(JNIEnv*, jclass) { std::unique_ptr<bambu::Camera> old; { std::lock_guard<std::mutex> l(gLock); old = std::move(gCamera); } }
/** bambu::order() to the printer with this serial and no other: {"text": why not, or empty} */
FN(jbyteArray, order)(JNIEnv* e, jclass, jstring serial, jbyteArray what) {
    static std::atomic<int> sequence{1000}; json s = json::object(); const std::string who = text(e, serial); { std::lock_guard<std::mutex> l(gSeenLock); if (gSeenOf == who) s = gSeen; }
    bambu::Order o = bambu::order(json::parse(text(e, what), nullptr, false), s, sequence += 2, bambu::modelOf(who));
    if (o.why.empty() && !o.line.empty()) { std::lock_guard<std::mutex> l(gLock); if (!gLink || gLink->serial() != who || !bambu::give(*gLink, o)) o.why = "The connection to the printer is lost. Nothing was started or stopped."; }
    return bytes(e, json{{"text", o.why}});
}
FN(jbyteArray, upload)(JNIEnv* e, jclass, jstring host, jstring serial, jstring code, jobjectArray pins, jstring file, jbyteArray name, jobject progress) {
    const jmethodID at = e->GetMethodID(e->GetObjectClass(progress), "at", "(D)Z"); const std::string as = bambu::safeName(text(e, name));
    const bambu::Error x = bambu::upload(printer(e, host, serial, code, pins), text(e, file), as, [&](double part) { const bool go = e->CallBooleanMethod(progress, at, part); if (e->ExceptionCheck()) { e->ExceptionClear(); return false; } return go; });
    json j = told(x); j["name"] = as; return bytes(e, j);
}
/** The file that the printer prints now, copied to `to`: {"text": why not, or empty; "job", "plate": what it is, as last reported} */
FN(jbyteArray, printed)(JNIEnv* e, jclass, jstring host, jstring serial, jstring code, jobjectArray pins, jstring to) {
    json s = json::object(); const bambu::Printer p = printer(e, host, serial, code, pins); { std::lock_guard<std::mutex> l(gSeenLock); if (gSeenOf == p.serial) s = gSeen; }
    json j = told(bambu::download(p, bambu::printedFiles(s), text(e, to), 512ll << 20)); j["job"] = s.value("job", ""); j["plate"] = s.value("plate", 0); return bytes(e, j);
}
