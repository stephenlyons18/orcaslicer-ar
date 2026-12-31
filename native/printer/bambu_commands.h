// What makes a Bambu printer move or heat: every such command is built here and nowhere else, and refuse() comes before a start.
// Fields as Orca's plug-in and DeviceManager send them; ams_mapping as SelectMachineDialog::get_ams_mapping_result builds it.
#pragma once
#include <cmath>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>
#include "bambu_control.h"

namespace bambu {

/** A filament of the project and where the printer takes it from. */
struct Feed {
    static constexpr int Holder = 254;           // the spool beside the printer, without an AMS
    bool used = true;                            // by the plate that is printed
    std::string type;                            // "PLA", as in the profile
    int tray = -1;                               // unit * 4 + slot, or Holder
};

struct Job {
    std::string file;                            // its name on the printer's storage, from upload()
    std::string title;
    int plate = 1;                               // counted from 1
    double nozzle = 0.4;                         // what it was sliced for
    std::vector<Feed> feeds;                     // every filament of the project, in its order
    bool leveling = true, flow = false, vibration = false, timelapse = false;
};

/** Why this job cannot be started now, for the user; empty: it can. s: Status::summary(). Anything not known is a reason, not a guess. */
inline std::string refuse(const Job& job, const nlohmann::json& s) {
    const std::string state = s.value("state", "");
    if (state.empty()) return "The printer has not said yet what it is doing.";
    if (state != "IDLE" && state != "FINISH" && state != "FAILED") return "The printer is busy.";
    if (s.value("error", 0.0) != 0) return "The printer reports an error. Look at its screen first.";
    const std::string nozzle = s.value("nozzle_diameter", ""); const double has = std::strtod(nozzle.c_str(), nullptr);
    if (has <= 0) return "The printer does not say which nozzle it has.";
    if (std::fabs(has - job.nozzle) > 0.001) { char b[120]; std::snprintf(b, sizeof b, "The plate is sliced for a %.1f mm nozzle, the printer has a %.1f mm one.", job.nozzle, has); return b; }
    if (job.file.empty() || job.plate < 1) return "Nothing was sent to the printer yet.";
    bool any = false, ams = false, holder = false;
    for (size_t i = 0; i < job.feeds.size(); ++i) {
        const Feed& f = job.feeds[i]; if (!f.used) continue;
        any = true; const std::string which = "Filament " + std::to_string(i + 1) + " (" + f.type + ")"; nlohmann::json tray;
        if (f.tray == Feed::Holder) { holder = true; tray = s.value("spool", nlohmann::json::object()); }
        else { ams = true; for (const auto& t : s.value("trays", nlohmann::json::array())) if (t.value("id", -1) == f.tray) tray = t; }
        if (!((f.tray >= 0 && f.tray < 16) || (f.tray >= 128 && f.tray < 136) || f.tray == Feed::Holder) || (f.tray != Feed::Holder && tray.is_null())) return which + " has no spool chosen.";
        const std::string type = tray.is_object() ? tray.value("type", "") : "";
        if (type.empty() && f.tray != Feed::Holder) return which + ": the chosen slot is empty.";
        // the holder's spool is often not entered on the printer: then the confirmation's words have to do
        if (!type.empty() && type != f.type) return which + ": the chosen spool is " + type + ".";
    }
    if (!any) return "The plate uses no filament.";
    if (ams && holder) return "A print takes its filament from the AMS or from the spool holder, not from both.";
    return "";
}

inline std::string start(const Job& job, int sequence) {
    nlohmann::json map = nlohmann::json::array(); bool ams = false;
    for (const Feed& f : job.feeds) { const bool slot = f.used && f.tray >= 0 && f.tray != Feed::Holder; map.push_back(slot ? f.tray : -1); ams = ams || slot; }
    return nlohmann::json{{"print", {{"command", "project_file"}, {"sequence_id", std::to_string(sequence)}, {"param", "Metadata/plate_" + std::to_string(job.plate) + ".gcode"},
        {"url", "ftp:///" + job.file}, {"file", job.file}, {"subtask_name", job.title}, {"project_id", "0"}, {"profile_id", "0"}, {"task_id", "0"}, {"subtask_id", "0"}, {"bed_type", "auto"},
        {"bed_leveling", job.leveling}, {"flow_cali", job.flow}, {"vibration_cali", job.vibration}, {"layer_inspect", false}, {"timelapse", job.timelapse}, {"use_ams", ams}, {"ams_mapping", map}}}}.dump();
}

enum class Act { Pause, Resume, Stop };
inline std::string act(Act a, int sequence) {
    return nlohmann::json{{"print", {{"command", a == Act::Pause ? "pause" : a == Act::Resume ? "resume" : "stop"}, {"param", ""}, {"sequence_id", std::to_string(sequence)}}}}.dump();
}
/** Whether that makes sense in this state: nothing is sent otherwise. */
inline bool possible(Act a, const std::string& state) {
    return a == Act::Pause ? state == "RUNNING" : a == Act::Resume ? state == "PAUSE" : state == "RUNNING" || state == "PAUSE" || state == "PREPARE" || state == "SLICING";
}

/** What the panel asks for, checked against the printer's last report: a reason it cannot be, or the line to send. The only way to a command.
 *  what: {"act": "start" | "check" | "pause" | "resume" | "stop", ...Job}; "check" gives the reason only; or a control() request. */
struct Order { std::string why, line; };
inline Order order(const nlohmann::json& what, const nlohmann::json& status, int sequence, const std::string& model = "") try {
    const std::string wish = what.at("act");
    if (isControl(wish)) { const Reply c = control(what, status, model, sequence); return {c.why, c.line}; }
    if (wish == "start" || wish == "check") {
        Job j; j.file = what.value("file", ""); j.title = what.value("title", ""); j.plate = what.at("plate"); 
        const auto& nozzles = what.at("nozzles");
        if (nozzles.size() != 1) return {"A print on a printer with several nozzles cannot be started from here yet. Send it, and start it on the printer's screen.", ""};
        j.nozzle = nozzles.at(0);
        j.leveling = what.value("leveling", true); j.flow = what.value("flow", false); j.vibration = what.value("vibration", false); j.timelapse = what.value("timelapse", false);
        for (const auto& f : what.at("feeds")) j.feeds.push_back({f.at("used"), f.at("type"), f.value("tray", -1)});
        if (wish == "check" && j.file.empty()) j.file = "-";                                  // it is sent after the check
        if (std::string why = refuse(j, status); !why.empty()) return {why, ""};
        return {"", wish == "start" ? start(j, sequence) : ""};
    }
    const Act a = wish == "pause" ? Act::Pause : wish == "resume" ? Act::Resume : Act::Stop;
    if (wish != "pause" && wish != "resume" && wish != "stop") return {"Unknown request.", ""};
    if (!possible(a, status.value("state", ""))) return {"The printer is not printing now, or already did that.", ""};
    return {"", act(a, sequence)};
} catch (const nlohmann::json::exception&) { return {"The request is not complete.", ""}; }

} // namespace bambu
