// Host tests of what differs between headsets (native/xr/device.h). usage: device_test <controller_paths.txt>
#include "../native/xr/device.h"
#include <cstdio>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>

static int checks = 0, failed = 0;
static void check(bool ok, const std::string& what) { ++checks; if (!ok) { ++failed; std::printf("FAILED: %s\n", what.c_str()); } }
using namespace oxr;

int main(int argc, char** argv) {
    std::map<std::string, std::string> known;   // "profile hand path" -> type
    std::ifstream in(argc > 1 ? argv[1] : "");
    for (std::string line; std::getline(in, line);) {
        std::istringstream s(line); std::string p, h, c, t;
        if (line[0] != '#' && s >> p >> h >> c >> t) known[p + " " + h + " " + c] = t;
    }
    check(known.size() > 100, "the list of paths was read");

    std::vector<ControllerProfile> all = controllerProfiles(); all.push_back(handProfileBindings());
    std::set<std::string> names;
    for (const auto& c : all) {
        const std::string n = c.path; check(names.insert(n).second, n + " is listed once");
        std::set<Act> acts; std::set<std::string> used;
        for (const Bind& b : c.binds) {
            check(acts.insert(b.act).second || b.act == Act::Menu, n + ": one binding per action (the menu may have two)");
            check(b.left || b.right, n + ": a binding is on some hand");
            for (int h = 0; h < 2; ++h) {
                if (!(h ? b.right : b.left)) continue;
                const std::string path = h ? b.right : b.left; check(used.insert((h ? "right " : "left ") + path).second, n + " " + path + " does one thing");
                auto it = known.find(n + (h ? " right " : " left ") + path);
                check(it != known.end(), n + " has " + path);           // one wrong path loses the whole controller
                if (it == known.end()) continue;
                const std::string& t = it->second;
                if (b.act == Act::Aim || b.act == Act::Grip) check(t == "POSE", n + " " + path + " is a pose");
                else if (b.act == Act::Stick) check(t == "VECTOR2F", n + " " + path + " is a stick");
                else if (b.act == Act::Menu || b.act == Act::Context) check(t == "BOOLEAN", n + " " + path + " is a button");
                else check(t == "FLOAT" || t == "BOOLEAN", n + " " + path + " is a trigger");
            }
        }
        // nothing on the plate may be out of reach with some controller (squeeze: a second way to grab)
        for (Act a : {Act::Aim, Act::Grip, Act::Select}) check(acts.count(a) == 1, n + " can point and select");
        for (const char* h : {" left ", " right "}) check(known.count(n + h + "output/haptic") == (c.haptic ? 1u : 0u), n + h + "vibrates as listed");
    }
    check(names.count("/interaction_profiles/khr/simple_controller") == 1, "there is a profile every runtime knows");

    const auto O = XR_ENVIRONMENT_BLEND_MODE_OPAQUE, A = XR_ENVIRONMENT_BLEND_MODE_ALPHA_BLEND, D = XR_ENVIRONMENT_BLEND_MODE_ADDITIVE;
    RoomView v = chooseRoomView({O}, true);        check(v.available && v.layer && v.shown == O && v.hidden == O, "Meta: a passthrough layer");
    v = chooseRoomView({O, A}, true);              check(v.layer && v.shown == O, "a layer and a blend mode are not used together");
    v = chooseRoomView({O, A}, false);             check(v.available && !v.layer && v.shown == A && v.hidden == O, "standard blending");
    v = chooseRoomView({A, O}, false);             check(v.shown == A && v.hidden == O, "whatever the order");
    v = chooseRoomView({O}, false);                check(!v.available && v.shown == O && v.hidden == O, "VR only: no room");
    v = chooseRoomView({}, false);                 check(!v.available && v.shown == O, "nothing reported: opaque");
    v = chooseRoomView({D}, false);                check(v.available && v.shown == D && v.hidden == D, "see-through glasses: never an unsupported mode");
    std::printf("%d checks, %d failed\n", checks, failed);
    return failed != 0;
}
