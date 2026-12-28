// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <string>

#include "kr/field_mesh.hpp"
#include "strict_json.hpp"

namespace {
using namespace kr;

std::string board(std::string extra = {}, std::string edge = R"((gr_rect (start 0 0) (end 4 4) (layer "Edge.Cuts")))") {
    return R"((kicad_pcb (version 20260206) (generator "pcbnew") (generator_version "10.0")
      (layers (0 "F.Cu" signal) (4 "In1.Cu" power) (6 "In2.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
      (setup (stackup
        (layer "F.Cu" (type "copper") (thickness 0.04))
        (layer "dielectric 1" (type "prepreg") (material "FR4") (thickness 0.2) (epsilon_r 4.2))
        (layer "In1.Cu" (type "copper") (thickness 0.04))
        (layer "dielectric 2" (type "core") (material "FR4") (thickness 0.8) (epsilon_r 4.1))
        (layer "In2.Cu" (type "copper") (thickness 0.04))
        (layer "dielectric 3" (type "prepreg") (thickness 0.2) (epsilon_r 4.2) (loss_tangent 0.01))
        (layer "B.Cu" (type "copper") (thickness 0.04))))
      (net "RF") (net "GND") (net "OUT") (net "OTHER")
      (footprint "Test:J" (layer "F.Cu") (at 0 0) (property "Reference" "J1")
        (pad "1" smd rect (at 0.5 0.5) (size 0.4 0.4) (layers "F.Cu") (net "RF"))
        (pad "2" smd circle (at 0.5 3.5) (size 0.4 0.4) (layers "B.Cu") (net "GND")))
    )" + edge + extra + ")";
}

FieldMeshRequest settings() {
    FieldMeshRequest r;
    r.feed = "J1.1";
    r.returns = {"GND"};
    r.refill_source = "KiCad 10.0.9 test";
    return r;
}

void audit(const FieldMesh& m) {
    const auto json = m.to_json();
    INFO(json);
    detail::JsonValue root;
    std::string error;
    REQUIRE(detail::StrictJsonParser(json).parse(root, error));
}

std::string pour(const std::string& pts, std::string cut = {}) {
    return R"((zone (net "GND") (layer "In1.Cu") (name "reference")
       (polygon (pts )" + pts + "))" + cut + R"((filled_polygon (layer "In1.Cu") (pts )" + pts + ")))";
}

TEST_CASE("Field mesh checks a thin neck in one pour", "[field_mesh]") {
    const auto input = board(pour(R"((xy 1 1) (xy 1.5 1) (xy 1.5 1.98) (xy 2.5 1.98)
        (xy 2.5 1) (xy 3 1) (xy 3 3) (xy 2.5 3) (xy 2.5 2.02)
        (xy 1.5 2.02) (xy 1.5 3) (xy 1 3))"));
    auto r = settings();
    r.refine = false;
    const auto cut = make_field_mesh(input, r);
    INFO(cut.to_json());
    REQUIRE_FALSE(cut.pass);
    REQUIRE(cut.refusal == "Lost contact within fill 1");
    REQUIRE(cut.contact);
    CHECK(cut.contact->x == 2000);
    CHECK(cut.contact->y == 2000);
    CHECK(cut.contact_z == 260);
    CHECK(cut.before == 3);
    CHECK(cut.after == 4);
    CHECK(cut.to_json() == make_field_mesh(input, r).to_json());
    audit(cut);
    r.shift = {0.5, 0.5};
    CHECK(make_field_mesh(input, r).pass);
    r.refine = true;
    r.shift = {};
    const auto fine = make_field_mesh(input, r);
    INFO(fine.to_json());
    REQUIRE(fine.pass);
    CHECK(fine.before == fine.after);
}

TEST_CASE("Field mesh finds a bridge between separate islands", "[field_mesh]") {
    auto r = settings();
    r.refine = false;
    for (const std::string net : {"RF", "OTHER"}) {
        const auto input = board(R"((segment (start 1 2) (end 1.88 2) (width 0.2) (layer "F.Cu") (net "RF"))
            (segment (start 2.12 2) (end 3 2) (width 0.2) (layer "F.Cu") (net ")" + net + "\"))");
        r.refine = false;
        const auto bridge = make_field_mesh(input, r);
        INFO(bridge.to_json());
        REQUIRE_FALSE(bridge.pass);
        REQUIRE(bridge.refusal == "Added contact track 1 to track 2");
        REQUIRE(bridge.contact);
        CHECK(bridge.contact->x == 2000);
        CHECK(bridge.contact->y == 1950);
        CHECK(bridge.contact_z == 20);
        CHECK(bridge.before == 4);
        CHECK(bridge.after == 3);
        r.refine = true;
        const auto fine = make_field_mesh(input, r);
        INFO(fine.to_json());
        REQUIRE(fine.pass);
        CHECK(fine.before == 4);
        CHECK(fine.after == 4);
    }
}

TEST_CASE("Field mesh refuses incomplete inputs", "[field_mesh]") {
    auto r = settings();
    CHECK(make_field_mesh(board("", R"((gr_line (start 0 0) (end 4 0) (layer "Edge.Cuts")))"), r)
              .refusal.starts_with("Open"));
    r.crop = Box{0, 0, 2000, 4000};
    const auto loose = board(R"((segment (start 1 2) (end 3 2) (width 0.2) (layer "F.Cu")))");
    CHECK(make_field_mesh(loose, r).refusal.starts_with("Crop cuts unassigned"));
    r.crop = Box{0, 0, 800, 4000};
    const auto small = make_field_mesh(loose, r);
    REQUIRE(small.pass);
    CHECK(small.to_json().find("Outside crop") != std::string::npos);
    r.crop.reset();
    r.returns = {"NO_NET"};
    CHECK(make_field_mesh(board(), r).refusal.starts_with("Missing return"));
    r = settings();
    r.refill_source.clear();
    auto zone = pour("(xy 1 1) (xy 3 1) (xy 3 3) (xy 1 3)");
    CHECK(make_field_mesh(board(zone), r).refusal.starts_with("Missing KiCad"));
    zone.erase(zone.find("(filled_polygon"));
    CHECK_FALSE(make_field_mesh(board(zone + ")"), settings()).pass);
    CHECK(make_field_mesh(board(R"((gr_line (start 1 1) (end 2 2) (layer "F.Cu")))"), r).refusal ==
          "Unsupported copper graphic");
    r.pitch = 0;
    CHECK(make_field_mesh(board(), r).refusal == "Invalid mesh settings");
}

TEST_CASE("Field mesh keeps the slot, the drilled pad, the arc and the blind via", "[field_mesh]") {
    auto input = board(pour("(xy 1 1) (xy 3 1) (xy 3 3) (xy 1 3)",
                            "(polygon (pts (xy 1.8 1.5) (xy 2.2 1.5) (xy 2.2 2.5) (xy 1.8 2.5)))") +
        R"((arc (start 1 2) (mid 2 1) (end 3 2) (width 0.2) (layer "F.Cu") (net "GND"))
           (via blind (at 1 2) (size 0.4) (drill 0.2) (layers "F.Cu" "In1.Cu") (net "GND"))
           (footprint "Test:H" (layer "F.Cu") (at 0 0) (property "Reference" "H1")
             (pad "1" thru_hole circle (at 3.5 3.5) (size 0.6 0.6) (drill 0.3) (layers "*.Cu") (net "RF"))))");
    auto r = settings();
    const auto m = make_field_mesh(input, r);
    INFO(m.to_json());
    REQUIRE(m.pass);
    CHECK(m.before == 4);
    CHECK(m.after == 4);
    bool arc = false, blind = false, plate = false;
    for (const auto& cell : m.copper) {
        const double x = (m.x[cell.x] + m.x[cell.x + 1]) / 2;
        const double y = (m.y[cell.y] + m.y[cell.y + 1]) / 2;
        const double z = m.z[cell.z];
        if (x > 1800 && x < 2200 && y > 1500 && y < 2500) FAIL("Copper in slot");
        if (std::hypot(x - 3500, y - 3500) < 150) FAIL("Copper in drill");
        if (z == 20 && std::hypot(x - 2000, y - 1000) < 100) arc = true;
        if (cell.vertical && x < 1200) {
            blind = true;
            REQUIRE(z < 260);
        }
        if (cell.vertical && x > 3200 && z > 1100) plate = true;
    }
    CHECK(arc);
    CHECK(blind);
    CHECK(plate);
    CHECK(m.to_json().find("solid via") != std::string::npos);
}

TEST_CASE("Field mesh stops at an unknown device and records each terminal", "[field_mesh]") {
    auto input = board(R"((footprint "Test:R" (layer "F.Cu") (at 1 1) (property "Reference" "R1")
         (pad "1" smd rect (at 0 0) (size 0.2 0.2) (layers "F.Cu") (net "RF"))
         (pad "2" smd rect (at 1 0) (size 0.2 0.2) (layers "F.Cu") (net "OUT")))
       (footprint "Test:U" (layer "F.Cu") (at 1 2) (property "Reference" "U1")
         (pad "1" smd rect (at 0 0) (size 0.2 0.2) (layers "F.Cu") (net "OUT"))
         (pad "2" smd rect (at 1 0) (size 0.2 0.2) (layers "F.Cu") (net "OTHER"))))");
    auto r = settings();
    r.passive_parts = {"R1"};
    r.bodies.push_back({"R1", "data \"A\"\n", {900, 900, 2100, 1100}, -300, 0, 3.8});
    const auto m = make_field_mesh(input, r);
    INFO(m.to_json());
    REQUIRE(m.pass);
    audit(m);
    REQUIRE(m.terminals.size() == 2);
    CHECK(m.z[m.terminals[0].z] == 20);
    CHECK(m.z[m.terminals[1].z] == 1340);
    CHECK(m.feed_nets == std::vector<std::string>{"OUT", "RF"});
    CHECK(m.ports == std::vector<std::string>{"J1.1 RF", "J1.2 GND"});
    CHECK(m.to_json().find("Stop at U1") != std::string::npos);
    CHECK(std::binary_search(m.z.begin(), m.z.end(), -300));
    CHECK(m.to_json() == make_field_mesh(input, r).to_json());
}

TEST_CASE("Field mesh reports cost before it allocates copper cells", "[field_mesh]") {
    auto r = settings();
    const auto m = make_field_mesh(board(), r);
    INFO(m.to_json());
    REQUIRE(m.pass);
    const auto nx = m.x.size() - 1, ny = m.y.size() - 1, nz = m.z.size() - 1;
    CHECK(m.field_bytes == 48 * nx * ny * nz);
    CHECK(m.boundary_bytes == 96 * (nx * ny * nz - (nx - 2) * (ny - 2) * (nz - 2)));
    CHECK(m.output_bytes == 32 * m.steps);
    CHECK(m.dx_min == Catch::Approx(20));
    CHECK(m.dy_min == Catch::Approx(20));
    CHECK(m.dz_min == Catch::Approx(20));
    CHECK(m.dt == Catch::Approx(20e-6 / (299792458.0 * std::sqrt(3.0))));
    CHECK(m.steps == std::ceil(r.duration_s / m.dt));
    CHECK(m.x[1] - m.x[0] > m.x[3] - m.x[2]);
    r.max_bytes = m.field_bytes + m.boundary_bytes - 1;
    CHECK(make_field_mesh(board(), r).refusal == "Memory limit");
    r = settings();
    r.max_steps = 1;
    CHECK(make_field_mesh(board(), r).refusal == "Step limit");
    r = settings();
    r.max_output_bytes = 1;
    CHECK(make_field_mesh(board(), r).refusal == "Output limit");
    r = settings();
    r.fine_pitch = 1;
    const auto big = make_field_mesh(board("", R"((gr_rect (start 0 0) (end 600 400) (layer "Edge.Cuts")))"), r);
    CHECK(big.refusal == "Memory limit");
    CHECK(big.review_crop);
    CHECK(big.copper.empty());
    CHECK(big.field_bytes > r.max_bytes);
    audit(big);
}

TEST_CASE("Field mesh locates a neck away from the centre of the fill", "[field_mesh]") {
    auto r = settings();
    r.refine = false;
    const auto input = board(pour(R"((xy 1 1) (xy 1.4 1) (xy 1.4 1.38) (xy 2.2 1.38)
        (xy 2.2 1) (xy 3 1) (xy 3 3) (xy 2.2 3) (xy 2.2 1.42)
        (xy 1.4 1.42) (xy 1.4 3) (xy 1 3))"));
    const auto m = make_field_mesh(input, r);
    REQUIRE(m.refusal == "Lost contact within fill 1");
    REQUIRE(m.contact);
    CHECK(m.contact->x == 1800);
    CHECK(m.contact->y == 1400);
    r.refine = true;
    CHECK(make_field_mesh(input, r).pass);
}

TEST_CASE("Field mesh finds a lost contact between two round ends", "[field_mesh]") {
    auto r = settings();
    r.refine = false;
    const auto input = board(R"((segment (start 1 1.95) (end 1.95 1.95) (width 0.16) (layer "F.Cu") (net "RF"))
        (segment (start 2.05 2.05) (end 3 2.05) (width 0.16) (layer "F.Cu") (net "RF")))");
    const auto m = make_field_mesh(input, r);
    INFO(m.to_json());
    REQUIRE(m.refusal == "Lost contact track 1 to track 2");
    REQUIRE(m.contact);
    CHECK(m.contact->x == 2000);
    CHECK(m.contact->y == 2000);
    CHECK(m.before == 3);
    CHECK(m.after == 4);
    r.refine = true;
    CHECK(make_field_mesh(input, r).pass);
}

TEST_CASE("Field mesh refuses a missing port and an unsupported blind via", "[field_mesh]") {
    auto r = settings();
    auto input = board();
    input.replace(input.find("0.4 0.4"), 7, "0.02 0.02");
    r.refine = false;
    auto m = make_field_mesh(input, r);
    CHECK(m.refusal == "Lost conductor J1.1");
    REQUIRE(m.contact);
    CHECK(m.contact->x == 500);
    CHECK(m.contact->y == 500);
    r.refine = true;
    CHECK(make_field_mesh(input, r).pass);
    r.feed = "J1.9";
    CHECK(make_field_mesh(input, r).refusal.starts_with("Missing or ambiguous feed"));
    r = settings();
    r.returns = {"RF"};
    CHECK(make_field_mesh(input, r).refusal.starts_with("Invalid return"));
    r = settings();
    auto bad = board(R"((via blind (at 1 2) (size 0.4) (drill 0.5) (layers "F.Cu" "In1.Cu") (net "GND")))");
    CHECK_FALSE(make_field_mesh(bad, r).pass);
}

}  // namespace
