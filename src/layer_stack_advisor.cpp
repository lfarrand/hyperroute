// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/layer_stack_advisor.hpp"

#include "kr/bus_router.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/exact_geometry.hpp"
#include "kr/input_sha256.hpp"
#include "kr/native_board_model.hpp"
#include "native_plan.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <random>
#include <sstream>
#include <stdexcept>
#include <tuple>

namespace kr {
namespace {
using Node = KiCadSExpr;
namespace fs = std::filesystem;

std::vector<std::string> names(int n) {
    std::vector<std::string> result{"F.Cu"};
    for (int i = 1; i <= n - 2; ++i) result.push_back("In" + std::to_string(i) + ".Cu");
    result.push_back("B.Cu");
    return result;
}

bool contains(const std::vector<std::string> &layers, const std::string &name) {
    return std::find(layers.begin(), layers.end(), name) != layers.end();
}

std::string occupied(const Node &node, const std::set<std::string> &removed) {
    for (const auto &child : node.items) {
        if (!child.is_list || child.head() == "stackup") continue;
        if (child.head() == "layer" || child.head() == "layers" || child.head() == "zone_layer_connections") {
            for (const auto &value : child.items) {
                if (removed.contains(value.atom) ||
                    (value.atom == "In*.Cu" || (node.head() == "zone" && value.atom == "*.Cu")))
                    return node.head() + " occupies " + value.atom;
            }
        }
        if (auto why = occupied(child, removed); !why.empty()) return why;
    }
    return {};
}

LayerEdit safety(const KiCadPcb &pcb, const ApprovedStack &stack, const LayerConstraints &rules,
                 const std::vector<std::string> &target, const std::set<std::string> &removed) {
    for (const auto &plane : rules.reference_planes)
        if (!contains(target, plane)) return {EditError::ReferencePlane, "required reference plane " + plane, {}};
    if (rules.impedance_profile != stack.impedance_profile)
        return {EditError::Impedance, "changed impedance target", {}};
    if (!removed.empty()) {
        auto referenced = removed;
        for (const auto &layer : pcb.layers)
            if (removed.contains(layer.canonical_name) && !layer.user_name.empty())
                referenced.insert(layer.user_name);
        for (const auto &obj : pcb.root.items) {
            if (obj.head() == "layers") continue;
            if (auto why = occupied(obj, referenced); !why.empty()) return {EditError::LayerOccupied, why, {}};
        }
    }
    for (const auto &via : pcb.vias) {
        const auto &a = via.start_layer;
        const auto &b = via.end_layer;
        const auto span = a + " to " + b;
        if (via.locked)
            for (const auto &layer : removed)
                if (via.spans_layer(layer)) return {EditError::LayerOccupied, "locked via spans " + layer, {}};
        if (via.via_type == "through" && ((a == "F.Cu" && b == "B.Cu") || (b == "F.Cu" && a == "B.Cu"))) continue;
        const auto ai = std::find(target.begin(), target.end(), a);
        const auto bi = std::find(target.begin(), target.end(), b);
        if (ai == target.end() || bi == target.end() || ai == bi ||
            (via.via_type == "micro" && std::abs(ai - bi) != 1) ||
            (!stack.allowed_blind_spans.contains({a, b}) && !stack.allowed_blind_spans.contains({b, a})))
            return {EditError::ViaSpan, "prohibited blind/buried via span " + span, {}};
    }
    return {};
}

struct Patch {
    std::size_t begin, end;
    std::string bytes;
};

std::vector<std::string> core_layers(const ApprovedStack &stack, const std::vector<std::string> &target) {
    const auto root = parse_kicad_sexpr(stack.stackup);
    if (root.head() != "stackup" || root.size() != 2 * target.size()) return {};
    std::vector<std::string> result;
    for (std::size_t i = 1; i < root.size(); ++i) {
        const auto &node = root.items[i];
        const bool copper = i % 2;
        const auto expected = copper ? target[i / 2] : "dielectric " + std::to_string(i / 2);
        const auto *type = node.find("type");
        const auto *material = node.find("material");
        const auto *thickness = node.find("thickness");
        if (node.head() != "layer" || node.atom_at(1) != expected || !type || !thickness ||
            !(thickness->number_at(1) > 0) || !std::isfinite(thickness->number_at(1)))
            return {};
        if (copper ? type->atom_at(1) != "copper"
                   : (!material || material->atom_at(1).empty() ||
                      (type->atom_at(1) != "core" && type->atom_at(1) != "prepreg")))
            return {};
        result.push_back(stack.stackup.substr(node.byte_start, node.byte_end - node.byte_start));
    }
    return result;
}

// Keep trivia between records even on a reduction. Never reserialize the enclosing setup.
void patch_core(const KiCadPcb &pcb, const Node &setup, const ApprovedStack &stack,
                const std::vector<std::string> &core, std::vector<Patch> &edits) {
    const auto *old = setup.find("stackup");
    if (!old) {
        edits.push_back(
            {setup.byte_end - 1, setup.byte_end - 1, pcb.newline + pcb.indent + pcb.indent + stack.stackup});
        return;
    }
    std::size_t index = 0;
    auto insertion = old->byte_end - 1;
    for (const auto *layer : old->find_all("layer")) {
        const auto &name = layer->atom_at(1);
        if (!name.ends_with(".Cu") && !name.starts_with("dielectric ")) continue;
        edits.push_back({layer->byte_start, layer->byte_end, index < core.size() ? core[index] : ""});
        insertion = layer->byte_end;
        ++index;
    }
    std::string extra;
    for (; index < core.size(); ++index) extra += pcb.newline + pcb.indent + pcb.indent + pcb.indent + core[index];
    if (!extra.empty()) edits.push_back({insertion, insertion, extra});
}

// Private directory for the native model so project mask rules, custom rules
// and fabrication floors are loaded through exactly the normal file path.
struct TrialFiles {
    fs::path dir;
    TrialFiles() {
        dir = fs::temp_directory_path() / ("kr-layers-" + std::to_string(std::random_device{}()));
        if (!fs::create_directory(dir)) throw std::runtime_error("trial directory already exists");
    }
    ~TrialFiles() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    void put(const char *name, const std::string &text) const {
        std::ofstream file;
        file.exceptions(std::ios::failbit | std::ios::badbit);
        file.open(dir / name, std::ios::binary);
        file << text;
        file.close();
    }
};
} // namespace

LayerEdit edit_copper_layers(const KiCadPcb &pcb, const ApprovedStack &stack, const LayerConstraints &rules) {
    const int count = stack.copper_layers;
    if (count < 2 || count > 32 || count % 2)
        return {EditError::InvalidCount, "expected even copper count in [2,32]", {}};
    const auto old = pcb.copper_layer_names(), target = names(count);
    const auto *table = pcb.root.find("layers");
    const auto *setup = pcb.root.find("setup");
    const LayerEdit invalid{
        EditError::InvalidStackup, "missing or inconsistent approved stackup or layer table", {}};
    if (!table || !setup || pcb.root.find_all("layers").size() != 1 || pcb.root.find_all("setup").size() != 1 ||
        setup->find_all("stackup").size() > 1 || old.size() > 32 || old.size() % 2 ||
        old != names(static_cast<int>(old.size())))
        return invalid;
    std::set<std::string> removed;
    for (const auto &name : old)
        if (!contains(target, name)) removed.insert(name);
    auto refusal = safety(pcb, stack, rules, target, removed);
    if (refusal.error != EditError::None) return refusal;
    try {
        const auto core = core_layers(stack, target);
        if (core.empty()) return invalid;
        std::vector<Patch> edits;
        for (const auto &node : table->items) {
            if (!node.is_list) continue;
            const auto &name = node.atom_at(1);
            if (removed.contains(name)) edits.push_back({node.byte_start, node.byte_end, {}});
            if (name == "B.Cu") {
                std::string extra;
                for (int i = static_cast<int>(old.size()) - 1; i <= count - 2; ++i)
                    extra += "(" + std::to_string(2 * i + 2) + " " + quote_kicad_string(target[i]) + " signal)" +
                             pcb.newline + pcb.indent + pcb.indent;
                if (!extra.empty()) edits.push_back({node.byte_start, node.byte_start, extra});
            }
        }
        patch_core(pcb, *setup, stack, core, edits);
        std::sort(edits.begin(), edits.end(), [](const Patch &a, const Patch &b) { return a.begin > b.begin; });
        auto result = pcb.raw_text;
        for (const auto &e : edits) result.replace(e.begin, e.end - e.begin, e.bytes);
        const auto check = read_kicad_pcb(result);
        if (check.copper_layer_names() != target || check.stackup.copper_layers.size() != target.size())
            return invalid;
        // Keep the declared board thickness. Templates cannot silently
        // change it, including the solder masks already on the board.
        double thickness = 0;
        for (const auto &layer : check.stackup.copper_layers) thickness += layer.thickness_um.value_or(0);
        for (const auto &layer : check.stackup.dielectrics) thickness += layer.thickness_um.value_or(0);
        for (const auto &layer : check.stackup.solder_masks) thickness += layer.thickness_um.value_or(0);
        if (check.stackup.board_thickness_um && std::abs(*check.stackup.board_thickness_um - thickness) > 0.05)
            return {EditError::InvalidStackup, "approved stack thickness differs from board thickness", {}};
        for (int i = 0; i < count; ++i) {
            const auto *layer = check.find_layer(target[i]);
            if (!layer || layer->id != (i == 0 ? 0 : i == count - 1 ? 2 : 2 * i + 2)) return invalid;
        }
        return {EditError::None, {}, std::move(result)};
    } catch (const ParseError &) {
        return invalid;
    }
}

AirwireDensity airwire_density(const KiCadPcb &pcb) {
    using exact::Point;
    std::map<std::string, std::vector<Point>> nets;
    for (const auto &fp : pcb.footprints)
        for (const auto &pad : fp.pads) {
            if (!pad.net_name.empty() && !pad.copper_layers.empty()) {
                const auto nm = [](double um) {
                    const double value = std::round(um * 1000);
                    if (!(value >= std::numeric_limits<std::int32_t>::min() &&
                          value <= std::numeric_limits<std::int32_t>::max()))
                        throw std::invalid_argument("pad outside KiCad coordinate range");
                    return static_cast<std::int64_t>(value);
                };
                nets[pad.net_name].push_back({nm(pad.position_um.x), nm(pad.position_um.y)});
            }
        }
    AirwireDensity out;
    std::vector<std::pair<Point, Point>> edges;
    for (auto &[net, pts] : nets) {
        std::sort(pts.begin(), pts.end());
        // Prim, with lexicographic ties. KiCad's coordinate domain is signed 32-bit nm.
        const auto previous = edges.size();
        std::vector<bool> used(pts.size());
        std::vector<std::size_t> parent(pts.size());
        // Each squared component fits in 64 bits. The sum can require a carry.
        using Distance = std::pair<bool, std::uint64_t>;
        std::vector<Distance> best(pts.size(), {true, std::numeric_limits<std::uint64_t>::max()});
        best[0] = {false, 0};
        for (std::size_t step = 0; step < pts.size(); ++step) {
            std::size_t next = pts.size();
            for (std::size_t i = 0; i < pts.size(); ++i)
                if (!used[i] && (next == pts.size() || best[i] < best[next])) next = i;
            used[next] = true;
            auto a = pts[next], b = pts[parent[next]];
            if (step) {
                for (std::size_t i = 0; i < previous; ++i)
                    if (exact::crossing(a, b, edges[i].first, edges[i].second) == exact::Crossing::Cross)
                        ++out.crossings;
                edges.emplace_back(a, b);
            }
            for (std::size_t i = 0; i < pts.size(); ++i)
                if (!used[i]) {
                    const std::uint64_t x = std::abs(pts[i].x - a.x), y = std::abs(pts[i].y - a.y);
                    const Distance distance{x * x + y * y < x * x, x * x + y * y};
                    if (distance < best[i]) {
                        best[i] = distance;
                        parent[i] = next;
                    }
                }
        }
    }
    out.connections = edges.size();
    if (out.connections)
        out.airwire_crossings_per_connection = static_cast<double>(out.crossings) / out.connections;
    return out;
}

LayerAdvice advise_layer_stack(const std::string &path, const std::vector<ApprovedStack> &approved,
                               const LayerConstraints &rules, const LayerWork &work) {
    if (work.iterations < 1 || work.threads < 1 || approved.empty())
        throw std::invalid_argument("empty sweep or invalid work");
    const auto source = read_kicad_pcb_file(path);
    const auto project = load_companion_project(path).value_or("");
    const auto common = load_companion_dru_text(path);
    LayerAdvice advice;
    advice.input_sha256 = input_sha256(source.raw_text);
    advice.density = airwire_density(source);
    for (const auto &stack : approved) {
        auto &trial = advice.trials.emplace_back();
        trial.copper_layers = stack.copper_layers;
        trial.cost = stack.cost;
        auto edit = edit_copper_layers(source, stack, rules);
        if (edit.error != EditError::None) {
            trial.reason = edit.reason;
            continue;
        }
        try {
            auto dru = common;
            if (!stack.additional_rules.empty())
                dru = (dru.empty() ? "(version 1)" : dru) + "\n" + stack.additional_rules;
            for (const auto &name : source.copper_layer_names()) {
                if (!contains(names(stack.copper_layers), name) &&
                    (dru.find(name) != std::string::npos || project.find(name) != std::string::npos))
                    throw std::invalid_argument("rule references removed layer " + name);
            }
            TrialFiles scratch;
            scratch.put("trial.kicad_pcb", edit.bytes);
            if (!project.empty()) scratch.put("trial.kicad_pro", project);
            if (!dru.empty()) scratch.put("trial.kicad_dru", dru);
            auto model = load_native_board_for_routing((scratch.dir / "trial.kicad_pcb").string());
            auto options = model.options();
            options.threads = work.threads;
            options.max_iterations = work.iterations;
            options.incremental = 1;
            auto result = route_board(model.board, options);
            auto routed = write_routed_kicad_pcb(model.board, result, model.pcb);
            trial.connections = result.connections;
            trial.routed = result.connections_routed;
            trial.vias = static_cast<int>(read_kicad_pcb(routed).vias.size());
            PlanStageContext ctx{model.board, options, result, true};
            PlanStageOutcome outcome;
            const NativePlanInputs inputs{source, model.rules, {}, project, dru};
            // KiCad measures the untouched source as baseline. Do not allow the
            // verifier's repair loop to grant another routing pass to any stack.
            auto check = routed;
            verify_native_refill({true, 1.0, true}, ctx, inputs, work.kicad_cli, {}, check, outcome, false);
            trial.reason = outcome.note.empty() ? outcome.error : outcome.note;
            if (result.connections_off_board) trial.reason += " (off-board connections remain)";
            if (!outcome.unrouted_override || !outcome.drc_violations_override) continue;
            trial.kicad_version = outcome.checker_versions.at("kicad-cli");
            trial.opens = *outcome.unrouted_override;
            trial.new_drc_errors = *outcome.drc_violations_override;
            const bool passed = outcome.ok && trial.opens == 0 && trial.new_drc_errors == 0 &&
                                trial.routed == trial.connections && result.connections_off_board == 0;
            const auto score = [](const LayerTrial &t) {
                return std::tuple{t.new_drc_errors, t.opens, -t.routed, t.vias, t.cost};
            };
            if (passed || !advice.selected || score(trial) < score(advice.trials[*advice.selected])) {
                advice.selected = advice.trials.size() - 1;
                advice.routed_bytes = std::move(routed);
                advice.verdict = passed ? "first_passing_trial" : "best_partial_trial";
            }
            if (passed) break;
        } catch (const std::exception &e) {
            trial.reason = e.what();
        }
    }
    if (input_sha256(read_file(path)) != advice.input_sha256)
        throw std::runtime_error("source board changed during sweep");
    return advice;
}

std::string layer_stack_command(const std::vector<std::string> &args) {
    if (args.size() < 4 || (args[1] != "--copper-layers" && args[1] != "--try-layers"))
        throw std::invalid_argument("BOARD (--copper-layers N | --try-layers N,M,...) APPROVED_STACK...");
    std::istringstream counts(args[2]);
    std::vector<ApprovedStack> stacks;
    for (std::string token; std::getline(counts, token, ',');) {
        int n = 0;
        const auto end = token.data() + token.size();
        auto [ptr, ec] = std::from_chars(token.data(), end, n);
        if (ec != std::errc{} || ptr != end || stacks.size() + 3 >= args.size())
            throw std::invalid_argument("invalid layer list");
        ApprovedStack stack;
        stack.copper_layers = n;
        stack.cost = n;
        stack.stackup = read_file(args[3 + stacks.size()]);
        stacks.push_back(std::move(stack));
    }
    if (stacks.size() + 3 != args.size() || args[2].ends_with(',') ||
        (args[1] == "--copper-layers" && stacks.size() != 1))
        throw std::invalid_argument("one approved template required per count");
    if (args[1] == "--copper-layers") {
        auto edit = edit_copper_layers(read_kicad_pcb_file(args[0]), stacks.front());
        if (edit.error != EditError::None) throw std::invalid_argument(edit.reason);
        return edit.bytes;
    }
    const auto advice = advise_layer_stack(args[0], stacks);
    std::ostringstream out;
    out << advice.verdict << " input_sha256=" << advice.input_sha256
        << " airwire_crossings_per_connection=" << advice.density.airwire_crossings_per_connection << '\n';
    for (std::size_t i = 0; i < advice.trials.size(); ++i) {
        const auto &t = advice.trials[i];
        out << (advice.selected == i ? "selected " : "") << "layers=" << t.copper_layers << " cost=" << t.cost
            << " routed=" << t.routed << "/" << t.connections << " vias=" << t.vias << " opens=" << t.opens
            << " new_drc_errors=" << t.new_drc_errors << " " << t.reason << '\n';
    }
    return out.str();
}
} // namespace kr

#ifdef KR_LAYER_STACK_ADVISOR_MAIN
int main(int argc, char **argv) {
    try {
        std::cout << kr::layer_stack_command({argv + 1, argv + argc});
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
#endif
