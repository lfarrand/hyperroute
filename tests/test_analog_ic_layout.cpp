// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/analog_ic_layout.hpp"
#include "kr/analog_ic_schematic.hpp"
#include "kr/cli.hpp"
#include "kr/input_sha256.hpp"
#include "kr/pdk_registry.hpp"

#include <atomic>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace kr::analog_ic_layout;

struct TempDir {
    fs::path path;
    explicit TempDir(const std::string& tag) {
        static std::atomic<int> counter{0};
        path = fs::temp_directory_path() /
               ("kr_analog_layout_test_" + tag + "_" + std::to_string(counter.fetch_add(1)));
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

// Build a canonical Item 1074 hierarchical OTA schematic with differential pair + active load + current mirror + passives.
kr::analog_ic::AnalogIcSchematic make_ota_schematic() {
    using namespace kr::analog_ic;
    AnalogIcSchematic s;
    s.schema = std::string(kSchematicSchema);
    s.name = "ota_diff_pair_mirror_layout_test";
    s.pdk_id = "synthfoundry-open180-1.0.0-1p5m";
    s.model_corner = "tt";
    s.length_unit = "um";
    s.top_cell = "ota_test_cell";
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
        m_inp.params.m = 1;
        diff.devices.push_back(std::move(m_inp));

        DeviceInstance m_inn;
        m_inn.instance_id = "M_INN";
        m_inn.device_name = "nmos_1v8";
        m_inn.terminals = {{"D", "OUTP"}, {"G", "INN"}, {"S", "TAIL"}, {"B", "VSS"}};
        m_inn.params.w_expr = "${W_IN}";
        m_inn.params.l_expr = "${L_IN}";
        m_inn.params.nf_expr = "${NF_IN}";
        m_inn.params.m = 1;
        diff.devices.push_back(std::move(m_inn));

        DeviceInstance m_lp;
        m_lp.instance_id = "M_LP";
        m_lp.device_name = "pmos_1v8";
        m_lp.terminals = {{"D", "OUTN"}, {"G", "OUTN"}, {"S", "VDD"}, {"B", "VDD"}};
        m_lp.params.w_expr = "${W_LOAD}";
        m_lp.params.l_expr = "${L_LOAD}";
        m_lp.params.nf = 2;
        m_lp.params.m = 1;
        diff.devices.push_back(std::move(m_lp));

        DeviceInstance m_ln;
        m_ln.instance_id = "M_LN";
        m_ln.device_name = "pmos_1v8";
        m_ln.terminals = {{"D", "OUTP"}, {"G", "OUTN"}, {"S", "VDD"}, {"B", "VDD"}};
        m_ln.params.w_expr = "${W_LOAD}";
        m_ln.params.l_expr = "${L_LOAD}";
        m_ln.params.nf = 2;
        m_ln.params.m = 1;
        diff.devices.push_back(std::move(m_ln));
    }

    SchematicCell top;
    top.name = "ota_test_cell";
    top.ports = {"INP", "INN", "OUTP", "OUTN", "IREF", "VDD", "VSS"};
    top.local_nets = {"TAIL"};
    {
        SubcellInstance x_mir;
        x_mir.instance_id = "X_MIRROR";
        x_mir.cell_name = "current_mirror";
        x_mir.port_connections = {
            {"IREF", "IREF"}, {"IOUT", "TAIL"}, {"VDD", "VDD"}, {"VSS", "VSS"}};
        top.subcells.push_back(std::move(x_mir));

        SubcellInstance x_diff;
        x_diff.instance_id = "X_DIFF";
        x_diff.cell_name = "diff_pair";
        x_diff.port_connections = {
            {"INP", "INP"}, {"INN", "INN"}, {"OUTP", "OUTP"}, {"OUTN", "OUTN"},
            {"TAIL", "TAIL"}, {"VDD", "VDD"}, {"VSS", "VSS"}};
        top.subcells.push_back(std::move(x_diff));

        DeviceInstance r_bias;
        r_bias.instance_id = "R_BIAS";
        r_bias.device_name = "res_poly";
        r_bias.terminals = {{"P", "VDD"}, {"N", "IREF"}, {"B", "VSS"}};
        r_bias.params.w = 1.0;
        r_bias.params.l = 5.0;
        r_bias.params.m = 1;
        r_bias.params.extra_params = {{"r", "10k"}};
        top.devices.push_back(std::move(r_bias));

        DeviceInstance c_comp;
        c_comp.instance_id = "C_COMP";
        c_comp.device_name = "cap_mim";
        c_comp.terminals = {{"TOP", "OUTP"}, {"BOT", "OUTN"}};
        c_comp.params.w = 10.0;
        c_comp.params.l = 10.0;
        c_comp.params.m = 2;
        c_comp.params.extra_params = {{"c", "500f"}};
        top.devices.push_back(std::move(c_comp));
    }

    s.cells = {std::move(mirror), std::move(diff), std::move(top)};
    return s;
}

PlaceAndRouteOptions make_ota_pnr_options() {
    PlaceAndRouteOptions opts;
    opts.layout_name = "ota_matched_cell";
    opts.create_subcell_hierarchy = true;
    opts.add_well_ties = true;
    opts.add_guard_rings = true;
    opts.route_nets = true;

    MatchingConstraintSpec diff_in;
    diff_in.name = "diff_input_cc2d";
    diff_in.pattern = MatchingPattern::CommonCentroid2D;
    diff_in.axis = SymmetryAxis::Vertical;
    diff_in.schematic_targets = {"/X_DIFF/M_INP", "/X_DIFF/M_INN"};
    diff_in.add_dummies = true;
    diff_in.add_guard_ring = true;
    opts.matching_constraints.push_back(std::move(diff_in));

    MatchingConstraintSpec diff_load;
    diff_load.name = "diff_load_sym";
    diff_load.pattern = MatchingPattern::AxialSymmetry;
    diff_load.axis = SymmetryAxis::Vertical;
    diff_load.schematic_targets = {"/X_DIFF/M_LP", "/X_DIFF/M_LN"};
    diff_load.add_dummies = true;
    diff_load.add_guard_ring = true;
    opts.matching_constraints.push_back(std::move(diff_load));

    MatchingConstraintSpec mirror_cc;
    mirror_cc.name = "mirror_cc1d";
    mirror_cc.pattern = MatchingPattern::CommonCentroid1D;
    mirror_cc.axis = SymmetryAxis::Vertical;
    mirror_cc.schematic_targets = {"/X_MIRROR/M_REF", "/X_MIRROR/M_OUT"};
    mirror_cc.add_dummies = true;
    mirror_cc.add_guard_ring = true;
    opts.matching_constraints.push_back(std::move(mirror_cc));

    return opts;
}

LayoutCell* find_cell(AnalogIcLayout& lay, const std::string& name) {
    for (auto& c : lay.cells) {
        if (c.name == name) return &c;
    }
    return nullptr;
}

}  // namespace

TEST_CASE("Place and route matched differential pair and current mirror with dummies, guard rings, and well ties",
          "[analog_ic_layout][item1076]") {
    const auto reg = make_synth180_registry();
    const auto schem = make_ota_schematic();
    const auto opts = make_ota_pnr_options();

    const PlaceAndRouteResult res1 = place_and_route_analog_cell(schem, reg, opts);
    INFO(res1.check.json());
    REQUIRE(res1.ok);
    REQUIRE(res1.check.valid);
    REQUIRE(res1.check.findings.empty());
    REQUIRE(!res1.check.redacted);
    REQUIRE(res1.layout.schema == kLayoutSchema);
    REQUIRE(res1.layout.dbu_per_um == 1000);
    REQUIRE(res1.layout.grid_step_dbu == 5);
    REQUIRE(res1.layout.schematic_revision_sha256 == kr::analog_ic::compute_revision_sha256(schem));
    REQUIRE(res1.layout.cells.size() == 3);  // diff_pair_X_DIFF, current_mirror_X_MIRROR, ota_test_cell
    REQUIRE(res1.check.matching_group_count == 3);
    REQUIRE(res1.check.dummy_device_count >= 6);
    REQUIRE(res1.check.contact_via_count > 20);
    REQUIRE(res1.check.route_segment_count > 10);

    // Determinism: running twice produces bit-for-bit identical JSON and SHA-256
    const PlaceAndRouteResult res2 = place_and_route_analog_cell(schem, reg, opts);
    REQUIRE(res2.ok);
    REQUIRE(res1.layout_sha256 == res2.layout_sha256);
    REQUIRE(serialize_layout_json(res1.layout) == serialize_layout_json(res2.layout));

    // Verify diff_pair subcell has 2D AB|BA common centroid, axial symmetry load, dummies, guard rings, well ties
    const auto* diff_cell = find_cell(const_cast<AnalogIcLayout&>(res1.layout), "diff_pair_X_DIFF");
    REQUIRE(diff_cell != nullptr);
    REQUIRE(diff_cell->matching_groups.size() == 2);
    REQUIRE(diff_cell->matching_groups[0].array_pattern == "AB|BA");
    REQUIRE(diff_cell->matching_groups[0].dummy_instances.size() == 4);
    REQUIRE(diff_cell->matching_groups[1].array_pattern == "A|B");
    REQUIRE(diff_cell->guard_rings.size() == 2);
    REQUIRE(diff_cell->well_ties.size() == 2);

    // Verify current_mirror subcell has 1:2 ratio BAB common centroid with guard ring & substrate tie
    const auto* mir_cell = find_cell(const_cast<AnalogIcLayout&>(res1.layout), "current_mirror_X_MIRROR");
    REQUIRE(mir_cell != nullptr);
    REQUIRE(mir_cell->matching_groups.size() == 1);
    REQUIRE(mir_cell->matching_groups[0].array_pattern == "BAB");
    REQUIRE(mir_cell->guard_rings.size() == 1);
    REQUIRE(mir_cell->well_ties.size() == 1);

    // Verify top cell contains both subcells and top-level passives
    const auto* top_cell = find_cell(const_cast<AnalogIcLayout&>(res1.layout), "ota_test_cell");
    REQUIRE(top_cell != nullptr);
    REQUIRE(top_cell->subcells.size() == 2);
    REQUIRE(top_cell->devices.size() == 2);  // R_BIAS, C_COMP

    // Also test 1D ABBA common-centroid, Horizontal axial symmetry, Interdigitated, and flat placement
    PlaceAndRouteOptions alt_opts;
    alt_opts.create_subcell_hierarchy = false;
    {
        MatchingConstraintSpec abba;
        abba.name = "diff_abba";
        abba.pattern = MatchingPattern::CommonCentroid1D;
        abba.axis = SymmetryAxis::Vertical;
        abba.schematic_targets = {"/X_DIFF/M_INP", "/X_DIFF/M_INN"};
        alt_opts.matching_constraints.push_back(std::move(abba));

        MatchingConstraintSpec horiz;
        horiz.name = "load_horiz_sym";
        horiz.pattern = MatchingPattern::AxialSymmetry;
        horiz.axis = SymmetryAxis::Horizontal;
        horiz.schematic_targets = {"/X_DIFF/M_LP", "/X_DIFF/M_LN"};
        alt_opts.matching_constraints.push_back(std::move(horiz));

        MatchingConstraintSpec interdig;
        interdig.name = "mirror_interdig";
        interdig.pattern = MatchingPattern::Interdigitated;
        interdig.axis = SymmetryAxis::Vertical;
        interdig.schematic_targets = {"/X_MIRROR/M_REF", "/X_MIRROR/M_OUT"};
        alt_opts.matching_constraints.push_back(std::move(interdig));
    }
    const PlaceAndRouteResult alt_res = place_and_route_analog_cell(schem, reg, alt_opts);
    REQUIRE(alt_res.ok);
    REQUIRE(alt_res.check.valid);
    REQUIRE(alt_res.layout.cells.size() == 1);
    REQUIRE(alt_res.layout.cells.front().matching_groups[0].array_pattern == "ABBA");

    // Verify JSON output of check report
    const std::string check_json = res1.check.json();
    REQUIRE(check_json.find("\"valid\": true") != std::string::npos);
    REQUIRE(check_json.find("\"schema\": \"kr.analog-ic-layout-check.v1\"") != std::string::npos);
}

TEST_CASE("Save, reopen, and compare analog IC layout shapes, transforms, terminals, and hierarchy bit-for-bit",
          "[analog_ic_layout][item1076]") {
    const auto reg = make_synth180_registry();
    const auto schem = make_ota_schematic();
    const auto res = place_and_route_analog_cell(schem, reg, make_ota_pnr_options());
    REQUIRE(res.ok);

    TempDir tmp("roundtrip");
    const fs::path lay_file = tmp.path / "ota_layout.json";
    std::string write_err;
    REQUIRE(write_layout_file(lay_file, res.layout, &write_err));
    REQUIRE(write_err.empty());

    const LayoutParseResult loaded = read_layout_file(lay_file);
    REQUIRE(loaded.ok);
    REQUIRE(loaded.findings.empty());
    REQUIRE(loaded.layout_sha256 == res.layout_sha256);

    const LayoutComparison exact = compare_layouts(res.layout, loaded.layout);
    REQUIRE(exact.equivalent);
    REQUIRE(exact.differences.empty());
    REQUIRE(exact.lhs_sha256 == exact.rhs_sha256);
    REQUIRE(exact.json().find("\"equivalent\": true") != std::string::npos);
    REQUIRE(serialize_layout_json(loaded.layout) == serialize_layout_json(res.layout));

    // Re-checking reloaded layout passes cleanly
    const LayoutCheckResult recheck = check_analog_ic_layout(loaded.layout, schem, reg);
    REQUIRE(recheck.valid);
    REQUIRE(recheck.findings.empty());

    // Mutate transform, shape, terminal, subcell, contact, route, well_tie, guard_ring, matching_group
    AnalogIcLayout mutated = loaded.layout;
    mutated.name = "ota_mutated";
    auto* diff_cell = find_cell(mutated, "diff_pair_X_DIFF");
    REQUIRE(diff_cell != nullptr);
    diff_cell->devices.front().transform.x_dbu += 10;
    diff_cell->devices.front().shapes.front().bbox.x2 += 10;
    diff_cell->devices.front().terminals.front().net = "MUTATED_NET";
    diff_cell->contacts_vias.front().center.x += 5;
    diff_cell->routes.front().width_dbu += 10;
    diff_cell->well_ties.front().bbox.x2 += 10;
    diff_cell->guard_rings.front().ring_width_dbu += 10;
    diff_cell->matching_groups.front().axis_coord_dbu += 5;
    auto* top_cell = find_cell(mutated, "ota_test_cell");
    REQUIRE(top_cell != nullptr);
    top_cell->subcells.front().transform.y_dbu += 20;

    const LayoutComparison diff_cmp = compare_layouts(res.layout, mutated);
    REQUIRE(!diff_cmp.equivalent);
    REQUIRE(diff_cmp.differences.size() >= 9);
    REQUIRE(diff_cmp.json().find("\"equivalent\": false") != std::string::npos);
}

TEST_CASE("Analog layout checks detect omitted contacts, unmatched instances, symmetry, grid, layer, well-tie, and revision drift",
          "[analog_ic_layout][item1076]") {
    const auto reg = make_synth180_registry();
    const auto schem = make_ota_schematic();
    const auto base = place_and_route_analog_cell(schem, reg, make_ota_pnr_options());
    REQUIRE(base.ok);

    SECTION("Omitted device contact") {
        AnalogIcLayout lay = base.layout;
        auto* diff_cell = find_cell(lay, "diff_pair_X_DIFF");
        REQUIRE(diff_cell != nullptr);
        // Remove the first DeviceContact / GateContact targeting an active device
        const auto it = std::find_if(diff_cell->contacts_vias.begin(), diff_cell->contacts_vias.end(),
                                     [](const ContactVia& cv) {
                                         return cv.kind == ContactKind::GateContact;
                                     });
        REQUIRE(it != diff_cell->contacts_vias.end());
        diff_cell->contacts_vias.erase(it);

        const auto chk = check_analog_ic_layout(lay, schem, reg);
        REQUIRE(!chk.valid);
        REQUIRE(chk.has_finding(FindingCode::OmittedContactVia));
    }

    SECTION("Omitted inter-layer via on multi-layer routed net") {
        AnalogIcLayout lay = base.layout;
        auto* diff_cell = find_cell(lay, "diff_pair_X_DIFF");
        REQUIRE(diff_cell != nullptr);
        // Erase all vias in diff_pair_X_DIFF
        diff_cell->contacts_vias.erase(
            std::remove_if(diff_cell->contacts_vias.begin(), diff_cell->contacts_vias.end(),
                           [](const ContactVia& cv) { return cv.kind == ContactKind::Via; }),
            diff_cell->contacts_vias.end());

        const auto chk = check_analog_ic_layout(lay, schem, reg);
        REQUIRE(!chk.valid);
        REQUIRE(chk.has_finding(FindingCode::OmittedContactVia));
    }

    SECTION("Unmatched schematic/layout instances: missing, extra, and multiplicity mismatch") {
        // 1. Missing schematic instance (remove M_INP units)
        {
            AnalogIcLayout lay = base.layout;
            auto* diff_cell = find_cell(lay, "diff_pair_X_DIFF");
            diff_cell->devices.erase(
                std::remove_if(diff_cell->devices.begin(), diff_cell->devices.end(),
                               [](const PlacedDevice& d) {
                                   return d.schematic_hier_path == "/X_DIFF/M_INP";
                               }),
                diff_cell->devices.end());
            const auto chk = check_analog_ic_layout(lay, schem, reg);
            REQUIRE(!chk.valid);
            REQUIRE(chk.has_finding(FindingCode::UnmatchedInstance));
        }
        // 2. Extra unbound active layout device
        {
            AnalogIcLayout lay = base.layout;
            auto* top_cell = find_cell(lay, "ota_test_cell");
            PlacedDevice rogue = top_cell->devices.front();
            rogue.instance_id = "M_ROGUE";
            rogue.schematic_uid_path = "deadbeef/unknown_uid";
            top_cell->devices.push_back(rogue);
            const auto chk = check_analog_ic_layout(lay, schem, reg);
            REQUIRE(!chk.valid);
            REQUIRE(chk.has_finding(FindingCode::UnmatchedInstance));
        }
        // 3. Finger/multiplicity and length mismatch
        {
            AnalogIcLayout lay = base.layout;
            auto* mir_cell = find_cell(lay, "current_mirror_X_MIRROR");
            for (auto& d : mir_cell->devices) {
                if (d.role == DeviceRole::Active) {
                    d.m_units += 1;
                    d.l_dbu += 10;
                    break;
                }
            }
            const auto chk = check_analog_ic_layout(lay, schem, reg);
            REQUIRE(!chk.valid);
            REQUIRE(chk.has_finding(FindingCode::UnmatchedInstance));
        }
    }

    SECTION("Broken axial symmetry and common-centroid imbalance") {
        // 1. Flip orientation on mirrored mate -> SymmetryViolation
        {
            AnalogIcLayout lay = base.layout;
            auto* diff_cell = find_cell(lay, "diff_pair_X_DIFF");
            for (auto& d : diff_cell->devices) {
                if (d.instance_id == "M_LN_u0") {
                    d.transform.orientation = Orientation::R0;  // broke MY mirror
                }
            }
            const auto chk = check_analog_ic_layout(lay, schem, reg);
            REQUIRE(!chk.valid);
            REQUIRE(chk.has_finding(FindingCode::SymmetryViolation));
        }
        // 2. Displace one common-centroid unit -> CommonCentroidImbalance + SymmetryViolation
        {
            AnalogIcLayout lay = base.layout;
            auto* diff_cell = find_cell(lay, "diff_pair_X_DIFF");
            for (auto& d : diff_cell->devices) {
                if (d.instance_id == "M_INP_u0") {
                    d.transform.x_dbu += 100;
                }
            }
            const auto chk = check_analog_ic_layout(lay, schem, reg);
            REQUIRE(!chk.valid);
            REQUIRE(chk.has_finding(FindingCode::CommonCentroidImbalance));
            REQUIRE(chk.has_finding(FindingCode::SymmetryViolation));
        }
        // 3. Omit required dummies -> CommonCentroidImbalance
        {
            AnalogIcLayout lay = base.layout;
            auto* diff_cell = find_cell(lay, "diff_pair_X_DIFF");
            diff_cell->matching_groups[0].dummy_instances.clear();
            const auto chk = check_analog_ic_layout(lay, schem, reg);
            REQUIRE(!chk.valid);
            REQUIRE(chk.has_finding(FindingCode::CommonCentroidImbalance));
        }
    }

    SECTION("Off-grid coordinates and shapes") {
        AnalogIcLayout lay = base.layout;
        auto* diff_cell = find_cell(lay, "diff_pair_X_DIFF");
        // PDK grid step is 5 DBU; shift by 3 DBU (off-grid!)
        diff_cell->devices.front().transform.x_dbu += 3;
        diff_cell->routes.front().p1.y += 2;
        const auto chk = check_analog_ic_layout(lay, schem, reg);
        REQUIRE(!chk.valid);
        REQUIRE(chk.has_finding(FindingCode::OffGridShape));
    }

    SECTION("Invalid PDK layer/purpose, non-adjacent via, and min-width violation") {
        AnalogIcLayout lay = base.layout;
        auto* diff_cell = find_cell(lay, "diff_pair_X_DIFF");
        diff_cell->shapes.front().layer_purpose = {"met99", "bogus"};
        // Non-adjacent via met1 -> met3
        ContactVia bad_via;
        bad_via.id = "via_skip_illegal";
        bad_via.kind = ContactKind::Via;
        bad_via.net = "OUTP";
        bad_via.bottom_layer = {"met1", "drawing"};
        bad_via.top_layer = {"met3", "drawing"};
        bad_via.center = {2000, 2000};
        bad_via.cut_width_dbu = 200;
        bad_via.cut_height_dbu = 200;
        diff_cell->contacts_vias.push_back(bad_via);
        // Sub-minimum width route on met1 (min is 230 nm = 230 DBU)
        diff_cell->routes.front().width_dbu = 50;

        const auto chk = check_analog_ic_layout(lay, schem, reg);
        REQUIRE(!chk.valid);
        REQUIRE(chk.has_finding(FindingCode::InvalidLayerPurpose));
    }

    SECTION("Missing well ties and guard rings") {
        AnalogIcLayout lay = base.layout;
        auto* diff_cell = find_cell(lay, "diff_pair_X_DIFF");
        diff_cell->well_ties.clear();
        diff_cell->guard_rings.clear();

        const auto chk = check_analog_ic_layout(lay, schem, reg);
        REQUIRE(!chk.valid);
        REQUIRE(chk.has_finding(FindingCode::MissingWellTieOrGuardRing));
    }

    SECTION("Schematic revision drift") {
        kr::analog_ic::AnalogIcSchematic updated_schem = schem;
        updated_schem.global_params["W_UNIT"] = "2.5";  // Schematic edited!
        const auto chk = check_analog_ic_layout(base.layout, updated_schem, reg);
        REQUIRE(!chk.valid);
        REQUIRE(chk.has_finding(FindingCode::SchematicRevisionDrift));
        REQUIRE(chk.schematic_revision_sha256 != chk.expected_schematic_revision_sha256);
    }

    SECTION("Hierarchy and routing errors") {
        // Cyclic subcell hierarchy + diagonal route
        AnalogIcLayout lay = base.layout;
        auto* diff_cell = find_cell(lay, "diff_pair_X_DIFF");
        PlacedSubcell cycle_sc;
        cycle_sc.instance_id = "X_CYCLE";
        cycle_sc.cell_name = "ota_test_cell";
        cycle_sc.transform = {0, 0, Orientation::R0};
        diff_cell->subcells.push_back(cycle_sc);

        RouteSegment diag;
        diag.id = "rt_diag";
        diag.net = "OUTP";
        diag.layer_purpose = {"met1", "drawing"};
        diag.p1 = {1000, 1000};
        diag.p2 = {2000, 2000};
        diag.width_dbu = 300;
        diff_cell->routes.push_back(diag);

        const auto chk = check_analog_ic_layout(lay, schem, reg);
        REQUIRE(!chk.valid);
        REQUIRE(chk.has_finding(FindingCode::HierarchyError));
        REQUIRE(chk.has_finding(FindingCode::RoutingError));
    }
}

TEST_CASE("Revision tracking, read-only preservation of schematic and PCB files, CLI --check-analog-layout, and zero network calls",
          "[analog_ic_layout][item1076]") {
    const auto reg = make_synth180_registry();
    auto schem = make_ota_schematic();
    TempDir tmp("cli_preserve");

    const fs::path pdk_rel = fs::relative(synth180_manifest(), tmp.path);
    schem.pdk_manifest = pdk_rel.generic_string();
    const std::string schem_json = kr::analog_ic::serialize_schematic_json(schem);
    const fs::path schem_file = tmp.write("ota_schematic.json", schem_json);
    const std::string schem_sha_before = kr::input_sha256(read_bytes(schem_file));

    // Place a synthetic PCB file alongside the schematic to verify byte-for-byte preservation
    const std::string pcb_content =
        "(kicad_pcb (version 20240108) (generator \"hyperroute_test\") (net 0 \"\"))\n";
    const fs::path pcb_file = tmp.write("carrier_board.kicad_pcb", pcb_content);
    const std::string pcb_sha_before = kr::input_sha256(read_bytes(pcb_file));

    // Place & route, link local read-only relative paths, save rev 1 and rev 2
    auto pnr = place_and_route_analog_cell(schem, reg, make_ota_pnr_options());
    REQUIRE(pnr.ok);
    pnr.layout.pdk_manifest = pdk_rel.generic_string();
    pnr.layout.schematic_path = "ota_schematic.json";

    const AnalogIcLayout rev2 = record_layout_revision(
        pnr.layout, pnr.layout, "Locked matching constraints after review");
    REQUIRE(rev2.revision_history.size() == 2);
    REQUIRE(rev2.revision_history.back().layout_revision == 2);
    REQUIRE(rev2.revision_history.back().parent_layout_sha256 == compute_layout_sha256(pnr.layout));
    REQUIRE(rev2.revision_history.back().schematic_revision_sha256 == schem_sha_before);

    const fs::path lay_file = tmp.path / "ota_layout.json";
    REQUIRE(write_layout_file(lay_file, rev2));

    // Standalone offline check via CLI --check-analog-layout
    {
        std::ostringstream out;
        std::ostringstream err;
        const int rc = kr::run_cli({"--check-analog-layout", lay_file.string()}, out, err);
        REQUIRE(rc == 0);
        REQUIRE(err.str().empty());
        REQUIRE(out.str().find("\"valid\": true") != std::string::npos);
        REQUIRE(out.str().find("\"layout_sha256\"") != std::string::npos);
    }

    // CLI usage validation
    {
        std::ostringstream out;
        std::ostringstream err;
        const int rc = kr::run_cli({"--check-analog-layout"}, out, err);
        REQUIRE(rc != 0);
        REQUIRE(err.str().find("--check-analog-layout") != std::string::npos);
    }

    // Reject remote URLs strictly offline (zero network calls)
    {
        AnalogIcLayout remote_pdk = rev2;
        remote_pdk.pdk_manifest = "https://example.invalid/pdk_manifest.json";
        const fs::path rp = tmp.path / "remote_pdk_layout.json";
        REQUIRE(write_layout_file(rp, remote_pdk));
        const auto chk = check_layout_file(rp);
        REQUIRE(!chk.valid);
        REQUIRE(chk.has_finding(FindingCode::PdkUnavailable));

        AnalogIcLayout remote_schem = rev2;
        remote_schem.schematic_path = "https://example.invalid/schematic.json";
        const fs::path rs = tmp.path / "remote_schem_layout.json";
        REQUIRE(write_layout_file(rs, remote_schem));
        const auto chk2 = check_layout_file(rs);
        REQUIRE(!chk2.valid);
        REQUIRE(chk2.has_finding(FindingCode::SchemaInvalid));

        AnalogIcLayout no_schem = rev2;
        no_schem.schematic_path.clear();
        const fs::path ns = tmp.path / "no_schem_layout.json";
        REQUIRE(write_layout_file(ns, no_schem));
        const auto chk3 = check_layout_file(ns);
        REQUIRE(!chk3.valid);
        REQUIRE(chk3.has_finding(FindingCode::SchemaInvalid));
    }

    // Verify schematic and PCB files are byte-for-byte untouched!
    REQUIRE(kr::input_sha256(read_bytes(schem_file)) == schem_sha_before);
    REQUIRE(kr::input_sha256(read_bytes(pcb_file)) == pcb_sha_before);
    REQUIRE(read_bytes(schem_file) == schem_json);
    REQUIRE(read_bytes(pcb_file) == pcb_content);
}

TEST_CASE("D4 transforms, grid snapping, enum parsers, and strict RFC-8259 JSON rejection",
          "[analog_ic_layout][item1076]") {
    // All 8 orientations & D4 group composition + mirroring
    const std::vector<Orientation> all_ori = {
        Orientation::R0, Orientation::R90, Orientation::R180, Orientation::R270,
        Orientation::MX, Orientation::MXR90, Orientation::MY, Orientation::MYR90,
    };
    for (Orientation o : all_ori) {
        const auto parsed = parse_orientation(orientation_label(o));
        REQUIRE(parsed.has_value());
        REQUIRE(*parsed == o);
        // Double mirror is identity
        REQUIRE(mirror_orientation(mirror_orientation(o, SymmetryAxis::Vertical),
                                   SymmetryAxis::Vertical) == o);
        REQUIRE(mirror_orientation(mirror_orientation(o, SymmetryAxis::Horizontal),
                                   SymmetryAxis::Horizontal) == o);
        // Composing with R0 is identity
        const TransformDbu tf{100, -50, o};
        REQUIRE(compose_transform({0, 0, Orientation::R0}, tf) == tf);
        REQUIRE(compose_transform(tf, {0, 0, Orientation::R0}) == tf);
    }
    REQUIRE(!parse_orientation("R45").has_value());
    REQUIRE(apply_transform({10, 20, Orientation::R90}, PointDbu{3, 4}) == PointDbu{6, 23});
    REQUIRE(apply_transform({10, 20, Orientation::MY}, PointDbu{3, 4}) == PointDbu{7, 24});
    REQUIRE(apply_transform({10, 20, Orientation::MX}, PointDbu{3, 4}) == PointDbu{13, 16});

    // Grid snapping (positive and negative)
    REQUIRE(is_on_grid(15, 5));
    REQUIRE(!is_on_grid(13, 5));
    REQUIRE(snap_to_grid(13, 5) == 15);
    REQUIRE(snap_to_grid(12, 5) == 10);
    REQUIRE(snap_to_grid(-13, 5) == -15);
    REQUIRE(snap_to_grid(-12, 5) == -10);

    // Other enum label/parse round-trips
    REQUIRE(*parse_device_role(device_role_label(DeviceRole::Active)) == DeviceRole::Active);
    REQUIRE(*parse_device_role(device_role_label(DeviceRole::Dummy)) == DeviceRole::Dummy);
    REQUIRE(!parse_device_role("bogus").has_value());
    for (auto ck : {ContactKind::DeviceContact, ContactKind::GateContact,
                    ContactKind::SubstrateTie, ContactKind::WellTie, ContactKind::Via}) {
        REQUIRE(*parse_contact_kind(contact_kind_label(ck)) == ck);
    }
    REQUIRE(!parse_contact_kind("bogus").has_value());
    REQUIRE(*parse_well_tie_kind(well_tie_kind_label(WellTieKind::SubstratePsub)) == WellTieKind::SubstratePsub);
    REQUIRE(*parse_well_tie_kind(well_tie_kind_label(WellTieKind::NwellTap)) == WellTieKind::NwellTap);
    REQUIRE(!parse_well_tie_kind("bogus").has_value());
    REQUIRE(*parse_symmetry_axis(symmetry_axis_label(SymmetryAxis::Vertical)) == SymmetryAxis::Vertical);
    REQUIRE(*parse_symmetry_axis(symmetry_axis_label(SymmetryAxis::Horizontal)) == SymmetryAxis::Horizontal);
    REQUIRE(!parse_symmetry_axis("diagonal").has_value());
    for (auto mp : {MatchingPattern::AxialSymmetry, MatchingPattern::CommonCentroid1D,
                    MatchingPattern::CommonCentroid2D, MatchingPattern::Interdigitated}) {
        REQUIRE(*parse_matching_pattern(matching_pattern_label(mp)) == mp);
    }
    REQUIRE(!parse_matching_pattern("random").has_value());
    REQUIRE(std::string(finding_severity_label(FindingSeverity::Error)) == "error");
    REQUIRE(std::string(finding_severity_label(FindingSeverity::Warning)) == "warning");

    // Strict RFC-8259 JSON rejections
    REQUIRE(!parse_layout_json("{not json").ok);
    REQUIRE(!parse_layout_json("[]").ok);
    REQUIRE(!parse_layout_json("{\"schema\":\"wrong.v1\"}").ok);
    REQUIRE(!parse_layout_json(
                 "{\"schema\":\"kr.analog-ic-layout.v1\",\"unknown_key\":1}")
                 .ok);
    REQUIRE(!parse_layout_json(
                 "{\"schema\":\"kr.analog-ic-layout.v1\",\"pdk_id\":\"x\","
                 "\"schematic_revision_sha256\":\"abc\",\"dbu_per_um\":1000.5,"
                 "\"grid_step_dbu\":5,\"top_cell\":\"t\",\"cells\":[]}")
                 .ok);
    REQUIRE(!parse_layout_json(
                 "{\"schema\":\"kr.analog-ic-layout.v1\",\"pdk_id\":123,"
                 "\"schematic_revision_sha256\":\"abc\",\"dbu_per_um\":1000,"
                 "\"grid_step_dbu\":5,\"top_cell\":\"t\",\"cells\":[]}")
                 .ok);
    REQUIRE(!parse_layout_json(
                 "{\"schema\":\"kr.analog-ic-layout.v1\",\"pdk_id\":\"x\","
                 "\"name\":42,\"schematic_revision_sha256\":\"abc\",\"dbu_per_um\":1000,"
                 "\"grid_step_dbu\":5,\"top_cell\":\"t\",\"cells\":[]}")
                 .ok);
    REQUIRE(!parse_layout_json(
                 "{\"schema\":\"kr.analog-ic-layout.v1\",\"pdk_id\":\"x\","
                 "\"schematic_revision_sha256\":\"abc\",\"dbu_per_um\":1000,"
                 "\"grid_step_dbu\":5,\"top_cell\":\"t\",\"revision_history\":{},"
                 "\"cells\":[]}")
                 .ok);
    REQUIRE(!parse_layout_json(
                 "{\"schema\":\"kr.analog-ic-layout.v1\",\"pdk_id\":\"x\","
                 "\"schematic_revision_sha256\":\"abc\",\"dbu_per_um\":1000,"
                 "\"grid_step_dbu\":5,\"top_cell\":\"t\",\"cells\":{}}")
                 .ok);
    REQUIRE(!parse_layout_json(
                 "{\"schema\":\"kr.analog-ic-layout.v1\",\"pdk_id\":\"x\","
                 "\"schematic_revision_sha256\":\"abc\",\"dbu_per_um\":1000,"
                 "\"grid_step_dbu\":5,\"top_cell\":\"t\","
                 "\"cells\":[{\"name\":\"t\",\"devices\":[{\"instance_id\":\"M1\",\"role\":\"bad\","
                 "\"device_name\":\"nmos\",\"w_dbu\":100,\"l_dbu\":100,"
                 "\"transform\":{\"x_dbu\":0,\"y_dbu\":0,\"orientation\":\"R0\"},"
                 "\"local_bbox\":{\"x1\":0,\"y1\":0,\"x2\":10,\"y2\":10}}]}]}")
                 .ok);
    REQUIRE(!parse_layout_json(
                 "{\"schema\":\"kr.analog-ic-layout.v1\",\"pdk_id\":\"x\","
                 "\"schematic_revision_sha256\":\"abc\",\"dbu_per_um\":1000,"
                 "\"grid_step_dbu\":5,\"top_cell\":\"t\","
                 "\"cells\":[{\"name\":\"t\",\"devices\":[{\"instance_id\":\"M1\",\"role\":\"active\","
                 "\"device_name\":\"nmos\",\"w_dbu\":100,\"l_dbu\":100,"
                 "\"transform\":{\"x_dbu\":0,\"y_dbu\":0,\"orientation\":\"R45\"},"
                 "\"local_bbox\":{\"x1\":0,\"y1\":0,\"x2\":10,\"y2\":10}}]}]}")
                 .ok);
    REQUIRE(!parse_layout_json(
                 "{\"schema\":\"kr.analog-ic-layout.v1\",\"pdk_id\":\"x\","
                 "\"schematic_revision_sha256\":\"abc\",\"dbu_per_um\":1000,"
                 "\"grid_step_dbu\":5,\"top_cell\":\"t\","
                 "\"cells\":[{\"name\":\"t\",\"subcells\":[{\"instance_id\":\"X1\",\"cell_name\":\"c\","
                 "\"transform\":{\"x_dbu\":0,\"y_dbu\":0,\"orientation\":\"R0\"},"
                 "\"net_map\":{\"A\":123}}]}]}")
                 .ok);
    REQUIRE(!parse_layout_json(
                 "{\"schema\":\"kr.analog-ic-layout.v1\",\"pdk_id\":\"x\","
                 "\"schematic_revision_sha256\":\"abc\",\"dbu_per_um\":1000,"
                 "\"grid_step_dbu\":5,\"top_cell\":\"t\","
                 "\"cells\":[{\"name\":\"t\",\"well_ties\":[{\"id\":\"W1\",\"kind\":\"bad\","
                 "\"net\":\"VSS\",\"strap_layer\":{\"layer\":\"met1\",\"purpose\":\"drawing\"},"
                 "\"bbox\":{\"x1\":0,\"y1\":0,\"x2\":10,\"y2\":10}}]}]}")
                 .ok);
    REQUIRE(!parse_layout_json(
                 "{\"schema\":\"kr.analog-ic-layout.v1\",\"pdk_id\":\"x\","
                 "\"schematic_revision_sha256\":\"abc\",\"dbu_per_um\":1000,"
                 "\"grid_step_dbu\":5,\"top_cell\":\"t\","
                 "\"cells\":[{\"name\":\"t\",\"guard_rings\":[{\"id\":\"G1\",\"kind\":\"bad\","
                 "\"net\":\"VSS\",\"ring_layer\":{\"layer\":\"met1\",\"purpose\":\"drawing\"},"
                 "\"outer_bbox\":{\"x1\":0,\"y1\":0,\"x2\":10,\"y2\":10},\"ring_width_dbu\":10}]}]}")
                 .ok);
    REQUIRE(!parse_layout_json(
                 "{\"schema\":\"kr.analog-ic-layout.v1\",\"pdk_id\":\"x\","
                 "\"schematic_revision_sha256\":\"abc\",\"dbu_per_um\":1000,"
                 "\"grid_step_dbu\":5,\"top_cell\":\"t\","
                 "\"cells\":[{\"name\":\"t\",\"contacts_vias\":[{\"id\":\"C1\",\"kind\":\"bad\","
                 "\"top_layer\":{\"layer\":\"met1\",\"purpose\":\"drawing\"},"
                 "\"center\":{\"x\":0,\"y\":0},\"cut_width_dbu\":10,\"cut_height_dbu\":10}]}]}")
                 .ok);
    REQUIRE(!parse_layout_json(
                 "{\"schema\":\"kr.analog-ic-layout.v1\",\"pdk_id\":\"x\","
                 "\"schematic_revision_sha256\":\"abc\",\"dbu_per_um\":1000,"
                 "\"grid_step_dbu\":5,\"top_cell\":\"t\","
                 "\"cells\":[{\"name\":\"t\",\"matching_groups\":[{\"name\":\"MG\",\"pattern\":\"bad\","
                 "\"axis\":\"vertical\",\"axis_coord_dbu\":0}]}]}")
                 .ok);
    REQUIRE(!parse_layout_json(
                 "{\"schema\":\"kr.analog-ic-layout.v1\",\"pdk_id\":\"x\","
                 "\"schematic_revision_sha256\":\"abc\",\"dbu_per_um\":1000,"
                 "\"grid_step_dbu\":5,\"top_cell\":\"t\","
                 "\"cells\":[{\"name\":\"t\",\"matching_groups\":[{\"name\":\"MG\","
                 "\"pattern\":\"common_centroid_2d\",\"axis\":\"bad\",\"axis_coord_dbu\":0}]}]}")
                 .ok);
    REQUIRE(!parse_layout_json(
                 "{\"schema\":\"kr.analog-ic-layout.v1\",\"pdk_id\":\"x\","
                 "\"schematic_revision_sha256\":\"abc\",\"dbu_per_um\":1000,"
                 "\"grid_step_dbu\":5,\"top_cell\":\"t\","
                 "\"cells\":[{\"name\":\"t\",\"routes\":[{\"id\":\"R1\",\"net\":\"N\","
                 "\"layer_purpose\":{\"layer\":\"met1\",\"purpose\":\"drawing\"},"
                 "\"p1\":{\"x\":0,\"y\":0},\"p2\":{\"x\":10,\"y\":0},\"width_dbu\":10,"
                 "\"symmetric_mate\":\"notbool\"}]}]}")
                 .ok);
    REQUIRE(!parse_layout_json(
                 "{\"schema\":\"kr.analog-ic-layout.v1\",\"pdk_id\":\"x\","
                 "\"schematic_revision_sha256\":\"abc\",\"dbu_per_um\":1000,"
                 "\"grid_step_dbu\":5,\"top_cell\":\"t\","
                 "\"cells\":[{\"name\":\"t\",\"well_ties\":[{\"id\":\"W1\",\"kind\":\"substrate_psub\","
                 "\"net\":\"VSS\",\"strap_layer\":{\"layer\":\"met1\",\"purpose\":\"drawing\"},"
                 "\"bbox\":{\"x1\":0,\"y1\":0,\"x2\":10,\"y2\":10},\"contact_ids\":[123]}]}]}")
                 .ok);
    REQUIRE(!read_layout_file("/nonexistent/path/to/layout.json").ok);

    // All 12 finding code names
    const std::vector<FindingCode> all_codes = {
        FindingCode::SchemaInvalid,
        FindingCode::PdkUnavailable,
        FindingCode::SchematicRevisionDrift,
        FindingCode::UnmatchedInstance,
        FindingCode::OmittedContactVia,
        FindingCode::SymmetryViolation,
        FindingCode::CommonCentroidImbalance,
        FindingCode::OffGridShape,
        FindingCode::InvalidLayerPurpose,
        FindingCode::MissingWellTieOrGuardRing,
        FindingCode::HierarchyError,
        FindingCode::RoutingError,
    };
    for (FindingCode fc : all_codes) {
        REQUIRE(std::string(finding_code_name(fc)).starts_with("analog_layout."));
    }
}

TEST_CASE("Edge cases: PDK unavailable, ABA 2:1 mirror, comparator diffs, JSON escaping, and malformed CLI inputs",
          "[analog_ic_layout][item1076]") {
    const auto reg = make_synth180_registry();
    const auto schem = make_ota_schematic();

    // Unregistered PDK in both PnR and checker
    {
        kr::pdk::PdkRegistry empty_reg;
        const auto pnr_fail = place_and_route_analog_cell(schem, empty_reg);
        REQUIRE(!pnr_fail.ok);
        REQUIRE(pnr_fail.check.has_finding(FindingCode::PdkUnavailable));
        REQUIRE(pnr_fail.check.json().find("analog_layout.pdk_unavailable") != std::string::npos);

        AnalogIcLayout dummy;
        dummy.pdk_id = schem.pdk_id;
        dummy.top_cell = "t";
        const auto chk_fail = check_analog_ic_layout(dummy, schem, empty_reg);
        REQUIRE(!chk_fail.valid);
        REQUIRE(chk_fail.has_finding(FindingCode::PdkUnavailable));
    }

    // Invalid schematic rejected by PnR
    {
        auto bad_schem = schem;
        bad_schem.top_cell = "nonexistent_top";
        const auto pnr_bad = place_and_route_analog_cell(bad_schem, reg);
        REQUIRE(!pnr_bad.ok);
        REQUIRE(pnr_bad.check.has_finding(FindingCode::SchemaInvalid));
    }

    // 2:1 ABA current mirror ordering & no guard ring option
    {
        PlaceAndRouteOptions opts;
        opts.create_subcell_hierarchy = true;
        opts.add_guard_rings = false;
        MatchingConstraintSpec aba;
        aba.name = "mirror_aba";
        aba.pattern = MatchingPattern::CommonCentroid1D;
        aba.axis = SymmetryAxis::Vertical;
        aba.schematic_targets = {"/X_MIRROR/M_OUT", "/X_MIRROR/M_REF"};
        aba.add_guard_ring = false;
        opts.matching_constraints.push_back(std::move(aba));

        const auto pnr = place_and_route_analog_cell(schem, reg, opts);
        REQUIRE(pnr.ok);
        const auto* mir_cell = find_cell(const_cast<AnalogIcLayout&>(pnr.layout), "current_mirror_X_MIRROR");
        REQUIRE(mir_cell != nullptr);
        REQUIRE(mir_cell->matching_groups.front().array_pattern == "ABA");
    }

    // Additional checker edge cases: schema/grid/hierarchy/contact/well-tie/matching/routing
    const auto base = place_and_route_analog_cell(schem, reg, make_ota_pnr_options());
    REQUIRE(base.ok);

    {
        AnalogIcLayout bad = base.layout;
        bad.schema = "bad.schema";
        bad.dbu_per_um = 500;
        bad.grid_step_dbu = 3;
        LayoutCell empty_cell;
        empty_cell.name = "";
        bad.cells.push_back(empty_cell);
        bad.cells.push_back(bad.cells.front());  // duplicate cell name

        auto* diff_cell = find_cell(bad, "diff_pair_X_DIFF");
        REQUIRE(diff_cell != nullptr);
        // Duplicate device, subcell, contact IDs + degenerate rect + bad contact cut + empty well tie contacts
        diff_cell->devices.push_back(diff_cell->devices.front());
        diff_cell->devices.front().local_bbox = {100, 100, 50, 50};
        diff_cell->devices.front().schematic_uid_path.clear();
        diff_cell->devices.front().device_name = "wrong_dev";
        diff_cell->contacts_vias.push_back(diff_cell->contacts_vias.front());
        diff_cell->contacts_vias.front().cut_width_dbu = 0;
        diff_cell->well_ties.front().contact_ids.clear();
        diff_cell->guard_rings.front().contact_ids.clear();
        // Matching group with unknown instance, non-dummy in dummy_instances, 2D collapsed to 1 row
        auto& mg = diff_cell->matching_groups.front();
        mg.dummy_instances.push_back("M_INP_u0");
        mg.member_instances[mg.member_schematic_uids.front()].push_back("NO_SUCH_INST");
        for (auto& d : diff_cell->devices) {
            if (d.instance_id == "M_INP_u1" || d.instance_id == "M_INN_u1") {
                d.transform.y_dbu = diff_cell->devices[1].transform.y_dbu;
            }
        }
        // Empty route net & non-positive width
        RouteSegment bad_rt;
        bad_rt.id = "rt_bad_empty";
        bad_rt.net = "";
        bad_rt.layer_purpose = {"met1", "drawing"};
        bad_rt.p1 = {1000, 1000};
        bad_rt.p2 = {2000, 1000};
        bad_rt.width_dbu = 0;
        diff_cell->routes.push_back(bad_rt);
        // Unknown subcell
        PlacedSubcell bad_sc;
        bad_sc.instance_id = "X_MISSING";
        bad_sc.cell_name = "missing_cell_def";
        bad_sc.transform = {0, 0, Orientation::R0};
        diff_cell->subcells.push_back(bad_sc);
        diff_cell->subcells.push_back(bad_sc);  // duplicate subcell ID

        const auto chk = check_analog_ic_layout(bad, schem, reg);
        REQUIRE(!chk.valid);
        REQUIRE(chk.has_finding(FindingCode::SchemaInvalid));
        REQUIRE(chk.has_finding(FindingCode::HierarchyError));
        REQUIRE(chk.has_finding(FindingCode::OffGridShape));
        REQUIRE(chk.has_finding(FindingCode::OmittedContactVia));
        REQUIRE(chk.has_finding(FindingCode::UnmatchedInstance));
        REQUIRE(chk.has_finding(FindingCode::CommonCentroidImbalance));
        REQUIRE(chk.has_finding(FindingCode::RoutingError));
        const std::string j = chk.json();
        REQUIRE(j.find("analog_layout.hierarchy_error") != std::string::npos);
        REQUIRE(j.find("analog_layout.routing_error") != std::string::npos);
    }

    // Missing top cell early return
    {
        AnalogIcLayout no_top = base.layout;
        no_top.top_cell = "missing_top";
        const auto chk = check_analog_ic_layout(no_top, schem, reg);
        REQUIRE(!chk.valid);
        REQUIRE(chk.has_finding(FindingCode::HierarchyError));
    }

    // Comparator missing/extra items and metadata mismatches + JSON escaping of special characters
    {
        AnalogIcLayout rhs = base.layout;
        rhs.schema = "alt.v1";
        rhs.pdk_id = "alt_pdk";
        rhs.schematic_revision_sha256 = "0000";
        rhs.dbu_per_um = 2000;
        rhs.top_cell = "alt_top";
        rhs.name = "esc\"\\\b\f\n\r\t\x01";
        // Serialize special characters cleanly
        const std::string escaped = serialize_layout_json(rhs);
        REQUIRE(escaped.find("\\\"\\\\\\b\\f\\n\\r\\t\\u0001") != std::string::npos);

        rhs.cells.pop_back();  // remove top cell -> missing in rhs
        LayoutCell extra_cell;
        extra_cell.name = "extra_cell";
        rhs.cells.push_back(extra_cell);  // extra in rhs
        const auto cmp = compare_layouts(base.layout, rhs);
        REQUIRE(!cmp.equivalent);
        REQUIRE(cmp.differences.size() >= 7);
    }

    // check_layout_file on malformed layout JSON and missing schematic file
    {
        TempDir tmp("bad_cli_files");
        const fs::path bad_json = tmp.write("bad.json", "{broken");
        const auto c1 = check_layout_file(bad_json);
        REQUIRE(!c1.valid);
        REQUIRE(c1.has_finding(FindingCode::SchemaInvalid));

        AnalogIcLayout missing_schem = base.layout;
        missing_schem.pdk_manifest = fs::relative(synth180_manifest(), tmp.path).generic_string();
        missing_schem.schematic_path = "does_not_exist.json";
        const fs::path ms_file = tmp.path / "missing_schem.json";
        REQUIRE(write_layout_file(ms_file, missing_schem));
        const auto c2 = check_layout_file(ms_file);
        REQUIRE(!c2.valid);
        REQUIRE(c2.has_finding(FindingCode::SchemaInvalid));

        // CLI returns non-zero on invalid layout file
        std::ostringstream out;
        std::ostringstream err;
        const int rc = kr::run_cli({"--check-analog-layout", ms_file.string()}, out, err);
        REQUIRE(rc != 0);
        REQUIRE(out.str().find("\"valid\": false") != std::string::npos);
    }
}

