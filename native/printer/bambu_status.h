// What a Bambu printer reports, put together. The big ones send everything each time, P1 and A1 only what changed.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace bambu {

class Status {
public:
    using json = nlohmann::json;
    /** One report. False: it says nothing about the state (an answer to a command, or not JSON). */
    bool report(const std::string& text) {
        const json j = json::parse(text, nullptr, false); if (!j.is_object()) return false;
        if (auto i = j.find("info"); i != j.end() && i->is_object() && i->contains("module")) { info = *i; return true; }
        const auto p = j.find("print"); if (p == j.end() || !p->is_object()) return false;
        const std::string command = str(*p, "command");
        if (command != "push_status") {                            // the answer to a command; a refusal is worth showing
            answer = *p; std::string r = str(*p, "result"); for (char& c : r) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
            const bool was = failed; failed = r == "fail" || r == "failed"; return failed || was;
        }
        // Orca's DeviceManager: "msg" 0 is the whole state, 1 a change to it
        if (num(*p, "msg", 0) == 0) state = *p; else merge(state, *p);
        return true;
    }
    void clear() { state = info = answer = json::object(); failed = false; }
    bool known() const { return state.contains("gcode_state"); }

    /** For the panel. Absent values are left out, never guessed. */
    json summary() const {
        json r = {{"state", str(state, "gcode_state")}, {"job", str(state, "subtask_name")}, {"file", str(state, "gcode_file")}};
        for (auto [from, to] : {std::pair{"mc_percent", "percent"}, {"mc_remaining_time", "minutes_left"}, {"layer_num", "layer"}, {"total_layer_num", "layers"}, {"nozzle_temper", "nozzle"},
                                {"nozzle_target_temper", "nozzle_target"}, {"bed_temper", "bed"}, {"bed_target_temper", "bed_target"}, {"chamber_temper", "chamber"}, {"stg_cur", "stage"}, {"spd_lvl", "speed"}, {"print_error", "error"}})
            if (auto i = state.find(from); i != state.end() && (i->is_number() || i->is_string())) r[to] = num(state, from, 0);
        for (const char* k : {"nozzle_diameter", "wifi_signal"}) if (state.contains(k)) r[k] = str(state, k);
        if (failed) r["refused"] = str(answer, "command") + (str(answer, "reason").empty() ? "" : ": " + str(answer, "reason"));
        if (failed) r["refused_id"] = str(answer, "sequence_id");
        r["hms"] = json::array();                                  // the codes the printer's screen and Bambu's wiki use
        if (auto h = state.find("hms"); h != state.end() && h->is_array()) for (const json& e : *h) if (e.is_object()) {
            const unsigned a = (unsigned)num(e, "attr", 0), c = (unsigned)num(e, "code", 0); char b[32]; std::snprintf(b, sizeof b, "%04X-%04X-%04X-%04X", a >> 16, a & 0xFFFF, c >> 16, c & 0xFFFF); r["hms"].push_back(b);
        }
        r["trays"] = json::array();
        const json ams = obj(state, "ams"); if (auto u = ams.find("ams"); u != ams.end() && u->is_array()) for (const json& unit : *u) {
            const auto t = unit.is_object() ? unit.find("tray") : unit.end(); if (!unit.is_object() || t == unit.end() || !t->is_array()) continue;
            for (const json& x : *t) if (x.is_object()) r["trays"].push_back(tray(x, slot((int)num(unit, "id", 0), (int)num(x, "id", 0))));
        }
        if (auto v = state.find("vt_tray"); v != state.end() && v->is_object()) r["spool"] = tray(*v, 254);
        // the camera, as Orca's DeviceManager reads it: "local" pictures, "rtsps" or "rtsp" a video, "disabled" or "none"; left out if nothing is said
        const json cam = obj(state, "ipcam"); if (cam.contains("ipcam_dev")) r["has_camera"] = str(cam, "ipcam_dev") == "1";
        if (const json l = obj(cam, "liveview"); l.contains("local")) r["liveview"] = str(l, "local");
        if (cam.contains("rtsp_url")) { const std::string u = str(cam, "rtsp_url"); r["liveview"] = u.empty() ? "none" : u == "disable" ? "disabled" : u.compare(0, 5, "rtsps") == 0 ? "rtsps" : "rtsp"; }      // never the address itself
        // the control part of the panel. Fans come as 0..15 (Orca: DevFan)
        for (auto [from, to] : {std::pair{"cooling_fan_speed", "fan_part"}, {"big_fan1_speed", "fan_aux"}, {"big_fan2_speed", "fan_chamber"}})
            if (state.contains(from)) r[to] = (int)std::lround(std::floor(num(state, from, 0) / 1.5) * 10);
        if (auto l = state.find("lights_report"); l != state.end() && l->is_array()) for (const json& x : *l) if (x.is_object() && str(x, "node") == "chamber_light") r["light"] = str(x, "mode") == "on";
        // Orca's is_axis_at_home: 0 or nothing said counts as homed (here -1), else one bit for each axis
        const long long home = (long long)num(state, "home_flag", 0); r["homed"] = home == 0 ? -1 : (int)(home & 7);
        r["changing"] = ((int)num(state, "ams_status", 0) >> 8) == 1;                       // AMS_STATUS_MAIN_FILAMENT_CHANGE
        const unsigned long long fun = std::strtoull(str(state, "fun").c_str(), nullptr, 16);
        r["json_home"] = (fun >> 32 & 1) != 0; r["json_move"] = (fun >> 38 & 1) != 0; r["json_bed"] = (fun >> 39 & 1) != 0;
        if (auto u = ams.find("ams"); u != ams.end() && u->is_array()) { r["ams"] = json::array(); for (const json& x : *u) if (x.is_object()) r["ams"].push_back({{"id", (int)num(x, "id", 0)}, {"humidity", num(x, "humidity", -1)}, {"temp", num(x, "temp", -1)}}); }
        if (ams.contains("tray_now")) r["tray_now"] = (int)num(ams, "tray_now", 255);
        r["can_skip"] = (fun >> 49 & 1) != 0;                                               // Orca's is_support_partskip
        r["skipped"] = json::array(); if (auto o = state.find("s_obj"); o != state.end() && o->is_array()) for (const json& x : *o) if (x.is_number_integer()) r["skipped"].push_back(x);
        if (state.contains("plate_idx")) r["plate"] = (int)num(state, "plate_idx", 0);
        r["kind"] = str(state, "print_type");
        if (auto m = info.find("module"); m != info.end() && m->is_array()) for (const json& x : *m) if (x.is_object() && str(x, "name") == "ota") r["firmware"] = str(x, "sw_ver");
        return r;
    }
    const json& lastAnswer() const { return answer; }

private:
    json state = json::object(), info = json::object(), answer = json::object(); bool failed = false;

    static int slot(int unit, int i) { return unit >= 128 ? unit + i : unit * 4 + i; }      // Orca's DevMapping: an AMS HT has one slot and a number of its own
    static void merge(json& to, const json& from) { for (auto& [k, v] : from.items()) if (v.is_object() && to.contains(k) && to[k].is_object()) merge(to[k], v); else to[k] = v; }
    static json obj(const json& o, const char* k) { const auto i = o.find(k); return i != o.end() && i->is_object() ? *i : json::object(); }
    static std::string str(const json& o, const char* k) { const auto i = o.find(k); return i == o.end() || i->is_null() ? "" : i->is_string() ? i->get<std::string>() : i->dump(); }
    static double num(const json& o, const char* k, double none) {     // numbers come as numbers or as text, depending on the model
        const auto i = o.find(k); if (i == o.end()) return none; if (i->is_number()) return i->get<double>();
        if (i->is_string()) { const std::string s = i->get<std::string>(); char* e = nullptr; const double v = std::strtod(s.c_str(), &e); return e != s.c_str() ? v : none; }
        return none;
    }
    static json tray(const json& x, int id) {
        json t = {{"id", id}, {"type", str(x, "tray_type")}, {"color", str(x, "tray_color")}, {"filament", str(x, "tray_info_idx")}}; if (x.contains("remain")) t["remain"] = num(x, "remain", -1);
        for (auto [from, to] : {std::pair{"nozzle_temp_min", "temp_min"}, {"nozzle_temp_max", "temp_max"}}) if (x.contains(from)) t[to] = num(x, from, 0);
        return t;
    }
};

/** Where the file that is being printed may lie on the printer's storage. s: Status::summary(). The report names the file or only the job. */
inline std::vector<std::string> printedFiles(const nlohmann::json& s) {
    std::vector<std::string> names, out; const std::string file = s.value("file", ""), job = s.value("job", ""); const std::string base = file.substr(file.rfind('/') + 1);
    const auto add = [&](const std::string& n) { if (n.find('/') == std::string::npos && std::find(names.begin(), names.end(), n) == names.end()) names.push_back(n); };
    if (base.size() > 4 && base.compare(base.size() - 4, 4, ".3mf") == 0) add(base);
    else if (!job.empty()) { add(job + ".gcode.3mf"); add(job + ".3mf"); }
    for (const auto& n : names) { out.push_back(n); out.push_back("cache/" + n); }
    return out;
}

} // namespace bambu
