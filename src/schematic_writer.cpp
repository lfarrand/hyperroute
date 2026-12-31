// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/schematic_writer.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <numeric>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <utility>

#include "kr/board_input.hpp"
#include "assembly_csv.hpp"
#include "strict_json.hpp"
#include "file_set.hpp"

namespace fs = std::filesystem;

namespace kr {

namespace {

using detail::JsonValue;
using detail::StrictJsonParser;

// ---------------------------------------------------------------------------
// Deterministic SHA-1 / RFC-4122 UUIDv5 (same clean-room algorithm as kicad_pcb.cpp)
// ---------------------------------------------------------------------------

std::array<std::uint8_t, 20> sha1_bytes(const std::uint8_t* data, std::size_t len) {
    std::uint32_t h0 = 0x67452301u;
    std::uint32_t h1 = 0xEFCDAB89u;
    std::uint32_t h2 = 0x98BADCFEu;
    std::uint32_t h3 = 0x10325476u;
    std::uint32_t h4 = 0xC3D2E1F0u;

    const std::uint64_t bit_len = static_cast<std::uint64_t>(len) * 8u;
    std::vector<std::uint8_t> msg(data, data + len);
    msg.push_back(0x80u);
    while ((msg.size() % 64u) != 56u) msg.push_back(0x00u);
    for (int i = 7; i >= 0; --i) {
        msg.push_back(static_cast<std::uint8_t>((bit_len >> (i * 8)) & 0xFFu));
    }

    auto rol = [](std::uint32_t v, int bits) -> std::uint32_t {
        return (v << bits) | (v >> (32 - bits));
    };

    for (std::size_t off = 0; off < msg.size(); off += 64u) {
        std::uint32_t w[80];
        for (int i = 0; i < 16; ++i) {
            const std::size_t b = off + static_cast<std::size_t>(i) * 4u;
            w[i] = (static_cast<std::uint32_t>(msg[b]) << 24) |
                   (static_cast<std::uint32_t>(msg[b + 1]) << 16) |
                   (static_cast<std::uint32_t>(msg[b + 2]) << 8) |
                   static_cast<std::uint32_t>(msg[b + 3]);
        }
        for (int i = 16; i < 80; ++i) {
            w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        }
        std::uint32_t a = h0, b = h1, c = h2, d = h3, e = h4;
        for (int i = 0; i < 80; ++i) {
            std::uint32_t f = 0;
            std::uint32_t k = 0;
            if (i < 20) {
                f = (b & c) | ((~b) & d);
                k = 0x5A827999u;
            } else if (i < 40) {
                f = b ^ c ^ d;
                k = 0x6ED9EBA1u;
            } else if (i < 60) {
                f = (b & c) | (b & d) | (c & d);
                k = 0x8F1BBCDCu;
            } else {
                f = b ^ c ^ d;
                k = 0xCA62C1D6u;
            }
            const std::uint32_t temp = rol(a, 5) + f + e + k + w[i];
            e = d;
            d = c;
            c = rol(b, 30);
            b = a;
            a = temp;
        }
        h0 += a;
        h1 += b;
        h2 += c;
        h3 += d;
        h4 += e;
    }

    std::array<std::uint8_t, 20> out{};
    const std::uint32_t hs[5] = {h0, h1, h2, h3, h4};
    for (int i = 0; i < 5; ++i) {
        out[static_cast<std::size_t>(i * 4 + 0)] = static_cast<std::uint8_t>((hs[i] >> 24) & 0xFFu);
        out[static_cast<std::size_t>(i * 4 + 1)] = static_cast<std::uint8_t>((hs[i] >> 16) & 0xFFu);
        out[static_cast<std::size_t>(i * 4 + 2)] = static_cast<std::uint8_t>((hs[i] >> 8) & 0xFFu);
        out[static_cast<std::size_t>(i * 4 + 3)] = static_cast<std::uint8_t>(hs[i] & 0xFFu);
    }
    return out;
}

std::string fmt_num(double v) {
    if (!std::isfinite(v) || std::abs(v) < 1e-12) return "0";
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::fixed << std::setprecision(4) << v;
    std::string s = o.str();
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    if (s == "-0") s = "0";
    return s;
}

std::string json_esc(std::string_view sv) {
    std::string out;
    out.reserve(sv.size() + 2);
    out.push_back('"');
    for (unsigned char ch : sv) {
        switch (ch) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (ch < 0x20u) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned int>(ch));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(ch));
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

std::string read_text_file(const std::string& path) {
    std::ifstream is(path, std::ios::binary);
    if (!is) throw std::runtime_error("cannot open file: " + path);
    std::ostringstream ss;
    ss << is.rdbuf();
    return ss.str();
}

void write_text_file(const std::string& path, std::string_view bytes) {
    const fs::path p(path);
    if (p.has_parent_path()) {
        fs::create_directories(p.parent_path());
    }
    std::ofstream os(path, std::ios::binary | std::ios::trunc);
    if (!os) throw std::runtime_error("cannot open file for writing: " + path);
    os.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (!os) throw std::runtime_error("failed writing file: " + path);
}

std::string symbol_short_name(std::string_view lib_id) {
    const std::size_t colon = lib_id.find(':');
    if (colon == std::string_view::npos) return std::string(lib_id);
    return std::string(lib_id.substr(colon + 1));
}

bool is_power_reference(std::string_view ref) {
    return !ref.empty() && ref[0] == '#';
}

bool is_safe_relative_sheet_path(std::string_view rel) {
    if (rel.empty()) return false;
    if (rel[0] == '/' || rel[0] == '\\') return false;
    if (rel.size() >= 2 && std::isalpha(static_cast<unsigned char>(rel[0])) && rel[1] == ':') return false;
    std::string norm(rel);
    std::replace(norm.begin(), norm.end(), '\\', '/');
    std::size_t pos = 0;
    while (pos <= norm.size()) {
        const std::size_t slash = norm.find('/', pos);
        const std::string_view seg = (slash == std::string::npos)
                                         ? std::string_view(norm).substr(pos)
                                         : std::string_view(norm).substr(pos, slash - pos);
        if (seg == "..") return false;
        if (slash == std::string::npos) break;
        pos = slash + 1;
    }
    return true;
}

std::string normalize_rel_path(std::string_view rel) {
    std::string s(rel);
    std::replace(s.begin(), s.end(), '\\', '/');
    while (s.size() >= 2 && s[0] == '.' && s[1] == '/') s.erase(0, 2);
    return s;
}

// Quantize sheet coordinates (mm) to integer 0.001 mm (1 um) for exact matching.
struct GridPoint {
    std::int64_t x = 0;
    std::int64_t y = 0;
    bool operator<(const GridPoint& o) const {
        if (x != o.x) return x < o.x;
        return y < o.y;
    }
    bool operator==(const GridPoint& o) const { return x == o.x && y == o.y; }
};

GridPoint to_grid_pt(double x_mm, double y_mm) {
    return {static_cast<std::int64_t>(std::llround(x_mm * 1000.0)),
            static_cast<std::int64_t>(std::llround(y_mm * 1000.0))};
}

bool pt_near(double x1, double y1, double x2, double y2) {
    return std::abs(x1 - x2) <= 0.002 && std::abs(y1 - y2) <= 0.002;
}

bool point_on_segment(GridPoint p, GridPoint a, GridPoint b) {
    if (p == a || p == b) return true;
    const std::int64_t min_x = std::min(a.x, b.x);
    const std::int64_t max_x = std::max(a.x, b.x);
    const std::int64_t min_y = std::min(a.y, b.y);
    const std::int64_t max_y = std::max(a.y, b.y);
    if (p.x < min_x - 2 || p.x > max_x + 2 || p.y < min_y - 2 || p.y > max_y + 2) return false;
    const std::int64_t dx = b.x - a.x;
    const std::int64_t dy = b.y - a.y;
    const std::int64_t px = p.x - a.x;
    const std::int64_t py = p.y - a.y;
    // Cross product check with 2 um collinearity tolerance.
    const double len = std::hypot(static_cast<double>(dx), static_cast<double>(dy));
    if (len < 1e-6) return false;
    const double cross = std::abs(static_cast<double>(dx) * static_cast<double>(py) -
                                  static_cast<double>(dy) * static_cast<double>(px));
    return (cross / len) <= 2.0;
}

// Transform a library-symbol pin coordinate (Y-up) into schematic sheet space (Y-down).
GridPoint transform_symbol_pin(double sym_x, double sym_y, double sym_angle_deg,
                               std::string_view mirror, double pin_lx, double pin_ly) {
    const double rad = sym_angle_deg * (3.14159265358979323846 / 180.0);
    const double ca = std::cos(rad);
    const double sa = std::sin(rad);
    const double rx = (pin_lx * ca - pin_ly * sa) * (mirror == "y" ? -1 : 1);
    const double ry = (pin_lx * sa + pin_ly * ca) * (mirror == "x" ? -1 : 1);
    return to_grid_pt(sym_x + rx, sym_y - ry);
}

// Expand KiCad vector bus notation "DATA[0..3]" or "DATA[3..0]" or "{A,B}" into member names.
std::vector<std::string> expand_bus_members(std::string_view label) {
    std::vector<std::string> out;
    if (label.size() >= 3 && label.front() == '{' && label.back() == '}') {
        const std::string_view body = label.substr(1, label.size() - 2);
        std::size_t pos = 0;
        while (pos < body.size()) {
            const std::size_t comma = body.find(',', pos);
            std::string_view tok = (comma == std::string_view::npos)
                                       ? body.substr(pos)
                                       : body.substr(pos, comma - pos);
            while (!tok.empty() && tok.front() == ' ') tok.remove_prefix(1);
            while (!tok.empty() && tok.back() == ' ') tok.remove_suffix(1);
            if (!tok.empty()) {
                auto sub = expand_bus_members(tok);
                if (sub.empty()) out.emplace_back(tok);
                else out.insert(out.end(), sub.begin(), sub.end());
            }
            if (comma == std::string_view::npos) break;
            pos = comma + 1;
        }
        return out;
    }
    const std::size_t lb = label.find('[');
    const std::size_t rb = label.rfind(']');
    if (lb == std::string_view::npos || rb == std::string_view::npos || rb <= lb + 2) return out;
    const std::string_view range = label.substr(lb + 1, rb - lb - 1);
    const std::size_t dots = range.find("..");
    if (dots == std::string_view::npos) return out;
    const std::string_view lo_s = range.substr(0, dots);
    const std::string_view hi_s = range.substr(dots + 2);
    int lo = 0;
    int hi = 0;
    auto parse_int = [](std::string_view s, int& v) -> bool {
        if (s.empty()) return false;
        int acc = 0;
        for (char c : s) {
            if (c < '0' || c > '9') return false;
            if (acc > 10000) return false;
            acc = acc * 10 + (c - '0');
        }
        v = acc;
        return true;
    };
    if (!parse_int(lo_s, lo) || !parse_int(hi_s, hi)) return out;
    const std::string_view prefix = label.substr(0, lb);
    const std::string_view suffix = label.substr(rb + 1);
    const int step = (lo <= hi) ? 1 : -1;
    const int count = std::abs(hi - lo) + 1;
    if (count > 256) return out;
    for (int i = 0; i < count; ++i) {
        const int idx = lo + i * step;
        out.push_back(std::string(prefix) + std::to_string(idx) + std::string(suffix));
    }
    return out;
}

// ---------------------------------------------------------------------------
// S-expression formatting helpers for KiCad 10 .kicad_sch
// ---------------------------------------------------------------------------

void emit_property(std::ostringstream& o, const SchematicProperty& p, std::string_view ind) {
    o << ind << "(property " << quote_kicad_string(p.key) << " " << quote_kicad_string(p.value) << "\n";
    o << ind << "\t(at " << fmt_num(p.x_mm) << " " << fmt_num(p.y_mm) << " " << fmt_num(p.angle_deg) << ")\n";
    if (p.hide) {
        o << ind << "\t(hide yes)\n";
    }
    o << ind << "\t(effects\n";
    o << ind << "\t\t(font\n";
    o << ind << "\t\t\t(size " << fmt_num(p.font_size_mm) << " " << fmt_num(p.font_size_mm) << ")\n";
    o << ind << "\t\t)\n";
    if (!p.justify.empty()) {
        o << ind << "\t\t(justify " << p.justify << ")\n";
    }
    o << ind << "\t)\n";
    o << ind << ")\n";
}

std::string format_lib_symbol_sexpr(const SchematicLibSymbol& sym) {
    std::ostringstream o;
    if (!sym.source_symbol.empty()) {
        const auto node = parse_kicad_sexpr(sym.source_symbol);
        if (node.head() != "symbol" || node.atom_at(1) != sym.lib_id)
            throw std::invalid_argument("Mismatched embedded symbol.");
        return "\t\t" + sym.source_symbol + "\n";
    }
    const std::string short_name = symbol_short_name(sym.lib_id);
    o << "\t\t(symbol " << quote_kicad_string(sym.lib_id) << "\n";
    if (sym.is_power) {
        if (!sym.power_scope.empty()) {
            o << "\t\t\t(power " << sym.power_scope << ")\n";
        } else {
            o << "\t\t\t(power)\n";
        }
    }
    if (sym.hide_pin_numbers) {
        o << "\t\t\t(pin_numbers\n\t\t\t\t(hide yes)\n\t\t\t)\n";
    }
    o << "\t\t\t(pin_names\n";
    o << "\t\t\t\t(offset " << fmt_num(sym.pin_names_offset_mm) << ")\n";
    if (sym.hide_pin_names) {
        o << "\t\t\t\t(hide yes)\n";
    }
    o << "\t\t\t)\n";
    o << "\t\t\t(exclude_from_sim " << (sym.exclude_from_sim ? "yes" : "no") << ")\n";
    o << "\t\t\t(in_bom " << (sym.in_bom ? "yes" : "no") << ")\n";
    o << "\t\t\t(on_board " << (sym.on_board ? "yes" : "no") << ")\n";

    SchematicProperty ref_prop;
    ref_prop.key = "Reference";
    ref_prop.value = sym.ref_prefix.empty() ? "U" : sym.ref_prefix;
    ref_prop.x_mm = 2.032;
    ref_prop.y_mm = 0.0;
    ref_prop.hide = sym.is_power;
    emit_property(o, ref_prop, "\t\t\t");

    SchematicProperty val_prop;
    val_prop.key = "Value";
    val_prop.value = sym.default_value.empty() ? short_name : sym.default_value;
    val_prop.x_mm = 0.0;
    val_prop.y_mm = sym.is_power ? (short_name == "GND" ? -3.81 : 3.556) : -2.54;
    emit_property(o, val_prop, "\t\t\t");

    SchematicProperty fp_prop;
    fp_prop.key = "Footprint";
    fp_prop.value = sym.default_footprint;
    fp_prop.hide = true;
    emit_property(o, fp_prop, "\t\t\t");

    SchematicProperty ds_prop;
    ds_prop.key = "Datasheet";
    ds_prop.value = "";
    ds_prop.hide = true;
    emit_property(o, ds_prop, "\t\t\t");

    SchematicProperty desc_prop;
    desc_prop.key = "Description";
    desc_prop.value = sym.description;
    desc_prop.hide = true;
    emit_property(o, desc_prop, "\t\t\t");
    for (const auto& [key, value] : sym.library_metadata) {
        SchematicProperty field;
        field.key = key;
        field.value = value;
        field.hide = true;
        emit_property(o, field, "\t\t\t");
    }

    // Unit 0 graphics sub-symbol.
    if (!sym.rectangles.empty() || !sym.polylines.empty()) {
        o << "\t\t\t(symbol " << quote_kicad_string(short_name + "_0_1") << "\n";
        for (const auto& r : sym.rectangles) {
            o << "\t\t\t\t(rectangle\n";
            o << "\t\t\t\t\t(start " << fmt_num(r.start_x_mm) << " " << fmt_num(r.start_y_mm) << ")\n";
            o << "\t\t\t\t\t(end " << fmt_num(r.end_x_mm) << " " << fmt_num(r.end_y_mm) << ")\n";
            o << "\t\t\t\t\t(stroke\n\t\t\t\t\t\t(width " << fmt_num(r.stroke_width_mm) << ")\n\t\t\t\t\t\t(type default)\n\t\t\t\t\t)\n";
            o << "\t\t\t\t\t(fill\n\t\t\t\t\t\t(type " << (r.fill_type.empty() ? "none" : r.fill_type) << ")\n\t\t\t\t\t)\n";
            o << "\t\t\t\t)\n";
        }
        for (const auto& pl : sym.polylines) {
            if (pl.pts_mm.size() < 2) continue;
            o << "\t\t\t\t(polyline\n\t\t\t\t\t(pts";
            for (const auto& pt : pl.pts_mm) {
                o << " (xy " << fmt_num(pt.first) << " " << fmt_num(pt.second) << ")";
            }
            o << ")\n";
            o << "\t\t\t\t\t(stroke\n\t\t\t\t\t\t(width " << fmt_num(pl.stroke_width_mm) << ")\n\t\t\t\t\t\t(type default)\n\t\t\t\t\t)\n";
            o << "\t\t\t\t\t(fill\n\t\t\t\t\t\t(type " << (pl.fill_type.empty() ? "none" : pl.fill_type) << ")\n\t\t\t\t\t)\n";
            o << "\t\t\t\t)\n";
        }
        o << "\t\t\t)\n";
    }

    // Group pins by unit.
    std::map<int, std::vector<const SchematicLibPin*>> pins_by_unit;
    for (const auto& pin : sym.pins) {
        pins_by_unit[pin.unit].push_back(&pin);
    }
    for (const auto& [unit_idx, upins] : pins_by_unit) {
        const std::string sub_name = short_name + "_" + std::to_string(unit_idx) + "_1";
        o << "\t\t\t(symbol " << quote_kicad_string(sub_name) << "\n";
        for (const SchematicLibPin* p : upins) {
            const std::string etype = p->electrical_type.empty() ? "passive" : p->electrical_type;
            const std::string gstyle = p->graphic_style.empty() ? "line" : p->graphic_style;
            o << "\t\t\t\t(pin " << etype << " " << gstyle << "\n";
            o << "\t\t\t\t\t(at " << fmt_num(p->at_x_mm) << " " << fmt_num(p->at_y_mm) << " " << fmt_num(p->angle_deg) << ")\n";
            o << "\t\t\t\t\t(length " << fmt_num(p->length_mm) << ")\n";
            if (p->hide) {
                o << "\t\t\t\t\t(hide yes)\n";
            }
            o << "\t\t\t\t\t(name " << quote_kicad_string(p->name) << "\n";
            o << "\t\t\t\t\t\t(effects\n\t\t\t\t\t\t\t(font\n\t\t\t\t\t\t\t\t(size 1.27 1.27)\n\t\t\t\t\t\t\t)\n\t\t\t\t\t\t)\n";
            o << "\t\t\t\t\t)\n";
            o << "\t\t\t\t\t(number " << quote_kicad_string(p->number) << "\n";
            o << "\t\t\t\t\t\t(effects\n\t\t\t\t\t\t\t(font\n\t\t\t\t\t\t\t\t(size 1.27 1.27)\n\t\t\t\t\t\t\t)\n\t\t\t\t\t\t)\n";
            o << "\t\t\t\t\t)\n";
            o << "\t\t\t\t)\n";
        }
        o << "\t\t\t)\n";
    }
    o << "\t\t\t(embedded_fonts no)\n";
    o << "\t\t)\n";
    return o.str();
}

std::string format_placed_symbol_sexpr(const SchematicSymbol& sym,
                                       const SchematicLibSymbol& lib_sym,
                                       std::string_view project_name,
                                       std::string_view instance_path,
                                       std::string_view sheet_scope,
                                       std::size_t emit_index) {
    const std::string sym_uuid =
        sym.uuid.empty()
            ? deterministic_schematic_uuid(
                  sheet_scope, "symbol|" + sym.reference + "|" + sym.lib_id + "|" +
                                   fmt_num(sym.x_mm) + "|" + fmt_num(sym.y_mm) + "|" +
                                   std::to_string(emit_index))
            : sym.uuid;

    std::ostringstream o;
    o << "\t(symbol\n";
    o << "\t\t(lib_id " << quote_kicad_string(sym.lib_id) << ")\n";
    o << "\t\t(at " << fmt_num(sym.x_mm) << " " << fmt_num(sym.y_mm) << " " << fmt_num(sym.angle_deg) << ")\n";
    if (!sym.mirror.empty()) {
        o << "\t\t(mirror " << sym.mirror << ")\n";
    }
    o << "\t\t(unit " << sym.unit << ")\n";
    o << "\t\t(exclude_from_sim " << (sym.exclude_from_sim ? "yes" : "no") << ")\n";
    o << "\t\t(in_bom " << (sym.in_bom ? "yes" : "no") << ")\n";
    o << "\t\t(on_board " << (sym.on_board ? "yes" : "no") << ")\n";
    o << "\t\t(dnp " << (sym.dnp ? "yes" : "no") << ")\n";
    o << "\t\t(uuid " << quote_kicad_string(sym_uuid) << ")\n";

    const bool power_sym = lib_sym.is_power || is_power_reference(sym.reference);

    SchematicProperty ref_p;
    ref_p.key = "Reference";
    ref_p.value = sym.reference;
    const bool rotated = sym.lib_id.starts_with("HyperRoute:") && !power_sym &&
                         std::fmod(std::abs(sym.angle_deg), 180.0) == 90;
    ref_p.x_mm = sym.x_mm + (rotated ? 5.08 : 2.54);
    if (rotated) ref_p.angle_deg = 90;
    ref_p.y_mm = sym.y_mm - 1.27;
    ref_p.hide = power_sym;
    emit_property(o, ref_p, "\t\t");

    SchematicProperty val_p;
    val_p.key = "Value";
    val_p.value = sym.value.empty() ? symbol_short_name(sym.lib_id) : sym.value;
    val_p.x_mm = ref_p.x_mm;
    if (rotated) val_p.angle_deg = 90;
    val_p.y_mm = sym.y_mm + (power_sym ? (val_p.value == "GND" ? 3.81 : -3.556) : 1.27);
    emit_property(o, val_p, "\t\t");

    SchematicProperty fp_p;
    fp_p.key = "Footprint";
    fp_p.value = sym.footprint;
    fp_p.x_mm = sym.x_mm;
    fp_p.y_mm = sym.y_mm;
    fp_p.hide = true;
    emit_property(o, fp_p, "\t\t");

    SchematicProperty ds_p;
    ds_p.key = "Datasheet";
    ds_p.value = sym.datasheet;
    ds_p.x_mm = sym.x_mm;
    ds_p.y_mm = sym.y_mm;
    ds_p.hide = true;
    emit_property(o, ds_p, "\t\t");

    SchematicProperty desc_p;
    desc_p.key = "Description";
    desc_p.value = sym.description.empty() ? lib_sym.description : sym.description;
    desc_p.x_mm = sym.x_mm;
    desc_p.y_mm = sym.y_mm;
    desc_p.hide = true;
    emit_property(o, desc_p, "\t\t");

    for (const auto& ep : sym.extra_properties) {
        emit_property(o, ep, "\t\t");
    }

    for (const auto& pin : lib_sym.pins) {
        if (pin.unit != sym.unit && pin.unit != 0) continue;
        const std::string pin_uuid =
            deterministic_schematic_uuid(sheet_scope, "pin|" + sym_uuid + "|" + pin.number);
        o << "\t\t(pin " << quote_kicad_string(pin.number) << "\n";
        o << "\t\t\t(uuid " << quote_kicad_string(pin_uuid) << ")\n";
        o << "\t\t)\n";
    }

    if (!instance_path.empty()) {
        o << "\t\t(instances\n";
        o << "\t\t\t(project " << quote_kicad_string(project_name) << "\n";
        const auto path = [&](std::string_view id, std::string_view ref) {
            o << "\t\t\t\t(path " << quote_kicad_string(id) << "\n";
            o << "\t\t\t\t\t(reference " << quote_kicad_string(ref) << ")\n";
            o << "\t\t\t\t\t(unit " << sym.unit << ")\n";
            o << "\t\t\t\t)\n";
        };
        if (sym.instance_references.empty()) path(instance_path, sym.reference);
        else for (const auto& [id, ref] : sym.instance_references) path(id, ref);
        o << "\t\t\t)\n";
        o << "\t\t)\n";
    }
    o << "\t)\n";
    return o.str();
}

std::string format_wire_sexpr(const SchematicWire& w, std::string_view scope, std::size_t idx) {
    const std::string uid = w.uuid.empty()
                                ? deterministic_schematic_uuid(
                                      scope, "wire|" + fmt_num(w.x1_mm) + "|" + fmt_num(w.y1_mm) + "|" +
                                                 fmt_num(w.x2_mm) + "|" + fmt_num(w.y2_mm) + "|" +
                                                 std::to_string(idx))
                                : w.uuid;
    std::ostringstream o;
    o << "\t(wire\n";
    o << "\t\t(pts\n";
    o << "\t\t\t(xy " << fmt_num(w.x1_mm) << " " << fmt_num(w.y1_mm) << ") (xy "
      << fmt_num(w.x2_mm) << " " << fmt_num(w.y2_mm) << ")\n";
    o << "\t\t)\n";
    o << "\t\t(stroke\n\t\t\t(width " << fmt_num(w.stroke_width_mm) << ")\n\t\t\t(type "
      << (w.stroke_type.empty() ? "default" : w.stroke_type) << ")\n\t\t)\n";
    o << "\t\t(uuid " << quote_kicad_string(uid) << ")\n";
    o << "\t)\n";
    return o.str();
}

std::string format_bus_sexpr(const SchematicBus& b, std::string_view scope, std::size_t idx) {
    const std::string uid = b.uuid.empty()
                                ? deterministic_schematic_uuid(
                                      scope, "bus|" + fmt_num(b.x1_mm) + "|" + fmt_num(b.y1_mm) + "|" +
                                                 fmt_num(b.x2_mm) + "|" + fmt_num(b.y2_mm) + "|" +
                                                 std::to_string(idx))
                                : b.uuid;
    std::ostringstream o;
    o << "\t(bus\n";
    o << "\t\t(pts\n";
    o << "\t\t\t(xy " << fmt_num(b.x1_mm) << " " << fmt_num(b.y1_mm) << ") (xy "
      << fmt_num(b.x2_mm) << " " << fmt_num(b.y2_mm) << ")\n";
    o << "\t\t)\n";
    o << "\t\t(stroke\n\t\t\t(width " << fmt_num(b.stroke_width_mm) << ")\n\t\t\t(type "
      << (b.stroke_type.empty() ? "default" : b.stroke_type) << ")\n\t\t)\n";
    o << "\t\t(uuid " << quote_kicad_string(uid) << ")\n";
    o << "\t)\n";
    return o.str();
}

std::string format_bus_entry_sexpr(const SchematicBusEntry& e, std::string_view scope, std::size_t idx) {
    const std::string uid = e.uuid.empty()
                                ? deterministic_schematic_uuid(
                                      scope, "bus_entry|" + fmt_num(e.x_mm) + "|" + fmt_num(e.y_mm) + "|" +
                                                 fmt_num(e.size_x_mm) + "|" + fmt_num(e.size_y_mm) + "|" +
                                                 std::to_string(idx))
                                : e.uuid;
    std::ostringstream o;
    o << "\t(bus_entry\n";
    o << "\t\t(at " << fmt_num(e.x_mm) << " " << fmt_num(e.y_mm) << ")\n";
    o << "\t\t(size " << fmt_num(e.size_x_mm) << " " << fmt_num(e.size_y_mm) << ")\n";
    o << "\t\t(stroke\n\t\t\t(width " << fmt_num(e.stroke_width_mm) << ")\n\t\t\t(type "
      << (e.stroke_type.empty() ? "default" : e.stroke_type) << ")\n\t\t)\n";
    o << "\t\t(uuid " << quote_kicad_string(uid) << ")\n";
    o << "\t)\n";
    return o.str();
}

std::string format_junction_sexpr(const SchematicJunction& j, std::string_view scope, std::size_t idx) {
    const std::string uid = j.uuid.empty()
                                ? deterministic_schematic_uuid(
                                      scope, "junction|" + fmt_num(j.x_mm) + "|" + fmt_num(j.y_mm) + "|" +
                                                 std::to_string(idx))
                                : j.uuid;
    std::ostringstream o;
    o << "\t(junction\n";
    o << "\t\t(at " << fmt_num(j.x_mm) << " " << fmt_num(j.y_mm) << ")\n";
    o << "\t\t(diameter " << fmt_num(j.diameter_mm) << ")\n";
    o << "\t\t(color 0 0 0 0)\n";
    o << "\t\t(uuid " << quote_kicad_string(uid) << ")\n";
    o << "\t)\n";
    return o.str();
}

std::string format_no_connect_sexpr(const SchematicNoConnect& nc, std::string_view scope, std::size_t idx) {
    const std::string uid = nc.uuid.empty()
                                ? deterministic_schematic_uuid(
                                      scope, "no_connect|" + fmt_num(nc.x_mm) + "|" + fmt_num(nc.y_mm) + "|" +
                                                 std::to_string(idx))
                                : nc.uuid;
    std::ostringstream o;
    o << "\t(no_connect\n";
    o << "\t\t(at " << fmt_num(nc.x_mm) << " " << fmt_num(nc.y_mm) << ")\n";
    o << "\t\t(uuid " << quote_kicad_string(uid) << ")\n";
    o << "\t)\n";
    return o.str();
}

std::string format_label_sexpr(const SchematicLabel& lbl, std::string_view scope, std::size_t idx) {
    const std::string uid = lbl.uuid.empty()
                                ? deterministic_schematic_uuid(
                                      scope, "label|" + lbl.text + "|" + fmt_num(lbl.x_mm) + "|" +
                                                 fmt_num(lbl.y_mm) + "|" + std::to_string(idx))
                                : lbl.uuid;
    std::ostringstream o;
    o << "\t(label " << quote_kicad_string(lbl.text) << "\n";
    o << "\t\t(at " << fmt_num(lbl.x_mm) << " " << fmt_num(lbl.y_mm) << " " << fmt_num(lbl.angle_deg) << ")\n";
    o << "\t\t(effects\n";
    o << "\t\t\t(font\n\t\t\t\t(size " << fmt_num(lbl.font_size_mm) << " " << fmt_num(lbl.font_size_mm) << ")\n\t\t\t)\n";
    if (!lbl.justify.empty()) {
        o << "\t\t\t(justify " << lbl.justify << ")\n";
    }
    o << "\t\t)\n";
    o << "\t\t(uuid " << quote_kicad_string(uid) << ")\n";
    o << "\t)\n";
    return o.str();
}

std::string format_global_label_sexpr(const SchematicGlobalLabel& lbl, std::string_view scope, std::size_t idx) {
    const std::string uid = lbl.uuid.empty()
                                ? deterministic_schematic_uuid(
                                      scope, "global_label|" + lbl.text + "|" + fmt_num(lbl.x_mm) + "|" +
                                                 fmt_num(lbl.y_mm) + "|" + std::to_string(idx))
                                : lbl.uuid;
    std::ostringstream o;
    o << "\t(global_label " << quote_kicad_string(lbl.text) << "\n";
    o << "\t\t(shape " << (lbl.shape.empty() ? "bidirectional" : lbl.shape) << ")\n";
    o << "\t\t(at " << fmt_num(lbl.x_mm) << " " << fmt_num(lbl.y_mm) << " " << fmt_num(lbl.angle_deg) << ")\n";
    o << "\t\t(effects\n";
    o << "\t\t\t(font\n\t\t\t\t(size " << fmt_num(lbl.font_size_mm) << " " << fmt_num(lbl.font_size_mm) << ")\n\t\t\t)\n";
    if (!lbl.justify.empty()) {
        o << "\t\t\t(justify " << lbl.justify << ")\n";
    }
    o << "\t\t)\n";
    o << "\t\t(uuid " << quote_kicad_string(uid) << ")\n";
    SchematicProperty ir;
    ir.key = "Intersheetrefs";
    ir.value = "${INTERSHEET_REFS}";
    ir.x_mm = lbl.x_mm;
    ir.y_mm = lbl.y_mm;
    ir.hide = true;
    emit_property(o, ir, "\t\t");
    o << "\t)\n";
    return o.str();
}

std::string format_hierarchical_label_sexpr(const SchematicHierarchicalLabel& lbl,
                                            std::string_view scope, std::size_t idx) {
    const std::string uid = lbl.uuid.empty()
                                ? deterministic_schematic_uuid(
                                      scope, "hlabel|" + lbl.text + "|" + fmt_num(lbl.x_mm) + "|" +
                                                 fmt_num(lbl.y_mm) + "|" + std::to_string(idx))
                                : lbl.uuid;
    std::ostringstream o;
    o << "\t(hierarchical_label " << quote_kicad_string(lbl.text) << "\n";
    o << "\t\t(shape " << (lbl.shape.empty() ? "bidirectional" : lbl.shape) << ")\n";
    o << "\t\t(at " << fmt_num(lbl.x_mm) << " " << fmt_num(lbl.y_mm) << " " << fmt_num(lbl.angle_deg) << ")\n";
    o << "\t\t(effects\n";
    o << "\t\t\t(font\n\t\t\t\t(size " << fmt_num(lbl.font_size_mm) << " " << fmt_num(lbl.font_size_mm) << ")\n\t\t\t)\n";
    if (!lbl.justify.empty()) {
        o << "\t\t\t(justify " << lbl.justify << ")\n";
    }
    o << "\t\t)\n";
    o << "\t\t(uuid " << quote_kicad_string(uid) << ")\n";
    o << "\t)\n";
    return o.str();
}

std::string format_sheet_pin_sexpr(const SchematicSheetPin& pin, std::string_view scope,
                                   std::string_view sheet_uid, std::size_t idx) {
    const std::string puid = pin.uuid.empty()
                                 ? deterministic_schematic_uuid(
                                       scope, "sheet_pin|" + std::string(sheet_uid) + "|" + pin.name + "|" +
                                                  std::to_string(idx))
                                 : pin.uuid;
    std::ostringstream o;
    o << "\t\t(pin " << quote_kicad_string(pin.name) << " "
      << (pin.shape.empty() ? "bidirectional" : pin.shape) << "\n";
    o << "\t\t\t(at " << fmt_num(pin.x_mm) << " " << fmt_num(pin.y_mm) << " " << fmt_num(pin.angle_deg) << ")\n";
    o << "\t\t\t(uuid " << quote_kicad_string(puid) << ")\n";
    o << "\t\t\t(effects\n";
    o << "\t\t\t\t(font\n\t\t\t\t\t(size " << fmt_num(pin.font_size_mm) << " " << fmt_num(pin.font_size_mm)
      << ")\n\t\t\t\t)\n";
    if (!pin.justify.empty()) {
        o << "\t\t\t\t(justify " << pin.justify << ")\n";
    }
    o << "\t\t\t)\n";
    o << "\t\t)\n";
    return o.str();
}

std::string format_subsheet_sexpr(const SchematicSubSheet& sh,
                                  std::string_view project_name,
                                  std::string_view parent_instance_path,
                                  std::string_view scope,
                                  std::size_t idx) {
    const std::string suid = sh.uuid.empty()
                                 ? deterministic_schematic_uuid(
                                       scope, "sheet|" + sh.sheetname + "|" + sh.sheetfile + "|" +
                                                  std::to_string(idx))
                                 : sh.uuid;
    std::ostringstream o;
    o << "\t(sheet\n";
    o << "\t\t(at " << fmt_num(sh.x_mm) << " " << fmt_num(sh.y_mm) << ")\n";
    o << "\t\t(size " << fmt_num(sh.width_mm) << " " << fmt_num(sh.height_mm) << ")\n";
    o << "\t\t(exclude_from_sim no)\n";
    o << "\t\t(in_bom yes)\n";
    o << "\t\t(on_board yes)\n";
    o << "\t\t(dnp no)\n";
    o << "\t\t(stroke\n\t\t\t(width 0.1524)\n\t\t\t(type solid)\n\t\t)\n";
    o << "\t\t(fill\n\t\t\t(color 0 0 0 0)\n\t\t)\n";
    o << "\t\t(uuid " << quote_kicad_string(suid) << ")\n";

    SchematicProperty sn;
    sn.key = "Sheetname";
    sn.value = sh.sheetname;
    sn.x_mm = sh.x_mm;
    sn.y_mm = sh.y_mm - 0.7116;
    sn.justify = "left bottom";
    emit_property(o, sn, "\t\t");

    SchematicProperty sf;
    sf.key = "Sheetfile";
    sf.value = sh.sheetfile;
    sf.x_mm = sh.x_mm;
    sf.y_mm = sh.y_mm + sh.height_mm + 0.5846;
    sf.justify = "left top";
    emit_property(o, sf, "\t\t");

    for (std::size_t pi = 0; pi < sh.pins.size(); ++pi) {
        o << format_sheet_pin_sexpr(sh.pins[pi], scope, suid, pi);
    }

    if (!parent_instance_path.empty()) {
        o << "\t\t(instances\n";
        o << "\t\t\t(project " << quote_kicad_string(project_name) << "\n";
        o << "\t\t\t\t(path " << quote_kicad_string(parent_instance_path) << "\n";
        o << "\t\t\t\t\t(page " << quote_kicad_string(sh.page.empty() ? "2" : sh.page) << ")\n";
        o << "\t\t\t\t)\n";
        o << "\t\t\t)\n";
        o << "\t\t)\n";
    }
    o << "\t)\n";
    return o.str();
}

// ---------------------------------------------------------------------------
// JSON helper getters (strict validation, unknown-key rejection)
// ---------------------------------------------------------------------------

void reject_unknown_keys(const JsonValue& obj, const std::set<std::string>& allowed,
                         std::string_view context) {
    for (const auto& [k, _] : obj.obj_val) {
        if (!allowed.count(k)) {
            throw std::invalid_argument("unknown JSON key '" + k + "' in " + std::string(context));
        }
    }
}

std::string get_str(const JsonValue& obj, const std::string& key, std::string def = "",
                    bool required = false) {
    auto it = obj.obj_val.find(key);
    if (it == obj.obj_val.end()) {
        if (required) throw std::invalid_argument("missing required string key '" + key + "'");
        return def;
    }
    if (it->second.kind != JsonValue::Kind::String) {
        throw std::invalid_argument("key '" + key + "' must be a string");
    }
    return it->second.str_val;
}

double get_num(const JsonValue& obj, const std::string& key, double def = 0.0, bool required = false) {
    auto it = obj.obj_val.find(key);
    if (it == obj.obj_val.end()) {
        if (required) throw std::invalid_argument("missing required number key '" + key + "'");
        return def;
    }
    if (it->second.kind != JsonValue::Kind::Number) {
        throw std::invalid_argument("key '" + key + "' must be a number");
    }
    return it->second.num_val;
}

bool get_bool(const JsonValue& obj, const std::string& key, bool def = false) {
    auto it = obj.obj_val.find(key);
    if (it == obj.obj_val.end()) return def;
    if (it->second.kind != JsonValue::Kind::Bool) {
        throw std::invalid_argument("key '" + key + "' must be a boolean");
    }
    return it->second.bool_val;
}

std::optional<std::string> get_opt_str(const JsonValue& obj, const std::string& key) {
    auto it = obj.obj_val.find(key);
    if (it == obj.obj_val.end()) return std::nullopt;
    if (it->second.kind != JsonValue::Kind::String) {
        throw std::invalid_argument("key '" + key + "' must be a string");
    }
    return it->second.str_val;
}

std::optional<double> get_opt_num(const JsonValue& obj, const std::string& key) {
    auto it = obj.obj_val.find(key);
    if (it == obj.obj_val.end()) return std::nullopt;
    if (it->second.kind != JsonValue::Kind::Number) {
        throw std::invalid_argument("key '" + key + "' must be a number");
    }
    return it->second.num_val;
}

std::optional<bool> get_opt_bool(const JsonValue& obj, const std::string& key) {
    auto it = obj.obj_val.find(key);
    if (it == obj.obj_val.end()) return std::nullopt;
    if (it->second.kind != JsonValue::Kind::Bool) {
        throw std::invalid_argument("key '" + key + "' must be a boolean");
    }
    return it->second.bool_val;
}

SchematicLibSymbol parse_lib_symbol_json(const JsonValue& v) {
    if (v.kind != JsonValue::Kind::Object) throw std::invalid_argument("lib_symbol entry must be an object");
    reject_unknown_keys(
        v,
        {"lib_id", "ref_prefix", "default_value", "default_footprint", "description", "is_power",
         "power_scope", "in_bom", "on_board", "exclude_from_sim", "hide_pin_numbers",
         "hide_pin_names", "pin_names_offset_mm", "rectangles", "polylines", "pins"},
        "lib_symbol");
    SchematicLibSymbol s;
    s.lib_id = get_str(v, "lib_id", "", true);
    s.ref_prefix = get_str(v, "ref_prefix", "U");
    s.default_value = get_str(v, "default_value", "");
    s.default_footprint = get_str(v, "default_footprint", "");
    s.description = get_str(v, "description", "");
    s.is_power = get_bool(v, "is_power", false);
    s.power_scope = get_str(v, "power_scope", "global");
    s.in_bom = get_bool(v, "in_bom", true);
    s.on_board = get_bool(v, "on_board", true);
    s.exclude_from_sim = get_bool(v, "exclude_from_sim", false);
    s.hide_pin_numbers = get_bool(v, "hide_pin_numbers", false);
    s.hide_pin_names = get_bool(v, "hide_pin_names", false);
    s.pin_names_offset_mm = get_num(v, "pin_names_offset_mm", 0.508);

    if (auto it = v.obj_val.find("rectangles"); it != v.obj_val.end()) {
        if (it->second.kind != JsonValue::Kind::Array) throw std::invalid_argument("rectangles must be an array");
        for (const auto& rv : it->second.arr_val) {
            if (rv.kind != JsonValue::Kind::Object) throw std::invalid_argument("rectangle must be an object");
            reject_unknown_keys(rv, {"start_x_mm", "start_y_mm", "end_x_mm", "end_y_mm", "stroke_width_mm", "fill_type"},
                                "lib_symbol.rectangle");
            SchematicLibRect r;
            r.start_x_mm = get_num(rv, "start_x_mm", 0.0, true);
            r.start_y_mm = get_num(rv, "start_y_mm", 0.0, true);
            r.end_x_mm = get_num(rv, "end_x_mm", 0.0, true);
            r.end_y_mm = get_num(rv, "end_y_mm", 0.0, true);
            r.stroke_width_mm = get_num(rv, "stroke_width_mm", 0.254);
            r.fill_type = get_str(rv, "fill_type", "none");
            s.rectangles.push_back(std::move(r));
        }
    }
    if (auto it = v.obj_val.find("polylines"); it != v.obj_val.end()) {
        if (it->second.kind != JsonValue::Kind::Array) throw std::invalid_argument("polylines must be an array");
        for (const auto& pv : it->second.arr_val) {
            if (pv.kind != JsonValue::Kind::Object) throw std::invalid_argument("polyline must be an object");
            reject_unknown_keys(pv, {"pts_mm", "stroke_width_mm", "fill_type"}, "lib_symbol.polyline");
            SchematicLibPolyline pl;
            pl.stroke_width_mm = get_num(pv, "stroke_width_mm", 0.254);
            pl.fill_type = get_str(pv, "fill_type", "none");
            auto pit = pv.obj_val.find("pts_mm");
            if (pit == pv.obj_val.end() || pit->second.kind != JsonValue::Kind::Array) {
                throw std::invalid_argument("polyline.pts_mm must be an array");
            }
            for (const auto& pt : pit->second.arr_val) {
                if (pt.kind != JsonValue::Kind::Array || pt.arr_val.size() != 2 ||
                    pt.arr_val[0].kind != JsonValue::Kind::Number ||
                    pt.arr_val[1].kind != JsonValue::Kind::Number) {
                    throw std::invalid_argument("polyline point must be [x, y]");
                }
                pl.pts_mm.emplace_back(pt.arr_val[0].num_val, pt.arr_val[1].num_val);
            }
            s.polylines.push_back(std::move(pl));
        }
    }
    if (auto it = v.obj_val.find("pins"); it != v.obj_val.end()) {
        if (it->second.kind != JsonValue::Kind::Array) throw std::invalid_argument("pins must be an array");
        for (const auto& pv : it->second.arr_val) {
            if (pv.kind != JsonValue::Kind::Object) throw std::invalid_argument("pin must be an object");
            reject_unknown_keys(
                pv,
                {"number", "name", "electrical_type", "graphic_style", "at_x_mm", "at_y_mm",
                 "angle_deg", "length_mm", "hide", "unit"},
                "lib_symbol.pin");
            SchematicLibPin p;
            p.number = get_str(pv, "number", "", true);
            p.name = get_str(pv, "name", "");
            p.electrical_type = get_str(pv, "electrical_type", "passive");
            p.graphic_style = get_str(pv, "graphic_style", "line");
            p.at_x_mm = get_num(pv, "at_x_mm", 0.0, true);
            p.at_y_mm = get_num(pv, "at_y_mm", 0.0, true);
            p.angle_deg = get_num(pv, "angle_deg", 0.0);
            p.length_mm = get_num(pv, "length_mm", 2.54);
            p.hide = get_bool(pv, "hide", false);
            p.unit = static_cast<int>(std::llround(get_num(pv, "unit", 1.0)));
            s.pins.push_back(std::move(p));
        }
    }
    return s;
}

SchematicSymbol parse_symbol_json(const JsonValue& v) {
    if (v.kind != JsonValue::Kind::Object) throw std::invalid_argument("symbol entry must be an object");
    reject_unknown_keys(
        v,
        {"lib_id", "reference", "value", "footprint", "datasheet", "description", "x_mm", "y_mm",
         "angle_deg", "mirror", "unit", "in_bom", "on_board", "exclude_from_sim", "dnp", "uuid",
         "properties"},
        "symbol");
    SchematicSymbol s;
    s.lib_id = get_str(v, "lib_id", "", true);
    s.reference = get_str(v, "reference", "", true);
    s.value = get_str(v, "value", "");
    s.footprint = get_str(v, "footprint", "");
    s.datasheet = get_str(v, "datasheet", "");
    s.description = get_str(v, "description", "");
    s.x_mm = get_num(v, "x_mm", 0.0, true);
    s.y_mm = get_num(v, "y_mm", 0.0, true);
    s.angle_deg = get_num(v, "angle_deg", 0.0);
    s.mirror = get_str(v, "mirror", "");
    if (!s.mirror.empty() && s.mirror != "x" && s.mirror != "y") {
        throw std::invalid_argument("symbol mirror must be '', 'x', or 'y'");
    }
    s.unit = static_cast<int>(std::llround(get_num(v, "unit", 1.0)));
    s.in_bom = get_bool(v, "in_bom", true);
    s.on_board = get_bool(v, "on_board", true);
    s.exclude_from_sim = get_bool(v, "exclude_from_sim", false);
    s.dnp = get_bool(v, "dnp", false);
    s.uuid = get_str(v, "uuid", "");
    if (auto it = v.obj_val.find("properties"); it != v.obj_val.end()) {
        if (it->second.kind != JsonValue::Kind::Object) {
            throw std::invalid_argument("symbol.properties must be an object");
        }
        for (const auto& [pk, pv] : it->second.obj_val) {
            if (pv.kind != JsonValue::Kind::String) {
                throw std::invalid_argument("symbol property '" + pk + "' must be a string");
            }
            SchematicProperty p;
            p.key = pk;
            p.value = pv.str_val;
            p.x_mm = s.x_mm;
            p.y_mm = s.y_mm;
            p.hide = true;
            s.extra_properties.push_back(std::move(p));
        }
    }
    return s;
}

SchematicWire parse_wire_json(const JsonValue& v) {
    if (v.kind != JsonValue::Kind::Object) throw std::invalid_argument("wire must be an object");
    reject_unknown_keys(v, {"x1_mm", "y1_mm", "x2_mm", "y2_mm", "stroke_width_mm", "stroke_type", "uuid"}, "wire");
    SchematicWire w;
    w.x1_mm = get_num(v, "x1_mm", 0.0, true);
    w.y1_mm = get_num(v, "y1_mm", 0.0, true);
    w.x2_mm = get_num(v, "x2_mm", 0.0, true);
    w.y2_mm = get_num(v, "y2_mm", 0.0, true);
    w.stroke_width_mm = get_num(v, "stroke_width_mm", 0.0);
    w.stroke_type = get_str(v, "stroke_type", "default");
    w.uuid = get_str(v, "uuid", "");
    return w;
}

SchematicBus parse_bus_json(const JsonValue& v) {
    if (v.kind != JsonValue::Kind::Object) throw std::invalid_argument("bus must be an object");
    reject_unknown_keys(v, {"x1_mm", "y1_mm", "x2_mm", "y2_mm", "stroke_width_mm", "stroke_type", "uuid"}, "bus");
    SchematicBus b;
    b.x1_mm = get_num(v, "x1_mm", 0.0, true);
    b.y1_mm = get_num(v, "y1_mm", 0.0, true);
    b.x2_mm = get_num(v, "x2_mm", 0.0, true);
    b.y2_mm = get_num(v, "y2_mm", 0.0, true);
    b.stroke_width_mm = get_num(v, "stroke_width_mm", 0.0);
    b.stroke_type = get_str(v, "stroke_type", "default");
    b.uuid = get_str(v, "uuid", "");
    return b;
}

SchematicBusEntry parse_bus_entry_json(const JsonValue& v) {
    if (v.kind != JsonValue::Kind::Object) throw std::invalid_argument("bus_entry must be an object");
    reject_unknown_keys(v, {"x_mm", "y_mm", "size_x_mm", "size_y_mm", "stroke_width_mm", "stroke_type", "uuid"},
                        "bus_entry");
    SchematicBusEntry e;
    e.x_mm = get_num(v, "x_mm", 0.0, true);
    e.y_mm = get_num(v, "y_mm", 0.0, true);
    e.size_x_mm = get_num(v, "size_x_mm", 2.54);
    e.size_y_mm = get_num(v, "size_y_mm", 2.54);
    e.stroke_width_mm = get_num(v, "stroke_width_mm", 0.0);
    e.stroke_type = get_str(v, "stroke_type", "default");
    e.uuid = get_str(v, "uuid", "");
    return e;
}

SchematicJunction parse_junction_json(const JsonValue& v) {
    if (v.kind != JsonValue::Kind::Object) throw std::invalid_argument("junction must be an object");
    reject_unknown_keys(v, {"x_mm", "y_mm", "diameter_mm", "uuid"}, "junction");
    SchematicJunction j;
    j.x_mm = get_num(v, "x_mm", 0.0, true);
    j.y_mm = get_num(v, "y_mm", 0.0, true);
    j.diameter_mm = get_num(v, "diameter_mm", 0.0);
    j.uuid = get_str(v, "uuid", "");
    return j;
}

SchematicNoConnect parse_no_connect_json(const JsonValue& v) {
    if (v.kind != JsonValue::Kind::Object) throw std::invalid_argument("no_connect must be an object");
    reject_unknown_keys(v, {"x_mm", "y_mm", "uuid"}, "no_connect");
    SchematicNoConnect nc;
    nc.x_mm = get_num(v, "x_mm", 0.0, true);
    nc.y_mm = get_num(v, "y_mm", 0.0, true);
    nc.uuid = get_str(v, "uuid", "");
    return nc;
}

SchematicLabel parse_label_json(const JsonValue& v) {
    if (v.kind != JsonValue::Kind::Object) throw std::invalid_argument("label must be an object");
    reject_unknown_keys(v, {"text", "x_mm", "y_mm", "angle_deg", "font_size_mm", "justify", "uuid"}, "label");
    SchematicLabel l;
    l.text = get_str(v, "text", "", true);
    l.x_mm = get_num(v, "x_mm", 0.0, true);
    l.y_mm = get_num(v, "y_mm", 0.0, true);
    l.angle_deg = get_num(v, "angle_deg", 0.0);
    l.font_size_mm = get_num(v, "font_size_mm", 1.27);
    l.justify = get_str(v, "justify", "left bottom");
    l.uuid = get_str(v, "uuid", "");
    return l;
}

SchematicGlobalLabel parse_global_label_json(const JsonValue& v) {
    if (v.kind != JsonValue::Kind::Object) throw std::invalid_argument("global_label must be an object");
    reject_unknown_keys(v, {"text", "shape", "x_mm", "y_mm", "angle_deg", "font_size_mm", "justify", "uuid"},
                        "global_label");
    SchematicGlobalLabel l;
    l.text = get_str(v, "text", "", true);
    l.shape = get_str(v, "shape", "bidirectional");
    l.x_mm = get_num(v, "x_mm", 0.0, true);
    l.y_mm = get_num(v, "y_mm", 0.0, true);
    l.angle_deg = get_num(v, "angle_deg", 0.0);
    l.font_size_mm = get_num(v, "font_size_mm", 1.27);
    l.justify = get_str(v, "justify", "left");
    l.uuid = get_str(v, "uuid", "");
    return l;
}

SchematicHierarchicalLabel parse_hlabel_json(const JsonValue& v) {
    if (v.kind != JsonValue::Kind::Object) throw std::invalid_argument("hierarchical_label must be an object");
    reject_unknown_keys(v, {"text", "shape", "x_mm", "y_mm", "angle_deg", "font_size_mm", "justify", "uuid"},
                        "hierarchical_label");
    SchematicHierarchicalLabel l;
    l.text = get_str(v, "text", "", true);
    l.shape = get_str(v, "shape", "bidirectional");
    l.x_mm = get_num(v, "x_mm", 0.0, true);
    l.y_mm = get_num(v, "y_mm", 0.0, true);
    l.angle_deg = get_num(v, "angle_deg", 0.0);
    l.font_size_mm = get_num(v, "font_size_mm", 1.27);
    l.justify = get_str(v, "justify", "left");
    l.uuid = get_str(v, "uuid", "");
    return l;
}

SchematicSheetPin parse_sheet_pin_json(const JsonValue& v) {
    if (v.kind != JsonValue::Kind::Object) throw std::invalid_argument("sheet pin must be an object");
    reject_unknown_keys(v, {"name", "shape", "x_mm", "y_mm", "angle_deg", "font_size_mm", "justify", "uuid"},
                        "sheet.pin");
    SchematicSheetPin p;
    p.name = get_str(v, "name", "", true);
    p.shape = get_str(v, "shape", "bidirectional");
    p.x_mm = get_num(v, "x_mm", 0.0, true);
    p.y_mm = get_num(v, "y_mm", 0.0, true);
    p.angle_deg = get_num(v, "angle_deg", 180.0);
    p.font_size_mm = get_num(v, "font_size_mm", 1.27);
    p.justify = get_str(v, "justify", "left");
    p.uuid = get_str(v, "uuid", "");
    return p;
}

SchematicSubSheet parse_subsheet_json(const JsonValue& v) {
    if (v.kind != JsonValue::Kind::Object) throw std::invalid_argument("sub_sheet must be an object");
    reject_unknown_keys(
        v, {"sheetname", "sheetfile", "x_mm", "y_mm", "width_mm", "height_mm", "page", "uuid", "pins"},
        "sub_sheet");
    SchematicSubSheet s;
    s.sheetname = get_str(v, "sheetname", "", true);
    s.sheetfile = get_str(v, "sheetfile", "", true);
    if (!is_safe_relative_sheet_path(s.sheetfile)) {
        throw std::invalid_argument("unsafe sheetfile path: " + s.sheetfile);
    }
    s.x_mm = get_num(v, "x_mm", 0.0, true);
    s.y_mm = get_num(v, "y_mm", 0.0, true);
    s.width_mm = get_num(v, "width_mm", 30.48);
    s.height_mm = get_num(v, "height_mm", 20.32);
    s.page = get_str(v, "page", "2");
    s.uuid = get_str(v, "uuid", "");
    if (auto it = v.obj_val.find("pins"); it != v.obj_val.end()) {
        if (it->second.kind != JsonValue::Kind::Array) throw std::invalid_argument("sub_sheet.pins must be an array");
        for (const auto& pv : it->second.arr_val) {
            s.pins.push_back(parse_sheet_pin_json(pv));
        }
    }
    return s;
}

SchematicSheetSpec parse_sheet_spec_json(const JsonValue& v) {
    if (v.kind != JsonValue::Kind::Object) throw std::invalid_argument("sheet spec must be an object");
    reject_unknown_keys(
        v,
        {"file_name", "paper", "uuid", "title_block", "lib_symbols", "symbols", "wires", "buses",
         "bus_entries", "junctions", "no_connects", "labels", "global_labels",
         "hierarchical_labels", "sub_sheets"},
        "sheet");
    SchematicSheetSpec sh;
    sh.file_name = get_str(v, "file_name", "schematic.kicad_sch");
    if (!is_safe_relative_sheet_path(sh.file_name)) {
        throw std::invalid_argument("unsafe sheet file_name: " + sh.file_name);
    }
    sh.paper = get_str(v, "paper", "A4");
    sh.uuid = get_str(v, "uuid", "");
    if (auto it = v.obj_val.find("title_block"); it != v.obj_val.end()) {
        if (it->second.kind != JsonValue::Kind::Object) throw std::invalid_argument("title_block must be an object");
        reject_unknown_keys(it->second, {"title", "date", "rev", "company"}, "title_block");
        sh.title_block.title = get_str(it->second, "title", "");
        sh.title_block.date = get_str(it->second, "date", "");
        sh.title_block.rev = get_str(it->second, "rev", "");
        sh.title_block.company = get_str(it->second, "company", "");
    }
    auto parse_arr = [&](const std::string& key, auto fn) {
        auto it = v.obj_val.find(key);
        if (it == v.obj_val.end()) return;
        if (it->second.kind != JsonValue::Kind::Array) {
            throw std::invalid_argument("key '" + key + "' must be an array");
        }
        for (const auto& elem : it->second.arr_val) fn(elem);
    };
    parse_arr("lib_symbols", [&](const JsonValue& e) { sh.lib_symbols.push_back(parse_lib_symbol_json(e)); });
    parse_arr("symbols", [&](const JsonValue& e) { sh.symbols.push_back(parse_symbol_json(e)); });
    parse_arr("wires", [&](const JsonValue& e) { sh.wires.push_back(parse_wire_json(e)); });
    parse_arr("buses", [&](const JsonValue& e) { sh.buses.push_back(parse_bus_json(e)); });
    parse_arr("bus_entries", [&](const JsonValue& e) { sh.bus_entries.push_back(parse_bus_entry_json(e)); });
    parse_arr("junctions", [&](const JsonValue& e) { sh.junctions.push_back(parse_junction_json(e)); });
    parse_arr("no_connects", [&](const JsonValue& e) { sh.no_connects.push_back(parse_no_connect_json(e)); });
    parse_arr("labels", [&](const JsonValue& e) { sh.labels.push_back(parse_label_json(e)); });
    parse_arr("global_labels", [&](const JsonValue& e) { sh.global_labels.push_back(parse_global_label_json(e)); });
    parse_arr("hierarchical_labels", [&](const JsonValue& e) { sh.hierarchical_labels.push_back(parse_hlabel_json(e)); });
    parse_arr("sub_sheets", [&](const JsonValue& e) { sh.sub_sheets.push_back(parse_subsheet_json(e)); });
    return sh;
}

// ---------------------------------------------------------------------------
// S-expression query helpers for reading/patching .kicad_sch and .kicad_pcb
// ---------------------------------------------------------------------------

std::string node_uuid(const KiCadSExpr& node) {
    if (const auto* u = node.find("uuid")) {
        if (u->size() >= 2 && !u->items[1].is_list) return u->items[1].atom;
    }
    if (const auto* t = node.find("tstamp")) {
        if (t->size() >= 2 && !t->items[1].is_list) return t->items[1].atom;
    }
    return "";
}

const KiCadSExpr* find_property_node(const KiCadSExpr& node, std::string_view key) {
    for (const auto* p : node.find_all("property")) {
        if (p->size() >= 3 && !p->items[1].is_list && p->items[1].atom == key) {
            return p;
        }
    }
    return nullptr;
}

std::string property_value(const KiCadSExpr& node, std::string_view key) {
    if (const auto* p = find_property_node(node, key)) {
        return p->items[2].atom;
    }
    return "";
}

struct ByteSpanPatch {
    std::size_t start = 0;
    std::size_t end = 0;
    std::string replacement;
};

std::pair<std::size_t, std::size_t> line_trim_span(std::string_view raw, std::size_t s, std::size_t e) {
    std::size_t ls = s;
    while (ls > 0 && (raw[ls - 1] == ' ' || raw[ls - 1] == '\t')) --ls;
    const bool at_line_start = (ls == 0 || raw[ls - 1] == '\n');
    std::size_t le = e;
    while (le < raw.size() && (raw[le] == ' ' || raw[le] == '\t')) ++le;
    bool at_line_end = false;
    if (le + 1 < raw.size() && raw[le] == '\r' && raw[le + 1] == '\n') {
        le += 2;
        at_line_end = true;
    } else if (le < raw.size() && raw[le] == '\n') {
        le += 1;
        at_line_end = true;
    }
    if (at_line_start && at_line_end) return {ls, le};
    return {s, e};
}

std::string apply_byte_patches(std::string_view raw, std::vector<ByteSpanPatch>& patches) {
    if (patches.empty()) return std::string(raw);
    std::stable_sort(patches.begin(), patches.end(), [](const ByteSpanPatch& a, const ByteSpanPatch& b) {
        if (a.start != b.start) return a.start < b.start;
        return a.end < b.end;
    });
    for (std::size_t i = 1; i < patches.size(); ++i) {
        if (patches[i].start < patches[i - 1].end) {
            throw std::invalid_argument("overlapping byte-span patches");
        }
    }
    std::string out;
    out.reserve(raw.size() + 256);
    std::size_t cursor = 0;
    for (const auto& p : patches) {
        out.append(raw, cursor, p.start - cursor);
        out.append(p.replacement);
        cursor = p.end;
    }
    out.append(raw, cursor, raw.size() - cursor);
    return out;
}

// Parse a (lib_symbols (symbol ...)) node into a SchematicLibSymbol for netlist extraction.
SchematicLibSymbol parse_sexpr_lib_symbol(const KiCadSExpr& sym_node) {
    SchematicLibSymbol out;
    if (sym_node.size() >= 2 && !sym_node.items[1].is_list) {
        out.lib_id = sym_node.items[1].atom;
    }
    out.is_power = (sym_node.find("power") != nullptr);
    out.ref_prefix = property_value(sym_node, "Reference");
    out.default_value = property_value(sym_node, "Value");
    out.default_footprint = property_value(sym_node, "Footprint");
    out.description = property_value(sym_node, "Description");
    if (const auto* ob = sym_node.find("on_board")) {
        if (ob->size() >= 2 && ob->items[1].atom == "no") out.on_board = false;
    }
    if (const auto* ib = sym_node.find("in_bom")) {
        if (ib->size() >= 2 && ib->items[1].atom == "no") out.in_bom = false;
    }
    for (const auto* sub : sym_node.find_all("symbol")) {
        int unit_num = 1;
        if (sub->size() >= 2 && !sub->items[1].is_list) {
            const std::string& sub_name = sub->items[1].atom;
            // Format "<name>_<unit>_<style>"
            const std::size_t last_us = sub_name.rfind('_');
            if (last_us != std::string::npos && last_us > 0) {
                const std::size_t prev_us = sub_name.rfind('_', last_us - 1);
                if (prev_us != std::string::npos) {
                    const std::string ustr = sub_name.substr(prev_us + 1, last_us - prev_us - 1);
                    if (!ustr.empty() && std::all_of(ustr.begin(), ustr.end(),
                                                     [](unsigned char c) { return std::isdigit(c) != 0; })) {
                        unit_num = std::stoi(ustr);
                    }
                }
            }
        }
        for (const auto* pnode : sub->find_all("pin")) {
            SchematicLibPin pin;
            pin.unit = unit_num;
            if (pnode->size() >= 2 && !pnode->items[1].is_list) pin.electrical_type = pnode->items[1].atom;
            if (pnode->size() >= 3 && !pnode->items[2].is_list) pin.graphic_style = pnode->items[2].atom;
            if (const auto* at = pnode->find("at")) {
                if (at->size() >= 3) {
                    pin.at_x_mm = at->number_at(1);
                    pin.at_y_mm = at->number_at(2);
                }
                if (at->size() >= 4) pin.angle_deg = at->number_at(3);
            }
            if (const auto* len = pnode->find("length")) {
                if (len->size() >= 2) pin.length_mm = len->number_at(1);
            }
            if (const auto* nm = pnode->find("name")) {
                if (nm->size() >= 2 && !nm->items[1].is_list) pin.name = nm->items[1].atom;
            }
            if (const auto* num = pnode->find("number")) {
                if (num->size() >= 2 && !num->items[1].is_list) pin.number = num->items[1].atom;
            }
            out.pins.push_back(std::move(pin));
        }
    }
    return out;
}

// ---------------------------------------------------------------------------
// Disjoint-set union for schematic connectivity
// ---------------------------------------------------------------------------

struct Dsu {
    std::vector<int> parent;

    int make_set() {
        const int id = static_cast<int>(parent.size());
        parent.push_back(id);
        return id;
    }

    int find(int x) {
        while (parent[static_cast<std::size_t>(x)] != x) {
            parent[static_cast<std::size_t>(x)] =
                parent[static_cast<std::size_t>(parent[static_cast<std::size_t>(x)])];
            x = parent[static_cast<std::size_t>(x)];
        }
        return x;
    }

    void unite(int a, int b) {
        a = find(a);
        b = find(b);
        if (a != b) parent[static_cast<std::size_t>(b)] = a;
    }
};

// ---------------------------------------------------------------------------
// Footprint synthesizer for forward sync added components
// ---------------------------------------------------------------------------

struct BoardBBox {
    bool valid = false;
    double min_x = 0.0;
    double min_y = 0.0;
    double max_x = 0.0;
    double max_y = 0.0;
};

BoardBBox compute_edge_cuts_bbox(const KiCadPcb& pcb) {
    BoardBBox bb;
    auto add_pt = [&](double x, double y) {
        if (!bb.valid) {
            bb.valid = true;
            bb.min_x = bb.max_x = x;
            bb.min_y = bb.max_y = y;
        } else {
            bb.min_x = std::min(bb.min_x, x);
            bb.max_x = std::max(bb.max_x, x);
            bb.min_y = std::min(bb.min_y, y);
            bb.max_y = std::max(bb.max_y, y);
        }
    };
    for (std::size_t i = 1; i < pcb.root.size(); ++i) {
        const auto& item = pcb.root.items[i];
        if (!item.is_list) continue;
        const std::string& h = item.head();
        if (h != "gr_line" && h != "gr_rect" && h != "gr_poly" && h != "gr_arc" && h != "gr_circle") continue;
        const auto* lay = item.find("layer");
        if (!lay || lay->size() < 2 || lay->items[1].atom != "Edge.Cuts") continue;
        if (const auto* st = item.find("start"); st && st->size() >= 3) {
            add_pt(st->number_at(1), st->number_at(2));
        }
        if (const auto* en = item.find("end"); en && en->size() >= 3) {
            add_pt(en->number_at(1), en->number_at(2));
        }
        if (const auto* pts = item.find("pts")) {
            for (const auto* xy : pts->find_all("xy")) {
                if (xy->size() >= 3) add_pt(xy->number_at(1), xy->number_at(2));
            }
        }
    }
    return bb;
}

struct RectMm {
    double min_x = 0.0;
    double min_y = 0.0;
    double max_x = 0.0;
    double max_y = 0.0;
};

bool rects_overlap(const RectMm& a, const RectMm& b, double margin) {
    return !(a.max_x + margin < b.min_x || b.max_x + margin < a.min_x ||
             a.max_y + margin < b.min_y || b.max_y + margin < a.min_y);
}

std::vector<RectMm> collect_pcb_obstacles_mm(const KiCadPcb& pcb) {
    std::vector<RectMm> obs;
    for (const auto& fp : pcb.footprints) {
        double min_x = fp.position_um.x * 0.001 - 1.5;
        double max_x = fp.position_um.x * 0.001 + 1.5;
        double min_y = fp.position_um.y * 0.001 - 1.5;
        double max_y = fp.position_um.y * 0.001 + 1.5;
        for (const auto& pad : fp.pads) {
            const double px = pad.position_um.x * 0.001;
            const double py = pad.position_um.y * 0.001;
            const double rx = std::max(pad.size_um.x, pad.size_um.y) * 0.0005 + 0.5;
            min_x = std::min(min_x, px - rx);
            max_x = std::max(max_x, px + rx);
            min_y = std::min(min_y, py - rx);
            max_y = std::max(max_y, py + rx);
        }
        obs.push_back({min_x, min_y, max_x, max_y});
    }
    for (const auto& seg : pcb.segments) {
        const double hw = seg.width_um * 0.0005 + 0.5;
        obs.push_back({std::min(seg.start_um.x, seg.end_um.x) * 0.001 - hw,
                       std::min(seg.start_um.y, seg.end_um.y) * 0.001 - hw,
                       std::max(seg.start_um.x, seg.end_um.x) * 0.001 + hw,
                       std::max(seg.start_um.y, seg.end_um.y) * 0.001 + hw});
    }
    for (const auto& via : pcb.vias) {
        const double hr = via.size_um * 0.0005 + 0.5;
        obs.push_back({via.position_um.x * 0.001 - hr, via.position_um.y * 0.001 - hr,
                       via.position_um.x * 0.001 + hr, via.position_um.y * 0.001 + hr});
    }
    return obs;
}

std::pair<double, double> choose_new_footprint_xy(const KiCadPcb& pcb,
                                                  const std::vector<RectMm>& obstacles,
                                                  double half_w, double half_h,
                                                  std::size_t add_index) {
    const BoardBBox bb = compute_edge_cuts_bbox(pcb);
    const double edge_margin = 2.0;
    const double obs_margin = 1.0;
    if (bb.valid && (bb.max_x - bb.min_x) > 2.0 * (edge_margin + half_w) &&
        (bb.max_y - bb.min_y) > 2.0 * (edge_margin + half_h)) {
        const double x0 = std::ceil(bb.min_x + edge_margin + half_w);
        const double x1 = std::floor(bb.max_x - edge_margin - half_w);
        const double y0 = std::ceil(bb.min_y + edge_margin + half_h);
        const double y1 = std::floor(bb.max_y - edge_margin - half_h);
        for (double y = y0; y <= y1 + 1e-6; y += 1.0) {
            for (double x = x0; x <= x1 + 1e-6; x += 1.0) {
                const RectMm cand{x - half_w, y - half_h, x + half_w, y + half_h};
                bool blocked = false;
                for (const auto& o : obstacles) {
                    if (rects_overlap(cand, o, obs_margin)) {
                        blocked = true;
                        break;
                    }
                }
                if (!blocked) return {x, y};
            }
        }
        return {bb.max_x + 5.0 + half_w, bb.min_y + 3.0 + static_cast<double>(add_index) * (2.0 * half_h + 3.0)};
    }
    return {10.0 + static_cast<double>(add_index) * (2.0 * half_w + 4.0), 10.0};
}

std::string format_added_footprint_sexpr(const SchematicComponent& comp,
                                         double x_mm, double y_mm, double angle_deg,
                                         bool uses_named_nets,
                                         const std::map<std::string, int>& net_ids,
                                         std::string_view indent, std::string_view nl) {
    const std::string fp_id = comp.footprint.empty() ? "Resistor_SMD:R_0805_2012Metric" : comp.footprint;
    const std::string fp_uuid =
        deterministic_schematic_uuid("pcb_fp", comp.path + "|" + comp.reference + "|" + fp_id);

    const std::size_t n_pins = std::max<std::size_t>(1, comp.pins.size());
    const bool two_pad_smd = (n_pins == 2 && fp_id.find("THT") == std::string::npos &&
                              fp_id.find("PinHeader") == std::string::npos);

    double pad_w = 1.0;
    double pad_h = 1.3;
    double pad_pitch = 1.9;
    if (fp_id.find("0603") != std::string::npos) {
        pad_w = 0.8;
        pad_h = 0.95;
        pad_pitch = 1.65;
    } else if (fp_id.find("0402") != std::string::npos) {
        pad_w = 0.54;
        pad_h = 0.64;
        pad_pitch = 1.02;
    } else if (fp_id.find("1206") != std::string::npos) {
        pad_w = 1.15;
        pad_h = 1.8;
        pad_pitch = 2.95;
    }

    const double body_hw = two_pad_smd ? (pad_pitch * 0.5 + pad_w * 0.5) : (static_cast<double>(n_pins - 1) * 1.27 + 1.0);
    const double body_hh = two_pad_smd ? (pad_h * 0.5) : 1.0;
    const double crtyd_hw = body_hw + 0.35;
    const double crtyd_hh = body_hh + 0.35;

    std::ostringstream o;
    o << indent << "(footprint " << quote_kicad_string(fp_id) << nl;
    o << indent << "\t(layer \"F.Cu\")" << nl;
    o << indent << "\t(uuid " << quote_kicad_string(fp_uuid) << ")" << nl;
    o << indent << "\t(at " << fmt_num(x_mm) << " " << fmt_num(y_mm);
    if (std::abs(angle_deg) > 1e-6) o << " " << fmt_num(angle_deg);
    o << ")" << nl;

    auto emit_fp_prop = [&](std::string_view key, std::string_view val, double px, double py,
                            std::string_view layer, bool hide) {
        const std::string puid =
            deterministic_schematic_uuid("pcb_fp_prop", fp_uuid + "|" + std::string(key));
        o << indent << "\t(property " << quote_kicad_string(key) << " " << quote_kicad_string(val) << nl;
        o << indent << "\t\t(at " << fmt_num(px) << " " << fmt_num(py) << " 0)" << nl;
        o << indent << "\t\t(layer " << quote_kicad_string(layer) << ")" << nl;
        if (hide) o << indent << "\t\t(hide yes)" << nl;
        o << indent << "\t\t(uuid " << quote_kicad_string(puid) << ")" << nl;
        o << indent << "\t\t(effects (font (size 1 1) (thickness 0.15)))" << nl;
        o << indent << "\t)" << nl;
    };

    emit_fp_prop("Reference", comp.reference, 0.0, -(crtyd_hh + 1.0), "F.SilkS", false);
    emit_fp_prop("Value", comp.value, 0.0, crtyd_hh + 1.0, "F.Fab", false);
    emit_fp_prop("Footprint", fp_id, 0.0, 0.0, "F.Fab", true);
    emit_fp_prop("Datasheet", comp.datasheet, 0.0, 0.0, "F.Fab", true);
    emit_fp_prop("Description", comp.description, 0.0, 0.0, "F.Fab", true);

    o << indent << "\t(path " << quote_kicad_string(comp.path) << ")" << nl;
    o << indent << "\t(sheetname " << quote_kicad_string(comp.sheetname) << ")" << nl;
    o << indent << "\t(sheetfile " << quote_kicad_string(comp.sheetfile) << ")" << nl;
    o << indent << "\t(attr smd)" << nl;

    // Courtyard rectangle.
    o << indent << "\t(fp_rect (start " << fmt_num(-crtyd_hw) << " " << fmt_num(-crtyd_hh) << ") (end "
      << fmt_num(crtyd_hw) << " " << fmt_num(crtyd_hh)
      << ") (stroke (width 0.05) (type solid)) (fill no) (layer \"F.CrtYd\") (uuid "
      << quote_kicad_string(deterministic_schematic_uuid("pcb_fp_gfx", fp_uuid + "|crtyd")) << "))" << nl;

    // Silkscreen lines clear of pads (top and bottom bars).
    const double silk_y = body_hh + 0.25;
    const double silk_x = std::max(0.25, body_hw - pad_w - 0.1);
    o << indent << "\t(fp_line (start " << fmt_num(-silk_x) << " " << fmt_num(-silk_y) << ") (end "
      << fmt_num(silk_x) << " " << fmt_num(-silk_y)
      << ") (stroke (width 0.15) (type solid)) (layer \"F.SilkS\") (uuid "
      << quote_kicad_string(deterministic_schematic_uuid("pcb_fp_gfx", fp_uuid + "|silk_top")) << "))" << nl;
    o << indent << "\t(fp_line (start " << fmt_num(-silk_x) << " " << fmt_num(silk_y) << ") (end "
      << fmt_num(silk_x) << " " << fmt_num(silk_y)
      << ") (stroke (width 0.15) (type solid)) (layer \"F.SilkS\") (uuid "
      << quote_kicad_string(deterministic_schematic_uuid("pcb_fp_gfx", fp_uuid + "|silk_bot")) << "))" << nl;

    // Emit pads.
    for (std::size_t pi = 0; pi < comp.pins.size(); ++pi) {
        const auto& pin = comp.pins[pi];
        double px = 0.0;
        const double py = 0.0;
        if (two_pad_smd) {
            px = (pi == 0) ? -pad_pitch * 0.5 : pad_pitch * 0.5;
        } else {
            px = (static_cast<double>(pi) - 0.5 * static_cast<double>(n_pins - 1)) * 2.54;
        }
        const double pw = two_pad_smd ? pad_w : 1.5;
        const double ph = two_pad_smd ? pad_h : 1.5;
        const std::string puid =
            deterministic_schematic_uuid("pcb_fp_pad", fp_uuid + "|" + pin.number);
        o << indent << "\t(pad " << quote_kicad_string(pin.number) << " smd roundrect (at "
          << fmt_num(px) << " " << fmt_num(py) << ") (size " << fmt_num(pw) << " " << fmt_num(ph)
          << ") (layers \"F.Cu\" \"F.Mask\" \"F.Paste\") (roundrect_rratio 0.25)";
        if (!pin.net_name.empty()) {
            if (uses_named_nets) {
                o << " (net " << quote_kicad_string(pin.net_name) << ")";
            } else {
                auto nit = net_ids.find(pin.net_name);
                const int nid = (nit != net_ids.end()) ? nit->second : 0;
                o << " (net " << nid << " " << quote_kicad_string(pin.net_name) << ")";
            }
        }
        if (!pin.electrical_type.empty()) {
            o << " (pintype " << quote_kicad_string(pin.electrical_type) << ")";
        }
        o << " (uuid " << quote_kicad_string(puid) << "))" << nl;
    }

    o << indent << ")";
    return o.str();
}

}  // namespace

// ---------------------------------------------------------------------------
// Public API implementations
// ---------------------------------------------------------------------------

// The datasheet pin and footprint pad are independent identifiers. KiCad
// connects by number, so emit the pad and keep the original pin as metadata.
std::string import_pin_table(std::string_view name, std::string_view csv,
                             std::string_view footprint, std::size_t datasheet_count) {
    const auto rows = detail::read_csv(csv, "pin table");
    if (rows.empty() || rows.front() != detail::Row{"pin", "signal", "type", "pad"}) {
        throw std::invalid_argument("Expected pin,signal,type,pad");
    }
    if (datasheet_count == 0 || rows.size() - 1 != datasheet_count) {
        throw std::invalid_argument("Pin count differs from the datasheet");
    }
    const auto valid = [](std::string_view value) {
        return !value.empty() && value.front() != ' ' && value.back() != ' ' &&
               std::none_of(value.begin(), value.end(), [](unsigned char c) { return c < 32 || c == 127; });
    };
    const auto package = parse_kicad_sexpr(footprint);
    if (package.head() != "footprint" || !valid(name) || name.find_first_of(":/\\") != name.npos) {
        throw std::invalid_argument("Invalid footprint or symbol name");
    }
    std::set<std::string> remaining, numbers;
    for (const auto* pad : package.find_all("pad")) {
        if (!pad->atom_at(1).empty()) remaining.insert(pad->atom_at(1));
    }
    static const std::set<std::string> types{
        "input", "output", "bidirectional", "tri_state", "passive", "free", "unspecified",
        "power_in", "power_out", "open_collector", "open_emitter", "no_connect"};
    SchematicLibSymbol symbol;
    symbol.lib_id = name;
    const auto left = (datasheet_count + 1) / 2;
    symbol.rectangles.push_back({-10.16, 2.54, 10.16, -2.54 * static_cast<double>(left)});
    for (std::size_t i = 0; i < datasheet_count; ++i) {
        const auto& row = rows[i + 1];
        if (row.size() != 4 || !std::all_of(row.begin(), row.end(), valid)) {
            throw std::invalid_argument("Missing or invalid field at pin row " + std::to_string(i + 1));
        }
        const auto& [number, signal, type, pad] = std::tie(row[0], row[1], row[2], row[3]);
        if (!numbers.insert(number).second) throw std::invalid_argument("Duplicate pin " + number);
        if (!remaining.erase(pad)) throw std::invalid_argument("Unknown or duplicate pad " + pad);
        std::string rail = signal;
        for (char& c : rail) {
            if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
        }
        while (!rail.empty() && (rail.back() == '_' || (rail.back() >= '0' && rail.back() <= '9'))) {
            rail.pop_back();
        }
        static const std::set<std::string> supplies{
            "GND", "AGND", "DGND", "PGND", "VSS", "AVSS", "DVSS", "VDD", "AVDD", "DVDD",
            "VCC", "VEE", "VBAT", "POWER", "GROUND"};
        if (!types.contains(type) ||
            (supplies.contains(rail) && type != "power_in" && type != "power_out")) {
            throw std::invalid_argument("Invalid electrical type for " + signal);
        }
        SchematicLibPin pin;
        pin.name = signal;
        pin.number = pad;
        pin.electrical_type = type;
        pin.at_x_mm = i < left ? -12.7 : 12.7;
        pin.at_y_mm = -2.54 * static_cast<double>(i % left);
        pin.angle_deg = i < left ? 0.0 : 180.0;
        symbol.pins.push_back(std::move(pin));
        if (number != pad) symbol.library_metadata["HR.Pin." + number] = pad;
    }
    if (!remaining.empty()) throw std::invalid_argument("Unmapped pad " + *remaining.begin());
    // Numeric tables use the datasheet's 1..N numbering. Keep ball names opaque.
    if (std::all_of(numbers.begin(), numbers.end(), [](const std::string& n) {
            return n.find_first_not_of("0123456789") == std::string::npos;
        })) {
        for (std::size_t i = 1; i <= datasheet_count; ++i) {
            const auto number = std::to_string(i);
            if (!numbers.contains(number)) throw std::invalid_argument("Missing pin " + number);
        }
    }
    return "(kicad_symbol_lib (version 20251024) (generator hyperroute)\n" +
           format_lib_symbol_sexpr(symbol) + ")\n";
}

std::string deterministic_schematic_uuid(std::string_view scope, std::string_view key) {
    // Dedicated HyperRoute schematic UUIDv5 namespace: 6ba7b810-9dad-11d1-80b4-00c04fd430c8
    // XORed with "HR_SCH40" bytes for domain separation.
    static constexpr std::array<std::uint8_t, 16> kNs = {
        0x23, 0xf5, 0xe7, 0x43, 0xce, 0xe5, 0x4b, 0xe1,
        0x94, 0x30, 0x48, 0x52, 0x53, 0x43, 0x48, 0x34,
    };
    std::vector<std::uint8_t> buf;
    buf.reserve(kNs.size() + scope.size() + 1 + key.size());
    buf.insert(buf.end(), kNs.begin(), kNs.end());
    buf.insert(buf.end(), scope.begin(), scope.end());
    buf.push_back(static_cast<std::uint8_t>('|'));
    buf.insert(buf.end(), key.begin(), key.end());

    auto d = sha1_bytes(buf.data(), buf.size());
    d[6] = static_cast<std::uint8_t>((d[6] & 0x0Fu) | 0x50u);  // version 5
    d[8] = static_cast<std::uint8_t>((d[8] & 0x3Fu) | 0x80u);  // RFC 4122 variant

    char out[37];
    std::snprintf(out, sizeof(out),
                  "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                  d[0], d[1], d[2], d[3], d[4], d[5], d[6], d[7],
                  d[8], d[9], d[10], d[11], d[12], d[13], d[14], d[15]);
    return std::string(out);
}

SchematicLibSymbol read_schematic_library_symbol(const KiCadSExpr& node, std::string_view source) {
    auto symbol = parse_sexpr_lib_symbol(node);
    symbol.source_symbol = source.substr(node.byte_start, node.byte_end - node.byte_start);
    return symbol;
}

std::optional<SchematicLibSymbol> builtin_schematic_lib_symbol(std::string_view lib_id) {
    if (lib_id == "Device:R") {
        SchematicLibSymbol s;
        s.lib_id = "Device:R";
        s.ref_prefix = "R";
        s.default_value = "R";
        s.description = "Resistor";
        s.hide_pin_numbers = true;
        s.pin_names_offset_mm = 0.0;
        s.rectangles.push_back({-1.016, -2.54, 1.016, 2.54, 0.254, "none"});
        s.pins.push_back({"1", "", "passive", "line", 0.0, 3.81, 270.0, 1.27, false, 1});
        s.pins.push_back({"2", "", "passive", "line", 0.0, -3.81, 90.0, 1.27, false, 1});
        return s;
    }
    if (lib_id == "Device:C") {
        SchematicLibSymbol s;
        s.lib_id = "Device:C";
        s.ref_prefix = "C";
        s.default_value = "C";
        s.description = "Unpolarized capacitor";
        s.hide_pin_numbers = true;
        s.pin_names_offset_mm = 0.254;
        s.polylines.push_back({{{-2.032, 0.762}, {2.032, 0.762}}, 0.508, "none"});
        s.polylines.push_back({{{-2.032, -0.762}, {2.032, -0.762}}, 0.508, "none"});
        s.pins.push_back({"1", "", "passive", "line", 0.0, 3.81, 270.0, 2.794, false, 1});
        s.pins.push_back({"2", "", "passive", "line", 0.0, -3.81, 90.0, 2.794, false, 1});
        return s;
    }
    if (lib_id == "Device:L") {
        SchematicLibSymbol s;
        s.lib_id = "Device:L";
        s.ref_prefix = "L";
        s.default_value = "L";
        s.description = "Inductor";
        s.hide_pin_numbers = true;
        s.pin_names_offset_mm = 0.0;
        for (int turn = 0; turn < 4; ++turn) {
            const double y = 2.54 - turn * 1.27;
            s.polylines.push_back({{{0, y}, {0.45, y - 0.186}, {0.635, y - 0.635},
                                    {0.45, y - 1.084}, {0, y - 1.27}}});
        }
        s.pins.push_back({"1", "", "passive", "line", 0.0, 3.81, 270.0, 1.27, false, 1});
        s.pins.push_back({"2", "", "passive", "line", 0.0, -3.81, 90.0, 1.27, false, 1});
        return s;
    }
    if (lib_id == "Device:D") {
        SchematicLibSymbol s;
        s.lib_id = "Device:D";
        s.ref_prefix = "D";
        s.default_value = "D";
        s.description = "Diode";
        s.hide_pin_numbers = true;
        s.pin_names_offset_mm = 0.0;
        s.polylines.push_back({{{-1.27, 1.27}, {-1.27, -1.27}}, 0.254, "none"});
        s.polylines.push_back({{{1.27, 1.27}, {-1.27, 0.0}, {1.27, -1.27}, {1.27, 1.27}}, 0.254, "none"});
        s.pins.push_back({"1", "K", "passive", "line", -3.81, 0.0, 0.0, 2.54, false, 1});
        s.pins.push_back({"2", "A", "passive", "line", 3.81, 0.0, 180.0, 2.54, false, 1});
        return s;
    }
    if (lib_id == "Device:C_Polarized" || lib_id == "Device:LED") {
        const bool led = lib_id == "Device:LED";
        auto s = *builtin_schematic_lib_symbol(led ? "Device:D" : "Device:C");
        s.lib_id = lib_id;
        s.description = led ? "Light emitting diode" : "Polarized capacitor";
        s.default_value = led ? "LED" : "C_Polarized";
        if (led) {
            s.ref_prefix = "LED";
            s.hide_pin_names = true;
            for (const double y : {0.9, 1.9}) {
                s.polylines.push_back({{{-1.6, y}, {-2.9, y + 1.3}, {-2.3, y + 1.3}}});
                s.polylines.push_back({{{-2.9, y + 1.3}, {-2.9, y + 0.7}}});
            }
        } else {
            s.polylines.push_back({{{-1.9, 1.9}, {-0.9, 1.9}}});
            s.polylines.push_back({{{-1.4, 1.4}, {-1.4, 2.4}}});
        }
        return s;
    }
    SchematicLibSymbol part;
    part.lib_id = lib_id;
    part.default_value = symbol_short_name(lib_id);
    part.hide_pin_numbers = true;
    part.hide_pin_names = true;
    auto pin = [&](const char* name, double x, double y, double angle, double length,
                   const char* type = "passive") {
        part.pins.push_back({std::to_string(part.pins.size() + 1), name, type, "line", x, y, angle, length});
    };
    if (lib_id == "Device:Fuse" || lib_id == "Device:Crystal" || lib_id == "Switch:SW_Push") {
        const bool button = lib_id == "Switch:SW_Push";
        const bool fuse = lib_id == "Device:Fuse";
        part.ref_prefix = button ? "SW" : fuse ? "F" : "Y";
        pin("", -3.81, 0, 0, 2.54);
        pin("", 3.81, 0, 180, 2.54);
        if (button) {
            part.polylines.push_back({{{-1.65, 0.65}, {1.65, 0.65}}});
            part.polylines.push_back({{{0, 0.65}, {0, 1.9}}});
            for (double x : {-1.27, 1.27}) part.rectangles.push_back({x - 0.2, -0.2, x + 0.2, 0.2});
        } else if (fuse) {
            part.rectangles.push_back({-1.27, -0.635, 1.27, 0.635});
            part.polylines.push_back({{{-1.27, 0}, {1.27, 0}}});
        } else {
            part.rectangles.push_back({-0.635, -1.27, 0.635, 1.27});
            for (double x : {-1.27, 1.27}) part.polylines.push_back({{{x, -1.27}, {x, 1.27}}});
        }
        return part;
    }
    if (lib_id == "Device:Q_NMOS_GSD" || lib_id == "Device:Q_PMOS_GSD" ||
        lib_id == "Device:Q_NPN_BCE" || lib_id == "Device:Q_PNP_BCE") {
        part.ref_prefix = "Q";
        const bool mos = lib_id.ends_with("GSD"), p = lib_id.starts_with("Device:Q_P");
        const double sign = p ? -1 : 1;
        pin(mos ? "G" : "B", -3.81, 0, 0, mos ? 2.54 : 3.175);
        pin(mos ? "S" : "C", 1.27, (mos ? -3.81 : 3.81) * sign, mos != p ? 90 : 270, 1.905);
        pin(mos ? "D" : "E", 1.27, (mos ? 3.81 : -3.81) * sign, mos != p ? 270 : 90, 1.905);
        part.polylines.push_back({{{-0.635, -1.905}, {-0.635, 1.905}}, 0.38});
        for (double d : {-1.0, 1.0})
            part.polylines.push_back({{{-0.635, d * (mos ? 1.905 : 0.635)}, {1.27, d * 1.905}}});
        if (mos) {
            part.polylines.push_back({{{-1.27, -1.27}, {-1.27, 1.27}}});
            part.polylines.push_back({{{-0.635, 0}, {1.27, 0}, {1.27, -1.905 * sign}}});
            part.polylines.push_back({{{0.35 * sign, -0.4}, {-0.38 * sign, 0}, {0.35 * sign, 0.4}}});
        } else if (p) {
            part.polylines.push_back({{{0.1, 1.6}, {-0.38, 0.8}, {0.56, 0.9}}});
        } else {
            part.polylines.push_back({{{0.2, -1.78}, {1.1, -1.8}, {0.76, -0.96}}});
        }
        return part;
    }
    if (lib_id == "Amplifier_Operational:OpAmp" || lib_id == "Regulator_Linear:LDO") {
        part.hide_pin_names = false;
        if (lib_id == "Amplifier_Operational:OpAmp") {
            part.polylines.push_back({{{-3.81, 5.08}, {3.81, 0}, {-3.81, -5.08}, {-3.81, 5.08}}});
            pin("OUT", 6.35, 0, 180, 2.54, "output");
            pin("-", -6.35, -2.54, 0, 2.54, "input");
            pin("+", -6.35, 2.54, 0, 2.54, "input");
            pin("V-", 0, -5.08, 90, 2.54, "power_in");
            pin("V+", 0, 5.08, 270, 2.54, "power_in");
        } else {
            part.rectangles.push_back({-5.08, -3.81, 5.08, 2.54});
            pin("IN", -7.62, 0, 0, 2.54, "power_in");
            pin("GND", 0, -6.35, 90, 2.54, "power_in");
            pin("OUT", 7.62, 0, 180, 2.54, "power_out");
        }
        return part;
    }
    if (lib_id == "Connector:TestPoint") {
        part.ref_prefix = "TP";
        part.polylines.push_back({{{0, 1.27}, {-0.635, 1.905}, {0, 2.54}, {0.635, 1.905}, {0, 1.27}}});
        pin("1", 0, 0, 90, 1.27);
        return part;
    }
    constexpr std::string_view connector = "Connector_Generic:Conn_01x0";
    if (lib_id.starts_with(connector) && lib_id.size() == connector.size() + 1 &&
        lib_id.back() >= '2' && lib_id.back() <= '8') {
        SchematicLibSymbol s;
        s.lib_id = lib_id;
        s.ref_prefix = "J";
        s.default_value = symbol_short_name(lib_id);
        s.description = "Generic connector, single row, " + s.default_value.substr(5);
        const int count = lib_id.back() - '0';
        const double top = ((count - 1) / 2) * 2.54;
        s.rectangles.push_back({-2.54, top - (count - 1) * 2.54 - 1.27, 2.54, top + 1.27, 0.254, "background"});
        for (int i = 0; i < count; ++i) {
            const auto n = std::to_string(i + 1);
            s.pins.push_back({n, "Pin_" + n, "passive", "line", -5.08, top - i * 2.54, 0, 2.54});
        }
        return s;
    }
    if (lib_id == "power:PWR_FLAG") {
        SchematicLibSymbol s;
        s.lib_id = "power:PWR_FLAG";
        s.ref_prefix = "#FLG";
        s.default_value = "PWR_FLAG";
        s.description = "Power flag";
        s.is_power = true;
        s.power_scope = "global";
        s.in_bom = false;
        s.on_board = false;
        s.hide_pin_numbers = true;
        s.hide_pin_names = true;
        s.pin_names_offset_mm = 0.0;
        s.polylines.push_back(
            {{{0.0, 0.0}, {0.0, 1.27}, {-1.016, 1.905}, {0.0, 2.54}, {1.016, 1.905}, {0.0, 1.27}},
             0.0, "none"});
        s.pins.push_back({"1", "pwr", "power_out", "line", 0.0, 0.0, 90.0, 0.0, false, 1});
        return s;
    }
    if (lib_id.size() > 6 && lib_id.substr(0, 6) == "power:") {
        const std::string rail(lib_id.substr(6));
        SchematicLibSymbol s;
        s.lib_id = std::string(lib_id);
        s.ref_prefix = "#PWR";
        s.default_value = rail;
        s.description = "Power symbol for " + rail;
        s.is_power = true;
        s.power_scope = "global";
        s.in_bom = false;
        s.on_board = false;
        s.hide_pin_numbers = true;
        s.hide_pin_names = true;
        s.pin_names_offset_mm = 0.0;
        if (rail == "GND" || rail == "GNDA" || rail == "DGND" || rail == "AGND") {
            s.polylines.push_back(
                {{{0.0, 0.0}, {0.0, -1.27}, {1.27, -1.27}, {0.0, -2.54}, {-1.27, -1.27}, {0.0, -1.27}},
                 0.0, "none"});
            s.pins.push_back({"1", rail, "power_in", "line", 0.0, 0.0, 270.0, 0.0, false, 1});
        } else {
            s.polylines.push_back({{{-0.762, 1.27}, {0.0, 2.54}}, 0.0, "none"});
            s.polylines.push_back({{{0.0, 2.54}, {0.762, 1.27}}, 0.0, "none"});
            s.polylines.push_back({{{0.0, 0.0}, {0.0, 2.54}}, 0.0, "none"});
            s.pins.push_back({"1", rail, "power_in", "line", 0.0, 0.0, 90.0, 0.0, false, 1});
        }
        return s;
    }
    return std::nullopt;
}

const std::map<std::string, SchematicLibSymbol>& builtin_schematic_symbols() {
    static const auto parts = [] {
        std::map<std::string, SchematicLibSymbol> result;
        auto add = [&](const std::string& id) {
            auto part = builtin_schematic_lib_symbol(id).value();
            part.lib_id = id;
            result.emplace(id, std::move(part));
        };
        for (auto id : {"Device:R", "Device:C", "Device:C_Polarized", "Device:L", "Device:D", "Device:LED",
                        "Device:Q_NMOS_GSD", "Device:Q_PMOS_GSD", "Device:Q_NPN_BCE", "Device:Q_PNP_BCE",
                        "Device:Fuse", "Device:Crystal", "Switch:SW_Push", "Amplifier_Operational:OpAmp",
                        "Regulator_Linear:LDO", "Connector:TestPoint", "power:GND", "power:+3V3",
                        "power:+5V", "power:+12V", "power:VCC", "power:VDD", "power:PWR_FLAG"}) add(id);
        for (int i = 2; i <= 8; ++i) add("Connector_Generic:Conn_01x0" + std::to_string(i));
        return result;
    }();
    return parts;
}

const std::string& companion_symbol_library() {
    static const auto library = [] {
        std::string text = "(kicad_symbol_lib (version 20251024) (generator hyperroute)\n";
        for (const auto& [id, part] : builtin_schematic_symbols()) {
            auto local = part;
            local.lib_id = symbol_short_name(id);
            text += format_lib_symbol_sexpr(local);
        }
        return text + ")\n";
    }();
    return library;
}

namespace {
bool same_symbol(const KiCadSExpr& a, const KiCadSExpr& b) {
    return a.is_list == b.is_list && a.atom == b.atom &&
           std::equal(a.items.begin(), a.items.end(), b.items.begin(), b.items.end(), same_symbol);
}

std::string register_companion(const std::optional<std::string>& original) {
    std::string table = original.value_or("(sym_lib_table\n\t(version 7)\n)\n");
    const auto root = parse_kicad_sexpr(table);
    if (root.head() != "sym_lib_table") throw std::invalid_argument("Expected a symbol library table.");
    constexpr std::string_view uri = "${KIPRJMOD}/HyperRoute.kicad_sym";
    bool found = false;
    for (const auto* lib : root.find_all("lib")) {
        const auto field = [&](std::string_view key) -> const std::string& {
            const auto nodes = lib->find_all(key);
            if (nodes.size() != 1 || nodes.front()->size() != 2)
                throw std::invalid_argument("Invalid symbol library field " + std::string(key));
            return nodes.front()->atom_at(1);
        };
        if (field("name") != "HyperRoute") continue;
        if (found || field("type") != "KiCad" || field("uri") != uri || lib->find("disabled"))
            throw std::invalid_argument("Check the existing HyperRoute entry in sym-lib-table.");
        found = true;
    }
    if (!found) {
        const auto pos = root.byte_end - 1;
        table.insert(pos, std::string(table[pos - 1] == '\n' ? "" : "\n") +
            "\t(lib (name \"HyperRoute\") (type \"KiCad\") (uri " + quote_kicad_string(uri) +
            ") (options \"\") (descr \"HyperRoute built-in symbols\"))\n");
    }
    return table;
}
}  // namespace

std::string use_companion_symbols(std::string_view sheet) {
    const auto root = parse_kicad_sexpr(sheet);
    const auto* libs = root.find("lib_symbols");
    if (!libs) return std::string(sheet);
    std::map<std::string, const KiCadSExpr*> entries;
    for (const auto* sym : libs->find_all("symbol")) {
        if (!entries.emplace(sym->atom_at(1), sym).second)
            throw std::invalid_argument("Duplicate embedded symbol " + sym->atom_at(1));
    }
    std::map<std::string, std::string> replacements;
    std::vector<ByteSpanPatch> patches;
    for (const auto& [id, part] : builtin_schematic_symbols()) {
        const auto target = "HyperRoute:" + symbol_short_name(id);
        const auto existing = entries.find(target);
        const auto source = entries.find(id);
        if (existing == entries.end() && source == entries.end()) continue;

        // A user library can have the same name as a built-in part.
        auto expected = parse_kicad_sexpr(format_lib_symbol_sexpr(part));
        if (existing != entries.end()) {
            expected.items[1].atom = target;
            if (!same_symbol(*existing->second, expected))
                throw std::invalid_argument("Different embedded symbol " + target);
            expected.items[1].atom = id;
        }
        if (source == entries.end() || !same_symbol(*source->second, expected)) continue;
        const auto& node = *source->second;
        replacements[id] = quote_kicad_string(target);
        if (existing != entries.end()) {
            const auto [start, end] = line_trim_span(sheet, node.byte_start, node.byte_end);
            patches.push_back({start, end, {}});
        } else {
            patches.push_back({node.items[1].byte_start, node.items[1].byte_end, replacements.at(id)});
        }
    }
    for (const auto* placed : root.find_all("symbol")) {
        const auto* lib = placed->find("lib_id");
        if (!lib || !replacements.contains(lib->atom_at(1))) continue;
        const auto& id = lib->items[1];
        patches.push_back({id.byte_start, id.byte_end, replacements.at(id.atom)});
    }
    return apply_byte_patches(sheet, patches);
}

void detail::publish_with_symbol_library(const fs::path& root, std::vector<FileUpdate> files) {
    const auto project = fs::absolute(root).parent_path();
    std::set<fs::path> sheets;
    for (const auto& file : files) {
        if (file.path.extension() != ".kicad_sch" || !sheets.insert(file.path.lexically_normal()).second)
            throw std::invalid_argument("Each sheet needs a distinct .kicad_sch file.");
    }
    // KiCad loads the project table only when the root has a project file.
    const std::string empty_project = "{}\n";
    FileUpdate settings(fs::path(root).replace_extension(".kicad_pro"));
    if (!settings.original) {
        settings.candidate = &empty_project;
        files.push_back(std::move(settings));
    }
    auto& library = files.emplace_back(project / "HyperRoute.kicad_sym");
    library.candidate = &companion_symbol_library();
    if (library.original && *library.original != *library.candidate)
        throw std::invalid_argument("The project has a different HyperRoute.kicad_sym file.");
    auto& table = files.emplace_back(project / "sym-lib-table");
    const auto updated = register_companion(table.original);
    table.candidate = &updated;
    for (const auto& file : files) fs::create_directories(file.path.parent_path());
    publish_files(files, {});
}

std::vector<GeneratedSchematicFile> generate_schematic_project(const SchematicProjectSpec& spec) {
    const std::string root_file = normalize_rel_path(spec.root_sheet.file_name);
    if (!is_safe_relative_sheet_path(root_file)) {
        throw std::invalid_argument("unsafe root schematic file_name: " + spec.root_sheet.file_name);
    }
    const std::string root_uuid =
        spec.root_sheet.uuid.empty()
            ? deterministic_schematic_uuid("root_sheet", spec.project_name + "|" + root_file)
            : spec.root_sheet.uuid;

    // Build shared library symbol lookup.
    std::map<std::string, SchematicLibSymbol> shared_libs;
    for (const auto& ls : spec.shared_lib_symbols) {
        shared_libs[ls.lib_id] = ls;
    }

    // Resolve deterministic UUIDs for sub-sheets declared in root so child symbol instances match.
    std::map<std::string, std::vector<std::string>> child_instance_paths;
    std::vector<std::string> root_sub_uuids;
    root_sub_uuids.reserve(spec.root_sheet.sub_sheets.size());
    for (std::size_t si = 0; si < spec.root_sheet.sub_sheets.size(); ++si) {
        const auto& sh = spec.root_sheet.sub_sheets[si];
        const std::string suid =
            sh.uuid.empty()
                ? deterministic_schematic_uuid(
                      root_file, "sheet|" + sh.sheetname + "|" + sh.sheetfile + "|" + std::to_string(si))
                : sh.uuid;
        root_sub_uuids.push_back(suid);
        child_instance_paths[normalize_rel_path(sh.sheetfile)].push_back("/" + root_uuid + "/" + suid);
    }

    auto render_sheet = [&](const SchematicSheetSpec& sheet, bool is_root,
                            const std::string& sheet_uuid,
                            const std::vector<std::string>& instance_paths) -> GeneratedSchematicFile {
        const std::string rel = normalize_rel_path(sheet.file_name);
        std::map<std::string, SchematicLibSymbol> libs = shared_libs;
        for (const auto& ls : sheet.lib_symbols) {
            libs[ls.lib_id] = ls;
        }
        // Resolve every placed symbol's library definition in sorted lib_id order.
        std::set<std::string> needed_lib_ids;
        for (const auto& ls : sheet.lib_symbols) needed_lib_ids.insert(ls.lib_id);
        for (const auto& sym : sheet.symbols) {
            needed_lib_ids.insert(sym.lib_id);
            if (!libs.count(sym.lib_id)) {
                auto builtin = builtin_schematic_lib_symbol(sym.lib_id);
                if (!builtin) {
                    throw std::invalid_argument("unknown library symbol '" + sym.lib_id + "' on sheet '" + rel + "'");
                }
                libs[sym.lib_id] = std::move(*builtin);
            }
        }

        constexpr std::string_view kKiCad10GenRelease = "10.0";
        std::ostringstream o;
        o << "(kicad_sch\n";
        o << "\t(version " << kKiCad10SchematicVersion << ")\n";
        o << "\t(generator \"eeschema\")\n";
        o << "\t(generator_version " << quote_kicad_string(kKiCad10GenRelease) << ")\n";
        o << "\t(uuid " << quote_kicad_string(sheet_uuid) << ")\n";
        o << "\t(paper " << quote_kicad_string(sheet.paper.empty() ? "A4" : sheet.paper) << ")\n";

        const auto& tb = sheet.title_block;
        if (!tb.title.empty() || !tb.date.empty() || !tb.rev.empty() || !tb.company.empty()) {
            o << "\t(title_block\n";
            if (!tb.title.empty()) o << "\t\t(title " << quote_kicad_string(tb.title) << ")\n";
            if (!tb.date.empty()) o << "\t\t(date " << quote_kicad_string(tb.date) << ")\n";
            if (!tb.rev.empty()) o << "\t\t(rev " << quote_kicad_string(tb.rev) << ")\n";
            if (!tb.company.empty()) o << "\t\t(company " << quote_kicad_string(tb.company) << ")\n";
            o << "\t)\n";
        }

        o << "\t(lib_symbols\n";
        for (const auto& lid : needed_lib_ids) {
            o << format_lib_symbol_sexpr(libs.at(lid));
        }
        o << "\t)\n";

        for (std::size_t i = 0; i < sheet.junctions.size(); ++i) {
            o << format_junction_sexpr(sheet.junctions[i], rel, i);
        }
        for (std::size_t i = 0; i < sheet.no_connects.size(); ++i) {
            o << format_no_connect_sexpr(sheet.no_connects[i], rel, i);
        }
        for (std::size_t i = 0; i < sheet.bus_entries.size(); ++i) {
            o << format_bus_entry_sexpr(sheet.bus_entries[i], rel, i);
        }
        for (std::size_t i = 0; i < sheet.buses.size(); ++i) {
            o << format_bus_sexpr(sheet.buses[i], rel, i);
        }
        for (std::size_t i = 0; i < sheet.wires.size(); ++i) {
            o << format_wire_sexpr(sheet.wires[i], rel, i);
        }
        for (std::size_t i = 0; i < sheet.labels.size(); ++i) {
            o << format_label_sexpr(sheet.labels[i], rel, i);
        }
        for (std::size_t i = 0; i < sheet.global_labels.size(); ++i) {
            o << format_global_label_sexpr(sheet.global_labels[i], rel, i);
        }
        for (std::size_t i = 0; i < sheet.hierarchical_labels.size(); ++i) {
            o << format_hierarchical_label_sexpr(sheet.hierarchical_labels[i], rel, i);
        }

        const std::string primary_inst_path = instance_paths.empty() ? ("/" + root_uuid) : instance_paths.front();
        for (std::size_t i = 0; i < sheet.symbols.size(); ++i) {
            o << format_placed_symbol_sexpr(sheet.symbols[i], libs.at(sheet.symbols[i].lib_id),
                                            spec.project_name, primary_inst_path, rel, i);
        }

        for (std::size_t i = 0; i < sheet.sub_sheets.size(); ++i) {
            SchematicSubSheet sub = sheet.sub_sheets[i];
            if (is_root && sub.uuid.empty() && i < root_sub_uuids.size()) {
                sub.uuid = root_sub_uuids[i];
            }
            o << format_subsheet_sexpr(sub, spec.project_name, primary_inst_path, rel, i);
        }

        if (is_root) {
            o << "\t(sheet_instances\n";
            o << "\t\t(path \"/\"\n";
            o << "\t\t\t(page \"1\")\n";
            o << "\t\t)\n";
            o << "\t)\n";
        }
        o << "\t(embedded_fonts no)\n";
        o << ")\n";

        GeneratedSchematicFile gen;
        gen.relative_path = rel;
        gen.content = spec.register_symbol_library ? use_companion_symbols(o.str()) : o.str();
        gen.sha256 = input_sha256(gen.content);
        return gen;
    };

    std::vector<GeneratedSchematicFile> files;
    files.push_back(render_sheet(spec.root_sheet, true, root_uuid, {"/" + root_uuid}));

    for (const auto& child : spec.child_sheets) {
        const std::string rel = normalize_rel_path(child.file_name);
        if (!is_safe_relative_sheet_path(rel)) {
            throw std::invalid_argument("unsafe child schematic file_name: " + child.file_name);
        }
        const std::string cuuid =
            child.uuid.empty()
                ? deterministic_schematic_uuid("child_sheet", spec.project_name + "|" + rel)
                : child.uuid;
        const auto pit = child_instance_paths.find(rel);
        const std::vector<std::string> paths =
            (pit != child_instance_paths.end()) ? pit->second : std::vector<std::string>{"/" + root_uuid};
        files.push_back(render_sheet(child, false, cuuid, paths));
    }
    return files;
}

SchematicLibSymbol detail::schematic_library_entry(const JsonValue& value) {
    return parse_lib_symbol_json(value);
}

SchematicProjectSpec parse_schematic_spec_json(std::string_view json_text) {
    JsonValue root;
    std::string err;
    StrictJsonParser parser(json_text);
    if (!parser.parse(root, err)) {
        throw std::invalid_argument("invalid schematic JSON specification: " + err);
    }
    if (root.kind != JsonValue::Kind::Object) {
        throw std::invalid_argument("schematic JSON specification must be an object");
    }
    reject_unknown_keys(
        root, {"schema_version", "project_name", "lib_symbols", "root_sheet", "child_sheets", "register_symbol_library"},
        "schematic_spec");

    const int sv = static_cast<int>(std::llround(get_num(root, "schema_version", 0.0, true)));
    if (sv != 1) {
        throw std::invalid_argument("unsupported schematic JSON schema_version: " + std::to_string(sv));
    }

    SchematicProjectSpec spec;
    spec.project_name = get_str(root, "project_name", "project");
    spec.register_symbol_library = get_bool(root, "register_symbol_library");

    if (auto it = root.obj_val.find("lib_symbols"); it != root.obj_val.end()) {
        if (it->second.kind != JsonValue::Kind::Array) {
            throw std::invalid_argument("lib_symbols must be an array");
        }
        for (const auto& elem : it->second.arr_val) {
            spec.shared_lib_symbols.push_back(parse_lib_symbol_json(elem));
        }
    }

    auto rit = root.obj_val.find("root_sheet");
    if (rit == root.obj_val.end()) {
        throw std::invalid_argument("missing required 'root_sheet' object");
    }
    spec.root_sheet = parse_sheet_spec_json(rit->second);

    if (auto cit = root.obj_val.find("child_sheets"); cit != root.obj_val.end()) {
        if (cit->second.kind != JsonValue::Kind::Array) {
            throw std::invalid_argument("child_sheets must be an array");
        }
        for (const auto& elem : cit->second.arr_val) {
            spec.child_sheets.push_back(parse_sheet_spec_json(elem));
        }
    }
    return spec;
}

void write_schematic_project_files(const std::string& output_dir,
                                   const std::vector<GeneratedSchematicFile>& files,
                                   bool register_symbol_library) {
    const fs::path base(output_dir);
    std::vector<detail::FileUpdate> writes;
    fs::create_directories(base);
    for (const auto& f : files) {
        if (!is_safe_relative_sheet_path(f.relative_path)) {
            throw std::invalid_argument("unsafe output path: " + f.relative_path);
        }
        const auto target = base / fs::path(f.relative_path);
        if (register_symbol_library) writes.emplace_back(target).candidate = &f.content;
        else write_text_file(target.string(), f.content);
    }
    if (register_symbol_library)
        detail::publish_with_symbol_library(base / fs::path(files.at(0).relative_path), std::move(writes));
}

std::string schematic_create_report_json(const std::string& project_name,
                                         const std::vector<GeneratedSchematicFile>& files) {
    std::ostringstream o;
    o << "{\n";
    o << "  \"schema_version\": 1,\n";
    o << "  \"project_name\": " << json_esc(project_name) << ",\n";
    o << "  \"files\": [";
    for (std::size_t i = 0; i < files.size(); ++i) {
        if (i == 0) o << "\n";
        o << "    {\"path\": " << json_esc(files[i].relative_path)
          << ", \"sha256\": " << json_esc(files[i].sha256)
          << ", \"bytes\": " << files[i].content.size() << "}";
        if (i + 1 < files.size()) o << ",";
        o << "\n";
    }
    o << (files.empty() ? "]\n" : "  ]\n");
    o << "}\n";
    return o.str();
}

// ---------------------------------------------------------------------------
// Lossless repeatable .kicad_sch editor
// ---------------------------------------------------------------------------

bool SchematicEditSpec::empty() const {
    return add_lib_symbols.empty() && add_symbols.empty() && update_symbols.empty() &&
           remove_symbols.empty() && add_wires.empty() && remove_wires.empty() &&
           add_buses.empty() && remove_buses.empty() && add_bus_entries.empty() &&
           remove_bus_entries.empty() && add_junctions.empty() && remove_junctions.empty() &&
           add_no_connects.empty() && remove_no_connects.empty() && add_labels.empty() &&
           add_global_labels.empty() && add_hierarchical_labels.empty() && update_labels.empty() &&
           remove_labels.empty() && add_sheets.empty() && update_sheets.empty() &&
           remove_sheets.empty() && rename_nets.empty();
}

SchematicEditResult apply_schematic_edits(std::string_view raw_sch,
                                          const SchematicEditSpec& edits,
                                          std::string_view project_name,
                                          std::string_view hierarchy_path) {
    SchematicEditResult res;
    res.sheet_file = edits.target_sheet;
    res.input_sha256 = input_sha256(raw_sch);
    if (edits.empty()) {
        res.updated_text = std::string(raw_sch);
        res.output_sha256 = res.input_sha256;
        return res;
    }

    const KiCadSExpr root = parse_kicad_sexpr(raw_sch);
    if (!root.is_list || root.head() != "kicad_sch") {
        throw std::invalid_argument("input is not a KiCad .kicad_sch document");
    }

    const std::string sheet_uuid = node_uuid(root);
    const std::string eff_scope =
        edits.target_sheet.empty() ? (sheet_uuid.empty() ? "sheet" : sheet_uuid) : edits.target_sheet;

    // Infer project_name and hierarchy_path from existing symbols if not explicitly supplied.
    std::string eff_project(project_name);
    std::string eff_path(hierarchy_path);
    if (eff_project.empty() || eff_path.empty()) {
        for (std::size_t i = 1; i < root.size(); ++i) {
            const auto& item = root.items[i];
            if (!item.is_list || item.head() != "symbol") continue;
            const auto* inst = item.find("instances");
            if (!inst) continue;
            const auto* proj = inst->find("project");
            if (!proj || proj->size() < 2) continue;
            if (eff_project.empty()) eff_project = proj->items[1].atom;
            const auto* pnode = proj->find("path");
            if (eff_path.empty() && pnode && pnode->size() >= 2) {
                eff_path = pnode->items[1].atom;
            }
            if (!eff_project.empty() && !eff_path.empty()) break;
        }
    }
    if (eff_path.empty() && !sheet_uuid.empty()) {
        eff_path = "/" + sheet_uuid;
    }

    // Collect existing library symbols in (lib_symbols ...).
    std::map<std::string, SchematicLibSymbol> existing_libs;
    const KiCadSExpr* lib_symbols_node = root.find("lib_symbols");
    if (lib_symbols_node) {
        for (const auto* ls : lib_symbols_node->find_all("symbol")) {
            SchematicLibSymbol parsed = parse_sexpr_lib_symbol(*ls);
            if (!parsed.lib_id.empty()) existing_libs[parsed.lib_id] = std::move(parsed);
        }
    }

    std::vector<ByteSpanPatch> patches;
    std::set<std::size_t> removed_indices;

    // Helper: mark a top-level element for removal.
    auto remove_top_level = [&](std::size_t idx, const std::string& desc) {
        if (!removed_indices.insert(idx).second) return;
        const auto [s, e] = line_trim_span(raw_sch, root.items[idx].byte_start, root.items[idx].byte_end);
        patches.push_back({s, e, ""});
        ++res.removed_count;
        res.changes.push_back("removed " + desc);
    };

    // 1. Remove symbols
    for (const auto& rm : edits.remove_symbols) {
        bool matched = false;
        for (std::size_t i = 1; i < root.size(); ++i) {
            const auto& item = root.items[i];
            if (!item.is_list || item.head() != "symbol") continue;
            const std::string uid = node_uuid(item);
            const std::string ref = property_value(item, "Reference");
            const bool match_uuid = !rm.uuid.empty() && uid == rm.uuid;
            const bool match_ref = !rm.reference.empty() && ref == rm.reference;
            if (match_uuid || match_ref) {
                remove_top_level(i, "symbol " + (ref.empty() ? uid : ref));
                matched = true;
            }
        }
        if (!matched) {
            throw std::invalid_argument("remove_symbol target not found: " +
                                        (!rm.reference.empty() ? rm.reference : rm.uuid));
        }
    }

    // 2. Remove wires, buses, bus_entries, junctions, no_connects, labels, sheets
    auto remove_pt_elements = [&](std::string_view head, const std::vector<SchematicRemoveTarget>& targets) {
        for (const auto& rm : targets) {
            bool matched = false;
            for (std::size_t i = 1; i < root.size(); ++i) {
                const auto& item = root.items[i];
                if (!item.is_list || item.head() != head) continue;
                const std::string uid = node_uuid(item);
                bool hit = (!rm.uuid.empty() && uid == rm.uuid);
                if (!hit && rm.x_mm.has_value() && rm.y_mm.has_value()) {
                    if (head == "wire" || head == "bus") {
                        const auto* pts = item.find("pts");
                        if (pts) {
                            auto xys = pts->find_all("xy");
                            if (xys.size() >= 2 && xys[0]->size() >= 3 && xys[1]->size() >= 3) {
                                const double ax = xys[0]->number_at(1);
                                const double ay = xys[0]->number_at(2);
                                const double bx = xys[1]->number_at(1);
                                const double by = xys[1]->number_at(2);
                                if (rm.x2_mm.has_value() && rm.y2_mm.has_value()) {
                                    hit = (pt_near(ax, ay, *rm.x_mm, *rm.y_mm) &&
                                           pt_near(bx, by, *rm.x2_mm, *rm.y2_mm)) ||
                                          (pt_near(bx, by, *rm.x_mm, *rm.y_mm) &&
                                           pt_near(ax, ay, *rm.x2_mm, *rm.y2_mm));
                                } else {
                                    hit = pt_near(ax, ay, *rm.x_mm, *rm.y_mm);
                                }
                            }
                        }
                    } else if (const auto* at = item.find("at"); at && at->size() >= 3) {
                        hit = pt_near(at->number_at(1), at->number_at(2), *rm.x_mm, *rm.y_mm);
                    }
                }
                if (hit) {
                    remove_top_level(i, std::string(head) + " " + uid);
                    matched = true;
                }
            }
            if (!matched) {
                throw std::invalid_argument("remove " + std::string(head) + " target not found");
            }
        }
    };

    remove_pt_elements("wire", edits.remove_wires);
    remove_pt_elements("bus", edits.remove_buses);
    remove_pt_elements("bus_entry", edits.remove_bus_entries);
    remove_pt_elements("junction", edits.remove_junctions);
    remove_pt_elements("no_connect", edits.remove_no_connects);

    for (const auto& rm : edits.remove_labels) {
        bool matched = false;
        for (std::size_t i = 1; i < root.size(); ++i) {
            const auto& item = root.items[i];
            if (!item.is_list) continue;
            const std::string& h = item.head();
            if (h != "label" && h != "global_label" && h != "hierarchical_label") continue;
            const std::string uid = node_uuid(item);
            const std::string txt = (item.size() >= 2 && !item.items[1].is_list) ? item.items[1].atom : "";
            const bool match_uid = !rm.uuid.empty() && uid == rm.uuid;
            const bool match_txt = !rm.text.empty() && txt == rm.text;
            if (match_uid || match_txt) {
                remove_top_level(i, h + " " + txt);
                matched = true;
            }
        }
        if (!matched) {
            throw std::invalid_argument("remove_label target not found: " +
                                        (!rm.text.empty() ? rm.text : rm.uuid));
        }
    }

    for (const auto& rm : edits.remove_sheets) {
        bool matched = false;
        for (std::size_t i = 1; i < root.size(); ++i) {
            const auto& item = root.items[i];
            if (!item.is_list || item.head() != "sheet") continue;
            const std::string uid = node_uuid(item);
            const std::string sn = property_value(item, "Sheetname");
            const std::string sf = property_value(item, "Sheetfile");
            if ((!rm.uuid.empty() && uid == rm.uuid) ||
                (!rm.text.empty() && (sn == rm.text || sf == rm.text))) {
                remove_top_level(i, "sheet " + (sn.empty() ? sf : sn));
                matched = true;
            }
        }
        if (!matched) {
            throw std::invalid_argument("remove_sheet target not found: " +
                                        (!rm.text.empty() ? rm.text : rm.uuid));
        }
    }

    // 3. In-place symbol updates (preserving untouched UUIDs, coordinates, and formatting).
    std::set<std::size_t> patched_spans;
    auto add_patch_once = [&](std::size_t s, std::size_t e, std::string rep) {
        if (!patched_spans.insert(s).second) return;
        patches.push_back({s, e, std::move(rep)});
    };

    for (const auto& upd : edits.update_symbols) {
        bool matched = false;
        for (std::size_t i = 1; i < root.size(); ++i) {
            if (removed_indices.count(i)) continue;
            const auto& item = root.items[i];
            if (!item.is_list || item.head() != "symbol") continue;
            const std::string uid = node_uuid(item);
            const std::string ref = property_value(item, "Reference");
            const bool hit = (!upd.target_uuid.empty() && uid == upd.target_uuid) ||
                             (!upd.target_reference.empty() && ref == upd.target_reference);
            if (!hit) continue;
            matched = true;

            auto patch_prop = [&](std::string_view key, const std::string& new_val) {
                if (const auto* pn = find_property_node(item, key)) {
                    if (pn->items[2].atom != new_val) {
                        add_patch_once(pn->items[2].byte_start, pn->items[2].byte_end,
                                       quote_kicad_string(new_val));
                    }
                } else {
                    SchematicProperty np;
                    np.key = std::string(key);
                    np.value = new_val;
                    np.hide = true;
                    if (const auto* at = item.find("at"); at && at->size() >= 3) {
                        np.x_mm = at->number_at(1);
                        np.y_mm = at->number_at(2);
                    }
                    std::ostringstream po;
                    emit_property(po, np, "\t\t");
                    const std::size_t ins = item.byte_end - 1;
                    patches.push_back({ins, ins, "\n" + po.str() + "\t"});
                }
            };

            if (upd.reference.has_value()) {
                patch_prop("Reference", *upd.reference);
                // Also update (instances (project ... (path ... (reference "...")))) in place.
                if (const auto* inst = item.find("instances")) {
                    for (const auto* proj : inst->find_all("project")) {
                        for (const auto* pnode : proj->find_all("path")) {
                            if (!upd.reference_path.empty() && pnode->atom_at(1) != upd.reference_path) continue;
                            if (const auto* rnode = pnode->find("reference")) {
                                if (rnode->size() >= 2 && rnode->items[1].atom != *upd.reference) {
                                    add_patch_once(rnode->items[1].byte_start, rnode->items[1].byte_end,
                                                   quote_kicad_string(*upd.reference));
                                }
                            }
                        }
                    }
                }
            }
            if (upd.value.has_value()) patch_prop("Value", *upd.value);
            if (upd.footprint.has_value()) patch_prop("Footprint", *upd.footprint);
            if (upd.datasheet.has_value()) patch_prop("Datasheet", *upd.datasheet);
            if (upd.description.has_value()) patch_prop("Description", *upd.description);
            for (const auto& [pk, pv] : upd.set_properties) {
                patch_prop(pk, pv);
            }

            auto patch_bool_flag = [&](std::string_view key, const std::optional<bool>& val) {
                if (!val.has_value()) return;
                const std::string atom = *val ? "yes" : "no";
                if (const auto* fn = item.find(key); fn && fn->size() >= 2) {
                    if (fn->items[1].atom != atom) {
                        add_patch_once(fn->items[1].byte_start, fn->items[1].byte_end, atom);
                    }
                }
            };
            patch_bool_flag("dnp", upd.dnp);
            patch_bool_flag("in_bom", upd.in_bom);
            patch_bool_flag("on_board", upd.on_board);

            if (upd.mirror) {
                const auto& axis = *upd.mirror;
                if (!axis.empty() && axis != "x" && axis != "y")
                    throw std::invalid_argument("Invalid mirror axis.");
                const std::string value = axis.empty() ? "" : "(mirror " + axis + ")";
                if (const auto* old = item.find("mirror")) {
                    add_patch_once(old->byte_start, old->byte_end, value);
                } else if (const auto* at = item.find("at"); at && !value.empty()) {
                    patches.push_back({at->byte_end, at->byte_end, "\n\t\t" + value});
                }
            }
            if (upd.x_mm.has_value() || upd.y_mm.has_value() || upd.angle_deg.has_value()) {
                if (const auto* at = item.find("at"); at && at->size() >= 3) {
                    const double nx = upd.x_mm.value_or(at->number_at(1));
                    const double ny = upd.y_mm.value_or(at->number_at(2));
                    const auto dx = nx - at->number_at(1), dy = ny - at->number_at(2);
                    if (dx != 0 || dy != 0) {
                        for (const auto* prop : item.find_all("property")) {
                            const auto* pos = prop->find("at");
                            if (!pos || pos->size() < 3) continue;
                            add_patch_once(pos->items[1].byte_start, pos->items[2].byte_end,
                                           fmt_num(pos->number_at(1) + dx) + " " + fmt_num(pos->number_at(2) + dy));
                        }
                    }
                    const double na = upd.angle_deg.value_or(at->size() >= 4 ? at->number_at(3) : 0.0);
                    add_patch_once(at->byte_start, at->byte_end,
                                   "(at " + fmt_num(nx) + " " + fmt_num(ny) + " " + fmt_num(na) + ")");
                }
            }

            ++res.updated_count;
            res.changes.push_back("updated symbol " + (ref.empty() ? uid : ref));
        }
        if (!matched) {
            throw std::invalid_argument("update_symbol target not found: " +
                                        (!upd.target_reference.empty() ? upd.target_reference : upd.target_uuid));
        }
    }

    // 4. In-place label updates
    for (const auto& lu : edits.update_labels) {
        bool matched = false;
        for (std::size_t i = 1; i < root.size(); ++i) {
            if (removed_indices.count(i)) continue;
            const auto& item = root.items[i];
            if (!item.is_list) continue;
            const std::string& h = item.head();
            if (!lu.kind.empty() && h != lu.kind) continue;
            if (h != "label" && h != "global_label" && h != "hierarchical_label") continue;
            const std::string uid = node_uuid(item);
            const std::string txt = (item.size() >= 2 && !item.items[1].is_list) ? item.items[1].atom : "";
            const bool hit = (!lu.target_uuid.empty() && uid == lu.target_uuid) ||
                             (!lu.target_text.empty() && txt == lu.target_text);
            if (!hit) continue;
            matched = true;
            if (lu.text.has_value() && item.size() >= 2 && item.items[1].atom != *lu.text) {
                add_patch_once(item.items[1].byte_start, item.items[1].byte_end,
                               quote_kicad_string(*lu.text));
            }
            if (lu.shape.has_value()) {
                if (const auto* sn = item.find("shape"); sn && sn->size() >= 2) {
                    add_patch_once(sn->items[1].byte_start, sn->items[1].byte_end, *lu.shape);
                }
            }
            if (lu.x_mm.has_value() || lu.y_mm.has_value() || lu.angle_deg.has_value()) {
                if (const auto* at = item.find("at"); at && at->size() >= 3) {
                    const double nx = lu.x_mm.value_or(at->number_at(1));
                    const double ny = lu.y_mm.value_or(at->number_at(2));
                    const double na = lu.angle_deg.value_or(at->size() >= 4 ? at->number_at(3) : 0.0);
                    add_patch_once(at->byte_start, at->byte_end,
                                   "(at " + fmt_num(nx) + " " + fmt_num(ny) + " " + fmt_num(na) + ")");
                }
            }
            ++res.updated_count;
            res.changes.push_back("updated " + h + " " + txt);
        }
        if (!matched) {
            throw std::invalid_argument("update_label target not found: " +
                                        (!lu.target_text.empty() ? lu.target_text : lu.target_uuid));
        }
    }

    // 5. In-place sheet updates
    for (const auto& su : edits.update_sheets) {
        bool matched = false;
        for (std::size_t i = 1; i < root.size(); ++i) {
            if (removed_indices.count(i)) continue;
            const auto& item = root.items[i];
            if (!item.is_list || item.head() != "sheet") continue;
            const std::string uid = node_uuid(item);
            const std::string sn = property_value(item, "Sheetname");
            const std::string sf = property_value(item, "Sheetfile");
            const bool hit = (!su.target_uuid.empty() && uid == su.target_uuid) ||
                             (!su.target_sheetname.empty() && sn == su.target_sheetname) ||
                             (!su.target_sheetfile.empty() && sf == su.target_sheetfile);
            if (!hit) continue;
            matched = true;
            if (su.sheetname.has_value()) {
                if (const auto* pn = find_property_node(item, "Sheetname")) {
                    add_patch_once(pn->items[2].byte_start, pn->items[2].byte_end,
                                   quote_kicad_string(*su.sheetname));
                }
            }
            if (su.sheetfile.has_value()) {
                if (!is_safe_relative_sheet_path(*su.sheetfile)) {
                    throw std::invalid_argument("unsafe sheetfile: " + *su.sheetfile);
                }
                if (const auto* pn = find_property_node(item, "Sheetfile")) {
                    add_patch_once(pn->items[2].byte_start, pn->items[2].byte_end,
                                   quote_kicad_string(*su.sheetfile));
                }
            }
            for (const auto& pr : su.rename_pins) {
                for (const auto* pin_n : item.find_all("pin")) {
                    if (pin_n->size() >= 2 && pin_n->items[1].atom == pr.old_name) {
                        add_patch_once(pin_n->items[1].byte_start, pin_n->items[1].byte_end,
                                       quote_kicad_string(pr.new_name));
                    }
                }
            }
            for (const auto& rmp : su.remove_pins) {
                for (const auto* pin_n : item.find_all("pin")) {
                    if (pin_n->size() >= 2 && pin_n->items[1].atom == rmp) {
                        const auto [s, e] = line_trim_span(raw_sch, pin_n->byte_start, pin_n->byte_end);
                        patches.push_back({s, e, ""});
                    }
                }
            }
            if (!su.add_pins.empty()) {
                std::string pin_block;
                for (std::size_t pi = 0; pi < su.add_pins.size(); ++pi) {
                    pin_block += format_sheet_pin_sexpr(su.add_pins[pi], eff_scope, uid, pi);
                }
                // Insert before (instances ...) inside sheet if present, else before closing ')'.
                std::size_t ins = item.byte_end - 1;
                if (const auto* inst = item.find("instances")) {
                    std::size_t ls = inst->byte_start;
                    while (ls > 0 && (raw_sch[ls - 1] == ' ' || raw_sch[ls - 1] == '\t')) --ls;
                    ins = ls;
                }
                const std::string lead = (ins > 0 && raw_sch[ins - 1] != '\n') ? "\n" : "";
                patches.push_back({ins, ins, lead + pin_block});
            }
            ++res.updated_count;
            res.changes.push_back("updated sheet " + (sn.empty() ? sf : sn));
        }
        if (!matched) {
            throw std::invalid_argument("update_sheet target not found");
        }
    }

    // 6. Net renames: rename matching label, global_label, hierarchical_label, and sheet pins in place.
    for (const auto& nr : edits.rename_nets) {
        if (nr.old_name.empty() || nr.new_name.empty() || nr.old_name == nr.new_name) continue;
        for (std::size_t i = 1; i < root.size(); ++i) {
            if (removed_indices.count(i)) continue;
            const auto& item = root.items[i];
            if (!item.is_list) continue;
            const std::string& h = item.head();
            if ((h == "label" || h == "global_label" || h == "hierarchical_label") &&
                item.size() >= 2 && !item.items[1].is_list && item.items[1].atom == nr.old_name) {
                add_patch_once(item.items[1].byte_start, item.items[1].byte_end,
                               quote_kicad_string(nr.new_name));
                ++res.updated_count;
                res.changes.push_back("renamed " + h + " " + nr.old_name + " -> " + nr.new_name);
            } else if (h == "sheet") {
                for (const auto* pin_n : item.find_all("pin")) {
                    if (pin_n->size() >= 2 && !pin_n->items[1].is_list && pin_n->items[1].atom == nr.old_name) {
                        add_patch_once(pin_n->items[1].byte_start, pin_n->items[1].byte_end,
                                       quote_kicad_string(nr.new_name));
                        ++res.updated_count;
                        res.changes.push_back("renamed sheet pin " + nr.old_name + " -> " + nr.new_name);
                    }
                }
            }
        }
    }

    // 7. Additions: ensure needed lib_symbols exist, then append new elements before sheet_instances / embedded_fonts.
    std::map<std::string, SchematicLibSymbol> added_libs;
    for (const auto& ls : edits.add_lib_symbols) {
        if (!existing_libs.count(ls.lib_id)) {
            added_libs[ls.lib_id] = ls;
        }
        existing_libs[ls.lib_id] = ls;
    }
    for (const auto& sym : edits.add_symbols) {
        if (!existing_libs.count(sym.lib_id)) {
            auto builtin = builtin_schematic_lib_symbol(sym.lib_id);
            if (!builtin) {
                throw std::invalid_argument("unknown library symbol '" + sym.lib_id + "' in add_symbols");
            }
            added_libs[sym.lib_id] = *builtin;
            existing_libs[sym.lib_id] = std::move(*builtin);
        }
    }

    if (!added_libs.empty()) {
        std::string lib_block;
        for (const auto& [_, ls] : added_libs) {
            lib_block += format_lib_symbol_sexpr(ls);
        }
        if (lib_symbols_node) {
            std::size_t ins = lib_symbols_node->byte_end - 1;
            while (ins > lib_symbols_node->byte_start &&
                   (raw_sch[ins - 1] == ' ' || raw_sch[ins - 1] == '\t')) {
                --ins;
            }
            const std::string lead = (ins > 0 && raw_sch[ins - 1] != '\n') ? "\n" : "";
            patches.push_back({ins, ins, lead + lib_block});
        } else {
            // Insert a new (lib_symbols ...) block right after paper or uuid.
            std::size_t ins = root.byte_end - 1;
            for (std::size_t i = 1; i < root.size(); ++i) {
                if (root.items[i].is_list &&
                    (root.items[i].head() == "paper" || root.items[i].head() == "uuid")) {
                    ins = root.items[i].byte_end;
                }
            }
            patches.push_back({ins, ins, "\n\t(lib_symbols\n" + lib_block + "\t)"});
        }
    }

    std::string append_block;
    for (std::size_t i = 0; i < edits.add_junctions.size(); ++i) {
        append_block += format_junction_sexpr(edits.add_junctions[i], eff_scope, 10000 + i);
        ++res.added_count;
        res.changes.push_back("added junction");
    }
    for (std::size_t i = 0; i < edits.add_no_connects.size(); ++i) {
        append_block += format_no_connect_sexpr(edits.add_no_connects[i], eff_scope, 10000 + i);
        ++res.added_count;
        res.changes.push_back("added no_connect");
    }
    for (std::size_t i = 0; i < edits.add_bus_entries.size(); ++i) {
        append_block += format_bus_entry_sexpr(edits.add_bus_entries[i], eff_scope, 10000 + i);
        ++res.added_count;
        res.changes.push_back("added bus_entry");
    }
    for (std::size_t i = 0; i < edits.add_buses.size(); ++i) {
        append_block += format_bus_sexpr(edits.add_buses[i], eff_scope, 10000 + i);
        ++res.added_count;
        res.changes.push_back("added bus");
    }
    for (std::size_t i = 0; i < edits.add_wires.size(); ++i) {
        append_block += format_wire_sexpr(edits.add_wires[i], eff_scope, 10000 + i);
        ++res.added_count;
        res.changes.push_back("added wire");
    }
    for (std::size_t i = 0; i < edits.add_labels.size(); ++i) {
        append_block += format_label_sexpr(edits.add_labels[i], eff_scope, 10000 + i);
        ++res.added_count;
        res.changes.push_back("added label " + edits.add_labels[i].text);
    }
    for (std::size_t i = 0; i < edits.add_global_labels.size(); ++i) {
        append_block += format_global_label_sexpr(edits.add_global_labels[i], eff_scope, 10000 + i);
        ++res.added_count;
        res.changes.push_back("added global_label " + edits.add_global_labels[i].text);
    }
    for (std::size_t i = 0; i < edits.add_hierarchical_labels.size(); ++i) {
        append_block += format_hierarchical_label_sexpr(edits.add_hierarchical_labels[i], eff_scope, 10000 + i);
        ++res.added_count;
        res.changes.push_back("added hierarchical_label " + edits.add_hierarchical_labels[i].text);
    }
    for (std::size_t i = 0; i < edits.add_symbols.size(); ++i) {
        const auto& sym = edits.add_symbols[i];
        append_block += format_placed_symbol_sexpr(sym, existing_libs.at(sym.lib_id),
                                                   eff_project, eff_path, eff_scope, 10000 + i);
        ++res.added_count;
        res.changes.push_back("added symbol " + sym.reference);
    }
    for (std::size_t i = 0; i < edits.add_sheets.size(); ++i) {
        append_block += format_subsheet_sexpr(edits.add_sheets[i], eff_project, eff_path,
                                              eff_scope, 10000 + i);
        ++res.added_count;
        res.changes.push_back("added sheet " + edits.add_sheets[i].sheetname);
    }

    if (!append_block.empty()) {
        std::size_t ins = root.byte_end > 0 ? root.byte_end - 1 : raw_sch.size();
        for (std::size_t i = 1; i < root.size(); ++i) {
            if (root.items[i].is_list &&
                (root.items[i].head() == "sheet_instances" || root.items[i].head() == "embedded_fonts")) {
                std::size_t ls = root.items[i].byte_start;
                while (ls > 0 && (raw_sch[ls - 1] == ' ' || raw_sch[ls - 1] == '\t')) --ls;
                ins = ls;
                break;
            }
        }
        const std::string lead = (ins > 0 && raw_sch[ins - 1] != '\n') ? "\n" : "";
        patches.push_back({ins, ins, lead + append_block});
    }

    res.updated_text = apply_byte_patches(raw_sch, patches);
    res.output_sha256 = input_sha256(res.updated_text);
    res.modified = (res.output_sha256 != res.input_sha256);
    return res;
}

static SchematicRemoveTarget parse_remove_target_json(const JsonValue& v) {
    if (v.kind == JsonValue::Kind::String) {
        SchematicRemoveTarget t;
        t.reference = v.str_val;
        t.text = v.str_val;
        t.uuid = v.str_val;
        return t;
    }
    if (v.kind != JsonValue::Kind::Object) throw std::invalid_argument("remove target must be object or string");
    reject_unknown_keys(v, {"uuid", "reference", "text", "x_mm", "y_mm", "x2_mm", "y2_mm"}, "remove_target");
    SchematicRemoveTarget t;
    t.uuid = get_str(v, "uuid", "");
    t.reference = get_str(v, "reference", "");
    t.text = get_str(v, "text", "");
    t.x_mm = get_opt_num(v, "x_mm");
    t.y_mm = get_opt_num(v, "y_mm");
    t.x2_mm = get_opt_num(v, "x2_mm");
    t.y2_mm = get_opt_num(v, "y2_mm");
    return t;
}

static SchematicEditSpec parse_one_edit_spec(const JsonValue& v) {
    if (v.kind != JsonValue::Kind::Object) throw std::invalid_argument("edit spec must be an object");
    reject_unknown_keys(
        v,
        {"target_sheet", "add_lib_symbols", "add_symbols", "update_symbols", "remove_symbols",
         "add_wires", "remove_wires", "add_buses", "remove_buses", "add_bus_entries",
         "remove_bus_entries", "add_junctions", "remove_junctions", "add_no_connects",
         "remove_no_connects", "add_labels", "add_global_labels", "add_hierarchical_labels",
         "update_labels", "remove_labels", "add_sheets", "update_sheets", "remove_sheets",
         "rename_nets"},
        "schematic_edit");

    SchematicEditSpec es;
    es.target_sheet = get_str(v, "target_sheet", "");
    if (!es.target_sheet.empty() && !is_safe_relative_sheet_path(es.target_sheet)) {
        throw std::invalid_argument("unsafe target_sheet: " + es.target_sheet);
    }
    auto parse_arr = [&](const std::string& key, auto fn) {
        auto it = v.obj_val.find(key);
        if (it == v.obj_val.end()) return;
        if (it->second.kind != JsonValue::Kind::Array) {
            throw std::invalid_argument("key '" + key + "' must be an array");
        }
        for (const auto& elem : it->second.arr_val) fn(elem);
    };

    parse_arr("add_lib_symbols", [&](const JsonValue& e) { es.add_lib_symbols.push_back(parse_lib_symbol_json(e)); });
    parse_arr("add_symbols", [&](const JsonValue& e) { es.add_symbols.push_back(parse_symbol_json(e)); });
    parse_arr("remove_symbols", [&](const JsonValue& e) { es.remove_symbols.push_back(parse_remove_target_json(e)); });
    parse_arr("add_wires", [&](const JsonValue& e) { es.add_wires.push_back(parse_wire_json(e)); });
    parse_arr("remove_wires", [&](const JsonValue& e) { es.remove_wires.push_back(parse_remove_target_json(e)); });
    parse_arr("add_buses", [&](const JsonValue& e) { es.add_buses.push_back(parse_bus_json(e)); });
    parse_arr("remove_buses", [&](const JsonValue& e) { es.remove_buses.push_back(parse_remove_target_json(e)); });
    parse_arr("add_bus_entries", [&](const JsonValue& e) { es.add_bus_entries.push_back(parse_bus_entry_json(e)); });
    parse_arr("remove_bus_entries", [&](const JsonValue& e) { es.remove_bus_entries.push_back(parse_remove_target_json(e)); });
    parse_arr("add_junctions", [&](const JsonValue& e) { es.add_junctions.push_back(parse_junction_json(e)); });
    parse_arr("remove_junctions", [&](const JsonValue& e) { es.remove_junctions.push_back(parse_remove_target_json(e)); });
    parse_arr("add_no_connects", [&](const JsonValue& e) { es.add_no_connects.push_back(parse_no_connect_json(e)); });
    parse_arr("remove_no_connects", [&](const JsonValue& e) { es.remove_no_connects.push_back(parse_remove_target_json(e)); });
    parse_arr("add_labels", [&](const JsonValue& e) { es.add_labels.push_back(parse_label_json(e)); });
    parse_arr("add_global_labels", [&](const JsonValue& e) { es.add_global_labels.push_back(parse_global_label_json(e)); });
    parse_arr("add_hierarchical_labels", [&](const JsonValue& e) { es.add_hierarchical_labels.push_back(parse_hlabel_json(e)); });
    parse_arr("remove_labels", [&](const JsonValue& e) { es.remove_labels.push_back(parse_remove_target_json(e)); });
    parse_arr("add_sheets", [&](const JsonValue& e) { es.add_sheets.push_back(parse_subsheet_json(e)); });
    parse_arr("remove_sheets", [&](const JsonValue& e) { es.remove_sheets.push_back(parse_remove_target_json(e)); });

    parse_arr("update_symbols", [&](const JsonValue& e) {
        if (e.kind != JsonValue::Kind::Object) throw std::invalid_argument("update_symbol must be an object");
        reject_unknown_keys(
            e,
            {"target_reference", "target_uuid", "reference", "value", "footprint", "datasheet",
             "description", "dnp", "in_bom", "on_board", "x_mm", "y_mm", "angle_deg",
             "set_properties"},
            "update_symbol");
        SchematicSymbolUpdate u;
        u.target_reference = get_str(e, "target_reference", "");
        u.target_uuid = get_str(e, "target_uuid", "");
        u.reference = get_opt_str(e, "reference");
        u.value = get_opt_str(e, "value");
        u.footprint = get_opt_str(e, "footprint");
        u.datasheet = get_opt_str(e, "datasheet");
        u.description = get_opt_str(e, "description");
        u.dnp = get_opt_bool(e, "dnp");
        u.in_bom = get_opt_bool(e, "in_bom");
        u.on_board = get_opt_bool(e, "on_board");
        u.x_mm = get_opt_num(e, "x_mm");
        u.y_mm = get_opt_num(e, "y_mm");
        u.angle_deg = get_opt_num(e, "angle_deg");
        if (auto it = e.obj_val.find("set_properties"); it != e.obj_val.end()) {
            if (it->second.kind != JsonValue::Kind::Object) {
                throw std::invalid_argument("set_properties must be an object");
            }
            for (const auto& [pk, pv] : it->second.obj_val) {
                if (pv.kind != JsonValue::Kind::String) {
                    throw std::invalid_argument("set_properties value must be a string");
                }
                u.set_properties.emplace_back(pk, pv.str_val);
            }
        }
        es.update_symbols.push_back(std::move(u));
    });

    parse_arr("update_labels", [&](const JsonValue& e) {
        if (e.kind != JsonValue::Kind::Object) throw std::invalid_argument("update_label must be an object");
        reject_unknown_keys(
            e, {"kind", "target_uuid", "target_text", "text", "shape", "x_mm", "y_mm", "angle_deg"},
            "update_label");
        SchematicLabelUpdate u;
        u.kind = get_str(e, "kind", "label");
        u.target_uuid = get_str(e, "target_uuid", "");
        u.target_text = get_str(e, "target_text", "");
        u.text = get_opt_str(e, "text");
        u.shape = get_opt_str(e, "shape");
        u.x_mm = get_opt_num(e, "x_mm");
        u.y_mm = get_opt_num(e, "y_mm");
        u.angle_deg = get_opt_num(e, "angle_deg");
        es.update_labels.push_back(std::move(u));
    });

    parse_arr("update_sheets", [&](const JsonValue& e) {
        if (e.kind != JsonValue::Kind::Object) throw std::invalid_argument("update_sheet must be an object");
        reject_unknown_keys(
            e,
            {"target_uuid", "target_sheetname", "target_sheetfile", "sheetname", "sheetfile",
             "add_pins", "rename_pins", "remove_pins"},
            "update_sheet");
        SchematicSheetUpdate u;
        u.target_uuid = get_str(e, "target_uuid", "");
        u.target_sheetname = get_str(e, "target_sheetname", "");
        u.target_sheetfile = get_str(e, "target_sheetfile", "");
        u.sheetname = get_opt_str(e, "sheetname");
        u.sheetfile = get_opt_str(e, "sheetfile");
        if (auto it = e.obj_val.find("add_pins"); it != e.obj_val.end()) {
            if (it->second.kind != JsonValue::Kind::Array) throw std::invalid_argument("add_pins must be an array");
            for (const auto& pv : it->second.arr_val) u.add_pins.push_back(parse_sheet_pin_json(pv));
        }
        if (auto it = e.obj_val.find("rename_pins"); it != e.obj_val.end()) {
            if (it->second.kind != JsonValue::Kind::Array) throw std::invalid_argument("rename_pins must be an array");
            for (const auto& rv : it->second.arr_val) {
                if (rv.kind != JsonValue::Kind::Object) throw std::invalid_argument("rename_pin must be an object");
                reject_unknown_keys(rv, {"old_name", "new_name"}, "rename_pin");
                u.rename_pins.push_back({get_str(rv, "old_name", "", true), get_str(rv, "new_name", "", true)});
            }
        }
        if (auto it = e.obj_val.find("remove_pins"); it != e.obj_val.end()) {
            if (it->second.kind != JsonValue::Kind::Array) throw std::invalid_argument("remove_pins must be an array");
            for (const auto& rv : it->second.arr_val) {
                if (rv.kind != JsonValue::Kind::String) throw std::invalid_argument("remove_pins item must be string");
                u.remove_pins.push_back(rv.str_val);
            }
        }
        es.update_sheets.push_back(std::move(u));
    });

    parse_arr("rename_nets", [&](const JsonValue& e) {
        if (e.kind != JsonValue::Kind::Object) throw std::invalid_argument("rename_net must be an object");
        reject_unknown_keys(e, {"old_name", "new_name"}, "rename_net");
        es.rename_nets.push_back({get_str(e, "old_name", "", true), get_str(e, "new_name", "", true)});
    });

    return es;
}

SchematicEditBatch parse_schematic_edit_json(std::string_view json_text) {
    JsonValue root;
    std::string err;
    StrictJsonParser parser(json_text);
    if (!parser.parse(root, err)) {
        throw std::invalid_argument("invalid schematic edit JSON: " + err);
    }
    if (root.kind != JsonValue::Kind::Object) {
        throw std::invalid_argument("schematic edit JSON must be an object");
    }
    const int sv = static_cast<int>(std::llround(get_num(root, "schema_version", 0.0, true)));
    if (sv != 1) {
        throw std::invalid_argument("unsupported schematic edit schema_version: " + std::to_string(sv));
    }

    SchematicEditBatch batch;
    batch.register_symbol_library = get_bool(root, "register_symbol_library");
    root.obj_val.erase("register_symbol_library");
    if (auto it = root.obj_val.find("sheets"); it != root.obj_val.end()) {
        reject_unknown_keys(root, {"schema_version", "sheets"}, "schematic_edit_batch");
        if (it->second.kind != JsonValue::Kind::Array) {
            throw std::invalid_argument("'sheets' must be an array");
        }
        for (const auto& elem : it->second.arr_val) {
            batch.sheet_edits.push_back(parse_one_edit_spec(elem));
        }
    } else {
        JsonValue copy = root;
        copy.obj_val.erase("schema_version");
        batch.sheet_edits.push_back(parse_one_edit_spec(copy));
    }
    return batch;
}

std::vector<SchematicEditResult> apply_schematic_project_edits(
    const std::string& root_sch_path,
    const SchematicEditBatch& batch,
    const std::string& output_path) {
    const fs::path root_p(root_sch_path);
    const fs::path root_dir = root_p.has_parent_path() ? root_p.parent_path() : fs::path(".");
    const std::string root_name = root_p.filename().string();

    const bool out_is_single_file =
        (!output_path.empty() && output_path.size() >= 10 &&
         output_path.substr(output_path.size() - 10) == ".kicad_sch");

    std::vector<SchematicEditResult> results;
    results.reserve(batch.sheet_edits.size());
    std::vector<detail::FileUpdate> writes;
    for (const auto& es : batch.sheet_edits) {
        const std::string rel = es.target_sheet.empty() ? root_name : normalize_rel_path(es.target_sheet);
        if (!is_safe_relative_sheet_path(rel)) {
            throw std::invalid_argument("unsafe target_sheet: " + rel);
        }
        const fs::path src_file = es.target_sheet.empty() ? root_p : (root_dir / fs::path(rel));
        const std::string raw = read_text_file(src_file.string());
        SchematicEditSpec local_es = es;
        local_es.target_sheet = rel;
        SchematicEditResult r = apply_schematic_edits(raw, local_es);

        fs::path dst_file = src_file;
        if (!output_path.empty()) {
            if (out_is_single_file) {
                if (batch.sheet_edits.size() > 1) {
                    throw std::invalid_argument(
                        "output path must be a directory when editing multiple schematic sheets");
                }
                dst_file = fs::path(output_path);
            } else {
                dst_file = fs::path(output_path) / fs::path(rel);
            }
        }
        if (batch.register_symbol_library) {
            r.updated_text = use_companion_symbols(r.updated_text);
            r.output_sha256 = input_sha256(r.updated_text);
            r.modified = r.input_sha256 != r.output_sha256;
            auto& update = writes.emplace_back(dst_file);
            if (src_file == dst_file && update.original != raw)
                throw std::runtime_error("The schematic changed during the edit.");
            update.candidate = &results.emplace_back(std::move(r)).updated_text;
        } else {
            write_text_file(dst_file.string(), r.updated_text);
            results.push_back(std::move(r));
        }
    }
    if (batch.register_symbol_library) {
        const fs::path out(output_path);
        const auto root = output_path.empty() ? root_p : (out_is_single_file ? out : out / root_name);
        detail::publish_with_symbol_library(root, std::move(writes));
    }
    return results;
}

std::string schematic_edit_report_json(const std::vector<SchematicEditResult>& results) {
    std::ostringstream o;
    o << "{\n";
    o << "  \"schema_version\": 1,\n";
    o << "  \"sheets\": [";
    for (std::size_t i = 0; i < results.size(); ++i) {
        const auto& r = results[i];
        if (i == 0) o << "\n";
        o << "    {\n";
        o << "      \"sheet_file\": " << json_esc(r.sheet_file) << ",\n";
        o << "      \"modified\": " << (r.modified ? "true" : "false") << ",\n";
        o << "      \"input_sha256\": " << json_esc(r.input_sha256) << ",\n";
        o << "      \"output_sha256\": " << json_esc(r.output_sha256) << ",\n";
        o << "      \"added_count\": " << r.added_count << ",\n";
        o << "      \"updated_count\": " << r.updated_count << ",\n";
        o << "      \"removed_count\": " << r.removed_count << ",\n";
        o << "      \"changes\": [";
        for (std::size_t ci = 0; ci < r.changes.size(); ++ci) {
            if (ci > 0) o << ", ";
            o << json_esc(r.changes[ci]);
        }
        o << "]\n";
        o << "    }" << (i + 1 < results.size() ? "," : "") << "\n";
    }
    o << (results.empty() ? "]\n" : "  ]\n");
    o << "}\n";
    return o.str();
}

// ---------------------------------------------------------------------------
// Clean-room hierarchical schematic netlist extractor
// ---------------------------------------------------------------------------

namespace {

struct WireSeg {
    GridPoint a;
    GridPoint b;
    int node_id = -1;
};

struct LabelNode {
    std::string text;
    GridPoint pt;
    int node_id = -1;
    int depth = 0;
    std::string sheet_prefix;  // "/" or "/sub/"
};

struct NetNameCandidate {
    int priority = 0;  // 3=power/global, 2=local label, 1=hierarchical/sheet pin
    int depth = 0;
    std::string name;
};

struct SheetInstanceWork {
    std::string rel_file;
    std::string sheetname_path;   // "/" or "/filter/"
    std::string pcb_uuid_prefix;  // "" for root, "/<sheet_uuid>" for child
    std::string sch_inst_path;    // "/<root_uuid>" or "/<root_uuid>/<sheet_uuid>"
    int depth = 0;
    // Parent sheet pin name -> DSU node id in parent sheet (for hierarchical linking).
    std::map<std::string, int> parent_pins;
};

}  // namespace

ExtractedSchematicNetlist extract_schematic_netlist_memory(
    const std::string& root_file_name,
    const std::map<std::string, std::string>& sheet_texts) {
    const std::string root_rel = normalize_rel_path(root_file_name);
    auto root_it = sheet_texts.find(root_rel);
    if (root_it == sheet_texts.end()) {
        throw std::invalid_argument("root schematic not found: " + root_rel);
    }

    ExtractedSchematicNetlist out;
    out.root_file = root_rel;
    out.root_sha256 = input_sha256(root_it->second);

    Dsu dsu;
    std::map<std::string, int> global_nets;  // global label / power rail -> dsu id
    std::map<int, std::vector<NetNameCandidate>> name_candidates;

    struct PinBinding {
        std::size_t comp_idx = 0;
        std::size_t pin_idx = 0;
        int dsu_node = -1;
    };
    std::vector<PinBinding> pin_bindings;
    std::set<std::string> loaded_set;

    auto global_dsu = [&](const std::string& name) -> int {
        auto it = global_nets.find(name);
        if (it != global_nets.end()) return it->second;
        const int id = dsu.make_set();
        global_nets[name] = id;
        name_candidates[id].push_back({3, 0, name});
        return id;
    };

    // Parse root first to get root UUID.
    const KiCadSExpr root_sexpr = parse_kicad_sexpr(root_it->second);
    if (!root_sexpr.is_list || root_sexpr.head() != "kicad_sch") {
        throw std::invalid_argument("not a KiCad .kicad_sch file: " + root_rel);
    }
    out.root_uuid = node_uuid(root_sexpr);

    std::vector<SheetInstanceWork> queue;
    queue.push_back({root_rel, "/", "", "/" + out.root_uuid, 0, {}});

    std::size_t qhead = 0;
    while (qhead < queue.size()) {
        const SheetInstanceWork cur = queue[qhead++];
        auto sit = sheet_texts.find(cur.rel_file);
        if (sit == sheet_texts.end()) {
            throw std::invalid_argument("missing child schematic file: " + cur.rel_file);
        }
        loaded_set.insert(cur.rel_file);

        const KiCadSExpr sx = parse_kicad_sexpr(sit->second);
        if (!sx.is_list || sx.head() != "kicad_sch") {
            throw std::invalid_argument("not a KiCad .kicad_sch file: " + cur.rel_file);
        }

        // Parse lib_symbols on this sheet.
        std::map<std::string, SchematicLibSymbol> libs;
        if (const auto* lsn = sx.find("lib_symbols")) {
            for (const auto* ls : lsn->find_all("symbol")) {
                SchematicLibSymbol parsed = parse_sexpr_lib_symbol(*ls);
                if (!parsed.lib_id.empty()) libs[parsed.lib_id] = std::move(parsed);
            }
        }

        // Point -> DSU node in this sheet instance.
        std::map<GridPoint, int> pt_node;
        auto node_at = [&](GridPoint p) -> int {
            auto it = pt_node.find(p);
            if (it != pt_node.end()) return it->second;
            const int id = dsu.make_set();
            pt_node[p] = id;
            return id;
        };

        std::vector<WireSeg> wires;
        std::vector<GridPoint> junctions;
        std::map<std::string, std::vector<int>> local_labels;
        std::map<std::string, std::vector<int>> hier_labels;
        // Track bus segments and bus entries so member labels also propagate across sheets if needed.
        std::vector<WireSeg> buses;
        std::vector<std::pair<GridPoint, GridPoint>> bus_entries;

        for (std::size_t i = 1; i < sx.size(); ++i) {
            const auto& item = sx.items[i];
            if (!item.is_list) continue;
            const std::string& h = item.head();
            if (h == "wire") {
                const auto* pts = item.find("pts");
                if (!pts) continue;
                auto xys = pts->find_all("xy");
                for (std::size_t k = 0; k + 1 < xys.size(); ++k) {
                    if (xys[k]->size() < 3 || xys[k + 1]->size() < 3) continue;
                    const GridPoint a = to_grid_pt(xys[k]->number_at(1), xys[k]->number_at(2));
                    const GridPoint b = to_grid_pt(xys[k + 1]->number_at(1), xys[k + 1]->number_at(2));
                    const int na = node_at(a);
                    const int nb = node_at(b);
                    dsu.unite(na, nb);
                    wires.push_back({a, b, na});
                }
            } else if (h == "bus") {
                const auto* pts = item.find("pts");
                if (!pts) continue;
                auto xys = pts->find_all("xy");
                for (std::size_t k = 0; k + 1 < xys.size(); ++k) {
                    if (xys[k]->size() < 3 || xys[k + 1]->size() < 3) continue;
                    const GridPoint a = to_grid_pt(xys[k]->number_at(1), xys[k]->number_at(2));
                    const GridPoint b = to_grid_pt(xys[k + 1]->number_at(1), xys[k + 1]->number_at(2));
                    buses.push_back({a, b, -1});
                }
            } else if (h == "bus_entry") {
                const auto* at = item.find("at");
                const auto* sz = item.find("size");
                if (at && at->size() >= 3 && sz && sz->size() >= 3) {
                    const double x = at->number_at(1);
                    const double y = at->number_at(2);
                    const double dx = sz->number_at(1);
                    const double dy = sz->number_at(2);
                    bus_entries.emplace_back(to_grid_pt(x, y), to_grid_pt(x + dx, y + dy));
                }
            } else if (h == "junction") {
                if (const auto* at = item.find("at"); at && at->size() >= 3) {
                    const GridPoint jp = to_grid_pt(at->number_at(1), at->number_at(2));
                    node_at(jp);
                    junctions.push_back(jp);
                }
            } else if (h == "label") {
                const std::string txt = (item.size() >= 2) ? item.items[1].atom : "";
                if (const auto* at = item.find("at"); !txt.empty() && at && at->size() >= 3) {
                    const GridPoint lp = to_grid_pt(at->number_at(1), at->number_at(2));
                    const int nid = node_at(lp);
                    local_labels[txt].push_back(nid);
                    // Only attach net name candidate for scalar labels (not vector bus labels like "D[0..3]").
                    if (expand_bus_members(txt).empty()) {
                        name_candidates[nid].push_back({2, cur.depth, cur.sheetname_path + txt});
                    }
                }
            } else if (h == "global_label") {
                const std::string txt = (item.size() >= 2) ? item.items[1].atom : "";
                if (const auto* at = item.find("at"); !txt.empty() && at && at->size() >= 3) {
                    const GridPoint lp = to_grid_pt(at->number_at(1), at->number_at(2));
                    const int nid = node_at(lp);
                    dsu.unite(nid, global_dsu(txt));
                }
            } else if (h == "hierarchical_label") {
                const std::string txt = (item.size() >= 2) ? item.items[1].atom : "";
                if (const auto* at = item.find("at"); !txt.empty() && at && at->size() >= 3) {
                    const GridPoint lp = to_grid_pt(at->number_at(1), at->number_at(2));
                    const int nid = node_at(lp);
                    hier_labels[txt].push_back(nid);
                    if (expand_bus_members(txt).empty()) {
                        name_candidates[nid].push_back({1, cur.depth, cur.sheetname_path + txt});
                    }
                }
            }
        }

        // Connect placed symbols (and power symbols).
        for (std::size_t i = 1; i < sx.size(); ++i) {
            const auto& item = sx.items[i];
            if (!item.is_list || item.head() != "symbol") continue;
            const auto* lid_n = item.find("lib_id");
            if (!lid_n || lid_n->size() < 2) continue;
            const std::string lib_id = lid_n->items[1].atom;
            const auto* at_n = item.find("at");
            const double sym_x = (at_n && at_n->size() >= 3) ? at_n->number_at(1) : 0.0;
            const double sym_y = (at_n && at_n->size() >= 3) ? at_n->number_at(2) : 0.0;
            const double sym_ang = (at_n && at_n->size() >= 4) ? at_n->number_at(3) : 0.0;
            std::string mirror;
            if (const auto* mn = item.find("mirror"); mn && mn->size() >= 2) {
                mirror = mn->items[1].atom;
            }
            int unit = 1;
            if (const auto* un = item.find("unit"); un && un->size() >= 2) {
                unit = static_cast<int>(std::llround(un->number_at(1)));
            }
            bool on_board = true;
            if (const auto* ob = item.find("on_board"); ob && ob->size() >= 2 && ob->items[1].atom == "no") {
                on_board = false;
            }
            bool in_bom = true;
            if (const auto* ib = item.find("in_bom"); ib && ib->size() >= 2 && ib->items[1].atom == "no") {
                in_bom = false;
            }
            bool dnp = false;
            if (const auto* dn = item.find("dnp"); dn && dn->size() >= 2 && dn->items[1].atom == "yes") {
                dnp = true;
            }

            // Resolve reference from (instances ...) matching current hierarchy path if present.
            std::string ref = property_value(item, "Reference");
            if (const auto* inst = item.find("instances")) {
                for (const auto* proj : inst->find_all("project")) {
                    for (const auto* pn : proj->find_all("path")) {
                        if (pn->size() >= 2 && pn->items[1].atom == cur.sch_inst_path) {
                            if (const auto* rn = pn->find("reference"); rn && rn->size() >= 2) {
                                ref = rn->items[1].atom;
                            }
                        }
                    }
                }
            }
            const std::string val = property_value(item, "Value");
            const std::string fp = property_value(item, "Footprint");
            const std::string ds = property_value(item, "Datasheet");
            const std::string desc = property_value(item, "Description");
            const std::string sym_uid = node_uuid(item);

            const SchematicLibSymbol* lib_ptr = nullptr;
            auto lit = libs.find(lib_id);
            if (lit != libs.end()) lib_ptr = &lit->second;

            const bool is_pwr = (lib_ptr && lib_ptr->is_power) || is_power_reference(ref);
            if (is_pwr) {
                // Connect power symbol pin to its global rail (skip PWR_FLAG which has power_out).
                if (lib_ptr) {
                    for (const auto& p : lib_ptr->pins) {
                        if (p.unit != unit && p.unit != 0) continue;
                        if (p.electrical_type == "power_out" && (val == "PWR_FLAG" || p.name == "pwr" || p.name.empty())) {
                            continue;
                        }
                        const std::string rail = !p.name.empty() ? p.name : val;
                        if (!rail.empty()) {
                            const GridPoint wp = transform_symbol_pin(sym_x, sym_y, sym_ang, mirror,
                                                                      p.at_x_mm, p.at_y_mm);
                            const int nid = node_at(wp);
                            dsu.unite(nid, global_dsu(rail));
                        }
                    }
                }
                continue;
            }

            if (!on_board) continue;

            SchematicComponent comp;
            comp.reference = ref;
            comp.value = val;
            comp.footprint = fp;
            comp.datasheet = ds;
            comp.description = desc;
            comp.uuid = sym_uid;
            comp.path = cur.pcb_uuid_prefix + "/" + sym_uid;
            comp.sheetname = cur.sheetname_path;
            comp.sheetfile = cur.rel_file;
            comp.dnp = dnp;
            comp.exclude_from_bom = !in_bom;

            const std::size_t comp_idx = out.components.size();
            if (lib_ptr) {
                for (const auto& p : lib_ptr->pins) {
                    if (p.unit != unit && p.unit != 0) continue;
                    const GridPoint wp =
                        transform_symbol_pin(sym_x, sym_y, sym_ang, mirror, p.at_x_mm, p.at_y_mm);
                    const int nid = node_at(wp);
                    const std::size_t pin_idx = comp.pins.size();
                    comp.pins.push_back({p.number, p.name, p.electrical_type, ""});
                    pin_bindings.push_back({comp_idx, pin_idx, nid});
                }
            }
            out.components.push_back(std::move(comp));
        }

        // Queue child sheets and collect sheet pins on this sheet.
        for (std::size_t i = 1; i < sx.size(); ++i) {
            const auto& item = sx.items[i];
            if (!item.is_list || item.head() != "sheet") continue;
            const std::string suid = node_uuid(item);
            const std::string sname = property_value(item, "Sheetname");
            const std::string sfile = normalize_rel_path(property_value(item, "Sheetfile"));
            if (sfile.empty()) continue;

            SheetInstanceWork child;
            const fs::path cur_dir = fs::path(cur.rel_file).parent_path();
            child.rel_file = cur_dir.empty() ? sfile : normalize_rel_path((cur_dir / fs::path(sfile)).string());
            child.sheetname_path = cur.sheetname_path + sname + "/";
            child.pcb_uuid_prefix = cur.pcb_uuid_prefix + "/" + suid;
            child.sch_inst_path = cur.sch_inst_path + "/" + suid;
            child.depth = cur.depth + 1;

            for (const auto* pnode : item.find_all("pin")) {
                if (pnode->size() < 2) continue;
                const std::string pname = pnode->items[1].atom;
                if (const auto* at = pnode->find("at"); at && at->size() >= 3) {
                    const GridPoint pp = to_grid_pt(at->number_at(1), at->number_at(2));
                    const int nid = node_at(pp);
                    child.parent_pins[pname] = nid;
                    if (expand_bus_members(pname).empty()) {
                        name_candidates[nid].push_back({1, cur.depth, cur.sheetname_path + pname});
                    }
                }
            }
            queue.push_back(std::move(child));
        }

        // Join every point (pin, label, junction, sheet pin, wire endpoint) that lies on the interior
        // of any wire segment (handles T-junctions and labels placed along a wire).
        for (const auto& [pt, nid] : pt_node) {
            for (const auto& w : wires) {
                if (point_on_segment(pt, w.a, w.b)) {
                    dsu.unite(nid, w.node_id);
                }
            }
        }
        (void)junctions;
        (void)buses;
        (void)bus_entries;

        // Unite all same-name local labels within this sheet instance.
        for (const auto& [ltxt, nids] : local_labels) {
            for (std::size_t k = 1; k < nids.size(); ++k) {
                dsu.unite(nids[0], nids[k]);
            }
        }
        // Unite all same-name hierarchical labels within this sheet instance.
        for (const auto& [htxt, nids] : hier_labels) {
            for (std::size_t k = 1; k < nids.size(); ++k) {
                dsu.unite(nids[0], nids[k]);
            }
        }

        // Link child hierarchical labels to parent sheet pins (including vector bus expansion).
        for (const auto& [pname, parent_nid] : cur.parent_pins) {
            auto hit = hier_labels.find(pname);
            if (hit != hier_labels.end() && !hit->second.empty()) {
                dsu.unite(parent_nid, hit->second.front());
            }
            // If pname is a vector bus (e.g. "BUS[0..1]"), link matching member local labels across boundary.
            const auto members = expand_bus_members(pname);
            if (!members.empty()) {
                for (const auto& m : members) {
                    auto mit = local_labels.find(m);
                    if (mit != local_labels.end() && !mit->second.empty()) {
                        // Also check if parent had a local label with the same member name via global/parent link.
                        // Link via dedicated bus-member channel keyed by parent_nid + member name.
                        const std::string bus_key = "__bus_" + std::to_string(dsu.find(parent_nid)) + "_" + m;
                        auto bit = global_nets.find(bus_key);
                        if (bit != global_nets.end()) {
                            dsu.unite(bit->second, mit->second.front());
                        } else {
                            global_nets[bus_key] = mit->second.front();
                        }
                    }
                }
            }
        }
    }

    // Group all connected pin bindings by DSU root.
    std::map<int, std::vector<std::size_t>> root_to_bindings;
    for (std::size_t bi = 0; bi < pin_bindings.size(); ++bi) {
        root_to_bindings[dsu.find(pin_bindings[bi].dsu_node)].push_back(bi);
    }

    // Aggregate name candidates by DSU root.
    std::map<int, std::vector<NetNameCandidate>> root_candidates;
    for (const auto& [nid, cands] : name_candidates) {
        const int r = dsu.find(nid);
        auto& dst = root_candidates[r];
        dst.insert(dst.end(), cands.begin(), cands.end());
    }

    // Assign final deterministic KiCad 10 net name to every connected group.
    std::map<std::string, std::vector<std::pair<std::string, std::string>>> net_nodes;
    for (const auto& [r, bind_indices] : root_to_bindings) {
        std::string resolved_name;
        auto cit = root_candidates.find(r);
        if (cit != root_candidates.end() && !cit->second.empty()) {
            auto cands = cit->second;
            std::sort(cands.begin(), cands.end(), [](const NetNameCandidate& a, const NetNameCandidate& b) {
                if (a.priority != b.priority) return a.priority > b.priority;
                if (a.depth != b.depth) return a.depth < b.depth;
                return a.name < b.name;
            });
            resolved_name = cands.front().name;
        } else if (bind_indices.size() >= 2) {
            // Unlabeled multi-pin net: deterministic KiCad 10 name "Net-(<ref>-Pad<num>)".
            std::vector<std::tuple<std::string, std::string, std::string>> sorted_pins;
            for (std::size_t bi : bind_indices) {
                const auto& b = pin_bindings[bi];
                const auto& comp = out.components[b.comp_idx];
                const auto& pin = comp.pins[b.pin_idx];
                sorted_pins.emplace_back(comp.reference, pin.number, pin.name);
            }
            std::sort(sorted_pins.begin(), sorted_pins.end());
            const auto& [ref0, num0, pname0] = sorted_pins.front();
            if (!pname0.empty() && pname0 != "~") {
                resolved_name = "Net-(" + ref0 + "-" + pname0 + ")";
            } else {
                resolved_name = "Net-(" + ref0 + "-Pad" + num0 + ")";
            }
        } else {
            // Single-pin unconnected pad: empty net name (matches KiCad PCB unconnected pads).
            resolved_name.clear();
        }

        for (std::size_t bi : bind_indices) {
            const auto& b = pin_bindings[bi];
            out.components[b.comp_idx].pins[b.pin_idx].net_name = resolved_name;
            if (!resolved_name.empty()) {
                net_nodes[resolved_name].emplace_back(out.components[b.comp_idx].reference,
                                                      out.components[b.comp_idx].pins[b.pin_idx].number);
            }
        }
    }

    // Sort components and nets deterministically.
    std::sort(out.components.begin(), out.components.end(),
              [](const SchematicComponent& a, const SchematicComponent& b) {
                  if (a.reference != b.reference) return a.reference < b.reference;
                  return a.path < b.path;
              });
    for (auto& c : out.components) {
        std::sort(c.pins.begin(), c.pins.end(),
                  [](const SchematicComponentPin& a, const SchematicComponentPin& b) {
                      return a.number < b.number;
                  });
    }
    for (auto& [nname, nodes] : net_nodes) {
        std::sort(nodes.begin(), nodes.end());
        out.nets.push_back({nname, std::move(nodes)});
    }
    out.loaded_sheets.assign(loaded_set.begin(), loaded_set.end());
    return out;
}

ExtractedSchematicNetlist extract_schematic_netlist_file(const std::string& root_sch_path) {
    const fs::path root_p(root_sch_path);
    const fs::path root_dir = root_p.has_parent_path() ? root_p.parent_path() : fs::path(".");
    const std::string root_name = root_p.filename().string();

    std::map<std::string, std::string> texts;
    std::vector<std::string> pending = {root_name};
    std::set<std::string> visited;

    while (!pending.empty()) {
        const std::string rel = pending.back();
        pending.pop_back();
        if (!visited.insert(rel).second) continue;
        if (!is_safe_relative_sheet_path(rel)) {
            throw std::invalid_argument("unsafe child schematic path: " + rel);
        }
        const fs::path full = (rel == root_name) ? root_p : (root_dir / fs::path(rel));
        const std::string text = read_text_file(full.string());
        const KiCadSExpr sx = parse_kicad_sexpr(text);
        const fs::path rel_dir = fs::path(rel).parent_path();
        for (const auto* sh : sx.find_all("sheet")) {
            const std::string sf = normalize_rel_path(property_value(*sh, "Sheetfile"));
            if (sf.empty()) continue;
            const std::string child_rel =
                rel_dir.empty() ? sf : normalize_rel_path((rel_dir / fs::path(sf)).string());
            if (!is_safe_relative_sheet_path(child_rel)) {
                throw std::invalid_argument("unsafe child schematic path: " + child_rel);
            }
            if (!visited.count(child_rel)) pending.push_back(child_rel);
        }
        texts[rel] = text;
    }
    return extract_schematic_netlist_memory(root_name, texts);
}

// ---------------------------------------------------------------------------
// Forward synchronization: .kicad_sch -> .kicad_pcb
// ---------------------------------------------------------------------------

BoardSyncReport sync_schematic_to_pcb(const ExtractedSchematicNetlist& netlist,
                                      const KiCadPcb& pcb,
                                      const BoardSyncOptions& options) {
    BoardSyncReport rep;
    rep.direction = "forward";
    rep.schematic_sha256 = netlist.root_sha256;
    rep.input_pcb_sha256 = input_sha256(pcb.raw_text);

    // Extract PCB footprint paths and index existing footprints.
    struct PcbFpInfo {
        std::size_t fp_idx = 0;
        std::size_t top_idx = 0;
        std::string reference;
        std::string value;
        std::string library_id;
        std::string path;
    };
    std::vector<PcbFpInfo> pcb_fps;
    std::map<std::string, std::size_t> path_to_pcb_fp;
    std::map<std::string, std::size_t> ref_to_pcb_fp;
    for (std::size_t i = 0; i < pcb.footprints.size(); ++i) {
        const auto& fp = pcb.footprints[i];
        PcbFpInfo info;
        info.fp_idx = i;
        info.top_idx = fp.top_level_index;
        info.reference = fp.reference;
        info.value = fp.value;
        info.library_id = fp.library_id;
        const auto& node = pcb.root.items[fp.top_level_index];
        if (const auto* pn = node.find("path"); pn && pn->size() >= 2 && !pn->items[1].is_list) {
            info.path = pn->items[1].atom;
        }
        if (!info.path.empty()) path_to_pcb_fp[info.path] = i;
        if (!info.reference.empty()) ref_to_pcb_fp[info.reference] = i;
        pcb_fps.push_back(std::move(info));
    }

    // Match schematic components to existing PCB footprints (prefer path, fallback to reference).
    std::vector<std::optional<std::size_t>> comp_to_pcb(netlist.components.size());
    std::set<std::size_t> matched_pcb_fps;
    for (std::size_t ci = 0; ci < netlist.components.size(); ++ci) {
        const auto& comp = netlist.components[ci];
        if (!comp.path.empty()) {
            auto pit = path_to_pcb_fp.find(comp.path);
            if (pit != path_to_pcb_fp.end() && !matched_pcb_fps.count(pit->second)) {
                comp_to_pcb[ci] = pit->second;
                matched_pcb_fps.insert(pit->second);
                continue;
            }
        }
    }
    for (std::size_t ci = 0; ci < netlist.components.size(); ++ci) {
        if (comp_to_pcb[ci].has_value()) continue;
        const auto& comp = netlist.components[ci];
        auto rit = ref_to_pcb_fp.find(comp.reference);
        if (rit != ref_to_pcb_fp.end() && !matched_pcb_fps.count(rit->second)) {
            comp_to_pcb[ci] = rit->second;
            matched_pcb_fps.insert(rit->second);
        }
    }

    // Snapshot old and new pad sets per net to detect added, removed, renamed, and modified nets.
    std::map<std::string, std::set<std::string>> old_net_pads;
    std::map<std::string, std::set<std::string>> new_net_pads;
    std::map<std::pair<std::string, std::string>, std::string> pad_old_to_new_transitions;
    std::map<std::string, std::set<std::string>> old_net_targets;

    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (!pad.net_name.empty()) {
                old_net_pads[pad.net_name].insert(fp.reference + "." + pad.pad_number);
            }
        }
    }
    for (const auto& comp : netlist.components) {
        for (const auto& pin : comp.pins) {
            if (!pin.net_name.empty()) {
                new_net_pads[pin.net_name].insert(comp.reference + "." + pin.number);
            }
        }
    }

    // Track pad-level net transitions on matched footprints to detect clean 1-to-1 net renames.
    for (std::size_t ci = 0; ci < netlist.components.size(); ++ci) {
        if (!comp_to_pcb[ci].has_value()) continue;
        const auto& comp = netlist.components[ci];
        const auto& fp = pcb.footprints[*comp_to_pcb[ci]];
        std::map<std::string, std::string> sch_pad_net;
        for (const auto& p : comp.pins) sch_pad_net[p.number] = p.net_name;
        for (const auto& pad : fp.pads) {
            auto it = sch_pad_net.find(pad.pad_number);
            const std::string new_n = (it != sch_pad_net.end()) ? it->second : "";
            if (!pad.net_name.empty() && !new_n.empty() && pad.net_name != new_n) {
                old_net_targets[pad.net_name].insert(new_n);
            }
        }
    }

    // A net A -> B is a rename if A no longer exists in new_net_pads, B did not exist in old_net_pads,
    // and every transitioned pad from A went exclusively to B (and no other old net maps to B).
    std::map<std::string, std::string> rename_map;
    std::set<std::string> rename_targets_used;
    for (const auto& [old_n, targets] : old_net_targets) {
        if (old_net_pads.count(old_n) == 0) continue;
        if (new_net_pads.count(old_n) > 0) continue;
        if (targets.size() != 1) continue;
        const std::string& new_n = *targets.begin();
        if (old_net_pads.count(new_n) > 0) continue;
        if (rename_targets_used.count(new_n) > 0) continue;
        // Verify no pad of old_n stayed on old_n or went to a different net.
        bool all_moved = true;
        for (std::size_t ci = 0; ci < netlist.components.size(); ++ci) {
            if (!comp_to_pcb[ci].has_value()) continue;
            const auto& comp = netlist.components[ci];
            const auto& fp = pcb.footprints[*comp_to_pcb[ci]];
            std::map<std::string, std::string> sch_pad_net;
            for (const auto& p : comp.pins) sch_pad_net[p.number] = p.net_name;
            for (const auto& pad : fp.pads) {
                if (pad.net_name != old_n) continue;
                auto it = sch_pad_net.find(pad.pad_number);
                if (it == sch_pad_net.end() || it->second != new_n) {
                    all_moved = false;
                    break;
                }
            }
            if (!all_moved) break;
        }
        if (all_moved) {
            rename_map[old_n] = new_n;
            rename_targets_used.insert(new_n);
            rep.renamed_nets.push_back({old_n, new_n});
        }
    }

    for (const auto& [n, _] : new_net_pads) {
        if (!old_net_pads.count(n) && !rename_targets_used.count(n)) {
            rep.added_nets.push_back(n);
        }
    }
    for (const auto& [n, _] : old_net_pads) {
        if (!new_net_pads.count(n) && !rename_map.count(n)) {
            rep.removed_nets.push_back(n);
        }
    }
    for (const auto& [n, npads] : new_net_pads) {
        auto oit = old_net_pads.find(n);
        if (oit == old_net_pads.end()) continue;
        SyncNetModify mod;
        mod.name = n;
        for (const auto& p : npads) {
            if (!oit->second.count(p)) mod.added_pads.push_back(p);
        }
        for (const auto& p : oit->second) {
            if (!npads.count(p)) mod.removed_pads.push_back(p);
        }
        if (!mod.added_pads.empty() || !mod.removed_pads.empty()) {
            rep.modified_nets.push_back(std::move(mod));
        }
    }

    // Build byte-span patches on pcb.raw_text.
    std::vector<ByteSpanPatch> patches;
    std::set<std::size_t> patched_starts;
    auto push_patch = [&](std::size_t s, std::size_t e, std::string text) {
        if (!patched_starts.insert(s).second) return;
        patches.push_back({s, e, std::move(text)});
    };

    // Prepare numeric net table map (for KiCad 6-9 boards with uses_named_nets == false).
    std::map<std::string, int> net_ids;
    int max_net_id = 0;
    for (const auto& n : pcb.nets) {
        if (!n.name.empty()) net_ids[n.name] = n.id;
        max_net_id = std::max(max_net_id, n.id);
    }

    std::vector<KiCadNet> new_numeric_nets;
    if (!pcb.uses_named_nets) {
        // Rename existing (net <id> "<old>") entries in place when renamed.
        for (std::size_t i = 1; i < pcb.root.size(); ++i) {
            const auto& item = pcb.root.items[i];
            if (!item.is_list || item.head() != "net" || item.size() < 3) continue;
            const std::string& old_n = item.items[2].atom;
            auto rit = rename_map.find(old_n);
            if (rit != rename_map.end()) {
                const int nid = static_cast<int>(std::llround(item.number_at(1)));
                push_patch(item.items[2].byte_start, item.items[2].byte_end,
                           quote_kicad_string(rit->second));
                net_ids.erase(old_n);
                net_ids[rit->second] = nid;
            }
        }
        // Allocate IDs for brand-new nets.
        for (const auto& [n, _] : new_net_pads) {
            if (!net_ids.count(n)) {
                const int nid = ++max_net_id;
                net_ids[n] = nid;
                new_numeric_nets.push_back({nid, n});
            }
        }
    }

    // Patch matched footprints in place (keeping exact placement & graphics verbatim).
    for (std::size_t ci = 0; ci < netlist.components.size(); ++ci) {
        if (!comp_to_pcb[ci].has_value()) continue;
        const auto& comp = netlist.components[ci];
        const std::size_t fp_i = *comp_to_pcb[ci];
        const auto& fp = pcb.footprints[fp_i];
        const auto& fp_info = pcb_fps[fp_i];
        const auto& fp_node = pcb.root.items[fp.top_level_index];

        ++rep.preserved_footprints;

        SyncFootprintModify mod;
        mod.old_reference = fp.reference;
        mod.reference = comp.reference;
        mod.old_value = fp.value;
        mod.value = comp.value;
        mod.old_footprint = fp.library_id;
        mod.footprint = comp.footprint.empty() ? fp.library_id : comp.footprint;
        mod.path = comp.path;
        bool fp_changed = false;

        // Patch Reference property (or legacy fp_text reference).
        if (fp.reference != comp.reference) {
            fp_changed = true;
            if (const auto* pn = find_property_node(fp_node, "Reference")) {
                push_patch(pn->items[2].byte_start, pn->items[2].byte_end, quote_kicad_string(comp.reference));
            } else {
                for (const auto* ft : fp_node.find_all("fp_text")) {
                    if (ft->size() >= 3 && ft->items[1].atom == "reference") {
                        push_patch(ft->items[2].byte_start, ft->items[2].byte_end,
                                   quote_kicad_string(comp.reference));
                        break;
                    }
                }
            }
        }

        // Patch Value property (or legacy fp_text value).
        if (fp.value != comp.value) {
            fp_changed = true;
            if (const auto* pn = find_property_node(fp_node, "Value")) {
                push_patch(pn->items[2].byte_start, pn->items[2].byte_end, quote_kicad_string(comp.value));
            } else {
                for (const auto* ft : fp_node.find_all("fp_text")) {
                    if (ft->size() >= 3 && ft->items[1].atom == "value") {
                        push_patch(ft->items[2].byte_start, ft->items[2].byte_end,
                                   quote_kicad_string(comp.value));
                        break;
                    }
                }
            }
        }

        // Patch library_id header when schematic specifies a non-empty footprint that differs.
        if (!comp.footprint.empty() && fp.library_id != comp.footprint && fp_node.size() >= 2) {
            fp_changed = true;
            push_patch(fp_node.items[1].byte_start, fp_node.items[1].byte_end,
                       quote_kicad_string(comp.footprint));
            if (const auto* fpp = find_property_node(fp_node, "Footprint")) {
                push_patch(fpp->items[2].byte_start, fpp->items[2].byte_end,
                           quote_kicad_string(comp.footprint));
            }
        }

        // Sync (path ...), (sheetname ...), (sheetfile ...), Datasheet and Description metadata
        // so KiCad 10 --schematic-parity has zero field mismatches.
        std::string meta_inserts;
        auto sync_fp_field = [&](std::string_view key, const std::string& desired) {
            if (const auto* pn = find_property_node(fp_node, key)) {
                if (pn->items[2].atom != desired) {
                    push_patch(pn->items[2].byte_start, pn->items[2].byte_end, quote_kicad_string(desired));
                }
            } else if (!desired.empty()) {
                const std::string puid =
                    deterministic_schematic_uuid("pcb_fp_field", fp.uuid + "|" + std::string(key));
                meta_inserts += pcb.newline + pcb.indent + "\t(property " + quote_kicad_string(key) + " " +
                                quote_kicad_string(desired) + " (at 0 0 0) (layer \"F.Fab\") (hide yes) (uuid " +
                                quote_kicad_string(puid) +
                                ") (effects (font (size 1.27 1.27))))";
            }
        };
        sync_fp_field("Datasheet", comp.datasheet);
        sync_fp_field("Description", comp.description);
        if (!comp.path.empty()) {
            if (const auto* pn = fp_node.find("path"); pn && pn->size() >= 2) {
                if (pn->items[1].atom != comp.path) {
                    push_patch(pn->items[1].byte_start, pn->items[1].byte_end, quote_kicad_string(comp.path));
                }
            } else {
                meta_inserts += pcb.newline + pcb.indent + "\t(path " + quote_kicad_string(comp.path) + ")";
            }
        }
        if (!comp.sheetname.empty()) {
            if (const auto* sn = fp_node.find("sheetname"); sn && sn->size() >= 2) {
                if (sn->items[1].atom != comp.sheetname) {
                    push_patch(sn->items[1].byte_start, sn->items[1].byte_end,
                               quote_kicad_string(comp.sheetname));
                }
            } else {
                meta_inserts += pcb.newline + pcb.indent + "\t(sheetname " + quote_kicad_string(comp.sheetname) + ")";
            }
        }
        if (!comp.sheetfile.empty()) {
            if (const auto* sf = fp_node.find("sheetfile"); sf && sf->size() >= 2) {
                if (sf->items[1].atom != comp.sheetfile) {
                    push_patch(sf->items[1].byte_start, sf->items[1].byte_end,
                               quote_kicad_string(comp.sheetfile));
                }
            } else {
                meta_inserts += pcb.newline + pcb.indent + "\t(sheetfile " + quote_kicad_string(comp.sheetfile) + ")";
            }
        }
        if (!meta_inserts.empty()) {
            const std::size_t ins = fp_node.byte_end - 1;
            patches.push_back({ins, ins, meta_inserts + pcb.newline + pcb.indent});
        }

        // Patch pad-to-net assignments in place.
        std::map<std::string, std::string> sch_pad_net;
        for (const auto& pin : comp.pins) sch_pad_net[pin.number] = pin.net_name;

        for (const auto* pad_n : fp_node.find_all("pad")) {
            if (pad_n->size() < 2 || pad_n->items[1].is_list) continue;
            const std::string& pnum = pad_n->items[1].atom;
            auto it = sch_pad_net.find(pnum);
            if (it == sch_pad_net.end()) continue;
            const std::string& target_net = it->second;

            const auto* net_n = pad_n->find("net");
            std::string cur_net;
            if (net_n) {
                if (net_n->size() >= 3 && !net_n->items[2].is_list) cur_net = net_n->items[2].atom;
                else if (net_n->size() >= 2 && !net_n->items[1].is_list) cur_net = net_n->items[1].atom;
            }
            if (cur_net == target_net) continue;

            fp_changed = true;
            mod.pad_changes.push_back({pnum, cur_net, target_net});

            std::string new_net_expr;
            if (!target_net.empty()) {
                if (pcb.uses_named_nets) {
                    new_net_expr = "(net " + quote_kicad_string(target_net) + ")";
                } else {
                    const int nid = net_ids.count(target_net) ? net_ids.at(target_net) : 0;
                    new_net_expr = "(net " + std::to_string(nid) + " " + quote_kicad_string(target_net) + ")";
                }
            }

            if (net_n) {
                push_patch(net_n->byte_start, net_n->byte_end, new_net_expr);
            } else if (!new_net_expr.empty()) {
                const std::size_t ins = pad_n->byte_end - 1;
                patches.push_back({ins, ins, " " + new_net_expr});
            }
        }

        if (fp_changed) {
            rep.modified_footprints.push_back(std::move(mod));
        }
        (void)fp_info;
    }

    // Remove extra PCB footprints when enabled.
    if (options.remove_extra_footprints) {
        for (std::size_t fi = 0; fi < pcb.footprints.size(); ++fi) {
            if (matched_pcb_fps.count(fi)) continue;
            const auto& fp = pcb.footprints[fi];
            const auto& node = pcb.root.items[fp.top_level_index];
            const auto [s, e] = line_trim_span(pcb.raw_text, node.byte_start, node.byte_end);
            push_patch(s, e, "");
            rep.removed_footprints.push_back({fp.reference, fp.value, fp.library_id, pcb_fps[fi].path});
        }
    }

    // Update existing copper net names in place when nets are renamed (preserving exact coordinates!).
    const int total_copper = static_cast<int>(pcb.segments.size() + pcb.arcs.size() +
                                              pcb.vias.size() + pcb.zones.size());
    rep.preserved_copper_items = total_copper;
    if (options.update_copper_on_net_rename && !rename_map.empty()) {
        for (std::size_t i = 1; i < pcb.root.size(); ++i) {
            const auto& item = pcb.root.items[i];
            if (!item.is_list) continue;
            const std::string& h = item.head();
            if (h != "segment" && h != "arc" && h != "via" && h != "zone") continue;
            if (pcb.uses_named_nets) {
                const auto* nn = item.find("net");
                if (nn && nn->size() >= 2 && !nn->items[1].is_list) {
                    auto rit = rename_map.find(nn->items[1].atom);
                    if (rit != rename_map.end()) {
                        push_patch(nn->items[1].byte_start, nn->items[1].byte_end,
                                   quote_kicad_string(rit->second));
                        ++rep.copper_nets_updated;
                    }
                }
            } else {
                // On numeric-net boards, renaming (net <id> "<old>") in the net table already
                // updates every copper item referencing <id>; count affected copper items and also
                // update (zone ... (net_name "<old>")) if present.
                const auto* nn = item.find("net");
                if (nn && nn->size() >= 2) {
                    const int nid = static_cast<int>(std::llround(nn->number_at(1)));
                    for (const auto& [old_n, new_n] : rename_map) {
                        auto it = net_ids.find(new_n);
                        if (it != net_ids.end() && it->second == nid) {
                            ++rep.copper_nets_updated;
                            if (h == "zone") {
                                if (const auto* nname = item.find("net_name"); nname && nname->size() >= 2) {
                                    push_patch(nname->items[1].byte_start, nname->items[1].byte_end,
                                               quote_kicad_string(new_n));
                                }
                            }
                            break;
                        }
                    }
                }
            }
        }
    }

    // Insert any new numeric net table entries.
    if (!new_numeric_nets.empty()) {
        std::size_t net_ins = pcb.root.byte_end > 0 ? pcb.root.byte_end - 1 : pcb.raw_text.size();
        for (std::size_t idx = pcb.root.size(); idx-- > 1;) {
            if (pcb.root.items[idx].is_list &&
                (pcb.root.items[idx].head() == "net" || pcb.root.items[idx].head() == "setup")) {
                net_ins = pcb.root.items[idx].byte_end;
                break;
            }
        }
        std::string nblock;
        for (const auto& nn : new_numeric_nets) {
            nblock += pcb.newline + pcb.indent + "(net " + std::to_string(nn.id) + " " +
                      quote_kicad_string(nn.name) + ")";
        }
        patches.push_back({net_ins, net_ins, std::move(nblock)});
    }

    // Synthesize and append newly added footprints at deterministic collision-free positions.
    std::vector<RectMm> obstacles = collect_pcb_obstacles_mm(pcb);
    std::string added_fp_block;
    std::size_t add_idx = 0;
    for (std::size_t ci = 0; ci < netlist.components.size(); ++ci) {
        if (comp_to_pcb[ci].has_value()) continue;
        const auto& comp = netlist.components[ci];
        double fx = 0.0;
        double fy = 0.0;
        double fang = 0.0;
        const double hw = 2.2;
        const double hh = 3.0;
        auto pose_it = options.new_footprint_poses.find(comp.reference);
        if (pose_it != options.new_footprint_poses.end()) {
            std::tie(fx, fy, fang) = pose_it->second;
        } else {
            std::tie(fx, fy) = choose_new_footprint_xy(pcb, obstacles, hw, hh, add_idx);
        }
        obstacles.push_back({fx - hw, fy - hh, fx + hw, fy + hh});
        added_fp_block += format_added_footprint_sexpr(comp, fx, fy, fang, pcb.uses_named_nets,
                                                       net_ids, pcb.indent, pcb.newline) +
                          pcb.newline;
        rep.added_footprints.push_back(
            {comp.reference, comp.value,
             comp.footprint.empty() ? "Resistor_SMD:R_0805_2012Metric" : comp.footprint,
             comp.path, fx, fy});
        ++add_idx;
    }

    if (!added_fp_block.empty()) {
        std::size_t ins = pcb.root.byte_end > 0 ? pcb.root.byte_end - 1 : pcb.raw_text.size();
        for (std::size_t idx = 1; idx < pcb.root.size(); ++idx) {
            if (pcb.root.items[idx].is_list && pcb.root.items[idx].head() == "embedded_fonts") {
                std::size_t ls = pcb.root.items[idx].byte_start;
                while (ls > 0 && (pcb.raw_text[ls - 1] == ' ' || pcb.raw_text[ls - 1] == '\t')) --ls;
                ins = ls;
                break;
            }
        }
        const std::string lead = (ins > 0 && pcb.raw_text[ins - 1] != '\n') ? pcb.newline : "";
        patches.push_back({ins, ins, lead + added_fp_block});
    }

    rep.updated_pcb_text = apply_byte_patches(pcb.raw_text, patches);
    rep.output_pcb_sha256 = input_sha256(rep.updated_pcb_text);
    return rep;
}

// ---------------------------------------------------------------------------
// Backward synchronization: .kicad_pcb -> .kicad_sch
// ---------------------------------------------------------------------------

BoardSyncReport sync_pcb_to_schematic(const KiCadPcb& pcb,
                                      const std::string& root_sch_path,
                                      const std::string& output_dir) {
    const ExtractedSchematicNetlist netlist = extract_schematic_netlist_file(root_sch_path);

    BoardSyncReport rep;
    rep.direction = "backward";
    rep.schematic_sha256 = netlist.root_sha256;
    rep.input_pcb_sha256 = input_sha256(pcb.raw_text);
    rep.output_pcb_sha256 = rep.input_pcb_sha256;

    // Index schematic components by path and reference.
    std::map<std::string, std::size_t> path_to_comp;
    std::map<std::string, std::size_t> ref_to_comp;
    for (std::size_t ci = 0; ci < netlist.components.size(); ++ci) {
        if (!netlist.components[ci].path.empty()) path_to_comp[netlist.components[ci].path] = ci;
        if (!netlist.components[ci].reference.empty()) ref_to_comp[netlist.components[ci].reference] = ci;
    }

    std::map<std::string, SchematicEditSpec> edits_by_sheet;
    std::set<std::size_t> matched_comps;

    // Detect symbol reference / value / footprint updates and net renames from PCB -> schematic.
    std::map<std::string, std::set<std::string>> sch_net_to_pcb_nets;
    std::set<std::string> pcb_net_names;
    std::set<std::string> sch_net_names;
    for (const auto& n : netlist.nets) sch_net_names.insert(n.name);

    for (const auto& fp : pcb.footprints) {
        for (const auto& pad : fp.pads) {
            if (!pad.net_name.empty()) pcb_net_names.insert(pad.net_name);
        }
        const auto& node = pcb.root.items[fp.top_level_index];
        std::string fp_path;
        if (const auto* pn = node.find("path"); pn && pn->size() >= 2 && !pn->items[1].is_list) {
            fp_path = pn->items[1].atom;
        }
        std::optional<std::size_t> ci;
        if (!fp_path.empty()) {
            auto pit = path_to_comp.find(fp_path);
            if (pit != path_to_comp.end() && !matched_comps.count(pit->second)) ci = pit->second;
        }
        if (!ci.has_value()) {
            auto rit = ref_to_comp.find(fp.reference);
            if (rit != ref_to_comp.end() && !matched_comps.count(rit->second)) ci = rit->second;
        }
        if (!ci.has_value()) {
            rep.added_footprints.push_back({fp.reference, fp.value, fp.library_id, fp_path,
                                            fp.position_um.x * 0.001, fp.position_um.y * 0.001});
            continue;
        }
        matched_comps.insert(*ci);
        ++rep.preserved_footprints;

        const auto& comp = netlist.components[*ci];
        bool changed = false;
        SchematicSymbolUpdate su;
        su.target_uuid = comp.uuid;
        su.target_reference = comp.reference;

        SyncFootprintModify mod;
        mod.old_reference = comp.reference;
        mod.reference = fp.reference;
        mod.old_value = comp.value;
        mod.value = fp.value;
        mod.old_footprint = comp.footprint;
        mod.footprint = fp.library_id;
        mod.path = comp.path;

        if (fp.reference != comp.reference) {
            su.reference = fp.reference;
            changed = true;
        }
        if (fp.value != comp.value) {
            su.value = fp.value;
            changed = true;
        }
        if (!fp.library_id.empty() && fp.library_id != comp.footprint) {
            su.footprint = fp.library_id;
            changed = true;
        }

        std::map<std::string, std::string> pcb_pad_net;
        for (const auto& pad : fp.pads) pcb_pad_net[pad.pad_number] = pad.net_name;
        for (const auto& pin : comp.pins) {
            auto it = pcb_pad_net.find(pin.number);
            const std::string pnet = (it != pcb_pad_net.end()) ? it->second : "";
            if (!pin.net_name.empty() && !pnet.empty() && pin.net_name != pnet) {
                sch_net_to_pcb_nets[pin.net_name].insert(pnet);
                mod.pad_changes.push_back({pin.number, pin.net_name, pnet});
            }
        }

        if (changed) {
            auto& es = edits_by_sheet[comp.sheetfile];
            es.target_sheet = comp.sheetfile;
            es.update_symbols.push_back(std::move(su));
        }
        if (changed || !mod.pad_changes.empty()) {
            rep.modified_footprints.push_back(std::move(mod));
        }
    }

    for (std::size_t ci = 0; ci < netlist.components.size(); ++ci) {
        if (!matched_comps.count(ci)) {
            const auto& c = netlist.components[ci];
            rep.removed_footprints.push_back({c.reference, c.value, c.footprint, c.path});
        }
    }

    // Back-annotate clean 1-to-1 net renames across all loaded sheets.
    auto strip_sheet_prefix = [](std::string_view full_net) -> std::string {
        const std::size_t slash = full_net.rfind('/');
        if (slash == std::string_view::npos) return std::string(full_net);
        return std::string(full_net.substr(slash + 1));
    };
    for (const auto& [sch_n, targets] : sch_net_to_pcb_nets) {
        if (targets.size() != 1) continue;
        const std::string& pcb_n = *targets.begin();
        if (pcb_net_names.count(sch_n) > 0 || sch_net_names.count(pcb_n) > 0) continue;
        rep.renamed_nets.push_back({sch_n, pcb_n});
        const std::string old_lbl = strip_sheet_prefix(sch_n);
        const std::string new_lbl = strip_sheet_prefix(pcb_n);
        if (!old_lbl.empty() && !new_lbl.empty() && old_lbl != new_lbl) {
            for (const auto& sh_file : netlist.loaded_sheets) {
                auto& es = edits_by_sheet[sh_file];
                es.target_sheet = sh_file;
                es.rename_nets.push_back({old_lbl, new_lbl});
            }
        }
    }

    for (const auto& n : pcb_net_names) {
        if (!sch_net_names.count(n)) {
            const bool is_renamed = std::any_of(
                rep.renamed_nets.begin(), rep.renamed_nets.end(),
                [&](const SyncNetRename& r) { return r.new_name == n; });
            if (!is_renamed) rep.added_nets.push_back(n);
        }
    }
    for (const auto& n : sch_net_names) {
        if (!pcb_net_names.count(n)) {
            const bool is_renamed = std::any_of(
                rep.renamed_nets.begin(), rep.renamed_nets.end(),
                [&](const SyncNetRename& r) { return r.old_name == n; });
            if (!is_renamed) rep.removed_nets.push_back(n);
        }
    }

    // Apply collected lossless edits across all loaded sheets (and copy untouched sheets when output_dir is set).
    const fs::path root_p(root_sch_path);
    const fs::path root_dir = root_p.has_parent_path() ? root_p.parent_path() : fs::path(".");
    const std::string root_name = root_p.filename().string();

    for (const auto& rel : netlist.loaded_sheets) {
        const fs::path src_file = (rel == root_name) ? root_p : (root_dir / fs::path(rel));
        const std::string raw = read_text_file(src_file.string());
        SchematicEditSpec es;
        es.target_sheet = rel;
        if (auto it = edits_by_sheet.find(rel); it != edits_by_sheet.end()) {
            es = it->second;
        }
        SchematicEditResult r = apply_schematic_edits(raw, es);
        if (!output_dir.empty()) {
            const fs::path dst = fs::path(output_dir) / fs::path(rel);
            write_text_file(dst.string(), r.updated_text);
        } else if (r.modified) {
            write_text_file(src_file.string(), r.updated_text);
        }
        rep.updated_sheets.push_back(std::move(r));
    }

    return rep;
}

std::string board_sync_report_json(const BoardSyncReport& r) {
    std::ostringstream o;
    o << "{\n";
    o << "  \"schema_version\": 1,\n";
    o << "  \"direction\": " << json_esc(r.direction) << ",\n";
    o << "  \"schematic_sha256\": " << json_esc(r.schematic_sha256) << ",\n";
    o << "  \"input_pcb_sha256\": " << json_esc(r.input_pcb_sha256) << ",\n";
    o << "  \"output_pcb_sha256\": " << json_esc(r.output_pcb_sha256) << ",\n";
    o << "  \"preserved_footprints\": " << r.preserved_footprints << ",\n";
    o << "  \"preserved_copper_items\": " << r.preserved_copper_items << ",\n";
    o << "  \"copper_nets_updated\": " << r.copper_nets_updated << ",\n";

    auto write_str_arr = [&](const char* key, const std::vector<std::string>& vals) {
        o << "  \"" << key << "\": [";
        for (std::size_t i = 0; i < vals.size(); ++i) {
            if (i > 0) o << ", ";
            o << json_esc(vals[i]);
        }
        o << "],\n";
    };
    write_str_arr("added_nets", r.added_nets);
    write_str_arr("removed_nets", r.removed_nets);

    o << "  \"renamed_nets\": [";
    for (std::size_t i = 0; i < r.renamed_nets.size(); ++i) {
        if (i == 0) o << "\n";
        o << "    {\"old_name\": " << json_esc(r.renamed_nets[i].old_name)
          << ", \"new_name\": " << json_esc(r.renamed_nets[i].new_name) << "}";
        if (i + 1 < r.renamed_nets.size()) o << ",";
        o << "\n";
    }
    o << (r.renamed_nets.empty() ? "],\n" : "  ],\n");

    o << "  \"modified_nets\": [";
    for (std::size_t i = 0; i < r.modified_nets.size(); ++i) {
        if (i == 0) o << "\n";
        const auto& m = r.modified_nets[i];
        o << "    {\"name\": " << json_esc(m.name) << ", \"added_pads\": [";
        for (std::size_t k = 0; k < m.added_pads.size(); ++k) {
            if (k > 0) o << ", ";
            o << json_esc(m.added_pads[k]);
        }
        o << "], \"removed_pads\": [";
        for (std::size_t k = 0; k < m.removed_pads.size(); ++k) {
            if (k > 0) o << ", ";
            o << json_esc(m.removed_pads[k]);
        }
        o << "]}";
        if (i + 1 < r.modified_nets.size()) o << ",";
        o << "\n";
    }
    o << (r.modified_nets.empty() ? "],\n" : "  ],\n");

    o << "  \"added_footprints\": [";
    for (std::size_t i = 0; i < r.added_footprints.size(); ++i) {
        if (i == 0) o << "\n";
        const auto& a = r.added_footprints[i];
        o << "    {\"reference\": " << json_esc(a.reference)
          << ", \"value\": " << json_esc(a.value)
          << ", \"footprint\": " << json_esc(a.footprint)
          << ", \"path\": " << json_esc(a.path)
          << ", \"x_mm\": " << fmt_num(a.x_mm)
          << ", \"y_mm\": " << fmt_num(a.y_mm) << "}";
        if (i + 1 < r.added_footprints.size()) o << ",";
        o << "\n";
    }
    o << (r.added_footprints.empty() ? "],\n" : "  ],\n");

    o << "  \"removed_footprints\": [";
    for (std::size_t i = 0; i < r.removed_footprints.size(); ++i) {
        if (i == 0) o << "\n";
        const auto& rm = r.removed_footprints[i];
        o << "    {\"reference\": " << json_esc(rm.reference)
          << ", \"value\": " << json_esc(rm.value)
          << ", \"footprint\": " << json_esc(rm.footprint)
          << ", \"path\": " << json_esc(rm.path) << "}";
        if (i + 1 < r.removed_footprints.size()) o << ",";
        o << "\n";
    }
    o << (r.removed_footprints.empty() ? "],\n" : "  ],\n");

    o << "  \"modified_footprints\": [";
    for (std::size_t i = 0; i < r.modified_footprints.size(); ++i) {
        if (i == 0) o << "\n";
        const auto& mf = r.modified_footprints[i];
        o << "    {\"old_reference\": " << json_esc(mf.old_reference)
          << ", \"reference\": " << json_esc(mf.reference)
          << ", \"old_value\": " << json_esc(mf.old_value)
          << ", \"value\": " << json_esc(mf.value)
          << ", \"old_footprint\": " << json_esc(mf.old_footprint)
          << ", \"footprint\": " << json_esc(mf.footprint)
          << ", \"path\": " << json_esc(mf.path)
          << ", \"pad_changes\": [";
        for (std::size_t k = 0; k < mf.pad_changes.size(); ++k) {
            if (k > 0) o << ", ";
            o << "{\"pad\": " << json_esc(mf.pad_changes[k].pad)
              << ", \"old_net\": " << json_esc(mf.pad_changes[k].old_net)
              << ", \"new_net\": " << json_esc(mf.pad_changes[k].new_net) << "}";
        }
        o << "]}";
        if (i + 1 < r.modified_footprints.size()) o << ",";
        o << "\n";
    }
    o << (r.modified_footprints.empty() ? "],\n" : "  ],\n");

    o << "  \"updated_sheets\": [";
    for (std::size_t i = 0; i < r.updated_sheets.size(); ++i) {
        if (i == 0) o << "\n";
        const auto& s = r.updated_sheets[i];
        o << "    {\"sheet_file\": " << json_esc(s.sheet_file)
          << ", \"modified\": " << (s.modified ? "true" : "false")
          << ", \"input_sha256\": " << json_esc(s.input_sha256)
          << ", \"output_sha256\": " << json_esc(s.output_sha256) << "}";
        if (i + 1 < r.updated_sheets.size()) o << ",";
        o << "\n";
    }
    o << (r.updated_sheets.empty() ? "]\n" : "  ]\n");
    o << "}\n";
    return o.str();
}

}  // namespace kr
