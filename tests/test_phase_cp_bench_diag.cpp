// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_bench_multimodal_diag.hpp"
#include "kr/ai_native_worker_protocol.hpp"
#include "assisted_fixture.hpp"
#include "test_environment.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <stdexcept>

namespace {
using namespace kr;
using namespace kr::bench_diag;
namespace studio = kr::ai_autofix_studio;

Vec2 warped(Vec2 pixel) { return (pixel + Vec2{1, 1}) * (1 / (1 + 0.01 * (pixel.y - 4))); }

std::vector<Fiducial> marks() {
    std::vector<Fiducial> points;
    for (Vec2 p : std::vector<Vec2>{{0, 0}, {19, 0}, {19, 14}, {0, 14}, {7, 3}, {4, 11}, {13, 9}, {10, 7}})
        points.push_back({p, warped(p)});
    return points;
}

struct Lab {
    Board board;
    std::vector<Part> parts{{"U1", "Reg", "/Power", Role::Ldo, 105, Shape::rect(4500, 4500, 6500, 6400)},
                            {"L1", "Coil", "/Power", Role::Inductor, 125, {}},
                            {"R1", "Sense", "/Power", Role::Passive, 85, {}},
                            {"D1", "Diode", "/Gate", Role::Polarized, 100, {}},
                            {"Q1", "Driver", "/Gate", Role::Other, 150, {}}};
    std::vector<Fiducial> fid = marks();
    std::vector<double> pixels = std::vector<double>(20 * 15, 0);
    Capture photo;

    Lab() {
        board.layers = {{"F.Cu"}, {"In1.Cu"}};
        board.boundaries = {{{0, 0}, {20000, 0}, {20000, 15000}, {0, 15000}}};
        for (auto name : {"VCC", "GND", "GATE"}) board.nets.emplace_back().name = name;
        auto pad = [&](std::string ref, std::string pin, int net, double x, double y) {
            const Vec2 p{x * 1000, y * 1000};
            board.nets[net].pads.push_back(static_cast<int>(board.pads.size()));
            board.pads.push_back({ref, pin, net, p, {{0, Shape::circle(p, 350)}}});
        };
        pad("U1", "1", 0, 5, 5);
        pad("U1", "2", 1, 6, 5);
        pad("L1", "1", 0, 10, 5);
        pad("R1", "1", 0, 13, 5);
        pad("R1", "2", 1, 14, 5);
        pad("D1", "1", 2, 17, 5);
        pad("Q1", "G", 2, 4, 5);
        board.fixed_wires.push_back({2, 0, 200, {{4000, 5000}, {4000, 10000}, {15000, 10000}}});
        board.planes.push_back(
            {1, 1, board.boundaries.front(), {{{7500, 8000}, {8500, 8000}, {8500, 12000}, {7500, 12000}}}});
        photo.width = 20;
        photo.height = 15;
        photo.fiducials = fid;
        photo.thermal = pixels;
        pixels[4 * 20 + 4] = 110;
        pixels[4 * 20 + 5] = 70;
        pixels[4 * 20 + 9] = 95;
    }

    Design design() const { return {board, parts, std::string(64, 'a')}; }

    Diagnosis run(const LocalCritique& worker = {}) const { return diagnose(design(), photo, worker); }
};

TEST_CASE("Perspective registration maps held-out pixels and reports every residual", "[bench825]") {
    auto points = marks();
    for (std::size_t n : {4, 8}) {
        auto fit = register_image(std::span(points).first(n));
        REQUIRE(fit.status == RegistrationStatus::Aligned);
        REQUIRE(fit.residuals_mm.size() == n);
        CHECK(fit.rms_residual_mm <= fit.max_residual_mm);
        CHECK(fit.max_residual_mm < 1e-10);
        for (Vec2 p : std::vector<Vec2>{{4, 4}, {5, 10}, {19, 13}}) {
            auto mm = fit.project(p);
            REQUIRE(mm);
            CHECK(norm(*mm - warped(p)) < 1e-10);
        }
        CHECK_FALSE(fit.project({0, -120}));
    }
    points[4].mm.x += 0.2;
    auto fit = register_image(points);
    REQUIRE(fit.status == RegistrationStatus::Aligned);
    double square = 0, peak = 0;
    for (std::size_t i = 0; i < points.size(); ++i) {
        const auto& p = points[i];
        const double r = norm(*fit.project(p.pixel) - p.mm);
        CHECK(r == fit.residuals_mm[i]);
        square += r * r;
        peak = std::max(peak, r);
    }
    REQUIRE(peak > 0.01);
    CHECK(fit.rms_residual_mm == std::sqrt(square / points.size()));
    CHECK(fit.max_residual_mm == peak);
    CHECK(register_image(points, peak).status == RegistrationStatus::Aligned);
    CHECK(register_image(points, peak / 2).status == RegistrationStatus::Misaligned);
}

TEST_CASE("Singular, underconstrained and corrupt alignments cannot create overlays", "[bench825]") {
    Lab l;
    auto pts = l.fid;
    for (auto& p : pts) p.pixel.y = p.pixel.x;
    for (double dy : {0.0, 1e-12}) {
        pts[0].pixel.y += dy;
        auto r = register_image(pts);
        CHECK(r.status == RegistrationStatus::Misaligned);
        CHECK(std::isinf(r.max_residual_mm));
        CHECK(std::isinf(r.rms_residual_mm));
        CHECK_FALSE(r.project({0, 0}));
    }
    pts = marks();
    for (auto& p : pts) p.mm.y = 0;
    CHECK(register_image(pts).status == RegistrationStatus::Misaligned);
    pts = marks();
    pts[2].mm.x = std::numeric_limits<double>::quiet_NaN();
    CHECK(register_image(pts).status == RegistrationStatus::Misaligned);
    pts = marks();
    pts.resize(4);
    pts.back() = pts.front();
    CHECK(register_image(pts).status == RegistrationStatus::Misaligned);
    CHECK(register_image(std::span(pts).first(3)).status == RegistrationStatus::Misaligned);
    l.fid[4].mm.y += 3;
    for (Format f : {Format::Thermal, Format::Optical}) {
        l.photo.format = f;
        bool invoked = false;
        auto bad = l.run([&](const auto&, const auto&, auto) {
            invoked = true;
            return std::nullopt;
        });
        REQUIRE(bad.registration);
        const auto& r = *bad.registration;
        CHECK(r.status == RegistrationStatus::Misaligned);
        CHECK_FALSE(r.project({1, 2}));
        CHECK_FALSE(invoked);
        CHECK(bad.findings.empty());
        CHECK(bad.proposals.empty());
        CHECK(r.max_residual_mm > 0.5);
        CHECK(r.rms_residual_mm > 0.5);
        CHECK(std::isfinite(r.max_residual_mm));
        auto ungated = register_image(l.fid, 10);
        REQUIRE(ungated.status == RegistrationStatus::Aligned);
        CHECK(r.residuals_mm == ungated.residuals_mm);
        CHECK(r.rms_residual_mm == ungated.rms_residual_mm);
        CHECK(r.max_residual_mm == ungated.max_residual_mm);
    }
}

TEST_CASE("FLIR regions localize calibrated peaks, rating margin and copper", "[bench825]") {
    Lab l;
    auto result = l.run();
    REQUIRE(result.findings.size() == 2);
    REQUIRE(result.registration->max_residual_mm <= 0.5);
    CHECK(result.fallback_mode == FallbackMode::DeterministicGeometryPhysics);
    const auto& f = result.findings[0];
    CHECK(f.kind == Kind::HotLdo);
    CHECK(f.target.ref == "U1");
    CHECK(f.target.pin == "1");
    CHECK(f.target.net == "VCC");
    CHECK(f.target.layer == 0);
    CHECK(f.target.sheet == "/Power");
    CHECK(f.target.symbol == "Reg");
    CHECK(f.region_pixels == 2);
    CHECK(f.delta_T_c == 85);
    CHECK(f.margin_c == -5);
    CHECK(norm(f.mm - Vec2{5, 5}) < 1e-10);
    CHECK(result.findings[1].kind == Kind::HotInductor);
    CHECK(result.findings[1].target.ref == "L1");
    CHECK(result.findings[1].margin_c == 30);
    CHECK(result.proposals[0].patch.operations.find("thermal_vias") != std::string::npos);
    CHECK(result.proposals[1].schematic);
    l.photo.c_per_unit = 0.5;
    l.photo.offset_c = 20;
    CHECK(l.run().findings.at(0).peak_c == 75);
    std::fill(l.pixels.begin(), l.pixels.end(), 0);
    l.pixels[5 * 20 + 4] = 130;
    l.pixels[10 * 20 + 9] = 130;
    l.pixels[14 * 20 + 19] = 130;
    auto body = l.run();
    REQUIRE(body.findings.size() == 1);
    CHECK(body.findings[0].target.feature == Feature::Package);
    l.photo.layer = 1;
    auto plane = l.run();
    REQUIRE(plane.findings.size() == 3);
    CHECK(plane.findings[0].kind == Kind::HotCopper);
    CHECK(plane.findings[0].target.feature == Feature::Pour);
    CHECK(plane.findings[0].target.net == "GND");
    l.photo.layer = 0;
    l.parts[0].role = Role::Shunt;
    CHECK(l.run().findings.at(0).kind == Kind::HotShunt);
    l.parts[0].role = Role::Other;
    CHECK(l.run().findings.at(0).kind == Kind::HotPart);
    l.board.cutouts = {Shape::circle(warped({4, 5}) * 1000, 300)};
    CHECK(l.run().findings.empty());
}

TEST_CASE("Optical boxes require local pads, assembly role and distinct adjacent nets", "[bench825]") {
    Lab l;
    l.photo.format = Format::Optical;
    std::vector<Defect> boxes{{Kind::Bridge, {3.8, 3.8, 5.2, 4.2}},
                              {Kind::Tombstone, {11.8, 3.8, 13.2, 4.2}},
                              {Kind::Reversed, {15.8, 3.8, 16.2, 4.2}},
                              {Kind::Missing, {8.8, 3.8, 9.2, 4.2}},
                              {Kind::Bridge, {3.8, 3.8, 4.2, 4.2}},
                              {Kind::Bridge, {4.8, 3.8, 9.2, 4.2}},
                              {Kind::Tombstone, {8.8, 3.8, 9.2, 4.2}},
                              {Kind::Reversed, {11.8, 3.8, 12.2, 4.2}},
                              {Kind::Missing, {0, 0, 2, 2}},
                              {Kind::Missing, {4, 3, 10, 5}},
                              {Kind::Missing, {-1, 0, 5, 5}},
                              {Kind::Reversed, {4.9, 3.9, 5.1, 4.1}},
                              {Kind::Field, {11.8, 3.8, 12.2, 4.2}}};
    l.photo.defects = boxes;
    auto r = l.run();
    REQUIRE(r.registration->max_residual_mm <= 0.5);
    REQUIRE(r.findings.size() == 4);
    CHECK(r.findings[0].kind == Kind::Bridge);
    CHECK(r.findings[0].target.net == "VCC");
    REQUIRE(r.findings[0].other);
    CHECK(r.findings[0].other->net == "GND");
    CHECK(r.findings[0].other->pin == "2");
    CHECK(r.findings[1].target.ref == "R1");
    CHECK(r.findings[2].target.ref == "D1");
    CHECK(r.findings[3].target.ref == "L1");
    CHECK(r.proposals[0].patch.operations.find("increase_solder_mask_dam") != std::string::npos);
    CHECK(r.proposals[0].patch.objects.contains("GND"));
    l.photo.max_bridge_gap_mm = 0.1;
    CHECK(l.run().findings.size() == 3);
    l.photo.max_bridge_gap_mm = 0.5;
    l.board.pads[1].net = 0;
    CHECK(l.run().findings.size() == 3);
    l.photo.layer = 1;
    CHECK(l.run().findings.empty());
}

TEST_CASE("Scope interpolates the edge and measures ringing between maxima", "[bench825]") {
    Lab l;
    auto& c = l.photo;
    c.format = Format::Scope;
    auto samples = parse_csv(
        c.format,
        "time_s, voltage_v\r\n\n0,0\n1e-9,5\n2e-9,6\n7e-9,4\n12e-9,5.6\n17e-9,4.7\n22e-9,5.4\n27e-9,5");
    c.samples = samples;
    c.high_v = 5;
    c.probe_distance_mm = 7;
    auto r = l.run();
    REQUIRE(r.findings.size() == 1);
    auto& f = r.findings.front();
    CHECK(f.kind == Kind::Ringing);
    CHECK(f.target.ref == "Q1");
    CHECK(f.target.pin == "G");
    CHECK(f.target.net == "GATE");
    CHECK(f.target.sheet == "/Gate");
    CHECK(f.target.symbol == "Driver");
    CHECK(f.target.feature == Feature::Wire);
    CHECK(norm(f.mm - Vec2{6, 10}) < 1e-10);
    CHECK(f.overshoot_percent == 20);
    CHECK(std::abs(*f.rise_time_s - 0.8e-9) < 1e-18);
    CHECK(std::abs(*f.frequency_hz - 1e8) < 1e-5);
    CHECK(r.proposals.at(0).patch.operations.find("insert_series_damping_resistor") != std::string::npos);
    c.min_overshoot_percent = 25;
    CHECK(l.run().findings.empty());
    c.high_v = 10;
    CHECK(l.run().findings.empty());
    c.probe_distance_mm = 20;
    CHECK(l.run().findings.empty());
    samples[1].x = 0;
    CHECK_THROWS_AS(l.run(), std::invalid_argument);
}

TEST_CASE("TDR round-trip time and distance follow the same routed bend to a split reference", "[bench825]") {
    Lab l;
    auto& c = l.photo;
    c.format = Format::TdrTime;
    c.reference_plane = 0;
    c.eps_eff = 2.25;
    const double roundtrip = 2 * 9.0 * 1.5 / 299792458000.0;
    const Sample timed[] = {{0, 50}, {roundtrip, 73}, {2 * roundtrip, 50}};
    c.samples = timed;
    auto r = l.run();
    REQUIRE(r.findings.size() == 1);
    const auto& f = r.findings.front();
    CHECK(f.kind == Kind::ReturnGap);
    CHECK(f.target.net == "GATE");
    CHECK(f.target.layer == 0);
    CHECK(f.target.index == 0);
    CHECK(f.target.sheet == "/Gate");
    CHECK(f.z_ohm == 73);
    CHECK(std::abs(*f.distance_mm - 9) < 1e-12);
    CHECK(norm(f.mm - Vec2{8, 10}) < 1e-12);
    CHECK(r.proposals.front().patch.objects.contains("GND"));
    CHECK(r.proposals.front().patch.operations.find("stitch_return") != std::string::npos);
    c.format = Format::TdrDistance;
    auto samples = parse_csv(c.format, "distance_mm,z_ohm\n0,50\n8,56\n9,73\n10,38\n11,50\n50,99\n");
    c.samples = samples;
    auto direct = l.run();
    REQUIRE(direct.findings.size() == 2);
    CHECK(norm(direct.findings[0].mm - f.mm) < 1e-12);
    CHECK(direct.findings[1].kind == Kind::Impedance);
    CHECK(direct.findings[1].z_ohm == 38);
    c.reference_plane.reset();
    CHECK(l.run().findings.at(0).kind == Kind::Impedance);
    l.board.fixed_wires[0].net = -1;
    CHECK(l.run().findings.empty());
}

TEST_CASE("Near-field probe observes copper, layer, frequency and board cutouts", "[bench825]") {
    Lab l;
    auto& c = l.photo;
    c.format = Format::NearField;
    auto scan = parse_csv(
        c.format,
        "x_mm,y_mm,field_dbuv_m,freq_mhz\n8,10,72,120.5\n6,10,33,250\n17,14,65,30\n20.1,10,70,200\n");
    c.samples = scan;
    auto r = l.run();
    REQUIRE(r.findings.size() == 1);
    const auto& f = r.findings.front();
    CHECK(f.target.ref == "Q1");
    CHECK(f.target.net == "GATE");
    CHECK(f.target.layer == 0);
    CHECK(f.target.feature == Feature::Wire);
    CHECK(f.frequency_hz == 120500000);
    CHECK(f.field_dbuv_m == 72);
    CHECK(f.target.sheet == "/Gate");
    CHECK(f.kind == Kind::Field);
    l.board.cutouts.push_back(Shape::circle({8000, 10000}, 200));
    CHECK(l.run().findings.empty());
    c.layer = 1;
    auto ground = l.run();
    REQUIRE(ground.findings.size() == 1);
    CHECK(ground.findings.front().target.feature == Feature::Pour);
}

TEST_CASE("Malformed capture metadata and CSV do not create findings", "[bench825]") {
    for (auto row : {"", "t,v\n1,2", "time_s,voltage_v", "time_s,voltage_v\n1:2", "time_s,voltage_v\n0,1,2",
                     "time_s,voltage_v\nnan,1", "time_s,voltage_v\n1,inf"})
        CHECK_THROWS_AS(parse_csv(Format::Scope, row), std::invalid_argument);
    CHECK_THROWS_AS(parse_csv(Format::Optical, "x,y"), std::invalid_argument);
    CHECK(parse_csv(Format::TdrTime, "time_s,z_ohm\n2e-10,20").at(0).y == 20);
    Lab l;
    l.photo.width = 0;
    CHECK_THROWS_AS(l.run(), std::invalid_argument);
    l.photo.width = std::numeric_limits<std::size_t>::max();
    CHECK_THROWS_AS(l.run(), std::invalid_argument);
    l.photo.width = 20;
    l.photo.layer = -1;
    CHECK_THROWS_AS(l.run(), std::invalid_argument);
    l.photo.layer = 0;
    l.photo.thermal = {};
    CHECK_THROWS_AS(l.run(), std::invalid_argument);
}

TEST_CASE("Local vision can corroborate only an exact grounded witness", "[bench825]") {
    Lab l;
    std::vector<std::uint8_t> rgba(4 * 20 * 15);
    l.photo.rgba = rgba;
    std::vector<Claim> claims{{Kind::HotLdo, {5, 5}, "U999", "VCC", 0},
                              {Kind::HotLdo, {5, 5}, "U1", "FAKE_CLK", 0},
                              {Kind::HotLdo, {-1, 5}, "U1", "VCC", 0},
                              {Kind::HotLdo, {5, 5}, "U1", "GND", 0},
                              {Kind::HotLdo, {5, 5}, "L1", "VCC", 0},
                              {Kind::HotLdo, {5, 5}, "U1", "VCC", 1},
                              {Kind::HotInductor, {5, 5}, "U1", "VCC", 0},
                              {Kind::HotLdo, {5.101, 5}, "U1", "VCC", 0},
                              {Kind::HotLdo, {std::numeric_limits<double>::quiet_NaN(), 5}, "U1", "VCC", 0},
                              {Kind::HotLdo, {5.05, 5}, "U1", "VCC", 0}};
    auto model = [&](const Capture& c, const Registration& reg, std::span<const Finding> findings) {
        CHECK(c.rgba.size() == rgba.size());
        CHECK(reg.status == RegistrationStatus::Aligned);
        CHECK(findings.size() == 2);
        return claims;
    };
    auto checked = l.run(model);
    REQUIRE(checked.findings.size() == 2);
    CHECK(checked.rejected_ungrounded_vlm_claims == 9);
    CHECK(checked.findings.front().corroborated);
    CHECK_FALSE(checked.findings.back().corroborated);
    CHECK(checked.fallback_mode == FallbackMode::CorroboratedByLocalVision);
    claims.pop_back();
    CHECK(l.run(model).fallback_mode == FallbackMode::DeterministicGeometryPhysics);
    auto absent = l.run([](const auto&, const auto&, auto) { return std::nullopt; });
    auto failed = l.run([](const auto&, const auto&, auto) -> std::vector<Claim> {
        throw std::runtime_error("vision_unavailable");
    });
    for (std::size_t i = 0; i < 2; ++i) {
        CHECK(absent.proposals.at(i).patch.operations == checked.proposals.at(i).patch.operations);
        CHECK(failed.proposals.at(i).patch.operations == checked.proposals.at(i).patch.operations);
    }
    CHECK(failed.fallback_mode == FallbackMode::DeterministicGeometryPhysics);
}

TEST_CASE("Sandboxed local worker without loaded vision falls back to measured evidence",
          "[bench825][mtmd]") {
    const auto path = krtest::environment("KR_BENCH_MTMD_WORKER");
    if (!path || path->empty()) SKIP("Set KR_BENCH_MTMD_WORKER to a local mtmd build");
    using namespace kr::ai_worker_proto;
    using namespace std::chrono_literals;
    NativeWorkerClient worker(*path);
    Request req;
    req.id = "bench825";
    worker.send(req);
    auto caps = worker.read(10s);
    REQUIRE(caps);
    REQUIRE(caps->event == Event::capabilities);
    REQUIRE(caps->sandbox_enforced);
    REQUIRE_FALSE(caps->fixture);
    REQUIRE(caps->mtmd);
    REQUIRE(caps->llamacpp);
    REQUIRE(caps->locality == "100% LOCAL · ZERO NETWORK");
    CHECK(std::find(caps->devices.begin(), caps->devices.end(), "cpu") != caps->devices.end());
#ifdef __APPLE__
    CHECK(std::find(caps->devices.begin(), caps->devices.end(), "metal") != caps->devices.end());
#endif
    Lab l;
    std::optional<Response> reply;
    auto diagnosis = l.run([&](const auto&, const auto&, auto) -> std::optional<std::vector<Claim>> {
        req.op = Operation::load_vision;
        req.mmproj_path = "absent-projector.gguf";
        req.expected_sha256 = std::string(64, '0');
        worker.send(req);
        reply = worker.read(10s);
        if (reply && reply->event == Event::error && reply->error == "vision_unavailable")
            return std::nullopt;
        throw std::runtime_error("Unexpected response loading absent weights");
    });
    REQUIRE(reply);
    CHECK(reply->event == Event::error);
    CHECK(reply->error == "vision_unavailable");
    REQUIRE(worker.shutdown());
    REQUIRE(diagnosis.fallback_mode == FallbackMode::DeterministicGeometryPhysics);
    REQUIRE(diagnosis.findings.size() == 2);
    CHECK(diagnosis.proposals.at(0).patch.operations == l.run().proposals.at(0).patch.operations);
}

TEST_CASE("Rev B descriptors bind exact targets, escape identifiers and repeat byte for byte", "[bench825]") {
    Lab l;
    l.parts[0].sheet = "/A\\B\"C\n";
    const auto r = l.run();
    REQUIRE(r.proposals.size() == 2);
    for (int run = 0; run < 5; ++run) {
        auto again = l.run();
        for (std::size_t i = 0; i < 2; ++i) {
            const auto& p = r.proposals[i];
            CHECK(again.proposals.at(i).patch.operations == p.patch.operations);
            CHECK(again.proposals.at(i).request.target == p.request.target);
            CHECK(p.patch.base_sha256 == l.design().sha256);
            CHECK(p.patch.operations.find("\"new_drc\":0") != std::string::npos);
        }
    }
    const auto& eco = r.proposals[0];
    CHECK(eco.patch.operations.find("/A\\\\B\\\"C\\u000a") != std::string::npos);
    CHECK(eco.request.target.x_um == 5000);
    CHECK(eco.request.target.y_um == 5000);

    struct Edit {
        enum class Domain { Copper, Schematic } domain;
        std::string base_sha256, replacement;
    };

    auto edit = eco.ghost_edit<Edit>("private pcb bytes");
    CHECK(edit.base_sha256 == l.design().sha256);
    CHECK(edit.domain == Edit::Domain::Copper);
    CHECK(edit.replacement == "private pcb bytes");
    CHECK(r.proposals[1].ghost_edit<Edit>("schematic").domain == Edit::Domain::Schematic);
}

TEST_CASE("Private copy must improve the target without any new DRC or ERC and preserve undo", "[bench825]") {
    // The studio checks PCB byte hashes. The editor also binds the sheet and enclosure.
    const auto original = assisted_fixture::design();
    const auto wider = assisted_fixture::widen(original).replacement;
    const auto base = input_sha256(original.pcb), copy = input_sha256(wider);
    Lab l;
    l.board.fixed_wires = {{2, 0, 210, {{6000, 6500}, {34000, 6500}}}};
    l.board.nets[2].name = "CLK";
    l.board.pads[6] = {"U1", "3", 2, {6000, 6500}, {{0, Shape::circle({6000, 6500}, 200)}}};
    std::fill(l.pixels.begin(), l.pixels.end(), 0);
    l.pixels[5 * 20 + 9] = 110;
    for (auto& mark : l.fid) mark.mm = mark.pixel + Vec2{1, 1.5};
    auto eco = diagnose({l.board, l.parts, base}, l.photo).proposals.at(0);
    REQUIRE(eco.request.target.message == "widen_hot_copper");
    REQUIRE(eco.request.target.net == "CLK");
    std::string live = base;
    std::optional<std::string> scratch;
    bool incomplete = false, stale = false, unresolved = false;
    std::optional<studio::Discipline> regression;
    studio::Callbacks host;
    host.apply = [&](const studio::Patch& patch) {
        CHECK(patch.operations == eco.patch.operations);
        scratch = wider;
        return studio::Preview{stale ? copy : base, copy, patch.objects};
    };
    host.copper_inputs = [&] {
        return studio::CopperInputs{original, scratch.value(), assisted_fixture::project(),
                                    assisted_fixture::turn(original)};
    };
    host.verify = [&](const std::string& digest, studio::Discipline discipline) {
        studio::Verification report{digest, {}, !incomplete};
        if (discipline == eco.request.target.discipline && (digest == base || unresolved))
            report.findings.push_back(eco.request.target);
        if (digest == copy && regression == discipline) {
            studio::Finding added;
            added.discipline = discipline;
            added.finding_id = "new-violation";
            report.findings.push_back(added);
        }
        return report;
    };
    host.rollback = [&](const std::string& original) {
        scratch.reset();
        return original;
    };
    host.exchange = [&](const std::string& expected, const std::string& next) {
        if (live != expected) return false;
        live = next;
        return true;
    };
    auto blocked = [&](studio::Status reason) {
        auto preview = eco.preview(host);
        CHECK(preview->audit().status == reason);
        CHECK_FALSE(preview->approve_and_commit(base));
        CHECK_FALSE(scratch);
        CHECK(live == base);
    };
    SECTION("New violations cannot be offset by a thermal improvement") {
        eco.request.active = {studio::Discipline::Thermal};
        for (auto check : {studio::Discipline::DRC, studio::Discipline::ERC}) {
            regression = check;
            blocked(studio::Status::RejectedRegression);
        }
    }
    SECTION("Stale, incomplete and ineffective copies fail closed") {
        stale = true;
        blocked(studio::Status::StaleBoard);
        stale = false;
        incomplete = true;
        blocked(studio::Status::VerificationFailed);
        incomplete = false;
        unresolved = true;
        blocked(studio::Status::NoImprovement);
    }
    SECTION("Only explicit approval can publish a verified edit") {
        auto preview = eco.preview(host);
        REQUIRE(preview->audit().status == studio::Status::ReadyForHumanApproval);
        REQUIRE(scratch);
        REQUIRE(preview->audit().attempts.at(0).verified);
        CHECK(input_sha256(*scratch) == copy);
        CHECK(input_sha256(original.pcb) == base);
        CHECK(live == base);
        CHECK(preview->approve_and_commit(base));
        CHECK(live == copy);
        CHECK(preview->undo());
        CHECK(live == base);
    }
    SECTION("An unverified copy cannot enter the board history") {
        host.copper_inputs = {};
        auto preview = eco.preview(host);
        REQUIRE_FALSE(preview->audit().attempts.at(0).verified);
        CHECK_FALSE(preview->approve_and_commit(base));
        CHECK_FALSE(preview->undo());
        CHECK(live == base);
    }
    SECTION("Rejection discards the scratch copy") {
        auto preview = eco.preview(host);
        CHECK(preview->reject_and_rollback());
        CHECK_FALSE(scratch);
        CHECK(live == base);
    }
}

TEST_CASE("A box grazing copper is insufficient and an unmapped pad cannot be ignored", "[bench825]") {
    Lab l;
    l.photo.format = Format::Optical;
    const Defect boxes[] = {{Kind::Bridge, {3.9, 3.9, 5.1, 12}},
                            {Kind::Missing, {8.9, 3.9, 9.1, 14}},
                            {Kind::Missing, {3.9, 4.9, 4.1, 5.1}},
                            {Kind::Bridge, {3.9, 3.9, 5.1, 4.1}}};
    l.photo.defects = boxes;
    auto result = l.run([](const auto&, const auto&, auto) {
        return std::vector<Claim>{{Kind::Bridge, {5.5, 5}, "U1", "VCC", 0}};
    });
    REQUIRE(result.findings.size() == 2);
    CHECK(result.findings[0].target.feature == Feature::Package);
    CHECK(result.findings[1].kind == Kind::Bridge);
    CHECK(result.findings[1].corroborated);
    l.board.pads.push_back({"U7", "2", 1, {5500, 5000}, {{0, Shape::circle({5500, 5000}, 50)}}});
    CHECK(l.run().findings.size() == 1);
}

TEST_CASE("Even within distance tolerance, vision cannot jump to another pad or board cutout", "[bench825]") {
    Lab l;
    l.board.pads[0].copper[0].shape.r = 20;
    l.board.pads[1].copper[0].shape = Shape::circle({5080, 5000}, 20);
    l.board.cutouts.push_back(Shape::circle({10050, 5000}, 20));
    auto result = l.run([](const auto&, const auto&, auto) {
        return std::vector<Claim>{{Kind::HotLdo, {5.08, 5}, "U1", "VCC", 0},
                                  {Kind::HotInductor, {10.05, 5}, "L1", "VCC", 0}};
    });
    CHECK(result.rejected_ungrounded_vlm_claims == 2);
    CHECK(result.fallback_mode == FallbackMode::DeterministicGeometryPhysics);
}

TEST_CASE("A single overshoot does not invent a ringing frequency", "[bench825]") {
    Lab l;
    const Sample capture[] = {{0, 0}, {1e-9, 3.3}, {2e-9, 4.0}, {3e-9, 3.3}};
    l.photo.format = Format::Scope;
    l.photo.samples = capture;
    auto result = l.run();
    REQUIRE(result.findings.size() == 1);
    CHECK(result.findings[0].kind == Kind::Overshoot);
    CHECK_FALSE(result.findings[0].frequency_hz);
    CHECK(*result.findings[0].overshoot_percent > 20);
    CHECK(result.proposals[0].patch.operations.find("snubber") != std::string::npos);
}
} // namespace

namespace {
TEST_CASE("Repeated marks and a pole in the image block registration", "[bench825]") {
    Lab l;
    l.fid[5] = l.fid[0];
    CHECK(l.run().registration->status == RegistrationStatus::Misaligned);
    l.fid = marks();
    l.photo.fiducials = l.fid;
    for (auto& p : l.fid) {
        p.pixel.y += 4;
        p.mm = p.pixel * (1 / (p.pixel.y - 2));
    }
    REQUIRE(register_image(l.fid).status == RegistrationStatus::Aligned);
    CHECK(l.run().registration->status == RegistrationStatus::Misaligned);
}

TEST_CASE("A distant pad on the same net cannot stand in for a launch", "[bench825]") {
    Lab l;
    const Sample scope[] = {{0, 0}, {1e-9, 3.3}, {2e-9, 4.0}, {3e-9, 3.3}};
    l.photo.format = Format::Scope;
    l.photo.samples = scope;
    l.board.fixed_wires[0].pts[0].y += 500;
    CHECK(l.run().findings.empty());
    l.board.fixed_wires[0].pts[0].y -= 500;
    l.board.pads[6].pin.clear();
    CHECK(l.run().findings.empty());
}
} // namespace

namespace {
TEST_CASE("An echo past the last pad cannot snap back onto the board", "[bench825]") {
    Lab l;
    l.photo.format = Format::TdrTime;
    l.photo.tdr_rise_ps = 50;
    const Sample late[] = {{0, 50}, {4 * 16.1 / 299792458000.0, 78}};
    l.photo.samples = late;
    CHECK(l.run().findings.empty());
}
} // namespace
