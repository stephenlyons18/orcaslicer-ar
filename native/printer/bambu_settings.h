// The desktop's windows about the printer itself: what lies in a slot of the AMS (AMSMaterialsSetting), its nozzles (PrinterPartsDialog)
// and what it watches while it prints (PrintOptionsDialog, SafetyOptionsDialog). Commands as MachineObject sends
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
    const std::string nozzle = s.value("nozzle_diameter", ""); double across = std::strtod(nozzle.c_str(), nullptr);
    for (const json& x : s.value("nozzles", json::array())) if (x.value("id", -1) == (id == 253 ? 1 : id == 254 ? 0 : t.value("nozzle", 0)) && x.value("diameter", 0.0) > 0) across = x["diameter"];      // of the nozzle it leads to
    if (across <= 0) return {"The printer does not say which nozzle it has."};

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

/** PrinterPartsDialog's Refresh: the printer looks again which nozzles it has. The desktop offers it where resources/printers/<model>.json says support_refresh_nozzle. */
inline bool refreshesNozzles(const nlohmann::json& s, const std::string& model) { const std::string m = settings::bare(model); return settings::raw(s).value("support_refresh_nozzle", m == "H2D" || m == "H2D Pro"); }
inline Order refreshNozzles(const nlohmann::json& s, const std::string& model, int sequence) {
    if (s.value("state", "").empty()) return {"The printer has not said yet what it is doing."};
    if (!refreshesNozzles(s, model)) return {"This printer cannot look for its nozzles by itself."};
    if (s.value("nozzle_reading", false)) return {"The printer is reading its nozzles already."};
    if (settings::printing(s)) return {"The printer is busy with a print."};          // the desktop allows it; the nozzle may be in the object
    return {"", settings::line("print", {{"command", "refresh_nozzle"}}, sequence)};
}

/** The switches of PrintOptionsDialog and SafetyOptionsDialog that this printer has by the desktop's own rules, and how they stand:
 *  [{"id", "safety": in which window, "name", "hint", "on", "known": does the printer say how it stands, "choices", "choice": -1 not said, "choice_name", "plain": only the choice, no switch, "ask": a question before switching it on, or before "ask_choice", "locked": why it cannot be changed now}] */
inline nlohmann::json options(const nlohmann::json& s, const std::string& model) {
    using namespace settings;
    json list = json::array(); if (s.value("state", "").empty()) return list;
    const std::string m = bare(model); const json r = raw(s), x = r.value("xcam", json::object()); const bool n = np(s), cam = x.contains("cfg") && x["cfg"].is_number(), x1 = m == "X1 Carbon" || m == "X1", h2 = m.rfind("H2", 0) == 0 || m == "X2D" || m == "P2S";
    const std::string cfg = r.value("cfg", ""), fun = r.value("fun", ""), fun2 = r.value("fun2", ""); const long long home = r.value("home_flag", -1ll), xcfg = cam ? x["cfg"].get<long long>() : 0;
    // firmwares before this one had less (resources/printers/BL-P001.json, BL-P002.json)
    const std::string firmware = s.value("firmware", ""); const bool grown = !x1 || firmware.empty() || firmware >= "01.01.01.00";
    const auto has = [&](const std::string& t, int bit) { return bits(t, bit) == 1; };
    const auto flag = [&](int bit) { return home >= 0 && (home >> bit & 1) == 1; };
    const auto told = [&](const char* k, bool none) { const auto i = x.find(k); return i != x.end() && i->is_boolean() ? i->get<bool>() : none; };
    const auto add = [&](const char* id, const char* name, const char* hint, bool on, bool known) -> json& { list.push_back({{"id", id}, {"safety", false}, {"name", name}, {"hint", hint}, {"on", on}, {"known", known}}); return list.back(); };
    const auto level = [&](json& o, int now) { o["choices"] = {"Low", "Medium", "High"}; o["choice"] = now; o["choice_name"] = "Pausing Sensitivity:"; };

    if ((x1 || m == "X1E" || h2) && grown && !cam) {
        const std::string how = x.contains("halt_print_sensitivity") && x["halt_print_sensitivity"].is_string() ? x["halt_print_sensitivity"].get<std::string>() : !x.contains("printing_monitor") && x.contains("spaghetti_detector") && told("print_halt", false) ? "medium" : "";
        level(add("ai", "Enable AI monitoring of printing", "", n ? has(cfg, 15) : told("printing_monitor", told("spaghetti_detector", false)), n || x.contains("printing_monitor") || x.contains("spaghetti_detector")), n ? bits(cfg, 13, 2) - 1 : how == "low" ? 0 : how == "medium" ? 1 : how == "high" ? 2 : -1);
    }
    struct Watch { int fun, bit; const char *id, *name, *hint; };
    for (const Watch& w : {Watch{42, 7, "spaghetti", "Spaghetti Detection", "Detect spaghetti failures (scattered lose filament)."}, {43, 10, "pileup", "Purge Chute Pile-Up Detection", "Monitor if the waste is piled up in the purge chute."},
                           {44, 13, "clump", "Nozzle Clumping Detection", "Check if the nozzle is clumping by filaments or other foreign objects."}, {45, 16, "airprint", "Air Printing Detection", "Detects air printing caused by nozzle clogging or filament grinding."}})
        if (n && has(fun, w.fun)) { const int l = (int)(xcfg >> (w.bit + 1) & 3); level(add(w.id, w.name, w.hint, cam && (xcfg >> w.bit & 1), cam), cam && l < 3 ? l : -1); }
    if (r.contains("xcam") ? x.contains("buildplate_marker_detector") : r.value("support_build_plate_marker_detect", (x1 && grown) || m == "X1E" || h2))
        add("plate", h2 ? "Build Plate Detection" : "Enable detection of build plate position", h2 ? "Identifies the type and position of the build plate on the heatbed. Pausing printing if a mismatch is detected." : "The localization tag of the build plate will be detected, and printing will be paused if the tag is not in predefined range.",
            told("buildplate_marker_detector", false), x.contains("buildplate_marker_detector"));
    if (has(fun2, 2)) add("align", "Alignment Detection", "Pauses printing when build plate misalignment is detected.", xcfg >> 20 & 1, cam);
    if (has(fun2, 13)) add("objects", "Foreign Object Detection", "Checks for any objects on the build plate at the start of a print to avoid collisions.", xcfg >> 21 & 1, cam);
    if (has(fun2, 14)) add("moved", "Printed Part Displacement Detection", "Monitors the printed part during printing and alerts immediately if it shifts or collapses.", xcfg >> 22 & 1, cam);
    if (x1 || m == "X1E") add("first_layer", "First Layer Inspection", "", n ? has(cfg, 12) : told("first_layer_inspector", false), n || x.contains("first_layer_inspector"));
    if (r.value("support_auto_recovery_step_loss", !m.empty() && grown)) add("recovery", "Auto-recover from step loss", "", n ? has(cfg, 16) : flag(4), n || home >= 0);
    if (x1 || m == "X1E" || h2) add("keep", "Store Sent Files on External Storage", "Save the printing files sent from the slicer and other apps on External Storage", has(cfg, 19), !cfg.empty());
    if (n ? has(fun, 8) : home >= 0 ? flag(18) : r.value("support_prompt_sound", m == "A1" || m == "A1 mini" || m == "A2L")) add("sound", "Allow Prompt Sound", "", n ? has(cfg, 22) : flag(17), n || home >= 0);
    if (n ? has(fun, 9) : home >= 0 ? flag(19) : r.value("support_filament_tangle_detect", false)) add("tangle", "Filament Tangle Detection", "", n ? has(cfg, 23) : flag(20), n || home >= 0);
    if (has(fun2, 15)) {                          // 0 off, 1 on, 2 the printer decides by the filament
        const int mode = bits(cfg, 43, 2); json& o = add("clump_mode", "Nozzle Clumping Detection", mode == 2 ? "Automatically match the corresponding switch strategy for leak-prone filaments (disable blob detection) and regular filaments (enable blob detection)."
            : mode == 1 ? "Detect whether the nozzle is wrapped by filament or other foreign matter." : "After disabling, nozzle wrapping cannot be detected, which may lead to print failure or nozzle damage.", true, !cfg.empty());
        o["choices"] = {"Auto", "On", "Off"}; o["choice"] = mode > 2 ? -1 : 2 - mode; o["choice_name"] = ""; o["plain"] = true;
        // the desktop asks only when a loaded filament strings easily, which a report does not say
        if (mode == 2 && printing(s)) { o["ask"] = "There is stringing-prone filament in the current print job. Enabling nozzle clumping detection now may degrade print quality. Are you sure you want to enable it?"; o["ask_choice"] = 1; }
    }
    if (has(fun2, 4)) {
        const int how = bits(cfg, 36, 2); json& o = add("air", "Purify Air at Print End", r.value("exhaust", false) ? "Purifies the chamber air as the print finishes, based on the selected mode." : "Purifies the chamber air through internal circulation as each print finishes.", how != 0, !cfg.empty());
        if (r.value("exhaust", false)) { o["choices"] = {"Internal Circulation", "Exhaust"}; o["choice"] = how == 1 ? 0 : how == 2 ? 1 : -1; o["choice_name"] = ""; }
        if (printing(s)) o["locked"] = "This cannot be changed during a print.";
    }
    const bool safety = m == "P2S" || m == "X2D";  // support_safety_options: these have a window of their own for it
    if (n && has(fun, 12)) { const int how = bits(cfg, 20, 2); json& o = add("door", "Open Door Detection", "", how != 0, true); o["safety"] = safety; o["choices"] = {"Notification", "Pause printing"}; o["choice"] = how == 1 ? 0 : how == 2 ? 1 : -1; o["choice_name"] = ""; }
    if (n && safety && has(fun, 62)) { const int how = bits(cfg, 32, 2); json& o = add("idle_heat", "Idle Heating Protection", "Stops heating automatically after 5 mins of idle to ensure safety.", how == 1, true); o["safety"] = true; if (how == 2) o["locked"] = "Unavailable while heating maintenance function is on."; }
    if (const int how = bits(cfg, 38, 2); n && (how == 1 || how == 2)) add("snapshot", "Print Status Snapshot", "Automatically capture and upload print photos, showing defects during printing and the final result for remote viewing.", how == 2, true)["ask"] =
        "When enabled, the printer will automatically capture photos of printed parts and upload them to the cloud. Would you like to enable this option?";
    return list;
}
/** One of them changed. what: {"act": "option", "id", "on", "choice"}. Built as DevPrintOptions' commands are. */
inline Order optionOrder(const nlohmann::json& what, const nlohmann::json& s, const std::string& model, int sequence) {
    using namespace settings;
    const std::string id = what.at("id"); const bool on = what.at("on"); json o;
    if (s.value("state", "").empty()) return {"The printer has not said yet what it is doing."};
    for (const json& x : options(s, model)) if (x["id"] == id) o = x;
    if (!o.is_object()) return {"This printer does not offer this setting."};
    if (o.contains("locked")) return {o["locked"].get<std::string>()};
    const bool many = o.contains("choices"); if (o.contains("plain") && !on) return {"Unknown request."};
    const int now = o.value("choice", -1); int choice = what.value("choice", now); if (choice < 0) choice = 0;      // the desktop's lists stand at the first until the printer says more
    if (many && choice >= (int)o["choices"].size()) return {"There is no such choice."};
    if (o["known"] == true && on == (o["on"] == true) && (!on || !many || choice == now)) return {"It is set that way already."};

    static const std::pair<const char*, const char*> eyes[] = {{"ai", "printing_monitor"}, {"spaghetti", "spaghetti_detector"}, {"pileup", "pileup_detector"}, {"clump", "clump_detector"}, {"airprint", "airprint_detector"},
        {"plate", "buildplate_marker_detector"}, {"align", "plate_offset_switch"}, {"objects", "fod_check"}, {"moved", "model_movement_check"}, {"first_layer", "first_layer_inspector"}};
    for (auto [k, module] : eyes) if (id == k) {
        json j = {{"command", "xcam_control_set"}, {"module_name", module}, {"control", on}, {"enable", on}, {"print_halt", true}};
        if (many) j["halt_print_sensitivity"] = choice == 0 ? "low" : choice == 1 ? "medium" : "high";
        return {"", line("xcam", j, sequence)};
    }
    const auto option = [&](json j) { j["command"] = "print_option"; return Order{"", line("print", j, sequence)}; };
    if (id == "recovery") return option({{"option", on ? 1 : 0}, {"auto_recovery", on}});
    if (id == "sound") return option({{"sound_enable", on}});
    if (id == "tangle") return option({{"filament_tangle_detect", on}});
    if (id == "clump_mode") return option({{"nozzle_blob_detect_v2", 2 - choice}});
    if (id == "air") return option({{"air_purification", !on ? 0 : choice + 1}});
    if (id == "keep") return {"", line("system", {{"command", "print_cache_set"}, {"config", on}}, sequence)};
    if (id == "door") return {"", line("system", {{"command", "set_door_stat"}, {"config", !on ? 0 : choice + 1}}, sequence)};
    if (id == "idle_heat") return {"", line("print", {{"command", "set_against_continued_heating_mode"}, {"enable", on}}, sequence)};
    if (id == "snapshot") return {"", line("camera", {{"command", "ipcam_cap_pic_set"}, {"control", on ? "enable" : "disable"}}, sequence)};
    return {"Unknown request."};
}

} // namespace bambu
