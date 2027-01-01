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

int main(int n, char** v) {
    if (n < 10) return 2;
    controls();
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
    tell("reset"); { Printer p = good; p.camera = std::atoi(v[6]); camera(p, ca, v[7], tell); p.video = std::atoi(v[8]); video(p, ca, v[9], tell); }
    std::printf("%d checks, %d failed\n", checks, failed); return failed != 0;
}
