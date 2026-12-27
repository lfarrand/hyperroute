// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Check the clearance fixtures in test_tools.py. Do not run routing search or session import.
// With `replay`, check supplied paths on a DSN board for tools/designer_replay.py.
#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/free_angle_window.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/router.hpp"
#include "kr/ses_reader.hpp"
#include "obstacles.hpp"

#include <iomanip>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>

namespace {
using namespace kr;

int need(int index, const std::string& name) {
    if (index < 0) throw std::runtime_error("unknown name in a replay request: " + name);
    return index;
}

// Each request is one line with tab-separated fields:
//   wire PATH NET LAYER WIDTH X Y X Y ...
//   via  PATH NET DIAMETER DRILL TOP BOTTOM X Y
// Units are um in DSN axes. PATH `*` is the other copper of the designer. The reply gives the
// rules of each layer and net, then three rows for each path. `margin` uses the rules with the
// margin that the router adds. `rule` uses no margin. `copper` checks the other nets of `*`.
int replay(Board board, const RouterOptions& opt, std::istream& in) {
    std::cout << std::setprecision(15);
    for (const auto& l : board.layers) std::cout << "layer\t" << l.name << '\t' << (l.power ? 1 : 0) << '\n';
    for (const auto& n : board.nets) {
        const double diameter = n.via < 0 ? 0 : board.vias.at(static_cast<std::size_t>(n.via)).diameter;
        const double drill = n.via < 0 ? 0 : board.vias.at(static_cast<std::size_t>(n.via)).drill;
        std::cout << "net\t" << n.name << '\t' << (n.width > 0 ? n.width : board.default_width) << '\t' << n.min_width
                  << '\t' << diameter << '\t' << drill << '\t' << n.pads.size() << '\n';
    }
    struct Path {
        int net = -1;
        NetRoute route;
    };
    std::map<int, Path> paths;
    std::vector<FixedWire> wires;
    std::vector<FixedVia> vias;
    std::string line;
    while (std::getline(in, line)) {
        std::vector<std::string> f;
        std::istringstream fields(line);
        for (std::string v; std::getline(fields, v, '\t');) f.push_back(v);
        const bool wire = !f.empty() && f[0] == "wire";
        if (!(wire ? f.size() >= 9 && f.size() % 2 == 1 : f.size() == 9 && f[0] == "via"))
            throw std::runtime_error("bad replay request: " + line);
        const int net = need(board.net_index(f[2]), f[2]);
        Path* path = nullptr;
        if (f[1] != "*") {
            path = &paths[std::stoi(f[1])];
            if (path->net >= 0 && path->net != net) throw std::runtime_error("one path has two nets: " + line);
            path->net = net;
        }
        if (wire) {
            RoutedWire w{need(board.layer_index(f[3]), f[3]), std::stod(f[4]), {}};
            for (std::size_t i = 5; i < f.size(); i += 2) w.pts.push_back({std::stod(f[i]), std::stod(f[i + 1])});
            if (path) path->route.wires.push_back(w);
            else wires.push_back({net, w.layer, w.width, w.pts});
            continue;
        }
        ViaPadstack v;
        v.diameter = std::stod(f[3]);
        v.drill = std::stod(f[4]);
        v.top = need(board.layer_index(f[5]), f[5]);
        v.bot = need(board.layer_index(f[6]), f[6]);
        if (v.top > v.bot) std::swap(v.top, v.bot);
        const int last = static_cast<int>(board.layers.size()) - 1;
        if (v.top != 0 || v.bot != last) {
            v.kind = v.top == 0 || v.bot == last ? ViaKind::Blind : ViaKind::Buried;
            v.layer_from = v.top;
            v.layer_to = v.bot;
        }
        v.name = "replay_" + f[3] + "_" + f[4] + "_" + std::to_string(v.top) + "_" + std::to_string(v.bot);
        int index = 0;
        while (index < static_cast<int>(board.vias.size()) && board.vias[static_cast<std::size_t>(index)].name != v.name)
            ++index;
        if (index == static_cast<int>(board.vias.size())) board.vias.push_back(v);
        const Vec2 pos{std::stod(f[7]), std::stod(f[8])};
        if (path) path->route.vias.push_back({index, pos});
        else vias.push_back({net, index, pos});
    }
    auto print = [&](int id, const char* kind, const std::vector<Violation>& found) {
        std::string json = kr::detail::violations_json(board, found);
        for (char& c : json)
            if (c == '\n') c = ' ';
        std::cout << kind << '\t' << id << '\t' << json << '\n';
    };
    RouterOptions rule = opt;
    rule.clearance_margin_um = 0;
    Board others = board;
    others.fixed_wires = wires;
    others.fixed_vias = vias;
    const kr::detail::StaticChecker bare(board, rule), copper(others, rule);
    auto check = [&](const kr::detail::StaticChecker& checker, const Path& path) {
        std::vector<Violation> found;
        for (const auto& w : path.route.wires)
            for (std::size_t i = 1; i < w.pts.size(); ++i)
                checker.check(path.net, w.layer, false, Shape::capsule(w.pts[i - 1], w.pts[i], w.width / 2), 0, found);
        for (const auto& v : path.route.vias) {
            const auto& stack = board.vias[static_cast<std::size_t>(v.padstack)];
            const Shape disk = Shape::circle(v.pos, stack.diameter / 2);
            if (stack.kind == ViaKind::Through) checker.check(path.net, -1, true, disk, stack.drill, found);
            else
                for (int l = stack.top; l <= stack.bot; ++l) checker.check(path.net, l, true, disk, stack.drill, found);
        }
        return found;
    };
    for (const auto& [id, path] : paths) {
        RouteResult result;
        result.nets.resize(board.nets.size());
        result.nets[static_cast<std::size_t>(path.net)] = path.route;
        print(id, "margin", verify_routes(board, result, opt));
        print(id, "rule", verify_routes(board, result, rule));
        // The bare board gives the pads and the edge. Keep only the findings that `*` adds.
        std::set<std::tuple<std::string, double, double>> known;
        for (const auto& v : check(bare, path)) known.insert({v.what, v.where.x, v.where.y});
        std::vector<Violation> added;
        for (const auto& v : check(copper, path))
            if (v.net_b != path.net && !known.contains({v.what, v.where.x, v.where.y})) added.push_back(v);
        print(id, "copper", added);
    }
    return 0;
}

int free_angle_mode(Board board, const RouterOptions& opt, const WindowSearchOptions& sopt,
                    const std::string& ses_path, std::istream& in) {
    SesData ses_storage;
    const SesData* ses_ptr = nullptr;
    if (!ses_path.empty()) {
        ses_storage = read_ses_file(ses_path);
        ses_ptr = &ses_storage;
    }

    // KiCad's Specctra DSN exporter disambiguates duplicate component references with `_<digits>`
    // and duplicate pin numbers on one footprint with `@<digits>`.
    auto dsn_name_matches = [](std::string_view dsn_name, std::string_view pcb_name, char sep) -> bool {
        if (dsn_name == pcb_name) return true;
        if (pcb_name.empty() || dsn_name.size() <= pcb_name.size() + 1 ||
            dsn_name.substr(0, pcb_name.size()) != pcb_name || dsn_name[pcb_name.size()] != sep) {
            return false;
        }
        for (std::size_t i = pcb_name.size() + 1; i < dsn_name.size(); ++i) {
            if (dsn_name[i] < '0' || dsn_name[i] > '9') return false;
        }
        return true;
    };

    auto find_pad = [&](int net, const std::string& ref, const std::string& pin, double x, double y) -> int {
        int best_match = -1;
        double best_match_d = 1e300;
        int best_any = -1;
        double best_any_d = 1e300;
        for (int pi = 0; pi < static_cast<int>(board.pads.size()); ++pi) {
            const Pad& p = board.pads[static_cast<std::size_t>(pi)];
            if (p.net != net) continue;
            const double d = norm(p.pos - Vec2{x, y});
            const bool name_ok = sopt.grid_only
                                     ? (dsn_name_matches(p.ref, ref, '_') && dsn_name_matches(p.pin, pin, '@'))
                                     : (p.ref == ref && p.pin == pin);
            if (name_ok && d < best_match_d) {
                best_match_d = d;
                best_match = pi;
            }
            if (d < best_any_d) {
                best_any_d = d;
                best_any = pi;
            }
        }
        if (sopt.grid_only && (best_match < 0 || best_match_d > 2.0))
            throw std::runtime_error("cannot match pad " + ref + "-" + pin);
        return best_match >= 0 ? best_match : best_any;
    };

    std::vector<WindowConnectionSpec> specs;
    std::map<std::string, std::size_t> by_id;
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        std::vector<std::string> f;
        std::istringstream fields(line);
        for (std::string v; std::getline(fields, v, '\t');) f.push_back(v);
        if (f.empty()) continue;
        if (f[0] == "conn") {
            if (f.size() != 3 && f.size() != 7) throw std::runtime_error("bad conn line: " + line);
            WindowConnectionSpec c;
            c.id = f[1];
            c.net = board.net_index(f[2]);
            if (f.size() == 7) {
                c.anchor_a = {std::stod(f[3]), std::stod(f[4])};
                c.anchor_b = {std::stod(f[5]), std::stod(f[6])};
                c.has_anchors = true;
            }
            by_id[c.id] = specs.size();
            specs.push_back(std::move(c));
        } else if (f[0] == "pad_a" || f[0] == "pad_b") {
            if (f.size() != 6) throw std::runtime_error("bad pad line: " + line);
            auto it = by_id.find(f[1]);
            if (it == by_id.end()) throw std::runtime_error("unknown conn id: " + f[1]);
            auto& c = specs[it->second];
            if (c.net >= 0) {
                const int pi = find_pad(c.net, f[2], f[3], std::stod(f[4]), std::stod(f[5]));
                if (pi >= 0) {
                    if (f[0] == "pad_a") c.group_a_pads.push_back(pi);
                    else c.group_b_pads.push_back(pi);
                }
            }
        } else if (f[0] == "cu_a" || f[0] == "cu_b") {
            if (f.size() != 5) throw std::runtime_error("bad cu line: " + line);
            auto it = by_id.find(f[1]);
            if (it == by_id.end()) throw std::runtime_error("unknown conn id: " + f[1]);
            auto& c = specs[it->second];
            const int layer = (f[2] == "*") ? -1 : board.layer_index(f[2]);
            if (f[2] == "*" || layer >= 0) {
                WindowTerminalPoint pt{layer, {std::stod(f[3]), std::stod(f[4])}};
                if (f[0] == "cu_a") c.group_a_copper.push_back(pt);
                else c.group_b_copper.push_back(pt);
            }
        } else {
            throw std::runtime_error("unknown free-angle request: " + line);
        }
    }

    if (sopt.grid_only && sopt.include_routed_copper && !ses_ptr)
        throw std::runtime_error("grid replay requires a session for routed copper");
    const auto results = analyze_free_angle_windows(board, opt, sopt, specs, ses_ptr);
    for (const auto& r : results) {
        std::cout << window_search_result_to_json(r, sopt.grid_only) << '\n';
    }
    return 0;
}
}  // namespace

int main(int argc, char** argv) try {
    if (argc >= 3 && std::string_view(argv[2]) == "free-angle") {
        RouterOptions opt;
        WindowSearchOptions sopt;
        std::string ses_path;
        for (int i = 3; i < argc; i += 2) {
            if (i + 1 == argc) throw std::runtime_error(std::string("missing value for: ") + argv[i]);
            const std::string_view key(argv[i]);
            const std::string val(argv[i + 1]);
            if (key == "--ses") ses_path = val;
            else if (key == "--grid-um") sopt.grid_um = std::stod(val);
            else if (key == "--grid-only") sopt.grid_only = val == "1";
            else if (key == "--phase-x") sopt.grid_phase.x = std::stod(val);
            else if (key == "--phase-y") sopt.grid_phase.y = std::stod(val);
            else if (key == "--routed") sopt.include_routed_copper = (val != "0" && val != "false");
            else if (key == "--edge-clearance-um") opt.edge_clearance_um = std::stod(val);
            else if (key == "--min-clearance-um") opt.min_clearance_um = std::stod(val);
            else if (key == "--hole-clearance-um") opt.hole_clearance_um = std::stod(val);
            else if (key == "--hole-to-hole-um") opt.hole_to_hole_um = std::stod(val);
            else if (key == "--max-grid-exp") sopt.max_grid_expansions = std::stoi(val);
            else if (key == "--max-off45-exp") sopt.max_offgrid45_expansions = std::stoi(val);
            else if (key == "--max-free-exp") sopt.max_free_angle_expansions = std::stoi(val);
            else throw std::runtime_error(std::string("bad free-angle option: ") + argv[i]);
        }
        return free_angle_mode(read_dsn(read_file(argv[1])), opt, sopt, ses_path, std::cin);
    }
    if (argc >= 3 && std::string_view(argv[2]) == "replay") {
        RouterOptions opt;
        const std::map<std::string, double*> rules{{"--edge-clearance-um", &opt.edge_clearance_um},
                                                   {"--min-clearance-um", &opt.min_clearance_um},
                                                   {"--hole-clearance-um", &opt.hole_clearance_um},
                                                   {"--hole-to-hole-um", &opt.hole_to_hole_um},
                                                   {"--hole-to-hole-other-net-um", &opt.hole_to_hole_other_net_um}};
        for (int i = 3; i < argc; i += 2) {
            const auto rule = rules.find(argv[i]);
            if (rule == rules.end() || i + 1 == argc) throw std::runtime_error(std::string("bad rule: ") + argv[i]);
            *rule->second = std::stod(argv[i + 1]);
        }
        return replay(read_dsn(read_file(argv[1])), opt, std::cin);
    }
    if (argc != 2) return 2;
    const std::string_view path(argv[1]);
    kr::Board board;
    kr::RouteResult result;
    if (path.size() >= 4 && path.substr(path.size() - 4) == ".dsn") {
        board = kr::read_dsn(kr::read_file(argv[1]));
        result.nets.resize(board.nets.size());
        for (const auto& w : board.fixed_wires) {
            if (w.net < 0 || w.layer < 0 || static_cast<std::size_t>(w.net) >= result.nets.size()) return 3;
            result.nets[static_cast<std::size_t>(w.net)].wires.push_back({w.layer, w.width, w.pts});
        }
        board.fixed_wires.clear();
    } else {
        const auto pcb = kr::read_kicad_pcb_file(argv[1]);
        board.layers = {{"F.Cu"}, {"B.Cu"}};
        board.nets.resize(2);
        board.nets[0].name = "A";
        board.nets[1].name = "B";
        for (auto& net : board.nets) net.clearance = 200;
        result.nets.resize(board.nets.size());
        for (const auto& s : pcb.segments) {
            const int net = board.net_index(s.net_name);
            const int layer = board.layer_index(s.layer);
            if (net < 0 || layer < 0) return 3;
            result.nets[static_cast<std::size_t>(net)].wires.push_back(
                {layer, s.width_um, {{s.start_um.x, -s.start_um.y}, {s.end_um.x, -s.end_um.y}}});
        }
    }
    const auto findings = kr::verify_routes(board, result, {});
    std::cout << "{\"verifier_violations\":" << kr::detail::violations_json(board, findings) << "}\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
