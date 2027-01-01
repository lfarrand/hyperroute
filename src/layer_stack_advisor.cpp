// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/layer_stack_advisor.hpp"

#include "kr/bus_router.hpp"
#include "kr/copper_connected.hpp"
#include "kr/input_referee.hpp"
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
#include <iomanip>
#include <iostream>
#include <locale>
#include <limits>
#include <map>
#include <random>
#include <sstream>
#include <stdexcept>
#include <tuple>

namespace kr {
namespace {
namespace fs = std::filesystem;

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

namespace {
void check_layer_rules(const KiCadPcb &source, int count, const std::string &project, const std::string &dru) {
    for (const auto &layer : source.layers) {
        if (!layer.is_copper || layer.canonical_name == "B.Cu" || layer.copper_order < count - 1) continue;
        for (const auto &name : {layer.canonical_name, layer.user_name}) {
            if (!name.empty() && (dru.find(name) != std::string::npos || project.find(name) != std::string::npos))
                throw std::invalid_argument("rule references removed layer " + name);
        }
    }
}

// KiCad uses the last matching rule. Do not let a profile replace a common limit.
void check_extra_rules(const std::string &common, const std::string &extra) {
    if (extra.empty()) return;
    std::set<std::string> protected_kinds;
    for (const auto &rule : parse_dru_rules(common))
        for (const auto &constraint : rule.constraints) protected_kinds.insert(constraint.kind);
    const auto rules = parse_dru_rules(extra);
    if (rules.empty() || rules.size() != parse_kicad_sexpr_list(extra).size())
        throw std::invalid_argument("Use only KiCad rule records in the profile.");
    for (const auto &rule : rules) {
        if (rule.constraints.empty() || rule.severity == "ignore" || rule.severity == "exclusion")
            throw std::invalid_argument("The stack rule must set an active constraint.");
        for (const auto &constraint : rule.constraints)
            if (protected_kinds.contains(constraint.kind))
                throw std::invalid_argument("The stack rule can override a common " + constraint.kind + " rule.");
    }
}

int integer(std::string_view token) {
    int n = 0;
    const auto end = token.data() + token.size();
    const auto [ptr, ec] = std::from_chars(token.data(), end, n);
    if (ec != std::errc{} || ptr != end || n < 0) throw std::invalid_argument("Invalid unsigned integer.");
    return n;
}

std::vector<int> counts(const std::string &list) {
    std::istringstream input(list);
    std::vector<int> result;
    for (std::string token; std::getline(input, token, ',');) {
        const int n = integer(token);
        if (n < 2 || n > 32 || n % 2 || std::find(result.begin(), result.end(), n) != result.end())
            throw std::invalid_argument("Use distinct even counts from 2 to 32.");
        result.push_back(n);
    }
    if (result.empty() || list.ends_with(',')) throw std::invalid_argument("Invalid layer list.");
    return result;
}
} // namespace

LayerAdvice advise_layer_stack(const std::string &path, const std::vector<ApprovedStack> &approved,
                               const LayerConstraints &rules, const LayerWork &work) {
    if (work.iterations < 1 || work.threads < 1 || work.threads > 256 || approved.empty())
        throw std::invalid_argument("Empty sweep or invalid work limit.");
    auto stacks = approved;
    for (const auto &stack : stacks)
        if (stack.cost.has_value() != stacks.front().cost.has_value() || stack.cost.value_or(0) < 0)
            throw std::invalid_argument("Supply a price in cents for each stack or omit all prices.");
    std::stable_sort(stacks.begin(), stacks.end(), [](const auto &a, const auto &b) {
        return std::tie(a.cost, a.copper_layers) < std::tie(b.cost, b.copper_layers);
    });
    const auto source = read_kicad_pcb_file(path);
    const auto project = load_companion_project(path).value_or("");
    const auto common = load_companion_dru_text(path);
    LayerAdvice advice;
    advice.input_sha256 = input_sha256(source.raw_text);
    advice.project_sha256 = input_sha256(project);
    advice.density = airwire_density(source);
    for (const auto &stack : stacks) {
        auto &trial = advice.trials.emplace_back();
        trial.copper_layers = stack.copper_layers;
        trial.cost = stack.cost;
        if (stack.cost) trial.cost_delta = *stack.cost - *stacks.front().cost;
        trial.stack_sha256 = input_sha256(stack.stackup);
        auto dru = common;
        if (!stack.additional_rules.empty())
            dru = (dru.empty() ? "(version 1)" : dru) + "\n" + stack.additional_rules;
        trial.rules_sha256 = input_sha256(dru);
        auto edit = edit_copper_layers(source, stack, rules);
        if (edit.error != EditError::None) {
            trial.reason = edit.reason;
            continue;
        }
        try {
            check_layer_rules(source, stack.copper_layers, project, dru);
            check_extra_rules(common, stack.additional_rules);
            TrialFiles scratch;
            scratch.put("trial.kicad_pcb", edit.bytes);
            if (!project.empty()) scratch.put("trial.kicad_pro", project);
            if (!dru.empty()) scratch.put("trial.kicad_dru", dru);
            auto model = load_native_board_for_routing((scratch.dir / "trial.kicad_pcb").string());
            if (!model.board.warnings.empty()) throw std::invalid_argument(model.board.warnings.front());
            auto options = model.options();
            options.stackup = model.pcb.stackup;
            options.threads = work.threads;
            options.max_iterations = work.iterations;
            options.incremental = 1;
            auto result = route_board(model.board, options);
            trial.connections = result.connections;
            trial.routed = result.connections_routed;
            trial.expansions = result.expansions;
            trial.internal_violations = static_cast<int>(verify_routes(model.board, result, options).size());
            bool connected = true;
            for (int i = 0; i < static_cast<int>(model.board.nets.size()); ++i)
                if (!copper_connected(model.board, result, i, true)) connected = false;
            auto routed = write_routed_kicad_pcb(model.board, result, model.pcb);
            const auto output = read_kicad_pcb(routed);
            trial.vias = static_cast<int>(output.vias.size());
            if (!verify_board_against_input(model.pcb, output).passed)
                throw std::runtime_error("The route failed the board integrity check.");
            const NativePlanInputs inputs{model.pcb, model.rules, {}, project, dru};
            const auto check = check_layer_copy(inputs, work.kicad_cli, routed);
            trial.kicad_version = check.version;
            trial.opens = check.opens;
            trial.drc_violations = check.violations;
            if (trial.opens || trial.drc_violations || trial.internal_violations || !connected ||
                trial.routed != trial.connections || result.connections_off_board) {
                trial.reason = "Incomplete route or failed copper check.";
                continue;
            }
            advice.selected = advice.trials.size() - 1;
            advice.routed_bytes = std::move(routed);
            advice.verdict = "first_passing_trial";
            break;
        } catch (const std::exception &e) {
            trial.reason = e.what();
        }
    }
    if (input_sha256(read_file(path)) != advice.input_sha256)
        throw std::runtime_error("Source board changed during sweep.");
    return advice;
}

namespace {
LayerCommandResult execute_layers(const std::string &path, bool edit, const std::vector<int> &layers,
                                  const std::vector<fs::path> &files, const LayerWork &work) {
    if (files.size() != layers.size() || (edit && layers.size() != 1))
        throw std::invalid_argument("Supply one approved template per layer count.");
    std::vector<ApprovedStack> stacks;
    for (std::size_t i = 0; i < files.size(); ++i) {
        const auto &file = files[i];
        auto &stack = stacks.emplace_back();
        stack.copper_layers = layers[i];
        stack.stackup = read_file(file.string());
        const auto extra = fs::path(file).replace_extension(".rules");
        const auto quote = fs::path(file).replace_extension(".cents");
        if (fs::exists(extra)) stack.additional_rules = read_file(extra.string());
        if (!edit && fs::exists(quote)) {
            auto price = read_file(quote.string());
            while (price.ends_with('\n') || price.ends_with('\r')) price.pop_back();
            stack.cost = integer(price);
        }
    }
    if (edit) {
        const auto source = read_kicad_pcb_file(path);
        auto result = edit_copper_layers(source, stacks.front());
        if (result.error != EditError::None) throw std::invalid_argument(result.reason);
        const auto project = load_companion_project(path).value_or("");
        const auto dru = load_companion_dru_text(path);
        if (!stacks.front().additional_rules.empty())
            throw std::invalid_argument("Use the trial command for profiles with extra rules.");
        check_layer_rules(source, layers.front(), project, dru);
        const NativePlanInputs inputs{source, {}, {}, project, dru};
        const auto checked = check_layer_copy(inputs, work.kicad_cli, result.bytes);
        if (checked.violations || (checked.opens &&
            checked.opens > check_layer_copy(inputs, work.kicad_cli, source.raw_text).opens))
            throw std::runtime_error("KiCad found a violation or a new open connection.");
        return {path, {}, std::move(result.bytes), true};
    }
    const auto advice = advise_layer_stack(path, stacks, {}, work);
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << advice.verdict << " input_sha256=" << advice.input_sha256 << " project_sha256=" << advice.project_sha256
        << " iterations=" << work.iterations << " airwire_crossings_per_connection="
        << advice.density.airwire_crossings_per_connection << '\n';
    for (std::size_t i = 0; i < advice.trials.size(); ++i) {
        const auto &t = advice.trials[i];
        out << (advice.selected == i ? "selected " : "") << "layers=" << t.copper_layers
            << " stack_sha256=" << t.stack_sha256 << " rules_sha256=" << t.rules_sha256
            << " cost_cents=" << (t.cost ? std::to_string(*t.cost) : "unassessed")
            << " cost_delta=" << (t.cost_delta ? std::to_string(*t.cost_delta) : "unassessed")
            << " routed=" << t.routed << " unrouted=" << t.connections - t.routed
            << " vias=" << t.vias << " expansions=" << t.expansions << " opens=" << t.opens
            << " drc_violations=" << t.drc_violations << " internal_violations=" << t.internal_violations
            << " kicad=" << t.kicad_version << " reason=" << std::quoted(t.reason) << '\n';
    }
    return {path, {}, out.str(), advice.selected.has_value()};
}
} // namespace

LayerCommandResult run_layer_command(const std::vector<std::string> &args) {
    std::map<std::string, std::string> values;
    for (std::size_t i = 0; i < args.size(); i += 2) {
        const auto &key = args[i];
        if ((key != "--pcb-in" && key != "--pcb-out" && key != "--copper-layers" && key != "--try-layers" &&
             key != "--layer-profiles" && key != "--threads") || i + 1 == args.size() || args[i + 1].empty() ||
            args[i + 1].starts_with("--") || !values.emplace(key, args[i + 1]).second)
            throw std::invalid_argument("Invalid or duplicate layer option " + key);
    }
    const bool edit = values.contains("--copper-layers");
    const fs::path input = values["--pcb-in"];
    const fs::path output = values["--pcb-out"];
    if (edit == values.contains("--try-layers") || input.extension() != ".kicad_pcb" ||
        (edit ? output.extension() != ".kicad_pcb" || fs::exists(output) || values.contains("--threads")
              : !output.empty()))
        throw std::invalid_argument("Use --pcb-in with one layer action. Only an edit requires a new --pcb-out.");
    const auto layers = counts(values.at(edit ? "--copper-layers" : "--try-layers"));
    const fs::path dir = values.contains("--layer-profiles") ? fs::path(values.at("--layer-profiles")) : input.parent_path();
    std::vector<fs::path> files;
    for (int n : layers) files.push_back(dir / (std::to_string(n) + ".stackup"));
    LayerWork work;
    if (values.contains("--threads")) work.threads = integer(values.at("--threads"));
    auto result = execute_layers(input.string(), edit, layers, files, work);
    result.output = output.string();
    return result;
}

std::string layer_stack_command(const std::vector<std::string> &args) {
    if (args.size() < 4 || (args[1] != "--copper-layers" && args[1] != "--try-layers"))
        throw std::invalid_argument("Supply a board, an action, the counts and the approved stacks.");
    return execute_layers(args[0], args[1] == "--copper-layers", counts(args[2]),
                          {args.begin() + 3, args.end()}, {}).bytes;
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
