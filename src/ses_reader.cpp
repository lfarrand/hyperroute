// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Clean-room Specctra session (.ses) reader. See include/kr/ses_reader.hpp.
#include "kr/ses_reader.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>

#include "kr/dsn_reader.hpp"
#include "kr/sexpr.hpp"

namespace kr {

namespace {

constexpr double kDedupTolUm = 0.25;

bool valid_coord_um(double v) { return std::isfinite(v) && std::abs(v) <= kMaxLengthUm; }

bool same_pt(Vec2 a, Vec2 b) { return std::abs(a.x - b.x) <= kDedupTolUm && std::abs(a.y - b.y) <= kDedupTolUm; }

bool wire_exists(const Board& board, const FixedWire& cand) {
    for (const auto& w : board.fixed_wires) {
        if (w.net != cand.net || w.layer != cand.layer || w.pts.size() != cand.pts.size()) continue;
        if (std::abs(w.width - cand.width) > kDedupTolUm) continue;
        bool fwd = true;
        for (std::size_t i = 0; i < w.pts.size(); ++i)
            if (!same_pt(w.pts[i], cand.pts[i])) {
                fwd = false;
                break;
            }
        if (fwd) return true;
        bool rev = true;
        const std::size_t n = w.pts.size();
        for (std::size_t i = 0; i < n; ++i)
            if (!same_pt(w.pts[i], cand.pts[n - 1 - i])) {
                rev = false;
                break;
            }
        if (rev) return true;
    }
    return false;
}

bool via_exists(const Board& board, const FixedVia& cand) {
    for (const auto& v : board.fixed_vias)
        if (v.net == cand.net && v.padstack == cand.padstack && same_pt(v.pos, cand.pos)) return true;
    return false;
}

int find_or_add_padstack(Board& board, const std::string& name, const std::map<std::string, const SesPadstack*>& ses_ps) {
    for (std::size_t i = 0; i < board.vias.size(); ++i)
        if (board.vias[i].name == name) return static_cast<int>(i);
    auto it = ses_ps.find(name);
    if (it == ses_ps.end() || it->second->diameter_um <= 0) return -1;
    const SesPadstack& sp = *it->second;
    ViaPadstack vp;
    vp.name = sp.name;
    vp.diameter = sp.diameter_um;
    vp.drill = sp.drill_um;
    int lo = static_cast<int>(board.layers.size());
    int hi = -1;
    for (const auto& lname : sp.layers) {
        const int li = board.layer_index(lname);
        if (li >= 0) {
            lo = std::min(lo, li);
            hi = std::max(hi, li);
        }
    }
    if (hi < lo) {
        lo = 0;
        hi = board.layers.empty() ? 0 : static_cast<int>(board.layers.size()) - 1;
    }
    vp.top = lo;
    vp.bot = hi;
    board.vias.push_back(std::move(vp));
    return static_cast<int>(board.vias.size()) - 1;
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
            for (const SNode* sh : ps->find_all("shape")) {
                if (const SNode* c = sh->find("circle")) {
                    const std::string& layer = c->atom_at(1);
                    const double d_um = to_um(c->number_at(2));
                    if (!valid_length_um(d_um) || d_um <= 0)
                        throw ParseError("padstack '" + sp.name + "' diameter is out of range", c->line);
                    sp.diameter_um = std::max(sp.diameter_um, d_um);
                    sp.layers.push_back(layer);
                }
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

InitialSessionStats apply_initial_session(Board& board, const SesData& ses) {
    InitialSessionStats stats;
    std::map<std::string, const SesPadstack*> ses_ps;
    for (const auto& sp : ses.padstacks) ses_ps[sp.name] = &sp;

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
        if (wire_exists(board, fw)) continue;
        board.fixed_wires.push_back(std::move(fw));
        ++stats.wires_loaded;
    }

    for (const auto& sv : ses.vias) {
        const int net = board.net_index(sv.net);
        if (net < 0) {
            ++stats.vias_skipped;
            stats.warnings.push_back("via on unknown net '" + sv.net + "' ignored");
            continue;
        }
        const int ps = find_or_add_padstack(board, sv.padstack, ses_ps);
        if (ps < 0) {
            ++stats.vias_skipped;
            stats.warnings.push_back("via with unknown padstack '" + sv.padstack + "' ignored");
            continue;
        }
        FixedVia fv;
        fv.net = net;
        fv.padstack = ps;
        fv.pos = sv.pos;
        if (via_exists(board, fv)) continue;
        board.fixed_vias.push_back(fv);
        ++stats.vias_loaded;
    }

    return stats;
}

}  // namespace kr
