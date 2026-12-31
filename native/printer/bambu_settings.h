// The desktop's windows about the printer itself: what lies in a slot of the AMS (AMSMaterialsSetting). Commands as MachineObject sends
// them; what the desktop greys out or refuses in its window is refused here, before anything is built.
#pragma once
#include <cmath>
#include <cstdlib>
#include <nlohmann/json.hpp>
#include <string>
#include "bambu_status.h"

namespace bambu {

/** What the panel asks for: a reason it cannot be, or the line to send, and the one that belongs right behind it. */
struct Order { std::string why, line = "", then = ""; };
/** To the printer, once. False: it did not go out, and never will (Link::send keeps nothing for later). */
template<class Link> bool give(Link& to, const Order& o) { return to.send(o.line) && (o.then.empty() || to.send(o.then)); }

namespace settings {
using json = nlohmann::json;
/** Orca's MachineObject::is_in_printing, and its check_enable_np: the newer reports, which carry their flags in "cfg" and the like */
inline bool printing(const json& s) { const std::string x = s.value("state", ""); return x == "RUNNING" || x == "PAUSE" || x == "PREPARE" || x == "SLICING"; }
inline json raw(const json& s) { return s.value("raw", json::object()); }
inline bool np(const json& s) { const json r = raw(s); return r.contains("cfg") && r.contains("fun") && r.contains("aux") && r.contains("stat"); }
inline std::string bare(const std::string& model) { return model.rfind("Bambu Lab ", 0) == 0 ? model.substr(10) : model; }
inline bool seriesX1(const std::string& model) { const std::string m = bare(model); return m.rfind("X", 0) == 0 || m.rfind("H2", 0) == 0 || m == "P2S"; }      // get_printer_series: the X1 and O ones, all others count as P1P
inline std::string line(const char* area, json what, int sequence) { what["sequence_id"] = std::to_string(sequence); return json{{area, std::move(what)}}.dump(); }
}

/** AMSMaterialsSetting::on_select_ok and on_select_reset. what: {"act": "slot", "slot": a number as in summary()["trays"], 254 the spool holder, 253 that of the left nozzle,
 *  "filament", "setting": ids as the printer knows them, "type", "min", "max", "color": RRGGBBAA, "no": why this filament may not be there}, or {"act": "slot_clear", "slot"} */
inline Order slotOrder(const nlohmann::json& what, const nlohmann::json& s, const std::string& model, int sequence) {
    using namespace settings;
    const bool clear = what.at("act") == "slot_clear"; const int id = what.at("slot"); const bool beside = id == 254 || id == 253;
    if (s.value("state", "").empty()) return {"The printer has not said yet what it is doing."};
    json t; if (beside) { if (auto i = s.find(id == 254 ? "spool" : "spool_left"); i != s.end()) t = *i; } else for (const json& x : s.value("trays", json::array())) if (x.value("id", -1) == id) t = x;
    if (!t.is_object()) return {"The printer does not have this slot."};
    const json r = raw(s); const long long flag3 = r.value("flag3", 0ll);
    if (printing(s) && !(flag3 >> 3 & 1)) return {beside ? "Setting Virtual slot information while printing is not supported" : "Setting AMS slot information while printing is not supported"};
    if (!beside && !t.value("there", false)) return {"This slot is empty."};
    if (t.value("tagged", false)) return {"The printer reads this spool's tag itself, so it cannot be set."};
    if (s.value("changing", false)) return {"The printer is changing the filament."};
    const std::string nozzle = s.value("nozzle_diameter", ""); const double across = std::strtod(nozzle.c_str(), nullptr); if (across <= 0) return {"The printer does not say which nozzle it has."};

    const int ams = beside ? id + 1 : id < 128 ? id / 4 : id, slot = beside || id >= 128 ? 0 : id % 4;      // the holder is 255 to the printer, that of the left nozzle 254
    json set = {{"command", "ams_filament_setting"}, {"ams_id", ams}, {"slot_id", slot}, {"tray_id", beside ? 254 : slot}};
    std::string filament, color;
    if (clear) set.update({{"tray_info_idx", ""}, {"setting_id", ""}, {"tray_color", "FFFFFF00"}, {"nozzle_temp_min", 0}, {"nozzle_temp_max", 0}, {"tray_type", ""}});
    else {
        if (const std::string no = what.value("no", ""); !no.empty()) return {no};
        filament = what.at("filament"); color = what.at("color"); const std::string type = what.at("type"); const int min = what.at("min"), max = what.at("max");
        if (filament.empty() || type.empty() || min <= 0 || max < min || color.size() != 8 || color.find_first_not_of("0123456789ABCDEF") != std::string::npos) return {"You need to select the material type and color first."};
        set.update({{"tray_info_idx", filament}, {"setting_id", what.at("setting")}, {"tray_color", color}, {"nozzle_temp_min", min}, {"nozzle_temp_max", max}, {"tray_type", type}});
        if (bits(r.value("fun2", ""), 23)) { set["cols"] = {color}; set["ctype"] = 2; }
    }
    // the flow calibration that goes with it: the slot keeps its own while the filament stays the same, else the printer's default
    const std::string before = t.value("filament", ""); std::string then;
    if (r.value("cali_version", -1ll) >= 0 || (clear && seriesX1(model))) {
        char d[16]; std::snprintf(d, sizeof d, "%.1f", across);
        then = line("print", {{"command", "extrusion_cali_sel"}, {"tray_id", !beside ? ams * 4 + slot : np(s) ? ams : 254}, {"ams_id", ams}, {"slot_id", slot}, {"cali_idx", !clear && filament == before ? t.value("cali", -1) : -1},
            {"filament_id", clear ? before : filament}, {"nozzle_diameter", d}}, sequence + 1);
    } else if (clear && !beside) then = line("print", {{"command", "extrusion_cali_set"}, {"tray_id", ams * 4 + slot}, {"k_value", 0.0}, {"n_coef", 1.4f}}, sequence + 1);
    return {"", line("print", set, sequence), then};
}

} // namespace bambu
