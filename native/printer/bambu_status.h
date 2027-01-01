// What a Bambu printer reports, put together. The big ones send everything each time, P1 and A1 only what changed.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace bambu {

/** n bits of a hexadecimal text of any length, counted from its end: how the newer reports carry their flags (Orca's DevUtil::get_flag_bits). */
inline int bits(const std::string& hex, int from, int n = 1) {
    int r = 0; for (int i = 0; i < n; ++i) {
        const int at = (int)hex.size() - 1 - (from + i) / 4; if (at < 0) break;
        const char c = hex[(size_t)at]; const int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 0; r |= (v >> (from + i) % 4 & 1) << i;
    }
    return r;
}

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
            // Orca's DevFilaSystemParser: what the unit is and which nozzle it feeds (0 the right or only one, 1 the left), and which slots hold something
            const std::string about = str(unit, "info"), full = str(ams, "tray_exist_bits"); const int id = (int)num(unit, "id", 0), kind = about.empty() ? 1 : bits(about, 0, 4); int feeds = about.empty() ? 0 : bits(about, 8, 4);
            if (feeds == 14) { if (!bits(str(state, "aux"), 29)) continue; feeds = 0; }      // not set up yet: the desktop does not show it either; behind a Filament Track Switch it feeds both
            for (const json& x : *t) if (x.is_object()) {
                const int i = (int)num(x, "id", 0); json y = tray(x, slot(id, i)); y["nozzle"] = feeds; if (!about.empty()) y["bound"] = true;      // the unit says so itself
                y["there"] = kind < 4 && id < 128 ? bits(full, id * 4 + i) == 1 : id >= 128 && bits(full, 16 + id - 128) == 1; r["trays"].push_back(y);
            }
        }
        // the camera, as Orca's DeviceManager reads it: "local" pictures, "rtsps" or "rtsp" a video, "disabled" or "none"; left out if nothing is said
        const json ipcam = obj(state, "ipcam"); if (ipcam.contains("ipcam_dev")) r["has_camera"] = str(ipcam, "ipcam_dev") == "1";
        if (const json l = obj(ipcam, "liveview"); l.contains("local")) r["liveview"] = str(l, "local");
        if (ipcam.contains("rtsp_url")) { const std::string u = str(ipcam, "rtsp_url"); r["liveview"] = u.empty() ? "none" : u == "disable" ? "disabled" : u.compare(0, 5, "rtsps") == 0 ? "rtsps" : "rtsp"; }      // never the address itself
        // the spools beside the printer: one, or one for each nozzle (255 the right, 254 the left one)
        if (auto v = state.find("vir_slot"); v != state.end() && v->is_array()) { for (const json& x : *v) if (x.is_object()) { if (num(x, "id", 0) == 255) r["spool"] = tray(x, 254); else if (num(x, "id", 0) == 254) r["spool_left"] = tray(x, 253); } }
        else if (auto o = state.find("vt_tray"); o != state.end() && o->is_object()) r["spool"] = tray(*o, 254);
        // for the printer's windows (bambu_settings.h): the flags as they came
        json& raw = r["raw"] = json::object(); for (const char* k : {"cfg", "fun", "fun2", "aux", "stat"}) if (state.contains(k)) raw[k] = str(state, k);
        for (const char* k : {"flag3", "home_flag", "cali_version"}) if (state.contains(k)) raw[k] = (long long)num(state, k, -1);
        for (const char* k : {"xcam", "support_build_plate_marker_detect", "support_auto_recovery_step_loss", "support_prompt_sound", "support_filament_tangle_detect", "support_refresh_nozzle"}) if (auto i = state.find(k); i != state.end() && (i->is_boolean() || i->is_object())) raw[k] = *i;
        if (auto d = obj(obj(state, "device"), "airduct"); d.contains("parts") && d["parts"].is_array()) for (const json& x : d["parts"]) if (x.is_object() && ((int)num(x, "id", 0) >> 4 & 255) == 3) raw["exhaust"] = true;      // AIR_FUN::FAN_CHAMBER_0_IDX
        r["nozzles"] = nozzles(); if (const json z = obj(obj(state, "device"), "nozzle"); z.contains("state")) r["nozzle_reading"] = ((int)num(z, "state", 0) & 15) == 1;
        const auto flag = [&](const char* k, int bit) { return raw.contains(k) && bits(raw[k], bit) == 1; }; const bool np = raw.contains("cfg") && raw.contains("fun") && raw.contains("aux") && raw.contains("stat");
        r["nozzle_flows"] = np || raw.contains("flag3"); r["rack"] = np && flag("fun", 60); r["track_switch"] = flag("aux", 29);      // H2C's nozzle rack; the Filament Track Switch
        // may the user's own filaments go into a slot (Orca's is_support_user_preset)
        const auto own = state.find("support_user_preset"); r["user_presets"] = np ? flag("fun", 11) : own != state.end() && own->is_boolean() ? own->get<bool>() : ((long long)num(state, "home_flag", 0) >> 22 & 1) == 1;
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
        // the storage: 0 none, 1 there, 2 faulty, 3 read only; and the room for time-lapses, where it is told (Orca's DevStorage)
        if (np) r["storage"] = bits(raw["aux"], 12, 2); else if (state.contains("home_flag")) r["storage"] = (int)(home >> 8 & 3); else if (auto c = state.find("sdcard"); c != state.end() && c->is_boolean()) r["storage"] = c->get<bool>() ? 1 : 0;
        const json cam = obj(obj(state, "device"), "cam"); for (const char* where : {"internal", "external"}) { const std::string f = std::string("tl_") + where + "_free_kb", t = std::string("tl_") + where + "_total_kb"; if (cam.contains(f)) r["film_room"][where] = {num(cam, f.c_str(), -1), num(cam, t.c_str(), -1)}; }
        r["modules"] = modules();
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
    /** The versions UpgradePanel shows: the printer, its AMS units and what is mounted on it. Serial numbers stay out. */
    json modules() const {
        json r = json::array(); const json up = obj(state, "upgrade_state"); const auto m = info.find("module"); if (m == info.end() || !m->is_array()) return r;
        for (const json& x : *m) if (x.is_object()) {
            const std::string name = str(x, "name"), product = str(x, "product_name"); const auto starts = [&](const char* s) { return name.rfind(s, 0) == 0; };
            bool shown = name == "ota" || name == "ahb" || starts("ams/") || starts("ams_f1/") || starts("n3f/") || starts("n3s/");
            for (const char* k : {"Air Pump", "Laser", "Cutting Module", "Rotary", "Extinguishing System", "Exhaust Fan", "Filament Buffer", "Filament Track"}) shown = shown || product.find(k) != std::string::npos;
            if (!shown) continue;
            std::string next; if (auto l = up.find("new_ver_list"); l != up.end() && l->is_array()) { for (const json& y : *l) if (y.is_object() && str(y, "name") == name) next = str(y, "new_ver"); } else if (name == "ota" && num(up, "new_version_state", 0) == 1) next = str(up, "ota_new_version_number");
            r.push_back({{"name", name}, {"product", product}, {"version", str(x, "sw_ver")}, {"beta", ((int)num(x, "flag", 0) & 3) == 2}, {"new", next == str(x, "sw_ver") ? "" : next}});
        }
        return r;
    }
    /** The nozzles in use, not those in a rack: 0 the right or only one, 1 the left (Orca's DevNozzleSystemParser, the newer report and the older one). */
    json nozzles() const {
        const auto one = [](int id, double across, const std::string& code) {
            static const std::pair<const char*, const char*> old[] = {{"hardened_steel", "Hardened Steel"}, {"stainless_steel", "Stainless Steel"}, {"tungsten_carbide", "Tungsten Carbide"}, {"brass", "Brass"}, {"E3D", "E3D"}};
            std::string type, flow = "Standard"; bool known = code == "undefine"; for (auto [k, v] : old) if (code == k) { type = v; known = true; }
            if (!known && code.size() >= 4) {                      // "HS01": the flow and the material
                const char f = code[1]; const std::string m = code.substr(2, 2); if (f == 'H' || f == 'E') flow = "High Flow"; else if (f == 'U') flow = "TPU High Flow"; else if (f == 'B') flow = "E3D High Flow";
                type = m == "00" ? "Stainless Steel" : m == "01" ? "Hardened Steel" : m == "05" ? "Tungsten Carbide" : "";
            } else if (code == "N/A") flow = "";
            return json{{"id", id}, {"diameter", std::round(across * 10) / 10}, {"type", type}, {"flow", flow}};
        };
        json r = json::array(); const json z = obj(obj(state, "device"), "nozzle");
        if (auto i = z.find("info"); i != z.end() && i->is_array()) {
            for (const json& x : *i) if (x.is_object() && ((int)num(x, "id", 0) >> 4 & 15) != 1) { json n = one((int)num(x, "id", 0) & 15, num(x, "diameter", 0), str(x, "type")); n["stat"] = (int)num(x, "stat", 0); r.push_back(n); }
        } else if (state.contains("nozzle_type") && state.contains("nozzle_diameter")) {
            r.push_back(one(0, num(state, "nozzle_diameter", 0), str(state, "nozzle_type")));
            if (state.contains("flag3") && ((int)num(state, "flag3", 0) >> 10 & 7) == 1) { r[0]["type"] = "E3D"; r[0]["flow"] = "High Flow"; }
        }
        return r;
    }
    static json tray(const json& x, int id) {
        json t = {{"id", id}, {"type", str(x, "tray_type")}, {"color", str(x, "tray_color")}, {"filament", str(x, "tray_info_idx")}}; if (x.contains("remain")) t["remain"] = num(x, "remain", -1);
        for (auto [from, to] : {std::pair{"nozzle_temp_min", "temp_min"}, {"nozzle_temp_max", "temp_max"}}) if (x.contains(from)) t[to] = num(x, from, 0);
        t["tagged"] = str(x, "tag_uid").find_first_not_of('0') != std::string::npos; if (x.contains("cali_idx")) t["cali"] = (int)num(x, "cali_idx", -1);      // Orca's IsBBL_Filament: read from the spool's tag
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
