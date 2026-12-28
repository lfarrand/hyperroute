// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/trace_via_insert.hpp"

#include <cmath>
#include <utility>

namespace kr {
namespace {

bool same_point(Vec2 a, Vec2 b) { return a.x == b.x && a.y == b.y; }

bool aligned(Vec2 a, Vec2 b) {
    return a.x == b.x || a.y == b.y || std::abs(a.x - b.x) == std::abs(a.y - b.y);
}

std::optional<TraceTransition> transition(const TraceLeg& leg) {
    if (!leg.via) return {};
    return TraceTransition{leg.via->padstack, leg.via->to_layer};
}

// Append the via to a trial path. The point query now uses the target layer.
TracePreview add_leg(const Board& board, ManualTrace& trial, TraceLeg& leg,
                     std::optional<TraceTransition> step) {
    leg.track = trial.append(leg.to, step);
    if (!leg.track.legal() || !step) return leg.track;
    const auto& via = board.vias[step->padstack];
    if (via.kind == ViaKind::Through && board.nets[trial.net()].via != step->padstack) {
        leg.track.obstacles.push_back({"Select the through via for this net.", trial.net(), -1, leg.to});
        return leg.track;
    }
    const auto target = trial.preview(leg.to);
    if (!target.legal()) return target;
    leg.via = TraceViaPreview{step->padstack, leg.track.layer, trial.layer(), leg.track.width_um,
                              target.width_um, via.diameter, via.drill, effective_via_span(board, via), via.kind};
    return leg.track;
}

}  // namespace

TraceViaInsert::TraceViaInsert(Board& board, int start_pad, int layer, const RouterOptions& options)
    : board_(board), options_(options), start_(start_pad), start_layer_(layer),
      command_(board, start_pad, layer, options) {
    if (active()) cursor_ = board.pads[start_].pos;
}

TracePreview TraceViaInsert::refuse(Vec2 at, const char* reason) const {
    TracePreview out;
    out.net = net();
    out.layer = layer();
    out.obstacles.push_back({reason, net(), -1, at});
    return out;
}

std::optional<TracePreview> TraceViaInsert::replay_error(ManualTrace& trial) const {
    for (const auto& leg : draft_) {
        TraceLeg check{leg.from, leg.to, {}, {}};
        auto result = add_leg(board_, trial, check, transition(leg));
        if (!result.legal()) return result;
        if (result.net != net() || result.layer != leg.track.layer ||
            result.width_um != leg.track.width_um || check.via != leg.via)
            return refuse(leg.to, "The trace rules changed. Start again.");
    }
    return {};
}

TracePreview TraceViaInsert::select(Vec2 cursor, std::optional<TraceTransition> step, int pad) {
    pending_.reset();
    destination_ = -1;
    if (!aligned(cursor_, cursor)) return refuse(cursor, "Use a straight segment or a 45 degree segment.");
    auto track = command_.preview(cursor, step);
    if (!track.legal()) return track;
    const auto& n = board_.nets[net()];
    if (!valid_length_um(n.width) || !valid_length_um(n.min_width))
        return refuse(cursor, "The net has an invalid width.");
    if (!draft_.empty() && draft_.back().via && draft_.back().via->to_width_um != track.width_um)
        return refuse(cursor, "The width differs from the width at the via.");

    TraceLeg leg{cursor_, cursor, track, {}};
    if (step) {
        ManualTrace trial(board_, start_, start_layer_, options_);
        if (auto error = replay_error(trial)) return *error;
        const auto result = add_leg(board_, trial, leg, step);
        if (!result.legal()) return result;
    }
    pending_ = std::move(leg);
    destination_ = pad;
    return track;
}

TracePreview TraceViaInsert::preview(Vec2 cursor) { return select(cursor, {}, -1); }

TracePreview TraceViaInsert::press_v(Vec2 cursor, TraceTransition via) { return select(cursor, via, -1); }

TracePreview TraceViaInsert::preview_pad(int pad) {
    pending_.reset();
    if (!active() || pad < 0 || pad >= int(board_.pads.size()) || pad == start_ ||
        board_.pads[pad].net != net() || !board_.pads[pad].on_layer(layer()))
        return refuse(cursor_, "Select a different pad on this layer and net.");
    return select(board_.pads[pad].pos, {}, pad);
}

TracePreview TraceViaInsert::apply(bool finish) {
    if (!pending_ || finish != (destination_ >= 0))
        return refuse(cursor_, "Select a corner or a via for a click. Select a pad for acceptance.");

    // Check the selection again. A board edit can change the pad, the width or the via.
    const auto selected = *pending_;
    auto result = finish ? preview_pad(destination_) : select(selected.to, transition(selected), -1);
    if (!result.legal()) return result;
    if (!same_point(selected.to, pending_->to) || result.width_um != selected.track.width_um ||
        selected.via != pending_->via)
        return refuse(selected.to, "The selection changed. Start again.");

    if (finish) {
        ManualTrace trial(board_, start_, start_layer_, options_);
        if (auto error = replay_error(trial)) return *error;
        return command_.finish(destination_);
    }
    result = command_.append(selected.to, transition(selected));
    if (result.legal()) {
        cursor_ = selected.to;
        draft_.push_back(std::move(*pending_));
        pending_.reset();
    }
    return result;
}

TracePreview TraceViaInsert::click() {
    auto result = apply(false);
    if (!result.legal()) cancel();
    return result;
}

TracePreview TraceViaInsert::accept() {
    auto result = apply(true);
    cancel();
    return result;
}

void TraceViaInsert::cancel() {
    command_.cancel();
    pending_.reset();
    draft_.clear();
}

}  // namespace kr
