// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string_view>

#include "kr/bus_router.hpp"
#include "kr/kicad_pcb.hpp"
#include "route_checks.hpp"
#include "connections.hpp"
#include "scores.hpp"

namespace {
using namespace kr;

void require(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

// Check both sides of each half unit and a final chunk with one row.
void check_scores() {
    constexpr auto n = kGpu2MaxCandidatesPerChunk + 1;
    BgaCandidateBatch e;
    LayerAssignBatch a;
    for (std::uint32_t i = 0; i < n; ++i) {
        e.bga_idx.push_back(0);
        e.length_nm.push_back(1000LL * i + 499 + i % 3);
        e.target_misalign_nm.push_back(1000000LL * i + 499999 + i % 3);
        e.via_count.push_back(i % 2);
        e.via_span_layers.push_back(i % 16);
        e.channel_demand.push_back(i % 30);
        e.crossing_inversions.push_back(i % 7);
        e.ring_layer_mismatch.push_back(i % 4);
        e.non_primary_dogbone.push_back(i % 2);
        a.net_idx.push_back(i);
        a.tile_overflow_delta.push_back(i);
        a.via_span_cost.push_back(i % 16);
        a.non_pref_dir_penalty.push_back(i % 5);
        a.ref_plane_dist_penalty.push_back(i % 9);
        a.bus_mismatch_penalty.push_back(i % 3);
        a.legal.push_back(i % 7 != 0);
    }
    BgaScoringWeights weights;
    weights.target_misalign_per_mm = 100000;
    gpu2::Dispatches stats;
    std::vector<std::int64_t> out;
    gpu2::score(e, weights, out, stats);
    score_bga_escape_batch_cpu(e, weights);
    require(out == e.scores, "Incorrect HIP escape score.");
    gpu2::score(a, {}, out, stats);
    score_layer_assign_batch_cpu(a, {});
    require(out == a.scores, "Incorrect HIP layer score.");
    require(stats.chunks == 4 && stats.rows == 2 * n, "Incorrect HIP chunk count.");
    std::cout << "synthetic_score_rows=" << stats.rows << " chunks=" << stats.chunks << " incorrect_scores=0\n";
}

// Use the same pads and rules for both KiCad checks. The native writer adds the CPU copper.
void export_board(const std::filesystem::path& dir, const Board& b, const RouteResult& route) {
    std::ostringstream pcb;
    pcb << "(kicad_pcb (version 20260206) (generator \"gpu2\")\n(layers\n";
    for (std::size_t i = 0; i < b.layers.size(); ++i) {
        const auto id = i == 0 ? 0 : i + 1 == b.layers.size() ? 2 : 2 * (i + 1);
        pcb << '(' << id << " \"" << b.layers[i].name << "\" "
            << (b.layers[i].power ? "power" : "signal") << ")\n";
    }
    const auto corner = b.boundaries.front()[2];
    pcb << "(25 \"Edge.Cuts\" user))\n(gr_rect (start 0 0) (end " << corner.x / 1000 << ' '
        << -corner.y / 1000 << ") (stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\"))\n";
    std::string ref;
    Vec2 origin{};
    for (const auto& pad : b.pads) {
        if (ref != pad.ref) {
            if (!ref.empty()) pcb << ")\n";
            ref = pad.ref;
            origin = pad.pos;
            pcb << "(footprint \"Synthetic_BGA\" (layer \"F.Cu\") (at " << origin.x / 1000 << ' '
                << -origin.y / 1000 << ") (property \"Reference\" \"" << ref << "\")\n";
        }
        const auto p = pad.pos - origin;
        const double diameter = pad.copper.front().shape.r / 500;
        pcb << "(pad \"" << pad.pin << "\" smd circle (at " << p.x / 1000 << ' ' << -p.y / 1000
            << ") (size " << diameter << ' ' << diameter << ") (layers \"F.Cu\")";
        if (pad.net >= 0) pcb << " (net \"" << b.nets[pad.net].name << "\")";
        pcb << ")\n";
    }
    pcb << "))\n";
    const auto before = read_kicad_pcb(pcb.str());
    const auto after = write_routed_kicad_pcb(b, route, before);
    const auto write = [](const std::filesystem::path& path, const std::string& text) {
        std::ofstream file;
        file.exceptions(std::ios::failbit | std::ios::badbit);
        file.open(path, std::ios::binary);
        file << text;
        file.close();
    };
    for (bool routed : {false, true}) {
        const auto stem = "synthetic-" + std::to_string(b.layers.size()) +
                          (b.nets.size() == 5000 ? "-carrier" : "") + (routed ? "-after" : "-before");
        write(dir / (stem + ".kicad_pcb"), routed ? after : pcb.str());
        write(dir / (stem + ".kicad_pro"), R"({
  "board": {"design_settings": {"rules": {
    "min_clearance": 0.1, "min_track_width": 0.1, "min_copper_edge_clearance": 0.5,
    "min_hole_clearance": 0.25, "min_hole_to_hole": 0.25, "min_through_hole_diameter": 0.15,
    "min_via_annular_width": 0.075, "min_via_diameter": 0.3
  }}},
  "net_settings": {"classes": [{"name": "Default", "clearance": 0.1, "track_width": 0.1,
    "via_diameter": 0.3, "via_drill": 0.15}]}
}
)");
    }
}

// The generator pairs the two adjacent halves first. Keep the unused pads as obstacles.
SyntheticCarrierBoard facing_pairs(int layers) {
    CarrierGeneratorConfig cfg;
    cfg.bga_grid_x = 2;
    cfg.bga_grid_y = 5;
    cfg.bga_rows = 12;
    cfg.bga_cols = 10;
    cfg.pitch_nm = layers == 8 ? 1000000 : 800000;
    cfg.copper_layers = layers;
    cfg.target_nets = cfg.bga_grid_y * cfg.bga_rows * cfg.bga_cols / 2;
    auto carrier = make_synthetic_multibga_carrier(cfg);
    for (std::size_t i = 0; i < carrier.bgas.size(); ++i) {
        auto& bga = carrier.bgas[i];
        bga.exit_sides = {false, false, i % 2 == 0, i % 2 != 0};
        std::erase_if(bga.balls, [](const auto& ball) { return ball.net_index < 0; });
        std::sort(bga.balls.begin(), bga.balls.end(), [](const auto& a, const auto& b) {
            return a.net_index < b.net_index;
        });
    }
    return carrier;
}

// Check each path before the CPU connects the exits.
void check_exits(const Board& b, const BgaEscapeResult& escape, const RouteResult& route) {
    Board probe;
    probe.layers = b.layers;
    probe.vias = b.vias;
    probe.pads.resize(2);
    probe.nets.resize(1);
    probe.nets[0].pads = {0, 1};
    RouteResult copper;
    copper.nets.resize(1);
    for (const auto& c : escape.chosen) {
        probe.pads[0].copper = b.pads.at(c.pad_index).copper;
        probe.pads[1].copper = {{c.escape_layer, Shape::circle(c.exit_point, 0)}};
        copper.nets[0] = route.nets.at(c.net_index);
        require(krtest::copper_connected(probe, copper, 0), "Open escape at pad " + std::to_string(c.pad_index));
    }
}

enum class Fixture { Pairs, EscapeOnly, Carrier };

void run(const SyntheticCarrierBoard& carrier, Fixture fixture, const std::filesystem::path& dir) {
    const bool pairs = fixture == Fixture::Pairs;
    const bool connect = fixture != Fixture::EscapeOnly;
    const auto lanes = fixture == Fixture::Carrier ? gpu2::carrier_lanes(carrier) : std::vector<BgaArraySpec>{};
    const auto& groups = fixture == Fixture::Carrier ? lanes : carrier.bgas;
    const auto& b = carrier.board;
    const auto& problem = carrier.layer_problem;
    RouterOptions rules;
    rules.edge_clearance_um = 500;
    rules.hole_clearance_um = 250;
    rules.hole_to_hole_um = 250;
    std::cout << "synthetic=" << (pairs ? "pairs" : connect ? "carrier" : "escape-only") << " layers=" << b.layers.size()
              << " bgas=" << carrier.bgas.size() << " nets=" << b.nets.size() << std::endl;
    require(b.nets.size() == (pairs ? 300 : 5000), "Incorrect net count.");

    std::string geometry, assignment;
    for (bool hip : {false, true}) {
        for (int threads : {1, 16}) {
            gpu2::Dispatches escapes, layers;
            auto eo = fixture == Fixture::Carrier ? gpu2::lane_options() : BgaEscapeOptions{};
            LayerAssignOptions lo;
            eo.threads = lo.threads = threads;
            if (hip) {
                eo.advisory_scorer = [&](const auto& batch, auto& out) {
                    gpu2::score(batch, eo.weights, out, escapes);
                };
                lo.advisory_scorer = [&](const auto& batch, auto& out) {
                    gpu2::score(batch, problem.weights, out, layers);
                };
            }
            RouteResult route;
            const auto e = solve_bga_escapes_cpu_authoritative(b, groups, rules, eo, route);
            const auto a = solve_layer_assignment_cpu_authoritative(problem, lo);
            require(e.ok, e.error);
            require(a.ok, a.error);
            require(!e.advisory_anomalies_rejected && !a.advisory_anomalies_rejected, "Incorrect HIP scores.");
            require(e.chosen.size() == 2 * b.nets.size() && e.escaped_balls == e.total_balls,
                    "Incomplete escape " + std::to_string(e.chosen.size()));
            require(a.assigned_layer.size() == b.nets.size(), "Incomplete layer assignment.");
            for (int layer : a.assigned_layer)
                require(layer >= 0 && !problem.layers.at(layer).is_plane, "Incorrect signal layer.");
            if (hip) {
                require(escapes.rows == static_cast<std::size_t>(e.candidates_generated) &&
                        escapes.chunks == e.chunks.size() && escapes.rows >= kGpu2MinDispatchCandidates &&
                        layers.chunks == a.chunks.size() && layers.rows >= b.nets.size() * b.layers.size(),
                        "Incomplete HIP dispatch.");
            }
            check_exits(b, e, route);
            if (connect) {
                gpu2::join_exits(b, e, route);
                for (int i = 0; i < static_cast<int>(b.nets.size()); ++i)
                    require(krtest::copper_connected(b, route, i), "Open net " + std::to_string(i));
            }
            require(verify_routes(b, route, rules).empty(), "The CPU found a clearance violation.");
            const auto hash = hash_route_result_sha256(route);
            if (geometry.empty()) {
                geometry = hash;
                assignment = a.result_sha256;
            }
            require(geometry == hash && assignment == a.result_sha256, "The CPU results differ.");
            if (connect && hip && threads == 16) export_board(dir, b, route);
            std::cout << "mode=" << (hip ? "HIP" : "CPU") << " threads=" << threads
                      << " escaped=" << e.escaped_balls << " candidates=" << e.candidates_generated
                      << " connected=" << (connect ? b.nets.size() : 0)
                      << " assigned=" << a.assigned_layer.size() << " hip_escape_chunks=" << escapes.chunks
                      << " hip_layer_rows=" << layers.rows << " hip_layer_chunks=" << layers.chunks
                      << " incorrect_scores=" << e.advisory_anomalies_rejected + a.advisory_anomalies_rejected
                      << " clearance_errors=" << e.verify_violations
                      << " copper_sha256=" << hash << " assignment_sha256=" << assignment << std::endl;
        }
    }
}
}  // namespace

int main(int argc, char** argv) try {
    require(argc == 2, "Usage: kr_gpu2_screen OUTPUT_DIRECTORY | --scores");
    kr::BgaMacroReport report;
    gpu2::select_device(report);
    const auto& device = *report.selected_device;
    std::cout << "device=" << device.ordinal << " name=" << device.name << " arch=" << device.arch
              << " adapters_probed=" << report.adapters_probed
              << " chunk_cap=" << kr::kGpu2MaxCandidatesPerChunk << '\n';
    if (std::string_view(argv[1]) == "--scores") {
        check_scores();
        return 0;
    }
    std::filesystem::create_directories(argv[1]);
    for (int layers : {8, 16}) run(facing_pairs(layers), Fixture::Pairs, argv[1]);
    kr::CarrierGeneratorConfig cfg;
    cfg.bga_grid_x = cfg.bga_grid_y = 10;
    cfg.bga_rows = cfg.bga_cols = 10;
    cfg.pitch_nm = 800000;
    cfg.copper_layers = 16;
    const auto carrier = kr::make_synthetic_multibga_carrier(cfg);
    run(carrier, Fixture::EscapeOnly, argv[1]);
    run(carrier, Fixture::Carrier, argv[1]);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
