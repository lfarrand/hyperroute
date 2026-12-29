// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/allegro_reader.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <unordered_map>

namespace kr {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kExtractaTolUm = 0.5;

struct AllegroDecodeError {
    InputFact fact;
    InputState state;
    std::string object;
    std::string message;
};

std::string to_upper_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) out.push_back(static_cast<char>(std::toupper(c)));
    return out;
}

std::string to_lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) out.push_back(static_cast<char>(std::tolower(c)));
    return out;
}

std::string trim_ascii(std::string_view s) {
    std::size_t a = 0;
    std::size_t b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return std::string(s.substr(a, b - a));
}

std::string hex_u32(std::uint32_t v) {
    std::ostringstream os;
    os << "0x" << std::hex << std::uppercase << std::setw(8) << std::setfill('0') << v;
    return os.str();
}

std::uint32_t read_u32_le_raw(std::string_view b, std::size_t off) {
    return static_cast<std::uint32_t>(static_cast<unsigned char>(b[off])) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(b[off + 1])) << 8) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(b[off + 2])) << 16) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(b[off + 3])) << 24);
}

std::uint32_t read_u32_be_raw(std::string_view b, std::size_t off) {
    return (static_cast<std::uint32_t>(static_cast<unsigned char>(b[off])) << 24) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(b[off + 1])) << 16) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(b[off + 2])) << 8) |
           static_cast<std::uint32_t>(static_cast<unsigned char>(b[off + 3]));
}

bool is_allegro_revision_family(std::uint32_t word) {
    const std::uint32_t hi = word & 0xFFFF0000u;
    return hi == 0x00120000u || hi == 0x00130000u || hi == 0x00140000u ||
           hi == 0x00150000u || hi == 0x00160000u;
}

class BinCursor {
public:
    BinCursor(std::string_view data, std::size_t pos, std::size_t end, bool big_endian, std::string ctx)
        : data_(data), pos_(pos), end_(end), be_(big_endian), ctx_(std::move(ctx)) {}

    std::size_t remaining() const { return pos_ <= end_ ? end_ - pos_ : 0; }

    std::uint8_t u8() {
        require_bytes(1);
        return static_cast<std::uint8_t>(static_cast<unsigned char>(data_[pos_++]));
    }

    void skip(std::size_t n) {
        require_bytes(n);
        pos_ += n;
    }

    std::uint16_t u16() {
        require_bytes(2);
        const std::uint16_t b0 = static_cast<unsigned char>(data_[pos_]);
        const std::uint16_t b1 = static_cast<unsigned char>(data_[pos_ + 1]);
        pos_ += 2;
        return be_ ? static_cast<std::uint16_t>((b0 << 8) | b1)
                   : static_cast<std::uint16_t>(b0 | (b1 << 8));
    }

    std::uint32_t u32() {
        require_bytes(4);
        const std::uint32_t out = be_ ? read_u32_be_raw(data_, pos_) : read_u32_le_raw(data_, pos_);
        pos_ += 4;
        return out;
    }

    std::int32_t i32() { return static_cast<std::int32_t>(u32()); }

    std::int64_t i64() {
        require_bytes(8);
        const std::uint64_t a = be_ ? read_u32_be_raw(data_, pos_) : read_u32_le_raw(data_, pos_);
        const std::uint64_t b = be_ ? read_u32_be_raw(data_, pos_ + 4) : read_u32_le_raw(data_, pos_ + 4);
        pos_ += 8;
        const std::uint64_t u = be_ ? ((a << 32) | b) : (a | (b << 32));
        return static_cast<std::int64_t>(u);
    }

private:
    void require_bytes(std::size_t n) const {
        if (remaining() < n) {
            throw AllegroDecodeError{InputFact::Geometry, InputState::Unknown, ctx_,
                                     "Truncated Allegro binary record"};
        }
    }

    std::string_view data_;
    std::size_t pos_;
    std::size_t end_;
    bool be_;
    std::string ctx_;
};

bool range_in_bounds(std::size_t offset, std::size_t size, std::size_t total) {
    return offset <= total && size <= total - offset;
}

double pow10_u8(std::uint8_t acc) {
    double p = 1.0;
    for (std::uint8_t i = 0; i < acc; ++i) p *= 10.0;
    return p;
}

double polygon_area_abs(const std::vector<Vec2>& pts) {
    if (pts.size() < 3) return 0.0;
    double area2 = 0.0;
    for (std::size_t i = 0; i < pts.size(); ++i) {
        const Vec2 a = pts[i];
        const Vec2 b = pts[(i + 1) % pts.size()];
        area2 += a.x * b.y - b.x * a.y;
    }
    return 0.5 * std::abs(area2);
}

bool valid_coord_um(Vec2 p) {
    return std::isfinite(p.x) && std::isfinite(p.y) &&
           valid_length_um(std::abs(p.x)) && valid_length_um(std::abs(p.y));
}

bool valid_positive_um(double v) { return std::isfinite(v) && v > 0.0 && valid_length_um(v); }
bool valid_nonneg_um(double v) { return std::isfinite(v) && v >= 0.0 && valid_length_um(v); }

Shape make_pad_local_shape(const AllegroPadGeom& g) {
    const double hw = 0.5 * g.width_um;
    const double hh = 0.5 * (g.height_um > 0.0 ? g.height_um : g.width_um);
    switch (g.figure) {
        case AllegroPadFigure::Circle:
            return Shape::circle(g.offset_um, hw);
        case AllegroPadFigure::Rect:
            return Shape::rect(g.offset_um.x - hw, g.offset_um.y - hh,
                               g.offset_um.x + hw, g.offset_um.y + hh);
        case AllegroPadFigure::Oblong: {
            if (std::abs(hw - hh) <= kZeroGap) return Shape::circle(g.offset_um, hw);
            if (hw > hh) {
                const double half_span = hw - hh;
                return Shape::capsule({g.offset_um.x - half_span, g.offset_um.y},
                                      {g.offset_um.x + half_span, g.offset_um.y}, hh);
            }
            const double half_span = hh - hw;
            return Shape::capsule({g.offset_um.x, g.offset_um.y - half_span},
                                  {g.offset_um.x, g.offset_um.y + half_span}, hw);
        }
        case AllegroPadFigure::Octagon: {
            const double cx = hw * 0.41421356237309505;
            const double cy = hh * 0.41421356237309505;
            return Shape::polygon({
                {g.offset_um.x - cx, g.offset_um.y - hh},
                {g.offset_um.x + cx, g.offset_um.y - hh},
                {g.offset_um.x + hw, g.offset_um.y - cy},
                {g.offset_um.x + hw, g.offset_um.y + cy},
                {g.offset_um.x + cx, g.offset_um.y + hh},
                {g.offset_um.x - cx, g.offset_um.y + hh},
                {g.offset_um.x - hw, g.offset_um.y + cy},
                {g.offset_um.x - hw, g.offset_um.y - cy},
            });
        }
        case AllegroPadFigure::Polygon: {
            std::vector<Vec2> pts;
            pts.reserve(g.polygon_um.size());
            for (const Vec2& p : g.polygon_um) pts.push_back(p + g.offset_um);
            return Shape::polygon(std::move(pts));
        }
        case AllegroPadFigure::None:
            return Shape::circle(g.offset_um, 0.0);
    }
    return Shape::circle(g.offset_um, 0.0);
}

Shape make_hole_shape(const AllegroPadstack& ps, Vec2 pos_um, double pin_rot_deg) {
    const Transform tf{pos_um, pin_rot_deg + ps.slot_rotation_deg, false};
    const double hw = 0.5 * ps.drill_width_um;
    const double hh = 0.5 * (ps.drill_height_um > 0.0 ? ps.drill_height_um : ps.drill_width_um);
    if (ps.hole_shape == AllegroHoleShape::OvalSlot) {
        if (hw >= hh) {
            const double half_span = std::max(0.0, hw - hh);
            return tf.apply(Shape::capsule({-half_span, 0.0}, {half_span, 0.0}, hh));
        }
        const double half_span = std::max(0.0, hh - hw);
        return tf.apply(Shape::capsule({0.0, -half_span}, {0.0, half_span}, hw));
    }
    if (ps.hole_shape == AllegroHoleShape::RectSlot) {
        return tf.apply(Shape::rect(-hw, -hh, hw, hh));
    }
    return Shape::circle(pos_um, hw);
}

std::vector<Vec2> discretize_arc_um(Vec2 start, Vec2 end, Vec2 center, bool clockwise, InputBudget& budget,
                                    const std::string& ctx) {
    const double r = 0.5 * (norm(start - center) + norm(end - center));
    if (!std::isfinite(r) || !(r > kZeroGap)) return {start, end};
    const double a0 = std::atan2(start.y - center.y, start.x - center.x);
    const double a1 = std::atan2(end.y - center.y, end.x - center.x);
    double sweep = a1 - a0;
    if (!std::isfinite(sweep)) return {start, end};
    if (clockwise) {
        while (sweep >= 0.0) sweep -= 2.0 * kPi;
        if (std::abs(sweep) < 1e-9) sweep = -2.0 * kPi;
    } else {
        while (sweep <= 0.0) sweep += 2.0 * kPi;
        if (std::abs(sweep) < 1e-9) sweep = 2.0 * kPi;
    }
    const int steps = arc_chord_count(r, sweep, kArcChordErrorUm, 2);
    try {
        budget.expand(static_cast<std::size_t>(steps) + 1u, 1u);
    } catch (const std::exception& e) {
        throw AllegroDecodeError{InputFact::Geometry, InputState::Unsupported, ctx, e.what()};
    }
    std::vector<Vec2> pts;
    pts.reserve(static_cast<std::size_t>(steps) + 1u);
    pts.push_back(start);
    for (int i = 1; i < steps; ++i) {
        const double ang = a0 + sweep * (static_cast<double>(i) / static_cast<double>(steps));
        pts.push_back({center.x + r * std::cos(ang), center.y + r * std::sin(ang)});
    }
    pts.push_back(end);
    return pts;
}

bool span_matches_via_kind(ViaKind kind, int start_layer, int end_layer, int num_copper) {
    if (num_copper < 2 || start_layer < 0 || end_layer <= start_layer || end_layer >= num_copper) return false;
    const LayerSpan sp{start_layer, end_layer};
    switch (kind) {
        case ViaKind::Through: return sp.is_full_through(num_copper);
        case ViaKind::Blind: return sp.touches_outer(num_copper) && !sp.is_full_through(num_copper);
        case ViaKind::Buried: return !sp.touches_outer(num_copper);
        case ViaKind::Micro: return sp.layer_step() >= 1 && sp.layer_step() <= 2;
    }
    return false;
}

struct ObjDirEntry {
    std::uint32_t id = 0;
    AllegroRecordType type = AllegroRecordType::Property;
    std::uint16_t raw_type = 0;
    std::uint16_t flags = 0;
    std::uint32_t payload_offset = 0;
    std::uint32_t payload_size = 0;
};

struct RefusalUnitContext {
    bool known = false;
    std::string unit;
    double precision_um = 0.0;
    bool y_down = false;
};

AllegroInput make_refusal(std::string_view bytes, std::string source, BrdDialect dialect,
                          std::uint32_t revision_magic, bool big_endian,
                          const RefusalUnitContext& uctx,
                          InputFact fact, InputState state, std::string object, std::string message) {
    AllegroInput out;
    out.records.dialect = dialect;
    out.records.revision_magic = revision_magic;
    out.records.big_endian = big_endian;
    if (const char* rn = allegro_revision_name(revision_magic)) out.records.revision_name = rn;
    InputFacts facts;
    facts.version = 1;
    facts.source = {std::move(source), input_sha256(bytes), "allegro-brd"};
    if (uctx.known) {
        facts.unit = uctx.unit;
        facts.precision_um = uctx.precision_um;
        facts.y_down = uctx.y_down;
        facts.states[InputFact::Units] = InputState::Supplied;
    }
    facts.states[fact] = state;
    facts.issues.push_back({fact, state, std::move(object), std::move(message)});
    out.board.input = std::move(facts);
    return out;
}

bool parse_double_strict(std::string_view sv, double& out) {
    const std::string s = trim_ascii(sv);
    if (s.empty()) return false;
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    if (end == s.c_str() || *end != '\0' || !std::isfinite(v)) return false;
    out = v;
    return true;
}

std::vector<std::string> split_bang(std::string_view line) {
    std::vector<std::string> fields;
    std::size_t pos = 0;
    while (pos <= line.size()) {
        const std::size_t next = line.find('!', pos);
        if (next == std::string_view::npos) {
            fields.push_back(trim_ascii(line.substr(pos)));
            break;
        }
        fields.push_back(trim_ascii(line.substr(pos, next - pos)));
        pos = next + 1;
    }
    if (!fields.empty() && fields.back().empty()) fields.pop_back();
    return fields;
}

bool is_true_token(std::string_view s) {
    const std::string u = to_upper_ascii(trim_ascii(s));
    return u == "YES" || u == "TRUE" || u == "1" || u == "Y" || u == "FITTED";
}

bool is_false_token(std::string_view s) {
    const std::string u = to_upper_ascii(trim_ascii(s));
    return u == "NO" || u == "FALSE" || u == "0" || u == "N" || u == "DNP" || u == "UNFITTED";
}

}  // namespace

const std::vector<AllegroRevisionInfo>& supported_allegro_revisions() {
    static const std::vector<AllegroRevisionInfo> kRevisions = {
        {0x00130000u, "Allegro 16.0"},
        {0x00130400u, "Allegro 16.2"},
        {0x00130C00u, "Allegro 16.3"},
        {0x00131000u, "Allegro 16.5"},
        {0x00131500u, "Allegro 16.6"},
        {0x00140400u, "Allegro 17.2"},
        {0x00140E00u, "Allegro 17.4"},
        {0x00141500u, "Allegro 22.1"},
        {0x00141800u, "Allegro 23.1"},
    };
    return kRevisions;
}

const char* allegro_revision_name(std::uint32_t magic) {
    for (const auto& rev : supported_allegro_revisions()) {
        if (rev.magic == magic) return rev.release;
    }
    return nullptr;
}

const char* brd_dialect_name(BrdDialect dialect) {
    switch (dialect) {
        case BrdDialect::AllegroBinary: return "allegro-binary";
        case BrdDialect::EagleXml: return "eagle-xml";
        case BrdDialect::EagleBinary: return "eagle-binary";
        case BrdDialect::ExtractaText: return "allegro-extracta-text";
        case BrdDialect::Unknown: return "unknown";
    }
    return "unknown";
}

const char* allegro_unit_name(AllegroUnit unit) {
    switch (unit) {
        case AllegroUnit::Mil: return "mil";
        case AllegroUnit::Mm: return "mm";
        case AllegroUnit::Micron: return "um";
        case AllegroUnit::Cm: return "cm";
        case AllegroUnit::Inch: return "inch";
        case AllegroUnit::Unknown: return "";
    }
    return "";
}

BrdDialect detect_brd_dialect(std::string_view bytes, std::uint32_t* revision_out, bool* big_endian_out) {
    if (revision_out) *revision_out = 0;
    if (big_endian_out) *big_endian_out = false;
    if (bytes.empty()) return BrdDialect::Unknown;

    std::string_view trimmed = bytes;
    if (trimmed.size() >= 3 &&
        static_cast<unsigned char>(trimmed[0]) == 0xEF &&
        static_cast<unsigned char>(trimmed[1]) == 0xBB &&
        static_cast<unsigned char>(trimmed[2]) == 0xBF) {
        trimmed.remove_prefix(3);
    }
    while (!trimmed.empty() && std::isspace(static_cast<unsigned char>(trimmed.front()))) {
        trimmed.remove_prefix(1);
    }

    const std::string_view head = trimmed.substr(0, std::min<std::size_t>(trimmed.size(), 512));
    if (head.starts_with("<eagle") ||
        (head.starts_with("<?xml") && head.find("<eagle") != std::string_view::npos)) {
        return BrdDialect::EagleXml;
    }

    if ((head.starts_with("J!") || head.starts_with("A!")) &&
        (head.find("\nA!") != std::string_view::npos || head.find("\r\nA!") != std::string_view::npos ||
         head.find("\nS!") != std::string_view::npos || head.find("\r\nS!") != std::string_view::npos ||
         head.starts_with("A!"))) {
        return BrdDialect::ExtractaText;
    }

    if (bytes.size() >= 24 &&
        static_cast<unsigned char>(bytes[0]) == 0x10 &&
        (static_cast<unsigned char>(bytes[1]) == 0x00 || static_cast<unsigned char>(bytes[1]) == 0x80)) {
        return BrdDialect::EagleBinary;
    }

    if (bytes.size() >= 4) {
        const std::uint32_t w_le = read_u32_le_raw(bytes, 0);
        const std::uint32_t w_be = read_u32_be_raw(bytes, 0);
        // Some byte-reversed tags (including 16.6) also match the broader
        // revision family. Prefer an exact tag before applying that heuristic.
        if (allegro_revision_name(w_le) || (!allegro_revision_name(w_be) && is_allegro_revision_family(w_le))) {
            if (revision_out) *revision_out = w_le;
            if (big_endian_out) *big_endian_out = false;
            return BrdDialect::AllegroBinary;
        }
        if (allegro_revision_name(w_be) != nullptr || is_allegro_revision_family(w_be)) {
            if (revision_out) *revision_out = w_be;
            if (big_endian_out) *big_endian_out = true;
            return BrdDialect::AllegroBinary;
        }
    }

    return BrdDialect::Unknown;
}

std::vector<InputPad> AllegroInput::reference_pads() const {
    std::vector<InputPad> pads;
    std::unordered_map<std::uint32_t, const AllegroPadstack*> ps_by_id;
    for (const auto& ps : records.padstacks) ps_by_id[ps.object_id] = &ps;

    pads.reserve(records.pins.size());
    for (const auto& pin : records.pins) {
        InputPad pad;
        pad.component = pin.refdes;
        pad.number = pin.pin_number;
        pad.net = pin.net_name;
        pad.source_id = "pin:" + std::to_string(pin.object_id);
        pad.x_um = pin.pos_um.x;
        pad.y_um = pin.pos_um.y;
        auto it = ps_by_id.find(pin.padstack_id);
        if (it != ps_by_id.end()) {
            std::set<std::string> layer_set;
            for (const auto& pl : it->second->layers) {
                if (pl.regular.figure != AllegroPadFigure::None && !pl.layer_name.empty()) {
                    layer_set.insert(pl.layer_name);
                }
            }
            pad.layers.assign(layer_set.begin(), layer_set.end());
        }
        pads.push_back(std::move(pad));
    }
    std::sort(pads.begin(), pads.end());
    return pads;
}

AllegroInput read_allegro_input(std::string_view bytes, std::string source, InputBudget budget) {
    using F = InputFact;
    using S = InputState;

    std::uint32_t rev_magic = 0;
    bool big_endian = false;
    const BrdDialect dialect = detect_brd_dialect(bytes, &rev_magic, &big_endian);
    RefusalUnitContext uctx;

    if (dialect != BrdDialect::AllegroBinary) {
        std::string msg;
        if (dialect == BrdDialect::EagleXml) {
            msg = "Refused EAGLE XML .brd file; expected native Cadence Allegro binary .brd";
        } else if (dialect == BrdDialect::EagleBinary) {
            msg = "Refused legacy EAGLE binary .brd file; expected native Cadence Allegro binary .brd";
        } else if (dialect == BrdDialect::ExtractaText) {
            msg = "Refused Allegro Extracta text as primary .brd input; supply Extracta only as a supplement";
        } else {
            msg = "Unrecognized or truncated .brd binary format; expected native Cadence Allegro binary .brd";
        }
        return make_refusal(bytes, std::move(source), dialect, 0, false, uctx, F::Geometry, S::Unsupported,
                            brd_dialect_name(dialect), std::move(msg));
    }

    const char* rev_name = allegro_revision_name(rev_magic);
    if (!rev_name) {
        return make_refusal(bytes, std::move(source), dialect, rev_magic, big_endian, uctx, F::Geometry, S::Unsupported,
                            hex_u32(rev_magic),
                            "Unsupported Cadence Allegro database revision " + hex_u32(rev_magic));
    }

    if (bytes.size() < kAllegroHeaderBytes) {
        return make_refusal(bytes, std::move(source), dialect, rev_magic, big_endian, uctx, F::Geometry, S::Unknown,
                            source, "Truncated Allegro binary header");
    }

    try {
        BinCursor hdr(bytes, 0, kAllegroHeaderBytes, big_endian, source);
        const std::uint32_t magic = hdr.u32();
        (void)magic;
        const std::uint32_t container_sig = hdr.u32();
        const std::uint16_t format_minor = hdr.u16();
        const std::uint8_t unit_code = hdr.u8();
        const std::uint8_t accuracy = hdr.u8();
        const std::uint32_t design_flags = hdr.u32();
        const std::int64_t origin_x_dbu = hdr.i64();
        const std::int64_t origin_y_dbu = hdr.i64();
        const std::uint32_t design_name_str = hdr.u32();
        const std::uint32_t banner_str = hdr.u32();
        const std::uint32_t str_off = hdr.u32();
        const std::uint32_t str_size = hdr.u32();
        const std::uint32_t dir_off = hdr.u32();
        const std::uint32_t dir_count = hdr.u32();
        const std::uint32_t data_off = hdr.u32();
        const std::uint32_t data_size = hdr.u32();
        const std::uint32_t head_stackup = hdr.u32();
        const std::uint32_t head_padstack = hdr.u32();
        const std::uint32_t head_comp_def = hdr.u32();
        const std::uint32_t head_comp_inst = hdr.u32();
        const std::uint32_t head_net = hdr.u32();
        const std::uint32_t head_cset = hdr.u32();
        const std::uint32_t head_shape = hdr.u32();
        const std::uint32_t head_cline = hdr.u32();
        const std::uint32_t head_via = hdr.u32();
        const std::uint32_t head_prop = hdr.u32();
        const std::uint32_t declared_file_size = hdr.u32();
        (void)hdr.u32();  // reserved

        if (container_sig != kAllegroContainerSignature || format_minor != kAllegroFormatMinor) {
            throw AllegroDecodeError{F::Geometry, S::Unsupported, hex_u32(rev_magic),
                                     "Unsupported Allegro internal container signature or minor version"};
        }

        try {
            budget.member(declared_file_size, bytes.size());
        } catch (const std::exception& e) {
            throw AllegroDecodeError{F::Geometry, S::Unknown, source,
                                     std::string("Allegro container size check failed: ") + e.what()};
        }

        if (unit_code < 1 || unit_code > 5 || accuracy > 6) {
            throw AllegroDecodeError{F::Units, S::Unsupported, source,
                                     "Unsupported Allegro database unit or decimal accuracy"};
        }
        const auto unit_enum = static_cast<AllegroUnit>(unit_code);
        const std::string unit_str = allegro_unit_name(unit_enum);
        const double res_val = pow10_u8(accuracy);
        const double dbu_to_um = unit_to_um(unit_str) / res_val;
        uctx = {true, unit_str, dbu_to_um, (design_flags & kAllegroDesignYDown) != 0};

        const std::size_t dir_bytes = static_cast<std::size_t>(dir_count) * 16u;
        if (dir_count > bytes.size() / 16u ||
            !range_in_bounds(str_off, str_size, bytes.size()) ||
            !range_in_bounds(dir_off, dir_bytes, bytes.size()) ||
            !range_in_bounds(data_off, data_size, bytes.size())) {
            throw AllegroDecodeError{F::Geometry, S::Unknown, source,
                                     "Corrupt Allegro header: section table out of file bounds"};
        }

        auto read_string = [&](std::uint32_t offset, const std::string& ctx) -> std::string {
            if (str_size == 0 || offset >= str_size) {
                throw AllegroDecodeError{F::Geometry, S::Unknown, ctx, "Corrupt Allegro string offset"};
            }
            const std::size_t abs_start = static_cast<std::size_t>(str_off) + offset;
            const std::size_t abs_end = static_cast<std::size_t>(str_off) + str_size;
            const std::size_t nul = bytes.find('\0', abs_start);
            if (nul == std::string_view::npos || nul >= abs_end) {
                throw AllegroDecodeError{F::Geometry, S::Unknown, ctx, "Unterminated Allegro string entry"};
            }
            return std::string(bytes.substr(abs_start, nul - abs_start));
        };

        auto charge_expand = [&](std::size_t count, const std::string& ctx) {
            try {
                budget.expand(count, 1u);
            } catch (const std::exception& e) {
                throw AllegroDecodeError{F::Geometry, S::Unsupported, ctx, e.what()};
            }
        };

        charge_expand(dir_count, source);
        std::vector<ObjDirEntry> entries;
        entries.reserve(dir_count);
        std::unordered_map<std::uint32_t, std::size_t> id_to_index;
        id_to_index.reserve(dir_count);

        BinCursor dir_cur(bytes, dir_off, dir_off + dir_bytes, big_endian, source);
        for (std::uint32_t i = 0; i < dir_count; ++i) {
            ObjDirEntry ent;
            ent.id = dir_cur.u32();
            ent.raw_type = dir_cur.u16();
            ent.flags = dir_cur.u16();
            ent.payload_offset = dir_cur.u32();
            ent.payload_size = dir_cur.u32();
            if (ent.id == 0 || !id_to_index.emplace(ent.id, entries.size()).second) {
                throw AllegroDecodeError{F::Geometry, S::Unknown, "obj:" + std::to_string(ent.id),
                                         "Corrupt Allegro object ID (zero or duplicate)"};
            }
            if (!range_in_bounds(ent.payload_offset, ent.payload_size, data_size)) {
                throw AllegroDecodeError{F::Geometry, S::Unknown, "obj:" + std::to_string(ent.id),
                                         "Corrupt Allegro object payload out of table bounds"};
            }
            ent.type = static_cast<AllegroRecordType>(ent.raw_type);
            entries.push_back(ent);
        }

        auto make_cursor = [&](const ObjDirEntry& ent) -> BinCursor {
            const std::size_t start = static_cast<std::size_t>(data_off) + ent.payload_offset;
            return BinCursor(bytes, start, start + ent.payload_size, big_endian, "obj:" + std::to_string(ent.id));
        };

        // Pass 1: Extract every object pointer into a directed graph and check references + cycles BEFORE expansion.
        std::vector<std::vector<std::size_t>> ref_graph(entries.size());
        auto add_ref = [&](std::size_t from_idx, std::uint32_t target_id) {
            if (target_id == 0) return;
            auto it = id_to_index.find(target_id);
            if (it == id_to_index.end()) {
                throw AllegroDecodeError{F::Geometry, S::Unknown, "obj:" + std::to_string(entries[from_idx].id),
                                         "Corrupt Allegro object reference: missing target object ID " +
                                             std::to_string(target_id)};
            }
            ref_graph[from_idx].push_back(it->second);
        };

        for (std::size_t idx = 0; idx < entries.size(); ++idx) {
            const ObjDirEntry& ent = entries[idx];
            BinCursor c = make_cursor(ent);
            add_ref(idx, c.u32());  // next_id
            switch (ent.type) {
                case AllegroRecordType::LayerPly:
                case AllegroRecordType::PadstackLayer:
                case AllegroRecordType::ConstraintSet:
                case AllegroRecordType::ShapeVoid:
                case AllegroRecordType::ClineSeg:
                case AllegroRecordType::ArcSeg:
                case AllegroRecordType::Property:
                    break;
                case AllegroRecordType::Padstack: {
                    c.skip(4 + 4 + 8 + 8 + 4 + 4 + 4);
                    add_ref(idx, c.u32());  // first_layer_id
                    break;
                }
                case AllegroRecordType::CompDef: {
                    c.skip(12);
                    add_ref(idx, c.u32());  // first_prop_id
                    break;
                }
                case AllegroRecordType::CompInst: {
                    c.skip(4);
                    add_ref(idx, c.u32());  // comp_def_id
                    c.skip(8 + 8 + 4);
                    add_ref(idx, c.u32());  // first_pin_id
                    add_ref(idx, c.u32());  // first_prop_id
                    break;
                }
                case AllegroRecordType::PinInst: {
                    c.skip(4);
                    add_ref(idx, c.u32());  // padstack_id
                    add_ref(idx, c.u32());  // net_id
                    break;
                }
                case AllegroRecordType::Net: {
                    c.skip(8);
                    add_ref(idx, c.u32());  // physical_cset_id
                    add_ref(idx, c.u32());  // spacing_cset_id
                    add_ref(idx, c.u32());  // first_prop_id
                    break;
                }
                case AllegroRecordType::Shape: {
                    c.skip(8);
                    add_ref(idx, c.u32());  // net_id
                    c.skip(8);
                    add_ref(idx, c.u32());  // first_void_id
                    break;
                }
                case AllegroRecordType::Cline: {
                    add_ref(idx, c.u32());  // net_id
                    add_ref(idx, c.u32());  // first_seg_id
                    add_ref(idx, c.u32());  // first_prop_id
                    break;
                }
                case AllegroRecordType::ViaInst: {
                    add_ref(idx, c.u32());  // net_id
                    add_ref(idx, c.u32());  // padstack_id
                    break;
                }
                default:
                    throw AllegroDecodeError{F::Geometry, S::Unsupported, "obj:" + std::to_string(ent.id),
                                             "Unsupported Allegro record type " + std::to_string(ent.raw_type)};
            }
        }

        try {
            check_input_references(ref_graph, budget);
        } catch (const std::exception& e) {
            throw AllegroDecodeError{F::Geometry, S::Unknown, source,
                                     std::string("Corrupt Allegro object graph: ") + e.what()};
        }

        auto require_entry = [&](std::uint32_t id, AllegroRecordType expected) -> const ObjDirEntry& {
            auto it = id_to_index.find(id);
            if (it == id_to_index.end() || entries[it->second].type != expected) {
                throw AllegroDecodeError{F::Geometry, S::Unknown, "obj:" + std::to_string(id),
                                         "Corrupt Allegro object pointer or unexpected record type"};
            }
            return entries[it->second];
        };

        auto check_root = [&](std::uint32_t id, AllegroRecordType expected) {
            if (id != 0) (void)require_entry(id, expected);
        };
        check_root(head_stackup, AllegroRecordType::LayerPly);
        check_root(head_padstack, AllegroRecordType::Padstack);
        check_root(head_comp_def, AllegroRecordType::CompDef);
        check_root(head_comp_inst, AllegroRecordType::CompInst);
        check_root(head_net, AllegroRecordType::Net);
        check_root(head_cset, AllegroRecordType::ConstraintSet);
        check_root(head_shape, AllegroRecordType::Shape);
        check_root(head_cline, AllegroRecordType::Cline);
        check_root(head_via, AllegroRecordType::ViaInst);
        check_root(head_prop, AllegroRecordType::Property);

        AllegroInput result;
        AllegroBoard& rec = result.records;
        Board& board = result.board;
        rec.dialect = dialect;
        rec.revision_magic = rev_magic;
        rec.revision_name = rev_name;
        rec.big_endian = big_endian;
        rec.unit = unit_enum;
        rec.unit_name = unit_str;
        rec.accuracy = accuracy;
        rec.dbu_to_um = dbu_to_um;
        rec.y_down = uctx.y_down;
        rec.origin_um = {static_cast<double>(origin_x_dbu) * dbu_to_um,
                         static_cast<double>(origin_y_dbu) * dbu_to_um};
        if (!valid_coord_um(rec.origin_um)) {
            throw AllegroDecodeError{F::Geometry, S::Unknown, source, "Allegro origin coordinate out of valid range"};
        }
        rec.design_name = read_string(design_name_str, source);
        rec.banner = read_string(banner_str, source);

        InputFacts facts;
        facts.version = 1;
        facts.source = {source, input_sha256(bytes), "allegro-brd"};
        facts.unit = unit_str;
        facts.y_down = rec.y_down;
        facts.precision_um = dbu_to_um;
        facts.states[F::Units] = S::Supplied;

        auto add_issue = [&](F fact, S state, std::string obj, std::string msg) {
            facts.issues.push_back({fact, state, std::move(obj), std::move(msg)});
        };

        auto to_board_pt = [&](Vec2 src_pt) -> Vec2 {
            return rec.y_down ? Vec2{src_pt.x, -src_pt.y} : src_pt;
        };

        auto to_src_pt = [&](std::int64_t x_dbu, std::int64_t y_dbu, Vec2& out) -> bool {
            out = {rec.origin_um.x + static_cast<double>(x_dbu) * dbu_to_um,
                   rec.origin_um.y + static_cast<double>(y_dbu) * dbu_to_um};
            return valid_coord_um(out);
        };

        auto decode_properties = [&](std::uint32_t first_prop_id, std::vector<AllegroProperty>& props) {
            for (std::uint32_t cid = first_prop_id; cid != 0;) {
                const ObjDirEntry& ent = require_entry(cid, AllegroRecordType::Property);
                BinCursor c = make_cursor(ent);
                const std::uint32_t next_id = c.u32();
                AllegroProperty p;
                p.object_id = ent.id;
                p.key = read_string(c.u32(), "prop:" + std::to_string(ent.id));
                p.value = read_string(c.u32(), "prop:" + std::to_string(ent.id));
                props.push_back(std::move(p));
                cid = next_id;
            }
        };

        // 1. Decode complete cross-section stackup.
        {
            std::size_t copper_count = 0;
            for (std::uint32_t cid = head_stackup; cid != 0;) {
                const ObjDirEntry& ent = require_entry(cid, AllegroRecordType::LayerPly);
                BinCursor c = make_cursor(ent);
                const std::uint32_t next_id = c.u32();
                const std::uint32_t name_s = c.u32();
                const std::uint8_t kind_u8 = c.u8();
                c.skip(3);
                const std::int64_t thick_dbu = c.i64();
                const std::uint32_t er_milli = c.u32();
                const std::uint32_t cond_ksm = c.u32();
                const std::uint32_t mat_s = c.u32();

                AllegroPly ply;
                ply.object_id = ent.id;
                ply.name = read_string(name_s, "ply:" + std::to_string(ent.id));
                ply.material = read_string(mat_s, "ply:" + std::to_string(ent.id));
                ply.kind = kind_u8 <= 3 ? static_cast<AllegroPlyKind>(kind_u8) : AllegroPlyKind::Unknown;
                ply.thickness_um = static_cast<double>(thick_dbu) * dbu_to_um;
                ply.er = static_cast<double>(er_milli) / 1000.0;
                ply.conductivity_s_m = static_cast<double>(cond_ksm) * 1000.0;
                ply.inverted_plane = (ent.flags & kAllegroFlagInvertedPlane) != 0;
                if (!valid_nonneg_um(ply.thickness_um)) {
                    throw AllegroDecodeError{F::Layers, S::Unknown, ply.name, "Invalid LayerPly thickness"};
                }
                if (ply.kind == AllegroPlyKind::Conductor || ply.kind == AllegroPlyKind::Plane) {
                    ++copper_count;
                    if (copper_count > kMaxAllegroCopperLayers) {
                        throw AllegroDecodeError{
                            F::Layers, S::Unsupported, source,
                            "Copper layer count exceeds Allegro decoder limit of " +
                                std::to_string(kMaxAllegroCopperLayers) + " layers; refusing to truncate stack"};
                    }
                    ply.copper_index = static_cast<int>(copper_count - 1);
                    rec.copper_layers.push_back(ply.name);
                }
                rec.stackup.push_back(std::move(ply));
                cid = next_id;
            }
            if (rec.copper_layers.empty()) {
                throw AllegroDecodeError{F::Layers, S::Absent, source,
                                         "Allegro cross-section has no copper layers; refusing to synthesize stack"};
            }
        }

        board.name = rec.design_name.empty() ? source : rec.design_name;
        board.resolution_unit = unit_str;
        board.resolution_value = res_val;
        {
            std::set<std::string> seen_copper;
            for (const auto& ply : rec.stackup) {
                if (ply.kind == AllegroPlyKind::Conductor || ply.kind == AllegroPlyKind::Plane) {
                    if (ply.name.empty() || !seen_copper.insert(ply.name).second) {
                        add_issue(F::Layers, S::Unknown, ply.name, "Empty or duplicate copper layer name");
                    }
                    board.layers.push_back({ply.name, ply.kind == AllegroPlyKind::Plane});
                }
            }
        }
        facts.states[F::Layers] = S::Supplied;

        {
            bool materials_complete = !rec.stackup.empty();
            for (const auto& ply : rec.stackup) {
                if (ply.thickness_um <= 0.0 || ply.material.empty() ||
                    (ply.kind == AllegroPlyKind::Dielectric && !(ply.er > 0.0)) ||
                    ((ply.kind == AllegroPlyKind::Conductor || ply.kind == AllegroPlyKind::Plane) &&
                     !(ply.conductivity_s_m > 0.0))) {
                    materials_complete = false;
                    break;
                }
            }
            facts.states[F::Materials] = materials_complete ? S::Supplied : S::Absent;
        }

        const int num_copper = static_cast<int>(rec.copper_layers.size());

        // 2. Decode board-level properties.
        decode_properties(head_prop, rec.properties);
        for (const auto& prop : rec.properties) {
            const std::string ku = to_upper_ascii(prop.key);
            if (ku == "DCFX_EXTERNAL" || ku == "EXTERNAL_CONSTRAINT" || ku == "CONSTRAINT_MANAGER_FILE") {
                rec.external_constraints.push_back({prop.object_id, prop.value, "design"});
            }
        }

        // 3. Decode constraint sets.
        std::unordered_map<std::uint32_t, std::size_t> cset_by_id;
        for (std::uint32_t cid = head_cset; cid != 0;) {
            const ObjDirEntry& ent = require_entry(cid, AllegroRecordType::ConstraintSet);
            BinCursor c = make_cursor(ent);
            const std::uint32_t next_id = c.u32();
            const std::uint8_t kind_u8 = c.u8();
            c.skip(3);
            const std::uint32_t name_s = c.u32();
            const std::uint32_t cls_s = c.u32();
            const std::int64_t min_w = c.i64();
            const std::int64_t opt_w = c.i64();
            const std::int64_t min_clr = c.i64();
            const std::int64_t plane_clr = c.i64();
            const std::uint32_t ext_s = c.u32();

            AllegroConstraintSet cs;
            cs.object_id = ent.id;
            cs.kind = kind_u8 <= 4 ? static_cast<AllegroConstraintKind>(kind_u8) : AllegroConstraintKind::Unsupported;
            cs.name = read_string(name_s, "cset:" + std::to_string(ent.id));
            cs.target_class = read_string(cls_s, "cset:" + std::to_string(ent.id));
            cs.external_ref = read_string(ext_s, "cset:" + std::to_string(ent.id));
            cs.min_width_um = static_cast<double>(min_w) * dbu_to_um;
            cs.opt_width_um = static_cast<double>(opt_w) * dbu_to_um;
            cs.min_clearance_um = static_cast<double>(min_clr) * dbu_to_um;
            cs.plane_clearance_um = static_cast<double>(plane_clr) * dbu_to_um;
            cs.supported = (ent.flags & kAllegroFlagUnsupportedRule) == 0 &&
                           cs.kind != AllegroConstraintKind::Unsupported &&
                           cs.kind != AllegroConstraintKind::ExternalDcfx;

            if (!valid_nonneg_um(cs.min_width_um) || !valid_nonneg_um(cs.opt_width_um) ||
                !valid_nonneg_um(cs.min_clearance_um) || !valid_nonneg_um(cs.plane_clearance_um)) {
                add_issue(F::Rules, S::Unknown, cs.name, "Invalid negative or out-of-range constraint dimension");
            }
            if (cs.kind == AllegroConstraintKind::ExternalDcfx) {
                const std::string ref = cs.external_ref.empty() ? cs.name : cs.external_ref;
                rec.external_constraints.push_back(
                    {cs.object_id, ref, cs.target_class.empty() ? "design" : cs.target_class});
            } else if (!cs.supported) {
                add_issue(F::Rules, S::Unsupported, cs.name, "Unsupported Allegro constraint set");
            }

            cset_by_id[cs.object_id] = rec.constraints.size();
            rec.constraints.push_back(std::move(cs));
            cid = next_id;
        }

        if ((design_flags & kAllegroDesignHasExternalConstraints) != 0 && rec.external_constraints.empty()) {
            rec.external_constraints.push_back({0, "external.dcfx", "design"});
        }
        for (const auto& ext : rec.external_constraints) {
            add_issue(F::Rules, S::Unsupported, ext.reference,
                      "Unresolved external Allegro constraint manager reference (" + ext.scope + ")");
        }

        // 4. Decode padstacks and per-layer geometry.
        std::unordered_map<std::uint32_t, std::size_t> padstack_by_id;
        std::unordered_map<std::uint32_t, int> via_padstack_board_idx;
        struct PendingViaPadstack {
            std::uint32_t object_id = 0;
            ViaPadstack vp;
        };
        std::vector<PendingViaPadstack> pending_vias;
        for (std::uint32_t cid = head_padstack; cid != 0;) {
            const ObjDirEntry& ent = require_entry(cid, AllegroRecordType::Padstack);
            BinCursor c = make_cursor(ent);
            const std::uint32_t next_id = c.u32();
            const std::uint32_t name_s = c.u32();
            const std::uint8_t plating_u8 = c.u8();
            const std::uint8_t hole_u8 = c.u8();
            const std::uint8_t is_via_u8 = c.u8();
            const std::uint8_t via_kind_u8 = c.u8();
            const std::int64_t dw_dbu = c.i64();
            const std::int64_t dh_dbu = c.i64();
            const std::int32_t slot_rot_mdeg = c.i32();
            const std::int32_t start_l = c.i32();
            const std::int32_t end_l = c.i32();
            const std::uint32_t first_layer_id = c.u32();

            AllegroPadstack ps;
            ps.object_id = ent.id;
            ps.name = read_string(name_s, "padstack:" + std::to_string(ent.id));
            ps.plating = plating_u8 <= 2 ? static_cast<AllegroDrillPlating>(plating_u8) : AllegroDrillPlating::None;
            ps.hole_shape = hole_u8 <= 3 ? static_cast<AllegroHoleShape>(hole_u8) : AllegroHoleShape::None;
            ps.is_via = is_via_u8 != 0;
            ps.via_kind = via_kind_u8 <= 3 ? static_cast<ViaKind>(via_kind_u8) : ViaKind::Through;
            ps.drill_width_um = static_cast<double>(dw_dbu) * dbu_to_um;
            ps.drill_height_um = static_cast<double>(dh_dbu) * dbu_to_um;
            ps.slot_rotation_deg = static_cast<double>(slot_rot_mdeg) / 1000.0;
            ps.start_layer = start_l;
            ps.end_layer = end_l;

            if (!valid_nonneg_um(ps.drill_width_um) || !valid_nonneg_um(ps.drill_height_um)) {
                add_issue(F::Geometry, S::Unknown, ps.name, "Invalid padstack drill dimensions");
            }
            if (ps.hole_shape != AllegroHoleShape::None && ps.drill_width_um <= 0.0) {
                add_issue(F::Spans, S::Unknown, ps.name, "Drilled padstack has zero drill diameter");
            }
            if ((ps.hole_shape == AllegroHoleShape::OvalSlot || ps.hole_shape == AllegroHoleShape::RectSlot) &&
                ps.drill_height_um <= 0.0) {
                add_issue(F::Spans, S::Unknown, ps.name, "Slotted padstack has zero slot height");
            }

            double max_via_pad_um = 0.0;
            for (std::uint32_t pl_id = first_layer_id; pl_id != 0;) {
                const ObjDirEntry& pl_ent = require_entry(pl_id, AllegroRecordType::PadstackLayer);
                BinCursor pc = make_cursor(pl_ent);
                const std::uint32_t pl_next = pc.u32();
                const std::int32_t cl = pc.i32();
                const std::uint32_t lname_s = pc.u32();
                const std::uint8_t rfig = pc.u8();
                pc.skip(3);
                const std::int64_t rw = pc.i64(), rh = pc.i64(), rox = pc.i64(), roy = pc.i64();
                const std::uint8_t tfig = pc.u8();
                const std::uint8_t tspokes = pc.u8();
                pc.skip(2);
                const std::int64_t tw = pc.i64(), th = pc.i64(), tspoke_w = pc.i64();
                const std::uint8_t afig = pc.u8();
                pc.skip(3);
                const std::int64_t aw = pc.i64(), ah = pc.i64(), aox = pc.i64(), aoy = pc.i64();
                const std::uint32_t poly_n = pc.u32();

                AllegroPadLayer pl;
                pl.object_id = pl_ent.id;
                pl.copper_layer = cl;
                pl.layer_name = read_string(lname_s, ps.name);
                if (cl >= 0 && cl < num_copper && pl.layer_name.empty()) {
                    pl.layer_name = rec.copper_layers[static_cast<std::size_t>(cl)];
                } else if (cl < 0 || cl >= num_copper) {
                    add_issue(F::Layers, S::Unknown, ps.name, "Padstack layer index out of stackup bounds");
                }
                pl.regular.figure = rfig <= 5 ? static_cast<AllegroPadFigure>(rfig) : AllegroPadFigure::None;
                pl.regular.width_um = static_cast<double>(rw) * dbu_to_um;
                pl.regular.height_um = static_cast<double>(rh) * dbu_to_um;
                pl.regular.offset_um = {static_cast<double>(rox) * dbu_to_um, static_cast<double>(roy) * dbu_to_um};

                pl.thermal.figure = tfig <= 5 ? static_cast<AllegroPadFigure>(tfig) : AllegroPadFigure::None;
                pl.thermal.spoke_count = tspokes;
                pl.thermal.width_um = static_cast<double>(tw) * dbu_to_um;
                pl.thermal.height_um = static_cast<double>(th) * dbu_to_um;
                pl.thermal.spoke_width_um = static_cast<double>(tspoke_w) * dbu_to_um;

                pl.antipad.figure = afig <= 5 ? static_cast<AllegroPadFigure>(afig) : AllegroPadFigure::None;
                pl.antipad.width_um = static_cast<double>(aw) * dbu_to_um;
                pl.antipad.height_um = static_cast<double>(ah) * dbu_to_um;
                pl.antipad.offset_um = {static_cast<double>(aox) * dbu_to_um, static_cast<double>(aoy) * dbu_to_um};

                if (poly_n > 0) {
                    if (poly_n > pc.remaining() / 16u) {
                        throw AllegroDecodeError{F::Geometry, S::Unknown, ps.name,
                                                 "Truncated Allegro padstack polygon vertices"};
                    }
                    charge_expand(poly_n, ps.name);
                    pl.regular.polygon_um.reserve(poly_n);
                    for (std::uint32_t k = 0; k < poly_n; ++k) {
                        const std::int64_t vx = pc.i64(), vy = pc.i64();
                        const Vec2 v{static_cast<double>(vx) * dbu_to_um, static_cast<double>(vy) * dbu_to_um};
                        if (!valid_coord_um(v)) add_issue(F::Geometry, S::Unknown, ps.name, "Out-of-range pad vertex");
                        pl.regular.polygon_um.push_back(v);
                    }
                }
                if (pl.regular.figure != AllegroPadFigure::None) {
                    max_via_pad_um = std::max(max_via_pad_um, std::max(pl.regular.width_um, pl.regular.height_um));
                }
                ps.layers.push_back(std::move(pl));
                pl_id = pl_next;
            }

            if (ps.is_via) {
                if (!span_matches_via_kind(ps.via_kind, ps.start_layer, ps.end_layer, num_copper)) {
                    add_issue(F::Spans, S::Unknown, ps.name, "Via padstack span does not match via kind or stack");
                } else if (!valid_positive_um(ps.drill_width_um) || !valid_positive_um(max_via_pad_um) ||
                           ps.drill_width_um > max_via_pad_um) {
                    add_issue(F::Spans, S::Unknown, ps.name, "Via padstack drill exceeds or lacks copper pad");
                } else {
                    ViaPadstack vp;
                    vp.name = ps.name;
                    vp.diameter = max_via_pad_um;
                    vp.drill = ps.drill_width_um;
                    vp.top = ps.start_layer;
                    vp.bot = ps.end_layer;
                    vp.kind = ps.via_kind;
                    vp.layer_from = ps.start_layer;
                    vp.layer_to = ps.end_layer;
                    pending_vias.push_back({ps.object_id, std::move(vp)});
                }
            } else if (ps.hole_shape != AllegroHoleShape::None) {
                if (ps.start_layer < 0 || ps.end_layer < ps.start_layer || ps.end_layer >= num_copper) {
                    add_issue(F::Spans, S::Unknown, ps.name, "Drilled padstack span out of stackup bounds");
                }
            }

            padstack_by_id[ps.object_id] = rec.padstacks.size();
            rec.padstacks.push_back(std::move(ps));
            cid = next_id;
        }
        // Populate board.vias in canonical sorted order so padstack declaration order cannot
        // change default_via_idx or SES library_out ordering.
        std::sort(pending_vias.begin(), pending_vias.end(),
                  [](const PendingViaPadstack& a, const PendingViaPadstack& b) {
                      return std::tie(a.vp.name, a.vp.top, a.vp.bot, a.vp.drill, a.vp.diameter, a.object_id) <
                             std::tie(b.vp.name, b.vp.top, b.vp.bot, b.vp.drill, b.vp.diameter, b.object_id);
                  });
        for (auto& pv : pending_vias) {
            via_padstack_board_idx[pv.object_id] = static_cast<int>(board.vias.size());
            board.vias.push_back(std::move(pv.vp));
        }

        // 5. Decode component definitions.
        std::unordered_map<std::uint32_t, std::size_t> comp_def_by_id;
        for (std::uint32_t cid = head_comp_def; cid != 0;) {
            const ObjDirEntry& ent = require_entry(cid, AllegroRecordType::CompDef);
            BinCursor c = make_cursor(ent);
            const std::uint32_t next_id = c.u32();
            AllegroComponentDef def;
            def.object_id = ent.id;
            def.package = read_string(c.u32(), "compdef:" + std::to_string(ent.id));
            def.device_type = read_string(c.u32(), "compdef:" + std::to_string(ent.id));
            def.value = read_string(c.u32(), "compdef:" + std::to_string(ent.id));
            decode_properties(c.u32(), def.properties);
            comp_def_by_id[def.object_id] = rec.comp_defs.size();
            rec.comp_defs.push_back(std::move(def));
            cid = next_id;
        }

        double default_width_um = 0.0;
        double default_clearance_um = 0.0;
        double default_plane_clearance_um = 0.0;
        for (const auto& cs : rec.constraints) {
            const std::string nu = to_upper_ascii(cs.name);
            const bool is_default = cs.target_class.empty() || nu == "DEFAULT" || nu == "DEFAULT_PHYSICAL" ||
                                    nu == "DEFAULT_SPACING";
            if (!is_default || !cs.supported) continue;
            if (cs.kind == AllegroConstraintKind::Physical) {
                const double w = cs.opt_width_um > 0.0 ? std::max(cs.min_width_um, cs.opt_width_um) : cs.min_width_um;
                if (w > 0.0) default_width_um = std::max(default_width_um, w);
            } else if (cs.kind == AllegroConstraintKind::Spacing) {
                if (cs.min_clearance_um > 0.0) default_clearance_um = std::max(default_clearance_um, cs.min_clearance_um);
                if (cs.plane_clearance_um > 0.0)
                    default_plane_clearance_um = std::max(default_plane_clearance_um, cs.plane_clearance_um);
            }
        }
        if (default_width_um > 0.0) board.default_width = default_width_um;
        if (default_clearance_um > 0.0) board.default_clearance = default_clearance_um;

        int default_via_idx = -1;
        for (std::size_t i = 0; i < board.vias.size(); ++i) {
            if (board.vias[i].kind == ViaKind::Through) {
                default_via_idx = static_cast<int>(i);
                break;
            }
        }
        if (default_via_idx < 0 && !board.vias.empty()) default_via_idx = 0;

        // 6. Decode nets and bind rules, then populate board.nets in canonical sorted name order.
        std::unordered_map<std::uint32_t, int> net_board_idx_by_id;
        std::set<std::string> seen_net_names;
        struct PendingNet {
            std::uint32_t object_id = 0;
            Net bnet;
        };
        std::vector<PendingNet> pending_nets;
        for (std::uint32_t cid = head_net; cid != 0;) {
            const ObjDirEntry& ent = require_entry(cid, AllegroRecordType::Net);
            BinCursor c = make_cursor(ent);
            const std::uint32_t next_id = c.u32();
            AllegroNet net;
            net.object_id = ent.id;
            net.name = read_string(c.u32(), "net:" + std::to_string(ent.id));
            net.net_class = read_string(c.u32(), "net:" + std::to_string(ent.id));
            net.physical_cset_id = c.u32();
            net.spacing_cset_id = c.u32();
            decode_properties(c.u32(), net.properties);
            net.fixed = (ent.flags & kAllegroFlagFixed) != 0;
            for (const auto& p : net.properties) {
                if (to_upper_ascii(p.key) == "FIXED" && !is_false_token(p.value)) net.fixed = true;
            }
            if (net.name.empty() || !seen_net_names.insert(net.name).second) {
                add_issue(F::Nets, S::Unknown, net.name, "Empty or duplicate net name");
            }

            double min_w = 0.0, w = default_width_um, clr = default_clearance_um, pclr = default_plane_clearance_um;
            if (net.physical_cset_id != 0) {
                auto it = cset_by_id.find(net.physical_cset_id);
                if (it != cset_by_id.end()) {
                    const auto& cs = rec.constraints[it->second];
                    net.physical_cset = cs.name;
                    if (cs.min_width_um > 0.0) min_w = std::max(min_w, cs.min_width_um);
                    const double cw = cs.opt_width_um > 0.0 ? std::max(cs.min_width_um, cs.opt_width_um) : cs.min_width_um;
                    if (cw > 0.0) w = std::max(w, cw);
                }
            }
            if (net.spacing_cset_id != 0) {
                auto it = cset_by_id.find(net.spacing_cset_id);
                if (it != cset_by_id.end()) {
                    const auto& cs = rec.constraints[it->second];
                    net.spacing_cset = cs.name;
                    if (cs.min_clearance_um > 0.0) clr = std::max(clr, cs.min_clearance_um);
                    if (cs.plane_clearance_um > 0.0) pclr = std::max(pclr, cs.plane_clearance_um);
                }
            }
            if (!net.net_class.empty()) {
                for (const auto& cs : rec.constraints) {
                    if (!cs.supported || cs.target_class.empty() || !class_matches(cs.target_class, net.net_class)) continue;
                    if (cs.kind == AllegroConstraintKind::Physical) {
                        if (cs.min_width_um > 0.0) min_w = std::max(min_w, cs.min_width_um);
                        const double cw = cs.opt_width_um > 0.0 ? std::max(cs.min_width_um, cs.opt_width_um)
                                                                : cs.min_width_um;
                        if (cw > 0.0) w = std::max(w, cw);
                    } else if (cs.kind == AllegroConstraintKind::Spacing) {
                        if (cs.min_clearance_um > 0.0) clr = std::max(clr, cs.min_clearance_um);
                        if (cs.plane_clearance_um > 0.0) pclr = std::max(pclr, cs.plane_clearance_um);
                    }
                }
            }

            net.width_um = w;
            net.clearance_um = clr;
            net.plane_clearance_um = pclr;

            Net bnet;
            bnet.name = net.name;
            bnet.class_name = net.net_class;
            bnet.width = w;
            bnet.min_width = min_w > 0.0 ? min_w : w;
            bnet.clearance = clr;
            bnet.via = default_via_idx;

            pending_nets.push_back({net.object_id, std::move(bnet)});
            rec.nets.push_back(std::move(net));
            cid = next_id;
        }
        std::sort(pending_nets.begin(), pending_nets.end(), [](const PendingNet& a, const PendingNet& b) {
            return std::tie(a.bnet.name, a.object_id) < std::tie(b.bnet.name, b.object_id);
        });
        for (auto& pn : pending_nets) {
            net_board_idx_by_id[pn.object_id] = static_cast<int>(board.nets.size());
            board.nets.push_back(std::move(pn.bnet));
        }

        // 7. Decode components and pins, then populate board.pads in canonical sorted order.
        struct PendingPinBoard {
            std::string refdes;
            std::string pin_number;
            Vec2 pos_um{};
            std::string padstack_name;
            std::string net_name;
            std::uint32_t object_id = 0;
            int board_net = -1;
            bool has_bpad = false;
            Pad bpad;
            bool has_pc = false;
            PadClearance pc;
        };
        std::vector<PendingPinBoard> pending_pins;
        for (std::uint32_t cid = head_comp_inst; cid != 0;) {
            const ObjDirEntry& ent = require_entry(cid, AllegroRecordType::CompInst);
            BinCursor c = make_cursor(ent);
            const std::uint32_t next_id = c.u32();
            AllegroComponent comp;
            comp.object_id = ent.id;
            comp.refdes = read_string(c.u32(), "comp:" + std::to_string(ent.id));
            comp.def_id = c.u32();
            const std::int64_t x_dbu = c.i64(), y_dbu = c.i64();
            comp.rotation_deg = static_cast<double>(c.i32()) / 1000.0;
            const std::uint32_t first_pin = c.u32();
            decode_properties(c.u32(), comp.properties);

            if (comp.def_id != 0) {
                auto dit = comp_def_by_id.find(comp.def_id);
                if (dit != comp_def_by_id.end()) {
                    const auto& def = rec.comp_defs[dit->second];
                    comp.package = def.package;
                    comp.device_type = def.device_type;
                    comp.value = def.value;
                }
            }
            if (!to_src_pt(x_dbu, y_dbu, comp.pos_um)) {
                add_issue(F::Geometry, S::Unknown, comp.refdes, "Component coordinate out of range");
            }
            comp.mirrored = (ent.flags & kAllegroFlagMirrored) != 0;
            comp.fitted = (ent.flags & kAllegroFlagUnfitted) == 0;
            comp.fixed = (ent.flags & kAllegroFlagFixed) != 0;
            for (const auto& p : comp.properties) {
                const std::string ku = to_upper_ascii(p.key);
                if (ku == "FIXED" && !is_false_token(p.value)) comp.fixed = true;
                if ((ku == "DNP" || ku == "NO_STUFF") && is_true_token(p.value)) comp.fitted = false;
                if (ku == "FITTED" && is_false_token(p.value)) comp.fitted = false;
            }

            for (std::uint32_t pin_id = first_pin; pin_id != 0;) {
                const ObjDirEntry& pin_ent = require_entry(pin_id, AllegroRecordType::PinInst);
                BinCursor pc = make_cursor(pin_ent);
                const std::uint32_t pin_next = pc.u32();
                AllegroPin pin;
                pin.object_id = pin_ent.id;
                pin.comp_id = comp.object_id;
                pin.refdes = comp.refdes;
                pin.pin_number = read_string(pc.u32(), comp.refdes);
                pin.padstack_id = pc.u32();
                pin.net_id = pc.u32();
                const std::int64_t px_dbu = pc.i64(), py_dbu = pc.i64();
                pin.rotation_deg = static_cast<double>(pc.i32()) / 1000.0;
                pin.fixed = comp.fixed || (pin_ent.flags & kAllegroFlagFixed) != 0;
                if (!to_src_pt(px_dbu, py_dbu, pin.pos_um)) {
                    add_issue(F::Geometry, S::Unknown, comp.refdes + "-" + pin.pin_number, "Pin coordinate out of range");
                }

                int board_net = -1;
                if (pin.net_id != 0) {
                    auto nit = net_board_idx_by_id.find(pin.net_id);
                    if (nit == net_board_idx_by_id.end()) {
                        add_issue(F::Nets, S::Unknown, comp.refdes + "-" + pin.pin_number, "Unknown pin net reference");
                    } else {
                        board_net = nit->second;
                        pin.net_name = board.nets[static_cast<std::size_t>(board_net)].name;
                    }
                }

                auto psit = padstack_by_id.find(pin.padstack_id);
                if (psit == padstack_by_id.end()) {
                    add_issue(F::Geometry, S::Unknown, comp.refdes + "-" + pin.pin_number, "Missing padstack reference");
                } else {
                    const AllegroPadstack& ps = rec.padstacks[psit->second];
                    pin.padstack_name = ps.name;
                    const Vec2 bpos = to_board_pt(pin.pos_um);
                    const double brot = rec.y_down ? -pin.rotation_deg : pin.rotation_deg;
                    const Transform tf{bpos, brot, false};

                    PendingPinBoard entry;
                    entry.refdes = pin.refdes;
                    entry.pin_number = pin.pin_number;
                    entry.pos_um = bpos;
                    entry.padstack_name = ps.name;
                    entry.net_name = pin.net_name;
                    entry.object_id = pin.object_id;
                    entry.board_net = board_net;

                    Pad bpad;
                    bpad.ref = pin.refdes;
                    bpad.pin = pin.pin_number;
                    bpad.net = board_net;
                    bpad.pos = bpos;
                    for (const auto& pl : ps.layers) {
                        if (pl.regular.figure == AllegroPadFigure::None) continue;
                        if (pl.copper_layer < 0 || pl.copper_layer >= num_copper) continue;
                        bpad.copper.push_back({pl.copper_layer, tf.apply(make_pad_local_shape(pl.regular))});
                    }
                    std::sort(bpad.copper.begin(), bpad.copper.end(),
                              [](const LayerShape& a, const LayerShape& b) { return a.layer < b.layer; });
                    if (!bpad.copper.empty() || board_net >= 0) {
                        entry.has_bpad = true;
                        entry.bpad = std::move(bpad);
                    }
                    if (ps.hole_shape != AllegroHoleShape::None && ps.drill_width_um > 0.0 &&
                        (ps.plating == AllegroDrillPlating::Unplated ||
                         ps.hole_shape == AllegroHoleShape::OvalSlot ||
                         ps.hole_shape == AllegroHoleShape::RectSlot)) {
                        entry.has_pc = true;
                        entry.pc.uuid = "pin:" + std::to_string(pin.object_id);
                        entry.pc.net = ps.plating == AllegroDrillPlating::Unplated ? -1 : board_net;
                        entry.pc.holes.push_back(make_hole_shape(ps, bpos, brot));
                    }
                    pending_pins.push_back(std::move(entry));
                }
                rec.pins.push_back(std::move(pin));
                pin_id = pin_next;
            }
            rec.components.push_back(std::move(comp));
            cid = next_id;
        }
        std::sort(pending_pins.begin(), pending_pins.end(),
                  [](const PendingPinBoard& a, const PendingPinBoard& b) {
                      return std::tie(a.refdes, a.pin_number, a.pos_um.x, a.pos_um.y, a.padstack_name, a.net_name,
                                      a.object_id) <
                             std::tie(b.refdes, b.pin_number, b.pos_um.x, b.pos_um.y, b.padstack_name, b.net_name,
                                      b.object_id);
                  });
        for (auto& pp : pending_pins) {
            if (pp.has_bpad) {
                const int pad_idx = static_cast<int>(board.pads.size());
                board.pads.push_back(std::move(pp.bpad));
                if (pp.board_net >= 0) board.nets[static_cast<std::size_t>(pp.board_net)].pads.push_back(pad_idx);
            }
            if (pp.has_pc) board.pad_clearances.push_back(std::move(pp.pc));
        }

        // 8. Decode shapes and voids.
        bool has_unfilled_copper_shape = false;
        for (std::uint32_t cid = head_shape; cid != 0;) {
            const ObjDirEntry& ent = require_entry(cid, AllegroRecordType::Shape);
            BinCursor c = make_cursor(ent);
            const std::uint32_t next_id = c.u32();
            const std::uint8_t role_u8 = c.u8();
            c.skip(3);
            const std::int32_t cl = c.i32();
            const std::uint32_t net_id = c.u32();
            const std::int64_t clr_dbu = c.i64();
            const std::uint32_t first_void = c.u32();
            const std::uint32_t vcount = c.u32();
            if (role_u8 > 7) {
                throw AllegroDecodeError{F::Geometry, S::Unsupported, "shape:" + std::to_string(ent.id),
                                         "Unsupported Allegro shape role"};
            }
            if (vcount > c.remaining() / 16u) {
                throw AllegroDecodeError{F::Geometry, S::Unknown, "shape:" + std::to_string(ent.id),
                                         "Truncated Allegro shape vertices"};
            }
            charge_expand(vcount, "shape:" + std::to_string(ent.id));

            AllegroShape sh;
            sh.object_id = ent.id;
            sh.role = static_cast<AllegroShapeRole>(role_u8);
            sh.copper_layer = cl;
            sh.net_id = net_id;
            sh.clearance_um = static_cast<double>(clr_dbu) * dbu_to_um;
            sh.filled = (ent.flags & kAllegroFlagUnfilled) == 0;
            sh.fixed = (ent.flags & kAllegroFlagFixed) != 0;
            sh.outline_um.reserve(vcount);
            for (std::uint32_t k = 0; k < vcount; ++k) {
                const std::int64_t vx_dbu = c.i64();
                const std::int64_t vy_dbu = c.i64();
                Vec2 pt{};
                if (!to_src_pt(vx_dbu, vy_dbu, pt)) {
                    add_issue(F::Geometry, S::Unknown, "shape:" + std::to_string(ent.id), "Shape vertex out of range");
                }
                sh.outline_um.push_back(pt);
            }

            for (std::uint32_t vid = first_void; vid != 0;) {
                const ObjDirEntry& vent = require_entry(vid, AllegroRecordType::ShapeVoid);
                BinCursor vc = make_cursor(vent);
                const std::uint32_t vnext = vc.u32();
                const std::uint32_t vvcount = vc.u32();
                if (vvcount > vc.remaining() / 16u) {
                    throw AllegroDecodeError{F::Geometry, S::Unknown, "void:" + std::to_string(vent.id),
                                             "Truncated Allegro shape void vertices"};
                }
                charge_expand(vvcount, "void:" + std::to_string(vent.id));
                AllegroShapeVoid sv;
                sv.object_id = vent.id;
                sv.outline_um.reserve(vvcount);
                for (std::uint32_t k = 0; k < vvcount; ++k) {
                    const std::int64_t vx_dbu = vc.i64();
                    const std::int64_t vy_dbu = vc.i64();
                    Vec2 pt{};
                    if (!to_src_pt(vx_dbu, vy_dbu, pt)) {
                        add_issue(F::Geometry, S::Unknown, "void:" + std::to_string(vent.id), "Void vertex out of range");
                    }
                    sv.outline_um.push_back(pt);
                }
                sh.voids.push_back(std::move(sv));
                vid = vnext;
            }

            int board_net = -1;
            if (net_id != 0) {
                auto nit = net_board_idx_by_id.find(net_id);
                if (nit == net_board_idx_by_id.end()) {
                    add_issue(F::Nets, S::Unknown, "shape:" + std::to_string(ent.id), "Unknown shape net reference");
                } else {
                    board_net = nit->second;
                    sh.net_name = board.nets[static_cast<std::size_t>(board_net)].name;
                }
            }

            std::vector<Vec2> bpts;
            bpts.reserve(sh.outline_um.size());
            for (const Vec2& p : sh.outline_um) bpts.push_back(to_board_pt(p));

            switch (sh.role) {
                case AllegroShapeRole::BoardOutline:
                    if (bpts.size() < 3 || polygon_area_abs(bpts) <= kZeroGap) {
                        add_issue(F::Outline, S::Unknown, "shape:" + std::to_string(ent.id),
                                  "Degenerate board outline polygon");
                    } else {
                        board.boundaries.push_back(std::move(bpts));
                    }
                    break;
                case AllegroShapeRole::BoardCutout:
                    if (bpts.size() >= 3 && polygon_area_abs(bpts) > kZeroGap) {
                        Shape cut = Shape::polygon(bpts);
                        board.cutouts.push_back(cut);
                        Keepout ko;
                        ko.kind = Keepout::Kind::All;
                        ko.layer = -1;
                        ko.shape = std::move(cut);
                        ko.name = "allegro-cutout:" + std::to_string(ent.id);
                        board.keepouts.push_back(std::move(ko));
                    }
                    break;
                case AllegroShapeRole::Plane:
                case AllegroShapeRole::CopperDynamic:
                case AllegroShapeRole::CopperStatic:
                    if (cl < 0 || cl >= num_copper) {
                        add_issue(F::Layers, S::Unknown, "shape:" + std::to_string(ent.id),
                                  "Copper shape layer out of bounds");
                    } else if (!sh.filled || bpts.size() < 3 || polygon_area_abs(bpts) <= kZeroGap) {
                        has_unfilled_copper_shape = true;
                        add_issue(F::Fills, S::Unknown, "shape:" + std::to_string(ent.id),
                                  "Unfilled or degenerate copper shape");
                    } else if (board_net >= 0) {
                        Plane plane;
                        plane.net = board_net;
                        plane.layer = cl;
                        plane.outline = std::move(bpts);
                        for (const auto& sv : sh.voids) {
                            std::vector<Vec2> wpts;
                            wpts.reserve(sv.outline_um.size());
                            for (const Vec2& p : sv.outline_um) wpts.push_back(to_board_pt(p));
                            if (wpts.size() >= 3) plane.windows.push_back(std::move(wpts));
                        }
                        board.planes.push_back(std::move(plane));
                    }
                    break;
                case AllegroShapeRole::KeepoutAll:
                case AllegroShapeRole::KeepoutVia:
                case AllegroShapeRole::KeepoutWire:
                    if (cl >= num_copper || cl < -1) {
                        add_issue(F::Layers, S::Unknown, "shape:" + std::to_string(ent.id), "Keepout layer out of bounds");
                    } else if (bpts.size() >= 3) {
                        Keepout ko;
                        ko.kind = sh.role == AllegroShapeRole::KeepoutVia  ? Keepout::Kind::Via
                                  : sh.role == AllegroShapeRole::KeepoutWire ? Keepout::Kind::Wire
                                                                            : Keepout::Kind::All;
                        ko.layer = cl;
                        Shape s = Shape::polygon(std::move(bpts));
                        for (const auto& sv : sh.voids) {
                            std::vector<Vec2> hpts;
                            hpts.reserve(sv.outline_um.size());
                            for (const Vec2& p : sv.outline_um) hpts.push_back(to_board_pt(p));
                            if (hpts.size() >= 3) s.holes.push_back(Shape::polygon(std::move(hpts)));
                        }
                        ko.shape = std::move(s);
                        ko.name = "allegro-keepout:" + std::to_string(ent.id);
                        board.keepouts.push_back(std::move(ko));
                    }
                    break;
            }
            rec.shapes.push_back(std::move(sh));
            cid = next_id;
        }

        // 9. Decode routed CLINEs (straight segments and arcs).
        for (std::uint32_t cid = head_cline; cid != 0;) {
            const ObjDirEntry& ent = require_entry(cid, AllegroRecordType::Cline);
            BinCursor c = make_cursor(ent);
            const std::uint32_t next_id = c.u32();
            const std::uint32_t net_id = c.u32();
            const std::uint32_t first_seg = c.u32();
            std::vector<AllegroProperty> cline_props;
            decode_properties(c.u32(), cline_props);

            bool cline_fixed = (ent.flags & kAllegroFlagFixed) != 0;
            for (const auto& p : cline_props) {
                if (to_upper_ascii(p.key) == "FIXED" && !is_false_token(p.value)) cline_fixed = true;
            }

            int board_net = -1;
            std::string net_name;
            if (net_id != 0) {
                auto nit = net_board_idx_by_id.find(net_id);
                if (nit == net_board_idx_by_id.end()) {
                    add_issue(F::Nets, S::Unknown, "cline:" + std::to_string(ent.id), "Unknown cline net reference");
                } else {
                    board_net = nit->second;
                    net_name = board.nets[static_cast<std::size_t>(board_net)].name;
                }
            } else {
                add_issue(F::Nets, S::Unknown, "cline:" + std::to_string(ent.id), "Routed cline has no net");
            }

            for (std::uint32_t seg_id = first_seg; seg_id != 0;) {
                auto sit = id_to_index.find(seg_id);
                if (sit == id_to_index.end()) {
                    throw AllegroDecodeError{F::Geometry, S::Unknown, "cline:" + std::to_string(ent.id),
                                             "Missing cline segment ID"};
                }
                const ObjDirEntry& sent = entries[sit->second];
                if (sent.type != AllegroRecordType::ClineSeg && sent.type != AllegroRecordType::ArcSeg) {
                    throw AllegroDecodeError{F::Geometry, S::Unknown, "obj:" + std::to_string(sent.id),
                                             "Invalid record type inside Cline segment chain"};
                }
                BinCursor sc = make_cursor(sent);
                const std::uint32_t snext = sc.u32();
                const std::int32_t cl = sc.i32();
                const std::int64_t w_dbu = sc.i64();
                const std::int64_t x0 = sc.i64(), y0 = sc.i64(), x1 = sc.i64(), y1 = sc.i64();

                AllegroClineSeg seg;
                seg.object_id = sent.id;
                seg.cline_id = ent.id;
                seg.net_id = net_id;
                seg.net_name = net_name;
                seg.copper_layer = cl;
                seg.width_um = static_cast<double>(w_dbu) * dbu_to_um;
                seg.fixed = cline_fixed || (sent.flags & kAllegroFlagFixed) != 0;
                bool geom_ok = true;
                if (!to_src_pt(x0, y0, seg.start_um) || !to_src_pt(x1, y1, seg.end_um)) {
                    geom_ok = false;
                    add_issue(F::Geometry, S::Unknown, "seg:" + std::to_string(sent.id), "Segment endpoint out of range");
                }
                if (sent.type == AllegroRecordType::ArcSeg) {
                    seg.is_arc = true;
                    seg.clockwise = (sent.flags & kAllegroFlagClockwise) != 0;
                    const std::int64_t cx_dbu = sc.i64();
                    const std::int64_t cy_dbu = sc.i64();
                    if (!to_src_pt(cx_dbu, cy_dbu, seg.center_um)) {
                        geom_ok = false;
                        add_issue(F::Geometry, S::Unknown, "seg:" + std::to_string(sent.id), "Arc center out of range");
                    }
                }
                if (cl < 0 || cl >= num_copper) {
                    add_issue(F::Layers, S::Unknown, "seg:" + std::to_string(sent.id), "Track layer out of bounds");
                } else if (!valid_positive_um(seg.width_um)) {
                    add_issue(F::Geometry, S::Unknown, "seg:" + std::to_string(sent.id), "Invalid track width");
                } else if (board_net >= 0 && geom_ok) {
                    FixedWire fw;
                    fw.net = board_net;
                    fw.layer = cl;
                    fw.width = seg.width_um;
                    if (seg.is_arc) {
                        const bool cw = rec.y_down ? !seg.clockwise : seg.clockwise;
                        fw.pts = discretize_arc_um(to_board_pt(seg.start_um), to_board_pt(seg.end_um),
                                                   to_board_pt(seg.center_um), cw, budget,
                                                   "seg:" + std::to_string(sent.id));
                    } else {
                        fw.pts = {to_board_pt(seg.start_um), to_board_pt(seg.end_um)};
                    }
                    board.fixed_wires.push_back(std::move(fw));
                }
                rec.segments.push_back(std::move(seg));
                seg_id = snext;
            }
            cid = next_id;
        }

        // 10. Decode placed vias.
        for (std::uint32_t cid = head_via; cid != 0;) {
            const ObjDirEntry& ent = require_entry(cid, AllegroRecordType::ViaInst);
            BinCursor c = make_cursor(ent);
            const std::uint32_t next_id = c.u32();
            AllegroVia via;
            via.object_id = ent.id;
            via.net_id = c.u32();
            via.padstack_id = c.u32();
            const std::int64_t vx = c.i64(), vy = c.i64();
            const std::int32_t sl = c.i32(), el = c.i32();
            via.fixed = (ent.flags & kAllegroFlagFixed) != 0;
            if (!to_src_pt(vx, vy, via.pos_um)) {
                add_issue(F::Geometry, S::Unknown, "via:" + std::to_string(ent.id), "Via coordinate out of range");
            }

            int board_net = -1;
            if (via.net_id != 0) {
                auto nit = net_board_idx_by_id.find(via.net_id);
                if (nit == net_board_idx_by_id.end()) {
                    add_issue(F::Nets, S::Unknown, "via:" + std::to_string(ent.id), "Unknown via net reference");
                } else {
                    board_net = nit->second;
                    via.net_name = board.nets[static_cast<std::size_t>(board_net)].name;
                }
            } else {
                add_issue(F::Nets, S::Unknown, "via:" + std::to_string(ent.id), "Placed via has no net");
            }

            auto psit = padstack_by_id.find(via.padstack_id);
            auto bvit = via_padstack_board_idx.find(via.padstack_id);
            if (psit == padstack_by_id.end() || bvit == via_padstack_board_idx.end()) {
                add_issue(F::Spans, S::Unknown, "via:" + std::to_string(ent.id), "Invalid or missing via padstack");
            } else {
                const AllegroPadstack& ps = rec.padstacks[psit->second];
                via.padstack_name = ps.name;
                via.kind = ps.via_kind;
                via.start_layer = sl >= 0 ? sl : ps.start_layer;
                via.end_layer = el >= 0 ? el : ps.end_layer;
                if (!span_matches_via_kind(via.kind, via.start_layer, via.end_layer, num_copper)) {
                    add_issue(F::Spans, S::Unknown, "via:" + std::to_string(ent.id), "Invalid placed via layer span");
                } else if (board_net >= 0) {
                    FixedVia fv;
                    fv.net = board_net;
                    fv.padstack = bvit->second;
                    fv.pos = to_board_pt(via.pos_um);
                    fv.kind = via.kind;
                    fv.layer_from = via.start_layer;
                    fv.layer_to = via.end_layer;
                    board.fixed_vias.push_back(std::move(fv));
                }
            }
            rec.vias.push_back(std::move(via));
            cid = next_id;
        }

        // Canonicalize board-level geometry and existing copper order so linked-list declaration
        // order cannot affect routing or session output.
        auto poly_key = [](const std::vector<Vec2>& pts) {
            Box bb;
            for (const Vec2& p : pts) bb.add(p);
            return std::tuple<double, double, double, double, std::size_t>{bb.x0, bb.y0, bb.x1, bb.y1, pts.size()};
        };
        std::sort(board.boundaries.begin(), board.boundaries.end(),
                  [&](const auto& a, const auto& b) { return poly_key(a) < poly_key(b); });
        std::sort(board.cutouts.begin(), board.cutouts.end(), [](const Shape& a, const Shape& b) {
            const Box ba = a.bbox(), bb = b.bbox();
            return std::tie(ba.x0, ba.y0, ba.x1, ba.y1) < std::tie(bb.x0, bb.y0, bb.x1, bb.y1);
        });
        std::sort(board.planes.begin(), board.planes.end(), [&](const Plane& a, const Plane& b) {
            const auto ka = poly_key(a.outline), kb = poly_key(b.outline);
            return std::tuple<int, int, decltype(ka), std::size_t>{a.net, a.layer, ka, a.windows.size()} <
                   std::tuple<int, int, decltype(kb), std::size_t>{b.net, b.layer, kb, b.windows.size()};
        });
        std::sort(board.keepouts.begin(), board.keepouts.end(), [](const Keepout& a, const Keepout& b) {
            const Box ba = a.shape.bbox(), bb = b.shape.bbox();
            return std::tuple<int, int, int, double, double, double, double>{
                       a.layer, static_cast<int>(a.kind), a.allowed_net, ba.x0, ba.y0, ba.x1, ba.y1} <
                   std::tuple<int, int, int, double, double, double, double>{
                       b.layer, static_cast<int>(b.kind), b.allowed_net, bb.x0, bb.y0, bb.x1, bb.y1};
        });
        std::sort(board.fixed_wires.begin(), board.fixed_wires.end(), [](const FixedWire& a, const FixedWire& b) {
            const Vec2 af = a.pts.empty() ? Vec2{} : a.pts.front();
            const Vec2 al = a.pts.empty() ? Vec2{} : a.pts.back();
            const Vec2 bf = b.pts.empty() ? Vec2{} : b.pts.front();
            const Vec2 bl = b.pts.empty() ? Vec2{} : b.pts.back();
            return std::tuple<int, int, double, double, double, double, double, std::size_t>{
                       a.net, a.layer, a.width, af.x, af.y, al.x, al.y, a.pts.size()} <
                   std::tuple<int, int, double, double, double, double, double, std::size_t>{
                       b.net, b.layer, b.width, bf.x, bf.y, bl.x, bl.y, b.pts.size()};
        });
        std::sort(board.fixed_vias.begin(), board.fixed_vias.end(), [](const FixedVia& a, const FixedVia& b) {
            return std::tuple<int, int, int, int, double, double>{
                       a.net, a.padstack, a.layer_from, a.layer_to, a.pos.x, a.pos.y} <
                   std::tuple<int, int, int, int, double, double>{
                       b.net, b.padstack, b.layer_from, b.layer_to, b.pos.x, b.pos.y};
        });

        facts.states[F::Geometry] = S::Supplied;
        facts.states[F::Outline] = board.boundaries.empty() ? S::Absent : S::Supplied;
        facts.states[F::Nets] = S::Supplied;
        facts.states[F::Spans] = S::Supplied;
        facts.states[F::Locks] = S::Supplied;
        facts.states[F::Fills] = has_unfilled_copper_shape ? S::Unknown : S::Supplied;

        const bool has_rule_blocker = std::any_of(facts.issues.begin(), facts.issues.end(), [](const InputIssue& iss) {
            return iss.fact == F::Rules;
        });
        bool all_nets_have_rules = default_width_um > 0.0 && default_clearance_um > 0.0;
        if (!all_nets_have_rules && !board.nets.empty()) {
            all_nets_have_rules = std::all_of(board.nets.begin(), board.nets.end(), [](const Net& n) {
                return n.width > 0.0 && n.clearance > 0.0;
            });
        }
        facts.states[F::Rules] = has_rule_blocker ? S::Unsupported : (all_nets_have_rules ? S::Supplied : S::Absent);

        board.input = std::move(facts);
        return result;
    } catch (const AllegroDecodeError& e) {
        return make_refusal(bytes, std::move(source), dialect, rev_magic, big_endian, uctx,
                            e.fact, e.state, e.object, e.message);
    }
}

AllegroInput read_allegro_file(const std::string& path, InputBudget budget) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) throw std::runtime_error("Cannot open Allegro file: " + path);
    std::ostringstream ss;
    ss << ifs.rdbuf();
    return read_allegro_input(ss.str(), path, budget);
}

// ============================================================================
// Optional separate Allegro Extracta ASCII/tabular report supplement
// ============================================================================

AllegroExtractaReport parse_allegro_extracta(std::string_view text, std::string source) {
    AllegroExtractaReport rep;
    rep.source_name = std::move(source);
    rep.sha256 = input_sha256(text);

    std::size_t pos = 0;
    while (pos < text.size()) {
        std::size_t eol = text.find('\n', pos);
        if (eol == std::string_view::npos) eol = text.size();
        std::string_view line = text.substr(pos, eol - pos);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        pos = eol < text.size() ? eol + 1 : text.size();

        const std::string trimmed = trim_ascii(line);
        if (trimmed.empty() || trimmed[0] == '#') continue;

        const auto fields = split_bang(trimmed);
        if (fields.size() < 2) continue;
        const std::string tag = to_upper_ascii(fields[0]);

        if (tag == "J") {
            rep.job_headers.push_back(trimmed);
            for (std::size_t i = 1; i < fields.size(); ++i) {
                const std::string u = to_lower_ascii(fields[i]);
                if (u == "mil" || u == "mils") rep.unit = "mil";
                else if (u == "mm" || u == "millimeter" || u == "millimeters") rep.unit = "mm";
                else if (u == "um" || u == "micron" || u == "microns") rep.unit = "um";
                else if (u == "cm" || u == "centimeter" || u == "centimeters") rep.unit = "cm";
                else if (u == "in" || u == "inch" || u == "inches") rep.unit = "inch";
                else if (!rep.unit.empty() && rep.accuracy == 0 && fields[i].size() == 1 &&
                         std::isdigit(static_cast<unsigned char>(fields[i][0]))) {
                    rep.accuracy = static_cast<std::uint8_t>(fields[i][0] - '0');
                }
            }
        } else if (tag == "A") {
            AllegroExtractaView view;
            for (std::size_t i = 1; i < fields.size(); ++i) view.columns.push_back(to_upper_ascii(fields[i]));
            auto has_col = [&](std::string_view name) {
                return std::find(view.columns.begin(), view.columns.end(), name) != view.columns.end();
            };
            if (has_col("LAYER_SUBCLASS") || has_col("LAYER_TYPE")) view.view_name = "STACKUP";
            else if (has_col("PADSTACK_NAME") && (has_col("DRILL_DIAMETER") || has_col("START_LAYER")))
                view.view_name = "PADSTACK";
            else if (has_col("REFDES") && has_col("PIN_NUMBER")) view.view_name = "PIN";
            else if (has_col("REFDES")) view.view_name = "COMPONENT";
            else if (has_col("NET_NAME") && (has_col("MIN_LINE_WIDTH") || has_col("MIN_CLEARANCE")))
                view.view_name = "CONSTRAINT";
            else
                view.view_name = "CUSTOM";
            rep.views.push_back(std::move(view));
        } else if (tag == "S") {
            if (rep.views.empty()) {
                rep.warnings.push_back("Extracta S! row encountered before any A! column header");
                continue;
            }
            rep.views.back().rows.emplace_back(fields.begin() + 1, fields.end());
        }
    }
    return rep;
}

AllegroSupplementReport apply_allegro_extracta_supplement(AllegroInput& input,
                                                          const AllegroExtractaReport& report,
                                                          std::string scope) {
    using F = InputFact;
    using S = InputState;

    AllegroSupplementReport out;
    out.source_name = report.source_name;
    out.sha256 = report.sha256;
    out.scope = scope;

    auto add_conflict = [&](F fact, std::string obj, std::string msg) {
        InputIssue iss{fact, S::Unknown, std::move(obj), std::move(msg)};
        out.conflicts.push_back(iss);
        if (input.board.input) input.board.input->issues.push_back(std::move(iss));
    };

    if (input.records.dialect != BrdDialect::AllegroBinary || input.records.revision_magic == 0 ||
        !input.board.input) {
        add_conflict(F::Geometry, report.source_name,
                     "Extracta supplement cannot be applied without a valid native binary .brd model");
        return out;
    }

    const std::string eff_unit = report.unit.empty() ? input.records.unit_name : report.unit;
    const double to_um = unit_to_um(eff_unit);
    if (!(to_um > 0.0)) {
        add_conflict(F::Units, report.source_name, "Unknown Extracta unit: " + eff_unit);
        return out;
    }

    const std::string scope_low = to_lower_ascii(scope);
    const bool allow_rules_supply = scope_low.find("rule") != std::string::npos ||
                                    scope_low.find("constraint") != std::string::npos ||
                                    scope_low == "all";

    auto col_idx = [](const AllegroExtractaView& v, std::string_view name) -> int {
        for (std::size_t i = 0; i < v.columns.size(); ++i)
            if (v.columns[i] == name) return static_cast<int>(i);
        return -1;
    };
    auto cell = [](const std::vector<std::string>& row, int idx) -> std::string_view {
        return (idx >= 0 && static_cast<std::size_t>(idx) < row.size()) ? std::string_view(row[static_cast<std::size_t>(idx)]) : std::string_view{};
    };

    for (const auto& view : report.views) {
        if (view.view_name == "STACKUP") {
            const int i_name = col_idx(view, "LAYER_SUBCLASS");
            const int i_type = col_idx(view, "LAYER_TYPE");
            const int i_thick = col_idx(view, "LAYER_THICKNESS");
            const int i_er = col_idx(view, "LAYER_DIELECTRIC_CONSTANT");
            const int i_mat = col_idx(view, "LAYER_MATERIAL");
            const int i_cond = col_idx(view, "LAYER_CONDUCTIVITY");

            if (view.rows.size() != input.records.stackup.size()) {
                add_conflict(F::Layers, report.source_name,
                             "Extracta stackup ply count disagrees with native .brd stackup");
                continue;
            }
            for (std::size_t r = 0; r < view.rows.size(); ++r) {
                AllegroPly& ply = input.records.stackup[r];
                const std::string ename = std::string(cell(view.rows[r], i_name));
                if (!ename.empty() && to_upper_ascii(ename) != to_upper_ascii(ply.name)) {
                    add_conflict(F::Layers, ply.name,
                                 "Extracta layer order conflict: expected " + ply.name + ", got " + ename);
                    continue;
                }
                const std::string etype = to_upper_ascii(cell(view.rows[r], i_type));
                if (!etype.empty()) {
                    const bool is_copper_ext = etype == "CONDUCTOR" || etype == "PLANE" || etype == "ETCH";
                    const bool is_copper_nat = ply.kind == AllegroPlyKind::Conductor || ply.kind == AllegroPlyKind::Plane;
                    if (is_copper_ext != is_copper_nat) {
                        add_conflict(F::Layers, ply.name, "Extracta ply kind conflicts with native .brd stackup");
                        continue;
                    }
                }
                double val = 0.0;
                if (parse_double_strict(cell(view.rows[r], i_thick), val)) {
                    const double thick_um = val * to_um;
                    if (ply.thickness_um > 0.0 && std::abs(thick_um - ply.thickness_um) > kExtractaTolUm) {
                        add_conflict(F::Materials, ply.name, "Extracta ply thickness conflicts with native .brd");
                        continue;
                    }
                    if (ply.thickness_um <= 0.0 && thick_um > 0.0) {
                        ply.thickness_um = thick_um;
                        ++out.supplied_fields;
                    }
                }
                if (parse_double_strict(cell(view.rows[r], i_er), val) && val > 0.0) {
                    if (ply.er <= 0.0) {
                        ply.er = val;
                        ++out.supplied_fields;
                    } else if (std::abs(val - ply.er) > 0.05) {
                        add_conflict(F::Materials, ply.name, "Extracta dielectric Er conflicts with native .brd");
                        continue;
                    }
                }
                if (parse_double_strict(cell(view.rows[r], i_cond), val) && val > 0.0 && ply.conductivity_s_m <= 0.0) {
                    ply.conductivity_s_m = val;
                    ++out.supplied_fields;
                }
                const std::string emat = std::string(cell(view.rows[r], i_mat));
                if (!emat.empty() && ply.material.empty()) {
                    ply.material = emat;
                    ++out.supplied_fields;
                }
                ++out.matched_layers;
            }
        } else if (view.view_name == "PADSTACK") {
            const int i_name = col_idx(view, "PADSTACK_NAME");
            const int i_drill = col_idx(view, "DRILL_DIAMETER");
            const int i_start = col_idx(view, "START_LAYER");
            const int i_end = col_idx(view, "END_LAYER");
            for (const auto& row : view.rows) {
                const std::string ps_name = std::string(cell(row, i_name));
                auto it = std::find_if(input.records.padstacks.begin(), input.records.padstacks.end(),
                                       [&](const AllegroPadstack& p) { return p.name == ps_name; });
                if (it == input.records.padstacks.end()) {
                    add_conflict(F::Geometry, ps_name, "Extracta references padstack absent from native .brd");
                    continue;
                }
                double drill_val = 0.0;
                if (parse_double_strict(cell(row, i_drill), drill_val) &&
                    std::abs(drill_val * to_um - it->drill_width_um) > kExtractaTolUm) {
                    add_conflict(F::Spans, ps_name, "Extracta padstack drill diameter conflicts with native .brd");
                    continue;
                }
                const std::string sl_name = std::string(cell(row, i_start));
                const std::string el_name = std::string(cell(row, i_end));
                if (!sl_name.empty() && it->start_layer >= 0 &&
                    static_cast<std::size_t>(it->start_layer) < input.records.copper_layers.size() &&
                    to_upper_ascii(sl_name) != to_upper_ascii(input.records.copper_layers[static_cast<std::size_t>(it->start_layer)])) {
                    add_conflict(F::Spans, ps_name, "Extracta padstack start layer conflicts with native .brd");
                    continue;
                }
                if (!el_name.empty() && it->end_layer >= 0 &&
                    static_cast<std::size_t>(it->end_layer) < input.records.copper_layers.size() &&
                    to_upper_ascii(el_name) != to_upper_ascii(input.records.copper_layers[static_cast<std::size_t>(it->end_layer)])) {
                    add_conflict(F::Spans, ps_name, "Extracta padstack end layer conflicts with native .brd");
                    continue;
                }
                ++out.matched_padstacks;
            }
        } else if (view.view_name == "COMPONENT") {
            const int i_ref = col_idx(view, "REFDES");
            const int i_pkg = col_idx(view, "PACKAGE");
            const int i_val = col_idx(view, "VALUE");
            const int i_fit = col_idx(view, "FITTED");
            for (const auto& row : view.rows) {
                const std::string ref = std::string(cell(row, i_ref));
                auto it = std::find_if(input.records.components.begin(), input.records.components.end(),
                                       [&](const AllegroComponent& c) { return c.refdes == ref; });
                if (it == input.records.components.end()) {
                    add_conflict(F::Geometry, ref, "Extracta references component absent from native .brd");
                    continue;
                }
                const std::string pkg = std::string(cell(row, i_pkg));
                if (!pkg.empty() && !it->package.empty() && pkg != it->package) {
                    add_conflict(F::Geometry, ref, "Extracta component package conflicts with native .brd");
                    continue;
                }
                const std::string val = std::string(cell(row, i_val));
                if (!val.empty() && it->value.empty()) {
                    it->value = val;
                    ++out.supplied_fields;
                }
                const std::string fit_s = std::string(cell(row, i_fit));
                if (!fit_s.empty() && ((is_true_token(fit_s) && !it->fitted) || (is_false_token(fit_s) && it->fitted))) {
                    add_conflict(F::Geometry, ref, "Extracta component fitted state conflicts with native .brd");
                    continue;
                }
                ++out.matched_components;
            }
        } else if (view.view_name == "PIN") {
            const int i_ref = col_idx(view, "REFDES");
            const int i_pin = col_idx(view, "PIN_NUMBER");
            const int i_net = col_idx(view, "NET_NAME");
            for (const auto& row : view.rows) {
                const std::string ref = std::string(cell(row, i_ref));
                const std::string pnum = std::string(cell(row, i_pin));
                const std::string net = std::string(cell(row, i_net));
                auto it = std::find_if(input.records.pins.begin(), input.records.pins.end(),
                                       [&](const AllegroPin& p) { return p.refdes == ref && p.pin_number == pnum; });
                if (it == input.records.pins.end()) {
                    add_conflict(F::Nets, ref + "-" + pnum, "Extracta references pin absent from native .brd");
                    continue;
                }
                if (net != it->net_name) {
                    add_conflict(F::Nets, ref + "-" + pnum,
                                 "Extracta pin net conflict: native '" + it->net_name + "' vs Extracta '" + net + "'");
                    continue;
                }
                ++out.matched_pins;
            }
        } else if (view.view_name == "CONSTRAINT") {
            const int i_net = col_idx(view, "NET_NAME");
            const int i_w = col_idx(view, "MIN_LINE_WIDTH");
            const int i_c = col_idx(view, "MIN_CLEARANCE");
            const int i_pc = col_idx(view, "PLANE_CLEARANCE");
            std::set<std::string> supplied_nets;
            for (const auto& row : view.rows) {
                const std::string nname = std::string(cell(row, i_net));
                auto it = std::find_if(input.records.nets.begin(), input.records.nets.end(),
                                       [&](const AllegroNet& n) { return n.name == nname; });
                if (it == input.records.nets.end()) {
                    add_conflict(F::Rules, nname, "Extracta constraint references net absent from native .brd");
                    continue;
                }
                const int bidx = input.board.net_index(nname);
                double w_val = 0.0, c_val = 0.0, pc_val = 0.0;
                const bool has_w = parse_double_strict(cell(row, i_w), w_val) && w_val > 0.0;
                const bool has_c = parse_double_strict(cell(row, i_c), c_val) && c_val > 0.0;
                const bool has_pc = parse_double_strict(cell(row, i_pc), pc_val) && pc_val > 0.0;
                const double w_um = has_w ? w_val * to_um : 0.0;
                const double c_um = has_c ? c_val * to_um : 0.0;
                const double pc_um = has_pc ? pc_val * to_um : 0.0;

                if (has_w && it->width_um > 0.0 && w_um + kExtractaTolUm < it->width_um) {
                    add_conflict(F::Rules, nname, "Extracta rule attempts to relax native net width");
                    continue;
                }
                if (has_c && it->clearance_um > 0.0 && c_um + kExtractaTolUm < it->clearance_um) {
                    add_conflict(F::Rules, nname, "Extracta rule attempts to relax native net clearance");
                    continue;
                }
                if (allow_rules_supply && bidx >= 0) {
                    if (has_w) {
                        it->width_um = std::max(it->width_um, w_um);
                        input.board.nets[static_cast<std::size_t>(bidx)].width = it->width_um;
                        input.board.nets[static_cast<std::size_t>(bidx)].min_width =
                            std::max(input.board.nets[static_cast<std::size_t>(bidx)].min_width, w_um);
                        ++out.supplied_fields;
                    }
                    if (has_c) {
                        it->clearance_um = std::max(it->clearance_um, c_um);
                        input.board.nets[static_cast<std::size_t>(bidx)].clearance = it->clearance_um;
                        ++out.supplied_fields;
                    }
                    if (has_pc) {
                        it->plane_clearance_um = std::max(it->plane_clearance_um, pc_um);
                        ++out.supplied_fields;
                    }
                    if (it->width_um > 0.0 && it->clearance_um > 0.0) supplied_nets.insert(nname);
                }
                ++out.matched_constraints;
            }
            if (allow_rules_supply && out.conflicts.empty() && !input.records.nets.empty() &&
                supplied_nets.size() == input.records.nets.size()) {
                auto& issues = input.board.input->issues;
                issues.erase(std::remove_if(issues.begin(), issues.end(), [](const InputIssue& iss) {
                                 return iss.fact == F::Rules && iss.state == S::Unsupported &&
                                        iss.message.find("external Allegro constraint") != std::string::npos;
                             }),
                             issues.end());
                const bool remaining_rule_issues = std::any_of(issues.begin(), issues.end(), [](const InputIssue& iss) {
                    return iss.fact == F::Rules;
                });
                if (!remaining_rule_issues) input.board.input->states[F::Rules] = S::Supplied;
            }
        }
    }

    if (out.conflicts.empty() && !input.records.stackup.empty()) {
        bool materials_complete = true;
        for (const auto& ply : input.records.stackup) {
            if (ply.thickness_um <= 0.0 || ply.material.empty() ||
                (ply.kind == AllegroPlyKind::Dielectric && !(ply.er > 0.0)) ||
                ((ply.kind == AllegroPlyKind::Conductor || ply.kind == AllegroPlyKind::Plane) &&
                 !(ply.conductivity_s_m > 0.0))) {
                materials_complete = false;
                break;
            }
        }
        if (materials_complete) input.board.input->states[F::Materials] = S::Supplied;
    }

    input.board.input->supplements.push_back({report.source_name, report.sha256, std::move(scope)});
    return out;
}

}  // namespace kr
