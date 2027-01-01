// The Bambu client against tests/fake_printer.py: usage bambu_test <mqtt port> <ftps port> <control port> <ca.pem> <folder> <camera port> <picture> <video port> <clip>
#include "../native/printer/bambu.h"
#include "../native/printer/bambu_status.h"
#include "../native/printer/bambu_commands.h"
#include "../native/printer/rtsp.h"
#include <algorithm>
#include <arpa/inet.h>
#include <chrono>
#include <cstdio>
#include <deque>
#include <fstream>
#include <functional>
#include <sys/socket.h>
#include <unistd.h>
using namespace bambu;
using json = nlohmann::json;

static int checks = 0, failed = 0;
#define CHECK(c, ...) do { ++checks; if (!(c)) { ++failed; std::printf("FAIL line %d: %s  ", __LINE__, #c); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

struct Control {
    int fd; std::string in;
    explicit Control(int port) { fd = socket(AF_INET, SOCK_STREAM, 0); sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons(port); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); if (connect(fd, (sockaddr*)&a, sizeof a)) std::exit(2); }
    std::string operator()(const std::string& c) {
        const std::string l = c + "\n"; if (write(fd, l.data(), l.size()) < 0) std::exit(2);
        for (size_t e; (e = in.find('\n')) == std::string::npos;) { char b[4096]; const ssize_t n = read(fd, b, sizeof b); if (n <= 0) std::exit(2); in.append(b, n); }
        const size_t e = in.find('\n'); std::string r = in.substr(0, e); in.erase(0, e + 1); return r;
    }
};
struct Watched {                                 // a connection and what it said
    std::mutex m; std::condition_variable cv; std::deque<std::pair<State, Error>> states; Status status; int reports = 0; std::unique_ptr<Link> link;
    explicit Watched(const Printer& p) { link = std::make_unique<Link>(p, [this](State s, const Error& e) { std::lock_guard<std::mutex> l(m); states.push_back({s, e}); cv.notify_all(); },
                                                                     [this](const std::string& j) { std::lock_guard<std::mutex> l(m); if (status.report(j)) ++reports; cv.notify_all(); }); }
    bool until(const std::function<bool()>& f, int ms = 6000) { std::unique_lock<std::mutex> l(m); return cv.wait_for(l, std::chrono::milliseconds(ms), f); }
    bool comes(State s, int ms = 6000) { return until([&] { for (; !states.empty(); states.pop_front()) if (states.front().first == s) { last = states.front().second; states.pop_front(); return true; } return false; }, ms); }
    Error last;
};

static void controls() {
    const json idle = {{"state", "IDLE"}, {"nozzle", 25}, {"homed", 7}, {"tray_now", 255}, {"trays", {{{"id", 0}, {"type", "PLA"}, {"temp_min", 190}, {"temp_max", 230}}, {{"id", 1}, {"type", ""}}, {{"id", 5}, {"type", "PETG"}, {"temp_min", 230}, {"temp_max", 270}}}}};
    auto with = [&](json more) { json s = idle; s.update(more); return s; };
    const std::string p1s = "Bambu Lab P1S", a1 = "Bambu Lab A1", mini = "Bambu Lab A1 mini";
    auto why = [](const json& w, const json& s, const std::string& m) { const Order o = order(w, s, 7, m); CHECK(o.why.empty() != o.line.empty(), "a reason and a line: %s", w.dump().c_str()); return o.why; };
    auto sent = [](const json& w, const json& s, const std::string& m) { const Order o = order(w, s, 7, m); CHECK(o.why.empty(), "%s: %s", w.dump().c_str(), o.why.c_str()); return o.line.empty() ? json::object() : json::parse(o.line); };
    auto gcode = [&](const json& w, const json& s, const std::string& m) { const json j = sent(w, s, m).value("print", json::object()); CHECK(j.value("command", "") == "gcode_line", "%s", j.dump().c_str()); return j.value("param", ""); };
    const json x10 = {{"act", "move"}, {"axis", "X"}, {"mm", 10}}, y1 = {{"act", "move"}, {"axis", "Y"}, {"mm", -1}}, z10 = {{"act", "move"}, {"axis", "Z"}, {"mm", 10}}, home = {{"act", "home"}};
    // as the desktop sends them
    CHECK(gcode(home, idle, p1s) == "G28 \n", "home"); CHECK(gcode(x10, idle, p1s) == "M211 S \nM211 X1 Y1 Z1\nM1002 push_ref_mode\nG91 \nG1 X10.0 F3000\nM1002 pop_ref_mode\nM211 R\n", "move");
    CHECK(gcode(z10, idle, p1s).find("G1 Z10.0 F900") != std::string::npos, "z"); CHECK(gcode(z10, idle, a1).find("G1 Z-10.0 F900") != std::string::npos, "an A1 moves the other way"); CHECK(gcode(y1, idle, a1).find("G1 Y1.0 ") != std::string::npos, "y"); CHECK(gcode(x10, idle, a1).find("X10.0") != std::string::npos, "x");
    { const json j = sent(z10, with({{"json_move", true}}), a1)["print"]; CHECK(j["command"] == "xyz_ctrl" && j["axis"] == "Z" && j["dir"] == -1 && j["mode"] == 1 && j["sequence_id"] == "7", "%s", j.dump().c_str()); }
    CHECK(sent(home, with({{"json_home", true}}), p1s)["print"]["command"] == "back_to_center", "home"); CHECK(sent({{"act", "bed"}, {"to", 60}}, with({{"json_bed", true}}), p1s)["print"]["temp"] == 60, "bed");
    CHECK(gcode({{"act", "bed"}, {"to", 60}}, idle, p1s) == "M140 S60\n", "bed"); CHECK(gcode({{"act", "nozzle"}, {"to", 220}}, idle, p1s) == "M104 S220\n", "nozzle"); CHECK(gcode({{"act", "fan"}, {"fan", "aux"}, {"to", 50}}, idle, p1s) == "M106 P2 S128 \n", "fan");
    { const json j = sent({{"act", "light"}, {"on", true}}, idle, p1s)["system"]; CHECK(j["command"] == "ledctrl" && j["led_mode"] == "on" && j["led_node"] == "chamber_light", "light"); }
    CHECK(sent({{"act", "speed"}, {"to", 3}}, with({{"state", "RUNNING"}}), p1s)["print"]["param"] == "3", "speed"); CHECK(gcode({{"act", "extrude"}, {"mm", -10}}, with({{"nozzle", 200}}), p1s) == "M83 \nG0 E-10.0 F900\n", "extrude");
    { const json j = sent({{"act", "load"}, {"tray", 5}}, with({{"tray_now", 0}}), p1s)["print"]; CHECK(j["command"] == "ams_change_filament" && j["target"] == 5 && j["ams_id"] == 1 && j["slot_id"] == 1 && j["curr_temp"] == 210 && j["tar_temp"] == 250, "%s", j.dump().c_str()); }
    { const json j = sent({{"act", "unload"}}, with({{"tray_now", 0}}), p1s)["print"]; CHECK(j["target"] == 255 && j["slot_id"] == 255 && j["ams_id"] == 0, "%s", j.dump().c_str()); }
    // and what is never sent
    for (const char* st : {"RUNNING", "PREPARE", "SLICING", "PAUSE", "SOMETHING"}) for (const json& w : {home, x10, z10, json{{"act", "load"}, {"tray", 0}}, json{{"act", "unload"}}}) CHECK(!why(w, with({{"state", st}}), p1s).empty(), "%s in %s", w.dump().c_str(), st);
    for (const char* st : {"RUNNING", "PREPARE", "SLICING", "SOMETHING"}) CHECK(!why({{"act", "extrude"}, {"mm", 10}}, with({{"state", st}, {"nozzle", 220}}), p1s).empty(), "extrude in %s", st);
    for (const json& w : {home, x10, json{{"act", "light"}, {"on", true}}, json{{"act", "nozzle"}, {"to", 200}}, json{{"act", "bed"}, {"to", 50}}}) { CHECK(!why(w, json::object(), p1s).empty(), "nothing known: %s", w.dump().c_str()); CHECK(!why(w, idle, "").empty(), "an unknown model: %s", w.dump().c_str()); }
    CHECK(!why(x10, with({{"homed", 6}}), p1s).empty() && why(x10, with({{"homed", 1}}), p1s).empty() && !why(z10, with({{"homed", 3}}), p1s).empty() && why(home, with({{"homed", 0}}), p1s).empty(), "axes that are not homed");
    for (int to : {-1, 301}) CHECK(!why({{"act", "nozzle"}, {"to", to}}, idle, p1s).empty(), "nozzle %d", to);
    CHECK(!why({{"act", "bed"}, {"to", 101}}, idle, p1s).empty() && !why({{"act", "bed"}, {"to", 81}}, idle, mini).empty() && why({{"act", "bed"}, {"to", 0}}, idle, mini).empty(), "bed");
    CHECK(!why({{"act", "fan"}, {"fan", "chamber"}, {"to", 50}}, idle, a1).empty() && !why({{"act", "fan"}, {"fan", "part"}, {"to", 101}}, idle, a1).empty(), "fans");
    CHECK(!why({{"act", "extrude"}, {"mm", 10}}, with({{"nozzle", 169}}), p1s).empty() && !why({{"act", "extrude"}, {"mm", 100}}, with({{"nozzle", 200}}), p1s).empty(), "extrude");
    CHECK(!why({{"act", "move"}, {"axis", "X"}, {"mm", 50}}, idle, p1s).empty() && !why({{"act", "move"}, {"axis", "E"}, {"mm", 10}}, idle, p1s).empty(), "moves");
    CHECK(!why({{"act", "load"}, {"tray", 1}}, idle, p1s).empty() && !why({{"act", "load"}, {"tray", 3}}, idle, p1s).empty() && !why({{"act", "load"}, {"tray", 0}}, with({{"tray_now", 0}}), p1s).empty() && !why({{"act", "load"}, {"tray", 0}}, with({{"changing", true}}), p1s).empty(), "load");
    CHECK(!why({{"act", "speed"}, {"to", 2}}, idle, p1s).empty() && !why({{"act", "speed"}, {"to", 5}}, with({{"state", "RUNNING"}}), p1s).empty(), "speed");
    CHECK(!why({{"act", "nozzle"}, {"to", 200}}, idle, "Bambu Lab H2D").empty() && !why(home, idle, "Bambu Lab H2D").empty(), "two nozzles");
    CHECK(!why({{"act", "nozzle"}}, idle, p1s).empty() && !why({{"act", "move"}, {"axis", 3}, {"mm", 10}}, idle, p1s).empty(), "half a request");
    // what the panel shows of a report
    Status s; s.report(R"({"print":{"command":"push_status","msg":0,"gcode_state":"IDLE","cooling_fan_speed":"15","big_fan1_speed":"8","lights_report":[{"node":"chamber_light","mode":"on"}],"home_flag":261,"ams_status":256,"fun":"4100001000","ams":{"ams":[{"id":"0","humidity":"4","temp":"24.5","tray":[{"id":"0","tray_type":"PLA","nozzle_temp_min":"190","nozzle_temp_max":"230"}]}]}}})");
    const json j = s.summary(); CHECK(j["fan_part"] == 100 && j["fan_aux"] == 50 && !j.contains("fan_chamber") && j["light"] == true && j["homed"] == 5 && j["changing"] == true, "%s", j.dump().c_str());
    // which camera
    auto cam = [&](const char* ipcam, const std::string& model, const char* line, const char* part) { Status t; t.report(std::string(R"({"print":{"command":"push_status","msg":0,"gcode_state":"IDLE")") + ipcam + "}}"); const Reply r = cameraOf(t.summary(), model); CHECK(r.line == line && r.why.find(part) != std::string::npos && r.why.empty() != r.line.empty(), "%s %s: '%s' '%s'", ipcam, model.c_str(), r.line.c_str(), r.why.c_str()); CHECK(t.summary().dump().find("10.0.0") == std::string::npos, "the camera's address is told"); };
    const std::string x1 = "Bambu Lab X1 Carbon"; cam("", p1s, "pictures", ""); cam(R"(,"ipcam":{"ipcam_dev":"1"})", a1, "pictures", ""); cam(R"(,"ipcam":{"liveview":{"local":"local"}})", "", "pictures", ""); cam(R"(,"ipcam":{"ipcam_dev":"0"})", p1s, "", "malfunctioning");
    cam(R"(,"ipcam":{"ipcam_dev":"1","rtsp_url":"rtsps://10.0.0.9:322/streaming/live/1"})", x1, "video", ""); cam(R"(,"ipcam":{"liveview":{"local":"rtsps","remote":"tutk"}})", "", "video", ""); cam(R"(,"ipcam":{"rtsp_url":"disable"})", "", "", "LAN Only Liveview is off"); cam(R"(,"ipcam":{"liveview":{"local":"disabled"}})", x1, "", "LAN Only Liveview is off");
    cam(R"(,"ipcam":{"rtsp_url":"rtsp://10.0.0.9/streaming/live/1"})", x1, "", "without encryption"); cam("", x1, "", "update the printer firmware"); cam(R"(,"ipcam":{"rtsp_url":""})", x1, "", "update the printer firmware"); cam(R"(,"ipcam":[1])", x1, "", "update"); CHECK(cameraOf(json::object(), x1).line.empty() && cameraOf(json::object(), x1).why.empty(), "nothing is known yet");
    CHECK(j["json_move"] == true && j["json_home"] == true && j["json_bed"] == false && j["trays"][0]["temp_max"] == 230 && j["ams"][0]["humidity"] == 4, "%s", j.dump().c_str());
}

/** A report that carries the state, as Status puts it together. */
static json told(json more, json base = {{"gcode_state", "IDLE"}, {"nozzle_diameter", "0.4"}, {"nozzle_type", "stainless_steel"}}) { base.update({{"command", "push_status"}, {"msg", 0}}); base.update(more); Status s; s.report(json{{"print", base}}.dump()); return s.summary(); }
static void refusal(const json& what, const json& s, const std::string& model, const char* part, int at) {
    const Order o = order(what, s, 7, model); CHECK(o.line.empty() && o.then.empty() && o.why.find(part) != std::string::npos, "line %d: '%s', expected '%s'", at, o.why.c_str(), part);
}
#define NO(what, s, model, part) refusal(what, s, model, part, __LINE__)

static void slots() {
    const std::string p1s = "Bambu Lab P1S", x1c = "Bambu Lab X1 Carbon", h2d = "Bambu Lab H2D";
    CHECK(bits("4100001000", 32) == 1 && bits("4100001000", 38) == 1 && bits("4100001000", 39) == 0 && bits("4100001000", 12) == 1 && bits("F1", 4, 4) == 15 && bits("", 3) == 0 && bits("80000000000000000000000000", 103) == 1, "bits of a long text");
    const json ams = {{"tray_exist_bits", "1000b"}, {"ams", {{{"id", "0"}, {"tray", {{{"id", "0"}, {"tray_type", "PLA"}, {"tray_info_idx", "GFL99"}, {"tray_color", "00AE42FF"}, {"tag_uid", "0000000000000000"}, {"cali_idx", 42}}, {{"id", "1"}, {"tray_type", "PLA"}, {"tag_uid", "5B6C7D8E00000100"}}, {{"id", "2"}}, {{"id", "3"}}}}},
        {{"id", "128"}, {"tray", {{{"id", "0"}}}}}}}};
    const json flags = {{"ams", ams}, {"vt_tray", {{"id", "254"}, {"tray_type", "PETG"}, {"tray_info_idx", "GFG99"}}}, {"cali_version", 3}, {"flag3", 0}};
    const auto with = [&](const json& more) { json f = flags; f.update(more); return told(f); };
    const json idle = with(json::object()), set = {{"act", "slot"}, {"slot", 0}, {"filament", "GFG99"}, {"setting", "GFSG99"}, {"type", "PETG"}, {"min", 220}, {"max", 260}, {"color", "112233FF"}};
    const auto as = [&](const json& more) { json w = set; w.update(more); return w; };
    CHECK(idle["trays"][0]["there"] == true && idle["trays"][1]["tagged"] == true && idle["trays"][0]["tagged"] == false && idle["trays"][2]["there"] == false && idle["trays"][3]["there"] == true && idle["trays"][4]["id"] == 128 && idle["trays"][4]["there"] == true, "%s", idle["trays"].dump().c_str());

    // AMSMaterialsSetting::on_select_ok, field by field, and the flow calibration right behind it
    Order o = order(set, idle, 7, p1s);
    CHECK(o.why.empty() && json::parse(o.line) == json({{"print", {{"command", "ams_filament_setting"}, {"sequence_id", "7"}, {"ams_id", 0}, {"slot_id", 0}, {"tray_id", 0}, {"tray_info_idx", "GFG99"}, {"setting_id", "GFSG99"}, {"tray_color", "112233FF"}, {"nozzle_temp_min", 220}, {"nozzle_temp_max", 260}, {"tray_type", "PETG"}}}}), "%s %s", o.why.c_str(), o.line.c_str());
    CHECK(json::parse(o.then) == json({{"print", {{"command", "extrusion_cali_sel"}, {"sequence_id", "8"}, {"tray_id", 0}, {"ams_id", 0}, {"slot_id", 0}, {"cali_idx", -1}, {"filament_id", "GFG99"}, {"nozzle_diameter", "0.4"}}}}), "%s", o.then.c_str());
    o = order(as({{"filament", "GFL99"}, {"type", "PLA"}}), idle, 7, p1s); CHECK(json::parse(o.then)["print"]["cali_idx"] == 42, "only the colour changed: %s", o.then.c_str());
    o = order(as({{"slot", 3}}), idle, 7, p1s); CHECK(json::parse(o.line)["print"]["tray_id"] == 3 && json::parse(o.then)["print"]["tray_id"] == 3, "%s", o.line.c_str());
    o = order(as({{"slot", 128}}), idle, 7, p1s); { const json j = json::parse(o.line)["print"]; CHECK(j["ams_id"] == 128 && j["slot_id"] == 0 && j["tray_id"] == 0 && json::parse(o.then)["print"]["tray_id"] == 512, "%s", o.line.c_str()); }
    o = order(as({{"slot", 254}}), idle, 7, p1s); { const json j = json::parse(o.line)["print"], k = json::parse(o.then)["print"]; CHECK(j["ams_id"] == 255 && j["slot_id"] == 0 && j["tray_id"] == 254 && k["tray_id"] == 254 && k["ams_id"] == 255, "%s %s", o.line.c_str(), o.then.c_str()); }
    CHECK(order(set, with({{"cali_version", nullptr}, {"flag3", 0}}), 7, p1s).then.empty(), "no calibration is chosen on a printer without any");
    // the newer reports: a spool for each nozzle, and the colours as a list
    const json two = with({{"cfg", "0"}, {"fun", "800"}, {"aux", "0"}, {"stat", "0"}, {"fun2", "800000"}, {"vt_tray", nullptr}, {"vir_slot", {{{"id", "254"}, {"tray_type", "ABS"}}, {{"id", "255"}, {"tray_type", "TPU"}}}}});
    CHECK(two["spool"]["type"] == "TPU" && two["spool"]["id"] == 254 && two["spool_left"]["type"] == "ABS" && two["user_presets"] == true && idle["user_presets"] == false, "%s", two.dump().c_str());
    o = order(as({{"slot", 253}}), two, 7, h2d); { const json j = json::parse(o.line)["print"], k = json::parse(o.then)["print"]; CHECK(j["ams_id"] == 254 && j["tray_id"] == 254 && j["cols"] == json({"112233FF"}) && j["ctype"] == 2 && k["tray_id"] == 254, "%s", o.line.c_str()); }
    o = order(as({{"slot", 254}}), two, 7, h2d); CHECK(json::parse(o.then)["print"]["tray_id"] == 255, "%s", o.then.c_str());
    // on_select_reset
    const json clear = {{"act", "slot_clear"}, {"slot", 0}}; o = order(clear, idle, 7, p1s);
    CHECK(json::parse(o.line) == json({{"print", {{"command", "ams_filament_setting"}, {"sequence_id", "7"}, {"ams_id", 0}, {"slot_id", 0}, {"tray_id", 0}, {"tray_info_idx", ""}, {"setting_id", ""}, {"tray_color", "FFFFFF00"}, {"nozzle_temp_min", 0}, {"nozzle_temp_max", 0}, {"tray_type", ""}}}}) && json::parse(o.then)["print"]["cali_idx"] == -1 && json::parse(o.then)["print"]["filament_id"] == "GFL99", "%s %s", o.line.c_str(), o.then.c_str());
    const json old = with({{"cali_version", nullptr}}); { const json j = json::parse(order(clear, old, 7, p1s).then)["print"]; CHECK(j["command"] == "extrusion_cali_set" && j["tray_id"] == 0 && j["k_value"] == 0 && std::fabs(j["n_coef"].get<double>() - 1.4) < 1e-6, "%s", j.dump().c_str()); }
    CHECK(json::parse(order(clear, old, 7, x1c).then)["print"]["command"] == "extrusion_cali_sel" && order({{"act", "slot_clear"}, {"slot", 254}}, old, 7, p1s).then.empty(), "the older firmwares");
    // near misses
    NO(set, json::object(), p1s, "not said yet"); NO(as({{"slot", 2}}), idle, p1s, "empty"); NO(as({{"slot", 1}}), idle, p1s, "tag"); NO(as({{"slot", 9}}), idle, p1s, "does not have"); NO(as({{"slot", 253}}), idle, p1s, "does not have");
    NO(as({{"filament", ""}}), idle, p1s, "select the material"); NO(as({{"min", 0}}), idle, p1s, "select the material"); NO(as({{"max", 200}}), idle, p1s, "select the material"); for (const char* c : {"", "112233", "GG2233FF", "#112233F"}) NO(as({{"color", c}}), idle, p1s, "select the material");
    NO(as({{"no", "TPU is not supported by AMS."}}), idle, p1s, "TPU is not"); NO(set, with({{"ams_status", 256}}), p1s, "changing"); NO(set, with({{"nozzle_diameter", ""}}), p1s, "nozzle"); { json w = set; w.erase("color"); NO(w, idle, p1s, "not complete"); }
    for (const char* state : {"RUNNING", "PAUSE", "PREPARE", "SLICING"}) for (const json& w : {set, clear}) {
        NO(w, with({{"gcode_state", state}}), p1s, "Setting AMS slot information while printing"); CHECK(order(w, with({{"gcode_state", state}, {"flag3", 8}}), 7, p1s).why.empty(), "a firmware that allows it, in %s", state);
        json v = w; v["slot"] = 254; NO(v, with({{"gcode_state", state}}), p1s, "Setting Virtual slot information");
    }
    { json t = with({{"ams", {{"tray_exist_bits", "1"}, {"ams", {{{"id", "0"}, {"info", "0E01"}, {"tray", {{{"id", "0"}}}}}}}}}}); CHECK(t["trays"].empty(), "an AMS that no nozzle has yet"); t = with({{"ams", {{"tray_exist_bits", "1"}, {"ams", {{{"id", "0"}, {"info", "0101"}, {"tray", {{{"id", "0"}}}}}}}}}}); CHECK(t["trays"][0]["nozzle"] == 1, "the left nozzle's"); }
}

static void nozzles() {
    const auto n = [](const json& more) { return told(more)["nozzles"]; };
    CHECK(n(json::object()) == json({{{"id", 0}, {"diameter", 0.4}, {"type", "Stainless Steel"}, {"flow", "Standard"}}}), "%s", n(json::object()).dump().c_str());
    { const json j = n({{"flag3", 1 << 10}}); CHECK(j[0]["type"] == "E3D" && j[0]["flow"] == "High Flow", "%s", j.dump().c_str()); }
    const json two = n({{"device", {{"nozzle", {{"info", {{{"id", 0}, {"diameter", 0.4}, {"type", "HS01"}, {"stat", 0}}, {{"id", 1}, {"diameter", 0.6}, {"type", "HH05"}}, {{"id", 17}, {"diameter", 0.2}, {"type", "HS00"}}}}}}}}});
    CHECK(two.size() == 2 && two[0]["type"] == "Hardened Steel" && two[0]["flow"] == "Standard" && two[1]["type"] == "Tungsten Carbide" && two[1]["flow"] == "High Flow" && two[1]["diameter"] == 0.6, "not the one in the rack: %s", two.dump().c_str());
    { const json j = n({{"device", {{"nozzle", {{"info", {{{"id", 0}, {"diameter", 0.4}, {"type", "N/A"}}}}}}}}}); CHECK(j[0]["type"] == "" && j[0]["flow"] == "", "%s", j.dump().c_str()); }
}

static void watching() {
    const std::string x1c = "Bambu Lab X1 Carbon", p1s = "Bambu Lab P1S", a1 = "Bambu Lab A1", p2s = "Bambu Lab P2S", h2d = "Bambu Lab H2D";
    const auto ids = [](const json& s, const std::string& m) { std::string r; for (const json& o : options(s, m)) r += (r.empty() ? "" : " ") + o["id"].get<std::string>() + (o["safety"] == true ? "!" : ""); return r; };
    const auto one = [](const json& s, const std::string& m, const char* id) { for (const json& o : options(s, m)) if (o["id"] == id) return o; return json::object(); };
    const auto ask = [](const char* id, bool on, int choice = -9) { json w = {{"act", "option"}, {"id", id}, {"on", on}}; if (choice != -9) w["choice"] = choice; return w; };
    const auto sent = [](const json& w, const json& s, const std::string& m) { const Order o = order(w, s, 7, m); CHECK(o.why.empty() && o.then.empty(), "%s: %s", w.dump().c_str(), o.why.c_str()); return o.line.empty() ? json() : json::parse(o.line); };
    const auto eye = [](const char* module, bool on, const char* level = nullptr) { json j = {{"command", "xcam_control_set"}, {"sequence_id", "7"}, {"module_name", module}, {"control", on}, {"enable", on}, {"print_halt", true}}; if (level) j["halt_print_sensitivity"] = level; return json{{"xcam", j}}; };
    const auto print = [](json j) { j["command"] = "print_option"; j["sequence_id"] = "7"; return json{{"print", j}}; };

    // which ones: by model, by what the printer reports, by its firmware
    const json p1 = told({{"home_flag", (1 << 4) | (1 << 17)}, {"xcam", {{"buildplate_marker_detector", false}}}});
    CHECK(ids(p1, p1s) == "plate recovery" && one(p1, p1s, "recovery")["on"] == true, "%s", ids(p1, p1s).c_str());
    const json a = told({{"home_flag", (1 << 18) | (1 << 17) | (1 << 19)}}); CHECK(ids(a, a1) == "recovery sound tangle" && one(a, a1, "sound")["on"] == true && one(a, a1, "tangle")["on"] == false, "%s", ids(a, a1).c_str());
    const json x = told({{"home_flag", 0}, {"xcam", {{"spaghetti_detector", true}, {"print_halt", true}, {"first_layer_inspector", true}, {"buildplate_marker_detector", true}}}});
    CHECK(ids(x, x1c) == "ai plate first_layer recovery keep" && one(x, x1c, "ai")["choice"] == 1 && one(x, x1c, "ai")["on"] == true && one(x, x1c, "keep")["known"] == false, "%s", options(x, x1c).dump().c_str());
    { json old = x; old["firmware"] = "01.00.09.00"; old["raw"]["xcam"].erase("buildplate_marker_detector"); CHECK(ids(old, x1c) == "first_layer keep", "an old firmware: %s", ids(old, x1c).c_str()); }
    CHECK(ids(told(json::object()), "").empty() && ids(json::object(), p1s).empty(), "nothing is known");
    // the newer reports
    const auto hex = [](std::initializer_list<int> on) { std::string t(20, '0'); for (int b : on) { char& c = t[t.size() - 1 - b / 4]; const int v = (c <= '9' ? c - '0' : c - 'A' + 10) | 1 << b % 4; c = (char)(v < 10 ? '0' + v : 'A' + v - 10); } return t; };
    const auto grown = [&](std::initializer_list<int> cfg, std::initializer_list<int> fun, std::initializer_list<int> fun2, json more = json::object()) { json j = {{"cfg", hex(cfg)}, {"fun", hex(fun)}, {"fun2", hex(fun2)}, {"aux", "0"}, {"stat", "0"}, {"home_flag", 0}}; j.update(more); return told(j); };
    const json full = grown({12, 15, 14, 16, 19, 22, 20, 32, 39, 44, 36}, {8, 9, 12, 42, 43, 44, 45, 62}, {2, 4, 13, 14, 15}, {{"xcam", {{"cfg", 1 << 7 | 2 << 8 | 1 << 16 | 1 << 20}, {"buildplate_marker_detector", true}}}, {"device", {{"airduct", {{"parts", {{{"id", 48}}}}}}}}});
    CHECK(ids(full, h2d) == "spaghetti pileup clump airprint plate align objects moved recovery keep sound tangle clump_mode air door snapshot", "%s", ids(full, h2d).c_str());
    CHECK(ids(full, p2s) == "spaghetti pileup clump airprint plate align objects moved recovery keep sound tangle clump_mode air door! idle_heat! snapshot", "%s", ids(full, p2s).c_str());
    CHECK(one(full, h2d, "spaghetti")["on"] == true && one(full, h2d, "spaghetti")["choice"] == 2 && one(full, h2d, "pileup")["on"] == false && one(full, h2d, "airprint")["on"] == true && one(full, h2d, "align")["on"] == true && one(full, h2d, "objects")["on"] == false
        && one(full, h2d, "keep")["on"] == true && one(full, h2d, "tangle")["on"] == false && one(full, h2d, "clump_mode")["choice"] == 0 && one(full, h2d, "air")["choice"] == 0 && one(full, h2d, "door")["choice"] == 0 && one(full, h2d, "snapshot")["on"] == true && one(full, p2s, "idle_heat")["on"] == true, "%s", options(full, p2s).dump().c_str());
    { const json s = grown({15, 14}, {}, {}); CHECK(one(s, h2d, "ai")["on"] == true && one(s, h2d, "ai")["choice"] == 1, "%s", options(s, h2d).dump().c_str()); }

    // DevPrintOptions' commands, field by field
    CHECK(sent(ask("ai", false), x, x1c) == eye("printing_monitor", false, "medium") && sent(ask("ai", true, 2), x, x1c) == eye("printing_monitor", true, "high"), "%s", sent(ask("ai", false), x, x1c).dump().c_str());
    CHECK(sent(ask("spaghetti", true, 0), full, h2d) == eye("spaghetti_detector", true, "low") && sent(ask("pileup", true, 1), full, h2d) == eye("pileup_detector", true, "medium") && sent(ask("clump", true, 2), full, h2d) == eye("clump_detector", true, "high") && sent(ask("airprint", false), full, h2d) == eye("airprint_detector", false, "low"), "the detections");
    CHECK(sent(ask("plate", false), x, x1c) == eye("buildplate_marker_detector", false) && sent(ask("first_layer", false), x, x1c) == eye("first_layer_inspector", false) && sent(ask("align", false), full, h2d) == eye("plate_offset_switch", false) && sent(ask("objects", true), full, h2d) == eye("fod_check", true) && sent(ask("moved", true), full, h2d) == eye("model_movement_check", true), "without a level");
    CHECK(sent(ask("recovery", false), p1, p1s) == print({{"option", 0}, {"auto_recovery", false}}) && sent(ask("sound", false), a, a1) == print({{"sound_enable", false}}) && sent(ask("tangle", true), a, a1) == print({{"filament_tangle_detect", true}}), "print_option");
    CHECK(sent(ask("clump_mode", true, 1), full, h2d) == print({{"nozzle_blob_detect_v2", 1}}) && sent(ask("clump_mode", true, 2), full, h2d) == print({{"nozzle_blob_detect_v2", 0}}) && sent(ask("air", true, 1), full, h2d) == print({{"air_purification", 2}}) && sent(ask("air", false), full, h2d) == print({{"air_purification", 0}}), "modes");
    CHECK(sent(ask("keep", false), full, h2d) == json({{"system", {{"command", "print_cache_set"}, {"sequence_id", "7"}, {"config", false}}}}) && sent(ask("door", true, 1), full, h2d) == json({{"system", {{"command", "set_door_stat"}, {"sequence_id", "7"}, {"config", 2}}}}) && sent(ask("door", false), full, h2d)["system"]["config"] == 0, "system");
    CHECK(sent(ask("idle_heat", false), full, p2s) == json({{"print", {{"command", "set_against_continued_heating_mode"}, {"sequence_id", "7"}, {"enable", false}}}}) && sent(ask("snapshot", false), full, h2d) == json({{"camera", {{"command", "ipcam_cap_pic_set"}, {"sequence_id", "7"}, {"control", "disable"}}}}), "heat and pictures");
    CHECK(order(ask("keep", true), x, 7, x1c).why.empty() && order(ask("keep", false), x, 7, x1c).why.empty(), "how it stands is not told: both can be asked for");
    // near misses
    NO(ask("ai", true), json::object(), x1c, "not said yet"); NO(ask("ai", true, 1), x, x1c, "already"); NO(ask("sound", true), a, a1, "already"); NO(ask("ai", true, 3), x, x1c, "no such choice"); NO(ask("ai", true), p1, p1s, "does not offer"); NO(ask("sound", true), p1, p1s, "does not offer"); NO(ask("door", true), x, x1c, "does not offer");
    NO(ask("nonsense", true), full, h2d, "does not offer"); NO(ask("clump_mode", false), full, h2d, "Unknown"); NO(ask("idle_heat", false), full, h2d, "does not offer"); NO(ask("idle_heat", true), grown({33}, {62}, {}), p2s, "heating maintenance"); { json w = ask("ai", true); w.erase("on"); NO(w, x, x1c, "not complete"); }
    { json busy = full; busy["state"] = "RUNNING"; NO(ask("air", false), busy, h2d, "during a print"); CHECK(order(ask("spaghetti", false), busy, 7, h2d).why.empty(), "the others can, as on the desktop"); CHECK(one(busy, h2d, "clump_mode")["ask_choice"] == 1 && !one(full, h2d, "clump_mode").contains("ask"), "asks during a print"); }

    // PrinterPartsDialog
    const json look = {{"act", "nozzles"}}, idle = told(json::object());
    CHECK(sent(look, idle, h2d) == json({{"print", {{"command", "refresh_nozzle"}, {"sequence_id", "7"}}}}), "refresh"); NO(look, idle, p1s, "cannot look"); NO(look, json::object(), h2d, "not said yet"); NO(look, told({{"gcode_state", "RUNNING"}}), h2d, "busy");
    NO(look, told({{"device", {{"nozzle", {{"state", 1}}}}}}), h2d, "already");
    // storage and versions, shown only
    CHECK(told({{"home_flag", 768}})["storage"] == 3 && told({{"sdcard", false}})["storage"] == 0 && grown({}, {}, {}, {{"aux", "1000"}})["storage"] == 1 && !idle.contains("storage") && !idle.contains("film_room"), "the storage");
    CHECK(told({{"device", {{"cam", {{"tl_external_free_kb", 2048}, {"tl_external_total_kb", 4096}}}}}})["film_room"] == json({{"external", {2048.0, 4096.0}}}), "the room for time-lapses");
    Status s; s.report(R"({"print":{"command":"push_status","msg":0,"gcode_state":"IDLE","upgrade_state":{"new_ver_list":[{"name":"ota","cur_ver":"01.08.00.00","new_ver":"01.09.00.00"}]}}})");
    s.report(R"({"info":{"command":"get_version","module":[{"name":"ota","sw_ver":"01.08.00.00","sn":"FAKESERIAL","flag":2},{"name":"mc","sw_ver":"1"},{"name":"n3f/0","product_name":"AMS 2 PRO","sw_ver":"02.00.00.00","sn":"FAKESERIAL"}]}})");
    const json v = s.summary(); CHECK(v["modules"].size() == 2 && v["modules"][0]["new"] == "01.09.00.00" && v["modules"][0]["beta"] == true && v["modules"][1]["beta"] == false && v["modules"][1]["product"] == "AMS 2 PRO" && v.dump().find("FAKESERIAL") == std::string::npos, "%s", v["modules"].dump().c_str());
}

/** A start on a printer with two nozzles: what SelectMachineDialog::get_ams_mapping_result makes of the same choice. */
static void pair() {
    const std::string h2d = "Bambu Lab H2D"; const auto nozzle = [](int id, double d, const char* type) { return json{{"id", id}, {"diameter", d}, {"type", type}, {"stat", 0}}; };
    const auto unit = [](int id, const char* info, std::vector<const char*> types) { json t = json::array(); int i = 0; for (const char* x : types) t.push_back({{"id", std::to_string(i++)}, {"tray_type", x}, {"tray_color", "FF0000FF"}}); return json{{"id", std::to_string(id)}, {"info", info}, {"tray", t}}; };
    const auto shown = [&](json more = json::object()) {
        json j = {{"cfg", "0"}, {"fun", "0"}, {"aux", "0"}, {"stat", "0"}, {"cali_version", 0}, {"ams", {{"tray_exist_bits", "1FF"}, {"ams", {unit(0, "3", {"PLA", "PETG", "PLA", ""}), unit(1, "103", {"PLA", "ABS", "", ""}), unit(128, "104", {"PLA"})}}}},
                  {"vir_slot", {{{"id", "255"}, {"tray_type", "PLA"}, {"tray_color", "00FF00FF"}}, {{"id", "254"}, {"tray_type", "PETG"}, {"tray_color", "0000FFFF"}}}},
                  {"device", {{"nozzle", {{"state", 0}, {"info", {nozzle(0, 0.4, "HS01"), nozzle(1, 0.4, "HH01")}}}}}}}; j.merge_patch(more); return told(j); };
    const auto feed = [](bool used, const char* type, int tray, int side) { return json{{"used", used}, {"type", type}, {"tray", tray}, {"side", side}, {"hardness", 3}}; };
    const json hard = {{"Hardened Steel", 55}, {"Stainless Steel", 20}, {"Tungsten Carbide", 85}, {"Brass", 2}, {"E3D", 55}};
    const json base = {{"act", "start"}, {"file", "two.gcode.3mf"}, {"title", "two"}, {"plate", 1}, {"nozzles", {0.4, 0.4}}, {"flows", {"High Flow", "Standard"}}, {"extruders", {1, 0}}, {"switch", false}, {"hardness", hard}, {"feeds", json::array()}};
    const auto job = [&](std::vector<json> feeds) { json j = base; j["feeds"] = feeds; return j; }; const json s = shown();
    const auto map = [&](const json& w, const json& st) { const Order o = order(w, st, 5, h2d); CHECK(o.why.empty() && o.then.empty(), "%s", o.why.c_str()); const json p = o.line.empty() ? json::object() : json::parse(o.line)["print"]; return json{p.value("use_ams", json()), p.value("ams_mapping", json()), p.value("ams_mapping2", json())}; };
    const auto at = [](int a, int b) { return json{{"ams_id", a}, {"slot_id", b}}; };

    const json good = job({feed(true, "PLA", 4, 1), feed(false, "ABS", -1, 1), feed(true, "PETG", 1, 2)});
    CHECK(map(good, s) == json({true, {4, -1, 1}, {at(1, 0), at(255, 255), at(0, 1)}}), "%s", map(good, s).dump().c_str());
    { const json w = job({feed(true, "PLA", 128, 1), feed(true, "PLA", 254, 2)}); CHECK(map(w, s) == json({true, {128, -1}, {at(128, 0), at(255, 0)}}), "an AMS HT left, the holder right: %s", map(w, s).dump().c_str()); }
    { const json w = job({feed(true, "PETG", 253, 1), feed(true, "PLA", 254, 2)}); CHECK(map(w, s) == json({false, {-1, -1}, {at(254, 0), at(255, 0)}}), "both holders: %s", map(w, s).dump().c_str()); }
    { json w = good; w["act"] = "check"; w.erase("file"); const Order o = order(w, s, 5, h2d); CHECK(o.why.empty() && o.line.empty(), "a check sends nothing: %s", o.why.c_str()); }
    { const Order o = order({{"act", "start"}, {"file", "a.gcode.3mf"}, {"plate", 1}, {"nozzles", {0.4}}, {"feeds", {{{"used", true}, {"type", "PLA"}, {"tray", 0}}}}}, told({{"ams", {{"ams", {unit(0, "3", {"PLA"})}}}}}), 5, "Bambu Lab P1S"); CHECK(o.why.empty() && !json::parse(o.line)["print"].contains("ams_mapping2"), "one nozzle: as before (%s)", o.why.c_str()); }

    // as before: refused wherever something is not certain
    const auto but = [&](const char* k, json v) { json w = good; w[k] = std::move(v); return w; }; const auto without = [&](const char* k) { json w = good; w.erase(k); return w; };
    const char* not_yet = "several nozzles cannot be started";
    NO(good, s, "Bambu Lab H2C", not_yet); NO(good, s, "Bambu Lab P1S", not_yet); NO(good, s, "", not_yet); NO(but("flows", json({"Hybrid", "Standard"})), s, h2d, not_yet); NO(but("flows", json({"Standard"})), s, h2d, not_yet); NO(without("flows"), s, h2d, not_yet);
    NO(but("extruders", json({0, 1})), s, h2d, not_yet); NO(without("extruders"), s, h2d, not_yet); NO(but("switch", true), s, h2d, not_yet); NO(without("switch"), s, h2d, not_yet); NO(but("nozzles", json({0.4, 0.4, 0.4})), s, h2d, not_yet);
    NO(good, shown({{"aux", "20000000"}}), h2d, not_yet); NO(good, shown({{"fun", "1000000000000000"}}), h2d, not_yet); NO(but("nozzles", json({0.4})), s, h2d, "sliced for one nozzle");
    // the nozzles
    const auto with = [&](json a, json b) { return shown({{"device", {{"nozzle", {{"info", {a, b}}}}}}}); };
    NO(good, with(nozzle(0, 0.4, "HH01"), nozzle(1, 0.4, "HH01")), h2d, "right nozzle with Standard, the printer has High Flow"); NO(good, with(nozzle(0, 0.4, "HS01"), nozzle(1, 0.6, "HH01")), h2d, "0.4 mm left nozzle, the printer has a 0.6"); NO(good, with(nozzle(0, 0.4, "N/A"), nozzle(1, 0.4, "HH01")), h2d, "does not say what its right nozzle");
    { json odd = nozzle(1, 0.4, "HH01"); odd["stat"] = 2; NO(good, with(nozzle(0, 0.4, "HS01"), odd), h2d, "a problem with its left nozzle"); }
    CHECK(map(job({feed(true, "PLA", 4, 1)}), with(nozzle(0, 0.6, "HH01"), nozzle(1, 0.4, "HH01")))[0] == true, "the nozzle that does not print may be another one, as on the desktop");
    NO(good, shown({{"device", {{"nozzle", {{"state", 1}}}}}}), h2d, "which nozzles"); NO(good, shown({{"device", {{"nozzle", {{"info", {nozzle(0, 0.4, "HS01")}}}}}}}), h2d, "which nozzles");
    { json w = good; w["feeds"][0]["hardness"] = 60; CHECK(map(w, with(nozzle(0, 0.4, "HS01"), nozzle(1, 0.4, "HH05")))[0] == true, "tungsten carbide"); NO(w, s, h2d, "needs a harder nozzle than the left nozzle"); w["feeds"][0].erase("hardness"); NO(w, s, h2d, "not complete"); NO(without("hardness"), s, h2d, "not known how hard"); }
    // the spools
    NO(job({feed(true, "PLA", 0, 1)}), s, h2d, "does not lead to the left nozzle"); NO(job({feed(true, "PLA", 4, 2)}), s, h2d, "does not lead to the right nozzle"); NO(job({feed(true, "PETG", 253, 2)}), s, h2d, "right nozzle"); NO(job({feed(true, "PLA", 254, 1)}), s, h2d, "left nozzle");
    NO(job({feed(true, "PLA", 0, 0)}), s, h2d, "which nozzle prints it"); NO(job({feed(true, "PLA", -1, 1)}), s, h2d, "no spool"); NO(job({feed(true, "PLA", 6, 1)}), s, h2d, "empty"); NO(job({feed(true, "PLA", 5, 1)}), s, h2d, "ABS"); NO(job({feed(true, "PLA", 253, 1)}), s, h2d, "PETG"); NO(job({feed(false, "PLA", 0, 2)}), s, h2d, "no filament");
    NO(job({feed(true, "PLA", 0, 2), feed(true, "PLA", 254, 2)}), s, h2d, "not from both");
    { json old = s; for (auto& t : old["trays"]) t.erase("bound"); NO(good, old, h2d, "which nozzle this AMS"); }
    { const Order o = order({{"act", "slot"}, {"slot", 4}, {"filament", "GFG99"}, {"setting", "GFSG99"}, {"type", "PETG"}, {"min", 220}, {"max", 260}, {"color", "112233FF"}}, with(nozzle(0, 0.4, "HS01"), nozzle(1, 0.6, "HH01")), 5, h2d);
      CHECK(o.why.empty() && !o.then.empty() && json::parse(o.then)["print"]["nozzle_diameter"] == "0.6", "a slot is set for the nozzle it leads to: %s %s", o.why.c_str(), o.then.c_str()); }
    { json busy = s; busy["state"] = "RUNNING"; NO(good, busy, h2d, "busy"); }
    NO(good, json::object(), h2d, "not said yet");
}

static void camera(const Printer& p, const std::string& roots, const std::string& picture, Control& tell) {
    std::ifstream f(picture, std::ios::binary); const std::string want((std::istreambuf_iterator<char>(f)), {});
    struct Seen { std::mutex m; std::condition_variable cv; int good = 0, bad = 0; std::vector<Error> said; };
    auto run = [&](const Printer& q, const std::string& r, auto done, int ms = 6000) { auto s = std::make_shared<Seen>();
        Camera c(q, r, [s, &want](const std::string& j) { std::lock_guard<std::mutex> l(s->m); ++(j == want ? s->good : s->bad); s->cv.notify_all(); }, [s](const Error& e) { std::lock_guard<std::mutex> l(s->m); s->said.push_back(e); s->cv.notify_all(); });
        std::unique_lock<std::mutex> l(s->m); const bool ok = s->cv.wait_for(l, std::chrono::milliseconds(ms), [&] { return done(*s); }); l.unlock(); CHECK(ok, "the camera: %d %d %zu %s", s->good, s->bad, s->said.size(), s->said.empty() ? "" : s->said.back().text.c_str()); };
    run(p, "", [](Seen& s) { return s.good >= 3 && !s.bad && !s.said[0]; });
    Printer q = p; q.pins = {"00"}; run(q, roots, [](Seen& s) { return s.good >= 1; });                                   // another certificate, but the maker's for this serial
    auto logins = [&] { return json::parse(tell("logins")).size(); }; const size_t before = logins();
    run(q, "", [](Seen& s) { return !s.said.empty() && s.said[0].why == Why::WrongPrinter; }); q.serial = "01P00B000000002"; run(q, roots, [](Seen& s) { return !s.said.empty() && s.said[0].why == Why::WrongPrinter; });
    CHECK(logins() == before, "the code went to a stranger");
    q = p; q.code = "wrong"; run(q, "", [](Seen& s) { return !s.said.empty() && s.said[0].why == Why::Refused && !s.good; });
    q = p; q.camera = 1; run(q, "", [](Seen& s) { return !s.said.empty() && s.said[0].why == Why::Unreachable; });
}

/** The pictures of a file with start codes, as the client gives them: 4 bytes before each part, a new picture at each first slice. */
static std::vector<std::string> picturesOf(const std::string& file) {
    std::ifstream f(file, std::ios::binary); const std::string d((std::istreambuf_iterator<char>(f)), {}); std::vector<std::string> r; bool sliced = true;
    for (size_t at = d.find(std::string("\0\0\1", 3)); at != std::string::npos;) {
        const size_t e = d.find(std::string("\0\0\1", 3), at + 3); std::string n = d.substr(at + 3, e == std::string::npos ? e : e - at - 3); if (e != std::string::npos && n.back() == 0) n.pop_back();
        const int kind = n[0] & 31; const bool slice = kind == 1 || kind == 5;
        if (sliced && (!slice || (n[1] & 128))) { r.push_back(""); sliced = false; }
        sliced |= slice; r.back() += rtsp::mark() + n; at = e;
    }
    return r;
}

static void video(const Printer& p, const std::string& roots, const std::string& clip, Control& tell) {
    const auto want = picturesOf(clip); CHECK(want.size() == 20, "%zu pictures in the clip", want.size());
    struct Seen { std::mutex m; std::condition_variable cv; std::vector<int> got; int odd = 0, alone = 0, jpegs = 0; std::vector<Error> said; bool can = true; };
    auto run = [&](const Printer& q, const std::string& r, auto done, bool can = true, int ms = 8000) { auto s = std::make_shared<Seen>(); s->can = can;
        { Camera c(q, r, [s](const std::string&) { ++s->jpegs; }, [s](const Error& e) { std::lock_guard<std::mutex> l(s->m); s->said.push_back(e); s->cv.notify_all(); }, [s, &want](const std::string& h, int w, int t) {
              std::lock_guard<std::mutex> l(s->m); const auto i = std::find(want.begin(), want.end(), h); s->got.push_back(i == want.end() ? -1 : (int)(i - want.begin()));
              if (w || t) { ++s->alone; if (w != 640 || t != 360) ++s->odd; } s->cv.notify_all(); return s->can; });
          std::unique_lock<std::mutex> l(s->m); const bool ok = s->cv.wait_for(l, std::chrono::milliseconds(ms), [&] { return done(*s); }); l.unlock();
          CHECK(ok, "the video: %zu pictures, %zu states, the last '%s'", s->got.size(), s->said.size(), s->said.empty() ? "" : s->said.back().text.c_str()); }
        CHECK(!s->odd && !s->jpegs, "a wrong size, or a JPEG"); return s; };
    auto asked = [&] { std::string r; for (const json& q : json::parse(tell("asked"))) { const std::string l = q[0]; r += l.substr(0, l.find(' ')) + " "; } return r; };
    tell("reset");
    { const auto s = run(p, "", [](Seen& s) { return s.got.size() >= 45; }); bool whole = s->got[0] == 0 && s->said.size() == 1 && !s->said[0] && s->alone >= 4; for (size_t i = 1; i < s->got.size(); ++i) whole &= s->got[i] == (s->got[i - 1] + 1) % 20; CHECK(whole, "not every picture, in order, as it was sent");
      for (int i = 0; i < 100 && asked().find("TEARDOWN") == std::string::npos; ++i) usleep(20000);
      const std::string a = asked(); CHECK(a == "OPTIONS DESCRIBE DESCRIBE SETUP PLAY TEARDOWN " || a == "OPTIONS DESCRIBE DESCRIBE SETUP PLAY GET_PARAMETER TEARDOWN " || a == "OPTIONS DESCRIBE DESCRIBE SETUP PLAY GET_PARAMETER GET_PARAMETER TEARDOWN ", "asked for: %s", a.c_str());
      CHECK(tell("asked").find(p.code) == std::string::npos, "the code is readable in a request"); }
    { const auto s = run(p, "", [](Seen& s) { return s.got.size() >= 90; }, true, 20000); CHECK(s->said.size() == 1, "it was interrupted: nobody told the camera that we are still there"); }
    tell("reset"); tell("basic on"); run(p, "", [](Seen& s) { return s.got.size() >= 3; });
    tell("reset"); tell("holes on"); { const auto s = run(p, "", [](Seen& s) { return s.got.size() >= 5; }, true, 20000); CHECK(std::count(s->got.begin(), s->got.end(), -1) == 0, "a damaged picture"); for (size_t i = 1; i < s->got.size(); ++i) CHECK(s->got[i] == (s->got[i - 1] + 1) % 20 || s->got[i] % 10 == 0, "%d after %d", s->got[i], s->got[i - 1]); }
    // the certificate comes first, then the question who we are
    tell("reset"); Printer q = p; q.pins = {"00"}; run(q, roots, [](Seen& s) { return !s.got.empty(); }); tell("reset");
    run(q, "", [](Seen& s) { return !s.said.empty() && s.said[0].why == Why::WrongPrinter; }); CHECK(asked().empty(), "a stranger was asked: %s", asked().c_str());
    q = p; q.code = "wrong"; { const auto s = run(q, "", [](Seen& s) { return !s.said.empty(); }); CHECK(s->said[0].why == Why::WrongCode && s->got.empty(), "%s", s->said[0].text.c_str()); CHECK(asked() == "OPTIONS DESCRIBE DESCRIBE ", "a wrong code is tried again: %s", asked().c_str()); }
    tell("reset"); tell("dark on"); run(p, "", [](Seen& s) { return !s.said.empty() && s.said[0].text.find("LAN Only Liveview") != std::string::npos && s.got.empty(); }); q = p; q.video = 1; run(q, "", [](Seen& s) { return !s.said.empty() && s.said[0].why == Why::Unreachable; });
    tell("reset"); tell("h265 on"); run(p, "", [](Seen& s) { return !s.said.empty() && s.said[0].why == Why::Unsupported && s.said[0].text.find("H265") != std::string::npos; });
    tell("reset"); { const auto s = run(p, "", [](Seen& s) { return !s.said.empty() && s.said.back().why == Why::Unsupported; }, false); CHECK(s->got.size() == 1, "it goes on although nothing can decode it"); }
    // dropped: says so, and comes back by itself with a picture that needs no other
    tell("reset"); { bool cut = false; size_t before = 0; const auto s = run(p, "", [&](Seen& s) { if (!cut && s.got.size() >= 3) { cut = true; tell("drop_video"); } if (!before && s.said.size() > 1) before = s.got.size(); return s.said.size() >= 3 && s.got.size() > before + 2; }, true, 12000);
      CHECK(s->said.size() >= 3 && s->said[1].why == Why::Lost && !s->said[2] && s->got[before] == 0, "%s", s->said.size() > 1 ? s->said[1].text.c_str() : ""); }
    { tell("reset"); const auto t = std::chrono::steady_clock::now(); { Camera c(p, "", nullptr, [](const Error&) {}, [](const std::string&, int, int) { return true; }); usleep(400000); } CHECK(std::chrono::steady_clock::now() - t < std::chrono::seconds(1), "leaving takes long"); }
}

/** The printer's windows over a real connection: each thing arrives once, as it was built, and what is refused or asked for while nobody is there never does. */
static void windows(const Printer& p, Control& tell) {
    tell("reset"); tell("live on"); const std::string p1s = "Bambu Lab P1S"; const auto got = [&] { return json::parse(tell("got")); };
    Watched w(p); CHECK(w.comes(State::Connected) && w.until([&] { return w.reports >= 2; }), "connects"); size_t sent = 0; int n = 100;
    const auto now = [&] { std::lock_guard<std::mutex> l(w.m); return w.status.summary(); };
    const auto ask = [&](const json& what, auto after, const char* name) {
        const Order o = order(what, now(), n += 2, p1s); CHECK(o.why.empty() && give(*w.link, o), "%s: %s", name, o.why.c_str()); sent += o.then.empty() ? 1 : 2;
        CHECK(w.until([&] { return after(w.status.summary()); }), "%s: the printer does not say so: %s", name, tell("got").c_str()); usleep(100000);
        const json all = got(); CHECK(all.size() == sent && all[all.size() - (o.then.empty() ? 1 : 2)] == json::parse(o.line) && (o.then.empty() || all.back() == json::parse(o.then)), "%s: once, and as built: %s", name, all.dump().c_str());
    };
    const json petg = {{"act", "slot"}, {"slot", 0}, {"filament", "GFG99"}, {"setting", "GFSG99"}, {"type", "PETG"}, {"min", 220}, {"max", 260}, {"color", "112233FF"}};
    ask(petg, [](const json& s) { return s["trays"][0]["type"] == "PETG" && s["trays"][0]["color"] == "112233FF" && s["trays"][0]["temp_max"] == 260; }, "a slot");
    { json x = petg; x["slot"] = 254; x["type"] = "ABS"; ask(x, [](const json& s) { return s["spool"]["type"] == "ABS"; }, "the spool holder"); }
    ask({{"act", "slot_clear"}, {"slot", 0}}, [](const json& s) { return s["trays"][0]["type"] == ""; }, "clearing a slot");
    const auto stands = [&](const json& s, const char* id) { for (const json& o : options(s, p1s)) if (o["id"] == id) return o["on"] == true ? 1 : 0; return -1; };
    ask({{"act", "option"}, {"id", "recovery"}, {"on", true}}, [&](const json& s) { return stands(s, "recovery") == 1; }, "a print option");
    ask({{"act", "option"}, {"id", "sound"}, {"on", false}}, [&](const json& s) { return stands(s, "sound") == 0; }, "another one");
    CHECK(stands(now(), "plate") == -1, "a detection that this printer does not report"); tell(R"(report {"print":{"command":"push_status","msg":1,"xcam":{"buildplate_marker_detector":false}}})"); CHECK(w.until([&] { return stands(w.status.summary(), "plate") == 0; }), "and once it does");
    ask({{"act", "option"}, {"id", "plate"}, {"on", true}}, [&](const json& s) { return stands(s, "plate") == 1; }, "a detection");
    for (const json& x : {json{{"act", "option"}, {"id", "recovery"}, {"on", true}}, json{{"act", "option"}, {"id", "ai"}, {"on", true}}, json{{"act", "nozzles"}}}) { const Order o = order(x, now(), 800, p1s); CHECK(!o.why.empty() && o.line.empty() && o.then.empty(), "%s", x.dump().c_str()); }
    { const json v = now(); CHECK(v["modules"].size() == 2 && v["storage"] == 1 && v["nozzles"][0]["type"] == "Stainless Steel" && v.dump().find("FAKE") == std::string::npos, "%s", v.dump().c_str()); }
    { json x = petg; x["slot"] = 1; const Order o = order(x, now(), 900, p1s); CHECK(o.why.find("empty") != std::string::npos && o.line.empty(), "an empty slot"); }
    // a printer with two nozzles gets both lists, once, and no second start
    tell("live off"); tell(R"(report {"print":{"command":"push_status","msg":1,"cfg":"0","fun":"0","aux":"0","stat":"0","ams":{"tray_exist_bits":"11","ams":[{"id":"0","info":"3","tray":[{"id":"0","tray_type":"PLA","tray_color":"FF0000FF"}]},{"id":"1","info":"103","tray":[{"id":"0","tray_type":"PETG","tray_color":"0000FFFF"}]}]},"device":{"nozzle":{"state":0,"info":[{"id":0,"diameter":0.4,"type":"HS01","stat":0},{"id":1,"diameter":0.4,"type":"HS01","stat":0}]}}}})");
    CHECK(w.until([&] { return w.status.summary()["nozzles"].size() == 2; }), "two nozzles");
    { const json two = {{"act", "start"}, {"file", "two.gcode.3mf"}, {"title", "two"}, {"plate", 1}, {"nozzles", {0.4, 0.4}}, {"flows", {"Standard", "Standard"}}, {"extruders", {1, 0}}, {"switch", false}, {"hardness", {{"Hardened Steel", 55}}},
          {"feeds", {{{"used", true}, {"type", "PLA"}, {"tray", 0}, {"side", 2}, {"hardness", 3}}, {{"used", true}, {"type", "PETG"}, {"tray", 4}, {"side", 1}, {"hardness", 3}}}}};
      CHECK(!order(two, now(), 700, p1s).why.empty(), "not on another model"); const Order o = order(two, now(), 702, "Bambu Lab H2D"); CHECK(o.why.empty() && give(*w.link, o), "%s", o.why.c_str()); ++sent; CHECK(w.until([&] { return got().size() == sent; }), "the start"); usleep(200000);
      const json all = got(), j = all.back()["print"]; CHECK(all.size() == sent && j["command"] == "project_file" && j["ams_mapping"] == json({0, 4}) && j["ams_mapping2"] == json({{{"ams_id", 0}, {"slot_id", 0}}, {{"ams_id", 1}, {"slot_id", 0}}}) && j["use_ams"] == true, "%s", j.dump().c_str());
      tell(R"(report {"print":{"command":"push_status","msg":1,"gcode_state":"PREPARE"}})"); CHECK(w.until([&] { return w.status.summary()["state"] == "PREPARE"; }), "it starts"); const Order again = order(two, now(), 704, "Bambu Lab H2D"); CHECK(!again.why.empty() && again.line.empty(), "a second start"); tell(R"(report {"print":{"command":"push_status","msg":1,"gcode_state":"IDLE"}})"); CHECK(w.until([&] { return w.status.summary()["state"] == "IDLE"; }), "idle again"); }
    // lost: what was asked for meanwhile is refused and does not arrive later
    const Order late = order(petg, now(), 902, p1s); tell("mute on"); tell("drop"); CHECK(w.comes(State::Waiting), "lost"); CHECK(!late.line.empty() && !give(*w.link, late), "to nobody");
    tell("mute off"); CHECK(w.comes(State::Connected, 12000), "comes back"); usleep(300000); CHECK(got().size() == sent, "it arrived late: %s", tell("got").c_str()); tell("reset");
}

int main(int n, char** v) {
    if (n < 10) return 2;
    controls(); slots(); nozzles(); watching(); pair();
    const int mqtt = std::atoi(v[1]), ftps = std::atoi(v[2]); Control tell(std::atoi(v[3])); const std::string ca = v[4], dir = v[5], host = "127.0.0.1";
    auto got = [&](const char* what) { return json::parse(tell(what)); };

    // ---- who is there
    Identity who; Error e = probe(host, mqtt, ftps, ca, &who);
    CHECK(!e, "%s", e.text.c_str()); CHECK(who.serial == "FAKE00A000000001", "serial %s", who.serial.c_str()); CHECK(who.genuine, "signed by the maker"); CHECK(who.pins.size() == 1 && who.pins[0].size() == 64, "one certificate");
    Identity x; CHECK(!probe(host, mqtt, ftps, "", &x) && !x.genuine, "without the maker's root nothing is called genuine"); CHECK(got("logins").empty(), "asking who is there sent a password");
    tell("cert other"); e = probe(host, mqtt, ftps, ca, &x); CHECK(!e && !x.genuine && x.serial == who.serial && x.pins != who.pins, "an impostor with the same name is not genuine");
    tell("reset"); tell("plain on"); CHECK(probe(host, mqtt, ftps, ca, &x).why == Why::NotAPrinter, "something else on that port"); tell("reset");
    CHECK(probe(host, 1, 1, ca, &x).why == Why::Unreachable, "nobody there"); CHECK(probe("no such name", mqtt, ftps, ca, &x).why == Why::Unreachable, "no such name");
    const Printer good{host, who.serial, "12345678", who.pins, mqtt, ftps};

    // ---- status
    {
        Watched w(good); CHECK(w.comes(State::Connected), "connects"); CHECK(w.until([&] { return w.reports >= 2; }), "the first reports");
        json s = w.status.summary(); CHECK(s["state"] == "IDLE" && s["nozzle"] == 24.5 && s["firmware"] == "01.02.03.04", "%s", s.dump().c_str());
        CHECK(s["trays"].size() == 2 && s["trays"][0]["type"] == "PLA" && s["trays"][0]["color"] == "00AE42FF" && s["trays"][1]["type"] == "" && s["spool"]["type"] == "PETG" && s["tray_now"] == 255, "%s", s.dump().c_str());
        // a change: what it does not mention stays
        tell(R"(report {"print":{"command":"push_status","msg":1,"gcode_state":"RUNNING","mc_percent":37,"mc_remaining_time":"81","layer_num":12,"total_layer_num":128,"subtask_name":"Benchy","hms":[{"attr":50331904,"code":65543}]}})");
        CHECK(w.until([&] { return w.reports >= 3; }), "a change"); s = w.status.summary();
        CHECK(s["state"] == "RUNNING" && s["percent"] == 37 && s["minutes_left"] == 81 && s["layer"] == 12 && s["layers"] == 128 && s["job"] == "Benchy" && s["nozzle"] == 24.5 && s["trays"].size() == 2 && s["hms"][0] == "0300-0100-0001-0007", "%s", s.dump().c_str());
        tell(R"(report {"print":{"command":"push_status","msg":1,"ams":{"tray_now":"0"}}})"); CHECK(w.until([&] { return w.reports >= 4; }), "a nested change"); s = w.status.summary(); CHECK(s["tray_now"] == 0 && s["trays"].size() == 2, "%s", s.dump().c_str());
        for (const char* junk : {"report not json", "report []", "report {\"print\":7}", R"(report {"print":{"command":"push_status","msg":1,"ams":[1],"hms":{"a":1},"nozzle_temper":"hot","vt_tray":null}})"}) tell(junk);
        CHECK(w.until([&] { return w.reports >= 5; }), "goes on after nonsense"); s = w.status.summary(); CHECK(s["state"] == "RUNNING" && s["trays"].empty() && s["hms"].empty(), "%s", s.dump().c_str());
        { std::string big(300000, 'x'); tell("report {\"print\":{\"command\":\"push_status\",\"msg\":0,\"gcode_state\":\"FINISH\",\"pad\":\"" + big + "\"}}"); CHECK(w.until([&] { return w.status.summary()["state"] == "FINISH"; }), "a report of 300 kB"); }
        CHECK(w.link->send(R"({"system":{"command":"ledctrl"}})"), "a command"); for (int i = 0; i < 100 && got("got").empty(); ++i) usleep(20000); CHECK(got("got").size() == 1 && got("got")[0]["system"]["command"] == "ledctrl", "arrived once: %s", tell("got").c_str());
        // lost: says so, takes no commands, comes back by itself, and what was asked in between never arrives
        tell("mute on"); tell("drop"); CHECK(w.comes(State::Waiting) && w.last.why == Why::Lost, "%s", w.last.text.c_str()); CHECK(!w.link->send(R"({"print":{"command":"stop"}})"), "a command to nobody was accepted");
        tell("mute off"); CHECK(w.comes(State::Connected, 12000), "comes back"); usleep(300000); CHECK(got("got").size() == 1, "a command arrived late: %s", tell("got").c_str());
        const auto t = std::chrono::steady_clock::now(); w.link.reset(); CHECK(std::chrono::steady_clock::now() - t < std::chrono::seconds(1), "leaving takes long"); CHECK(w.comes(State::Off), "says that it is off");
    }
    tell("reset");
    { Printer p = good; p.code = "00000000"; Watched w(p); CHECK(w.comes(State::Failed) && w.last.why == Why::WrongCode, "a wrong code: %s", w.last.text.c_str()); usleep(1500000); CHECK(got("logins").size() == 1, "a wrong code is tried again"); }
    tell("reset"); tell("cert other");
    { Watched w(good); CHECK(w.comes(State::Failed) && w.last.why == Why::WrongPrinter, "another certificate: %s", w.last.text.c_str()); CHECK(got("logins").empty(), "the impostor got the access code"); }
    { std::ofstream(dir + "/a.3mf") << "x"; e = upload(good, dir + "/a.3mf", "a.3mf", nullptr); CHECK(e.why == Why::WrongPrinter && got("logins").empty(), "the impostor got a file or the code: %s", e.text.c_str()); }
    tell("reset"); tell("mute on"); { const auto t = std::chrono::steady_clock::now(); { Watched w(good); usleep(300000); } CHECK(std::chrono::steady_clock::now() - t < std::chrono::seconds(2), "stopping while it waits takes long"); }
    tell("reset"); tell("plain on"); { Watched w(good); CHECK(w.comes(State::Waiting) && w.last.why == Why::NotAPrinter, "%s", w.last.text.c_str()); }

    // ---- files
    tell("reset"); std::string data(3000000, 0); unsigned r = 1; for (char& c : data) c = char((r = r * 1103515245 + 12345) >> 16); const std::string file = dir + "/plate.gcode.3mf"; std::ofstream(file, std::ios::binary) << data;
    double seen = 0; bool back = false; e = upload(good, file, "../My \"best\"\r\nDELE x.gcode.3mf", [&](double q) { back |= q < seen; seen = q; return true; });
    json f = got("files"); CHECK(!e, "%s", e.text.c_str()); CHECK(f.size() == 1 && f.begin().value()[0] == data.size(), "%s", f.dump().c_str()); CHECK(f.contains("_My _best___DELE x.gcode.3mf"), "%s", f.dump().c_str());
    CHECK(seen == 1 && !back, "progress ended at %f", seen); CHECK(tell("resumed") == "1", "the data connection resumes the session");
    { std::string got5, own; got5 = f.begin().value()[1]; FILE* q = popen(("md5sum " + file).c_str(), "r"); char b[64] = {}; if (q) { if (!std::fgets(b, 33, q)) b[0] = 0; pclose(q); } CHECK(got5 == b, "the file changed on its way"); }
    // and back again, wherever it lies; but not if two different files bear the name
    {
        const std::string back = dir + "/back.3mf"; const auto same = [&] { std::ifstream q(back, std::ios::binary); return std::string((std::istreambuf_iterator<char>(q)), {}) == data; }; std::string name;
        tell("reset"); CHECK(!upload(good, file, "a.3mf", nullptr), "sent"); e = download(good, {"b.3mf", "cache/a.3mf", "a.3mf"}, back, 1 << 24, &name); CHECK(!e && same() && name == "a.3mf", "%s", e.text.c_str());
        CHECK(tell("resumed") == "1", "sending counts once"); tell("copy a.3mf cache/a.3mf"); e = download(good, {"a.3mf", "cache/a.3mf"}, back, 1 << 24); CHECK(!e, "the same file twice: %s", e.text.c_str());
        std::ofstream(dir + "/small.3mf") << "x"; CHECK(!upload(good, dir + "/small.3mf", "b.3mf", nullptr), "sent"); tell("copy b.3mf cache/a.3mf"); e = download(good, {"a.3mf", "cache/a.3mf"}, back, 1 << 24); CHECK(e.why == Why::File && e.text.find("several") != std::string::npos, "%s", e.text.c_str());
        CHECK(download(good, {"c.3mf"}, back, 1 << 24).why == Why::File && download(good, {}, back, 1 << 24).why == Why::File && download(good, {"a.3mf"}, back, 1000).why == Why::File, "nothing, or too much");
        tell("cut on"); CHECK(download(good, {"a.3mf"}, back, 1 << 24).why == Why::Lost, "a part is not enough"); tell("cut off");
        { Printer p = good; p.code = "1"; CHECK(download(p, {"a.3mf"}, back, 1 << 24).why == Why::WrongCode, "a wrong code"); } { Printer p = good; p.pins = {"00"}; CHECK(download(p, {"a.3mf"}, back, 1 << 24).why == Why::WrongPrinter, "a stranger"); }
    }
    // a cancel after the last byte still counts: nothing may start after it
    tell("reset"); e = upload(good, file, "a.3mf", [](double q) { return q < 1; }); CHECK(e.why == Why::Cancelled, "%d %s", (int)e.why, e.text.c_str());
    tell("reset"); e = upload(good, file, "a.3mf", [](double q) { return q < 0.3; }); CHECK(e.why == Why::Cancelled, "%s", e.text.c_str()); CHECK(got("files").empty(), "half a file is left: %s", tell("files").c_str());
    tell("full on"); e = upload(good, file, "a.3mf", nullptr); CHECK(e.why == Why::Full, "%s", e.text.c_str());
    tell("reset"); tell("cut on"); e = upload(good, file, "a.3mf", nullptr); CHECK(e.why == Why::Lost, "%s", e.text.c_str());
    tell("reset"); { Printer p = good; p.code = "1"; e = upload(p, file, "a.3mf", nullptr); CHECK(e.why == Why::WrongCode && got("files").empty(), "%s", e.text.c_str()); }
    CHECK(upload(good, dir + "/none", "a.3mf", nullptr).why == Why::File, "no such file");

    CHECK(modelOf("039000000000000") == "Bambu Lab A1" && modelOf("030000000000000") == "Bambu Lab A1 mini" && modelOf("094000000000000") == "Bambu Lab H2D", "%s", modelOf("039000000000000").c_str());
    CHECK(modelOf("") == "" && modelOf("039") == "" && modelOf("FAKE00A000000001") == "", "%s", modelOf("039").c_str());
    CHECK(safeName("a/b\\c.3mf") == "a_b_c.3mf", "%s", safeName("a/b\\c.3mf").c_str()); CHECK(safeName("") == "plate" && safeName("...") == "plate" && safeName(".3mf") == "3mf", "%s", safeName(".3mf").c_str());
    { const std::string l = safeName(std::string(99, 'a') + "\xC3\xA4" + std::string(200, 'b') + ".gcode.3mf"); CHECK(l == std::string(99, 'a') + ".gcode.3mf", "%s", l.c_str()); }
    // nothing answers after the connection is made
    tell("reset"); tell("deaf on"); { const auto t = std::chrono::steady_clock::now(); e = probe(host, mqtt, ftps, ca, &x); const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count(); CHECK(e.why == Why::NotAPrinter && s < 12, "%s after %.1f s", e.text.c_str(), s); }

    // ---- starting a print: refused unless everything is known and fits
    {
        const json idle = {{"state", "IDLE"}, {"error", 0.0}, {"nozzle_diameter", "0.4"}, {"spool", {{"id", 254}, {"type", "PETG"}}}, {"trays", {{{"id", 0}, {"type", "PLA"}}, {{"id", 1}, {"type", ""}}, {{"id", 5}, {"type", "PLA"}}}}};
        auto with = [&](const char* k, json v) { json j = idle; j[k] = std::move(v); return j; }; auto without = [&](const char* k) { json j = idle; j.erase(k); return j; };
        Job job; job.file = "cube.gcode.3mf"; job.title = "cube"; job.plate = 2; job.feeds = {{true, "PLA", 5}, {false, "PETG", -1}, {true, "PLA", 0}};
        auto says = [&](const Job& j, const json& s, const char* part) { const std::string r = refuse(j, s); CHECK(part ? r.find(part) != std::string::npos : r.empty(), "'%s', expected '%s'", r.c_str(), part ? part : ""); };
        says(job, idle, nullptr); says(job, with("state", "FINISH"), nullptr); says(job, with("state", "FAILED"), nullptr);
        for (const char* b : {"RUNNING", "PAUSE", "PREPARE", "SLICING", "SOMETHING NEW"}) says(job, with("state", b), "busy");
        says(job, json::object(), "not said yet"); says(job, with("error", 5.0), "error"); says(job, without("nozzle_diameter"), "which nozzle"); says(job, with("nozzle_diameter", "0.6"), "0.4 mm nozzle, the printer has a 0.6");
        auto feeds = [&](std::vector<Feed> f) { Job j = job; j.feeds = std::move(f); return j; };
        says(feeds({{true, "PLA", -1}}), idle, "no spool"); says(feeds({{true, "PLA", 7}}), idle, "no spool"); says(feeds({{true, "PLA", 1}}), idle, "empty"); says(feeds({{true, "PETG", 0}}), idle, "is PLA");
        says(feeds({{true, "PLA", Feed::Holder}}), idle, "is PETG"); says(feeds({{true, "PETG", Feed::Holder}}), idle, nullptr); says(feeds({{true, "ABS", Feed::Holder}}), without("spool"), nullptr);
        says(feeds({{true, "PLA", 0}, {true, "PETG", Feed::Holder}}), idle, "not from both"); says(feeds({{false, "PLA", 0}}), idle, "no filament"); says(feeds({}), idle, "no filament");
        { Job j = job; j.file = ""; says(j, idle, "Nothing was sent"); }
        const json c = json::parse(start(job, 7))["print"];
        CHECK(c["command"] == "project_file" && c["param"] == "Metadata/plate_2.gcode" && c["url"] == "ftp:///cube.gcode.3mf" && c["sequence_id"] == "7", "%s", c.dump().c_str());
        CHECK(c["use_ams"] == true && c["ams_mapping"] == json({5, -1, 0}), "%s", c.dump().c_str());
        const json h = json::parse(start(feeds({{true, "PETG", Feed::Holder}}), 8))["print"]; CHECK(h["use_ams"] == false && h["ams_mapping"] == json::array({-1}), "%s", h.dump().c_str());
        // slots are numbered as Orca does it, and nothing else is accepted
        { Status t; t.report(R"({"print":{"command":"push_status","msg":0,"gcode_state":"IDLE","ams":{"ams":[{"id":"1","tray":[{"id":"2","tray_type":"PLA","tray_info_idx":"GFA00"}]},{"id":"129","tray":[{"id":"0","tray_type":"ABS"}]}]}}})");
          const json u = t.summary()["trays"]; CHECK(u.size() == 2 && u[0]["id"] == 6 && u[0]["filament"] == "GFA00" && u[1]["filament"] == "" && u[1]["id"] == 129, "%s", u.dump().c_str()); }
        { json odd = idle; odd["trays"].push_back({{"id", 512}, {"type", "PLA"}}); says(feeds({{true, "PLA", 512}}), odd, "no spool"); odd["trays"].push_back({{"id", 128}, {"type", "PLA"}}); says(feeds({{true, "PLA", 128}}), odd, nullptr); }
        // leaving out objects of the running print
        { Status t; t.report(R"({"print":{"command":"push_status","msg":0,"gcode_state":"RUNNING","subtask_name":"cube","gcode_file":"/data/Metadata/plate_1.gcode","fun":"2000000000000","s_obj":[12],"plate_idx":"1"}})"); const json run = t.summary();
          CHECK(printedFiles(run) == (std::vector<std::string>{"cube.gcode.3mf", "cache/cube.gcode.3mf", "cube.3mf", "cache/cube.3mf"}) && run["plate"] == 1, "%s", run.dump().c_str());
          CHECK(printedFiles({{"file", "x/my.gcode.3mf"}, {"job", "other"}}) == (std::vector<std::string>{"my.gcode.3mf", "cache/my.gcode.3mf"}) && printedFiles({{"job", "../a"}}).empty() && printedFiles(json::object()).empty(), "names");
          const auto ask = [](std::vector<int> out) { return json{{"act", "skip"}, {"job", "cube"}, {"objects", {11, 12, 13, 14}}, {"skip", out}}; }; auto now = [&](const char* k, json v) { json j = run; j[k] = std::move(v); return j; };
          const Order o = order(ask({11, 13}), run, 5); CHECK(o.why.empty() && json::parse(o.line)["print"] == json({{"command", "skip_objects"}, {"obj_list", {11, 13}}, {"sequence_id", "5"}}), "%s %s", o.why.c_str(), o.line.c_str());
          CHECK(order(ask({11}), now("state", "PAUSE"), 5).why.empty(), "while it is paused");
          const auto no = [&](const json& w, const json& s, const char* part) { const Order x = order(w, s, 5); CHECK(x.line.empty() && x.why.find(part) != std::string::npos, "'%s', expected '%s'", x.why.c_str(), part); };
          no(ask({}), run, "Choose"); no(ask({15}), run, "not on the printed plate"); no(ask({12}), run, "already"); no(ask({11, 13, 14}), run, "Stop the print"); no(ask({11}), now("state", "IDLE"), "not printing"); no(ask({11}), now("state", "PREPARE"), "not printing");
          no(ask({11}), now("job", "other"), "something else"); no(ask({11}), now("can_skip", false), "does not say"); no(ask({11}), json::object(), "does not say"); no({{"act", "skip"}, {"skip", {11}}}, run, "not complete");
          json many = ask({1}); for (int i = 20; i < 90; ++i) many["objects"].push_back(i); no(many, run, "more than 64"); }
        // a refused command is told, until the next one is taken
        { Status t; t.report(R"({"print":{"command":"push_status","msg":0,"gcode_state":"IDLE"}})"); CHECK(!t.summary().contains("refused"), "nothing was refused yet");
          CHECK(t.report(R"({"print":{"command":"stop","sequence_id":"7","result":"FAIL","reason":"not allowed"}})") && t.summary()["refused"] == "stop: not allowed" && t.summary()["refused_id"] == "7", "%s", t.summary().dump().c_str());
          CHECK(t.report(R"({"print":{"command":"pause","sequence_id":"8","result":"success"}})") && !t.summary().contains("refused"), "%s", t.summary().dump().c_str()); }
        // what the panel asks for goes through the same checks
        json ask = {{"act", "start"}, {"file", "cube.gcode.3mf"}, {"title", "cube"}, {"plate", 1}, {"nozzles", {0.4}}, {"feeds", {{{"used", true}, {"type", "PLA"}, {"tray", 0}}}}};
        { const Order o = order(ask, idle, 9); CHECK(o.why.empty() && json::parse(o.line)["print"]["command"] == "project_file", "%s", o.why.c_str()); }
        { const Order o = order(ask, with("state", "RUNNING"), 9); CHECK(!o.why.empty() && o.line.empty(), "a start while it prints: %s", o.line.c_str()); }
        { const Order o = order(ask, json::object(), 9); CHECK(!o.why.empty() && o.line.empty(), "a start without a report"); }
        { json c = ask; c["act"] = "check"; c.erase("file"); const Order o = order(c, idle, 9); CHECK(o.why.empty() && o.line.empty(), "a check sends nothing: %s %s", o.why.c_str(), o.line.c_str()); }
        { json c = ask; c["nozzles"] = {0.4, 0.4}; const Order o = order(c, idle, 9); CHECK(o.why.find("several nozzles") != std::string::npos && o.line.empty(), "%s", o.why.c_str()); }
        for (const char* k : {"act", "plate", "nozzles", "feeds"}) { json c = ask; c.erase(k); const Order o = order(c, idle, 9); CHECK(!o.why.empty() && o.line.empty(), "without %s", k); }
        for (const json& c : {json("start"), json(), json({{"act", "heat"}}), json(json::value_t::discarded)}) { const Order o = order(c, idle, 9); CHECK(!o.why.empty() && o.line.empty(), "nonsense"); }
        { const Order o = order({{"act", "stop"}}, with("state", "RUNNING"), 9); CHECK(o.why.empty() && json::parse(o.line)["print"]["command"] == "stop", "%s", o.why.c_str()); }
        { const Order o = order({{"act", "stop"}}, idle, 9); CHECK(!o.why.empty() && o.line.empty(), "a stop of nothing"); }
        { const Order o = order({{"act", "resume"}}, with("state", "RUNNING"), 9); CHECK(!o.why.empty() && o.line.empty(), "a resume while it runs"); }
        CHECK(json::parse(act(Act::Stop, 1))["print"]["command"] == "stop" && json::parse(act(Act::Pause, 1))["print"]["command"] == "pause" && json::parse(act(Act::Resume, 1))["print"]["command"] == "resume", "names");
        CHECK(possible(Act::Pause, "RUNNING") && !possible(Act::Pause, "PAUSE") && !possible(Act::Pause, "IDLE") && possible(Act::Resume, "PAUSE") && !possible(Act::Resume, "RUNNING"), "pause and resume");
        CHECK(possible(Act::Stop, "PREPARE") && possible(Act::Stop, "PAUSE") && !possible(Act::Stop, "IDLE") && !possible(Act::Stop, "FINISH") && !possible(Act::Stop, ""), "stop");
    }
    windows(good, tell);
    tell("reset"); { Printer p = good; p.camera = std::atoi(v[6]); camera(p, ca, v[7], tell); p.video = std::atoi(v[8]); video(p, ca, v[9], tell); }
    std::printf("%d checks, %d failed\n", checks, failed); return failed != 0;
}
