// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/gui_tutorial_engine.hpp"

#include "kr/checkpoint.hpp"
#include "kr/input_sha256.hpp"
#include "kr/schematic_writer.hpp"
#include "strict_json.hpp"

#include <cmath>
#include <fstream>
#include <iomanip>
#include <locale>
#include <sstream>
#include <stdexcept>

namespace kr {
namespace {
namespace fs = std::filesystem;
using Action = GuiTutorialEngine::Action;
using Lesson = GuiTutorialEngine::Lesson;
using tutorial::Probe;
using replay::Role;
constexpr Lesson board_lessons[] = {
    {Action::Place, "Put a 1 kOhm resistor and a 100 nF capacitor on the sheet.", "Place R1 and C1"},
    {Action::Wire, "Connect pins 1 to V and pins 2 to GND. The parts are in parallel.", "Wire both nets"},
    {Action::Erc, "Check all four pins for open connections and driver conflicts.", "Run ERC"},
    {Action::Update, "Transfer the two parts and both nets to the board.", "Update PCB"},
    {Action::Route, "Connect each pair of pads with a 0.4 mm track on F.Cu.", "Route V and GND"},
    {Action::Pour, "Fill the area around the return track with ground copper.", "Pour GND"},
    {Action::Drc, "Check the copper connections and the 0.2 mm clearance.", "Run DRC"},
    {Action::Inspect, "Compare the two component heights in the oblique view.", "Inspect in 3D"},
    {Action::Export, "Write the copper image. Check it against the board.", "Export copper SVG"},
};
constexpr Lesson spice_lessons[] = {
    {Action::Load, "Connect 1 kOhm in series and 100 nF to ground. Probe OUT across C1.", "Load RC filter"},
    {Action::Ac, "Sweep 10 Hz to 100 kHz. Find the -3 dB point at 0.707 V.", "Probe AC cutoff"},
    {Action::Transient, "Apply a 1 V step. Find the time to 0.632 V.", "Probe transient"},
};
constexpr auto sheet = "first.kicad_sch";
constexpr auto pcb = "first.kicad_pcb";
constexpr auto state = "progress.json";

std::string read(const fs::path& path) {
    if (!fs::is_regular_file(fs::symlink_status(path))) return {};
    const auto size = fs::file_size(path);
    if (size > 1024 * 1024) return {};
    std::ifstream in(path, std::ios::binary);
    std::string bytes(static_cast<std::size_t>(size), '\0');
    if (!in.read(bytes.data(), static_cast<std::streamsize>(size)) || in.peek() != EOF || in.bad()) return {};
    return bytes;
}

void publish(const fs::path& path, const std::string& bytes) {
    std::string error;
    if (!write_file_atomic(path, bytes, &error)) throw std::runtime_error(error);
}

std::string schematic(bool wired) {
    SchematicProjectSpec spec;
    spec.project_name = "first";
    spec.register_symbol_library = true;
    auto& root = spec.root_sheet;
    root.file_name = sheet;
    for (bool resistor : {true, false}) {
        auto& part = root.symbols.emplace_back();
        part.lib_id = resistor ? "Device:R" : "Device:C";
        part.reference = resistor ? "R1" : "C1";
        part.value = resistor ? "1k" : "100n";
        part.footprint = "Lesson:Passive";
        part.x_mm = resistor ? 50.8 : 76.2;
        part.y_mm = 50.8;
    }
    if (wired) {
        for (double y : {46.99, 54.61}) {
            root.wires.push_back({50.8, y, 76.2, y, 0, "default", {}});
            auto& label = root.global_labels.emplace_back();
            label.text = y < 50 ? "V" : "GND";
            label.x_mm = 50.8;
            label.y_mm = y;
            label.angle_deg = 180;
        }
    }
    return generate_schematic_project(spec).front().content;
}

const auto& circuit() {
    static const auto netlist = extract_schematic_netlist_memory(sheet, {{sheet, schematic(true)}});
    return netlist;
}

std::string pads(bool connected) {
    std::string text;
    for (bool top : {true, false}) {
        text += top ? " (pad \"1\" smd rect (at 0 -2)" : " (pad \"2\" smd rect (at 0 2)";
        text += " (size 1 1) (layers \"F.Cu\" \"F.Mask\" \"F.Paste\")";
        if (connected) text += top ? " (net 1 \"V\")" : " (net 2 \"GND\")";
        text += ")\n";
    }
    return text;
}

std::string layout(Action phase) {
    std::string text = R"((kicad_pcb (version 20241229) (generator hyperroute)
 (general (thickness 1.6))
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (1 "F.Mask" user) (3 "B.Mask" user)
 (5 "F.SilkS" user) (13 "F.Paste" user) (25 "Edge.Cuts" user) (35 "F.Fab" user))
 (net 0 "") (net 1 "V") (net 2 "GND")
 (gr_rect (start 45 44) (end 65 56) (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts"))
)";
    for (const auto& part : circuit().components) {
        text += " (footprint \"Lesson:Passive\" (layer \"F.Cu\") (at ";
        text += part.reference == "R1" ? "50 50)" : "60 50)";
        text += " (property \"Reference\" \"" + part.reference + "\" (at 0 -4) (layer \"F.SilkS\"))";
        text += " (property \"Value\" \"" + part.value + "\" (at 0 0) (layer \"F.Fab\"))";
        text += " (property \"Description\" \"" + part.description + "\" (at 0 0) (layer \"F.Fab\") (hide yes))";
        text += " (path \"" + part.path + "\") (attr smd)\n" + pads(true) + ")\n";
    }
    if (phase != Action::Update) text += R"( (segment (start 50 48) (end 60 48) (width 0.4) (layer "F.Cu") (net 1))
 (segment (start 50 52) (end 60 52) (width 0.4) (layer "F.Cu") (net 2))
)";
    if (phase == Action::Pour) text += R"( (zone (net 2) (net_name "GND") (layer "F.Cu") (hatch edge 0.5)
 (connect_pads yes (clearance 0.2)) (min_thickness 0.2)
 (fill yes (thermal_gap 0.3) (thermal_bridge_width 0.3))
 (polygon (pts (xy 48 51) (xy 62 51) (xy 62 54) (xy 48 54)))
 (filled_polygon (layer "F.Cu") (pts (xy 48 51) (xy 62 51) (xy 62 54) (xy 48 54))))
)";
    return text + ")\n";
}

// Only the fixed, single-layer lesson uses this rectangular copper model.
replay::Board copper(const std::string& text) {
    auto parsed = read_kicad_pcb(text);
    replay::Board result;
    result.clearance_nm = 200000;
    auto put = [&](std::string id, std::string net, Role role, Box b) {
        replay::Rect rect{std::llround(b.x0 * 1000), std::llround(b.y0 * 1000),
                          std::llround(b.x1 * 1000), std::llround(b.y1 * 1000)};
        result.entities[id] = {id, net, role, rect};
    };
    for (const auto& fp : parsed.footprints)
        for (const auto& pad : fp.pads) {
            const auto lo = pad.position_um - pad.size_um * .5, hi = pad.position_um + pad.size_um * .5;
            put(fp.reference + "." + pad.pad_number, pad.net_name, Role::Pad, {lo.x, lo.y, hi.x, hi.y});
        }
    for (const auto& line : parsed.segments)
        put(line.net_name, line.net_name, Role::Track,
            {line.start_um.x, line.start_um.y - line.width_um / 2, line.end_um.x, line.end_um.y + line.width_um / 2});
    for (const auto& zone : parsed.zones)
        for (const auto& fill : zone.filled_polygons) put("fill", zone.net_name, Role::Pour, fill.bbox_um);
    return result;
}
}  // namespace

GuiTutorialEngine::GuiTutorialEngine(const fs::path& workspace, Track track)
    : track_(track), directory_(workspace / (track == Track::FirstBoard ? "first-board" : "spice")), engine_(track) {
    const auto path = workspace.u8string();
    if (!workspace.is_absolute() || path.starts_with(u8"//") || path.starts_with(u8"\\\\") ||
        fs::is_symlink(workspace) || fs::is_symlink(directory_))
        throw std::invalid_argument("Select a local tutorial folder.");
    fs::create_directories(directory_);
    const auto canonical = fs::canonical(directory_).generic_u8string();
    binding_ = input_sha256(std::string(canonical.begin(), canonical.end()));
    reload();
}

const Lesson* GuiTutorialEngine::lesson() const {
    if (prompt().empty()) return nullptr;
    return track_ == Track::FirstBoard ? &board_lessons[completed()] : &spice_lessons[completed()];
}

std::string GuiTutorialEngine::checkpoint() const {
    return "{\"workspace_sha256\":\"" + binding_ + "\",\"native\":" + (native_ ? "true" : "false") +
           ",\"progress\":" + engine_.state_json() + "}\n";
}

bool GuiTutorialEngine::artifact(const std::string& name, const std::string& bytes, bool restore) {
    const auto path = directory_ / name;
    if (!restore) publish(path, bytes);
    if (read(path) != bytes) return false;
    files_[name] = bytes;
    return true;
}

bool GuiTutorialEngine::evaluate(Action action, bool restore) {
    if (track_ == Track::Spice) {
        if (action == Action::Load) {
            spice_.deck = tutorial::rc_netlist();
            if (!artifact("rc.cir", spice_.deck, restore)) return false;
        } else {
            const auto probe = action == Action::Ac ? Probe::AC : Probe::Transient;
            if (native_) spice_.measure_native(probe);
            else spice_.measure(probe);
            std::ostringstream data;
            data.imbue(std::locale::classic());
            data << std::setprecision(17);
            for (auto [x, y] : spice_.samples(probe)) data << x << ',' << y << '\n';
            if (!artifact(action == Action::Ac ? "ac.csv" : "transient.csv", data.str(), restore)) return false;
        }
        return engine_.advance(spice_);
    }

    switch (action) {
    case Action::Place: {
        if (!artifact("first.kicad_pro", "{}\n", restore) ||
            !artifact("HyperRoute.kicad_sym", companion_symbol_library(), restore) ||
            !artifact("sym-lib-table", R"((sym_lib_table (version 7)
 (lib (name "HyperRoute")(type "KiCad")(uri "${KIPRJMOD}/HyperRoute.kicad_sym")(options "")(descr "")))
)", restore)) return false;
        const auto placed = schematic(false);
        if (!artifact(sheet, placed, restore) && !(restore && artifact(sheet, schematic(true), true))) return false;
        board_.schematic["R1"] = {50800000, 50800000, {{"R1.1", false}, {"R1.2", false}}};
        board_.schematic["C1"] = {76200000, 50800000, {{"C1.1", false}, {"C1.2", false}}};
        break;
    }
    case Action::Wire:
        if (!artifact(sheet, schematic(true), restore)) return false;
        for (const auto& net : circuit().nets) {
            if (net.nodes.size() != 2) return false;
            auto pin = [&](int n) { return net.nodes[n].first + "." + net.nodes[n].second; };
            board_.wires.push_back({pin(0), pin(1), net.name});
        }
        break;
    case Action::Erc:
        if (!board_.run_erc()) return false;
        break;
    case Action::Update: {
        const auto library = directory_ / "Lesson.pretty";
        if (restore && fs::is_symlink(library)) return false;
        if (!restore) fs::create_directories(library);
        if (!artifact("fp-lib-table", R"((fp_lib_table (version 7)
 (lib (name "Lesson")(type "KiCad")(uri "${KIPRJMOD}/Lesson.pretty")(options "")(descr "")))
)", restore) || !artifact("Lesson.pretty/Passive.kicad_mod",
            "(footprint \"Passive\" (version 20241229) (generator hyperroute) (layer \"F.Cu\") (attr smd)\n" +
            pads(false) + ")\n", restore)) return false;
        [[fallthrough]];
    }
    case Action::Route:
    case Action::Pour: {
        const auto expected = layout(action);
        // A later board contains all earlier edits. Replay each prefix separately.
        if (!artifact(pcb, expected, restore) &&
            !(restore && action == Action::Update && artifact(pcb, layout(Action::Route), true)) &&
            !(restore && action != Action::Pour && artifact(pcb, layout(Action::Pour), true))) return false;
        board_.pcb = copper(expected);
        break;
    }
    case Action::Drc:
        if (!board_.run_drc()) return false;
        break;
    case Action::Inspect:
        for (const auto& [ref, part] : board_.schematic) {
            auto rect = board_.pcb.entities.at(ref + ".1").box;
            rect.y1 = board_.pcb.entities.at(ref + ".2").box.y1;
            board_.models[ref] = {rect, ref == "R1" ? 500000 : 1000000};
        }
        view_ = board_.inspect_3d();
        break;
    case Action::Export:
        if (!artifact("copper.svg", board_.copper_svg(), restore)) return false;
        board_.exported_artwork = directory_ / "copper.svg";
        break;
    default: return false;
    }
    return engine_.advance(board_);
}

void GuiTutorialEngine::reload() {
    engine_ = tutorial::Engine(track_);
    board_ = {};
    spice_ = {};
    view_.clear();
    files_.clear();
    native_ = false;
    stale_ = fs::exists(directory_ / state);
    if (!stale_ || fs::is_symlink(directory_) || fs::is_symlink(directory_.parent_path())) return;
    const auto bytes = read(directory_ / state);
    detail::JsonValue doc;
    std::string error;
    if (!detail::StrictJsonParser(bytes).parse(doc, error) ||
        doc.obj_val["workspace_sha256"].str_val != binding_) return;
    const auto& progress = doc.obj_val["progress"].obj_val;
    const auto items = progress.find("completed");
    if (items == progress.end()) return;
    const auto& saved = items->second.arr_val;
    if (saved.empty() || saved.size() > (track_ == Track::FirstBoard ? std::size(board_lessons) : std::size(spice_lessons)))
        return;
    native_ = track_ == Track::Spice && doc.obj_val["native"].bool_val;
    for (const auto& step : saved) {
        const auto hash = step.obj_val.find("sha256");
        if (hash == step.obj_val.end()) return;
        auto candidate = *this;
        try {
            if (!candidate.evaluate(lesson()->action, true)) return;
        } catch (const std::runtime_error&) {
            // A missing simulator can invalidate a saved probe. Keep the verified circuit.
            if (track_ != Track::Spice) throw;
            return;
        }
        if (candidate.engine_.hashes().back() != hash->second.str_val) return;
        *this = std::move(candidate);
    }
    if (checkpoint() == bytes) stale_ = false;
    else {
        engine_ = tutorial::Engine(track_);
        board_ = {};
        spice_ = {};
        view_.clear();
        files_.clear();
        native_ = false;
    }
}

bool GuiTutorialEngine::apply(Action action, bool native) {
    if (!lesson() || lesson()->action != action) return false;
    if (fs::is_symlink(directory_) || fs::is_symlink(directory_.parent_path()) ||
        fs::is_symlink(directory_ / "Lesson.pretty")) return false;
    if (!stale_ && completed() && read(directory_ / state) != checkpoint()) {
        reload();
        return false;
    }
    for (const auto& [name, bytes] : files_) {
        if (read(directory_ / name) != bytes) {
            reload();
            return false;
        }
    }
    auto candidate = *this;
    if (action == Action::Ac) candidate.native_ = native;
    if (!candidate.evaluate(action, false)) return false;
    candidate.stale_ = false;
    publish(directory_ / state, candidate.checkpoint());
    *this = std::move(candidate);
    return true;
}

}  // namespace kr
