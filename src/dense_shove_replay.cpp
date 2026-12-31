// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/dense_shove_replay.hpp"

#include "kr/copper_connected.hpp"
#include "kr/gui_pcb.hpp"
#include "kr/input_sha256.hpp"
#include "kr/interactive_gloss.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <deque>
#include <iomanip>
#include <locale>
#include <map>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {

using Gesture = DenseGesture;
using Outcome = DenseOutcome;
using Clock = std::chrono::steady_clock;

RouterOptions options() {
    RouterOptions opt;
    opt.clearance_margin_um = opt.routed_margin_um = 0;
    return opt;
}

int net(Board& b, std::string name, bool rail = false) {
    auto& n = b.nets.emplace_back();
    n.name = std::move(name);
    n.class_name = rail ? "Rail" : "Signal";
    n.width = rail ? 250 : 200;
    n.clearance = rail ? 250 : 200;
    n.via = 0;
    return int(b.nets.size()) - 1;
}

void land(Board& b, int n, const std::string& ref, Vec2 p, int layer = 0, double radius = 120) {
    const auto pin = std::to_string(b.pads.size() + 1);
    b.nets[n].pads.push_back(int(b.pads.size()));
    b.pads.push_back({ref, pin, n, p, {{layer, Shape::circle(p, radius)}}});
}

PnsRules shove_rules(const Board& b, DenseWork cap) {
    PnsRules rules;
    rules.max_steps = cap.iterations;
    rules.max_queries = cap.exact_queries;
    rules.max_pushed_segments = cap.pushed_segments;
    const auto leg = [&](const std::string& name) {
        const auto it = std::ranges::find(b.fixed_wires, b.net_index(name), &FixedWire::net);
        return std::size_t(it - b.fixed_wires.begin());
    };
    rules.pairs.push_back({leg("LINK_P"), leg("LINK_N"), 300000, 0});
    return rules;
}

}  // namespace

Board dense_shove_board() {
    Board b;
    b.name = "Ten-layer escape and termination array";
    b.resolution_value = 1000;
    b.layers.push_back({"F.Cu"});
    for (int i = 1; i <= 8; ++i) b.layers.push_back({"In" + std::to_string(i) + ".Cu", i == 1 || i == 8});
    b.layers.push_back({"B.Cu"});
    b.boundaries = {{{0, 0}, {90000, 0}, {90000, 32000}, {0, 32000}}};
    b.vias.push_back({"Through", 500, 300});

    // Three rows of balls at each end. The straight launch remains pinned
    // while the central span bends. Each data lane also feeds a back-side load.
    auto lane = [&](std::string name, double y) {
        const auto n = net(b, std::move(name));
        for (double x : {3000., 3750., 4500.}) {
            land(b, n, "U1", {x, y});
            land(b, n, "U2", {30000 - x, y});
        }
        b.fixed_wires.push_back({n, 0, 200, {{3000, y}, {27000, y}}});
        return n;
    };
    lane("CLOCK", 1800);
    for (int i = 0; i < 9; ++i) {
        const double y = 3500 + 750 * i;
        const int n = lane("DQ" + std::to_string(i), y);
        b.fixed_vias.push_back({n, 0, {14000, y}});
        b.fixed_wires.push_back({n, 9, 200, {{14000, y}, {26000, y}}});
        land(b, n, "U3", {26000, y}, 9);
    }
    lane("LINK_P", 13000);
    lane("LINK_N", 13500);
    lane("VICTIM", 14250);
    lane("GUARD", 14900);
    b.fixed_wires.back().locked = true;
    lane("DRAG", 16000);
    const int stop = net(b, "STOP");
    land(b, stop, "J1", {16000, 16700}, 0, 200);
    land(b, stop, "J1", {19000, 16700}, 0, 200);
    b.fixed_wires.push_back({stop, 0, 200, {{16000, 16700}, {19000, 16700}}});
    const int gloss = net(b, "CLEAN");
    land(b, gloss, "J2", {3000, 18500});
    land(b, gloss, "J3", {27000, 18900});
    b.fixed_wires.push_back({gloss, 0, 200, {{3000, 18500}, {9000, 18500}, {9800, 19300},
                                             {18000, 19300}, {18400, 18900}, {27000, 18900}}});
    lane("RESIZE", 20750);
    b.fixed_wires.back().width = 250;
    lane("CANCEL", 22250);

    // Route one additional escape per inner signal layer. Two narrow slots
    // in the reference planes leave room for the signal via columns.
    for (int layer = 2; layer <= 7; ++layer) {
        const int n = net(b, "INNER" + std::to_string(layer));
        const double y = 22000 + layer * 1000;
        land(b, n, "U1", {3000, y});
        land(b, n, "U2", {27000, y});
        b.fixed_wires.push_back({n, 0, 200, {{3000, y}, {14000, y}}});
        b.fixed_wires.push_back({n, layer, 200, {{14000, y}, {22000, y}}});
        b.fixed_wires.push_back({n, 0, 200, {{22000, y}, {27000, y}}});
        for (double x : {14000., 22000.}) b.fixed_vias.push_back({n, 0, {x, y}});
    }
    const int gnd = net(b, "GND");
    for (int layer : {1, 8}) {
        b.planes.push_back({gnd, layer, {{800, 800}, {89200, 800}, {89200, 31200},
            {22600, 31200}, {22600, 23000}, {21400, 23000}, {21400, 31200}, {14600, 31200},
            {14600, 2600}, {13400, 2600}, {13400, 31200}, {800, 31200}}, {}});
    }
    for (double y : {11000., 12000.}) {
        for (double x = 5000; x <= 25000; x += 1000)
            if (x != 14000) b.fixed_vias.push_back({gnd, 0, {x, y}});
        b.fixed_wires.push_back({gnd, 0, 200, {{5000, y}, {25000, y}}, true});
        land(b, gnd, "J4", {5000, y});
        land(b, gnd, "J5", {25000, y});
    }
    b.fixed_wires.push_back({gnd, 0, 200, {{5000, 11000}, {5000, 12000}}, true});

    // Exposed stitching vias tie both inner planes beside the load bank.
    for (double y = 1500; y <= 30500; y += 1000) b.fixed_vias.push_back({gnd, 0, {29000, y}});

    // 1,120 two-terminal parts in front/back bypass banks, with a distinct
    // pair of routed supply rails per row. No unplaced component placeholders.
    int part = 0;
    for (int layer : {0, 9}) {
        for (int row = 0; row < 14; ++row) {
            for (int side : {0, 1}) {
                const int n = net(b, "RAIL" + std::to_string(b.nets.size()), true);
                const double y = 2000 + row * 2050 + side * 850;
                for (int x = 0; x < 40; ++x)
                    land(b, n, "C" + std::to_string(part + x + 1), {31000. + x * 1450, y}, layer, 200);
                b.fixed_wires.push_back({n, layer, 250, {{31000, y}, {87550, y}}});
            }
            part += 40;
        }
    }
    return b;
}

std::vector<DenseEvent> dense_shove_events() {
    return {{Gesture::Single, {15000, 1800}, {0, 250}},
            {Gesture::ViaCascade, {14000, 3500}, {0, 500}},
            {Gesture::Pair, {15000, 13000}, {0, 700}},
            {Gesture::Blocked, {16000, 16000}, {0, 450}},
            {Gesture::Gloss, {14000, 19300}},
            {Gesture::Retrace, {14000, 20750}},
            {Gesture::Cancel, {15000, 22250}, {0, 250}},
            {Gesture::Undo}};
}

namespace {

// The fixture uses only round lands, through barrels, polylines and solid
// reference pours. Emit all of them into one indexed native editor revision.
// Object identities survive vertex insertion on an unrelated track.
struct Revision {
    GuiSnapshot snapshot;
    LiveProcessBoard process;
    std::vector<std::size_t> wire_by_segment;
};

Revision project(const Board& b, std::uint64_t revision) {
    auto design = std::make_shared<GuiDesign>();
    Revision view{{revision, design}, {}, {}};
    auto& process = view.process;
    process.revision = revision;
    process.outline = Shape::polygon(b.boundaries.front());
    process.rules.min_web_um = 90;
    process.rules.registration_um = 25;
    process.rules.paste_um = 100;
    design->project = R"({"net_settings":{"classes":[{"name":"Default","clearance":0.2},)"
                      R"({"name":"Rail","clearance":0.25}],"netclass_patterns":[{"netclass":"Rail","pattern":"RAIL*"}]}})";
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::fixed << std::setprecision(6);
    auto point = [&](Vec2 p) { out << p.x / 1000 << ' ' << p.y / 1000; };
    auto key = [&](std::size_t id) {
        std::string uuid = "00000000-0000-4000-8000-" + std::to_string(100000000000ULL + id);
        design->object_keys.emplace(std::size_t(out.tellp()), "uuid:" + uuid);
        return " (uuid \"" + uuid + "\")";
    };
    auto feature = [&](std::string id, ProcessKind kind, int n, int layer, const Shape& shape) -> LiveProcessItem& {
        auto& item = process.items[id];
        item.kind = kind;
        item.net = b.nets[n].name;
        item.shape = shape;
        item.face = layer == 0 ? dfa::Face::Front : dfa::Face::Back;
        return item;
    };
    out << "(kicad_pcb (version 20260206) (generator \"dense_replay\") (layers";
    for (int i = 0; i < 10; ++i)
        out << " (" << (i == 0 ? 0 : i == 9 ? 2 : 2 * i + 2) << " \"" << b.layers[i].name << "\" signal)";
    out << " (25 \"Edge.Cuts\" user))\n";
    out << "(gr_rect (start 0 0) (end 90 32) (stroke (width 0.05) (type default)) (fill no) (layer \"Edge.Cuts\"))\n";
    std::map<std::string, std::vector<std::size_t>> parts;
    for (std::size_t i = 0; i < b.pads.size(); ++i) parts[b.pads[i].ref].push_back(i);
    std::size_t part = 0;
    for (const auto& [ref, pads] : parts) {
        const auto& first = b.pads[pads.front()];
        const int layer = first.copper.front().layer;
        const auto uuid = key(++part);
        out << "(footprint \"Array\" (layer \"" << b.layers[layer].name << "\")" << uuid << " (at ";
        point(first.pos);
        out << ") (property \"Reference\" \"" << ref << "\" (at 0 0 0) (layer \"F.SilkS\") (hide yes))";
        for (auto i : pads) {
            const auto& p = b.pads[i];
            const auto& shape = p.copper.front().shape;
            const double size = shape.r / 500;
            const auto pad_id = key(10000 + i);
            out << "(pad \"" << p.pin << "\" smd circle (at ";
            point(p.pos - first.pos);
            out << ") (size " << size << ' ' << size << ") (layers \"" << b.layers[layer].name
                << "\") (net \"" << b.nets[p.net].name << "\")" << pad_id << ')';
            feature("pad" + p.pin, ProcessKind::pad, p.net, layer, shape).owner = ref;
            feature("paste" + p.pin, ProcessKind::paste, p.net, layer, shape).owner = ref;
        }
        out << ")\n";
    }
    for (std::size_t i = 0; i < b.fixed_wires.size(); ++i) {
        const auto& w = b.fixed_wires[i];
        for (std::size_t j = 1; j < w.pts.size(); ++j) {
            view.wire_by_segment.push_back(i);
            const auto id = key(1000000 + i * 10000 + j);
            out << "(segment (start ";
            point(w.pts[j - 1]);
            out << ") (end ";
            point(w.pts[j]);
            out << ") (width " << w.width / 1000 << ") (layer \"" << b.layers[w.layer].name
                << "\") (net \"" << b.nets[w.net].name << "\")" << id << ")\n";
            if (w.layer == 0 || w.layer == 9)
                feature(id, ProcessKind::trace, w.net, w.layer, Shape::capsule(w.pts[j - 1], w.pts[j], w.width / 2));
        }
    }
    for (std::size_t i = 0; i < b.fixed_vias.size(); ++i) {
        const auto& v = b.fixed_vias[i];
        const auto& stack = b.vias[v.padstack];
        const auto id = key(20000 + i);
        out << "(via (at ";
        point(v.pos);
        out << ") (size " << stack.diameter / 1000 << ") (drill " << stack.drill / 1000
            << ") (layers \"F.Cu\" \"B.Cu\") (net \"" << b.nets[v.net].name << "\")" << id << ")\n";
        for (int layer : {0, 9}) {
            auto& via = feature(id + std::to_string(layer), ProcessKind::via, v.net, layer,
                                Shape::circle(v.pos, stack.diameter / 2));
            if (v.pos.x == 29000) via.mask = via.shape;
        }
    }
    for (const auto& plane : b.planes) {
        const auto id = key(30000 + plane.layer);
        const auto& name = b.layers[plane.layer].name;
        out << "(zone (net \"" << b.nets[plane.net].name << "\") (layer \"" << name << "\")" << id
            << " (connect_pads yes (clearance 0.2)) (min_thickness 0.1) (fill yes (thermal_gap 0.3) (thermal_bridge_width 0.3))";
        for (bool filled : {false, true}) {
            out << (filled ? "(filled_polygon (layer \"" + name + "\")" : "(polygon") << " (pts";
            for (Vec2 p : plane.outline) {
                out << " (xy ";
                point(p);
                out << ')';
            }
            out << "))";
        }
        out << ")\n";
    }
    out << ")\n";
    design->board = std::move(out).str();
    return view;
}

// Never use rounded display coordinates as a determinism oracle.
std::string copper_digest(const Board& b, const Revision& view) {
    std::ostringstream bits;
    bits.imbue(std::locale::classic());
    bits << view.snapshot.design->board << std::hex;
    auto point = [&](Vec2 p) { bits << ' ' << std::bit_cast<std::uint64_t>(p.x) << ' ' << std::bit_cast<std::uint64_t>(p.y); };
    for (const auto& w : b.fixed_wires) {
        bits << " w " << w.net << ' ' << w.layer << ' ' << std::bit_cast<std::uint64_t>(w.width) << ' ' << w.locked;
        for (auto p : w.pts) point(p);
    }
    for (const auto& v : b.fixed_vias) {
        bits << " v " << v.net << ' ' << v.padstack << ' ' << v.locked;
        point(v.pos);
    }
    return input_sha256(bits.str());
}

// Promote *all* fixed copper to routed objects. A verifier called with an
// empty result would miss fixed/fixed faults outside the edited neighborhood.
void certify(Board b, DenseSample& sample) {
    RouteResult routed;
    routed.nets.resize(b.nets.size());
    for (const auto& w : b.fixed_wires) routed.nets[w.net].wires.push_back({w.layer, w.width, w.pts});
    for (const auto& v : b.fixed_vias) routed.nets[v.net].vias.push_back({v.padstack, v.pos});
    b.fixed_wires.clear();
    b.fixed_vias.clear();
    sample.violations += verify_routes(b, routed, options()).size();
    for (int i = 0; i < int(b.nets.size()); ++i) {
        sample.connected_nets += copper_connected(b, routed, i);
        double length = 0;
        for (const auto& w : routed.nets[i].wires)
            for (std::size_t k = 1; k < w.pts.size(); ++k) length += norm(w.pts[k] - w.pts[k - 1]);
        const double limit = (b.nets[i].class_name == "Rail" || b.nets[i].name == "GND") ? 60000 : 40000;
        sample.violations += length > limit;
    }
}

struct Editor {
    GuiPcb pcb;
    std::vector<std::size_t> wires;
    LocalClearance clearance;
    LiveProcessChecker process;
    std::uint64_t revision = 0;

    void present(const Revision& view) {
        pcb.load(view.snapshot, revision == 0);
        wires = view.wire_by_segment;
        revision = view.snapshot.revision;
    }

    std::optional<PnsId> pick(Vec2 p) {
        const auto pixel = pcb.camera().screen(p);
        if (!pcb.camera().contains(pixel)) return {};
        pcb.pick(pixel);
        const auto* item = pcb.selected();
        if (item && item->kind == GuiPcbKind::Via) return PnsId{PnsKind::Via, item->index};
        if (item && item->kind == GuiPcbKind::Segment) return PnsId{PnsKind::Track, wires.at(item->index)};
        return {};
    }
};

Outcome edit(Board& candidate, const std::vector<Board>& undo, Editor& editor, DenseEvent event,
             DenseWork cap, DenseSample& row) {
    if (event.gesture == Gesture::Undo) {
        if (undo.empty()) return Outcome::Invalid;
        candidate = undo.back();
        return Outcome::Undone;
    }
    auto selected = editor.pick(event.down_um);
    if (!selected) return Outcome::Invalid;
    if (event.gesture == Gesture::Gloss || event.gesture == Gesture::Retrace) {
        if (selected->kind != PnsKind::Track) return Outcome::Invalid;
        auto& w = candidate.fixed_wires[selected->index];
        GlossSelection selection;
        selection.tracks.insert({w.net, selected->index, true});
        InteractiveGlossEngine engine(candidate, {}, options());
        const auto report = event.gesture == Gesture::Gloss ? engine.apply_gloss(selection)
                                                            : engine.apply_retrace(selection);
        row.work.gloss_adjustments = report.adjustments();
        if (report.adjustments() > cap.gloss_adjustments) return Outcome::Budget;
        // This script selects a single fixed run. Never flatten an unsupported
        // join, split or partial replacement into an apparently successful edit.
        const auto& result = engine.routes();
        if (!report.accepted || report.adjustments() != 1 || result.nets[w.net].wires.size() != 1 ||
            !result.fixed_wire_removed.at(selected->index)) return Outcome::Invalid;
        const auto& after = result.nets[w.net].wires.front();
        w = {w.net, after.layer, after.width, after.pts};
        return Outcome::Applied;
    }

    PnsShoveEngine engine({candidate}, shove_rules(candidate, cap), options());
    const auto mode = event.gesture == Gesture::Pair ? PnsMode::HugAndPush : PnsMode::PushAndShove;
    const auto preview = engine.preview(*selected, event.delta_um, mode);
    row.work.exact_queries = preview.exact_queries;
    row.work.iterations = preview.steps;
    row.work.pushed_segments = preview.pushed_segments;
    row.blocker = preview.blocker;
    if (preview.search_truncated || (row.blocker && (row.blocker->kind == PnsReason::Steps ||
                                                     row.blocker->kind == PnsReason::WorkLimit)))
        return Outcome::Budget;
    if (!preview.legal()) return Outcome::Blocked;
    row.applied_um = preview.applied_um;
    for (auto id : preview.moved) {
        row.moved_tracks += id.kind == PnsKind::Track;
        row.moved_vias += id.kind == PnsKind::Via;
    }
    if (event.gesture == Gesture::Cancel) {
        engine.cancel();
        return Outcome::Cancelled;
    }
    if (!engine.commit()) return Outcome::Invalid;
    candidate = engine.committed().board;
    return Outcome::Applied;
}

double elapsed(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

// An isolated editor and copies of the workers' immutable caches keep even
// a failed post-edit certificate from publishing a draft or stale markers.
bool settle(Editor& editor, const Board& board, const Revision& view, DenseSample& row,
            Clock::time_point start) {
    editor.present(view);
    row.frame_ms = elapsed(start);
    const auto local = editor.clearance.check(view.snapshot);
    if (!editor.process.begin(view.process.revision) || !editor.process.settle(view.process))
        return false;
    const auto& live = *editor.process.current();
    row.markers_ms = elapsed(start);
    row.revision = view.snapshot.revision;
    row.stale_frames = editor.revision != row.revision || local.revision != row.revision ||
                       live.revision != row.revision;
    row.work.clearance_pairs = local.candidate_pairs;
    row.work.process_pairs = live.candidate_pairs;
    row.clearance_fallback = local.fallback;
    row.process_fallback = live.fallback;

    // Both workers already run their exhaustive path on the initial load.
    // Every subsequent event (even a cancel or blocked drag) gets fresh oracles.
    const bool initial = row.revision == 1 && local.fallback == ClearanceFallback::first_revision &&
                         live.fallback == ProcessFallback::first_revision;
    const auto full = initial ? local : complete_clearance(view.snapshot);
    const auto process = initial ? live : complete_process_rules(view.process);
    row.full_clearance_pairs = full.candidate_pairs;
    row.full_process_pairs = process.candidate_pairs;
    row.marker_parity = local.agrees_with(full) && live.findings == process.findings;
    row.violations = full.problems.size() + full.findings.size() + process.findings.size();
    certify(board, row);
    return row.marker_parity && !row.stale_frames && !row.violations && row.connected_nets == board.nets.size();
}

std::string event_digest(std::span<const DenseEvent> events) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    for (auto e : events) {
        out << int(e.gesture);
        for (auto v : {e.down_um.x, e.down_um.y, e.delta_um.x, e.delta_um.y})
            out << ' ' << std::bit_cast<std::uint64_t>(v);
        out << '\n';
    }
    return input_sha256(out.str());
}

}  // namespace

DenseReplay replay_dense_shove(std::span<const DenseEvent> events, DenseBudget budget, DenseDispatch dispatch) {
    DenseReplay replay;
    replay.board = dense_shove_board();
    replay.events_sha256 = event_digest(events);
    std::vector<Board> history;
    Editor current;
    current.pcb.resize({1920, 1080});
    const auto initial = project(replay.board, 1);
    replay.project_bytes = *initial.snapshot.design->project;
    replay.fixture_bytes = initial.snapshot.design->board;
    replay.fixture_sha256 = input_sha256(replay.fixture_bytes);
    DenseSample baseline{};
    if (!settle(current, replay.board, initial, baseline, Clock::now())) return replay;
    replay.samples.reserve(events.size());
    std::deque<std::pair<DenseEvent, Clock::time_point>> queue;
    if (dispatch == DenseDispatch::Burst)
        for (auto event : events) queue.emplace_back(event, Clock::now());
    for (auto event : events) {
        if (queue.empty()) queue.emplace_back(event, Clock::now());
        const auto [input, start] = queue.front();
        queue.pop_front();
        auto& row = replay.samples.emplace_back();
        row.gesture = input.gesture;
        row.queue_ms = elapsed(start);
        Board candidate = replay.board;
        row.outcome = edit(candidate, history, current, input, budget.per_event, row);
        const auto view = project(candidate, current.revision + 1);
        Editor trial;
        trial.pcb.resize({1920, 1080});
        trial.clearance = current.clearance;
        trial.process = current.process;
        const bool valid = settle(trial, candidate, view, row, start);
        if (!valid || row.outcome == Outcome::Invalid) {
            row.outcome = Outcome::Invalid;
        } else if (row.work.clearance_pairs > budget.per_event.clearance_pairs ||
                   row.work.process_pairs > budget.per_event.process_pairs) {
            row.outcome = Outcome::Budget;
        }
        if (row.outcome == Outcome::Budget || row.outcome == Outcome::Invalid) {
            const auto rollback = project(replay.board, current.revision);
            row.revision = current.revision;
            row.board_bytes = rollback.snapshot.design->board;
            row.copper_sha256 = copper_digest(replay.board, rollback);
            row.total_ms = elapsed(start);
            return replay;
        }
        if (row.outcome == Outcome::Applied) history.push_back(std::move(replay.board));
        if (row.outcome == Outcome::Undone) history.pop_back();
        replay.board = std::move(candidate);
        current = std::move(trial);
        row.total_ms = elapsed(start);
        row.board_bytes = view.snapshot.design->board;
        row.copper_sha256 = copper_digest(replay.board, view);
    }
    replay.verified = true;
    return replay;
}

namespace {
DenseDistribution distribution(std::vector<double> values) {
    std::ranges::sort(values);
    auto rank = [&](std::size_t p) { return values[(p * values.size() - 1) / 100]; };
    const double median = rank(50);
    return {values.front(), median, rank(95), rank(99), values.back(),
            median > 0 ? (values.back() - values.front()) / median : 0};
}
}  // namespace

std::vector<DenseLatency> dense_latency(std::span<const DenseSample> samples) {
    std::map<Gesture, std::array<std::vector<double>, 4>> by_gesture;
    for (const auto& sample : samples) {
        auto& times = by_gesture[sample.gesture];
        times[0].push_back(sample.queue_ms);
        times[1].push_back(sample.frame_ms);
        times[2].push_back(sample.markers_ms);
        times[3].push_back(sample.total_ms);
    }
    std::vector<DenseLatency> result;
    for (auto& [gesture, t] : by_gesture)
        result.push_back({gesture, distribution(t[0]), distribution(t[1]), distribution(t[2]), distribution(t[3])});
    return result;
}

DenseLatencyGate dense_latency_gate(std::span<const double> baseline_ms) {
    if (baseline_ms.size() < 3 || !std::ranges::all_of(baseline_ms, [](double value) {
            return value > 0 && std::isfinite(value);
        })) throw std::invalid_argument("Need at least three positive finite baseline times");
    const auto ref = distribution({baseline_ms.begin(), baseline_ms.end()});
    return {ref.max_ms, ref.p95_ms + (ref.max_ms - ref.min_ms)};
}

bool DenseLatencyGate::regression(const DenseDistribution& candidate) const {
    return candidate.min_ms > baseline_max_ms && candidate.p95_ms > p95_limit_ms;
}

}  // namespace kr
