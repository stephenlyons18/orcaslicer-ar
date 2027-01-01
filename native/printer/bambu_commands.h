// What makes a Bambu printer move or heat: every such command is built here and nowhere else, and refuse() comes before a start.
// Fields as Orca's plug-in and DeviceManager send them; ams_mapping as SelectMachineDialog::get_ams_mapping_result builds it.
#pragma once
#include <algorithm>
#include <cmath>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>
#include "bambu_control.h"
#include "bambu_settings.h"

namespace bambu {

/** A filament of the project and where the printer takes it from. */
struct Feed {
    static constexpr int Holder = 254;           // the spool beside the printer, without an AMS; with two nozzles the right one's
    static constexpr int Left = 253;             // the left nozzle's
    bool used = true;                            // by the plate that is printed
    std::string type;                            // "PLA", as in the profile
    int tray = -1;                               // unit * 4 + slot, or Holder
    int side = 0;                                // the nozzle it was sliced for: 1 left, 2 right (Orca's filament_map); 0 not told
    int hardness = 0;                            // what the nozzle needs for it
    bool holder() const { return tray == Holder || tray == Left; }
};

/** A nozzle of a printer with two, as the plate was sliced for it. */
struct Side { double diameter = 0; std::string flow; };

struct Job {
    std::string file;                            // its name on the printer's storage, from upload()
    std::string title;
    int plate = 1;                               // counted from 1
    double nozzle = 0.4;                         // what it was sliced for
    std::vector<Side> sides;                     // of a printer with two nozzles: left, right
    nlohmann::json hardness;                     // of the nozzles, by type
    std::vector<Feed> feeds;                     // every filament of the project, in its order
    bool leveling = true, flow = false, vibration = false, timelapse = false;
};

/** Whether the two nozzles are the ones the plate was sliced for: SelectMachineDialog::CheckErrorExtruderNozzleWithSlicing and is_nozzle_hrc_matched, for the nozzles that print. */
inline std::string refuseNozzles(const Job& job, const nlohmann::json& s) {
    const nlohmann::json none = nlohmann::json::array(), has = s.value("nozzles", none);
    if (has.size() != 2 || s.value("nozzle_reading", false) || !s.value("nozzle_flows", false)) return "The printer does not say which nozzles it has.";
    for (size_t i = 0; i < job.feeds.size(); ++i) {
        const Feed& f = job.feeds[i]; if (!f.used) continue;
        const std::string which = "Filament " + std::to_string(i + 1) + " (" + f.type + ")"; if (f.side != 1 && f.side != 2) return which + ": the slice does not say which nozzle prints it.";
        const std::string name = f.side == 1 ? "left nozzle" : "right nozzle"; const Side& want = job.sides[f.side - 1]; const int id = 2 - f.side; nlohmann::json n;      // the printer counts from the right
        for (const auto& x : has) if (x.value("id", -1) == id) n = x;
        const std::string flow = n.is_object() ? n.value("flow", "") : "", type = n.is_object() ? n.value("type", "") : ""; const double d = n.is_object() ? n.value("diameter", 0.0) : 0;
        if (flow.empty() || type.empty() || d <= 0) return "The printer does not say what its " + name + " is.";
        if (((int)n.value("stat", 0.0) >> 1 & 3) != 0) return "The printer reports a problem with its " + name + ".";
        if (flow != want.flow) return "The plate is sliced for a " + name + " with " + want.flow + ", the printer has " + flow + ".";
        if (std::fabs(d - want.diameter) > 0.001) { char b[120]; std::snprintf(b, sizeof b, "The plate is sliced for a %.1f mm %s, the printer has a %.1f mm one.", want.diameter, name.c_str(), d); return b; }
        if (!job.hardness.is_object() || !job.hardness.contains(type)) return "It is not known how hard the " + name + " is.";
        if (std::abs(f.hardness) > std::abs((int)job.hardness.at(type))) return which + " needs a harder nozzle than the " + name + " (" + type + ").";
    }
    return "";
}

/** Why this job cannot be started now, for the user; empty: it can. s: Status::summary(). Anything not known is a reason, not a guess. */
inline std::string refuse(const Job& job, const nlohmann::json& s) {
    const std::string state = s.value("state", "");
    if (state.empty()) return "The printer has not said yet what it is doing.";
    if (state != "IDLE" && state != "FINISH" && state != "FAILED") return "The printer is busy.";
    if (s.value("error", 0.0) != 0) return "The printer reports an error. Look at its screen first.";
    const bool two = !job.sides.empty(); const std::string nozzle = s.value("nozzle_diameter", ""); const double has = std::strtod(nozzle.c_str(), nullptr);
    if (two) { if (std::string why = refuseNozzles(job, s); !why.empty()) return why; }
    else if (has <= 0) return "The printer does not say which nozzle it has.";
    else if (std::fabs(has - job.nozzle) > 0.001) { char b[120]; std::snprintf(b, sizeof b, "The plate is sliced for a %.1f mm nozzle, the printer has a %.1f mm one.", job.nozzle, has); return b; }
    if (job.file.empty() || job.plate < 1) return "Nothing was sent to the printer yet.";
    bool any = false, ams[2] = {}, holder[2] = {};
    for (size_t i = 0; i < job.feeds.size(); ++i) {
        const Feed& f = job.feeds[i]; if (!f.used) continue;
        any = true; const std::string which = "Filament " + std::to_string(i + 1) + " (" + f.type + ")"; nlohmann::json tray; const int left = two && f.side == 1;
        if (f.holder()) { holder[left] = true; tray = s.value(f.tray == Feed::Left ? "spool_left" : "spool", nlohmann::json::object()); }
        else { ams[left] = true; for (const auto& t : s.value("trays", nlohmann::json::array())) if (t.value("id", -1) == f.tray) tray = t; }
        if (!((f.tray >= 0 && f.tray < 16) || (f.tray >= 128 && f.tray < 136) || f.tray == Feed::Holder || (two && f.tray == Feed::Left)) || (!f.holder() && tray.is_null())) return which + " has no spool chosen.";
        if (two && !f.holder() && !tray.value("bound", false)) return which + ": the printer does not say which nozzle this AMS leads to.";
        if (two && (f.holder() ? f.tray == Feed::Left : tray.value("nozzle", -1) == 1) != (left == 1)) return which + ": the chosen spool does not lead to the " + (left ? "left" : "right") + " nozzle, for which it was sliced.";
        const std::string type = tray.is_object() ? tray.value("type", "") : "";
        if (type.empty() && !f.holder()) return which + ": the chosen slot is empty.";
        // the holder's spool is often not entered on the printer: then the confirmation's words have to do
        if (!type.empty() && type != f.type) return which + ": the chosen spool is " + type + ".";
    }
    if (!any) return "The plate uses no filament.";
    if (two) { if ((ams[0] && holder[0]) || (ams[1] && holder[1])) return "A nozzle takes its filament from the AMS or from its spool holder, not from both."; }
    else if (ams[0] && holder[0]) return "A print takes its filament from the AMS or from the spool holder, not from both.";
    return "";
}

inline std::string start(const Job& job, int sequence) {
    nlohmann::json map = nlohmann::json::array(), map2 = nlohmann::json::array(); bool ams = false;
    for (const Feed& f : job.feeds) {
        const bool slot = f.used && f.tray >= 0 && !f.holder(); map.push_back(slot ? f.tray : -1); ams = ams || slot;
        const int unit = !f.used ? 255 : f.tray == Feed::Left ? 254 : f.tray == Feed::Holder ? 255 : f.tray >= 128 ? f.tray : f.tray / 4, place = !f.used ? 255 : f.holder() || f.tray >= 128 ? 0 : f.tray % 4;
        map2.push_back({{"ams_id", unit}, {"slot_id", place}});
    }
    nlohmann::json j = {{"print", {{"command", "project_file"}, {"sequence_id", std::to_string(sequence)}, {"param", "Metadata/plate_" + std::to_string(job.plate) + ".gcode"},
        {"url", "ftp:///" + job.file}, {"file", job.file}, {"subtask_name", job.title}, {"project_id", "0"}, {"profile_id", "0"}, {"task_id", "0"}, {"subtask_id", "0"}, {"bed_type", "auto"},
        {"bed_leveling", job.leveling}, {"flow_cali", job.flow}, {"vibration_cali", job.vibration}, {"layer_inspect", false}, {"timelapse", job.timelapse}, {"use_ams", ams}, {"ams_mapping", map}}}};
    if (!job.sides.empty()) j["print"]["ams_mapping2"] = map2;             // which spool holder is only in there
    return j.dump();
}

enum class Act { Pause, Resume, Stop };
inline std::string act(Act a, int sequence) {
    return nlohmann::json{{"print", {{"command", a == Act::Pause ? "pause" : a == Act::Resume ? "resume" : "stop"}, {"param", ""}, {"sequence_id", std::to_string(sequence)}}}}.dump();
}
/** Whether that makes sense in this state: nothing is sent otherwise. */
inline bool possible(Act a, const std::string& state) {
    return a == Act::Pause ? state == "RUNNING" : a == Act::Resume ? state == "PAUSE" : state == "RUNNING" || state == "PAUSE" || state == "PREPARE" || state == "SLICING";
}

/** Leaves objects out of the rest of the print: the ids are those of the printed file. what: {"job": its name, "objects": every id of the plate, "skip": ids}.
 *  Limits as Orca's PartSkipDialog; but leaving out all of them is stopping the print, which has a question of its own. Cannot be undone. */
struct Skip { std::string why, line; };
inline Skip skip(const nlohmann::json& what, const nlohmann::json& s, int sequence) {
    const auto all = what.at("objects").get<std::vector<long long>>(), out = what.at("skip").get<std::vector<long long>>();
    const auto in = [](const std::vector<long long>& v, long long x) { return std::find(v.begin(), v.end(), x) != v.end(); };
    const std::string state = s.value("state", ""); std::vector<long long> gone; for (const auto& x : s.value("skipped", nlohmann::json::array())) gone.push_back(x);
    if (!s.value("can_skip", false)) return {"This printer does not say that it can leave out objects.", ""};
    if (state != "RUNNING" && state != "PAUSE") return {"The printer is not printing now.", ""};
    if (what.at("job").get<std::string>() != s.value("job", "")) return {"The printer prints something else now.", ""};
    if (out.empty()) return {"Choose an object first.", ""};
    if (all.size() > 64) return {"The plate has more than 64 objects: the printer cannot leave out single ones.", ""};
    for (long long x : out) { if (!in(all, x)) return {"This object is not on the printed plate.", ""}; if (in(gone, x)) return {"One of the objects is left out already.", ""}; }
    if (std::all_of(all.begin(), all.end(), [&](long long x) { return in(gone, x) || in(out, x); })) return {"Nothing would be left to print. Stop the print instead.", ""};
    return {"", nlohmann::json{{"print", {{"command", "skip_objects"}, {"obj_list", out}, {"sequence_id", std::to_string(sequence)}}}}.dump()};
}

/** What the panel asks for, checked against the printer's last report: a reason it cannot be, or the line to send. The only way to a command.
 *  what: {"act": "start" | "check" | "pause" | "resume" | "stop" | "skip", ...Job}; "check" gives the reason only; or a control() request, or one of bambu_settings.h.
 *  It may use the number behind `sequence` too. */
inline Order order(const nlohmann::json& what, const nlohmann::json& status, int sequence, const std::string& model = "") try {
    const std::string wish = what.at("act");
    if (isControl(wish)) { const Reply c = control(what, status, model, sequence); return {c.why, c.line}; }
    if (wish == "slot" || wish == "slot_clear") return slotOrder(what, status, model, sequence);
    if (wish == "nozzles") return refreshNozzles(status, model, sequence);
    if (wish == "option") return optionOrder(what, status, model, sequence);
    if (wish == "start" || wish == "check") {
        Job j; j.file = what.value("file", ""); j.title = what.value("title", ""); j.plate = what.at("plate"); 
        const auto& nozzles = what.at("nozzles");
        // two nozzles: only where all of it is known. Not with a nozzle rack or a Filament Track Switch, whose assignment the printer works out itself, nor with two kinds of flow in one nozzle
        static const std::vector<std::string> Two = {"Bambu Lab H2D", "Bambu Lab H2D Pro", "Bambu Lab X2D"}; const auto flows = what.value("flows", std::vector<std::string>());
        const bool plain = std::all_of(flows.begin(), flows.end(), [](const std::string& f) { return f == "Standard" || f == "High Flow" || f == "TPU High Flow" || f == "E3D High Flow"; });
        const bool two = nozzles.size() == 2 && flows.size() == 2 && plain && std::find(Two.begin(), Two.end(), model) != Two.end() && what.value("extruders", std::vector<int>()) == std::vector<int>{1, 0} && what.contains("switch") && what["switch"] == false && !status.value("rack", false) && !status.value("track_switch", false);
        if (nozzles.size() != 1 && !two) return {"A print on a printer with several nozzles cannot be started from here yet. Send it, and start it on the printer's screen.", ""};
        if (nozzles.size() == 1 && status.value("nozzles", nlohmann::json::array()).size() > 1) return {"The plate is sliced for one nozzle, the printer has several.", ""};
        j.nozzle = nozzles.at(0); if (two) { for (int i : {0, 1}) j.sides.push_back({nozzles.at(i), flows[i]}); j.hardness = what.value("hardness", nlohmann::json::object()); }
        j.leveling = what.value("leveling", true); j.flow = what.value("flow", false); j.vibration = what.value("vibration", false); j.timelapse = what.value("timelapse", false);
        for (const auto& f : what.at("feeds")) j.feeds.push_back({f.at("used"), f.at("type"), f.value("tray", -1), f.value("side", 0), two ? f.at("hardness").get<int>() : 0});
        if (wish == "check" && j.file.empty()) j.file = "-";                                  // it is sent after the check
        if (std::string why = refuse(j, status); !why.empty()) return {why, ""};
        return {"", wish == "start" ? start(j, sequence) : ""};
    }
    if (wish == "skip") { const Skip k = skip(what, status, sequence); return {k.why, k.line}; }
    const Act a = wish == "pause" ? Act::Pause : wish == "resume" ? Act::Resume : Act::Stop;
    if (wish != "pause" && wish != "resume" && wish != "stop") return {"Unknown request.", ""};
    if (!possible(a, status.value("state", ""))) return {"The printer is not printing now, or already did that.", ""};
    return {"", act(a, sequence)};
} catch (const nlohmann::json::exception&) { return {"The request is not complete.", ""}; }

} // namespace bambu
