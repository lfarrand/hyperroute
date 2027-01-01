// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/ai_bringup_test_gen.hpp"
#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <fstream>

namespace {
using namespace kr::bringup;

const std::string source = R"pcb(
(kicad_pcb (version 20260206) (generator "pcbnew")
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
 (gr_rect (start 0 0) (end 24 12) (stroke (width 0.1) (type default)) (fill no) (layer "Edge.Cuts"))
 (footprint "Pad" (layer "F.Cu") (at 3 6)
  (property "Reference" "TP1" (at 0 0) (layer "F.SilkS") (hide yes))
  (pad "1" smd circle (at 0 0) (size 1 1) (layers "F.Cu") (net "RESET")))
 (footprint "Pad" (layer "F.Cu") (at 21 6)
  (property "Reference" "TP2" (at 0 0) (layer "F.SilkS") (hide yes))
  (pad "1" smd circle (at 0 0) (size 1 1) (layers "F.Cu") (net "RESET")))
 (segment (start 3 6) (end 21 6) (width 0.25) (layer "F.Cu") (net "RESET")))
)pcb";

Board design() {
    Board b;
    b.nets["RESET"] = {Kind::reset};
    return b;
}

kr::ZoneRefillRunner checker(std::string violations = "[]") {
    return [=](kr::ZoneRefillInput copy, kr::ZoneCheck mode, std::stop_token) {
        CHECK(mode == kr::ZoneCheck::Saved);
        CHECK(copy.project == "project");
        CHECK(copy.rules == "rules");
        CHECK(copy.board != source);
        return kr::ZoneRefillOutput{copy.board, R"({"kicad_version":"10.0.9","coordinate_units":"mm",
            "ignored_checks":[],"unconnected_items":[],"violations":)" + violations + "}"};
    };
}

TEST_CASE("828 checks the exact candidate on the board copy", "[item828]") {
    kr::TestAccessOptions options;
    auto b = design();
    auto text = source;
    bool check_blocked = true;
    SECTION("Trace with two covered pads") {
        auto r = audit_fixture({text, "project", "rules"}, b, options, checker());
        INFO(r.refusal);
        REQUIRE(r.uncovered == std::vector<std::string>{"RESET"});
        REQUIRE(r.proposals.size() == 1);
        const auto& p = r.proposals.at("TP3");
        CHECK(p.site.centre.x_mm == 9.75);
        CHECK(p.site.centre.y_mm == 6);
        CHECK(p.site.layer == "F.Cu");
        CHECK(p.margin_mm > 0);
        auto again = audit_fixture({r.preview, {}, {}}, b, options, {});
        CHECK(again.uncovered.empty());
        REQUIRE(again.access.nets.at("RESET").targets.size() == 1);
        CHECK(again.access.nets.at("RESET").targets[0].id == "TP3.1");
        check_blocked = false;
    }
    SECTION("No invented nets") {
        b.nets.erase("RESET");
        for (auto k : {Kind::power, Kind::clock, Kind::swd, Kind::jtag, Kind::uart, Kind::i2c, Kind::spi})
            b.nets[std::to_string(static_cast<int>(k))] = {k};
        auto r = audit_fixture({text, {}, {}}, b, options, {});
        CHECK(r.uncovered.size() == 7);
        CHECK(r.proposals.empty());
        check_blocked = false;
    }
    SECTION("Other side") { options.profile.side = "B.Cu"; }
    SECTION("No probe") { options.do_not_probe.insert("RESET"); }
    SECTION("Keepout") {
        options.profile.side = "F.Cu";
        options.profile.probes["F.Cu"] = {"tip", 200, 1, 500, 0, {}, {{0, 0, 24000, 12000}}};
    }
    SECTION("Grid") {
        options.profile.side = "F.Cu";
        options.profile.probes["F.Cu"] = {"tip", 200, 1, 500, 5000, {}, {}};
    }
    SECTION("Pitch") {
        options.profile.min_pitch_um = 30000;
        text.insert(text.rfind(')'), R"((footprint "Pad" (layer "B.Cu") (at 12 9)
          (property "Reference" "TP7")
          (pad "1" smd circle (at 0 0) (size 1 1) (layers "B.Cu" "B.Mask") (net "OTHER"))))");
    }
    SECTION("No board outline") {
        text.erase(text.find("(gr_rect"), text.find("(footprint") - text.find("(gr_rect"));
    }
    SECTION("Missing body outline") {
        text.insert(text.rfind(')'), R"((footprint "Body" (layer "F.Cu") (at 12 6)
          (property "Reference" "U2")))");
    }
    SECTION("Courtyard") {
        text.insert(text.rfind(')'), R"((footprint "Body" (layer "F.Cu") (at 12 6)
          (property "Reference" "U2") (fp_rect (start -11 -2) (end 11 2) (layer "F.CrtYd")
          (stroke (width 0.1) (type default)) (fill no))))");
    }
    SECTION("Height shadow") {
        text.insert(text.rfind(')'), R"((footprint "Body" (layer "F.Cu") (at 12 8)
          (property "Reference" "U2") (fp_rect (start -11 -0.2) (end 11 0.2) (layer "F.Fab")
          (stroke (width 0.1) (type default)) (fill no))))");
    }
    SECTION("Copper") {
        text.insert(text.rfind(')'), R"((segment (start 1 6.6) (end 23 6.6)
          (width 0.25) (layer "F.Cu") (net "OTHER")))");
    }
    SECTION("Invalid DRC report") {
        auto r = audit_fixture({text, "project", "rules"}, b, options, checker("null"));
        CHECK_FALSE(r.refusal.empty());
        CHECK(r.proposals.empty());
        CHECK(r.preview.empty());
        check_blocked = false;
    }
    SECTION("No clearance on the board copy") {
        auto r = audit_fixture({text, "project", "rules"}, b, options,
            checker(R"([{"type":"clearance","severity":"error","items":[]}])"));
        CHECK(r.refusal.find("violation") != std::string::npos);
        CHECK(r.proposals.empty());
        CHECK(r.preview.empty());
        check_blocked = false;
    }
    if (!check_blocked) return;
    auto r = audit_fixture({text, "project", "rules"}, b, options, checker());
    INFO(r.refusal);
    CHECK(r.uncovered == std::vector<std::string>{"RESET"});
    CHECK(r.proposals.empty());
    CHECK(r.preview.empty());
}

TEST_CASE("828 checks the courtyard and rule areas around existing targets", "[item828]") {
    auto text = source;
    text.insert(text.find("(layers \"F.Cu\")") + 14, " \"F.Mask\"");
    SECTION("Body and courtyard have different sizes") {
        text.insert(text.rfind(')'), R"((footprint "Body" (layer "F.Cu") (at 3 9)
          (property "Reference" "U2")
          (fp_rect (start -1 -0.1) (end 1 0.1) (layer "F.Fab") (stroke (width 0.1)) (fill no))
          (fp_rect (start -2 -4) (end 2 1) (layer "F.CrtYd") (stroke (width 0.1)) (fill no))))");
    }
    SECTION("Rule area") {
        text.insert(text.rfind(')'), R"((zone (net "") (layer "F.Cu") (hatch edge 0.5)
          (keepout (tracks allowed) (vias allowed) (pads not_allowed) (footprints not_allowed))
          (polygon (pts (xy 2 5) (xy 4 5) (xy 4 7) (xy 2 7)))))");
    }
    auto r = audit_fixture({text, "project", "rules"}, design(), {}, checker());
    INFO(r.refusal);
    REQUIRE(r.refusal.empty());
    const auto& access = r.access.nets.at("RESET");
    CHECK(access.targets.empty());
    CHECK(access.in_keepout.size() + access.shadowed.size() == 1);
    CHECK(r.uncovered == std::vector<std::string>{"RESET"});
    CHECK(r.proposals.size() == 1);
}

TEST_CASE("828 requires zero violations and zero opens in KiCad 10.0.9", "[item828][live828]") {
    if (!std::getenv("KR_TEST_BRINGUP")) SKIP("Set KR_TEST_BRINGUP to run KiCad 10.0.9.");
    auto r = audit_fixture({source, {}, {}}, design(), {});
    INFO(r.refusal);
    REQUIRE(r.proposals.size() == 1);
    const auto independent = kr::check_saved_board({r.preview, {}, {}}, kr::kicad_zone_runner());
    CHECK(independent.violations.empty());
    CHECK(independent.opens.empty());
#ifdef KR_CP_EXPORT
    std::ofstream("placed.kicad_pcb", std::ios::binary) << r.preview;
#endif
}
} // namespace
