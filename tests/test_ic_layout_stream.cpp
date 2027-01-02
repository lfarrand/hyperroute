// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/analog_ic_layout.hpp"
#include "kr/analog_ic_schematic.hpp"
#include "kr/cli.hpp"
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
using namespace kr::ic_stream;

struct TempDir {
    fs::path path;
    explicit TempDir(const std::string& tag) {
        static std::atomic<int> counter{0};
        path = fs::temp_directory_path() /
               ("kr_ic_stream_test_" + tag + "_" + std::to_string(counter.fetch_add(1)));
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

std::string read_bytes(const fs::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

fs::path synth180_manifest() {
    return fs::path(KR_SOURCE_DIR) / "tests" / "fixtures" / "pdk_synth180" / "pdk_manifest.json";
}

kr::pdk::PdkRegistry make_synth180_registry() {
    kr::pdk::PdkRegistry reg;
    const auto res = reg.register_pdk(synth180_manifest());
    REQUIRE(res.valid);
    return reg;
}

kr::analog_ic::AnalogIcSchematic make_ota_schematic() {
    using namespace kr::analog_ic;
    AnalogIcSchematic s;
    s.schema = std::string(kSchematicSchema);
    s.name = "ota_stream_test";
    s.pdk_id = "synthfoundry-open180-1.0.0-1p5m";
    s.model_corner = "tt";
    s.length_unit = "um";
    s.top_cell = "ota_top";
    s.global_params = {{"W_UNIT", "2.0"}, {"L_MIN", "0.18"}};
    s.supplies = {
        {"VDD", "power", 1.8, true},
        {"VSS", "ground", 0.0, true},
    };
    s.sim_directives = {"VDD VDD 0 1.8", "VSS VSS 0 0", ".op"};

    SchematicCell mirror;
    mirror.name = "current_mirror";
    mirror.ports = {"IREF", "IOUT", "VDD", "VSS"};
    mirror.default_params = {{"W_MIR", "2.5"}, {"L_MIR", "0.36"}, {"NF_MIR", "2"}, {"RATIO", "2"}};
    {
        DeviceInstance m_ref;
        m_ref.instance_id = "M_REF";
        m_ref.device_name = "nmos_1v8";
        m_ref.terminals = {{"D", "IREF"}, {"G", "IREF"}, {"S", "VSS"}, {"B", "VSS"}};
        m_ref.params.w_expr = "${W_MIR}";
        m_ref.params.l_expr = "${L_MIR}";
        m_ref.params.nf_expr = "${NF_MIR}";
        m_ref.params.m = 1;
        mirror.devices.push_back(std::move(m_ref));

        DeviceInstance m_out;
        m_out.instance_id = "M_OUT";
        m_out.device_name = "nmos_1v8";
        m_out.terminals = {{"D", "IOUT"}, {"G", "IREF"}, {"S", "VSS"}, {"B", "VSS"}};
        m_out.params.w_expr = "${W_MIR}";
        m_out.params.l_expr = "${L_MIR}";
        m_out.params.nf_expr = "${NF_MIR}";
        m_out.params.m_expr = "${RATIO}";
        mirror.devices.push_back(std::move(m_out));
    }

    SchematicCell diff;
    diff.name = "diff_pair";
    diff.ports = {"INP", "INN", "OUTP", "OUTN", "TAIL", "VDD", "VSS"};
    diff.default_params = {
        {"W_IN", "4.0"}, {"L_IN", "${L_MIN}"}, {"NF_IN", "4"},
        {"W_LOAD", "3.0"}, {"L_LOAD", "0.36"},
    };
    {
        DeviceInstance m_inp;
        m_inp.instance_id = "M_INP";
        m_inp.device_name = "nmos_1v8";
        m_inp.terminals = {{"D", "OUTN"}, {"G", "INP"}, {"S", "TAIL"}, {"B", "VSS"}};
        m_inp.params.w_expr = "${W_IN}";
        m_inp.params.l_expr = "${L_IN}";
        m_inp.params.nf_expr = "${NF_IN}";
        m_inp.params.m = 2;
        diff.devices.push_back(std::move(m_inp));

        DeviceInstance m_inn;
        m_inn.instance_id = "M_INN";
        m_inn.device_name = "nmos_1v8";
        m_inn.terminals = {{"D", "OUTP"}, {"G", "INN"}, {"S", "TAIL"}, {"B", "VSS"}};
        m_inn.params.w_expr = "${W_IN}";
        m_inn.params.l_expr = "${L_IN}";
        m_inn.params.nf_expr = "${NF_IN}";
        m_inn.params.m = 2;
        diff.devices.push_back(std::move(m_inn));

        DeviceInstance m_lp;
        m_lp.instance_id = "M_LOAD_P";
        m_lp.device_name = "pmos_1v8";
        m_lp.terminals = {{"D", "OUTN"}, {"G", "OUTN"}, {"S", "VDD"}, {"B", "VDD"}};
        m_lp.params.w_expr = "${W_LOAD}";
        m_lp.params.l_expr = "${L_LOAD}";
        m_lp.params.nf = 2;
        m_lp.params.m = 1;
        diff.devices.push_back(std::move(m_lp));

        DeviceInstance m_ln;
        m_ln.instance_id = "M_LOAD_N";
        m_ln.device_name = "pmos_1v8";
        m_ln.terminals = {{"D", "OUTP"}, {"G", "OUTN"}, {"S", "VDD"}, {"B", "VDD"}};
        m_ln.params.w_expr = "${W_LOAD}";
        m_ln.params.l_expr = "${L_LOAD}";
        m_ln.params.nf = 2;
        m_ln.params.m = 1;
        diff.devices.push_back(std::move(m_ln));
    }

    SchematicCell top;
    top.name = "ota_top";
    top.ports = {"INP", "INN", "OUTP", "OUTN", "IBIAS", "VDD", "VSS"};
    {
        SubcellInstance x_mir;
        x_mir.instance_id = "X_MIR";
        x_mir.cell_name = "current_mirror";
        x_mir.port_connections = {{"IREF", "IBIAS"}, {"IOUT", "TAIL"}, {"VDD", "VDD"}, {"VSS", "VSS"}};
        top.subcells.push_back(std::move(x_mir));

        SubcellInstance x_diff;
        x_diff.instance_id = "X_DIFF";
        x_diff.cell_name = "diff_pair";
        x_diff.port_connections = {
            {"INP", "INP"}, {"INN", "INN"}, {"OUTP", "OUTP"}, {"OUTN", "OUTN"},
            {"TAIL", "TAIL"}, {"VDD", "VDD"}, {"VSS", "VSS"},
        };
        top.subcells.push_back(std::move(x_diff));
    }

    s.cells = {std::move(mirror), std::move(diff), std::move(top)};
    return s;
}

kr::analog_ic_layout::AnalogIcLayout make_ota_layout(const kr::pdk::PdkRegistry& reg) {
    using namespace kr::analog_ic_layout;
    const auto schem = make_ota_schematic();
    PlaceAndRouteOptions opts;
    opts.layout_name = "ota_stream_layout";
    opts.create_subcell_hierarchy = true;
    opts.add_well_ties = true;
    opts.add_guard_rings = true;
    opts.route_nets = true;

    MatchingConstraintSpec cc;
    cc.name = "input_pair_cc";
    cc.pattern = MatchingPattern::CommonCentroid2D;
    cc.axis = SymmetryAxis::Vertical;
    cc.schematic_targets = {"/X_DIFF/M_INP", "/X_DIFF/M_INN"};
    cc.rows = 2;
    cc.cols = 2;
    cc.add_dummies = true;
    cc.add_guard_ring = true;
    cc.guard_ring_net = "VSS";
    opts.matching_constraints.push_back(std::move(cc));

    const auto pr = place_and_route_analog_cell(schem, reg, opts);
    REQUIRE(pr.ok);
    REQUIRE(pr.check.valid);
    return pr.layout;
}

StreamLibrary make_rich_stream_library() {
    StreamLibrary lib;
    lib.name = "RICH_TEST_LIB";
    lib.dbu_per_um = 1000;
    lib.user_unit_um = 1.0;
    lib.top_cell = "TOP_CELL";

    StreamCell unit;
    unit.name = "UNIT_CELL";
    // Axis-aligned rectangle
    unit.polygons.push_back({10, 0, {{0, 0}, {500, 0}, {500, 300}, {0, 300}}});
    // Non-rectangular L-shaped 6-vertex polygon
    unit.polygons.push_back(
        {20, 1, {{0, 0}, {600, 0}, {600, 200}, {200, 200}, {200, 500}, {0, 500}}});
    // Flush and HalfWidth paths
    unit.paths.push_back({30, 0, 200, PathEndType::HalfWidth, {{0, 100}, {400, 100}, {400, 400}}});
    unit.paths.push_back({40, 0, 280, PathEndType::Flush, {{-100, -100}, {300, -100}}});
    unit.texts.push_back({20, 0, "PIN_A", {250, 150, false, 0.0, 1.0}});

    StreamCell top;
    top.name = "TOP_CELL";
    // Exercise all 8 D4 orientations + arbitrary angle & magnification
    const std::array<kr::analog_ic_layout::Orientation, 8> d4s = {
        kr::analog_ic_layout::Orientation::R0,   kr::analog_ic_layout::Orientation::R90,
        kr::analog_ic_layout::Orientation::R180, kr::analog_ic_layout::Orientation::R270,
        kr::analog_ic_layout::Orientation::MX,   kr::analog_ic_layout::Orientation::MXR90,
        kr::analog_ic_layout::Orientation::MY,   kr::analog_ic_layout::Orientation::MYR90,
    };
    for (std::size_t i = 0; i < d4s.size(); ++i) {
        kr::analog_ic_layout::TransformDbu dtf;
        dtf.x_dbu = static_cast<std::int64_t>(i) * 2000;
        dtf.y_dbu = 0;
        dtf.orientation = d4s[i];
        top.instances.push_back({"UNIT_CELL", stream_transform_from_d4(dtf)});
    }
    // Non-orthogonal angle + magnification placement
    top.instances.push_back({"UNIT_CELL", {0, 5000, true, 45.0, 2.0}});
    // AREF 2D regular grid (OASIS rep type 1)
    top.arrays.push_back({"UNIT_CELL", {1000, 10000, false, 0.0, 1.0}, 3, 2, 1200, 0, 0, 1500});
    // AREF 1D X-array (OASIS rep type 2)
    top.arrays.push_back({"UNIT_CELL", {1000, 16000, false, 90.0, 1.0}, 4, 1, 1000, 0, 0, 0});
    // AREF 1D Y-array (OASIS rep type 3)
    top.arrays.push_back({"UNIT_CELL", {8000, 16000, true, 180.0, 1.0}, 1, 3, 0, 0, 0, 1100});
    // AREF arbitrary rotated 2D (OASIS rep type 8)
    top.arrays.push_back({"UNIT_CELL", {15000, 10000, false, 45.0, 1.5}, 2, 2, 1000, 500, -500, 1000});
    // AREF arbitrary 1D diagonal (OASIS rep type 9)
    top.arrays.push_back({"UNIT_CELL", {20000, 10000, false, 0.0, 1.0}, 3, 1, 800, -400, 0, 0});
    top.texts.push_back({30, 0, "TOP_LABEL", {500, 500, false, 0.0, 1.0}});

    lib.cells = {std::move(unit), std::move(top)};
    return lib;
}

}  // namespace

TEST_CASE("ic_layout_stream:export and verify OTA layout to GDSII and OASIS",
          "[analog_ic][gdsii][oasis][item1077]") {
    const auto reg = make_synth180_registry();
    const auto layout = make_ota_layout(reg);
    const std::string layout_json_before = kr::analog_ic_layout::serialize_layout_json(layout);

    StreamExportOptions gds_opts;
    gds_opts.format = StreamFormat::Gdsii;
    gds_opts.required_format = StreamFormat::Gdsii;
    gds_opts.require_tapeout_stage = true;
    const auto gds1 = export_and_verify_layout_stream(layout, reg, gds_opts);
    const auto gds2 = export_and_verify_layout_stream(layout, reg, gds_opts);

    REQUIRE(gds1.ok);
    REQUIRE(gds2.ok);
    CHECK(gds1.bytes == gds2.bytes);
    CHECK(gds1.audit.stream_sha256 == gds2.audit.stream_sha256);
    CHECK(gds1.audit.verified);
    CHECK(gds1.comparison.equivalent);
    CHECK(gds1.audit.format == StreamFormat::Gdsii);
    CHECK(gds1.audit.top_cell == "ota_top");
    CHECK(gds1.audit.dbu_per_um == 1000);
    CHECK(gds1.audit.grid_step_dbu == 5);
    CHECK(gds1.audit.stats.cell_count >= 3);
    CHECK(gds1.audit.stats.polygon_count > 0);
    CHECK(gds1.audit.stats.path_count > 0);
    CHECK(gds1.audit.stats.text_count > 0);
    CHECK(gds1.audit.stats.sref_count > 0);
    CHECK(gds1.audit.stats.aref_count > 0);  // Well-tie 1x2 contact arrays exported as AREF!

    StreamExportOptions oas_opts = gds_opts;
    oas_opts.format = StreamFormat::Oasis;
    oas_opts.required_format = StreamFormat::Oasis;
    const auto oas1 = export_and_verify_layout_stream(layout, reg, oas_opts);
    const auto oas2 = export_and_verify_layout_stream(layout, reg, oas_opts);

    REQUIRE(oas1.ok);
    REQUIRE(oas2.ok);
    CHECK(oas1.bytes == oas2.bytes);
    CHECK(oas1.audit.stream_sha256 == oas2.audit.stream_sha256);
    CHECK(oas1.audit.verified);
    CHECK(oas1.comparison.equivalent);
    CHECK(oas1.audit.format == StreamFormat::Oasis);
    CHECK(oas1.audit.stats == gds1.audit.stats);

    // Cross-format geometric equivalence between GDSII readback and OASIS readback
    const auto xcmp = compare_stream_libraries(gds1.readback_library, oas1.readback_library);
    CHECK(xcmp.equivalent);
    CHECK(xcmp.differences.empty());

    // Input layout was never mutated
    CHECK(kr::analog_ic_layout::serialize_layout_json(layout) == layout_json_before);
}

TEST_CASE("ic_layout_stream:all transforms, polygons, paths, labels and AREF repetitions round-trip",
          "[analog_ic][gdsii][oasis][item1077]") {
    const StreamLibrary lib = make_rich_stream_library();

    // Verify D4 helper round-trip for all 8 orientations
    for (int i = 0; i < 8; ++i) {
        kr::analog_ic_layout::TransformDbu d4{100 * i, -50 * i,
                                              static_cast<kr::analog_ic_layout::Orientation>(i)};
        const auto stf = stream_transform_from_d4(d4);
        const auto back = stream_transform_to_d4(stf);
        REQUIRE(back.has_value());
        CHECK(*back == d4);
    }
    CHECK_FALSE(stream_transform_to_d4({0, 0, false, 45.0, 1.0}).has_value());
    CHECK_FALSE(stream_transform_to_d4({0, 0, false, 0.0, 2.0}).has_value());

    // GDSII round-trip
    const auto gwr = write_gdsii_bytes(lib, 5);
    REQUIRE(gwr.ok);
    REQUIRE(detect_stream_format(gwr.bytes) == StreamFormat::Gdsii);
    const auto grd = read_gdsii_bytes(gwr.bytes);
    REQUIRE(grd.ok);
    CHECK(grd.stream_sha256 == gwr.stream_sha256);
    const auto gcmp = compare_stream_libraries(lib, grd.library);
    CHECK(gcmp.equivalent);

    // OASIS with CRC32 round-trip
    const auto owr = write_oasis_bytes(lib, 5, true);
    REQUIRE(owr.ok);
    REQUIRE(detect_stream_format(owr.bytes) == StreamFormat::Oasis);
    const auto ord = read_oasis_bytes(owr.bytes);
    REQUIRE(ord.ok);
    CHECK(ord.stream_sha256 == owr.stream_sha256);
    const auto ocmp = compare_stream_libraries(lib, ord.library);
    CHECK(ocmp.equivalent);

    // OASIS without CRC32 (validation scheme 0) round-trip
    const auto owr0 = write_oasis_bytes(lib, 5, false);
    REQUIRE(owr0.ok);
    const auto ord0 = read_oasis_bytes(owr0.bytes);
    REQUIRE(ord0.ok);
    CHECK(compare_stream_libraries(lib, ord0.library).equivalent);

    // Cross-format agreement between GDSII readback and OASIS readback
    CHECK(compare_stream_libraries(grd.library, ord.library).equivalent);
    CHECK(gwr.json().find("\"ok\":true") != std::string::npos);
    CHECK(grd.json().find("\"ok\":true") != std::string::npos);
    CHECK(gcmp.json().find("\"equivalent\":true") != std::string::npos);
}

TEST_CASE("ic_layout_stream:top cell selection, foundry format gate, DBU scaling and custom layers",
          "[analog_ic][gdsii][oasis][item1077]") {
    const auto reg = make_synth180_registry();
    const auto layout = make_ota_layout(reg);

    // Select child cell 'diff_pair_X_DIFF' as top cell and verify unreachable 'ota_top' is pruned
    StreamExportOptions sub_opts;
    sub_opts.format = StreamFormat::Oasis;
    sub_opts.top_cell_override = "diff_pair_X_DIFF";
    sub_opts.prune_unreachable_cells = true;
    const auto sub_res = export_and_verify_layout_stream(layout, reg, sub_opts);
    REQUIRE(sub_res.ok);
    CHECK(sub_res.audit.top_cell == "diff_pair_X_DIFF");
    for (const auto& c : sub_res.emitted_library.cells) {
        CHECK(c.name != "ota_top");
        CHECK(c.name != "current_mirror_X_MIR");
    }

    // Flattened devices + expanded contact cuts + lossless 2x DBU scaling (1000 -> 2000)
    StreamExportOptions flat_opts;
    flat_opts.format = StreamFormat::Gdsii;
    flat_opts.emit_device_subcells = false;
    flat_opts.compact_contact_arrays = false;
    flat_opts.target_dbu_per_um = 2000;
    const auto flat_res = export_and_verify_layout_stream(layout, reg, flat_opts);
    REQUIRE(flat_res.ok);
    CHECK(flat_res.audit.dbu_per_um == 2000);
    CHECK(flat_res.audit.grid_step_dbu == 10);
    CHECK(flat_res.audit.stats.aref_count == 0);

    // Custom layer map with dedicated contact/via cut layers and text pin layers
    const auto pdk = reg.find(layout.pdk_id);
    REQUIRE(pdk.has_value());
    LayerMappingTable custom = build_layer_mapping_from_pdk(pdk->validation.manifest);
    custom.cut_layer_map["contact"] = {15, 0};
    custom.cut_layer_map["viamet1"] = {25, 0};
    custom.text_map[{"met1", "drawing"}] = {20, 5};
    StreamExportOptions cust_opts;
    cust_opts.format = StreamFormat::Gdsii;
    cust_opts.custom_layer_map = custom;
    const auto cust_res = export_and_verify_layout_stream(layout, reg, cust_opts);
    REQUIRE(cust_res.ok);

    // Foundry format gate mismatch must fail closed
    StreamExportOptions bad_fmt;
    bad_fmt.format = StreamFormat::Gdsii;
    bad_fmt.required_format = StreamFormat::Oasis;
    const auto bad_fmt_res = export_and_verify_layout_stream(layout, reg, bad_fmt);
    CHECK_FALSE(bad_fmt_res.ok);
    CHECK(bad_fmt_res.has_finding(FindingCode::FoundryFormatMismatch));

    // read_stream_bytes also enforces expected_format
    const auto cross_rd = read_stream_bytes(sub_res.bytes, StreamFormat::Gdsii);
    CHECK_FALSE(cross_rd.ok);
    CHECK(cross_rd.has_finding(FindingCode::FoundryFormatMismatch));
}

TEST_CASE("ic_layout_stream:fail closed on precision loss, overflow, unmapped layers and cycles",
          "[analog_ic][gdsii][oasis][item1077]") {
    const auto reg = make_synth180_registry();
    const auto layout = make_ota_layout(reg);

    SECTION("Lossy DBU downscaling fails closed") {
        StreamExportOptions opts;
        opts.format = StreamFormat::Gdsii;
        opts.target_dbu_per_um = 100;  // 5 DBU * 100 / 1000 = 0.5 -> precision loss!
        const auto res = export_and_verify_layout_stream(layout, reg, opts);
        CHECK_FALSE(res.ok);
        CHECK(res.has_finding(FindingCode::PrecisionOrOverflow));
    }

    SECTION("Off-grid coordinate fails closed") {
        auto bad = layout;
        REQUIRE(!bad.cells.empty());
        bad.cells.front().shapes.push_back(
            {"offgrid", "VSS", {"met1", "drawing"}, {3, 0, 500, 500}, "test"});
        const auto res = export_and_verify_layout_stream(bad, reg, {});
        CHECK_FALSE(res.ok);
        CHECK(res.has_finding(FindingCode::PrecisionOrOverflow));
    }

    SECTION("GDSII 32-bit coordinate overflow fails closed") {
        StreamLibrary lib;
        lib.top_cell = "OVF";
        StreamCell c;
        c.name = "OVF";
        c.polygons.push_back({20, 0, {{0, 0}, {3000000000LL, 0}, {3000000000LL, 100}, {0, 100}}});
        lib.cells.push_back(std::move(c));
        const auto wr = write_gdsii_bytes(lib, 1);
        CHECK_FALSE(wr.ok);
        CHECK(wr.has_finding(FindingCode::PrecisionOrOverflow));
    }

    SECTION("GDSII AREF endpoint overflow fails closed") {
        StreamLibrary lib;
        lib.top_cell = "TOP";
        StreamCell sub;
        sub.name = "SUB";
        sub.polygons.push_back({20, 0, {{0, 0}, {100, 0}, {100, 100}, {0, 100}}});
        StreamCell top;
        top.name = "TOP";
        top.arrays.push_back({"SUB", {2000000000LL, 0, false, 0.0, 1.0}, 10, 1, 50000000LL, 0, 0, 0});
        lib.cells = {std::move(sub), std::move(top)};
        const auto wr = write_gdsii_bytes(lib, 1);
        CHECK_FALSE(wr.ok);
        CHECK(wr.has_finding(FindingCode::PrecisionOrOverflow));
    }

    SECTION("Odd path width rejected in OASIS") {
        StreamLibrary lib;
        lib.top_cell = "ODD";
        StreamCell c;
        c.name = "ODD";
        c.paths.push_back({20, 0, 235, PathEndType::HalfWidth, {{0, 0}, {1000, 0}}});
        lib.cells.push_back(std::move(c));
        const auto wr = write_oasis_bytes(lib, 5);
        CHECK_FALSE(wr.ok);
        CHECK(wr.has_finding(FindingCode::PrecisionOrOverflow));
    }

    SECTION("Unmapped layer/purpose fails closed") {
        auto bad = layout;
        bad.cells.front().shapes.push_back(
            {"bad_layer", "VSS", {"met99", "drawing"}, {0, 0, 500, 500}, "test"});
        const auto res = export_and_verify_layout_stream(bad, reg, {});
        CHECK_FALSE(res.ok);
        CHECK(res.has_finding(FindingCode::UnmappedLayerDatatype));
    }

    SECTION("Out-of-range GDSII layer/datatype fails closed") {
        StreamLibrary lib;
        lib.top_cell = "BADL";
        StreamCell c;
        c.name = "BADL";
        c.polygons.push_back({40000, 0, {{0, 0}, {100, 0}, {100, 100}, {0, 100}}});
        lib.cells.push_back(std::move(c));
        const auto wr = write_gdsii_bytes(lib, 1);
        CHECK_FALSE(wr.ok);
        CHECK(wr.has_finding(FindingCode::UnmappedLayerDatatype));
    }

    SECTION("Missing top cell fails closed") {
        StreamExportOptions opts;
        opts.top_cell_override = "NON_EXISTENT_CELL";
        const auto res = export_and_verify_layout_stream(layout, reg, opts);
        CHECK_FALSE(res.ok);
        CHECK(res.has_finding(FindingCode::MissingCellReference));
    }

    SECTION("Dangling SREF / subcell reference fails closed") {
        auto bad = layout;
        bad.cells.back().subcells.push_back({"X_GHOST", "GHOST_CELL", {0, 0, kr::analog_ic_layout::Orientation::R0}, {}});
        const auto res = export_and_verify_layout_stream(bad, reg, {});
        CHECK_FALSE(res.ok);
        CHECK(res.has_finding(FindingCode::MissingCellReference));
    }

    SECTION("Cyclic cell hierarchy (direct and indirect) fails closed") {
        StreamLibrary cyc;
        cyc.top_cell = "A";
        StreamCell a;
        a.name = "A";
        a.instances.push_back({"B", {0, 0, false, 0.0, 1.0}});
        StreamCell b;
        b.name = "B";
        b.arrays.push_back({"C", {0, 0, false, 0.0, 1.0}, 2, 1, 100, 0, 0, 0});
        StreamCell c;
        c.name = "C";
        c.instances.push_back({"A", {0, 0, false, 0.0, 1.0}});
        cyc.cells = {std::move(a), std::move(b), std::move(c)};
        const auto wr_g = write_gdsii_bytes(cyc, 1);
        const auto wr_o = write_oasis_bytes(cyc, 1);
        CHECK_FALSE(wr_g.ok);
        CHECK_FALSE(wr_o.ok);
        CHECK(wr_g.has_finding(FindingCode::CyclicHierarchy));
        CHECK(wr_o.has_finding(FindingCode::CyclicHierarchy));
    }

    SECTION("Unregistered PDK fails closed") {
        kr::pdk::PdkRegistry empty_reg;
        const auto res = export_and_verify_layout_stream(layout, empty_reg, {});
        CHECK_FALSE(res.ok);
        CHECK(res.has_finding(FindingCode::PdkUnavailable));
    }
}

TEST_CASE("ic_layout_stream:fail closed on truncated and corrupted GDSII and OASIS streams",
          "[analog_ic][gdsii][oasis][item1077]") {
    const StreamLibrary lib = make_rich_stream_library();
    const auto gwr = write_gdsii_bytes(lib, 5);
    const auto owr = write_oasis_bytes(lib, 5, true);
    REQUIRE(gwr.ok);
    REQUIRE(owr.ok);

    // GDSII truncation at multiple offsets
    CHECK(read_gdsii_bytes("").has_finding(FindingCode::TruncatedStream));
    CHECK(read_gdsii_bytes(gwr.bytes.substr(0, 10)).has_finding(FindingCode::TruncatedStream));
    CHECK(read_gdsii_bytes(gwr.bytes.substr(0, gwr.bytes.size() - 4)).has_finding(FindingCode::TruncatedStream));
    CHECK(read_gdsii_bytes(gwr.bytes.substr(0, gwr.bytes.size() - 2)).has_finding(FindingCode::TruncatedStream));

    // GDSII corrupted record length (odd)
    {
        std::string bad = gwr.bytes;
        bad[1] = 0x05;  // odd length 5
        CHECK(read_gdsii_bytes(bad).has_finding(FindingCode::CorruptedStream));
    }
    // GDSII unknown record code
    {
        std::string bad = gwr.bytes;
        bad[2] = static_cast<char>(0x7F);
        CHECK(read_gdsii_bytes(bad).has_finding(FindingCode::CorruptedStream));
    }
    // GDSII trailing non-zero garbage after ENDLIB
    {
        std::string bad = gwr.bytes;
        bad.append("\x00\x04\x04\x00", 4);
        CHECK(read_gdsii_bytes(bad).has_finding(FindingCode::CorruptedStream));
    }
    // GDSII corrupted UNITS = 0
    {
        std::string bad = gwr.bytes;
        // Find UNITS record header 0x00 0x14 0x03 0x05
        const std::string pat("\x00\x14\x03\x05", 4);
        const auto idx = bad.find(pat);
        REQUIRE(idx != std::string::npos);
        for (std::size_t i = 0; i < 16; ++i) bad[idx + 4 + i] = 0;
        CHECK(read_gdsii_bytes(bad).has_finding(FindingCode::PrecisionOrOverflow));
    }

    // OASIS truncation
    CHECK(read_oasis_bytes("").has_finding(FindingCode::TruncatedStream));
    CHECK(read_oasis_bytes(owr.bytes.substr(0, 20)).has_finding(FindingCode::TruncatedStream));
    CHECK(read_oasis_bytes(owr.bytes.substr(0, owr.bytes.size() - 10)).has_finding(FindingCode::TruncatedStream));

    // OASIS wrong magic header
    {
        std::string bad = owr.bytes;
        bad[0] = 'X';
        CHECK(read_oasis_bytes(bad).has_finding(FindingCode::CorruptedStream));
    }
    // OASIS single-bit flip breaks CRC32 integrity
    {
        std::string bad = owr.bytes;
        bad[25] ^= 0x01;
        CHECK(read_oasis_bytes(bad).has_finding(FindingCode::CorruptedStream));
    }
    // OASIS trailing bytes after END
    {
        std::string bad = owr.bytes;
        bad.push_back(0x00);
        CHECK(read_oasis_bytes(bad).has_finding(FindingCode::CorruptedStream));
    }
    // Unknown stream bytes fail auto-detection
    CHECK(read_stream_bytes("NOT_A_VALID_STREAM_AT_ALL").has_finding(FindingCode::CorruptedStream));
}

TEST_CASE("ic_layout_stream:cryptographic stream_sha256 binding for downstream DRC/LVS/PEX audits",
          "[analog_ic][gdsii][oasis][item1077]") {
    const auto reg = make_synth180_registry();
    const auto layout = make_ota_layout(reg);

    StreamExportOptions opts;
    opts.format = StreamFormat::Oasis;
    const auto exp = export_and_verify_layout_stream(layout, reg, opts);
    REQUIRE(exp.ok);
    CHECK(exp.audit.stream_sha256 == kr::input_sha256(exp.bytes));

    // Audit record JSON round-trip and verification
    const std::string audit_json = serialize_audit_record_json(exp.audit);
    const auto parsed_audit = parse_audit_record_json(audit_json);
    REQUIRE(parsed_audit.ok);
    CHECK(parsed_audit.record.stream_sha256 == exp.audit.stream_sha256);

    const auto av = verify_stream_audit_binding(parsed_audit.record, exp.bytes);
    REQUIRE(av.valid);
    CHECK(av.actual_stream_sha256 == exp.audit.stream_sha256);

    // Downstream DRC, LVS, PEX, Tapeout envelopes bound to exact stream_sha256
    const std::string deck_sha = kr::input_sha256("synthetic_rule_deck_v1");
    for (DownstreamStage st :
         {DownstreamStage::Drc, DownstreamStage::Lvs, DownstreamStage::Pex, DownstreamStage::Tapeout}) {
        const auto env = bind_downstream_audit(exp.audit, st, "klayout", "0.30.14", deck_sha, true,
                                               "clean signoff check");
        const std::string env_json = serialize_downstream_audit_json(env);
        const auto env_parsed = parse_downstream_audit_json(env_json);
        REQUIRE(env_parsed.ok);
        CHECK(env_parsed.envelope.stage == st);
        CHECK(env_parsed.envelope.stream_sha256 == exp.audit.stream_sha256);

        const auto dv = verify_downstream_audit_binding(env_parsed.envelope, exp.bytes, &exp.audit);
        REQUIRE(dv.valid);
    }

    // Flipping ONE byte in exported stream invalidates BOTH stream audit and downstream DRC binding!
    std::string mutated = exp.bytes;
    mutated[mutated.size() - 20] ^= 0x04;
    const auto av_bad = verify_stream_audit_binding(parsed_audit.record, mutated);
    CHECK_FALSE(av_bad.valid);
    CHECK(av_bad.has_finding(FindingCode::AuditBindingMismatch));

    const auto drc_env =
        bind_downstream_audit(exp.audit, DownstreamStage::Drc, "klayout", "0.30.14", deck_sha, true, "ok");
    const auto dv_bad = verify_downstream_audit_binding(drc_env, mutated, &exp.audit);
    CHECK_FALSE(dv_bad.valid);
    CHECK(dv_bad.has_finding(FindingCode::AuditBindingMismatch));

    // Tampering a field in serialized audit JSON or downstream JSON fails self-digest check
    std::string tampered_audit = audit_json;
    const auto pos = tampered_audit.find("\"verified\":true");
    REQUIRE(pos != std::string::npos);
    tampered_audit.replace(pos, 15, "\"verified\":false");
    const auto tp = parse_audit_record_json(tampered_audit);
    CHECK_FALSE(tp.ok);
    CHECK(tp.findings.front().code == FindingCode::AuditBindingMismatch);

    std::string tampered_env = serialize_downstream_audit_json(drc_env);
    const auto p2 = tampered_env.find("\"passed\":true");
    REQUIRE(p2 != std::string::npos);
    tampered_env.replace(p2, 13, "\"passed\":false");
    const auto tp2 = parse_downstream_audit_json(tampered_env);
    CHECK_FALSE(tp2.ok);
    CHECK(tp2.findings.front().code == FindingCode::AuditBindingMismatch);
}

TEST_CASE("ic_layout_stream:CLI --export-ic-stream and --verify-ic-stream end-to-end",
          "[analog_ic][gdsii][oasis][item1077]") {
    TempDir tmp("cli");
    const auto reg = make_synth180_registry();
    auto layout = make_ota_layout(reg);
    layout.pdk_manifest = fs::relative(synth180_manifest(), tmp.path).generic_string();
    const fs::path layout_file =
        tmp.write("ota_layout.json", kr::analog_ic_layout::serialize_layout_json(layout));

    // 1. Export GDSII via job JSON
    const fs::path gds_job = tmp.write("export_gds.json", R"({
        "schema": "kr.ic-stream-job.v1",
        "layout_path": "ota_layout.json",
        "format": "gdsii",
        "required_format": "gdsii",
        "output_path": "out/ota.gds",
        "audit_output_path": "out/ota.gds.audit.json"
    })");
    {
        std::ostringstream out, err;
        const int rc = kr::run_cli({"--export-ic-stream", gds_job.string()}, out, err);
        CHECK(rc == 0);
        CHECK(out.str().find("\"ok\":true") != std::string::npos);
        CHECK(fs::exists(tmp.path / "out/ota.gds"));
        CHECK(fs::exists(tmp.path / "out/ota.gds.audit.json"));
    }

    // 2. Export OASIS via job JSON
    const fs::path oas_job = tmp.write("export_oas.json", R"({
        "schema": "kr.ic-stream-job.v1",
        "layout_path": "ota_layout.json",
        "format": "oasis",
        "required_format": "oasis",
        "output_path": "out/ota.oas",
        "audit_output_path": "out/ota.oas.audit.json"
    })");
    {
        std::ostringstream out, err;
        const int rc = kr::run_cli({"--export-ic-stream", oas_job.string()}, out, err);
        CHECK(rc == 0);
        CHECK(out.str().find("\"ok\":true") != std::string::npos);
        CHECK(fs::exists(tmp.path / "out/ota.oas"));
        CHECK(fs::exists(tmp.path / "out/ota.oas.audit.json"));
    }

    // 3. Direct layout JSON export (in-memory GDSII verification)
    {
        std::ostringstream out, err;
        const int rc = kr::run_cli({"--export-ic-stream", layout_file.string()}, out, err);
        CHECK(rc == 0);
        CHECK(out.str().find("\"verified\":true") != std::string::npos);
    }

    // 4. --verify-ic-stream on raw .gds, raw .oas, and stream audit JSON
    for (const fs::path& target :
         {tmp.path / "out/ota.gds", tmp.path / "out/ota.oas", tmp.path / "out/ota.gds.audit.json"}) {
        // Fix stream_path relative to audit dir for audit verification
        std::ostringstream out, err;
        if (target.extension() == ".json") {
            const auto ap = parse_audit_record_json(read_bytes(target));
            REQUIRE(ap.ok);
            auto fixed = ap.record;
            fixed.stream_path = "ota.gds";
            fixed.audit_record_sha256.clear();
            const fs::path fixed_audit = tmp.write("out/ota_fixed.audit.json", serialize_audit_record_json(fixed));
            const int rc = kr::run_cli({"--verify-ic-stream", fixed_audit.string()}, out, err);
            CHECK(rc == 0);
            CHECK(out.str().find("\"valid\":true") != std::string::npos);

            // Bind a downstream DRC envelope and verify via --verify-ic-stream
            const auto env = bind_downstream_audit(
                parse_audit_record_json(read_bytes(fixed_audit)).record, DownstreamStage::Drc,
                "klayout", "0.30.14", kr::input_sha256("deck"), true, "0 DRC errors");
            const fs::path env_file =
                tmp.write("out/ota_drc.audit.json", serialize_downstream_audit_json(env));
            std::ostringstream out2, err2;
            const int rc2 = kr::run_cli({"--verify-ic-stream", env_file.string()}, out2, err2);
            CHECK(rc2 == 0);
            CHECK(out2.str().find("\"valid\":true") != std::string::npos);
        } else {
            const int rc = kr::run_cli({"--verify-ic-stream", target.string()}, out, err);
            CHECK(rc == 0);
            CHECK(out.str().find("\"valid\":true") != std::string::npos);
        }
    }

    // 5. CLI usage errors and bad-stream exit codes
    {
        std::ostringstream out, err;
        CHECK(kr::run_cli({"--export-ic-stream"}, out, err) == 64);
        CHECK(kr::run_cli({"--verify-ic-stream"}, out, err) == 64);
        const fs::path corrupt = tmp.write("corrupt.gds", "BAD_BYTES");
        CHECK(kr::run_cli({"--verify-ic-stream", corrupt.string()}, out, err) != 0);
    }
}

namespace {

void gds_u16(std::string& s, std::uint16_t v) {
    s.push_back(static_cast<char>((v >> 8) & 0xFFu));
    s.push_back(static_cast<char>(v & 0xFFu));
}

void gds_i32(std::string& s, std::int32_t v) {
    const auto u = static_cast<std::uint32_t>(v);
    s.push_back(static_cast<char>((u >> 24) & 0xFFu));
    s.push_back(static_cast<char>((u >> 16) & 0xFFu));
    s.push_back(static_cast<char>((u >> 8) & 0xFFu));
    s.push_back(static_cast<char>(u & 0xFFu));
}

void gds_rec(std::string& s, std::uint16_t code, const std::string& payload = {}) {
    gds_u16(s, static_cast<std::uint16_t>(4 + payload.size()));
    gds_u16(s, code);
    s.append(payload);
}

std::string gds_min_header() {
    std::string s;
    gds_rec(s, 0x0002, std::string("\x02\x58", 2));       // HEADER 600
    gds_rec(s, 0x0102, std::string(24, '\0'));            // BGNLIB
    gds_rec(s, 0x0206, std::string("LIB\0", 4));          // LIBNAME
    // UNITS: 0.001 user, 1e-9 meter (valid IBM real8 from real writer)
    StreamLibrary tmp;
    tmp.top_cell = "C";
    tmp.cells.push_back({"C", {}, {}, {}, {}, {}});
    const auto wr = write_gdsii_bytes(tmp, 1);
    const auto pos = wr.bytes.find(std::string("\x00\x14\x03\x05", 4));
    s.append(wr.bytes.substr(pos, 20));
    return s;
}

void oas_uint(std::string& s, std::uint64_t v) {
    do {
        std::uint8_t b = static_cast<std::uint8_t>(v & 0x7Fu);
        v >>= 7;
        if (v != 0) b |= 0x80u;
        s.push_back(static_cast<char>(b));
    } while (v != 0);
}

void oas_sint(std::string& s, std::int64_t v) {
    const bool neg = v < 0;
    const std::uint64_t mag = neg ? static_cast<std::uint64_t>(-v) : static_cast<std::uint64_t>(v);
    std::uint8_t first = static_cast<std::uint8_t>(((mag & 0x3Fu) << 1) | (neg ? 1u : 0u));
    std::uint64_t rem = mag >> 6;
    if (rem != 0) first |= 0x80u;
    s.push_back(static_cast<char>(first));
    if (rem != 0) oas_uint(s, rem);
}

void oas_str(std::string& s, std::string_view sv) {
    oas_uint(s, sv.size());
    s.append(sv.data(), sv.size());
}

void oas_append_end(std::string& s, bool offsets_in_end, std::uint8_t scheme) {
    s.push_back(static_cast<char>(2));  // END
    std::size_t used = 1;
    if (offsets_in_end) {
        for (int i = 0; i < 12; ++i) s.push_back('\0');
        used += 12;
    }
    const std::size_t sig_bytes = (scheme == 0) ? 0u : 4u;
    // padding length > 127 => 2 bytes for varint
    const std::size_t pad = 256u - used - 2u - 1u - sig_bytes;
    oas_uint(s, pad);
    s.append(pad, '\0');
    s.push_back(static_cast<char>(scheme));
    if (scheme == 2) {
        std::uint32_t sum = 0;
        for (unsigned char c : s) sum += c;
        for (int i = 0; i < 4; ++i) s.push_back(static_cast<char>((sum >> (8 * i)) & 0xFFu));
    }
}

}  // namespace

TEST_CASE("ic_layout_stream:GDSII reader edge cases and malformed record rejection",
          "[analog_ic][gdsii][item1077]") {
    // Round path + BOX + PROPATTR/ELFLAGS/PRESENTATION + zero padding after ENDLIB
    std::string g = gds_min_header();
    gds_rec(g, 0x0502, std::string(24, '\0'));  // BGNSTR
    gds_rec(g, 0x0606, std::string("C1", 2));   // STRNAME
    // BOX element (0x2D00) with ELFLAGS + PROPATTR/PROPVALUE
    gds_rec(g, 0x2D00);
    gds_rec(g, 0x2601, std::string("\x00\x00", 2));  // ELFLAGS
    gds_rec(g, 0x0D02, std::string("\x00\x14", 2));  // LAYER 20
    gds_rec(g, 0x2E02, std::string("\x00\x00", 2));  // BOXTYPE 0
    std::string xy;
    const std::array<std::pair<std::int32_t, std::int32_t>, 5> box_pts = {
        {{0, 0}, {100, 0}, {100, 100}, {0, 100}, {0, 0}}};
    for (auto [x, y] : box_pts) {
        gds_i32(xy, x);
        gds_i32(xy, y);
    }
    gds_rec(g, 0x1003, xy);
    gds_rec(g, 0x2B02, std::string("\x00\x01", 2));  // PROPATTR
    gds_rec(g, 0x2C06, std::string("OK", 2));        // PROPVALUE
    gds_rec(g, 0x1100);                              // ENDEL
    // Round PATHTYPE=1 path
    gds_rec(g, 0x0900);
    gds_rec(g, 0x0D02, std::string("\x00\x14", 2));
    gds_rec(g, 0x0E02, std::string("\x00\x00", 2));
    gds_rec(g, 0x2102, std::string("\x00\x01", 2));  // PATHTYPE 1 = Round
    std::string w;
    gds_i32(w, 200);
    gds_rec(g, 0x0F03, w);
    std::string pxy;
    gds_i32(pxy, 0);
    gds_i32(pxy, 0);
    gds_i32(pxy, 500);
    gds_i32(pxy, 0);
    gds_rec(g, 0x1003, pxy);
    gds_rec(g, 0x1100);
    gds_rec(g, 0x0700);  // ENDSTR
    gds_rec(g, 0x0400);  // ENDLIB
    // Trailing all-zero GDSII tape-block padding (allowed)
    g.append(8, '\0');
    const auto rd_ok = read_gdsii_bytes(g);
    REQUIRE(rd_ok.ok);
    REQUIRE(rd_ok.library.cells.size() == 1);
    CHECK(rd_ok.library.cells[0].polygons.size() == 1);
    CHECK(rd_ok.library.cells[0].paths.size() == 1);
    CHECK(rd_ok.library.cells[0].paths[0].end_type == PathEndType::Round);

    // Malformed GDSII record cases
    auto make_bad_struct = [&](const std::string& body) {
        std::string s = gds_min_header();
        gds_rec(s, 0x0502, std::string(24, '\0'));
        gds_rec(s, 0x0606, std::string("BAD\0", 4));
        s.append(body);
        gds_rec(s, 0x0700);
        gds_rec(s, 0x0400);
        return s;
    };

    // Unclosed BOUNDARY
    {
        std::string b;
        gds_rec(b, 0x0800);
        gds_rec(b, 0x0D02, std::string("\x00\x0A", 2));
        gds_rec(b, 0x0E02, std::string("\x00\x00", 2));
        std::string bxy;
        gds_i32(bxy, 0); gds_i32(bxy, 0);
        gds_i32(bxy, 100); gds_i32(bxy, 0);
        gds_i32(bxy, 100); gds_i32(bxy, 100);
        gds_i32(bxy, 0); gds_i32(bxy, 100);  // unclosed!
        gds_rec(b, 0x1003, bxy);
        gds_rec(b, 0x1100);
        CHECK(read_gdsii_bytes(make_bad_struct(b)).has_finding(FindingCode::CorruptedStream));
    }
    // Negative LAYER and negative DATATYPE
    {
        std::string b;
        gds_rec(b, 0x0800);
        gds_rec(b, 0x0D02, std::string("\xFF\xFF", 2));
        gds_rec(b, 0x1100);
        CHECK(read_gdsii_bytes(make_bad_struct(b)).has_finding(FindingCode::UnmappedLayerDatatype));
    }
    {
        std::string b;
        gds_rec(b, 0x0800);
        gds_rec(b, 0x0E02, std::string("\xFF\xFF", 2));
        gds_rec(b, 0x1100);
        CHECK(read_gdsii_bytes(make_bad_struct(b)).has_finding(FindingCode::UnmappedLayerDatatype));
    }
    // AREF non-divisible integer pitch
    {
        std::string b;
        gds_rec(b, 0x0B00);
        gds_rec(b, 0x1206, std::string("BAD\0", 4));
        gds_rec(b, 0x1302, std::string("\x00\x03\x00\x02", 4));  // cols=3, rows=2
        std::string axy;
        gds_i32(axy, 0); gds_i32(axy, 0);
        gds_i32(axy, 100); gds_i32(axy, 0);  // 100 % 3 != 0!
        gds_i32(axy, 0); gds_i32(axy, 100);
        gds_rec(b, 0x1003, axy);
        gds_rec(b, 0x1100);
        CHECK(read_gdsii_bytes(make_bad_struct(b)).has_finding(FindingCode::PrecisionOrOverflow));
    }
    // Non-positive COLROW
    {
        std::string b;
        gds_rec(b, 0x0B00);
        gds_rec(b, 0x1302, std::string("\x00\x00\x00\x02", 4));
        gds_rec(b, 0x1100);
        CHECK(read_gdsii_bytes(make_bad_struct(b)).has_finding(FindingCode::PrecisionOrOverflow));
    }
    // Non-positive MAG
    {
        std::string b;
        gds_rec(b, 0x0A00);
        gds_rec(b, 0x1B05, std::string(8, '\0'));
        gds_rec(b, 0x1100);
        CHECK(read_gdsii_bytes(make_bad_struct(b)).has_finding(FindingCode::PrecisionOrOverflow));
    }
    // PATH missing width, SREF missing SNAME, TEXT missing XY, ENDEL outside element
    {
        std::string b;
        gds_rec(b, 0x0900);
        gds_rec(b, 0x0D02, std::string("\x00\x0A", 2));
        gds_rec(b, 0x0E02, std::string("\x00\x00", 2));
        gds_rec(b, 0x1100);
        CHECK(read_gdsii_bytes(make_bad_struct(b)).has_finding(FindingCode::CorruptedStream));
    }
    {
        std::string b;
        gds_rec(b, 0x0A00);
        gds_rec(b, 0x1100);
        CHECK(read_gdsii_bytes(make_bad_struct(b)).has_finding(FindingCode::CorruptedStream));
    }
    {
        std::string b;
        gds_rec(b, 0x0C00);
        gds_rec(b, 0x0D02, std::string("\x00\x0A", 2));
        gds_rec(b, 0x1602, std::string("\x00\x00", 2));
        gds_rec(b, 0x1100);
        CHECK(read_gdsii_bytes(make_bad_struct(b)).has_finding(FindingCode::CorruptedStream));
    }
    {
        std::string b;
        gds_rec(b, 0x1100);
        CHECK(read_gdsii_bytes(make_bad_struct(b)).has_finding(FindingCode::CorruptedStream));
    }
    // Bad HEADER payload length, LIBNAME before BGNLIB, empty STRNAME, ENDLIB while open
    {
        std::string s;
        gds_rec(s, 0x0002, std::string("\x00\x00\x00\x00", 4));
        CHECK(read_gdsii_bytes(s).has_finding(FindingCode::CorruptedStream));
    }
    {
        std::string s;
        gds_rec(s, 0x0206, std::string("AB", 2));
        CHECK(read_gdsii_bytes(s).has_finding(FindingCode::CorruptedStream));
    }
    {
        std::string s = gds_min_header();
        gds_rec(s, 0x0502, std::string(24, '\0'));
        gds_rec(s, 0x0606, std::string("\0\0", 2));
        CHECK(read_gdsii_bytes(s).has_finding(FindingCode::CorruptedStream));
    }
    {
        std::string s = gds_min_header();
        gds_rec(s, 0x0502, std::string(24, '\0'));
        gds_rec(s, 0x0400);
        CHECK(read_gdsii_bytes(s).has_finding(FindingCode::CorruptedStream));
    }
}

TEST_CASE("ic_layout_stream:OASIS reader full spec coverage (tables, point-lists, reals, CHECKSUM32, errors)",
          "[analog_ic][oasis][item1077]") {
    // Build a valid OASIS stream using:
    // - offset_flag=0 (12 table offsets in START)
    // - PAD (0), CELLNAME implicit (3) & explicit (4), TEXTSTRING implicit (5) & explicit (6)
    // - PROPNAME (7/8), LAYERNAME (11/12)
    // - CELL by ref (13), XY_RELATIVE (16) & XY_ABSOLUTE (15)
    // - POLYGON with point-list types 0, 1, 2, 3, 5
    // - PATH with explicit start/end extensions (ext=0x0F)
    // - TEXT via TEXTSTRING ref + modal reuse
    // - PLACEMENT via CELLNAME ref + repetition type 10 (arbitrary offsets) + type 0 (modal reuse)
    // - PLACEMENT_TRANSFORMED with real types 1, 2, 4, 6 (float32)
    // - END with validation scheme 2 (CHECKSUM32)
    std::string oas = "%SEMI-OASIS\r\n";
    oas.push_back(static_cast<char>(1));  // START
    oas_str(oas, "1.0");
    oas_uint(oas, 0);
    oas_uint(oas, 1000);  // real type 0 = 1000 DBU/um
    oas_uint(oas, 0);     // offset_flag = 0 -> 12 offsets in START
    for (int i = 0; i < 12; ++i) oas_uint(oas, 0);

    oas.push_back(static_cast<char>(0));  // PAD
    oas.push_back(static_cast<char>(3));  // CELLNAME implicit id 0 -> "SUB"
    oas_str(oas, "SUB");
    oas.push_back(static_cast<char>(4));  // CELLNAME explicit id 5 -> "TOP"
    oas_str(oas, "TOP");
    oas_uint(oas, 5);
    oas.push_back(static_cast<char>(5));  // TEXTSTRING implicit id 0 -> "LBL0"
    oas_str(oas, "LBL0");
    oas.push_back(static_cast<char>(6));  // TEXTSTRING explicit id 2 -> "LBL2"
    oas_str(oas, "LBL2");
    oas_uint(oas, 2);
    oas.push_back(static_cast<char>(7));  // PROPNAME implicit
    oas_str(oas, "P1");
    oas.push_back(static_cast<char>(8));  // PROPNAME explicit
    oas_str(oas, "P2");
    oas_uint(oas, 3);
    oas.push_back(static_cast<char>(11));  // LAYERNAME
    oas_str(oas, "M1");
    oas_uint(oas, 4); oas_uint(oas, 10); oas_uint(oas, 20);  // interval type 4
    oas_uint(oas, 1); oas_uint(oas, 0);                      // interval type 1

    // CELL SUB by ref 0
    oas.push_back(static_cast<char>(13));
    oas_uint(oas, 0);
    // POLYGON type 0 (Manhattan H-first)
    oas.push_back(static_cast<char>(21));
    oas.push_back(static_cast<char>(0x3Bu));  // P X Y D L
    oas_uint(oas, 10); oas_uint(oas, 0);
    oas_uint(oas, 0); oas_uint(oas, 3);  // type 0, 3 deltas: +100, +50, -100
    oas_sint(oas, 100); oas_sint(oas, 50); oas_sint(oas, -100);
    oas_sint(oas, 0); oas_sint(oas, 0);
    // POLYGON type 1 (Manhattan V-first)
    oas.push_back(static_cast<char>(21));
    oas.push_back(static_cast<char>(0x38u));  // P X Y (modal L, D)
    oas_uint(oas, 1); oas_uint(oas, 3);
    oas_sint(oas, 50); oas_sint(oas, 100); oas_sint(oas, -50);
    oas_sint(oas, 200); oas_sint(oas, 0);
    // POLYGON type 2 (1-delta)
    oas.push_back(static_cast<char>(21));
    oas.push_back(static_cast<char>(0x38u));
    oas_uint(oas, 2); oas_uint(oas, 3);
    oas_uint(oas, (100u << 2) | 0u);  // E 100
    oas_uint(oas, (50u << 2) | 1u);   // N 50
    oas_uint(oas, (100u << 2) | 2u);  // W 100
    oas_sint(oas, 400); oas_sint(oas, 0);
    // POLYGON type 3 (2-delta octangular)
    oas.push_back(static_cast<char>(21));
    oas.push_back(static_cast<char>(0x38u));
    oas_uint(oas, 3); oas_uint(oas, 3);
    oas_uint(oas, (100u << 3) | 4u);  // NE 100
    oas_uint(oas, (100u << 3) | 5u);  // NW 100
    oas_uint(oas, (100u << 3) | 6u);  // SW 100
    oas_sint(oas, 600); oas_sint(oas, 0);
    // POLYGON type 5 (double-delta)
    oas.push_back(static_cast<char>(21));
    oas.push_back(static_cast<char>(0x38u));
    oas_uint(oas, 5); oas_uint(oas, 3);
    oas_uint(oas, (100u << 4) | 0u);  // d0 = (+100, 0)
    oas_uint(oas, (100u << 4) | 2u);  // dd = (-100, 0) -> d1 = (0,0)? Use N/W:
    oas_uint(oas, (50u << 4) | 2u);
    oas_sint(oas, 800); oas_sint(oas, 0);
    // PATH with explicit start/end extensions (ext=0x0F -> ss=3, ee=3)
    oas.push_back(static_cast<char>(22));
    oas.push_back(static_cast<char>(0xFBu));  // E W P X Y D L
    oas_uint(oas, 20); oas_uint(oas, 0);
    oas_uint(oas, 100);          // half-width = 100
    oas.push_back(static_cast<char>(0x0Fu));  // explicit start & end
    oas_sint(oas, 100); oas_sint(oas, 100);
    oas_uint(oas, 2); oas_uint(oas, 1);
    oas_uint(oas, (300u << 2) | 0u);
    oas_sint(oas, 0); oas_sint(oas, 200);
    // TEXT via TEXTSTRING ref id 2 + XY_RELATIVE + XY_ABSOLUTE
    oas.push_back(static_cast<char>(16));  // XY_RELATIVE
    oas.push_back(static_cast<char>(19));  // TEXT
    oas.push_back(static_cast<char>(0x7Bu));  // C N X Y T L
    oas_uint(oas, 2);
    oas_uint(oas, 20); oas_uint(oas, 0);
    oas_sint(oas, 50); oas_sint(oas, 60);
    oas.push_back(static_cast<char>(15));  // XY_ABSOLUTE
    oas.push_back(static_cast<char>(29));  // LAST_PROPERTY (no-op)

    // CELL TOP by ref 5
    oas.push_back(static_cast<char>(13));
    oas_uint(oas, 5);
    // PLACEMENT by ref 0 with repetition type 10 (2 extra offsets)
    oas.push_back(static_cast<char>(17));
    oas.push_back(static_cast<char>(0xF8u));  // C N X Y R
    oas_uint(oas, 0);
    oas_sint(oas, 0); oas_sint(oas, 0);
    oas_uint(oas, 10); oas_uint(oas, 1);  // rep type 10, dim=1 -> 2 deltas (3 total placements)
    oas_uint(oas, (500u << 4) | 0u);      // (+500, 0)
    oas_uint(oas, (500u << 4) | 2u);      // (-500, 0)
    // PLACEMENT_TRANSFORMED with real type 4 (mag = 3/2) & real type 6 (angle = 45.0f) + rep type 0 (modal reuse!)
    oas.push_back(static_cast<char>(18));
    oas.push_back(static_cast<char>(0xFEu));  // C N X Y R M A (F=0)
    oas_uint(oas, 0);
    oas_uint(oas, 4); oas_uint(oas, 3); oas_uint(oas, 2);  // mag = 1.5
    oas_uint(oas, 6);                                       // float32 angle = 45.0f
    const float f45 = 45.0f;
    std::uint32_t fbits = 0;
    std::memcpy(&fbits, &f45, 4);
    for (int i = 0; i < 4; ++i) oas.push_back(static_cast<char>((fbits >> (8 * i)) & 0xFFu));
    oas_sint(oas, 1000); oas_sint(oas, 1000);
    oas_uint(oas, 0);  // rep type 0 (reuse modal rep10!)

    oas_append_end(oas, /*offsets_in_end=*/false, /*scheme=*/2);

    const auto rd = read_oasis_bytes(oas);
    REQUIRE(rd.ok);
    CHECK(rd.library.top_cell == "TOP");
    CHECK(rd.library.cells.size() == 2);
    CHECK(rd.stats.polygon_count == 5);
    CHECK(rd.stats.path_count == 1);
    CHECK(rd.stats.text_count == 1);
    CHECK(rd.stats.sref_count == 6);  // 3 + 3 from rep10 + modal reuse

    // Error paths: CBLOCK (34), PROPERTY (28), bad version, bad offset-flag, element outside CELL,
    // unknown record ID, bad validation scheme, non-256 END, invalid real divide-by-zero
    auto wrap_oas = [](const std::string& body, std::string_view ver = "1.0", std::uint64_t of = 1,
                       std::uint8_t scheme = 0) {
        std::string s = "%SEMI-OASIS\r\n";
        s.push_back(static_cast<char>(1));
        oas_str(s, ver);
        oas_uint(s, 0); oas_uint(s, 1000);
        oas_uint(s, of);
        if (of == 0) {
            for (int i = 0; i < 12; ++i) oas_uint(s, 0);
        }
        s.append(body);
        oas_append_end(s, of == 1, scheme);
        return s;
    };

    CHECK(read_oasis_bytes(wrap_oas("", "2.0")).has_finding(FindingCode::CorruptedStream));
    CHECK(read_oasis_bytes(wrap_oas("", "1.0", 2)).has_finding(FindingCode::CorruptedStream));
    CHECK(read_oasis_bytes(wrap_oas(std::string(1, static_cast<char>(34)))).has_finding(FindingCode::CorruptedStream));
    CHECK(read_oasis_bytes(wrap_oas(std::string(1, static_cast<char>(28)))).has_finding(FindingCode::CorruptedStream));
    CHECK(read_oasis_bytes(wrap_oas(std::string(1, static_cast<char>(99)))).has_finding(FindingCode::CorruptedStream));
    // Element outside CELL
    CHECK(read_oasis_bytes(wrap_oas(std::string("\x14\x00", 2))).has_finding(FindingCode::CorruptedStream));
    CHECK(read_oasis_bytes(wrap_oas(std::string("\x15\x00", 2))).has_finding(FindingCode::CorruptedStream));
    CHECK(read_oasis_bytes(wrap_oas(std::string("\x16\x00", 2))).has_finding(FindingCode::CorruptedStream));
    CHECK(read_oasis_bytes(wrap_oas(std::string("\x13\x00", 2))).has_finding(FindingCode::CorruptedStream));
    CHECK(read_oasis_bytes(wrap_oas(std::string("\x11\x00", 2))).has_finding(FindingCode::CorruptedStream));
    // Unknown CELL ref
    {
        std::string b;
        b.push_back(static_cast<char>(13));
        oas_uint(b, 99);
        CHECK(read_oasis_bytes(wrap_oas(b)).has_finding(FindingCode::MissingCellReference));
    }
    // Invalid validation scheme (9)
    {
        std::string s = "%SEMI-OASIS\r\n";
        s.push_back(static_cast<char>(1));
        oas_str(s, "1.0");
        oas_uint(s, 0); oas_uint(s, 1000); oas_uint(s, 1);
        s.push_back(static_cast<char>(2));
        for (int i = 0; i < 12; ++i) s.push_back('\0');
        oas_uint(s, 240);
        s.append(240, '\0');
        s.push_back(static_cast<char>(9));
        CHECK(read_oasis_bytes(s).has_finding(FindingCode::CorruptedStream));
    }
    // Real divide by zero (reciprocal type 2 with d=0) in START unit
    {
        std::string s = "%SEMI-OASIS\r\n";
        s.push_back(static_cast<char>(1));
        oas_str(s, "1.0");
        oas_uint(s, 2); oas_uint(s, 0); oas_uint(s, 1);
        oas_append_end(s, true, 0);
        CHECK(read_oasis_bytes(s).has_finding(FindingCode::CorruptedStream));
    }
    // Arbitrary 1D Y-direction diagonal AREF in OASIS (rep type 9 with rows > 1)
    {
        StreamLibrary lib;
        lib.top_cell = "T";
        lib.cells.push_back({"U", {{10, 0, {{0, 0}, {100, 0}, {100, 100}, {0, 100}}}}, {}, {}, {}, {}});
        lib.cells.push_back({"T", {}, {}, {}, {}, {{"U", {0, 0, false, 0.0, 1.0}, 1, 3, 0, 0, 200, -400}}});
        const auto wr = write_oasis_bytes(lib, 1, true);
        REQUIRE(wr.ok);
        const auto rd2 = read_oasis_bytes(wr.bytes);
        REQUIRE(rd2.ok);
        CHECK(rd2.stats.aref_count == 1);
    }
}

TEST_CASE("ic_layout_stream:comparison diffs, enum labels, PDK redaction and file/JSON error paths",
          "[analog_ic][gdsii][oasis][item1077]") {
    // Exercise all enum labels & invalid parses
    CHECK(std::string(path_end_type_label(PathEndType::Flush)) == "flush");
    CHECK(std::string(path_end_type_label(PathEndType::HalfWidth)) == "half_width");
    CHECK(std::string(path_end_type_label(PathEndType::Round)) == "round");
    CHECK(std::string(finding_severity_label(FindingSeverity::Warning)) == "warning");
    CHECK_FALSE(parse_stream_format("unknown").has_value());
    CHECK_FALSE(parse_downstream_stage("unknown").has_value());
    for (int i = 0; i <= static_cast<int>(FindingCode::IoError); ++i) {
        CHECK(std::string(finding_code_name(static_cast<FindingCode>(i))).starts_with("ic_stream."));
    }

    // build_layer_mapping_from_pdk with cont, via1, and pin layers
    kr::pdk::PdkManifest m;
    m.layer_purposes.push_back({"cont", "drawing", 15, 0, std::nullopt, std::nullopt, std::nullopt});
    m.layer_purposes.push_back({"via1", "drawing", 25, 0, std::nullopt, std::nullopt, std::nullopt});
    m.layer_purposes.push_back({"met1", "drawing", 20, 0, 1, 230.0, 230.0});
    m.layer_purposes.push_back({"met1", "pin", 20, 5, 1, std::nullopt, std::nullopt});
    const auto lmap = build_layer_mapping_from_pdk(m);
    CHECK(lmap.cut_layer_map.at("contact") == LayerDatatype{15, 0});
    CHECK(lmap.cut_layer_map.at("via1") == LayerDatatype{25, 0});
    CHECK(lmap.text_map.at({"met1", "drawing"}) == LayerDatatype{20, 5});

    // compare_stream_libraries detects every category of mismatch
    StreamLibrary a = make_rich_stream_library();
    StreamLibrary b = a;
    b.dbu_per_um = 2000;
    b.user_unit_um = 2.0;
    b.top_cell = "OTHER";
    b.cells[0].polygons[0].layer = 99;
    b.cells[0].paths[0].width_dbu = 999;
    b.cells[0].texts[0].text = "CHANGED";
    b.cells[1].instances[0].transform.x_dbu = 99999;
    b.cells[1].arrays[0].cols = 9;
    b.cells.push_back({"EXTRA_CELL", {}, {}, {}, {}, {}});
    a.cells.push_back({"ONLY_IN_A", {}, {}, {}, {}, {}});
    const auto diff = compare_stream_libraries(a, b);
    CHECK_FALSE(diff.equivalent);
    CHECK(diff.differences.size() >= 8);

    // JSON escaping with quotes, backslashes, tabs, newlines, control chars in summary
    StreamAuditRecord rec;
    rec.stream_sha256 = kr::input_sha256("x");
    rec.library_name = "L\"\\\b\f\n\r\t\x01";
    const std::string rj = serialize_audit_record_json(rec);
    CHECK(rj.find("\\u0001") != std::string::npos);

    // Missing file I/O & bad JSON parse error paths
    TempDir tmp("errs");
    CHECK(read_stream_file(tmp.path / "missing.gds").has_finding(FindingCode::IoError));
    CHECK(export_stream_job_file(tmp.path / "missing.json").has_finding(FindingCode::IoError));
    CHECK(verify_stream_path(tmp.path / "missing.gds").has_finding(FindingCode::IoError));

    const fs::path bad_json = tmp.write("bad.json", "{not valid json");
    CHECK(export_stream_job_file(bad_json).has_finding(FindingCode::SchemaInvalid));
    CHECK(verify_stream_path(bad_json).has_finding(FindingCode::SchemaInvalid));

    const fs::path bad_schema = tmp.write("bad_schema.json", R"({"schema":"unknown.v1"})");
    CHECK(export_stream_job_file(bad_schema).has_finding(FindingCode::SchemaInvalid));
    CHECK(verify_stream_path(bad_schema).has_finding(FindingCode::SchemaInvalid));

    const fs::path remote_job = tmp.write("remote.json", R"({
        "schema": "kr.ic-stream-job.v1",
        "layout_path": "https://example.com/layout.json"
    })");
    CHECK(export_stream_job_file(remote_job).has_finding(FindingCode::SchemaInvalid));

    const fs::path bad_fmt_job = tmp.write("bad_fmt.json", R"({
        "schema": "kr.ic-stream-job.v1",
        "layout_path": "x.json",
        "format": "gerber"
    })");
    CHECK(export_stream_job_file(bad_fmt_job).has_finding(FindingCode::SchemaInvalid));

    const fs::path bad_dbu_job = tmp.write("bad_dbu.json", R"({
        "schema": "kr.ic-stream-job.v1",
        "layout_path": "x.json",
        "target_dbu_per_um": -5
    })");
    CHECK(export_stream_job_file(bad_dbu_job).has_finding(FindingCode::PrecisionOrOverflow));

    CHECK_FALSE(parse_audit_record_json("{").ok);
    CHECK_FALSE(parse_audit_record_json(R"({"schema":"kr.ic-stream-audit.v1"})").ok);
    CHECK_FALSE(parse_downstream_audit_json("{").ok);
    CHECK_FALSE(parse_downstream_audit_json(R"({"schema":"kr.ic-stream-downstream-audit.v1"})").ok);

    // AuditVerifyResult::json() formatting
    const auto av = verify_stream_path(tmp.path / "missing.gds");
    CHECK(av.json().find("\"valid\":false") != std::string::npos);
    CHECK(av.json().find("\"format\":null") != std::string::npos);
}

TEST_CASE("ic_layout_stream:comprehensive validation, OASIS repetitions and GDSII record guards",
          "[analog_ic][gdsii][oasis][item1077]") {
    // 1. validate_stream_library exhaustive checks
    {
        StreamLibrary empty;
        empty.dbu_per_um = 0;
        empty.user_unit_um = -1.0;
        const auto f = validate_stream_library(empty, StreamFormat::Gdsii, 0);
        CHECK(!f.empty());
    }
    {
        StreamLibrary bad;
        bad.top_cell = "MISSING_TOP";
        StreamCell empty_name;
        empty_name.name = "";
        StreamCell dup1;
        dup1.name = "C";
        dup1.polygons.push_back({10, 0, {{0, 0}, {10, 0}}});  // < 3 verts
        dup1.paths.push_back({-1, 0, 0, PathEndType::Flush, {{3, 0}}});  // bad layer, width 0, <2 verts, off-grid
        dup1.paths.push_back({10, 0, 10, PathEndType::Flush, {{3, 0}, {10, 0}}});  // off-grid vertex
        dup1.texts.push_back({-1, 0, "T", {3, 0, false, 0.0, -1.0}});
        dup1.instances.push_back({"NO_SUCH", {3, 0, false, 0.0, 0.0}});
        dup1.arrays.push_back({"NO_SUCH", {3, 0, false, 0.0, -1.0}, 0, 0, 3, 0, 0, 0});
        StreamCell dup2;
        dup2.name = "C";
        bad.cells = {std::move(empty_name), std::move(dup1), std::move(dup2)};
        const auto f = validate_stream_library(bad, StreamFormat::Gdsii, 5);
        CHECK(f.size() >= 10);
    }

    // 2. GDSII reader malformed record payload lengths
    auto check_gds_corrupt = [](const std::string& bytes) {
        const auto r = read_gdsii_bytes(bytes);
        CHECK_FALSE(r.ok);
    };
    {
        std::string s;
        gds_rec(s, 0x0002, std::string("\x02\x58", 2));
        gds_rec(s, 0x0102, std::string(4, '\0'));  // bad BGNLIB len
        check_gds_corrupt(s);
    }
    {
        std::string s;
        gds_rec(s, 0x0002, std::string("\x02\x58", 2));
        gds_rec(s, 0x0102, std::string(24, '\0'));
        gds_rec(s, 0x0305, std::string(8, '\0'));  // bad UNITS len
        check_gds_corrupt(s);
    }
    {
        std::string s = gds_min_header();
        gds_rec(s, 0x0606, std::string("C1", 2));  // STRNAME outside BGNSTR
        check_gds_corrupt(s);
    }
    {
        std::string s = gds_min_header();
        gds_rec(s, 0x0700);  // ENDSTR outside BGNSTR
        check_gds_corrupt(s);
    }
    {
        std::string s = gds_min_header();
        gds_rec(s, 0x0800);  // BOUNDARY outside BGNSTR
        check_gds_corrupt(s);
    }
    // Malformed payloads inside BOUNDARY / PATH / SREF / AREF / TEXT
    for (std::uint16_t rec :
         std::array<std::uint16_t, 11>{0x0D02, 0x0E02, 0x2102, 0x0F03, 0x1206, 0x1906, 0x1302,
                                       0x1A01, 0x1B05, 0x1C05, 0x1003}) {
        std::string s = gds_min_header();
        gds_rec(s, 0x0502, std::string(24, '\0'));
        gds_rec(s, 0x0606, std::string("C1", 2));
        gds_rec(s, 0x0800);                       // BOUNDARY
        gds_rec(s, rec, std::string(6, '\0'));    // wrong length for all of these!
        gds_rec(s, 0x1100);
        gds_rec(s, 0x0700);
        gds_rec(s, 0x0400);
        check_gds_corrupt(s);
    }
    // Missing layer on BOUNDARY, missing layer on PATH, AREF missing XY
    {
        std::string s = gds_min_header();
        gds_rec(s, 0x0502, std::string(24, '\0'));
        gds_rec(s, 0x0606, std::string("C1", 2));
        gds_rec(s, 0x0800);
        gds_rec(s, 0x1100);
        gds_rec(s, 0x0700);
        gds_rec(s, 0x0400);
        check_gds_corrupt(s);
    }
    {
        std::string s = gds_min_header();
        gds_rec(s, 0x0502, std::string(24, '\0'));
        gds_rec(s, 0x0606, std::string("C1", 2));
        gds_rec(s, 0x0900);
        gds_rec(s, 0x1100);
        gds_rec(s, 0x0700);
        gds_rec(s, 0x0400);
        check_gds_corrupt(s);
    }
    {
        std::string s = gds_min_header();
        gds_rec(s, 0x0502, std::string(24, '\0'));
        gds_rec(s, 0x0606, std::string("C1", 2));
        gds_rec(s, 0x0B00);
        gds_rec(s, 0x1100);
        gds_rec(s, 0x0700);
        gds_rec(s, 0x0400);
        check_gds_corrupt(s);
    }

    // 3. OASIS geometry repetitions (RECTANGLE/POLYGON/PATH/TEXT with R flag) + g-delta dirs 3..7 + real types 1..5
    {
        std::string oas = "%SEMI-OASIS\r\n";
        oas.push_back(static_cast<char>(1));
        oas_str(oas, "1.0");
        oas_uint(oas, 0); oas_uint(oas, 1000); oas_uint(oas, 1);
        oas.push_back(static_cast<char>(14));
        oas_str(oas, "REP_CELL");
        // RECTANGLE with R flag (rep type 1: 2x2)
        oas.push_back(static_cast<char>(20));
        oas.push_back(static_cast<char>(0xFFu));  // S W H(ignored) X Y R D L -> use 0xDF (S=1,H=0)
        oas.back() = static_cast<char>(0xDFu);
        oas_uint(oas, 10); oas_uint(oas, 0);
        oas_uint(oas, 100);
        oas_sint(oas, 0); oas_sint(oas, 0);
        oas_uint(oas, 1); oas_uint(oas, 0); oas_uint(oas, 0); oas_uint(oas, 200); oas_uint(oas, 200);
        // POLYGON with R flag (rep type 0 modal reuse) + all 8 g-delta directions
        oas.push_back(static_cast<char>(21));
        oas.push_back(static_cast<char>(0x3Fu));  // P X Y R D L
        oas_uint(oas, 10); oas_uint(oas, 0);
        oas_uint(oas, 4); oas_uint(oas, 7);  // type 4, 7 g-deltas covering dirs 0,1,2,3,4,5,6,7
        oas_uint(oas, (10u << 4) | (3u << 1));  // S
        oas_uint(oas, (10u << 4) | (4u << 1));  // NE
        oas_uint(oas, (10u << 4) | (5u << 1));  // NW
        oas_uint(oas, (10u << 4) | (6u << 1));  // SW
        oas_uint(oas, (10u << 4) | (7u << 1));  // SE
        oas_uint(oas, (10u << 4) | (0u << 1));  // E
        oas_uint(oas, (10u << 4) | (1u << 1));  // N
        oas_sint(oas, 1000); oas_sint(oas, 0);
        oas_uint(oas, 0);  // modal rep
        // PATH with R flag (rep type 2: 2x1) + type 2 dir 3 (S)
        oas.push_back(static_cast<char>(22));
        oas.push_back(static_cast<char>(0xFFu));  // E W P X Y R D L
        oas_uint(oas, 20); oas_uint(oas, 0);
        oas_uint(oas, 50);
        oas.push_back(static_cast<char>(0x05u));
        oas_uint(oas, 2); oas_uint(oas, 2);
        oas_uint(oas, (100u << 2) | 3u);  // S 100
        oas_uint(oas, (100u << 2) | 0u);  // E 100
        oas_sint(oas, 0); oas_sint(oas, 1000);
        oas_uint(oas, 2); oas_uint(oas, 0); oas_uint(oas, 500);
        // TEXT with R flag (rep type 3: 1x2)
        oas.push_back(static_cast<char>(19));
        oas.push_back(static_cast<char>(0x5Fu));  // C X Y R T L
        oas_str(oas, "R_TXT");
        oas_uint(oas, 20); oas_uint(oas, 0);
        oas_sint(oas, 0); oas_sint(oas, 2000);
        oas_uint(oas, 3); oas_uint(oas, 0); oas_uint(oas, 300);
        // Polygon type 3 dir 7 (SE)
        oas.push_back(static_cast<char>(21));
        oas.push_back(static_cast<char>(0x38u));
        oas_uint(oas, 3); oas_uint(oas, 3);
        oas_uint(oas, (20u << 3) | 7u);
        oas_uint(oas, (20u << 3) | 1u);
        oas_uint(oas, (20u << 3) | 2u);
        oas_sint(oas, 2000); oas_sint(oas, 0);
        oas_append_end(oas, true, 0);

        const auto rd = read_oasis_bytes(oas);
        REQUIRE(rd.ok);
        CHECK(rd.stats.polygon_count == 4 + 4 + 1);
        CHECK(rd.stats.path_count == 2);
        CHECK(rd.stats.text_count == 2);
    }

    // OASIS varint > 64-bit overflow, invalid real types, invalid point-list/rep types
    {
        std::string s = "%SEMI-OASIS\r\n";
        s.push_back(static_cast<char>(1));
        oas_str(s, "1.0");
        // 10-byte u-int with high bits set in byte 9 -> overflow
        s.append(9, static_cast<char>(0xFF));
        s.push_back(static_cast<char>(0x04));
        oas_append_end(s, true, 0);
        CHECK(read_oasis_bytes(s).has_finding(FindingCode::CorruptedStream));
    }
    // OASIS real types 1 (negative), 3 (neg reciprocal), 5 (neg ratio), 9 (invalid)
    for (std::uint64_t rtype : std::array<std::uint64_t, 4>{1, 3, 5, 9}) {
        std::string s = "%SEMI-OASIS\r\n";
        s.push_back(static_cast<char>(1));
        oas_str(s, "1.0");
        oas_uint(s, rtype);
        if (rtype == 1 || rtype == 3) oas_uint(s, 10);
        else if (rtype == 5) { oas_uint(s, 10); oas_uint(s, 2); }
        oas_uint(s, 1);
        oas_append_end(s, true, 0);
        CHECK_FALSE(read_oasis_bytes(s).ok);
    }
    // Invalid point-list type 9 and invalid repetition type 7
    {
        std::string s = "%SEMI-OASIS\r\n";
        s.push_back(static_cast<char>(1));
        oas_str(s, "1.0");
        oas_uint(s, 0); oas_uint(s, 1000); oas_uint(s, 1);
        s.push_back(static_cast<char>(14));
        oas_str(s, "C");
        s.push_back(static_cast<char>(21));
        s.push_back(static_cast<char>(0x3Bu));
        oas_uint(s, 10); oas_uint(s, 0);
        oas_uint(s, 9); oas_uint(s, 3);  // invalid point-list type 9
        oas_append_end(s, true, 0);
        CHECK(read_oasis_bytes(s).has_finding(FindingCode::CorruptedStream));
    }
    {
        std::string s = "%SEMI-OASIS\r\n";
        s.push_back(static_cast<char>(1));
        oas_str(s, "1.0");
        oas_uint(s, 0); oas_uint(s, 1000); oas_uint(s, 1);
        s.push_back(static_cast<char>(14));
        oas_str(s, "C");
        s.push_back(static_cast<char>(20));
        s.push_back(static_cast<char>(0xDFu));
        oas_uint(s, 10); oas_uint(s, 0); oas_uint(s, 100);
        oas_sint(s, 0); oas_sint(s, 0);
        oas_uint(s, 7);  // unsupported repetition type 7
        oas_append_end(s, true, 0);
        CHECK(read_oasis_bytes(s).has_finding(FindingCode::CorruptedStream));
    }

    // 4. layout_to_stream_library & job option edge cases
    const auto reg = make_synth180_registry();
    auto lay = make_ota_layout(reg);
    {
        auto bad = lay;
        bad.dbu_per_um = 500;  // disagrees with PDK 1000
        CHECK(export_and_verify_layout_stream(bad, reg, {}).has_finding(FindingCode::PrecisionOrOverflow));
    }
    {
        auto bad = lay;
        bad.cells.front().shapes.push_back({"neg", "VSS", {"met1", "drawing"}, {100, 100, 50, 50}, "x"});
        CHECK(export_and_verify_layout_stream(bad, reg, {}).has_finding(FindingCode::PrecisionOrOverflow));
    }
    {
        auto bad = lay;
        bad.cells.front().routes.push_back({"odd_w", "VSS", {"met1", "drawing"}, {0, 0}, {500, 0}, 235, false});
        StreamExportOptions o;
        o.format = StreamFormat::Oasis;
        CHECK(export_and_verify_layout_stream(bad, reg, o).has_finding(FindingCode::PrecisionOrOverflow));
    }
    {
        auto bad = lay;
        bad.cells.front().contacts_vias.push_back(
            {"bad_cv", kr::analog_ic_layout::ContactKind::Via, "VSS", "X", "D",
             {"met1", "drawing"}, {"met2", "drawing"}, {0, 0}, 150, 150, 2, 2, 0, 0});
        CHECK(export_and_verify_layout_stream(bad, reg, {}).has_finding(FindingCode::PrecisionOrOverflow));
    }
    {
        TempDir tmp("jobopts");
        lay.pdk_manifest = fs::relative(synth180_manifest(), tmp.path).generic_string();
        (void)tmp.write("l.json", kr::analog_ic_layout::serialize_layout_json(lay));
        const fs::path job = tmp.write("j.json", R"({
            "schema": "kr.ic-stream-job.v1",
            "layout_path": "l.json",
            "format": "oasis",
            "target_dbu_per_um": 2000,
            "emit_device_subcells": false,
            "require_tapeout_stage": true,
            "oasis_use_crc32": false,
            "output_path": "https://remote.example/out.oas"
        })");
        CHECK(export_stream_job_file(job).has_finding(FindingCode::IoError));
    }
    // Downstream audit mismatch vs expected stream audit record
    {
        StreamExportOptions og;
        og.format = StreamFormat::Gdsii;
        StreamExportOptions oo;
        oo.format = StreamFormat::Oasis;
        const auto exp_g = export_and_verify_layout_stream(lay, reg, og);
        const auto exp_o = export_and_verify_layout_stream(lay, reg, oo);
        REQUIRE(exp_g.ok);
        REQUIRE(exp_o.ok);
        const auto env = bind_downstream_audit(exp_g.audit, DownstreamStage::Lvs, "netgen", "1.5.0",
                                               kr::input_sha256("lvs"), true, "ok");
        CHECK(verify_downstream_audit_binding(env, exp_g.bytes, &exp_o.audit)
                  .has_finding(FindingCode::AuditBindingMismatch));
    }
}
