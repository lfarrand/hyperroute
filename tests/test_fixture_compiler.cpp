// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/fixture_compiler.hpp"
#include "kr/cli.hpp"
#include "kr/gui_options.hpp"
#include "kr/place_route_loop.hpp"
#include "route_checks.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cstdlib>
#include <fstream>
#include <sstream>

namespace {
using namespace kr;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

std::string dense(bool holes = true, bool points = true, std::string side = "B") {
    std::ostringstream s;
    s << R"((kicad_pcb (version 20240108) (general (thickness 0.8))
(layers (0 "F.Cu" signal) (1 "In1.Cu" power) (2 "In2.Cu" power) (31 "B.Cu" signal) (44 "Edge.Cuts" user))
(gr_rect (start 0 0) (end 64 64) (layer "Edge.Cuts"))
)";
    for (int i = 1; i <= 64; ++i)
        s << "(net " << i << " \"N" << i << "\")\n";
    if (points)
        for (int i = 0; i < 64; ++i)
            s << "(footprint \"HyperRoute_TestPoint\" (layer \"" << side << ".Cu\") (at " << 11 + i % 8 * 6 << ' '
              << 11 + i / 8 * 6 << ") (property \"Reference\" \"TP" << i + 1
              << "\") (pad \"1\" smd circle (at 0 0) (size 1 1) (layers \"" << side << ".Cu\" \"" << side
              << ".Mask\") (net " << i + 1 << " \"N" << i + 1 << "\")))\n";
    if (holes)
        for (int i = 0; i < 2; ++i)
            s << "(footprint \"MountingHole\" (layer \"F.Cu\") (at " << 6 + i * 52
              << " 32) (property \"Reference\" \"H" << i + 1
              << "\") (pad \"\" np_thru_hole circle (at 0 0) (size 3 3) (drill 3) (layers \"*.Cu\" "
                 "\"*.Mask\")))\n";
    for (int i = 0; i < 16; ++i)
        s << "(footprint \"MLCC\" (layer \"F.Cu\") (at " << 26 + i % 4 * 4 << ' ' << 26 + i / 4 * 4
          << ") (property \"Reference\" \"C" << i + 1 << "\") (property \"EnclosureBody\" \"2 1 1\")"
          << " (pad \"1\" smd rect (at -0.7 0) (size 0.6 1) (layers \"F.Cu\" \"F.Mask\") (net 1 \"N1\"))"
          << " (pad \"2\" smd rect (at 0.7 0) (size 0.6 1) (layers \"F.Cu\" \"F.Mask\") (net 2 \"N2\")))\n";
    return s.str() + ")";
}

std::string bytes(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    REQUIRE(in.good());
    return {std::istreambuf_iterator<char>(in), {}};
}

TEST_CASE("972 checks all loads and every header connection", "[fixture972]") {
    auto dut = read_kicad_pcb(dense());
    REQUIRE(dut.copper_layer_names().size() == 4);
    auto design = design_fixture(dut);
    auto& a = design.load;
    REQUIRE(a.contacts.size() == 64);
    REQUIRE(a.strain_ue.size() == 16);
    CHECK(a.initial_peak_ue >= 500);
    CHECK(a.peak_ue < 500);
    CHECK(a.peak_ue > 400);
    CHECK(a.min_force_n >= .65);
    CHECK(a.fingers.size() > 4);
    REQUIRE(a.reactions_n.size() == a.fingers.size());
    double force = 0;
    for (double reaction : a.reactions_n) {
        CHECK(reaction >= 0);
        force += reaction;
    }
    for (auto& p : a.contacts)
        force -= p.force_n;
    CHECK(std::abs(force) < 1e-6);
    for (auto& [ref, strain] : a.strain_ue) {
        REQUIRE(strain > 0);
        CHECK(strain < 500);
        auto centre = dut.find_footprint(ref)->position_um * .001;
        for (auto p : a.fingers) {
            auto delta = p - centre;
            CHECK((std::abs(delta.x) > 2.25 || std::abs(delta.y) > 1.75));
        }
    }
    auto pcb = read_kicad_pcb(design.carrier);
    auto board = build_router_board_from_kicad_pcb(pcb, extract_placement_board(pcb), nullptr, 200, 220);
    RouteResult route;
    route.nets.resize(board.nets.size());
    REQUIRE_FALSE(pcb.segments.empty());
    auto up = [](Vec2 p) { return Vec2{p.x, -p.y}; };
    for (auto& track : pcb.segments) {
        auto& net = route.nets.at(size_t(board.net_index(track.net_name)));
        net.wires.push_back(
            {board.layer_index(track.layer), track.width_um, {up(track.start_um), up(track.end_um)}});
    }
    for (auto& via : pcb.vias)
        route.nets.at(size_t(board.net_index(via.net_name))).vias.push_back({0, up(via.position_um)});
    CHECK(verify_routes(board, route, {}).empty());
    for (size_t i = 0; i < a.contacts.size(); ++i) {
        auto& p = a.contacts[i];
        CHECK(p.force_n == Catch::Approx(.8 * (1.5 - p.deflection_mm)));
        CHECK(p.force_n >= .65);
        auto socket = pcb.find_footprint("P" + std::to_string(i + 1));
        auto header = pcb.find_footprint("J" + std::to_string(p.header));
        REQUIRE(socket);
        REQUIRE(header);
        CHECK(norm(socket->position_um * .001 - p.mm) < 1e-7);
        CHECK(socket->pads.at(0).net_name == header->pads.at(size_t(p.pin - 1)).net_name);
    }
    int connected = 0;
    for (size_t i = 0; i < board.nets.size(); ++i)
        if (board.nets[i].pads.size() == 2) {
            CHECK(krtest::copper_connected(board, route, int(i)));
            ++connected;
        }
    CHECK(connected == 64);
    REQUIRE(design.plates.size() == 3);
    for (auto& [name, solid] : design.plates) {
        auto v = ParametricEnclosureAuthor::verify(solid.body().mesh);
        CHECK(v.valid());
        CHECK(v.boundary_edges == 0);
        CHECK(v.non_manifold_edges == 0);
        CHECK(v.volume_mm3 > 0);
        CHECK(v.euler == (name == "presser" ? -2 : -130));
        CHECK(solid.export_bytes(EnclosureFormat::Step).find("MANIFOLD_SOLID_BREP") != std::string::npos);
        CHECK(solid.export_bytes(EnclosureFormat::ThreeMF).find("<triangles>") != std::string::npos);
    }
    for (int threads : {1, 4}) {
        FixtureOptions o;
        o.threads = threads;
        auto again = design_fixture(dut, o);
        CHECK((again.proof == design.proof));
        CHECK((again.carrier == design.carrier));
        for (auto& [name, solid] : design.plates)
            for (auto format : {EnclosureFormat::Step, EnclosureFormat::ThreeMF}) {
                bool same = solid.export_bytes(format) == again.plates.at(name).export_bytes(format);
                CHECK(same);
            }
    }
}

TEST_CASE("972 refuses missing inputs, collisions and overload", "[fixture972]") {
    REQUIRE_THROWS_WITH(solve_fixture(read_kicad_pcb(dense(false))), ContainsSubstring("tooling"));
    REQUIRE_THROWS_WITH(solve_fixture(read_kicad_pcb(dense(true, false))), ContainsSubstring("test points"));
    auto dut = read_kicad_pcb(dense());
    FixtureOptions o;
    o.max_fingers = 4;
    REQUIRE_THROWS_WITH(solve_fixture(dut, o), ContainsSubstring("500 ue"));
    o.fixed_fingers = {{4, 4}, {4, 60}, {60, 60}, {60, 4}};
    REQUIRE_THROWS_WITH(solve_fixture(dut, o), ContainsSubstring("500 ue"));
    o.fixed_fingers[0] = {28, 28};
    auto blocked = dense();
    blocked.replace(blocked.find("26 26"), 5, "28 28");
    REQUIRE_THROWS_WITH(solve_fixture(read_kicad_pcb(blocked), o), ContainsSubstring("keepout"));
    o.fixed_fingers.clear();
    o.min_force_n = 1.2;
    o.young_mpa = 200000;
    REQUIRE_THROWS_WITH(solve_fixture(dut, o), ContainsSubstring("minimum force"));
    o.travel_mm = 0;
    REQUIRE_THROWS_WITH(solve_fixture(dut, o), ContainsSubstring("spring"));
    auto missing = dense();
    missing.replace(missing.find("EnclosureBody"), 13, "WrongField");
    REQUIRE_THROWS_WITH(solve_fixture(read_kicad_pcb(missing)), ContainsSubstring("Missing body"));
    auto masked = dense();
    masked.replace(masked.find("B.Mask"), 6, "B.Paste");
    REQUIRE_THROWS_WITH(solve_fixture(read_kicad_pcb(masked)), ContainsSubstring("mask opening"));
    auto front = dense(true, true, "F");
    REQUIRE_THROWS_WITH(solve_fixture(read_kicad_pcb(front)), ContainsSubstring("Probe hits"));
    auto marked = dense();
    marked.replace(marked.find("TP1"), 3, "X1");
    marked.replace(marked.find("HyperRoute_TestPoint"), 20, "Contact");
    marked.insert(marked.find("(size 1 1)"), "(property pad_prop_testpoint) ");
    REQUIRE(solve_fixture(read_kicad_pcb(marked)).contacts.front().reference == "X1");
    auto height = dense();
    auto pos = height.find("(property \"EnclosureBody\"");
    height.replace(
        pos, height.find(')', pos) - pos + 1,
        R"((property "Height" "1 mm") (fp_rect (start -1 -0.5) (end 1 0.5) (layer "F.CrtYd") (width 0.1)))");
    CHECK(solve_fixture(read_kicad_pcb(height)).peak_ue < 500);
}

TEST_CASE("972 requires a complete KiCad check of the carrier", "[fixture972]") {
    std::string valid =
        R"({"kicad_version":"10.0.9","source":"carrier.kicad_pcb","included_severities":["error","warning","exclusion"],"violations":[],"unconnected_items":[]})";
    CHECK_NOTHROW(check_fixture_drc(valid));
    for (auto key : {"violations", "unconnected_items"}) {
        auto fail = valid;
        fail.insert(fail.find('[', fail.find(key)) + 1, "{}");
        CHECK_THROWS_WITH(check_fixture_drc(fail), ContainsSubstring(key));
    }
    CHECK_THROWS(check_fixture_drc("bad"));
    valid.replace(valid.find("10.0.9"), 6, "10.0.8");
    CHECK_THROWS(check_fixture_drc(valid));
}

TEST_CASE("972 accepts only the fixture command and thread count", "[fixture972]") {
    std::ostringstream out, err;
    std::vector<std::string> args{"--pcb-in", "missing.kicad_pcb", "--compile-fixture", "dir"};
    CHECK(run_cli(args, out, err) == kExitError);
    CHECK(run_cli({"--compile-fixture", "dir"}, out, err) == kExitUsage);
    args.insert(args.end(), {"--threads", "4x"});
    CHECK(run_cli(args, out, err) == kExitUsage);
    args.insert(args.end(), {"--pcb-out", "other.kicad_pcb"});
    CHECK(run_cli(args, out, err) == kExitUsage);
    GuiOptionState state;
    state.set_string("compile_fixture", "dir");
    CHECK(gui_has_validation_errors(gui_validate_state(state)));
    state.set_string("pcb_in", "dut.kicad_pcb");
    CHECK_FALSE(gui_has_validation_errors(gui_validate_state(state)));
}

TEST_CASE("972 checks the carrier with local KiCad before publication", "[fixture972][.live]") {
    auto root = std::getenv("KR_FIXTURE_TEST_DIR");
    if (!root) SKIP("Set KR_FIXTURE_TEST_DIR to a new test directory.");
    fs::path dir(root);
    REQUIRE(fs::create_directory(dir));
    auto board = dir / "dut.kicad_pcb";
    std::ofstream(board, std::ios::binary) << dense();
    auto target = dir / "result";
    std::ostringstream out, err;
    auto code =
        run_cli({"--compile-fixture", target.string(), "--threads", "4", "--pcb-in", board.string()}, out, err);
    INFO(err.str());
    REQUIRE(code == kExitOk);
    CHECK_NOTHROW(check_fixture_drc(bytes(target / "drc.json")));
    CHECK(bytes(target / "proof.tsv").find("TP64") != std::string::npos);
    for (auto base : {"guide", "probe", "presser"})
        for (auto ext : {".3mf", ".step"})
            CHECK(fs::file_size(target / (std::string(base) + ext)) > 1000);
    CHECK_THROWS(compile_fixture(read_kicad_pcb(dense()), target));
}
} // namespace
