// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/em3d_volumetric_anim.hpp"
#include "kr/fdtd_port.hpp"
#include "kr/input_sha256.hpp"
#include "strict_json.hpp"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <fstream>
#include <limits>

namespace {
using namespace kr;
namespace fs = std::filesystem;
using Catch::Approx;
constexpr auto nan_value = std::numeric_limits<double>::quiet_NaN();
constexpr auto infinity = std::numeric_limits<double>::infinity();
constexpr double hz = 2.4e9;

studio::Board pcb() {
    static const auto baked = studio::bake(read_kicad_pcb(R"((kicad_pcb (version 20260206)
      (generator "pcbnew") (generator_version "10.0")
      (general (thickness 3))
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user) (37 "F.SilkS" user))
      (net "RF") (net "GND")
      (gr_rect (start 0 0) (end 60 36) (layer "Edge.Cuts"))
      (gr_line (start 5 6) (end 24 6) (stroke (width 0.6) (type default)) (layer "F.SilkS"))
      (footprint "BLE:IC" (layer "F.Cu") (at 12 18) (property "Reference" "U1")
        (pad "1" smd rect (at 4.5 1.5) (size 3 3) (layers "F.Cu" "F.Mask") (net "RF"))
        (pad "2" smd rect (at 4.5 1.5) (size 3 3) (layers "B.Cu" "B.Mask") (net "GND")))
      (segment (start 16.5 19.5) (end 43.5 19.5) (width 3) (layer "F.Cu") (net "RF"))
      (segment (start 43.5 19.5) (end 43.5 7.5) (width 3) (layer "F.Cu") (net "RF"))
      (zone (net "GND") (layer "B.Cu")
        (polygon (pts (xy 0 0) (xy 27 0) (xy 27 36) (xy 0 36)))
        (filled_polygon (layer "B.Cu") (pts (xy 0 0) (xy 27 0) (xy 27 36) (xy 0 36))))))",
                                                          UnknownBoardToken::Preserve),
                                           {.max_dimension = 384, .font = {}});
    return baked;
}

FieldMesh ble() {
    FieldMesh m;
    m.pass = true;
    m.conductors = {"U1.1 RF", "U1.2 GND"};
    m.bodies.push_back({"U1", "package", {6000, 12000, 15000, 24000}, -3000, 0, 3});
    m.layers.push_back({"core", "FR4", 0, 3000, 4, 0.015});
    m.outlines.push_back({{0, 0}, {60000, 0}, {60000, 36000}, {0, 36000}});
    for (int i = -3; i <= 23; ++i) m.x.push_back(i * 3000.);
    for (int i = -3; i <= 15; ++i) m.y.push_back(i * 3000.);
    for (int i = -6; i <= 4; ++i) m.z.push_back(i * 3000.);
    // The feed pad and the bent antenna occupy the same cells as the artwork.
    for (unsigned x = 8; x <= 17; ++x) m.copper.push_back({x, 9, 6, 0, false});
    for (unsigned y = 5; y < 9; ++y) m.copper.push_back({17, y, 6, 0, false});
    for (unsigned x = 3; x < 12; ++x)
        for (unsigned y = 3; y < 15; ++y) m.copper.push_back({x, y, 7, 1, false});
    return m;
}

EmVolumeView view() {
    EmVolumeView v;
    v.width = 320;
    v.height = 180;
    v.eye_um = {54000, 87000, -76000};
    v.target_um = {30000, 18000, -3000};
    v.stride = {2, 2, 2};
    v.arrow_length_um = 5400;
    return v;
}

Em3dVolumetricAnimator pulse(const FieldMesh &m, FdtdPort port, unsigned workers,
                             const std::vector<unsigned> &steps, double dt) {
    Em3dVolumetricAnimator anim(m, pcb(), hz, "BLE");
    FdtdRequest r;
    r.workers = workers;
    r.steps = r.step_limit = steps.back() + 1;
    r.dt = dt;
    if (m.y.size() == 2) r.magnetic_symmetry = {true, true, false};
    FdtdResult first;
    r.observe = [&](const auto &sample) {
        if (first.steps && first.steps + 1 == sample.steps) anim.capture(m, first, sample);
        if (std::binary_search(steps.begin(), steps.end(), sample.steps)) first = sample;
    };
    auto result = solve_fdtd_port(m, r, port);
    REQUIRE(result.peak_j > 0);
    REQUIRE(anim.size() == steps.size());
    return anim;
}

Em3dVolumetricAnimator radio(unsigned workers) {
    FdtdPort feed{
        {0, 6}, {1, 7}, FdtdDirection::positive_x, 9, {9, 10}, 50, {}, {1.4e9, 3.4e9, FdtdLoss::conductivity},
        {hz}};
    return pulse(ble(), feed, workers, {6, 160, 200, 230, 250, 260, 270, 285, 300, 340, 600, 1456}, 5e-12);
}

TEST_CASE("The BLE port drives the board and the field changes with time", "[em-volume]") {
    auto a = radio(1);
    auto v = view();
    CHECK(a.snapshot().t_ns == Approx(.03));
    a.seek(5);
    auto frame = a.render(v);
    CHECK(frame.legend.find("Relative dB (ref = ") != std::string::npos);
    CHECK(frame.legend.find("V/m") != std::string::npos);
    CHECK(frame.volume_pixels > 1000);
    CHECK(frame.arrow_pixels > 30);
    CHECK(frame.rgba.size() == 4 * v.width * v.height);
    REQUIRE(!frame.arrows.empty());
    a.seek(6);
    auto later = a.render(v);
    CHECK((later.rgba != frame.rgba));
    REQUIRE(!later.arrows.empty());
    CHECK(later.arrows.front().direction != frame.arrows.front().direction);
    // Follow the outgoing power along the trace until the pulse reaches the bend.
    int previous = 8;
    for (unsigned i : {5, 6, 7}) {
        a.seek(i);
        int position = -1;
        double peak = 0;
        for (int x = 9; x <= 17; ++x) {
            const auto &sample = a.snapshot().samples[x + 26 * (9 + 18 * 6)];
            auto flux = sample.vector(EmVolumeField::S);
            if (flux[0] > peak) {
                peak = flux[0];
                position = x;
            }
        }
        REQUIRE(position > previous);
        previous = position;
    }
    a.seek(a.size() - 1);
    CHECK(a.snapshot().t_ns == Approx(7.28));
    CHECK(a.peaks_si()[0] > 0);
    a.seek(5);
    v.low_db = -25;
    CHECK(a.render(v).volume_pixels < frame.volume_pixels);
    v.low_db = -55;
    v.map = EmVolumeMap::Viridis;
    CHECK((a.render(v).rgba != frame.rgba));
    v.field = EmVolumeField::H;
    CHECK(a.render(v).legend.find("A/m") != std::string::npos);
    v.map = EmVolumeMap::CyanAmber;
    v.field = EmVolumeField::S;
    CHECK(a.render(v).legend.find("W/m^2") != std::string::npos);
    v.arrows = false;
    CHECK(a.render(v).arrow_pixels == 0);
    v.opacity_per_mm = 0;
    CHECK(a.render(v).volume_pixels == 0);
}

TEST_CASE("The TEM wave travels away from the 2.4 GHz feed at the vacuum wave speed", "[em-volume]") {
    // A long guide keeps the return wave out of the observation interval.
    FieldMesh m;
    m.pass = true;
    m.conductors = {"RF", "GND"};
    m.y = m.z = {0, 6000};
    for (unsigned i = 0; i <= 400; ++i) m.x.push_back(i * 6000.);
    for (unsigned i = 0; i < 400; ++i)
        for (unsigned z : {0, 1}) m.copper.push_back({i, 0, z, z, false});
    FdtdPort p{
        {0, 0}, {1, 1}, FdtdDirection::positive_x, 0, {0, 1}, 50, {}, {1.4e9, 3.4e9, FdtdLoss::conductivity},
        {hz}};
    auto a = pulse(m, p, 1, {3, 65, 100, 150, 225, 300, 400, 500, 600, 728}, 1e-11);
    auto v = view();
    v.field = EmVolumeField::S;
    v.stride = {1, 1, 1};
    v.arrow_floor_db = -55;
    int last = -1;
    double previous = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        a.seek(i);
        const auto &s = a.snapshot();
        // Locate the leading edge at a fixed fraction of the local peak.
        double peak = a.peaks_si()[2];
        REQUIRE(peak > 0);
        int front = -1;
        for (std::size_t x = 0; x < s.samples.size(); ++x)
            if (s.samples[x].vector(v.field)[0] > peak * 0.01) front = int(x);
        CAPTURE(i, front, last);
        REQUIRE(front > last);
        if (i >= 4) {
            CHECK((front - last) * 6.0 == Approx(299.792458 * (s.t_ns - previous)).margin(24));
            auto arrows = a.render(v).arrows;
            REQUIRE(!arrows.empty());
            auto strongest = std::max_element(arrows.begin(), arrows.end(),
                                              [](auto &l, auto &r) { return l.opacity < r.opacity; });
            CHECK(strongest->direction == EmVector{1, 0, 0});
        }
        last = front;
        previous = s.t_ns;
    }
}

FieldMesh small() {
    FieldMesh m;
    m.pass = true;
    m.x = {20000, 30000, 35000};
    m.y = {15000, 21000};
    m.z = {-8000, -4000};
    return m;
}
EmVolumeSnapshot wave(double t = 0) {
    return {t, {2, 1, 1}, {{{3, 4, 0}, {0, 0, 2}}, {{0, 0, 0}, {0, 0, 0}}}};
}

TEST_CASE("The field at the cell centre uses adjacent edges, faces and half steps", "[em-volume]") {
    auto m = small();
    Em3dVolumetricAnimator a(m, pcb(), hz, "BLE");
    FdtdResult first, next;
    first.steps = 1;
    next.steps = 2;
    first.dt = next.dt = 0.031e-9;
    for (int n = 0; n < 12; ++n) {
        double p = n;
        first.fields.push_back({p, p, p, p, p, p});
        next.fields.push_back({99, 99, 99, p + 2, p + 2, p + 2});
    }
    a.capture(m, first, next);
    CHECK(a.snapshot().t_ns == Approx(0.031));
    const auto &cells = a.snapshot().samples;
    REQUIRE(cells.size() == 2);
    CHECK(cells[0].e == EmVector{4.5, 3.5, 2});
    CHECK(cells[0].h == EmVector{1.5, 2.5, 4});
    CHECK(cells[1].e == EmVector{5.5, 4.5, 3});
    CHECK(cells[1].h == EmVector{2.5, 3.5, 5});
}

TEST_CASE("The timeline selects only recorded samples", "[em-volume]") {
    Em3dVolumetricAnimator a(small(), pcb(), hz, "BLE");
    for (double t : {0.031, 0.07, 0.95, 1.2, 7.282}) a.append(wave(t));
    a.scrub(.94);
    CHECK(a.snapshot().t_ns == .07);
    a.scrub(.95);
    CHECK(a.snapshot().t_ns == .95);
    a.scrub(-1);
    CHECK(a.snapshot().t_ns == .031);
    a.set_rate(.25);
    a.play(true);
    for (int i = 0; i < 3; ++i) a.tick();
    CHECK(a.snapshot().t_ns == .031);
    a.tick();
    CHECK(a.snapshot().t_ns == .07);
    a.set_rate(.5);
    a.tick();
    a.tick();
    CHECK(a.snapshot().t_ns == .95);
    a.play(false);
    a.tick();
    CHECK(a.snapshot().t_ns == .95);
    a.set_rate(2);
    a.play(true);
    a.tick();
    CHECK(a.snapshot().t_ns == 7.282);
    CHECK_FALSE(a.playing());
    a.set_rate(4);
    a.set_loop(true);
    a.play(true);
    a.tick();
    CHECK(a.snapshot().t_ns == 1.2);
    a.set_reduce_motion(true);
    a.play(true);
    a.tick();
    CHECK_FALSE(a.playing());
    a.seek(0);
    a.set_reduce_motion(false);
    a.set_rate(1);
    a.play(true);
    a.tick();
    CHECK(a.snapshot().t_ns == .07);
    CHECK_THROWS_AS(a.seek(5), std::invalid_argument);
    CHECK_THROWS_AS(a.scrub(nan_value), std::invalid_argument);
    CHECK_THROWS_AS(a.set_rate(3), std::invalid_argument);
}

TEST_CASE("The SI scale uses field amplitudes and power density", "[em-volume]") {
    Em3dVolumetricAnimator a(small(), pcb(), hz, "BLE");
    a.append(wave());
    auto v = view();
    CHECK(a.peaks_si() == EmVector{5, 2, 10});
    CHECK(a.level_db(0, v) == -55);
    CHECK(a.level_db(.0001, v) == -55);
    CHECK(a.level_db(.5, v) == Approx(-20));
    CHECK(a.level_db(8, v) == 0);
    v.reference_si = 1;
    v.low_db = -30;
    v.high_db = 6;
    CHECK(a.level_db(8, v) == 6);
    CHECK(a.level_db(.0001, v) == -30);
    v.field = EmVolumeField::H;
    CHECK(a.level_db(.1, v) == Approx(-20));
    v.field = EmVolumeField::S;
    CHECK(a.level_db(.1, v) == Approx(-10));
    auto frame = a.render(v);
    REQUIRE(frame.arrows.size() == 1);
    CHECK(frame.arrows.front().base_um == EmVector{25000, 18000, -6000});
    CHECK(frame.arrows.front().direction == EmVector{.8, -.6, 0});
    CHECK(frame.legend == "S Relative dB (ref = 1 W/m^2)");
    v.arrow_floor_db = 7;
    CHECK(a.render(v).arrows.empty());
}

TEST_CASE("The board hides voxels and arrows on the other side", "[em-volume]") {
    auto m = small();
    m.z = {4000, 8000};
    Em3dVolumetricAnimator a(m, pcb(), hz, "BLE");
    a.append(wave());
    auto v = view();
    v.width = 321;
    v.height = 181;
    v.eye_um = {30000, 18000, -80000};
    v.target_um = {30000, 18000, 0};
    auto front = a.render(v);
    CHECK(front.volume_pixels == 0);
    CHECK(front.arrow_pixels == 0);
    v.eye_um[2] = 80000;
    auto back = a.render(v);
    CHECK(back.volume_pixels > 0);
    CHECK(back.arrow_pixels > 0);
}

TEST_CASE("Invalid field data and controls cannot produce a frame", "[em-volume]") {
    auto m = small();
    auto v = view();
    CHECK_THROWS_AS(Em3dVolumetricAnimator(m, pcb(), 0, "BLE"), std::invalid_argument);
    CHECK_THROWS_AS(Em3dVolumetricAnimator(m, pcb(), hz, "bad\"name"), std::invalid_argument);
    CHECK_THROWS_AS(Em3dVolumetricAnimator(m, {}, hz, "BLE"), std::invalid_argument);
    Em3dVolumetricAnimator a(m, pcb(), hz, "BLE");
    CHECK_THROWS_AS(a.render(v), std::invalid_argument);
    auto s = wave();
    s.samples[0] = {};
    a.append(s);
    CHECK_THROWS_AS(a.render(v), std::invalid_argument);
    a.append(wave(2));
    CHECK_THROWS_AS(a.append(wave(1)), std::invalid_argument);
    CHECK_THROWS_AS(a.append(wave(2)), std::invalid_argument);
    CHECK_THROWS_AS(a.append(wave(infinity)), std::invalid_argument);
    s = wave(3);
    s.cells = {1, 2, 1};
    CHECK_THROWS_AS(a.append(s), std::invalid_argument);
    s = wave(3);
    s.samples.pop_back();
    CHECK_THROWS_AS(a.append(s), std::invalid_argument);
    for (double bad : {nan_value, infinity}) {
        s = wave(3);
        s.samples[0].h[2] = bad;
        CHECK_THROWS_AS(a.append(s), std::invalid_argument);
        s = wave(3);
        s.samples[0].e[1] = bad;
        CHECK_THROWS_AS(a.append(s), std::invalid_argument);
    }
    s = wave(3);
    s.samples[0].e[1] = 1e308;
    CHECK_THROWS_AS(a.append(s), std::invalid_argument);
    FdtdResult first, next;
    first.dt = next.dt = 1e-9;
    first.steps = 3;
    next.steps = 5;
    CHECK_THROWS_AS(a.capture(m, first, next), std::invalid_argument);
    next.steps = 4;
    CHECK_THROWS_AS(a.capture(m, first, next), std::invalid_argument);
    first.fields.resize(12);
    next.fields.resize(12);
    next.fields.back()[5] = nan_value;
    CHECK_THROWS_AS(a.capture(m, first, next), std::invalid_argument);
    m.x[0] = m.x[1];
    CHECK_THROWS_AS(a.capture(m, first, next), std::invalid_argument);
    CHECK_THROWS_AS(Em3dVolumetricAnimator(m, pcb(), hz, "BLE"), std::invalid_argument);
    CHECK(a.size() == 2);
    CHECK_THROWS_AS(a.render(v, 0), std::invalid_argument);
    CHECK_THROWS_AS(a.level_db(-1, v), std::invalid_argument);
    v.low_db = 0;
    CHECK_THROWS_AS(a.render(v), std::invalid_argument);
    v.low_db = 1;
    CHECK_THROWS_AS(a.render(v), std::invalid_argument);
    v.low_db = -55;
    v.reference_si = 0;
    CHECK_THROWS_AS(a.render(v), std::invalid_argument);
    v = view();
    v.stride[1] = 0;
    CHECK_THROWS_AS(a.render(v), std::invalid_argument);
    v = view();
    v.eye_um = v.target_um;
    CHECK_THROWS_AS(a.render(v), std::invalid_argument);
}

std::string read(const fs::path &file) {
    std::ifstream in(file, std::ios::binary);
    REQUIRE(in.good());
    return {std::istreambuf_iterator<char>(in), {}};
}
unsigned big(std::string_view s) {
    REQUIRE(s.size() >= 4);
    unsigned v = 0;
    for (unsigned char c : s.substr(0, 4)) v = v * 256 + c;
    return v;
}

std::vector<std::string> parse_png(std::string_view bytes, unsigned frames) {
    REQUIRE(bytes.starts_with("\x89PNG\r\n\x1a\n"));
    bytes.remove_prefix(8);
    unsigned seq = 0;
    std::vector<std::string> streams;
    bool animated = false;
    while (!bytes.empty()) {
        auto size = big(bytes);
        REQUIRE(bytes.size() >= size + 12ull);
        auto tag = bytes.substr(4, 4), data = bytes.substr(8, size);
        unsigned crc = 0xffffffff;
        for (unsigned char ch : bytes.substr(4, 4 + size)) {
            crc ^= ch;
            for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0u);
        }
        REQUIRE(big(bytes.substr(8 + size)) == ~crc);
        bytes.remove_prefix(12 + size);
        if (tag == "IHDR") {
            REQUIRE(big(data) == 320);
            REQUIRE(big(data.substr(4)) == 180);
            CHECK(data.substr(8) == std::string_view("\x08\x06\0\0\0", 5));
        } else if (tag == "acTL") {
            REQUIRE(big(data) == frames);
            animated = true;
        } else if (tag == "fcTL") {
            REQUIRE(big(data) == seq);
            ++seq;
            REQUIRE(data.size() == 26);
            CHECK(data.substr(20) == std::string_view("\0\1\0\x1e\0\0", 6));
        } else if (tag == "IDAT") {
            REQUIRE(streams.empty());
            streams.emplace_back(data);
        } else if (tag == "fdAT") {
            REQUIRE(big(data) == seq);
            ++seq;
            streams.emplace_back(data.substr(4));
        } else {
            REQUIRE(tag == "IEND");
            REQUIRE(bytes.empty());
            REQUIRE(animated == (frames > 1));
            REQUIRE(streams.size() == frames);
            REQUIRE(seq == (animated ? frames * 2 - 1 : 0));
            return streams;
        }
    }
    FAIL("Missing PNG end marker");
    return {};
}

void check_pixels(std::string_view stream, const EmVolumeFrame &frame) {
    REQUIRE(stream.starts_with("\x78\x01"));
    stream.remove_prefix(2);
    std::string rows;
    for (;;) {
        REQUIRE(stream.size() >= 5);
        bool last = stream[0] == 1;
        auto word = [&](int i) { return (stream[i] & 255) + 256 * (stream[i + 1] & 255); };
        unsigned n = word(1);
        REQUIRE(n + word(3) == 65535);
        REQUIRE(stream.size() >= 5 + n);
        rows.append(stream.substr(5, n));
        stream.remove_prefix(5 + n);
        if (last) break;
    }
    unsigned a = 1, b = 0;
    for (unsigned char c : rows) {
        a = (a + c) % 65521;
        b = (b + a) % 65521;
    }
    REQUIRE(stream.size() == 4);
    CHECK(big(stream) == a + 65536 * b);
    REQUIRE(rows.size() == 180 * (1 + 320 * 4));
    std::vector<std::uint8_t> decoded;
    for (std::size_t i = 0; i < rows.size(); i += 1281) {
        REQUIRE(rows[i] == 0);
        decoded.insert(decoded.end(), rows.data() + i + 1, rows.data() + i + 1281);
    }
    REQUIRE((decoded == frame.rgba));
}

TEST_CASE("Three runs and four workers give identical images and manifests", "[em-volume]") {
    auto dir = fs::temp_directory_path() /
               ("em-volume-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    REQUIRE(fs::create_directory(dir));
    auto v = view();
    auto baseline = radio(1);
    baseline.seek(5);
    auto first = dir / "first";
    baseline.export_animation(first, v);
    CHECK(baseline.snapshot().t_ns == Approx(1.30));
    CHECK_THROWS_AS(baseline.export_animation(first, v), std::invalid_argument);
    CHECK_THROWS_AS(baseline.export_animation(dir / "zero", v, 1, 0), std::invalid_argument);
    auto manifest = read(first / "manifest.json");
    auto apng = read(first / "animation.png");
    auto streams = parse_png(apng, unsigned(baseline.size()));
    detail::JsonValue parsed;
    std::string error;
    REQUIRE(detail::StrictJsonParser(manifest).parse(parsed, error));
    auto &obj = parsed.obj_val;
    CHECK(obj.at("excitation_hz").num_val == hz);
    CHECK(obj.at("camera").obj_val.at("fov_y_deg").num_val == v.fov_y_deg);
    auto &entries = obj.at("frames").arr_val;
    REQUIRE(entries.size() == baseline.size());
    for (std::size_t i = 0; i < entries.size(); ++i) {
        baseline.seek(i);
        auto &e = entries[i].obj_val;
        auto png = read(first / e.at("file").str_val);
        CHECK(input_sha256(png) == e.at("sha256").str_val);
        CHECK(e.at("t_ns").num_val == baseline.snapshot().t_ns);
        CHECK(e.at("peak_e_v_m").num_val == baseline.peaks_si()[0]);
        CHECK(e.at("peak_h_a_m").num_val == baseline.peaks_si()[1]);
        CHECK(e.at("peak_s_w_m2").num_val == baseline.peaks_si()[2]);
        REQUIRE((parse_png(png, 1).at(0) == streams[i]));
        check_pixels(streams[i], baseline.render(v));
    }
    for (unsigned run = 1; run <= 3; ++run) {
        unsigned workers = run == 3 ? 4 : 1;
        auto trial = radio(workers);
        auto dest = dir / std::to_string(run);
        trial.export_animation(dest, v, workers);
        CHECK((read(dest / "manifest.json") == manifest));
        CHECK((read(dest / "animation.png") == apng));
        for (std::size_t i = 0; i < entries.size(); ++i) {
            trial.seek(i);
            baseline.seek(i);
            CHECK((trial.render(v, workers).rgba == baseline.render(v).rgba));
            auto name = entries[i].obj_val.at("file").str_val;
            CHECK((read(dest / name) == read(first / name)));
        }
    }
    fs::remove_all(dir);
}
} // namespace
