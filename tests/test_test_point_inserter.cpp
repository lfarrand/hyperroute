// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <stdexcept>

#include "kr/audit_report.hpp"
#include "kr/test_point_inserter.hpp"

namespace {
using namespace kr;

const std::string outline = R"((gr_rect (start 0 0) (end 24 16) (layer "Edge.Cuts")))";
const std::string a = R"((footprint "L:Pin" (layer F.Cu) (at 5 5) (property Reference "U1")
    (pad 1 smd circle (at 0 0) (size 0.4 0.4) (layers F.Cu F.Mask) (net 1))))";
const std::string b = R"((footprint "L:Pin" (layer F.Cu) (at 7 5) (property Reference "U2")
    (pad 1 smd circle (at 0 0) (size 0.4 0.4) (layers F.Cu F.Mask) (net 2))))";
const std::string c = R"((footprint "L:Tall" (layer F.Cu) (at 12 5) (property Reference "U3")
    (property Height "8 mm") (fp_rect (start -0.5 -0.5) (end 0.5 0.5) (layer F.Fab))
    (pad 1 smd circle (at 0 0) (size 0.4 0.4) (layers F.Cu F.Mask) (net 3))))";

KiCadPcb board(const std::string& items, const std::string& edges = outline) {
    return read_kicad_pcb(R"((kicad_pcb (version 20260206) (generator "test")
        (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
        (net 0 "") (net 1 "A") (net 2 "B") (net 3 "C")
        )" + edges + items + ")");
}

TestPointOptions enabled() {
    TestPointOptions opt;
    opt.enabled = true;
    opt.budget = 3;
    return opt;
}

TEST_CASE("Test points are opt-in and an empty budget changes no bytes", "[test_point265]") {
    const auto pcb = board(a + b + c);
    const auto off = insert_test_points(pcb);
    CHECK(off.board_text == pcb.serialize());
    CHECK(off.added.empty());
    CHECK(off.access_before == 0);
    CHECK(off.access_after == 0);
    auto opt = enabled();
    opt.budget = 0;
    const auto zero = insert_test_points(pcb, opt);
    CHECK(zero.board_text == pcb.serialize());
    CHECK(zero.skipped.at("B") == "budget");
    opt.budget = 1;
    const auto one = insert_test_points(pcb, opt);
    CHECK(one.access_after == 1);
    CHECK(one.skipped.at("C") == "budget");
    CHECK(read_kicad_pcb(one.board_text).segments.size() == 1);
}

TEST_CASE("Three inaccessible nets get independent legal pads and connected stubs", "[test_point265]") {
    const auto pcb = board(a + b + c);
    auto opt = enabled();
    const auto r = insert_test_points(pcb, opt);
    REQUIRE(r.added.size() == 3);
    CHECK(r.access_before == 0);
    CHECK(r.access_after == 3);
    CHECK(r.skipped.empty());
    const auto out = read_kicad_pcb(r.board_text);
    REQUIRE(out.footprints.size() == 6);
    REQUIRE(out.segments.size() == 3);
    CHECK(audit_test_access(out).no_access.empty());
    CHECK(grade_kicad_pcb(out).drc_violations == 0);
    CHECK(grade_kicad_pcb(out).routed_connections == 3);
    for (const auto& [net, t] : r.added) {
        REQUIRE(out.pads_on_net(net).size() == 2);
        const auto& pad = *out.pads_on_net(net).back();
        CHECK(pad.pad_type == "smd");
        CHECK(pad.pad_shape == "circle");
        CHECK(pad.size_um.x == opt.profile.min_diameter_um);
        CHECK_FALSE(pad.uuid.empty());
        CHECK(out.find_footprint(pad.footprint_ref)->library_id.find(':') == std::string::npos);
        CHECK(t.kind == ProbeKind::TestPad);
        REQUIRE(out.segments_on_net(net).size() == 1);
        const auto& stub = *out.segments_on_net(net).front();
        CHECK(stub.layer == t.side);
        CHECK(stub.length_um() <= opt.max_stub_um);
        CHECK(norm(stub.start_um - out.pads_on_net(net).front()->position_um) == 0);
        CHECK(norm(stub.end_um - pad.position_um) == 0);
        for (const auto& [other, u] : r.added)
            if (net != other) CHECK(norm(t.position_um - u.position_um) >= opt.profile.min_pitch_um);
    }
    const auto body = Shape::rect(11500, 4500, 12500, 5500);
    for (const auto& s : r.candidates.at("C")) CHECK(dist_point_shape(s.end_um, body) >= 2540);
    CHECK(insert_test_points(out, opt).board_text == r.board_text);
    opt.threads = 4;
    CHECK(insert_test_points(pcb, opt).board_text == r.board_text);
    // Preserve the supplied prefix verbatim. Only the new records can be byte-compared.
    const auto reversed = insert_test_points(board(c + b + a), opt);
    CHECK(reversed.board_text.substr(pcb.raw_text.size() - 1) == r.board_text.substr(pcb.raw_text.size() - 1));
}

TEST_CASE("Net restrictions take precedence over the budget", "[test_point265]") {
    auto opt = enabled();
    opt.high_speed.insert("A");
    opt.high_voltage.insert("B");
    opt.do_not_probe.insert("C");
    const auto pcb = board(a + b + c);
    const auto r = insert_test_points(pcb, opt);
    CHECK(r.skipped.at("A") == "high_speed");
    CHECK(r.skipped.at("B") == "high_voltage");
    CHECK(r.skipped.at("C") == "do_not_probe");
    CHECK(r.board_text == pcb.serialize());
}

TEST_CASE("An existing probe stays selected and its reference stays unique", "[test_point265]") {
    const auto pcb = board(a + R"((footprint "L:TP" (layer F.Cu) (at 6 5) (property Reference "TP1")
        (pad 1 smd circle (at 0 0) (size 1 1) (layers F.Cu F.Mask) (net 2))))");
    const auto r = insert_test_points(pcb, enabled());
    CHECK(r.access_before == 1);
    CHECK(r.access_after == 2);
    CHECK(r.added.at("A").id == "TP2.1");
    for (const auto& s : r.candidates.at("A")) CHECK(norm(s.end_um - Vec2{6000, 5000}) >= 2540);
    CHECK(r.skipped.at("C") == "no_free_area");
}

TEST_CASE("A back probe uses named nets, the mask margin and a via anchor", "[test_point265]") {
    const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20260206) (generator "test")
        (layers (0 "F.Cu" signal) (2 "B.Cu" signal)) (setup (pad_to_mask_clearance -0.05))
        (via (at 8 8) (size 0.5) (drill 0.25) (layers F.Cu B.Cu) (net "A B"))
        )" + outline + ")");
    auto opt = enabled();
    opt.profile.side = "B.Cu";
    opt.profile.min_diameter_um = 1000;
    const auto r = insert_test_points(pcb, opt);
    REQUIRE(r.added.size() == 1);
    CHECK(r.added.at("A B").side == "B.Cu");
    const auto out = read_kicad_pcb(r.board_text);
    REQUIRE(out.find_pad("TP1", "1"));
    CHECK(out.find_pad("TP1", "1")->size_um.x == 1100);
    CHECK(out.segments.front().net_name == "A B");
    CHECK(out.segments.front().layer == "B.Cu");
    opt.profile.side = "F.Cu";
    CHECK(insert_test_points(out, opt).added.at("A B").side == "F.Cu");
}

TEST_CASE("The complete trial is discarded on rejection, even after a success", "[test_point265]") {
    auto opt = enabled();
    opt.candidates_per_net = 1;
    const auto pcb = board(a + b);
    int calls = 0;
    opt.accept_trial = [&](const auto& before, const auto& trial) {
        ++calls;
        CHECK(trial.segments.size() == before.segments.size() + 1);
        CHECK(trial.footprints.size() == before.footprints.size() + 1);
        return false;
    };
    const auto rejected = insert_test_points(pcb, opt);
    CHECK(calls == 2);
    CHECK(rejected.skipped.at("A") == "trial_rejected");
    CHECK(rejected.board_text == pcb.serialize());
    opt.accept_trial = [](const auto& before, const auto&) { return before.segments.empty(); };
    const auto partial = insert_test_points(pcb, opt);
    opt.accept_trial = {};
    opt.budget = 1;
    CHECK(partial.board_text == insert_test_points(pcb, opt).board_text);
    CHECK(partial.access_after == 1);
}

TEST_CASE("An open connection requires a complete reservation and keeps its path", "[test_point265]") {
    const auto pcb = board(a + R"((footprint "L:P" (layer F.Cu) (at 6.5 2) (property Reference "J1")
        (pad 1 smd circle (at 0 0) (size 0.4 0.4) (layers F.Cu F.Mask) (net 2))
        (pad 2 smd circle (at 0 6) (size 0.4 0.4) (layers F.Cu F.Mask) (net 2))))");
    auto opt = enabled();
    opt.high_voltage.insert("B");
    opt.max_stub_um = 12000;
    opt.candidates_per_net = 1;
    CHECK(insert_test_points(pcb, opt).skipped.at("A") == "unreserved_connection");
    auto& path = opt.open_paths.emplace_back();
    path.start_um = {6500, 2000};
    path.end_um = {6500, 8000};
    path.layer = "F.Cu";
    path.net_name = "B";
    path.width_um = 200;
    const auto fail = insert_test_points(pcb, opt);
    CHECK(fail.skipped.at("A") == "open_path");
    CHECK(fail.board_text == pcb.serialize());
    opt.candidates_per_net = 2;
    const auto pass = insert_test_points(pcb, opt);
    REQUIRE(pass.added.size() == 1);
    CHECK(pass.added.at("A").position_um.x < 5000);
    CHECK(read_kicad_pcb(pass.board_text).segments.size() == 1);
    path.width_um = 0;
    CHECK_THROWS_AS(insert_test_points(pcb, opt), std::invalid_argument);
}

TEST_CASE("A foreign track can block just the stub or just the pad", "[test_point265]") {
    const auto pcb = board(a + R"((segment (start 6.5 2) (end 6.5 8) (width 0.2) (layer F.Cu) (net 2)))");
    auto opt = enabled();
    opt.high_speed.insert("B");
    opt.candidates_per_net = 1;
    for (const double length : {12000, 6000}) {
        opt.max_stub_um = length;
        const auto fail = insert_test_points(pcb, opt);
        CHECK(fail.board_text == pcb.serialize());
        CHECK(fail.skipped.at("A") == "no_free_area");
    }
    opt.high_speed.clear();
    opt.high_speed.insert("A");
    CHECK(insert_test_points(pcb, opt).added.contains("B"));
}

TEST_CASE("Reject an incomplete outline, cutout, keepout, narrow track or short reach", "[test_point265]") {
    auto opt = enabled();
    opt.candidates_per_net = 1;
    CHECK(insert_test_points(board(a, ""), opt).skipped.at("A") == "incomplete_outline");
    const auto cut = board(a, outline + "(gr_rect (start 5.7 4) (end 6.3 6) (layer Edge.Cuts))");
    CHECK(insert_test_points(cut, opt).board_text == cut.raw_text);
    const auto keep = board(a + R"((zone (net 0) (layer F.Cu) (keepout (tracks not_allowed) (pads not_allowed))
        (polygon (pts (xy 5.8 4) (xy 6.2 4) (xy 6.2 6) (xy 5.8 6)))))");
    CHECK(insert_test_points(keep, opt).board_text == keep.raw_text);
    opt.rules.board_rules.min_track_width_um = 300;
    CHECK(insert_test_points(board(a), opt).added.empty());
    opt.rules = {};
    opt.max_stub_um = 200;
    CHECK(insert_test_points(board(a), opt).added.empty());
    opt.max_stub_um = -1;
    CHECK_THROWS_AS(insert_test_points(board(a), opt), std::invalid_argument);
}

TEST_CASE("Copper graphics, arc copper, and drill holes block a candidate", "[test_point265]") {
    auto opt = enabled();
    opt.candidates_per_net = 1;
    opt.high_speed.insert("B");
    for (const auto* item : {
             R"((gr_line (start 6 4) (end 6 6) (stroke (width 0.1) (type solid)) (layer F.Cu)))",
             R"((arc (start 7 4) (mid 6 5) (end 7 6) (width 0.1) (layer F.Cu) (net 2)))",
             R"((footprint "L:Hole" (layer F.Cu) (at 6 5) (property Reference "H1")
                  (pad "" np_thru_hole circle (at 0 0) (size 0.6 0.6) (drill 0.6) (layers *.Cu *.Mask))))"}) {
        CAPTURE(item);
        const auto pcb = board(a + item);
        const auto r = insert_test_points(pcb, opt);
        CHECK(r.skipped.at("A") == "no_free_area");
        CHECK(r.board_text == pcb.raw_text);
    }
}

TEST_CASE("A trial on an isolated track must not leave an open test pad", "[test_point265]") {
    const auto pcb = board(a + R"((segment (start 2 10) (end 2 12) (width 0.2) (layer F.Cu) (net 1)))");
    auto opt = enabled();
    opt.candidates_per_net = 1;
    const auto r = insert_test_points(pcb, opt);
    REQUIRE(r.candidates.at("A").size() == 1);
    CHECK(r.skipped.at("A") == "trial_rejected");
    CHECK(r.board_text == pcb.raw_text);
}

}  // namespace
