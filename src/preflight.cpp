// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "preflight.hpp"
#include "board_shapes.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <map>
#include <optional>
#include <utility>

#include "kr/dru_rules.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/placement_io.hpp"

namespace kr::detail {

std::filesystem::path kicad_editor_lock_path(const std::filesystem::path& pcb_path) {
    if (pcb_path.empty() || !pcb_path.has_filename()) return {};
    return pcb_path.parent_path() / ("~" + pcb_path.filename().string() + ".lck");
}

bool kicad_editor_lock_exists(const std::filesystem::path& pcb_path) {
    const auto lock_path = kicad_editor_lock_path(pcb_path);
    if (lock_path.empty()) return false;
    std::error_code ec;
    return std::filesystem::exists(lock_path, ec);
}

std::vector<InputFault> preflight(const KiCadPcb& pcb, const std::string& path,
                                  RuleCoverageReport* out_rule_coverage) {
    std::vector<InputFault> faults;
    if (kicad_editor_lock_exists(path)) {
        faults.push_back({"preflight.editor-lock", kicad_editor_lock_path(path).string(),
                          "Close KiCad before writing this board."});
    }
    const auto board = extract_placement_board(pcb);
    const auto layers = pcb.copper_layer_names();
    bool stack_ok = layers.size() >= 2 && layers.size() % 2 == 0 &&
                    layers.front() == "F.Cu" && layers.back() == "B.Cu";
    if (pcb.stackup.has_stackup) {
        const auto& copper = pcb.stackup.copper_layers;
        stack_ok = stack_ok && copper.size() == layers.size();
        for (std::size_t i = 0; stack_ok && i < layers.size(); ++i)
            stack_ok = copper[i].canonical_name == layers[i] &&
                       (!copper[i].thickness_um || *copper[i].thickness_um > 0);
    }
    if (!stack_ok)
        faults.push_back({"preflight.stack", "layers", "Check the copper layer count, order and thickness."});

    std::vector<Shape> outlines;
    for (const auto& polygon : board.outlines) outlines.push_back(Shape::polygon(polygon));
    const double area = solid_union_area(outlines) - solid_union_area(board.cutouts);
    if (!(area > 0) || !board.warnings.empty()) {
        std::string message = "Supply a closed board outline with positive area.";
        for (const auto& note : detail::outline_warnings(pcb, true)) message += " " + note;
        faults.push_back({"preflight.outline", "Edge.Cuts", message});
    }

    // Read each companion independently. A bad project must not hide a bad rule or pad.
    const auto project = std::filesystem::path(path).replace_extension(".kicad_pro");
    const auto dru = std::filesystem::path(path).replace_extension(".kicad_dru");
    KiCadDesignRules rules;
    bool project_ok = true;
    try {
        if (std::filesystem::exists(project)) rules = parse_kicad_project_rules(read_file(project.string()));
    } catch (const std::exception& e) {
        project_ok = false;
        faults.push_back({"preflight.rules", project.string(), e.what()});
    }
    std::optional<DruRuleEngine> engine;
    DruEngineConfig config;
    bool dru_ok = true;
    try {
        if (std::filesystem::exists(dru)) config.raw_dru_text = read_file(dru.string());
        engine.emplace(DruRuleEngine::compile(pcb, rules, config));
        for (const auto& message : engine->errors()) {
            dru_ok = false;
            faults.push_back({"preflight.rules", dru.string(), message});
        }
    } catch (const std::exception& e) {
        dru_ok = false;
        faults.push_back({"preflight.rules", dru.string(), e.what()});
    }

    if (project_ok) {
        auto coverage = analyze_rule_coverage(
            pcb, rules, dru_ok ? std::string_view(config.raw_dru_text) : std::string_view{});
        for (const auto& diag : coverage.diagnostics) {
            if (diag.severity == "error") faults.push_back({diag.code, diag.object, diag.message});
        }
        if (out_rule_coverage) *out_rule_coverage = std::move(coverage);
    } else if (out_rule_coverage) {
        *out_rule_coverage = RuleCoverageReport{};
    }

    for (std::size_t i = 0; i < pcb.vias.size(); ++i) {
        const auto& via = pcb.vias[i];
        double minimum = rules.board_rules.min_via_annular_width_um.value_or(0);
        if (engine && engine->ok()) {
            const auto resolved = engine->query_via_rules(engine->net_index(via.net_name),
                engine->layer_index(via.start_layer), engine->layer_index(via.end_layer), via.position_um);
            minimum = std::max(minimum, resolved.annular_width.min_um.value_or(0));
        }
        const double ring = (via.size_um - via.drill_um) / 2;
        if (via.drill_um <= 0 || ring <= 0 || ring + kZeroGap < minimum)
            faults.push_back({"preflight.annular", via.uuid.empty() ? "via " + std::to_string(i + 1) : via.uuid,
                              "Check the via drill and annular ring."});
    }

    // The native reader also creates entries for named nets. Only explicit numeric
    // declarations can contradict the number and name on a legacy pad.
    std::map<int, std::string> declared;
    for (const auto* net : pcb.root.find_all("net")) {
        if (net->size() < 3 || net->items[1].quoted) continue;
        const int id = static_cast<int>(std::llround(net->number_at(1)));
        if (!declared.emplace(id, net->atom_at(2)).second)
            faults.push_back({"preflight.parity", "net " + std::to_string(id), "The net number occurs twice."});
    }
    double front = 0, back = 0;
    for (const auto& part : board.parts) {
        const auto ref = part.reference.empty() ? "footprint " + std::to_string(part.top_level_index) : part.reference;
        if (part.active_courtyard().empty())
            faults.push_back({"preflight.courtyard", ref, "Supply a courtyard on the component side."});
        front += solid_union_area(part.front_courtyard.shapes_world);
        back += solid_union_area(part.back_courtyard.shapes_world);
        if (part.pads.empty())
            faults.push_back({"preflight.pad-count", ref, "The footprint has no pads."});
        for (const auto& pad : part.pads) {
            if (!pad.has_copper()) continue;
            const auto pin = ref + "." + pad.pad_number;
            if (pad.pad_type == "thru_hole" &&
                (pad.drill_um <= 0 || pad.drill_um >= std::min(pad.size_um.x, pad.size_um.y)))
                faults.push_back({"preflight.annular", pin, "Check the plated hole and annular ring."});
            if (pad.pad_number.empty()) continue;
            if (pad.net_name.empty() && pad.net_id <= 0)
                faults.push_back({"preflight.unconnected-pin", pin, "The pin has no net."});
            else if (!declared.empty() && (!declared.contains(pad.net_id) || declared.at(pad.net_id) != pad.net_name))
                faults.push_back({"preflight.parity", pin, "The pin net does not match the board net table."});
        }
    }
    if (area > 0) {
        for (const auto& [side, used] : {std::pair{"F.CrtYd", front}, std::pair{"B.CrtYd", back}})
            if (used > area + kZeroGap)
                faults.push_back({"preflight.utilisation", side, "The courtyards need more area than the board has."});
    }
    return faults;
}

}  // namespace kr::detail
