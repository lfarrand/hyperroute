// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <stdexcept>

#include "kr/em3d_field_slices.hpp"
#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

namespace {
using namespace kr;
using Q = EmFieldQuantity;
using Side = EmFieldSide;
using Viewer = EmFieldSliceViewerEngine;
constexpr auto fixed = Side::Stationary;
constexpr auto rotor = Side::Moving;

EmFieldBundle fixture() {
    EmFieldBundle b;
    b.solver_name = "Dipole & loop <test> \"source\"";
    b.board_sha256 = input_sha256("board");
    b.frequency_hz = 13560000;
    b.coordinate_handedness = EmFieldBundle::kTransform;
    b.kicad_datum_mm = {90, 30};
    b.curve_unit = "mV";
    b.planes = {{"stator", "F.Cu", fixed, Q::Bz, 0, {-6, -6}, .5, 25, 25, {}},
                {"target", "B.Cu", rotor, Q::J, 1.25, {-4, -4}, 1, 9, 9, {}},
                {"air", "Air", fixed, Q::Bz, .5, {-1, -1}, 1, 3, 3, {}},
                {"flux", "F.Cu", fixed, Q::B, -.1, {}, 1, 1, 1, {}},
                {"electric", "Air", fixed, Q::E, 1, {}, 1, 1, 1, {}}};
    for (int i : {4, 1, 3, 5, 0, 2}) {
        EmFieldKey key{"p" + std::to_string(i), "sweep", b.frequency_hz};
        double angle = i * 60.;
        b.poses.push_back({key, angle, {1, -.5}, angle, angle / 30., i - 1., {-2., 9.}});
        for (auto& p : b.planes) {
            EmFieldGrid g{key, {}};
            for (unsigned y = 0; y < p.height; ++y) {
                for (unsigned x = 0; x < p.width; ++x) {
                    Vec2 v = p.first_center_mm + Vec2{double(x), double(y)} * p.pitch_mm;
                    double r2 = dot(v, v);
                    double z = 1 + p.z_elevation_mm;
                    double value = (i + 1) * std::abs(2 * z * z - r2) / std::pow(r2 + z * z, 2.5);
                    if (p.quantity == Q::J) {
                        double dr = std::sqrt(r2) - 2.;
                        value = .001 * (i + 1) * std::exp(-dr * dr);
                        if (x == 6 && y == 5) value = 0;  // off-axis notch at (+2,+1)
                    }
                    if (p.quantity == Q::E) value = 0;
                    g.magnitudes.push_back(float(value));
                }
            }
            p.grids.push_back(std::move(g));
        }
    }
    return b;
}

bool empty_frame(const EmFieldFrame& frame) {
    return std::all_of(frame.rgba.begin(), frame.rgba.end(), [](auto x) { return !x; });
}

detail::JsonValue parse(const std::string& json) {
    detail::JsonValue value;
    std::string error;
    REQUIRE(detail::StrictJsonParser(json).parse(value, error));
    return value;
}

TEST_CASE("Field bundle is canonical across grid, pose and plane order", "[em-slices][em3d]") {
    auto b = fixture();
    auto files = encode_em_field_slices(b);
    auto decoded = decode_em_field_slices(files.json, files.float32_le);
    CHECK(decoded.solver_name == b.solver_name);
    CHECK(decoded.poses.front().key.pose_id == "p0");
    CHECK(decoded.planes.back().grids.back().magnitudes == b.planes[1].grids[3].magnitudes);
    CHECK(decoded.planes.back().z_elevation_mm == 1.25);
    std::reverse(b.poses.begin(), b.poses.end());
    std::reverse(b.planes.begin(), b.planes.end());
    for (auto& p : b.planes)
        std::reverse(p.grids.begin(), p.grids.end());
    CHECK(encode_em_field_slices(b).json == files.json);
    CHECK(encode_em_field_slices(b).float32_le == files.float32_le);
    CHECK(encode_em_field_slices(decoded).json == files.json);
    const auto frame = Viewer(b).render(rotor, 96, 80);
    CHECK(frame.rgba == Viewer(decoded).render(rotor, 96, 80).rgba);
    CHECK(Viewer(decoded).telemetry_json() == Viewer(b).telemetry_json());
    // Write a known binary32 sample at the start of the first sorted plane.
    decoded.planes[0].grids[0].magnitudes[0] = 1;
    CHECK(encode_em_field_slices(decoded).float32_le.substr(0, 4) == std::string("\0\0\x80\x3f", 4));
}

TEST_CASE("Paired inverse picking follows the asymmetric notch at every rotation", "[em-slices][em3d]") {
    Viewer v(fixture());
    REQUIRE(v.plane(fixed).id == "stator");
    REQUIRE(v.plane(rotor).id == "target");
    CHECK(v.plane_ids(fixed) == std::vector<std::string>{"flux", "stator", "air", "electric"});
    auto board = v.bundle().kicad_from_world({3, .5});
    CHECK(board.x == 93);
    CHECK(board.y == 29.5);
    auto world = v.bundle().world_from_kicad(board);
    CHECK(world.x == 3);
    CHECK(world.y == .5);
    constexpr double h = .8660254037844386;
    const Vec2 rotated[] = {{2, 1},   {1 - h, 2 * h + .5},   {-1 - h, 2 * h - .5},
                            {-2, -1}, {-1 + h, -2 * h - .5}, {1 + h, -2 * h + .5}};
    for (std::size_t i = 0; i < 6; ++i) {
        v.scrub(i * 60.);
        Vec2 center = rotated[i] + Vec2{1, -.5};
        v.set_view(center, 4);
        Vec2 picked = v.pixel_to_world({2, 2}, 5, 5);
        CHECK(v.pixel_to_world({3, 1}, 5, 5).y == center.y + .25);
        CHECK(v.pixel_to_world({3, 1}, 5, 5).x == center.x + .25);
        auto target = v.probe(rotor, picked);
        auto stator = v.probe(fixed, picked);
        REQUIRE(target);
        REQUIRE(stator);
        CHECK(std::abs(target->local_mm.x - 2) < 1e-12);
        CHECK(std::abs(target->local_mm.y - 1) < 1e-12);
        CHECK(target->magnitude == 0.f);
        CHECK(stator->local_mm.x == center.x);
        CHECK(stator->local_mm.y == center.y);
        REQUIRE(stator->magnitude);
        CHECK(*stator->magnitude > 0);
        auto notch = v.render(rotor, 1, 1);
        CHECK(notch.rgba == std::vector<std::uint8_t>{68, 1, 84, 255});
        CHECK(v.render(fixed, 1, 1).rgba[3] == 255);
        CHECK_FALSE(v.probe(rotor, {20, 20})->magnitude);
    }
    v.scrub(360);
    CHECK(v.sparkline().active_cursor_index == 0);
    CHECK(v.probe(rotor, {3, -.5})->magnitude > 0);
    v.scrub(-60);
    CHECK(v.sparkline().active_cursor_index == 5);
    v.step();
    CHECK(v.sparkline().scrubber == 0);
    v.step(false);
    CHECK(v.sparkline().scrubber == 300);
}

TEST_CASE("Each quantity has a fixed range across poses and Z selectors", "[em-slices][em3d]") {
    Viewer v(fixture());
    CHECK(v.scale(Q::Bz).high == 12);
    CHECK(v.scale(Q::Bz).unit == "uT");
    CHECK(v.scale(Q::J).unit == "A/mm^2");
    CHECK(v.scale(Q::J).high == double(.006f));
    CHECK(v.scale(Q::B).high != v.scale(Q::Bz).high);
    v.scrub(300);
    CHECK(v.render(fixed, 1, 1).rgba == std::vector<std::uint8_t>{253, 231, 37, 255});
    v.select_plane("air");
    auto air = v.render(fixed, 1, 1);
    CHECK(air.scale.high == 12);
    CHECK(air.rgba != std::vector<std::uint8_t>{253, 231, 37, 255});
    CHECK(v.plane(rotor).id == "target");
    v.set_scale(Q::J, EmFieldRamp::Turbo, true);
    v.scrub(0);
    v.set_view({3, .5}, 1);
    auto zero = v.render(rotor, 1, 1);
    CHECK(zero.rgba == std::vector<std::uint8_t>{48, 18, 59, 255});
    CHECK(zero.scale.low > 0);
    CHECK(zero.scale.high == double(.006f));
    CHECK_FALSE(v.scale(Q::Bz).log10);
    v.select_plane("electric");
    v.set_scale(Q::E, EmFieldRamp::Viridis, true);
    v.set_view({}, 2);
    CHECK(v.scale(Q::E).unit == "V/m");
    CHECK(v.render(fixed, 1, 1).rgba == std::vector<std::uint8_t>{68, 1, 84, 255});
    CHECK(v.render(fixed, 5, 5).rgba[3] == 0);
    v.set_scale(Q::E, EmFieldRamp::Turbo, false);
    CHECK(v.scale(Q::E).low == 0);
}

TEST_CASE("Missing partners, absent pairs and unsampled angles clear old pixels", "[em-slices][em3d]") {
    auto b = fixture();
    b.planes[1].grids.erase(b.planes[1].grids.begin() + 1);  // 60
    for (auto& p : b.planes)
        p.grids.pop_back();  // 120
    Viewer v(b);
    CHECK_FALSE(empty_frame(v.render(rotor, 9, 9)));
    v.step();
    CHECK(v.gap(rotor) == "Missing partner");
    CHECK(v.gap(fixed).empty());
    CHECK_FALSE(v.probe(rotor, {}));
    CHECK(empty_frame(v.render(rotor, 9, 9)));
    CHECK(v.svg().find("Gap - Missing partner") != std::string::npos);
    v.step();
    CHECK(v.gap(fixed) == "Missing pose");
    CHECK(v.gap(rotor) == "Missing pose");
    CHECK(empty_frame(v.render(fixed, 9, 9)));
    v.scrub(120.0000001);
    CHECK_FALSE(v.sparkline().active_cursor_index);
    CHECK(v.gap(rotor) == "Unsampled parameter");
    CHECK(empty_frame(v.render(rotor, 9, 9)));
    CHECK(v.svg().find("<circle") == std::string::npos);
    CHECK(parse(v.telemetry_json()).obj_val.at("pose").kind == detail::JsonValue::Kind::Null);
    v.step(false);
    CHECK(v.sparkline().scrubber == 120);
    v.scrub(359.9);
    v.step();
    CHECK(v.sparkline().scrubber == 0);
    CHECK(v.gap(rotor).empty());
}

TEST_CASE("A grid from another run with the same pose ID cannot fill a gap", "[em-slices][em3d]") {
    auto b = fixture();
    b.poses[1].key = {"p0", "second", b.frequency_hz};
    for (auto& p : b.planes)
        p.grids[1].key = b.poses[1].key;
    b.planes[1].grids.erase(b.planes[1].grids.begin() + 1);
    Viewer v(b);
    CHECK(v.gap(rotor).empty());
    v.scrub(60);
    CHECK(v.gap(rotor) == "Missing partner");
    CHECK(empty_frame(v.render(rotor, 8, 8)));
    CHECK(v.gap(fixed).empty());
}

TEST_CASE("Parameter, plot and playback use a single measured cursor", "[em-slices][em3d]") {
    Viewer v(fixture());
    const auto& s = v.sparkline();
    v.select_cursor(3);
    CHECK(s.scrubber == 180);
    CHECK(s.measured_or_fitted_curve[3] == 2);
    CHECK(s.budget_limit_band[3][1] == 9);
    v.scrub(60);
    REQUIRE(s.active_cursor_index == 1);
    CHECK(s.reference_curve[*s.active_cursor_index] == 2);
    v.play(true);
    v.tick();
    CHECK(s.scrubber == 120);
    v.play(false);
    v.tick();
    CHECK(s.scrubber == 120);
    v.play(true);
    v.set_reduce_motion(true);
    v.tick();
    v.play(true);
    v.tick();
    CHECK(s.scrubber == 120);
    v.step();
    CHECK(s.scrubber == 180);
    v.set_reduce_motion(false);
    v.set_scale(Q::J, EmFieldRamp::Turbo, true);
    auto telemetry = parse(v.telemetry_json());
    CHECK(telemetry.obj_val.at("active_cursor_index").int_val == 3);
    CHECK(telemetry.obj_val.at("moving").obj_val.at("log10").bool_val);
    CHECK(telemetry.obj_val.at("pose").obj_val.at("pose_id").str_val == "p3");
    auto svg = v.svg();
    CHECK(svg == v.svg());
    for (auto token : {"Dipole &amp; loop &lt;test&gt;", "13560000 Hz", "Z 1.25 mm", "[selected] target",
                       "uT", "A/mm^2", "<circle", "<polygon", "<polyline", "log10", "linear", "</svg>"}) {
        CAPTURE(token);
        CHECK(svg.find(token) != std::string::npos);
    }
    CHECK(svg.find("NaN") == std::string::npos);
    auto b = fixture();
    b.axis = EmFieldAxis::PhaseDeg;
    for (auto& p : b.poses)
        p.parameter /= 2;
    Viewer phase(b);
    phase.scrub(390);
    CHECK(phase.sparkline().active_cursor_index == 1);
    b.axis = EmFieldAxis::FrequencyHz;
    for (auto& p : b.poses)
        p.parameter += b.frequency_hz;
    Viewer sweep(b);
    CHECK(sweep.gap(rotor).empty());
    sweep.select_cursor(1);
    CHECK(sweep.sparkline().scrubber == b.frequency_hz + 30);
    CHECK(sweep.gap(rotor) == "No solve at this frequency");
    CHECK(empty_frame(sweep.render(fixed, 2, 2)));
    b.axis = EmFieldAxis::OffsetMm;
    Viewer linear(b);
    linear.scrub(-1);
    CHECK_FALSE(linear.sparkline().active_cursor_index);
    CHECK(linear.svg().find("<circle") == std::string::npos);
}

TEST_CASE("Reject incompatible field provenance and invalid geometry before rendering", "[em-slices][em3d]") {
    auto b = fixture();
    auto& pose = b.poses[0];
    auto& plane = b.planes[0];
    auto& grid = plane.grids[0];
    SECTION("mixed field frequency") {
        grid.key.frequency_hz += .001;
    }
    SECTION("mixed pose frequency") {
        pose.key.frequency_hz *= 2;
    }
    SECTION("wrong run") {
        grid.key.run_id = "other";
    }
    SECTION("wrong pose") {
        grid.key.pose_id = "missing";
    }
    SECTION("duplicate grid") {
        plane.grids.push_back(grid);
    }
    SECTION("duplicate pose") {
        b.poses.push_back(pose);
    }
    SECTION("duplicate plane") {
        b.planes.push_back(plane);
    }
    SECTION("ambiguous 360") {
        pose.pose_angle_deg = pose.parameter = 360;
    }
    SECTION("wrong angular label") {
        pose.parameter = 5;
    }
    SECTION("no datum transform") {
        b.coordinate_handedness = "left_handed";
    }
    SECTION("empty solver") {
        b.solver_name.clear();
    }
    SECTION("invalid board hash") {
        b.board_sha256[4] = 'z';
    }
    SECTION("missing plane") {
        b.planes.erase(b.planes.begin() + 1);
    }
    SECTION("invalid limit") {
        pose.budget_limit_band = {3, 1};
    }
    SECTION("invalid pitch") {
        plane.pitch_mm = 0;
    }
    SECTION("dimension mismatch") {
        plane.width++;
    }
    SECTION("nonfinite magnitude") {
        grid.magnitudes[0] = std::numeric_limits<float>::quiet_NaN();
    }
    SECTION("signed magnitude") {
        grid.magnitudes[0] = -1;
    }
    SECTION("bad axis") {
        b.axis = EmFieldAxis::FrequencyHz;
    }
    CHECK_THROWS_AS(encode_em_field_slices(b), std::invalid_argument);
    CHECK_THROWS_AS(Viewer{b}, std::invalid_argument);
}

TEST_CASE("Reject damaged manifest and binary before interpreting samples", "[em-slices][em3d]") {
    auto files = encode_em_field_slices(fixture());
    auto& j = files.json;
    auto& bytes = files.float32_le;
    auto replace = [&](const std::string& from, const std::string& to) {
        auto pos = j.find(from);
        REQUIRE(pos != std::string::npos);
        j.replace(pos, from.size(), to);
    };
    SECTION("bit flipped") {
        bytes[0] ^= 1;
    }
    SECTION("truncated") {
        bytes.pop_back();
    }
    SECTION("extra byte even with recomputed hash") {
        auto old = input_sha256(bytes);
        bytes += 'x';
        replace(old, input_sha256(bytes));
    }
    SECTION("unknown version") {
        replace("\"version\":1", "\"version\":2");
    }
    SECTION("duplicate JSON key") {
        replace("\"version\":1", "\"version\":1,\"version\":1");
    }
    SECTION("missing solver") {
        replace("solver_name", "name");
    }
    SECTION("wrong unit") {
        replace("A/mm^2", "uT");
    }
    SECTION("unsupported quantity") {
        replace("|Bz|", "Bx");
    }
    SECTION("mismatched width") {
        replace("\"width\":25", "\"width\":24");
    }
    SECTION("wrong row stride") {
        replace("\"row_bytes\":100", "\"row_bytes\":20");
    }
    SECTION("invalid extent") {
        replace("\"width\":25", "\"width\":4294967296");
    }
    SECTION("wrong offset") {
        replace("\"offset_bytes\":0", "\"offset_bytes\":4");
    }
    SECTION("malformed datum") {
        replace("[90,30]", "[90]");
    }
    SECTION("nonfinite sample with recomputed hash") {
        auto old = input_sha256(bytes);
        bytes.replace(0, 4, "\x00\x00\xc0\x7f", 4);
        replace(old, input_sha256(bytes));
    }
    CHECK_THROWS_AS(decode_em_field_slices(j, bytes), std::invalid_argument);
}

TEST_CASE("Bad controls preserve viewer state and singleton sweeps remain finite", "[em-slices][em3d]") {
    auto b = fixture();
    b.poses.resize(1);
    for (auto& p : b.planes)
        p.grids.resize(1);
    b.poses[0].reference = b.poses[0].measured_or_fitted = 0;
    b.poses[0].budget_limit_band = {0, 0};
    Viewer v(b);
    auto before = v.telemetry_json();
    CHECK_THROWS_AS(v.select_cursor(1), std::invalid_argument);
    CHECK_THROWS_AS(v.select_plane("unknown"), std::invalid_argument);
    CHECK_THROWS_AS(v.scrub(std::numeric_limits<double>::infinity()), std::invalid_argument);
    CHECK_THROWS_AS(v.set_view({}, 0), std::invalid_argument);
    CHECK_THROWS_AS(v.render(fixed, 0, 32), std::invalid_argument);
    CHECK_THROWS_AS(v.render(fixed, UINT32_MAX, UINT32_MAX), std::invalid_argument);
    v.step();
    CHECK(v.telemetry_json() == before);
    CHECK(v.svg().find("nan") == std::string::npos);
    b.poses[0].budget_limit_band = {-1e308, 1e308};
    CHECK(Viewer(b).svg().find("nan") == std::string::npos);
}

// Match the two files in test_em3d_field_dump.py, down to the digest.
// This test runs even on machines without the optional VTK reader.
std::string phasors(bool tet, int flags = 1) {
    std::string bytes = R"({"board_sha256":")" + input_sha256("board") +
        R"(","cells":1,"domains":[[{"cell":0,"vertices":[[0,0,0],[1,0,0],[0,1,0]]}]],)" +
        R"("frequency_hz":13560000,"has_j":)" + (tet ? "false" : "true") +
        R"(,"pose_id":"p0","run_id":"sweep"})" + "\n";
    bytes += char(tet ? 4 : 2);
    bytes += char(tet ? 4 : 8);
    bytes += char(flags);
    auto put = [&](double x) {
        auto bits = std::bit_cast<std::uint64_t>(x);
        for (int shift = 0; shift < 64; shift += 8) bytes += char((bits >> shift) & 255);
    };
    for (double x : {2., 3., 0., .25, .01}) put(x);
    if (tet) {
        for (int v : {0, 0, 0, 2, 0, 0, 0, 3, 0, 0, 0, 4}) put(v);
    } else {
        for (int v : {0, 0, 0, 2, 3, 4}) put(v);
    }
    for (int i = 0; i < (tet ? 4 : 8); ++i) {
        for (int v : {3, 4, 0, 0, 0, 0, 0, 0, 6, 8, 9, 0}) put(v);
        if (!tet) {
            for (int k = 0; k < 3; ++k) {
                put(3 * i + k);
                put(0);
            }
        }
    }
    return bytes;
}

std::string with_header(const std::string& bytes) {
    return "kr.em3d.phasors.1\n" + input_sha256(bytes) + "\n" + bytes;
}

TEST_CASE("Slice recipes replay saved Palace and FDTD phasors at the selected solve", "[em-slices][calc]") {
    auto b = fixture();
    constexpr EmDimensions watts{1, 2, -3, 0};
    b.recipes = {{"IntegrateSurface(0,Poynting)", watts}, {"IntegrateSurface(0,SurfaceLoss)", watts},
                 {"J", {0, -2, 0, 1}}};
    auto files = encode_em_field_slices(b);
    Viewer viewer(decode_em_field_slices(files.json, files.float32_le));
    CHECK(encode_em_field_slices(viewer.bundle()).json == files.json);
    for (bool tet : {false, true}) {
        auto bytes = phasors(tet);
        CHECK(input_sha256(bytes) == (tet ? "3ca2a790e543945723e75338c01e24b71ef661c9aec5f279d5a418014ae74b78"
                                         : "6fe150cd764b12d46608328c3c90877ed845df977bf18586b72240fdc64d1668"));
        auto dump = decode_em_field_dump(with_header(bytes));
        const std::array ids{3U};
        auto data = viewer.dataset(dump, ids, field::Part::imaginary);
        CHECK(data.has_j == !tet);
        CHECK(data.samples.at(0).E[0] == 4);
        CHECK(data.samples.at(0).H[1] == 8);
        CHECK(data.samples.at(0).weight == (tet ? 4 : 24));
        auto flux = viewer.evaluate_recipe(0, dump);
        CHECK(std::abs(flux.value[0] - 75.) < 1e-12);
        CHECK(viewer.evaluate_recipe(0, dump).value == flux.value);
        // H has a normal component of 9. Only its tangential part heats the sheet.
        CHECK(std::abs(viewer.evaluate_recipe(1, dump).value[0] - 37.5) < 1e-12);
        if (tet) {
            CHECK_THROWS_AS(viewer.evaluate_recipe(2, dump), std::invalid_argument);
        } else {
            CHECK(viewer.evaluate_recipe(2, dump, 0, {.25, .5, .75}).value[0] == EmPhasor{12.75});
        }
        for (int flags : {0, 3}) {
            auto bad = decode_em_field_dump(with_header(phasors(tet, flags)));
            CHECK_THROWS_AS(viewer.evaluate_recipe(0, bad), std::invalid_argument);
        }
        CHECK_THROWS_AS(viewer.evaluate_recipe(3, dump), std::invalid_argument);
        viewer.scrub(1);
        CHECK_THROWS_AS(viewer.evaluate_recipe(0, dump), std::invalid_argument);
        viewer.step();
        CHECK_THROWS_AS(viewer.evaluate_recipe(0, dump), std::invalid_argument);
        viewer.select_cursor(0);
        auto bad = dump;
        bad.key.run_id = "other";
        CHECK_THROWS_AS(viewer.dataset(bad, ids, field::Part::real), std::invalid_argument);
        CHECK_THROWS_AS(viewer.evaluate_recipe(0, bad), std::invalid_argument);
        bad = dump;
        bad.record.hz += 1;
        CHECK_THROWS_AS(viewer.evaluate_recipe(0, bad), std::invalid_argument);
        bad = dump;
        bad.board_sha256 = input_sha256("other");
        CHECK_THROWS_AS(viewer.evaluate_recipe(0, bad), std::invalid_argument);
    }
    for (auto patch : {"1.5", "2147483648", "1,0"}) {
        auto json = files.json;
        json.replace(json.find("\"si\":[") + 6, 1, patch);
        CHECK_THROWS_AS(decode_em_field_slices(json, files.float32_le), std::invalid_argument);
    }
    b.recipes[0].expression = "E+H";
    CHECK_THROWS_AS(encode_em_field_slices(b), std::invalid_argument);
}

TEST_CASE("A bad dump cannot change calibration, cells or domains", "[em-slices][calc]") {
    auto bytes = phasors(false);
    CHECK_THROWS_AS(decode_em_field_dump("bad"), std::invalid_argument);
    CHECK_THROWS_AS(decode_em_field_dump(with_header(bytes) + "!"), std::invalid_argument);
    bytes.pop_back();
    CHECK_THROWS_AS(decode_em_field_dump(with_header(bytes)), std::invalid_argument);
    CHECK_THROWS_AS(decode_em_field_dump(with_header(phasors(true, 5))), std::invalid_argument);
    for (auto key : {"\"cell\":0", "\"cells\":1"}) {
        bytes = phasors(true);
        bytes[bytes.find(key) + std::string_view(key).size() - 1] = '2';
        CHECK_THROWS_AS(decode_em_field_dump(with_header(bytes)), std::invalid_argument);
    }
}
}  // namespace
