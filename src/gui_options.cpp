// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/project_view_only.hpp"
#include "kr/gui_options.hpp"
#include "kr/layer_direction_profile.hpp"
#include "kr/teardrops_parity.hpp"
#include "gui_runner.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <utility>

#include "strict_json.hpp"

namespace fs = std::filesystem;

namespace kr {

namespace {

constexpr int kPresetSchemaVersion = 1;
constexpr double kMaxLengthUm = 1e6;
constexpr double kMaxCount = 1e6;
constexpr double kMaxSeconds = 1e7;

std::string ascii_lower(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char ch : sv) {
        if (ch >= 'A' && ch <= 'Z') out.push_back(static_cast<char>(ch - 'A' + 'a'));
        else out.push_back(static_cast<char>(ch));
    }

    return out;
}

std::string trim_copy(std::string_view sv) {
    std::size_t b = 0;
    while (b < sv.size() && std::isspace(static_cast<unsigned char>(sv[b]))) ++b;
    std::size_t e = sv.size();
    while (e > b && std::isspace(static_cast<unsigned char>(sv[e - 1]))) --e;
    return std::string(sv.substr(b, e - b));
}

std::string lower_ext(std::string_view path) {
    return ascii_lower(gui_path_text(gui_path(std::string(path)).extension()));
}

std::string format_double_clean(double v) {
    if (!std::isfinite(v)) return "0";
    if (std::abs(v) < 1e-12) return "0";
    const double rounded = std::round(v);
    if (std::abs(v - rounded) < 1e-9 && std::abs(rounded) < 1e12) {
        return std::to_string(static_cast<std::int64_t>(rounded));
    }
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::fixed << std::setprecision(6) << v;
    std::string s = o.str();
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    return s;
}

bool parse_double_strict(std::string_view s, double& out) {
    if (s.empty()) return false;
    const auto res = kr::from_chars_double(s.data(), s.data() + s.size(), out);
    return res.ec == std::errc{} && res.ptr == s.data() + s.size() && std::isfinite(out);
}

bool parse_int64_strict(std::string_view s, std::int64_t& out) {
    if (s.empty()) return false;
    const auto res = std::from_chars(s.data(), s.data() + s.size(), out);
    return res.ec == std::errc{} && res.ptr == s.data() + s.size();
}

std::string json_escape(std::string_view sv) {
    std::string out;
    out.reserve(sv.size() + 2);
    out.push_back('"');
    for (unsigned char ch : sv) {
        switch (ch) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b";  break;
            case '\f': out += "\\f";  break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if (ch < 0x20u) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(ch));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(ch));
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

struct SpecBuilder {
    GuiOptionSpec s;

    SpecBuilder(std::string id, std::string flag, std::string label, GuiCategory cat,
                std::string group, GuiOptionType type) {
        s.id = std::move(id);
        s.flag = std::move(flag);
        s.label = std::move(label);
        s.category = cat;
        s.group = std::move(group);
        s.type = type;
    }
    SpecBuilder& alias(std::string a) { s.alias_flag = std::move(a); return *this; }
    SpecBuilder& neg(std::string n) { s.negate_flag = std::move(n); return *this; }
    SpecBuilder& desc(std::string sum, std::string h = {}) {
        s.summary = std::move(sum);
        s.help = h.empty() ? s.summary : std::move(h);
        return *this;
    }
    SpecBuilder& adv() { s.advanced = true; return *this; }
    SpecBuilder& out_path() { s.is_output_path = true; return *this; }
    SpecBuilder& filter(std::string f) { s.file_filter = std::move(f); return *this; }
    SpecBuilder& unit(std::string u) { s.unit = std::move(u); return *this; }
    SpecBuilder& hint(std::string p) { s.placeholder = std::move(p); return *this; }
    SpecBuilder& def_bool(bool b) { s.default_bool = b; return *this; }
    SpecBuilder& def_int(std::int64_t v, double lo, double hi) {
        s.default_int = v;
        s.has_min = true;
        s.has_max = true;
        s.min_val = lo;
        s.max_val = hi;
        return *this;
    }
    SpecBuilder& def_dbl(double v, double lo, double hi, bool excl_min = false) {
        s.default_double = v;
        s.has_min = true;
        s.has_max = true;
        s.min_exclusive = excl_min;
        s.min_val = lo;
        s.max_val = hi;
        return *this;
    }
    SpecBuilder& choices(std::vector<std::string> ch, std::string def = {}) {
        s.choices = std::move(ch);
        s.default_string = std::move(def);
        return *this;
    }
    GuiOptionSpec build() { return std::move(s); }
};

std::vector<GuiOptionSpec> build_catalog() {
    std::vector<GuiOptionSpec> out;
    out.reserve(230);
    auto add = [&](SpecBuilder& b) { out.push_back(b.build()); };

    using C = GuiCategory;
    using T = GuiOptionType;

    // -----------------------------------------------------------------------
    // 1. Quick Start & Inputs
    // -----------------------------------------------------------------------
    add(SpecBuilder("studio_render", "--studio-render", "Render Board", C::QuickStart, "Studio render", T::FilePath)
            .adv().filter("Board (*.kicad_pcb)").desc("Select the board for PNG or EXR output."));
    add(SpecBuilder("camera", "--camera", "Camera", C::QuickStart, "Studio render", T::EnumChoice)
            .adv().choices({"Studio", "Iso", "Top", "Bottom", "HeroMacro"}, "Studio").desc("Select the studio viewpoint."));
    add(SpecBuilder("width", "--width", "Image Width", C::QuickStart, "Studio render", T::Int)
            .adv().def_int(1024, 1, 4096).desc("Width in pixels."));
    add(SpecBuilder("height", "--height", "Image Height", C::QuickStart, "Studio render", T::Int)
            .adv().def_int(700, 1, 4096).desc("Height in pixels."));
    add(SpecBuilder("spp", "--spp", "Samples per Pixel", C::QuickStart, "Studio render", T::Int)
            .adv().def_int(32, 1, 256).desc("Higher sample counts reduce noise."));
    add(SpecBuilder("tone_map", "--tone-map", "Tone Map", C::QuickStart, "Studio render", T::EnumChoice)
            .adv().choices({"agx", "aces"}, "agx").desc("Select the tone map for the image."));
    add(SpecBuilder("stage", "--stage", "Tabletop", C::QuickStart, "Studio render", T::EnumChoice)
            .adv().choices({"mat", "bench", "walnut", "sweep"}, "mat").desc("Select the tabletop for the image."));
    add(SpecBuilder("denoise", "--denoise", "Denoise", C::QuickStart, "Studio render", T::EnumChoice)
            .adv().choices({"off", "local", "oidn"}, "local").desc("Select the noise filter."));
    add(SpecBuilder("png_bits", "--png-bits", "PNG Bits", C::QuickStart, "Studio render", T::EnumChoice)
            .adv().choices({"8", "16"}, "8").desc("Select the number of bits per PNG channel."));
    add(SpecBuilder("mask_color", "--mask-color", "Solder Mask", C::QuickStart, "Studio render", T::EnumChoice)
            .adv().choices({"green", "black", "white", "blue", "red", "purple"}, "green").desc("Select the solder mask for the image."));
    add(SpecBuilder("finish", "--finish", "Surface Finish", C::QuickStart, "Studio render", T::EnumChoice)
            .adv().choices({"ENIG", "HASL", "silver", "OSP"}, "ENIG").desc("Select the surface finish for the image."));
    add(SpecBuilder("lighting", "--lighting", "Lighting", C::QuickStart, "Studio render", T::EnumChoice)
            .adv().choices({"softbox", "rim", "overcast"}, "softbox").desc("Select the lighting for the image."));
    add(SpecBuilder("emblem", "--emblem", "Mat Emblem", C::QuickStart, "Studio render", T::EnumChoice)
            .adv().choices({"off", "on"}, "off").desc("Select the mat emblem for the image."));
    add(SpecBuilder("studio_device", "--studio-device", "Render Device", C::QuickStart, "Studio render", T::EnumChoice)
            .adv().choices({"auto", "cpu"}, "auto").desc("Select the render device for the image."));
    add(SpecBuilder("focal_mm", "--focal-mm", "Focal Length", C::QuickStart, "Studio render", T::Double)
            .adv().def_dbl(65, 35, 105).desc("Focal Length in mm (35..105, default 65)."));
    add(SpecBuilder("f_stop", "--f-stop", "F-Stop", C::QuickStart, "Studio render", T::Double)
            .adv().def_dbl(8, 1.8, 16).desc("F-Stop (1.8..16, default 8)."));
    add(SpecBuilder("orbit_yaw", "--orbit-yaw", "Orbit Yaw", C::QuickStart, "Studio render", T::Double)
            .adv().def_dbl(0, -360, 360).desc("Orbit Yaw in degrees (-360..360, default 0)."));
    add(SpecBuilder("orbit_pitch", "--orbit-pitch", "Orbit Pitch", C::QuickStart, "Studio render", T::Double)
            .adv().def_dbl(0, -180, 180).desc("Orbit Pitch in degrees (-180..180, default 0)."));
    add(SpecBuilder("studio_zoom", "--studio-zoom", "Zoom", C::QuickStart, "Studio render", T::Double)
            .adv().def_dbl(1, 0.25, 12).desc("Zoom after camera fit (0.25..12, default 1)."));
    add(SpecBuilder("pan_x", "--pan-x", "Horizontal Pan", C::QuickStart, "Studio render", T::Double)
            .adv().def_dbl(0, -2, 2).desc("Horizontal Pan in frame widths (-2..2, default 0)."));
    add(SpecBuilder("pan_y", "--pan-y", "Vertical Pan", C::QuickStart, "Studio render", T::Double)
            .adv().def_dbl(0, -2, 2).desc("Vertical Pan in frame heights (-2..2, default 0)."));
    add(SpecBuilder("focus_x", "--focus-x", "Focus X", C::QuickStart, "Studio render", T::Double)
            .adv().def_dbl(-1, 0, 1).desc("Focus X from the left with --focus-y (0..1, default off)."));
    add(SpecBuilder("focus_y", "--focus-y", "Focus Y", C::QuickStart, "Studio render", T::Double)
            .adv().def_dbl(-1, 0, 1).desc("Focus Y from the top with --focus-x (0..1, default off)."));
    add(SpecBuilder("focus_mm", "--focus-mm", "Focus Distance", C::QuickStart, "Studio render", T::Double)
            .adv().def_dbl(0, 0, 1000000).desc("Focus Distance in mm (0..1000000, default 0)."));
    add(SpecBuilder("prompt", "--prompt", "Describe Your Board", C::QuickStart, "Prompt to PCB", T::String)
            .hint("A 40x30 mm board with a 5 V status LED")
            .desc("Generate, place, route and check a KiCad 10 project. Use only with the prompt options."));
    add(SpecBuilder("prompt_out", "--prompt-out", "Project Output", C::QuickStart, "Prompt to PCB", T::DirPath)
            .out_path().desc("Write the generated project and verification report here."));
    add(SpecBuilder("prompt_edit", "--prompt-edit", "Previous Project", C::QuickStart, "Prompt to PCB", T::DirPath)
            .desc("Apply the description as an edit and save a snapshot for undo."));
    add(SpecBuilder("input", "--input", "Primary Board / DSN Input", C::QuickStart, "Board Inputs & Outputs", T::FilePath)
            .filter("Specctra DSN (*.dsn);;PCB (*.kicad_pcb;*.hr);;Other boards (*.PcbDoc;*.PrjPcb;*.brd);;Gerber Job (*.gbrjob)")
            .hint("board.dsn or board.kicad_pcb")
            .desc("Specctra DSN to route, or native board for pair inspection, tuning, swaps, or preflight.",
                  "Primary input file: .dsn for routing, .kicad_pcb for pair/channel inspection, tuning, pin swaps, "
                  "preflight, current inference, or cross-format inspection (.PcbDoc, .PrjPcb, .brd, .gbrjob)."));
    add(SpecBuilder("srj_in", "--srj-in", "Simple Route JSON Input", C::QuickStart, "Board Inputs & Outputs", T::FilePath)
            .filter("Simple Route JSON (*.json;*.srj)").desc("Read a routing problem with explicit rules and layers."));
    add(SpecBuilder("srj_out", "--srj-out", "Simple Route JSON Output", C::QuickStart, "Board Inputs & Outputs", T::FilePath)
            .out_path().filter("Simple Route JSON (*.json;*.srj)").desc("Save the complete route in the source frame."));
    add(SpecBuilder("output", "--output", "Session / Board Output", C::QuickStart, "Board Inputs & Outputs", T::FilePath)
            .out_path()
            .filter("Specctra Session (*.ses);;PCB (*.kicad_pcb;*.hr);;Image (*.png;*.exr)")
            .hint("board.ses or tuned.kicad_pcb")
            .desc("Output .ses session file for routing, or new .kicad_pcb for tuning, swaps, or length matching."));
    add(SpecBuilder("pcb_in", "--pcb-in", "Native PCB Input", C::QuickStart, "Board Inputs & Outputs", T::FilePath)
            .filter("PCB (*.kicad_pcb;*.hr)")
            .hint("board.kicad_pcb")
            .desc("Native .hr or .kicad_pcb for stackup weights, lossless write-back, placement, audits, or DC cases."));
    add(SpecBuilder("copper_layers", "--copper-layers", "Copper Layers", C::QuickStart, "Board conversion", T::Int)
            .def_int(2, 2.0, 32.0)
            .desc("Use an approved even layer count. Write the changed board to a new --pcb-out file."));
    add(SpecBuilder("try_layers", "--try-layers", "Test Layer Counts", C::QuickStart, "Board conversion", T::String)
            .hint("2,4,6").desc("Route copies with the approved layer counts. Stop at the first verified pass."));
    add(SpecBuilder("layer_profiles", "--layer-profiles", "Layer Profile Directory", C::QuickStart, "Board conversion", T::String)
            .desc("Read the approved stack files for --copper-layers or --try-layers from this directory."));
    add(SpecBuilder("save_hr", "--save-hr", "Save as .hr", C::QuickStart, "Board conversion", T::FilePath)
            .out_path().filter("HyperRoute (*.hr)").hint("board.hr")
            .desc("Convert --pcb-in to a HyperRoute board without routing."));
    add(SpecBuilder("circuit_json_in", "--circuit-json-in", "Import Circuit JSON", C::QuickStart, "Board conversion", T::FilePath)
            .filter("Circuit JSON (*.json)").hint("circuit.json")
            .desc("Select --pcb-out for the KiCad board. Check --report or standard output for losses."));
    add(SpecBuilder("circuit_json_out", "--circuit-json-out", "Export Circuit JSON", C::QuickStart, "Board conversion", T::FilePath)
            .out_path().filter("Circuit JSON (*.json)").hint("circuit.json")
            .desc("Select --pcb-in for the KiCad board. Check --report or standard output for losses."));
    add(SpecBuilder("export_hyp", "--export-hyp", "Export to HyperLynx", C::QuickStart, "Board conversion", T::FilePath)
            .out_path().filter("HyperLynx (*.hyp)").hint("board.hyp")
            .desc("Export a checked .hyp file from a routed --pcb-in board without routing."));
    add(SpecBuilder("export_kicad", "--export-kicad", "Export to KiCad", C::QuickStart, "Board conversion", T::FilePath)
            .out_path().filter("KiCad PCB (*.kicad_pcb)").hint("board.kicad_pcb")
            .desc("Export a HyperRoute board from --pcb-in without routing."));
    add(SpecBuilder("view_only", "--view-only", "View Only (CLI run)", C::QuickStart, "Board inspection", T::BoolFlag)
            .desc("Permit only read-only inspection on standard output."));
    add(SpecBuilder("inspect_hr", "--inspect-hr", "Verify .hr", C::QuickStart, "Board conversion", T::FilePath)
            .filter("HyperRoute (*.hr)").hint("board.hr")
            .desc("Check all sections and report the board counts as JSON. Use alone."));
    add(SpecBuilder("pcb_out", "--pcb-out", "Native PCB Output", C::QuickStart, "Board Inputs & Outputs", T::FilePath)
            .out_path()
            .filter("PCB (*.kicad_pcb;*.hr)")
            .hint("routed.kicad_pcb")
            .desc("Write a native board from --pcb-in or a KiCad board from --circuit-json-in."));
    add(SpecBuilder("report", "--report", "JSON Summary Report", C::QuickStart, "Board Inputs & Outputs", T::FilePath)
            .out_path()
            .filter("JSON Report (*.json)")
            .hint("route.json")
            .desc("Write structured JSON telemetry, route metrics, or native command results to FILE."));

    add(SpecBuilder("autoroute", "--autoroute", "Multi-Stage Autoroute Plan", C::QuickStart, "Workflow Orchestration", T::BoolFlag)
            .desc("Run the deterministic multi-stage RoutingPlan pipeline with improvement gates and rollback."));
    add(SpecBuilder("plan", "--plan", "Load Routing Plan JSON", C::QuickStart, "Workflow Orchestration", T::FilePath)
            .filter("Routing Plan JSON (*.json)")
            .hint("plan.json")
            .desc("Load and strictly validate a versioned JSON routing plan and run it via the orchestrator."));
    add(SpecBuilder("save_plan", "--save-plan", "Save Routing Plan JSON", C::QuickStart, "Workflow Orchestration", T::FilePath)
            .adv().out_path().filter("Routing Plan JSON (*.json)").hint("plan.json")
            .desc("Atomically export the active versioned routing plan JSON (works standalone without --input)."));
    add(SpecBuilder("plan_report", "--plan-report", "Plan Execution Report", C::QuickStart, "Workflow Orchestration", T::FilePath)
            .adv().out_path().filter("JSON Report (*.json)").hint("stages.json")
            .desc("Write deterministic multi-stage plan execution JSON report (requires --autoroute or --plan)."));

    add(SpecBuilder("verbose", "--verbose", "Verbose Console Output", C::QuickStart, "Run Control & Diagnostics", T::BoolFlag)
            .alias("-v")
            .desc("Emit detailed routing progress and per-phase summary messages on stderr."));
    add(SpecBuilder("progress", "--progress", "JSON Progress Stream", C::QuickStart, "Run Control & Diagnostics", T::BoolFlag)
            .desc("Emit machine-readable JSON progress lines on stderr at each pass and stage."));
    add(SpecBuilder("require_complete", "--require-complete", "Require a Complete Route", C::QuickStart, "Run Control & Diagnostics", T::BoolFlag)
            .desc("Save the session and board only if all required pads connect and the checks pass."));
    add(SpecBuilder("estimate", "--estimate", "Pre-Run Resource Estimate", C::QuickStart, "Run Control & Diagnostics", T::BoolFlag)
            .desc("Estimate grid size, peak memory and reference PC time range without routing."));
    add(SpecBuilder("checkpoint", "--checkpoint", "Save Best-So-Far Checkpoints", C::QuickStart, "Run Control & Diagnostics", T::BoolFlag)
            .desc("Atomically write the best session so far to --output whenever a pass improves the score."));
    add(SpecBuilder("initial_session", "--initial-session", "Resume Initial Session", C::QuickStart, "Run Control & Diagnostics", T::FilePath)
            .adv().filter("Specctra Session (*.ses)").hint("best.ses")
            .desc("Load wires and vias from an existing .ses file as starting copper to resume routing."));
    add(SpecBuilder("resume", "--resume", "Resume Native Plan Checkpoint", C::QuickStart, "Run Control & Diagnostics", T::FilePath)
            .adv().filter("Checkpoint JSON (*.json)").hint("out.kicad_pcb.checkpoint.json")
            .desc("Resume a native routing plan from a verified stage-boundary checkpoint file."));
    add(SpecBuilder("cancel_file", "--cancel-file", "Cancel Sentinel File", C::QuickStart, "Run Control & Diagnostics", T::FilePath)
            .adv().hint("stop.flag")
            .desc("Stop routing gracefully (keeping best copper) as soon as this file path exists."));
    add(SpecBuilder("watchdog_s", "--watchdog-s", "Stage Watchdog Interval", C::QuickStart, "Run Control & Diagnostics", T::Double)
            .adv().unit("s").def_dbl(30.0, 0.0, kMaxSeconds)
            .desc("Emit progress messages when a routing stage runs longer than N seconds (0 = off)."));

    add(SpecBuilder("doctor", "--doctor", "Environment Doctor Check", C::QuickStart, "Standalone Utilities", T::EnumChoice)
            .choices({"", "text", "json"}, "")
            .desc("Inspect local CPU, SIMD, memory, and KiCad installation and exit (standalone mode)."));
    add(SpecBuilder("board_facts", "--board-facts", "Board Facts Git Summary", C::QuickStart, "Standalone Utilities", T::FilePath)
            .adv().filter("PCB (*.kicad_pcb;*.hr)").hint("board.kicad_pcb")
            .desc("Print a deterministic text summary of a KiCad board for Git diffing (standalone mode)."));
    add(SpecBuilder("job_file", "--job-file", "Job Request", C::QuickStart, "Standalone Utilities", T::FilePath)
            .adv().filter("Job JSON (*.json)")
            .desc("Run one kr.job.v1 request. Use this option alone."));
    add(SpecBuilder("ai_npus", "--ai-npus", "Discover Local AI NPUs", C::QuickStart, "Standalone Utilities", T::BoolFlag)
            .adv()
            .desc("Discover local AMD XDNA and Intel Core Ultra NPUs and print JSON status."));
    add(SpecBuilder("version", "--version", "Print CLI Version", C::QuickStart, "Standalone Utilities", T::BoolFlag)
            .adv()
            .desc("Print the HyperRoute version string and exit."));
    add(SpecBuilder("help", "--help", "Print CLI Usage Text", C::QuickStart, "Standalone Utilities", T::BoolFlag)
            .adv().alias("-h")
            .desc("Print full command-line usage documentation and exit."));

    // -----------------------------------------------------------------------
    // 2. Routing & Search
    // -----------------------------------------------------------------------
    add(SpecBuilder("grid_um", "--grid-um", "Routing Grid Pitch", C::RoutingSearch, "Grid & Clearances", T::Double)
            .unit("um").def_dbl(0.0, 0.0, kMaxLengthUm)
            .desc("Routing grid pitch in micrometres (0 = automatic from track/clearance and pad pitch)."));
    add(SpecBuilder("edge_clearance_um", "--edge-clearance-um", "Copper to Board Edge", C::RoutingSearch, "Grid & Clearances", T::Double)
            .unit("um").def_dbl(500.0, 0.0, kMaxLengthUm)
            .desc("Minimum clearance from copper to board outline edge in micrometres."));
    add(SpecBuilder("min_clearance_um", "--min-clearance-um", "Board Minimum Clearance", C::RoutingSearch, "Grid & Clearances", T::Double)
            .unit("um").def_dbl(0.0, 0.0, kMaxLengthUm)
            .desc("Board-wide minimum copper clearance floor in micrometres."));
    add(SpecBuilder("clamp_net_class_min", "--clamp-net-class-min", "Apply Board Minimums", C::RoutingSearch, "Grid & Clearances", T::BoolFlag)
            .desc("Increase low net class values to the board minimums for clearance, track width, via diameter and via drill."));
    add(SpecBuilder("hole_clearance_um", "--hole-clearance-um", "Hole to Copper Clearance", C::RoutingSearch, "Grid & Clearances", T::Double)
            .adv().unit("um").def_dbl(250.0, 0.0, kMaxLengthUm)
            .desc("Minimum clearance from via/pad drills to foreign copper in micrometres."));
    add(SpecBuilder("hole_to_hole_um", "--hole-to-hole-um", "Hole to Hole Clearance", C::RoutingSearch, "Grid & Clearances", T::Double)
            .adv().unit("um").def_dbl(250.0, 0.0, kMaxLengthUm)
            .desc("Minimum drill-to-drill spacing between vias and holes in micrometres."));
    add(SpecBuilder("clearance_margin_um", "--clearance-margin-um", "Static Clearance Margin", C::RoutingSearch, "Grid & Clearances", T::Double)
            .adv().unit("um").def_dbl(10.0, 0.0, kMaxLengthUm)
            .desc("Safety margin added against pads, keepouts, pours, existing copper, edges, and holes."));
    add(SpecBuilder("routed_margin_um", "--routed-margin-um", "Routed Copper Margin", C::RoutingSearch, "Grid & Clearances", T::Double)
            .adv().unit("um").def_dbl(1.0, 0.0, kMaxLengthUm)
            .desc("Safety margin between newly routed tracks and vias of different nets (capped at static margin)."));
    add(SpecBuilder("neckdown_um", "--neckdown-um", "Pad Neckdown Radius", C::RoutingSearch, "Grid & Clearances", T::Double)
            .unit("um").def_dbl(1000.0, 0.0, kMaxLengthUm)
            .desc("Allow wide nets to narrow to minimum class width within N um of unreachable pads (0 = off)."));

    add(SpecBuilder("wide_batch", "--wide-batch", "Wide-Batch Jacobi Routing", C::RoutingSearch, "Negotiation Engine", T::BoolFlag)
            .neg("--no-wide-batch").def_bool(true)
            .desc("True Jacobi wide-batch CPU routing (default on; disabling restores 40-pass sequential mode)."));
    add(SpecBuilder("max_iterations", "--max-iterations", "Max Negotiation Passes", C::RoutingSearch, "Negotiation Engine", T::Int)
            .def_int(20, 1.0, kMaxCount)
            .desc("Maximum negotiated congestion passes (default 20 with wide-batch, 40 without)."));
    add(SpecBuilder("stall_iterations", "--stall-iterations", "Stall Stop Passes", C::RoutingSearch, "Negotiation Engine", T::Int)
            .adv().def_int(6, 0.0, kMaxCount)
            .desc("Stop negotiating after N passes without fewer conflicts and enter endgame (0 = never)."));
    add(SpecBuilder("via_cost", "--via-cost", "Via Cost Weight", C::RoutingSearch, "Negotiation Engine", T::Double)
            .def_dbl(0.0, 0.0, kMaxLengthUm)
            .desc("Via traversal cost in grid steps (0 = automatic)."));
    add(SpecBuilder("time_limit_s", "--time-limit-s", "Negotiation Time Limit", C::RoutingSearch, "Negotiation Engine", T::Double)
            .unit("s").def_dbl(0.0, 0.0, kMaxSeconds)
            .desc("Stop negotiation after N seconds (0 = unlimited for deterministic runs)."));
    add(SpecBuilder("layer_direction_cost", "--layer-direction-cost", "Wrong-Way Layer Penalty", C::RoutingSearch, "Negotiation Engine", T::Double)
            .adv().def_dbl(0.0, 0.0, 10.0)
            .desc("Extra cost multiplier for routing against a layer's preferred H/V direction."));
    add(SpecBuilder("global_route", "--global-route", "Coarse Global Router", C::RoutingSearch, "Negotiation Engine", T::BoolFlag)
            .neg("--no-global-route").def_bool(false)
            .desc("Plan congestion-aware coarse corridors before detailed A* negotiation."));

    add(SpecBuilder("escape_planner", "--escape-planner", "Fine-Pitch Escape Planner", C::RoutingSearch, "Fanout & Vias", T::BoolFlag)
            .neg("--no-escape-planner").def_bool(true)
            .desc("Reserve alternating outward/inward stubs and vias on fine-pitch parts before routing."));
    add(SpecBuilder("gpu_escape_macros", "--gpu-escape-macros", "BGA Escape Guides", C::RoutingSearch, "Fanout & Vias", T::BoolFlag)
            .adv().def_bool(false)
            .desc("Use CPU-checked BGA paths and layers on the first pass. Requires the escape planner. HIP is optional."));
    add(SpecBuilder("escape_lanes", "--escape-lanes", "Directional BGA Escape Lanes", C::RoutingSearch, "Fanout & Vias", T::BoolFlag)
            .neg("--no-escape-lanes").def_bool(false)
            .desc("Plan directional escape lanes and ordered bus fan-outs for regular BGA arrays and connectors."));
    add(SpecBuilder("qfn_escape", "--qfn-escape", "QFN Under-Pad Escape", C::RoutingSearch, "Fanout & Vias", T::BoolFlag)
            .adv()
            .desc("Enable QFN under-pad and paired-channel escape fan-out parity."));
    add(SpecBuilder("allow_partial_vias", "--allow-partial-vias", "Allow Blind/Buried/Micro Vias", C::RoutingSearch, "Fanout & Vias", T::BoolFlag)
            .desc("Enable span-aware blind, buried, microvia, and via-in-pad routing when padstacks allow."));
    add(SpecBuilder("via_span", "--via-span", "Via Span Rules", C::RoutingSearch, "Fanout & Vias", T::RepeatableList)
            .adv().hint("F.Cu:In1.Cu:micro:250:125")
            .desc("Add FROM:TO:KIND[:DIAM_UM:DRILL_UM] span rules (through, blind, buried, micro; implies --allow-partial-vias)."));

    add(SpecBuilder("incremental", "--incremental", "Incremental Existing Copper", C::RoutingSearch, "Incremental Scope & Protection", T::TriStateFlag)
            .neg("--no-incremental")
            .desc("Auto uses existing DSN copper when present; On joins existing copper; Off routes all connections fresh."));
    add(SpecBuilder("only_nets", "--only-nets", "Route Only Nets", C::RoutingSearch, "Incremental Scope & Protection", T::RepeatableList)
            .hint("CLK,SDA or @nets.txt")
            .desc("Restrict routing to listed nets (comma-separated, repeatable, or @FILE)."));
    add(SpecBuilder("only_parts", "--only-parts", "Route Only Parts", C::RoutingSearch, "Incremental Scope & Protection", T::RepeatableList)
            .hint("U1,J1 or @parts.txt")
            .desc("Route only nets attached to pads of listed component references (comma-separated or @FILE)."));
    add(SpecBuilder("reroute_nets", "--reroute-nets", "Reroute Selected Nets", C::RoutingSearch, "Incremental Scope & Protection", T::RepeatableList)
            .hint("NET_A,NET_B or @nets.txt")
            .desc("Remove existing copper on listed nets and route them fresh."));
    add(SpecBuilder("reroute_box", "--reroute-box", "Reroute Box Region", C::RoutingSearch, "Incremental Scope & Protection", T::String)
            .adv().hint("DPA_P@1000,2000,9000,8000")
            .desc("Reroute one net by removing unlocked copper strictly inside NET@X0,Y0,X1,Y1 (DSN um)."));
    add(SpecBuilder("preroute", "--preroute", "Lock Preroute JSON", C::RoutingSearch, "Incremental Scope & Protection", T::FilePath)
            .adv().filter("Preroute JSON (*.json)").hint("hand.json")
            .desc("Verify and lock manual tracks and vias from a version 1 JSON file before routing."));
    add(SpecBuilder("drop_dangling", "--drop-dangling", "Drop Dangling Existing Copper", C::RoutingSearch, "Incremental Scope & Protection", T::BoolFlag)
            .desc("Prune existing copper on selected nets that no longer connects to any pad."));
    add(SpecBuilder("skip_net", "--skip-net", "Skip Routing Nets", C::RoutingSearch, "Incremental Scope & Protection", T::RepeatableList)
            .hint("GND")
            .desc("Exclude specific nets from trace routing (e.g. nets connected by copper pours)."));
    add(SpecBuilder("protect_nets", "--protect-nets", "Protect Net Copper", C::RoutingSearch, "Incremental Scope & Protection", T::RepeatableList)
            .adv().hint("USB* or @protected.txt")
            .desc("Protect matching nets from routing, removal, and plane assignment."));
    add(SpecBuilder("normalize_existing", "--normalize-existing", "Normalize Existing Copper", C::RoutingSearch, "Incremental Scope & Protection", T::BoolFlag)
            .adv()
            .desc("With --pcb-in, align wire ends and split T-junctions on existing copper before routing."));
    add(SpecBuilder("edge_pad_windows", "--edge-pad-windows", "Edge Pad Access Windows", C::RoutingSearch, "Incremental Scope & Protection", T::BoolFlag)
            .adv()
            .desc("Permit local track access to board-edge pads on their own net and layer."));
    add(SpecBuilder("without_parts", "--without-parts", "What-If Exclude Parts", C::RoutingSearch, "Incremental Scope & Protection", T::RepeatableList)
            .adv().hint("U3,R7 or @parts.txt")
            .desc("Compare routes with and without these parts (JSON comparison output only, no session written)."));
    add(SpecBuilder("without_dnp", "--without-dnp", "What-If Exclude DNP Parts", C::RoutingSearch, "Incremental Scope & Protection", T::BoolFlag)
            .adv()
            .desc("Also omit DNP footprints from --pcb-in during a what-if route comparison."));

    add(SpecBuilder("strict_sizes", "--strict-sizes", "Enforce Strict Sizes", C::RoutingSearch, "Design Rules & Escalation", T::BoolFlag)
            .desc("Explicitly forbid fab-floor escalation and enforce board/DRU sizes (conflicts with --fab-tier)."));
    add(SpecBuilder("fab_tier", "--fab-tier", "Disclosed Fab Tier Escalation", C::RoutingSearch, "Design Rules & Escalation", T::EnumChoice)
            .choices({"", "standard", "advanced", "hdi"}, "")
            .desc("Try smaller disclosed fabrication sizes on incomplete nets (conflicts with --strict-sizes)."));
    add(SpecBuilder("stop_on_ignored_rule", "--stop-on-ignored-rule", "Stop On Ignored DRU Rule", C::RoutingSearch, "Design Rules & Escalation", T::BoolFlag)
            .adv()
            .desc("With --pcb-in, stop before the job when a custom .kicad_dru rule is not applied in full."));
    add(SpecBuilder("class_width_um", "--class-width-um", "Net-Class Width Floors", C::RoutingSearch, "Design Rules & Escalation", T::RepeatableList)
            .unit("um").hint("POWER=400")
            .desc("Enforce minimum track width CLASS=UM across matching net classes (wildcards * and ? allowed)."));
    add(SpecBuilder("class_clearance_um", "--class-clearance-um", "Net-Class Clearance Floors", C::RoutingSearch, "Design Rules & Escalation", T::RepeatableList)
            .unit("um").hint("HV=500")
            .desc("Enforce minimum clearance CLASS=UM across matching net classes."));
    add(SpecBuilder("net_width_um", "--net-width-um", "Per-Net Width Floors", C::RoutingSearch, "Design Rules & Escalation", T::RepeatableList)
            .unit("um").hint("+5V=500")
            .desc("Enforce minimum track width NET=UM on individual nets."));
    add(SpecBuilder("net_clearance_um", "--net-clearance-um", "Per-Net Clearance Floors", C::RoutingSearch, "Design Rules & Escalation", T::RepeatableList)
            .unit("um").hint("SW=300")
            .desc("Enforce minimum clearance NET=UM on individual nets."));
    add(SpecBuilder("widen_kept", "--widen-kept", "Widen Kept Segments", C::RoutingSearch, "Design Rules & Escalation", T::RepeatableList)
            .adv().unit("um").hint("+5V=600")
            .desc("Widen kept and routed segments on NET up to UM without moving endpoints."));
    add(SpecBuilder("layer_dir", "--layer-dir", "Preferred Layer Directions", C::RoutingSearch, "Negotiation Engine", T::RepeatableList)
            .hint("F.Cu=H")
            .desc("Set H, V, 45, 135 or ANY for each physical copper layer."));
    add(SpecBuilder("router_profile", "--router-profile", "Project Router Profile", C::RoutingSearch, "Negotiation Engine", T::FilePath)
            .filter("Router Profile JSON (*.json)").hint("board.router.json")
            .desc("Load via weights, off-axis costs, layer avoidance and directions."));
    add(SpecBuilder("layer_cost", "--layer-cost", "Per-Layer Cost Multipliers", C::RoutingSearch, "Design Rules & Escalation", T::RepeatableList)
            .adv().hint("In1.Cu:4.0")
            .desc("Scale planar routing cost on a copper layer using LAYER:MULT (finite MULT > 0)."));
    add(SpecBuilder("pour_layer_cost", "--pour-layer-cost", "Penalize Poured Inner Layers", C::RoutingSearch, "Design Rules & Escalation", T::BoolFlag)
            .adv()
            .desc("Set track cost multiplier to 3 on inner layers with >= 80% copper pour coverage."));
    add(SpecBuilder("net_layers", "--net-layers", "Allowed Layers Per Net/Class", C::RoutingSearch, "Design Rules & Escalation", T::RepeatableList)
            .adv().hint("CLK*:F.Cu,B.Cu or class:RF:F.Cu")
            .desc("Restrict matching nets or classes to listed copper layers (PATTERN:L1,L2,...)."));
    add(SpecBuilder("keep_away", "--keep-away", "Pairwise Keep-Away Rules", C::RoutingSearch, "Design Rules & Escalation", T::RepeatableList)
            .adv().hint("class:HV:class:LV:1.5")
            .desc("Symmetric pairwise clearance rule GROUPA:GROUPB:MM[:SOFT_MM:PENALTY]."));
    add(SpecBuilder("no_neckdown_classes", "--no-neckdown-classes", "Forbid Neckdown Classes", C::RoutingSearch, "Design Rules & Escalation", T::RepeatableList)
            .adv().hint("RF*,HV")
            .desc("Comma-separated net-class patterns forbidden from track neckdown narrowing."));

    add(SpecBuilder("repair_rounds", "--repair-rounds", "Rip-Up Repair Rounds", C::RoutingSearch, "Repair, Recovery & Cleanup", T::Int)
            .adv().def_int(3, 0.0, kMaxCount)
            .desc("Post-endgame rip-up repair passes pushing blocking nets aside (0 = off)."));
    add(SpecBuilder("repair_bar_locked", "--repair-bar-locked", "Bar Locked Nets In Repair", C::RoutingSearch, "Repair, Recovery & Cleanup", T::BoolFlag)
            .adv()
            .desc("Keep repair searches from crossing nets already relocated in the same repair step."));
    add(SpecBuilder("local_blocker_repair", "--local-blocker-repair", "Local Blocker Repair", C::RoutingSearch, "Repair, Recovery & Cleanup", T::RepeatableList)
            .adv().hint("U3-B15=ECP5_VREF")
            .desc("Give one PAD=NET pair for each blocker. The router must connect all affected nets."));
    add(SpecBuilder("conflict_repair", "--conflict-repair", "Joint SAT Conflict Repair", C::RoutingSearch, "Repair, Recovery & Cleanup", T::BoolFlag)
            .desc("Run joint multi-net conflict-zone repair on 5 to 20 nets after cleanup."));
    add(SpecBuilder("post_smooth_recovery", "--post-smooth-recovery", "Recover Clear Paths", C::RoutingSearch, "Repair, Recovery & Cleanup", T::BoolFlag)
            .adv().def_bool(false)
            .desc("Try direct paths and local routes to open pads after pull-tight."));
    add(SpecBuilder("gnd_conegotiate", "--gnd-conegotiate", "Reroute Bottom-Layer GND", C::RoutingSearch, "Repair, Recovery & Cleanup", T::BoolFlag)
            .adv().def_bool(false)
            .desc("Move local GND copper to connect open pads. Keep all GND connections."));
    add(SpecBuilder("relax_rescue", "--relax-rescue", "Rescue Open Connections", C::RoutingSearch, "Repair, Recovery & Cleanup", T::BoolFlag)
            .adv().def_bool(false)
            .desc("Try open connections at 60% and 80% clearance. Check the original rules before acceptance."));
    add(SpecBuilder("legalize_subdivide_um", "--legalize-subdivide-um", "Rescue Span Length", C::RoutingSearch, "Repair, Recovery & Cleanup", T::Int)
            .adv().unit("um").def_int(0, 0.0, kMaxLengthUm)
            .desc("Split tracks near a clearance conflict during rescue. Set zero to keep each span intact."));
    add(SpecBuilder("core_grow", "--core-grow", "Grow UNSAT Core Windows", C::RoutingSearch, "Repair, Recovery & Cleanup", T::BoolFlag)
            .adv()
            .desc("Double the window of each bounded UNSAT core until a verified route exists, the window limit is reached, or the bare board has no path."));
    add(SpecBuilder("no_cleanup", "--no-cleanup", "Skip Cleanup & Pull-Tight", C::RoutingSearch, "Repair, Recovery & Cleanup", T::BoolFlag)
            .adv()
            .desc("Skip post-route via reduction and octilinear pull-tight straightening."));
    add(SpecBuilder("route_tidy", "--route-tidy", "Tidy Pad Entries", C::RoutingSearch, "Repair, Recovery & Cleanup", T::BoolFlag)
            .desc("Straighten pad entries after routing with exact clearance and protected-copper guards."));
    add(SpecBuilder("c10_pad_recovery", "--c10-pad-recovery", "Off-Grid Pad Recovery", C::RoutingSearch, "Repair, Recovery & Cleanup", T::BoolFlag)
            .adv()
            .desc("Attempt off-grid local pad access and legal vias after cleanup without removing copper."));
    add(SpecBuilder("detour_retry", "--detour-retry", "Retry Detoured Routes", C::RoutingSearch, "Repair, Recovery & Cleanup", T::BoolFlag)
            .adv()
            .desc("Retry flagged high-detour or high-via connections after verification."));
    add(SpecBuilder("detour_ratio", "--detour-ratio", "Detour Length Ratio Limit", C::RoutingSearch, "Repair, Recovery & Cleanup", T::Double)
            .adv().def_dbl(3.0, 0.0, kMaxCount)
            .desc("Flag connections whose routed length divided by airline distance exceeds N."));
    add(SpecBuilder("detour_vias", "--detour-vias", "Detour Via Count Limit", C::RoutingSearch, "Repair, Recovery & Cleanup", T::Int)
            .adv().def_int(2, 0.0, kMaxCount)
            .desc("Flag connections using more than N vias for detour retry."));
    add(SpecBuilder("prune_unroutable", "--prune-unroutable", "Prune Proven Unroutable Pads", C::RoutingSearch, "Repair, Recovery & Cleanup", T::BoolFlag)
            .adv()
            .desc("Probe failing nets on static obstacles after 2 passes and cap rip-up cascades."));
    add(SpecBuilder("pass_rollback", "--pass-rollback", "Rollback Exploding Passes", C::RoutingSearch, "Repair, Recovery & Cleanup", T::BoolFlag)
            .neg("--no-pass-rollback").def_bool(true).adv()
            .desc("Track the best negotiation pass, roll back exploding passes while keeping history, and settle the best snapshot at endgame (default on)."));
    add(SpecBuilder("preview_conflicts", "--preview-conflicts", "Preview Conflicts on Net", C::RoutingSearch, "Repair, Recovery & Cleanup", T::String)
            .adv().hint("NET")
            .desc("Show a read-only path for one open connection in the JSON report. Never writes the path to copper."));
    add(SpecBuilder("ai_guide", "--ai-guide", "AI-Guided Net Ordering", C::RoutingSearch, "Repair, Recovery & Cleanup", T::BoolFlag)
            .adv()
            .desc("Blend short-net order with local fanout demand and report ai_guidance in --report."));
    add(SpecBuilder("ai_guide_alpha", "--ai-guide-alpha", "AI Guidance Blend Weight", C::RoutingSearch, "Repair, Recovery & Cleanup", T::Double)
            .adv().def_dbl(0.35, 0.0, 1.0)
            .desc("Set the --ai-guide blend weight in 0..1 (default 0.35 when --ai-guide is enabled)."));
    add(SpecBuilder("diagnose_opens", "--diagnose-opens", "Diagnose Open Connections", C::RoutingSearch, "Repair, Recovery & Cleanup", T::BoolFlag)
            .adv()
            .desc("Test copper removal on copies. Report verified repairs and their depth upper bounds."));
    add(SpecBuilder("explain_unrouted", "--explain-unrouted", "Explain Unrouted Pads", C::RoutingSearch, "Repair, Recovery & Cleanup", T::BoolFlag)
            .desc("Report blockers, congestion, and minimal UNSAT cores for every pad left unrouted."));

    // -----------------------------------------------------------------------
    // 3. Diff Pairs, Buses & Length Matching
    // -----------------------------------------------------------------------
    add(SpecBuilder("diff_staggered_crossover", "--diff-staggered-crossover", "Staggered Via Crossover",
                    C::DiffPairsLength, "Differential Pairs & Channels", T::BoolFlag)
            .desc("Allow a joint diff_pairs plan stage to cross a mirrored pair. Keep the pin assignments."));
    add(SpecBuilder("list_diff_pairs", "--list-diff-pairs", "List Differential Pairs", C::DiffPairsLength, "Differential Pairs & Channels", T::FilePath)
            .desc("List the nets, explicit pairs and name matches on a native KiCad board."));
    add(SpecBuilder("inspect_diff_pair", "--inspect-diff-pair", "Inspect Differential Pair", C::DiffPairsLength, "Differential Pairs & Channels", T::String)
            .hint("USB_D")
            .desc("Read-only inspection of one declared differential pair on --input .kicad_pcb."));
    add(SpecBuilder("tune_diff_pair", "--tune-diff-pair", "Tune Differential Pair Skew", C::DiffPairsLength, "Differential Pairs & Channels", T::String)
            .hint("USB_D")
            .desc("Adjust intra-pair skew on a native .kicad_pcb (use --output to save tuned board)."));
    add(SpecBuilder("inspect_channel", "--inspect-channel", "Inspect Multi-Span Channel", C::DiffPairsLength, "Differential Pairs & Channels", T::String)
            .hint("all or channel.json")
            .desc("Read-only inspection of multi-span differential channels on --input .kicad_pcb."));

    add(SpecBuilder("match_lengths", "--match-lengths", "Length Matching Target PCB", C::DiffPairsLength, "Length & Delay Matching", T::FilePath)
            .filter("PCB (*.kicad_pcb;*.hr)").hint("board.kicad_pcb")
            .desc("Run single-ended and bus/group length matching on a native .kicad_pcb."));
    add(SpecBuilder("time_matching", "--time-matching", "Propagation Delay Matching", C::DiffPairsLength, "Length & Delay Matching", T::BoolFlag)
            .desc("Match propagation delay in picoseconds (microstrip/stripline, via barrel, die delay)."));
    add(SpecBuilder("length_group", "--length-group", "Length Matching Groups", C::DiffPairsLength, "Length & Delay Matching", T::RepeatableList)
            .hint("data:D0,D1;tol=0.1mm or auto")
            .desc("Specify matching groups: auto, profiles, NAME:PAT1,PAT2[;tol=...][;target=...], or @FILE.json."));
    add(SpecBuilder("length_report", "--length-report", "Length Matching JSON Report", C::DiffPairsLength, "Length & Delay Matching", T::FilePath)
            .out_path().filter("JSON Report (*.json)").hint("lengths.json")
            .desc("Write structured versioned JSON length-matching results to FILE."));
    add(SpecBuilder("tdr_net", "--tdr-net", "TDR request", C::DiffPairsLength, "Length & Delay Matching", T::FilePath)
            .filter("TDR request (*.json)").hint("tdr.json")
            .desc("Inspect a routed xSignal with the specified edge and optional calibrated capture."));
    add(SpecBuilder("xsignals", "--xsignals", "Named xSignals JSON", C::DiffPairsLength, "Length & Delay Matching", T::FilePath)
            .filter("xSignals JSON (*.json)").hint("xsignals.json")
            .desc("Load named xSignals, groups, and discovery specs from JSON for length matching or board audit."));

    add(SpecBuilder("bus_corridors", "--bus-corridors", "Parallel Bus Corridors", C::DiffPairsLength, "Bus Routing & Guides", T::BoolFlag)
            .desc("Cluster co-located signal buses into parallel corridors with middle-out routing."));
    add(SpecBuilder("bus_lane_orders", "--bus-lane-orders", "Evaluate Bus Lane Orders", C::DiffPairsLength, "Bus Routing & Guides", T::BoolFlag)
            .adv()
            .desc("Evaluate five deterministic bus lane orders within budget (conflicts with --portfolio > 1)."));
    add(SpecBuilder("guide_layer", "--guide-layer", "User Guide Polyline Layers", C::DiffPairsLength, "Bus Routing & Guides", T::RepeatableList)
            .adv().hint("User.Drawings")
            .desc("Parse KiCad User.* guide polylines from --pcb-in to steer matched nets."));
    add(SpecBuilder("guide_mode", "--guide-mode", "Guide Corridor Adherence", C::DiffPairsLength, "Bus Routing & Guides", T::EnumChoice)
            .adv().choices({"soft", "hard"}, "soft")
            .desc("Use soft penalty outside user guide corridors or hard rejection beyond limits."));

    add(SpecBuilder("pin_swap", "--pin-swap", "Interactive Pin Swap Groups", C::DiffPairsLength, "Pin & Channel Swaps", T::RepeatableList)
            .adv().hint("U1:3,4")
            .desc("Permit pin swaps within REF:PAD,PAD groups on --input .kicad_pcb (repeatable)."));
    add(SpecBuilder("swap_contract", "--swap-contract", "Swap Contract JSON", C::DiffPairsLength, "Pin & Channel Swaps", T::FilePath)
            .adv().filter("Swap Contract JSON (*.json)").hint("contract.json")
            .desc("Read permitted pin, channel, and pair swaps from a JSON contract."));
    add(SpecBuilder("swap_permutation", "--swap-permutation", "Swap Permutation Moves JSON", C::DiffPairsLength, "Pin & Channel Swaps", T::FilePath)
            .adv().filter("Swap Moves JSON (*.json)").hint("moves.json")
            .desc("Verify a JSON list of swap moves against --swap-contract without editing the board."));
    add(SpecBuilder("swap_channels", "--swap-channels", "Swap Equal Channels", C::DiffPairsLength, "Pin & Channel Swaps", T::BoolFlag)
            .adv().desc("Select or apply complete-channel swaps from --swap-contract while keeping shared pins fixed."));
    add(SpecBuilder("swap_bus_pins", "--swap-bus-pins", "Select Bus Pins", C::DiffPairsLength, "Pin & Channel Swaps", T::String)
            .adv().hint("data").desc("Try assignments of one permitted pin group. Require more routed connections and no losses."));
    add(SpecBuilder("swap_pairs", "--swap-pairs", "Swap Differential Pairs", C::DiffPairsLength, "Pin & Channel Swaps", T::String)
            .adv().hint("lanes").desc("Route both assignments of this pair group. Select by open connections, then by skew."));
    add(SpecBuilder("swap_change_record", "--swap-change-record", "Write Swap Change Record", C::DiffPairsLength, "Pin & Channel Swaps", T::FilePath)
            .adv().out_path().filter("Change Record JSON (*.json)").hint("change.json")
            .desc("Write a KiCad 10.0.9 forward and inverse swap change record JSON to FILE."));
    add(SpecBuilder("apply_swap_record", "--apply-swap-record", "Apply Swap Change Record", C::DiffPairsLength, "Pin & Channel Swaps", T::FilePath)
            .adv().filter("Change Record JSON (*.json)").hint("change.json")
            .desc("Apply the forward swap in change record FILE to --input and write --output."));
    add(SpecBuilder("revert_swap_record", "--revert-swap-record", "Revert Swap Change Record", C::DiffPairsLength, "Pin & Channel Swaps", T::FilePath)
            .adv().filter("Change Record JSON (*.json)").hint("change.json")
            .desc("Apply the inverse swap in change record FILE to --input and write --output."));
    add(SpecBuilder("compare_schematic_netlist", "--compare-schematic-netlist", "Compare Schematic Netlist", C::DiffPairsLength, "Pin & Channel Swaps", T::FilePath)
            .adv().filter("KiCad Netlist (*.net)").hint("netlist.net")
            .desc("Compare a KiCad schematic netlist (.net) against --input board.kicad_pcb."));
    add(SpecBuilder("swap_was_is", "--swap-was-is", "Emit Specctra was_is Block", C::DiffPairsLength, "Pin & Channel Swaps", T::FilePath)
            .adv().filter("Swap Record JSON (*.json)").hint("change.json")
            .desc("Emit Specctra (was_is (pins ...)) in the routed .ses from a verified swap record or moves file."));

    // -----------------------------------------------------------------------
    // 4. Power Planes & Pours
    // -----------------------------------------------------------------------
    add(SpecBuilder("protect_outer_power_layers", "--protect-outer-power-layers", "Protect Outer Power Layers",
                    C::PowerPlanes, "Plane Synthesis", T::BoolFlag)
            .desc("Apply the inner power layer rules to outer layers of type power."));
    add(SpecBuilder("auto_planes", "--auto-planes", "Auto-Detect Power & GND Planes", C::PowerPlanes, "Plane Synthesis", T::BoolFlag)
            .desc("Auto-detect 4+ layer inner planes and island-verified 2-layer B.Cu GND pours."));
    add(SpecBuilder("power_stage_pours", "--power-stage-pours", "Power-Stage Polygon Bridges", C::PowerPlanes, "Plane Synthesis", T::BoolFlag)
            .desc("Synthesize priority-nested switching power-stage pours (SW, VIN, VOUT, GND)."));
    add(SpecBuilder("plane", "--plane", "Explicit Plane Assignments", C::PowerPlanes, "Plane Synthesis", T::RepeatableList)
            .hint("GND:In1.Cu")
            .desc("Assign NET:LAYER power planes explicitly (repeatable or comma-separated; overrides --auto-planes)."));
    add(SpecBuilder("plane_fanout_um", "--plane-fanout-um", "Pour Pad Fanout Radius", C::PowerPlanes, "Vias & Thermal Relief", T::Double)
            .unit("um").def_dbl(3000.0, 0.0, kMaxLengthUm)
            .desc("Max stub and via radius connecting off-layer pads into a skipped pour net (0 = off)."));
    add(SpecBuilder("plane_share", "--plane-share", "Plane Via Sharing Radius", C::PowerPlanes, "Vias & Thermal Relief", T::Double)
            .adv().unit("um").def_dbl(0.0, 0.0, kMaxLengthUm)
            .desc("Hierarchical leader/follower plane-via sharing radius in um (0 = dedicated via per pad)."));
    add(SpecBuilder("plane_solid_nets", "--plane-solid-nets", "Solid-Connect Plane Nets", C::PowerPlanes, "Vias & Thermal Relief", T::RepeatableList)
            .adv().hint("GND,+5V")
            .desc("Nets emitted with solid pad connections instead of thermal relief spokes."));
    add(SpecBuilder("stitch_spacing_mm", "--stitch-spacing-mm", "Stitching Via Grid Spacing", C::PowerPlanes, "Stitching & Pour Discipline", T::Double)
            .unit("mm").def_dbl(0.0, 0.0, 1000.0)
            .desc("Deterministic plane stitching via pitch in mm (0 = off, or 0.5..1000 mm)."));
    add(SpecBuilder("auto_stitch", "--auto-stitch", "Automatic Ground Stitching", C::PowerPlanes, "Stitching & Pour Discipline", T::BoolFlag)
            .desc("Compute automatic 2-5 mm ground stitching pitch while avoiding foreign copper pours."));
    add(SpecBuilder("power_width_fallback", "--power-width-fallback", "Power Net Width Fallback", C::PowerPlanes, "Stitching & Pour Discipline", T::BoolFlag)
            .adv()
            .desc("Retry incomplete wide power nets at netclass width and report nets left narrow."));
    add(SpecBuilder("obstacle_zones", "--obstacle-zones", "Foreign Pours As Hard Obstacles", C::PowerPlanes, "Stitching & Pour Discipline", T::BoolFlag)
            .desc("Treat pre-existing foreign copper pour zones as hard obstacles during signal routing."));

    // -----------------------------------------------------------------------
    // 5. Placement & Floorplan
    // -----------------------------------------------------------------------
    add(SpecBuilder("place", "--place", "Closed-Loop Placement Mode", C::PlacementFloorplan, "Placement Engine", T::EnumChoice)
            .choices({"off", "missing", "all"}, "off")
            .desc("Place unlocked components on --pcb-in: off, missing (off-board parts), or all."));
    add(SpecBuilder("roles_from", "--roles-from", "Reference Placement", C::PlacementFloorplan, "Placement Engine", T::FilePath)
            .filter("KiCad Board (*.kicad_pcb)").hint("reference.kicad_pcb")
            .desc("Compare --pcb-in with this placement. Use only --place-weights and --threads with this check."));
    add(SpecBuilder("place_closure", "--place-closure", "Close Open Connections", C::PlacementFloorplan, "Placement Engine", T::BoolFlag)
            .adv().desc("Try placement changes with one routing round and KiCad 10.0.9."));
    add(SpecBuilder("closure_prior", "--closure-prior", "Initial Trial Counts", C::PlacementFloorplan, "Placement Engine", T::FilePath)
            .adv().filter("JSON (*.json)").desc("Read trial and success counts for --place-closure."));
    add(SpecBuilder("decap_hold_mm", "--decap-hold-mm", "Decoupling Target", C::PlacementFloorplan, "Placement Engine", T::Double)
            .adv().unit("mm").def_dbl(0, 0, 1000).desc("Penalize longer pin spans during placement."));
    add(SpecBuilder("decap_standoff_mm", "--decap-standoff-mm", "Minimum Decoupling Span", C::PlacementFloorplan, "Placement Engine", T::Double)
            .adv().unit("mm").def_dbl(0, 0, 1000).desc("Set the minimum pin span with --decap-hold-mm."));
    add(SpecBuilder("place_only", "--place-only", "Placement Only (Skip Routing)", C::PlacementFloorplan, "Placement Engine", T::BoolFlag)
            .desc("Run placement and legality checks without routing or thermal simulation."));
    add(SpecBuilder("placer_fast_legalize", "--placer-fast-legalize", "Skip Blocked Sites",
                    C::PlacementFloorplan, "Placement Engine", T::BoolFlag)
            .adv().desc("Skip blocked sites and stage trial moves in a private buffer during placement."));
    add(SpecBuilder("placer_gpu", "--placer-gpu", "GPU Grid Placement",
                    C::PlacementFloorplan, "Placement Engine", T::BoolFlag)
            .adv().desc("Route eight grid placement starts for one round and keep the best legal route."));
    add(SpecBuilder("place_rounds", "--place-rounds", "Closed-Loop Correction Rounds", C::PlacementFloorplan, "Placement Engine", T::Int)
            .def_int(4, 1.0, 20.0)
            .desc("Maximum closed-loop place-route-verify correction rounds (1..20)."));
    add(SpecBuilder("place_crystals", "--place-crystals", "Crystals", C::PlacementFloorplan, "Placement Engine", T::EnumChoice)
            .adv().choices({"off", "on"}, "off")
            .desc("Place each crystal and its load capacitors near the oscillator pins."));
    add(SpecBuilder("place_protection", "--place-protection", "Protection Parts", C::PlacementFloorplan, "Placement Engine", T::EnumChoice)
            .adv().choices({"off", "on"}, "off")
            .desc("Place each protection part near the connector pin."));
    add(SpecBuilder("place_series", "--place-series", "Series Termination", C::PlacementFloorplan, "Placement Engine", T::EnumChoice)
            .adv().choices({"off", "on"}, "off")
            .desc("Place each series termination resistor near the driver pin."));
    add(SpecBuilder("place_parallel", "--place-parallel", "Parallel Termination", C::PlacementFloorplan, "Placement Engine", T::EnumChoice)
            .adv().choices({"off", "on"}, "off")
            .desc("Place each parallel termination resistor near the receiver pin."));
    add(SpecBuilder("place_feedback", "--place-feedback", "Feedback Dividers", C::PlacementFloorplan, "Placement Engine", T::EnumChoice)
            .adv().choices({"off", "on"}, "off")
            .desc("Place each feedback divider near the feedback pin."));
    add(SpecBuilder("place_decoupling", "--place-decoupling", "Attach Decoupling Capacitors", C::PlacementFloorplan, "Placement Engine", T::EnumChoice)
            .choices({"off", "on"}, "off")
            .desc("Place each decoupling capacitor next to one supply pin of its IC."));
    add(SpecBuilder("place_weights", "--place-weights", "Placement Net Weights", C::PlacementFloorplan, "Placement Engine", T::EnumChoice)
            .adv().choices({"inferred", "uniform"}, "inferred")
            .desc("Use inferred functional-region weights or uniform 1.0 net weights."));
    add(SpecBuilder("place_seed", "--place-seed", "Deterministic Placement Seed", C::PlacementFloorplan, "Placement Engine", T::Int)
            .adv().def_int(1, 1.0, 1000000000.0)
            .desc("Deterministic integer seed for analytical placement (1..1000000000)."));
    add(SpecBuilder("place_gap_um", "--place-gap-um", "Minimum Courtyard Gap", C::PlacementFloorplan, "Placement Engine", T::Double)
            .unit("um").def_dbl(250.0, 0.0, 10000.0)
            .desc("Minimum gap between two courtyards on one side (0..10000 um)."));
    add(SpecBuilder("place_grid_um", "--place-grid-um", "Placement Position Grid", C::PlacementFloorplan, "Placement Engine", T::Double)
            .unit("um").def_dbl(250.0, 1.0, 10000.0)
            .desc("Coordinate snap grid for placed part origins (1..10000 um)."));
    add(SpecBuilder("place_report", "--place-report", "Placement / Reuse JSON Report", C::PlacementFloorplan, "Placement Engine", T::FilePath)
            .out_path().filter("JSON Report (*.json)").hint("place_report.json")
            .desc("Write placement result, simulated temperatures, or layout-reuse delta as JSON."));

    add(SpecBuilder("floorplan", "--floorplan", "Floorplan Constraints JSON", C::PlacementFloorplan, "Floorplan & Layout Reuse", T::FilePath)
            .filter("Floorplan JSON (*.json)").hint("floorplan.json")
            .desc("Supply a versioned JSON floorplan for --place or --reuse-layout."));
    add(SpecBuilder("floorplan_svg", "--floorplan-svg", "Floorplan Region Preview SVG", C::PlacementFloorplan, "Floorplan & Layout Reuse", T::FilePath)
            .out_path().filter("SVG Graphic (*.svg)").hint("regions.svg")
            .desc("Render board outlines, input poses, and inferred regions to an SVG file."));
    add(SpecBuilder("check_heights", "--check-heights", "Check Part Heights", C::PlacementFloorplan, "Placement Engine", T::FilePath)
            .filter("Height Plan (*.json)").hint("heights.json")
            .desc("Check the part heights on the board of --pcb-in. Use only these two options."));
    add(SpecBuilder("place_heights", "--place-heights", "Apply Height Limits", C::PlacementFloorplan, "Placement Engine", T::FilePath)
            .filter("Height Plan (*.json)").hint("heights.json")
            .desc("Apply the height limits with --place missing or --place all."));
    add(SpecBuilder("check_floorplan", "--check-floorplan", "Check Floorplan Rules", C::PlacementFloorplan, "Floorplan & Layout Reuse", T::FilePath)
            .filter("Floorplan JSON (*.json)").hint("floorplan.json")
            .desc("Measure every rule of a JSON floorplan on --pcb-in without modifying the board."));
    add(SpecBuilder("bypass_loops", "--bypass-loops", "Bypass Decoupling Loops JSON", C::PlacementFloorplan, "Floorplan & Layout Reuse", T::FilePath)
            .adv().filter("Bypass Loops JSON (*.json)").hint("loops.json")
            .desc("Read decoupling_loops to reserve bypass copper before routing other nets."));
    add(SpecBuilder("reuse_layout", "--reuse-layout", "Reference Board For Reuse", C::PlacementFloorplan, "Floorplan & Layout Reuse", T::FilePath)
            .filter("PCB (*.kicad_pcb;*.hr)").hint("old_board.kicad_pcb")
            .desc("Place unlocked parts of --pcb-in from a reference .kicad_pcb revision without routing."));
    add(SpecBuilder("reuse_variant", "--reuse-variant", "Layout Reuse Strategy", C::PlacementFloorplan, "Floorplan & Layout Reuse", T::EnumChoice)
            .choices({"keep", "pull", "ignore"}, "keep")
            .desc("Choose keep (preserve legal reference poses), pull (bias toward reference), or ignore."));

    // -----------------------------------------------------------------------
    // 6. Audits & Electrical Sign-Off
    // -----------------------------------------------------------------------
    add(SpecBuilder("merge_base", "--base", "Base", C::AuditsSignoff, "Semantic Merge", T::FilePath)
            .desc("Read the common ancestor."));
    add(SpecBuilder("merge_ours", "--ours", "Ours", C::AuditsSignoff, "Semantic Merge", T::FilePath)
            .desc("Read the current revision."));
    add(SpecBuilder("merge_theirs", "--theirs", "Theirs", C::AuditsSignoff, "Semantic Merge", T::FilePath)
            .desc("Read the other revision."));
    add(SpecBuilder("merge_out", "--out", "Out", C::AuditsSignoff, "Semantic Merge", T::FilePath)
            .desc("Write the verified result."));
    add(SpecBuilder("merge_other_base", "--companion-base", "Companion Base", C::AuditsSignoff, "Semantic Merge", T::FilePath)
            .desc("Read the common companion file."));
    add(SpecBuilder("merge_other_ours", "--companion-ours", "Companion Ours", C::AuditsSignoff, "Semantic Merge", T::FilePath)
            .desc("Read the current companion file."));
    add(SpecBuilder("merge_other_theirs", "--companion-theirs", "Companion Theirs", C::AuditsSignoff, "Semantic Merge", T::FilePath)
            .desc("Read the other companion file."));
    add(SpecBuilder("merge_other_out", "--companion-out", "Companion Out", C::AuditsSignoff, "Semantic Merge", T::FilePath)
            .desc("Write the verified companion file."));
    add(SpecBuilder("merge_project", "--merge-project", "Merge Project", C::AuditsSignoff, "Semantic Merge", T::FilePath)
            .desc("Read the fixed KiCad project and its optional rule file."));
    add(SpecBuilder("card_base", "--card-base", "Base Directory or Revision", C::AuditsSignoff, "Hardware Change Card", T::String)
            .desc("Read ci-card.json from the base directory or local Git revision."));
    add(SpecBuilder("card_head", "--card-head", "Candidate Directory or Revision", C::AuditsSignoff, "Hardware Change Card", T::String)
            .desc("Compare this directory or local Git revision with the base."));
    add(SpecBuilder("card_repo", "--card-repo", "Local Git Repository", C::AuditsSignoff, "Hardware Change Card", T::DirPath)
            .desc("Use two local revisions. Leave this field empty to compare directories."));
    add(SpecBuilder("card_out", "--card-out", "Card Output Directory", C::AuditsSignoff, "Hardware Change Card", T::DirPath)
            .out_path().desc("Write Markdown, JSON and permitted SVG data to a new directory outside the work tree."));
    add(SpecBuilder("audit_board", "--audit-board", "Run Whole-Board Audit", C::AuditsSignoff, "Board Audit & Reports", T::BoolFlag)
            .desc("Run read-only impedance, SI, hygiene, fab-drill, open-pin, and decoupling audit on --pcb-in."));
    add(SpecBuilder("audit_land_patterns", "--audit-land-patterns", "Land Pattern Directory", C::AuditsSignoff, "Board Audit & Reports", T::DirPath)
            .desc("Check --pcb-in against reviewed drawings. Add --pcb-out to route."));
    add(SpecBuilder("trusted_brands", "--trusted-brands", "Approved Manufacturers", C::AuditsSignoff, "Board Audit & Reports", T::FilePath)
            .filter("JSON (*.json)").desc("Read the approved manufacturer list for --audit-land-patterns."));
    add(SpecBuilder("strict_land_patterns", "--strict-land-patterns", "Require Verified Land Patterns", C::AuditsSignoff, "Board Audit & Reports", T::BoolFlag)
            .desc("Stop before routing if any footprint lacks a verified match."));
    add(SpecBuilder("audit_cuts", "--audit-cuts", "Audit Planar Cut Capacity", C::AuditsSignoff, "Board Audit & Reports", T::BoolFlag)
            .desc("Check saved copper with --pcb-in or --input without routing, or check final copper after routing."));
    add(SpecBuilder("cut_max_gap_mm", "--cut-max-gap-mm", "Cut Audit Max Gap", C::AuditsSignoff, "Board Audit & Reports", T::Double)
            .unit("mm").def_dbl(2.0, 0.0, 1000.0)
            .desc("Set the maximum gap between pad or via edges for --audit-cuts, in mm (default 2.0)."));
    add(SpecBuilder("audit_json", "--audit-json", "Unified Audit JSON Output", C::AuditsSignoff, "Board Audit & Reports", T::FilePath)
            .out_path().filter("JSON Report (*.json)").hint("audit.json")
            .desc("Write deterministic versioned unified audit JSON (implies --audit-board)."));
    add(SpecBuilder("report_html", "--report-html", "HTML Audit / DC / SPICE Report", C::AuditsSignoff, "Board Audit & Reports", T::FilePath)
            .out_path().filter("HTML Report (*.html)").hint("audit.html")
            .desc("Write an offline audit report, DC maps or SPICE waveforms."));
    add(SpecBuilder("finding_page", "--finding-page", "Finding Evidence SVG Pages", C::AuditsSignoff, "Board Audit & Reports", T::RepeatableList)
            .adv().hint("1=finding1.svg")
            .desc("Write one zoomed SVG evidence page for audit finding N=FILE.svg (repeatable)."));
    add(SpecBuilder("preflight", "--preflight", "Pre-Route Board Preflight", C::AuditsSignoff, "Board Audit & Reports", T::BoolFlag)
            .desc("Check --input .kicad_pcb, .kicad_pro, and .kicad_dru for faults before routing."));

    add(SpecBuilder("verify_against_input", "--verify-against-input", "Verify Against Reference PCB", C::AuditsSignoff, "Integrity & Contracts", T::FilePath)
            .filter("PCB (*.kicad_pcb;*.hr)").hint("before.kicad_pcb")
            .desc("Compare --pcb-in or written board against reference input for untouched geometry and netlist."));
    add(SpecBuilder("eco_in", "--eco-in", "Authorized ECO Swaps JSON", C::AuditsSignoff, "Integrity & Contracts", T::FilePath)
            .adv().filter("ECO JSON (*.json)").hint("eco.json")
            .desc("Provide authorized pin or equal-part swaps for --verify-against-input."));
    add(SpecBuilder("no_verify_against_input", "--no-verify-against-input", "Skip Auto Write-Back Check", C::AuditsSignoff, "Integrity & Contracts", T::BoolFlag)
            .adv()
            .desc("Disable automatic reference-board verification before --pcb-out in --autoroute / --plan."));
    add(SpecBuilder("commutation_loops", "--commutation-loops", "Switching Commutation Loops", C::AuditsSignoff, "Integrity & Contracts", T::FilePath)
            .adv().filter("Commutation Loops JSON (*.json)").hint("loops.json")
            .desc("Audit switching commutation loop copper geometry and partial inductance (implies --audit-board)."));
    add(SpecBuilder("emc_profile", "--emc-profile", "EMC Pre-Compliance Profile", C::AuditsSignoff, "Board Audit & Reports", T::EnumChoice)
            .choices({"", "fcc_part15_b", "fcc_part15_a", "cispr32_b", "cispr32_a", "cispr25"}, "")
            .desc("Select the EMC pre-compliance regulatory profile for frequency band screening (implies --audit-board)."));
    add(SpecBuilder("emc_config", "--emc-config", "EMC Configuration JSON", C::AuditsSignoff, "Board Audit & Reports", T::FilePath)
            .adv().filter("EMC Config JSON (*.json)").hint("emc_config.json")
            .desc("Read EMC clock/switching frequencies, rise times, and external I/O connector settings (implies --audit-board)."));
    add(SpecBuilder("emc_json", "--emc-json", "EMC Pre-Compliance JSON Output", C::AuditsSignoff, "Board Audit & Reports", T::FilePath)
            .out_path().filter("JSON Report (*.json)").hint("emc_report.json")
            .desc("Write standalone deterministic EMC pre-compliance JSON report (implies --audit-board)."));
    add(SpecBuilder("emc_html", "--emc-html", "EMC Pre-Compliance HTML Output", C::AuditsSignoff, "Board Audit & Reports", T::FilePath)
            .out_path().filter("HTML Report (*.html)").hint("emc_report.html")
            .desc("Write standalone offline HTML EMC pre-compliance report (implies --audit-board)."));
    add(SpecBuilder("net_bounds", "--net-bounds", "Net Copper Bounds JSON", C::AuditsSignoff, "Integrity & Contracts", T::FilePath)
            .filter("Net Bounds JSON (*.json)").hint("limits.json")
            .desc("Check final copper length, width, and area against JSON net limits (implies --audit-board)."));
    add(SpecBuilder("route_surface", "--route-surface", "Check Surface Distance", C::AuditsSignoff, "Integrity & Contracts", T::BoolFlag)
            .adv().desc("Check direct front tracks between two voltage domains. Supply the board and insulation records."));
    add(SpecBuilder("insulation_domains", "--insulation-domains", "Voltage Insulation Domains", C::AuditsSignoff, "Integrity & Contracts", T::FilePath)
            .adv().filter("Insulation JSON (*.json)").hint("domains.json")
            .desc("Check clearance and creepage between declared voltage domains (implies --audit-board)."));

    add(SpecBuilder("return_via_mm", "--return-via-mm", "Advisory Return-Via Distance", C::AuditsSignoff, "Signal Integrity & Repairs", T::Double)
            .unit("mm").def_dbl(2.5, 0.0, 1000.0, true)
            .desc("Maximum distance in mm from signal layer transition to a ground return via (implies --audit-board)."));
    add(SpecBuilder("converter_input_cap_mm", "--converter-input-cap-mm", "Buck Input Cap Distance", C::AuditsSignoff, "Signal Integrity & Repairs", T::Double)
            .adv().unit("mm").def_dbl(5.0, 0.0, 1000.0)
            .desc("Max copper path from step-down converter input pin to ceramic input cap (0 = off)."));
    add(SpecBuilder("teardrop_operation", "--teardrop-operation", "Operation", C::AuditsSignoff, "Teardrop Properties", T::String).hint("add|update|remove").desc("Enter add|update|remove. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_style", "--teardrop-style", "Style", C::AuditsSignoff, "Teardrop Properties", T::String).hint("zone|arc|track").desc("Enter zone|arc|track. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_sizing", "--teardrop-sizing", "Sizing", C::AuditsSignoff, "Teardrop Properties", T::String).hint("ratio_clamped|percentage_of_diameter|absolute_dimension").desc("Enter ratio_clamped|percentage_of_diameter|absolute_dimension. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_layer_scope", "--teardrop-layer-scope", "Layer scope", C::AuditsSignoff, "Teardrop Properties", T::String).hint("all_copper|outer_only|inner_only|explicit").desc("Enter all_copper|outer_only|inner_only|explicit. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_best_length_ratio", "--teardrop-best-length-ratio", "Best length ratio", C::AuditsSignoff, "Teardrop Properties", T::String).hint("number").desc("Enter number. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_best_width_ratio", "--teardrop-best-width-ratio", "Best width ratio", C::AuditsSignoff, "Teardrop Properties", T::String).hint("number").desc("Enter number. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_clearance_margin_um", "--teardrop-clearance-margin-um", "Clearance margin um", C::AuditsSignoff, "Teardrop Properties", T::String).hint("number").desc("Enter number. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_filter_ratio", "--teardrop-filter-ratio", "Filter ratio", C::AuditsSignoff, "Teardrop Properties", T::String).hint("number").desc("Enter number. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_length_mm", "--teardrop-length-mm", "Length mm", C::AuditsSignoff, "Teardrop Properties", T::String).hint("number").desc("Enter number. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_length_percent", "--teardrop-length-percent", "Length percent", C::AuditsSignoff, "Teardrop Properties", T::String).hint("number").desc("Enter number. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_max_length_mm", "--teardrop-max-length-mm", "Max length mm", C::AuditsSignoff, "Teardrop Properties", T::String).hint("number").desc("Enter number. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_max_width_mm", "--teardrop-max-width-mm", "Max width mm", C::AuditsSignoff, "Teardrop Properties", T::String).hint("number").desc("Enter number. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_min_clearance_um", "--teardrop-min-clearance-um", "Min clearance um", C::AuditsSignoff, "Teardrop Properties", T::String).hint("number").desc("Enter number. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_min_edge_clearance_um", "--teardrop-min-edge-clearance-um", "Min edge clearance um", C::AuditsSignoff, "Teardrop Properties", T::String).hint("number").desc("Enter number. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_min_hole_clearance_um", "--teardrop-min-hole-clearance-um", "Min hole clearance um", C::AuditsSignoff, "Teardrop Properties", T::String).hint("number").desc("Enter number. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_min_length_mm", "--teardrop-min-length-mm", "Min length mm", C::AuditsSignoff, "Teardrop Properties", T::String).hint("number").desc("Enter number. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_min_width_mm", "--teardrop-min-width-mm", "Min width mm", C::AuditsSignoff, "Teardrop Properties", T::String).hint("number").desc("Enter number. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_width_change_min_ratio", "--teardrop-width-change-min-ratio", "Width change min ratio", C::AuditsSignoff, "Teardrop Properties", T::String).hint("number").desc("Enter number. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_width_mm", "--teardrop-width-mm", "Width mm", C::AuditsSignoff, "Teardrop Properties", T::String).hint("number").desc("Enter number. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_width_percent", "--teardrop-width-percent", "Width percent", C::AuditsSignoff, "Teardrop Properties", T::String).hint("number").desc("Enter number. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_adjust_to_fit", "--teardrop-adjust-to-fit", "Adjust to fit", C::AuditsSignoff, "Teardrop Properties", T::String).hint("yes or no").desc("Enter yes or no. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_allow_asymmetric_fit", "--teardrop-allow-asymmetric-fit", "Allow asymmetric fit", C::AuditsSignoff, "Teardrop Properties", T::String).hint("yes or no").desc("Enter yes or no. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_allow_on_high_speed", "--teardrop-allow-on-high-speed", "Allow on high speed", C::AuditsSignoff, "Teardrop Properties", T::String).hint("yes or no").desc("Enter yes or no. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_allow_two_segments", "--teardrop-allow-two-segments", "Allow two segments", C::AuditsSignoff, "Teardrop Properties", T::String).hint("yes or no").desc("Enter yes or no. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_board_setup", "--teardrop-board-setup", "Board setup", C::AuditsSignoff, "Teardrop Properties", T::String).hint("yes or no").desc("Enter yes or no. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_curved_edges", "--teardrop-curved-edges", "Curved edges", C::AuditsSignoff, "Teardrop Properties", T::String).hint("yes or no").desc("Enter yes or no. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_enable_blind_buried_vias", "--teardrop-enable-blind-buried-vias", "Enable blind buried vias", C::AuditsSignoff, "Teardrop Properties", T::String).hint("yes or no").desc("Enter yes or no. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_enable_microvias", "--teardrop-enable-microvias", "Enable microvias", C::AuditsSignoff, "Teardrop Properties", T::String).hint("yes or no").desc("Enter yes or no. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_enable_npth_testpoints", "--teardrop-enable-npth-testpoints", "Enable npth testpoints", C::AuditsSignoff, "Teardrop Properties", T::String).hint("yes or no").desc("Enter yes or no. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_enable_pads", "--teardrop-enable-pads", "Enable pads", C::AuditsSignoff, "Teardrop Properties", T::String).hint("yes or no").desc("Enter yes or no. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_enable_pth_pads", "--teardrop-enable-pth-pads", "Enable pth pads", C::AuditsSignoff, "Teardrop Properties", T::String).hint("yes or no").desc("Enter yes or no. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_enable_rect_custom_pads", "--teardrop-enable-rect-custom-pads", "Enable rect custom pads", C::AuditsSignoff, "Teardrop Properties", T::String).hint("yes or no").desc("Enter yes or no. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_enable_round_oval_pads", "--teardrop-enable-round-oval-pads", "Enable round oval pads", C::AuditsSignoff, "Teardrop Properties", T::String).hint("yes or no").desc("Enter yes or no. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_enable_smd_pads", "--teardrop-enable-smd-pads", "Enable smd pads", C::AuditsSignoff, "Teardrop Properties", T::String).hint("yes or no").desc("Enter yes or no. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_enable_t_junctions", "--teardrop-enable-t-junctions", "Enable t junctions", C::AuditsSignoff, "Teardrop Properties", T::String).hint("yes or no").desc("Enter yes or no. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_enable_through_vias", "--teardrop-enable-through-vias", "Enable through vias", C::AuditsSignoff, "Teardrop Properties", T::String).hint("yes or no").desc("Enter yes or no. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_enable_vias", "--teardrop-enable-vias", "Enable vias", C::AuditsSignoff, "Teardrop Properties", T::String).hint("yes or no").desc("Enter yes or no. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_enable_width_changes", "--teardrop-enable-width-changes", "Enable width changes", C::AuditsSignoff, "Teardrop Properties", T::String).hint("yes or no").desc("Enter yes or no. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_force_teardrops", "--teardrop-force-teardrops", "Force teardrops", C::AuditsSignoff, "Teardrop Properties", T::String).hint("yes or no").desc("Enter yes or no. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_only_when_needed", "--teardrop-only-when-needed", "Only when needed", C::AuditsSignoff, "Teardrop Properties", T::String).hint("yes or no").desc("Enter yes or no. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_prefer_zone_connections", "--teardrop-prefer-zone-connections", "Prefer zone connections", C::AuditsSignoff, "Teardrop Properties", T::String).hint("yes or no").desc("Enter yes or no. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_skip_protected_high_speed", "--teardrop-skip-protected-high-speed", "Skip protected high speed", C::AuditsSignoff, "Teardrop Properties", T::String).hint("yes or no").desc("Enter yes or no. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_td_onpadinzone", "--teardrop-td-onpadinzone", "Td onpadinzone", C::AuditsSignoff, "Teardrop Properties", T::String).hint("yes or no").desc("Enter yes or no. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_allowed_layers", "--teardrop-allowed-layers", "Allowed layers", C::AuditsSignoff, "Teardrop Properties", T::String).hint("values separated by semicolons").desc("Enter values separated by semicolons. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_delay_matched_nets", "--teardrop-delay-matched-nets", "Delay matched nets", C::AuditsSignoff, "Teardrop Properties", T::String).hint("values separated by semicolons").desc("Enter values separated by semicolons. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_differential_nets", "--teardrop-differential-nets", "Differential nets", C::AuditsSignoff, "Teardrop Properties", T::String).hint("values separated by semicolons").desc("Enter values separated by semicolons. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_footprint_allowlist", "--teardrop-footprint-allowlist", "Footprint allowlist", C::AuditsSignoff, "Teardrop Properties", T::String).hint("values separated by semicolons").desc("Enter values separated by semicolons. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_impedance_classes", "--teardrop-impedance-classes", "Impedance classes", C::AuditsSignoff, "Teardrop Properties", T::String).hint("values separated by semicolons").desc("Enter values separated by semicolons. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_length_matched_nets", "--teardrop-length-matched-nets", "Length matched nets", C::AuditsSignoff, "Teardrop Properties", T::String).hint("values separated by semicolons").desc("Enter values separated by semicolons. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_net_allowlist", "--teardrop-net-allowlist", "Net allowlist", C::AuditsSignoff, "Teardrop Properties", T::String).hint("values separated by semicolons").desc("Enter values separated by semicolons. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_net_class_allowlist", "--teardrop-net-class-allowlist", "Net class allowlist", C::AuditsSignoff, "Teardrop Properties", T::String).hint("values separated by semicolons").desc("Enter values separated by semicolons. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_net_denylist", "--teardrop-net-denylist", "Net denylist", C::AuditsSignoff, "Teardrop Properties", T::String).hint("values separated by semicolons").desc("Enter values separated by semicolons. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_selected_uuids", "--teardrop-selected-uuids", "Selected uuids", C::AuditsSignoff, "Teardrop Properties", T::String).hint("values separated by semicolons").desc("Enter values separated by semicolons. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_region_bbox_um", "--teardrop-region-bbox-um", "Region bbox um", C::AuditsSignoff, "Teardrop Properties", T::String).hint("x0:y0:x1:y1 in um").desc("Enter x0:y0:x1:y1 in um. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_curved_edge_steps", "--teardrop-curved-edge-steps", "Curved edge steps", C::AuditsSignoff, "Teardrop Properties", T::String).hint("integer").desc("Enter integer. Leave empty to inherit.").adv());
    add(SpecBuilder("teardrop_options", "--teardrop-options", "Teardrop Properties", C::AuditsSignoff, "Signal Integrity & Repairs", T::String)
            .desc("Enter comma-separated settings such as style=Arc,adjust_to_fit=yes. Select Add Teardrops."));
    add(SpecBuilder("add_teardrops", "--add-teardrops", "Add Clearance-Checked Teardrops", C::AuditsSignoff, "Signal Integrity & Repairs", T::BoolFlag)
            .desc("Apply native KiCad 8/9/10 teardrops behind ImprovementGate when writing --pcb-out."));
    add(SpecBuilder("repair_hygiene", "--repair-hygiene", "Repair Stub & Via Hygiene", C::AuditsSignoff, "Signal Integrity & Repairs", T::BoolFlag)
            .desc("Prune orphan stubs and dangling vias behind ImprovementGate when writing --pcb-out."));

    add(SpecBuilder("query_point", "--query-point", "Query Point Obstacles", C::AuditsSignoff, "Read-Only Geometry Probes", T::String)
            .adv().hint("GND@5700,5000,F.Cu")
            .desc("Query track clearance and obstacles at NET@X,Y,LAYER (DSN um; JSON stdout)."));
    add(SpecBuilder("query_via_sites", "--query-via-sites", "Query Legal Via Sites", C::AuditsSignoff, "Read-Only Geometry Probes", T::String)
            .adv().hint("GND@5700,5000,1000")
            .desc("List legal through-via sites inside disk NET@X,Y,R (DSN um; JSON stdout)."));

    // -----------------------------------------------------------------------
    // 7. Thermal & DC
    // -----------------------------------------------------------------------
    add(SpecBuilder("dc_cases", "--dc-cases", "DC Load & Vmin Cases JSON", C::ThermalDc, "DC & Thermal Simulation", T::FilePath)
            .filter("DC Cases JSON (*.json)").hint("dc_cases.json")
            .desc("Simulate DC loads and via currents on --pcb-in. Check pin voltages and optional regulator and fuse hold limits."));
    add(SpecBuilder("supply_order", "--supply-order", "Supply Connection Order", C::ThermalDc, "DC & Thermal Simulation", T::FilePath)
            .filter("Supply Events JSON (*.json)").hint("order.json")
            .desc("Check pin voltages after each permitted event. Use --plan for protection checks."));
    add(SpecBuilder("thermal_figure_out", "--thermal-figure-out", "Thermal Publication Figure Out", C::ThermalDc, "DC & Thermal Simulation", T::FilePath)
            .out_path().filter("Thermal Figure (*.svg;*.png;*.pdf)").hint("thermal_figure.svg")
            .desc("Export a deterministic two-panel cool/hot thermal hotspot publication figure (.svg, .png, or .pdf) from --pcb-in."));
    add(SpecBuilder("net_current", "--net-current", "Per-Net Continuous Currents", C::ThermalDc, "Current Sizing (IPC-2152)", T::RepeatableList)
            .unit("A").hint("+5V:3.0A or +12V:5.0A@20C")
            .desc("Declare net currents for IPC-2152 per-layer copper sizing and multi-via taps."));
    add(SpecBuilder("currents_file", "--currents-file", "Currents Mapping JSON", C::ThermalDc, "Current Sizing (IPC-2152)", T::FilePath)
            .filter("Currents JSON (*.json)").hint("currents.json")
            .desc("JSON file mapping nets/connections to continuous currents and temperature overrides."));
    add(SpecBuilder("temp_rise_c", "--temp-rise-c", "Allowed Copper Temp Rise", C::ThermalDc, "Current Sizing (IPC-2152)", T::Double)
            .unit("C").def_dbl(10.0, 1.0, 100.0)
            .desc("Default allowed IPC-2152 copper temperature rise in degrees Celsius (1..100)."));
    add(SpecBuilder("infer_currents", "--infer-currents", "Infer Currents & Power Loss", C::ThermalDc, "Part & Circuit Estimates", T::BoolFlag)
            .desc("Estimate circuit currents and operating power dissipation on --input .kicad_pcb."));
    add(SpecBuilder("part_data", "--part-data", "Local Part Datasheet Cache", C::ThermalDc, "Part & Circuit Estimates", T::FilePath)
            .filter("Part Cache JSON (*.json)").hint("parts.json")
            .desc("Read local datasheet JSON cache for part-data matching or --dc-cases Vmin lookup."));

    // -----------------------------------------------------------------------
    // 8. Fabrication & Release
    // -----------------------------------------------------------------------
    add(SpecBuilder("fab_recommended", "--fab-recommended", "Recommended Margins", C::FabAssembly, "Fabrication Limits", T::BoolFlag)
            .desc("Try preferred hole margins first on a direct board route. Retry only open connections at the minimum."));
    add(SpecBuilder("copper_weight", "--copper-weight", "Copper Weight", C::FabAssembly, "Fabrication Limits", T::String)
            .hint("auto").desc("For a board audit, enter auto for the stackup or ounces for missing copper thickness."));
    add(SpecBuilder("fab_price_class", "--fab-price-class", "Fabrication Price Class", C::FabAssembly, "Fabrication Limits", T::EnumChoice)
            .choices({"", "precision_standard", "eurocircuits_pool"}, "")
            .desc("With a native board alone, list the features outside the published class in JSON. No prices."));
    add(SpecBuilder("fab_profile", "--fab-profile", "Fabrication Capability Profile", C::FabAssembly, "Fabrication Limits", T::EnumChoice)
            .choices({"", "2026-standard-multilayer", "2026-standard-2layer", "jlcpcb_2l_standard",
                      "jlcpcb_4l_standard", "jlcpcb_6l_standard", "jlcpcb_8l_hdi", "oshpark_2l", "oshpark_4l"}, "")
            .desc("Reference fabricator profile for clearances, track/ring limits, via protection, and surcharges (conflicts with --fab-limits-file)."));
    add(SpecBuilder("fab_limits_file", "--fab-limits-file", "User Fabrication Limits JSON", C::FabAssembly, "Fabrication Limits", T::FilePath)
            .filter("Fabrication Limits JSON (*.json)").hint("fab_limits.json")
            .desc("User-supplied fabrication limits JSON file with explicit mm or um units (conflicts with --fab-profile)."));
    add(SpecBuilder("max_drill_mm", "--max-drill-mm", "Max Allowed Drill Diameter", C::FabAssembly, "Fabrication Limits", T::Double)
            .unit("mm").def_dbl(6.3, 0.0, 1000.0, true)
            .desc("Maximum allowed drill diameter in mm for fabrication drill audits."));
    add(SpecBuilder("max_drill_aspect", "--max-drill-aspect", "Max Drill Aspect Ratio", C::FabAssembly, "Fabrication Limits", T::Double)
            .adv().def_dbl(8.0, 0.0, 1000.0, true)
            .desc("Advisory limit on board thickness divided by finished drill diameter."));
    add(SpecBuilder("min_inside_radius_mm", "--min-inside-radius-mm", "Min Inside Corner Radius", C::FabAssembly, "Fabrication Limits", T::Double)
            .adv().unit("mm").def_dbl(0.25, 0.0, 1000.0, true)
            .desc("Advisory minimum routed inside corner radius on outlines, slots, and cutouts."));
    add(SpecBuilder("assembler_profile", "--assembler-profile", "Assembler Package Gap Profile", C::FabAssembly, "Fabrication Limits", T::EnumChoice)
            .adv().choices({"", "jlcpcb-smd"}, "")
            .desc("Check same-side package gaps and decoupling conflicts (advisory; implies --audit-board)."));
    add(SpecBuilder("solder_heat_near_mm", "--solder-heat-near-mm", "Solder Heat Sink Clearance", C::FabAssembly, "Fabrication Limits", T::Double)
            .adv().unit("mm").def_dbl(2.7, 0.0, 1000.0)
            .desc("Min clearance from small SMT parts to heavy thermal pads (0 = off; implies --audit-board)."));
    add(SpecBuilder("hole_head_clear_mm", "--hole-head-clear-mm", "Mounting Screw-Head Clearance", C::FabAssembly, "Fabrication Limits", T::Double)
            .adv().unit("mm").def_dbl(3.3, 0.0, 1000.0)
            .desc("Screw-head clearance radius around mounting holes (0 = off; implies --audit-board)."));
    add(SpecBuilder("cap_stress_mm", "--cap-stress-mm", "Capacitor Stress Clearance", C::FabAssembly, "Fabrication Limits", T::Double)
            .adv().unit("mm").def_dbl(5.0, 0.0, 1000.0)
            .desc("Clearance distance for ceramic capacitor flex-stress audit near break lines, screws, and connectors (0 = off)."));
    add(SpecBuilder("cap_stress_angle_deg", "--cap-stress-angle-deg", "Capacitor Stress Min Angle", C::FabAssembly, "Fabrication Limits", T::Double)
            .adv().unit("deg").def_dbl(45.0, 0.0, 90.0)
            .desc("Minimum capacitor-to-edge angle (degrees) reported by the ceramic capacitor flex-stress audit."));
    add(SpecBuilder("cap_stress_min_size_mm", "--cap-stress-min-size-mm", "Capacitor Stress Min Body Size", C::FabAssembly, "Fabrication Limits", T::Double)
            .adv().unit("mm").def_dbl(0.0, 0.0, 100.0)
            .desc("Smallest chip capacitor body length (mm) checked by the ceramic capacitor flex-stress audit."));

    add(SpecBuilder("inspect_gerber", "--inspect-gerber", "Inspect Gerber / Drill Output", C::FabAssembly, "Gerber & Cross-Format", T::DirPath)
            .hint("gerbers/ or board.gbrjob. For HTML, also release-manifest.json or a ZIP file.")
            .desc("Read Gerber and Excellon drill folder or .gbrjob to verify physical copper islands and holes."));
    add(SpecBuilder("gen_footprint", "--gen-footprint", "Generate IPC-7351 Footprint", C::FabAssembly, "Footprint Generation", T::FilePath)
            .filter("Footprint Spec JSON (*.json);;All Files (*)")
            .hint("spec.json or QFN-24")
            .desc("Generate a KiCad 10 .kicad_mod footprint from a JSON spec file or built-in preset name."));
    add(SpecBuilder("package_3d", "--package-3d", "Generate STEP and GLB", C::FabAssembly, "Footprint Generation", T::BoolFlag)
            .desc("Write STEP and GLB files beside the footprint. Use with --gen-footprint."));
    add(SpecBuilder("ipc_density", "--ipc-density", "IPC-7351 Density Level", C::FabAssembly, "Footprint Generation", T::EnumChoice)
            .choices({"", "least", "nominal", "most"}, "")
            .desc("Override IPC-7351 density level (least, nominal, or most) for --gen-footprint."));
    add(SpecBuilder("check_apertures", "--check-apertures", "Check Mask and Paste", C::FabAssembly, "Gerber & Cross-Format", T::FilePath)
            .filter("KiCad board (*.kicad_pcb)")
            .desc("Compare this board with the four mask and paste plots in the Gerber folder."));
    add(SpecBuilder("inspect_gerber_html", "--inspect-gerber-html", "Local Gerber View", C::FabAssembly, "Gerber & Cross-Format", T::FilePath)
            .out_path().filter("HTML (*.html)").hint("layers.html")
            .desc("Write a local view of the plots from --inspect-gerber."));
    add(SpecBuilder("gerber_audit", "--gerber-audit", "Gerber Audit Overlay", C::FabAssembly, "Gerber & Cross-Format", T::FilePath)
            .filter("JSON (*.json)").hint("audit.json")
            .desc("Show the results from fab_output_check.py on the plots."));
    add(SpecBuilder("cross_format_report", "--cross-format-report", "Cross-Format Inspection Report", C::FabAssembly, "Gerber & Cross-Format", T::FilePath)
            .out_path().filter("JSON Report (*.json)").hint("cross_format.json")
            .desc("Run headless cross-format inspection, routing, and SES round-trip checks on --input."));
    add(SpecBuilder("check_ses_target", "--check-ses-target", "Check SES Import Target", C::FabAssembly, "Gerber & Cross-Format", T::EnumChoice)
            .adv().choices({"", "altium", "allegro"}, "")
            .desc("Check --input .ses compatibility against documented Altium Designer or Cadence Allegro import limits."));
    add(SpecBuilder("input_supplement", "--input-supplement", "Format Supplement File", C::FabAssembly, "Gerber & Cross-Format", T::FilePath)
            .adv().filter("Supplement (*.json;*.txt)").hint("supplement.json")
            .desc("Attach a Gerber JSON supplement or Allegro Extracta file with SHA-256 verification."));
    add(SpecBuilder("truth_manifest", "--truth-manifest", "Expected Truth Manifest JSON", C::FabAssembly, "Gerber & Cross-Format", T::FilePath)
            .adv().filter("Manifest JSON (*.json)").hint("expected_truth.json")
            .desc("Compare extracted canonical facts against an independent expected-truth manifest."));

    add(SpecBuilder("text_collisions", "--text-collisions", "Check Drawing Text", C::FabAssembly, "Schematic Authoring & Sync", T::FilePath)
            .filter("KiCad (*.kicad_sch;*.kicad_pcb)")
            .desc("Check each sheet or fabrication face. The JSON report includes local SVG images."));
    add(SpecBuilder("sch_create", "--sch-create", "Create KiCad Schematic JSON", C::FabAssembly, "Schematic Authoring & Sync", T::FilePath)
            .filter("Schematic Spec JSON (*.json)").hint("schematic_spec.json")
            .desc("Create deterministic KiCad 10 .kicad_sch files from a JSON specification."));
    add(SpecBuilder("sch_edit", "--sch-edit", "Edit KiCad Schematic JSON", C::FabAssembly, "Schematic Authoring & Sync", T::FilePath)
            .filter("Schematic Edit JSON (*.json)").hint("schematic_edit.json")
            .desc("Apply repeatable lossless edits from a JSON file to --sch-in."));
    add(SpecBuilder("sch_in", "--sch-in", "Root Schematic Input", C::FabAssembly, "Schematic Authoring & Sync", T::FilePath)
            .filter("KiCad Schematic (*.kicad_sch)").hint("board.kicad_sch")
            .desc("Root .kicad_sch file for --sch-edit or --sch-sync."));
    add(SpecBuilder("sch_out", "--sch-out", "Schematic Output Path", C::FabAssembly, "Schematic Authoring & Sync", T::DirPath)
            .out_path().hint("out_dir/ or edited.kicad_sch")
            .desc("Output directory for --sch-create or multi-sheet edits, or .kicad_sch file for one sheet."));
    add(SpecBuilder("sch_sync", "--sch-sync", "Schematic-Board Sync Direction", C::FabAssembly, "Schematic Authoring & Sync", T::EnumChoice)
            .choices({"", "forward", "backward"}, "")
            .desc("Synchronize --sch-in and --pcb-in forward (to --pcb-out) or backward (to --sch-out)."));

    add(SpecBuilder("assembly_list", "--assembly-list", "Audit Assembly Variant List", C::FabAssembly, "Assembly, BOM & Pick-and-Place", T::BoolFlag)
            .desc("List base or selected assembly parts in a read-only audit on --pcb-in."));
    add(SpecBuilder("assembly_variant", "--assembly-variant", "Assembly Variant Name", C::FabAssembly, "Assembly, BOM & Pick-and-Place", T::String)
            .hint("VariantA")
            .desc("Select a named KiCad assembly variant instead of the base assembly."));
    add(SpecBuilder("assembly_bom", "--assembly-bom", "Compare Schematic BOM CSV", C::FabAssembly, "Assembly, BOM & Pick-and-Place", T::FilePath)
            .filter("BOM CSV (*.csv)").hint("parts.csv")
            .desc("Compare the selected PCB assembly against a KiCad schematic BOM CSV."));
    add(SpecBuilder("bom_variant", "--bom-variant", "Expected BOM Variant", C::FabAssembly, "Assembly, BOM & Pick-and-Place", T::String)
            .adv().hint("VariantA")
            .desc("Verify that the BOM CSV export matches this variant name (requires --assembly-bom)."));
    add(SpecBuilder("bom_revision", "--bom-revision", "Expected BOM Revision", C::FabAssembly, "Assembly, BOM & Pick-and-Place", T::String)
            .adv().hint("C")
            .desc("Verify BOM revision against the board title block (requires --assembly-bom)."));
    add(SpecBuilder("bom_exclude_dnp", "--bom-exclude-dnp", "Exclude DNP In BOM Compare", C::FabAssembly, "Assembly, BOM & Pick-and-Place", T::BoolFlag)
            .desc("Omit DNP footprints from both assembly and BOM export comparison sets."));
    add(SpecBuilder("position_csv", "--position-csv", "Verify Pick-and-Place CSV", C::FabAssembly, "Assembly, BOM & Pick-and-Place", T::FilePath)
            .filter("Position CSV (*.csv;*.pos)").hint("unit.pos")
            .desc("Verify a KiCad 10 position CSV against the selected assembly on --pcb-in."));
    add(SpecBuilder("position_profile", "--position-profile", "Position CSV Format Profile", C::FabAssembly, "Assembly, BOM & Pick-and-Place", T::String)
            .adv().hint("mm,all,board,normal,all,include,include")
            .desc("Seven comma-separated fields: units,side,origin,bottom-x,smd,through-hole,dnp."));
    add(SpecBuilder("explain_rule", "--explain-rule", "Explain Rule Precedence", C::FabAssembly, "Rule Audits & Waivers", T::String)
            .adv().hint("board.kicad_pcb clearance F.Cu net:CLK net:GND")
            .desc("Standalone read-only rule precedence query for clearance or track_width."));
    add(SpecBuilder("dft_coverage", "--dft-coverage", "Assembly DFT Coverage Plan JSON", C::FabAssembly, "Assembly, BOM & Pick-and-Place", T::FilePath)
            .adv().filter("DFT Coverage Plan JSON (*.json)").hint("plan.json")
            .desc("Report probe access, boundary scan and revision-bound assembly fault evidence for a JSON plan."));
    add(SpecBuilder("test_access", "--test-access", "Physical Test Access Fixture JSON", C::FabAssembly, "Assembly, BOM & Pick-and-Place", T::FilePath)
            .adv().filter("Test Access Fixture JSON (*.json)").hint("fixture.json")
            .desc("Report physical probe access per net on --pcb-in using a named JSON fixture ({} for default)."));
    add(SpecBuilder("tool_access", "--tool-access", "Vertical Tool Access JSON", C::FabAssembly, "Assembly, BOM & Pick-and-Place", T::FilePath)
            .adv().filter("Tool Access JSON (*.json)").hint("tools.json")
            .desc("Check vertical assembly tool clearance and ordering on one board side."));
    add(SpecBuilder("regulator_feedback", "--regulator-feedback", "Regulator Feedback", C::FabAssembly, "Assembly, BOM & Pick-and-Place", T::FilePath)
            .adv().filter("Feedback JSON (*.json)").hint("regulator_feedback.json")
            .desc("Check the sense connections and voltage limits for the selected assembly."));

    // -----------------------------------------------------------------------
    // 9. Live 2D/3D Viewer & Reports
    // -----------------------------------------------------------------------
    add(SpecBuilder("live", "--live", "Enable Live Browser Viewer", C::LiveReports, "Interactive 2D & 3D Viewer", T::BoolFlag)
            .desc("Start embedded 127.0.0.1 HTML5 2D / WebGL2 3D live routing viewer with Stop button."));
    add(SpecBuilder("live_port", "--live-port", "Live Viewer Loopback Port", C::LiveReports, "Interactive 2D & 3D Viewer", T::Int)
            .def_int(0, 0.0, 65535.0)
            .desc("Loopback port on 127.0.0.1 for the live viewer (0 = ephemeral OS port; implies --live)."));
    add(SpecBuilder("live_record", "--live-record", "Record Route Events", C::LiveReports, "Interactive 2D & 3D Viewer", T::FilePath)
            .out_path().desc("Save negotiation events and heat for one untimed DSN route."));
    add(SpecBuilder("live_replay", "--live-replay", "Replay Route Events", C::LiveReports, "Interactive 2D & 3D Viewer", T::FilePath)
            .desc("Check a recording and print the events as JSONL. Use this option alone."));
    add(SpecBuilder("live_board", "--live-board", "View Board or Package", C::LiveReports, "Interactive 2D & 3D Viewer", T::FilePath)
            .filter("Board or package (*.hr;*.kicad_pcb;*.glb)").hint("board.kicad_pcb or package.glb")
            .desc("Open a KiCad board or a package GLB in the local viewer."));
    add(SpecBuilder("live_hold", "--live-hold", "Hold Viewer Open After Route", C::LiveReports, "Interactive 2D & 3D Viewer", T::BoolFlag)
            .desc("Keep the --live browser server open after routing finishes until Stop or Ctrl+C."));

    // -----------------------------------------------------------------------
    // 10. Advanced & Performance
    // -----------------------------------------------------------------------
    add(SpecBuilder("threads", "--threads", "Worker Threads", C::AdvancedPerf, "Parallelism & Memory", T::Int)
            .def_int(0, 0.0, 1024.0)
            .desc("Worker thread count (0 = automatic all cores; output is byte-identical for any count)."));
    add(SpecBuilder("max_scratch_mb", "--max-scratch-mb", "Worker Scratch Memory Budget", C::AdvancedPerf, "Parallelism & Memory", T::Double)
            .unit("MiB").def_dbl(2048.0, 1.0, 1e7)
            .desc("Maximum memory for worker search arrays in MiB (caps active worker count on large boards)."));
    add(SpecBuilder("crowded_source", "--crowded-source", "Crowded Source", C::AdvancedPerf, "Parallelism & Memory", T::BoolFlag)
            .desc("Start strict searches at the end with more obstacles."));
    add(SpecBuilder("reachability_abort", "--reachability-abort", "Check Reachability", C::AdvancedPerf, "Parallelism & Memory", T::BoolFlag)
            .desc("Check both ends after 100000 strict expansions. Stop if no path exists."));
    add(SpecBuilder("search_mem_mb", "--search-mem-mb", "Search Memory Limit", C::AdvancedPerf, "Parallelism & Memory", T::Int)
            .unit("MiB").def_int(0, 0.0, 1e7)
            .desc("Limit the A* window state in MiB. Zero removes the limit."));
    add(SpecBuilder("batch_size", "--batch-size", "Nets Per Negotiation Batch", C::AdvancedPerf, "Parallelism & Memory", T::Int)
            .adv().def_int(32, 1.0, 4096.0)
            .desc("Maximum nets routed together per non-overlapping batch (1 = strictly sequential)."));
    add(SpecBuilder("parallel_astar", "--parallel-astar", "Deterministic Parallel A*", C::AdvancedPerf, "Parallelism & Memory", T::BoolFlag)
            .desc("Sharded-ownership single-CCD parallel A* for slow solo searches (> 100k expansions)."));
    add(SpecBuilder("portfolio", "--portfolio", "Deterministic Parallel Portfolio", C::AdvancedPerf, "Parallelism & Memory", T::Int)
            .def_int(1, 1.0, 16.0)
            .desc("Run N independent deterministic routing strategies concurrently and keep the best (1..16)."));
    add(SpecBuilder("portfolio_pareto", "--portfolio-pareto", "Verified Portfolio Sessions", C::AdvancedPerf, "Parallelism & Memory", T::BoolFlag)
            .adv().def_bool(false)
            .desc("Include verified sessions in the JSON report by open connections, vias and length. Keep the automatic output."));
    add(SpecBuilder("variant_portfolio", "--variant-portfolio", "Verified Route Variants", C::AdvancedPerf, "Parallelism & Memory", T::BoolFlag)
            .adv().def_bool(false)
            .desc("Compare five variants with the normal route. Keep its pad connections and reject routes with violations."));
    add(SpecBuilder("speculate", "--speculate", "Speculative Lookahead Replicas", C::AdvancedPerf, "Parallelism & Memory", T::Int)
            .adv().def_int(1, 0.0, 256.0)
            .desc("Run N-1 upcoming second-chance/repair attempts on router replicas (1 = off, 0 = auto up to 8)."));
    add(SpecBuilder("large_pages", "--large-pages", "Request OS Large Pages", C::AdvancedPerf, "Parallelism & Memory", T::BoolFlag)
            .adv()
            .desc("Request large pages (Windows MEM_LARGE_PAGES / Linux THP advice) for grid arrays."));
    add(SpecBuilder("rnd_decompose", "--rnd-decompose", "Region-Based Net Decomposition", C::AdvancedPerf, "Parallelism & Memory", T::BoolFlag)
            .adv()
            .desc("Opt-in fixed-tree region decomposition with exact-clearance seam portals on >= 500-net boards."));
    add(SpecBuilder("parallel_endgame", "--parallel-endgame", "Parallel Endgame Waves", C::AdvancedPerf, "Parallelism & Memory", T::BoolFlag)
            .adv()
            .desc("Opt-in deterministic parallel waves (up to 32 nets) for endgame and second chance."));
    add(SpecBuilder("gpu_mis", "--gpu-mis", "GPU Conflict Graph MIS", C::AdvancedPerf, "Parallelism & Memory", T::BoolFlag)
            .adv().def_bool(false)
            .desc("Use MIS for wide batches of at least 2,048 candidates. The CPU checks the GPU advice."));
    add(SpecBuilder("first_pass_at_once", "--first-pass-at-once", "First Pass All At Once", C::AdvancedPerf, "Parallelism & Memory", T::BoolFlag)
            .adv()
            .desc("Route every net of pass 1 in one parallel run instead of sequential batches."));

    add(SpecBuilder("pres_growth", "--pres-growth", "Present Congestion Growth", C::AdvancedPerf, "Search & Convergence Tuning", T::Double)
            .adv().def_dbl(1.7, 1.0, 100.0)
            .desc("Per-pass growth factor of present-sharing congestion cost (1..100)."));
    add(SpecBuilder("hist_increment", "--hist-increment", "History Cost Increment", C::AdvancedPerf, "Search & Convergence Tuning", T::Double)
            .adv().def_dbl(0.5, 0.0, 100.0)
            .desc("History cost added per conflicting cell per negotiation pass (0..100)."));
    add(SpecBuilder("astar_weight", "--astar-weight", "A* Heuristic Weight", C::AdvancedPerf, "Search & Convergence Tuning", T::Double)
            .adv().def_dbl(1.0, 0.5, 10.0)
            .desc("Weighted A* heuristic multiplier (1.0 = optimal; > 1 faster, less optimal)."));
    add(SpecBuilder("partial_negotiation", "--partial-negotiation", "Partial Connection Reroute", C::AdvancedPerf, "Search & Convergence Tuning", T::BoolFlag)
            .adv()
            .desc("Reroute only conflicting connections of a net during negotiation passes."));
    add(SpecBuilder("converge", "--converge", "Convergence Experiments", C::AdvancedPerf, "Search & Convergence Tuning", T::String)
            .adv().hint("order,handoff=8,two-phase")
            .desc("Comma-separated experiments: order, handoff=N, tail-partial=N, big-partial=N, two-phase, spread, decay, soft-margin."));
    add(SpecBuilder("pin_order", "--pin-order", "Pad Chaining Order", C::AdvancedPerf, "Search & Convergence Tuning", T::EnumChoice)
            .adv().choices({"prim", "farthest", "dsn"}, "prim")
            .desc("Pad chaining order within each net: prim (default), farthest, or dsn."));
    add(SpecBuilder("learned_potential", "--learned-potential", "Verified Local Potential", C::AdvancedPerf, "Search & Convergence Tuning", T::BoolFlag)
            .adv().desc("Use the verified local potential with the index or straight search contract."));
    add(SpecBuilder("search_contract", "--search-contract", "Deterministic Search Contract", C::AdvancedPerf, "Search & Convergence Tuning", T::EnumChoice)
            .adv().choices({"off", "index", "straight"}, "off")
            .desc("Test-only canonical tie-breaking contract: off, index, or straight."));
    add(SpecBuilder("snapshot_batch", "--snapshot-batch", "Snapshot Batch Size", C::AdvancedPerf, "Search & Convergence Tuning", T::Int)
            .adv().def_int(0, 0.0, 100000.0)
            .desc("Experimental fixed-size snapshot batching in negotiation (0 = off)."));
    add(SpecBuilder("snapshot_halve_every", "--snapshot-halve-every", "Snapshot Halve Interval", C::AdvancedPerf, "Search & Convergence Tuning", T::Int)
            .adv().def_int(0, 0.0, 100000.0)
            .desc("With --snapshot-batch, halve the batch size every P passes (0 = never)."));
    add(SpecBuilder("snapshot_apart", "--snapshot-apart", "Snapshot Box Margin Cells", C::AdvancedPerf, "Search & Convergence Tuning", T::Int)
            .adv().def_int(-1, -1.0, 100000.0)
            .desc("With --snapshot-batch, separate nets whose route boxes overlap within M cells (-1 = off)."));
    add(SpecBuilder("self_check", "--self-check", "Verify Cached Routing State", C::AdvancedPerf, "Search & Convergence Tuning", T::BoolFlag)
            .adv()
            .desc("Compare cached routing maps with fresh recalculations and stop write on mismatch."));
    add(SpecBuilder("yield_stop_exp", "--yield-stop-exp", "Marginal-Yield Expansion Cap", C::AdvancedPerf, "Search & Convergence Tuning", T::Int)
            .adv().def_int(40000000, 0.0, 9.0e18)
            .desc("With --no-wide-batch, limit expansions per conflict removed (0 = disabled)."));

    add(SpecBuilder("conflict_replay", "--conflict-replay", "Save Negotiation Conflicts", C::AdvancedPerf, "Wave Replay & Profiling", T::FilePath)
            .adv().out_path().filter("JSON (*.json)").hint("conflicts.json")
            .desc("Save conflict locations for offline review of one DSN route without a time limit."));
    add(SpecBuilder("record_wave", "--record-wave", "Record Negotiation Wave File", C::AdvancedPerf, "Wave Replay & Profiling", T::FilePath)
            .adv().out_path().filter("Wave File (*.bin;*.wave)").hint("wave1.bin")
            .desc("Write frozen occupancy maps, searches, and results of one wave to FILE."));
    add(SpecBuilder("wave_index", "--wave-index", "Recorded Wave Index", C::AdvancedPerf, "Wave Replay & Profiling", T::Int)
            .adv().def_int(1, 1.0, 1000000.0)
            .desc("1-based wave index to capture with --record-wave."));
    add(SpecBuilder("replay_wave", "--replay-wave", "Replay Recorded Wave File", C::AdvancedPerf, "Wave Replay & Profiling", T::FilePath)
            .adv().filter("Wave File (*.bin;*.wave)").hint("wave1.bin")
            .desc("Replay searches of a recorded wave file and compare results against CPU."));
    add(SpecBuilder("profile_searches", "--profile-searches", "Top Slowest Searches Count", C::AdvancedPerf, "Wave Replay & Profiling", T::Int)
            .adv().def_int(0, 0.0, 10000.0)
            .desc("List the N searches with the highest A* expansion counts in --report and stderr."));
    add(SpecBuilder("stage_hashes", "--stage-hashes", "Record Per-Stage Copper Hashes", C::AdvancedPerf, "Wave Replay & Profiling", T::BoolFlag)
            .adv()
            .desc("Include copper and airline hashes at every pipeline stage in --report."));
    add(SpecBuilder("profile_budget", "--profile-budget", "Profile Expansion Budget", C::AdvancedPerf, "Wave Replay & Profiling", T::BoolFlag)
            .adv()
            .desc("Record shared expansion pool and per-net admission statistics in --report."));
    add(SpecBuilder("profile_residual", "--profile-residual", "Profile Endgame Residual", C::AdvancedPerf, "Wave Replay & Profiling", T::BoolFlag)
            .adv()
            .desc("Record endgame, cleanup decisions, and replica costs in --report."));
    add(SpecBuilder("profile_endgame", "--profile-endgame", "Profile Serial Endgame Attempts", C::AdvancedPerf, "Wave Replay & Profiling", T::BoolFlag)
            .adv()
            .desc("Record serial seeded and whole-net endgame attempts in --report."));
    add(SpecBuilder("profile_nets", "--profile-nets", "Profile Per-Net Pass Activity", C::AdvancedPerf, "Wave Replay & Profiling", T::BoolFlag)
            .adv()
            .desc("Record window, batch, and expansions for every routed net in each pass."));
    add(SpecBuilder("profile_corridors", "--profile-corridors", "Profile Disjoint Corridors", C::AdvancedPerf, "Wave Replay & Profiling", T::BoolFlag)
            .adv()
            .desc("Record padded search corridors and 8-worker disjoint-corridor speedup bounds."));
    add(SpecBuilder("count_cost_first", "--count-cost-first", "Count Cost-First Legality Skips", C::AdvancedPerf, "Wave Replay & Profiling", T::BoolFlag)
            .adv()
            .desc("Measure A* legality tests skippable by a prior cost check (no route change)."));
    add(SpecBuilder("wave_occupancy_bound", "--wave-occupancy-bound", "Wave Occupancy Bound", C::AdvancedPerf, "Wave Replay & Profiling", T::BoolFlag)
            .adv()
            .desc("Precompute frozen class tables and report build time and bytes."));
    add(SpecBuilder("static_distance_bound", "--static-distance-bound", "Static Distance Bound", C::AdvancedPerf, "Wave Replay & Profiling", T::BoolFlag)
            .adv()
            .desc("Use exact static distances in negotiation A*. Can change routes and requires ordinary search."));
    add(SpecBuilder("count_target_failures", "--count-target-failures", "Count Failed Target Floods", C::AdvancedPerf, "Wave Replay & Profiling", T::BoolFlag)
            .adv()
            .desc("Flood from failed targets inside their search windows to bucket blocked searches."));

    // -----------------------------------------------------------------------
    // Train 14 & Train 15 additions (keep 100% synced with src/cli.cpp)
    // -----------------------------------------------------------------------
    add(SpecBuilder("hole_to_hole_other_net_um", "--hole-to-hole-other-net-um", "Different-Net Hole Spacing", C::RoutingSearch, "Clearances & Rules", T::Double)
            .unit("um")
            .def_dbl(0.0, 0.0, kMaxLengthUm)
            .desc("Drill-to-drill spacing between different nets, if larger than --hole-to-hole-um."));
    add(SpecBuilder("protect_area", "--protect-area", "Protect Area", C::RoutingSearch, "Clearances & Rules", T::RepeatableList)
            .hint("ZONE=NET")
            .desc("Protect a named KiCad rule area from foreign copper and generated pours (repeatable)."));
    add(SpecBuilder("taut_corridor", "--taut-corridor", "Taut-Corridor Shortening", C::RoutingSearch, "Post-Route Cleanup", T::BoolFlag)
            .desc("Opt-in post-route route shortening in a rule-aware corridor (off by default)."));
    add(SpecBuilder("tangent_paths", "--tangent-paths", "Tangent Paths", C::RoutingSearch, "Post-Route Cleanup", T::BoolFlag)
            .desc("Try tangents and arcs around round pads after taut shortening and fillets. Keep only shorter paths."));
    add(SpecBuilder("topological_cdt", "--topological-cdt", "Topological CDT Routing", C::RoutingSearch, "Post-Route Cleanup", T::BoolFlag)
            .desc("Try planar routes for two-pad nets. Check channel capacity before fitting curved tracks."));
    add(SpecBuilder("arc_fillets", "--arc-fillets", "Checked Arc Fillets", C::RoutingSearch, "Post-Route Cleanup", T::BoolFlag)
            .desc("Replace eligible routed corners with checked tangent arcs; native arcs go to --pcb-out and chords go to --output .ses (off by default)."));
    add(SpecBuilder("floorplan_out", "--floorplan-out", "Export Inferred Floorplan", C::PlacementFloorplan, "Floorplan & Preview", T::FilePath)
            .out_path()
            .filter("JSON (*.json)")
            .hint("floorplan.json")
            .desc("Write inferred blocks, keep-away, adjacency and part rules as an editable schema_version=1 JSON floorplan."));
    add(SpecBuilder("no_floorplan_signals", "--no-floorplan-signals", "Hide Floorplan Signals", C::PlacementFloorplan, "Floorplan & Preview", T::BoolFlag)
            .desc("Hide pin groups and bus net counts in --floorplan-svg."));
    add(SpecBuilder("layout_templates", "--layout-templates", "IC Datasheet Layout Templates", C::PlacementFloorplan, "Placement Controls", T::FilePath)
            .filter("JSON (*.json)")
            .hint("layout_templates.json")
            .desc("Apply IC datasheet layout templates during --place or --floorplan."));
    add(SpecBuilder("rule_areas", "--rule-areas", "KiCad Placement Rule Areas", C::PlacementFloorplan, "Placement Controls", T::EnumChoice)
            .choices({"soft", "hard", "off"}, "soft")
            .desc("Use KiCad 10 placement rule areas as soft block regions (default), hard fences, or ignore them."));
    add(SpecBuilder("place_designators", "--place-designators", "Place Reference Designators", C::PlacementFloorplan, "Placement Controls", T::EnumChoice)
            .choices({"on", "off"}, "on")
            .desc("Move visible silkscreen reference designators of moved parts to free positions: on (default) or off."));
    add(SpecBuilder("region_switching_analog_mm", "--region-switching-analog-mm", "Switching to Analog/RF Gap", C::PlacementFloorplan, "Region Distances", T::Double)
            .unit("mm")
            .def_dbl(8.0, 0.0, 1000.0)
            .desc("Soft region gap from switching power to analog/RF in mm (default 8, 0 disables)."));
    add(SpecBuilder("region_linear_analog_mm", "--region-linear-analog-mm", "Linear to Analog/RF Gap", C::PlacementFloorplan, "Region Distances", T::Double)
            .unit("mm")
            .def_dbl(5.0, 0.0, 1000.0)
            .desc("Soft region gap from linear power to analog/RF in mm (default 5, 0 disables)."));
    add(SpecBuilder("region_switching_clock_mm", "--region-switching-clock-mm", "Switching to Clock Gap", C::PlacementFloorplan, "Region Distances", T::Double)
            .unit("mm")
            .def_dbl(5.0, 0.0, 1000.0)
            .desc("Soft region gap from switching power to clock or high-speed regions in mm (default 5, 0 disables)."));
    add(SpecBuilder("region_digital_analog_mm", "--region-digital-analog-mm", "Digital to Analog/RF Gap", C::PlacementFloorplan, "Region Distances", T::Double)
            .unit("mm")
            .def_dbl(5.0, 0.0, 1000.0)
            .desc("Soft region gap from digital or high-speed regions to analog/RF in mm (default 5, 0 disables)."));
    add(SpecBuilder("density_profile", "--density-profile", "Copper Density Profile", C::AuditsSignoff, "Manufacturing Audits", T::FilePath)
            .filter("JSON (*.json)")
            .hint("density.json")
            .desc("Check copper density and layer symmetry against user limits in JSON."));
    add(SpecBuilder("copper_overlap", "--copper-overlap", "Copper Overlap Limits", C::AuditsSignoff, "Electrical & EMC Audits", T::FilePath)
            .filter("JSON (*.json)")
            .hint("overlap.json")
            .desc("Estimate cross-layer parallel-plate capacitance between named net pairs against pF limits in JSON."));
    add(SpecBuilder("return_cap_mhz", "--return-cap-mhz", "Return Cap Frequency", C::AuditsSignoff, "Signal Integrity", T::Double)
            .unit("MHz")
            .def_dbl(10.0, 0.0, 1e6, true)
            .desc("Frequency in MHz for stitching capacitor reactance in the advisory return-path check (default 10)."));
    add(SpecBuilder("return_cap_max_ohm", "--return-cap-max-ohm", "Return Cap Max Reactance", C::AuditsSignoff, "Signal Integrity", T::Double)
            .unit("ohm")
            .def_dbl(10.0, 0.0, 1e6, true)
            .desc("Maximum stitching capacitor reactance in ohm accepted by the advisory return-path check (default 10)."));
    add(SpecBuilder("plane_edge_h", "--plane-edge-h", "Plane Edge Limit (H)", C::AuditsSignoff, "Signal Integrity", T::Double)
            .unit("H")
            .def_dbl(3.0, 0.0, 1000.0)
            .desc("Distance limit in multiples of dielectric height H for fast signals near a reference plane edge (default 3, 0 disables)."));
    add(SpecBuilder("board_edge_h", "--board-edge-h", "Board Edge Limit (H)", C::AuditsSignoff, "Signal Integrity", T::Double)
            .unit("H")
            .def_dbl(3.0, 0.0, 1000.0)
            .desc("Distance limit in multiples of dielectric height H for fast signals near the board edge (default 3, 0 disables)."));
    add(SpecBuilder("max_parallel", "--max-parallel", "Max Parallel Run Rules", C::AuditsSignoff, "Signal Integrity", T::RepeatableList)
            .hint("CLASS:GAP1=LEN1[,GAP2=LEN2...]")
            .desc("Set up to 4 (gap, length) parallel-run limits in mm for a net class (repeatable)."));
    add(SpecBuilder("via_stub_net_um", "--via-stub-net-um", "Via Stub Net Limit", C::AuditsSignoff, "Via Stubs", T::RepeatableList)
            .hint("NET=UM")
            .desc("Set maximum via stub length in um for one net (repeatable)."));
    add(SpecBuilder("via_stub_class_um", "--via-stub-class-um", "Via Stub Class Limit", C::AuditsSignoff, "Via Stubs", T::RepeatableList)
            .hint("CLASS=UM")
            .desc("Set maximum via stub length in um for a net class (repeatable)."));
    add(SpecBuilder("backdrill_tolerance_um", "--backdrill-tolerance-um", "Backdrill Depth Tolerance", C::AuditsSignoff, "Via Stubs", T::Double)
            .unit("um")
            .def_dbl(0.0, 0.0, 1e6)
            .desc("Symmetric backdrill depth tolerance in um used in worst-case via stub checks."));
    add(SpecBuilder("passive_ratings", "--passive-ratings", "Check Passive Ratings", C::AuditsSignoff, "Passive Ratings", T::BoolFlag)
            .desc("Check capacitor voltage, resistor power and inductor current ratings against cached qualified ratings."));
    add(SpecBuilder("passive_cap_margin", "--passive-cap-margin", "Capacitor Voltage Margin", C::AuditsSignoff, "Passive Ratings", T::Double)
            .def_dbl(2.0, 1.0, 1000.0)
            .desc("Rated-to-working voltage margin factor for capacitors (assumed default 2.0, >= 1.0; implies --passive-ratings)."));
    add(SpecBuilder("passive_res_margin", "--passive-res-margin", "Resistor Power Margin", C::AuditsSignoff, "Passive Ratings", T::Double)
            .def_dbl(2.0, 1.0, 1000.0)
            .desc("Rated-to-operating power margin factor for resistors (assumed default 2.0, >= 1.0; implies --passive-ratings)."));
    add(SpecBuilder("passive_ind_margin", "--passive-ind-margin", "Inductor Current Margin", C::AuditsSignoff, "Passive Ratings", T::Double)
            .def_dbl(2.0, 1.0, 1000.0)
            .desc("Rated-to-operating current margin factor for inductors (assumed default 2.0, >= 1.0; implies --passive-ratings)."));
    add(SpecBuilder("aging_years", "--aging-years", "Capacitor Aging Horizon", C::AuditsSignoff, "PDN Impedance", T::Int)
            .unit("years").def_int(0, 0.0, 1000.0)
            .desc("Check ripple, load-step droop and impedance at nominal values, Day 1 and year N (positive integer; implies --pdn-impedance)."));
    add(SpecBuilder("pdn_cavity", "--pdn-cavity", "PDN Cavity and Load Step", C::AuditsSignoff, "PDN Impedance", T::String)
            .hint("+3V3=U1.1:U2.1:1500:10:50:3.135:3.465")
            .desc("Specify NET=LOAD:VRM[:FMAX_MHZ[:RISE_NS:HOLD_NS:VMIN:VMAX]]. Supply the rail data in the plan."));
    add(SpecBuilder("pdn_impedance", "--pdn-impedance", "Supply Rail PDN Impedance", C::AuditsSignoff, "PDN Impedance", T::BoolFlag)
            .desc("Report lumped-element supply rail impedance from 1 kHz to plane quarter-wave limit (relative comparison only, no pass/fail verdict)."));
    add(SpecBuilder("pdn_target", "--pdn-target", "PDN Target Impedance Input", C::AuditsSignoff, "PDN Impedance", T::RepeatableList)
            .hint("+3V3=3.3:0.05:0.5")
            .desc("Explicit target impedance input NET=VOLTAGE:RIPPLE:STEP (Z = V * ripple / step; relative comparison only, implies --pdn-impedance)."));

    // -----------------------------------------------------------------------
    // Post-Layout Parasitic Extraction (plan item 403)
    // -----------------------------------------------------------------------
    add(SpecBuilder("spice", "--spice", "SPICE Deck", C::AuditsSignoff, "SPICE", T::FilePath)
            .filter("SPICE (*.cir;*.spice)").desc("Run one analysis with the probes and limits in this file."));
    add(SpecBuilder("spice_schematic", "--spice-schematic", "SPICE Schematic", C::AuditsSignoff, "SPICE", T::FilePath)
            .filter("KiCad (*.kicad_sch)").desc("Read the circuit from the root schematic."));
    add(SpecBuilder("spice_pex", "--spice-pex", "SPICE PEX", C::AuditsSignoff, "SPICE", T::FilePath)
            .filter("PEX (*.spice;*.cir)").desc("Connect the extracted ports to the schematic pins."));
    add(SpecBuilder("spice_ibis", "--spice-ibis", "SPICE IBIS", C::AuditsSignoff, "SPICE", T::FilePath)
            .filter("IBIS (*.ibs)").desc("Use local buffers at extracted pins for native transient analysis."));
    add(SpecBuilder("spice_max_points", "--spice-max-points", "SPICE Point Limit", C::AuditsSignoff, "SPICE", T::Int)
            .def_int(200000, 2.0, 4000000.0).desc("Keep probe extrema within the report point limit."));
    add(SpecBuilder("spice_tune", "--spice-tune", "Tune Component", C::AuditsSignoff, "SPICE", T::String)
            .hint("R1,E24,1k,2k,bandwidth,out,1k").desc("Specify ref,series,min,max,metric,node,target."));
    add(SpecBuilder("lint_spice_model", "--lint-spice-model", "Check Model", C::AuditsSignoff, "SPICE", T::FilePath)
            .desc("Check a local model alone and write its .source.json record."));
    add(SpecBuilder("spice_engine", "--spice-engine", "SPICE Engine", C::AuditsSignoff, "SPICE", T::EnumChoice)
            .choices({"native", "ngspice", "xyce"}, "native").desc("Select the CPU solver."));
    add(SpecBuilder("sim_triage", "--sim-triage", "Simulation Triage", C::AuditsSignoff, "Signal Integrity", T::FilePath)
            .filter("JSON (*.json)").hint("request.json")
            .desc("Select a simulation method and estimate sweep costs for --pcb-in from a JSON request."));
    add(SpecBuilder("fdtd_extract", "--fdtd-extract", "FDTD Sweep", C::AuditsSignoff, "Signal Integrity", T::FilePath)
            .filter("JSON (*.json)").desc("Compare --pcb-in with a straight line. Use --output for the Touchstone file."));
    add(SpecBuilder("em_cutout", "--em-cutout", "3D EM Cutout Request", C::AuditsSignoff, "Signal Integrity", T::FilePath)
            .filter("JSON (*.json)").desc("Export copper, stackup and ports from --pcb-in. Use --report for JSON and --report-html for the viewer."));
    add(SpecBuilder("extract_pex", "--extract-pex", "Extract PEX SPICE Subcircuit", C::AuditsSignoff, "Post-Layout PEX", T::FilePath)
            .out_path()
            .filter("SPICE Subcircuit (*.spice;*.cir)")
            .hint("board_pex.spice")
            .desc("Extract post-layout parasitic R, L and C networks from --pcb-in or --input (.kicad_pcb) to a SPICE .subckt file."));
    add(SpecBuilder("pex_fmax_mhz", "--pex-fmax-mhz", "PEX Maximum Frequency", C::AuditsSignoff, "Post-Layout PEX", T::Double)
            .unit("MHz")
            .def_dbl(1000.0, 0.0, 1e6, true)
            .desc("Maximum frequency in MHz for lambda/20 mesh partitioning and skin-effect resistance (default 1000)."));
    add(SpecBuilder("pex_nets", "--pex-nets", "PEX Selected Nets", C::AuditsSignoff, "Post-Layout PEX", T::RepeatableList)
            .hint("CLK*,USB_* or @nets.txt")
            .desc("Restrict parasitic extraction to matching net names or globs (comma-separated, repeatable, or @FILE)."));
    add(SpecBuilder("pex_reduce_r_ohm", "--pex-reduce-r-ohm", "PEX R-Shorting Threshold", C::AuditsSignoff, "Post-Layout PEX", T::Double)
            .adv()
            .unit("ohm")
            .def_dbl(0.0, 0.0, 1e6)
            .desc("Opt-in passive RC reduction: short internal series resistors below N ohm while conserving total C (0 = off)."));
    add(SpecBuilder("pex_reduce_tau_ps", "--pex-reduce-tau-ps", "PEX Tau Collapse Threshold", C::AuditsSignoff, "Post-Layout PEX", T::Double)
            .adv()
            .unit("ps")
            .def_dbl(0.0, 0.0, 1e9)
            .desc("Opt-in passive RC reduction: collapse internal RC nodes with tau below N ps while conserving total C (0 = off)."));
    add(SpecBuilder("pex_no_coupling", "--pex-no-coupling", "PEX Disable Mutual Coupling", C::AuditsSignoff, "Post-Layout PEX", T::BoolFlag)
            .adv()
            .desc("Omit mutual inductance (K) and mutual coupling capacitance (CC) during parasitic extraction."));
    add(SpecBuilder("certify_gerber_netlist", "--certify-gerber-netlist", "Certify Gerber Netlist", C::FabAssembly, "Fabrication Output", T::FilePath)
            .filter("JSON (*.json)")
            .desc("Verify Gerber copper connectivity against the reference netlist from one manifest."));
    add(SpecBuilder("current_plane", "--current-plane", "Adjacent Current Plane", C::PowerPlanes, "Current & Thermal", T::RepeatableList)
            .adv()
            .hint("In1.Cu")
            .desc("Name a continuous copper plane next to a trace for IPC-2152 current-sizing estimates (repeatable)."));
    add(SpecBuilder("relax_thermal_gap", "--relax-thermal-gap", "Relax Starved Thermal Gap", C::PowerPlanes, "Thermal Reliefs", T::BoolFlag)
            .adv()
            .desc("Try 80% and 65% thermal gap at full spoke width on starved outer pads while preserving clearances."));
    add(SpecBuilder("protect_thermal_spokes", "--protect-thermal-spokes", "Protect Thermal Spokes", C::PowerPlanes, "Thermal Reliefs", T::BoolFlag)
            .adv()
            .desc("Use --pcb-in to reserve clear thermal spokes before routing. Other nets must avoid these lanes. Check the final fill with KiCad DRC."));
    add(SpecBuilder("lint_schematic", "--lint-schematic", "Lint Schematic", C::AuditsSignoff, "Schematic Checks", T::FilePath)
            .filter("KiCad Schematic (*.kicad_sch)")
            .desc("Check schematic geometry and connectivity errors on one standalone sheet."));
    add(SpecBuilder("preflight_schematic_plan", "--preflight-schematic-plan", "Preflight Schematic Plan", C::AuditsSignoff, "Schematic Checks", T::FilePath)
            .filter("JSON (*.json)")
            .desc("Check schematic geometry and block plan nets before writing a sheet."));
    add(SpecBuilder("verify_intervals", "--verify-intervals", "Verify Interval Checks", C::AuditsSignoff, "Interval Checks", T::FilePath)
            .filter("JSON (*.json)")
            .desc("Check tolerance ranges and copper capacities in one standalone JSON file."));
    add(SpecBuilder("seed_routing_plan", "--seed-routing-plan", "Seed Routing Plan Draft", C::PlacementFloorplan, "Floorplan Approval", T::BoolFlag)
            .desc("Create a version 1 pending floorplan draft from --pcb-in without routing."));
    add(SpecBuilder("require_approved_plan", "--require-approved-plan", "Require Approved Plan", C::PlacementFloorplan, "Floorplan Approval", T::FilePath)
            .filter("JSON (*.json)")
            .desc("Require a matching approved floorplan record before routing."));
    add(SpecBuilder("placement_trial", "--placement-trial", "Placement Routing Trial Budget", C::PlacementFloorplan, "Placement", T::Int)
            .adv()
            .def_int(0, 0.0, 1e9)
            .desc("Print JSON routing-trial counts for one DSN and stop at the first check after N fine expansions."));

    return out;
}

GuiOptionValue make_default_value(const GuiOptionSpec& spec) {
    GuiOptionValue v;
    v.is_set = false;
    v.bool_val = spec.default_bool;
    v.tri_val = GuiTriState::Auto;
    v.int_val = spec.default_int;
    v.double_val = spec.default_double;
    v.str_val = spec.default_string;
    return v;
}

bool value_equals_default(const GuiOptionSpec& spec, const GuiOptionValue& val) {
    switch (spec.type) {
        case GuiOptionType::BoolFlag:
            return val.bool_val == spec.default_bool;
        case GuiOptionType::TriStateFlag:
            return val.tri_val == GuiTriState::Auto;
        case GuiOptionType::EnumChoice:
        case GuiOptionType::FilePath:
        case GuiOptionType::DirPath:
        case GuiOptionType::String:
            return val.str_val == spec.default_string;
        case GuiOptionType::Int:
            return !val.is_set || val.int_val == spec.default_int;
        case GuiOptionType::Double:
            return !val.is_set || std::abs(val.double_val - spec.default_double) <= 1e-12;
        case GuiOptionType::RepeatableList:
            return val.list_val.empty();
    }
    return true;
}

int substring_match_score(std::string_view needle_lower, std::string_view hay_lower) {
    if (needle_lower.empty()) return 1;
    if (hay_lower == needle_lower) return 1000;
    const std::size_t pos = hay_lower.find(needle_lower);
    if (pos == std::string_view::npos) return 0;
    if (pos == 0) return 600;
    if (hay_lower[pos - 1] == '-' || hay_lower[pos - 1] == ' ' || hay_lower[pos - 1] == '_') return 450;
    return 300;
}

int fuzzy_match_score(std::string_view needle_lower, std::string_view hay_lower) {
    const int sub = substring_match_score(needle_lower, hay_lower);
    if (sub > 0) return sub;
    // Subsequence fuzzy match (all query characters appear in order).
    std::size_t ni = 0;
    int consecutive = 0;
    int max_consecutive = 0;
    for (std::size_t hi = 0; hi < hay_lower.size() && ni < needle_lower.size(); ++hi) {
        if (hay_lower[hi] == needle_lower[ni]) {
            ++ni;
            ++consecutive;
            max_consecutive = std::max(max_consecutive, consecutive);
        } else {
            consecutive = 0;
        }
    }
    if (ni == needle_lower.size()) {
        return 80 + max_consecutive * 15;
    }
    return 0;
}

int score_option_against_query(const GuiOptionSpec& spec, const std::vector<std::string>& terms) {
    int total = 0;
    const std::string flag_l = ascii_lower(spec.flag);
    const std::string flag_bare = flag_l.size() > 2 && flag_l[0] == '-' && flag_l[1] == '-' ? flag_l.substr(2) : flag_l;
    const std::string alias_l = ascii_lower(spec.alias_flag);
    const std::string neg_l = ascii_lower(spec.negate_flag);
    const std::string label_l = ascii_lower(spec.label);
    const std::string sum_l = ascii_lower(spec.summary);
    const std::string help_l = ascii_lower(spec.help);
    const std::string group_l = ascii_lower(spec.group);
    const std::string cat_l = ascii_lower(gui_category_label(spec.category));
    const std::string unit_l = ascii_lower(spec.unit);

    for (const auto& term : terms) {
        int best = 0;
        best = std::max(best, fuzzy_match_score(term, flag_l) * 3);
        best = std::max(best, fuzzy_match_score(term, flag_bare) * 3);
        if (!alias_l.empty()) best = std::max(best, fuzzy_match_score(term, alias_l) * 3);
        if (!neg_l.empty()) best = std::max(best, fuzzy_match_score(term, neg_l) * 2);
        best = std::max(best, fuzzy_match_score(term, label_l) * 2);
        // Require substring match on prose/group/category to avoid noisy subsequence matches.
        best = std::max(best, substring_match_score(term, group_l));
        best = std::max(best, substring_match_score(term, cat_l));
        best = std::max(best, substring_match_score(term, sum_l));
        best = std::max(best, substring_match_score(term, help_l) / 2);
        if (!unit_l.empty() && unit_l == term) best = std::max(best, 500);
        if (best == 0) return 0;
        total += best;
    }
    return total;
}

}  // namespace

const std::vector<GuiOptionSpec>& gui_option_catalog() {
    static const std::vector<GuiOptionSpec> kCatalog = build_catalog();
    return kCatalog;
}

const GuiOptionSpec* gui_find_option(std::string_view id) {
    for (const auto& spec : gui_option_catalog()) {
        if (spec.id == id) return &spec;
    }
    return nullptr;
}

const GuiOptionSpec* gui_find_option_by_flag(std::string_view flag) {
    for (const auto& spec : gui_option_catalog()) {
        if (spec.flag == flag || (!spec.alias_flag.empty() && spec.alias_flag == flag) ||
            (!spec.negate_flag.empty() && spec.negate_flag == flag)) {
            return &spec;
        }
    }
    return nullptr;
}

std::set<std::string> gui_catalog_cli_flags() {
    std::set<std::string> flags;
    for (const auto& spec : gui_option_catalog()) {
        if (!spec.flag.empty()) flags.insert(spec.flag);
        if (!spec.alias_flag.empty()) flags.insert(spec.alias_flag);
        if (!spec.negate_flag.empty()) flags.insert(spec.negate_flag);
    }
    return flags;
}

const char* gui_category_label(GuiCategory cat) {
    switch (cat) {
        case GuiCategory::QuickStart:         return "Quick Start & Inputs";
        case GuiCategory::RoutingSearch:      return "Routing & Search";
        case GuiCategory::DiffPairsLength:    return "Diff Pairs & Length Match";
        case GuiCategory::PowerPlanes:        return "Power Planes & Pours";
        case GuiCategory::PlacementFloorplan: return "Placement & Floorplan";
        case GuiCategory::AuditsSignoff:      return "Audits & Sign-Off";
        case GuiCategory::ThermalDc:          return "Thermal & DC";
        case GuiCategory::FabAssembly:        return "Fabrication & Release";
        case GuiCategory::LiveReports:        return "Live 2D/3D Viewer";
        case GuiCategory::AdvancedPerf:       return "Advanced & Performance";
    }
    return "Quick Start & Inputs";
}

const char* gui_category_short_label(GuiCategory cat) {
    switch (cat) {
        case GuiCategory::QuickStart:         return "Quick Start";
        case GuiCategory::RoutingSearch:      return "Routing";
        case GuiCategory::DiffPairsLength:    return "Diff Pairs";
        case GuiCategory::PowerPlanes:        return "Power Planes";
        case GuiCategory::PlacementFloorplan: return "Placement";
        case GuiCategory::AuditsSignoff:      return "Audits";
        case GuiCategory::ThermalDc:          return "Thermal & DC";
        case GuiCategory::FabAssembly:        return "Fab & Release";
        case GuiCategory::LiveReports:        return "Live 2D/3D";
        case GuiCategory::AdvancedPerf:       return "Advanced";
    }
    return "Quick Start";
}

const char* gui_category_description(GuiCategory cat) {
    switch (cat) {
        case GuiCategory::QuickStart:
            return "Select board inputs, session outputs, routing plans, checkpoints, and run diagnostics.";
        case GuiCategory::RoutingSearch:
            return "Configure grid pitch, clearances, negotiation passes, fanout, incremental scope, rules, and repair.";
        case GuiCategory::DiffPairsLength:
            return "Inspect or tune differential pairs, match net/group lengths or delays, guide buses, and verify swaps.";
        case GuiCategory::PowerPlanes:
            return "Synthesize automatic or explicit power planes, power-stage pours, via sharing, and ground stitching.";
        case GuiCategory::PlacementFloorplan:
            return "Run closed-loop placement, decoupling attachment, floorplan checks, previews, and revision reuse.";
        case GuiCategory::AuditsSignoff:
            return "Run whole-board electrical, SI, hygiene, net-bounds, insulation, and reference-board audits.";
        case GuiCategory::ThermalDc:
            return "Simulate loaded DC power rails, via currents, Vmin sign-off, and IPC-2152 current-driven sizing.";
        case GuiCategory::FabAssembly:
            return "Check fabricator capability profiles, Gerber connectivity, cross-format boards, BOMs, and pick-and-place.";
        case GuiCategory::LiveReports:
            return "Launch the embedded local 2D canvas and WebGL2 3D ray-traced PCB viewer during or after routing.";
        case GuiCategory::AdvancedPerf:
            return "Control worker threads, memory limits, parallel A*, portfolios, convergence tuning, and profiling.";
    }
    return "";
}

const char* gui_option_type_label(GuiOptionType type) {
    switch (type) {
        case GuiOptionType::BoolFlag:       return "bool";
        case GuiOptionType::TriStateFlag:   return "tristate";
        case GuiOptionType::EnumChoice:     return "enum";
        case GuiOptionType::Int:            return "int";
        case GuiOptionType::Double:         return "double";
        case GuiOptionType::FilePath:       return "file";
        case GuiOptionType::DirPath:        return "dir";
        case GuiOptionType::String:         return "string";
        case GuiOptionType::RepeatableList: return "list";
    }
    return "string";
}

const std::vector<GuiPresetSpec>& gui_presets() {
    static const std::vector<GuiPresetSpec> kPresets = {
        {"default_route", "Default Route", "Standard wide-batch DSN to SES route", GuiCategory::QuickStart},
        {"board_audit", "Board Audit & Sign-Off", "Whole-board impedance, SI, hygiene & HTML report", GuiCategory::AuditsSignoff},
        {"placement_route", "Placement + Route", "Closed-loop placement with decoupling & report", GuiCategory::PlacementFloorplan},
        {"diff_pairs_length", "Diff Pairs & Length Match", "Bus corridors & picosecond delay matching", GuiCategory::DiffPairsLength},
        {"thermal_dc", "Thermal & DC Analysis", "Current inference & IPC-2152 thermal sizing", GuiCategory::ThermalDc},
        {"live_3d_viewer", "Live 3D Viewer", "Interactive 2D/3D browser inspection session", GuiCategory::LiveReports},
    };
    return kPresets;
}

GuiOptionState::GuiOptionState() {
    reset_all();
}

void GuiOptionState::reset_all() {
    values_.clear();
    for (const auto& spec : gui_option_catalog()) {
        values_.emplace(spec.id, make_default_value(spec));
    }
    active_preset_ = "default_route";
}

void GuiOptionState::reset_option(std::string_view id) {
    const auto* spec = gui_find_option(id);
    if (!spec) return;
    values_[spec->id] = make_default_value(*spec);
}

const GuiOptionValue& GuiOptionState::value(std::string_view id) const {
    static const GuiOptionValue kEmpty{};
    const auto it = values_.find(id);
    return it == values_.end() ? kEmpty : it->second;
}

GuiOptionValue& GuiOptionState::mutable_value(std::string_view id) {
    auto it = values_.find(id);
    if (it != values_.end()) return it->second;
    const auto* spec = gui_find_option(id);
    auto [ins, ok] = values_.emplace(std::string(id), spec ? make_default_value(*spec) : GuiOptionValue{});
    return ins->second;
}

void GuiOptionState::set_bool(std::string_view id, bool v) {
    auto& dst = mutable_value(id);
    dst.bool_val = v;
    const auto* spec = gui_find_option(id);
    dst.is_set = spec ? (v != spec->default_bool) : v;
}

void GuiOptionState::set_tri(std::string_view id, GuiTriState v) {
    auto& dst = mutable_value(id);
    dst.tri_val = v;
    dst.is_set = (v != GuiTriState::Auto);
}

void GuiOptionState::set_int(std::string_view id, std::int64_t v) {
    auto& dst = mutable_value(id);
    dst.int_val = v;
    const auto* spec = gui_find_option(id);
    dst.is_set = spec ? (v != spec->default_int) : true;
}

void GuiOptionState::set_double(std::string_view id, double v) {
    auto& dst = mutable_value(id);
    dst.double_val = v;
    const auto* spec = gui_find_option(id);
    dst.is_set = spec ? (std::abs(v - spec->default_double) > 1e-12) : true;
}

void GuiOptionState::set_string(std::string_view id, std::string v) {
    auto& dst = mutable_value(id);
    dst.str_val = std::move(v);
    const auto* spec = gui_find_option(id);
    dst.is_set = spec ? (dst.str_val != spec->default_string) : !dst.str_val.empty();
}

void GuiOptionState::set_list(std::string_view id, std::vector<std::string> items) {
    auto& dst = mutable_value(id);
    dst.list_val = std::move(items);
    dst.is_set = !dst.list_val.empty();
}

void GuiOptionState::add_list_item(std::string_view id, std::string item) {
    std::string cleaned = trim_copy(item);
    if (cleaned.empty()) return;
    auto& dst = mutable_value(id);
    dst.list_val.push_back(std::move(cleaned));
    dst.is_set = true;
}

void GuiOptionState::remove_list_item(std::string_view id, std::size_t index) {
    auto& dst = mutable_value(id);
    if (index >= dst.list_val.size()) return;
    dst.list_val.erase(dst.list_val.begin() + static_cast<std::ptrdiff_t>(index));
    dst.is_set = !dst.list_val.empty();
}

bool GuiOptionState::is_modified(std::string_view id) const {
    const auto* spec = gui_find_option(id);
    if (!spec) return false;
    return !value_equals_default(*spec, value(id));
}

std::size_t GuiOptionState::modified_count() const {
    std::size_t n = 0;
    for (const auto& spec : gui_option_catalog()) {
        if (!value_equals_default(spec, value(spec.id))) ++n;
    }
    return n;
}

std::size_t GuiOptionState::modified_count_in_category(GuiCategory cat) const {
    std::size_t n = 0;
    for (const auto& spec : gui_option_catalog()) {
        if (spec.category == cat && !value_equals_default(spec, value(spec.id))) ++n;
    }
    return n;
}

bool GuiOptionState::apply_preset(std::string_view preset_id) {
    // Preserve user's selected board paths across preset switches so switching modes stays effortless.
    const std::string kept_in = value("input").str_val;
    const std::string kept_out = value("output").str_val;
    const std::string kept_pcb_in = value("pcb_in").str_val;
    const std::string kept_pcb_out = value("pcb_out").str_val;

    if (preset_id == "default_route") {
        reset_all();
        if (!kept_in.empty()) set_string("input", kept_in);
        if (!kept_out.empty()) set_string("output", kept_out);
        set_bool("progress", true);
        active_preset_ = "default_route";
        return true;
    }
    if (preset_id == "board_audit") {
        reset_all();
        if (!kept_pcb_in.empty()) set_string("pcb_in", kept_pcb_in);
        set_bool("audit_board", true);
        set_string("audit_json", "audit.json");
        set_string("report_html", "audit.html");
        active_preset_ = "board_audit";
        return true;
    }
    if (preset_id == "placement_route") {
        reset_all();
        if (!kept_pcb_in.empty()) set_string("pcb_in", kept_pcb_in);
        if (!kept_pcb_out.empty()) set_string("pcb_out", kept_pcb_out);
        set_string("place", "missing");
        set_string("place_decoupling", "on");
        set_int("place_rounds", 4);
        set_string("place_report", "place_report.json");
        active_preset_ = "placement_route";
        return true;
    }
    if (preset_id == "diff_pairs_length") {
        reset_all();
        if (!kept_in.empty()) set_string("input", kept_in);
        if (!kept_out.empty()) set_string("output", kept_out);
        set_bool("bus_corridors", true);
        set_bool("time_matching", true);
        add_list_item("length_group", "auto");
        set_string("length_report", "lengths.json");
        active_preset_ = "diff_pairs_length";
        return true;
    }
    if (preset_id == "thermal_dc") {
        reset_all();
        if (!kept_pcb_in.empty()) set_string("pcb_in", kept_pcb_in);
        set_bool("infer_currents", true);
        set_double("temp_rise_c", 10.0);
        set_string("report", "currents.json");
        active_preset_ = "thermal_dc";
        return true;
    }
    if (preset_id == "live_3d_viewer") {
        reset_all();
        if (!kept_in.empty()) set_string("input", kept_in);
        if (!kept_out.empty()) set_string("output", kept_out);
        if (!kept_pcb_in.empty()) set_string("pcb_in", kept_pcb_in);
        if (!kept_pcb_out.empty()) set_string("pcb_out", kept_pcb_out);
        set_bool("live", true);
        set_bool("live_hold", true);
        set_bool("progress", true);
        active_preset_ = "live_3d_viewer";
        return true;
    }
    return false;
}

std::vector<GuiFilterMatch> gui_filter_options(const GuiOptionState& state,
                                               std::string_view query,
                                               bool filter_by_category,
                                               GuiCategory category,
                                               bool show_advanced,
                                               bool modified_only) {
    const std::string q_clean = ascii_lower(trim_copy(query));
    std::vector<std::string> terms;
    {
        std::istringstream iss(q_clean);
        std::string tok;
        while (iss >> tok) terms.push_back(std::move(tok));
    }
    const bool has_query = !terms.empty();
    const auto& catalog = gui_option_catalog();
    std::vector<GuiFilterMatch> matches;
    matches.reserve(catalog.size());

    for (std::size_t idx = 0; idx < catalog.size(); ++idx) {
        const auto& spec = catalog[idx];
        const bool mod = state.is_modified(spec.id);
        if (modified_only && !mod) continue;
        if (!has_query) {
            if (filter_by_category && spec.category != category) continue;
            if (!show_advanced && spec.advanced && !mod) continue;
            matches.push_back({idx, 1});
        } else {
            const int sc = score_option_against_query(spec, terms);
            if (sc > 0) matches.push_back({idx, sc});
        }
    }

    if (has_query) {
        std::stable_sort(matches.begin(), matches.end(), [](const GuiFilterMatch& a, const GuiFilterMatch& b) {
            if (a.score != b.score) return a.score > b.score;
            return a.option_index < b.option_index;
        });
    }
    return matches;
}

static bool gui_merge_mode(const GuiOptionState& state) {
    for (const auto* id : {"merge_base", "merge_ours", "merge_theirs", "merge_out", "merge_other_base", "merge_other_ours", "merge_other_theirs", "merge_other_out", "merge_project"})
        if (!state.value(id).str_val.empty()) return true;
    return false;
}

static bool gui_card_mode(const GuiOptionState& state) {
    for (const auto* id : {"card_base", "card_head", "card_repo", "card_out"})
        if (!state.value(id).str_val.empty()) return true;
    return false;
}

std::vector<GuiValidationIssue> gui_validate_state(const GuiOptionState& state) {
    if (state.value("view_only").bool_val) {
        if (!inspect::inspection_command(gui_build_cli_args(state)))
            return {{GuiIssueSeverity::Error, "view_only", inspect::refusal}};
        auto query = state;
        query.set_bool("view_only", false);
        return gui_validate_state(query);
    }
    std::vector<GuiValidationIssue> issues;
    auto add_err = [&](std::string id, std::string msg) {
        issues.push_back({GuiIssueSeverity::Error, std::move(id), std::move(msg)});
    };
    auto add_warn = [&](std::string id, std::string msg) {
        issues.push_back({GuiIssueSeverity::Warning, std::move(id), std::move(msg)});
    };

    if (state.value("ai_npus").bool_val) {
        if (state.modified_count() != 1) add_err("ai_npus", "Use --ai-npus alone");
        return issues;
    }
    if (gui_merge_mode(state)) {
        for (const auto* id : {"merge_base", "merge_ours", "merge_theirs", "merge_out"})
            if (state.value(id).str_val.empty()) add_err(id, "Supply all four merge paths.");
        unsigned count = 0;
        for (const auto* id : {"merge_other_base", "merge_other_ours", "merge_other_theirs", "merge_other_out"})
            if (!state.value(id).str_val.empty()) ++count;
        if (count && count != 4) add_err("merge_other_out", "Supply all four companion paths.");
        if (state.modified_count() > 4u + count + state.value("merge_project").is_set +
            state.value("report").is_set + state.value("threads").is_set)
            add_err("merge_out", "Use only merge options, the report and the thread count.");
        return issues;
    }
    if (gui_card_mode(state)) {
        for (const auto* id : {"card_base", "card_head", "card_out"})
            if (state.value(id).str_val.empty()) add_err(id, "Supply both inputs and a new output directory.");
        if (state.modified_count() > 3u + !state.value("card_repo").str_val.empty() + state.value("threads").is_set)
            add_err("card_out", "Use only card options and the thread count.");
        return issues;
    }
    const auto& prompt = state.value("prompt").str_val;
    const bool project = !state.value("prompt_out").str_val.empty();
    const bool edit = !state.value("prompt_edit").str_val.empty();
    if (!prompt.empty() || project || edit) {
        if (prompt.find_first_not_of(" \t\r\n") == std::string::npos)
            add_err("prompt", "--prompt needs a non-empty board description");
        else if (state.modified_count() != 1u + project + edit)
            add_err("prompt", "Use --prompt only with --prompt-out or --prompt-edit");
        return issues;
    }
    if (!state.value("job_file").str_val.empty()) {
        if (gui_build_cli_args(state).size() != 2) add_err("job_file", "Use --job-file alone");
        return issues;
    }
    const auto& catalog = gui_option_catalog();
    for (const auto& spec : catalog) {
        const auto& val = state.value(spec.id);
        if (spec.type == GuiOptionType::Int && val.is_set) {
            const double dv = static_cast<double>(val.int_val);
            if (spec.has_min && dv < spec.min_val) {
                add_err(spec.id, spec.flag + " must be >= " + format_double_clean(spec.min_val));
            }
            if (spec.has_max && dv > spec.max_val) {
                add_err(spec.id, spec.flag + " must be <= " + format_double_clean(spec.max_val));
            }
        } else if (spec.type == GuiOptionType::Double && val.is_set) {
            if (!std::isfinite(val.double_val)) {
                add_err(spec.id, spec.flag + " must be a finite number");
            } else {
                if (spec.has_min && (spec.min_exclusive ? val.double_val <= spec.min_val : val.double_val < spec.min_val)) {
                    add_err(spec.id, spec.flag + (spec.min_exclusive ? " must be > " : " must be >= ") +
                                         format_double_clean(spec.min_val));
                }
                if (spec.has_max && val.double_val > spec.max_val) {
                    add_err(spec.id, spec.flag + " must be <= " + format_double_clean(spec.max_val));
                }
            }
        } else if (spec.type == GuiOptionType::EnumChoice && !val.str_val.empty()) {
            if (std::find(spec.choices.begin(), spec.choices.end(), val.str_val) == spec.choices.end()) {
                add_err(spec.id, spec.flag + " has unsupported choice '" + val.str_val + "'");
            }
        }
    }

    const auto& srj_in = state.value("srj_in").str_val;
    const auto& srj_out = state.value("srj_out").str_val;
    if (!srj_in.empty() || !srj_out.empty()) {
        if (srj_in.empty()) add_err("srj_in", "Select a Simple Route JSON problem.");
        const auto path = ascii_lower(srj_out);
        if (srj_out == srj_in || (!path.ends_with(".json") && !path.ends_with(".srj")))
            add_err("srj_out", "Select a separate .json or .srj file.");
        for (const auto& spec : catalog)
            if (spec.id != "srj_in" && spec.id != "srj_out" && spec.id != "threads" && state.is_modified(spec.id))
                add_err(spec.id, "Use only --threads with the SRJ files.");
        return issues;
    }

    if (std::any_of(catalog.begin(), catalog.end(), [&](const auto& spec) {
            return spec.group == "Studio render" && state.is_modified(spec.id);
        })) {
        for (const auto& spec : catalog) {
            if (spec.group != "Studio render" && spec.id != "output" && spec.id != "threads" && state.is_modified(spec.id))
                add_err(spec.id, "Use the studio renderer separately from routing and other operations.");
        }
        if (state.is_modified("focus_x") != state.is_modified("focus_y") ||
            (state.is_modified("focus_x") && state.is_modified("focus_mm")))
            add_err("focus_x", "Set both focus coordinates. Clear the focus distance.");
        if (!ascii_lower(state.value("studio_render").str_val).ends_with(".kicad_pcb"))
            add_err("studio_render", "Select a KiCad board to render.");
        const auto file = ascii_lower(state.value("output").str_val);
        if (!file.ends_with(".png") && !file.ends_with(".exr"))
            add_err("output", "Select a PNG or EXR file for the studio render.");
        if (issues.empty() && state.value("width").int_val * state.value("height").int_val > 8388608)
            add_err("width", "Use at most 8388608 pixels for the studio render.");
        return issues;
    }

    // Special numeric constraints from src/cli.cpp
    const auto& stitch = state.value("stitch_spacing_mm");
    if (stitch.is_set && stitch.double_val > 0.0 && stitch.double_val < 0.5) {
        add_err("stitch_spacing_mm", "--stitch-spacing-mm must be 0 (off) or in [0.5, 1000]");
    }

    // Format checks on structured list / string entries
    for (const auto& entry : state.value("plane").list_val) {
        if (entry.find(':') == std::string::npos) {
            add_err("plane", "--plane entry '" + entry + "' must use NET:LAYER format");
        }
    }
    for (const auto& entry : state.value("net_current").list_val) {
        if (entry.find(':') == std::string::npos) {
            add_err("net_current", "--net-current entry '" + entry + "' must use NET:CURRENT[A] format");
        }
    }
    for (const char* eq_id : {"class_width_um", "class_clearance_um", "net_width_um", "net_clearance_um", "widen_kept"}) {
        const auto* spec = gui_find_option(eq_id);
        for (const auto& entry : state.value(eq_id).list_val) {
            const auto eq = entry.rfind('=');
            double num = 0.0;
            if (eq == std::string::npos || eq == 0 || !parse_double_strict(entry.substr(eq + 1), num) || num <= 0.0) {
                add_err(eq_id, spec->flag + " entry '" + entry + "' must use NAME=POSITIVE_UM format");
            }
        }
    }
    for (const auto& entry : state.value("layer_dir").list_val) {
        try {
            LayerDirectionProfile::project().set_direction(entry);
        } catch (const std::invalid_argument& e) {
            add_err("layer_dir", "--layer-dir " + entry + ": " + e.what());
        }
    }
    for (const auto& entry : state.value("layer_cost").list_val) {
        const auto col = entry.rfind(':');
        double mult = 0.0;
        if (col == std::string::npos || col == 0 || !parse_double_strict(entry.substr(col + 1), mult) || !(mult > 0.0)) {
            add_err("layer_cost", "--layer-cost entry '" + entry + "' must use LAYER:POSITIVE_MULT");
        }
    }
    for (const auto& entry : state.value("finding_page").list_val) {
        const auto eq = entry.find('=');
        if (eq == std::string::npos || eq == 0 || lower_ext(entry.substr(eq + 1)) != ".svg") {
            add_err("finding_page", "--finding-page entry '" + entry + "' must use N=FILE.svg");
        }
    }
    if (!state.value("reroute_box").str_val.empty()) {
        const auto& bx = state.value("reroute_box").str_val;
        if (bx.rfind('@') == std::string::npos || std::count(bx.begin(), bx.end(), ',') != 3) {
            add_err("reroute_box", "--reroute-box must use NET@X0,Y0,X1,Y1 in micrometres");
        }
    }

    // Mutually exclusive flags & dependencies matching src/cli.cpp
    const bool strict_sizes = state.value("strict_sizes").bool_val;
    const bool fab_tier_set = !state.value("fab_tier").str_val.empty();
    if (strict_sizes && fab_tier_set) {
        add_err("fab_tier", "--strict-sizes cannot be combined with --fab-tier");
    }
    if (!state.value("fab_profile").str_val.empty() && !state.value("fab_limits_file").str_val.empty()) {
        add_err("fab_limits_file", "--fab-limits-file cannot be combined with --fab-profile");
    }
    if (state.value("portfolio_pareto").bool_val) {
        if (state.value("portfolio").int_val < 2 || state.value("input").str_val.empty() ||
            state.value("output").str_val.empty() || state.value("report").str_val.empty())
            add_err("portfolio_pareto", "--portfolio-pareto requires --portfolio 2..16, --input, --output and --report");
        for (const char* id : {"autoroute", "plan", "save_plan", "resume", "replay_wave", "estimate", "checkpoint",
                               "power_width_fallback", "require_complete", "swap_was_is", "place"}) {
            const auto& value = state.value(id);
            if (value.bool_val || (!value.str_val.empty() && state.is_modified(id)))
                add_err("portfolio_pareto", "--portfolio-pareto conflicts with " + gui_find_option(id)->flag);
        }
    }
    if (state.value("variant_portfolio").bool_val) {
        if (state.value("portfolio").int_val > 1)
            add_err("variant_portfolio", "Do not combine --variant-portfolio with --portfolio > 1");
        if (state.is_modified("pass_rollback"))
            add_err("variant_portfolio", "--variant-portfolio conflicts with --no-pass-rollback");
        for (const char* id : {"prune_unroutable", "parallel_astar", "global_route",
                               "bus_lane_orders", "autoroute", "plan", "resume", "save_plan", "replay_wave"}) {
            const auto& value = state.value(id);
            if (value.bool_val || !value.str_val.empty())
                add_err("variant_portfolio", "--variant-portfolio conflicts with " + gui_find_option(id)->flag);
        }
    }
    if (state.value("bus_lane_orders").bool_val && state.value("portfolio").int_val > 1) {
        add_err("bus_lane_orders", "Do not combine --bus-lane-orders with --portfolio > 1");
    }
    const bool has_record_wave = !state.value("record_wave").str_val.empty();
    const bool has_replay_wave = !state.value("replay_wave").str_val.empty();
    if (has_record_wave && has_replay_wave) {
        add_err("replay_wave", "Use --record-wave or --replay-wave, not both");
    }
    if (state.is_modified("wave_index") && !has_record_wave) {
        add_err("wave_index", "--wave-index requires --record-wave");
    }
    if (!state.value("plan_report").str_val.empty() &&
        !state.value("autoroute").bool_val && state.value("plan").str_val.empty()) {
        add_err("plan_report", "--plan-report requires --autoroute or --plan");
    }
    if (state.is_modified("reuse_variant") && state.value("reuse_layout").str_val.empty()) {
        add_err("reuse_variant", "--reuse-variant requires --reuse-layout");
    }
    if (!state.value("position_profile").str_val.empty() && state.value("position_csv").str_val.empty()) {
        add_err("position_profile", "--position-profile requires --position-csv");
    }
    if ((!state.value("bom_variant").str_val.empty() || !state.value("bom_revision").str_val.empty()) &&
        state.value("assembly_bom").str_val.empty()) {
        add_err("assembly_bom", "--bom-variant and --bom-revision require --assembly-bom");
    }

    const std::string& input = state.value("input").str_val;
    const std::string& output = state.value("output").str_val;
    const std::string& pcb_in = state.value("pcb_in").str_val;
    const std::string& pcb_out = state.value("pcb_out").str_val;
    const std::string& report = state.value("report").str_val;

    const bool importing = state.is_modified("circuit_json_in");
    if (importing || state.is_modified("circuit_json_out")) {
        const auto& circuit = state.value(importing ? "circuit_json_in" : "circuit_json_out").str_val;
        if (lower_ext(circuit) != ".json" || lower_ext(importing ? pcb_out : pcb_in) != ".kicad_pcb" ||
            state.modified_count() != (report.empty() ? 2u : 3u))
            add_err(importing ? "pcb_out" : "pcb_in", "Select one Circuit JSON file and one KiCad board.");
        if (!report.empty() && (lower_ext(report) != ".json" || report == circuit))
            add_err("report", "Select a separate JSON report.");
        return issues;
    }
    if (!state.value("preview_conflicts").str_val.empty() &&
        (state.value("estimate").bool_val || ascii_lower(gui_path_text(gui_path(report).extension())) != ".json"))
        add_err("report", "--preview-conflicts requires routing with --report FILE.json");
    if (!pcb_out.empty() && pcb_in.empty()) {
        add_err("pcb_out", "--pcb-out requires --pcb-in");
    }
    auto settings = state.value("teardrop_options").str_val;
    for (const auto& spec : teardrop_parity_option_specs()) {
        const auto& value = state.value("teardrop_" + spec.plan_key).str_val;
        if (!value.empty()) settings += (settings.empty() ? "" : ",") + spec.plan_key + "=" + value;
    }
    if (!settings.empty()) {
        if (!state.value("add_teardrops").bool_val)
            add_err("teardrop_options", "Select Add Teardrops to use these properties.");
        try {
            parse_teardrop_options(settings);
        } catch (const std::invalid_argument& e) {
            add_err("teardrop_options", e.what());
        }
    }
    if ((state.value("add_teardrops").bool_val || state.value("repair_hygiene").bool_val) &&
        (pcb_in.empty() || pcb_out.empty())) {
        add_err("pcb_out", "--add-teardrops and --repair-hygiene require both --pcb-in and --pcb-out");
    }
    if (!state.value("guide_layer").list_val.empty() && pcb_in.empty()) {
        add_err("guide_layer", "--guide-layer requires --pcb-in");
    }
    if (state.value("normalize_existing").bool_val && pcb_in.empty()) {
        add_err("normalize_existing", "--normalize-existing requires --pcb-in");
    }
    if (!state.value("closure_prior").str_val.empty() && !state.value("place_closure").bool_val)
        add_err("closure_prior", "Use --closure-prior with --place-closure.");
    if (state.value("place_closure").bool_val && state.value("place_only").bool_val)
        add_err("place_closure", "Closure needs routing.");
    if (state.value("place_only").bool_val && !state.value("bypass_loops").str_val.empty()) {
        add_err("bypass_loops", "Do not combine --bypass-loops with --place-only");
    }

    const bool inspect_hr = !state.value("inspect_hr").str_val.empty();
    const bool convert_hr = !state.value("save_hr").str_val.empty() || !state.value("export_hyp").str_val.empty() ||
                            !state.value("export_kicad").str_val.empty();
    if (inspect_hr && state.modified_count() != 1) add_err("inspect_hr", "Use --inspect-hr alone.");
    if (convert_hr && (pcb_in.empty() || state.modified_count() != 2))
        add_err("pcb_in", "Select --pcb-in and one conversion destination.");
    const bool doctor_mode = !state.value("doctor").str_val.empty();
    const bool version_mode = state.value("version").bool_val;
    const bool help_mode = state.value("help").bool_val;
    const bool list_pairs = !state.value("list_diff_pairs").str_val.empty();
    const bool facts_mode = !state.value("board_facts").str_val.empty();
    const bool price_class = !state.value("fab_price_class").str_val.empty();
    if (price_class && (pcb_in.empty() || state.modified_count() != 2))
        add_err("fab_price_class", "Use --fab-price-class with --pcb-in only.");
    const bool triage_mode = !state.value("sim_triage").str_val.empty();
    if (triage_mode && (pcb_in.empty() || state.modified_count() != 2))
        add_err("sim_triage", "Use --sim-triage with --pcb-in only.");
    const bool replay_mode = !state.value("live_replay").str_val.empty();
    if (replay_mode && state.modified_count() != 1) add_err("live_replay", "Use --live-replay alone.");
    if (!state.value("live_record").str_val.empty() && (input.empty() || output.empty() ||
        state.value("parallel_astar").bool_val || state.value("time_limit_s").double_val > 0 ||
        state.value("portfolio").int_val > 1))
        add_err("live_record", "Select one DSN route without a portfolio or parallel A*.");
    const bool live_board_mode = !state.value("live_board").str_val.empty();
    const bool gerber_mode = !state.value("inspect_gerber").str_val.empty();
    const bool gen_footprint_mode = !state.value("gen_footprint").str_val.empty();
    const auto& gerber_html = state.value("inspect_gerber_html").str_val;
    if (!state.value("check_apertures").str_val.empty() &&
        (!gerber_mode || !gerber_html.empty() || !state.value("report").str_val.empty() ||
         !state.value("fab_profile").str_val.empty()))
        add_err("check_apertures", "Select the Gerber folder. Clear the HTML, report and fabrication profile fields.");
    if (!gerber_html.empty() && (!gerber_mode || lower_ext(gerber_html) != ".html" ||
                                 !state.value("report").str_val.empty() || !state.value("fab_profile").str_val.empty()))
        add_err("inspect_gerber_html", "Select --inspect-gerber and an .html file. Clear --report and --fab-profile.");
    if (!state.value("gerber_audit").str_val.empty() && gerber_html.empty())
        add_err("gerber_audit", "Select --inspect-gerber-html for the audit overlay.");
    const bool match_mode = !state.value("match_lengths").str_val.empty();
    const bool save_plan_only = !state.value("save_plan").str_val.empty() && input.empty() && pcb_in.empty();

    if (doctor_mode && state.modified_count() > 1) {
        add_err("doctor", "Use --doctor alone without other options");
    }
    if (list_pairs && state.modified_count() > 1) {
        add_err("list_diff_pairs", "Use --list-diff-pairs alone.");
    }
    if (facts_mode && state.modified_count() > 1) {
        add_err("board_facts", "Use --board-facts alone without other options");
    }
    if (state.value("package_3d").bool_val && !gen_footprint_mode)
        add_err("package_3d", "--package-3d requires --gen-footprint");
    if (live_board_mode && lower_ext(state.value("live_board").str_val) != ".kicad_pcb" &&
        lower_ext(state.value("live_board").str_val) != ".hr" && lower_ext(state.value("live_board").str_val) != ".glb") {
        add_err("live_board", "--live-board requires a .hr, .kicad_pcb or .glb file");
    }

    const bool tdr = !state.value("tdr_net").str_val.empty();
    if (tdr && (pcb_in.empty() || !input.empty() || !output.empty() || !pcb_out.empty()))
        add_err("tdr_net", "Use --tdr-net with --pcb-in, optional --xsignals and no route output.");
    const bool audit_implied = tdr || state.value("audit_board").bool_val ||
                               state.value("aging_years").int_val > 0 ||
                               !state.value("audit_json").str_val.empty() ||
                               !state.value("report_html").str_val.empty() ||
                               !state.value("commutation_loops").str_val.empty() ||
                               !state.value("net_bounds").str_val.empty() ||
                               !state.value("insulation_domains").str_val.empty() ||
                               !state.value("xsignals").str_val.empty() ||
                               !state.value("finding_page").list_val.empty() ||
                               state.value("assembly_list").bool_val ||
                               !state.value("assembly_bom").str_val.empty() ||
                               !state.value("position_csv").str_val.empty() ||
                               !state.value("tool_access").str_val.empty() ||
                               !state.value("regulator_feedback").str_val.empty() ||
                               !state.value("emc_profile").str_val.empty() ||
                               !state.value("emc_config").str_val.empty() ||
                               !state.value("emc_json").str_val.empty() ||
                               !state.value("emc_html").str_val.empty();
    const bool supply_order = !state.value("supply_order").str_val.empty();
    if (supply_order && (pcb_in.empty() || !input.empty() || !output.empty() || !pcb_out.empty() ||
                         !state.value("dc_cases").str_val.empty() || !state.value("part_data").str_val.empty()))
        add_err("supply_order", "Use --supply-order with --pcb-in and optional --plan and report files.");
    const bool dc_mode = supply_order || !state.value("dc_cases").str_val.empty() ||
                         !state.value("thermal_figure_out").str_val.empty();
    const bool spice_mode = !state.value("spice").str_val.empty();
    const bool lint_model = !state.value("lint_spice_model").str_val.empty();
    if (lint_model && spice_mode) add_err("lint_spice_model", "Check the model separately from the deck.");
    if (!spice_mode && (state.is_modified("spice_max_points") || state.is_modified("spice_tune") ||
                        state.is_modified("spice_ibis") || state.is_modified("spice_engine") || state.is_modified("spice_schematic") ||
                        state.is_modified("spice_pex")))
        add_err("spice", "Select a deck for --spice.");
    const bool pex_mode = !state.value("extract_pex").str_val.empty();
    const bool sch_mode = !state.value("text_collisions").str_val.empty() ||
                          !state.value("sch_create").str_val.empty() ||
                          !state.value("sch_edit").str_val.empty() ||
                          !state.value("sch_sync").str_val.empty();
    if (!pex_mode && (state.is_modified("pex_fmax_mhz") || !state.value("pex_nets").list_val.empty() ||
                      state.is_modified("pex_reduce_r_ohm") || state.is_modified("pex_reduce_tau_ps") ||
                      state.value("pex_no_coupling").bool_val)) {
        add_err("extract_pex", "--pex-* options require --extract-pex");
    }
    if (pex_mode && pcb_in.empty() && input.empty()) {
        add_err("pcb_in", "--extract-pex requires --pcb-in or --input (.kicad_pcb)");
    }
    const bool place_active = state.value("place").str_val != "off" ||
                              !state.value("floorplan").str_val.empty() ||
                              !state.value("floorplan_svg").str_val.empty() ||
                              !state.value("check_heights").str_val.empty() ||
                              !state.value("check_floorplan").str_val.empty() ||
                              !state.value("reuse_layout").str_val.empty();
    const bool native_input_op = state.value("preflight").bool_val ||
                                 state.value("infer_currents").bool_val ||
                                 !state.value("part_data").str_val.empty() ||
                                 !state.value("inspect_diff_pair").str_val.empty() ||
                                 !state.value("tune_diff_pair").str_val.empty() ||
                                 !state.value("inspect_channel").str_val.empty() ||
                                 !state.value("pin_swap").list_val.empty() ||
                                 !state.value("swap_contract").str_val.empty() ||
                                 !state.value("cross_format_report").str_val.empty() ||
                                 !state.value("query_point").str_val.empty() ||
                                 !state.value("query_via_sites").str_val.empty() ||
                                 !state.value("without_parts").list_val.empty() ||
                                 state.value("without_dnp").bool_val;

    if (state.is_modified("aging_years") && state.value("aging_years").int_val <= 0)
        add_err("aging_years", "--aging-years requires a positive integer");
    if (state.value("protect_thermal_spokes").bool_val && pcb_in.empty())
        add_err("protect_thermal_spokes", "--protect-thermal-spokes requires --pcb-in.");
    const bool estimate_mode = state.value("estimate").bool_val;
    const bool land_mode = !state.value("audit_land_patterns").str_val.empty();
    if (land_mode || !state.value("trusted_brands").str_val.empty() || state.value("strict_land_patterns").bool_val) {
        if (!land_mode || state.value("trusted_brands").str_val.empty() || lower_ext(pcb_in) != ".kicad_pcb" ||
            (!output.empty() && pcb_out.empty()))
            add_err("audit_land_patterns", "Select a KiCad board, a drawing directory and a manufacturer list. Add --pcb-out to route.");
        for (const auto& spec : catalog) {
            if (state.is_modified(spec.id) && spec.id != "audit_land_patterns" && spec.id != "trusted_brands" &&
                spec.id != "strict_land_patterns" && spec.id != "pcb_in" && spec.id != "pcb_out" &&
                spec.id != "report" && spec.id != "report_html" && spec.id != "threads" &&
                spec.id != "output" && spec.id != "require_complete")
                add_err(spec.id, "This option is incompatible with --audit-land-patterns.");
        }
    }
    const bool audit_cuts_mode = state.value("audit_cuts").bool_val;
    const bool cuts_only = audit_cuts_mode && output.empty() && pcb_out.empty();
    if (state.is_modified("cut_max_gap_mm") && !audit_cuts_mode)
        add_err("cut_max_gap_mm", "--cut-max-gap-mm requires --audit-cuts");
    if (audit_cuts_mode &&
        (estimate_mode || state.value("audit_board").bool_val || !state.value("preview_conflicts").str_val.empty() ||
         (cuts_only && (state.value("autoroute").bool_val || !state.value("plan").str_val.empty() ||
                        !state.value("initial_session").str_val.empty()))))
        add_err("audit_cuts", "Use --audit-cuts alone or with a route output.");
    if (!inspect_hr && !convert_hr && !doctor_mode && !version_mode && !help_mode && !facts_mode && !price_class && !triage_mode && !list_pairs && !live_board_mode && !replay_mode &&
        !gerber_mode && !gen_footprint_mode && !sch_mode && !spice_mode && !lint_model && !match_mode && !save_plan_only) {
        if ((estimate_mode || cuts_only) && input.empty() && pcb_in.empty()) {
            add_err("input", cuts_only ? "Select --input (.dsn) or --pcb-in (.kicad_pcb) for --audit-cuts"
                                       : "Select --input (.dsn) or --pcb-in (.kicad_pcb) for --estimate");
        } else if ((audit_implied || dc_mode || pex_mode || place_active) && pcb_in.empty() && input.empty()) {
            add_err("pcb_in", "Select a native --pcb-in (.kicad_pcb) board for this workflow");
        } else if (native_input_op && input.empty()) {
            add_err("input", "Select --input board file for this native operation");
        } else if (!estimate_mode && !cuts_only && !land_mode && !audit_implied && !dc_mode && !pex_mode && !place_active && !native_input_op &&
                   !(input.empty() && !pcb_in.empty() && !pcb_out.empty())) {
            if (input.empty()) {
                add_warn("input", "Select a Specctra .dsn file in --input before running a route");
            }
            if (output.empty()) {
                add_warn("output", "Select a destination .ses file in --output before running a route");
            } else if (!input.empty() && lower_ext(input) == ".dsn" && lower_ext(output) != ".ses") {
                add_err("output", "DSN routing requires --output to end with .ses");
            }
        }
    }

    if (!input.empty() && !output.empty() && input == output) {
        add_err("output", "--output must differ from --input");
    }
    if (!input.empty() && !report.empty() && input == report) {
        add_err("report", "--report must differ from --input");
    }
    if (!pcb_in.empty() && !pcb_out.empty() && pcb_in == pcb_out) {
        add_err("pcb_out", "--pcb-out must differ from --pcb-in");
    }

    return issues;
}

bool gui_has_validation_errors(const std::vector<GuiValidationIssue>& issues) {
    for (const auto& iss : issues) {
        if (iss.severity == GuiIssueSeverity::Error) return true;
    }
    return false;
}

std::vector<std::string> gui_build_cli_args(const GuiOptionState& state) {
    std::vector<std::string> args;
    if (gui_merge_mode(state)) args.push_back("merge-driver");
    else if (gui_card_mode(state)) args.push_back("ci-card");
    for (const auto& spec : gui_option_catalog()) {
        const auto& val = state.value(spec.id);
        if (spec.id == "doctor") {
            if (val.str_val == "text") args.push_back("--doctor");
            else if (val.str_val == "json") args.push_back("--doctor=json");
            continue;
        }
        if (spec.id == "board_facts" || spec.id == "list_diff_pairs") {
            if (!val.str_val.empty()) {
                args.push_back(spec.flag);
                if (val.str_val.starts_with('-')) args.push_back("--");
                args.push_back(val.str_val);
            }
            continue;
        }
        if (value_equals_default(spec, val)) continue;

        switch (spec.type) {
            case GuiOptionType::BoolFlag:
                if (val.bool_val) {
                    args.push_back(spec.flag);
                } else if (!spec.negate_flag.empty()) {
                    args.push_back(spec.negate_flag);
                }
                break;
            case GuiOptionType::TriStateFlag:
                if (val.tri_val == GuiTriState::On) args.push_back(spec.flag);
                else if (val.tri_val == GuiTriState::Off && !spec.negate_flag.empty()) args.push_back(spec.negate_flag);
                break;
            case GuiOptionType::EnumChoice:
            case GuiOptionType::FilePath:
            case GuiOptionType::DirPath:
            case GuiOptionType::String:
                if (!val.str_val.empty()) {
                    args.push_back(spec.flag);
                    args.push_back(val.str_val);
                }
                break;
            case GuiOptionType::Int:
                if (spec.id == "threads" && val.int_val <= 0) break;
                args.push_back(spec.flag);
                args.push_back(std::to_string(val.int_val));
                break;
            case GuiOptionType::Double:
                args.push_back(spec.flag);
                args.push_back(format_double_clean(val.double_val));
                break;
            case GuiOptionType::RepeatableList:
                for (const auto& item : val.list_val) {
                    if (!item.empty()) {
                        args.push_back(spec.flag);
                        args.push_back(item);
                    }
                }
                break;
        }
    }
    return args;
}

std::string gui_quote_arg(std::string_view arg, GuiShellStyle shell) {
    auto is_plain = [](std::string_view s) {
        if (s.empty()) return false;
        for (unsigned char c : s) {
            const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                            (c >= '0' && c <= '9') || c == '-' || c == '_' ||
                            c == '.' || c == '/' || c == '\\' || c == ':' ||
                            c == '=' || c == ',' || c == '@' || c == '+';
            if (!ok) return false;
        }
        return true;
    };
    if (is_plain(arg)) return std::string(arg);

    std::string out;
    if (shell == GuiShellStyle::Posix) {
        out.push_back('\'');
        for (char c : arg) {
            if (c == '\'') out += "'\\''";
            else out.push_back(c);
        }
        out.push_back('\'');
        return out;
    }
    if (shell == GuiShellStyle::PowerShell) {
        out.push_back('\'');
        for (char c : arg) {
            if (c == '\'') out += "''";
            else out.push_back(c);
        }
        out.push_back('\'');
        return out;
    }
    // Windows cmd quoting
    out.push_back('"');
    for (char c : arg) {
        if (c == '"') out += "\\\"";
        else out.push_back(c);
    }
    out.push_back('"');
    return out;
}

std::string gui_format_cli_command(std::string_view binary,
                                   const std::vector<std::string>& args,
                                   GuiShellStyle shell) {
    std::string cmd = gui_quote_arg(binary.empty() ? "hyperroute" : binary, shell);
    for (const auto& a : args) {
        cmd.push_back(' ');
        cmd += gui_quote_arg(a, shell);
    }
    return cmd;
}

bool gui_split_command_line(std::string_view cmdline, std::vector<std::string>& out_tokens, std::string& error) {
    out_tokens.clear();
    error.clear();
    std::size_t i = 0;
    const std::size_t n = cmdline.size();
    while (i < n) {
        while (i < n && std::isspace(static_cast<unsigned char>(cmdline[i]))) ++i;
        if (i >= n) break;
        std::string tok;
        bool in_single = false;
        bool in_double = false;
        while (i < n) {
            const char c = cmdline[i];
            if (in_single) {
                if (c == '\'') {
                    if (i + 1 < n && cmdline[i + 1] == '\'') {
                        tok.push_back('\'');
                        i += 2;
                    } else {
                        in_single = false;
                        ++i;
                    }
                } else {
                    tok.push_back(c);
                    ++i;
                }
            } else if (in_double) {
                if (c == '\\' && i + 1 < n && (cmdline[i + 1] == '"' || cmdline[i + 1] == '\\')) {
                    tok.push_back(cmdline[i + 1]);
                    i += 2;
                } else if (c == '"') {
                    in_double = false;
                    ++i;
                } else {
                    tok.push_back(c);
                    ++i;
                }
            } else {
                if (std::isspace(static_cast<unsigned char>(c))) break;
                if (c == '\'') {
                    in_single = true;
                    ++i;
                } else if (c == '"') {
                    in_double = true;
                    ++i;
                } else {
                    tok.push_back(c);
                    ++i;
                }
            }
        }
        if (in_single || in_double) {
            error = "unclosed quote in command line";
            return false;
        }
        out_tokens.push_back(std::move(tok));
    }
    return true;
}

bool gui_parse_cli_args(const std::vector<std::string>& args,
                        GuiOptionState& out_state,
                        std::vector<std::string>& errors) {
    errors.clear();
    GuiOptionState parsed;
    std::size_t start = 0;
    if (!args.empty() && !args[0].empty() && args[0][0] != '-') {
        // Allow leading executable name ("hyperroute", "hyperroute.exe", path/to/hyperroute)
        const std::string lower0 = ascii_lower(gui_path_text(gui_path(args[0]).filename()));
        if (lower0 == "hyperroute" || lower0 == "hyperroute.exe") {
            start = 1;
        }
    }

    if (start < args.size() && (args[start] == "ci-card" || args[start] == "merge-driver")) ++start;
    for (std::size_t i = start; i < args.size(); ++i) {
        const std::string& a = args[i];
        if (a == "--doctor") {
            parsed.set_string("doctor", "text");
            continue;
        }
        if (a == "--doctor=json") {
            parsed.set_string("doctor", "json");
            continue;
        }
        if (a.rfind("--live=", 0) == 0) {
            std::int64_t port = 0;
            if (!parse_int64_strict(a.substr(7), port) || port < 0 || port > 65535) {
                errors.push_back("invalid port in " + a);
            } else {
                parsed.set_bool("live", true);
                parsed.set_int("live_port", port);
            }
            continue;
        }
        if (a == "--board-facts" || a == "--list-diff-pairs") {
            if (i + 1 < args.size() && args[i + 1] == "--") ++i;
            if (i + 1 >= args.size()) {
                errors.push_back(a + " requires a file path");
            } else {
                parsed.set_string(a == "--board-facts" ? "board_facts" : "list_diff_pairs", args[++i]);
            }
            continue;
        }

        const GuiOptionSpec* spec = gui_find_option_by_flag(a);
        if (!spec) {
            errors.push_back("unknown option '" + a + "'");
            continue;
        }
        const bool is_neg = (!spec->negate_flag.empty() && a == spec->negate_flag);
        switch (spec->type) {
            case GuiOptionType::BoolFlag:
                parsed.set_bool(spec->id, !is_neg);
                break;
            case GuiOptionType::TriStateFlag:
                parsed.set_tri(spec->id, is_neg ? GuiTriState::Off : GuiTriState::On);
                break;
            case GuiOptionType::EnumChoice:
            case GuiOptionType::FilePath:
            case GuiOptionType::DirPath:
            case GuiOptionType::String:
                if (i + 1 >= args.size()) {
                    errors.push_back(a + " requires a value");
                } else {
                    parsed.set_string(spec->id, args[++i]);
                }
                break;
            case GuiOptionType::Int:
                if (i + 1 >= args.size()) {
                    errors.push_back(a + " requires an integer");
                } else {
                    std::int64_t iv = 0;
                    if (!parse_int64_strict(args[++i], iv)) {
                        errors.push_back(a + " requires an integer value");
                    } else {
                        parsed.set_int(spec->id, iv);
                    }
                }
                break;
            case GuiOptionType::Double:
                if (i + 1 >= args.size()) {
                    errors.push_back(a + " requires a number");
                } else {
                    double dv = 0.0;
                    if (!parse_double_strict(args[++i], dv)) {
                        errors.push_back(a + " requires a finite numeric value");
                    } else {
                        parsed.set_double(spec->id, dv);
                    }
                }
                break;
            case GuiOptionType::RepeatableList:
                if (i + 1 >= args.size()) {
                    errors.push_back(a + " requires a value");
                } else {
                    parsed.add_list_item(spec->id, args[++i]);
                }
                break;
        }
    }

    if (errors.empty()) {
        out_state = std::move(parsed);
        return true;
    }
    return false;
}

std::string gui_serialize_preset_json(const GuiOptionState& state) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << "{\n"
      << "  \"schema_version\": " << kPresetSchemaVersion << ",\n"
      << "  \"preset\": " << json_escape(state.active_preset()) << ",\n"
      << "  \"options\": {";

    bool first = true;
    for (const auto& spec : gui_option_catalog()) {
        const auto& val = state.value(spec.id);
        if (value_equals_default(spec, val)) continue;
        o << (first ? "\n" : ",\n");
        first = false;
        o << "    " << json_escape(spec.id) << ": ";
        switch (spec.type) {
            case GuiOptionType::BoolFlag:
                o << (val.bool_val ? "true" : "false");
                break;
            case GuiOptionType::TriStateFlag:
                o << json_escape(val.tri_val == GuiTriState::On ? "on" :
                                 val.tri_val == GuiTriState::Off ? "off" : "auto");
                break;
            case GuiOptionType::EnumChoice:
            case GuiOptionType::FilePath:
            case GuiOptionType::DirPath:
            case GuiOptionType::String:
                o << json_escape(val.str_val);
                break;
            case GuiOptionType::Int:
                o << val.int_val;
                break;
            case GuiOptionType::Double:
                o << format_double_clean(val.double_val);
                break;
            case GuiOptionType::RepeatableList:
                o << "[";
                for (std::size_t idx = 0; idx < val.list_val.size(); ++idx) {
                    if (idx > 0) o << ", ";
                    o << json_escape(val.list_val[idx]);
                }
                o << "]";
                break;
        }
    }
    if (!first) o << "\n  ";
    o << "}\n}\n";
    return o.str();
}

bool gui_parse_preset_json(std::string_view json_text, GuiOptionState& out_state, std::string& error) {
    detail::JsonValue root;
    detail::StrictJsonParser parser(json_text);
    if (!parser.parse(root, error)) return false;
    if (root.kind != detail::JsonValue::Kind::Object) {
        error = "preset root must be a JSON object";
        return false;
    }

    GuiOptionState parsed;
    bool has_version = false;
    for (const auto& [k, v] : root.obj_val) {
        if (k == "schema_version") {
            if (v.kind != detail::JsonValue::Kind::Number ||
                v.num_val != static_cast<double>(kPresetSchemaVersion)) {
                error = "unsupported preset schema_version";
                return false;
            }
            has_version = true;
        } else if (k == "preset") {
            if (v.kind != detail::JsonValue::Kind::String) {
                error = "preset field must be a string";
                return false;
            }
        } else if (k == "options") {
            if (v.kind != detail::JsonValue::Kind::Object) {
                error = "options field must be a JSON object";
                return false;
            }
            for (const auto& [oid, oval] : v.obj_val) {
                const GuiOptionSpec* spec = gui_find_option(oid);
                if (!spec) {
                    error = "unknown option id '" + oid + "'";
                    return false;
                }
                switch (spec->type) {
                    case GuiOptionType::BoolFlag:
                        if (oval.kind != detail::JsonValue::Kind::Bool) {
                            error = "option '" + oid + "' must be a boolean";
                            return false;
                        }
                        parsed.set_bool(oid, oval.bool_val);
                        break;
                    case GuiOptionType::TriStateFlag:
                        if (oval.kind != detail::JsonValue::Kind::String) {
                            error = "option '" + oid + "' must be auto, on, or off";
                            return false;
                        }
                        if (oval.str_val == "auto") parsed.set_tri(oid, GuiTriState::Auto);
                        else if (oval.str_val == "on") parsed.set_tri(oid, GuiTriState::On);
                        else if (oval.str_val == "off") parsed.set_tri(oid, GuiTriState::Off);
                        else {
                            error = "option '" + oid + "' must be auto, on, or off";
                            return false;
                        }
                        break;
                    case GuiOptionType::EnumChoice:
                    case GuiOptionType::FilePath:
                    case GuiOptionType::DirPath:
                    case GuiOptionType::String:
                        if (oval.kind != detail::JsonValue::Kind::String) {
                            error = "option '" + oid + "' must be a string";
                            return false;
                        }
                        parsed.set_string(oid, oval.str_val);
                        break;
                    case GuiOptionType::Int:
                        if (oval.kind != detail::JsonValue::Kind::Number || std::floor(oval.num_val) != oval.num_val) {
                            error = "option '" + oid + "' must be an integer";
                            return false;
                        }
                        parsed.set_int(oid, static_cast<std::int64_t>(oval.num_val));
                        break;
                    case GuiOptionType::Double:
                        if (oval.kind != detail::JsonValue::Kind::Number) {
                            error = "option '" + oid + "' must be a number";
                            return false;
                        }
                        parsed.set_double(oid, oval.num_val);
                        break;
                    case GuiOptionType::RepeatableList:
                        if (oval.kind != detail::JsonValue::Kind::Array) {
                            error = "option '" + oid + "' must be an array of strings";
                            return false;
                        }
                        {
                            std::vector<std::string> items;
                            for (const auto& elem : oval.arr_val) {
                                if (elem.kind != detail::JsonValue::Kind::String) {
                                    error = "option '" + oid + "' elements must be strings";
                                    return false;
                                }
                                items.push_back(elem.str_val);
                            }
                            parsed.set_list(oid, std::move(items));
                        }
                        break;
                }
            }
        } else {
            error = "unknown preset key '" + k + "'";
            return false;
        }
    }
    if (!has_version) {
        error = "missing schema_version in preset JSON";
        return false;
    }
    out_state = std::move(parsed);
    return true;
}

}  // namespace kr
