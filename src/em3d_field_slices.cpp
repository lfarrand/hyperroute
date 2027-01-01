// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/em3d_field_slices.hpp"

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <limits>
#include <map>
#include <numbers>
#include <set>
#include <stdexcept>
#include <tuple>
#include <utility>

#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

namespace kr {
namespace {

using Quantity = EmFieldQuantity;
using Side = EmFieldSide;
using Axis = EmFieldAxis;
using Json = detail::JsonValue;
using Kind = Json::Kind;
constexpr std::array quantities{"|B|", "|Bz|", "|E|", "|J|"};
constexpr std::array units{"uT", "uT", "V/m", "A/mm^2"};
constexpr std::array axes{"angle_deg", "offset_mm", "phase_deg", "frequency_hz"};
constexpr std::array sides{"stationary", "moving"};
constexpr std::array ramps{"Viridis", "Turbo"};
constexpr std::array both{Side::Stationary, Side::Moving};
static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);

void require(bool ok, const char* message) {
    if (!ok) throw std::invalid_argument(std::string("em.field_slices.") + message);
}

template <class Enum> std::size_t index(Enum value) {
    return static_cast<std::size_t>(value);
}

template <class Enum, std::size_t N>
Enum parse_enum(const std::array<const char*, N>& names, std::string_view name) {
    auto it = std::find(names.begin(), names.end(), name);
    require(it != names.end(), "unknown_enum");
    return static_cast<Enum>(it - names.begin());
}

std::string number(double value) {
    char buf[48];
    const auto format = std::abs(value) >= 1e-4 && std::abs(value) < 1e10 ? std::chars_format::fixed
                                                                          : std::chars_format::general;
    auto result = std::to_chars(buf, buf + sizeof(buf), value == 0 ? 0 : value, format);
    return {buf, result.ptr};
}

std::string quote(std::string_view s) {
    std::string out = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    return out + '"';
}

std::string xy(Vec2 v) {
    return "[" + number(v.x) + "," + number(v.y) + "]";
}

double wrap(double angle) {
    double a = std::fmod(angle, 360.);
    return a < 0 ? a + 360 : a;
}

bool finite(Vec2 v) {
    return std::isfinite(v.x) && std::isfinite(v.y);
}

void label(std::string_view s) {
    require(!s.empty() && s.find_first_not_of(' ') != s.npos &&
                std::all_of(s.begin(), s.end(), [](unsigned char c) { return c >= 32 && c <= 126; }),
            "invalid_label");
}

void check_key(const EmFieldKey& k, double frequency) {
    label(k.pose_id);
    label(k.run_id);
    require(k.frequency_hz == frequency, "frequency_mismatch");
}

void check_board(std::string_view sha) {
    require(sha.size() == 64 && sha.find_first_not_of("0123456789abcdef") == sha.npos, "board_sha256");
}

void validate(EmFieldBundle& b) {
    label(b.solver_name);
    label(b.curve_unit);
    check_board(b.board_sha256);
    for (const auto& recipe : b.recipes) em_recipe_json(recipe);
    require(b.coordinate_handedness == EmFieldBundle::kTransform && finite(b.kicad_datum_mm), "datum");
    require(b.frequency_hz > 0 && std::isfinite(b.frequency_hz), "frequency");
    require(!b.poses.empty() && index(b.axis) < axes.size(), "axis");
    std::set<EmFieldKey> keys;
    std::set<double> parameters;
    for (auto& p : b.poses) {
        check_key(p.key, b.frequency_hz);
        require(keys.insert(p.key).second, "duplicate_pose");
        require(std::isfinite(p.pose_angle_deg) && finite(p.linear_offset_mm) && std::isfinite(p.parameter),
                "pose");
        if (b.axis == Axis::AngleDeg || b.axis == Axis::PhaseDeg) p.parameter = wrap(p.parameter);
        if (b.axis == Axis::AngleDeg) require(wrap(p.pose_angle_deg) == p.parameter, "angle_mismatch");
        if (b.axis == Axis::FrequencyHz) require(p.parameter > 0, "frequency");
        require(parameters.insert(p.parameter).second, "ambiguous_cursor");
        auto [lo, hi] = p.budget_limit_band;
        require(std::isfinite(lo) && std::isfinite(hi) && lo <= hi && std::isfinite(p.reference) &&
                    std::isfinite(p.measured_or_fitted),
                "curve");
    }
    std::sort(b.poses.begin(), b.poses.end(),
              [](const auto& a, const auto& c) { return a.parameter < c.parameter; });

    std::set<std::string> ids;
    std::array<bool, 2> present{};
    for (auto& plane : b.planes) {
        label(plane.id);
        label(plane.layer);
        require(ids.insert(plane.id).second, "duplicate_plane");
        require(index(plane.quantity) < quantities.size() && index(plane.side) < sides.size(), "plane_type");
        present[index(plane.side)] = true;
        require(std::isfinite(plane.z_elevation_mm) && finite(plane.first_center_mm) && plane.pitch_mm > 0 &&
                    std::isfinite(plane.pitch_mm) && plane.width && plane.height,
                "plane_geometry");
        const auto count = std::uint64_t(plane.width) * plane.height;
        for (const auto& grid : plane.grids) {
            check_key(grid.key, b.frequency_hz);
            require(keys.contains(grid.key), "unknown_pose");
            require(count == grid.magnitudes.size(), "dimensions");
            require(std::all_of(grid.magnitudes.begin(), grid.magnitudes.end(),
                                [](float v) { return std::isfinite(v) && v >= 0; }),
                    "magnitude");
        }
        std::sort(plane.grids.begin(), plane.grids.end(),
                  [](const auto& a, const auto& c) { return a.key < c.key; });
        for (std::size_t i = 1; i < plane.grids.size(); ++i)
            require(plane.grids[i - 1].key != plane.grids[i].key, "duplicate_grid");
    }
    require(present[0] && present[1], "missing_plane");
    std::sort(b.planes.begin(), b.planes.end(), [](const auto& a, const auto& c) {
        return std::tie(a.z_elevation_mm, a.id) < std::tie(c.z_elevation_mm, c.id);
    });
}

std::string key_fields(const EmFieldKey& k) {
    return "\"pose_id\":" + quote(k.pose_id) + ",\"run_id\":" + quote(k.run_id) +
           ",\"frequency_hz\":" + number(k.frequency_hz);
}

const Json& member(const Json& obj, const char* name, Kind kind) {
    auto it = obj.obj_val.find(name);
    require(it != obj.obj_val.end() && it->second.kind == kind, name);
    return it->second;
}

const std::string& str(const Json& obj, const char* name) {
    return member(obj, name, Kind::String).str_val;
}
double num(const Json& obj, const char* name) {
    return member(obj, name, Kind::Number).num_val;
}
const std::vector<Json>& array(const Json& obj, const char* name) {
    return member(obj, name, Kind::Array).arr_val;
}

std::uint32_t dimension(const Json& obj, const char* name) {
    const auto& v = member(obj, name, Kind::Number);
    require(v.is_int && v.int_val > 0 && v.int_val <= UINT32_MAX, name);
    return static_cast<std::uint32_t>(v.int_val);
}

Vec2 pair_value(const Json& obj, const char* name) {
    const auto& v = array(obj, name);
    require(v.size() == 2 && v[0].kind == Kind::Number && v[1].kind == Kind::Number, name);
    return {v[0].num_val, v[1].num_val};
}

EmFieldKey read_key(const Json& obj) {
    return {str(obj, "pose_id"), str(obj, "run_id"), num(obj, "frequency_hz")};
}
}  // namespace

Vec2 EmFieldBundle::world_from_kicad(Vec2 p) const {
    return {p.x - kicad_datum_mm.x, kicad_datum_mm.y - p.y};
}

Vec2 EmFieldBundle::kicad_from_world(Vec2 p) const {
    return {p.x + kicad_datum_mm.x, kicad_datum_mm.y - p.y};
}

EmFieldFiles encode_em_field_slices(EmFieldBundle b) {
    validate(b);
    EmFieldFiles files;
    auto& j = files.json;
    auto& bytes = files.float32_le;
    j = "{\"schema\":\"kr.em3d.field_slices\",\"version\":1,\"encoding\":\"float32_le\",\"solver_name\":" +
        quote(b.solver_name) + ",\"board_sha256\":" + quote(b.board_sha256) +
        ",\"frequency_hz\":" + number(b.frequency_hz) +
        ",\"coordinate_handedness\":" + quote(b.coordinate_handedness) +
        ",\"kicad_datum_mm\":" + xy(b.kicad_datum_mm) + ",\"axis\":" + quote(axes[index(b.axis)]) +
        ",\"curve_unit\":" + quote(b.curve_unit) + ",\"poses\":[";
    for (const auto& p : b.poses) {
        if (j.back() != '[') j += ',';
        j += "{" + key_fields(p.key) + ",\"pose_angle_deg\":" + number(p.pose_angle_deg) +
             ",\"linear_offset_mm\":" + xy(p.linear_offset_mm) + ",\"parameter\":" + number(p.parameter) +
             ",\"reference\":" + number(p.reference) +
             ",\"measured_or_fitted\":" + number(p.measured_or_fitted) +
             ",\"budget_limit_band\":" + xy({p.budget_limit_band[0], p.budget_limit_band[1]}) + "}";
    }
    j += "],\"planes\":[";
    for (const auto& plane : b.planes) {
        if (j.back() != '[') j += ',';
        auto q = index(plane.quantity);
        j += "{\"id\":" + quote(plane.id) + ",\"layer\":" + quote(plane.layer) +
             ",\"side\":" + quote(sides[index(plane.side)]) + ",\"quantity\":" + quote(quantities[q]) +
             ",\"unit\":" + quote(units[q]) + ",\"z_elevation_mm\":" + number(plane.z_elevation_mm) +
             ",\"first_center_mm\":" + xy(plane.first_center_mm) + ",\"pitch_mm\":" + number(plane.pitch_mm) +
             ",\"width\":" + std::to_string(plane.width) + ",\"height\":" + std::to_string(plane.height) +
             ",\"row_bytes\":" + std::to_string(std::uint64_t(plane.width) * 4) + ",\"grids\":[";
        for (const auto& g : plane.grids) {
            if (j.back() != '[') j += ',';
            j += "{" + key_fields(g.key) + ",\"offset_bytes\":" + std::to_string(bytes.size()) +
                 ",\"size_bytes\":" + std::to_string(g.magnitudes.size() * 4) + "}";
            for (float v : g.magnitudes) {
                auto bits = std::bit_cast<std::uint32_t>(v == 0 ? 0.f : v);
                for (int shift = 0; shift < 32; shift += 8)
                    bytes.push_back(static_cast<char>((bits >> shift) & 255));
            }
        }
        j += "]}";
    }
    if (!b.recipes.empty()) {
        j += "],\"recipes\":[";
        for (const auto& recipe : b.recipes) {
            if (j.back() != '[') j += ',';
            j += em_recipe_json(recipe);
        }
    }
    j += "],\"payload_sha256\":" + quote(input_sha256(bytes)) + "}";
    return files;
}

EmFieldBundle decode_em_field_slices(std::string_view json, std::string_view bytes) {
    Json root;
    std::string error;
    require(detail::StrictJsonParser(json).parse(root, error), "json");
    require(str(root, "schema") == "kr.em3d.field_slices" && dimension(root, "version") == 1 &&
                str(root, "encoding") == "float32_le",
            "schema");
    require(str(root, "payload_sha256") == input_sha256(bytes), "payload_sha256");
    EmFieldBundle b;
    b.solver_name = str(root, "solver_name");
    b.board_sha256 = str(root, "board_sha256");
    b.frequency_hz = num(root, "frequency_hz");
    b.coordinate_handedness = str(root, "coordinate_handedness");
    b.kicad_datum_mm = pair_value(root, "kicad_datum_mm");
    b.axis = parse_enum<Axis>(axes, str(root, "axis"));
    b.curve_unit = str(root, "curve_unit");
    for (const auto& p : array(root, "poses")) {
        Vec2 band = pair_value(p, "budget_limit_band");
        b.poses.push_back({read_key(p),
                           num(p, "pose_angle_deg"),
                           pair_value(p, "linear_offset_mm"),
                           num(p, "parameter"),
                           num(p, "reference"),
                           num(p, "measured_or_fitted"),
                           {band.x, band.y}});
    }
    if (root.obj_val.contains("recipes")) {
        for (const auto& obj : array(root, "recipes")) {
            EmRecipe recipe{str(obj, "expression")};
            const auto& si = array(obj, "si");
            require(obj.obj_val.size() == 2 && si.size() == recipe.expected.size(), "recipe");
            for (std::size_t i = 0; i < si.size(); ++i) {
                require(si[i].is_int && std::in_range<int>(si[i].int_val), "exponent");
                recipe.expected[i] = static_cast<int>(si[i].int_val);
            }
            b.recipes.push_back(std::move(recipe));
        }
    }
    std::size_t cursor = 0;
    for (const auto& p : array(root, "planes")) {
        auto q = parse_enum<Quantity>(quantities, str(p, "quantity"));
        require(str(p, "unit") == units[index(q)], "unit");
        EmFieldPlane plane{str(p, "id"),
                           str(p, "layer"),
                           parse_enum<Side>(sides, str(p, "side")),
                           q,
                           num(p, "z_elevation_mm"),
                           pair_value(p, "first_center_mm"),
                           num(p, "pitch_mm"),
                           dimension(p, "width"),
                           dimension(p, "height"),
                           {}};
        const auto& row = member(p, "row_bytes", Kind::Number);
        require(row.is_int && std::uint64_t(row.int_val) == std::uint64_t(plane.width) * 4, "row_bytes");
        const auto count = std::uint64_t(plane.width) * plane.height;
        for (const auto& g : array(p, "grids")) {
            const auto& offset = member(g, "offset_bytes", Kind::Number);
            const auto& size = member(g, "size_bytes", Kind::Number);
            require(count <= (bytes.size() - cursor) / 4 && offset.is_int && size.is_int &&
                        std::uint64_t(offset.int_val) == cursor && std::uint64_t(size.int_val) == count * 4,
                    "dimensions");
            EmFieldGrid grid{read_key(g), {}};
            grid.magnitudes.reserve(static_cast<std::size_t>(count));
            for (std::uint64_t i = 0; i < count; ++i) {
                std::uint32_t bits = 0;
                for (int shift = 0; shift < 32; shift += 8)
                    bits |= std::uint32_t(static_cast<unsigned char>(bytes[cursor++])) << shift;
                grid.magnitudes.push_back(std::bit_cast<float>(bits));
            }
            plane.grids.push_back(std::move(grid));
        }
        b.planes.push_back(std::move(plane));
    }
    require(cursor == bytes.size(), "trailing_bytes");
    validate(b);
    return b;
}

EmFieldDump decode_em_field_dump(std::string_view bytes) {
    // tools/em3d_field_dump.py writes the header and cells. Check the
    // digest before we use the mask, domain indices or phasor values.
    auto line = [&]() {
        auto n = bytes.find('\n');
        require(n != bytes.npos, "short_header");
        auto value = bytes.substr(0, n);
        bytes.remove_prefix(n + 1);
        return value;
    };
    require(line() == "kr.em3d.phasors.1", "dump_schema");
    auto digest = line();
    require(digest == input_sha256(bytes), "dump_sha256");
    Json header;
    std::string error;
    require(detail::StrictJsonParser(line()).parse(header, error), "dump_json");
    EmFieldDump dump{read_key(header), str(header, "board_sha256"), {}};
    check_board(dump.board_sha256);
    auto& record = dump.record;
    record.hz = dump.key.frequency_hz;
    check_key(dump.key, record.hz);
    require(record.hz > 0 && std::isfinite(record.hz), "frequency");
    record.has_j = member(header, "has_j", Kind::Bool).bool_val;
    auto byte = [&]() {
        require(!bytes.empty(), "short_cell");
        auto value = static_cast<unsigned char>(bytes.front());
        bytes.remove_prefix(1);
        return value;
    };
    auto real = [&]() {
        static_assert(sizeof(double) == 8 && std::numeric_limits<double>::is_iec559);
        std::uint64_t bits = 0;
        for (int shift = 0; shift < 64; shift += 8) bits |= std::uint64_t(byte()) << shift;
        double value = std::bit_cast<double>(bits);
        require(std::isfinite(value), "nonfinite_dump");
        return value;
    };
    while (!bytes.empty()) {
        auto corners = byte(), samples = byte(), flags = byte();
        require((corners == 2 || corners == 4) && (samples == 1 || samples == (corners == 2 ? 8 : 4)) &&
                    flags <= 3, "cell_layout");
        auto& c = record.cells.emplace_back();
        c.calibrated = (flags & 1) != 0;
        c.absorbing = (flags & 2) != 0;
        c.epsilon = real();
        c.mu = real();
        c.sigma = real();
        c.surface_ohm = real();
        c.loss_tangent = real();
        c.geometry_m.resize(corners);
        for (auto& point : c.geometry_m)
            for (auto& x : point) x = real();
        c.fields.resize(samples);
        for (auto& f : c.fields) {
            for (auto* field : {&f.e, &f.h, &f.j}) {
                if (field == &f.j && !record.has_j) continue;
                for (auto& component : *field) component = {real(), real()};
            }
        }
    }
    require(record.cells.size() == dimension(header, "cells"), "cell_count");
    for (const auto& domain : array(header, "domains")) {
        require(domain.kind == Kind::Array, "domain");
        auto& pieces = record.domains.emplace_back();
        for (const auto& part : domain.arr_val) {
            const auto& cell = member(part, "cell", Kind::Number);
            require(cell.is_int && cell.int_val >= 0 && std::uint64_t(cell.int_val) < record.cells.size(),
                    "cell_index");
            EmDomainPiece piece{static_cast<std::size_t>(cell.int_val), {}};
            for (const auto& v : array(part, "vertices")) {
                require(v.arr_val.size() == 3 && piece.vertices.size() < 3, "vertex");
                EmPoint point{};
                for (int i = 0; i < 3; ++i) {
                    require(v.arr_val[i].kind == Kind::Number, "coordinate");
                    point[i] = v.arr_val[i].num_val;
                }
                piece.vertices.push_back(point);
            }
            pieces.push_back(std::move(piece));
        }
    }
    return dump;
}

namespace {

struct InversePose {
    Vec2 offset;
    double cosine = 1, sine = 0;

    InversePose(Side side, const EmFieldPose& pose) {
        if (side == Side::Stationary) return;
        offset = pose.linear_offset_mm;
        const double radians = wrap(pose.pose_angle_deg) * (std::numbers::pi / 180.);
        cosine = std::cos(radians);
        sine = std::sin(radians);
    }

    EmFieldProbe sample(const EmFieldPlane& plane, const EmFieldGrid& grid, Vec2 world) const {
        Vec2 d = world - offset;
        Vec2 local{cosine * d.x + sine * d.y, cosine * d.y - sine * d.x};
        Vec2 delta = local - plane.first_center_mm;
        double x = std::floor(delta.x / plane.pitch_mm + .5);
        double y = std::floor(delta.y / plane.pitch_mm + .5);
        if (!(x >= 0 && x < plane.width && y >= 0 && y < plane.height)) return {local, {}};
        return {local, grid.magnitudes[std::size_t(y) * plane.width + std::size_t(x)]};
    }
};

// Interpolate fixed sRGB stops. The legend and the raster share this mapping.
using Rgb = std::array<std::uint8_t, 3>;
Rgb color(EmFieldRamp ramp, double t) {
    static constexpr std::array<Rgb, 9> viridis{{{68, 1, 84},
                                                 {71, 45, 123},
                                                 {59, 82, 139},
                                                 {44, 114, 142},
                                                 {33, 145, 140},
                                                 {40, 174, 128},
                                                 {94, 201, 98},
                                                 {173, 220, 48},
                                                 {253, 231, 37}}};
    static constexpr std::array<Rgb, 9> turbo{{{48, 18, 59},
                                               {70, 107, 227},
                                               {40, 188, 235},
                                               {50, 242, 152},
                                               {164, 252, 60},
                                               {238, 207, 58},
                                               {251, 126, 33},
                                               {208, 47, 5},
                                               {122, 4, 3}}};
    const auto& stops = ramp == EmFieldRamp::Viridis ? viridis : turbo;
    double u = 8 * std::clamp(t, 0., 1.);
    auto i = std::min<std::size_t>(std::size_t(u), 7);
    Rgb rgb{};
    for (std::size_t c = 0; c < 3; ++c)
        rgb[c] =
            static_cast<std::uint8_t>(std::lround(stops[i][c] + (u - i) * (stops[i + 1][c] - stops[i][c])));
    return rgb;
}

Vec2 pixel_center(Vec2 center, double zoom, Vec2 pixel, std::uint32_t width, std::uint32_t height) {
    return center + Vec2{(pixel.x + .5 - width * .5) / zoom, (height * .5 - pixel.y - .5) / zoom};
}
}  // namespace

EmFieldSliceViewerEngine::EmFieldSliceViewerEngine(EmFieldBundle b) : bundle_(std::move(b)) {
    validate(bundle_);
    double translation = 0;
    for (const auto& p : bundle_.poses) {
        plot_.parameters.push_back(p.parameter);
        plot_.reference_curve.push_back(p.reference);
        plot_.measured_or_fitted_curve.push_back(p.measured_or_fitted);
        plot_.budget_limit_band.push_back(p.budget_limit_band);
        translation = std::max(translation, norm(p.linear_offset_mm));
    }
    select_cursor(0);
    double radius = 0;
    for (std::size_t i = 0; i < bundle_.planes.size(); ++i) {
        const auto& p = bundle_.planes[i];
        const auto s = index(p.side);
        const auto preferred = p.side == Side::Stationary ? Quantity::Bz : Quantity::J;
        const auto& current = plane(p.side);
        if (current.side != p.side || (current.quantity != preferred && p.quantity == preferred))
            selected_[s] = i;
        auto& scale = scales_[index(p.quantity)];
        for (const auto& grid : p.grids)
            scale.high = std::max(scale.high,
                                  double(*std::max_element(grid.magnitudes.begin(), grid.magnitudes.end())));
        Vec2 first = p.first_center_mm - Vec2{.5, .5} * p.pitch_mm;
        Vec2 last = first + Vec2{double(p.width), double(p.height)} * p.pitch_mm;
        double extent = std::hypot(std::max(std::abs(first.x), std::abs(last.x)),
                                   std::max(std::abs(first.y), std::abs(last.y)));
        radius = std::max(radius, extent + (p.side == Side::Moving ? translation : 0));
    }
    set_view({}, 110. / radius);
    for (std::size_t i = 0; i < scales_.size(); ++i) {
        scales_[i].unit = units[i];
        if (!scales_[i].high) scales_[i].high = 1;  // calibrated fallback for an all-zero channel
    }
}

std::vector<std::string> EmFieldSliceViewerEngine::plane_ids(Side side) const {
    std::vector<std::string> ids;
    for (const auto& p : bundle_.planes)
        if (p.side == side) ids.push_back(p.id);
    return ids;
}

void EmFieldSliceViewerEngine::select_plane(std::string_view id) {
    auto it = std::find_if(bundle_.planes.begin(), bundle_.planes.end(),
                           [id](const auto& p) { return p.id == id; });
    require(it != bundle_.planes.end(), "unknown_plane");
    selected_[index(it->side)] = static_cast<std::size_t>(it - bundle_.planes.begin());
}

const EmFieldPlane& EmFieldSliceViewerEngine::plane(Side side) const {
    return bundle_.planes[selected_.at(index(side))];
}

void EmFieldSliceViewerEngine::set_scale(Quantity q, EmFieldRamp ramp, bool log10) {
    require(index(ramp) < ramps.size(), "ramp");
    auto& s = scales_.at(index(q));
    s.ramp = ramp;
    s.log10 = log10;
    s.low = log10 ? s.high * 1e-6 : 0;
}

EmFieldScale EmFieldSliceViewerEngine::scale(Quantity q) const {
    return scales_.at(index(q));
}

void EmFieldSliceViewerEngine::scrub(double parameter) {
    require(std::isfinite(parameter), "scrubber");
    if (bundle_.axis == Axis::AngleDeg || bundle_.axis == Axis::PhaseDeg) parameter = wrap(parameter);
    plot_.scrubber = parameter;
    const auto& xs = plot_.parameters;
    auto it = std::lower_bound(xs.begin(), xs.end(), parameter);
    plot_.active_cursor_index.reset();
    if (it != xs.end() && *it == parameter) plot_.active_cursor_index = std::size_t(it - xs.begin());
}

void EmFieldSliceViewerEngine::select_cursor(std::size_t i) {
    require(i < plot_.parameters.size(), "cursor");
    plot_.scrubber = plot_.parameters[i];
    plot_.active_cursor_index = i;
}

void EmFieldSliceViewerEngine::step(bool forward) {
    const auto& xs = plot_.parameters;
    auto it = forward ? std::upper_bound(xs.begin(), xs.end(), plot_.scrubber)
                      : std::lower_bound(xs.begin(), xs.end(), plot_.scrubber);
    if (!forward) {
        if (it == xs.begin()) it = xs.end();
        --it;
    }
    select_cursor(it == xs.end() ? 0 : std::size_t(it - xs.begin()));
}

void EmFieldSliceViewerEngine::set_reduce_motion(bool enabled) {
    reduce_motion_ = enabled;
    if (enabled) playing_ = false;
}

void EmFieldSliceViewerEngine::play(bool enabled) {
    playing_ = enabled && !reduce_motion_;
}
void EmFieldSliceViewerEngine::tick() {
    if (playing_) step();
}

const EmFieldGrid* EmFieldSliceViewerEngine::grid(Side side) const {
    if (!plot_.active_cursor_index) return nullptr;
    if (bundle_.axis == Axis::FrequencyHz && plot_.scrubber != bundle_.frequency_hz) return nullptr;
    const auto& key = bundle_.poses[*plot_.active_cursor_index].key;
    const auto& grids = plane(side).grids;
    auto it = std::lower_bound(grids.begin(), grids.end(), key,
                               [](const auto& g, const auto& k) { return g.key < k; });
    return it != grids.end() && it->key == key ? &*it : nullptr;
}

std::string EmFieldSliceViewerEngine::gap(Side side) const {
    if (!plot_.active_cursor_index) return "Unsampled parameter";
    if (bundle_.axis == Axis::FrequencyHz && plot_.scrubber != bundle_.frequency_hz)
        return "No solve at this frequency";
    if (grid(side)) return {};
    return grid(side == Side::Moving ? Side::Stationary : Side::Moving) ? "Missing partner" : "Missing pose";
}

void EmFieldSliceViewerEngine::check_dump(const EmFieldDump& dump) const {
    require(plot_.active_cursor_index &&
                (bundle_.axis != Axis::FrequencyHz || plot_.scrubber == bundle_.frequency_hz),
            "no_solve");
    require(dump.board_sha256 == bundle_.board_sha256 &&
                dump.key == bundle_.poses[*plot_.active_cursor_index].key && dump.record.hz == bundle_.frequency_hz,
            "dump_mismatch");
}

field::Dataset EmFieldSliceViewerEngine::dataset(const EmFieldDump& dump, field::Domains ids,
                                                 field::Part part, std::span<const field::Probe> probes) const {
    check_dump(dump);
    return field::from_em(dump.record, ids, part, probes);
}

EmQuantity EmFieldSliceViewerEngine::evaluate_recipe(std::size_t i, const EmFieldDump& dump,
                                                      std::size_t cell, EmPoint local) const {
    require(i < bundle_.recipes.size(), "recipe_index");
    check_dump(dump);
    return evaluate_em(dump.record, bundle_.recipes[i], cell, local);
}

void EmFieldSliceViewerEngine::set_view(Vec2 center, double zoom) {
    require(finite(center) && zoom > 0 && std::isfinite(zoom), "view");
    center_mm_ = center;
    pixels_per_mm_ = zoom;
}

Vec2 EmFieldSliceViewerEngine::pixel_to_world(Vec2 pixel, std::uint32_t width, std::uint32_t height) const {
    require(finite(pixel) && width && height, "pixel");
    return pixel_center(center_mm_, pixels_per_mm_, pixel, width, height);
}

std::optional<EmFieldProbe> EmFieldSliceViewerEngine::probe(Side side, Vec2 world) const {
    require(finite(world), "probe");
    const auto* g = grid(side);
    if (!g) return {};
    return InversePose(side, bundle_.poses[*plot_.active_cursor_index]).sample(plane(side), *g, world);
}

EmFieldFrame EmFieldSliceViewerEngine::render(Side side, std::uint32_t width, std::uint32_t height) const {
    const auto pixels = std::uint64_t(width) * height;
    require(pixels && pixels <= 64 * 1024 * 1024, "frame_dimensions");
    const auto& p = plane(side);
    const auto s = scale(p.quantity);
    EmFieldFrame frame{width, height, std::vector<std::uint8_t>(std::size_t(pixels) * 4), gap(side), s};
    const auto* g = grid(side);
    if (!g) return frame;
    InversePose transform(side, bundle_.poses[*plot_.active_cursor_index]);
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            Vec2 world = pixel_center(center_mm_, pixels_per_mm_, {double(x), double(y)}, width, height);
            auto value = transform.sample(p, *g, world).magnitude;
            if (!value) continue;
            double t = s.log10 ? std::log10(std::max(s.low, double(*value)) / s.low) / 6 : *value / s.high;
            auto rgb = color(s.ramp, t);
            auto i = (std::size_t(y) * width + x) * 4;
            std::copy(rgb.begin(), rgb.end(), frame.rgba.begin() + i);
            frame.rgba[i + 3] = 255;
        }
    }
    return frame;
}

std::string EmFieldSliceViewerEngine::telemetry_json() const {
    auto boolean = [](bool value) { return value ? "true" : "false"; };
    std::string j = "{\"schema\":\"kr.em3d.field_slices.viewer\",\"version\":1,\"solver_name\":" +
                    quote(bundle_.solver_name) + ",\"board_sha256\":" + quote(bundle_.board_sha256) +
                    ",\"frequency_hz\":" + number(bundle_.frequency_hz) +
                    ",\"coordinate_handedness\":" + quote(bundle_.coordinate_handedness) +
                    ",\"kicad_datum_mm\":" + xy(bundle_.kicad_datum_mm) + ",\"center_mm\":" + xy(center_mm_) +
                    ",\"pixels_per_mm\":" + number(pixels_per_mm_) + ",\"playing\":" + boolean(playing_) +
                    ",\"reduce_motion\":" + boolean(reduce_motion_) +
                    ",\"axis\":" + quote(axes[index(bundle_.axis)]) +
                    ",\"scrubber\":" + number(plot_.scrubber) +
                    ",\"curve_unit\":" + quote(bundle_.curve_unit) + ",\"active_cursor_index\":";
    if (plot_.active_cursor_index) {
        auto i = *plot_.active_cursor_index;
        const auto& p = bundle_.poses[i];
        j += std::to_string(i) + ",\"pose\":{" + key_fields(p.key) +
             ",\"pose_angle_deg\":" + number(p.pose_angle_deg) +
             ",\"linear_offset_mm\":" + xy(p.linear_offset_mm) + ",\"reference\":" + number(p.reference) +
             ",\"measured_or_fitted\":" + number(p.measured_or_fitted) +
             ",\"budget_limit_band\":" + xy({p.budget_limit_band[0], p.budget_limit_band[1]}) + "}";
    } else
        j += "null,\"pose\":null";
    for (auto side : both) {
        const auto& p = plane(side);
        const auto s = scale(p.quantity);
        j += "," + quote(sides[index(side)]) + ":{\"plane_id\":" + quote(p.id) +
             ",\"layer\":" + quote(p.layer) + ",\"z_elevation_mm\":" + number(p.z_elevation_mm) +
             ",\"quantity\":" + quote(quantities[index(p.quantity)]) + ",\"unit\":" + quote(s.unit) +
             ",\"low\":" + number(s.low) + ",\"high\":" + number(s.high) + ",\"log10\":" + boolean(s.log10) +
             ",\"ramp\":" + quote(ramps[index(s.ramp)]) + ",\"gap\":" + quote(gap(side)) + "}";
    }
    return j + "}";
}
namespace {

std::string xml(std::string_view s) {
    std::string out;
    for (char c : s) {
        if (c == '&')
            out += "&amp;";
        else if (c == '<')
            out += "&lt;";
        else if (c == '>')
            out += "&gt;";
        else
            out += c;
    }
    return out;
}

std::string hex_color(Rgb rgb) {
    std::string out = "#";
    constexpr char digits[] = "0123456789abcdef";
    for (auto c : rgb) {
        out += digits[c >> 4];
        out += digits[c & 15];
    }
    return out;
}

std::string caption(double x, double y, const std::string& text, std::string_view anchor = "start") {
    return "<text x=\"" + number(x) + "\" y=\"" + number(y) + "\" text-anchor=\"" + std::string(anchor) +
           "\">" + xml(text) + "</text>";
}

// Collapse identical horizontal runs without resampling the registered RGBA pixels.
std::string raster_svg(const EmFieldFrame& f) {
    if (!f.gap.empty()) return caption(f.width * .5, f.height * .5, "Gap - " + f.gap, "middle");
    std::map<Rgb, std::string> paths;
    for (std::size_t y = 0; y < f.height; ++y) {
        for (std::size_t x = 0; x < f.width;) {
            auto start = f.rgba.data() + 4 * (y * f.width + x);
            std::size_t end = x + 1;
            while (end < f.width && std::equal(start, start + 4, start + 4 * (end - x)))
                ++end;
            if (start[3]) {
                paths[{start[0], start[1], start[2]}] += "M" + std::to_string(x) + " " + std::to_string(y) +
                                                         "h" + std::to_string(end - x) + "v1H" +
                                                         std::to_string(x) + "Z";
            }
            x = end;
        }
    }
    std::string out = "<g shape-rendering=\"crispEdges\">";
    for (const auto& [rgb, d] : paths)
        out += "<path fill=\"" + hex_color(rgb) + "\" d=\"" + d + "\"/>";
    return out + "</g>";
}

std::string legend(const EmFieldScale& s, std::string id) {
    std::string out = "<linearGradient id=\"" + id + "\">";
    for (int i = 0; i <= 8; ++i) {
        double t = i / 8.;
        out += "<stop offset=\"" + number(t) + "\" stop-color=\"" + hex_color(color(s.ramp, t)) + "\"/>";
    }
    out +=
        "</linearGradient><rect y=\"252\" width=\"400\" height=\"12\" rx=\"4\" fill=\"url(#" + id + ")\"/>";
    // Keep full precision even when both bounds need long decimal labels.
    const auto low = number(s.low) + " " + s.unit;
    const auto high = number(s.high) + " " + s.unit;
    out += caption(0, 284, low);
    out += caption(400, low.size() + high.size() > 40 ? 304 : 284, high, "end");
    return out + caption(200, 324, std::string(ramps[index(s.ramp)]) + (s.log10 ? " / log10" : " / linear"),
                         "middle");
}

double fraction(double v, double lo, double hi) {
    if (lo == hi) return .5;
    if (std::isfinite(hi - lo)) return (v - lo) / (hi - lo);
    return (v * .5 - lo * .5) / (hi * .5 - lo * .5);
}

std::string plot_svg(const EmFieldSparkline& plot, double width) {
    const auto& xs = plot.parameters;
    auto lo = plot.reference_curve.front(), hi = lo;
    for (std::size_t i = 0; i < xs.size(); ++i) {
        lo = std::min(
            {lo, plot.reference_curve[i], plot.measured_or_fitted_curve[i], plot.budget_limit_band[i][0]});
        hi = std::max(
            {hi, plot.reference_curve[i], plot.measured_or_fitted_curve[i], plot.budget_limit_band[i][1]});
    }
    auto x = [&](double v) { return 8 + (width - 16) * fraction(v, xs.front(), xs.back()); };
    auto y = [&](double v) { return 96 - 88 * fraction(v, lo, hi); };
    std::string band, reference, measured;
    for (std::size_t i = 0; i < xs.size(); ++i) {
        auto point = [&](double v) { return number(x(xs[i])) + "," + number(y(v)) + " "; };
        band += point(plot.budget_limit_band[i][1]);
        reference += point(plot.reference_curve[i]);
        measured += point(plot.measured_or_fitted_curve[i]);
    }
    for (std::size_t i = xs.size(); i-- > 0;)
        band += number(x(xs[i])) + "," + number(y(plot.budget_limit_band[i][0])) + " ";
    std::string out = "<polygon fill=\"currentColor\" opacity=\".12\" points=\"" + band +
                      "\"/><g fill=\"none\" stroke-width=\"2\"><polyline stroke=\"currentColor\" "
                      "stroke-dasharray=\"6 4\" points=\"" +
                      reference + "\"/><polyline stroke=\"var(--accent)\" points=\"" + measured + "\"/></g>";
    if (plot.scrubber >= xs.front() && plot.scrubber <= xs.back()) {
        auto cursor = number(x(plot.scrubber));
        out += "<path stroke=\"currentColor\" d=\"M" + cursor + " 0v104\"/>";
        if (plot.active_cursor_index)
            out += "<circle cx=\"" + cursor + "\" cy=\"" +
                   number(y(plot.measured_or_fitted_curve[*plot.active_cursor_index])) +
                   "\" r=\"5\" stroke=\"currentColor\" fill=\"var(--accent)\"/>";
    }
    return out;
}
}  // namespace

std::string EmFieldSliceViewerEngine::svg() const {
    std::string heading = bundle_.solver_name + "  /  " + number(bundle_.frequency_hz) + " Hz";
    std::string cursor = std::string(axes[index(bundle_.axis)]) + " = " + number(plot_.scrubber);
    if (plot_.active_cursor_index) {
        const auto& p = bundle_.poses[*plot_.active_cursor_index];
        cursor += "  /  " + p.key.run_id + "  /  " + p.key.pose_id + "  /  " + number(p.pose_angle_deg) +
                  " deg  /  " + xy(p.linear_offset_mm) + " mm";
    } else
        cursor += "  /  Unsampled";
    std::string chart = "Reference (dashed)     Measured or fitted (solid)     Budget (shaded)     [" +
                        bundle_.curve_unit + "]";
    double pane = std::max(432., 7. * std::max(heading.size(), chart.size()));
    for (const auto& p : bundle_.poses) {
        const auto length = p.key.run_id.size() + p.key.pose_id.size() + xy(p.linear_offset_mm).size() +
                            number(p.parameter).size() + number(p.pose_angle_deg).size() + 46;
        pane = std::max(pane, 7. * length);
    }
    std::array<std::vector<std::string>, 2> labels;
    for (const auto& p : bundle_.planes) {
        std::string pill = p.id + " / " + p.layer + " / " + quantities[index(p.quantity)] + " / Z " +
                           number(p.z_elevation_mm) + " mm";
        // Reserve the selection marker on both sides so selecting another
        // elevation never moves the camera or the plot.
        pane = std::max(pane, 12. * (pill.size() + 11) + 40);
        if (plane(p.side).id == p.id) pill = "[selected] " + pill;
        labels[index(p.side)].push_back(pill);
    }
    double top = 108 + 32. * std::max(labels[0].size(), labels[1].size());
    double width = 2 * pane + 32;
    std::string out = "<svg xmlns=\"http://www.w3.org/2000/svg\" role=\"img\" viewBox=\"0 0 " +
                      number(width) + " " + number(top + 496) + "\"><title>Paired EM slices - " +
                      xml(heading) +
                      "</title><style>svg{color-scheme:light dark;color:CanvasText;--accent:#0063b1;"
                      "font:14px system-ui,sans-serif;font-variant-numeric:tabular-nums}"
                      "@media(prefers-color-scheme:dark){svg{--accent:#75caff}}"
                      "@media(forced-colors:active),(prefers-contrast:more){svg{--accent:CanvasText}}"
                      "text{fill:currentColor}</style><rect width=\"100%\" height=\"100%\" fill=\"Canvas\"/>";
    out += caption(24, 24, heading) + caption(24, 48, cursor);
    for (auto side : both) {
        auto i = index(side);
        double center = 16 + pane * (i + .5);
        out += caption(center, 76, sides[i], "middle");
        double y = 88;
        for (const auto& pill : labels[i]) {
            out += "<rect x=\"" + number(center - pane * .5 + 8) + "\" y=\"" + number(y) + "\" width=\"" +
                   number(pane - 16) + "\" height=\"26\" rx=\"13\" stroke=\"currentColor\" fill=\"none\"/>";
            out += caption(center, y + 18, pill, "middle");
            y += 32;
        }
        auto frame = render(side, 400, 240);
        out += "<g transform=\"translate(" + number(center - 200) + " " + number(top) + ")\">" +
               raster_svg(frame) + legend(frame.scale, sides[i]) + "</g>";
    }
    out += caption(24, top + 348, chart);
    out += "<g transform=\"translate(24 " + number(top + 368) + ")\">" + plot_svg(plot_, width - 48) + "</g>";
    return out + "</svg>";
}
}  // namespace kr
