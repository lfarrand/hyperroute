// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "kr/cli.hpp"
#include "kr/footprint_gen.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/semantic_silkscreen.hpp"

namespace fs = std::filesystem;
using Catch::Approx;

namespace {

// Embed a generated standalone .kicad_mod footprint into a synthetic .kicad_pcb at (x_mm, y_mm).
std::string embed_footprint_in_pcb(const std::string& kicad_mod,
                                   const std::string& ref,
                                   double x_mm,
                                   double y_mm,
                                   int uuid_seed) {
    std::istringstream in(kicad_mod);
    std::ostringstream out;
    std::string line;
    bool first_line = true;
    char uid_buf[64];
    std::snprintf(uid_buf, sizeof(uid_buf), "11111111-2222-4333-8444-%012x", uuid_seed);
    while (std::getline(in, line)) {
        if (first_line) {
            first_line = false;
            out << "\t" << line << "\n";
            out << "\t\t(uuid \"" << uid_buf << "\")\n";
            out << "\t\t(at " << x_mm << " " << y_mm << ")\n";
            continue;
        }
        if (line.find("(version ") != std::string::npos ||
            line.find("(generator ") != std::string::npos ||
            line.find("(generator_version ") != std::string::npos ||
            line.find("(embedded_fonts ") != std::string::npos) {
            continue;
        }
        const std::size_t pos = line.find("\"REF**\"");
        if (pos != std::string::npos) {
            line.replace(pos, 7, "\"" + ref + "\"");
        }
        out << "\t" << line << "\n";
    }
    return out.str();
}

std::string build_synthetic_pcb(const std::vector<std::string>& embedded_fps) {
    std::ostringstream o;
    o << "(kicad_pcb\n";
    o << "\t(version 20260206)\n";
    o << "\t(generator \"hyperroute_test\")\n";
    o << "\t(generator_version \"10.0\")\n";
    o << "\t(general (thickness 1.6))\n";
    o << "\t(layers\n";
    o << "\t\t(0 \"F.Cu\" signal)\n";
    o << "\t\t(2 \"B.Cu\" signal)\n";
    o << "\t\t(1 \"F.Mask\" user)\n";
    o << "\t\t(3 \"B.Mask\" user)\n";
    o << "\t\t(5 \"F.SilkS\" user)\n";
    o << "\t\t(7 \"B.SilkS\" user)\n";
    o << "\t\t(13 \"F.Paste\" user)\n";
    o << "\t\t(15 \"B.Paste\" user)\n";
    o << "\t\t(25 \"Edge.Cuts\" user)\n";
    o << "\t\t(31 \"F.CrtYd\" user)\n";
    o << "\t\t(29 \"B.CrtYd\" user)\n";
    o << "\t\t(35 \"F.Fab\" user)\n";
    o << "\t\t(33 \"B.Fab\" user)\n";
    o << "\t)\n";
    o << "\t(setup (pad_to_mask_clearance 0))\n";
    o << "\t(net 0 \"\")\n";
    o << "\t(gr_rect (start 0 0) (end 260 160) (stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\") "
         "(uuid \"00000000-0000-4000-8000-000000000001\"))\n";
    for (const auto& fp : embedded_fps) o << fp;
    o << ")\n";
    return o.str();
}

}  // namespace

TEST_CASE("format_nm_as_mm formats exact 1 nm integers cleanly", "[footprint_gen]") {
    CHECK(kr::format_nm_as_mm(0) == "0");
    CHECK(kr::format_nm_as_mm(1000000) == "1");
    CHECK(kr::format_nm_as_mm(-1000000) == "-1");
    CHECK(kr::format_nm_as_mm(1250000) == "1.25");
    CHECK(kr::format_nm_as_mm(-50000) == "-0.05");
    CHECK(kr::format_nm_as_mm(1) == "0.000001");
    CHECK(kr::format_nm_as_mm(-123456) == "-0.123456");
}

TEST_CASE("enum parsers and preset listing cover all families and densities", "[footprint_gen]") {
    kr::IpcDensity dens = kr::IpcDensity::Nominal;
    CHECK(kr::parse_ipc_density("least", dens));
    CHECK(dens == kr::IpcDensity::Least);
    CHECK(std::string(kr::ipc_density_name(dens)) == "least");
    CHECK(std::string(kr::ipc_density_code(dens)) == "L");
    CHECK(kr::parse_ipc_density("C", dens));
    CHECK(dens == kr::IpcDensity::Least);
    CHECK(kr::parse_ipc_density("nominal", dens));
    CHECK(dens == kr::IpcDensity::Nominal);
    CHECK(kr::parse_ipc_density("B", dens));
    CHECK(dens == kr::IpcDensity::Nominal);
    CHECK(kr::parse_ipc_density("most", dens));
    CHECK(dens == kr::IpcDensity::Most);
    CHECK(kr::parse_ipc_density("A", dens));
    CHECK(dens == kr::IpcDensity::Most);
    CHECK_FALSE(kr::parse_ipc_density("invalid", dens));

    kr::PackageFamily fam = kr::PackageFamily::Chip;
    for (const char* name : {"chip", "sot", "soic", "tssop", "qfp", "lqfp", "qfn", "dfn",
                             "bga", "tht_radial", "radial", "tht_axial", "axial", "pin_header", "header"}) {
        CHECK(kr::parse_package_family(name, fam));
    }
    CHECK_FALSE(kr::parse_package_family("unknown_pkg", fam));

    kr::PolarityStyle pol = kr::PolarityStyle::None;
    CHECK(kr::parse_polarity_style("none", pol));
    CHECK(kr::parse_polarity_style("pin1", pol));
    CHECK(kr::parse_polarity_style("plus_minus", pol));
    CHECK(kr::parse_polarity_style("cathode_anode", pol));
    CHECK_FALSE(kr::parse_polarity_style("bogus", pol));

    const auto presets = kr::list_footprint_presets();
    CHECK(presets.size() >= 25);
    kr::FootprintSpec sp;
    CHECK_FALSE(kr::lookup_footprint_preset("NONEXISTENT-999", sp));
}

TEST_CASE("All package families match analytical IPC-7351 formulas within 1 um across all three densities",
          "[footprint_gen]") {
    const std::vector<std::string> chip_presets = {
        "0201", "0402", "0603", "0805", "1206", "1210", "1812", "2010", "2512"
    };
    const kr::IpcDensity densities[3] = {
        kr::IpcDensity::Least, kr::IpcDensity::Nominal, kr::IpcDensity::Most
    };

    // 1. Chip two-terminal analytical verification across 0201..2512.
    for (const auto& code : chip_presets) {
        std::int64_t prev_len = 0;
        std::int64_t prev_cy_w = 0;
        for (kr::IpcDensity d : densities) {
            kr::FootprintSpec sp;
            REQUIRE(kr::lookup_footprint_preset(code, sp, d));
            const kr::GeneratedFootprint fp = kr::generate_footprint(sp);
            REQUIRE(fp.pads.size() == 2);

            const bool small_chip = sp.body_x_nm.nominal_nm < 1600000;
            const std::int64_t jt = small_chip
                ? (d == kr::IpcDensity::Most ? 300000 : (d == kr::IpcDensity::Nominal ? 200000 : 100000))
                : (d == kr::IpcDensity::Most ? 550000 : (d == kr::IpcDensity::Nominal ? 350000 : 150000));
            const std::int64_t js = small_chip
                ? (d == kr::IpcDensity::Most ? 50000 : 0)
                : (d == kr::IpcDensity::Most ? 50000 : (d == kr::IpcDensity::Nominal ? 0 : -50000));
            const std::int64_t cy_ex = small_chip
                ? (d == kr::IpcDensity::Most ? 200000 : (d == kr::IpcDensity::Nominal ? 150000 : 100000))
                : (d == kr::IpcDensity::Most ? 500000 : (d == kr::IpcDensity::Nominal ? 250000 : 100000));

            const double cl = static_cast<double>(sp.lead_span_x_nm.range_nm());
            const double ct = static_cast<double>(sp.lead_length_nm.range_nm());
            const double cw = static_cast<double>(sp.lead_width_nm.range_nm());
            const double cs = std::sqrt(cl * cl + 2.0 * ct * ct);
            const double f = static_cast<double>(sp.fab_tol_nm);
            const double p = static_cast<double>(sp.place_tol_nm);
            const double s_max = static_cast<double>(sp.lead_span_x_nm.max_nm() - 2 * sp.lead_length_nm.min_nm());

            const double exp_z = static_cast<double>(sp.lead_span_x_nm.min_nm() + 2 * jt) + std::sqrt(cl * cl + f * f + p * p);
            const double exp_g = s_max - std::sqrt(cs * cs + f * f + p * p);
            const double exp_len = 0.5 * (exp_z - exp_g);
            const double exp_wid = static_cast<double>(sp.lead_width_nm.min_nm() + 2 * js) + std::sqrt(cw * cw + f * f + p * p);

            CHECK(std::abs(static_cast<double>(fp.metrics.pad_length_nm) - exp_len) <= 1000.0);
            CHECK(std::abs(static_cast<double>(fp.metrics.pad_width_nm) - exp_wid) <= 1000.0);
            CHECK(fp.metrics.courtyard_excess_nm == cy_ex);
            CHECK(fp.metrics.min_silk_to_mask_clearance_nm >= sp.silk_clearance_nm - 1000);
            CHECK(fp.metrics.min_mask_bridge_nm >= sp.min_mask_bridge_nm);

            const std::int64_t cy_w = fp.metrics.courtyard_max_x_nm - fp.metrics.courtyard_min_x_nm;
            CHECK(fp.metrics.pad_length_nm >= prev_len);
            CHECK(cy_w >= prev_cy_w);
            prev_len = fp.metrics.pad_length_nm;
            prev_cy_w = cy_w;
        }
    }

    // 2. QFN/DFN exposed thermal pad and segmented solder-paste ratio [50%, 75%].
    for (const char* preset : {"QFN-24", "QFN-32", "DFN-8"}) {
        for (kr::IpcDensity d : densities) {
            kr::FootprintSpec sp;
            REQUIRE(kr::lookup_footprint_preset(preset, sp, d));
            const kr::GeneratedFootprint fp = kr::generate_footprint(sp);
            CHECK(fp.metrics.has_thermal_pad);
            CHECK(fp.metrics.paste_grid_rows >= 2);
            CHECK(fp.metrics.paste_grid_cols >= 2);
            CHECK(fp.metrics.thermal_paste_ratio >= 0.50);
            CHECK(fp.metrics.thermal_paste_ratio <= 0.75);
            CHECK(fp.metrics.thermal_paste_ratio == Approx(sp.target_paste_ratio).margin(0.005));
            CHECK(fp.metrics.min_silk_to_mask_clearance_nm >= sp.silk_clearance_nm - 1000);
            CHECK(fp.metrics.min_mask_bridge_nm >= sp.min_mask_bridge_nm);
            CHECK(fp.metrics.has_pin1_or_polarity_marker);
        }
    }

    // 3. BGA NSMD analytical pad diameters and JEDEC ball labels (skipping I, O, Q, S, X, Z).
    for (kr::IpcDensity d : densities) {
        kr::FootprintSpec sp;
        REQUIRE(kr::lookup_footprint_preset("BGA-64", sp, d));
        const kr::GeneratedFootprint fp = kr::generate_footprint(sp);
        REQUIRE(fp.pads.size() == 64);
        CHECK(fp.pads.front().number == "A1");
        CHECK(fp.pads.back().number == "H8");
        const double ratio = (d == kr::IpcDensity::Most) ? 0.85 : (d == kr::IpcDensity::Nominal ? 0.80 : 0.75);
        const double exp_d = static_cast<double>(sp.ball_diameter_nm) * ratio;
        CHECK(std::abs(static_cast<double>(fp.metrics.pad_width_nm) - exp_d) <= 1000.0);
        CHECK(fp.metrics.solder_paste_margin_nm == 0);
        CHECK(fp.metrics.min_silk_to_mask_clearance_nm >= sp.silk_clearance_nm - 1000);
    }

    // 4. THT Radial, THT Axial, and Pin Headers analytical IPC-7251/7351 drill and pad diameters.
    for (const char* preset : {"THT-Radial-5mm", "THT-Axial-10mm", "THT-Axial-Diode-10mm",
                               "PinHeader-1x4", "PinHeader-2x5"}) {
        for (kr::IpcDensity d : densities) {
            kr::FootprintSpec sp;
            REQUIRE(kr::lookup_footprint_preset(preset, sp, d));
            const kr::GeneratedFootprint fp = kr::generate_footprint(sp);
            const std::int64_t h_ex = (d == kr::IpcDensity::Most) ? 250000
                                    : (d == kr::IpcDensity::Nominal ? 200000 : 150000);
            const std::int64_t a_min = (d == kr::IpcDensity::Most) ? 300000
                                     : (d == kr::IpcDensity::Nominal ? 250000 : 200000);
            const std::int64_t exp_drill = sp.lead_diameter_nm + h_ex;
            const std::int64_t exp_pad = exp_drill + 2 * a_min + 100000;
            CHECK(std::abs(fp.metrics.drill_diameter_nm - exp_drill) <= 1000);
            CHECK(std::abs(fp.metrics.pad_width_nm - exp_pad) <= 1000);
            CHECK(fp.metrics.min_silk_to_mask_clearance_nm >= sp.silk_clearance_nm - 1000);
        }
    }

    // 5. SOT, SOIC, TSSOP, QFP coverage across all three densities.
    for (const char* preset : {"SOT-23", "SOT-23-5", "SOT-23-6", "SOT-223",
                               "SOIC-8", "SOIC-14", "SOIC-16",
                               "TSSOP-8", "TSSOP-14", "TSSOP-16", "TSSOP-20",
                               "LQFP-32", "LQFP-48"}) {
        for (kr::IpcDensity d : densities) {
            kr::FootprintSpec sp;
            REQUIRE(kr::lookup_footprint_preset(preset, sp, d));
            const kr::GeneratedFootprint fp = kr::generate_footprint(sp);
            CHECK(fp.metrics.min_silk_to_mask_clearance_nm >= sp.silk_clearance_nm - 1000);
            CHECK(fp.metrics.min_mask_bridge_nm >= sp.min_mask_bridge_nm);
            CHECK(fp.metrics.has_pin1_or_polarity_marker);

            // Byte-identical output across repeated runs.
            const kr::GeneratedFootprint fp2 = kr::generate_footprint(sp);
            CHECK(fp.kicad_mod == fp2.kicad_mod);
            CHECK(kr::footprint_metrics_json(fp) == kr::footprint_metrics_json(fp2));
        }
    }
}

TEST_CASE("All generated footprint families pass Item 197 semantic silkscreen polarity audit with zero findings",
          "[footprint_gen]") {
    struct Entry {
        const char* preset;
        const char* ref;
    };
    const Entry entries[] = {
        {"0603", "R1"},
        {"SOT-23", "Q1"},
        {"SOT-223", "U1"},
        {"SOIC-8", "U2"},
        {"TSSOP-16", "U3"},
        {"LQFP-32", "U4"},
        {"QFN-24", "U5"},
        {"DFN-8", "U6"},
        {"BGA-64", "U7"},
        {"THT-Radial-5mm", "C1"},
        {"THT-Axial-10mm", "R2"},
        {"THT-Axial-Diode-10mm", "D1"},
        {"PinHeader-1x4", "J1"},
        {"PinHeader-2x5", "J2"},
    };

    const kr::IpcDensity densities[3] = {
        kr::IpcDensity::Least, kr::IpcDensity::Nominal, kr::IpcDensity::Most
    };

    for (kr::IpcDensity d : densities) {
        std::vector<std::string> embedded;
        int idx = 0;
        for (const auto& e : entries) {
            kr::FootprintSpec sp;
            REQUIRE(kr::lookup_footprint_preset(e.preset, sp, d));
            const kr::GeneratedFootprint fp = kr::generate_footprint(sp);
            const double x_mm = 20.0 + static_cast<double>(idx % 5) * 45.0;
            const double y_mm = 25.0 + static_cast<double>(idx / 5) * 45.0;
            embedded.push_back(embed_footprint_in_pcb(fp.kicad_mod, e.ref, x_mm, y_mm, 100 + idx));
            ++idx;
        }
        const std::string pcb_text = build_synthetic_pcb(embedded);
        const kr::KiCadPcb pcb = kr::read_kicad_pcb(pcb_text);
        const kr::SemanticSilkscreenReport rep = kr::audit_semantic_silkscreen(pcb);
        CHECK(rep.polarized_components_checked >= 10);
        CHECK(rep.connectors_checked == 2);
        CHECK(rep.counts.total() == 0);
        CHECK(rep.findings.empty());
        CHECK(rep.passed());
    }
}

TEST_CASE("JSON footprint specification parser accepts custom parameters and rejects invalid inputs",
          "[footprint_gen]") {
    kr::FootprintSpec sp;
    std::string err;

    // Valid custom QFN with 0.55 paste ratio and 0.05 mm courtyard grid rounding.
    const std::string valid_json = R"({
        "schema_version": 1,
        "preset": "QFN-24",
        "density": "most",
        "name": "Custom_QFN24_M",
        "target_paste_ratio": 0.55,
        "courtyard_grid_mm": 0.05
    })";
    REQUIRE(kr::parse_footprint_spec_json(valid_json, sp, err));
    const kr::GeneratedFootprint fp = kr::generate_footprint(sp);
    CHECK(fp.name == "Custom_QFN24_M");
    CHECK(fp.metrics.thermal_paste_ratio == Approx(0.55).margin(0.01));
    CHECK((fp.metrics.courtyard_max_x_nm % 50000) == 0);

    // Valid custom polarized chip diode from raw parameters (no preset).
    const std::string diode_json = R"({
        "schema_version": 1,
        "family": "chip",
        "density": "nominal",
        "polarity": "cathode_anode",
        "body_x_mm": 2.0,
        "body_x_tol_mm": 0.1,
        "body_y_mm": 1.25,
        "body_y_tol_mm": 0.1,
        "lead_length_mm": 0.4,
        "lead_length_tol_mm": 0.1
    })";
    REQUIRE(kr::parse_footprint_spec_json(diode_json, sp, err));
    const kr::GeneratedFootprint dfp = kr::generate_footprint(sp);
    REQUIRE(dfp.pads.size() == 2);
    CHECK(dfp.pads[0].number == "K");
    CHECK(dfp.pads[1].number == "A");
    CHECK(dfp.metrics.has_pin1_or_polarity_marker);

    // Large BGA (>20 rows) verifies two-letter JEDEC row labels (AA..AB) and auto-naming.
    const std::string big_bga_json = R"({
        "schema_version": 1,
        "family": "bga",
        "density": "nominal",
        "pins_x": 22,
        "pins_y": 22,
        "pitch_mm": 0.8,
        "ball_diameter_mm": 0.45,
        "body_x_mm": 19.0,
        "body_y_mm": 19.0
    })";
    REQUIRE(kr::parse_footprint_spec_json(big_bga_json, sp, err));
    const kr::GeneratedFootprint bga_big = kr::generate_footprint(sp);
    REQUIRE(bga_big.pads.size() == 484);
    CHECK(bga_big.pads.front().number == "A1");
    CHECK(bga_big.pads.back().number == "AB22");
    CHECK(bga_big.name.find("BGA-484_") == 0);

    // Auto-naming without explicit name across remaining families.
    for (const char* preset : {"SOT-23", "SOIC-8", "TSSOP-16", "LQFP-32", "QFN-24", "DFN-8",
                               "THT-Radial-5mm", "THT-Axial-10mm", "PinHeader-2x5"}) {
        REQUIRE(kr::lookup_footprint_preset(preset, sp, kr::IpcDensity::Nominal));
        sp.name.clear();
        const kr::GeneratedFootprint auto_fp = kr::generate_footprint(sp);
        CHECK(!auto_fp.name.empty());
    }

    // Rejection cases.
    CHECK_FALSE(kr::parse_footprint_spec_json("[]", sp, err));
    CHECK_FALSE(kr::parse_footprint_spec_json(R"({"unknown_key": 1})", sp, err));
    CHECK_FALSE(kr::parse_footprint_spec_json(R"({"schema_version": 2})", sp, err));
    CHECK_FALSE(kr::parse_footprint_spec_json(R"({"density": "ultra"})", sp, err));
    CHECK_FALSE(kr::parse_footprint_spec_json(R"({"preset": "NO_SUCH_PRESET"})", sp, err));
    CHECK_FALSE(kr::parse_footprint_spec_json(R"({"family": "bad_family"})", sp, err));
    CHECK_FALSE(kr::parse_footprint_spec_json(R"({"polarity": "sideways"})", sp, err));
    CHECK_FALSE(kr::parse_footprint_spec_json(
        R"({"preset": "QFN-24", "target_paste_ratio": 0.90})", sp, err));
    CHECK_FALSE(kr::parse_footprint_spec_json(
        R"({"family": "bga", "pins_x": 1, "pins_y": 1, "pitch_mm": 0.8, "ball_diameter_mm": 0.4})", sp, err));
    CHECK_FALSE(kr::parse_footprint_spec_json(
        R"({"family": "soic", "pin_count": 7, "pitch_mm": 1.27})", sp, err));
}

TEST_CASE("CLI --gen-footprint and --ipc-density generate deterministic files and reject bad arguments",
          "[footprint_gen]") {
    const fs::path tmp_dir = fs::temp_directory_path() / "kr_test_footprint_gen_cli";
    std::error_code ec;
    fs::remove_all(tmp_dir, ec);
    fs::create_directories(tmp_dir, ec);

    const fs::path mod1 = tmp_dir / "qfn24_1.kicad_mod";
    const fs::path mod2 = tmp_dir / "qfn24_2.kicad_mod";
    const fs::path rep1 = tmp_dir / "qfn24.json";
    const fs::path spec_path = tmp_dir / "spec.json";

    {
        std::ostringstream out, err;
        const int rc = kr::run_cli(
            {"--gen-footprint", "QFN-24", "--ipc-density", "nominal",
             "--output", mod1.string(), "--report", rep1.string()},
            out, err);
        CHECK(rc == 0);
        CHECK(err.str().empty());
        CHECK(fs::exists(mod1));
        CHECK(fs::exists(rep1));
    }
    {
        std::ostringstream out, err;
        const int rc = kr::run_cli(
            {"--gen-footprint", "QFN-24", "--ipc-density", "nominal",
             "--output", mod2.string()},
            out, err);
        CHECK(rc == 0);
        CHECK(out.str().find("\"thermal_paste_ratio\"") != std::string::npos);
    }

    std::string text1, text2;
    {
        std::ifstream f1(mod1, std::ios::binary);
        text1.assign((std::istreambuf_iterator<char>(f1)), std::istreambuf_iterator<char>());
        f1.close();
        std::ifstream f2(mod2, std::ios::binary);
        text2.assign((std::istreambuf_iterator<char>(f2)), std::istreambuf_iterator<char>());
        f2.close();
    }
    CHECK(!text1.empty());
    CHECK(text1 == text2);

    // JSON spec file input with --ipc-density override.
    {
        std::ofstream sf(spec_path, std::ios::binary);
        sf << R"({"schema_version":1,"preset":"BGA-64","density":"least"})";
        sf.close();
    }
    {
        const fs::path bga_mod = tmp_dir / "bga64.kicad_mod";
        std::ostringstream out, err;
        const int rc = kr::run_cli(
            {"--gen-footprint", spec_path.string(), "--ipc-density", "most",
             "--output", bga_mod.string()},
            out, err);
        CHECK(rc == 0);
        CHECK(out.str().find("\"density\": \"most\"") != std::string::npos);
    }

    // Nested output directory creation and error handling paths.
    {
        const fs::path nested_mod = tmp_dir / "nested_dir" / "soic8.kicad_mod";
        std::ostringstream out, err;
        CHECK(kr::run_cli({"--gen-footprint", "SOIC-8", "--output", nested_mod.string()}, out, err) == 0);
        CHECK(fs::exists(nested_mod));
    }
    {
        std::ostringstream out, err;
        CHECK(kr::run_cli({"--gen-footprint"}, out, err) == 64);
    }
    {
        std::ostringstream out, err;
        CHECK(kr::run_cli({"--ipc-density"}, out, err) == 64);
    }
    {
        std::ostringstream out, err;
        CHECK(kr::run_cli({"--ipc-density", "most"}, out, err) == 64);
    }
    {
        std::ostringstream out, err;
        CHECK(kr::run_cli({"--gen-footprint", "QFN-24"}, out, err) == 64);
    }
    {
        std::ostringstream out, err;
        CHECK(kr::run_cli({"--gen-footprint", "QFN-24", "--audit-board",
                           "--output", mod1.string()}, out, err) == 64);
    }
    {
        std::ostringstream out, err;
        CHECK(kr::run_cli({"--gen-footprint", "QFN-24", "--ipc-density", "bad",
                           "--output", mod1.string()}, out, err) == 64);
    }
    {
        std::ostringstream out, err;
        CHECK(kr::run_cli({"--gen-footprint", "NO_SUCH_PRESET",
                           "--output", mod1.string()}, out, err) == 64);
    }
    {
        std::ostringstream out, err;
        CHECK(kr::run_cli({"--gen-footprint", spec_path.string(),
                           "--output", spec_path.string()}, out, err) == 64);
    }
    {
        std::ostringstream out, err;
        CHECK(kr::run_cli({"--gen-footprint", spec_path.string(),
                           "--output", mod1.string(), "--report", mod1.string()}, out, err) == 64);
    }
    {
        std::ostringstream out, err;
        CHECK(kr::run_cli({"--gen-footprint", spec_path.string(),
                           "--output", mod1.string(), "--report", spec_path.string()}, out, err) == 64);
    }
    {
        const fs::path bad_spec = tmp_dir / "bad_spec.json";
        {
            std::ofstream bf(bad_spec, std::ios::binary);
            bf << R"({"unknown_key": true})";
            bf.close();
        }
        std::ostringstream out, err;
        CHECK(kr::run_cli({"--gen-footprint", bad_spec.string(),
                           "--output", mod1.string()}, out, err) == 64);
    }

    fs::remove_all(tmp_dir, ec);
}
