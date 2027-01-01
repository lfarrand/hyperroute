// SPDX-License-Identifier: AGPL-3.0-or-later
#include "gui_ai_engineering.hpp"
#include "gui_dialogs.hpp"
#include "gui_runner.hpp"
#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"
#include "kr/native_board_model.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/current_infer.hpp"
#include "kr/copper_connected.hpp"
#include <cmath>
#include "kr/input_sha256.hpp"
#include "kr/ai_tool_reasoning_loop.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <random>
#include <sstream>
#include <thread>

namespace kr::gui_ai {
namespace wf = ai_workflows;
namespace fs = std::filesystem;
using std::string;
using std::to_string;

namespace {
detail::JsonValue decode(const string& text) {
    detail::JsonValue value;
    string error;
    if (!detail::StrictJsonParser(text).parse(value, error)) throw std::runtime_error(error);
    return value;
}

wf::Location anchor(const KiCadPcb& pcb, const string& ref, const string& net, std::optional<Vec2> point = {}) {
    wf::Location found;
    for (const auto& fp : pcb.footprints) {
        if (!ref.empty() && fp.reference != ref) continue;
        for (const auto& pad : fp.pads) {
            if (pad.net_name.empty() || pad.net_name != net) continue;
            if (point && (point->x != pad.position_um.x || point->y != pad.position_um.y)) continue;
            if (!found.ref.empty()) throw std::runtime_error("Several pads match. Select one physical pad.");
            found = {fp.reference, net, static_cast<int>(pad.position_um.x), static_cast<int>(pad.position_um.y)};
            if (ref.empty()) return found; // Navigation for a net-wide check.
        }
    }
    return found;
}

constexpr const char* tools[] = {"measure_switching_loop_area", "find_return_path_splits", "inspect_pad_fanout",
                                 "explain_unrouted_bottleneck", "extract_subcircuit_spice_slice"};
}

void Engineering::reset(const GuiSnapshot& snapshot, const KiCadPcb& pcb) {
    if (snapshot.design->board != pcb.raw_text) throw std::runtime_error("Board capture changed.");
    *this = {};
    revision = snapshot.revision;
    design.board = snapshot.design->board;
    project = snapshot.design->project;
    rules = snapshot.design->rules;
    insert.intent = wf::Intent::AddDecoupledLdoRail;
    insert.output_mv = 3300;
#ifdef KR_GUI_KICAD_CLI
    cli = KR_GUI_KICAD_CLI;
#endif
}

void Engineering::select(const string& ref, const string& net, int layer, std::optional<Vec2> pad) {
    selected_pad = pad;
    selected_ref = ref;
    selected_net = net;
    stage = {};
    stage.switcher = ref;
    reference = {net, {}, layer, -1};
    insert.anchor = ref;
    insert.input = net;
    plan.reset();
    review.reset();
    checks.clear();
    note.clear();
    tool.clear();
    result.clear();
    detail.clear();
    verified = false;
}

int Engineering::action_for(std::string_view name) {
    for (int i = 0; i < static_cast<int>(std::size(tools)); ++i)
        if (name == tools[i]) return i;
    return -1;
}

const char* Engineering::name(int action) {
    if (action < 0 || action >= static_cast<int>(std::size(tools))) throw std::invalid_argument("Invalid board tool");
    return tools[action];
}

void Engineering::run(int action, const std::atomic_bool* cancel) {
    verified = false;
    result.clear();
    detail.clear();
    tool = name(action);
    if (action == 0 || action == 2 || action == 4) {
        if (selected_ref.empty() || stage.switcher != selected_ref)
            throw std::runtime_error("Select one component for this measurement.");
        if (action == 0 && (stage.input_cap.empty() || stage.inductor.empty() || stage.vin_net.empty() ||
                            stage.sw_net.empty() || stage.gnd_net.empty()))
            throw std::runtime_error("Specify the capacitor, inductor, supply, switch and return nets.");
    } else {
        if (selected_net.empty() || reference.signal_net != selected_net || reference.signal_layer < 0)
            throw std::runtime_error("Select one signal net and specify its copper layer.");
        if (action == 1 && (reference.reference_net.empty() || reference.reference_layer < 0 ||
                            reference.reference_net == selected_net || reference.reference_layer == reference.signal_layer))
            throw std::runtime_error("Specify a distinct reference net and plane layer.");
    }
    ai_reasoning::ToolFixture adapter;
    adapter.spatial = [&](std::string_view name) {
        if (name != tool) throw std::invalid_argument("Unexpected tool");
        measure(action, cancel);
        ai_reasoning::Facts facts;
        facts.fields["report"] = detail;
        return facts;
    };
    const auto observation = ai_reasoning::dispatch({tool, {}}, {tool, {}, {}}, adapter);
    if (observation.error != ai_reasoning::ToolError::None) throw std::runtime_error(observation.detail);
    detail = observation.facts.fields.at("report");
    describe(action);
}

void Engineering::measure(int action, const std::atomic_bool* cancel) {
    if (cancel && *cancel) throw std::runtime_error("Stopped");
    const auto model = make_native_board_for_routing(read_kicad_input(design.board, "copilot.kicad_pcb"),
        project ? parse_kicad_project_rules(*project) : KiCadDesignRules{}, rules.value_or(""));
    if (cancel && *cancel) throw std::runtime_error("Stopped");
    const auto& board = model.board;
    const ai_spatial::Snapshot snapshot{board, input_sha256(design.board), cancel};
    if ((action == 1 || action == 3) &&
        static_cast<std::size_t>(reference.signal_layer) >= board.layers.size())
        throw std::runtime_error("Signal layer is absent from the selected board.");
    if (action == 1 && static_cast<std::size_t>(reference.reference_layer) >= board.layers.size())
        throw std::runtime_error("Reference layer is absent from the selected board.");
    if (action == 0) detail = measure_switching_loop_area(snapshot, stage);
    if (action == 1) detail = find_return_path_splits(snapshot, reference);
    if (action == 2) {
        ai_spatial::Fanout query{stage.switcher};
        if (!stage.vin_net.empty()) query.power_nets.push_back(stage.vin_net);
        if (!stage.gnd_net.empty()) query.ground_nets.push_back(stage.gnd_net);
        detail = inspect_pad_fanout(snapshot, query);
    }
    if (action == 3) {
        const auto index = board.net_index(reference.signal_net);
        if (index < 0 || board.nets.at(index).pads.size() != 2)
            throw std::runtime_error("Select a net with exactly two pads. Endpoints are missing or ambiguous.");
        const auto& net = board.nets.at(index);
        detail = explain_unrouted_bottleneck(snapshot, {net.pads.front(), net.pads.back(), reference.signal_net,
                                                        net.width / 1000, net.clearance / 1000, reference.signal_layer});
    }
    if (action == 4) detail = extract_subcircuit_spice_slice(snapshot, {{stage.switcher}});
}

void Engineering::describe(int action) {
    auto data = decode(detail).obj_val;
    if (data.at("status").str_val != "Assessed") {
        result = data.at("reason").str_val;
        return;
    }
    std::ostringstream out;
    if (action == 0) {
        out << data.at("area_mm2").num_val << " mm²  /  " << data.at("perimeter_mm").num_val << " mm";
        const auto& estimate = data.at("analytical_estimate").obj_val.at("inductance_nh");
        if (estimate.kind == kr::detail::JsonValue::Kind::Number) out << "  /  estimate " << estimate.num_val << " nH";
    } else if (action == 1) {
        const auto& splits = data.at("splits").arr_val;
        out << reference.signal_net << " over " << reference.reference_net << "  /  " << splits.size() << (splits.size() == 1 ? " split" : " splits");
        for (const auto& split : splits) out << "  /  " << split.obj_val.at("span_mm").num_val << " mm";
    } else if (action == 2) {
        out << stage.switcher << "  /  " << data.at("pins").arr_val.size() << " pins";
        for (const auto& pair : data.at("decoupling").arr_val)
            if (pair.obj_val.contains("distance_mm"))
                out << "  /  " << pair.obj_val.at("distance_mm").num_val << " mm";
    } else if (action == 3) {
        out << reference.signal_net << "  /  deficit " << data.at("deficit_mm").num_val << " mm";
    } else out << data.at("netlist").str_val;
    result = out.str();
    verified = action != 4;
}

namespace {
struct TrialDirectory {
    fs::path path = fs::temp_directory_path() / ("hr-copilot-" + to_string(std::random_device{}()));
    TrialDirectory() {
        if (!fs::create_directory(path)) throw std::runtime_error("Cannot create isolated DRC workspace");
    }
    ~TrialDirectory() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    void write(const string& name, const string& bytes) const {
        std::ofstream out(path / name, std::ios::binary);
        out << bytes;
        out.close();
        if (!out) throw std::runtime_error("Could not write private board copy");
    }
};

wf::RoutingState check(const string& cli, const GuiDesign& design, const string& bytes) {
    if (cli.starts_with("\\\\") || cli.starts_with("//") || !gui_path(cli).is_absolute())
        throw std::runtime_error("Choose the full local path to the KiCad CLI.");
    TrialDirectory trial;
    trial.write("trial.kicad_pcb", bytes);
    if (design.project) trial.write("trial.kicad_pro", *design.project);
    if (design.rules) trial.write("trial.kicad_dru", *design.rules);
    GuiProcessRunner process;
    if (!process.start(cli, {"pcb", "drc", "--format", "json", "--refill-zones", "--save-board",
                             "--output", "report.json", "trial.kicad_pcb"}, gui_path_text(trial.path)))
        throw std::runtime_error(process.snapshot().status_detail);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (process.is_running()) {
        if (std::chrono::steady_clock::now() >= deadline) {
            process.stop();
            throw std::runtime_error("KiCad DRC timed out");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    auto status = process.snapshot();
    if (status.exit_code || status.status != GuiRunStatus::Finished)
        throw std::runtime_error("KiCad DRC failed: " + (status.lines.empty() ? status.status_detail : status.lines.back()));
    std::ifstream report(trial.path / "report.json", std::ios::binary);
    auto json = decode(string{std::istreambuf_iterator<char>(report), {}}).obj_val;
    std::ifstream saved(trial.path / "trial.kicad_pcb", std::ios::binary);
    auto pcb = read_kicad_pcb(string{std::istreambuf_iterator<char>(saved), {}});
    wf::RoutingState state;
    state.board_sha256 = input_sha256(design.board);
    state.drc.rules_revision = input_sha256(design.project.value_or("")) + input_sha256(design.rules.value_or(""));
    for (const auto* field : {"violations", "unconnected_items"})
        if (json.at(field).kind != detail::JsonValue::Kind::Array) throw std::runtime_error("Invalid DRC report");
    for (const auto& issue : json.at("violations").arr_val) {
        const auto& fields = issue.obj_val;
        string ids = fields.at("description").str_val;
        for (const auto& item : fields.at("items").arr_val) ids += "/" + item.obj_val.at("uuid").str_val;
        state.drc.faults.insert({fields.at("type").str_val, ids, {}, 0, 0});
    }
    for (const auto& issue : json.at("unconnected_items").arr_val) {
        bool named = false;
        for (const auto& item : issue.obj_val.at("items").arr_val) {
            const auto& text = item.obj_val.at("description").str_val;
            for (const auto& net : pcb.nets)
                if (!net.name.empty() && text.find("[" + net.name + "]") != string::npos) {
                    state.open_nets.insert(net.name);
                    named = true;
                }
        }
        if (!named) throw std::runtime_error("DRC could not identify an open net");
    }
    state.drc.refilled_and_reloaded = true;
    state.drc.applicable_checks_passed = state.drc.faults.empty();
    state.drc.locks_preserved = true; // Candidates only append copper, never edit existing records.
    return state;
}
}

void Engineering::unblock(const GuiSnapshot& snapshot) {
    changes.clear();
    repairs.reset();
    if (snapshot.revision != revision || snapshot.design->board != design.board ||
        snapshot.design->project != project || snapshot.design->rules != rules)
        throw std::runtime_error("Board changed. Refresh first.");
    if (cli.empty()) throw std::runtime_error("Choose the local KiCad CLI for refill and DRC.");
    const auto& source = *snapshot.design;
    const auto before = check(cli, source, source.board);
    const auto model = make_native_board_for_routing(read_kicad_input(source.board, "trial.kicad_pcb"),
        source.project ? parse_kicad_project_rules(*source.project) : KiCadDesignRules{}, source.rules.value_or(""));
    const auto& board = model.board;
    std::map<string, wf::OpenNet> diagnostics;
    for (const auto& name : before.open_nets) {
        const auto i = board.net_index(name);
        if (i < 0 || board.nets.at(i).pads.size() != 2 || board.layers.size() < 2) continue;
        const auto& net = board.nets.at(i);
        const auto& a = board.pads.at(net.pads.front());
        const auto& z = board.pads.at(net.pads.back());
        if (a.pos.x != z.pos.x && a.pos.y != z.pos.y) continue;
        auto& cmd = changes[name];
        cmd.base_revision = revision;
        KiCadSegment trace;
        trace.start_um = {a.pos.x, -a.pos.y};
        trace.end_um = {z.pos.x, -z.pos.y};
        trace.net_name = name;
        const auto* native_net = model.pcb.find_net(name);
        if (!native_net) { changes.erase(name); continue; }
        trace.net_id = native_net->id;
        trace.layer = board.layers.back().name;
        trace.width_um = net.width > 0 ? net.width : board.default_width;
        cmd.edits.add_segments.push_back(trace);
        diagnostics[name].allow_layer_change = true;
    }
    repairs = wf::plan_unblock_repairs(source.board, before, diagnostics, {}, [&](const wf::Repair& repair) {
        const auto bytes = model.pcb.write_with_edits(changes.at(repair.net).edits);
        return check(cli, source, bytes);
    });
    note = "Open nets " + to_string(before.open_nets.size()) + " · verified bridges " +
           to_string(repairs->ranked.size()) + " · rejected " + to_string(repairs->rejected.size());
    if (!before.drc.faults.empty()) note += " · resolve existing DRC issues before bridging";
}

void Engineering::preview_insert() {
    design.domains = {{insert.input, input_mv}, {insert.ground, 0}};
    if (insert.intent == wf::Intent::AddCanTransceiverProtection) design.domains[insert.output] = input_mv;
    plan = wf::plan_codesign_insertion(design, insert, [&](std::string_view role) { return parts.at(string(role)); });
}
bool Engineering::stage_insert() {
    return plan && wf::stage_insertion(design, insert, [&](std::string_view role) {
        return parts.at(string(role));
    }, *plan, true);
}

namespace {
using Guide = AiRoutingGuidance;

bool supply(const string& net) {
    return net == "VIN" || net.starts_with("VCC") || net.starts_with("VDD") ||
           parse_rail_name_voltage(net).voltage_v.value_or(0) > 0;
}

// Associate each grounded bypass capacitor with the nearest IC on the same rail.
struct Bypass {
    std::size_t cap, power, ground, chip, vdd, gnd;
};
std::vector<Bypass> bypasses(const KiCadPcb& pcb, const AiWatchController::Pass* pass = nullptr) {
    std::vector<Bypass> result;
    const auto& parts = pcb.footprints;
    for (std::size_t i = 0; i < parts.size() && (!pass || !pass->cancelled()); ++i) {
        const auto& cap = parts[i];
        if (cap.dnp || !cap.reference.starts_with('C') || cap.pads.size() != 2) continue;
        const std::size_t g = cap.pads[0].net_name == "GND" ? 0 : 1;
        const auto& power = cap.pads[1 - g];
        if (cap.pads[g].net_name != "GND" || !supply(power.net_name)) continue;
        double best = std::numeric_limits<double>::infinity();
        std::optional<Bypass> pair;
        for (std::size_t j = 0; j < parts.size(); ++j) {
            const auto& chip = parts[j];
            if (chip.dnp || !chip.reference.starts_with('U')) continue;
            auto ground = std::ranges::find(chip.pads, "GND", &KiCadPad::net_name);
            if (ground == chip.pads.end()) continue;
            for (std::size_t k = 0; k < chip.pads.size(); ++k) {
                if (chip.pads[k].net_name != power.net_name) continue;
                const double d = norm(chip.pads[k].position_um - power.position_um);
                if (d >= best) continue;
                best = d;
                pair = Bypass{i, 1 - g, g, j, k, static_cast<std::size_t>(ground - chip.pads.begin())};
            }
        }
        if (pair) result.push_back(*pair);
    }
    return result;
}

AiWatchController::Pass inspect(AiWatchController::Pass pass, const GuiDesign& design) {
    const auto pcb = read_kicad_pcb(design.board, UnknownBoardToken::Preserve);
    for (const auto& pair : bypasses(pcb, &pass)) {
        if (pass.cancelled()) return pass;
        const auto& cap = pcb.footprints[pair.cap];
        const auto& chip = pcb.footprints[pair.chip];
        const auto& pin = chip.pads[pair.vdd];
        pass.decoupling(cap.reference, chip.reference + "." + pin.pad_number,
                        cap.pads[pair.power].position_um, pin.position_um);
    }
    for (const auto& hot : pcb.footprints) {
        if (pass.cancelled()) return pass;
        if (hot.dnp || (hot.library_id.find("TO-220") == string::npos &&
                        hot.library_id.find("D2PAK") == string::npos)) continue;
        for (const auto& part : pcb.footprints)
            if (!part.dnp && (part.reference.starts_with('Y') || part.reference.starts_with("RT")))
                pass.thermal(hot.reference, part.reference, hot.position_um, part.position_um);
    }
    const auto layers = pcb.copper_layer_names();
    for (const auto& zone : pcb.zones) {
        if (zone.net_name != "GND" || zone.is_keepout || layers.size() < 2) continue;
        for (const auto& ring : zone.cutouts_um) {
            // The Watch solver accepts axis-aligned boxes only. A polygon's
            // bounding box alone is not evidence of a return discontinuity.
            if (ring.size() != 4) continue;
            Box box;
            for (auto p : ring) box.add(p);
            bool rect = box.x0 < box.x1 && box.y0 < box.y1;
            for (std::size_t i = 0; i < 4; ++i) {
                const auto a = ring[i], b = ring[(i + 1) % 4];
                rect &= (a.x == b.x) != (a.y == b.y);
                rect &= (a.x == box.x0 || a.x == box.x1) && (a.y == box.y0 || a.y == box.y1);
            }
            if (!rect) continue;
            for (const auto& trace : pcb.segments) {
                if (pass.cancelled()) return pass;
                if (!((trace.layer == layers.front() && zone.on_layer(layers[1])) ||
                      (trace.layer == layers.back() && zone.on_layer(layers[layers.size() - 2])))) continue;
                const auto& net = trace.net_name;
                pass.return_path(net, trace.start_um, trace.end_um, box,
                                 net.find("CLK") != string::npos || net.starts_with("USB"));
            }
        }
    }
    return pass;
}
}

void Engineering::red_team() {
    using D = wf::Discipline;
    review.reset();
    checks.clear();
    const auto model = make_native_board_for_routing(read_kicad_input(design.board, "review.kicad_pcb"));
    const auto& pcb = model.pcb;
    const auto& board = model.board;
    if (selected_ref.empty() || selected_net.empty())
        throw std::runtime_error("Select a connected pad to anchor the board review.");
    auto at = anchor(pcb, selected_ref, selected_net, selected_pad);
    if (at.ref.empty()) throw std::runtime_error("The selected pad is no longer connected.");

    // Report the scope of what was actually checked. A routed clock says nothing
    // about startup margin, and an identified BOM item may still be obsolete.
    std::set<string> rails, clocks, connectors;
    std::size_t populated = 0, missing = 0;
    for (const auto& fp : pcb.footprints) {
        if (fp.dnp) continue;
        if (!fp.exclude_from_bom) {
            ++populated;
            if (fp.reference.empty() || fp.value.empty() || fp.mpn.empty()) ++missing;
        }
        for (const auto& pad : fp.pads) {
            const auto& net = pad.net_name;
            if (net.empty()) continue;
            if (supply(net)) rails.insert(net);
            if ((fp.reference.starts_with('Y') && net != "GND" && !supply(net)) ||
                net.find("XTAL") != string::npos || net.find("CLK") != string::npos ||
                net.find("OSC") != string::npos) clocks.insert(net);
            if (fp.reference.starts_with('J') || fp.reference.starts_with('P')) connectors.insert(net);
        }
    }
    if (populated)
        checks[D::BomAndObsolescence] = {at, "BOM coverage", to_string(missing) + " of " + to_string(populated) +
            " fitted parts lack reference, value or MPN. Check availability separately."};

    RouteResult copper;
    copper.nets.resize(board.nets.size());
    auto continuity = [&](D d, const auto& names, const string& label) {
        std::size_t tested = 0, gaps = 0;
        string focus_net;
        for (const auto& net : names) {
            const int index = board.net_index(net);
            if (index < 0 || board.nets[index].pads.size() < 2) continue;
            ++tested;
            if (focus_net.empty()) focus_net = net;
            if (!copper_connected(board, copper, index, true)) {
                if (!gaps) focus_net = net;
                ++gaps;
            }
        }
        if (tested) checks[d] = {anchor(pcb, {}, focus_net), label, to_string(tested - gaps) + " of " +
            to_string(tested) + " nets joined by pads, tracks and vias. Check remaining paths through pours or arcs."};
    };
    continuity(D::PowerTree, rails, "Rail continuity");
    continuity(D::CrystalStartupMargin, clocks, "Clock routing");

    double farthest = -1;
    for (const auto& pair : bypasses(pcb)) {
        const auto& cap = pcb.footprints[pair.cap];
        const auto& chip = pcb.footprints[pair.chip];
        const auto& pin = chip.pads[pair.vdd];
        const auto distance = norm(cap.pads[pair.power].position_um - pin.position_um);
        if (!std::isfinite(distance) || distance <= farthest) continue;
        farthest = distance;
        std::ostringstream text;
        text << "Largest bypass gap " << cap.reference << " to " << chip.reference << "." << pin.pad_number
             << " is " << distance / 1000 << " mm. Watch target " << WatchPreferences{}.decoupling_target_mm << " mm.";
        checks[D::DecouplingPlacement] = {anchor(pcb, cap.reference, pin.net_name, cap.pads[pair.power].position_um), "Decoupling proximity", text.str()};
    }

    double lowest = std::numeric_limits<double>::infinity();
    for (const auto& trace : pcb.segments) {
        if (!connectors.contains(trace.net_name)) continue;
        const auto capacity = ampacity_for_layer_a(trace.width_um, pcb.stackup, trace.layer,
                                                  trace.layer == "F.Cu" || trace.layer == "B.Cu");
        if (!capacity.resolved || !(capacity.current_a < lowest)) continue;
        lowest = capacity.current_a;
        std::ostringstream text;
        text << "Lowest trace estimate " << lowest << " A at " << capacity.assumptions.delta_t_c
             << " C rise, " << capacity.assumptions.finished_thickness_um << " um copper. Verify load and contact rating.";
        checks[D::ConnectorAmpacity] = {anchor(pcb, {}, trace.net_name), "Connector trace ampacity", text.str()};
    }
    review = wf::run_red_team_review(design.board, at, [&](wf::Discipline d, const KiCadPcb&, auto sha) {
        std::vector<wf::Measurement> evidence;
        if (d == wf::Discipline::ReturnPathContinuity && at.net == reference.signal_net && !reference.reference_net.empty()) {
            run(1);
            if (verified) {
                const auto count = decode(detail).obj_val.at("splits").arr_val.size();
                evidence.push_back({at, static_cast<int>(count), 0, wf::Provenance::VerifiedBySolver, string(sha), tool, 0});
            }
        }
        return evidence;
    });
}

void LiveWatch::tick(const GuiDocument& doc, std::uint64_t now, GuiGhostReview* ghost) {
    review = ghost;
    const auto dir = doc.path().parent_path();
    const auto sheet = fs::path(doc.path()).replace_extension(".kicad_sch");
    auto modified = [](const fs::path& file) {
        return fs::exists(file) ? fs::last_write_time(file) : fs::file_time_type::min();
    };
    const auto contract = modified(dir / ai_design::intent_filename);
    const bool active = contract != fs::file_time_type::min();
    const auto safety = active ? modified(dir / ai_design::insulation_filename) : fs::file_time_type{};
    const auto fw = active ? modified(dir / "pinmux.c") : fs::file_time_type{};
    const auto sch = active ? modified(sheet) : fs::file_time_type{};
    const auto rev = active && ghost ? ghost->sheet_revision() : 0;
    if (!generation || board_path != doc.path() || board_revision != doc.revision() ||
        safety != safety_time || contract != contract_time || fw != firmware_time || sch != sheet_time || rev != sheet_revision) {
        if (board_path != doc.path() || contract != contract_time) {
            previous.reset();
            checked.reset();
            if (board_path != doc.path()) status.clear();
        }
        board_path = doc.path();
        board_revision = doc.revision();
        sheet_revision = rev;
        contract_time = contract;
        safety_time = safety;
        firmware_time = fw;
        sheet_time = sch;
        controller.edit(++generation, now, {-1e12, -1e12, 1e12, 1e12});
    }
    if (task.valid() && task.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        auto pass = task.get();
        if (!discard_pending && pass.revision() == generation && controller.publish(std::move(pass))) {
            previous = std::move(checked);
            checked = std::move(pending);
        }
        discard_pending = false;
    }
    if (!task.valid()) {
        if (auto pass = controller.begin_pass(now, active)) {
            pending = std::make_shared<Check>();
            if (active && ghost) pending->revision.schematic = ghost->watch_sheet();
            task = std::async(std::launch::async, [job = std::move(*pass), design = doc.snapshot().design,
                work = pending, active, dir, sheet, solve = solver]() mutable {
                if (active) {
                    auto& revision = work->revision;
                    revision.board = design->board;
                    try {
                        auto pins = ai_design::IntentContract::load(dir);
                        auto inputs = ai_design::local_inputs(dir);
                        revision.firmware = std::move(inputs.firmware);
                        revision.insulation = std::move(inputs.insulation);
                        if (revision.schematic.empty() && fs::exists(sheet)) {
                            std::ifstream data(sheet, std::ios::binary);
                            std::ostringstream text;
                            text << data.rdbuf();
                            if (!text || data.bad()) throw std::runtime_error("Cannot read the schematic.");
                            revision.schematic = text.str();
                        }
                        work->results = ai_design::watch_intent(pins, revision, solve);
                        ai_design::submit_intent(job, work->results);
                    } catch (const std::exception& e) {
                        work->error = e.what();
                    }
                }
                return inspect(std::move(job), *design);
            });
        }
    }
    report = controller.report(now);
    if (checked && !report.badge.stale_revision) {
        const auto* verified = review ? review->verified_intent() : nullptr;
        for (auto& [key, item] : checked->results) {
            if (!item.pill) continue;
            if (verified && verified->id == key &&
                verified->before.verification_sha256 == item.verification_sha256)
                item.pill->fix = verified->before.pill->fix;
            else item.pill->fix.reset();
        }
    }
    if (report.badge.stale_revision) {
        report.advisories.clear();
        report.badge = {0, 0, 0, true};
    }
}

void LiveWatch::card() {
    if (!ImGui::TreeNode("Pin a requirement")) return;
    ImGui::InputText("Requirement ID", &id);
    ImGui::InputTextWithHint("English", "Keep VDD ripple at most 25 mV", &sentence);
    constexpr const char* choices[] = {"voltage", "ripple", "drop", "current", "creepage",
        "clearance", "junction", "case", "ambient", "RF", "analog", "pinmux", "delay", "boot",
        "window", "derated"};
    ImGui::Combo("Metric", &metric, choices, IM_ARRAYSIZE(choices));
    ImGui::InputText("Net, class, part or port", &object);
    constexpr const char* fields[] = {"mV", "mV", "mV", "mA", "nm per STANDARD at N mV",
        "nm per STANDARD at N mV", "mC", "mC", "mC", "ZONE on LAYER from X Y to X Y nm",
        "ZONE on LAYER from X Y to X Y nm", "Signal", "us", "high or low", "MIN and MAX mV",
        "mA at N percent"};
    ImGui::InputText(fields[metric], &value);
    const bool structured = ImGui::Button("Pin card");
    const bool english = ImGui::Button("Pin English");
    if (structured || english) {
        try {
            using ai_design::IntentContract;
            auto pin = [&] {
                if (english) return IntentContract::english(id, sentence);
                if (object.empty() || object.find_first_of(" \r\n\t") != string::npos)
                    throw std::invalid_argument("Enter one object.");
                if (metric == 0) {
                    ai_design::Requirement r;
                    r.id = id;
                    r.object = object;
                    size_t used = 0;
                    r.limit = std::stoll(value, &used);
                    if (used != value.size()) throw std::invalid_argument("Enter millivolts.");
                    return IntentContract::card(r);
                }
                constexpr const char* prefixes[] = {"", "ripple at most ", "drop at most ", "current at most ",
                    "creepage at least ", "clearance at least ", "junction at most ", "case at most ",
                    "ambient at most ", "outside RF ", "outside analog ", "pinmux at ", "delay at least ",
                    "boot at ", "voltage between ", "current at most "};
                const bool unit = metric <= 3 || (metric >= 6 && metric <= 8) || metric == 12;
                const auto text = "Keep " + object + " " + prefixes[metric] + value +
                                  (unit ? " " + string(fields[metric]) : "");
                auto result = IntentContract::english(id, text);
                if (static_cast<int>(result.pins().at(id).metric) != metric)
                    throw std::invalid_argument("Check the metric and its units.");
                return result;
            }();
            pin.append_to(board_path.parent_path());
            status = "Saved " + id;
        } catch (const std::exception& e) {
            status = e.what();
        }
    }
    ImGui::TextWrapped("%s", status.c_str());
    ImGui::TreePop();
}

void LiveWatch::overlay(std::uint64_t now, float header_height) const {
    if (report.badge.stale_revision || !checked) return;
    const auto* viewport = ImGui::GetMainViewport();
    auto* list = ImGui::GetForegroundDrawList();
    const float pad = ImGui::GetStyle().FramePadding.x;
    float y = viewport->WorkPos.y + header_height + pad;
    for (const auto& pill : controller.inline_pills(now)) {
        if (pill.rule != "Intent Drift") continue;
        const auto size = ImGui::CalcTextSize(pill.note.c_str());
        const float right = viewport->WorkPos.x + viewport->WorkSize.x - pad;
        const float left = std::max(viewport->WorkPos.x, right - size.x - 4 * pad);
        list->AddRectFilled({left, y}, {right, y + size.y + 2 * pad},
                            ImGui::GetColorU32(ImGuiCol_FrameBg), size.y * .5f);
        list->AddText({left + 2 * pad, y + pad}, ImGui::GetColorU32(ImGuiCol_Text), pill.note.c_str());
        y += size.y + 3 * pad;
    }
}

void LiveWatch::draw(std::uint64_t now) {
    const auto label = report.badge.stale_revision ? "Watch  ...###Watch" :
        "Watch  " + to_string(report.advisories.size()) + "###Watch";
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, ImGui::GetFrameHeight() * .5f);
    if (ImGui::Button(label.c_str())) expanded = !expanded;
    ImGui::PopStyleVar();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Verified advisories · click to expand");
    if (!report.badge.stale_revision && checked) {
        if (!checked->error.empty()) ImGui::TextWrapped("Intent unassessed. %s", checked->error.c_str());
        if (!expanded) {
            for (const auto& pill : controller.inline_pills(now))
                if (pill.rule == "Intent Drift") ImGui::TextWrapped("%s", pill.note.c_str());
        }
    }
    if (!expanded) return;
    card();
    if (!report.badge.stale_revision && checked) {
        for (const auto& [key, item] : checked->results)
            if (item.assessment == ai_design::Assessment::Unassessed)
                ImGui::TextWrapped("%s unassessed. %s", key.c_str(), item.reason.c_str());
    }
    int i = 0;
    for (const auto& row : report.advisories) {
        ImGui::PushID(++i);
        ImGui::TextWrapped("%s  /  %s", row.object.c_str(), row.note.c_str());
        if (row.rule == "Intent Drift" && review && previous && checked &&
            previous->results.contains(row.object) &&
            previous->results.at(row.object).assessment == ai_design::Assessment::Pass) {
            const auto& a = previous->revision;
            const auto& b = checked->revision;
            const auto& pill = checked->results.at(row.object).pill;
            if (pill && pill->fix) {
                ImGui::TextWrapped("Verified Ghost Fix %.12s", pill->fix->handle.c_str());
            } else if (a.firmware == b.firmware && a.insulation == b.insulation &&
                       (a.board != b.board) != (a.schematic != b.schematic) &&
                       ImGui::Button("Check previous revision as Ghost Fix")) {
                const bool pcb = a.board != b.board;
                review->request(pcb ? GhostDomain::Copper : GhostDomain::Schematic,
                                pcb ? a.board : a.schematic, row.object, solver);
            }
        }
        if (ImGui::Button("Snooze 10 min")) controller.mute(row.rule, row.object, now + 600000);
        ImGui::SameLine();
        if (ImGui::Button("Dismiss")) controller.mute(row.rule, row.object);
        ImGui::PopID();
    }
}

void PlacementCards::suggest(const GuiSnapshot& snapshot, Guide::PlacementProgress* progress) {
    if (progress && progress->cancel) return;
    const auto& design = *snapshot.design;
    auto pcb = read_kicad_pcb(design.board, UnknownBoardToken::Preserve);
    auto rules = design.project ? parse_kicad_project_rules(*design.project) : KiCadDesignRules{};
    if (design.rules) rules.custom_rules = parse_kicad_dru_rules(*design.rules);
    if (progress && progress->cancel) return;
    board = build_placer_board_from_placement(extract_placement_board(pcb), pcb, &rules);
    std::map<string, Guide::Pad> previous;
    std::vector<Guide::Edge> edges;
    std::vector<Guide::DecouplingPair> pairs;
    std::map<std::size_t, std::size_t> indices;
    for (std::size_t i = 0; i < board.parts.size(); ++i) {
        const auto& part = board.parts[i];
        if (part.source_order) indices[*part.source_order] = i;
        for (std::size_t j = 0; j < part.pins.size(); ++j) {
            const auto& net = part.pins[j].net_name;
            if (net.empty()) continue;
            if (previous.contains(net)) edges.push_back({previous.at(net), {i, j}});
            previous[net] = {i, j};
        }
    }
    for (const auto& p : bypasses(pcb)) {
        if (!indices.contains(p.cap) || !indices.contains(p.chip)) continue;
        const auto a = indices.at(p.cap), b = indices.at(p.chip);
        if (board.parts[a].pins.size() != pcb.footprints[p.cap].pads.size() ||
            board.parts[b].pins.size() != pcb.footprints[p.chip].pads.size()) continue;
        pairs.push_back({{{a, p.power}, {b, p.vdd}}, {{a, p.ground}, {b, p.gnd}}});
    }
    moves = Guide::propose_placement_improvements(board, edges, pairs, {}, progress);
    revision = snapshot.revision;
}

std::string PlacementCards::preview(const GuiDocument& doc, std::size_t index) const {
    if (doc.preview() || revision != doc.revision()) throw std::logic_error("Placement revision changed.");
    const auto& move = moves.at(index);
    const auto snapshot = doc.snapshot();
    const auto& text = snapshot.design->board;
    const auto pcb = read_kicad_pcb(text, UnknownBoardToken::Preserve);
    auto trial = board;
    for (const auto& c : move.changes) {
        auto& part = trial.parts.at(c.part);
        part.pos_um = c.after.pos_um;
        part.angle_deg = c.after.angle_deg;
    }
    const auto edits = extract_placement_moves(extract_placement_board(pcb), trial);
    if (edits.size() != move.changes.size()) throw std::runtime_error("Ambiguous placement changes.");
    auto result = apply_placement_moves_to_pcb_text(text, edits);
    if (!result.ok) throw std::runtime_error(result.errors.empty() ? "Placement refused." : result.errors.front());
    const auto after = read_kicad_pcb(result.pcb_text, UnknownBoardToken::Preserve);
    GuiCommand cmd;
    cmd.base_revision = revision;
    for (std::size_t i = 0; i < pcb.footprints.size(); ++i) {
        const auto& a = pcb.footprints[i];
        const auto& b = after.footprints.at(i);
        const auto raw = result.pcb_text.substr(b.byte_start, b.byte_end - b.byte_start);
        if (text.compare(a.byte_start, a.byte_end - a.byte_start, raw))
            cmd.edits.replace_top_level_raw.emplace_back(a.top_level_index, raw);
    }
    if (cmd.edits.replace_top_level_raw.size() != edits.size()) throw std::runtime_error("Placement mismatch.");
    return pcb.write_with_edits(cmd.edits);
}

void PlacementCards::draw(const GuiDocument& doc, GuiGhostReview& review) {
    if (revision != doc.revision()) return;
    if (moves.empty()) ImGui::TextWrapped("No legal improvement found.");
    for (std::size_t i = 0; i < moves.size(); ++i) {
        const auto& card = moves[i];
        ImGui::PushID(static_cast<int>(i));
        ImGui::Text("Ghost move #%zu   /   %s", i + 1, board.parts[card.changes.front().part].ref.c_str());
        ImGui::TextWrapped("HPWL %+.2f mm   ·   Crossings %+lld   ·   Loop %+.2f nH",
            card.hpwl_delta_mm, static_cast<long long>(card.crossing_delta), card.loop_inductance_delta_nh);
        if (!doc.preview() && ImGui::Button("Preview")) {
            ImGui::PopID();
            review.request(GhostDomain::Placement, preview(doc, i));
            return;
        }
        ImGui::PopID();
    }
}

fs::path write_review(const DesignReviewInput& input, const fs::path& folder) {
    const auto pack = export_design_review_pack(input);
    if (!verify_design_review_pack(pack)) throw std::runtime_error("Review manifest verification failed.");
    const auto name_base = "review-" + pack.manifest_sha256.substr(0, 12);
    auto output = folder / name_base;
    for (unsigned revision = 2; !fs::create_directory(output); ++revision)
        output = folder / (name_base + "-rev" + to_string(revision));
    auto write = [&](const char* name, const string& data) {
        std::ofstream file;
        file.exceptions(std::ios::badbit | std::ios::failbit);
        file.open(output / name, std::ios::binary);
        file << data;
        file.close();
    };
    write("review.html", pack.html);
    write("review.md", pack.markdown);
    write("review.json", pack.json);
    write("manifest.json", pack.manifest);
    return output;
}

void Engineering::draw(GuiDocument& doc, GuiGhostReview* ghost, const std::function<void(const string&, bool)>& jump,
                       const std::function<void()>& live_review, const std::function<void(int)>& submit) {
    auto action = [&](const char* label, auto fn) {
        if (ImGui::Button(label)) {
            note.clear();
            try { fn(); }
            catch (const std::exception& e) { note = e.what(); }
        }
    };
    ImGui::SeparatorText("Board tools");
    if (ghost) action("Optimize My Board", [&] { ghost->request_optimization(); });
    if (ImGui::TreeNode("Circuit and reference layers")) {
        ImGui::TextWrapped("Selected component: %s", selected_ref.empty() ? "None" : selected_ref.c_str());
        ImGui::InputText("Input cap", &stage.input_cap);
        ImGui::InputText("Inductor", &stage.inductor);
        ImGui::InputText("Supply", &stage.vin_net);
        ImGui::InputText("Switch net", &stage.sw_net);
        ImGui::InputText("Return net", &stage.gnd_net);
        ImGui::TextWrapped("Selected signal: %s", selected_net.empty() ? "None" : selected_net.c_str());
        ImGui::InputText("Reference", &reference.reference_net);
        ImGui::Text("Signal layer %d", reference.signal_layer);
        ImGui::InputInt("Plane layer", &reference.reference_layer);
        ImGui::InputText("KiCad CLI", &cli);
        ImGui::TreePop();
    }
    const auto next = [](const char* label) {
        const auto width = ImGui::CalcTextSize(label).x + 2 * ImGui::GetStyle().FramePadding.x;
        if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width <
            ImGui::GetWindowPos().x + ImGui::GetWindowWidth() - 3 * ImGui::GetFontSize()) ImGui::SameLine();
    };
    const auto invoke = [&](int index) { if (submit) submit(index); else run(index); };
    action("Check Switching Loop", [&] { invoke(0); });
    next("Check Return Splits");
    action("Check Return Splits", [&] { invoke(1); });
    action("Inspect Fanout", [&] { invoke(2); });
    next("Explain Bottleneck");
    action("Explain Bottleneck", [&] { invoke(3); });
    next("SPICE Slice");
    action("SPICE Slice", [&] { invoke(4); });
    if (!result.empty()) {
        ImGui::TextWrapped("%s  /  %s", verified ? "VERIFIED BY SOLVER" : "REVIEW REQUIRED", tool.c_str());
        if (tool == tools[4]) {
            if (ImGui::BeginChild("##SpiceSlice", {0, 10 * ImGui::GetFontSize()}, ImGuiChildFlags_Borders,
                                  ImGuiWindowFlags_HorizontalScrollbar))
                ImGui::TextUnformatted(result.c_str());
            ImGui::EndChild();
        } else ImGui::TextWrapped("%s", result.c_str());
        if (ImGui::TreeNode("Tool output")) {
            if (ImGui::BeginChild("##ToolDetails", {0, 10 * ImGui::GetFontSize()}, ImGuiChildFlags_Borders))
                ImGui::TextWrapped("%s", detail.c_str());
            ImGui::EndChild();
            ImGui::TreePop();
        }
    }
    ImGui::SeparatorText("Engineering review");
    if (live_review) live_review();
    action("Red-Team My Board", [&] { red_team(); editing = false; });
    next("Unblock Open Nets");
    action("Unblock Open Nets", [&] { review.reset(); unblock(doc.snapshot()); });
    next("Co-Design Insert");
    action("Co-Design Insert", [&] { review.reset(); editing = !editing; });
    if (!note.empty()) ImGui::TextWrapped("%s", note.c_str());
    if (review) {
        constexpr const char* verdicts[]{"Ready for Human Review", "Hold - Blockers", "Incomplete / Unassessed"};
        constexpr const char* names[]{"Power tree", "Decoupling", "Reset and straps", "Crystal startup",
                                      "Connector current", "Hot plug", "Return continuity", "BOM lifecycle"};
        constexpr const char* levels[]{"Blocker", "Critical", "Warning", "Unassessed", "Pass"};
        ImGui::SeparatorText(verdicts[static_cast<unsigned>(review->signoff_verdict)]);
        int row = 0;
        for (const auto& f : review->findings) {
            ImGui::PushID(++row);
            const auto check = checks.find(f.discipline);
            const auto& at = check == checks.end() ? f.evidence.at : check->second.at;
            if (ImGui::SmallButton(at.ref.c_str())) jump(at.ref, false);
            ImGui::SameLine();
            if (ImGui::SmallButton(at.net.c_str())) jump(at.net, true);
            ImGui::SameLine();
            if (check != checks.end()) {
                ImGui::TextWrapped("%s · Board check", check->second.label.c_str());
                ImGui::TextWrapped("%s", check->second.detail.c_str());
            } else ImGui::TextWrapped("%s · %s", names[static_cast<unsigned>(f.discipline)],
                                     levels[static_cast<unsigned>(f.severity)]);
            if (f.evidence.provenance == wf::Provenance::VerifiedBySolver)
                ImGui::TextWrapped("VERIFIED BY SOLVER · %d / %d", *f.evidence.measured, *f.evidence.limit);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", f.action.c_str());
            ImGui::PopID();
        }
    }
    if (repairs && ghost) {
        for (const auto& row : repairs->ranked) {
            ImGui::PushID(row.repair.net.c_str());
            ImGui::TextWrapped("%s  /  +%d recovered  /  0 new DRC", row.repair.net.c_str(),
                               static_cast<int>(row.recovered_nets.size()));
            if (!doc.preview()) action("Preview bridge", [&] {
                const auto& command = changes.at(row.repair.net);
                if (command.base_revision != doc.revision()) throw std::logic_error("The board changed.");
                ghost->request(GhostDomain::Copper, read_kicad_pcb(design.board).write_with_edits(command.edits));
            });
            ImGui::PopID();
        }
    }
    if (!design.pending.empty()) {
        ImGui::TextWrapped("Staged for human review · %d paired patches", static_cast<int>(design.pending.size()));
        action("Undo insertion", [&] { design.undo(); });
    }
    if (!editing) return;
    constexpr const char* names[] = {"USB-C ESD + Reverse Polarity", "3.3 V LDO Rail", "CAN Protection", "Reset Supervisor"};
    int block = static_cast<int>(insert.intent);
    if (ImGui::Combo("Circuit", &block, names, 4)) {
        measurements = {};
        insert.intent = static_cast<wf::Intent>(block);
        plan.reset();
    }
    if (!plan || !plan->refusal.empty()) {
        ImGui::InputText("Anchor", &insert.anchor);
        ImGui::InputText("Input", &insert.input);
        ImGui::InputText("Output", &insert.output);
        ImGui::InputText("Ground", &insert.ground);
        measurements.integer("Supply mV", input_mv, "mV");
        ImGui::InputText("Zone", &insert.zone);
        ImGui::InputText("Keepout", &insert.keepout);
        measurements.integer("Width um", insert.width_um, "um");
        measurements.integer("Gap um", insert.clearance_um, "um");
        using Roles = std::map<string, std::vector<string>>;
        static const Roles roles[] = {
            {{"vbus_tvs", {"K","A"}}, {"series_diode", {"A","K"}}},
            {{"ldo", {"IN","OUT","GND"}}, {"input_cap", {"P","N"}}, {"output_cap", {"P","N"}}},
            {{"can_tvs", {"H","L","GND"}}}, {{"supervisor", {"VDD","RESET","GND"}}}
        };
        for (const auto& [role, pins] : roles[block]) {
            auto& part = parts[role];
            if (ImGui::TreeNode(role.c_str())) {
                ImGui::InputText("RefDes", &insert.references[role]);
                ImGui::InputText("MPN", &part.mpn);
                ImGui::InputText("Value", &part.value);
                ImGui::InputText("Symbol", &part.symbol);
                ImGui::InputText("Package", &part.footprint);
                ImGui::InputText("Datasheet", &part.datasheet);
                ImGui::InputInt("Page", &part.page);
                measurements.integer("Rating mV", part.rated_mv, "mV", role + "Rating mV");
                if (role == "ldo") measurements.integer("Output mV", part.regulated_mv, "mV", role + "Output mV");
                for (const auto& pin : pins) ImGui::InputText(pin.c_str(), &part.pins[pin]);
                ImGui::TreePop();
            }
        }
        ImGui::BeginDisabled(!measurements.valid());
        action("Preview paired patches", [&] { preview_insert(); });
        ImGui::EndDisabled();
        if (plan) ImGui::TextWrapped("%s", plan->refusal.c_str());
    } else {
        ImGui::SeparatorText("Schematic + PCB preview");
        for (const auto& part : plan->schematic.symbols) {
            string pins;
            for (const auto& [pin, net] : part.nets) pins += "  " + pin + "=" + net;
            ImGui::TextWrapped("%s · %s / %s%s", part.ref.c_str(), part.part.symbol.c_str(),
                               part.part.footprint.c_str(), pins.c_str());
        }
        for (const auto& step : plan->pcb.verification) ImGui::TextWrapped("[ ] %s", step.c_str());
        action("Apply to staging", [&] {
            if (!stage_insert()) throw std::runtime_error("Stale or conflicting insertion");
            plan.reset();
            editing = false;
        });
        ImGui::SameLine();
        action("Edit proposal", [&] { plan.reset(); });
    }
}
}
