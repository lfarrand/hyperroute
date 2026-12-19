// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <limits>
#include <sstream>

#include "fixtures.hpp"
#include "kr/board_input.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"

using namespace kr;
using Catch::Matchers::ContainsSubstring;

namespace {
using F = InputFact;
using Op = InputOperation;
using S = InputState;

krtest::BoardSpec two_pads() {
    krtest::BoardSpec s;
    s.comps = {{"SMD1", "A", 4000, 5000}, {"SMD1", "B", 16000, 5000}};
    s.nets = {{"SIG", {"A-1", "B-1"}}};
    return s;
}

bool allowed(const Board& board, Op op) {
    return eligibility(board.input.value(), op).allowed();
}
}  // namespace

TEST_CASE("input: the DSN projection routes and writes the same session", "[board_input]") {
    auto spec = two_pads();
    spec.with_via = false;
    const auto text = krtest::make_dsn(spec);
    const auto model = read_dsn_input(text, "fixture.dsn");
    const auto& board = model.board;
    REQUIRE(board.input);
    CHECK(board.input->version == 1);
    CHECK(board.input->unit == "um");
    CHECK_FALSE(board.input->y_down);
    CHECK(board.input->precision_um == 0.1);
    CHECK(board.input->source.name == "fixture.dsn");
    CHECK(board.input->source.sha256 == input_sha256(text));
    CHECK(input_sha256("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    REQUIRE(std::get<SNode>(model.records).find("network"));
    CHECK(allowed(board, Op::Inspect));
    CHECK(allowed(board, Op::Connectivity));
    CHECK_FALSE(allowed(board, Op::Thermal));
    REQUIRE(allowed(board, Op::Route));
    auto session = [](const Board& b) {
        RouterOptions o;
        o.threads = 1;
        auto r = route_board(b, o);
        REQUIRE(r.nets.at(0).complete());
        CHECK(krtest::copper_connected(b, r, 0));
        CHECK(verify_routes(b, r, o).empty());
        std::ostringstream os;
        write_ses(os, b, r, "test.ses", "test.dsn");
        return os.str();
    };
    CHECK(session(board) == session(read_dsn(text)));
}

TEST_CASE("input: a missing fact disables only the affected operations", "[board_input]") {
    auto facts = read_dsn(krtest::make_dsn(two_pads())).input.value();
    facts.states[F::Materials] = S::Supplied;
    facts.supplements.push_back({"material.txt", input_sha256("Cu"), "F.Cu"});
    CHECK(facts.supplements.front().scope == "F.Cu");
    CHECK(eligibility(facts, Op::Thermal).allowed());
    for (auto fact : {F::Geometry, F::Layers, F::Units, F::Nets, F::Spans, F::Outline, F::Locks,
                      F::Rules, F::Fills, F::Materials}) {
        auto incomplete = facts;
        incomplete.states.erase(fact);
        CHECK(eligibility(incomplete, Op::Inspect).allowed());
        for (auto op : {Op::Connectivity, Op::Thermal, Op::Route}) {
            CAPTURE(fact, op);
            const auto result = eligibility(incomplete, op);
            const bool route_only = fact == F::Locks || fact == F::Rules;
            const bool needed = op == Op::Route ? fact != F::Materials && fact != F::Fills :
                                op == Op::Connectivity ? !route_only && fact != F::Materials && fact != F::Outline :
                                !route_only;
            REQUIRE(result.allowed() == !needed);
            if (needed) {
                REQUIRE(result.reasons.size() == 1);
                CHECK(result.reasons[0].fact == fact);
                CHECK(result.reasons[0].state == S::Absent);
                CHECK_FALSE(std::string(refusal_code(fact)).empty());
            }
        }
    }
    facts.version = 2;
    CHECK_FALSE(eligibility(facts, Op::Route).allowed());
}

TEST_CASE("input: physical pads and plane windows survive record order changes", "[board_input]") {
    auto s = two_pads();
    s.extra_library = "(image DUP (pin Rect[T]Pad_800x1000_um 1 0 0) (pin Rect[T]Pad_800x1000_um 1 2000 0))";
    s.comps = {{"DUP", "A", 4000, 5000}, {"SMD1", "B", 4000, 5000, "back"}, {"SMD1", "X", 40000, 5000}};
    s.extra_structure = "(plane SIG (polygon B.Cu 0 0 0 20000 0 20000 10000 0 10000)"
                        " (window (polygon B.Cu 0 500 500 900 500 900 900 500 900)))";
    auto collect = [](const Board& board) {
        REQUIRE(board.pads.size() == 4);
        CHECK(board.nets.at(0).pads.size() == 3);
        REQUIRE(board.planes.at(0).windows.size() == 1);
        CHECK(board.planes[0].windows[0].at(2).x == 900);
        CHECK_FALSE(allowed(board, Op::Connectivity));
        CHECK(allowed(board, Op::Route));

        for (const auto& pad : board.pads) {
            if (pad.ref == "X") CHECK(board.pad_place(pad) == PadPlace::Outside);
            if (pad.ref == "B") CHECK(pad.on_layer(1));
            if (pad.ref == "A") CHECK(pad.on_layer(0));
        }
    };
    const auto first = read_dsn_input(krtest::make_dsn(s), "first");
    std::reverse(s.comps.begin(), s.comps.end());
    const auto second = read_dsn_input(krtest::make_dsn(s), "second");
    collect(first.board);
    collect(second.board);
    CHECK(first.reference_pads() == second.reference_pads());
    CHECK(first.board.input->source.sha256 != second.board.input->source.sha256);
}

TEST_CASE("input: a partial reader cannot start the router or write copper", "[board_input]") {
    auto s = two_pads();
    std::string code;
    SECTION("wire with a lost lock") {
        s.wiring = "(wire (path F.Cu 200 1000 1000 2000 1000) (net SIG) (locked yes))";
        code = "input.locks";
    }
    SECTION("class with an unsupported rule") {
        s.classes = "(class C SIG (rule (width 300) (clearance 800 (type wire_via))))";
        code = "preflight.rules";
    }
    SECTION("missing class via") {
        s.classes = "(class C SIG (circuit (use_via missing)))";
        code = "preflight.rules";
    }
    SECTION("lost span") {
        s.wiring = "(via missing 3000 1000 (net SIG))";
        code = "input.spans";
    }
    SECTION("lost shape") {
        s.extra_structure = "(keepout K (ellipse F.Cu 100 200))";
        code = "input.geometry";
    }
    SECTION("conflicting net assignment") {
        s.nets.push_back({"OTHER", {"A-1"}});
        code = "input.nets";
    }
    SECTION("unknown existing net") {
        s.wiring = "(wire (path F.Cu 200 1000 1000 2000 1000) (net missing))";
        code = "input.nets";
    }
    const Board board = read_dsn(krtest::make_dsn(s));
    REQUIRE(allowed(board, Op::Inspect));
    CHECK_FALSE(allowed(board, Op::Route));
    if (code == "input.locks" || code == "preflight.rules") CHECK(allowed(board, Op::Connectivity));
    RouterOptions o;
    bool started = false;
    o.on_checkpoint = [&](const auto&, const auto&, int) { started = true; };
    o.checkpoint = true;
    CHECK_THROWS_WITH(route_board(board, o), ContainsSubstring(code));
    CHECK_FALSE(started);
    RouteResult unsafe;
    unsafe.nets.resize(1);
    std::ostringstream os;
    CHECK_THROWS_WITH(write_ses(os, board, unsafe, "x", "x"), ContainsSubstring(code));
    CHECK(os.str().empty());
}

TEST_CASE("input: bounds apply before expansion and invalid containers cannot return a board", "[board_input]") {
    InputBudget b{20, 1, 4};
    CHECK_THROWS_AS(b.member(20, 19), std::invalid_argument);
    CHECK_THROWS_AS(b.member(21, 21), std::length_error);
    b.member(20, 20);
    CHECK_THROWS_AS(b.member(0, 0), std::length_error);
    CHECK_THROWS_AS(b.expand(2, std::numeric_limits<std::size_t>::max()), std::length_error);
    b.expand(2, 2);
    CHECK(b.primitives == 0);
    CHECK_NOTHROW(check_input_references({{1, 2}, {2}, {}}));
    CHECK_THROWS_WITH(check_input_references({{1}, {0}}), ContainsSubstring("input.cycle"));
    CHECK_THROWS_WITH(check_input_references({{2}, {}}), ContainsSubstring("input.reference"));
    CHECK_THROWS_AS(check_input_references({{1, 1}, {2, 2}, {}}, {20, 1, 12}), std::length_error);
    CHECK_THROWS_AS(read_dsn_input("(pcb x", "bad"), ParseError);
    CHECK_THROWS_AS(read_kicad_input("(kicad_pcb (version 1)", "bad"), ParseError);
    CHECK_THROWS_WITH(read_dsn("(pcb x (unit ?)(structure (layer a)))"), ContainsSubstring("unknown unit"));
    CHECK_THROWS_WITH(read_dsn("(pcb x (structure (layer a)(boundary (rect pcb 0 0 1e40 1))))"),
                      ContainsSubstring("input.geometry"));
    auto unknown = read_dsn_input("(pcb x (unit ?) (structure (layer a)))", "unknown");
    CHECK(allowed(unknown.board, Op::Inspect));
    CHECK_FALSE(allowed(unknown.board, Op::Route));
    CHECK(unknown.board.input->states.at(F::Units) == S::Unknown);
    CHECK(unknown.board.layers.empty());
    auto defaults = read_dsn("(pcb x (structure (layer a) (boundary (rect pcb 0 0 1000 1000))) (network))");
    CHECK(defaults.input->states.at(F::Units) == S::Defaulted);
    CHECK(defaults.input->states.at(F::Rules) == S::Defaulted);
    CHECK(allowed(defaults, Op::Route));
}

TEST_CASE("input: native records keep identity, locks, stack and actual fill separate", "[board_input]") {
    const std::string text = R"((kicad_pcb (version 20260101)
        (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
        (net 1 "SIG")
        (footprint "Lib:X" (layer "B.Cu") (at 4 5) (uuid "part") (attr smd dnp)
          (property "Reference" "U1") (property "Power" "1 W")
          (pad "1" smd rect (at 0 0) (size 1 2) (layers "B.Cu") (net 1 "SIG") (uuid "pad")))
        (segment (start 4 5) (end 6 5) (width 0.2) (layer "B.Cu") (net 1) (locked yes) (uuid "trace"))
        (via (at 6 5) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1) (uuid "via"))
        (zone (net 1) (layer "F.Cu") (uuid "pour")
          (polygon (pts (xy 0 0) (xy 10 0) (xy 10 10)))
          (filled_polygon (layer "F.Cu") (pts (xy 1 1) (xy 9 1) (xy 9 9))))))";
    auto model = read_kicad_input(text, "board.kicad_pcb");
    const auto& pcb = std::get<KiCadPcb>(model.records);
    CHECK(pcb.write_with_edits({}) == text);
    CHECK(model.board.input->y_down);
    CHECK(model.board.input->source.sha256 == input_sha256(text));
    CHECK(pcb.footprints.at(0).pads.at(0).uuid == "pad");
    CHECK(model.reference_pads().at(0).source_id == "pad");
    CHECK(model.reference_pads().at(0).x_um == 4000);
    CHECK(pcb.segments.at(0).locked);
    CHECK(pcb.vias.at(0).span_layers.size() == 2);
    CHECK(pcb.zones.at(0).filled_polygons.at(0).pts_um.at(0).x == 1000);
    CHECK(allowed(model.board, Op::Inspect));
    CHECK(allowed(model.board, Op::Connectivity));
    CHECK_FALSE(allowed(model.board, Op::Thermal));
    CHECK_FALSE(allowed(model.board, Op::Route));
    CHECK_THROWS_AS(route_board(model.board, {}), std::invalid_argument);
}

TEST_CASE("input: explicit supplements keep their scope and do not cancel an unrelated loss", "[board_input]") {
    auto spec = two_pads();
    spec.classes = "(class C SIG (rule (width 300) (clearance 270) (length 700)))";
    auto text = krtest::make_dsn(spec);
    text.insert(text.find("(host_cad"), R"DSN((constant HR_PAD_V1_uuid "(100 - (circle 0 50 60 70))"))DSN");
    const auto board = read_dsn(text);
    REQUIRE(board.input->supplements.size() == 1);
    const auto& supplement = board.input->supplements.front();
    CHECK(supplement.sha256 == input_sha256(text));
    CHECK(supplement.scope == "HR_PAD_V1 local pad clearances");
    CHECK(board.pad_clearances.at(0).uuid == "uuid");
    CHECK(board.nets.at(0).width == 300);
    CHECK(board.nets.at(0).clearance == 270);
    CHECK_FALSE(allowed(board, Op::Route));
}

TEST_CASE("input: ambiguous keepout rules block routing but preserve connectivity", "[board_input]") {
    for (const char* rules : {"(rule (clearance 10)) (rule (clearance 900))",
                              "(layer_rule F.Cu (rule (clearance 900)))"}) {
        CAPTURE(rules);
        auto spec = two_pads();
        spec.extra_structure = std::string("(keepout K (rect F.Cu 100 100 200 200) ") + rules + ")";
        const auto board = read_dsn(krtest::make_dsn(spec));
        CHECK(allowed(board, Op::Connectivity));
        const auto check = eligibility(board.input.value(), Op::Route);
        REQUIRE_FALSE(check.allowed());
        CHECK(check.reasons.front().fact == F::Rules);
        CHECK(check.reasons.front().object == "K");
        CHECK_THROWS_WITH(require_routing_input(board), ContainsSubstring("preflight.rules"));
    }
}

TEST_CASE("input: validate typed clearance values before checking support", "[board_input]") {
    for (const char* type : {"smd_smd", "wire_via"}) {
        CAPTURE(type);
        auto spec = two_pads();
        spec.classes = std::string("(class C SIG (rule (clearance BAD (type ") + type + "))))";
        CHECK_THROWS_AS(read_dsn(krtest::make_dsn(spec)), ParseError);
    }
}

TEST_CASE("input: an excessive DSN expansion is a parse error", "[board_input]") {
    std::string text = "(pcb demo (unit um) (structure ";
    for (int i = 0; i < 2000; ++i) text += "(layer L" + std::to_string(i) + ")";
    text += "(keepout K (polygon pcb 0 ";
    for (int i = 0; i < 2001; ++i) text += "1 2 ";
    text += "3 4) (window (rect L0 1 1 2 2)))))";
    CHECK_THROWS_AS(read_dsn(text), ParseError);
    CHECK_THROWS_WITH(read_dsn(text), ContainsSubstring("input.limit"));
}

TEST_CASE("input: unsupported scopes and ambiguous declarations fail closed", "[board_input]") {
    auto spec = two_pads();
    for (const char* rule : {"(class_class C D (rule (clearance 500)))",
                             "(class C SIG (rule (width 300) (width 400)))",
                             "(class C SIG (circuit (use_layer F.Cu)))",
                             "(class C SIG (rule (clearance 300 (region R))))",
                             "(class C SIG (rule (clearance 100) (clearance 200)))",
                             "(class C SIG) (class D SIG)"}) {
        CAPTURE(rule);
        spec.classes = rule;
        auto b = read_dsn(krtest::make_dsn(spec));
        CHECK_THROWS_WITH(require_routing_input(b), ContainsSubstring("preflight.rules"));
        CHECK(allowed(b, Op::Connectivity));
    }
    auto facts = read_dsn(krtest::make_dsn(two_pads())).input.value();
    facts.states[F::Locks] = S::Defaulted;
    CHECK_FALSE(eligibility(facts, Op::Route).allowed());
    facts.issues = {{F::Rules, S::Unsupported, "C", "unsupported"}, {F::Nets, S::Unknown, "U", "missing"}};
    const auto first = eligibility(facts, Op::Route);
    std::reverse(facts.issues.begin(), facts.issues.end());
    CHECK(eligibility(facts, Op::Route).reasons == first.reasons);
}

TEST_CASE("input: native positions, spans and fills must be present", "[board_input]") {
    auto check = [](const std::string& record, F fact) {
        const auto input = read_kicad_input("(kicad_pcb (version 20260101) (layers (0 F.Cu signal)"
                                            " (31 B.Cu signal)) (net 1 SIG) " + record + ")", "test");
        REQUIRE(allowed(input.board, Op::Inspect));
        auto reasons = eligibility(*input.board.input, Op::Connectivity).reasons;
        CHECK(std::any_of(reasons.begin(), reasons.end(), [fact](const auto& r) { return r.fact == fact; }));
    };
    check("(segment (width 1) (layer F.Cu) (net 1))", F::Geometry);
    check("(segment (start 0 0) (end 1 1) (width 1) (layer F.Cu))", F::Nets);
    check("(via (at 0 0) (size 0.6) (drill 0.3) (net 1))", F::Spans);
    check("(zone (net 1) (layer F.Cu) (polygon (pts (xy 0 0) (xy 1 0) (xy 1 1))))", F::Fills);
    check("(footprint X (at 0 0) (pad 1 thru_hole circle (at 0 0) (size 1 1) (layers *.Cu)))", F::Spans);
    check("(footprint X (at 0 0) (pad 1 smd rect (size 1 1) (layers F.Cu)))", F::Geometry);
    check("(segment (start 0 0) (end 1 1) (width 1) (layer missing) (net 1))", F::Layers);
}
