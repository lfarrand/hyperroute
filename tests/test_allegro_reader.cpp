// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "allegro_fixture_builder.hpp"
#include "kr/allegro_reader.hpp"
#include "kr/board_input.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "kr/via_spans.hpp"
#include "route_checks.hpp"

using namespace kr;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::WithinAbs;

namespace {

using F = InputFact;
using Op = InputOperation;
using S = InputState;

std::filesystem::path fixture_path(const std::string& name) {
    return std::filesystem::path(KR_SOURCE_DIR) / "tests" / "fixtures" / name;
}

std::string read_text_file(const std::filesystem::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    REQUIRE(ifs.good());
    std::ostringstream ss;
    ss << ifs.rdbuf();
    return ss.str();
}

std::vector<std::string> split_pipe(const std::string& line) {
    std::vector<std::string> out;
    std::size_t pos = 0;
    while (pos <= line.size()) {
        const std::size_t next = line.find('|', pos);
        if (next == std::string::npos) {
            out.push_back(line.substr(pos));
            break;
        }
        out.push_back(line.substr(pos, next - pos));
        pos = next + 1;
    }
    return out;
}

bool allowed(const Board& board, Op op) {
    REQUIRE(board.input.has_value());
    return eligibility(*board.input, op).allowed();
}

bool has_reason(const Board& board, Op op, F fact, std::string_view substr) {
    REQUIRE(board.input.has_value());
    const auto el = eligibility(*board.input, op);
    return std::any_of(el.reasons.begin(), el.reasons.end(), [&](const InputIssue& iss) {
        return iss.fact == fact && iss.message.find(substr) != std::string::npos;
    });
}

bool has_zero_copper(const Board& b) {
    return b.layers.empty() && b.pads.empty() && b.nets.empty() && b.vias.empty() &&
           b.fixed_wires.empty() && b.fixed_vias.empty() && b.planes.empty() &&
           b.keepouts.empty() && b.boundaries.empty();
}

}  // namespace

TEST_CASE("allegro: committed multilayer binary fixture matches reference listing and routes headless", "[allegro]") {
    const auto brd_path = fixture_path("allegro-multilayer.brd");
    const auto ref_path = fixture_path("allegro-multilayer.ref.txt");
    REQUIRE(std::filesystem::exists(brd_path));
    REQUIRE(std::filesystem::exists(ref_path));

    // Verify committed binary file matches deterministic spec bytes.
    const std::string committed_bytes = read_text_file(brd_path);
    const std::string expected_bytes = krtest::encode_allegro_brd(krtest::make_asymmetric_multilayer_allegro_spec());
    REQUIRE(committed_bytes == expected_bytes);

    // Load native binary .brd directly from disk (no Cadence, no KiCad).
    const AllegroInput model = read_allegro_file(brd_path.string());
    const Board& board = model.board;
    const AllegroBoard& rec = model.records;

    REQUIRE(board.input.has_value());
    CHECK(board.input->version == 1);
    CHECK(board.input->source.sha256 == input_sha256(committed_bytes));
    CHECK(board.input->unit == "mm");
    CHECK_THAT(board.input->precision_um, WithinAbs(0.1, 1e-9));
    CHECK_FALSE(board.input->y_down);
    CHECK(std::string(brd_dialect_name(rec.dialect)) == "allegro-binary");
    CHECK(std::string(allegro_unit_name(AllegroUnit::Unknown)).empty());

    CHECK(allowed(board, Op::Inspect));
    CHECK(allowed(board, Op::Connectivity));
    CHECK(allowed(board, Op::Thermal));
    REQUIRE(allowed(board, Op::Route));

    // Compare decoded facts line-by-line against committed independent reference listing.
    const std::string ref_text = read_text_file(ref_path);
    std::istringstream ref_ss(ref_text);
    std::string line;
    std::size_t ref_layers = 0, ref_padstacks = 0, ref_comps = 0, ref_pins = 0, ref_nets = 0;
    while (std::getline(ref_ss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        const auto f = split_pipe(line);
        REQUIRE(f.size() >= 2);
        if (f[0] == "META" && f[1] == "REVISION") {
            CHECK(rec.revision_magic == 0x00140E00u);
            CHECK(rec.revision_name == f[3]);
            CHECK_FALSE(rec.big_endian);
        } else if (f[0] == "META" && f[1] == "UNIT") {
            CHECK(rec.unit_name == f[2]);
            CHECK(rec.accuracy == std::stoi(f[3]));
            CHECK_THAT(rec.dbu_to_um, WithinAbs(std::stod(f[4]), 1e-9));
            CHECK_FALSE(rec.y_down);
        } else if (f[0] == "META" && f[1] == "ORIGIN_UM") {
            CHECK_THAT(rec.origin_um.x, WithinAbs(std::stod(f[2]), 1e-6));
            CHECK_THAT(rec.origin_um.y, WithinAbs(std::stod(f[3]), 1e-6));
        } else if (f[0] == "LAYER") {
            REQUIRE(ref_layers < rec.stackup.size());
            const auto& ply = rec.stackup[ref_layers];
            CHECK(ply.copper_index == std::stoi(f[1]));
            CHECK(ply.name == f[2]);
            CHECK_THAT(ply.thickness_um, WithinAbs(std::stod(f[4]), 1e-6));
            CHECK(ply.material == f[5]);
            if (f[3] == "DIELECTRIC") {
                CHECK(ply.kind == AllegroPlyKind::Dielectric);
                CHECK_THAT(ply.er, WithinAbs(std::stod(f[6]), 1e-6));
            }
            ++ref_layers;
        } else if (f[0] == "PADSTACK") {
            auto it = std::find_if(rec.padstacks.begin(), rec.padstacks.end(),
                                   [&](const AllegroPadstack& p) { return p.name == f[1]; });
            REQUIRE(it != rec.padstacks.end());
            CHECK_THAT(it->drill_width_um, WithinAbs(std::stod(f[4]), 1e-6));
            CHECK_THAT(it->drill_height_um, WithinAbs(std::stod(f[5]), 1e-6));
            CHECK(it->start_layer == std::stoi(f[6]));
            CHECK(it->end_layer == std::stoi(f[7]));
            CHECK(it->layers.size() == static_cast<std::size_t>(std::stoul(f[8])));
            ++ref_padstacks;
        } else if (f[0] == "COMP") {
            auto it = std::find_if(rec.components.begin(), rec.components.end(),
                                   [&](const AllegroComponent& c) { return c.refdes == f[1]; });
            REQUIRE(it != rec.components.end());
            CHECK(it->package == f[2]);
            CHECK(it->value == f[3]);
            CHECK_THAT(it->pos_um.x, WithinAbs(std::stod(f[4]), 1e-6));
            CHECK_THAT(it->pos_um.y, WithinAbs(std::stod(f[5]), 1e-6));
            CHECK(it->mirrored == (f[6] == "BOTTOM"));
            CHECK(it->fitted == (f[7] == "FITTED"));
            CHECK(it->fixed == (f[8] == "FIXED"));
            ++ref_comps;
        } else if (f[0] == "PIN") {
            auto it = std::find_if(rec.pins.begin(), rec.pins.end(), [&](const AllegroPin& p) {
                return p.refdes == f[1] && p.pin_number == f[2];
            });
            REQUIRE(it != rec.pins.end());
            CHECK(it->net_name == f[3]);
            CHECK(it->padstack_name == f[4]);
            CHECK_THAT(it->pos_um.x, WithinAbs(std::stod(f[5]), 1e-6));
            CHECK_THAT(it->pos_um.y, WithinAbs(std::stod(f[6]), 1e-6));
            ++ref_pins;
        } else if (f[0] == "NET") {
            auto it = std::find_if(rec.nets.begin(), rec.nets.end(),
                                   [&](const AllegroNet& n) { return n.name == f[1]; });
            REQUIRE(it != rec.nets.end());
            CHECK(it->net_class == f[2]);
            CHECK_THAT(it->width_um, WithinAbs(std::stod(f[3]), 1e-6));
            CHECK_THAT(it->clearance_um, WithinAbs(std::stod(f[4]), 1e-6));
            CHECK_THAT(it->plane_clearance_um, WithinAbs(std::stod(f[5]), 1e-6));
            ++ref_nets;
        } else if (f[0] == "PLANE") {
            REQUIRE(board.planes.size() == 1);
            CHECK(board.layers[static_cast<std::size_t>(board.planes[0].layer)].name == f[2]);
            CHECK(board.planes[0].windows.size() == 1);
        } else if (f[0] == "LOCKED_TRACK") {
            auto it = std::find_if(rec.segments.begin(), rec.segments.end(),
                                   [&](const AllegroClineSeg& sg) { return sg.net_name == f[1] && sg.fixed; });
            REQUIRE(it != rec.segments.end());
            CHECK_THAT(it->width_um, WithinAbs(std::stod(f[3]), 1e-6));
            CHECK_THAT(it->start_um.x, WithinAbs(std::stod(f[4]), 1e-6));
            CHECK_THAT(it->end_um.x, WithinAbs(std::stod(f[6]), 1e-6));
        } else if (f[0] == "VIA_INST") {
            auto it = std::find_if(rec.vias.begin(), rec.vias.end(),
                                   [&](const AllegroVia& v) { return v.padstack_name == f[2]; });
            REQUIRE(it != rec.vias.end());
            CHECK(it->start_layer == std::stoi(f[4]));
            CHECK(it->end_layer == std::stoi(f[5]));
        }
    }
    CHECK(ref_layers == 7);
    CHECK(ref_padstacks == 8);
    CHECK(ref_comps == 3);
    CHECK(ref_pins == 8);
    CHECK(ref_nets == 4);

    // Regression check: X and Y cursor reads for shape outlines, plane voids, and arc centers
    // must decode in fixed X-then-Y order across compilers with different argument evaluation order.
    REQUIRE(board.boundaries.size() == 1);
    REQUIRE(board.boundaries[0].size() == 4);
    CHECK_THAT(board.boundaries[0][1].x, WithinAbs(21000.0, 1e-6));
    CHECK_THAT(board.boundaries[0][1].y, WithinAbs(500.0, 1e-6));
    REQUIRE(board.planes.size() == 1);
    REQUIRE(board.planes[0].windows.size() == 1);
    REQUIRE(board.planes[0].windows[0].size() == 4);
    CHECK_THAT(board.planes[0].windows[0][0].x, WithinAbs(10000.0, 1e-6));
    CHECK_THAT(board.planes[0].windows[0][0].y, WithinAbs(6000.0, 1e-6));
    auto arc_it = std::find_if(rec.segments.begin(), rec.segments.end(),
                               [](const AllegroClineSeg& sg) { return sg.is_arc; });
    REQUIRE(arc_it != rec.segments.end());
    CHECK_THAT(arc_it->center_um.x, WithinAbs(7200.0, 1e-6));
    CHECK_THAT(arc_it->center_um.y, WithinAbs(5300.0, 1e-6));

    // Check asymmetric per-layer pad/thermal/antipad preservation on TH_ASYM_PAD.
    auto th_it = std::find_if(rec.padstacks.begin(), rec.padstacks.end(),
                              [](const AllegroPadstack& p) { return p.name == "TH_ASYM_PAD"; });
    REQUIRE(th_it != rec.padstacks.end());
    CHECK(th_it->layers[0].regular.figure == AllegroPadFigure::Circle);
    CHECK(th_it->layers[0].thermal.spoke_count == 4);
    CHECK_THAT(th_it->layers[0].thermal.spoke_width_um, WithinAbs(250.0, 1e-6));
    CHECK_THAT(th_it->layers[1].antipad.width_um, WithinAbs(1800.0, 1e-6));
    CHECK(th_it->layers[2].regular.figure == AllegroPadFigure::Octagon);
    CHECK(th_it->layers[3].regular.figure == AllegroPadFigure::Rect);

    // Check plated oval slot and unplated rectangular slot projection into Board::pad_clearances.
    REQUIRE(board.pad_clearances.size() == 2);
    CHECK(std::any_of(board.pad_clearances.begin(), board.pad_clearances.end(),
                      [](const PadClearance& pc) { return pc.net == -1 && pc.holes.size() == 1; }));
    CHECK(std::any_of(board.pad_clearances.begin(), board.pad_clearances.end(),
                      [](const PadClearance& pc) { return pc.net >= 0 && pc.holes.size() == 1; }));

    // Check canonical reference_pads() ordering and source-frame preservation.
    const auto ref_pads = model.reference_pads();
    REQUIRE(ref_pads.size() == 8);
    CHECK(std::is_sorted(ref_pads.begin(), ref_pads.end()));

    // Route completely headless at 1 thread and 4 threads; verify determinism, connectivity,
    // zero verifier violations, valid via spans, and untouched FIXED protected track.
    auto run_route = [&](int threads) {
        RouterOptions opt;
        opt.threads = threads;
        RouteResult r = route_board(board, opt);
        REQUIRE(r.nets.size() == board.nets.size());
        for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
            CAPTURE(board.nets[ni].name);
            if (board.nets[ni].pads.size() >= 2) {
                CHECK(r.nets[ni].complete());
                CHECK(krtest::copper_connected(board, r, static_cast<int>(ni), true));
                if (board.nets[ni].name == "SIG_A" || board.nets[ni].name == "SIG_B") {
                    CHECK(krtest::copper_connected(board, r, static_cast<int>(ni), false));
                } else if (board.nets[ni].name == "SIG_LOCKED") {
                    CHECK(r.nets[ni].wires.empty());
                }
            }
        }
        CHECK(verify_routes(board, r, opt).empty());
        CHECK(validate_via_span_rules(board, r).empty());
        CHECK(r.fixed_wire_removed.empty());

        std::ostringstream ses;
        write_ses(ses, board, r, "allegro_multilayer.ses", "allegro-multilayer.brd");
        return ses.str();
    };

    const std::string ses_1t = run_route(1);
    const std::string ses_4t = run_route(4);
    CHECK(ses_1t == ses_4t);
    CHECK_THAT(ses_1t, ContainsSubstring("(net SIG_LOCKED"));
    CHECK_THAT(ses_1t, ContainsSubstring("(path TOP 2200  50000 75000  170000 75000)"));
}

TEST_CASE("allegro: Extracta supplement reconciliation, supply, and conflict detection", "[allegro]") {
    const auto brd_path = fixture_path("allegro-multilayer.brd");
    const auto ext_path = fixture_path("allegro-multilayer.extracta.txt");
    REQUIRE(std::filesystem::exists(ext_path));

    // 1. Clean reconciliation with committed matching Extracta report.
    AllegroInput model = read_allegro_file(brd_path.string());
    const std::string ext_text = read_text_file(ext_path);
    const AllegroExtractaReport rep = parse_allegro_extracta(ext_text, "allegro-multilayer.extracta.txt");
    REQUIRE(rep.unit == "mm");
    REQUIRE(rep.accuracy == 4);
    REQUIRE(rep.views.size() == 5);

    const AllegroSupplementReport sr = apply_allegro_extracta_supplement(model, rep, "cross-check");
    CHECK(sr.clean());
    CHECK(sr.matched_layers == 7);
    CHECK(sr.matched_padstacks == 8);
    CHECK(sr.matched_components == 3);
    CHECK(sr.matched_pins == 8);
    CHECK(sr.matched_constraints == 4);
    REQUIRE(model.board.input->supplements.size() == 1);
    CHECK(model.board.input->supplements[0].name == "allegro-multilayer.extracta.txt");
    CHECK(model.board.input->supplements[0].sha256 == input_sha256(ext_text));
    CHECK(model.board.input->supplements[0].scope == "cross-check");

    // 2. Supplying missing thermal materials and component value via Extracta unblocks Thermal.
    {
        auto spec = krtest::make_asymmetric_multilayer_allegro_spec();
        for (auto& ply : spec.stackup) {
            ply.material.clear();
            ply.er = 0.0;
            ply.conductivity_s_m = 0.0;
        }
        spec.comp_defs[0].value.clear();
        spec.components[0].value.clear();
        AllegroInput no_mat = read_allegro_input(krtest::encode_allegro_brd(spec), "no_mat.brd");
        CHECK(allowed(no_mat.board, Op::Route));
        CHECK_FALSE(allowed(no_mat.board, Op::Thermal));

        const auto mat_sr = apply_allegro_extracta_supplement(no_mat, rep, "materials");
        CHECK(mat_sr.clean());
        CHECK(mat_sr.supplied_fields > 0);
        CHECK(allowed(no_mat.board, Op::Thermal));
        REQUIRE(no_mat.board.input->supplements.size() == 1);
    }

    // 3. Supplying rules via Extracta resolves external .dcfx blocker without relaxing rules.
    {
        auto spec = krtest::make_asymmetric_multilayer_allegro_spec();
        spec.constraints.push_back(
            {0, AllegroConstraintKind::ExternalDcfx, "EXT_CM", "HIGH_SPEED", 0, 0, 0, 0, "board_rules.dcfx", false});
        AllegroInput ext_cm = read_allegro_input(krtest::encode_allegro_brd(spec), "ext_cm.brd");
        CHECK(allowed(ext_cm.board, Op::Inspect));
        CHECK(allowed(ext_cm.board, Op::Connectivity));
        CHECK_FALSE(allowed(ext_cm.board, Op::Route));
        CHECK_THROWS_WITH(require_routing_input(ext_cm.board), ContainsSubstring("preflight.rules"));

        const auto rule_sr = apply_allegro_extracta_supplement(ext_cm, rep, "rules");
        CHECK(rule_sr.clean());
        CHECK(allowed(ext_cm.board, Op::Route));
    }

    // 4. Conflict detection across all Extracta views (including missing objects, count/kind/thickness/Er/clearance).
    {
        AllegroInput bad_model = read_allegro_file(brd_path.string());
        const std::string conflicting_ext =
            "S!ORPHAN_BEFORE_HEADER!\n"
            "J!conflict.brd!2026-12-20!mm!4!\n"
            "A!CUSTOM_COL!\n"
            "S!123!\n"
            "A!LAYER_SUBCLASS!LAYER_TYPE!LAYER_THICKNESS!LAYER_DIELECTRIC_CONSTANT!\n"
            "S!BOTTOM!CONDUCTOR!0.0350!0!\n"
            "S!PREPREG_1!CONDUCTOR!0.1200!4.10!\n"
            "S!GND_PLANE!PLANE!0.0500!0!\n"
            "S!CORE_MID!DIELECTRIC!0.7600!5.90!\n"
            "S!IN2_SIG!CONDUCTOR!0.0175!0!\n"
            "S!PREPREG_2!DIELECTRIC!0.2100!4.25!\n"
            "S!TOP!CONDUCTOR!0.0350!0!\n"
            "A!PADSTACK_NAME!DRILL_DIAMETER!START_LAYER!END_LAYER!\n"
            "S!MISSING_PS!0.2000!TOP!BOTTOM!\n"
            "S!VIA_BLIND_T_G!0.4000!TOP!GND_PLANE!\n"
            "S!VIA_BURIED_1_2!0.1500!TOP!IN2_SIG!\n"
            "S!VIA_THRU!0.2500!TOP!IN2_SIG!\n"
            "A!REFDES!PACKAGE!VALUE!FITTED!\n"
            "S!MISSING_U!PKG!VAL!YES!\n"
            "S!U1!WRONG_PKG!HR-MCU1!YES!\n"
            "S!H1!MECH_SLOT!NPTH_SLOT!YES!\n"
            "A!REFDES!PIN_NUMBER!NET_NAME!\n"
            "S!U1!99!SIG_A!\n"
            "S!U1!1!GND!\n"
            "A!NET_NAME!MIN_LINE_WIDTH!MIN_CLEARANCE!\n"
            "S!MISSING_NET!0.2000!0.2000!\n"
            "S!SIG_A!0.1000!0.2200!\n"
            "S!SIG_B!0.2000!0.1000!\n";
        const auto bad_rep = parse_allegro_extracta(conflicting_ext, "conflict.extracta.txt");
        CHECK_FALSE(bad_rep.warnings.empty());
        const auto conflict_sr = apply_allegro_extracta_supplement(bad_model, bad_rep, "rules");
        CHECK_FALSE(conflict_sr.clean());
        CHECK(conflict_sr.conflicts.size() >= 12);
        CHECK_FALSE(allowed(bad_model.board, Op::Route));
    }
    {
        // Stackup ply count mismatch + Extracta alternate unit tags (mil, um, cm, inch) + unknown unit.
        AllegroInput m2 = read_allegro_file(brd_path.string());
        const auto short_stack = parse_allegro_extracta(
            "J!x.brd!mils!2!\nA!LAYER_SUBCLASS!LAYER_TYPE!\nS!TOP!CONDUCTOR!\n", "short_stack.txt");
        CHECK(short_stack.unit == "mil");
        CHECK(short_stack.accuracy == 2);
        CHECK_FALSE(apply_allegro_extracta_supplement(m2, short_stack, "stackup").clean());

        CHECK(parse_allegro_extracta("J!x.brd!microns!1!\n", "u.txt").unit == "um");
        CHECK(parse_allegro_extracta("J!x.brd!cm!4!\n", "c.txt").unit == "cm");
        CHECK(parse_allegro_extracta("J!x.brd!inches!4!\n", "i.txt").unit == "inch");

        AllegroExtractaReport bad_unit_rep;
        bad_unit_rep.source_name = "bad_unit.txt";
        bad_unit_rep.unit = "furlong";
        CHECK_FALSE(apply_allegro_extracta_supplement(m2, bad_unit_rep, "all").clean());
    }

    // 5. Extracta cannot substitute for a rejected native .brd.
    {
        AllegroInput rejected = read_allegro_input("<?xml version=\"1.0\"?><eagle version=\"9.6\"/>", "eagle.brd");
        const auto sub_sr = apply_allegro_extracta_supplement(rejected, rep, "rules");
        CHECK_FALSE(sub_sr.clean());
        CHECK(has_zero_copper(rejected.board));
        CHECK_FALSE(allowed(rejected.board, Op::Route));
    }
}

TEST_CASE("allegro: supported revisions, big-endian decoding, units, geometry variants, and y-down", "[allegro]") {
    const auto& revs = supported_allegro_revisions();
    REQUIRE(revs.size() >= 9);
    for (const auto& rev : revs) {
        auto spec = krtest::make_asymmetric_multilayer_allegro_spec();
        spec.revision_magic = rev.magic;
        const AllegroInput in = read_allegro_input(krtest::encode_allegro_brd(spec), "rev.brd");
        CAPTURE(rev.release);
        CHECK(in.records.revision_magic == rev.magic);
        CHECK(in.records.revision_name == rev.release);
        CHECK(allowed(in.board, Op::Route));
    }

    // Big-endian native binary .brd produces identical canonical reference pads to little-endian.
    const auto le_in = read_allegro_input(
        krtest::encode_allegro_brd(krtest::make_asymmetric_multilayer_allegro_spec(false)), "le.brd");
    const auto be_in = read_allegro_input(
        krtest::encode_allegro_brd(krtest::make_asymmetric_multilayer_allegro_spec(true)), "be.brd");
    CHECK_FALSE(le_in.records.big_endian);
    CHECK(be_in.records.big_endian);
    CHECK(le_in.reference_pads() == be_in.reference_pads());
    CHECK(allowed(be_in.board, Op::Route));

    // All five Allegro database units (mil, mm, um, cm, inch) preserve exact geometry.
    struct UnitCase {
        AllegroUnit u;
        const char* name;
        std::uint8_t acc;
    };
    for (const auto& uc : std::vector<UnitCase>{
             {AllegroUnit::Mil, "mil", 2},
             {AllegroUnit::Mm, "mm", 4},
             {AllegroUnit::Micron, "um", 1},
             {AllegroUnit::Cm, "cm", 5},
             {AllegroUnit::Inch, "inch", 5},
         }) {
        auto spec = krtest::make_asymmetric_multilayer_allegro_spec();
        spec.unit = uc.u;
        spec.unit_name = uc.name;
        spec.accuracy = uc.acc;
        const AllegroInput uin = read_allegro_input(krtest::encode_allegro_brd(spec), std::string(uc.name) + ".brd");
        CAPTURE(uc.name);
        CHECK(uin.records.unit == uc.u);
        CHECK(uin.board.input->unit == uc.name);
        CHECK(allowed(uin.board, Op::Route));
        CHECK_THAT(uin.records.pins.at(0).pos_um.x, WithinAbs(5000.0, 0.5));
    }

    // Geometry variants: polygon pad, vertical oblong pad & vertical oval slot, circular NPTH hole,
    // micro-via padstack, clockwise arc, y_down frame, keepout with void, board cutout, component DNP property.
    {
        auto spec = krtest::make_asymmetric_multilayer_allegro_spec();
        spec.y_down = true;
        AllegroPadstack poly_ps;
        poly_ps.name = "POLY_PAD";
        poly_ps.layers.push_back(
            {0, 0, "TOP",
             {AllegroPadFigure::Polygon, 500.0, 500.0, {}, 0.0, 0,
              {{-250.0, -250.0}, {250.0, -250.0}, {300.0, 0.0}, {0.0, 250.0}, {-250.0, 250.0}}},
             {}, {}});
        AllegroPadstack v_oblong;
        v_oblong.name = "VERT_OBLONG_SLOT";
        v_oblong.plating = AllegroDrillPlating::Plated;
        v_oblong.hole_shape = AllegroHoleShape::OvalSlot;
        v_oblong.drill_width_um = 600.0;
        v_oblong.drill_height_um = 1400.0;
        v_oblong.start_layer = 0;
        v_oblong.end_layer = 3;
        v_oblong.layers.push_back(
            {0, 0, "TOP", {AllegroPadFigure::Oblong, 900.0, 1800.0, {}, 0.0, 0, {}}, {}, {}});
        AllegroPadstack npth_circ;
        npth_circ.name = "NPTH_CIRC";
        npth_circ.plating = AllegroDrillPlating::Unplated;
        npth_circ.hole_shape = AllegroHoleShape::Circle;
        npth_circ.drill_width_um = 1200.0;
        npth_circ.drill_height_um = 1200.0;
        npth_circ.start_layer = 0;
        npth_circ.end_layer = 3;
        AllegroPadstack uvia;
        uvia.name = "UVIA_0_1";
        uvia.plating = AllegroDrillPlating::Plated;
        uvia.hole_shape = AllegroHoleShape::Circle;
        uvia.drill_width_um = 100.0;
        uvia.drill_height_um = 100.0;
        uvia.start_layer = 0;
        uvia.end_layer = 1;
        uvia.is_via = true;
        uvia.via_kind = ViaKind::Micro;
        uvia.layers.push_back({0, 0, "TOP", {AllegroPadFigure::Circle, 250.0, 250.0, {}, 0.0, 0, {}}, {}, {}});
        uvia.layers.push_back({0, 1, "GND_PLANE", {AllegroPadFigure::Circle, 250.0, 250.0, {}, 0.0, 0, {}}, {}, {}});
        spec.padstacks.push_back(poly_ps);
        spec.padstacks.push_back(v_oblong);
        spec.padstacks.push_back(npth_circ);
        spec.padstacks.push_back(uvia);
        spec.components.push_back({0, 0, "M1", "", "", "", {3000.0, 13000.0}, 0.0, false, true, false,
                                   {{0, "DNP", "YES"}, {0, "FIXED", "YES"}}});
        spec.pins.push_back({0, 0, 0, 0, "M1", "1", "POLY_PAD", "GND", {3000.0, 13000.0}, 0.0, false});
        spec.pins.push_back({0, 0, 0, 0, "M1", "2", "VERT_OBLONG_SLOT", "GND", {4500.0, 13000.0}, 0.0, false});
        spec.pins.push_back({0, 0, 0, 0, "M1", "3", "NPTH_CIRC", "", {6000.0, 13000.0}, 0.0, false});
        spec.shapes.push_back({0, AllegroShapeRole::BoardCutout, -1, 0, "", 0.0, true, false,
                               {{14500.0, 12000.0}, {16000.0, 12000.0}, {16000.0, 13500.0}, {14500.0, 13500.0}}, {}});
        spec.shapes.push_back({0, AllegroShapeRole::KeepoutWire, 0, 0, "", 0.0, true, false,
                               {{17500.0, 12000.0}, {19500.0, 12000.0}, {19500.0, 14000.0}, {17500.0, 14000.0}},
                               {{0, {{18000.0, 12500.0}, {19000.0, 12500.0}, {19000.0, 13500.0}, {18000.0, 13500.0}}}}});
        spec.segments.push_back(
            {0, 3, 0, "GND", 0, 200.0, {8000.0, 6100.0}, {8000.0, 4500.0}, true, {7200.0, 5300.0}, true, true});
        const auto var_in = read_allegro_input(krtest::encode_allegro_brd(spec), "variants.brd");
        CHECK(var_in.records.y_down);
        CHECK(var_in.board.cutouts.size() == 1);
        CHECK(var_in.board.vias.size() == 4);
        CHECK(allowed(var_in.board, Op::Route));
        auto m1 = std::find_if(var_in.records.components.begin(), var_in.records.components.end(),
                               [](const AllegroComponent& c) { return c.refdes == "M1"; });
        REQUIRE(m1 != var_in.records.components.end());
        CHECK_FALSE(m1->fitted);
        CHECK(m1->fixed);
    }
}

TEST_CASE("allegro: negative and refusal cases emit zero partial copper and exact diagnostics", "[allegro]") {
    // 1. Wrong .brd dialect: EAGLE XML (with and without UTF-8 BOM), legacy EAGLE binary,
    //    Extracta text passed as .brd, and random/truncated binary.
    {
        const std::string eagle_xml =
            "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
            "<!DOCTYPE eagle SYSTEM \"eagle.dtd\">\n"
            "<eagle version=\"9.6.2\"><drawing><board/></drawing></eagle>\n";
        const auto r_xml = read_allegro_input(eagle_xml, "foreign_eagle_xml.brd");
        CHECK(r_xml.records.dialect == BrdDialect::EagleXml);
        CHECK(has_zero_copper(r_xml.board));
        CHECK_FALSE(allowed(r_xml.board, Op::Route));
        CHECK_FALSE(allowed(r_xml.board, Op::Connectivity));
        CHECK(has_reason(r_xml.board, Op::Route, F::Geometry, "EAGLE XML"));
        CHECK_THROWS_AS(require_routing_input(r_xml.board), std::invalid_argument);

        const std::string eagle_bom = std::string("\xEF\xBB\xBF") + "  <eagle version=\"7.7\"/>";
        CHECK(detect_brd_dialect(eagle_bom) == BrdDialect::EagleXml);
        CHECK(detect_brd_dialect("") == BrdDialect::Unknown);

        // Legacy EAGLE binary .brd starting with 0x10 0x00 (including 0x13 block-count edge case).
        std::string eagle_bin(48, '\0');
        eagle_bin[0] = '\x10';
        eagle_bin[1] = '\x00';
        eagle_bin[2] = '\x13';
        eagle_bin[3] = '\x00';
        eagle_bin[8] = '\x05';
        const auto r_bin = read_allegro_input(eagle_bin, "foreign_eagle_bin.brd");
        CHECK(r_bin.records.dialect == BrdDialect::EagleBinary);
        CHECK(has_zero_copper(r_bin.board));
        CHECK_FALSE(allowed(r_bin.board, Op::Route));
        CHECK(has_reason(r_bin.board, Op::Route, F::Geometry, "EAGLE binary"));
        CHECK_THROWS_AS(require_routing_input(r_bin.board), std::invalid_argument);

        // Extracta text passed directly as primary .brd input is refused.
        const std::string ext_only = "J!foo.brd!2026-12-20!mm!4!\nA!REFDES!VALUE!\nS!U1!MCU!\n";
        const auto r_ext = read_allegro_input(ext_only, "not_a_binary.brd");
        CHECK(r_ext.records.dialect == BrdDialect::ExtractaText);
        CHECK(has_zero_copper(r_ext.board));
        CHECK_FALSE(allowed(r_ext.board, Op::Route));
        CHECK(has_reason(r_ext.board, Op::Route, F::Geometry, "Extracta"));
        CHECK_THROWS_AS(require_routing_input(r_ext.board), std::invalid_argument);

        // Random / truncated binary bytes.
        const auto r_rnd = read_allegro_input(std::string("\xDE\xAD\xBE\xEF\x01\x02", 6), "garbage.brd");
        CHECK(r_rnd.records.dialect == BrdDialect::Unknown);
        CHECK(has_zero_copper(r_rnd.board));
        CHECK_FALSE(allowed(r_rnd.board, Op::Route));
    }

    // 2. Unsupported Allegro revision words (15.x, unlisted 17.x, future 25.x).
    for (std::uint32_t bad_rev : {0x00120400u, 0x00149900u, 0x00150000u}) {
        auto spec = krtest::make_asymmetric_multilayer_allegro_spec();
        spec.revision_magic = bad_rev;
        const auto r = read_allegro_input(krtest::encode_allegro_brd(spec), "unsupported_rev.brd");
        CAPTURE(bad_rev);
        CHECK(r.records.dialect == BrdDialect::AllegroBinary);
        CHECK(r.records.revision_magic == bad_rev);
        CHECK(has_zero_copper(r.board));
        CHECK_FALSE(allowed(r.board, Op::Route));
        CHECK(has_reason(r.board, Op::Route, F::Geometry, "Unsupported Cadence Allegro"));
        CHECK_THROWS_AS(require_routing_input(r.board), std::invalid_argument);
    }

    // 3. Corrupt object pointer (missing target ID), cyclic chain, bad container sig, bad record type,
    //    duplicate/zero object ID, truncated record, out-of-bounds table offset.
    {
        krtest::AllegroBrdBuilder b;
        std::string ply;
        b.put_u32(ply, 9999u);  // dangling pointer to missing object ID 9999
        b.put_u32(ply, b.add_string("TOP"));
        b.put_u8(ply, 0);
        b.put_u8(ply, 0);
        b.put_u8(ply, 0);
        b.put_u8(ply, 0);
        b.put_i64(ply, 350);
        b.put_u32(ply, 0);
        b.put_u32(ply, 58000);
        b.put_u32(ply, b.add_string("COPPER"));
        b.add_record(1, AllegroRecordType::LayerPly, kAllegroFlagNone, std::move(ply));
        krtest::AllegroBrdBuilder::HeaderFields hf;
        hf.head_stackup = 1;
        const auto r_ptr = read_allegro_input(b.build(hf), "dangling_ptr.brd");
        CHECK(has_zero_copper(r_ptr.board));
        CHECK_FALSE(allowed(r_ptr.board, Op::Route));
        CHECK(has_reason(r_ptr.board, Op::Route, F::Geometry, "missing target object ID 9999"));
        CHECK_THROWS_AS(require_routing_input(r_ptr.board), std::invalid_argument);
    }
    {
        krtest::AllegroBrdBuilder b;
        auto make_ply = [&](std::uint32_t next_id, const std::string& name) {
            std::string ply;
            b.put_u32(ply, next_id);
            b.put_u32(ply, b.add_string(name));
            b.put_u8(ply, 0);
            b.put_u8(ply, 0);
            b.put_u8(ply, 0);
            b.put_u8(ply, 0);
            b.put_i64(ply, 350);
            b.put_u32(ply, 0);
            b.put_u32(ply, 58000);
            b.put_u32(ply, b.add_string("COPPER"));
            return ply;
        };
        b.add_record(1, AllegroRecordType::LayerPly, kAllegroFlagNone, make_ply(2, "TOP"));
        b.add_record(2, AllegroRecordType::LayerPly, kAllegroFlagNone, make_ply(1, "BOTTOM"));
        krtest::AllegroBrdBuilder::HeaderFields hf;
        hf.head_stackup = 1;
        const auto r_cyc = read_allegro_input(b.build(hf), "cyclic_chain.brd");
        CHECK(has_zero_copper(r_cyc.board));
        CHECK_FALSE(allowed(r_cyc.board, Op::Route));
        CHECK(has_reason(r_cyc.board, Op::Route, F::Geometry, "cyclic reference"));
        CHECK_THROWS_AS(require_routing_input(r_cyc.board), std::invalid_argument);
    }
    {
        // Bad container signature
        krtest::AllegroBrdBuilder b;
        krtest::AllegroBrdBuilder::HeaderFields hf;
        hf.container_sig = 0x12345678u;
        const auto r_sig = read_allegro_input(b.build(hf), "bad_sig.brd");
        CHECK(has_zero_copper(r_sig.board));
        CHECK(has_reason(r_sig.board, Op::Route, F::Geometry, "container signature"));

        // Unsupported record type
        krtest::AllegroBrdBuilder b2;
        std::string p2(8, '\0');
        b2.add_raw_record(1, 0x9999u, 0, p2);
        const auto r_rt = read_allegro_input(b2.build({}), "bad_rec_type.brd");
        CHECK(has_zero_copper(r_rt.board));
        CHECK(has_reason(r_rt.board, Op::Route, F::Geometry, "Unsupported Allegro record type"));

        // Duplicate object ID
        krtest::AllegroBrdBuilder b3;
        b3.add_record(7, AllegroRecordType::Property, 0, std::string(12, '\0'));
        b3.add_record(7, AllegroRecordType::Property, 0, std::string(12, '\0'));
        const auto r_dup = read_allegro_input(b3.build({}), "dup_id.brd");
        CHECK(has_zero_copper(r_dup.board));
        CHECK(has_reason(r_dup.board, Op::Route, F::Geometry, "zero or duplicate"));

        // Truncated record payload
        krtest::AllegroBrdBuilder b4;
        b4.add_record(1, AllegroRecordType::LayerPly, 0, std::string(4, '\0'));
        krtest::AllegroBrdBuilder::HeaderFields hf4;
        hf4.head_stackup = 1;
        const auto r_trp = read_allegro_input(b4.build(hf4), "trunc_payload.brd");
        CHECK(has_zero_copper(r_trp.board));
        CHECK(has_reason(r_trp.board, Op::Route, F::Geometry, "Truncated Allegro binary record"));

        // Truncated file / declared size mismatch & short header
        std::string valid = krtest::encode_allegro_brd(krtest::make_asymmetric_multilayer_allegro_spec());
        const auto r_trunc = read_allegro_input(valid.substr(0, valid.size() - 5), "truncated.brd");
        CHECK(has_zero_copper(r_trunc.board));
        CHECK_FALSE(allowed(r_trunc.board, Op::Route));

        const auto r_short = read_allegro_input(valid.substr(0, 20), "short_header.brd");
        CHECK(has_zero_copper(r_short.board));
        CHECK_FALSE(allowed(r_short.board, Op::Route));
    }

    // 4. Missing board outline (never inferred from copper bounds).
    {
        auto spec = krtest::make_asymmetric_multilayer_allegro_spec();
        spec.shapes.erase(std::remove_if(spec.shapes.begin(), spec.shapes.end(),
                                         [](const AllegroShape& sh) {
                                             return sh.role == AllegroShapeRole::BoardOutline;
                                         }),
                          spec.shapes.end());
        const auto r_no_outline = read_allegro_input(krtest::encode_allegro_brd(spec), "no_outline.brd");
        CHECK(r_no_outline.board.boundaries.empty());
        CHECK(allowed(r_no_outline.board, Op::Inspect));
        CHECK(allowed(r_no_outline.board, Op::Connectivity));
        CHECK_FALSE(allowed(r_no_outline.board, Op::Thermal));
        CHECK_FALSE(allowed(r_no_outline.board, Op::Route));
        CHECK_THROWS_WITH(route_board(r_no_outline.board, RouterOptions{}), ContainsSubstring("preflight.outline"));
    }

    // 5. More copper layers than decoder supports (36 > 32: never truncated!) and empty stack (never synthesized!).
    {
        auto spec = krtest::make_asymmetric_multilayer_allegro_spec();
        spec.stackup.clear();
        for (std::size_t i = 0; i < kMaxAllegroCopperLayers + 4; ++i) {
            spec.stackup.push_back({0, "L" + std::to_string(i + 1), AllegroPlyKind::Conductor,
                                    static_cast<int>(i), 35.0, 0.0, 58000000.0, "COPPER", false});
        }
        const auto r_36 = read_allegro_input(krtest::encode_allegro_brd(spec), "36_layers.brd");
        CHECK(has_zero_copper(r_36.board));
        CHECK_FALSE(allowed(r_36.board, Op::Route));
        CHECK_THROWS_WITH(require_routing_input(r_36.board), ContainsSubstring("preflight.stack"));
        CHECK_THROWS_WITH(require_routing_input(r_36.board), ContainsSubstring("refusing to truncate"));

        spec.stackup.clear();
        const auto r_0 = read_allegro_input(krtest::encode_allegro_brd(spec), "0_layers.brd");
        CHECK(has_zero_copper(r_0.board));
        CHECK_FALSE(allowed(r_0.board, Op::Route));
        CHECK_THROWS_WITH(require_routing_input(r_0.board), ContainsSubstring("preflight.stack"));
        CHECK_THROWS_WITH(require_routing_input(r_0.board), ContainsSubstring("refusing to synthesize"));
    }

    // 6. Unresolved external constraint reference (.dcfx) keeps inspection readable and blocks Route.
    {
        auto spec = krtest::make_asymmetric_multilayer_allegro_spec();
        spec.properties.push_back({0, "DCFX_EXTERNAL", "constraints/high_speed.dcfx"});
        const auto r_ext = read_allegro_input(krtest::encode_allegro_brd(spec), "external_dcfx.brd");
        REQUIRE(r_ext.records.external_constraints.size() == 1);
        CHECK(r_ext.records.external_constraints[0].reference == "constraints/high_speed.dcfx");
        CHECK(allowed(r_ext.board, Op::Inspect));
        CHECK(allowed(r_ext.board, Op::Connectivity));
        CHECK_FALSE(allowed(r_ext.board, Op::Route));
        CHECK_THROWS_WITH(route_board(r_ext.board, RouterOptions{}), ContainsSubstring("preflight.rules"));
    }

    // 7. Bad unit, unsupported constraint set, absent rules, unfilled dynamic shape, invalid via span, duplicate names.
    {
        krtest::AllegroBrdBuilder b;
        krtest::AllegroBrdBuilder::HeaderFields hf;
        hf.unit_code = 99;
        const auto r_u = read_allegro_input(b.build(hf), "bad_unit.brd");
        CHECK(has_zero_copper(r_u.board));
        CHECK_THROWS_WITH(require_routing_input(r_u.board), ContainsSubstring("input.units"));

        auto spec = krtest::make_asymmetric_multilayer_allegro_spec();
        spec.constraints.clear();  // no rules -> Rules::Absent
        const auto r_norule = read_allegro_input(krtest::encode_allegro_brd(spec), "no_rules.brd");
        CHECK(allowed(r_norule.board, Op::Inspect));
        CHECK(allowed(r_norule.board, Op::Connectivity));
        CHECK_FALSE(allowed(r_norule.board, Op::Route));
        CHECK_THROWS_WITH(require_routing_input(r_norule.board), ContainsSubstring("preflight.rules"));

        spec = krtest::make_asymmetric_multilayer_allegro_spec();
        spec.constraints.push_back({0, AllegroConstraintKind::Unsupported, "CUSTOM_DIFF", "", 0, 0, 0, 0, "", false});
        spec.shapes.push_back({0, AllegroShapeRole::CopperDynamic, 0, 0, "GND", 200.0, false, false,
                               {{2500.0, 12000.0}, {4000.0, 12000.0}, {4000.0, 13500.0}, {2500.0, 13500.0}}, {}});
        spec.vias.push_back({0, 0, 0, "GND", "VIA_BURIED_1_2", {9200.0, 6100.0}, 0, 3, ViaKind::Buried, false});
        const auto r_edge = read_allegro_input(krtest::encode_allegro_brd(spec), "edge_cases.brd");
        CHECK(allowed(r_edge.board, Op::Inspect));
        CHECK_FALSE(allowed(r_edge.board, Op::Connectivity));
        CHECK_FALSE(allowed(r_edge.board, Op::Route));
    }

    // 8. Missing file path throws std::runtime_error.
    CHECK_THROWS_AS(read_allegro_file("/nonexistent/allegro_missing_166.brd"), std::runtime_error);
}

TEST_CASE("allegro reader: fuzz hardening and refusal codes (item 314)", "[allegro][fuzz]") {
    SECTION("truncated shape or padstack polygon claiming huge vertex count refuses without over-allocation") {
        krtest::AllegroBrdBuilder b;
        krtest::AllegroBrdBuilder::HeaderFields hf;
        // One copper ply
        std::string ply;
        b.put_u32(ply, 0u);
        b.put_u32(ply, b.add_string("TOP"));
        b.put_u8(ply, static_cast<std::uint8_t>(AllegroPlyKind::Conductor));
        b.put_u8(ply, 0); b.put_u8(ply, 0); b.put_u8(ply, 0);
        b.put_i64(ply, 350);
        b.put_u32(ply, 0);
        b.put_u32(ply, 58000);
        b.put_u32(ply, b.add_string("COPPER"));
        const std::uint32_t ply_id = b.alloc_id();
        b.add_record(ply_id, AllegroRecordType::LayerPly, kAllegroFlagNone, std::move(ply));
        hf.head_stackup = ply_id;

        // Shape claiming 3,999,999 vertices in a 32-byte payload
        std::string sh;
        b.put_u32(sh, 0u);
        b.put_u8(sh, static_cast<std::uint8_t>(AllegroShapeRole::BoardOutline));
        b.put_u8(sh, 0); b.put_u8(sh, 0); b.put_u8(sh, 0);
        b.put_i32(sh, 0);
        b.put_u32(sh, 0u);
        b.put_i64(sh, 0);
        b.put_u32(sh, 0u);
        b.put_u32(sh, 3999999u);
        const std::uint32_t sh_id = b.alloc_id();
        b.add_record(sh_id, AllegroRecordType::Shape, kAllegroFlagNone, std::move(sh));
        hf.head_shape = sh_id;

        const AllegroInput res = read_allegro_input(b.build(hf), "huge_shape_vcount.brd");
        REQUIRE(res.board.input.has_value());
        CHECK(res.board.layers.empty());
        REQUIRE_FALSE(res.board.input->issues.empty());
        CHECK(res.board.input->issues.front().fact == InputFact::Geometry);
        CHECK_THAT(res.board.input->issues.front().message, ContainsSubstring("Truncated Allegro shape vertices"));
        CHECK_FALSE(eligibility(*res.board.input, InputOperation::Route).allowed());
    }

    SECTION("budget exhaustion during arc discretization returns refusal without uncaught throw") {
        auto spec = krtest::make_asymmetric_multilayer_allegro_spec();
        const std::string bytes = krtest::encode_allegro_brd(spec);
        InputBudget tiny;
        tiny.primitives = 80;  // enough for directory/pins, exhausted on arc chords
        AllegroInput res;
        REQUIRE_NOTHROW(res = read_allegro_input(bytes, "tight_arc_budget.brd", tiny));
        REQUIRE(res.board.input.has_value());
        CHECK_FALSE(eligibility(*res.board.input, InputOperation::Route).allowed());
    }
}
