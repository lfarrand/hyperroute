// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Clean-room Specctra session (.ses) reader. See include/kr/ses_reader.hpp.
#include "kr/ses_reader.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <stdexcept>
#include <unordered_map>

#include "kr/dsn_reader.hpp"
#include "kr/sexpr.hpp"
#include "kr/via_spans.hpp"
#include "obstacles.hpp"

namespace kr {

namespace {

constexpr double kDedupTolUm = 0.25;
constexpr double kDedupCellUm = 1.0;  // strictly > 2 * kDedupTolUm so 3x3 neighbor probe is exact

bool valid_coord_um(double v) { return std::isfinite(v) && std::abs(v) <= kMaxLengthUm; }

bool same_pt(Vec2 a, Vec2 b) { return std::abs(a.x - b.x) <= kDedupTolUm && std::abs(a.y - b.y) <= kDedupTolUm; }

int64_t qcell(double v) { return static_cast<int64_t>(std::floor(v / kDedupCellUm)); }

uint64_t hash_mix(uint64_t h, uint64_t v) {
    h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
    return h;
}

bool wires_equal(const FixedWire& a, const FixedWire& b) {
    if (a.net != b.net || a.layer != b.layer || a.pts.size() != b.pts.size()) return false;
    if (std::abs(a.width - b.width) > kDedupTolUm) return false;
    bool fwd = true;
    for (std::size_t i = 0; i < a.pts.size(); ++i)
        if (!same_pt(a.pts[i], b.pts[i])) {
            fwd = false;
            break;
        }
    if (fwd) return true;
    const std::size_t n = a.pts.size();
    for (std::size_t i = 0; i < n; ++i)
        if (!same_pt(a.pts[i], b.pts[n - 1 - i])) return false;
    return true;
}

// O(1) amortized exact deduplication index for FixedWire, invariant under polyline reversal.
struct WireDedupIndex {
    std::unordered_map<uint64_t, std::vector<std::size_t>> buckets;

    static uint64_t make_key(int net, int layer, std::size_t npts, int64_t ax, int64_t ay, int64_t bx, int64_t by) {
        if (bx < ax || (bx == ax && by < ay)) {
            std::swap(ax, bx);
            std::swap(ay, by);
        }
        uint64_t h = 0xcbf29ce484222325ULL;
        h = hash_mix(h, static_cast<uint64_t>(static_cast<uint32_t>(net)));
        h = hash_mix(h, static_cast<uint64_t>(static_cast<uint32_t>(layer)));
        h = hash_mix(h, static_cast<uint64_t>(npts));
        h = hash_mix(h, static_cast<uint64_t>(ax));
        h = hash_mix(h, static_cast<uint64_t>(ay));
        h = hash_mix(h, static_cast<uint64_t>(bx));
        h = hash_mix(h, static_cast<uint64_t>(by));
        return h;
    }

    bool contains(const std::vector<FixedWire>& wires, const FixedWire& cand) const {
        if (cand.pts.size() < 2) return false;
        const int64_t ax = qcell(cand.pts.front().x), ay = qcell(cand.pts.front().y);
        const int64_t bx = qcell(cand.pts.back().x), by = qcell(cand.pts.back().y);
        for (int dax = -1; dax <= 1; ++dax)
            for (int day = -1; day <= 1; ++day)
                for (int dbx = -1; dbx <= 1; ++dbx)
                    for (int dby = -1; dby <= 1; ++dby) {
                        const uint64_t k = make_key(cand.net, cand.layer, cand.pts.size(), ax + dax, ay + day, bx + dbx,
                                                    by + dby);
                        auto it = buckets.find(k);
                        if (it == buckets.end()) continue;
                        for (std::size_t idx : it->second)
                            if (wires_equal(wires[idx], cand)) return true;
                    }
        return false;
    }

    void insert(const FixedWire& w, std::size_t idx) {
        if (w.pts.size() < 2) return;
        const uint64_t k = make_key(w.net, w.layer, w.pts.size(), qcell(w.pts.front().x), qcell(w.pts.front().y),
                                    qcell(w.pts.back().x), qcell(w.pts.back().y));
        buckets[k].push_back(idx);
    }
};

// O(1) amortized exact deduplication index for FixedVia.
struct ViaDedupIndex {
    std::unordered_map<uint64_t, std::vector<std::size_t>> buckets;

    static uint64_t make_key(int net, int padstack, int64_t qx, int64_t qy) {
        uint64_t h = 0xcbf29ce484222325ULL;
        h = hash_mix(h, static_cast<uint64_t>(static_cast<uint32_t>(net)));
        h = hash_mix(h, static_cast<uint64_t>(static_cast<uint32_t>(padstack)));
        h = hash_mix(h, static_cast<uint64_t>(qx));
        h = hash_mix(h, static_cast<uint64_t>(qy));
        return h;
    }

    bool contains(const std::vector<FixedVia>& vias, const FixedVia& cand) const {
        const int64_t qx = qcell(cand.pos.x), qy = qcell(cand.pos.y);
        for (int dx = -1; dx <= 1; ++dx)
            for (int dy = -1; dy <= 1; ++dy) {
                const uint64_t k = make_key(cand.net, cand.padstack, qx + dx, qy + dy);
                auto it = buckets.find(k);
                if (it == buckets.end()) continue;
                for (std::size_t idx : it->second) {
                    const FixedVia& v = vias[idx];
                    if (v.net == cand.net && v.padstack == cand.padstack && same_pt(v.pos, cand.pos)) return true;
                }
            }
        return false;
    }

    void insert(const FixedVia& v, std::size_t idx) {
        const uint64_t k = make_key(v.net, v.padstack, qcell(v.pos.x), qcell(v.pos.y));
        buckets[k].push_back(idx);
    }
};

int find_or_add_padstack(Board& board, const std::string& name, const std::map<std::string, const SesPadstack*>& ses_ps,
                         std::string& why) {
    // Authoritative padstack definitions already on the board always win.
    for (std::size_t i = 0; i < board.vias.size(); ++i)
        if (board.vias[i].name == name) return static_cast<int>(i);

    auto it = ses_ps.find(name);
    if (it == ses_ps.end() || it->second->diameter_um <= 0) {
        why = "via with unknown padstack '" + name + "' ignored";
        return -1;
    }
    const SesPadstack& sp = *it->second;
    if (!sp.unsupported_reason.empty()) {
        why = "session-only padstack '" + name + "' rejected (" + sp.unsupported_reason + ")";
        return -1;
    }
    if (!(sp.drill_um > 0.0) || !valid_length_um(sp.drill_um) || sp.drill_um >= sp.diameter_um) {
        why = "session-only padstack '" + name + "' rejected (unrecognized or invalid drill diameter)";
        return -1;
    }

    const int nl = static_cast<int>(board.layers.size());
    int lo = nl;
    int hi = -1;
    bool all_layers = false;
    for (const auto& lname : sp.layers) {
        if (lname == "signal" || lname == "power" || lname == "pcb") {
            all_layers = true;
            continue;
        }
        const int li = board.layer_index(lname);
        if (li < 0) {
            why = "session-only padstack '" + name + "' rejected (unknown layer '" + lname + "')";
            return -1;
        }
        lo = std::min(lo, li);
        hi = std::max(hi, li);
    }
    if (all_layers) {
        lo = 0;
        hi = nl > 0 ? nl - 1 : 0;
    }
    if (hi < lo) {
        why = "session-only padstack '" + name + "' rejected (no valid copper layers)";
        return -1;
    }
    if (nl >= 2 && lo == hi) {
        why = "session-only padstack '" + name + "' rejected (single-layer span cannot connect layers)";
        return -1;
    }

    const LayerSpan span = normalize_span(lo, hi);
    ViaPadstack vp;
    vp.name = sp.name;
    vp.diameter = sp.diameter_um;
    vp.drill = sp.drill_um;
    vp.top = span.from;
    vp.bot = span.to;
    vp.layer_from = span.from;
    vp.layer_to = span.to;
    if (nl <= 1 || span.is_full_through(nl))
        vp.kind = ViaKind::Through;
    else if (span.touches_outer(nl))
        vp.kind = ViaKind::Blind;
    else
        vp.kind = ViaKind::Buried;

    board.vias.push_back(std::move(vp));
    return static_cast<int>(board.vias.size()) - 1;
}

bool check_via_static(const detail::StaticChecker& checker, const Board& board, const FixedVia& fv,
                      const ViaPadstack& ps, std::vector<Violation>& viols) {
    const int nl = static_cast<int>(board.layers.size());
    const LayerSpan sp = resolve_via_span(board, ps);
    const Shape circle = Shape::circle(fv.pos, ps.diameter * 0.5);
    viols.clear();
    if (nl <= 1 || sp.is_full_through(nl)) {
        checker.check(fv.net, -1, true, circle, ps.drill, viols);
    } else {
        for (int l = sp.from; l <= sp.to; ++l) {
            checker.check(fv.net, l, true, circle, ps.drill, viols);
            if (!viols.empty()) break;
        }
    }
    return viols.empty();
}

}  // namespace

SesData read_ses(std::string_view text) {
    const SNode root = parse_sexpr(text);
    if (root.head() != "session" && root.head() != "SESSION")
        throw ParseError("not a Specctra session: expected (session ...), found (" + root.head() + " ...)", root.line);

    SesData out;
    if (root.size() > 1 && !root.items[1].is_list) out.session_name = root.items[1].atom;
    if (const SNode* bd = root.find("base_design")) out.base_design = bd->atom_at(1);

    const SNode* routes = root.find("routes");
    if (!routes) throw ParseError("missing (routes ...) section in session", root.line);

    const SNode* res = routes->find("resolution");
    if (!res) res = root.find("resolution");
    if (res) {
        out.resolution_unit = res->atom_at(1);
        out.resolution_value = res->number_at(2);
        if (unit_to_um(out.resolution_unit) == 0)
            throw ParseError("unknown session resolution unit '" + out.resolution_unit + "'", res->line);
        if (!std::isfinite(out.resolution_value) || out.resolution_value <= 0)
            throw ParseError("session resolution must be positive", res->line);
    }

    const double um_per_res_unit = unit_to_um(out.resolution_unit);
    const double upu = out.resolution_value / um_per_res_unit;  // session units per micrometre
    auto to_um = [upu](double raw) { return raw / upu; };

    if (const SNode* lib = routes->find("library_out")) {
        for (const SNode* ps : lib->find_all("padstack")) {
            SesPadstack sp;
            sp.name = ps->atom_at(1);
            const double drill = via_drill_from_name(sp.name);
            sp.drill_um = (std::isfinite(drill) && valid_length_um(drill)) ? drill : 0.0;
            bool have_dia = false;
            for (const SNode* sh : ps->find_all("shape")) {
                const SNode* c = sh->find("circle");
                if (!c) {
                    if (sp.unsupported_reason.empty()) sp.unsupported_reason = "non-circular padstack shape";
                    continue;
                }
                const std::string& layer = c->atom_at(1);
                const double d_um = to_um(c->number_at(2));
                if (!valid_length_um(d_um) || d_um <= 0)
                    throw ParseError("padstack '" + sp.name + "' diameter is out of range", c->line);
                if (c->size() >= 5) {
                    const double ox = to_um(c->number_at(3));
                    const double oy = to_um(c->number_at(4));
                    if (!valid_coord_um(ox) || !valid_coord_um(oy))
                        throw ParseError("padstack '" + sp.name + "' circle offset is out of range", c->line);
                    if ((std::abs(ox) > kDedupTolUm || std::abs(oy) > kDedupTolUm) && sp.unsupported_reason.empty())
                        sp.unsupported_reason = "offset padstack circle";
                }
                if (have_dia && std::abs(d_um - sp.diameter_um) > kDedupTolUm && sp.unsupported_reason.empty())
                    sp.unsupported_reason = "non-uniform layer diameters";
                if (!have_dia) {
                    sp.diameter_um = d_um;
                    have_dia = true;
                }
                sp.layers.push_back(layer);
            }
            out.padstacks.push_back(std::move(sp));
        }
    }

    const SNode* net_out = routes->find("network_out");
    if (!net_out) return out;

    for (const SNode* net : net_out->find_all("net")) {
        const std::string& net_name = net->atom_at(1);
        for (const SNode* wire : net->find_all("wire")) {
            for (const auto& item : wire->items) {
                if (!item.is_list) continue;
                if (item.head() != "path" && item.head() != "polyline_path") continue;
                SesWire sw;
                sw.net = net_name;
                sw.layer = item.atom_at(1);
                sw.width_um = to_um(item.number_at(2));
                if (!valid_length_um(sw.width_um) || sw.width_um <= 0)
                    throw ParseError("wire width is out of range", item.line);
                std::vector<double> raw_coords;
                for (std::size_t i = 3; i < item.size(); ++i) {
                    if (item.items[i].is_list) continue;
                    double coord = 0;
                    if (!parse_number(item.items[i].atom, coord))
                        throw ParseError("expected numeric wire coordinate, got '" + item.items[i].atom + "'",
                                         item.items[i].line);
                    raw_coords.push_back(coord);
                }
                if (raw_coords.size() < 4 || (raw_coords.size() % 2) != 0)
                    throw ParseError("wire path requires at least two (x, y) coordinate pairs", item.line);
                sw.pts.reserve(raw_coords.size() / 2);
                for (std::size_t i = 0; i < raw_coords.size(); i += 2) {
                    const double x = to_um(raw_coords[i]);
                    const double y = to_um(raw_coords[i + 1]);
                    if (!valid_coord_um(x) || !valid_coord_um(y))
                        throw ParseError("wire coordinate is out of range", item.line);
                    sw.pts.push_back({x, y});
                }
                out.wires.push_back(std::move(sw));
            }
        }
        for (const SNode* via : net->find_all("via")) {
            SesVia sv;
            sv.net = net_name;
            sv.padstack = via->atom_at(1);
            const double x = to_um(via->number_at(2));
            const double y = to_um(via->number_at(3));
            if (!valid_coord_um(x) || !valid_coord_um(y))
                throw ParseError("via coordinate is out of range", via->line);
            sv.pos = {x, y};
            out.vias.push_back(std::move(sv));
        }
    }

    return out;
}

SesData read_ses_file(const std::string& path) { return read_ses(read_file(path)); }

InitialSessionStats apply_initial_session(Board& board, const SesData& ses, const RouterOptions& opt) {
    InitialSessionStats stats;
    std::map<std::string, const SesPadstack*> ses_ps;
    for (const auto& sp : ses.padstacks) ses_ps[sp.name] = &sp;

    // A Specctra .ses is a full snapshot of net-owned board wiring: retain netless (net < 0)
    // fixed copper that .ses cannot represent and reconcile net-owned fixed copper against `ses`
    // so copper removed by --reroute-nets or --drop-dangling in the saved session is not restored.
    std::vector<FixedWire> netless_wires;
    for (auto& w : board.fixed_wires) {
        if (w.net < 0) netless_wires.push_back(std::move(w));
        else ++stats.wires_replaced;
    }
    std::vector<FixedVia> netless_vias;
    for (auto& v : board.fixed_vias) {
        if (v.net < 0) netless_vias.push_back(std::move(v));
        else ++stats.vias_replaced;
    }
    board.fixed_wires = std::move(netless_wires);
    board.fixed_vias = std::move(netless_vias);

    // Validate imported copper against the current board's pads, keepouts, outline, edge, holes,
    // and netless copper using the board's exact rules (zero extra safety margin).
    RouterOptions check_opt = opt;
    check_opt.clearance_margin_um = 0.0;
    check_opt.routed_margin_um = 0.0;
    const detail::StaticChecker checker(board, check_opt);

    WireDedupIndex wire_index;
    for (std::size_t i = 0; i < board.fixed_wires.size(); ++i) wire_index.insert(board.fixed_wires[i], i);
    ViaDedupIndex via_index;
    for (std::size_t i = 0; i < board.fixed_vias.size(); ++i) via_index.insert(board.fixed_vias[i], i);

    std::vector<Violation> viols;
    for (const auto& sw : ses.wires) {
        const int net = board.net_index(sw.net);
        if (net < 0) {
            ++stats.wires_skipped;
            stats.warnings.push_back("wire on unknown net '" + sw.net + "' ignored");
            continue;
        }
        const int layer = board.layer_index(sw.layer);
        if (layer < 0) {
            ++stats.wires_skipped;
            stats.warnings.push_back("wire on unknown layer '" + sw.layer + "' ignored");
            continue;
        }
        if (sw.pts.size() < 2) {
            ++stats.wires_skipped;
            stats.warnings.push_back("degenerate wire on net '" + sw.net + "' ignored");
            continue;
        }
        FixedWire fw;
        fw.net = net;
        fw.layer = layer;
        fw.width = sw.width_um;
        fw.pts = sw.pts;
        if (wire_index.contains(board.fixed_wires, fw)) continue;

        bool valid = true;
        std::string reason;
        for (std::size_t k = 0; k + 1 < fw.pts.size(); ++k) {
            viols.clear();
            checker.check(fw.net, fw.layer, false, Shape::capsule(fw.pts[k], fw.pts[k + 1], fw.width * 0.5), 0.0,
                          viols);
            if (!viols.empty()) {
                valid = false;
                reason = viols.front().what;
                break;
            }
        }
        if (!valid) {
            ++stats.wires_skipped;
            ++stats.wires_invalid;
            stats.warnings.push_back("wire on net '" + sw.net + "' rejected against current board (" + reason + ")");
            continue;
        }

        const std::size_t idx = board.fixed_wires.size();
        board.fixed_wires.push_back(std::move(fw));
        wire_index.insert(board.fixed_wires[idx], idx);
        ++stats.wires_loaded;
    }

    for (const auto& sv : ses.vias) {
        const int net = board.net_index(sv.net);
        if (net < 0) {
            ++stats.vias_skipped;
            stats.warnings.push_back("via on unknown net '" + sv.net + "' ignored");
            continue;
        }
        const std::size_t vias_before = board.vias.size();
        std::string ps_why;
        const int ps_idx = find_or_add_padstack(board, sv.padstack, ses_ps, ps_why);
        if (ps_idx < 0) {
            ++stats.vias_skipped;
            stats.warnings.push_back(std::move(ps_why));
            continue;
        }
        const ViaPadstack& ps = board.vias[static_cast<std::size_t>(ps_idx)];
        FixedVia fv;
        fv.net = net;
        fv.padstack = ps_idx;
        fv.pos = sv.pos;
        fv.kind = ps.kind;
        fv.layer_from = ps.layer_from;
        fv.layer_to = ps.layer_to;
        if (via_index.contains(board.fixed_vias, fv)) continue;

        if (!check_via_static(checker, board, fv, ps, viols)) {
            if (board.vias.size() > vias_before) board.vias.pop_back();
            ++stats.vias_skipped;
            ++stats.vias_invalid;
            stats.warnings.push_back("via on net '" + sv.net + "' rejected against current board (" +
                                     viols.front().what + ")");
            continue;
        }

        const std::size_t idx = board.fixed_vias.size();
        board.fixed_vias.push_back(fv);
        via_index.insert(board.fixed_vias[idx], idx);
        ++stats.vias_loaded;
    }

    return stats;
}

InitialSessionStats apply_initial_session(Board& board, const SesData& ses) {
    return apply_initial_session(board, ses, RouterOptions{});
}

}  // namespace kr
