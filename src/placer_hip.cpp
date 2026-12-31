// SPDX-License-Identifier: AGPL-3.0-or-later
#include "kr/placer_hip.hpp"

#include "gpu_placer_internal.hpp"
#include "kr/floorplan_check.hpp"

#include <cmath>
#include <limits>
#include <random>
#include <stdexcept>
#include <tuple>

namespace kr::hip_placer {

std::optional<Device> select_device(std::span<const Device> devices, std::string_view name) {
    std::optional<Device> best;
    for (const auto& d : devices) {
        if (d.integrated || !d.gcnArchName.starts_with("gfx") || d.wave_size != 32 ||
            d.device_name.find(name) == std::string::npos) continue;
        if (!best || std::tie(d.totalGlobalMem, d.multiProcessorCount) >
                     std::tie(best->totalGlobalMem, best->multiProcessorCount)) best = d;
    }
    return best;
}

#ifdef KR_HIP_PLACER
using namespace grid_placement;
std::vector<Device> enumerate();
void descend(const Device&, Data&, Step&, unsigned starts, int iterations);

namespace {
float scalar(double value) {
    if (!std::isfinite(value) || std::abs(value) > std::numeric_limits<float>::max())
        throw std::invalid_argument("Placement value outside the HIP grid range.");
    return static_cast<float>(value);
}

// Follow the grid shader's exact record order and 24-bit seed samples. Shape
// and pin offsets are local to a part. Only the pose ranges use the board origin.
Data pack(const PlacerBoard& board, const GpuPlacerOptions& options,
          const std::vector<std::uint8_t>& movable, Step& s) {
    const auto box = board.outline_bbox();
    s.width = scalar(box.x1 - box.x0);
    s.height = scalar(box.y1 - box.y0);
    s.gamma = scalar(options.placement.lse_gamma_um);
    const double cell = std::min(s.width, s.height) / 16.0;
    s.density_weight = scalar(cell * options.placement.density_weight);
    if (cell <= 0 || s.gamma <= 0) throw std::invalid_argument("Invalid grid extent or smoothing length.");
    std::size_t records = board.parts.size() * (2 + 2 * options.starts);
    for (const auto& part : board.parts) records += 2 * part.pins.size();
    if (records >= (1u << 24)) throw std::invalid_argument("Grid indices exceed float precision.");
    s.count = static_cast<unsigned>(board.parts.size());
    Data data(2 * s.count);
    data.reserve(records);
    std::map<std::string, float> weights;
    std::map<std::string, Data> nets;
    for (const auto& net : board.nets) weights[net.name] = scalar(net.weight);
    for (unsigned i = 0; i < s.count; ++i) {
        auto part = board.parts[i];
        part.pos_um = {};
        const auto b = placer_part_courtyard_world(part);
        const double w = b.x1 - b.x0, h = b.y1 - b.y0;
        const double sx = std::max(w / 2, s.width / 16.0), sy = std::max(h / 2, s.height / 16.0);
        data[2*i] = {scalar((b.x0 + b.x1) / 2), scalar((b.y0 + b.y1) / 2), scalar(sx), scalar(sy)};
        data[2*i+1] = {0, 0, part.side == PlacerSide::Front ? 0.f : 1.f, scalar((w / sx) * (h / sy))};
        for (const auto& pin : part.pins) {
            if (pin.net_name.empty()) continue;
            const auto p = placer_part_pin_world(part, pin);
            nets[pin.net_name].push_back({scalar(p.x), scalar(p.y), float(i), 0});
        }
    }
    std::vector<Data> links(s.count);
    for (const auto& [name, pins] : nets) {
        if (pins.size() < 2) continue;
        const auto begin = data.size();
        const auto weight = weights.contains(name) ? weights.at(name) : 1.f;
        for (const auto& pin : pins) {
            links[unsigned(pin.z)].push_back({float(data.size()), float(begin), float(begin + pins.size()), weight});
            data.push_back(pin);
        }
    }
    for (unsigned i = 0; i < s.count; ++i) {
        data[2*i+1].x = float(data.size());
        data.insert(data.end(), links[i].begin(), links[i].end());
        data[2*i+1].y = float(data.size());
    }
    s.input = unsigned(data.size());
    s.output = s.input + s.count * options.starts;
    std::mt19937_64 rng(options.placement.seed);
    auto sample = [&] { return float(rng() >> 40) / 16777216.f; };
    for (unsigned k = 0; k < options.starts; ++k) {
        for (unsigned i = 0; i < s.count; ++i) {
            const auto p = board.parts[i].pos_um;
            data.push_back(movable[i] ? Record{sample() * s.width, sample() * s.height, 1, 0}
                                      : Record{scalar(p.x - box.x0), scalar(p.y - box.y0), 0, 0});
        }
    }
    data.resize(s.output + s.count * options.starts);
    return data;
}

// Enforce zero intersections even for pairs of locked parts for which a
// board rule would otherwise permit a negative gap.
bool poses_ok(const PlacerBoard& candidate, const PlacerBoard& board, const PlacerOptions& opt,
              const std::vector<std::uint8_t>& movable) {
    std::vector<Box> boxes;
    for (const auto& p : candidate.parts) {
        const auto i = boxes.size();
        const auto& original = board.parts[i];
        if (!is_part_on_board(candidate, p)) return false;
        if (!movable[i] && (p.pos_um.x != original.pos_um.x || p.pos_um.y != original.pos_um.y ||
            p.angle_deg != original.angle_deg || p.side != original.side)) return false;
        if (p.side != original.side && !(original.allow_side_flip && opt.allow_side_flip)) return false;
        if (movable[i]) {
            const auto& allowed = original.allowed_rotations_deg;
            if ((opt.quarter_turns_only || !allowed.empty()) && std::fmod(p.angle_deg, 90.0) != 0) return false;
            if (!allowed.empty() && std::none_of(allowed.begin(), allowed.end(), [&](int a) {
                    return std::fmod(p.angle_deg - a, 360.0) == 0;
                })) return false;
        }
        const auto b = placer_part_courtyard_world(p);
        for (std::size_t j = 0; j < i; ++j) {
            const auto a = boxes[j];
            if (candidate.parts[j].side == p.side && std::max(a.x0, b.x0) < std::min(a.x1, b.x1) &&
                std::max(a.y0, b.y0) < std::min(a.y1, b.y1)) return false;
        }
        boxes.push_back(b);
    }
    return true;
}
}  // namespace
#endif

Result place(const PlacerBoard& board, const FloorplanSpec& floorplan,
             const GpuPlacerOptions& options, const PlacerRouteScorer& scorer) {
    Result result;
    auto cpu = [&](const std::string& reason) {
        auto fallback = options;
        fallback.cpu_reference = true;
        Result reference;
        static_cast<GpuPlacerResult&>(reference) = place_board_gpu(board, floorplan, fallback, scorer);
        reference.fallback_reason = reason;
        return reference;
    };
    if (options.cpu_reference) return cpu({});
#ifndef KR_HIP_PLACER
    return cpu("HIP placement was not built.");
#else
    const auto& opt = options.placement;
    if (!scorer || board.parts.empty() || !options.starts || options.starts > 65535 ||
        opt.max_global_iters < 1 || opt.mode == PlacerMode::Off) {
        result.error = "Supply parts, a placement mode, a router, 1 to 65535 starts and at least one step.";
        return result;
    }
    if (!validate_placer_board(board, opt, &result.error) || !validate_floorplan(floorplan, &result.error))
        return result;
    if (!floorplan.empty() && !check_floorplan_feasibility(board, floorplan, opt).ok) {
        result.error = "The floorplan is not feasible.";
        return result;
    }

    const auto movable = classify_movable_mask(board, opt.mode, &floorplan);
    Step step{};
    Data data;
    try {
        result.adapter = select_device(enumerate(), options.device);
        if (!result.adapter) throw std::runtime_error("No matching discrete Wave32 HIP device.");
        data = pack(board, options, movable, step);
        descend(*result.adapter, data, step, options.starts, opt.max_global_iters);
    } catch (const std::invalid_argument& e) {
        result.error = e.what();
        return result;
    } catch (const std::runtime_error& e) {
        // Discard all device output. Start the reference from the original board and seed.
        return cpu(e.what());
    }
    result.device = result.adapter->device_name;
    result.driver = std::to_string(result.adapter->driver);
    result.variant = "hip-grid-lse";
    result.starts = options.starts;
    const auto bounds = board.outline_bbox();
    for (unsigned k = 0; k < options.starts; ++k) {
        auto candidate = board;
        for (unsigned i = 0; i < step.count; ++i) {
            if (!movable[i]) continue;
            const auto p = data[step.input + k * step.count + i];
            candidate.parts[i].pos_um = {bounds.x0 + p.x, bounds.y0 + p.y};
        }
        if (!validate_placer_board(candidate, opt) || !legalize_placement(candidate, floorplan, opt, board) ||
            !verify_placement_legality(candidate, floorplan, opt, &board).ok ||
            !poses_ok(candidate, board, opt, movable) || !check_placer_part_rules(candidate, floorplan).ok()) continue;
        const auto score = scorer(candidate, opt.seed + k);
        ++result.scored;
        if (!score.legal || score.new_drc_violations || score.routed_connections < 0 ||
            score.routed_connections > score.total_connections || score.vias < 0 ||
            !std::isfinite(score.wirelength_um) || score.wirelength_um < 0 ||
            !std::isfinite(score.smooth_objective)) continue;
        if (!result.board || placer_route_score_better(score, result.score)) {
            result.board = std::move(candidate);
            result.score = score;
            result.selected_start = k;
            if (options.keep_route) options.keep_route();
        }
    }
    if (!result.board) result.error = "No start passed the placement and routing checks.";
    return result;
#endif
}
}  // namespace kr::hip_placer
