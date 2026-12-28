// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/cross_format.hpp"

#include <algorithm>
#include <bit>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <functional>
#include <iomanip>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>

#include "kr/dsn_reader.hpp"
#include "kr/dru_rules.hpp"
#include "kr/eagle_reader.hpp"
#include "kr/easyeda_reader.hpp"
#include "kr/exact_geometry.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/kicad_rule_support.hpp"
#include "kr/operating_power.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/placement_io.hpp"
#include "kr/ses_reader.hpp"
#include "kr/ses_writer.hpp"
#include "kr/sexpr.hpp"
#include "strict_json.hpp"

namespace kr {

namespace fs = std::filesystem;

namespace {

using F = InputFact;
using Op = InputOperation;
using S = InputState;
using detail::JsonValue;
using detail::StrictJsonParser;

std::string to_lower_ascii(std::string_view sv) {
    std::string out(sv);
    for (char& ch : out) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return out;
}

std::string to_upper_ascii(std::string_view sv) {
    std::string out(sv);
    for (char& ch : out) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    return out;
}

std::string trim_ascii(std::string_view sv) {
    const std::size_t first = sv.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) return {};
    const std::size_t last = sv.find_last_not_of(" \t\r\n");
    return std::string(sv.substr(first, last - first + 1));
}

std::string read_binary_file(const fs::path& p, std::size_t max_bytes = InputBudget{}.bytes) {
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs) throw std::runtime_error("cannot open '" + p.string() + "'");
    std::string data;
    char buf[16384];
    while (ifs.read(buf, sizeof(buf)) || ifs.gcount() > 0) {
        const auto got = static_cast<std::size_t>(ifs.gcount());
        if (got > max_bytes - data.size()) throw std::length_error("input.limit: file exceeds budget");
        data.append(buf, got);
    }
    if (!ifs.eof() && ifs.fail()) throw std::runtime_error("read failed for '" + p.string() + "'");
    return data;
}

std::string json_escape(std::string_view sv) {
    std::string out = "\"";
    for (unsigned char ch : sv) {
        if (ch == '"') out += "\\\"";
        else if (ch == '\\') out += "\\\\";
        else if (ch == '\n') out += "\\n";
        else if (ch == '\r') out += "\\r";
        else if (ch == '\t') out += "\\t";
        else if (ch < 0x20u) {
            char hex[8];
            std::snprintf(hex, sizeof(hex), "\\u%04x", static_cast<unsigned>(ch));
            out += hex;
        } else {
            out.push_back(static_cast<char>(ch));
        }
    }
    out.push_back('"');
    return out;
}

std::string fmt_num(double v) {
    if (!std::isfinite(v)) return "null";
    if (std::abs(v) < 1e-12) v = 0.0;
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::setprecision(12) << v;
    return os.str();
}

std::optional<double> parse_power_string_w(std::string_view raw, bool allow_bare_watts) {
    const std::string s = trim_ascii(raw);
    if (s.empty()) return std::nullopt;
    std::size_t pos = 0;
    while (pos < s.size() && ((s[pos] >= '0' && s[pos] <= '9') || s[pos] == '.')) ++pos;
    if (pos == 0) return std::nullopt;
    const std::string num_str = s.substr(0, pos);
    const std::string unit = trim_ascii(std::string_view(s).substr(pos));
    double scale = 1.0;
    if (unit == "W" || unit == "w") scale = 1.0;
    else if (unit == "mW" || unit == "mw") scale = 1e-3;
    else if (unit == "uW" || unit == "uw" || unit == "\xC2\xB5W") scale = 1e-6;
    else if (unit.empty() && allow_bare_watts) scale = 1.0;
    else return std::nullopt;
    double val = 0.0;
    const auto res = std::from_chars(num_str.data(), num_str.data() + num_str.size(), val, std::chars_format::general);
    if (res.ec != std::errc{} || res.ptr != num_str.data() + num_str.size() || !std::isfinite(val) || val < 0.0)
        return std::nullopt;
    return val * scale;
}

std::string pad_key(const std::string& comp, const std::string& pin) { return comp + "-" + pin; }

bool has_quote(std::string_view s) { return s.find('"') != std::string_view::npos; }

ViaKind infer_via_kind(int from_l, int to_l, int num_layers, ViaKind hint) {
    if (hint != ViaKind::Through) return hint;
    if (num_layers <= 1) return ViaKind::Through;
    if (from_l == 0 && to_l == num_layers - 1) return ViaKind::Through;
    if (from_l == 0 || to_l == num_layers - 1) return ViaKind::Blind;
    return ViaKind::Buried;
}

std::string via_kind_str(ViaKind k) {
    switch (k) {
        case ViaKind::Through: return "through";
        case ViaKind::Blind: return "blind";
        case ViaKind::Buried: return "buried";
        case ViaKind::Micro: return "micro";
    }
    return "through";
}

ViaKind parse_via_kind(std::string_view s) {
    const std::string lo = to_lower_ascii(s);
    if (lo == "blind") return ViaKind::Blind;
    if (lo == "buried") return ViaKind::Buried;
    if (lo == "micro") return ViaKind::Micro;
    return ViaKind::Through;
}

bool near_val(double a, double b, double tol) { return std::abs(a - b) <= tol; }

bool near_pt(Vec2 a, Vec2 b, double tol) { return near_val(a.x, b.x, tol) && near_val(a.y, b.y, tol); }

bool near_box(const Box& a, const Box& b, double tol) {
    return near_val(a.x0, b.x0, tol) && near_val(a.y0, b.y0, tol) && near_val(a.x1, b.x1, tol) &&
           near_val(a.y1, b.y1, tol);
}

void canonicalize_wire_endpoints(Vec2& a, Vec2& b) {
    if (b.x < a.x - 1e-9 || (std::abs(b.x - a.x) <= 1e-9 && b.y < a.y)) std::swap(a, b);
}

void sort_canonical_facts(CanonicalBoardFacts& facts) {
    std::sort(facts.layers.begin(), facts.layers.end(),
              [](const CanonicalLayerFact& a, const CanonicalLayerFact& b) { return a.index < b.index; });
    std::sort(facts.cutout_bboxes_um.begin(), facts.cutout_bboxes_um.end(), [](const Box& a, const Box& b) {
        return std::tie(a.x0, a.y0, a.x1, a.y1) < std::tie(b.x0, b.y0, b.x1, b.y1);
    });
    std::sort(facts.components.begin(), facts.components.end(),
              [](const CanonicalComponentFact& a, const CanonicalComponentFact& b) { return a.ref < b.ref; });
    for (auto& pad : facts.pads) {
        std::sort(pad.layers.begin(), pad.layers.end());
        pad.layers.erase(std::unique(pad.layers.begin(), pad.layers.end()), pad.layers.end());
    }
    std::sort(facts.pads.begin(), facts.pads.end(), [](const CanonicalPadFact& a, const CanonicalPadFact& b) {
        return std::tie(a.component, a.pin, a.pos_um.x, a.pos_um.y) <
               std::tie(b.component, b.pin, b.pos_um.x, b.pos_um.y);
    });
    for (auto& net : facts.nets) {
        std::sort(net.pad_keys.begin(), net.pad_keys.end());
        net.pad_keys.erase(std::unique(net.pad_keys.begin(), net.pad_keys.end()), net.pad_keys.end());
    }
    std::sort(facts.nets.begin(), facts.nets.end(),
              [](const CanonicalNetFact& a, const CanonicalNetFact& b) { return a.name < b.name; });
    for (auto& w : facts.locked_wires) canonicalize_wire_endpoints(w.start_um, w.end_um);
    std::sort(facts.locked_wires.begin(), facts.locked_wires.end(),
              [](const CanonicalLockedWireFact& a, const CanonicalLockedWireFact& b) {
                  return std::tie(a.net, a.layer, a.start_um.x, a.start_um.y, a.end_um.x, a.end_um.y, a.width_um) <
                         std::tie(b.net, b.layer, b.start_um.x, b.start_um.y, b.end_um.x, b.end_um.y, b.width_um);
              });
    std::sort(facts.via_spans.begin(), facts.via_spans.end(),
              [](const CanonicalViaSpanFact& a, const CanonicalViaSpanFact& b) {
                  return std::tie(a.net, a.layer_from, a.layer_to, a.pos_um.x, a.pos_um.y) <
                         std::tie(b.net, b.layer_from, b.layer_to, b.pos_um.x, b.pos_um.y);
              });
    std::sort(facts.pad_gaps.begin(), facts.pad_gaps.end(),
              [](const CanonicalGapFact& a, const CanonicalGapFact& b) {
                  return std::tie(a.layer, a.pad_a, a.pad_b) < std::tie(b.layer, b.pad_a, b.pad_b);
              });
    std::sort(facts.expected_losses.begin(), facts.expected_losses.end(),
              [](const CanonicalLossRecord& a, const CanonicalLossRecord& b) {
                  return std::tie(a.category, a.reason) < std::tie(b.category, b.reason);
              });
}

void populate_board_facts_common(const Board& board, CanonicalBoardFacts& facts) {
    const int nl = static_cast<int>(board.layers.size());
    facts.layers.clear();
    for (int li = 0; li < nl; ++li) {
        facts.layers.push_back({li, board.layers[static_cast<std::size_t>(li)].name,
                                board.layers[static_cast<std::size_t>(li)].power});
    }
    facts.outline_bbox_um = board.outline_bbox();
    facts.cutout_bboxes_um.clear();
    for (const auto& cut : board.cutouts) facts.cutout_bboxes_um.push_back(cut.bbox());

    facts.pads.clear();
    for (const auto& pad : board.pads) {
        CanonicalPadFact pf;
        pf.component = pad.ref;
        pf.pin = pad.pin;
        pf.net = (pad.net >= 0 && static_cast<std::size_t>(pad.net) < board.nets.size())
                     ? board.nets[static_cast<std::size_t>(pad.net)].name
                     : std::string{};
        pf.pos_um = pad.pos;
        Box bb;
        for (const auto& cs : pad.copper) {
            bb.add(cs.shape.bbox());
            if (cs.layer < 0) {
                for (int li = 0; li < nl; ++li) pf.layers.push_back(li);
            } else if (cs.layer < nl) {
                pf.layers.push_back(cs.layer);
            }
        }
        std::sort(pf.layers.begin(), pf.layers.end());
        pf.layers.erase(std::unique(pf.layers.begin(), pf.layers.end()), pf.layers.end());
        pf.bbox_um = bb;
        facts.pads.push_back(std::move(pf));
    }

    facts.nets.clear();
    for (const auto& net : board.nets) {
        CanonicalNetFact nf;
        nf.name = net.name;
        nf.width_um = net.width;
        nf.clearance_um = net.clearance;
        nf.min_width_um = net.min_width;
        for (int pi : net.pads) {
            if (pi >= 0 && static_cast<std::size_t>(pi) < board.pads.size()) {
                const auto& pad = board.pads[static_cast<std::size_t>(pi)];
                nf.pad_keys.push_back(pad_key(pad.ref, pad.pin));
            }
        }
        facts.nets.push_back(std::move(nf));
    }

    facts.locked_wires.clear();
    for (const auto& fw : board.fixed_wires) {
        const std::string nname = (fw.net >= 0 && static_cast<std::size_t>(fw.net) < board.nets.size())
                                      ? board.nets[static_cast<std::size_t>(fw.net)].name
                                      : std::string{};
        for (std::size_t k = 0; k + 1 < fw.pts.size(); ++k) {
            if (norm(fw.pts[k + 1] - fw.pts[k]) <= 1e-6) continue;
            CanonicalLockedWireFact lw;
            lw.net = nname;
            lw.layer = fw.layer;
            lw.width_um = fw.width;
            lw.start_um = fw.pts[k];
            lw.end_um = fw.pts[k + 1];
            facts.locked_wires.push_back(std::move(lw));
        }
    }

    facts.via_spans.clear();
    for (const auto& fv : board.fixed_vias) {
        if (fv.padstack < 0 || static_cast<std::size_t>(fv.padstack) >= board.vias.size()) continue;
        const ViaPadstack& vp = board.vias[static_cast<std::size_t>(fv.padstack)];
        int lf = fv.layer_from >= 0 ? fv.layer_from : (vp.layer_from >= 0 ? vp.layer_from : vp.top);
        int lt = fv.layer_to >= 0 ? fv.layer_to : (vp.layer_to >= 0 ? vp.layer_to : vp.bot);
        if (lf > lt) std::swap(lf, lt);
        CanonicalViaSpanFact vs;
        vs.net = (fv.net >= 0 && static_cast<std::size_t>(fv.net) < board.nets.size())
                     ? board.nets[static_cast<std::size_t>(fv.net)].name
                     : std::string{};
        vs.pos_um = fv.pos;
        vs.layer_from = lf;
        vs.layer_to = lt;
        vs.kind = infer_via_kind(lf, lt, nl, fv.kind != ViaKind::Through ? fv.kind : vp.kind);
        vs.diameter_um = vp.diameter;
        vs.drill_um = vp.drill;
        facts.via_spans.push_back(std::move(vs));
    }

    // Exact copper-to-copper gaps between same-layer pad pairs.
    facts.pad_gaps.clear();
    for (int li = 0; li < nl; ++li) {
        struct PadOnLayer {
            std::string key;
            std::vector<Shape> shapes;
        };
        std::vector<PadOnLayer> layer_pads;
        for (const auto& pad : board.pads) {
            PadOnLayer pol;
            pol.key = pad_key(pad.ref, pad.pin);
            for (const auto& cs : pad.copper) {
                if (cs.layer == -1 || cs.layer == li) pol.shapes.push_back(cs.shape);
            }
            if (!pol.shapes.empty()) layer_pads.push_back(std::move(pol));
        }
        std::sort(layer_pads.begin(), layer_pads.end(),
                  [](const PadOnLayer& a, const PadOnLayer& b) { return a.key < b.key; });
        for (std::size_t i = 0; i < layer_pads.size(); ++i) {
            for (std::size_t j = i + 1; j < layer_pads.size(); ++j) {
                double best_d = 1e18;
                for (const auto& sa : layer_pads[i].shapes) {
                    for (const auto& sb : layer_pads[j].shapes) {
                        best_d = std::min(best_d, dist_shape_shape(sa, sb));
                    }
                }
                if (best_d < 1e17) {
                    facts.pad_gaps.push_back({layer_pads[i].key, layer_pads[j].key, li, best_d});
                }
            }
        }
    }

    facts.operation_allowed.clear();
    facts.route_refusals.clear();
    if (board.input) {
        facts.unit = board.input->unit;
        facts.precision_um = board.input->precision_um;
        facts.source_y_down = board.input->y_down;
        facts.operation_allowed["inspect"] = eligibility(*board.input, Op::Inspect).allowed();
        facts.operation_allowed["connectivity"] = eligibility(*board.input, Op::Connectivity).allowed();
        facts.operation_allowed["thermal"] = eligibility(*board.input, Op::Thermal).allowed();
        const auto route_el = eligibility(*board.input, Op::Route);
        facts.operation_allowed["route"] = route_el.allowed();
        facts.route_refusals = route_el.reasons;
    } else {
        facts.operation_allowed["inspect"] = true;
        facts.operation_allowed["connectivity"] = true;
        facts.operation_allowed["thermal"] = false;
        facts.operation_allowed["route"] = true;
    }
    facts.ses_eligibility = check_ses_eligibility(board, nullptr);
}

void attach_kicad_existing_copper(Board& board, const KiCadPcb& pcb) {
    const int nl = static_cast<int>(board.layers.size());
    std::map<std::string, int> layer_idx;
    for (int i = 0; i < nl; ++i) layer_idx[board.layers[static_cast<std::size_t>(i)].name] = i;

    auto find_or_add_via_ps = [&](double dia, double drill, int from_l, int to_l, ViaKind kind) -> int {
        for (std::size_t i = 0; i < board.vias.size(); ++i) {
            const auto& vp = board.vias[i];
            const int vfrom = vp.layer_from >= 0 ? vp.layer_from : vp.top;
            const int vto = vp.layer_to >= 0 ? vp.layer_to : vp.bot;
            if (std::abs(vp.diameter - dia) <= 1e-3 && std::abs(vp.drill - drill) <= 1e-3 && vfrom == from_l &&
                vto == to_l && vp.kind == kind) {
                return static_cast<int>(i);
            }
        }
        ViaPadstack vp;
        vp.diameter = dia;
        vp.drill = drill;
        vp.top = from_l;
        vp.bot = to_l;
        vp.layer_from = from_l;
        vp.layer_to = to_l;
        vp.kind = kind;
        vp.name = "Via[" + std::to_string(from_l) + "-" + std::to_string(to_l) + "]_" +
                  std::to_string(static_cast<int>(std::llround(dia))) + ":" +
                  std::to_string(static_cast<int>(std::llround(drill))) + "_um";
        board.vias.push_back(std::move(vp));
        return static_cast<int>(board.vias.size()) - 1;
    };

    std::vector<std::size_t> seg_order(pcb.segments.size());
    for (std::size_t i = 0; i < seg_order.size(); ++i) seg_order[i] = i;
    std::sort(seg_order.begin(), seg_order.end(), [&](std::size_t a, std::size_t b) {
        const auto& sa = pcb.segments[a];
        const auto& sb = pcb.segments[b];
        return std::tie(sa.net_name, sa.layer, sa.start_um.x, sa.start_um.y, sa.end_um.x, sa.end_um.y, sa.width_um,
                        sa.uuid) <
               std::tie(sb.net_name, sb.layer, sb.start_um.x, sb.start_um.y, sb.end_um.x, sb.end_um.y, sb.width_um,
                        sb.uuid);
    });
    for (std::size_t si : seg_order) {
        const auto& seg = pcb.segments[si];
        const int ni = board.net_index(seg.net_name);
        auto lit = layer_idx.find(seg.layer);
        if (lit == layer_idx.end()) continue;
        FixedWire fw;
        fw.net = ni;
        fw.layer = lit->second;
        fw.width = seg.width_um;
        fw.pts = {{seg.start_um.x, -seg.start_um.y}, {seg.end_um.x, -seg.end_um.y}};
        board.fixed_wires.push_back(std::move(fw));
    }

    std::vector<std::size_t> via_order(pcb.vias.size());
    for (std::size_t i = 0; i < via_order.size(); ++i) via_order[i] = i;
    std::sort(via_order.begin(), via_order.end(), [&](std::size_t a, std::size_t b) {
        const auto& va = pcb.vias[a];
        const auto& vb = pcb.vias[b];
        return std::tie(va.net_name, va.start_layer, va.end_layer, va.position_um.x, va.position_um.y, va.size_um,
                        va.drill_um, va.via_type, va.uuid) <
               std::tie(vb.net_name, vb.start_layer, vb.end_layer, vb.position_um.x, vb.position_um.y, vb.size_um,
                        vb.drill_um, vb.via_type, vb.uuid);
    });
    for (std::size_t vi : via_order) {
        const auto& via = pcb.vias[vi];
        const int ni = board.net_index(via.net_name);
        auto it0 = layer_idx.find(via.start_layer);
        auto it1 = layer_idx.find(via.end_layer);
        if (it0 == layer_idx.end() || it1 == layer_idx.end()) continue;
        int l0 = it0->second;
        int l1 = it1->second;
        if (l0 > l1) std::swap(l0, l1);
        ViaKind vk = ViaKind::Through;
        if (via.via_type == "micro") vk = ViaKind::Micro;
        else if (via.via_type == "blind" || via.via_type == "buried" || (l0 != 0 || l1 != nl - 1))
            vk = (l0 == 0 || l1 == nl - 1) ? ViaKind::Blind : ViaKind::Buried;
        const int ps_idx = find_or_add_via_ps(via.size_um, via.drill_um, l0, l1, vk);
        FixedVia fv;
        fv.net = ni;
        fv.padstack = ps_idx;
        fv.pos = {via.position_um.x, -via.position_um.y};
        fv.kind = vk;
        fv.layer_from = l0;
        fv.layer_to = l1;
        board.fixed_vias.push_back(std::move(fv));
    }
}

std::map<std::string, std::string> parse_extracta_declared_digests(std::string_view text) {
    std::map<std::string, std::string> out;
    std::istringstream ss{std::string(text)};
    std::string line;
    while (std::getline(ss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("J!SOURCE_SHA256!", 0) == 0) {
            const std::string rest = line.substr(16);
            const std::size_t sep = rest.find('!');
            if (sep != std::string::npos) {
                const std::string fname = trim_ascii(rest.substr(0, sep));
                std::string hex_part = rest.substr(sep + 1);
                const std::size_t end_bang = hex_part.find('!');
                if (end_bang != std::string::npos) hex_part = hex_part.substr(0, end_bang);
                const std::string hex = to_lower_ascii(trim_ascii(hex_part));
                if (!fname.empty() && !hex.empty()) out[fname] = hex;
            }
        }
    }
    return out;
}

std::string hash_route_result(const Board& board, const RouteResult& res) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::fixed << std::setprecision(3);
    for (std::size_t ni = 0; ni < board.nets.size() && ni < res.nets.size(); ++ni) {
        os << "N:" << board.nets[ni].name << "\n";
        for (const auto& w : res.nets[ni].wires) {
            os << "W:" << w.layer << ":" << w.width;
            for (const auto& p : w.pts) os << ":" << p.x << "," << p.y;
            os << "\n";
        }
        for (const auto& v : res.nets[ni].vias) {
            os << "V:" << v.padstack << ":" << v.pos.x << "," << v.pos.y << "\n";
        }
    }
    return input_sha256(os.str());
}

}  // namespace

CrossFormatSupplement parse_cross_format_supplement(std::string_view json_text, std::string source_name) {
    CrossFormatSupplement sup;
    sup.source_name = std::move(source_name);
    sup.source_sha256 = input_sha256(json_text);

    JsonValue root;
    std::string err;
    if (!StrictJsonParser(json_text).parse(root, err) || root.kind != JsonValue::Kind::Object) {
        throw std::invalid_argument("input.geometry: invalid cross-format supplement JSON: " + err);
    }
    const auto& obj = root.obj_val;
    if (auto it = obj.find("version"); it != obj.end() && it->second.kind == JsonValue::Kind::Number) {
        sup.version = static_cast<unsigned>(std::llround(it->second.num_val));
    }
    if (sup.version != 1) {
        throw std::invalid_argument("input.geometry: unsupported supplement version");
    }

    if (auto it = obj.find("source_digests"); it != obj.end()) {
        if (it->second.kind != JsonValue::Kind::Object)
            throw std::invalid_argument("input.geometry: source_digests must be an object");
        for (const auto& [k, v] : it->second.obj_val) {
            if (v.kind != JsonValue::Kind::String)
                throw std::invalid_argument("input.geometry: source_digests entry must be a string");
            sup.source_digests[k] = to_lower_ascii(trim_ascii(v.str_val));
        }
    }

    if (auto it = obj.find("part_power_w"); it != obj.end()) {
        if (it->second.kind != JsonValue::Kind::Object)
            throw std::invalid_argument("input.geometry: part_power_w must be an object");
        for (const auto& [ref, v] : it->second.obj_val) {
            if (v.kind != JsonValue::Kind::Number || !std::isfinite(v.num_val) || v.num_val < 0.0)
                throw std::invalid_argument("input.geometry: part_power_w must be non-negative finite watts");
            sup.part_power_w[ref] = v.num_val;
        }
    }

    if (auto it = obj.find("locked_wires"); it != obj.end() && it->second.kind == JsonValue::Kind::Array) {
        for (const auto& wv : it->second.arr_val) {
            const auto& wo = wv.obj_val;
            CrossFormatLockedWireSpec lw;
            lw.net = wo.at("net").str_val;
            lw.layer = wo.at("layer").str_val;
            lw.width_um = wo.at("width_um").num_val;
            lw.start_um = {wo.at("start_um").arr_val.at(0).num_val, wo.at("start_um").arr_val.at(1).num_val};
            lw.end_um = {wo.at("end_um").arr_val.at(0).num_val, wo.at("end_um").arr_val.at(1).num_val};
            sup.locked_wires.push_back(std::move(lw));
        }
    }

    if (auto it = obj.find("fixed_vias"); it != obj.end() && it->second.kind == JsonValue::Kind::Array) {
        for (const auto& vv : it->second.arr_val) {
            const auto& vo = vv.obj_val;
            CrossFormatFixedViaSpec fv;
            fv.net = vo.at("net").str_val;
            fv.padstack = vo.at("padstack").str_val;
            fv.pos_um = {vo.at("pos_um").arr_val.at(0).num_val, vo.at("pos_um").arr_val.at(1).num_val};
            if (auto lf = vo.find("layer_from"); lf != vo.end() && lf->second.kind == JsonValue::Kind::Number)
                fv.layer_from = static_cast<int>(std::llround(lf->second.num_val));
            if (auto lt = vo.find("layer_to"); lt != vo.end() && lt->second.kind == JsonValue::Kind::Number)
                fv.layer_to = static_cast<int>(std::llround(lt->second.num_val));
            if (auto kd = vo.find("kind"); kd != vo.end() && kd->second.kind == JsonValue::Kind::String)
                fv.kind = parse_via_kind(kd->second.str_val);
            sup.fixed_vias.push_back(std::move(fv));
        }
    }

    if (auto it = obj.find("unsupported_constraints"); it != obj.end() && it->second.kind == JsonValue::Kind::Array) {
        for (const auto& cv : it->second.arr_val) {
            if (cv.kind == JsonValue::Kind::String && !cv.str_val.empty())
                sup.unsupported_constraints.push_back(cv.str_val);
        }
    }

    if (obj.count("terminals") || obj.count("nets") || obj.count("rules")) {
        sup.gerber_supplement = parse_gerber_supplement(json_text, sup.source_name);
        sup.has_gerber_design_supplement = true;
    }
    return sup;
}

std::vector<InputIssue> verify_supplement_digests(const std::map<std::string, std::string>& declared_digests,
                                                  const std::map<std::string, std::string>& actual_digests,
                                                  const std::string& supplement_name) {
    std::vector<InputIssue> issues;
    for (const auto& [fname, expected_hex] : declared_digests) {
        auto it = actual_digests.find(fname);
        if (it == actual_digests.end()) {
            issues.push_back({F::Geometry, S::Unknown, fname,
                              "Stale or mismatched supplement digest in " + supplement_name +
                                  ": referenced file not found"});
            continue;
        }
        if (to_lower_ascii(it->second) != to_lower_ascii(expected_hex)) {
            issues.push_back({F::Geometry, S::Unknown, fname,
                              "Stale or mismatched supplement digest in " + supplement_name + ": expected " +
                                  expected_hex + ", got " + it->second});
        }
    }
    return issues;
}

const char* ses_refusal_code_name(SesRefusal refusal) {
    switch (refusal) {
        case SesRefusal::ClearanceBroken: return "ses.clearance_broken";
        case SesRefusal::InspectionOnly: return "ses.inspection_only";
        case SesRefusal::InvalidIdentifier: return "ses.invalid_identifier";
        case SesRefusal::LossyMapping: return "ses.lossy_mapping";
        case SesRefusal::ParseError: return "ses.parse_error";
        case SesRefusal::StaleSupplement: return "ses.stale_supplement";
        case SesRefusal::UnsupportedConstraint: return "ses.unsupported_constraint";
        case SesRefusal::UnsupportedVia: return "ses.unsupported_via";
    }
    return "ses.inspection_only";
}

SesEligibility check_ses_eligibility(const Board& board, const RouteResult* route) {
    SesEligibility out;
    if (board.input) {
        const auto el = eligibility(*board.input, Op::Route);
        if (!el.allowed()) {
            out.allowed = false;
            bool is_stale = false;
            bool is_unsupported_rule = false;
            for (const auto& iss : el.reasons) {
                if (iss.message.find("Stale or mismatched supplement digest") != std::string::npos) is_stale = true;
                if (iss.fact == F::Rules && iss.state == S::Unsupported) is_unsupported_rule = true;
                out.details.push_back(std::string(refusal_code(iss.fact)) + ": " + iss.object + ": " + iss.message);
            }
            if (is_stale) {
                out.refusal_code = ses_refusal_code_name(SesRefusal::StaleSupplement);
                out.reason = "Supplement digest does not match primary input file";
            } else if (is_unsupported_rule) {
                out.refusal_code = ses_refusal_code_name(SesRefusal::UnsupportedConstraint);
                out.reason = "Enabled design constraint is unsupported for lossless routing";
            } else {
                out.refusal_code = ses_refusal_code_name(SesRefusal::InspectionOnly);
                out.reason = "Input is inspection-only or incomplete for routing (" +
                             std::string(refusal_code(el.reasons.front().fact)) + ")";
            }
            return out;
        }
        for (auto required_fact : {F::Layers, F::Nets, F::Spans}) {
            auto it = board.input->states.find(required_fact);
            if (it == board.input->states.end() || it->second != S::Supplied) {
                out.allowed = false;
                out.refusal_code = ses_refusal_code_name(SesRefusal::LossyMapping);
                out.reason = "Source pad/net/layer mapping is not supplied losslessly";
                out.details.push_back(std::string(refusal_code(required_fact)) + ": not Supplied");
                return out;
            }
        }
    }

    if (board.layers.empty() || !(board.resolution_value > 0.0) || !(unit_to_um(board.resolution_unit) > 0.0)) {
        out.allowed = false;
        out.refusal_code = ses_refusal_code_name(SesRefusal::LossyMapping);
        out.reason = "Board lacks valid copper layers or session resolution";
        return out;
    }

    if (!board.pins_not_found.empty()) {
        out.allowed = false;
        out.refusal_code = ses_refusal_code_name(SesRefusal::LossyMapping);
        out.reason = "Source netlist has unresolved pins (" + std::to_string(board.pins_not_found.size()) + ")";
        return out;
    }

    std::set<std::string> seen_layers;
    for (const auto& layer : board.layers) {
        if (layer.name.empty() || has_quote(layer.name)) {
            out.allowed = false;
            out.refusal_code = ses_refusal_code_name(SesRefusal::InvalidIdentifier);
            out.reason = "Layer name '" + layer.name + "' cannot be written losslessly to Specctra SES";
            return out;
        }
        if (!seen_layers.insert(layer.name).second) {
            out.allowed = false;
            out.refusal_code = ses_refusal_code_name(SesRefusal::LossyMapping);
            out.reason = "Duplicate layer name '" + layer.name + "' makes SES layer identity ambiguous";
            return out;
        }
    }

    std::set<std::string> seen_nets;
    for (const auto& net : board.nets) {
        if (net.name.empty() || has_quote(net.name)) {
            out.allowed = false;
            out.refusal_code = ses_refusal_code_name(SesRefusal::InvalidIdentifier);
            out.reason = "Net name '" + net.name + "' cannot be written losslessly to Specctra SES";
            return out;
        }
        if (!seen_nets.insert(net.name).second) {
            out.allowed = false;
            out.refusal_code = ses_refusal_code_name(SesRefusal::LossyMapping);
            out.reason = "Duplicate net name '" + net.name + "' makes SES net identity ambiguous";
            return out;
        }
    }

    // Reject conflicting duplicate (ref, pin) identities mapped to different nets.
    std::map<std::pair<std::string, std::string>, int> pin_net_map;
    for (const auto& pad : board.pads) {
        if (pad.ref.empty() || pad.pin.empty() || pad.net < 0) continue;
        auto [it, inserted] = pin_net_map.emplace(std::make_pair(pad.ref, pad.pin), pad.net);
        if (!inserted && it->second != pad.net) {
            out.allowed = false;
            out.refusal_code = ses_refusal_code_name(SesRefusal::LossyMapping);
            out.reason = "Conflicting net assignment for pad " + pad.ref + "-" + pad.pin;
            return out;
        }
    }

    // Check every via padstack referenced by fixed or routed vias.
    std::set<int> used_vias;
    for (const auto& fv : board.fixed_vias) {
        if (fv.padstack >= 0) used_vias.insert(fv.padstack);
    }
    if (route) {
        for (const auto& nr : route->nets) {
            for (const auto& rv : nr.vias) {
                if (rv.padstack >= 0) used_vias.insert(rv.padstack);
            }
        }
    }
    for (int vi : used_vias) {
        if (vi < 0 || static_cast<std::size_t>(vi) >= board.vias.size()) {
            out.allowed = false;
            out.refusal_code = ses_refusal_code_name(SesRefusal::UnsupportedVia);
            out.reason = "Via references out-of-range padstack";
            return out;
        }
        const ViaPadstack& vp = board.vias[static_cast<std::size_t>(vi)];
        if (vp.backdrill_from >= 0 || vp.backdrill_to >= 0) {
            out.allowed = false;
            out.refusal_code = ses_refusal_code_name(SesRefusal::UnsupportedVia);
            out.reason = "Backdrilled via padstack '" + vp.name + "' cannot be represented losslessly in SES";
            return out;
        }
        if (vp.name.empty() || has_quote(vp.name) || !(vp.diameter > 0.0)) {
            out.allowed = false;
            out.refusal_code = ses_refusal_code_name(SesRefusal::InvalidIdentifier);
            out.reason = "Via padstack '" + vp.name + "' is not representable in Specctra SES";
            return out;
        }
    }

    if (route || !board.fixed_wires.empty()) {
        const RouteResult empty_route;
        const SesClearanceCheckResult clr = check_ses_clearance_preservation(board, route ? *route : empty_route);
        if (!clr.ok) {
            out.allowed = false;
            out.refusal_code = ses_refusal_code_name(SesRefusal::ClearanceBroken);
            out.reason = clr.reason;
            return out;
        }
    }

    out.allowed = true;
    return out;
}

std::string write_ses_checked(const Board& board, const RouteResult& route, const std::string& session_name,
                              const std::string& base_design) {
    const SesEligibility el = check_ses_eligibility(board, &route);
    if (!el.allowed) {
        throw std::invalid_argument(el.refusal_code + ": " + el.reason);
    }
    std::ostringstream os;
    write_ses(os, board, route, session_name, base_design);
    return os.str();
}

static bool check_pad_contacts(const Board& board, const RouteResult& route, int net_idx, bool include_existing,
                               bool require_anchors) {
    if (net_idx < 0 || static_cast<std::size_t>(net_idx) >= board.nets.size()) return false;
    struct Item {
        LayerSpan span;
        Shape shape;
        int pad;
    };
    auto layer_span = [](int layer) {
        return layer < 0 ? LayerSpan{-1, -1} : LayerSpan{layer, layer};
    };
    std::vector<Item> items;
    const Net& net = board.nets[static_cast<std::size_t>(net_idx)];
    for (std::size_t k = 0; k < net.pads.size(); ++k) {
        const Pad& pad = board.pads[static_cast<std::size_t>(net.pads[k])];
        for (const auto& cs : pad.copper) items.push_back({layer_span(cs.layer), cs.shape, static_cast<int>(k)});
    }
    if (static_cast<std::size_t>(net_idx) < route.nets.size()) {
        for (const auto& w : route.nets[static_cast<std::size_t>(net_idx)].wires) {
            for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
                items.push_back({layer_span(w.layer), Shape::capsule(w.pts[k], w.pts[k + 1], w.width * 0.5), -1});
            }
        }
        for (const auto& v : route.nets[static_cast<std::size_t>(net_idx)].vias) {
            const ViaPadstack& vp = board.vias[static_cast<std::size_t>(v.padstack)];
            items.push_back({effective_via_span(board, vp), Shape::circle(v.pos, vp.diameter * 0.5), -1});
        }
    }
    if (include_existing) {
        auto add_fw = [&](const FixedWire& w) {
            if (w.net != net_idx) return;
            for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
                items.push_back({layer_span(w.layer), Shape::capsule(w.pts[k], w.pts[k + 1], w.width * 0.5), -1});
            }
        };
        for (std::size_t i = 0; i < board.fixed_wires.size(); ++i) {
            if (i >= route.fixed_wire_removed.size() || !route.fixed_wire_removed[i]) add_fw(board.fixed_wires[i]);
        }
        for (const auto& part : route.fixed_wire_kept_parts) add_fw(part.second);
        for (std::size_t i = 0; i < board.fixed_vias.size(); ++i) {
            const FixedVia& v = board.fixed_vias[i];
            if (v.net == net_idx && (i >= route.fixed_via_removed.size() || !route.fixed_via_removed[i])) {
                const bool has_override = v.layer_from >= 0 || v.layer_to >= 0 || v.kind != ViaKind::Through;
                const LayerSpan vspan =
                    has_override ? resolve_via_span(board, v)
                                 : effective_via_span(board, board.vias[static_cast<std::size_t>(v.padstack)]);
                items.push_back(
                    {vspan, Shape::circle(v.pos, board.vias[static_cast<std::size_t>(v.padstack)].diameter * 0.5), -1});
            }
        }
    }

    std::vector<int> parent(items.size());
    for (std::size_t i = 0; i < parent.size(); ++i) parent[i] = static_cast<int>(i);
    std::function<int(int)> find_root = [&](int i) {
        return parent[static_cast<std::size_t>(i)] == i
                   ? i
                   : parent[static_cast<std::size_t>(i)] = find_root(parent[static_cast<std::size_t>(i)]);
    };
    std::vector<int> first_shape(net.pads.size(), -1);
    const auto anchor_on = [&](const Item& a, const Item& b) {
        if (a.pad >= 0) return point_in_shape(board.pads[net.pads[a.pad]].pos, b.shape);
        return point_in_shape(a.shape.a, b.shape) ||
               (a.shape.kind == Shape::Kind::Capsule && point_in_shape(a.shape.b, b.shape));
    };
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (items[i].pad < 0) continue;
        const auto pk = static_cast<std::size_t>(items[i].pad);
        if (first_shape[pk] < 0) first_shape[pk] = static_cast<int>(i);
        else parent[static_cast<std::size_t>(find_root(static_cast<int>(i)))] = find_root(first_shape[pk]);
    }
    for (std::size_t i = 0; i < items.size(); ++i) {
        for (std::size_t j = i + 1; j < items.size(); ++j) {
            if (!spans_overlap(items[i].span, items[j].span)) continue;
            // Track crossings without an endpoint leave a KiCad ratsnest line.
            if (require_anchors && !anchor_on(items[i], items[j]) && !anchor_on(items[j], items[i])) continue;
            if (dist_shape_shape(items[i].shape, items[j].shape) <= 1e-6) {
                parent[static_cast<std::size_t>(find_root(static_cast<int>(i)))] = find_root(static_cast<int>(j));
            }
        }
    }
    int common = -1;
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (items[i].pad < 0) continue;
        const int r = find_root(static_cast<int>(i));
        if (common < 0) common = r;
        else if (r != common) return false;
    }
    return true;
}

bool check_copper_connected(const Board& board, const RouteResult& route, int net_idx, bool include_existing) {
    return check_pad_contacts(board, route, net_idx, include_existing, false);
}

SesRoundTripReport verify_ses_roundtrip(const Board& board, const RouteResult& route, std::string_view ses_text,
                                        const RouterOptions& opt, bool require_anchors) {
    SesRoundTripReport rep;
    rep.attempted = true;
    rep.ses_sha256 = input_sha256(ses_text);

    // Count expected emitted wires/vias from route + kept fixed copper.
    for (std::size_t i = 0; i < board.fixed_wires.size(); ++i) {
        if ((i >= route.fixed_wire_removed.size() || !route.fixed_wire_removed[i]) && board.fixed_wires[i].net >= 0)
            ++rep.wires_written;
    }
    for (const auto& [src_idx, part] : route.fixed_wire_kept_parts) {
        (void)src_idx;
        if (part.net >= 0) ++rep.wires_written;
    }
    for (std::size_t i = 0; i < board.fixed_vias.size(); ++i) {
        if ((i >= route.fixed_via_removed.size() || !route.fixed_via_removed[i]) && board.fixed_vias[i].net >= 0)
            ++rep.vias_written;
    }
    for (const auto& nr : route.nets) {
        rep.wires_written += static_cast<int>(nr.wires.size());
        rep.vias_written += static_cast<int>(nr.vias.size());
    }

    SesData parsed;
    try {
        parsed = read_ses(ses_text);
    } catch (const std::exception& e) {
        rep.passed = false;
        rep.refusal_code = ses_refusal_code_name(SesRefusal::ParseError);
        rep.reason = e.what();
        rep.mismatches.push_back(e.what());
        return rep;
    }

    std::set<std::string> matched_nets;
    std::set<std::string> matched_layers;
    for (const auto& sw : parsed.wires) {
        if (board.net_index(sw.net) < 0) rep.mismatches.push_back("SES wire references unknown net '" + sw.net + "'");
        else matched_nets.insert(sw.net);
        if (board.layer_index(sw.layer) < 0)
            rep.mismatches.push_back("SES wire references unknown layer '" + sw.layer + "'");
        else matched_layers.insert(sw.layer);
    }
    for (const auto& sv : parsed.vias) {
        if (board.net_index(sv.net) < 0) rep.mismatches.push_back("SES via references unknown net '" + sv.net + "'");
        else matched_nets.insert(sv.net);
    }
    for (const auto& sp : parsed.padstacks) {
        for (const auto& lname : sp.layers) {
            if (lname == "signal" || lname == "power" || lname == "pcb") continue;
            if (board.layer_index(lname) < 0)
                rep.mismatches.push_back("SES padstack '" + sp.name + "' references unknown layer '" + lname + "'");
            else matched_layers.insert(lname);
        }
    }
    rep.nets_matched = static_cast<int>(matched_nets.size());
    rep.layers_matched = static_cast<int>(matched_layers.size());

    // Reload onto a clean copy of `board` (removing net-owned fixed copper already re-emitted
    // in `ses_text` and clearing protected_nets so the session's full wiring is validated).
    Board reloaded = board;
    std::erase_if(reloaded.fixed_wires, [](const FixedWire& fw) { return fw.net >= 0; });
    std::erase_if(reloaded.fixed_vias, [](const FixedVia& fv) { return fv.net >= 0; });
    RouterOptions reload_opt = opt;
    reload_opt.protected_nets.clear();
    reload_opt.clearance_margin_um = 0.0;
    reload_opt.routed_margin_um = 0.0;
    const InitialSessionStats stats = apply_initial_session(reloaded, parsed, reload_opt);
    rep.wires_reloaded = stats.wires_loaded;
    rep.vias_reloaded = stats.vias_loaded;
    if (stats.wires_invalid > 0 || stats.vias_invalid > 0) {
        rep.mismatches.push_back("SES reload rejected invalid copper (wires_invalid=" +
                                 std::to_string(stats.wires_invalid) +
                                 ", vias_invalid=" + std::to_string(stats.vias_invalid) + ")");
        for (const auto& w : stats.warnings) rep.mismatches.push_back(w);
    }
    if (stats.wires_skipped > 0 || stats.vias_skipped > 0) {
        rep.mismatches.push_back("SES reload skipped copper (wires_skipped=" + std::to_string(stats.wires_skipped) +
                                 ", vias_skipped=" + std::to_string(stats.vias_skipped) + ")");
    }

    Board verify_board = reloaded;
    std::erase_if(verify_board.fixed_wires, [](const FixedWire& fw) { return fw.net >= 0; });
    std::erase_if(verify_board.fixed_vias, [](const FixedVia& fv) { return fv.net >= 0; });
    RouteResult reloaded_res;
    reloaded_res.nets.resize(verify_board.nets.size());
    for (const auto& fw : reloaded.fixed_wires) {
        if (fw.net >= 0 && static_cast<std::size_t>(fw.net) < reloaded_res.nets.size()) {
            reloaded_res.nets[static_cast<std::size_t>(fw.net)].wires.push_back({fw.layer, fw.width, fw.pts});
        }
    }
    for (const auto& fv : reloaded.fixed_vias) {
        if (fv.net >= 0 && static_cast<std::size_t>(fv.net) < reloaded_res.nets.size()) {
            reloaded_res.nets[static_cast<std::size_t>(fv.net)].vias.push_back({fv.padstack, fv.pos});
        }
    }
    const auto viols = verify_routes(verify_board, reloaded_res, reload_opt);
    rep.verify_violations = static_cast<int>(viols.size());
    for (const auto& v : viols) rep.mismatches.push_back("SES reload violation: " + v.what);

    bool all_conn = true;
    for (std::size_t ni = 0; ni < verify_board.nets.size(); ++ni) {
        if (verify_board.nets[ni].pads.size() < 2) continue;
        if (!check_pad_contacts(verify_board, reloaded_res, static_cast<int>(ni), true, require_anchors)) {
            all_conn = false;
            rep.mismatches.push_back("SES reload broke connectivity on net '" + verify_board.nets[ni].name + "'");
        }
    }
    rep.all_routed_nets_connected = all_conn;
    rep.passed = rep.mismatches.empty();
    return rep;
}

CanonicalBoardFacts build_canonical_facts(const Board& board, BoardFormatKind format, const std::string& format_key,
                                          const std::string& source_path, const std::string& revision) {
    CanonicalBoardFacts facts;
    facts.format = format;
    facts.format_key = format_key;
    facts.source_path = source_path;
    facts.revision = revision;
    populate_board_facts_common(board, facts);
    sort_canonical_facts(facts);
    return facts;
}

static LoadedCrossFormatBoard load_cross_format(const fs::path& path, const CrossFormatLoadOptions& opts,
                                               std::optional<DruRuleEngine>* engine) {
    const std::string primary_bytes = read_binary_file(path, opts.budget.bytes);
    const BoardFormatKind kind = detect_board_format(path, primary_bytes);
    if (kind == BoardFormatKind::Unknown) {
        throw std::invalid_argument("input.format: unsupported board format for '" + path.string() + "'");
    }

    LoadedCrossFormatBoard loaded;
    CanonicalBoardFacts& facts = loaded.facts;
    facts.format = kind;
    facts.source_path = path.string();

    if (kind == BoardFormatKind::KiCadPcb) {
        facts.format_key = "kicad";
        BoardInput bi = read_kicad_input(primary_bytes, path.filename().string());
        const auto& pcb = std::get<KiCadPcb>(bi.records);
        facts.revision = pcb.format_version > 0 ? ("kicad_" + std::to_string(pcb.format_version)) : "kicad_pcb";
        facts.file_hashes[path.filename().string()] = input_sha256(primary_bytes);

        fs::path pro_path = path;
        pro_path.replace_extension(".kicad_pro");
        fs::path dru_path = path;
        dru_path.replace_extension(".kicad_dru");
        const bool has_pro = fs::exists(pro_path);
        const bool has_dru = fs::exists(dru_path);
        if (has_pro) facts.file_hashes[pro_path.filename().string()] = input_sha256(read_binary_file(pro_path));
        std::string dru_text;
        if (has_dru) {
            dru_text = read_binary_file(dru_path);
            facts.file_hashes[dru_path.filename().string()] = input_sha256(dru_text);
        }

        const PlacementBoard placement = extract_placement_board(pcb);
        const KiCadDesignRules rules = load_kicad_design_rules(path.string());
        if (engine && !dru_text.empty()) {
            DruEngineConfig cfg;
            cfg.raw_dru_text = dru_text;
            engine->emplace(DruRuleEngine::compile(pcb, rules, cfg));
            if (!engine->value().ok()) throw std::invalid_argument(engine->value().errors().front());
        }
        loaded.board = build_router_board_from_kicad_pcb(pcb, placement, &rules);
        attach_kicad_existing_copper(loaded.board, pcb);

        // Attach Item 164 InputFacts reflecting companion project/DRU completeness.
        InputFacts inf = *bi.board.input;
        inf.states[F::Outline] = loaded.board.boundaries.empty() ? S::Absent : S::Supplied;
        inf.states[F::Locks] = S::Supplied;
        inf.states[F::Rules] = (has_pro || has_dru) ? S::Supplied : S::Absent;
        if (has_pro) inf.supplements.push_back({pro_path.filename().string(), facts.file_hashes[pro_path.filename().string()], "kicad_pro"});
        if (has_dru) inf.supplements.push_back({dru_path.filename().string(), facts.file_hashes[dru_path.filename().string()], "kicad_dru"});

        for (const auto& unk : unknown_kicad_rule_types(dru_text)) {
            inf.states[F::Rules] = S::Unsupported;
            inf.issues.push_back({F::Rules, S::Unsupported, unk, "Unknown enabled DRU constraint"});
        }
        loaded.board.input = std::move(inf);

        // Extract components + Item 163 operating power dissipation.
        std::map<std::string, bool> comp_mirrored;
        std::map<std::string, std::string> pad_uuid_map;
        std::map<std::string, std::pair<bool, double>> pad_drill_map;
        for (const auto& fp : pcb.footprints) {
            const bool mirrored = (fp.layer == "B.Cu");
            comp_mirrored[fp.reference] = mirrored;
            const FootprintPower fp_pow = read_footprint_power(pcb, fp);
            const OperatingPower op_pow = resolve_operating_power(fp.reference, PowerInputs{{}, {}, fp_pow, {}, {}});
            CanonicalComponentFact cf;
            cf.ref = fp.reference;
            cf.source_id = fp.uuid;
            cf.mirrored = mirrored;
            cf.pos_um = {fp.position_um.x, -fp.position_um.y};
            cf.operating_power_w = op_pow.watts;
            cf.power_source = op_pow.source;
            facts.components.push_back(std::move(cf));
            for (const auto& kp : fp.pads) {
                pad_uuid_map[pad_key(fp.reference, kp.pad_number)] = kp.uuid;
                pad_drill_map[pad_key(fp.reference, kp.pad_number)] = {kp.pad_type == "thru_hole", kp.drill_um};
            }
        }

        populate_board_facts_common(loaded.board, facts);
        for (auto& pf : facts.pads) {
            const std::string pk = pad_key(pf.component, pf.pin);
            if (auto it = comp_mirrored.find(pf.component); it != comp_mirrored.end()) pf.mirrored = it->second;
            if (auto it = pad_uuid_map.find(pk); it != pad_uuid_map.end()) pf.source_id = it->second;
            if (auto it = pad_drill_map.find(pk); it != pad_drill_map.end()) {
                pf.plated = it->second.first;
                pf.drill_um = it->second.second;
            }
        }
        for (const auto& seg : pcb.segments) {
            if (seg.locked && !seg.net_name.empty()) loaded.protected_nets.push_back(seg.net_name);
        }
        if (const auto lost = uncarried_via_protection(pcb, "The common board model"); !lost.empty()) {
            facts.expected_losses.push_back(
                {"via_protection", "The common board model does not carry the protection type of " +
                                       std::to_string(lost.size()) + (lost.size() == 1 ? " via" : " vias")});
        }
    } else if (kind == BoardFormatKind::SpecctraDsn) {
        facts.format_key = "dsn";
        BoardInput bi = read_dsn_input(primary_bytes, path.filename().string());
        loaded.board = std::move(bi.board);
        facts.revision = "specctra_dsn";
        facts.file_hashes[path.filename().string()] = input_sha256(primary_bytes);

        const auto& root = std::get<SNode>(bi.records);
        const double upu = loaded.board.units_per_um();
        const double to_um = (upu > 0.0) ? (1.0 / upu) : 1.0;
        std::map<std::string, bool> comp_mirrored;
        if (const SNode* pl = root.find("placement")) {
            for (const SNode* comp : pl->find_all("component")) {
                for (const SNode* place : comp->find_all("place")) {
                    if (place->size() < 4) continue;
                    CanonicalComponentFact cf;
                    cf.ref = place->atom_at(1);
                    cf.source_id = cf.ref;
                    cf.pos_um = {place->number_at(2) * to_um, place->number_at(3) * to_um};
                    cf.mirrored = (place->size() > 4 && place->atom_at(4) == "back");
                    cf.power_source = "absent";
                    comp_mirrored[cf.ref] = cf.mirrored;
                    facts.components.push_back(std::move(cf));
                }
            }
        }
        populate_board_facts_common(loaded.board, facts);
        for (auto& pf : facts.pads) {
            if (auto it = comp_mirrored.find(pf.component); it != comp_mirrored.end()) pf.mirrored = it->second;
            pf.plated = (pf.layers.size() > 1);
        }
        facts.expected_losses.push_back(
            {"operating_power", "Specctra DSN does not carry per-part operating dissipation"});
        facts.expected_losses.push_back(
            {"stackup_materials", "Specctra DSN does not carry dielectric thickness or thermal conductivity"});
        for (const auto& fw : loaded.board.fixed_wires) {
            if (fw.net >= 0 && static_cast<std::size_t>(fw.net) < loaded.board.nets.size())
                loaded.protected_nets.push_back(loaded.board.nets[static_cast<std::size_t>(fw.net)].name);
        }
    } else if (kind == BoardFormatKind::AltiumPcbDoc || kind == BoardFormatKind::AltiumProject) {
        facts.format_key = "altium";
        BoardInput bi;
        if (kind == BoardFormatKind::AltiumProject) {
            AltiumProjectOptions aopt;
            aopt.board_path = opts.altium_board_path;
            aopt.variant = opts.altium_variant;
            aopt.budget = opts.budget;
            bi = read_altium_project_file(path, aopt);
            facts.file_hashes[path.filename().string()] = input_sha256(primary_bytes);
            const auto& ab_ref = std::get<AltiumBoard>(bi.records);
            if (!ab_ref.selected_board_path.empty()) {
                const fs::path board_p = resolve_altium_confined_path(path.parent_path(), ab_ref.selected_board_path);
                facts.file_hashes[fs::path(ab_ref.selected_board_path).filename().string()] =
                    input_sha256(read_binary_file(board_p));
            }
        } else {
            bi = read_altium_input(primary_bytes, path.filename().string(), opts.budget);
            facts.file_hashes[path.filename().string()] = input_sha256(primary_bytes);
        }
        loaded.board = std::move(bi.board);
        const auto& ab = std::get<AltiumBoard>(bi.records);
        facts.revision = ab.file_header.empty() ? "altium_pcbdoc" : ab.file_header;

        std::map<std::string, bool> pad_mirrored;
        std::map<std::string, std::string> pad_uid;
        std::map<std::string, std::pair<bool, double>> pad_drill;
        for (const auto& comp : ab.components) {
            CanonicalComponentFact cf;
            cf.ref = comp.designator;
            cf.source_id = comp.unique_id.empty() ? comp.designator : comp.unique_id;
            cf.mirrored = (comp.layer == "BottomLayer");
            cf.pos_um = comp.pos_um;
            cf.power_source = "missing";
            for (const char* key : {"POWERDISSIPATION", "FYTA_POWER", "POWER_W"}) {
                auto it = comp.properties.find(key);
                if (it != comp.properties.end()) {
                    const bool allow_bare = (std::string_view(key) != "POWERDISSIPATION");
                    if (auto w = parse_power_string_w(it->second, allow_bare)) {
                        cf.operating_power_w = *w;
                        cf.power_source = "footprint";
                        break;
                    }
                }
            }
            facts.components.push_back(std::move(cf));
        }
        for (const auto& ap : ab.pads) {
            const std::string pk = pad_key(ap.component, ap.designator);
            pad_mirrored[pk] = ap.mirrored;
            pad_uid[pk] = ap.unique_id;
            pad_drill[pk] = {ap.plated && ap.hole_size_um > 0.0, ap.hole_size_um};
        }
        populate_board_facts_common(loaded.board, facts);
        for (auto& pf : facts.pads) {
            const std::string pk = pad_key(pf.component, pf.pin);
            if (auto it = pad_mirrored.find(pk); it != pad_mirrored.end()) pf.mirrored = it->second;
            if (auto it = pad_uid.find(pk); it != pad_uid.end()) pf.source_id = it->second;
            if (auto it = pad_drill.find(pk); it != pad_drill.end()) {
                pf.plated = it->second.first;
                pf.drill_um = it->second.second;
            }
        }
        facts.expected_losses.push_back(
            {"coordinate_quantization", "Altium internal units (0.0001 mil = 0.00254 um) quantize metric coordinates"});
        for (const auto& tr : ab.tracks) {
            if (tr.locked && !tr.net.empty()) loaded.protected_nets.push_back(tr.net);
        }
    } else if (kind == BoardFormatKind::EagleXml) {
        if (!opts.supplement_path.empty())
            throw std::invalid_argument("input.supplement: EAGLE does not support supplements");
        const auto name = path.filename().string();
        auto eagle = read_eagle_input(primary_bytes, name, opts.budget);
        loaded.board = std::move(eagle.board);
        facts.format_key = board_format_name(kind);
        facts.revision = eagle.version;
        facts.file_hashes[name] = loaded.board.input->source.sha256;
        // The canonical report materializes every pair of pads on a layer.
        auto pair_budget = opts.budget;
        for (std::size_t li = 0; li < loaded.board.layers.size(); ++li) {
            const auto count = static_cast<std::size_t>(std::count_if(
                loaded.board.pads.begin(), loaded.board.pads.end(),
                [li](const Pad& pad) { return pad.on_layer(static_cast<int>(li)); }));
            if (count > 1) pair_budget.expand(count % 2 == 0 ? count / 2 : count,
                                              count % 2 == 0 ? count - 1 : (count - 1) / 2);
        }
        populate_board_facts_common(loaded.board, facts);
        for (const auto& [ref, part] : eagle.elements)
            facts.components.push_back({ref, ref, part.placement.mirror_x, part.placement.offset, {}, "missing"});
        for (auto& pad : facts.pads) {
            const auto& part = eagle.elements.at(pad.component);
            pad.mirrored = part.placement.mirror_x;
            pad.source_id = pad.component + "/" + pad.pin;
            if (auto it = part.drills_um.find(pad.pin); it != part.drills_um.end()) {
                pad.plated = true;
                pad.drill_um = it->second;
            }
        }
        for (const auto& issue : loaded.board.input->issues)
            facts.expected_losses.push_back({refusal_code(issue.fact), issue.object + ": " + issue.message});
    } else if (kind == BoardFormatKind::AllegroBrd) {
        facts.format_key = "allegro";
        AllegroInput ai = read_allegro_input(primary_bytes, path.filename().string(), opts.budget);
        facts.file_hashes[path.filename().string()] = input_sha256(primary_bytes);

        if (!opts.supplement_path.empty()) {
            const fs::path sp(opts.supplement_path);
            const std::string ext_text = read_binary_file(sp, opts.budget.bytes);
            facts.file_hashes[sp.filename().string()] = input_sha256(ext_text);
            const auto declared = parse_extracta_declared_digests(ext_text);
            const auto digest_issues = verify_supplement_digests(declared, facts.file_hashes, sp.filename().string());
            if (!digest_issues.empty()) {
                if (!ai.board.input) ai.board.input.emplace();
                ai.board.input->states[F::Geometry] = S::Unknown;
                for (const auto& iss : digest_issues) ai.board.input->issues.push_back(iss);
            } else {
                const AllegroExtractaReport ext_rep = parse_allegro_extracta(ext_text, sp.filename().string());
                const AllegroSupplementReport sup_rep = apply_allegro_extracta_supplement(ai, ext_rep);
                for (const auto& conflict : sup_rep.conflicts) {
                    ai.board.input->issues.push_back(conflict);
                }
            }
        }

        loaded.board = std::move(ai.board);
        facts.revision = ai.records.revision_name.empty() ? "allegro_brd" : ai.records.revision_name;

        std::map<std::string, const AllegroComponentDef*> def_by_pkg;
        for (const auto& cd : ai.records.comp_defs) def_by_pkg[cd.package] = &cd;
        std::map<std::string, bool> comp_mirrored;
        for (const auto& comp : ai.records.components) {
            comp_mirrored[comp.refdes] = comp.mirrored;
            CanonicalComponentFact cf;
            cf.ref = comp.refdes;
            cf.source_id = std::to_string(comp.object_id);
            cf.mirrored = comp.mirrored;
            cf.pos_um = comp.pos_um;
            cf.power_source = "missing";
            auto check_props = [&](const std::vector<AllegroProperty>& props) {
                for (const auto& pr : props) {
                    const std::string uk = to_upper_ascii(pr.key);
                    if (uk == "POWER_W" || uk == "POWERDISSIPATION" || uk == "FYTA_POWER") {
                        if (auto w = parse_power_string_w(pr.value, uk != "POWERDISSIPATION")) {
                            cf.operating_power_w = *w;
                            cf.power_source = "footprint";
                            return true;
                        }
                    }
                }
                return false;
            };
            if (!check_props(comp.properties)) {
                if (auto dit = def_by_pkg.find(comp.package); dit != def_by_pkg.end()) {
                    (void)check_props(dit->second->properties);
                }
            }
            facts.components.push_back(std::move(cf));
        }

        std::map<std::string, const AllegroPadstack*> ps_by_name;
        for (const auto& ps : ai.records.padstacks) ps_by_name[ps.name] = &ps;
        std::map<std::string, std::string> pin_uid;
        std::map<std::string, std::pair<bool, double>> pin_drill;
        for (const auto& pin : ai.records.pins) {
            const std::string pk = pad_key(pin.refdes, pin.pin_number);
            pin_uid[pk] = std::to_string(pin.object_id);
            if (auto pit = ps_by_name.find(pin.padstack_name); pit != ps_by_name.end()) {
                pin_drill[pk] = {pit->second->plating == AllegroDrillPlating::Plated, pit->second->drill_width_um};
            }
        }

        populate_board_facts_common(loaded.board, facts);
        for (auto& pf : facts.pads) {
            const std::string pk = pad_key(pf.component, pf.pin);
            if (auto it = comp_mirrored.find(pf.component); it != comp_mirrored.end()) pf.mirrored = it->second;
            if (auto it = pin_uid.find(pk); it != pin_uid.end()) pf.source_id = it->second;
            if (auto it = pin_drill.find(pk); it != pin_drill.end()) {
                pf.plated = it->second.first;
                pf.drill_um = it->second.second;
            }
        }
        for (const auto& sg : ai.records.segments) {
            if (sg.fixed && !sg.net_name.empty()) loaded.protected_nets.push_back(sg.net_name);
        }
    } else if (kind == BoardFormatKind::GerberJob) {
        const fs::path dir = path.parent_path();
        GerberPackage pkg;
        pkg.job_path = path.filename().string();
        pkg.job_text = primary_bytes;
        pkg.budget = opts.budget;

        facts.file_hashes[path.filename().string()] = input_sha256(primary_bytes);
        const GerberJobSpec spec = parse_gerber_job(primary_bytes, path.filename().string());
        facts.revision = "gerber_manifest_v" + std::to_string(spec.manifest_version);
        for (const auto& mf : spec.files) {
            const fs::path fp = dir / mf.path;
            if (fs::exists(fp)) {
                const std::string fbytes = read_binary_file(fp, opts.budget.bytes);
                facts.file_hashes[mf.path] = input_sha256(fbytes);
                pkg.files[mf.path] = std::move(fbytes);
            }
        }

        std::optional<CrossFormatSupplement> csup;
        std::vector<InputIssue> sup_issues;
        if (!opts.supplement_path.empty()) {
            facts.format_key = "gerber_supplemented";
            const fs::path sp(opts.supplement_path);
            const std::string sup_text = read_binary_file(sp, opts.budget.bytes);
            csup = parse_cross_format_supplement(sup_text, sp.filename().string());
            sup_issues = verify_supplement_digests(csup->source_digests, facts.file_hashes, sp.filename().string());
            facts.file_hashes[sp.filename().string()] = csup->source_sha256;
            if (csup->has_gerber_design_supplement) pkg.supplement = csup->gerber_supplement;
        } else {
            facts.format_key = "gerber_raw";
        }

        GerberReadResult gres = read_gerber_package(pkg);
        loaded.board = std::move(gres.board);

        if (csup) {
            if (!sup_issues.empty()) {
                loaded.board.input->states[F::Geometry] = S::Unknown;
                for (const auto& iss : sup_issues) loaded.board.input->issues.push_back(iss);
            }
            for (const auto& uc : csup->unsupported_constraints) {
                loaded.board.input->states[F::Rules] = S::Unsupported;
                loaded.board.input->issues.push_back({F::Rules, S::Unsupported, uc, "Unknown enabled constraint"});
            }
            // Apply declared locked wires and fixed vias from supplement.
            for (const auto& lw : csup->locked_wires) {
                const int ni = loaded.board.net_index(lw.net);
                const int li = loaded.board.layer_index(lw.layer);
                if (ni < 0 || li < 0) {
                    loaded.board.input->states[F::Locks] = S::Unknown;
                    loaded.board.input->issues.push_back(
                        {F::Locks, S::Unknown, lw.net, "Supplement locked wire references unknown net or layer"});
                    continue;
                }
                loaded.board.fixed_wires.push_back({ni, li, lw.width_um, {lw.start_um, lw.end_um}});
                loaded.protected_nets.push_back(lw.net);
            }
            for (const auto& fv_spec : csup->fixed_vias) {
                const int ni = loaded.board.net_index(fv_spec.net);
                int ps_idx = -1;
                for (std::size_t i = 0; i < loaded.board.vias.size(); ++i) {
                    if (loaded.board.vias[i].name == fv_spec.padstack) {
                        ps_idx = static_cast<int>(i);
                        break;
                    }
                }
                if (ni < 0 || ps_idx < 0) {
                    loaded.board.input->states[F::Spans] = S::Unknown;
                    loaded.board.input->issues.push_back(
                        {F::Spans, S::Unknown, fv_spec.padstack, "Supplement fixed via references unknown net or padstack"});
                    continue;
                }
                FixedVia fv;
                fv.net = ni;
                fv.padstack = ps_idx;
                fv.pos = fv_spec.pos_um;
                fv.kind = fv_spec.kind;
                fv.layer_from = fv_spec.layer_from;
                fv.layer_to = fv_spec.layer_to;
                auto& vp = loaded.board.vias[static_cast<std::size_t>(ps_idx)];
                if (fv_spec.kind != ViaKind::Through && vp.kind == ViaKind::Through) vp.kind = fv_spec.kind;
                loaded.board.fixed_vias.push_back(std::move(fv));
            }
            const int nl_gerb = static_cast<int>(loaded.board.layers.size());
            for (auto& vp : loaded.board.vias) {
                if (vp.kind == ViaKind::Through && nl_gerb > 1 && vp.layer_from >= 0 && vp.layer_to >= vp.layer_from &&
                    (vp.layer_from != 0 || vp.layer_to != nl_gerb - 1)) {
                    vp.kind = (vp.layer_from == 0 || vp.layer_to == nl_gerb - 1) ? ViaKind::Blind : ViaKind::Buried;
                }
            }

            // Build canonical component facts from supplement terminals + part_power_w.
            std::map<std::string, CanonicalComponentFact> comp_map;
            std::map<std::string, std::string> term_uid;
            std::map<std::string, std::pair<bool, double>> term_drill;
            std::map<std::string, bool> term_mirrored;
            const int bottom_li = static_cast<int>(loaded.board.layers.size()) - 1;
            for (const auto& t : csup->gerber_supplement.terminals) {
                const std::string pk = pad_key(t.component, t.pin);
                term_uid[pk] = t.source_id;
                term_drill[pk] = {t.plated, t.drill_um};
                const bool on_bot_only = (t.layers.size() == 1 && loaded.board.layer_index(t.layers[0]) == bottom_li &&
                                          bottom_li > 0);
                term_mirrored[pk] = on_bot_only;
                auto& cf = comp_map[t.component];
                if (cf.ref.empty()) {
                    cf.ref = t.component;
                    cf.source_id = t.component;
                    cf.pos_um = t.pos_um;
                    cf.power_source = "missing";
                }
                if (on_bot_only) cf.mirrored = true;
            }
            for (const auto& [ref, watts] : csup->part_power_w) {
                auto& cf = comp_map[ref];
                if (cf.ref.empty()) {
                    cf.ref = ref;
                    cf.source_id = ref;
                }
                cf.operating_power_w = watts;
                cf.power_source = "supplement";
            }
            for (auto& [ref, cf] : comp_map) {
                (void)ref;
                facts.components.push_back(std::move(cf));
            }
            populate_board_facts_common(loaded.board, facts);
            for (auto& pf : facts.pads) {
                const std::string pk = pad_key(pf.component, pf.pin);
                if (auto it = term_uid.find(pk); it != term_uid.end()) pf.source_id = it->second;
                if (auto it = term_drill.find(pk); it != term_drill.end()) {
                    pf.plated = it->second.first;
                    pf.drill_um = it->second.second;
                }
                if (auto it = comp_map.find(pf.component); it != comp_map.end()) pf.mirrored = it->second.mirrored;
            }
            facts.expected_losses.push_back(
                {"stackup_materials", "Gerber artwork requires external stackup thermal conductivity"});
        } else {
            populate_board_facts_common(loaded.board, facts);
            facts.expected_losses.push_back({"component_ids", "Raw Gerber artwork carries no authoritative component placement"});
            facts.expected_losses.push_back({"locks", "Raw Gerber artwork carries no copper lock intent"});
            facts.expected_losses.push_back({"netlist", "Raw Gerber artwork carries no authoritative design netlist"});
            facts.expected_losses.push_back({"operating_power", "Raw Gerber artwork carries no per-part operating dissipation"});
            facts.expected_losses.push_back({"rules", "Raw Gerber artwork carries no routing clearance or width rules"});
        }
    } else if (kind == BoardFormatKind::EasyEdaStandard) {
        facts.format_key = "easyeda_std";
        EasyEdaInput ei = read_easyeda_input(primary_bytes, path.filename().string(), opts.budget);
        facts.file_hashes[path.filename().string()] = input_sha256(primary_bytes);
        facts.revision = ei.records.doc_check.editor_version.empty()
                             ? "easyeda_std_doc3"
                             : ("easyeda_std_" + ei.records.doc_check.editor_version);
        loaded.board = std::move(ei.board);

        std::map<std::string, bool> pad_mirrored;
        std::map<std::string, std::string> pad_uid;
        std::map<std::string, std::pair<bool, double>> pad_drill;
        for (const auto& comp : ei.records.components) {
            CanonicalComponentFact cf;
            cf.ref = comp.designator;
            cf.source_id = comp.g_id.empty() ? comp.designator : comp.g_id;
            cf.mirrored = comp.mirrored;
            cf.pos_um = comp.pos_um;
            cf.power_source = "absent";
            facts.components.push_back(std::move(cf));
        }
        for (const auto& ep : ei.records.pads) {
            const std::string pk = pad_key(ep.component, ep.number);
            pad_mirrored[pk] = ep.mirrored;
            pad_uid[pk] = ep.g_id;
            pad_drill[pk] = {ep.plated && ep.hole_radius_um > 0.0, ep.hole_radius_um * 2.0};
        }
        populate_board_facts_common(loaded.board, facts);
        for (auto& pf : facts.pads) {
            const std::string pk = pad_key(pf.component, pf.pin);
            if (auto it = pad_mirrored.find(pk); it != pad_mirrored.end()) pf.mirrored = it->second;
            if (auto it = pad_uid.find(pk); it != pad_uid.end()) pf.source_id = it->second;
            if (auto it = pad_drill.find(pk); it != pad_drill.end()) {
                pf.plated = it->second.first;
                pf.drill_um = it->second.second;
            }
        }
        for (const auto& tr : ei.records.tracks) {
            if (tr.locked && !tr.net.empty()) loaded.protected_nets.push_back(tr.net);
        }
        facts.expected_losses.push_back(
            {"operating_power", "EasyEDA Standard JSON does not carry per-part operating dissipation"});
        facts.expected_losses.push_back(
            {"stackup_materials", "EasyEDA Standard JSON does not carry dielectric thickness or thermal conductivity"});
        if (!ei.records.rules.missing_rules.empty() || !ei.records.rules.unsupported_rules.empty()) {
            facts.expected_losses.push_back(
                {"rules", "EasyEDA Standard board has missing or unsupported routing rules"});
        }
        if (!ei.records.unknown_shapes.empty()) {
            facts.expected_losses.push_back(
                {"unknown_shapes", "EasyEDA Standard board contains " +
                                       std::to_string(ei.records.unknown_shapes.size()) +
                                       " unknown shape record(s)"});
        }
        if (!ei.records.unresolved_parts.empty()) {
            facts.expected_losses.push_back(
                {"unresolved_parts", "EasyEDA Standard board contains " +
                                         std::to_string(ei.records.unresolved_parts.size()) +
                                         " unresolved remote library part(s)"});
        }
    }

    std::sort(loaded.protected_nets.begin(), loaded.protected_nets.end());
    loaded.protected_nets.erase(std::unique(loaded.protected_nets.begin(), loaded.protected_nets.end()),
                                loaded.protected_nets.end());
    sort_canonical_facts(facts);
    return loaded;
}

LoadedCrossFormatBoard load_cross_format_file(const fs::path& path, const CrossFormatLoadOptions& opts) {
    return load_cross_format(path, opts, nullptr);
}

ExpectedTruthManifest parse_expected_truth_json(std::string_view json_text) {
    JsonValue root;
    std::string err;
    if (!StrictJsonParser(json_text).parse(root, err) || root.kind != JsonValue::Kind::Object) {
        throw std::invalid_argument("truth.invalid: " + err);
    }
    const auto& obj = root.obj_val;
    ExpectedTruthManifest m;
    m.schema_version = static_cast<unsigned>(std::llround(obj.at("schema_version").num_val));
    if (m.schema_version != 1) throw std::invalid_argument("truth.version: unsupported schema_version");
    m.design_name = obj.at("design_name").str_val;
    m.license = obj.at("license").str_val;
    m.copper_layer_count = static_cast<int>(std::llround(obj.at("copper_layer_count").num_val));

    auto parse_box = [](const JsonValue& bv) -> Box {
        const auto& a = bv.arr_val;
        Box b;
        b.x0 = a.at(0).num_val;
        b.y0 = a.at(1).num_val;
        b.x1 = a.at(2).num_val;
        b.y1 = a.at(3).num_val;
        return b;
    };
    m.outline_bbox_um = parse_box(obj.at("outline_bbox_um"));
    for (const auto& cb : obj.at("cutout_bboxes_um").arr_val) m.cutout_bboxes_um.push_back(parse_box(cb));

    for (const auto& cv : obj.at("components").arr_val) {
        const auto& co = cv.obj_val;
        CanonicalComponentFact cf;
        cf.ref = co.at("ref").str_val;
        cf.mirrored = co.at("mirrored").bool_val;
        if (auto it = co.find("pos_um"); it != co.end() && it->second.kind == JsonValue::Kind::Array) {
            cf.pos_um = {it->second.arr_val.at(0).num_val, it->second.arr_val.at(1).num_val};
        }
        if (auto it = co.find("operating_power_w"); it != co.end() && it->second.kind == JsonValue::Kind::Number) {
            cf.operating_power_w = it->second.num_val;
        }
        m.components.push_back(std::move(cf));
    }

    for (const auto& pv : obj.at("pads").arr_val) {
        const auto& po = pv.obj_val;
        CanonicalPadFact pf;
        pf.component = po.at("component").str_val;
        pf.pin = po.at("pin").str_val;
        pf.net = po.at("net").str_val;
        pf.pos_um = {po.at("pos_um").arr_val.at(0).num_val, po.at("pos_um").arr_val.at(1).num_val};
        for (const auto& lv : po.at("layers").arr_val) pf.layers.push_back(static_cast<int>(std::llround(lv.num_val)));
        pf.mirrored = po.at("mirrored").bool_val;
        pf.plated = po.at("plated").bool_val;
        if (auto it = po.find("drill_um"); it != po.end() && it->second.kind == JsonValue::Kind::Number)
            pf.drill_um = it->second.num_val;
        m.pads.push_back(std::move(pf));
    }

    for (const auto& nv : obj.at("nets").arr_val) {
        const auto& no = nv.obj_val;
        CanonicalNetFact nf;
        nf.name = no.at("name").str_val;
        for (const auto& pk : no.at("pads").arr_val) nf.pad_keys.push_back(pk.str_val);
        nf.width_um = no.at("width_um").num_val;
        nf.clearance_um = no.at("clearance_um").num_val;
        m.nets.push_back(std::move(nf));
    }

    for (const auto& wv : obj.at("locked_wires").arr_val) {
        const auto& wo = wv.obj_val;
        CanonicalLockedWireFact lw;
        lw.net = wo.at("net").str_val;
        lw.layer = static_cast<int>(std::llround(wo.at("layer").num_val));
        lw.width_um = wo.at("width_um").num_val;
        lw.start_um = {wo.at("start_um").arr_val.at(0).num_val, wo.at("start_um").arr_val.at(1).num_val};
        lw.end_um = {wo.at("end_um").arr_val.at(0).num_val, wo.at("end_um").arr_val.at(1).num_val};
        canonicalize_wire_endpoints(lw.start_um, lw.end_um);
        m.locked_wires.push_back(std::move(lw));
    }

    for (const auto& vv : obj.at("via_spans").arr_val) {
        const auto& vo = vv.obj_val;
        CanonicalViaSpanFact vs;
        vs.net = vo.at("net").str_val;
        vs.pos_um = {vo.at("pos_um").arr_val.at(0).num_val, vo.at("pos_um").arr_val.at(1).num_val};
        vs.layer_from = static_cast<int>(std::llround(vo.at("layer_from").num_val));
        vs.layer_to = static_cast<int>(std::llround(vo.at("layer_to").num_val));
        vs.kind = parse_via_kind(vo.at("kind").str_val);
        vs.diameter_um = vo.at("diameter_um").num_val;
        vs.drill_um = vo.at("drill_um").num_val;
        m.via_spans.push_back(std::move(vs));
    }

    for (const auto& gv : obj.at("pad_gaps").arr_val) {
        const auto& go = gv.obj_val;
        CanonicalGapFact gf;
        gf.pad_a = go.at("pad_a").str_val;
        gf.pad_b = go.at("pad_b").str_val;
        gf.layer = static_cast<int>(std::llround(go.at("layer").num_val));
        gf.gap_um = go.at("gap_um").num_val;
        m.pad_gaps.push_back(std::move(gf));
    }

    for (const auto& [fk, fv] : obj.at("formats").obj_val) {
        const auto& fo = fv.obj_val;
        ExpectedTruthFormatSpec fs_spec;
        fs_spec.format_key = fk;
        fs_spec.revision = fo.at("revision").str_val;
        fs_spec.unit = fo.at("unit").str_val;
        fs_spec.precision_um = fo.at("precision_um").num_val;
        fs_spec.source_y_down = fo.at("source_y_down").bool_val;
        fs_spec.route_allowed = fo.at("route_allowed").bool_val;
        fs_spec.ses_allowed = fo.at("ses_allowed").bool_val;
        if (auto it = fo.find("file_hashes"); it != fo.end() && it->second.kind == JsonValue::Kind::Object) {
            for (const auto& [fn, hv] : it->second.obj_val) fs_spec.file_hashes[fn] = to_lower_ascii(hv.str_val);
        }
        if (auto it = fo.find("source_layer_names"); it != fo.end() && it->second.kind == JsonValue::Kind::Array) {
            for (const auto& lv : it->second.arr_val) fs_spec.source_layer_names.push_back(lv.str_val);
        }
        if (auto it = fo.find("component_source_ids"); it != fo.end() && it->second.kind == JsonValue::Kind::Object) {
            for (const auto& [ref, sv] : it->second.obj_val) fs_spec.component_source_ids[ref] = sv.str_val;
        }
        if (auto it = fo.find("expected_losses"); it != fo.end() && it->second.kind == JsonValue::Kind::Array) {
            for (const auto& lv : it->second.arr_val) fs_spec.expected_loss_categories.push_back(lv.str_val);
        }
        m.formats[fk] = std::move(fs_spec);
    }

    return m;
}

TruthComparisonReport compare_facts_against_truth(const CanonicalBoardFacts& facts, const ExpectedTruthManifest& truth,
                                                  const std::string& format_key_override) {
    TruthComparisonReport rep;
    const std::string fkey = format_key_override.empty() ? facts.format_key : format_key_override;
    rep.format_key = fkey;
    rep.reported_losses = facts.expected_losses;

    const auto fit = truth.formats.find(fkey);
    if (fit == truth.formats.end()) {
        rep.passed = false;
        rep.mismatches.push_back("Format key '" + fkey + "' is not listed in expected_truth.json");
        return rep;
    }
    const ExpectedTruthFormatSpec& fspec = fit->second;
    // Source coordinate resolution tolerance (at least 1.5x source quantization step or 0.05 um).
    const double tol = std::max({0.05, facts.precision_um * 1.5, fspec.precision_um * 1.5});
    rep.tolerance_um = tol;

    std::set<std::string> allowed_losses(fspec.expected_loss_categories.begin(), fspec.expected_loss_categories.end());
    auto loss_expected = [&](const std::string& cat) { return allowed_losses.count(cat) > 0; };

    // 1. Pinned file SHA-256 hashes, revision, unit, precision, Y-axis.
    for (const auto& [fname, expected_sha] : fspec.file_hashes) {
        auto it = facts.file_hashes.find(fname);
        if (it == facts.file_hashes.end()) {
            rep.mismatches.push_back("Missing pinned file hash for '" + fname + "'");
        } else if (to_lower_ascii(it->second) != to_lower_ascii(expected_sha)) {
            rep.mismatches.push_back("SHA-256 mismatch for '" + fname + "': expected " + expected_sha + ", got " +
                                     it->second);
        }
    }
    rep.checked_items.push_back("file_hashes");

    if (facts.revision != fspec.revision) {
        rep.mismatches.push_back("Revision mismatch: expected '" + fspec.revision + "', got '" + facts.revision + "'");
    }
    if (facts.unit != fspec.unit) {
        rep.mismatches.push_back("Unit mismatch: expected '" + fspec.unit + "', got '" + facts.unit + "'");
    }
    if (std::abs(facts.precision_um - fspec.precision_um) > 0.01) {
        rep.mismatches.push_back("Precision mismatch: expected " + fmt_num(fspec.precision_um) + " um, got " +
                                 fmt_num(facts.precision_um) + " um");
    }
    if (facts.source_y_down != fspec.source_y_down) {
        rep.mismatches.push_back("Y-axis orientation mismatch");
    }
    const bool actual_route = facts.operation_allowed.count("route") ? facts.operation_allowed.at("route") : false;
    if (actual_route != fspec.route_allowed) {
        rep.mismatches.push_back("Route eligibility mismatch: expected " +
                                 std::string(fspec.route_allowed ? "true" : "false") + ", got " +
                                 std::string(actual_route ? "true" : "false"));
    }
    if (facts.ses_eligibility.allowed != fspec.ses_allowed) {
        rep.mismatches.push_back("SES eligibility mismatch: expected " +
                                 std::string(fspec.ses_allowed ? "true" : "false") + ", got " +
                                 std::string(facts.ses_eligibility.allowed ? "true" : "false"));
    }
    rep.checked_items.push_back("metadata_and_eligibility");

    // 2. Layers and source-to-canonical layer order.
    if (static_cast<int>(facts.layers.size()) != truth.copper_layer_count) {
        rep.mismatches.push_back("Copper layer count mismatch: expected " + std::to_string(truth.copper_layer_count) +
                                 ", got " + std::to_string(facts.layers.size()));
    } else if (!fspec.source_layer_names.empty()) {
        for (std::size_t i = 0; i < fspec.source_layer_names.size() && i < facts.layers.size(); ++i) {
            if (facts.layers[i].source_name != fspec.source_layer_names[i]) {
                rep.mismatches.push_back("Layer " + std::to_string(i) + " name mismatch: expected '" +
                                         fspec.source_layer_names[i] + "', got '" + facts.layers[i].source_name + "'");
            }
        }
    }
    rep.checked_items.push_back("layers");

    // 3. Board outline and interior cutout.
    if (!near_box(facts.outline_bbox_um, truth.outline_bbox_um, tol)) {
        rep.mismatches.push_back("Board outline bbox mismatch");
    }
    if (facts.cutout_bboxes_um.size() != truth.cutout_bboxes_um.size()) {
        rep.mismatches.push_back("Cutout count mismatch: expected " + std::to_string(truth.cutout_bboxes_um.size()) +
                                 ", got " + std::to_string(facts.cutout_bboxes_um.size()));
    } else {
        for (std::size_t i = 0; i < truth.cutout_bboxes_um.size(); ++i) {
            if (!near_box(facts.cutout_bboxes_um[i], truth.cutout_bboxes_um[i], tol)) {
                rep.mismatches.push_back("Cutout " + std::to_string(i) + " bbox mismatch");
            }
        }
    }
    rep.checked_items.push_back("outline_and_cutouts");

    // 4. Components, mirrored footprint, source-ID mapping, and per-part watts.
    if (!loss_expected("component_ids")) {
        for (const auto& tc : truth.components) {
            auto it = std::find_if(facts.components.begin(), facts.components.end(),
                                   [&](const CanonicalComponentFact& cf) { return cf.ref == tc.ref; });
            if (it == facts.components.end()) {
                rep.mismatches.push_back("Missing component '" + tc.ref + "'");
                continue;
            }
            if (it->mirrored != tc.mirrored) {
                rep.mismatches.push_back("Component '" + tc.ref + "' mirrored flag mismatch");
            }
            if (auto sid = fspec.component_source_ids.find(tc.ref); sid != fspec.component_source_ids.end()) {
                if (it->source_id != sid->second) {
                    rep.mismatches.push_back("Component '" + tc.ref + "' source_id mismatch: expected '" + sid->second +
                                             "', got '" + it->source_id + "'");
                }
            }
            if (!loss_expected("operating_power") && tc.operating_power_w.has_value()) {
                if (!it->operating_power_w.has_value() ||
                    std::abs(*it->operating_power_w - *tc.operating_power_w) > 1e-6) {
                    rep.mismatches.push_back("Component '" + tc.ref + "' operating power mismatch");
                }
            }
        }
        rep.checked_items.push_back("components_and_power");
    }

    // 5. Pads (position, canonical layers, net, mirrored).
    if (!loss_expected("netlist")) {
        if (facts.pads.size() != truth.pads.size()) {
            rep.mismatches.push_back("Pad count mismatch: expected " + std::to_string(truth.pads.size()) + ", got " +
                                     std::to_string(facts.pads.size()));
        }
        for (const auto& tp : truth.pads) {
            auto it = std::find_if(facts.pads.begin(), facts.pads.end(), [&](const CanonicalPadFact& pf) {
                return pf.component == tp.component && pf.pin == tp.pin;
            });
            if (it == facts.pads.end()) {
                rep.mismatches.push_back("Missing pad " + tp.component + "-" + tp.pin);
                continue;
            }
            if (it->net != tp.net) {
                rep.mismatches.push_back("Pad " + tp.component + "-" + tp.pin + " net mismatch: expected '" + tp.net +
                                         "', got '" + it->net + "'");
            }
            if (!near_pt(it->pos_um, tp.pos_um, tol)) {
                rep.mismatches.push_back("Pad " + tp.component + "-" + tp.pin + " position mismatch");
            }
            if (it->layers != tp.layers) {
                rep.mismatches.push_back("Pad " + tp.component + "-" + tp.pin + " canonical copper layers mismatch");
            }
            if (it->mirrored != tp.mirrored) {
                rep.mismatches.push_back("Pad " + tp.component + "-" + tp.pin + " mirrored flag mismatch");
            }
        }
        rep.checked_items.push_back("pads");
    }

    // 6. Nets and effective rules.
    if (!loss_expected("netlist") && !loss_expected("rules")) {
        if (facts.nets.size() != truth.nets.size()) {
            rep.mismatches.push_back("Net count mismatch: expected " + std::to_string(truth.nets.size()) + ", got " +
                                     std::to_string(facts.nets.size()));
        }
        for (const auto& tn : truth.nets) {
            auto it = std::find_if(facts.nets.begin(), facts.nets.end(),
                                   [&](const CanonicalNetFact& nf) { return nf.name == tn.name; });
            if (it == facts.nets.end()) {
                rep.mismatches.push_back("Missing net '" + tn.name + "'");
                continue;
            }
            std::vector<std::string> exp_pads = tn.pad_keys;
            std::sort(exp_pads.begin(), exp_pads.end());
            if (it->pad_keys != exp_pads) {
                rep.mismatches.push_back("Net '" + tn.name + "' pad group mismatch");
            }
            if (!near_val(it->width_um, tn.width_um, tol)) {
                rep.mismatches.push_back("Net '" + tn.name + "' width mismatch: expected " + fmt_num(tn.width_um) +
                                         ", got " + fmt_num(it->width_um));
            }
            if (!near_val(it->clearance_um, tn.clearance_um, tol)) {
                rep.mismatches.push_back("Net '" + tn.name + "' clearance mismatch: expected " +
                                         fmt_num(tn.clearance_um) + ", got " + fmt_num(it->clearance_um));
            }
        }
        rep.checked_items.push_back("nets_and_rules");
    }

    // 7. Locked pre-routed copper and via transitions.
    if (!loss_expected("locks")) {
        if (facts.locked_wires.size() != truth.locked_wires.size()) {
            rep.mismatches.push_back("Locked wire count mismatch: expected " +
                                     std::to_string(truth.locked_wires.size()) + ", got " +
                                     std::to_string(facts.locked_wires.size()));
        } else {
            for (const auto& tw : truth.locked_wires) {
                const bool found = std::any_of(facts.locked_wires.begin(), facts.locked_wires.end(),
                                               [&](const CanonicalLockedWireFact& fw) {
                                                   return fw.net == tw.net && fw.layer == tw.layer &&
                                                          near_val(fw.width_um, tw.width_um, tol) &&
                                                          near_pt(fw.start_um, tw.start_um, tol) &&
                                                          near_pt(fw.end_um, tw.end_um, tol);
                                               });
                if (!found) rep.mismatches.push_back("Missing expected locked wire on net '" + tw.net + "'");
            }
        }
        if (facts.via_spans.size() != truth.via_spans.size()) {
            rep.mismatches.push_back("Via span count mismatch: expected " + std::to_string(truth.via_spans.size()) +
                                     ", got " + std::to_string(facts.via_spans.size()));
        } else {
            for (const auto& tv : truth.via_spans) {
                const bool found = std::any_of(facts.via_spans.begin(), facts.via_spans.end(),
                                               [&](const CanonicalViaSpanFact& fv) {
                                                   return fv.net == tv.net && fv.layer_from == tv.layer_from &&
                                                          fv.layer_to == tv.layer_to && fv.kind == tv.kind &&
                                                          near_pt(fv.pos_um, tv.pos_um, tol) &&
                                                          near_val(fv.diameter_um, tv.diameter_um, tol) &&
                                                          near_val(fv.drill_um, tv.drill_um, tol);
                                               });
                if (!found) rep.mismatches.push_back("Missing expected via span on net '" + tv.net + "'");
            }
        }
        rep.checked_items.push_back("locked_copper_and_via_spans");
    }

    // 8. Pad-pair copper gaps at source resolution.
    if (!loss_expected("netlist")) {
        for (const auto& tg : truth.pad_gaps) {
            auto it = std::find_if(facts.pad_gaps.begin(), facts.pad_gaps.end(), [&](const CanonicalGapFact& gf) {
                return gf.layer == tg.layer &&
                       ((gf.pad_a == tg.pad_a && gf.pad_b == tg.pad_b) ||
                        (gf.pad_a == tg.pad_b && gf.pad_b == tg.pad_a));
            });
            if (it == facts.pad_gaps.end()) {
                rep.mismatches.push_back("Missing pad gap " + tg.pad_a + " <-> " + tg.pad_b + " on layer " +
                                         std::to_string(tg.layer));
                continue;
            }
            if (!near_val(it->gap_um, tg.gap_um, tol)) {
                rep.mismatches.push_back("Pad gap mismatch " + tg.pad_a + " <-> " + tg.pad_b + " on layer " +
                                         std::to_string(tg.layer) + ": expected " + fmt_num(tg.gap_um) + " um, got " +
                                         fmt_num(it->gap_um) + " um");
            }
        }
        rep.checked_items.push_back("pad_gaps");
    }

    // 9. Verify declared expected losses match reported losses.
    std::set<std::string> actual_losses;
    for (const auto& l : facts.expected_losses) actual_losses.insert(l.category);
    for (const auto& exp_cat : allowed_losses) {
        if (!actual_losses.count(exp_cat)) {
            rep.mismatches.push_back("Expected loss category '" + exp_cat + "' was not reported");
        }
    }
    rep.checked_items.push_back("expected_losses");

    rep.passed = rep.mismatches.empty();
    return rep;
}

CrossFormatRunReport run_cross_format_pipeline(const fs::path& path, const CrossFormatLoadOptions& opts,
                                               const RouterOptions& route_opt) {
    std::optional<DruRuleEngine> engine;
    LoadedCrossFormatBoard loaded = load_cross_format(path, opts, &engine);
    CrossFormatRunReport rep;
    rep.facts = loaded.facts;

    if (!opts.expected_truth_path.empty()) {
        const std::string truth_text = read_binary_file(fs::path(opts.expected_truth_path));
        const ExpectedTruthManifest truth = parse_expected_truth_json(truth_text);
        rep.truth_comparison = compare_facts_against_truth(rep.facts, truth);
    }

    const bool can_route = rep.facts.operation_allowed.count("route") && rep.facts.operation_allowed.at("route");
    if (!can_route) {
        rep.routed = false;
        rep.ses_roundtrip.attempted = false;
        rep.ses_roundtrip.passed = false;
        rep.ses_roundtrip.refusal_code = rep.facts.ses_eligibility.refusal_code;
        rep.ses_roundtrip.reason = rep.facts.ses_eligibility.reason;
        return rep;
    }

    RouterOptions eff_opt = route_opt;
    if (engine) eff_opt.dru_engine = &*engine;
    for (const auto& pn : loaded.protected_nets) {
        if (std::find(eff_opt.protected_nets.begin(), eff_opt.protected_nets.end(), pn) ==
            eff_opt.protected_nets.end()) {
            eff_opt.protected_nets.push_back(pn);
        }
    }

    const RouteResult res = route_board(loaded.board, eff_opt);
    rep.routed = true;
    rep.connections = res.connections;
    rep.connections_routed = res.connections_routed;
    rep.nets_to_route = res.nets_to_route;
    rep.nets_complete = res.nets_complete;
    rep.vias = res.audit.vias;
    rep.track_mm = res.audit.track_mm;
    rep.expansions = res.expansions;
    rep.searches = res.searches;
    rep.stopped_early = res.stopped_early;
    rep.route_sha256 = hash_route_result(loaded.board, res);

    // Verify all locked/fixed copper was preserved.
    bool kept_all = true;
    for (bool rm : res.fixed_wire_removed) {
        if (rm) kept_all = false;
    }
    for (bool rm : res.fixed_via_removed) {
        if (rm) kept_all = false;
    }
    rep.preserved_copper_ok = kept_all;

    // Verify exact clearances with zero margin relaxation.
    RouterOptions verify_opt = eff_opt;
    verify_opt.clearance_margin_um = 0.0;
    verify_opt.routed_margin_um = 0.0;
    const auto viols = verify_routes(loaded.board, res, verify_opt);
    rep.verify_violations = static_cast<int>(viols.size());
    for (const auto& v : viols) rep.rule_violations.push_back(v.what);

    // Verify exact pad-group copper connectivity for every multi-pad net.
    rep.all_nets_connected = true;
    for (std::size_t ni = 0; ni < loaded.board.nets.size(); ++ni) {
        if (loaded.board.nets[ni].pads.size() < 2) continue;
        if (!check_copper_connected(loaded.board, res, static_cast<int>(ni), true)) {
            rep.all_nets_connected = false;
            rep.disconnected_nets.push_back(loaded.board.nets[ni].name);
        }
    }

    // Re-evaluate SES eligibility with actual routed vias, then write and re-read if lossless.
    rep.facts.ses_eligibility = check_ses_eligibility(loaded.board, &res);
    if (rep.facts.ses_eligibility.allowed) {
        const std::string stem = path.stem().string();
        rep.ses_text = write_ses_checked(loaded.board, res, stem + ".ses", stem + ".dsn");
        rep.ses_roundtrip = verify_ses_roundtrip(loaded.board, res, rep.ses_text, verify_opt);
    } else {
        rep.ses_roundtrip.attempted = false;
        rep.ses_roundtrip.passed = false;
        rep.ses_roundtrip.refusal_code = rep.facts.ses_eligibility.refusal_code;
        rep.ses_roundtrip.reason = rep.facts.ses_eligibility.reason;
    }

    return rep;
}

std::string format_cross_format_report_json(const CrossFormatRunReport& rep) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    const auto& f = rep.facts;
    os << "{\n";
    os << "  \"schema_version\": 1,\n";
    os << "  \"format\": " << json_escape(board_format_name(f.format)) << ",\n";
    os << "  \"format_key\": " << json_escape(f.format_key) << ",\n";
    os << "  \"source\": " << json_escape(f.source_path) << ",\n";
    os << "  \"revision\": " << json_escape(f.revision) << ",\n";
    os << "  \"unit\": " << json_escape(f.unit) << ",\n";
    os << "  \"precision_um\": " << fmt_num(f.precision_um) << ",\n";
    os << "  \"source_y_down\": " << (f.source_y_down ? "true" : "false") << ",\n";

    os << "  \"file_hashes\": {";
    bool first = true;
    for (const auto& [k, v] : f.file_hashes) {
        os << (first ? "" : ", ") << json_escape(k) << ": " << json_escape(v);
        first = false;
    }
    os << "},\n";

    os << "  \"operation_allowed\": {";
    first = true;
    for (const auto& [k, v] : f.operation_allowed) {
        os << (first ? "" : ", ") << json_escape(k) << ": " << (v ? "true" : "false");
        first = false;
    }
    os << "},\n";

    os << "  \"route_refusals\": [";
    for (std::size_t i = 0; i < f.route_refusals.size(); ++i) {
        const auto& r = f.route_refusals[i];
        os << (i ? ", " : "") << "{\"code\": " << json_escape(refusal_code(r.fact))
           << ", \"object\": " << json_escape(r.object) << ", \"message\": " << json_escape(r.message) << "}";
    }
    os << "],\n";

    os << "  \"ses_eligibility\": {\"allowed\": " << (f.ses_eligibility.allowed ? "true" : "false")
       << ", \"refusal_code\": " << json_escape(f.ses_eligibility.refusal_code)
       << ", \"reason\": " << json_escape(f.ses_eligibility.reason) << "},\n";

    os << "  \"expected_losses\": [";
    for (std::size_t i = 0; i < f.expected_losses.size(); ++i) {
        os << (i ? ", " : "") << "{\"category\": " << json_escape(f.expected_losses[i].category)
           << ", \"reason\": " << json_escape(f.expected_losses[i].reason) << "}";
    }
    os << "],\n";

    os << "  \"counts\": {\"layers\": " << f.layers.size() << ", \"components\": " << f.components.size()
       << ", \"pads\": " << f.pads.size() << ", \"nets\": " << f.nets.size()
       << ", \"cutouts\": " << f.cutout_bboxes_um.size() << ", \"locked_wires\": " << f.locked_wires.size()
       << ", \"via_spans\": " << f.via_spans.size() << "},\n";

    os << "  \"components\": [";
    for (std::size_t i = 0; i < f.components.size(); ++i) {
        const auto& c = f.components[i];
        os << (i ? ", " : "") << "{\"ref\": " << json_escape(c.ref) << ", \"source_id\": " << json_escape(c.source_id)
           << ", \"mirrored\": " << (c.mirrored ? "true" : "false") << ", \"operating_power_w\": ";
        if (c.operating_power_w) os << fmt_num(*c.operating_power_w);
        else os << "null";
        os << ", \"power_source\": " << json_escape(c.power_source) << "}";
    }
    os << "],\n";

    os << "  \"via_spans\": [";
    for (std::size_t i = 0; i < f.via_spans.size(); ++i) {
        const auto& v = f.via_spans[i];
        os << (i ? ", " : "") << "{\"net\": " << json_escape(v.net) << ", \"from\": " << v.layer_from
           << ", \"to\": " << v.layer_to << ", \"kind\": " << json_escape(via_kind_str(v.kind))
           << ", \"diameter_um\": " << fmt_num(v.diameter_um) << ", \"drill_um\": " << fmt_num(v.drill_um) << "}";
    }
    os << "],\n";

    os << "  \"routing\": {\"routed\": " << (rep.routed ? "true" : "false")
       << ", \"connections\": " << rep.connections << ", \"connections_routed\": " << rep.connections_routed
       << ", \"nets_to_route\": " << rep.nets_to_route << ", \"nets_complete\": " << rep.nets_complete
       << ", \"vias\": " << rep.vias << ", \"track_mm\": " << fmt_num(rep.track_mm)
       << ", \"expansions\": " << rep.expansions << ", \"searches\": " << rep.searches
       << ", \"stopped_early\": " << (rep.stopped_early ? "true" : "false")
       << ", \"verify_violations\": " << rep.verify_violations
       << ", \"preserved_copper_ok\": " << (rep.preserved_copper_ok ? "true" : "false")
       << ", \"all_nets_connected\": " << (rep.all_nets_connected ? "true" : "false")
       << ", \"route_sha256\": " << json_escape(rep.route_sha256) << "},\n";

    os << "  \"ses_roundtrip\": {\"attempted\": " << (rep.ses_roundtrip.attempted ? "true" : "false")
       << ", \"passed\": " << (rep.ses_roundtrip.passed ? "true" : "false")
       << ", \"refusal_code\": " << json_escape(rep.ses_roundtrip.refusal_code)
       << ", \"reason\": " << json_escape(rep.ses_roundtrip.reason)
       << ", \"ses_sha256\": " << json_escape(rep.ses_roundtrip.ses_sha256)
       << ", \"wires_written\": " << rep.ses_roundtrip.wires_written
       << ", \"vias_written\": " << rep.ses_roundtrip.vias_written
       << ", \"wires_reloaded\": " << rep.ses_roundtrip.wires_reloaded
       << ", \"vias_reloaded\": " << rep.ses_roundtrip.vias_reloaded
       << ", \"nets_matched\": " << rep.ses_roundtrip.nets_matched
       << ", \"layers_matched\": " << rep.ses_roundtrip.layers_matched
       << ", \"verify_violations\": " << rep.ses_roundtrip.verify_violations
       << ", \"all_routed_nets_connected\": " << (rep.ses_roundtrip.all_routed_nets_connected ? "true" : "false")
       << ", \"mismatches\": [";
    for (std::size_t i = 0; i < rep.ses_roundtrip.mismatches.size(); ++i)
        os << (i ? ", " : "") << json_escape(rep.ses_roundtrip.mismatches[i]);
    os << "]}";

    if (rep.truth_comparison) {
        const auto& tc = *rep.truth_comparison;
        os << ",\n  \"truth_comparison\": {\"format_key\": " << json_escape(tc.format_key)
           << ", \"tolerance_um\": " << fmt_num(tc.tolerance_um)
           << ", \"passed\": " << (tc.passed ? "true" : "false") << ", \"mismatches\": [";
        for (std::size_t i = 0; i < tc.mismatches.size(); ++i) os << (i ? ", " : "") << json_escape(tc.mismatches[i]);
        os << "]}";
    }
    os << "\n}\n";
    return os.str();
}

namespace {

constexpr double kFreeAnglePi = 3.14159265358979323846;

double deg_to_rad(double deg) { return deg * (kFreeAnglePi / 180.0); }

std::int64_t um_to_pm(double um) { return static_cast<std::int64_t>(std::llround(um * 1e6)); }

bool exact_seg_pair_clear(Vec2 a, Vec2 b, double wa, Vec2 c, Vec2 d, double wb, double min_clr_um) {
    const exact::Point pa{um_to_pm(a.x), um_to_pm(a.y)}, pb{um_to_pm(b.x), um_to_pm(b.y)};
    const exact::Point pc{um_to_pm(c.x), um_to_pm(c.y)}, pd{um_to_pm(d.x), um_to_pm(d.y)};
    if (exact::crossing(pa, pb, pc, pd) != exact::Crossing::Apart) return false;
    const std::int64_t r_pm = um_to_pm(0.5 * (wa + wb) + min_clr_um);
    if (r_pm <= 0) return true;
    if (exact::contact(pa, pb, pc, r_pm) == exact::Contact::Inside) return false;
    if (exact::contact(pa, pb, pd, r_pm) == exact::Contact::Inside) return false;
    if (exact::contact(pc, pd, pa, r_pm) == exact::Contact::Inside) return false;
    if (exact::contact(pc, pd, pb, r_pm) == exact::Contact::Inside) return false;
    return true;
}

double segment_endpoint_error(Vec2 src_a, Vec2 src_b, Vec2 out_a, Vec2 out_b) {
    const double fwd = std::max(norm(out_a - src_a), norm(out_b - src_b));
    const double rev = std::max(norm(out_a - src_b), norm(out_b - src_a));
    return std::min(fwd, rev);
}

double exact_arc_to_seg_gap(const KiCadArc& arc, Vec2 a, Vec2 b, double width_um) {
    std::vector<double> crossings;
    return std::max(0.0, arc.edge_intersections(a, b, crossings) - 0.5 * (arc.width_um + width_um));
}

KiCadArc to_kicad_arc(const FreeAngleArc& a) {
    KiCadArc ka;
    ka.net_name = a.net;
    ka.layer = a.layer;
    ka.start_um = a.start_um;
    ka.mid_um = a.mid_um;
    ka.end_um = a.end_um;
    ka.width_um = a.width_um;
    return ka;
}

// Compute the center, radius, and signed sweep of a 3-point circular arc.
bool solve_arc_circle(Vec2 p0, Vec2 pm, Vec2 p1, Vec2& center, double& radius, double& sweep) {
    const Vec2 a = pm - p0;
    const Vec2 b = p1 - p0;
    const double d = 2.0 * cross(a, b);
    if (std::abs(d) <= 1e-12) return false;
    const Vec2 off{(dot(a, a) * b.y - dot(b, b) * a.y) / d, (dot(b, b) * a.x - dot(a, a) * b.x) / d};
    center = p0 + off;
    radius = norm(off);
    sweep = 2.0 * std::atan2(cross(a, b), dot(a, b - a));
    return std::isfinite(radius) && radius > 0.0 && std::isfinite(sweep);
}

double polyline_to_arc_max_error(const KiCadArc& src_arc, const std::vector<Vec2>& poly) {
    if (poly.size() < 2) return 0.0;
    double err = 0.0;
    // 1. Distance from every sample along the true arc centerline to the polyline.
    constexpr int kSamples = 256;
    for (int s = 0; s <= kSamples; ++s) {
        const Vec2 p = src_arc.point_at(static_cast<double>(s) / static_cast<double>(kSamples));
        double d = 1e300;
        for (std::size_t k = 0; k + 1 < poly.size(); ++k) d = std::min(d, dist_point_segment(p, poly[k], poly[k + 1]));
        err = std::max(err, d);
    }
    // 2. Distance from every chord endpoint and chord midpoint to the true arc centerline.
    for (std::size_t k = 0; k < poly.size(); ++k) {
        err = std::max(err, src_arc.distance_um(poly[k]));
        if (k + 1 < poly.size()) {
            err = std::max(err, src_arc.distance_um((poly[k] + poly[k + 1]) * 0.5));
        }
    }
    return err;
}

std::string build_free_angle_gerber_text(const FreeAngleFixture& fixture, int dec_digits) {
    const double scale = std::pow(10.0, static_cast<double>(dec_digits)) / 1000.0;  // um -> Gerber integer
    auto fmt_coord = [&](double um) -> long long { return std::llround(um * scale); };
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << "%TF.FileFunction,Copper,L1,Top*%\n";
    os << "%TF.FilePolarity,Positive*%\n";
    os << "%FSLAX4" << dec_digits << "Y4" << dec_digits << "*%\n";
    os << "%MOMM*%\n";
    os << "%LPD*%\n";
    os << "G01*\n";
    os << "%ADD10C," << std::fixed << std::setprecision(6) << (200.0 / 1000.0) << "*%\n";
    os << "D10*\n";

    // KiCad exports Gerber in Y-up (y_gerber = -y_kicad).
    auto write_seg = [&](const FreeAngleSegment& s) {
        os << "%TO.N," << s.net << "*%\n";
        os << "G01*\n";
        os << "X" << fmt_coord(s.start_um.x) << "Y" << fmt_coord(-s.start_um.y) << "D02*\n";
        os << "X" << fmt_coord(s.end_um.x) << "Y" << fmt_coord(-s.end_um.y) << "D01*\n";
    };
    for (const auto& s : fixture.segments) write_seg(s);
    for (const auto& s : fixture.neighbor_segments) write_seg(s);
    for (const auto& a : fixture.arcs) {
        // Convert to Y-up for Gerber G02/G03 center offset (I, J).
        const Vec2 p0{a.start_um.x, -a.start_um.y};
        const Vec2 pm{a.mid_um.x, -a.mid_um.y};
        const Vec2 p1{a.end_um.x, -a.end_um.y};
        Vec2 center{};
        double radius = 0.0, sweep = 0.0;
        if (!solve_arc_circle(p0, pm, p1, center, radius, sweep)) continue;
        const long long sx = fmt_coord(p0.x), sy = fmt_coord(p0.y);
        const long long ex = fmt_coord(p1.x), ey = fmt_coord(p1.y);
        const long long cx = fmt_coord(center.x), cy = fmt_coord(center.y);
        const long long iv = cx - sx, jv = cy - sy;
        os << "%TO.N," << a.net << "*%\n";
        os << "X" << sx << "Y" << sy << "D02*\n";
        os << "G75*\n";
        os << (sweep >= 0.0 ? "G03*\n" : "G02*\n");
        os << "X" << ex << "Y" << ey << "I" << iv << "J" << jv << "D01*\n";
        os << "G01*\n";
    }
    os << "%TD*%\nM02*\n";
    return os.str();
}

}  // namespace

FreeAngleFixture make_free_angle_format_fixture(double clearance_margin_um) {
    FreeAngleFixture fix;
    fix.width_um = 40000.0;
    fix.height_um = 30000.0;
    fix.min_clearance_um = 150.0;

    // 10 distinct non-45° free angles spanning all four quadrants.
    static constexpr double kAnglesDeg[10] = {7.0, 13.5, 22.5, 31.7, 58.3, 71.2, 103.6, 127.4, 153.8, 168.1};
    constexpr double kTrackWidth = 200.0;
    constexpr double kSegLen = 2600.0;
    const double center_sep = kTrackWidth + fix.min_clearance_um + clearance_margin_um;

    for (int i = 0; i < 10; ++i) {
        const int col = i % 5;
        const int row = i / 5;
        const double ang = deg_to_rad(kAnglesDeg[i]);
        const Vec2 dir{std::cos(ang), std::sin(ang)};
        const Vec2 normal{-dir.y, dir.x};
        const Vec2 a{4000.137 + static_cast<double>(col) * 7000.0 + static_cast<double>(i) * 0.013,
                     5000.273 + static_cast<double>(row) * 8000.0 + static_cast<double>(i) * 0.019};
        const Vec2 b = a + dir * kSegLen;

        FreeAngleSegment seg;
        seg.net = "FA_" + std::to_string(i);
        seg.layer = "F.Cu";
        seg.start_um = a;
        seg.end_um = b;
        seg.width_um = kTrackWidth;
        fix.segments.push_back(seg);

        // Parallel close-clearance foreign-net neighbor at exact perpendicular gap.
        FreeAngleSegment nbr;
        nbr.net = "FA_NBR_" + std::to_string(i);
        nbr.layer = "F.Cu";
        nbr.start_um = a + dir * (0.15 * kSegLen) + normal * center_sep;
        nbr.end_um = a + dir * (0.85 * kSegLen) + normal * center_sep;
        nbr.width_um = kTrackWidth;
        fix.neighbor_segments.push_back(nbr);
    }

    // 3 distinct circular arcs covering tight fillet, medium curve, and large-radius shallow sweep.
    struct ArcDef {
        Vec2 center;
        double radius;
        double start_deg;
        double sweep_deg;
    };
    static constexpr ArcDef kArcs[3] = {
        {{7000.123, 22500.456}, 800.0, 15.0, 67.3},
        {{18000.345, 22500.678}, 2500.0, 28.5, 113.7},
        {{31500.789, 15500.234}, 12000.0, 75.3, 29.4},
    };
    for (int i = 0; i < 3; ++i) {
        const auto& def = kArcs[i];
        const double a0 = deg_to_rad(def.start_deg);
        const double sw = deg_to_rad(def.sweep_deg);
        const double am = a0 + 0.5 * sw;
        const double a1 = a0 + sw;

        FreeAngleArc arc;
        arc.net = "ARC_" + std::to_string(i);
        arc.layer = "F.Cu";
        arc.start_um = {def.center.x + def.radius * std::cos(a0), def.center.y + def.radius * std::sin(a0)};
        arc.mid_um = {def.center.x + def.radius * std::cos(am), def.center.y + def.radius * std::sin(am)};
        arc.end_um = {def.center.x + def.radius * std::cos(a1), def.center.y + def.radius * std::sin(a1)};
        arc.width_um = kTrackWidth;
        fix.arcs.push_back(arc);

        // Place a radially inward neighbor on the concave side at the midpoint of the middle chord
        // so arc chording (which bows inward) directly impacts the exact clearance.
        const int n_chords = arc_chord_count(def.radius, sw, kArcChordErrorUm, 2);
        const double chord_mid_frac = (static_cast<double>(n_chords / 2) + 0.5) / static_cast<double>(n_chords);
        const double a_probe = a0 + sw * chord_mid_frac;
        const Vec2 u{std::cos(a_probe), std::sin(a_probe)};
        const double r_near = def.radius - center_sep;
        const double r_far = r_near - 200.0;

        FreeAngleSegment nbr;
        nbr.net = "ARC_NBR_" + std::to_string(i);
        nbr.layer = "F.Cu";
        nbr.start_um = def.center + u * r_near;
        nbr.end_um = def.center + u * r_far;
        nbr.width_um = kTrackWidth;
        fix.neighbor_segments.push_back(nbr);
    }

    return fix;
}

FormatGeometryReport check_free_angle_ses(const FreeAngleFixture& fixture, const std::string& resolution_unit,
                                          double resolution_value) {
    FormatGeometryReport rep;
    const double um_per_unit = unit_to_um(resolution_unit);
    const double upu = (um_per_unit > 0.0 && resolution_value > 0.0) ? (resolution_value / um_per_unit) : 10.0;
    rep.format_name = "Specctra SES (" + resolution_unit + " " + fmt_num(resolution_value) + ")";
    rep.coordinate_step_um = 1.0 / upu;
    rep.preserves_native_arcs = false;

    Board b;
    b.name = "free_angle.dsn";
    b.resolution_unit = resolution_unit;
    b.resolution_value = resolution_value;
    b.default_width = 200.0;
    b.default_clearance = fixture.min_clearance_um;
    b.layers = {{"F.Cu", false}, {"B.Cu", false}};
    b.boundaries = {{{0.0, 0.0}, {fixture.width_um, 0.0}, {fixture.width_um, -fixture.height_um}, {0.0, -fixture.height_um}}};

    std::map<std::string, int> net_map;
    auto ensure_net = [&](const std::string& name) -> int {
        auto it = net_map.find(name);
        if (it != net_map.end()) return it->second;
        const int idx = static_cast<int>(b.nets.size());
        Net n;
        n.name = name;
        n.width = 200.0;
        n.clearance = fixture.min_clearance_um;
        b.nets.push_back(std::move(n));
        net_map.emplace(name, idx);
        return idx;
    };

    RouteResult route;
    auto add_seg_to_route = [&](const FreeAngleSegment& s) {
        const int ni = ensure_net(s.net);
        if (route.nets.size() <= static_cast<std::size_t>(ni)) route.nets.resize(static_cast<std::size_t>(ni) + 1);
        const int li = std::max(0, b.layer_index(s.layer));
        // DSN/SES uses Y-up (y_dsn = -y_kicad).
        route.nets[static_cast<std::size_t>(ni)].wires.push_back(
            {li, s.width_um, {{s.start_um.x, -s.start_um.y}, {s.end_um.x, -s.end_um.y}}});
    };
    for (const auto& s : fixture.segments) add_seg_to_route(s);
    for (const auto& s : fixture.neighbor_segments) add_seg_to_route(s);

    std::vector<SesArc> ses_arcs;
    for (const auto& a : fixture.arcs) {
        const int ni = ensure_net(a.net);
        if (route.nets.size() <= static_cast<std::size_t>(ni)) route.nets.resize(static_cast<std::size_t>(ni) + 1);
        const int li = std::max(0, b.layer_index(a.layer));
        ses_arcs.push_back({ni, li, a.width_um, {a.start_um.x, -a.start_um.y}, {a.mid_um.x, -a.mid_um.y},
                            {a.end_um.x, -a.end_um.y}});
    }

    // Attempt checked write via write_ses_with_arcs (must refuse if rounding or arc chording breaks clearance).
    std::string ses_text;
    try {
        std::ostringstream os;
        write_ses_with_arcs(os, b, route, ses_arcs, "free_angle.ses", "free_angle.dsn");
        ses_text = os.str();
    } catch (const std::invalid_argument& e) {
        rep.writer_refused = true;
        rep.breaks_clearance = true;
        rep.refusal_code = ses_refusal_code_name(SesRefusal::ClearanceBroken);
        rep.refusal_reason = e.what();
    }

    // Read back either the written SES or a measurement-only serialization (with default_clearance=0)
    // so the report always quantifies the exact geometric and clearance errors of the format.
    if (ses_text.empty()) {
        Board meas_b = b;
        meas_b.default_clearance = 0.0;
        for (auto& n : meas_b.nets) n.clearance = 0.0;
        std::ostringstream os;
        write_ses_with_arcs(os, meas_b, route, ses_arcs, "free_angle.ses", "free_angle.dsn");
        ses_text = os.str();
    }

    const SesData parsed = read_ses(ses_text);
    std::map<std::string, const SesWire*> wire_by_net;
    for (const auto& w : parsed.wires) wire_by_net[w.net] = &w;

    // Convert parsed SES Y-up back to KiCad Y-down for direct comparison with fixture.
    auto from_ses_pt = [](Vec2 p) -> Vec2 { return {p.x, -p.y}; };

    for (std::size_t i = 0; i < fixture.segments.size(); ++i) {
        const auto& src = fixture.segments[i];
        const auto it = wire_by_net.find(src.net);
        if (it == wire_by_net.end() || it->second->pts.size() < 2) continue;
        const Vec2 oa = from_ses_pt(it->second->pts.front());
        const Vec2 ob = from_ses_pt(it->second->pts.back());
        rep.max_endpoint_error_um = std::max(rep.max_endpoint_error_um,
                                             segment_endpoint_error(src.start_um, src.end_um, oa, ob));

        const std::string nbr_net = "FA_NBR_" + std::to_string(i);
        const auto nit = wire_by_net.find(nbr_net);
        if (i < fixture.neighbor_segments.size() && nit != wire_by_net.end() && nit->second->pts.size() >= 2) {
            const auto& nbr = fixture.neighbor_segments[i];
            const Vec2 na = from_ses_pt(nit->second->pts.front());
            const Vec2 nb = from_ses_pt(nit->second->pts.back());
            rep.max_endpoint_error_um = std::max(rep.max_endpoint_error_um,
                                                 segment_endpoint_error(nbr.start_um, nbr.end_um, na, nb));
            const double src_gap = dist_shape_shape(Shape::capsule(src.start_um, src.end_um, src.width_um * 0.5),
                                                    Shape::capsule(nbr.start_um, nbr.end_um, nbr.width_um * 0.5));
            const double out_gap = dist_shape_shape(Shape::capsule(oa, ob, it->second->width_um * 0.5),
                                                    Shape::capsule(na, nb, nit->second->width_um * 0.5));
            rep.max_clearance_delta_um = std::max(rep.max_clearance_delta_um, std::max(0.0, src_gap - out_gap));
            if (exact_seg_pair_clear(src.start_um, src.end_um, src.width_um, nbr.start_um, nbr.end_um, nbr.width_um,
                                     fixture.min_clearance_um) &&
                !exact_seg_pair_clear(oa, ob, it->second->width_um, na, nb, nit->second->width_um,
                                      fixture.min_clearance_um)) {
                rep.breaks_clearance = true;
            }
        }
    }

    for (std::size_t i = 0; i < fixture.arcs.size(); ++i) {
        const auto& src = fixture.arcs[i];
        const KiCadArc ka = to_kicad_arc(src);
        const auto it = wire_by_net.find(src.net);
        if (it == wire_by_net.end() || it->second->pts.size() < 2) continue;
        std::vector<Vec2> poly;
        poly.reserve(it->second->pts.size());
        for (const Vec2& p : it->second->pts) poly.push_back(from_ses_pt(p));
        rep.max_endpoint_error_um = std::max(rep.max_endpoint_error_um,
                                             segment_endpoint_error(src.start_um, src.end_um, poly.front(), poly.back()));
        rep.max_arc_error_um = std::max(rep.max_arc_error_um, polyline_to_arc_max_error(ka, poly));

        const std::size_t nbr_idx = fixture.segments.size() + i;
        const std::string nbr_net = "ARC_NBR_" + std::to_string(i);
        const auto nit = wire_by_net.find(nbr_net);
        if (nbr_idx < fixture.neighbor_segments.size() && nit != wire_by_net.end() && nit->second->pts.size() >= 2) {
            const auto& nbr = fixture.neighbor_segments[nbr_idx];
            const Vec2 na = from_ses_pt(nit->second->pts.front());
            const Vec2 nb = from_ses_pt(nit->second->pts.back());
            const double src_gap = exact_arc_to_seg_gap(ka, nbr.start_um, nbr.end_um, nbr.width_um);
            double out_gap = 1e300;
            bool out_clear = true;
            for (std::size_t k = 0; k + 1 < poly.size(); ++k) {
                const double g = dist_shape_shape(Shape::capsule(poly[k], poly[k + 1], it->second->width_um * 0.5),
                                                  Shape::capsule(na, nb, nit->second->width_um * 0.5));
                out_gap = std::min(out_gap, g);
                if (!exact_seg_pair_clear(poly[k], poly[k + 1], it->second->width_um, na, nb, nit->second->width_um,
                                          fixture.min_clearance_um)) {
                    out_clear = false;
                }
            }
            rep.max_clearance_delta_um = std::max(rep.max_clearance_delta_um, std::max(0.0, src_gap - out_gap));
            if (src_gap >= fixture.min_clearance_um - 1e-9 && !out_clear) rep.breaks_clearance = true;
        }
    }

    rep.max_geometry_error_um = std::max(rep.max_endpoint_error_um, rep.max_arc_error_um);
    rep.exceeds_1um = (rep.max_geometry_error_um > 1.0 || rep.max_clearance_delta_um > 1.0);
    return rep;
}

FormatGeometryReport check_free_angle_kicad_pcb(const FreeAngleFixture& fixture) {
    FormatGeometryReport rep;
    rep.format_name = "KiCad PCB (.kicad_pcb, 1 nm)";
    rep.coordinate_step_um = 0.001;
    rep.preserves_native_arcs = true;

    std::ostringstream base;
    base << "(kicad_pcb\n"
         << "\t(version 20241229)\n"
         << "\t(generator \"pcbnew\")\n"
         << "\t(layers\n"
         << "\t\t(0 \"F.Cu\" signal)\n"
         << "\t\t(2 \"B.Cu\" signal)\n"
         << "\t\t(25 \"Edge.Cuts\" user)\n"
         << "\t)\n"
         << "\t(net 0 \"\")\n";
    int next_id = 1;
    std::map<std::string, int> net_ids;
    auto add_net_decl = [&](const std::string& name) {
        if (net_ids.emplace(name, next_id).second) {
            base << "\t(net " << next_id << " \"" << name << "\")\n";
            ++next_id;
        }
    };
    for (const auto& s : fixture.segments) add_net_decl(s.net);
    for (const auto& s : fixture.neighbor_segments) add_net_decl(s.net);
    for (const auto& a : fixture.arcs) add_net_decl(a.net);
    base << "\t(gr_rect (start 0 0) (end " << fmt_num(fixture.width_um / 1000.0) << " "
         << fmt_num(fixture.height_um / 1000.0)
         << ") (stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\") "
            "(uuid \"00000000-0000-0000-0000-000000000001\"))\n"
         << ")\n";

    const KiCadPcb empty_pcb = read_kicad_pcb(base.str());
    KiCadEditSet edits;
    edits.enforce_min_clearance_um = fixture.min_clearance_um;
    auto push_seg = [&](const FreeAngleSegment& s) {
        KiCadSegment ks;
        ks.net_name = s.net;
        ks.net_id = net_ids.at(s.net);
        ks.layer = s.layer;
        ks.start_um = s.start_um;
        ks.end_um = s.end_um;
        ks.width_um = s.width_um;
        edits.add_segments.push_back(std::move(ks));
    };
    for (const auto& s : fixture.segments) push_seg(s);
    for (const auto& s : fixture.neighbor_segments) push_seg(s);
    for (const auto& a : fixture.arcs) {
        KiCadArc ka = to_kicad_arc(a);
        ka.net_id = net_ids.at(a.net);
        edits.add_arcs.push_back(std::move(ka));
    }

    std::string out_text;
    try {
        out_text = empty_pcb.write_with_edits(edits);
    } catch (const std::invalid_argument& e) {
        rep.writer_refused = true;
        rep.breaks_clearance = true;
        rep.refusal_code = "output.clearance_broken";
        rep.refusal_reason = e.what();
        KiCadEditSet meas_edits = edits;
        meas_edits.enforce_min_clearance_um = std::nullopt;
        out_text = empty_pcb.write_with_edits(meas_edits);
    }

    const KiCadPcb reloaded = read_kicad_pcb(out_text);
    std::map<std::string, const KiCadSegment*> seg_by_net;
    for (const auto& s : reloaded.segments) seg_by_net[s.net_name] = &s;
    std::map<std::string, const KiCadArc*> arc_by_net;
    for (const auto& a : reloaded.arcs) arc_by_net[a.net_name] = &a;

    for (std::size_t i = 0; i < fixture.segments.size(); ++i) {
        const auto& src = fixture.segments[i];
        const auto it = seg_by_net.find(src.net);
        if (it == seg_by_net.end()) continue;
        rep.max_endpoint_error_um =
            std::max(rep.max_endpoint_error_um,
                     segment_endpoint_error(src.start_um, src.end_um, it->second->start_um, it->second->end_um));

        const std::string nbr_net = "FA_NBR_" + std::to_string(i);
        const auto nit = seg_by_net.find(nbr_net);
        if (i < fixture.neighbor_segments.size() && nit != seg_by_net.end()) {
            const auto& nbr = fixture.neighbor_segments[i];
            rep.max_endpoint_error_um =
                std::max(rep.max_endpoint_error_um,
                         segment_endpoint_error(nbr.start_um, nbr.end_um, nit->second->start_um, nit->second->end_um));
            const double src_gap = dist_shape_shape(Shape::capsule(src.start_um, src.end_um, src.width_um * 0.5),
                                                    Shape::capsule(nbr.start_um, nbr.end_um, nbr.width_um * 0.5));
            const double out_gap =
                dist_shape_shape(Shape::capsule(it->second->start_um, it->second->end_um, it->second->width_um * 0.5),
                                 Shape::capsule(nit->second->start_um, nit->second->end_um, nit->second->width_um * 0.5));
            rep.max_clearance_delta_um = std::max(rep.max_clearance_delta_um, std::max(0.0, src_gap - out_gap));
            if (exact_seg_pair_clear(src.start_um, src.end_um, src.width_um, nbr.start_um, nbr.end_um, nbr.width_um,
                                     fixture.min_clearance_um) &&
                !exact_seg_pair_clear(it->second->start_um, it->second->end_um, it->second->width_um,
                                      nit->second->start_um, nit->second->end_um, nit->second->width_um,
                                      fixture.min_clearance_um)) {
                rep.breaks_clearance = true;
            }
        }
    }

    for (std::size_t i = 0; i < fixture.arcs.size(); ++i) {
        const auto& src = fixture.arcs[i];
        const KiCadArc ska = to_kicad_arc(src);
        const auto it = arc_by_net.find(src.net);
        if (it == arc_by_net.end()) continue;
        const KiCadArc& oka = *it->second;
        rep.max_endpoint_error_um =
            std::max(rep.max_endpoint_error_um,
                     segment_endpoint_error(src.start_um, src.end_um, oka.start_um, oka.end_um));
        constexpr int kSamples = 256;
        for (int s = 0; s <= kSamples; ++s) {
            const double frac = static_cast<double>(s) / static_cast<double>(kSamples);
            rep.max_arc_error_um = std::max(rep.max_arc_error_um, ska.distance_um(oka.point_at(frac)));
            rep.max_arc_error_um = std::max(rep.max_arc_error_um, oka.distance_um(ska.point_at(frac)));
        }

        const std::size_t nbr_idx = fixture.segments.size() + i;
        const std::string nbr_net = "ARC_NBR_" + std::to_string(i);
        const auto nit = seg_by_net.find(nbr_net);
        if (nbr_idx < fixture.neighbor_segments.size() && nit != seg_by_net.end()) {
            const auto& nbr = fixture.neighbor_segments[nbr_idx];
            const double src_gap = exact_arc_to_seg_gap(ska, nbr.start_um, nbr.end_um, nbr.width_um);
            const double out_gap =
                exact_arc_to_seg_gap(oka, nit->second->start_um, nit->second->end_um, nit->second->width_um);
            rep.max_clearance_delta_um = std::max(rep.max_clearance_delta_um, std::max(0.0, src_gap - out_gap));
            if (src_gap >= fixture.min_clearance_um - 1e-9 && out_gap < fixture.min_clearance_um - 1e-9) {
                rep.breaks_clearance = true;
            }
        }
    }

    rep.max_geometry_error_um = std::max(rep.max_endpoint_error_um, rep.max_arc_error_um);
    rep.exceeds_1um = (rep.max_geometry_error_um > 1.0 || rep.max_clearance_delta_um > 1.0);
    return rep;
}

FormatGeometryReport check_free_angle_gerber(const FreeAngleFixture& fixture, int dec_digits,
                                             std::string_view external_gerber_text) {
    FormatGeometryReport rep;
    rep.format_name = "Gerber RS-274X (4." + std::to_string(dec_digits) + ")";
    rep.coordinate_step_um = 1000.0 / std::pow(10.0, static_cast<double>(dec_digits));
    rep.preserves_native_arcs = true;

    const std::string generated =
        external_gerber_text.empty() ? build_free_angle_gerber_text(fixture, dec_digits) : std::string();
    const std::string_view gbr_text = external_gerber_text.empty() ? std::string_view(generated) : external_gerber_text;

    InputBudget budget;
    const GerberLayerData layer = parse_gerber_layer(gbr_text, "free_angle-F_Cu.gtl", budget);
    if (layer.precision_um > 0.0) rep.coordinate_step_um = layer.precision_um;

    // Collect non-flash copper ops by X2 net attribute (%TO.N,<net>*%).
    std::map<std::string, const GerberShapeOp*> seg_op_by_net;
    std::map<std::string, const GerberShapeOp*> arc_op_by_net;
    for (const auto& op : layer.ops) {
        if (op.is_flash || op.net_attr.empty()) continue;
        if (op.is_arc) arc_op_by_net[op.net_attr] = &op;
        else if (op.shape.kind == Shape::Kind::Capsule) seg_op_by_net[op.net_attr] = &op;
    }

    // Gerber Y-up -> KiCad Y-down for comparison with fixture.
    auto from_gbr_pt = [](Vec2 p) -> Vec2 { return {p.x, -p.y}; };

    for (std::size_t i = 0; i < fixture.segments.size(); ++i) {
        const auto& src = fixture.segments[i];
        const auto it = seg_op_by_net.find(src.net);
        if (it == seg_op_by_net.end()) continue;
        const Vec2 oa = from_gbr_pt(it->second->shape.a);
        const Vec2 ob = from_gbr_pt(it->second->shape.b);
        const double ow = it->second->shape.r * 2.0;
        rep.max_endpoint_error_um =
            std::max(rep.max_endpoint_error_um, segment_endpoint_error(src.start_um, src.end_um, oa, ob));

        const std::string nbr_net = "FA_NBR_" + std::to_string(i);
        const auto nit = seg_op_by_net.find(nbr_net);
        if (i < fixture.neighbor_segments.size() && nit != seg_op_by_net.end()) {
            const auto& nbr = fixture.neighbor_segments[i];
            const Vec2 na = from_gbr_pt(nit->second->shape.a);
            const Vec2 nb = from_gbr_pt(nit->second->shape.b);
            const double nw = nit->second->shape.r * 2.0;
            rep.max_endpoint_error_um =
                std::max(rep.max_endpoint_error_um, segment_endpoint_error(nbr.start_um, nbr.end_um, na, nb));
            const double src_gap = dist_shape_shape(Shape::capsule(src.start_um, src.end_um, src.width_um * 0.5),
                                                    Shape::capsule(nbr.start_um, nbr.end_um, nbr.width_um * 0.5));
            const double out_gap =
                dist_shape_shape(Shape::capsule(oa, ob, ow * 0.5), Shape::capsule(na, nb, nw * 0.5));
            rep.max_clearance_delta_um = std::max(rep.max_clearance_delta_um, std::max(0.0, src_gap - out_gap));
            if (exact_seg_pair_clear(src.start_um, src.end_um, src.width_um, nbr.start_um, nbr.end_um, nbr.width_um,
                                     fixture.min_clearance_um) &&
                !exact_seg_pair_clear(oa, ob, ow, na, nb, nw, fixture.min_clearance_um)) {
                rep.breaks_clearance = true;
                rep.writer_refused = true;
                rep.refusal_code = "output.clearance_broken";
                rep.refusal_reason = "Gerber rounding breaks clearance between '" + src.net + "' and '" + nbr.net + "'";
            }
        }
    }

    for (std::size_t i = 0; i < fixture.arcs.size(); ++i) {
        const auto& src = fixture.arcs[i];
        const KiCadArc ska = to_kicad_arc(src);
        const auto it = arc_op_by_net.find(src.net);
        if (it == arc_op_by_net.end()) continue;
        const GerberShapeOp& aop = *it->second;

        // Flip read-back polygon Y-up -> Y-down to compare directly against source KiCadArc.
        std::vector<Vec2> poly_yd;
        poly_yd.reserve(aop.shape.pts.size());
        for (const Vec2& p : aop.shape.pts) poly_yd.push_back(from_gbr_pt(p));
        const Shape arc_poly_yd = Shape::polygon(poly_yd);

        // Measure boundary deviation on polygon vertices and edge midpoints (captures Gerber reader
        // polygonization sagitta as well as coordinate rounding).
        const double hr = src.width_um * 0.5;
        for (std::size_t k = 0; k < poly_yd.size(); ++k) {
            const Vec2& v0 = poly_yd[k];
            const Vec2& v1 = poly_yd[(k + 1) % poly_yd.size()];
            rep.max_arc_error_um = std::max(rep.max_arc_error_um, std::abs(ska.distance_um(v0) - hr));
            const Vec2 mid = (v0 + v1) * 0.5;
            rep.max_arc_error_um = std::max(rep.max_arc_error_um, std::abs(ska.distance_um(mid) - hr));
        }
        // Endpoint anchor check (GerberShapeOp::anchor_um holds the start point of the arc draw).
        const Vec2 anchor_yd = from_gbr_pt(aop.anchor_um);
        const double end_err = std::min(norm(anchor_yd - src.start_um), norm(anchor_yd - src.end_um));
        rep.max_endpoint_error_um = std::max(rep.max_endpoint_error_um, end_err);

        const std::size_t nbr_idx = fixture.segments.size() + i;
        const std::string nbr_net = "ARC_NBR_" + std::to_string(i);
        const auto nit = seg_op_by_net.find(nbr_net);
        if (nbr_idx < fixture.neighbor_segments.size() && nit != seg_op_by_net.end()) {
            const auto& nbr = fixture.neighbor_segments[nbr_idx];
            const Vec2 na = from_gbr_pt(nit->second->shape.a);
            const Vec2 nb = from_gbr_pt(nit->second->shape.b);
            const double nw = nit->second->shape.r * 2.0;
            const double src_gap = exact_arc_to_seg_gap(ska, nbr.start_um, nbr.end_um, nbr.width_um);
            const double out_gap = dist_shape_shape(arc_poly_yd, Shape::capsule(na, nb, nw * 0.5));
            rep.max_clearance_delta_um = std::max(rep.max_clearance_delta_um, std::max(0.0, src_gap - out_gap));
            if (src_gap >= fixture.min_clearance_um - 1e-9 && out_gap < fixture.min_clearance_um - 1e-9) {
                rep.breaks_clearance = true;
                rep.writer_refused = true;
                rep.refusal_code = "output.clearance_broken";
                rep.refusal_reason =
                    "Gerber arc serialization breaks clearance between '" + src.net + "' and '" + nbr.net + "'";
            }
        }
    }

    rep.max_geometry_error_um = std::max(rep.max_endpoint_error_um, rep.max_arc_error_um);
    rep.exceeds_1um = (rep.max_geometry_error_um > 1.0 || rep.max_clearance_delta_um > 1.0);
    return rep;
}


namespace {

// The writers accept only explicitly identified, little-endian layouts. Keep
// the source immutable until the independent readers have checked the result.
void native_require(bool ok, const char* reason = "native.unsupported_record") {
    if (!ok) throw std::invalid_argument(reason);
}

std::uint32_t get32(std::string_view bytes, std::size_t offset) {
    native_require(offset <= bytes.size() && bytes.size() - offset >= 4);
    std::uint32_t value = 0;
    for (unsigned i = 0; i < 4; ++i)
        value |= static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[offset + i])) << (8 * i);
    return value;
}

void put32(std::string& bytes, std::size_t offset, std::size_t value) {
    native_require(value <= UINT32_MAX && offset <= bytes.size() && bytes.size() - offset >= 4);
    for (unsigned i = 0; i < 4; ++i) bytes[offset + i] = static_cast<char>((value >> (8 * i)) & 255);
}

void append_le(std::string& out, std::uint64_t value, unsigned count = 4) {
    for (unsigned i = 0; i < count; ++i) out.push_back(static_cast<char>((value >> (8 * i)) & 255));
}

std::int64_t native_units(double value, double unit, double limit) {
    const double n = std::round(value / unit);
    native_require(std::isfinite(n) && std::abs(n) <= limit && std::abs(n * unit - value) <= 1e-8,
                   "native.precision_loss");
    return static_cast<std::int64_t>(n);
}

struct NativeSegment {
    int layer;
    double width;
    Vec2 start, end;
    bool arc = false;
    Vec2 center{};
    double radius = 0;
    bool clockwise = false;
};

template <class Segment, class Via>
void visit_native(const Board& board, const RouteResult& route, Segment segment, Via via) {
    for (std::size_t i = 0; i < route.nets.size(); ++i) {
        const auto& net = route.nets[i];
        auto emit = [&](const NativeSegment& s) {
            native_require(s.layer >= 0 && static_cast<std::size_t>(s.layer) < board.layers.size() && s.width > 0 &&
                               norm(s.start - s.end) > 1e-8,
                           "native.invalid_track");
            segment(i, s);
        };
        for (const auto& w : net.wires) {
            native_require(w.pts.size() >= 2, "native.invalid_track");
            for (std::size_t k = 1; k < w.pts.size(); ++k) emit({w.layer, w.width, w.pts[k - 1], w.pts[k]});
        }
        for (const auto& a : net.arcs) {
            NativeSegment s{a.layer, a.width, a.start, a.end, true};
            double sweep;
            native_require(solve_arc_circle(a.start, a.mid, a.end, s.center, s.radius, sweep), "native.invalid_arc");
            s.clockwise = cross(a.mid - a.start, a.end - a.start) < 0;
            emit(s);
        }
        for (const auto& v : net.vias) {
            native_require(v.padstack >= 0 && static_cast<std::size_t>(v.padstack) < board.vias.size(),
                           "native.invalid_via");
            via(i, v, board.vias[v.padstack]);
        }
    }
}

// The ALGR directory points into the payload by relative offset. Extend the
// directory and prepend new list heads. No original object or link is edited.
std::string append_allegro(std::string_view bytes, const AllegroInput& in, const RouteResult& route) {
    const auto& rec = in.records;
    const std::size_t dir = get32(bytes, 48), count = get32(bytes, 52);
    const std::size_t data = get32(bytes, 56), size = get32(bytes, 60);
    native_require(!rec.big_endian && rec.revision_magic == 0x00140e00 && get32(bytes, 12) <= kAllegroDesignYDown &&
                       get32(bytes, 40) == kAllegroHeaderBytes && dir == kAllegroHeaderBytes + get32(bytes, 44) &&
                       dir + 16 * count == data && data + size == bytes.size() && get32(bytes, 108) == 0,
                   "native.unsupported_section");
    using Type = AllegroRecordType;
    static const std::map<Type, unsigned> sizes{
        {Type::ArcSeg, 64},         {Type::Cline, 16},         {Type::ClineSeg, 48}, {Type::CompInst, 40},
        {Type::CompDef, 20},        {Type::LayerPly, 32},      {Type::Net, 24},      {Type::Padstack, 44},
        {Type::PadstackLayer, 116}, {Type::Shape, 32},         {Type::ShapeVoid, 8}, {Type::PinInst, 36},
        {Type::ViaInst, 36},        {Type::ConstraintSet, 52}, {Type::Property, 12}};
    std::uint32_t last = 0;
    std::size_t offset = 0;
    for (std::size_t i = dir; i < data; i += 16) {
        last = std::max(last, get32(bytes, i));
        const auto tag = get32(bytes, i + 4);
        const auto type = static_cast<Type>(tag & 0xffff);
        unsigned allowed = 0;
        if (type == Type::Cline || type == Type::ClineSeg || type == Type::ViaInst || type == Type::Net ||
            type == Type::PinInst || type == Type::Shape)
            allowed = kAllegroFlagFixed;
        if (type == Type::CompInst) allowed = kAllegroFlagFixed | kAllegroFlagMirrored | kAllegroFlagUnfitted;
        if (type == Type::ArcSeg) allowed = kAllegroFlagFixed | kAllegroFlagClockwise;
        if (type == Type::LayerPly) allowed = kAllegroFlagInvertedPlane;
        native_require(sizes.contains(type) && ((tag >> 16) & ~allowed) == 0 && get32(bytes, i + 8) == offset);
        std::size_t length = sizes.at(type);
        if (type == Type::PadstackLayer || type == Type::Shape || type == Type::ShapeVoid)
            length += std::size_t{16} * get32(bytes, data + offset + length - 4);
        native_require(length == get32(bytes, i + 12));
        offset += length;
    }
    native_require(offset == size, "native.unsupported_section");
    std::map<std::string, std::uint32_t> nets, vias;
    for (const auto& n : rec.nets) native_require(nets.emplace(n.name, n.object_id).second);
    for (const auto& v : rec.padstacks)
        if (v.is_via) native_require(vias.emplace(v.name, v.object_id).second);
    std::string directory, payload;
    auto object = [&](Type type, unsigned flags = 0) {
        native_require(last < UINT32_MAX && size + payload.size() <= UINT32_MAX);
        append_le(directory, ++last);
        append_le(directory, static_cast<unsigned>(type), 2);
        append_le(directory, flags, 2);
        append_le(directory, size + payload.size());
        append_le(directory, sizes.at(type));
        return last;
    };
    auto length = [&](double v) { append_le(payload, native_units(v, rec.dbu_to_um, 9e15), 8); };
    auto point = [&](Vec2 p) {
        length(p.x - rec.origin_um.x);
        length((rec.y_down ? -p.y : p.y) - rec.origin_um.y);
    };
    auto cline = get32(bytes, 92), via = get32(bytes, 96);
    visit_native(
        in.board, route,
        [&](std::size_t i, const NativeSegment& s) {
            const auto id = object(s.arc ? Type::ArcSeg : Type::ClineSeg,
                                   s.arc && (rec.y_down != s.clockwise) ? unsigned(kAllegroFlagClockwise) : 0u);
            append_le(payload, 0);
            append_le(payload, s.layer);
            length(s.width);
            point(s.start);
            point(s.end);
            if (s.arc) point(s.center);
            const auto previous = cline;
            cline = object(Type::Cline);
            append_le(payload, previous);
            append_le(payload, nets.at(in.board.nets[i].name));
            append_le(payload, id);
            append_le(payload, 0);
        },
        [&](std::size_t i, const RoutedVia& v, const ViaPadstack& vp) {
            const auto id = object(Type::ViaInst);
            append_le(payload, via);
            via = id;
            append_le(payload, nets.at(in.board.nets[i].name));
            append_le(payload, vias.at(vp.name));
            point(v.pos);
            append_le(payload, vp.top);
            append_le(payload, vp.bot);
        });
    std::string out(bytes.substr(0, data));
    out += directory;
    out.append(bytes.substr(data));
    out += payload;
    put32(out, 52, count + directory.size() / 16);
    put32(out, 56, data + directory.size());
    put32(out, 60, size + payload.size());
    put32(out, 92, cline);
    put32(out, 96, via);
    put32(out, 104, out.size());
    return out;
}

// Compact MS-CFB v3 layout: root mini-stream, MiniFAT, directory, FAT.
// Require complete ownership of every sector. An unreachable directory entry,
// an aliased chain or opaque storage metadata must not disappear on repacking.
constexpr std::uint32_t cfb_end = 0xfffffffeu;
constexpr std::uint32_t cfb_free = 0xffffffffu;

void check_compact_cfb(std::string_view b, const AltiumCfbArchive& a) {
    constexpr auto unsupported = "native.unsupported_section";
    const std::size_t mini = get32(b, 60), dir = get32(b, 48), fat = get32(b, 76);
    native_require(a.major_version == 3 && a.mini_sector_size == 64 && get32(b, 56) == 4096 && get32(b, 44) == 1 &&
                       get32(b, 64) == 1 && get32(b, 68) == cfb_end && get32(b, 72) == 0 &&
                       b.substr(80, 432) == std::string(432, '\xff') && mini > 0 && dir == mini + 1 && fat > dir &&
                       fat < 128 && b.size() == 512 * (fat + 2),
                   unsupported);
    const auto table = (fat + 1) * 512;
    for (std::size_t i = 0; i < 128; ++i) {
        const auto expected = i > fat                                        ? cfb_free
                              : i == fat                                     ? 0xfffffffdu
                              : (i + 1 == mini || i == mini || i + 1 == fat) ? cfb_end
                                                                             : static_cast<std::uint32_t>(i + 1);
        native_require(get32(b, table + i * 4) == expected, unsupported);
    }
    const auto root = (dir + 1) * 512;
    const std::size_t used = get32(b, root + 120);
    native_require(get32(b, root + 116) == 0 && (used + 511) / 512 == mini && used % 64 == 0 && used <= 8192,
                   unsupported);
    std::set<std::uint32_t> claimed;
    std::size_t entries = 0;
    for (auto at = root; at < table; at += 128) {
        const auto type = b[at + 66];
        if (!type) {
            native_require(b.substr(at, 128) == std::string(128, '\0'), unsupported);
            continue;
        }
        ++entries;
        native_require((type == 1 || type == 2 || (at == root && type == 5)) &&
                           b.substr(at + 80, 36) == std::string(36, '\0') && get32(b, at + 124) == 0,
                       unsupported);
        if (type != 2) continue;
        auto id = get32(b, at + 116);
        const auto length = get32(b, at + 120);
        native_require(length < 4096, unsupported);
        for (unsigned j = 0; j < length; j += 64) {
            native_require(id < used / 64 && claimed.insert(id).second, unsupported);
            id = get32(b, (mini + 1) * 512 + id * 4);
        }
        native_require(id == cfb_end, unsupported);
    }
    native_require(entries == a.entries.size() + 1 && claimed.size() == used / 64, unsupported);
    static const std::set<std::string> sections{"Board6",
                                                "Nets6",
                                                "Components6",
                                                "Classes6",
                                                "Rules6",
                                                "Pads6",
                                                "Regions6",
                                                "Polygons6",
                                                "Tracks6",
                                                "Vias6",
                                                "Arcs6",
                                                "FileVersionInfo",
                                                "UniqueIDPrimitiveInformation"};
    std::set<std::string> paths;
    for (const auto& e : a.entries) {
        native_require(paths.insert(e.path).second, unsupported);
        if (e.path == "FileHeader" && !e.is_storage) continue;
        const auto slash = e.path.find('/');
        const auto name = e.path.substr(0, slash);
        native_require(sections.contains(name) && a.streams.contains(name + "/Data") &&
                           (e.is_storage ? slash == std::string::npos
                                         : e.path == name + "/Data" || (e.path == name + "/Header" && e.size == 4)),
                       unsupported);
    }
}

// CFB siblings sort first by UTF-16 length and then by upper-case name.
// Split at the median and colour only the deepest non-root level red.
std::string pack_compact_cfb(std::string_view header, const std::map<std::string, std::string>& streams) {
    std::string directory, mini, links(512, '\xff'), fat(512, '\xff');
    std::map<std::string, std::vector<std::string>> children;
    std::map<std::string, std::size_t> ids;
    auto entry = [&](const std::string& path, char type, std::size_t start, std::size_t length) {
        auto name = path.substr(path.rfind('/') + 1);
        const auto at = directory.size();
        ids[path] = at / 128;
        directory.resize(at + 128);
        for (std::size_t i = 0; i < name.size(); ++i) directory[at + i * 2] = name[i];
        directory[at + 64] = static_cast<char>(2 * (name.size() + 1));
        directory[at + 66] = type;
        directory[at + 67] = 1;
        directory.replace(at + 68, 12, 12, '\xff');
        put32(directory, at + 116, start);
        put32(directory, at + 120, length);
    };
    const std::string root = "Root Entry";
    entry(root, 5, 0, 0);
    for (const auto& [path, content] : streams) {
        const auto slash = path.find('/');
        const auto parent = slash == std::string::npos ? root : path.substr(0, slash);
        if (!ids.contains(parent)) {
            entry(parent, 1, 0, 0);
            children[root].push_back(parent);
        }
        children[parent].push_back(path);
        const auto first = mini.size() / 64;
        const auto count = (content.size() + 63) / 64;
        native_require(content.size() < 4096 && first + count <= 128, "native.capacity");
        entry(path, 2, count ? first : cfb_end, content.size());
        for (std::size_t i = 0; i < count; ++i) put32(links, (first + i) * 4, i + 1 == count ? cfb_end : first + i + 1);
        mini += content;
        mini.resize((first + count) * 64);
    }
    for (auto& [parent, names] : children) {
        std::sort(names.begin(), names.end(), [](const auto& x, const auto& y) {
            return x.size() != y.size() ? x.size() < y.size() : to_upper_ascii(x) < to_upper_ascii(y);
        });
        auto build = [&](auto&& self, std::size_t lo, std::size_t hi, int depth) -> std::size_t {
            if (lo == hi) return cfb_free;
            const auto mid = (lo + hi) / 2;
            const auto id = ids.at(names[mid]);
            if (depth && depth + 1 == static_cast<int>(std::bit_width(names.size()))) directory[id * 128 + 67] = 0;
            put32(directory, id * 128 + 68, self(self, lo, mid, depth + 1));
            put32(directory, id * 128 + 72, self(self, mid + 1, hi, depth + 1));
            return id;
        };
        put32(directory, ids.at(parent) * 128 + 76, build(build, 0, names.size(), 0));
    }
    put32(directory, 120, mini.size());
    mini.resize((mini.size() + 511) / 512 * 512);
    directory.resize((directory.size() + 511) / 512 * 512);
    const auto m = mini.size() / 512, d = m + 1, f = d + directory.size() / 512;
    for (std::size_t i = 0; i < f; ++i) put32(fat, i * 4, i + 1 == m || i == m || i + 1 == f ? cfb_end : i + 1);
    put32(fat, f * 4, 0xfffffffdu);
    std::string out(header.substr(0, 512));
    put32(out, 48, d);
    put32(out, 60, m);
    put32(out, 76, f);
    return out + mini + links + directory + fat;
}

std::string append_altium(std::string_view bytes, const BoardInput& in, const RouteResult& route) {
    auto archive = read_altium_cfb(bytes);
    check_compact_cfb(bytes, archive);
    auto& streams = archive.streams;
    const auto& rec = std::get<AltiumBoard>(in.records);
    native_require(rec.file_header == "PCB 6.0 Binary File" && rec.file_version == "6.21",
                   "native.unsupported_section");
    std::map<std::string, std::size_t> nets;
    for (std::size_t i = 0; i < rec.nets.size(); ++i)
        native_require(i <= INT16_MAX && nets.emplace(rec.nets[i].name, i).second);
    auto layer = [&](int index) {
        const auto& name = rec.copper_layers.at(index);
        if (name == "TopLayer") return 1;
        if (name == "BottomLayer") return 32;
        for (int j = 2; j <= 31; ++j)
            if (name == "MidLayer" + std::to_string(j - 1)) return j;
        throw std::invalid_argument("native.unsupported_layer");
    };
    for (const auto& [kind, size] : std::map<std::string, unsigned>{{"Tracks6", 33}, {"Arcs6", 45}, {"Vias6", 31}}) {
        const auto data = streams.find(kind + "/Data");
        if (data == streams.end()) continue;
        native_require(streams.contains(kind + "/Header"));
        for (std::size_t at = 0; at < data->second.size(); at += size + 5)
            native_require(get32(data->second, at + 1) == size &&
                           (get32(data->second, at + 6) & 0xffffu & ~0x24u) == 0);
    }
    auto record = [&](std::size_t i, const std::string& kind, int type, int size, int plane) -> std::string& {
        auto& header = streams[kind + "/Header"];
        if (header.empty()) header.resize(4);
        put32(header, 0, get32(header, 0) + 1);
        auto& out = streams[kind + "/Data"];
        append_le(out, type, 1);
        append_le(out, size);
        append_le(out, plane, 1);
        append_le(out, 4, 2); // unlocked
        append_le(out, nets.at(in.board.nets[i].name), 2);
        append_le(out, 0, 2);
        append_le(out, 0xffff, 2); // no component
        append_le(out, 0xffff, 2); // no polygon
        append_le(out, 0, 2);
        return out;
    };
    auto length = [](std::string& out, double value) { append_le(out, native_units(value, 0.00254, INT32_MAX)); };
    auto point = [&](std::string& out, Vec2 p) {
        length(out, p.x + rec.origin_um.x);
        length(out, p.y + rec.origin_um.y);
    };
    visit_native(
        in.board, route,
        [&](std::size_t i, const NativeSegment& s) {
            if (s.arc) {
                auto& out = record(i, "Arcs6", 1, 45, layer(s.layer));
                point(out, s.center);
                length(out, s.radius);
                auto angle = [&](Vec2 p) {
                    const auto d = p - s.center;
                    double degrees = std::atan2(d.y, d.x) * 180 / kFreeAnglePi;
                    if (degrees < 0) degrees += 360;
                    append_le(out, std::bit_cast<std::uint64_t>(degrees), 8);
                };
                angle(s.clockwise ? s.end : s.start);
                angle(s.clockwise ? s.start : s.end);
                length(out, s.width);
            } else {
                auto& out = record(i, "Tracks6", 4, 33, layer(s.layer));
                point(out, s.start);
                point(out, s.end);
                length(out, s.width);
            }
        },
        [&](std::size_t i, const RoutedVia& v, const ViaPadstack& vp) {
            auto& out = record(i, "Vias6", 3, 31, 74);
            point(out, v.pos);
            length(out, vp.diameter);
            length(out, vp.drill);
            append_le(out, layer(vp.top), 1);
            append_le(out, layer(vp.bot), 1);
        });
    if (std::all_of(route.nets.begin(), route.nets.end(),
                    [](const NetRoute& n) { return n.wires.empty() && n.arcs.empty() && n.vias.empty(); }))
        return std::string(bytes);
    auto out = pack_compact_cfb(bytes, streams);
    native_require(read_altium_cfb(out).streams == streams, "native.readback_mismatch");
    return out;
}

// Both readers sort projected copper. Consume one matching object per
// primitive, including duplicates, and verify the reader's actual arc chords.
void check_native_result(const Board& before, const Board& after, const RouteResult& requested) {
    constexpr auto mismatch = "native.readback_mismatch";
    native_require(after.input && eligibility(*after.input, Op::Route).allowed() &&
                       before.nets.size() == after.nets.size() && before.layers.size() == after.layers.size(),
                   mismatch);
    RouteResult decoded;
    decoded.nets.resize(before.nets.size());
    std::vector<bool> used(after.fixed_wires.size()), placed(after.fixed_vias.size());
    std::size_t wires = 0, vias = 0;
    visit_native(
        before, requested,
        [&](std::size_t i, const NativeSegment& s) {
            for (std::size_t j = 0; j < used.size(); ++j) {
                const auto& w = after.fixed_wires[j];
                if (used[j] || w.net != static_cast<int>(i) || w.layer != s.layer ||
                    std::abs(w.width - s.width) > 1e-8 || w.pts.size() < 2 || (w.pts.size() > 2) != s.arc)
                    continue;
                auto start = w.pts.front(), end = w.pts.back();
                if (s.arc) {
                    const bool cw = cross(start - s.center, w.pts[1] - s.center) < 0;
                    if (cw != s.clockwise) std::swap(start, end);
                    if (std::any_of(w.pts.begin(), w.pts.end(),
                                    [&](Vec2 p) { return std::abs(norm(p - s.center) - s.radius) > 1e-8; }))
                        continue;
                }
                if (norm(start - s.start) > 1e-8 || norm(end - s.end) > 1e-8) continue;
                used[j] = true;
                ++wires;
                decoded.nets[i].wires.push_back({w.layer, w.width, w.pts});
                return;
            }
            throw std::invalid_argument(mismatch);
        },
        [&](std::size_t i, const RoutedVia& v, const ViaPadstack& vp) {
            for (std::size_t j = 0; j < placed.size(); ++j) {
                const auto& fv = after.fixed_vias[j];
                const auto& pad = after.vias.at(fv.padstack);
                if (placed[j] || fv.net != static_cast<int>(i) || norm(fv.pos - v.pos) > 1e-8 ||
                    fv.layer_from != vp.top || fv.layer_to != vp.bot || pad.kind != vp.kind ||
                    std::abs(pad.diameter - vp.diameter) > 1e-8 || std::abs(pad.drill - vp.drill) > 1e-8)
                    continue;
                placed[j] = true;
                ++vias;
                decoded.nets[i].vias.push_back({v.padstack, fv.pos});
                return;
            }
            throw std::invalid_argument(mismatch);
        });
    native_require(before.fixed_wires.size() + wires == used.size() && before.fixed_vias.size() + vias == placed.size(),
                   mismatch);
    native_require(verify_routes(before, decoded, RouterOptions{}).empty(), "native.clearance_broken");
    for (std::size_t i = 0; i < decoded.nets.size(); ++i) {
        if (decoded.nets[i].wires.empty() && decoded.nets[i].vias.empty()) continue;
        native_require(before.nets[i].name == after.nets[i].name, mismatch);
        native_require(check_copper_connected(before, decoded, static_cast<int>(i)), "native.disconnected");
    }
}

}  // namespace

std::string write_native_copper(std::string_view source, const Board& board, const RouteResult& route) {
    constexpr auto stale = "native.source_mismatch";
    native_require(board.input && board.input->source.sha256 == input_sha256(source) &&
                       board.input->supplements.empty() && board.nets.size() == route.nets.size(),
                   stale);
    const auto removed = [](const auto& flags) {
        return std::any_of(flags.begin(), flags.end(), [](auto f) { return f != 0; });
    };
    native_require(!removed(route.fixed_wire_removed) && !removed(route.fixed_via_removed) &&
                       route.fixed_wire_kept_parts.empty() && route.removed_copper.empty(),
                   "native.unsupported_edit");
    auto validate = [&](const Board& original) {
        native_require(original.input && eligibility(*original.input, Op::Route).allowed() &&
                           eligibility(*original.input, Op::Connectivity).allowed(),
                       "native.unsupported_input");
        native_require(board.nets.size() == original.nets.size() && board.vias.size() == original.vias.size() &&
                           board.layers.size() == original.layers.size(),
                       stale);
        for (std::size_t i = 0; i < board.nets.size(); ++i)
            native_require(board.nets[i].name == original.nets[i].name, stale);
        for (std::size_t i = 0; i < board.layers.size(); ++i)
            native_require(board.layers[i].name == original.layers[i].name, stale);
        for (std::size_t i = 0; i < board.vias.size(); ++i) {
            const auto& a = board.vias[i];
            const auto& b = original.vias[i];
            native_require(a.name == b.name && a.diameter == b.diameter && a.drill == b.drill && a.top == b.top &&
                               a.bot == b.bot && a.kind == b.kind && a.layer_from == b.layer_from &&
                               a.layer_to == b.layer_to && !a.plugged_or_capped && a.backdrill_from < 0 &&
                               a.backdrill_to < 0,
                           stale);
        }
    };
    try {
        if (board.input->source.scope == "altium_pcbdoc") {
            const auto in = read_altium_input(source, "source.PcbDoc");
            validate(in.board);
            auto out = append_altium(source, in, route);
            const auto reloaded = read_altium_input(out, "output.PcbDoc");
            const auto& before = std::get<AltiumBoard>(in.records);
            const auto& after = std::get<AltiumBoard>(reloaded.records);
            // A stale primitive-ID table can bind an old identifier to a new record.
            auto unbound = [](const auto& old, const auto& now) {
                for (auto i = old.size(); i < now.size(); ++i)
                    native_require(now[i].unique_id.empty(), "native.ambiguous_id");
            };
            unbound(before.tracks, after.tracks);
            unbound(before.arcs, after.arcs);
            unbound(before.vias, after.vias);
            check_native_result(in.board, reloaded.board, route);
            return out;
        }
        native_require(board.input->source.scope == "allegro-brd", "native.unsupported_format");
        const auto in = read_allegro_input(source, "source.brd");
        validate(in.board);
        auto out = append_allegro(source, in, route);
        check_native_result(in.board, read_allegro_input(out, "output.brd").board, route);
        return out;
    } catch (const std::invalid_argument& e) {
        if (std::string_view(e.what()).starts_with("native.")) throw;
        throw std::invalid_argument(std::string("native.unsupported_input: ") + e.what());
    }
}

}  // namespace kr
