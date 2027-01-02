// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/analog_ic_layout.hpp"
#include "kr/analog_ic_schematic.hpp"
#include "kr/cli.hpp"
#include "kr/ic_drc.hpp"
#include "kr/ic_layout_stream.hpp"
#include "kr/input_sha256.hpp"
#include "kr/pdk_registry.hpp"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace kr::ic_drc;
using kr::ic_stream::DownstreamStage;
using kr::ic_stream::PathEndType;
using kr::ic_stream::StreamArrayRef;
using kr::ic_stream::StreamAuditRecord;
using kr::ic_stream::StreamCell;
using kr::ic_stream::StreamFormat;
using kr::ic_stream::StreamLibrary;
using kr::ic_stream::StreamPath;
using kr::ic_stream::StreamPolygon;
using kr::ic_stream::parse_audit_record_json;
using kr::ic_stream::serialize_audit_record_json;
using kr::ic_stream::write_stream_bytes;

struct TempDir {
    fs::path path;
    explicit TempDir(const std::string& tag) {
        static std::atomic<int> counter{0};
        path = fs::temp_directory_path() /
               ("kr_ic_drc_test_" + tag + "_" + std::to_string(counter.fetch_add(1)));
        std::error_code ec;
        fs::remove_all(path, ec);
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    fs::path write(const std::string& rel, const std::string& content) const {
        const fs::path p = path / rel;
        fs::create_directories(p.parent_path());
        std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
        ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
        return p;
    }
};

StreamPolygon make_box(std::int32_t layer, std::int32_t dtype,
                       std::int64_t x1, std::int64_t y1, std::int64_t x2, std::int64_t y2) {
    StreamPolygon p;
    p.layer = layer;
    p.datatype = dtype;
    p.points = {{x1, y1}, {x2, y1}, {x2, y2}, {x1, y2}};
    return p;
}

// Synthetic clean-room CMOS layer map (1000 DBU/um):
//   1:0 nwell, 5:0 active, 6:0 ntap, 10:0 poly, 15:0 cont,
//   20:0 met1, 25:0 via1, 30:0 met2, 70:0 diode
constexpr std::int32_t kNwell = 1;
constexpr std::int32_t kActive = 5;
constexpr std::int32_t kNtap = 6;
constexpr std::int32_t kPoly = 10;
constexpr std::int32_t kCont = 15;
constexpr std::int32_t kMet1 = 20;
constexpr std::int32_t kVia1 = 25;
constexpr std::int32_t kMet2 = 30;
constexpr std::int32_t kDiode = 70;

DrcDeck make_full_cmos_deck() {
    DrcDeck deck;
    deck.name = "synth180_full_drc";
    deck.version = "1.2.0";
    deck.pdk_id = "synthfoundry-open180-1.0.0-1p5m";
    deck.metal_stack = "1P5M";
    deck.unit = "um";
    deck.manufacturing_grid_um = 0.005;
    deck.layers = {
        {"nwell", kNwell, 0},   {"active", kActive, 0}, {"ntap", kNtap, 0},
        {"poly", kPoly, 0},     {"cont", kCont, 0},     {"met1", kMet1, 0},
        {"via1", kVia1, 0},     {"met2", kMet2, 0},     {"diode", kDiode, 0},
    };

    auto add = [&](DrcRule r) { deck.rules.push_back(std::move(r)); };

    // 1. Minimum width
    {
        DrcRule r;
        r.id = "PO.W.1"; r.rule_class = RuleClass::MinWidth; r.layer = "poly"; r.value_um = 0.18;
        add(r);
        r.id = "M1.W.1"; r.layer = "met1"; r.value_um = 0.23;
        add(r);
        r.id = "M2.W.1"; r.layer = "met2"; r.value_um = 0.28;
        add(r);
    }
    // 2. Same-layer minimum spacing
    {
        DrcRule r;
        r.id = "PO.S.1"; r.rule_class = RuleClass::MinSpacing; r.layer = "poly"; r.value_um = 0.22;
        add(r);
        r.id = "M1.S.1"; r.layer = "met1"; r.value_um = 0.23;
        add(r);
    }
    // 3. Cross-layer minimum spacing
    {
        DrcRule r;
        r.id = "PO.AC.S.1"; r.rule_class = RuleClass::MinSpacingCross;
        r.layer = "poly"; r.secondary_layer = "active"; r.value_um = 0.15;
        r.allow_overlap = true;  // legal transistor gate crossings allowed
        add(r);

        DrcRule r2;
        r2.id = "CO.PO.S.1"; r2.rule_class = RuleClass::MinSpacingCross;
        r2.layer = "cont"; r2.secondary_layer = "via1"; r2.value_um = 0.10;
        r2.allow_overlap = false;
        add(r2);
    }
    // 4. Enclosure (contact in met1, via1 in met2, active in nwell) & gate extension
    {
        DrcRule r;
        r.id = "M1.CO.E.1"; r.rule_class = RuleClass::Enclosure;
        r.layer = "met1"; r.secondary_layer = "cont"; r.value_um = 0.06;
        add(r);

        DrcRule r2;
        r2.id = "M2.V1.E.1"; r2.rule_class = RuleClass::Enclosure;
        r2.layer = "met2"; r2.secondary_layer = "via1"; r2.value_um = 0.08;
        add(r2);

        DrcRule r3;
        r3.id = "NW.AC.E.1"; r3.rule_class = RuleClass::Enclosure;
        r3.layer = "nwell"; r3.secondary_layer = "active"; r3.value_um = 0.30;
        r3.only_overlapping = true;
        add(r3);

        DrcRule g;
        g.id = "PO.AC.GE.1"; g.rule_class = RuleClass::GateExtension;
        g.layer = "poly"; g.secondary_layer = "active"; g.value_um = 0.20;
        add(g);
    }
    // 5. Wells / latch-up rules
    {
        DrcRule r;
        r.id = "NW.W.1"; r.rule_class = RuleClass::WellLatchup;
        r.well_kind = WellLatchupKind::WellMinWidth; r.layer = "nwell"; r.value_um = 0.80;
        add(r);

        DrcRule r2;
        r2.id = "NW.S.1"; r2.rule_class = RuleClass::WellLatchup;
        r2.well_kind = WellLatchupKind::WellSpacing; r2.layer = "nwell"; r2.value_um = 0.80;
        add(r2);

        DrcRule r3;
        r3.id = "NW.LU.1"; r3.rule_class = RuleClass::WellLatchup;
        r3.well_kind = WellLatchupKind::WellTapDistance;
        r3.layer = "nwell"; r3.secondary_layer = "active"; r3.tertiary_layer = "ntap";
        r3.value_um = 5.0;
        add(r3);
    }
    // 6. Density window (flagged requires_final_fill)
    {
        DrcRule r;
        r.id = "M1.D.1"; r.rule_class = RuleClass::Density;
        r.layer = "met1"; r.min_density_pct = 15.0; r.max_density_pct = 85.0;
        r.window_um = 10.0; r.step_um = 5.0; r.requires_final_fill = true;
        add(r);
    }
    // 7. Antenna ratio (single-layer M1 + cumulative M2)
    {
        DrcRule r;
        r.id = "M1.ANT.1"; r.rule_class = RuleClass::Antenna;
        r.layer = "met1"; r.secondary_layer = "poly"; r.tertiary_layer = "active";
        r.contact_layer = "cont"; r.max_antenna_ratio = 20.0;
        add(r);

        DrcRule r2;
        r2.id = "M2.ANT.1"; r2.rule_class = RuleClass::Antenna;
        r2.layer = "met2"; r2.secondary_layer = "poly"; r2.tertiary_layer = "active";
        r2.contact_layer = "cont";
        r2.cumulative_metal_layers = {"met1"};
        r2.cumulative_via_layers = {"via1"};
        r2.diode_layer = "diode";
        r2.max_antenna_ratio = 30.0;
        add(r2);
    }

    deck.deck_sha256 = compute_deck_sha256(deck);
    return deck;
}

// Build a clean, DRC-passing hierarchical analog OTA control StreamLibrary (1000 DBU/um).
StreamLibrary make_clean_ota_library() {
    StreamLibrary lib;
    lib.name = "OTA_CONTROL_LIB";
    lib.dbu_per_um = 1000;
    lib.user_unit_um = 1.0;
    lib.top_cell = "ota_top";

    // Leaf cell: contact_unit (200x200 DBU contact cut on layer 15)
    StreamCell cont_cell;
    cont_cell.name = "contact_unit";
    cont_cell.polygons.push_back(make_box(kCont, 0, 0, 0, 200, 200));

    // Subcell: pmos_load (inside nwell with legal tap, legal gate extension, enclosed contacts, L-shape metal)
    StreamCell pmos_cell;
    pmos_cell.name = "pmos_load";
    // N-well: 0..4400 x 0..3600 (width 3.6 um >= 0.8 um, encloses active by >= 0.5 um)
    pmos_cell.polygons.push_back(make_box(kNwell, 0, 0, 0, 4400, 3600));
    // Active diffusion: 600..2600 x 800..2400 (2.0 x 1.6 um)
    pmos_cell.polygons.push_back(make_box(kActive, 0, 600, 800, 2600, 2400));
    // Well tap (ntap): 3200..3800 x 1200..2000 (0.6 um from active <= 5.0 um latch-up limit)
    pmos_cell.polygons.push_back(make_box(kNtap, 0, 3200, 1200, 3800, 2000));
    // Gate poly: 1400..1800 x 400..2800 (width 0.40 >= 0.18, endcap 0.40 >= 0.20, gate area = 0.4*1.6 = 0.64 um^2)
    pmos_cell.polygons.push_back(make_box(kPoly, 0, 1400, 400, 1800, 2800));
    // Gate contact on poly landing pad at bottom: 1500..1700 x 480..680 (enclosed by met1 pad)
    pmos_cell.polygons.push_back(make_box(kCont, 0, 1500, 480, 1700, 680));
    // Met1 L-shaped polygon enclosing gate contact (small area: ~0.9 um^2 -> antenna ratio ~1.4 << 20)
    StreamPolygon l_met1;
    l_met1.layer = kMet1;
    l_met1.datatype = 0;
    l_met1.points = {{1400, 380}, {2200, 380}, {2200, 780}, {1800, 780}, {1800, 1100}, {1400, 1100}};
    pmos_cell.polygons.push_back(l_met1);
    // Contact array via AREF on source/drain metal strap (2x2 cuts at 3300..3800)
    StreamArrayRef aref;
    aref.cell_name = "contact_unit";
    aref.transform = {3300, 1300, false, 0.0, 1.0};
    aref.cols = 2;
    aref.rows = 1;
    aref.col_step_x_dbu = 300;
    aref.row_step_y_dbu = 300;
    pmos_cell.arrays.push_back(aref);
    // Enclosing met1 over tap contact array (3200..3900 x 1200..1600, >= 0.10 um enclosure)
    pmos_cell.polygons.push_back(make_box(kMet1, 0, 3200, 1200, 3900, 1600));
    // Met1 power bus + Via1 + Met2 bus (disjoint from gate poly, contributes to compliant M1 density)
    pmos_cell.polygons.push_back(make_box(kMet1, 0, 200, 2500, 4200, 3500));
    pmos_cell.polygons.push_back(make_box(kVia1, 0, 600, 2900, 800, 3100));
    pmos_cell.polygons.push_back(make_box(kMet2, 0, 400, 2700, 4000, 3300));

    // Top cell: ota_top instantiating two mirrored pmos_load cells separated by 1.2 um (>= 0.8 um well space)
    StreamCell top;
    top.name = "ota_top";
    top.instances.push_back({"pmos_load", {0, 0, false, 0.0, 1.0}});
    top.instances.push_back({"pmos_load", {5600, 0, false, 0.0, 1.0}});
    // Ground rail path on Met1 along bottom (width 1.0 um, keeps overall M1 density ~32% in [15%, 85%])
    StreamPath gnd_rail;
    gnd_rail.layer = kMet1;
    gnd_rail.datatype = 0;
    gnd_rail.width_dbu = 1000;
    gnd_rail.end_type = PathEndType::Flush;
    gnd_rail.points = {{0, -1000}, {10000, -1000}};
    top.paths.push_back(gnd_rail);

    lib.cells = {cont_cell, pmos_cell, top};
    return lib;
}

fs::path synth180_manifest() {
    return fs::path(KR_SOURCE_DIR) / "tests" / "fixtures" / "pdk_synth180" / "pdk_manifest.json";
}

}  // namespace

// ============================================================================
// 1. Clean OTA control layout qualifies on both GDSII & OASIS + PDK integration
// ============================================================================

TEST_CASE("ic_drc:clean OTA control layout qualifies", "[analog_ic][ic_drc][item1078]") {
    const auto lib = make_clean_ota_library();
    const auto deck = make_full_cmos_deck();

    for (const StreamFormat fmt : {StreamFormat::Gdsii, StreamFormat::Oasis}) {
        const auto wr = write_stream_bytes(lib, fmt, /*grid_step_dbu=*/5);
        REQUIRE(wr.ok);

        StreamAuditRecord audit;
        audit.format = fmt;
        audit.stream_sha256 = wr.stream_sha256;
        audit.stream_bytes = wr.bytes.size();
        audit.pdk_id = deck.pdk_id;
        audit.top_cell = "ota_top";
        audit.dbu_per_um = 1000;
        audit.grid_step_dbu = 5;
        audit.stats = wr.stats;
        audit.verified = true;
        const auto parsed_audit = parse_audit_record_json(serialize_audit_record_json(audit));
        REQUIRE(parsed_audit.ok);

        DrcOptions opts;
        opts.expected_format = fmt;
        opts.expected_stream_audit = parsed_audit.record;

        const auto rep1 = run_ic_drc_bytes(wr.bytes, deck, opts);
        const auto rep2 = run_ic_drc_bytes(wr.bytes, deck, opts);

        INFO("Report JSON: " << rep1.json());
        CHECK(rep1.qualified);
        CHECK(rep1.status == QualificationStatus::Qualified);
        CHECK(std::string(qualification_status_label(rep1.status)) == "pass");
        CHECK(rep1.run_complete);
        CHECK_FALSE(rep1.report_capped);
        CHECK_FALSE(rep1.has_unsupported_rules);
        CHECK(rep1.stream_binding_verified);
        CHECK_FALSE(rep1.requires_final_fill);
        CHECK(rep1.unwaived_error_count == 0);
        CHECK(rep1.findings.empty());
        CHECK(rep1.rules_checked == deck.rules.size());
        CHECK(rep1.rules_unsupported == 0);
        CHECK(rep1.stream_sha256 == wr.stream_sha256);
        CHECK(rep1.deck_sha256 == deck.deck_sha256);
        CHECK(rep1.report_sha256 == rep2.report_sha256);
        CHECK(rep1.json() == rep2.json());

        // Verify cryptographic DownstreamAuditEnvelope binding
        CHECK(rep1.downstream_audit.passed);
        CHECK(rep1.downstream_audit.stage == DownstreamStage::Drc);
        CHECK(rep1.downstream_audit.stream_sha256 == wr.stream_sha256);
        CHECK(rep1.downstream_audit.rule_deck_sha256 == deck.deck_sha256);
        const auto vres =
            verify_drc_report_stream_binding(rep1, wr.bytes, &parsed_audit.record);
        CHECK(vres.valid);
    }

    // Also test Item 1073 pdk_synth180 direct PDK deck execution (decks/synth180_1p5m.drc)
    kr::pdk::PdkRegistry reg;
    REQUIRE(reg.register_pdk(synth180_manifest()).valid);
    const auto wr_gds = write_stream_bytes(lib, StreamFormat::Gdsii, 5);
    REQUIRE(wr_gds.ok);
    const auto pdk_rep =
        run_ic_drc_with_pdk(wr_gds.bytes, reg, "synthfoundry-open180-1.0.0-1p5m");
    CHECK(pdk_rep.qualified);
    CHECK(pdk_rep.deck_name == "synth180_drc_1p5m");
    CHECK(pdk_rep.deck_version == "1.0.0");
    CHECK(pdk_rep.rules_checked == 3);  // poly.min_width, met1.min_width, met1.min_space
}

// ============================================================================
// 2. Every seeded violation class caught with exact cell, rule, layer & coords
// ============================================================================

TEST_CASE("ic_drc:catch every seeded DRC violation class", "[analog_ic][ic_drc][item1078]") {
    const auto deck = make_full_cmos_deck();

    auto run_on_lib = [&](const StreamLibrary& lib) {
        const auto wr = write_stream_bytes(lib, StreamFormat::Gdsii, 1);
        REQUIRE(wr.ok);
        return run_ic_drc_bytes(wr.bytes, deck);
    };

    SECTION("minimum width violation mapped to exact leaf cell and coordinates") {
        auto lib = make_clean_ota_library();
        // Inject 0.12 um wide poly strip (min 0.18 um) in pmos_load
        lib.cells[1].polygons.push_back(make_box(kPoly, 0, 200, 100, 320, 600));
        const auto rep = run_on_lib(lib);
        CHECK_FALSE(rep.qualified);
        CHECK(rep.status == QualificationStatus::Failed);
        REQUIRE(rep.has_finding(FindingCode::MinWidth));
        bool found_exact = false;
        for (const auto& f : rep.findings) {
            if (f.code == FindingCode::MinWidth && f.deck_rule_id == "PO.W.1" &&
                f.cell == "pmos_load" && f.gds_layer == kPoly && f.gds_datatype == 0 &&
                f.witness_dbu.x1 == 200 && f.witness_dbu.x2 == 320 &&
                std::fabs(f.measured_value - 0.12) < 1e-6 &&
                std::fabs(f.witness_um.x1 - 0.2) < 1e-6) {
                found_exact = true;
            }
        }
        CHECK(found_exact);
    }

    SECTION("same-layer minimum spacing (orthogonal + diagonal corner)") {
        auto lib = make_clean_ota_library();
        // Two met1 wires separated by 0.15 um (< 0.23 um) in ota_top
        lib.cells[2].polygons.push_back(make_box(kMet1, 0, 0, 4200, 1000, 4600));
        lib.cells[2].polygons.push_back(make_box(kMet1, 0, 1150, 4200, 2150, 4600));
        // Diagonal corner pair: dx=100, dy=100 -> dist=141.4 DBU < 230 DBU
        lib.cells[2].polygons.push_back(make_box(kMet1, 0, 4000, 4200, 4500, 4700));
        lib.cells[2].polygons.push_back(make_box(kMet1, 0, 4600, 4800, 5100, 5300));
        const auto rep = run_on_lib(lib);
        CHECK_FALSE(rep.qualified);
        REQUIRE(rep.has_finding(FindingCode::MinSpacing));
        int count_m1s = 0;
        for (const auto& f : rep.findings) {
            if (f.code == FindingCode::MinSpacing && f.deck_rule_id == "M1.S.1") {
                CHECK(f.cell == "ota_top");
                CHECK(f.gds_layer == kMet1);
                ++count_m1s;
            }
        }
        CHECK(count_m1s >= 2);
    }

    SECTION("cross-layer spacing (poly-to-active field spacing + illegal overlap)") {
        auto lib = make_clean_ota_library();
        // Field poly 0.08 um from active (< 0.15 um) in pmos_load
        lib.cells[1].polygons.push_back(make_box(kPoly, 0, 2680, 1000, 2900, 2000));
        // Illegal cont overlapping via1 (allow_overlap = false)
        lib.cells[1].polygons.push_back(make_box(kCont, 0, 600, 2900, 800, 3100));
        const auto rep = run_on_lib(lib);
        CHECK_FALSE(rep.qualified);
        REQUIRE(rep.has_finding(FindingCode::MinSpacingCross));
        bool saw_po_ac = false, saw_co_v1 = false;
        for (const auto& f : rep.findings) {
            if (f.code == FindingCode::MinSpacingCross && f.deck_rule_id == "PO.AC.S.1") {
                CHECK(f.cell == "pmos_load");
                CHECK(f.gds_layer == kPoly);
                CHECK(f.secondary_gds_layer == kActive);
                CHECK(std::fabs(f.measured_value - 0.08) < 1e-6);
                saw_po_ac = true;
            }
            if (f.code == FindingCode::MinSpacingCross && f.deck_rule_id == "CO.PO.S.1") {
                CHECK(f.measured_value == 0.0);
                saw_co_v1 = true;
            }
        }
        CHECK(saw_po_ac);
        CHECK(saw_co_v1);
    }

    SECTION("enclosure (via-in-metal, uncovered contact, well-enclosure) & gate extension") {
        auto lib = make_clean_ota_library();
        // 1. Shrink met2 around via1 so left margin is 0.02 um (< 0.08 um)
        lib.cells[1].polygons.push_back(make_box(kVia1, 0, 420, 2900, 560, 3100));
        // 2. Uncovered contact outside met1
        lib.cells[1].polygons.push_back(make_box(kCont, 0, 200, 200, 400, 400));
        // 3. Short gate poly endcap (only 0.05 um above active < 0.20 um)
        lib.cells[1].polygons.push_back(make_box(kPoly, 0, 800, 500, 1100, 2450));
        const auto rep = run_on_lib(lib);
        CHECK_FALSE(rep.qualified);
        CHECK(rep.has_finding(FindingCode::Enclosure));
        CHECK(rep.has_finding(FindingCode::GateExtension));

        bool saw_v1_enc = false, saw_uncov = false, saw_gate_ext = false;
        for (const auto& f : rep.findings) {
            if (f.code == FindingCode::Enclosure && f.deck_rule_id == "M2.V1.E.1") {
                CHECK(std::fabs(f.measured_value - 0.02) < 1e-6);
                saw_v1_enc = true;
            }
            if (f.code == FindingCode::Enclosure && f.deck_rule_id == "M1.CO.E.1" &&
                f.measured_value == 0.0) {
                saw_uncov = true;
            }
            if (f.code == FindingCode::GateExtension && f.deck_rule_id == "PO.AC.GE.1") {
                CHECK(f.cell == "pmos_load");
                CHECK(std::fabs(f.measured_value - 0.05) < 1e-6);
                saw_gate_ext = true;
            }
        }
        CHECK(saw_v1_enc);
        CHECK(saw_uncov);
        CHECK(saw_gate_ext);
    }

    SECTION("wells and latch-up spacing (well width, well spacing, tap distance)") {
        StreamLibrary lib;
        lib.dbu_per_um = 1000;
        lib.top_cell = "well_test";
        StreamCell top;
        top.name = "well_test";
        // Narrow nwell (0.50 um < 0.80 um)
        top.polygons.push_back(make_box(kNwell, 0, 0, 0, 500, 2000));
        // Second nwell only 0.40 um away (< 0.80 um), wide enough (10 um) with active far from tap (7.0 um > 5.0 um)
        top.polygons.push_back(make_box(kNwell, 0, 900, 0, 11000, 4000));
        top.polygons.push_back(make_box(kActive, 0, 1400, 1000, 2400, 2500));
        top.polygons.push_back(make_box(kNtap, 0, 9400, 1000, 10200, 2500));
        // Fill enough met1 so density doesn't dominate
        top.polygons.push_back(make_box(kMet1, 0, 0, 0, 11000, 2000));
        lib.cells = {top};

        const auto rep = run_on_lib(lib);
        CHECK_FALSE(rep.qualified);
        REQUIRE(rep.has_finding(FindingCode::WellLatchup));
        bool saw_w = false, saw_s = false, saw_lu = false;
        for (const auto& f : rep.findings) {
            if (f.deck_rule_id == "NW.W.1") saw_w = true;
            if (f.deck_rule_id == "NW.S.1") saw_s = true;
            if (f.deck_rule_id == "NW.LU.1") {
                CHECK(std::fabs(f.measured_value - 7.0) < 1e-6);
                saw_lu = true;
            }
        }
        CHECK(saw_w);
        CHECK(saw_s);
        CHECK(saw_lu);
    }

    SECTION("metal density window flags requires_final_fill (Item 1083)") {
        StreamLibrary lib;
        lib.dbu_per_um = 1000;
        lib.top_cell = "sparse_chip";
        StreamCell top;
        top.name = "sparse_chip";
        // Large 25x25 um design footprint with sparse Met1 (< 15% density)
        top.polygons.push_back(make_box(kNwell, 0, 0, 0, 25000, 25000));
        top.polygons.push_back(make_box(kMet1, 0, 1000, 1000, 2000, 2000));
        lib.cells = {top};

        const auto rep = run_on_lib(lib);
        CHECK_FALSE(rep.qualified);
        CHECK(rep.requires_final_fill);
        CHECK(rep.pending_final_fill_count > 0);
        REQUIRE(rep.has_finding(FindingCode::Density));
        bool saw_fill_flag = false;
        for (const auto& f : rep.findings) {
            if (f.code == FindingCode::Density && f.deck_rule_id == "M1.D.1") {
                CHECK(f.requires_final_fill);
                CHECK(f.gds_layer == kMet1);
                CHECK(f.value_unit == "pct");
                CHECK(f.measured_value < 15.0);
                saw_fill_flag = true;
            }
        }
        CHECK(saw_fill_flag);
    }

    SECTION("antenna ratio: single-layer M1, cumulative M2+M1, and diode discharge protection") {
        StreamLibrary lib;
        lib.dbu_per_um = 1000;
        lib.top_cell = "ant_cell";
        StreamCell top;
        top.name = "ant_cell";
        // Small gate oxide: poly 1000..1200 x 0..1000 over active 800..1400 x 300..800 => gate area = 0.2*0.5 = 0.10 um^2
        top.polygons.push_back(make_box(kActive, 0, 800, 300, 1400, 800));
        top.polygons.push_back(make_box(kPoly, 0, 1000, 0, 1200, 1000));
        // Contact landing on poly at 1000..1200 x 50..250
        top.polygons.push_back(make_box(kCont, 0, 1000, 50, 1200, 250));
        // Huge Met1 strip connected to gate contact: 3.0 x 1.0 = 3.0 um^2 => ratio = 30.0 > 20.0!
        top.polygons.push_back(make_box(kMet1, 0, 1000, 0, 4000, 1000));
        // Via1 + Met2 strip (2.0 x 1.0 = 2.0 um^2) => cumulative M2+M1 area = 5.0 um^2 => ratio = 50.0 > 30.0!
        top.polygons.push_back(make_box(kVia1, 0, 3000, 200, 3200, 400));
        top.polygons.push_back(make_box(kMet2, 0, 2800, 0, 4800, 1000));
        lib.cells = {top};

        const auto rep_fail = run_on_lib(lib);
        CHECK_FALSE(rep_fail.qualified);
        REQUIRE(rep_fail.has_finding(FindingCode::Antenna));
        bool saw_m1_ant = false, saw_m2_ant = false;
        for (const auto& f : rep_fail.findings) {
            if (f.deck_rule_id == "M1.ANT.1") {
                CHECK(std::fabs(f.measured_value - 30.0) < 1e-3);
                saw_m1_ant = true;
            }
            if (f.deck_rule_id == "M2.ANT.1") {
                CHECK(std::fabs(f.measured_value - 50.0) < 1e-3);
                saw_m2_ant = true;
            }
        }
        CHECK(saw_m1_ant);
        CHECK(saw_m2_ant);

        // Attach a reverse-biased diode on layer 70 bridged by contact -> discharges M2.ANT.1
        lib.cells[0].polygons.push_back(make_box(kDiode, 0, 2000, 50, 2400, 250));
        lib.cells[0].polygons.push_back(make_box(kCont, 0, 2100, 100, 2300, 200));
        const auto rep_diode = run_on_lib(lib);
        bool still_m2_ant = false;
        for (const auto& f : rep_diode.findings) {
            if (f.deck_rule_id == "M2.ANT.1") still_m2_ant = true;
        }
        CHECK_FALSE(still_m2_ant);
    }
}

// ============================================================================
// 3. Approved waivers, mismatched/unapproved/expired waivers, and exclusions
// ============================================================================

TEST_CASE("ic_drc:waivers suppress only matching findings with full audit trail",
          "[analog_ic][ic_drc][item1078]") {
    auto lib = make_clean_ota_library();
    // Seed ONE narrow poly strip in pmos_load (0.12 um < 0.18 um)
    lib.cells[1].polygons.push_back(make_box(kPoly, 0, 200, 100, 320, 600));
    const auto deck = make_full_cmos_deck();
    const auto wr = write_stream_bytes(lib, StreamFormat::Gdsii, 1);
    REQUIRE(wr.ok);

    SECTION("approved valid waiver suppresses matching finding and qualifies") {
        DrcWaiver w;
        w.waiver_id = "WAIV-2027-001";
        w.rule_id = "PO.W.1";
        w.cell = "pmos_load";
        w.gds_layer = kPoly;
        w.gds_datatype = 0;
        w.reason = "Foundry-approved test key poly marker";
        w.signer = "Lee Farrand <lee@leefarrand.com>";
        w.provenance = "DRB-2027-01-02#item1078";
        w.expires_utc = "2027-12-31T23:59:59Z";
        w.approved = true;

        DrcOptions opts;
        opts.as_of_utc = "2027-01-02T12:00:00Z";
        opts.waivers = {w};

        const auto rep = run_ic_drc_bytes(wr.bytes, deck, opts);
        CHECK(rep.qualified);
        CHECK(rep.unwaived_error_count == 0);
        CHECK(rep.waived_finding_count == 2);  // 2 instances of pmos_load in ota_top
        REQUIRE(rep.waiver_audit.size() == 1);
        CHECK(rep.waiver_audit[0].status == "applied");
        CHECK(rep.waiver_audit[0].matched_finding_count == 2);
        CHECK(rep.waiver_audit[0].waiver_sha256.size() == 64);
    }

    SECTION("approved waiver for one violation does NOT suppress another unwaived violation") {
        // Add a second violation on met1 in ota_top
        auto lib2 = lib;
        lib2.cells[2].polygons.push_back(make_box(kMet1, 0, 0, 4200, 100, 5000));
        const auto wr2 = write_stream_bytes(lib2, StreamFormat::Gdsii, 1);
        REQUIRE(wr2.ok);

        DrcWaiver w;
        w.waiver_id = "WAIV-2027-002";
        w.rule_id = "PO.W.1";
        w.cell = "pmos_load";
        w.reason = "Only covers PO.W.1 in pmos_load";
        w.signer = "Lee Farrand";
        w.provenance = "DRB-2027-02";
        w.expires_utc = "2027-12-31";
        w.approved = true;

        DrcOptions opts;
        opts.waivers = {w};
        const auto rep = run_ic_drc_bytes(wr2.bytes, deck, opts);
        CHECK_FALSE(rep.qualified);
        CHECK(rep.waived_finding_count == 2);
        CHECK(rep.unwaived_error_count >= 1);
        CHECK(rep.has_finding(FindingCode::MinWidth));
    }

    SECTION("unapproved, expired, or incomplete waivers fail closed") {
        DrcWaiver unapproved;
        unapproved.waiver_id = "WAIV-UNAPP";
        unapproved.rule_id = "PO.W.1";
        unapproved.cell = "pmos_load";
        unapproved.reason = "Pending review";
        unapproved.signer = "Reviewer";
        unapproved.provenance = "DRB-PENDING";
        unapproved.expires_utc = "2028-01-01";
        unapproved.approved = false;

        DrcWaiver expired = unapproved;
        expired.waiver_id = "WAIV-EXP";
        expired.approved = true;
        expired.expires_utc = "2026-06-01T00:00:00Z";

        DrcWaiver incomplete;
        incomplete.waiver_id = "WAIV-BAD";
        incomplete.rule_id = "PO.W.1";
        incomplete.approved = true;  // missing cell, signer, reason, provenance, expiry

        DrcOptions opts;
        opts.as_of_utc = "2027-01-02T00:00:00Z";
        opts.waivers = {unapproved, expired, incomplete};

        const auto rep = run_ic_drc_bytes(wr.bytes, deck, opts);
        CHECK_FALSE(rep.qualified);
        CHECK(rep.has_finding(FindingCode::WaiverInvalid));
        CHECK(rep.has_finding(FindingCode::MinWidth));
        CHECK(rep.waived_finding_count == 0);
        REQUIRE(rep.waiver_audit.size() == 3);
        CHECK(rep.waiver_audit[0].status == "rejected_unapproved");
        CHECK(rep.waiver_audit[1].status == "rejected_expired");
        CHECK(rep.waiver_audit[2].status == "rejected_incomplete");
    }

    SECTION("exclusions record audit trail and skip excluded rule/region") {
        DrcOptions opts;
        DrcExclusion ex;
        ex.exclusion_id = "EX-001";
        ex.rule_id = "PO.W.1";
        ex.reason = "Excluded test key rule";
        opts.exclusions = {ex};

        const auto rep = run_ic_drc_bytes(wr.bytes, deck, opts);
        CHECK(rep.qualified);
        CHECK(rep.rules_excluded == 1);
        CHECK(rep.exclusions.size() == 1);
        bool saw_excl = false;
        for (const auto& rc : rep.rule_coverage) {
            if (rc.deck_rule_id == "PO.W.1" && rc.excluded && rc.status == "excluded") {
                saw_excl = true;
            }
        }
        CHECK(saw_excl);
    }
}

// ============================================================================
// 4. Fail-closed qualification gates: capped, unsupported, incomplete, tampered
// ============================================================================

TEST_CASE("ic_drc:fail-closed gates block qualification", "[analog_ic][ic_drc][item1078]") {
    const auto base_lib = make_clean_ota_library();
    const auto deck = make_full_cmos_deck();

    SECTION("capped report blocks qualification") {
        auto lib = base_lib;
        // Inject 3 distinct narrow poly strips
        lib.cells[2].polygons.push_back(make_box(kPoly, 0, 0, 4200, 100, 4800));
        lib.cells[2].polygons.push_back(make_box(kPoly, 0, 1000, 4200, 1100, 4800));
        lib.cells[2].polygons.push_back(make_box(kPoly, 0, 2000, 4200, 2100, 4800));
        const auto wr = write_stream_bytes(lib, StreamFormat::Gdsii, 1);
        REQUIRE(wr.ok);

        DrcOptions opts;
        opts.max_findings = 1;
        const auto rep = run_ic_drc_bytes(wr.bytes, deck, opts);
        CHECK_FALSE(rep.qualified);
        CHECK(rep.status == QualificationStatus::Blocked);
        CHECK(rep.report_capped);
        CHECK(rep.has_finding(FindingCode::ReportCapped));
        CHECK_FALSE(rep.downstream_audit.passed);
    }

    SECTION("unsupported rule in text or JSON deck blocks qualification") {
        const auto wr = write_stream_bytes(base_lib, StreamFormat::Gdsii, 1);
        REQUIRE(wr.ok);

        const std::string text_deck =
            "UNIT um\n"
            "LAYER poly 10 0\n"
            "RULE PO.W.1 min_width poly 0.18\n"
            "RULE OPC.1 optical_proximity_model poly 0.05\n";
        const auto parsed = parse_drc_deck(text_deck, "unsupported.drc");
        REQUIRE(parsed.ok);

        const auto rep = run_ic_drc_bytes(wr.bytes, parsed.deck);
        CHECK_FALSE(rep.qualified);
        CHECK(rep.status == QualificationStatus::Blocked);
        CHECK(rep.has_unsupported_rules);
        CHECK(rep.rules_unsupported == 1);
        CHECK(rep.has_finding(FindingCode::UnsupportedRule));
        CHECK_FALSE(rep.downstream_audit.passed);

        // Unmapped layer reference in a supported rule class also fails closed
        DrcDeck bad_layer_deck = deck;
        DrcRule unmapped;
        unmapped.id = "M9.W.1";
        unmapped.rule_class = RuleClass::MinWidth;
        unmapped.layer = "met9_unmapped";
        unmapped.value_um = 0.5;
        bad_layer_deck.rules.push_back(unmapped);
        const auto rep2 = run_ic_drc_bytes(wr.bytes, bad_layer_deck);
        CHECK_FALSE(rep2.qualified);
        CHECK(rep2.has_unsupported_rules);
        CHECK(rep2.has_finding(FindingCode::UnsupportedRule));
    }

    SECTION("incomplete run blocks qualification (corrupted stream, missing top cell, simulated abort)") {
        const auto wr = write_stream_bytes(base_lib, StreamFormat::Gdsii, 1);
        REQUIRE(wr.ok);

        // 1. Simulated incomplete run
        DrcOptions opts_abort;
        opts_abort.simulate_incomplete_run = true;
        const auto rep_abort = run_ic_drc_bytes(wr.bytes, deck, opts_abort);
        CHECK_FALSE(rep_abort.qualified);
        CHECK_FALSE(rep_abort.run_complete);
        CHECK(rep_abort.status == QualificationStatus::Blocked);
        CHECK(rep_abort.has_finding(FindingCode::IncompleteRun));

        // 2. Missing top cell override
        DrcOptions opts_top;
        opts_top.top_cell_override = "nonexistent_cell";
        const auto rep_top = run_ic_drc_bytes(wr.bytes, deck, opts_top);
        CHECK_FALSE(rep_top.qualified);
        CHECK_FALSE(rep_top.run_complete);
        CHECK(rep_top.has_finding(FindingCode::IncompleteRun));

        // 3. Truncated/corrupted stream bytes
        const std::string truncated = wr.bytes.substr(0, wr.bytes.size() / 2);
        const auto rep_trunc = run_ic_drc_bytes(truncated, deck);
        CHECK_FALSE(rep_trunc.qualified);
        CHECK_FALSE(rep_trunc.run_complete);
        CHECK(rep_trunc.has_finding(FindingCode::IncompleteRun));
    }

    SECTION("tampered stream_sha256 refuses qualification and fails binding verification") {
        const auto wr = write_stream_bytes(base_lib, StreamFormat::Oasis, 1);
        REQUIRE(wr.ok);

        // First run cleanly
        const auto clean_rep = run_ic_drc_bytes(wr.bytes, deck);
        REQUIRE(clean_rep.qualified);

        // Flip 1 byte in stream
        std::string tampered = wr.bytes;
        tampered[tampered.size() / 2] ^= 0x01;

        // 1. Passing expected_stream_sha256 of original stream with tampered bytes refuses qualification
        DrcOptions opts;
        opts.expected_stream_sha256 = wr.stream_sha256;
        const auto rep_tampered = run_ic_drc_bytes(tampered, deck, opts);
        CHECK_FALSE(rep_tampered.qualified);
        CHECK_FALSE(rep_tampered.stream_binding_verified);
        CHECK(rep_tampered.status == QualificationStatus::Blocked);
        CHECK(rep_tampered.has_finding(FindingCode::StreamBindingMismatch));
        CHECK_FALSE(rep_tampered.downstream_audit.passed);

        // 2. Verifying clean DRC report against tampered stream bytes MUST fail
        const auto vres = verify_drc_report_stream_binding(clean_rep, tampered);
        CHECK_FALSE(vres.valid);
    }
}

// ============================================================================
// 5. Deck parsers (text & JSON), file helpers, and CLI --ic-drc end-to-end
// ============================================================================

TEST_CASE("ic_drc:text and JSON deck parsing and CLI --ic-drc end-to-end",
          "[analog_ic][ic_drc][item1078]") {
    TempDir td("cli");
    const auto lib = make_clean_ota_library();
    const auto wr_gds = write_stream_bytes(lib, StreamFormat::Gdsii, 5);
    REQUIRE(wr_gds.ok);
    const fs::path gds_path = td.write("ota.gds", wr_gds.bytes);

    StreamAuditRecord audit;
    audit.format = StreamFormat::Gdsii;
    audit.stream_sha256 = wr_gds.stream_sha256;
    audit.stream_bytes = wr_gds.bytes.size();
    audit.pdk_id = "synthfoundry-open180-1.0.0-1p5m";
    audit.top_cell = "ota_top";
    audit.dbu_per_um = 1000;
    audit.grid_step_dbu = 5;
    audit.stats = wr_gds.stats;
    audit.verified = true;
    audit.stream_path = "ota.gds";
    td.write("ota.audit.json", serialize_audit_record_json(audit));

    // Write comprehensive text deck exercising all text directives
    const std::string text_deck =
        "NAME synth180_text_full\n"
        "VERSION 2.0.0\n"
        "UNIT um\n"
        "GRID 0.005\n"
        "LAYER nwell 1 0\n"
        "LAYER active 5 0\n"
        "LAYER ntap 6 0\n"
        "LAYER poly 10 0\n"
        "LAYER cont 15 0\n"
        "LAYER met1 20 0\n"
        "LAYER via1 25 0\n"
        "LAYER met2 30 0\n"
        "RULE PO.W.1 min_width poly 0.18\n"
        "RULE M1.S.1 min_space met1 0.23\n"
        "RULE PO.AC.S.1 min_space_cross poly active 0.15 allow_overlap\n"
        "RULE M1.CO.E.1 enclosure met1 cont 0.06\n"
        "RULE PO.AC.GE.1 gate_extension poly active 0.20\n"
        "RULE NW.W.1 well_min_width nwell 0.80\n"
        "RULE NW.S.1 well_space nwell 0.80\n"
        "RULE NW.LU.1 well_tap_distance nwell active ntap 5.0\n"
        "RULE M1.D.1 density met1 15.0 85.0 10.0 5.0 requires_final_fill=true\n"
        "RULE M1.ANT.1 antenna met1 poly active cont 20.0\n";
    const fs::path deck_path = td.write("full.drc", text_deck);

    // Verify run_ic_drc_file directly
    const auto parsed_txt = read_drc_deck_file(deck_path);
    REQUIRE(parsed_txt.ok);
    const auto file_rep = run_ic_drc_file(gds_path, parsed_txt.deck);
    CHECK(file_rep.qualified);
    CHECK(verify_drc_report_stream_binding(file_rep, wr_gds.bytes).valid);

    // Also verify JSON deck parser
    const std::string json_deck = R"({
      "schema": "kr.ic-drc-deck.v1",
      "name": "synth180_json_deck",
      "version": "1.5.0",
      "unit": "um",
      "layers": [
        {"name": "poly", "gds_layer": 10, "gds_datatype": 0},
        {"name": "met1", "gds_layer": 20, "gds_datatype": 0}
      ],
      "rules": [
        {"id": "PO.W.1", "rule_class": "min_width", "layer": "poly", "value_um": 0.18},
        {"id": "M1.D.1", "rule_class": "density", "layer": "met1", "min_density_pct": 15.0,
         "max_density_pct": 85.0, "window_um": 10.0, "step_um": 5.0, "requires_final_fill": true}
      ]
    })";
    const auto parsed_json = parse_drc_deck(json_deck, "json_deck.json");
    REQUIRE(parsed_json.ok);
    CHECK(run_ic_drc_bytes(wr_gds.bytes, parsed_json.deck).qualified);

    // Invalid deck error checks
    CHECK_FALSE(parse_drc_deck("").ok);
    CHECK_FALSE(parse_drc_deck("{not valid json").ok);
    CHECK_FALSE(parse_drc_deck("{\"schema\":\"wrong\"}").ok);
    CHECK_FALSE(parse_drc_deck("GRID -1").ok);
    CHECK_FALSE(parse_drc_deck("UNKNOWN_DIR 1 2").ok);
    CHECK_FALSE(read_drc_deck_file(td.path / "missing.drc").ok);

    // End-to-end CLI --ic-drc job with stream_audit_path + output files + --verify-ic-stream
    const fs::path job_path = td.write("drc_job.json", R"({
      "schema": "kr.ic-drc-job.v1",
      "stream_path": "ota.gds",
      "stream_audit_path": "ota.audit.json",
      "deck_path": "full.drc",
      "format": "gdsii",
      "top_cell": "ota_top",
      "as_of_utc": "2027-01-02T00:00:00Z",
      "report_output_path": "drc_report.json",
      "downstream_audit_output_path": "drc_downstream.json"
    })");

    std::ostringstream out, err;
    const int rc = kr::run_cli({"--ic-drc", job_path.string()}, out, err);
    INFO("stderr: " << err.str());
    INFO("stdout: " << out.str());
    CHECK(rc == 0);
    CHECK(fs::exists(td.path / "drc_report.json"));
    CHECK(fs::exists(td.path / "drc_downstream.json"));

    // Verify the written DownstreamAuditEnvelope using Item 1077 --verify-ic-stream!
    std::ostringstream vout, verr;
    const int vrc = kr::run_cli(
        {"--verify-ic-stream", (td.path / "drc_downstream.json").string()}, vout, verr);
    CHECK(vrc == 0);

    // Tamper stream file after DRC and verify --ic-drc fails closed (exit != 0)
    std::string bad_gds = wr_gds.bytes;
    bad_gds[bad_gds.size() - 5] ^= 0xFF;
    td.write("ota.gds", bad_gds);
    std::ostringstream tout, terr;
    const int trc = kr::run_cli({"--ic-drc", job_path.string()}, tout, terr);
    CHECK(trc != 0);
    CHECK(tout.str().find("ic_drc.stream_binding_mismatch") != std::string::npos);

    // Usage error when --ic-drc is missing its argument
    std::ostringstream uout, uerr;
    CHECK(kr::run_cli({"--ic-drc"}, uout, uerr) != 0);

    // Remote URI rejected in job JSON
    const fs::path remote_job = td.write("remote_job.json", R"({
      "schema": "kr.ic-drc-job.v1",
      "stream_path": "https://example.com/ota.gds",
      "deck_path": "full.drc"
    })");
    const auto rrep = run_ic_drc_job_file(remote_job);
    CHECK_FALSE(rrep.qualified);
    CHECK(rrep.has_finding(FindingCode::SchemaInvalid));
}

// ============================================================================
// 6. Comprehensive edge-case, transform, PDK, and error-path coverage
// ============================================================================

TEST_CASE("ic_drc:edge cases, transforms, exclusions, waivers, and PDK/CLI error paths",
          "[analog_ic][ic_drc][item1078]") {
    TempDir td("edge");

    // 1. DbuBox helpers, enum labels/parsers, JSON escaping
    DbuBox b{10, 20, 30, 50};
    CHECK(b.width() == 20);
    CHECK(b.height() == 30);
    CHECK(b.valid());
    CHECK(b.non_empty());
    CHECK(std::string(finding_severity_label(FindingSeverity::Warning)) == "warning");
    CHECK(parse_rule_class("unknown_rule") == std::nullopt);
    CHECK(parse_well_latchup_kind("unknown_well") == std::nullopt);
    CHECK(parse_well_latchup_kind("well_min_width") == WellLatchupKind::WellMinWidth);
    CHECK(parse_well_latchup_kind("well_spacing") == WellLatchupKind::WellSpacing);
    CHECK(parse_well_latchup_kind("well_tap_distance") == WellLatchupKind::WellTapDistance);

    // 2. Rotated instances (90/180/270/45 deg), vertical & diagonal paths, vertical width/spacing,
    //    explicit "layer:datatype" rule reference, region_dbu exclusion & witness_dbu waiver
    StreamLibrary lib;
    lib.dbu_per_um = 1000;
    lib.top_cell = "rot_top";
    StreamCell sub;
    sub.name = "leaf";
    sub.polygons.push_back(make_box(kMet1, 0, 0, 0, 1000, 100));  // horizontal narrow (height 0.10 < 0.23)
    sub.polygons.push_back(make_box(kMet1, 0, 0, 200, 1000, 300));  // vertical spacing 0.10 < 0.23
    StreamCell top;
    top.name = "rot_top";
    top.instances.push_back({"leaf", {0, 0, false, 0.0, 1.0}});
    top.instances.push_back({"leaf", {3000, 0, false, 90.0, 1.0}});
    top.instances.push_back({"leaf", {6000, 0, false, 180.0, 1.0}});
    top.instances.push_back({"leaf", {9000, 0, true, 270.0, 1.0}});
    top.instances.push_back({"leaf", {12000, 0, false, 45.0, 1.0}});
    // Vertical and diagonal paths
    StreamPath vpath;
    vpath.layer = kMet2; vpath.datatype = 0; vpath.width_dbu = 400;
    vpath.end_type = PathEndType::HalfWidth;
    vpath.points = {{2000, 2000}, {2000, 4000}, {2500, 4500}};
    top.paths.push_back(vpath);
    lib.cells = {sub, top};

    const auto wr = write_stream_bytes(lib, StreamFormat::Gdsii, 1);
    REQUIRE(wr.ok);

    // Explicit layer:datatype syntax ("20:0") + region_dbu exclusion + witness_dbu waiver
    DrcDeck d;
    d.name = "rot_deck";
    d.rules.push_back({"M1.W", RuleClass::MinWidth, "", "20:0", "", "", "", {}, {}, "",
                       WellLatchupKind::WellMinWidth, 0.23, false, false, 0, 100, 10, 5, 0, false,
                       true, ""});
    d.rules.push_back({"M1.S", RuleClass::MinSpacing, "", "20:0", "", "", "", {}, {}, "",
                       WellLatchupKind::WellMinWidth, 0.23, false, false, 0, 100, 10, 5, 0, false,
                       true, ""});
    const auto rep_rot = run_ic_drc_bytes(wr.bytes, d);
    CHECK_FALSE(rep_rot.qualified);
    CHECK(rep_rot.has_finding(FindingCode::MinWidth));
    CHECK(rep_rot.has_finding(FindingCode::MinSpacing));

    // Region exclusion & witness-scoped waiver via CLI job JSON (exercises parse_dbu_box_json + json_escape)
    const fs::path rot_gds = td.write("rot.gds", wr.bytes);
    td.write("rot.drc",
             "PDK synthfoundry-open180-1.0.0-1p5m\n"
             "METAL_STACK 1P5M\n"
             "UNIT nm\n"
             "GRID 5\n"
             "LAYER met1 20 0\n"
             "RULE M1.W min_width met1 230\n"
             "RULE M1.S min_space met1 230\n");
    const fs::path rot_job = td.write("rot_job.json", R"({
      "schema": "kr.ic-drc-job.v1",
      "stream_path": "rot.gds",
      "deck_path": "rot.drc",
      "exclusions": [
        {"exclusion_id": "EX-REG", "rule_id": "M1.S", "cell": "leaf",
         "region_dbu": {"x1": -5000, "y1": -5000, "x2": 20000, "y2": 20000},
         "reason": "Escaped \"quote\"\t\\slash\nline"}
      ],
      "waivers": [
        {"waiver_id": "W-BOX", "rule_id": "M1.W", "cell": "leaf",
         "gds_layer": 20, "gds_datatype": 0,
         "witness_dbu": {"x1": -5000, "y1": -5000, "x2": 20000, "y2": 20000},
         "reason": "Waived leaf width", "signer": "Lee", "provenance": "DRB-1",
         "expires_utc": "2028-01-01", "approved": true}
      ]
    })");
    const auto rot_job_rep = run_ic_drc_job_file(rot_job);
    CHECK(rot_job_rep.qualified);
    CHECK(rot_job_rep.json().find("\\\"quote\\\"") != std::string::npos);

    // 3. Comprehensive JSON & text deck parser edge cases
    const std::string rich_json_deck = R"({
      "schema": "kr.ic-drc-deck.v1",
      "name": "rich_nm_deck",
      "version": "1.1.0",
      "unit": "nm",
      "layers": [
        {"name": "nwell", "gds_layer": 1, "gds_datatype": 0},
        {"name": "active", "gds_layer": 5, "gds_datatype": 0},
        {"name": "ntap", "gds_layer": 6, "gds_datatype": 0},
        {"name": "poly", "gds_layer": 10, "gds_datatype": 0},
        {"name": "cont", "gds_layer": 15, "gds_datatype": 0},
        {"name": "met1", "gds_layer": 20, "gds_datatype": 0},
        {"name": "via1", "gds_layer": 25, "gds_datatype": 0},
        {"name": "met2", "gds_layer": 30, "gds_datatype": 0}
      ],
      "rules": [
        {"id": "W1", "rule_class": "well_latchup", "well_kind": "well_tap_distance",
         "layer": "nwell", "secondary_layer": "active", "tertiary_layer": "ntap", "value": 5000},
        {"id": "A2", "rule_class": "antenna", "layer": "met2", "secondary_layer": "poly",
         "tertiary_layer": "active", "contact_layer": "cont",
         "cumulative_metal_layers": ["met1"], "cumulative_via_layers": ["via1"],
         "max_antenna_ratio": 30.0},
        {"id": "EX1", "rule_class": "exotic_opc_rule", "layer": "met1"}
      ]
    })";
    const auto p_rich = parse_drc_deck(rich_json_deck, "rich.json");
    REQUIRE(p_rich.ok);
    CHECK(p_rich.deck.rules.size() == 3);
    CHECK(p_rich.deck.rules[2].rule_class == RuleClass::Unsupported);

    // Malformed JSON decks
    CHECK_FALSE(parse_drc_deck(R"({"schema":"kr.ic-drc-deck.v1","name":"x","layers":"bad","rules":[]})").ok);
    CHECK_FALSE(parse_drc_deck(R"({"schema":"kr.ic-drc-deck.v1","name":"x","layers":[{"name":"","gds_layer":-1}],"rules":[]})").ok);
    CHECK_FALSE(parse_drc_deck(R"({"schema":"kr.ic-drc-deck.v1","name":"x","rules":[]})").ok);
    CHECK_FALSE(parse_drc_deck(R"({"schema":"kr.ic-drc-deck.v1","name":"x","rules":[123]})").ok);
    CHECK_FALSE(parse_drc_deck(R"({"schema":"kr.ic-drc-deck.v1","name":"x","rules":[{"id":""}]})").ok);

    // Malformed text decks & extra text options
    CHECK_FALSE(parse_drc_deck("LAYER bad x y\n").ok);
    CHECK_FALSE(parse_drc_deck("RULE poly.min_width nan\n").ok);
    CHECK_FALSE(parse_drc_deck("RULE R1 min_width poly bad\n").ok);
    CHECK_FALSE(parse_drc_deck("RULE R1 enclosure met1 cont bad\n").ok);
    CHECK_FALSE(parse_drc_deck("RULE R1 well_tap_distance nwell active ntap bad\n").ok);
    CHECK_FALSE(parse_drc_deck("RULE R1 density met1 bad 80 10 5\n").ok);
    CHECK_FALSE(parse_drc_deck("RULE R1 antenna met1 poly active cont bad\n").ok);
    CHECK_FALSE(parse_drc_deck("# only comments\n").ok);
    const auto p_sh = parse_drc_deck(
        "RULE poly.exotic_check 0.1\n"
        "RULE E1 enclosure met1 cont 0.05 only_overlapping\n"
        "RULE D1 density met1 10 90 10 5 requires_final_fill=false\n");
    REQUIRE(p_sh.ok);
    CHECK(p_sh.deck.rules[0].rule_class == RuleClass::Unsupported);
    CHECK(p_sh.deck.rules[1].only_overlapping);
    CHECK_FALSE(p_sh.deck.rules[2].requires_final_fill);

    // 4. Empty deck, missing file, unregistered PDK, tampered report verification, job error paths
    DrcDeck empty_deck;
    empty_deck.name = "empty";
    CHECK(run_ic_drc_bytes(wr.bytes, empty_deck).has_finding(FindingCode::DeckInvalid));
    CHECK(run_ic_drc_file(td.path / "nope.gds", d).has_finding(FindingCode::IoError));

    kr::pdk::PdkRegistry empty_reg;
    CHECK(run_ic_drc_with_pdk(wr.bytes, empty_reg, "missing_pdk").has_finding(FindingCode::PdkUnavailable));

    DrcDeck pdk_deck = d;
    pdk_deck.pdk_id = "missing_pdk";
    CHECK(run_ic_drc_bytes(wr.bytes, pdk_deck, {}, &empty_reg).has_finding(FindingCode::PdkUnavailable));

    // Tampered report metadata rejected by verify_drc_report_stream_binding
    auto good_rep = run_ic_drc_file(rot_gds, d);
    good_rep.qualified = !good_rep.qualified;  // disagree with downstream_audit.passed
    CHECK_FALSE(verify_drc_report_stream_binding(good_rep, wr.bytes).valid);

    // CLI job error paths
    CHECK(run_ic_drc_job_file(td.path / "missing_job.json").has_finding(FindingCode::IoError));
    CHECK(run_ic_drc_job_file(td.write("bad.json", "{bad")).has_finding(FindingCode::SchemaInvalid));
    CHECK(run_ic_drc_job_file(td.write("bad_fmt.json", R"({
      "schema":"kr.ic-drc-job.v1","stream_path":"rot.gds","deck_path":"rot.drc","format":"svg"
    })")).has_finding(FindingCode::SchemaInvalid));
    CHECK(run_ic_drc_job_file(td.write("no_deck.json", R"({
      "schema":"kr.ic-drc-job.v1","stream_path":"rot.gds"
    })")).has_finding(FindingCode::DeckInvalid));
    CHECK(run_ic_drc_job_file(td.write("missing_stream.json", R"({
      "schema":"kr.ic-drc-job.v1","stream_path":"missing.gds","deck_path":"rot.drc"
    })")).has_finding(FindingCode::IoError));
    CHECK(run_ic_drc_job_file(td.write("missing_audit.json", R"({
      "schema":"kr.ic-drc-job.v1","stream_path":"rot.gds","stream_audit_path":"no.json","deck_path":"rot.drc"
    })")).has_finding(FindingCode::IoError));
    CHECK(run_ic_drc_job_file(td.write("bad_audit.json", R"({
      "schema":"kr.ic-drc-job.v1","stream_path":"rot.gds","stream_audit_path":"bad.json","deck_path":"rot.drc"
    })")).has_finding(FindingCode::StreamBindingMismatch));
    CHECK(run_ic_drc_job_file(td.write("remote_deck.json", R"({
      "schema":"kr.ic-drc-job.v1","stream_path":"rot.gds","deck_path":"http://evil/a.drc"
    })")).has_finding(FindingCode::SchemaInvalid));
    CHECK(run_ic_drc_job_file(td.write("bad_pdk.json", R"({
      "schema":"kr.ic-drc-job.v1","stream_path":"rot.gds","pdk_manifest":"nope/pdk.json"
    })")).has_finding(FindingCode::PdkUnavailable));

    // Exercise PDK job path without explicit deck_path (uses PDK's registered synth180_1p5m.drc)
    const fs::path pdk_copy = td.path / "pdk_synth180";
    fs::copy(synth180_manifest().parent_path(), pdk_copy, fs::copy_options::recursive);
    const fs::path pdk_job = td.write("pdk_job.json", R"({
      "schema": "kr.ic-drc-job.v1",
      "stream_path": "rot.gds",
      "pdk_manifest": "pdk_synth180/pdk_manifest.json"
    })");
    const auto pdk_job_rep = run_ic_drc_job_file(pdk_job);
    CHECK(pdk_job_rep.deck_name == "synth180_drc_1p5m");
    CHECK(pdk_job_rep.has_finding(FindingCode::MinWidth));
}

