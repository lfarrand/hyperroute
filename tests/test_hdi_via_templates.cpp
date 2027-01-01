// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "hdi_template_fixture.hpp"
#include "kicad_drc.hpp"
#include "kr/gui_interactive_router.hpp"
#include "kr/input_sha256.hpp"
#include "route_checks.hpp"
#include "test_environment.hpp"

#include <catch2/generators/catch_generators.hpp>

namespace {
using namespace kr;
using namespace krtest;
using Kind = ViaStructureKind;
const RouteAnchor start{"DATA_P", {8000, 5000}};

struct Files {
    fs::path dir = create_test_directory(fs::temp_directory_path() / "kr-hdi882");
    fs::path file = dir / "board.kicad_pcb";
    GuiDocument doc;
    ~Files() { fs::remove_all(dir); }
    void open(const std::string& text) {
        REQUIRE(std::ofstream(file, std::ios::binary) << text);
        doc.open(file);
    }
    void check_drc() {
        const auto cli = find_kicad_cli();
        if (cli.empty()) {
            REQUIRE_FALSE(require_live_kicad());
            return;
        }
        doc.save();
        const auto output = dir / "report.json";
        REQUIRE(run_cmd_quiet("\"" + cli + "\" pcb drc --all-track-errors --severity-all --format json --output \"" +
                              output.string() + "\" \"" + file.string() + "\"") == 0);
        std::ifstream in(output);
        const std::string report{std::istreambuf_iterator<char>(in), {}};
        INFO(report);
        CHECK(report.find("\"violations\": []") != report.npos);
        CHECK(report.find("\"unconnected_items\": []") != report.npos);
    }
};

TEST_CASE_METHOD(Files, "Preview and place each HDI structure in one document command", "[hdi882]") {
    const int layers = GENERATE(8, 10, 12);
    const auto kind = GENERATE(Kind::StackedMicrovia, Kind::StaggeredMicrovia, Kind::VIPPO,
                               Kind::DifferentialWithReturnVias);
    CAPTURE(layers, kind);
    const bool pair = kind == Kind::DifferentialWithReturnVias;
    const bool stagger = kind == Kind::StaggeredMicrovia;
    const auto original = hdi_fixture(layers, kind);
    open(original);
    std::string hash;
    for (int threads : {1, 4, 1}) {
        GuiInteractiveRouter tool(doc.snapshot(), start, pair, threads);
        auto stamp = tool.preview_vias("F.Cu", "In2.Cu", kind);
        const auto& vias = stamp.edits.add_vias;
        REQUIRE(vias.size() == (pair ? 8 : 2));
        REQUIRE(stamp.edits.add_segments.size() == (stagger ? 1 : 0));
        CHECK(stamp.exit_um.x == (stagger ? 8600 : 8000));
        CHECK(stamp.occupied.front().clearance_um == 300);
        CHECK(vias.front().protection.filled == ViaFeature::Yes);
        CHECK((vias.front().protection.capped == ViaFeature::Yes) == (kind == Kind::VIPPO));
        if (pair) {
            CHECK(vias[2].net_name == "DATA_N");
            CHECK(vias[4].net_name == "GND");
            CHECK(vias[6].net_name == "GND");
            CHECK(vias[4].position_um.y + vias[6].position_um.y == vias[0].position_um.y + vias[2].position_um.y);
        }
        if (stagger) CHECK(stamp.edits.add_segments.front().layer == "In1.Cu");
        CHECK_FALSE(doc.preview());
        CHECK_FALSE(doc.can_undo());
        CHECK(doc.snapshot().design->board == original);
        tool.reject();
        CHECK_THROWS(tool.commit(doc));
        CHECK(tool.preview_vias("F.Cu", "In2.Cu").id == stamp.id);
        tool.commit(doc);
        const auto bytes = doc.snapshot().design->board;
        if (hash.empty()) hash = input_sha256(bytes);
        CHECK(input_sha256(bytes) == hash);
        CHECK_THROWS(tool.commit(doc));
        const auto m = make_native_board_for_routing(read_kicad_input(bytes, "check.kicad_pcb"));
        HdiProfile profile;
        profile.fabricator = "Test";
        profile.max_unqualified_stack = 2;
        profile.min_stagger_um = 500;
        profile.min_capture_ring_um = profile.min_target_ring_um = 100;
        profile.min_wrap_um = 5;
        profile.min_cap_um = profile.max_dimple_um = 10;
        profile.min_resin_percent = 45;
        profile.min_thermal_cycles = 100;
        profile.min_reflows = 6;
        HdiProcess process;
        process.build = HdiBuild::TwoPlusN;
        process.plies.resize(layers - 1, {"1080", 50, true});
        process.standard.copper_filled = true;
        process.standard.wrap_um = 5;
        process.standard.cap_um = 10;
        process.standard.dimple_um = 5;
        const auto audit = audit_pcb_hdi(m.pcb, profile, process);
        for (const auto& finding : audit.findings) FAIL_CHECK(finding.code);
        REQUIRE(audit.interfaces.size() == (pair ? 4 : 1));
        CHECK(audit.interfaces.front().kind == (stagger ? HdiInterfaceKind::Staggered : HdiInterfaceKind::Stacked));
        RouteResult result;
        result.nets.resize(m.board.nets.size());
        for (int i = 0; i < int(result.nets.size()); ++i) CHECK(krtest::copper_connected(m.board, result, i, true));
        CHECK(verify_routes(m.board, result, m.options()).empty());
        doc.undo();
        CHECK_FALSE(doc.can_undo());
        CHECK(input_sha256(doc.snapshot().design->board) == input_sha256(original));
    }
    doc.redo();
    CHECK(input_sha256(doc.snapshot().design->board) == hash);
    check_drc();
}

TEST_CASE("HDI JSON has one form and rejects ambiguous or unsafe limits", "[hdi882]") {
    auto lib = hdi_library();
    const auto bytes = lib.to_json();
    CHECK(HdiViaTemplates::from_json(bytes).to_json() == bytes);
    const auto invalid = [&](std::string a, std::string b) {
        auto text = bytes;
        text.replace(text.find(a), a.size(), b);
        CHECK_THROWS_AS(HdiViaTemplates::from_json(text), std::invalid_argument);
    };
    invalid("2+N+2", "unknown");
    invalid("300000", "0.5");
    invalid("300000", "2147483648");
    invalid("[0,0]", "[1]");
    invalid("400000", "100000");
    invalid("600000", "0");
    invalid("true", "1");
    invalid(R"("presses":2)", R"("presses":1,"presses":2)");
    invalid(R"("presses":2)", R"("presses":0)");
    invalid("step_nm", "skip");
    lib.templates["D"].first_return = {};
    CHECK_THROWS(lib.to_json());
    KiCadPcb board;
    CHECK_THROWS(HdiViaTemplates::from_board(board));
    board.properties = {{"HdiTemplates", bytes}, {"HdiTemplates", bytes}};
    CHECK_THROWS(HdiViaTemplates::from_board(board));
}

TEST_CASE("Resolve every ordered HDI layer pair and refuse a missing laser step", "[hdi882]") {
    auto lib = hdi_library();
    lib.build = HdiBuild::AnyLayer;
    lib.presses = 5;
    for (int layers : {8, 10, 12}) {
        HdiLayerSwitcher engine(layers, lib.build, lib.presses, 300000, lib.width_nm);
        for (int from = 0; from < layers; ++from) {
            for (int to = 0; to < layers; ++to) {
                LayerSwitch q{from, to, {8000000, 5000000}, "S"};
                if (from == to) {
                    CHECK_THROWS(lib.resolve(layers, q));
                    continue;
                }
                CAPTURE(layers, from, to);
                const auto choices = lib.resolve(layers, q);
                const auto stamp = engine.preview(q, choices);
                REQUIRE(stamp);
                const auto steps = static_cast<std::size_t>(std::abs(from - to));
                CHECK(stamp->edits.add_vias.size() == steps);
                CHECK(stamp->id == (steps <= 2 ? "A" : "B"));
                CHECK(stamp->edits.add_segments.size() == (steps <= 2 ? 0 : steps - 1));
                if (steps > 2)
                    CHECK(stamp->exit_um.x == 8000 + (from < to ? 600 : -600) * int(steps - 1));
            }
        }
    }
    LayerSwitch q{0, 3, {}, "S"};
    CHECK_THROWS(lib.resolve(6, q));
    lib.presses = 2;
    CHECK_THROWS(lib.resolve(8, q));
    lib.build = HdiBuild::TwoPlusN;
    CHECK_THROWS(lib.resolve(8, q));
    q.to = 2;
    lib.max_stack = 1;
    q.kind = Kind::StackedMicrovia;
    CHECK(lib.resolve(8, q).empty());
    q.kind.reset();
    CHECK(lib.resolve(8, q).at(0).id == "B");
    lib.min_stagger_nm = 600001;
    CHECK(lib.resolve(8, q).empty());
}

TEST_CASE_METHOD(Files, "A blocked HDI preview cancels the complete pending stamp", "[hdi882]") {
    const auto kind = Kind::StackedMicrovia;
    const auto original = hdi_fixture(8, kind);
    open(original);
    GuiInteractiveRouter tool(doc.snapshot(), start);
    CHECK(tool.preview_vias("F.Cu", "In2.Cu").id == "A");
    SECTION("illegal skip") { CHECK_THROWS(tool.preview_vias("F.Cu", "In3.Cu")); }
    SECTION("invalid layer") { CHECK_THROWS(tool.preview_vias("F.Cu", "Edge.Cuts")); }
    SECTION("not an SMD pad") { CHECK_THROWS(tool.preview_vias("F.Cu", "In2.Cu", Kind::VIPPO)); }
    SECTION("stale revision") { doc.open(file); }
    CHECK_THROWS(tool.commit(doc));
    CHECK_FALSE(doc.can_undo());
    CHECK(doc.snapshot().design->board == original);
}

TEST_CASE_METHOD(Files, "Require both VIPPO permissions and a filled capped stack", "[hdi882]") {
    auto lib = hdi_library();
    bool permit = true;
    SECTION("no IPC-4761 Type VII process") { lib.ipc4761_vii = false; }
    SECTION("board prohibition") { permit = false; }
    auto text = hdi_fixture(10, Kind::VIPPO, lib);
    if (!permit) text.replace(text.find("allow"), 5, "deny");
    open(text);
    GuiInteractiveRouter tool(doc.snapshot(), start);
    CHECK_THROWS(tool.preview_vias("F.Cu", "In2.Cu", Kind::VIPPO));
    CHECK_THROWS(tool.preview_vias("F.Cu", "In2.Cu"));
    CHECK_THROWS(tool.commit(doc));
    CHECK(doc.snapshot().design->board == text);
}

TEST_CASE("Enforce project floors, via policy and drill spacing during HDI preview", "[hdi882]") {
    auto lib = hdi_library();
    Kind kind = Kind::StackedMicrovia;
    KiCadBoardRules rules;
    std::string obstacle;
    bool pad = false;
    SECTION("microvias disabled") { rules.allow_microvias = false; }
    SECTION("drill size") { rules.min_microvia_drill_um = 151; }
    SECTION("annular width") { rules.min_via_annular_width_um = 126; }
    SECTION("pad diameter") { rules.min_microvia_diameter_um = 401; }
    SECTION("via in pad override") { kind = Kind::VIPPO; pad = true; }
    SECTION("dogbone width") { kind = Kind::StaggeredMicrovia; rules.min_track_width_um = 201; }
    SECTION("hole clearance") { kind = Kind::StaggeredMicrovia; rules.min_hole_to_hole_um = 451; }
    SECTION("same net drill") {
        obstacle = R"((via micro (at 8.1 5) (size 0.4) (drill 0.15) (layers "F.Cu" "In1.Cu") (net 1)))";
    }
    SECTION("empty supporting via") {
        obstacle = R"((via micro (at 8 5) (size 0.4) (drill 0.15) (layers "In2.Cu" "In3.Cu") (net 1)))";
    }
    SECTION("antipad on an inner layer") {
        obstacle = R"((net 2 "OTHER") (segment (start 6 5.55) (end 10 5.55) (width 0.2) (layer "In1.Cu") (net 2)))";
    }
    SECTION("plane window is too small") {
        obstacle = R"((net 2 "OTHER")
          (zone (net 2) (net_name "OTHER") (layer "In1.Cu")
            (polygon (pts (xy 7 5.45) (xy 9 5.45) (xy 9 6) (xy 7 6)))))";
    }
    SECTION("an open pad on the same net") {
        obstacle = R"((footprint "Pin" (layer "F.Cu") (at 12 12)
          (property "Reference" "J8") (pad "1" smd circle (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "DATA_P"))))";
    }
    auto text = hdi_fixture(12, kind);
    text.insert(text.rfind(')'), obstacle);
    auto m = make_native_board_for_routing(read_kicad_input(text, "refuse.kicad_pcb"));
    PnsLayout layout{m.board};
    const auto layers = m.pcb.copper_layer_names();
    for (std::size_t i = 0; i < layers.size(); ++i) layout.board.layers[i].name = layers[i];
    if (pad) layout.board.via_span_rules.via_in_pad.enforce = true;
    LayerSwitch q{0, 2, {8000000, 5000000}, "DATA_P", {}, {}, kind};
    CHECK_THROWS_AS(lib.preview(m.pcb, layout, rules, m.options(), q), std::invalid_argument);
    CHECK(m.pcb.raw_text == text);
}

TEST_CASE_METHOD(Files, "Never drop a differential return via", "[hdi882]") {
    auto lib = hdi_library();
    const auto kind = Kind::DifferentialWithReturnVias;
    SECTION("missing reference net") { lib.reference = "VSS"; }
    SECTION("reference net is a signal net") { lib.reference = "DATA_P"; }
    SECTION("one return has no copper") { lib.templates.at("D").first_return.y_nm -= 600000; }
    SECTION("the pair is too narrow") { lib.templates.at("D").mate.y_nm = 600000; }
    auto text = hdi_fixture(8, kind, lib);
    SECTION("an obstacle blocks only the last return") {
        text.insert(text.rfind(')'), R"((net 4 "OTHER")
          (segment (start 6 9.55) (end 10 9.55) (width 0.2) (layer "In1.Cu") (net 4)))");
    }
    open(text);
    GuiInteractiveRouter tool(doc.snapshot(), start, true);
    CHECK_THROWS(tool.preview_vias("F.Cu", "In2.Cu"));
    CHECK_THROWS(tool.commit(doc));
    CHECK(doc.snapshot().design->board == text);
}

TEST_CASE_METHOD(Files, "A smaller local clearance cannot reduce the HDI antipad", "[hdi882]") {
    auto text = hdi_fixture(8, Kind::StackedMicrovia);
    text.insert(text.rfind(')'), R"((net 2 "OTHER")
        (segment (start 6 5.55) (end 10 5.55) (width 0.2) (layer "In1.Cu") (net 2)))");
    std::ofstream(dir / "board.kicad_dru") << R"((version 1)
        (rule "BGA" (constraint clearance (min 0.1mm))))";
    open(text);
    GuiInteractiveRouter tool(doc.snapshot(), start);
    CHECK_THROWS(tool.preview_vias("F.Cu", "In2.Cu", Kind::StackedMicrovia));
    CHECK_FALSE(doc.can_undo());
}

TEST_CASE_METHOD(Files, "Reverse an HDI transition and use the same lands", "[hdi882]") {
    const auto kind = GENERATE(Kind::StaggeredMicrovia, Kind::VIPPO);
    const auto original = hdi_fixture(10, kind);
    open(original);
    GuiInteractiveRouter tool(doc.snapshot(), {"DATA_P", {kind == Kind::VIPPO ? 8000. : 8600., 5000}});
    const auto stamp = tool.preview_vias("In2.Cu", "F.Cu", kind);
    CHECK(stamp.exit_um.x == start.point.x);
    CHECK(stamp.edits.add_vias.front().start_layer == "In1.Cu");
    tool.commit(doc);
    check_drc();
}
}  // namespace
