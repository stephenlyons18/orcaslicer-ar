// The desktop's Device tab "Control": axes, temperatures, fans, light, speed, filament. Commands as Orca's StatusPanel, DevAxis, DevFan,
// DevLamp and MachineObject send them. What the desktop only greys out in its window is refused here, before anything is built.
#pragma once
#include <cmath>
#include <cstdlib>
#include <nlohmann/json.hpp>
#include <string>

namespace bambu {

/** What a model can do (resources/printers/<model>.json). */
struct Abilities { bool known = false, coreXY = false; int nozzleMax = 0, bedMax = 0; bool aux = false, chamberFan = false; int nozzles = 1; bool camera = false; };      // camera: pictures on port 6000, also if the printer does not say so
inline Abilities abilitiesOf(const std::string& model) {
    const std::string m = model.rfind("Bambu Lab ", 0) == 0 ? model.substr(10) : model;
    if (m == "P1S" || m == "P1P") return {true, true, 300, 100, true, true, 1, true};
    if (m == "X1 Carbon" || m == "X1") return {true, true, 300, 110, true, true, 1};
    if (m == "X1E") return {true, true, 320, 110, true, true, 1};
    if (m == "P2S") return {true, true, 300, 110, true, true, 1};
    if (m == "A1") return {true, false, 300, 100, false, false, 1, true};
    if (m == "A1 mini") return {true, false, 300, 80, false, false, 1, true};
    if (m == "H2S") return {true, true, 350, 120, true, true, 1};
    if (m == "H2D" || m == "H2D Pro" || m == "H2C" || m == "X2D") return {true, true, m == "X2D" ? 300 : 350, 120, true, true, 2};
    return {};
}

struct Reply { std::string why, line; };
/** How to show this printer's camera, as the desktop decides it (MediaPlayCtrl::Play): "pictures" or "video"; else why not. s: Status::summary() */
inline Reply cameraOf(const nlohmann::json& s, const std::string& model) {
    if (s.value("state", "").empty()) return {"", ""};                                   // it has not said anything yet
    if (!s.value("has_camera", true)) return {"Printer camera is malfunctioning.", ""};
    const std::string live = s.value("liveview", "");
    if (live == "disabled") return {"LAN Only Liveview is off. Please turn on the liveview on printer screen.", ""};
    if (live == "rtsps") return {"", "video"};
    if (live == "rtsp") return {"This printer sends its camera's video without encryption. This app does not take it.", ""};
    if (live == "local" || abilitiesOf(model).camera) return {"", "pictures"};
    return {"A problem occurred. Please update the printer firmware and try again.", ""};
}

constexpr double kExtrudeFrom = 170;             // degrees: colder filament only grinds (Orca's TEMP_THRESHOLD_ALLOW_E_CTRL)

inline bool isControl(const std::string& act) {
    for (const char* a : {"home", "move", "extrude", "nozzle", "bed", "fan", "light", "speed", "load", "unload", "filament"}) if (act == a) return true;
    return false;
}
/** what: {"act": ..., "axis", "mm", "to", "fan", "on", "tray", "step"}; s: Status::summary(). A reason, or the line to send. */
inline Reply control(const nlohmann::json& what, const nlohmann::json& s, const std::string& model, int sequence) {
    using json = nlohmann::json;
    const std::string act = what.at("act"), state = s.value("state", ""), n = std::to_string(sequence); const Abilities can = abilitiesOf(model);
    if (state.empty()) return {"The printer has not said yet what it is doing.", ""};
    if (!can.known) return {"This app does not know this printer's limits. Use the printer's own screen.", ""};
    const bool paused = state == "PAUSE", busy = !paused && state != "IDLE" && state != "FINISH" && state != "FAILED", changing = s.value("changing", false);
    const auto print = [&](json p) { p["sequence_id"] = n; return Reply{"", json{{"print", std::move(p)}}.dump()}; };
    const auto gcode = [&](const std::string& g) { return print({{"command", "gcode_line"}, {"param", g}}); };
    char b[200];

    if (act == "light") {
        json r = {{"command", "ledctrl"}, {"led_node", "chamber_light"}, {"led_mode", what.at("on").get<bool>() ? "on" : "off"}, {"led_on_time", 500}, {"led_off_time", 500}, {"loop_times", 0}, {"interval_time", 0}, {"sequence_id", n}};
        return {"", json{{"system", r}}.dump()};
    }
    if (act == "speed") {
        const int to = what.at("to"); if (to < 1 || to > 4) return {"There is no such speed.", ""};
        if (!busy && !paused) return {"The speed can only be changed while it prints.", ""};
        return print({{"command", "print_speed"}, {"param", std::to_string(to)}});
    }
    if (act == "fan") {
        const std::string fan = what.at("fan"); const int id = fan == "part" ? 1 : fan == "aux" ? 2 : fan == "chamber" ? 3 : 0, percent = what.at("to");
        if (!id || (id == 2 && !can.aux) || (id == 3 && !can.chamberFan)) return {"This printer has no such fan.", ""};
        if (percent < 0 || percent > 100) return {"A fan runs at 0 to 100 %.", ""};
        std::snprintf(b, sizeof b, "M106 P%d S%d \n", id, (percent * 255 + 50) / 100); return gcode(b);
    }
    if (act == "bed") {
        const int to = what.at("to"); if (to < 0 || to > can.bedMax) return {"This printer's bed takes 0 to " + std::to_string(can.bedMax) + " °C.", ""};
        if (s.value("json_bed", false)) return print({{"command", "set_bed_temp"}, {"temp", to}});
        std::snprintf(b, sizeof b, "M140 S%d\n", to); return gcode(b);
    }
    if (can.nozzles > 1) return {"Printers with two nozzles cannot be controlled this far from here yet. Use the printer's own screen.", ""};
    if (act == "nozzle") {
        const int to = what.at("to"); if (to < 0 || to > can.nozzleMax) return {"This printer's nozzle takes 0 to " + std::to_string(can.nozzleMax) + " °C.", ""};
        std::snprintf(b, sizeof b, "M104 S%d\n", to); return gcode(b);
    }
    // from here on it moves
    if (busy) return {"The printer is busy with a print.", ""};
    if (act == "filament") {                      // a filament change that waits for the user
        const std::string step = what.at("step"); if (step != "resume" && step != "abort" && step != "done") return {"Unknown request.", ""};
        return print({{"command", "ams_control"}, {"param", step}});
    }
    if (changing) return {"The printer is changing the filament.", ""};
    if (act == "home" || act == "move") {
        // the desktop allows this; in a paused print the nozzle stands close over the object
        if (paused) return {"The print is paused: moving now could hit the object. Stop the print first, or use the printer's own screen.", ""};
        if (act == "home") return s.value("json_home", false) ? print({{"command", "back_to_center"}}) : gcode("G28 \n");
        const std::string axis = what.at("axis"); const double mm = what.at("mm");
        const int bit = axis == "X" ? 1 : axis == "Y" ? 2 : axis == "Z" ? 4 : 0;
        if (!bit || (std::fabs(mm) != 1 && std::fabs(mm) != 10)) return {"Unknown request.", ""};
        const int homed = s.value("homed", 0); if (homed >= 0 && !(homed & bit)) return {"The printer does not know where its axes are. Home them first.", ""};
        const double way = !can.coreXY && axis != "X" ? -mm : mm;     // there the bed moves, not the nozzle
        if (s.value("json_move", false)) return print({{"command", "xyz_ctrl"}, {"axis", axis}, {"dir", way > 0 ? 1 : -1}, {"mode", std::fabs(mm) >= 10 ? 1 : 0}});
        std::snprintf(b, sizeof b, "M211 S \nM211 X1 Y1 Z1\nM1002 push_ref_mode\nG91 \nG1 %s%0.1f F%d\nM1002 pop_ref_mode\nM211 R\n", axis.c_str(), way, axis == "Z" ? 900 : 3000); return gcode(b);
    }
    if (act == "extrude") {
        const double mm = what.at("mm"); if (std::fabs(mm) != 10) return {"Unknown request.", ""};
        if (s.value("nozzle", 0.0) < kExtrudeFrom) return {"Heat the nozzle to 170 °C or more first.", ""};
        std::snprintf(b, sizeof b, "M83 \nG0 E%0.1f F900\n", mm); return gcode(b);
    }
    // load, unload: the printer heats, cuts and feeds by itself
    if (paused) return {"While a print is paused, the filament is changed on the printer.", ""};
    const auto middle = [](const json& t) { const double lo = t.value("temp_min", 0.0), hi = t.value("temp_max", 0.0); return lo > 0 && hi >= lo ? (int)((lo + hi) / 2) : -1; };
    const int now = s.value("tray_now", 255); json from, to;
    for (const json& t : s.value("trays", json::array())) { if (t.value("id", -1) == now) from = t; if (act == "load" && t.value("id", -1) == what.at("tray").get<int>()) to = t; }
    const int old = from.is_object() ? middle(from) : -1;
    if (act == "unload") return print({{"command", "ams_change_filament"}, {"curr_temp", old}, {"tar_temp", old}, {"ams_id", now < 128 ? now / 4 : now}, {"target", 255}, {"slot_id", 255}});
    if (act == "load") {
        if (!to.is_object()) return {"Choose a slot of the AMS first.", ""};
        const int tray = to.at("id"); if (to.value("type", "").empty()) return {"The chosen slot is empty, or its filament is not known.", ""};
        if (tray == now) return {"This slot is loaded already.", ""};
        const int heat = middle(to); if (heat > can.nozzleMax) return {"This filament needs more heat than the printer's nozzle takes.", ""};
        return print({{"command", "ams_change_filament"}, {"curr_temp", old}, {"tar_temp", heat}, {"ams_id", tray < 128 ? tray / 4 : tray}, {"target", tray}, {"slot_id", tray < 128 ? tray % 4 : 0}});
    }
    return {"Unknown request.", ""};
}

} // namespace bambu
