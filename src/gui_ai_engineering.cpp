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
#include "kr/router.hpp"
#include <cmath>
#include "kr/input_sha256.hpp"
#include "kr/ai_tool_reasoning_loop.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <random>
#include <set>
#include <sstream>
#include <thread>

namespace kr::gui_ai {
namespace wf = ai_workflows;
namespace fs = std::filesystem;
using std::string;
using std::to_string;

std::string design_rules_sha256(const GuiDesign& design) {
    const string pro = design.project ? ("1:" + input_sha256(*design.project)) : "0";
    const string dru = design.rules ? ("1:" + input_sha256(*design.rules)) : "0";
    return input_sha256("pro=" + pro + "|dru=" + dru);
}

std::string design_rule_source(const GuiDesign& design) {
    if (design.project && design.rules) return ".kicad_pro + .kicad_dru";
    if (design.rules) return ".kicad_dru";
    if (design.project) return ".kicad_pro";
    return "board defaults (no .kicad_pro/.kicad_dru)";
}

namespace {
detail::JsonValue decode(const string& text) {
    detail::JsonValue value;
    string error;
    if (!detail::StrictJsonParser(text).parse(value, error)) throw std::runtime_error(error);
    return value;
}

wf::Location anchor(const KiCadPcb& pcb, const string& ref, const string& net) {
    for (const auto& fp : pcb.footprints) {
        if (!ref.empty() && fp.reference != ref) continue;
        for (const auto& pad : fp.pads)
            if (!pad.net_name.empty() && (net.empty() || pad.net_name == net))
                return {fp.reference, pad.net_name, static_cast<int>(pad.position_um.x), static_cast<int>(pad.position_um.y)};
    }
    return {};
}

constexpr const char* tools[] = {"measure_switching_loop_area", "find_return_path_splits", "inspect_pad_fanout",
                                 "explain_unrouted_bottleneck", "extract_subcircuit_spice_slice"};

int copper_layer_index(const KiCadPcb& pcb, std::string_view layer_name) {
    const auto layers = pcb.copper_layer_names();
    for (std::size_t i = 0; i < layers.size(); ++i)
        if (layers[i] == layer_name) return static_cast<int>(i);
    return -1;
}

std::multiset<string> exact_cpu_violations(const GuiDesign& design, const string& board_text) {
    const auto model = make_native_board_for_routing(read_kicad_input(board_text, "trial.kicad_pcb"),
        design.project ? parse_kicad_project_rules(*design.project) : KiCadDesignRules{},
        design.rules.value_or(""));
    Board check_board = model.board;
    RouteResult as_route;
    as_route.nets.resize(check_board.nets.size());
    for (const auto& wire : check_board.fixed_wires) {
        if (wire.net >= 0 && static_cast<std::size_t>(wire.net) < as_route.nets.size())
            as_route.nets[static_cast<std::size_t>(wire.net)].wires.push_back({wire.layer, wire.width, wire.pts});
    }
    for (const auto& via : check_board.fixed_vias) {
        if (via.net >= 0 && static_cast<std::size_t>(via.net) < as_route.nets.size())
            as_route.nets[static_cast<std::size_t>(via.net)].vias.push_back({via.padstack, via.pos});
    }
    check_board.fixed_wires.clear();
    check_board.fixed_vias.clear();
    RouterOptions opt;
    std::multiset<string> out;
    for (const auto& v : verify_routes(check_board, as_route, opt)) {
        const long long x_nm = static_cast<long long>(std::llround(v.where.x * 1000.0));
        const long long y_nm = static_cast<long long>(std::llround(v.where.y * 1000.0));
        out.insert(v.what + "|n1=" + to_string(v.net_a) + "|n2=" + to_string(v.net_b) +
                   "|x=" + to_string(x_nm) + "|y=" + to_string(y_nm));
    }
    return out;
}
}

CopperCheckReport verify_exact_cpu_and_continuity(const GuiDesign& before_design,
                                                  const std::string& after_board_text) {
    CopperCheckReport report;
    const auto rules_obj = before_design.project ? parse_kicad_project_rules(*before_design.project)
                                                 : KiCadDesignRules{};
    const string dru_text = before_design.rules.value_or("");
    const auto before_model = make_native_board_for_routing(
        read_kicad_input(before_design.board, "before.kicad_pcb"), rules_obj, dru_text);
    const auto after_model = make_native_board_for_routing(
        read_kicad_input(after_board_text, "after.kicad_pcb"), rules_obj, dru_text);

    RouteResult before_empty, after_empty;
    before_empty.nets.resize(before_model.board.nets.size());
    after_empty.nets.resize(after_model.board.nets.size());
    std::vector<string> lost_nets;
    for (std::size_t ni = 0; ni < before_model.board.nets.size(); ++ni) {
        const auto& net = before_model.board.nets[ni];
        if (net.pads.size() < 2) continue;
        if (!copper_connected(before_model.board, before_empty, static_cast<int>(ni), true)) continue;
        const int after_idx = after_model.board.net_index(net.name);
        if (after_idx < 0 || !copper_connected(after_model.board, after_empty, after_idx, true))
            lost_nets.push_back(net.name);
    }
    if (!lost_nets.empty()) {
        report.continuity_ok = false;
        report.continuity_detail = "Lost copper continuity on net(s): " + lost_nets.front();
        for (std::size_t i = 1; i < lost_nets.size(); ++i) report.continuity_detail += ", " + lost_nets[i];
    } else {
        report.continuity_ok = true;
        report.continuity_detail = "copper_connected() preserved all connected nets";
    }

    const auto before_v = exact_cpu_violations(before_design, before_design.board);
    const auto after_v = exact_cpu_violations(before_design, after_board_text);
    std::vector<string> introduced;
    std::set_difference(after_v.begin(), after_v.end(), before_v.begin(), before_v.end(),
                        std::back_inserter(introduced));
    if (!introduced.empty()) {
        report.exact_cpu_ok = false;
        report.exact_cpu_detail = "Exact CPU verify_routes() rejected " + to_string(introduced.size()) +
                                  " new violation(s): " + introduced.front();
    } else {
        report.exact_cpu_ok = true;
        report.exact_cpu_detail = "Exact CPU verify_routes() found 0 new violations (" +
                                  to_string(after_v.size()) + " total)";
    }
    return report;
}

bool compare_drc_by_fault_identity(const ai_repair::Evidence& before, const ai_repair::Evidence& after,
                                   std::string& detail) {
    if (!before.refilled_and_reloaded || !after.refilled_and_reloaded) {
        detail = "Incomplete KiCad refill/DRC verification.";
        return false;
    }
    if (before.rules_revision.empty() || before.rules_revision != after.rules_revision) {
        detail = "Rules changed between baseline and candidate DRC checks.";
        return false;
    }
    if (!after.locks_preserved) {
        detail = "Candidate modified locked copper.";
        return false;
    }
    std::vector<ai_repair::Fault> introduced;
    std::set_difference(after.faults.begin(), after.faults.end(),
                        before.faults.begin(), before.faults.end(),
                        std::back_inserter(introduced));
    if (!introduced.empty()) {
        const auto& f = introduced.front();
        detail = "New or swapped KiCad DRC fault (" + to_string(introduced.size()) + "): " +
                 f.rule + " [" + f.objects + "]";
        return false;
    }
    detail = "KiCad refill & DRC matched by fault identity (" + to_string(before.faults.size()) +
             " before -> " + to_string(after.faults.size()) + " after, 0 new faults)";
    return true;
}

void Engineering::reset(const GuiSnapshot& snapshot, const KiCadPcb& pcb) {
    if (snapshot.design->board != pcb.raw_text) throw std::runtime_error("Board capture changed.");
    auto last = committed;
    *this = {};
    revision = snapshot.revision;
    if (revision == last) committed = last;
    design.board = snapshot.design->board;
    project = snapshot.design->project;
    rules = snapshot.design->rules;
    rules_hash = design_rules_sha256(*snapshot.design);
    rule_source = design_rule_source(*snapshot.design);
    auto at = anchor(pcb, {}, {});
    stage.switcher = at.ref;
    for (const auto& fp : pcb.footprints) {
        if (fp.reference.starts_with("U") && !stage.switcher.starts_with("U")) stage.switcher = fp.reference;
        if (fp.reference.starts_with("C") && stage.input_cap.empty()) stage.input_cap = fp.reference;
        if (fp.reference.starts_with("L") && stage.inductor.empty()) stage.inductor = fp.reference;
    }
    for (const auto& fp : pcb.footprints)
        for (const auto& pad : fp.pads) {
            if (pad.net_name == "VIN") stage.vin_net = "VIN";
            if (pad.net_name == "SW") stage.sw_net = "SW";
        }
    std::set<string> plane_nets;
    for (const auto& zone : pcb.zones)
        if (!zone.net_name.empty() && !zone.is_keepout) plane_nets.insert(zone.net_name);
    candidate_planes.assign(plane_nets.begin(), plane_nets.end());
    if (!pcb.segments.empty()) reference.signal_net = pcb.segments.front().net_name;
    if (candidate_planes.size() == 1 && candidate_planes.front() != reference.signal_net) {
        reference.reference_net = candidate_planes.front();
        for (const auto& zone : pcb.zones)
            if (zone.net_name == reference.reference_net && !zone.layers.empty()) {
                const int idx = copper_layer_index(pcb, zone.layers.front());
                if (idx >= 0) {
                    reference.reference_layer = idx;
                    bound_plane_layer_name = zone.layers.front();
                }
                break;
            }
    }
    const auto copper_layers = pcb.copper_layer_names();
    if (!copper_layers.empty()) bound_signal_layer_name = copper_layers.front();
    insert.anchor = stage.switcher;
    insert.input = stage.vin_net;
    insert.intent = wf::Intent::AddDecoupledLdoRail;
    insert.output_mv = 3300;
#ifdef KR_GUI_KICAD_CLI
    cli = KR_GUI_KICAD_CLI;
#endif
}

void Engineering::bind_selection(const GuiPcb& view, const std::optional<BoardSearchHit>& hit,
                                 const GuiDesign& current_design, const std::string& explicit_plane,
                                 const std::string& explicit_net) {
    const auto& pcb = view.board();
    rules_hash = design_rules_sha256(current_design);
    rule_source = design_rule_source(current_design);
    ambiguous = false;
    ambiguity_prompt.clear();
    candidate_nets.clear();
    candidate_planes.clear();
    bound_endpoints.clear();
    has_live_selection = false;

    const auto copper_layers = pcb.copper_layer_names();
    std::string selected_net = explicit_net;
    std::string selected_ref;
    std::string selected_layer;

    if (hit) {
        has_live_selection = true;
        const auto& t = hit->target;
        if (t.kind == BoardObjectKind::Net && t.primary_index < pcb.nets.size()) {
            if (selected_net.empty()) selected_net = pcb.nets[t.primary_index].name;
        } else if ((t.kind == BoardObjectKind::Part || t.kind == BoardObjectKind::Pin) &&
                   t.primary_index < pcb.footprints.size()) {
            const auto& fp = pcb.footprints[t.primary_index];
            selected_ref = fp.reference;
            if (t.kind == BoardObjectKind::Pin && t.secondary_index < fp.pads.size()) {
                const auto& pad = fp.pads[t.secondary_index];
                if (selected_net.empty()) selected_net = pad.net_name;
                bound_endpoints = fp.reference + "." + pad.pad_number;
                for (const auto& l : pad.copper_layers) {
                    if (copper_layer_index(pcb, l) >= 0) { selected_layer = l; break; }
                }
            } else {
                std::set<string> part_nets;
                for (const auto& pad : fp.pads)
                    if (!pad.net_name.empty()) part_nets.insert(pad.net_name);
                candidate_nets.assign(part_nets.begin(), part_nets.end());
                if (selected_net.empty() && candidate_nets.size() == 1) selected_net = candidate_nets.front();
            }
        }
    } else if (auto obj = view.selected()) {
        has_live_selection = true;
        const auto idx = obj->index;
        switch (obj->kind) {
        case GuiPcbKind::Part:
            if (idx < pcb.footprints.size()) {
                const auto& fp = pcb.footprints[idx];
                selected_ref = fp.reference;
                std::set<string> part_nets;
                for (const auto& pad : fp.pads)
                    if (!pad.net_name.empty()) part_nets.insert(pad.net_name);
                candidate_nets.assign(part_nets.begin(), part_nets.end());
                if (selected_net.empty() && candidate_nets.size() == 1) selected_net = candidate_nets.front();
            }
            break;
        case GuiPcbKind::Pad:
            if (idx < pcb.footprints.size() && obj->pad < pcb.footprints[idx].pads.size()) {
                const auto& fp = pcb.footprints[idx];
                const auto& pad = fp.pads[obj->pad];
                selected_ref = fp.reference;
                if (selected_net.empty()) selected_net = pad.net_name;
                bound_endpoints = fp.reference + "." + pad.pad_number;
                for (const auto& l : pad.copper_layers) {
                    if (copper_layer_index(pcb, l) >= 0) { selected_layer = l; break; }
                }
            }
            break;
        case GuiPcbKind::Segment:
            if (idx < pcb.segments.size()) {
                const auto& seg = pcb.segments[idx];
                if (selected_net.empty()) selected_net = seg.net_name;
                selected_layer = seg.layer;
                std::ostringstream ep;
                ep << "(" << seg.start_um.x / 1000.0 << "," << seg.start_um.y / 1000.0
                   << ")->(" << seg.end_um.x / 1000.0 << "," << seg.end_um.y / 1000.0 << ") mm";
                bound_endpoints = ep.str();
            }
            break;
        case GuiPcbKind::Arc:
            if (idx < pcb.arcs.size()) {
                const auto& arc = pcb.arcs[idx];
                if (selected_net.empty()) selected_net = arc.net_name;
                selected_layer = arc.layer;
            }
            break;
        case GuiPcbKind::Via:
            if (idx < pcb.vias.size()) {
                const auto& via = pcb.vias[idx];
                if (selected_net.empty()) selected_net = via.net_name;
                if (!via.start_layer.empty()) selected_layer = via.start_layer;
                else if (!via.span_layers.empty()) selected_layer = via.span_layers.front();
            }
            break;
        case GuiPcbKind::Zone:
            if (idx < pcb.zones.size()) {
                const auto& zone = pcb.zones[idx];
                if (selected_net.empty()) selected_net = zone.net_name;
                if (!zone.layers.empty()) selected_layer = zone.layers.front();
            }
            break;
        case GuiPcbKind::Edge:
            break;
        }
    }

    if (!selected_ref.empty()) stage.switcher = selected_ref;

    // Bind signal net, endpoints, and copper layer from the live selection rather than the first net on the board.
    if (!selected_net.empty()) {
        reference.signal_net = selected_net;
        if (selected_layer.empty()) {
            std::set<string> seg_layers;
            for (const auto& seg : pcb.segments)
                if (seg.net_name == selected_net) seg_layers.insert(seg.layer);
            if (seg_layers.size() == 1) selected_layer = *seg_layers.begin();
            else if (seg_layers.empty() && view.active() < view.layers().size())
                selected_layer = view.layers()[view.active()];
        }
        if (bound_endpoints.empty()) {
            std::vector<string> ep_pads;
            for (const auto& fp : pcb.footprints)
                for (const auto& pad : fp.pads)
                    if (pad.net_name == selected_net) ep_pads.push_back(fp.reference + "." + pad.pad_number);
            if (ep_pads.size() >= 2) bound_endpoints = ep_pads.front() + " <-> " + ep_pads.back();
            else if (ep_pads.size() == 1) bound_endpoints = ep_pads.front();
        }
    } else if (has_live_selection && candidate_nets.size() > 1) {
        reference.signal_net.clear();
        ambiguous = true;
        ambiguity_prompt = "Ambiguous scope on " + selected_ref + ": select one net among ";
        for (std::size_t i = 0; i < candidate_nets.size(); ++i) {
            if (i) ambiguity_prompt += ", ";
            ambiguity_prompt += candidate_nets[i];
        }
        ambiguity_prompt += ".";
    }

    if (!selected_layer.empty()) {
        const int idx = copper_layer_index(pcb, selected_layer);
        if (idx >= 0) {
            reference.signal_layer = idx;
            bound_signal_layer_name = selected_layer;
        }
    }

    // Resolve reference plane net and layer; ask if multiple candidate planes exist and none was chosen.
    std::map<string, std::string> planes;
    for (const auto& zone : pcb.zones) {
        if (zone.net_name.empty() || zone.is_keepout || zone.net_name == reference.signal_net) continue;
        if (!zone.layers.empty() && copper_layer_index(pcb, zone.layers.front()) >= 0)
            planes.try_emplace(zone.net_name, zone.layers.front());
    }
    for (const auto& [net_name, _] : planes) candidate_planes.push_back(net_name);

    if (!explicit_plane.empty() && planes.contains(explicit_plane)) {
        reference.reference_net = explicit_plane;
        bound_plane_layer_name = planes.at(explicit_plane);
        reference.reference_layer = copper_layer_index(pcb, bound_plane_layer_name);
    } else if (planes.size() == 1) {
        reference.reference_net = planes.begin()->first;
        bound_plane_layer_name = planes.begin()->second;
        reference.reference_layer = copper_layer_index(pcb, bound_plane_layer_name);
    } else if (planes.size() > 1) {
        if (!planes.contains(reference.reference_net) || explicit_plane.empty()) {
            reference.reference_net.clear();
            bound_plane_layer_name.clear();
            if (!ambiguous) {
                ambiguous = true;
                ambiguity_prompt = "Ambiguous reference plane for " +
                                   (reference.signal_net.empty() ? string("selection") : reference.signal_net) +
                                   ": choose one reference plane among ";
                for (std::size_t i = 0; i < candidate_planes.size(); ++i) {
                    if (i) ambiguity_prompt += ", ";
                    ambiguity_prompt += candidate_planes[i];
                }
                ambiguity_prompt += ".";
            }
        }
    }
}

int Engineering::action_for(std::string_view name) {
    for (int i = 0; i < static_cast<int>(std::size(tools)); ++i)
        if (name == tools[i]) return i;
    return -1;
}

void Engineering::run(int action) {
    verified = false;
    result.clear();
    detail.clear();
    if (action < 0 || action >= static_cast<int>(std::size(tools))) throw std::invalid_argument("Invalid board tool");
    tool = tools[action];
    ai_reasoning::ToolFixture adapter;
    adapter.spatial = [&](std::string_view name) {
        if (name != tool) throw std::invalid_argument("Unexpected tool");
        measure(action);
        ai_reasoning::Facts facts;
        facts.fields["report"] = detail;
        return facts;
    };
    const auto observation = ai_reasoning::dispatch({tool, {}}, {tool, {}, {}}, adapter);
    if (observation.error != ai_reasoning::ToolError::None) throw std::runtime_error(observation.detail);
    detail = observation.facts.fields.at("report");
    describe(action);
}

void Engineering::measure(int action) {
    const auto model = make_native_board_for_routing(read_kicad_input(design.board, "copilot.kicad_pcb"),
        project ? parse_kicad_project_rules(*project) : KiCadDesignRules{}, rules.value_or(""));
    const auto& board = model.board;
    const ai_spatial::Snapshot snapshot{board, input_sha256(design.board)};
    if (action == 0) detail = measure_switching_loop_area(snapshot, stage);
    if (action == 1) {
        if (reference.signal_net.empty() || reference.reference_net.empty())
            throw std::runtime_error(ambiguity_prompt.empty()
                                         ? "Select a signal net and reference plane before checking return splits."
                                         : ambiguity_prompt);
        detail = find_return_path_splits(snapshot, reference);
    }
    if (action == 2) {
        ai_spatial::Fanout query{stage.switcher};
        if (!stage.vin_net.empty()) query.power_nets.push_back(stage.vin_net);
        if (!stage.gnd_net.empty()) query.ground_nets.push_back(stage.gnd_net);
        detail = inspect_pad_fanout(snapshot, query);
    }
    if (action == 3) {
        if (reference.signal_net.empty())
            throw std::runtime_error(ambiguity_prompt.empty()
                                         ? "Select a net with two pads before explaining bottlenecks."
                                         : ambiguity_prompt);
        const auto index = board.net_index(reference.signal_net);
        if (index < 0 || board.nets.at(index).pads.size() < 2)
            throw std::runtime_error("Select a net with two pads");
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
        if (!bound_signal_layer_name.empty()) out << "  /  layer " << bound_signal_layer_name;
        if (!bound_plane_layer_name.empty()) out << "  /  plane " << bound_plane_layer_name;
        if (!bound_endpoints.empty()) out << "  /  endpoints " << bound_endpoints;
        if (!rule_source.empty()) out << "  /  rules " << rule_source;
    } else if (action == 2) {
        out << stage.switcher << "  /  " << data.at("pins").arr_val.size() << " pins";
        for (const auto& pair : data.at("decoupling").arr_val)
            if (pair.obj_val.contains("distance_mm"))
                out << "  /  " << pair.obj_val.at("distance_mm").num_val << " mm";
        if (!rule_source.empty()) out << "  /  rules " << rule_source;
    } else if (action == 3) {
        out << reference.signal_net << "  /  deficit " << data.at("deficit_mm").num_val << " mm";
        if (!bound_signal_layer_name.empty()) out << "  /  layer " << bound_signal_layer_name;
        if (!bound_endpoints.empty()) out << "  /  endpoints " << bound_endpoints;
        if (!rule_source.empty()) out << "  /  rules " << rule_source;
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
}  // namespace

wf::RoutingState run_kicad_drc_check(const string& cli, const GuiDesign& design, const string& bytes) {
    if (cli.empty() || cli.starts_with("\\\\") || cli.starts_with("//") || !gui_path(cli).is_absolute())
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
    state.drc.rules_revision = design_rules_sha256(design);
    for (const auto* field : {"violations", "unconnected_items"})
        if (json.at(field).kind != detail::JsonValue::Kind::Array) throw std::runtime_error("Invalid DRC report");
    for (const auto& issue : json.at("violations").arr_val) {
        const auto& fields = issue.obj_val;
        std::vector<string> uuids;
        string layer;
        int x_nm = 0, y_nm = 0;
        for (const auto& item : fields.at("items").arr_val) {
            const auto& item_obj = item.obj_val;
            if (auto it = item_obj.find("uuid"); it != item_obj.end() && it->second.kind == detail::JsonValue::Kind::String)
                uuids.push_back(it->second.str_val);
            if (layer.empty()) {
                if (auto it = item_obj.find("layer"); it != item_obj.end() && it->second.kind == detail::JsonValue::Kind::String)
                    layer = it->second.str_val;
            }
            if (x_nm == 0 && y_nm == 0) {
                if (auto it = item_obj.find("pos"); it != item_obj.end() && it->second.kind == detail::JsonValue::Kind::Object) {
                    const auto& pos = it->second.obj_val;
                    if (auto ix = pos.find("x"); ix != pos.end() && ix->second.kind == detail::JsonValue::Kind::Number)
                        x_nm = static_cast<int>(std::llround(ix->second.num_val * 1000000.0));
                    if (auto iy = pos.find("y"); iy != pos.end() && iy->second.kind == detail::JsonValue::Kind::Number)
                        y_nm = static_cast<int>(std::llround(iy->second.num_val * 1000000.0));
                }
            }
        }
        std::sort(uuids.begin(), uuids.end());
        string ids = fields.at("description").str_val;
        for (const auto& u : uuids) ids += "/" + u;
        state.drc.faults.insert({fields.at("type").str_val, ids, layer, x_nm, y_nm});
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

void Engineering::unblock(const GuiSnapshot& snapshot) {
    changes.clear();
    repairs.reset();
    if (snapshot.revision != revision || snapshot.design->board != design.board ||
        design_rules_sha256(*snapshot.design) != rules_hash)
        throw std::runtime_error("Board or rules changed. Refresh first.");
    if (cli.empty()) throw std::runtime_error("Choose the local KiCad CLI for refill and DRC.");
    const auto& source = *snapshot.design;
    const auto before = run_kicad_drc_check(cli, source, source.board);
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
    repairs = wf::plan_unblock_repairs(source.board, before, diagnostics, {}, [&](const wf::Repair& repair) -> std::optional<wf::RoutingState> {
        const auto bytes = model.pcb.write_with_edits(changes.at(repair.net).edits);
        const auto cpu = verify_exact_cpu_and_continuity(source, bytes);
        if (!cpu.continuity_ok || !cpu.exact_cpu_ok) return std::nullopt;
        return run_kicad_drc_check(cli, source, bytes);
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
    auto at = anchor(pcb, {}, reference.signal_net);
    if (at.ref.empty()) at = anchor(pcb, {}, {});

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
        checks[D::DecouplingPlacement] = {anchor(pcb, cap.reference, pin.net_name), "Decoupling proximity", text.str()};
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

void LiveWatch::tick(const GuiDocument& doc, std::uint64_t now) {
    controller.edit(doc.revision(), now, {-1e12, -1e12, 1e12, 1e12});
    if (task.valid() && task.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
        controller.publish(task.get());
    if (!task.valid()) {
        if (auto pass = controller.begin_pass(now))
            task = std::async(std::launch::async, [job = std::move(*pass), design = doc.snapshot().design]() mutable {
                return inspect(std::move(job), *design);
            });
    }
    report = controller.report(now);
    if (report.badge.stale_revision) {
        report.advisories.clear();
        report.badge = {0, 0, 0, true};
    }
}

void LiveWatch::draw(std::uint64_t now) {
    const auto label = report.badge.stale_revision ? "Watch  ...###Watch" :
        "Watch  " + to_string(report.advisories.size()) + "###Watch";
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, ImGui::GetFrameHeight() * .5f);
    if (ImGui::Button(label.c_str())) expanded = !expanded;
    ImGui::PopStyleVar();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Verified advisories · click to expand");
    if (!expanded) return;
    int i = 0;
    for (const auto& row : report.advisories) {
        ImGui::PushID(++i);
        ImGui::TextWrapped("%s  /  %s", row.object.c_str(), row.note.c_str());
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
    selected = 0;
}

void PlacementCards::preview(GuiDocument& doc, std::size_t index) {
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
    doc.stage(cmd);
    preview_hash = input_sha256(doc.preview()->board);
    rules_hash = design_rules_sha256(*snapshot.design);
    selected = index + 1;
}

bool PlacementCards::apply(GuiDocument& doc, bool view_only) {
    if (view_only || !selected || revision != doc.revision() || !doc.preview() ||
        input_sha256(doc.preview()->board) != preview_hash ||
        design_rules_sha256(*doc.snapshot().design) != rules_hash) return false;
    doc.accept();
    committed = doc.revision();
    selected = 0;
    return true;
}

bool PlacementCards::undo(GuiDocument& doc) {
    if (!committed || committed != doc.revision() || !doc.can_undo() || doc.preview()) return false;
    doc.undo();
    committed = 0;
    return true;
}

void PlacementCards::draw(GuiDocument& doc, bool view_only) {
    if (committed == doc.revision() && committed && ImGui::Button("Undo placement")) undo(doc);
    if (revision != doc.revision()) return;
    if (moves.empty()) ImGui::TextWrapped("No legal improvement found.");
    for (std::size_t i = 0; i < moves.size(); ++i) {
        const auto& card = moves[i];
        if (selected && selected != i + 1) continue;
        ImGui::PushID(static_cast<int>(i));
        ImGui::Text("Ghost move #%zu   /   %s", i + 1, board.parts[card.changes.front().part].ref.c_str());
        ImGui::TextWrapped("HPWL %+.2f mm   ·   Crossings %+lld   ·   Loop %+.2f nH",
            card.hpwl_delta_mm, static_cast<long long>(card.crossing_delta), card.loop_inductance_delta_nh);
        if (!doc.preview()) {
            if (ImGui::Button("Preview")) {
                ImGui::PopID();
                preview(doc, i);
                return;
            }
        } else if (selected == i + 1 && input_sha256(doc.preview()->board) == preview_hash) {
            for (const auto& change : card.changes)
                ImGui::TextWrapped("%s to (%.2f, %.2f) mm, %.0f deg", board.parts[change.part].ref.c_str(),
                    change.after.pos_um.x / 1000, -change.after.pos_um.y / 1000, change.after.angle_deg);
            ImGui::TextWrapped("%s", view_only ? "View Only: Apply disabled. Preview only."
                                               : "Tracks stay fixed. Check connectivity and DRC before saving.");
            ImGui::BeginDisabled(view_only);
            const bool accept = ImGui::Button("Apply");
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button("Cancel")) { doc.cancel(); selected = 0; }
            if (accept) { ImGui::PopID(); apply(doc, view_only); return; }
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

void Engineering::draw(GuiDocument& doc, const std::function<void(const string&, bool)>& jump,
                       const std::function<void()>& live_review, bool view_only) {
    auto action = [&](const char* label, auto fn) {
        if (ImGui::Button(label)) {
            note.clear();
            try { fn(); }
            catch (const std::exception& e) { note = e.what(); }
        }
    };
    ImGui::SeparatorText("Board tools");
    if (ImGui::TreeNode("Circuit and reference layers")) {
        ImGui::InputText("Switcher", &stage.switcher);
        ImGui::InputText("Input cap", &stage.input_cap);
        ImGui::InputText("Inductor", &stage.inductor);
        ImGui::InputText("Supply", &stage.vin_net);
        ImGui::InputText("Switch net", &stage.sw_net);
        ImGui::InputText("Return net", &stage.gnd_net);
        ImGui::InputText("Signal", &reference.signal_net);
        ImGui::InputText("Reference", &reference.reference_net);
        ImGui::InputInt("Signal layer", &reference.signal_layer);
        ImGui::InputInt("Plane layer", &reference.reference_layer);
        ImGui::InputText("KiCad CLI", &cli);
        ImGui::TreePop();
    }
    const auto next = [](const char* label) {
        const auto width = ImGui::CalcTextSize(label).x + 2 * ImGui::GetStyle().FramePadding.x;
        if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width <
            ImGui::GetWindowPos().x + ImGui::GetWindowWidth() - 3 * ImGui::GetFontSize()) ImGui::SameLine();
    };
    action("Check Switching Loop", [&] { run(0); });
    next("Check Return Splits");
    action("Check Return Splits", [&] { run(1); });
    action("Inspect Fanout", [&] { run(2); });
    next("Explain Bottleneck");
    action("Explain Bottleneck", [&] { run(3); });
    next("SPICE Slice");
    action("SPICE Slice", [&] { run(4); });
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
    if (committed && committed == doc.revision() && doc.can_undo() && !doc.preview())
        action("Undo bridge", [&] { doc.undo(); committed = 0; });
    if (repairs) {
        for (const auto& row : repairs->ranked) {
            ImGui::PushID(row.repair.net.c_str());
            ImGui::TextWrapped("%s  /  +%d recovered  /  0 new DRC", row.repair.net.c_str(),
                               static_cast<int>(row.recovered_nets.size()));
            if (!doc.preview()) action("Preview bridge", [&] {
                doc.stage(changes.at(row.repair.net));
                focus = row.repair.net;
                preview_hash = input_sha256(doc.preview()->board);
            });
            else if (focus == row.repair.net && input_sha256(doc.preview()->board) == preview_hash) {
                const auto& trace = changes.at(focus).edits.add_segments.front();
                ImGui::TextWrapped("%s · %.3f mm · (%.2f, %.2f) to (%.2f, %.2f) mm", trace.layer.c_str(),
                                   trace.width_um / 1000, trace.start_um.x / 1000, trace.start_um.y / 1000,
                                   trace.end_um.x / 1000, trace.end_um.y / 1000);
                ImGui::BeginDisabled(view_only);
                action("Apply bridge", [&] {
                    if (view_only) throw std::runtime_error("Apply blocked: View Only mode.");
                    if (design_rules_sha256(*doc.snapshot().design) != rules_hash)
                        throw std::runtime_error("Apply blocked: rules changed after preview.");
                    doc.accept();
                    committed = doc.revision();
                });
                ImGui::EndDisabled();
                ImGui::SameLine();
                action("Cancel bridge", [&] { doc.cancel(); focus.clear(); });
            }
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
        insert.intent = static_cast<wf::Intent>(block);
        plan.reset();
    }
    if (!plan || !plan->refusal.empty()) {
        ImGui::InputText("Anchor", &insert.anchor);
        ImGui::InputText("Input", &insert.input);
        ImGui::InputText("Output", &insert.output);
        ImGui::InputText("Ground", &insert.ground);
        ImGui::InputInt("Supply mV", &input_mv);
        ImGui::InputText("Zone", &insert.zone);
        ImGui::InputText("Keepout", &insert.keepout);
        ImGui::InputInt("Width um", &insert.width_um);
        ImGui::InputInt("Gap um", &insert.clearance_um);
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
                ImGui::InputInt("Rating mV", &part.rated_mv);
                if (role == "ldo") ImGui::InputInt("Output mV", &part.regulated_mv);
                for (const auto& pin : pins) ImGui::InputText(pin.c_str(), &part.pins[pin]);
                ImGui::TreePop();
            }
        }
        action("Preview paired patches", [&] { preview_insert(); });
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
        ImGui::TextWrapped("Preview only: paired schematic+PCB insertion has no direct live Apply.");
        ImGui::BeginDisabled(view_only);
        action("Stage preview only", [&] {
            if (view_only) throw std::runtime_error("Staging blocked: View Only mode.");
            if (!stage_insert()) throw std::runtime_error("Stale or conflicting insertion");
            plan.reset();
            editing = false;
        });
        ImGui::EndDisabled();
        ImGui::SameLine();
        action("Edit proposal", [&] { plan.reset(); });
    }
}
}
