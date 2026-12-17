// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Executable oracle for roadmap step 24 / plan item 14 (bounded regional rip-up and
// re-negotiation). Verifies:
//   1. Exact clearance legality via verify_routes() and zero verifier-dropped nets.
//   2. Router internal invariants when RouterOptions::self_check is enabled.
//   3. Physical electrical connectivity of every net (complete and partial) over pads,
//      routed wires, routed vias, and kept existing copper (extending copper_connected()).
//   4. Unchanged copper outside the authorized regional net set, and exact byte-identical
//      session + copper rollback whenever an attempt is expected to roll back.
#include <algorithm>
#include <cstddef>
#include <functional>
#include <set>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

#include "kr/board.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "kr/via_spans.hpp"
#include "route_checks.hpp"

namespace krtest {

// Physical electrical connections made by net `ni`'s copper among its on-board pads:
// `(on_board_pads - connected_components)` using the same exact shape-touch criterion as
// copper_connected() (dist_shape_shape <= 1e-6 on a shared layer; a pad's own shapes form one
// conductor). Works for both complete and partially routed nets so an over-reported partial
// connection count is caught as well as a broken complete net.
inline int copper_connections_routed(const kr::Board& b, const kr::RouteResult& r, int ni, bool existing = true) {
    if (ni < 0 || static_cast<std::size_t>(ni) >= b.nets.size() || r.nets.size() != b.nets.size()) return 0;
    struct Item {
        kr::LayerSpan span;
        kr::Shape shape;
        int pad;  // index into on-board pad list, or -1
    };
    auto layer_span = [](int layer) {
        return layer < 0 ? kr::LayerSpan{-1, -1} : kr::LayerSpan{layer, layer};
    };
    std::vector<Item> items;
    const kr::Net& net = b.nets[static_cast<std::size_t>(ni)];
    int on_board_pads = 0;
    for (int pad_idx : net.pads) {
        const kr::Pad& pad = b.pads[static_cast<std::size_t>(pad_idx)];
        if (b.pad_place(pad) != kr::PadPlace::OnBoard) continue;
        const int slot = on_board_pads++;
        for (const auto& cs : pad.copper) items.push_back({layer_span(cs.layer), cs.shape, slot});
    }
    if (on_board_pads <= 1) return 0;

    const kr::NetRoute& nr = r.nets[static_cast<std::size_t>(ni)];
    for (const auto& w : nr.wires)
        for (std::size_t k = 0; k + 1 < w.pts.size(); ++k)
            items.push_back({layer_span(w.layer), kr::Shape::capsule(w.pts[k], w.pts[k + 1], w.width / 2), -1});
    for (const auto& v : nr.vias) {
        if (v.padstack < 0 || static_cast<std::size_t>(v.padstack) >= b.vias.size()) continue;
        const auto& via = b.vias[static_cast<std::size_t>(v.padstack)];
        items.push_back({kr::effective_via_span(b, via), kr::Shape::circle(v.pos, via.diameter / 2), -1});
    }

    if (existing) {
        auto add_fixed_wire = [&](const kr::FixedWire& w) {
            if (w.net != ni || w.pts.empty()) return;
            for (std::size_t k = 0; k == 0 || k + 1 < w.pts.size(); ++k) {
                const kr::Vec2 c = w.pts.size() > 1 ? w.pts[k + 1] : w.pts[k];
                items.push_back({layer_span(w.layer), kr::Shape::capsule(w.pts[k], c, w.width / 2), -1});
            }
        };
        for (std::size_t i = 0; i < b.fixed_wires.size(); ++i)
            if (i >= r.fixed_wire_removed.size() || !r.fixed_wire_removed[i]) add_fixed_wire(b.fixed_wires[i]);
        for (const auto& part : r.fixed_wire_kept_parts) add_fixed_wire(part.second);
        for (std::size_t i = 0; i < b.fixed_vias.size(); ++i) {
            const kr::FixedVia& v = b.fixed_vias[i];
            if (v.net == ni && (i >= r.fixed_via_removed.size() || !r.fixed_via_removed[i]) &&
                v.padstack >= 0 && static_cast<std::size_t>(v.padstack) < b.vias.size()) {
                const auto& via = b.vias[static_cast<std::size_t>(v.padstack)];
                const bool has_override = v.layer_from >= 0 || v.layer_to >= 0 || v.kind != kr::ViaKind::Through;
                const auto span = has_override ? kr::resolve_via_span(b, v) : kr::effective_via_span(b, via);
                items.push_back({span, kr::Shape::circle(v.pos, via.diameter / 2), -1});
            }
        }
    }

    std::vector<int> up(items.size());
    for (std::size_t i = 0; i < up.size(); ++i) up[i] = static_cast<int>(i);
    std::function<int(int)> find = [&](int i) { return up[i] == i ? i : up[i] = find(up[i]); };

    std::vector<int> first_shape(static_cast<std::size_t>(on_board_pads), -1);
    for (std::size_t i = 0; i < items.size(); ++i) {
        const int pad = items[i].pad;
        if (pad < 0) continue;
        if (first_shape[static_cast<std::size_t>(pad)] < 0) first_shape[static_cast<std::size_t>(pad)] = static_cast<int>(i);
        else up[find(static_cast<int>(i))] = find(first_shape[static_cast<std::size_t>(pad)]);
    }

    for (std::size_t i = 0; i < items.size(); ++i)
        for (std::size_t j = i + 1; j < items.size(); ++j) {
            const auto &a = items[i], &c = items[j];
            if (!kr::spans_overlap(a.span, c.span)) continue;
            if (kr::dist_shape_shape(a.shape, c.shape) <= 1e-6) up[find(static_cast<int>(i))] = find(static_cast<int>(j));
        }

    std::set<int> roots;
    int isolated_no_copper = 0;
    for (int p = 0; p < on_board_pads; ++p) {
        if (first_shape[static_cast<std::size_t>(p)] < 0) ++isolated_no_copper;
        else roots.insert(find(first_shape[static_cast<std::size_t>(p)]));
    }
    const int components = static_cast<int>(roots.size()) + isolated_no_copper;
    return std::max(0, on_board_pads - components);
}

// Exact canonical snapshot of every piece of copper belonging to one net (both newly routed
// wires/vias and kept existing wires/parts/vias). Any shift, layer change, width change, or
// added/removed item causes operator!= to return true.
struct NetCopperSnapshot {
    struct WireKey {
        int layer = 0;
        double width = 0;
        std::vector<std::pair<double, double>> pts;
        bool operator==(const WireKey& o) const = default;
        bool operator<(const WireKey& o) const { return std::tie(layer, width, pts) < std::tie(o.layer, o.width, o.pts); }
    };
    struct ViaKey {
        int padstack = -1;
        double x = 0;
        double y = 0;
        bool operator==(const ViaKey& o) const = default;
        bool operator<(const ViaKey& o) const { return std::tie(padstack, x, y) < std::tie(o.padstack, o.x, o.y); }
    };

    std::vector<WireKey> routed_wires;
    std::vector<ViaKey> routed_vias;
    std::vector<WireKey> kept_fixed_wires;
    std::vector<ViaKey> kept_fixed_vias;

    bool operator==(const NetCopperSnapshot& o) const = default;
};

inline NetCopperSnapshot snapshot_net_copper(const kr::Board& b, const kr::RouteResult& r, int ni) {
    NetCopperSnapshot snap;
    if (ni < 0 || static_cast<std::size_t>(ni) >= b.nets.size() || r.nets.size() != b.nets.size()) return snap;
    auto to_wire_key = [](int layer, double width, const std::vector<kr::Vec2>& pts) {
        NetCopperSnapshot::WireKey wk{layer, width, {}};
        wk.pts.reserve(pts.size());
        for (const auto& p : pts) wk.pts.emplace_back(p.x, p.y);
        return wk;
    };

    const kr::NetRoute& nr = r.nets[static_cast<std::size_t>(ni)];
    for (const auto& w : nr.wires) snap.routed_wires.push_back(to_wire_key(w.layer, w.width, w.pts));
    for (const auto& v : nr.vias) snap.routed_vias.push_back({v.padstack, v.pos.x, v.pos.y});

    for (std::size_t i = 0; i < b.fixed_wires.size(); ++i) {
        const kr::FixedWire& w = b.fixed_wires[i];
        if (w.net != ni) continue;
        if (i < r.fixed_wire_removed.size() && r.fixed_wire_removed[i]) continue;
        snap.kept_fixed_wires.push_back(to_wire_key(w.layer, w.width, w.pts));
    }
    for (const auto& part : r.fixed_wire_kept_parts) {
        if (part.second.net != ni) continue;
        snap.kept_fixed_wires.push_back(to_wire_key(part.second.layer, part.second.width, part.second.pts));
    }
    for (std::size_t i = 0; i < b.fixed_vias.size(); ++i) {
        const kr::FixedVia& v = b.fixed_vias[i];
        if (v.net != ni) continue;
        if (i < r.fixed_via_removed.size() && r.fixed_via_removed[i]) continue;
        snap.kept_fixed_vias.push_back({v.padstack, v.pos.x, v.pos.y});
    }

    std::sort(snap.routed_wires.begin(), snap.routed_wires.end());
    std::sort(snap.routed_vias.begin(), snap.routed_vias.end());
    std::sort(snap.kept_fixed_wires.begin(), snap.kept_fixed_wires.end());
    std::sort(snap.kept_fixed_vias.begin(), snap.kept_fixed_vias.end());
    return snap;
}

inline std::string session_text(const kr::Board& b, const kr::RouteResult& r) {
    std::ostringstream os;
    kr::write_ses(os, b, r, "region_oracle.ses", "region_oracle.dsn");
    return os.str();
}

enum class RegionExpectation {
    AcceptImprovement,  // bounded region strictly improves routed connections; outside copper unchanged
    RollbackUnchanged,  // losing/failed attempt rolled back: all copper & session byte-identical
};

struct RegionOracleReport {
    int before_reported_routed = 0;
    int after_reported_routed = 0;
    int before_physical_routed = 0;
    int after_physical_routed = 0;
    std::size_t clearance_violations = 0;
    long long self_check_failures = 0;
    std::vector<int> connectivity_mismatch_nets;
    std::vector<int> unchanged_copper_mutated_nets;
    bool session_byte_identical = false;
    std::vector<std::string> failures;

    bool ok() const { return failures.empty(); }
};

// Check standalone soundness of a single RouteResult (baseline or final): exact clearances,
// zero verifier drops, self_check invariants when enabled, and physical electrical connectivity
// matching reported connections on every net (both complete and partial).
inline std::vector<std::string> check_result_sound(const kr::Board& b, const kr::RouterOptions& opt, const kr::RouteResult& r) {
    std::vector<std::string> errs;
    if (r.nets.size() != b.nets.size()) {
        errs.push_back("RouteResult::nets size mismatch");
        return errs;
    }
    const auto viols = kr::verify_routes(b, r, opt);
    if (!viols.empty()) errs.push_back("verify_routes reported " + std::to_string(viols.size()) + " violation(s): " + viols.front().what);
    if (r.nets_dropped_by_verifier != 0)
        errs.push_back("nets_dropped_by_verifier = " + std::to_string(r.nets_dropped_by_verifier));
    if (opt.self_check && r.work.self_check.failures() != 0)
        errs.push_back("self_check reported " + std::to_string(r.work.self_check.failures()) + " failure(s)");
    int sum_reported = 0;
    for (std::size_t ni = 0; ni < b.nets.size(); ++ni) {
        const kr::NetRoute& nr = r.nets[ni];
        sum_reported += nr.connections_routed;
        if (nr.connections_routed < 0)
            errs.push_back("net " + b.nets[ni].name + " has negative connections_routed (" + std::to_string(nr.connections_routed) + ")");
        const int phys = copper_connections_routed(b, r, static_cast<int>(ni), /*existing=*/true);
        if (nr.connections > 0 && nr.complete() && !copper_connected(b, r, static_cast<int>(ni), /*existing=*/true))
            errs.push_back("net " + b.nets[ni].name + " reported complete but copper_connected() is false");
        if (phys < nr.connections_routed)
            errs.push_back("net " + b.nets[ni].name + " reported " + std::to_string(nr.connections_routed) +
                           " routed connections but physical copper joins only " + std::to_string(phys));
    }
    if (sum_reported != r.connections_routed)
        errs.push_back("aggregate connections_routed (" + std::to_string(r.connections_routed) +
                       ") does not match sum of per-net counts (" + std::to_string(sum_reported) + ")");
    return errs;
}

// Executable oracle for a regional rip-up transition `before -> after` with authorized mutable
// net set `region_nets`. Checks clearance, self_check, physical electrical connectivity,
// preservation of unchanged copper outside `region_nets`, and exact rollback when expected.
inline RegionOracleReport evaluate_region_oracle(const kr::Board& b,
                                                 const kr::RouterOptions& opt,
                                                 const kr::RouteResult& before,
                                                 const kr::RouteResult& after,
                                                 const std::set<int>& region_nets,
                                                 RegionExpectation expect) {
    RegionOracleReport rep;
    if (before.nets.size() != b.nets.size() || after.nets.size() != b.nets.size()) {
        rep.failures.push_back("RouteResult::nets size does not match Board::nets");
        return rep;
    }

    rep.before_reported_routed = before.connections_routed;
    rep.after_reported_routed = after.connections_routed;

    // 1. Exact clearance & verifier checks on `after`.
    const auto viols = kr::verify_routes(b, after, opt);
    rep.clearance_violations = viols.size();
    if (!viols.empty())
        rep.failures.push_back("clearance violation(s): " + std::to_string(viols.size()) + " (first: " + viols.front().what + ")");
    if (after.nets_dropped_by_verifier != 0)
        rep.failures.push_back("verifier dropped " + std::to_string(after.nets_dropped_by_verifier) + " net(s)");

    // 2. Router self-check invariants (mandatory guard for regional state changes).
    rep.self_check_failures = after.work.self_check.failures();
    if (opt.self_check && rep.self_check_failures != 0)
        rep.failures.push_back("router self_check failures: " + std::to_string(rep.self_check_failures));

    // 3. Physical electrical connectivity on every net (complete and partial) + aggregate sum.
    int sum_reported_after = 0;
    for (std::size_t ni = 0; ni < b.nets.size(); ++ni) {
        const int idx = static_cast<int>(ni);
        const int phys_before = copper_connections_routed(b, before, idx, /*existing=*/true);
        const int phys_after = copper_connections_routed(b, after, idx, /*existing=*/true);
        rep.before_physical_routed += phys_before;
        rep.after_physical_routed += phys_after;

        const kr::NetRoute& nr = after.nets[ni];
        sum_reported_after += nr.connections_routed;
        bool conn_ok = true;
        if (nr.connections_routed < 0) {
            conn_ok = false;
            rep.failures.push_back("net " + b.nets[ni].name + " has negative connections_routed (" +
                                   std::to_string(nr.connections_routed) + ")");
        }
        if (nr.connections > 0 && nr.complete() && !copper_connected(b, after, idx, /*existing=*/true)) {
            conn_ok = false;
            rep.failures.push_back("net " + b.nets[ni].name + " reported complete but copper_connected() is false");
        }
        if (phys_after < nr.connections_routed) {
            conn_ok = false;
            rep.failures.push_back("net " + b.nets[ni].name + " physical connectivity (" + std::to_string(phys_after) +
                                   ") < reported connections_routed (" + std::to_string(nr.connections_routed) + ")");
        }
        if (!conn_ok) rep.connectivity_mismatch_nets.push_back(idx);
    }
    if (sum_reported_after != after.connections_routed) {
        rep.failures.push_back("aggregate connections_routed (" + std::to_string(after.connections_routed) +
                               ") does not match sum of per-net counts (" + std::to_string(sum_reported_after) + ")");
    }

    // 4. Unchanged copper preservation (nets outside `region_nets`, or ALL nets on rollback).
    const bool require_all_unchanged = (expect == RegionExpectation::RollbackUnchanged);
    for (std::size_t ni = 0; ni < b.nets.size(); ++ni) {
        const int idx = static_cast<int>(ni);
        if (!require_all_unchanged && region_nets.count(idx) > 0) continue;
        const NetCopperSnapshot sb = snapshot_net_copper(b, before, idx);
        const NetCopperSnapshot sa = snapshot_net_copper(b, after, idx);
        if (sb != sa) {
            rep.unchanged_copper_mutated_nets.push_back(idx);
            rep.failures.push_back(std::string(require_all_unchanged ? "rollback mutated copper on net " : "outside-region copper mutated on net ") +
                                   b.nets[ni].name);
        }
        if (after.nets[ni].connections_routed != before.nets[ni].connections_routed) {
            rep.failures.push_back("unchanged net " + b.nets[ni].name + " routed count changed from " +
                                   std::to_string(before.nets[ni].connections_routed) + " to " +
                                   std::to_string(after.nets[ni].connections_routed));
        }
    }

    // 5. Session byte-identity and transition expectation checks.
    rep.session_byte_identical = (session_text(b, before) == session_text(b, after));
    if (expect == RegionExpectation::AcceptImprovement) {
        if (after.connections_routed <= before.connections_routed) {
            rep.failures.push_back("expected strict improvement in reported connections (" +
                                   std::to_string(before.connections_routed) + " -> " + std::to_string(after.connections_routed) + ")");
        }
        if (rep.after_physical_routed <= rep.before_physical_routed) {
            rep.failures.push_back("expected strict improvement in physical connections (" +
                                   std::to_string(rep.before_physical_routed) + " -> " + std::to_string(rep.after_physical_routed) + ")");
        }
    } else {
        if (after.connections_routed != before.connections_routed) {
            rep.failures.push_back("rollback changed connections_routed (" + std::to_string(before.connections_routed) +
                                   " -> " + std::to_string(after.connections_routed) + ")");
        }
        if (!rep.session_byte_identical) {
            rep.failures.push_back("rollback session text is not byte-identical to pre-attempt state");
        }
    }

    return rep;
}

}  // namespace krtest
