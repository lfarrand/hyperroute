// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/cli.hpp"
#include "kr/input_sha256.hpp"
#include "kr/pdk_registry.hpp"

#include <atomic>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace {

namespace fs = std::filesystem;
using namespace kr::pdk;

struct TempDir {
    fs::path path;
    explicit TempDir(const std::string& tag) {
        static std::atomic<int> counter{0};
        path = fs::temp_directory_path() /
               ("kr_pdk_test_" + tag + "_" + std::to_string(counter.fetch_add(1)));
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

std::string read_text(const fs::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

std::string replace_all(std::string s, const std::string& from, const std::string& to) {
    std::size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
    return s;
}

fs::path fixture_dir() {
    return fs::path(KR_SOURCE_DIR) / "tests" / "fixtures" / "pdk_synth180";
}

fs::path copy_fixture_to(const TempDir& dst) {
    fs::copy(fixture_dir(), dst.path, fs::copy_options::recursive | fs::copy_options::overwrite_existing);
    return dst.path / "pdk_manifest.json";
}

}  // namespace

TEST_CASE("PDK registry loads valid redistributable synthetic test kit offline", "[pdk]") {
    const fs::path manifest = fixture_dir() / "pdk_manifest.json";

    ValidationOptions opts;
    opts.expected_foundry = "SynthFoundry";
    opts.expected_process = "OPEN180";
    opts.expected_revision = "1.0.0";
    opts.expected_metal_stack = "1P5M";
    opts.expected_length_unit = "um";
    opts.expected_dbu_per_um = 1000;
    opts.active_tools = {
        {"hyperroute", "0.1.0"},
        {"ngspice", "43.0.0"},
        {"klayout", "0.29.5"},
        {"netgen", "1.5.24"},
        {"magic", "8.3.450"},
    };
    opts.require_active_tools_for_stages = true;

    const auto res = validate_pdk_manifest(manifest, opts);
    REQUIRE(res.schema_ok);
    REQUIRE(res.grid_ok);
    REQUIRE(res.valid);
    REQUIRE(res.export_allowed);
    REQUIRE_FALSE(res.redacted);
    REQUIRE(res.findings.empty());
    REQUIRE(res.unavailable_stages.empty());
    REQUIRE(res.asset_results.size() == 11);
    for (const auto& ar : res.asset_results) {
        CHECK(ar.status == AssetCheckStatus::Verified);
        CHECK(ar.actual_sha256 == ar.expected_sha256);
    }

    CHECK(res.stage_available(DesignStage::Schematic));
    CHECK(res.stage_available(DesignStage::Simulation));
    CHECK(res.stage_available(DesignStage::Layout));
    CHECK(res.stage_available(DesignStage::Drc));
    CHECK(res.stage_available(DesignStage::Lvs));
    CHECK(res.stage_available(DesignStage::Pex));
    CHECK(res.stage_available(DesignStage::Tapeout));
    CHECK(res.manifest_sha256.size() == 64);
    CHECK(res.kit_fingerprint_sha256.size() == 64);

    // Determinism check: identical JSON and fingerprints across runs
    const auto res2 = validate_pdk_manifest(manifest, opts);
    CHECK(res.json() == res2.json());
    CHECK(res.kit_fingerprint_sha256 == res2.kit_fingerprint_sha256);
    CHECK(res.json().find("\"schema\":\"kr.pdk-validation.v1\"") != std::string::npos);
    CHECK(res.json().find("\"foundry\":\"SynthFoundry\"") != std::string::npos);

    // Registry operations: register, find by id and identity tuple, duplicate guard, unregister
    PdkRegistry reg;
    const auto reg_res = reg.register_pdk(manifest, opts);
    REQUIRE(reg_res.valid);
    REQUIRE(reg.size() == 1);
    CHECK(reg.find("synthfoundry-open180-1.0.0-1p5m").has_value());
    CHECK(reg.find("SynthFoundry", "OPEN180", "1.0.0", "1P5M").has_value());
    CHECK_FALSE(reg.find("Other", "OPEN180", "1.0.0", "1P5M").has_value());
    CHECK(reg.list().size() == 1);
    CHECK(reg.report_json().find("\"schema\":\"kr.pdk-registry.v1\"") != std::string::npos);

    // Duplicate ID rejected
    const auto dup = reg.register_pdk(manifest, opts);
    CHECK_FALSE(dup.valid);
    CHECK(dup.has_finding(FindingCode::DuplicateIdentifier));
    CHECK(reg.size() == 1);

    // Duplicate identity tuple with different pdk_id rejected
    TempDir alt("dup_identity");
    const fs::path alt_manifest = copy_fixture_to(alt);
    alt.write("pdk_manifest.json",
              replace_all(read_text(alt_manifest), "synthfoundry-open180-1.0.0-1p5m",
                          "synthfoundry-open180-alias"));
    const auto dup2 = reg.register_pdk(alt_manifest, opts);
    CHECK_FALSE(dup2.valid);
    CHECK(dup2.has_finding(FindingCode::DuplicateIdentifier));
    CHECK(reg.size() == 1);

    CHECK(reg.unregister_pdk("synthfoundry-open180-1.0.0-1p5m"));
    CHECK_FALSE(reg.unregister_pdk("synthfoundry-open180-1.0.0-1p5m"));
    CHECK(reg.size() == 0);
}

TEST_CASE("PDK validator detects missing files and reports exact unavailable stages", "[pdk]") {
    TempDir tmp("missing_drc");
    const fs::path manifest = copy_fixture_to(tmp);
    fs::remove(tmp.path / "decks/synth180_1p5m.drc");

    const auto res = validate_pdk_manifest(manifest);
    REQUIRE(res.schema_ok);
    REQUIRE_FALSE(res.valid);
    REQUIRE_FALSE(res.export_allowed);
    CHECK(res.has_finding(FindingCode::MissingAsset));

    // Only DRC and Tapeout should become unavailable
    CHECK(res.stage_available(DesignStage::Schematic));
    CHECK(res.stage_available(DesignStage::Simulation));
    CHECK(res.stage_available(DesignStage::Layout));
    CHECK_FALSE(res.stage_available(DesignStage::Drc));
    CHECK(res.stage_available(DesignStage::Lvs));
    CHECK(res.stage_available(DesignStage::Pex));
    CHECK_FALSE(res.stage_available(DesignStage::Tapeout));
    REQUIRE(res.unavailable_stages.size() == 2);
    CHECK(res.unavailable_stages[0] == DesignStage::Drc);
    CHECK(res.unavailable_stages[1] == DesignStage::Tapeout);
}

TEST_CASE("PDK validator detects modified-file SHA-256 and byte-size mismatches", "[pdk]") {
    SECTION("Single-byte content modification triggers SHA-256 mismatch") {
        TempDir tmp("sha_mismatch");
        const fs::path manifest = copy_fixture_to(tmp);
        std::string spice = read_text(tmp.path / "models/tt.spice");
        const auto pos = spice.find("vto=0.45");
        REQUIRE(pos != std::string::npos);
        spice[pos + 7] = '6';  // Same length, different byte -> vto=0.46
        tmp.write("models/tt.spice", spice);

        const auto res = validate_pdk_manifest(manifest);
        REQUIRE_FALSE(res.valid);
        CHECK(res.has_finding(FindingCode::ChecksumMismatch));
        // Other corners (ss, ff) remain valid, so simulation still has 2 valid corners,
        // while the kit itself fails integrity validation.
        bool saw_mismatch = false;
        for (const auto& ar : res.asset_results) {
            if (ar.asset_id == "models_tt") {
                saw_mismatch = (ar.status == AssetCheckStatus::ChecksumMismatch);
            }
        }
        CHECK(saw_mismatch);
    }

    SECTION("Modifying all model cards disables simulation and tapeout stages") {
        TempDir tmp("all_models_bad");
        const fs::path manifest = copy_fixture_to(tmp);
        tmp.write("models/tt.spice", "* tampered tt\n");
        tmp.write("models/ss.spice", "* tampered ss\n");
        tmp.write("models/ff.spice", "* tampered ff\n");

        const auto res = validate_pdk_manifest(manifest);
        REQUIRE_FALSE(res.valid);
        CHECK(res.has_finding(FindingCode::ChecksumMismatch));
        CHECK(res.stage_available(DesignStage::Schematic));
        CHECK_FALSE(res.stage_available(DesignStage::Simulation));
        CHECK(res.stage_available(DesignStage::Layout));
        CHECK(res.stage_available(DesignStage::Drc));
        CHECK(res.stage_available(DesignStage::Lvs));
        CHECK(res.stage_available(DesignStage::Pex));
        CHECK_FALSE(res.stage_available(DesignStage::Tapeout));
    }

    SECTION("Expected byte count mismatch detected even with valid hash") {
        TempDir tmp("size_mismatch");
        const fs::path manifest = copy_fixture_to(tmp);
        const std::string text = read_text(manifest);
        tmp.write("pdk_manifest.json", replace_all(text, "\"bytes\": 389", "\"bytes\": 999"));

        const auto res = validate_pdk_manifest(manifest);
        REQUIRE_FALSE(res.valid);
        CHECK(res.has_finding(FindingCode::FileSizeMismatch));
    }
}

TEST_CASE("PDK validator detects incompatible units and manufacturing grid", "[pdk]") {
    SECTION("Incompatible imperial/PCB unit rejected") {
        TempDir tmp("bad_unit");
        const fs::path manifest = copy_fixture_to(tmp);
        tmp.write("pdk_manifest.json",
                  replace_all(read_text(manifest), "\"length_unit\": \"um\"", "\"length_unit\": \"mil\""));

        const auto res = validate_pdk_manifest(manifest);
        REQUIRE_FALSE(res.valid);
        REQUIRE_FALSE(res.grid_ok);
        CHECK(res.has_finding(FindingCode::IncompatibleUnits));
        CHECK(res.stage_available(DesignStage::Schematic));
        CHECK(res.stage_available(DesignStage::Simulation));
        CHECK_FALSE(res.stage_available(DesignStage::Layout));
        CHECK_FALSE(res.stage_available(DesignStage::Drc));
        CHECK_FALSE(res.stage_available(DesignStage::Lvs));
        CHECK_FALSE(res.stage_available(DesignStage::Pex));
        CHECK_FALSE(res.stage_available(DesignStage::Tapeout));
    }

    SECTION("Fractional DBU manufacturing grid rejected") {
        TempDir tmp("bad_dbu_grid");
        const fs::path manifest = copy_fixture_to(tmp);
        // 0.005 um * 100 dbu_per_um = 0.5 DBU -> not an integer multiple!
        tmp.write("pdk_manifest.json",
                  replace_all(read_text(manifest), "\"dbu_per_um\": 1000", "\"dbu_per_um\": 100"));

        const auto res = validate_pdk_manifest(manifest);
        REQUIRE_FALSE(res.valid);
        REQUIRE_FALSE(res.grid_ok);
        CHECK(res.has_finding(FindingCode::IncompatibleGrid));
        CHECK_FALSE(res.stage_available(DesignStage::Layout));
    }

    SECTION("Valid nm and dbu units are accepted") {
        TempDir tmp_nm("unit_nm");
        const fs::path m_nm = copy_fixture_to(tmp_nm);
        std::string txt = read_text(m_nm);
        txt = replace_all(txt, "\"length_unit\": \"um\"", "\"length_unit\": \"nm\"");
        txt = replace_all(txt, "\"manufacturing_grid\": 0.005", "\"manufacturing_grid\": 5");
        txt = replace_all(txt, "\"unit\": \"um\"", "\"unit\": \"nm\"");
        tmp_nm.write("pdk_manifest.json", txt);
        const auto res_nm = validate_pdk_manifest(m_nm);
        CHECK(res_nm.valid);
        CHECK(res_nm.grid_ok);

        TempDir tmp_dbu("unit_dbu");
        const fs::path m_dbu = copy_fixture_to(tmp_dbu);
        std::string txt2 = read_text(m_dbu);
        txt2 = replace_all(txt2, "\"length_unit\": \"um\"", "\"length_unit\": \"dbu\"");
        txt2 = replace_all(txt2, "\"manufacturing_grid\": 0.005", "\"manufacturing_grid\": 5");
        txt2 = replace_all(txt2, "\"unit\": \"um\"", "\"unit\": \"dbu\"");
        tmp_dbu.write("pdk_manifest.json", txt2);
        const auto res_dbu = validate_pdk_manifest(m_dbu);
        CHECK(res_dbu.valid);
        CHECK(res_dbu.grid_ok);
    }

    SECTION("Off-grid PCell snap, layer rule, and rule deck unit mismatch detected") {
        TempDir tmp("offgrid_rules");
        const fs::path manifest = copy_fixture_to(tmp);
        std::string txt = read_text(manifest);
        txt = replace_all(txt, "\"grid_snap_nm\": 5", "\"grid_snap_nm\": 7");
        txt = replace_all(txt, "\"min_width_nm\": 180", "\"min_width_nm\": 183");
        txt = replace_all(txt, "\"min_spacing_nm\": 220", "\"min_spacing_nm\": 221");
        txt = replace_all(txt, "\"tool\": \"klayout\",\n      \"unit\": \"um\"",
                          "\"tool\": \"klayout\",\n      \"unit\": \"nm\"");
        tmp.write("pdk_manifest.json", txt);

        const auto res = validate_pdk_manifest(manifest);
        REQUIRE_FALSE(res.valid);
        CHECK(res.has_finding(FindingCode::IncompatibleGrid));
        CHECK(res.has_finding(FindingCode::IncompatibleUnits));
        CHECK_FALSE(res.stage_available(DesignStage::Layout));
        CHECK_FALSE(res.stage_available(DesignStage::Drc));
    }

    SECTION("Caller expected unit and DBU mismatches detected") {
        ValidationOptions opts;
        opts.expected_length_unit = "nm";
        opts.expected_dbu_per_um = 2000;
        const auto res = validate_pdk_manifest(fixture_dir() / "pdk_manifest.json", opts);
        REQUIRE_FALSE(res.valid);
        CHECK(res.has_finding(FindingCode::IncompatibleUnits));
        CHECK(res.has_finding(FindingCode::IncompatibleGrid));
    }
}

TEST_CASE("PDK validator detects mismatched revisions, identity and metal stack", "[pdk]") {
    SECTION("Expected foundry/process/revision/metal_stack mismatches block all stages") {
        ValidationOptions opts;
        opts.expected_foundry = "OtherFoundry";
        opts.expected_process = "OPEN90";
        opts.expected_revision = "2.0.0";
        opts.expected_metal_stack = "1P6M";

        const auto res = validate_pdk_manifest(fixture_dir() / "pdk_manifest.json", opts);
        REQUIRE_FALSE(res.valid);
        CHECK(res.has_finding(FindingCode::IdentityMismatch));
        CHECK(res.has_finding(FindingCode::RevisionMismatch));
        CHECK(res.has_finding(FindingCode::MetalStackMismatch));
        CHECK(res.unavailable_stages.size() == 7);
    }

    SECTION("Internal asset, device library, rule deck and layer stack mismatches") {
        TempDir tmp("rev_stack_mismatch");
        const fs::path manifest = copy_fixture_to(tmp);
        std::string txt = read_text(manifest);
        // Rule deck revision and metal stack mismatch
        txt = replace_all(txt,
                          "\"name\": \"synth180_drc_1p5m\",\n      \"kind\": \"drc\",\n"
                          "      \"asset_id\": \"drc_deck_1p5m\",\n      \"revision\": \"1.0.0\",\n"
                          "      \"metal_stack\": \"1P5M\"",
                          "\"name\": \"synth180_drc_1p5m\",\n      \"kind\": \"drc\",\n"
                          "      \"asset_id\": \"drc_deck_1p5m\",\n      \"revision\": \"0.9.0\",\n"
                          "      \"metal_stack\": \"1P4M\"");
        // Layer metal_level 6 exceeds 1P5M
        txt = replace_all(txt, "\"metal_level\": 5", "\"metal_level\": 6");
        tmp.write("pdk_manifest.json", txt);

        const auto res = validate_pdk_manifest(manifest);
        REQUIRE_FALSE(res.valid);
        CHECK(res.has_finding(FindingCode::RevisionMismatch));
        CHECK(res.has_finding(FindingCode::MetalStackMismatch));
        CHECK_FALSE(res.stage_available(DesignStage::Layout));
        CHECK_FALSE(res.stage_available(DesignStage::Drc));
        CHECK_FALSE(res.stage_available(DesignStage::Tapeout));
    }
}

TEST_CASE("PDK validator rejects unauthorised tools and unsupported tool versions", "[pdk]") {
    SECTION("Semantic version comparison covers standard, prerelease, build, and invalid strings") {
        CHECK(compare_tool_versions("0.1.0", "0.1.0") == 0);
        CHECK(compare_tool_versions("0.1", "0.1.0") == 0);
        CHECK(compare_tool_versions("0.1.0", "0.2.0") == -1);
        CHECK(compare_tool_versions("1.10.0", "1.2.0") == 1);
        CHECK(compare_tool_versions("1.0.0-rc1", "1.0.0") == -1);
        CHECK(compare_tool_versions("1.0.0", "1.0.0-rc1") == 1);
        CHECK(compare_tool_versions("1.0.0-alpha", "1.0.0-beta") == -1);
        CHECK(compare_tool_versions("1.0.0+build1", "1.0.0+build2") == 0);
        CHECK_FALSE(compare_tool_versions("", "1.0.0").has_value());
        CHECK_FALSE(compare_tool_versions("abc", "1.0.0").has_value());
        CHECK_FALSE(compare_tool_versions("1..0", "1.0.0").has_value());
        CHECK_FALSE(compare_tool_versions("1.0.0+", "1.0.0").has_value());
        CHECK_FALSE(compare_tool_versions("1.0.0-", "1.0.0").has_value());
    }

    SECTION("Unknown active tool is rejected as unauthorized") {
        ValidationOptions opts;
        opts.active_tools = {{"hyperroute", "0.1.0"}, {"unapproved_sim", "3.0.0"}};
        const auto res = validate_pdk_manifest(fixture_dir() / "pdk_manifest.json", opts);
        REQUIRE_FALSE(res.valid);
        CHECK(res.has_finding(FindingCode::UnauthorizedTool));
        CHECK_FALSE(res.stage_available(DesignStage::Tapeout));
    }

    SECTION("Out-of-range active tool version disables affected stages") {
        ValidationOptions opts;
        opts.active_tools = {
            {"hyperroute", "0.1.0"},
            {"ngspice", "39.0.0"},   // below min_version 40.0.0
            {"klayout", "0.99.0"},   // above max_version 0.35.9
            {"netgen", "1.5.24"},
        };
        const auto res = validate_pdk_manifest(fixture_dir() / "pdk_manifest.json", opts);
        REQUIRE_FALSE(res.valid);
        CHECK(res.has_finding(FindingCode::UnsupportedToolVersion));
        CHECK(res.stage_available(DesignStage::Schematic));
        CHECK_FALSE(res.stage_available(DesignStage::Simulation));
        CHECK_FALSE(res.stage_available(DesignStage::Layout));
        CHECK_FALSE(res.stage_available(DesignStage::Drc));
        CHECK(res.stage_available(DesignStage::Lvs));
        CHECK_FALSE(res.stage_available(DesignStage::Tapeout));
    }

    SECTION("Explicitly unauthorized tool in manifest and require_active_tools_for_stages") {
        TempDir tmp("unauth_tool");
        const fs::path manifest = copy_fixture_to(tmp);
        std::string txt = read_text(manifest);
        txt = replace_all(txt,
                          "\"tool\": \"netgen\",\n      \"min_version\": \"1.5.0\",\n"
                          "      \"max_version\": \"1.9.9\",\n      \"stages\": [\"lvs\"],\n"
                          "      \"authorized\": true",
                          "\"tool\": \"netgen\",\n      \"min_version\": \"1.5.0\",\n"
                          "      \"max_version\": \"1.9.9\",\n      \"stages\": [\"lvs\"],\n"
                          "      \"authorized\": false");
        tmp.write("pdk_manifest.json", txt);

        ValidationOptions opts;
        opts.active_tools = {{"hyperroute", "0.1.0"}, {"ngspice", "43.0.0"}, {"netgen", "1.5.10"}};
        opts.require_active_tools_for_stages = true;

        const auto res = validate_pdk_manifest(manifest, opts);
        REQUIRE_FALSE(res.valid);
        CHECK(res.has_finding(FindingCode::UnauthorizedTool));
        CHECK(res.stage_available(DesignStage::Schematic));
        CHECK(res.stage_available(DesignStage::Simulation));
        CHECK_FALSE(res.stage_available(DesignStage::Drc));
        CHECK_FALSE(res.stage_available(DesignStage::Lvs));
        CHECK_FALSE(res.stage_available(DesignStage::Pex));
        CHECK_FALSE(res.stage_available(DesignStage::Tapeout));
    }
}

TEST_CASE("PDK validator enforces strict confidentiality redaction and never copies restricted data", "[pdk]") {
    TempDir tmp("restricted_nda");
    const std::string secret_dev = "{\"devices\":[\"CANARY_FINFET_SECRET\"]}\n";
    const std::string secret_sym = "SYMBOL CANARY_SYM_SECRET PINS D G S B\n";
    const std::string secret_model = "* CANARY_BSIM_PROPRIETARY_BODY_PARAM=987.654\n.model CANARY_FINFET_SECRET nmos\n";
    const std::string secret_drc = "# CANARY_NDA_DRC_RULE_VALUE=0.014\n";

    tmp.write("vault/CANARY_SECRET_DEVICES.json", secret_dev);
    tmp.write("vault/CANARY_SECRET_SYM.sym", secret_sym);
    tmp.write("vault/CANARY_SECRET_BSIM.spice", secret_model);
    tmp.write("vault/CANARY_SECRET_RULES.drc", secret_drc);

    std::ostringstream man;
    man << "{\n"
        << "  \"schema\": \"kr.pdk.v1\",\n"
        << "  \"pdk_id\": \"CANARY_SECRET_PDK_ID\",\n"
        << "  \"foundry\": \"CANARY_FOUNDRY_CORP\",\n"
        << "  \"process\": \"CANARY_PROCESS_2NM\",\n"
        << "  \"revision\": \"CANARY_REV_99\",\n"
        << "  \"metal_stack\": \"1P5M\",\n"
        << "  \"permitted_use\": \"nda_restricted\",\n"
        << "  \"confidentiality\": \"restricted_foundry\",\n"
        << "  \"local_only\": true,\n"
        << "  \"license_id\": \"CANARY_NDA_LIC_777\",\n"
        << "  \"notice\": \"CANARY_NDA_NOTICE_NEVER_LEAK\",\n"
        << "  \"restricted_metadata\": {\n"
        << "    \"CANARY_META_KEY\": \"CANARY_CUSTOMER_SECRET_42\"\n"
        << "  },\n"
        << "  \"grid\": {\"length_unit\": \"nm\", \"manufacturing_grid\": 1, \"dbu_per_um\": 1000},\n"
        << "  \"assets\": [\n"
        << "    {\"id\": \"CANARY_ASSET_DEV\", \"kind\": \"device_library\", \"path\": \"vault/CANARY_SECRET_DEVICES.json\", \"sha256\": \""
        << kr::input_sha256(secret_dev) << "\", \"confidentiality\": \"restricted_foundry\"},\n"
        << "    {\"id\": \"CANARY_ASSET_SYM\", \"kind\": \"symbol_library\", \"path\": \"vault/CANARY_SECRET_SYM.sym\", \"sha256\": \""
        << kr::input_sha256(secret_sym) << "\", \"confidentiality\": \"restricted_foundry\"},\n"
        << "    {\"id\": \"CANARY_ASSET_MOD\", \"kind\": \"model_card\", \"path\": \"vault/CANARY_SECRET_BSIM.spice\", \"sha256\": \""
        << kr::input_sha256(secret_model) << "\", \"confidentiality\": \"restricted_foundry\"},\n"
        << "    {\"id\": \"CANARY_ASSET_DRC\", \"kind\": \"drc_deck\", \"path\": \"vault/CANARY_SECRET_RULES.drc\", \"sha256\": \""
        << kr::input_sha256(secret_drc) << "\", \"confidentiality\": \"restricted_foundry\"}\n"
        << "  ],\n"
        << "  \"device_libraries\": [{\"name\": \"CANARY_DEVLIB\", \"asset_id\": \"CANARY_ASSET_DEV\", \"devices\": [\"CANARY_FINFET_SECRET\"]}],\n"
        << "  \"symbols\": [{\"device\": \"CANARY_FINFET_SECRET\", \"symbol_name\": \"CANARY_SYM_SECRET\", \"asset_id\": \"CANARY_ASSET_SYM\", \"pins\": [\"D\", \"G\", \"S\", \"B\"]}],\n"
        << "  \"model_corners\": [{\"name\": \"CANARY_CORNER_TT\", \"section\": \"CANARY_SEC_TT\", \"asset_id\": \"CANARY_ASSET_MOD\", \"simulator\": \"ngspice\"}],\n"
        << "  \"layer_purposes\": [{\"name\": \"CANARY_MET1\", \"purpose\": \"drawing\", \"gds_layer\": 10, \"gds_datatype\": 0, \"metal_level\": 1}],\n"
        << "  \"rule_decks\": [{\"name\": \"CANARY_DRC_DECK\", \"kind\": \"drc\", \"asset_id\": \"CANARY_ASSET_DRC\", \"tool\": \"klayout\"}],\n"
        << "  \"supported_tools\": [\n"
        << "    {\"tool\": \"ngspice\", \"min_version\": \"40.0.0\", \"stages\": [\"simulation\"], \"authorized\": true},\n"
        << "    {\"tool\": \"klayout\", \"min_version\": \"0.28.0\", \"stages\": [\"drc\"], \"authorized\": true}\n"
        << "  ]\n"
        << "}\n";
    const fs::path manifest = tmp.write("pdk_manifest.json", man.str());

    PdkRegistry reg;
    const auto res = reg.register_pdk(manifest);
    REQUIRE(res.schema_ok);
    REQUIRE(res.valid);
    REQUIRE(res.redacted);
    REQUIRE_FALSE(res.export_allowed);
    CHECK(res.stage_available(DesignStage::Schematic));
    CHECK(res.stage_available(DesignStage::Simulation));
    CHECK(res.stage_available(DesignStage::Drc));
    // Partial kit: no pcells, no lvs deck, no pex deck, no layer_map asset -> exact unavailable stages
    CHECK_FALSE(res.stage_available(DesignStage::Layout));
    CHECK_FALSE(res.stage_available(DesignStage::Lvs));
    CHECK_FALSE(res.stage_available(DesignStage::Pex));
    CHECK_FALSE(res.stage_available(DesignStage::Tapeout));

    // Zero restricted strings may appear anywhere in validation report or registry report
    const std::string report_json = res.json();
    const std::string registry_json = reg.report_json();
    CHECK(report_json.find("CANARY_") == std::string::npos);
    CHECK(report_json.find("vault/") == std::string::npos);
    CHECK(report_json.find("987.654") == std::string::npos);
    CHECK(report_json.find("[REDACTED]") != std::string::npos);
    CHECK(report_json.find("[REDACTED:asset-0000]") != std::string::npos);
    CHECK(registry_json.find("CANARY_") == std::string::npos);
    CHECK(registry_json.find("vault/") == std::string::npos);

    // Tamper with a restricted asset and ensure even error findings leak ZERO restricted strings
    tmp.write("vault/CANARY_SECRET_BSIM.spice", "CANARY_TAMPERED_SECRET_CONTENT\n");
    const auto tampered = validate_pdk_manifest(manifest);
    REQUIRE_FALSE(tampered.valid);
    CHECK(tampered.has_finding(FindingCode::ChecksumMismatch));
    CHECK(tampered.json().find("CANARY_") == std::string::npos);
    CHECK(tampered.json().find("vault/") == std::string::npos);

    // Restore file and attempt distribution export -> MUST be refused with ZERO files copied
    tmp.write("vault/CANARY_SECRET_BSIM.spice", secret_model);
    TempDir out_parent("export_refused");
    const fs::path export_dest = out_parent.path / "dist_should_not_exist";
    const auto exp = export_pdk_distribution(manifest, export_dest);
    CHECK_FALSE(exp.exported);
    CHECK(exp.refusal_code == "pdk.export_refused_restricted");
    CHECK_FALSE(fs::exists(export_dest));
    CHECK(exp.json().find("CANARY_") == std::string::npos);
    CHECK(exp.json().find("vault/") == std::string::npos);
}

TEST_CASE("PDK distribution export omits confidential optional assets from mixed public kits", "[pdk]") {
    TempDir src("mixed_public");
    const fs::path manifest = copy_fixture_to(src);
    const std::string priv_body = "CANARY_MIXED_SECRET_BODY=3.14159\n";
    src.write("private/CANARY_MIXED_NOTE.txt", priv_body);

    std::string txt = read_text(manifest);
    const std::string extra_asset =
        "    {\n"
        "      \"id\": \"CANARY_MIXED_ASSET\",\n"
        "      \"kind\": \"documentation\",\n"
        "      \"path\": \"private/CANARY_MIXED_NOTE.txt\",\n"
        "      \"sha256\": \"" + kr::input_sha256(priv_body) + "\",\n"
        "      \"confidentiality\": \"confidential\",\n"
        "      \"required\": false\n"
        "    },\n";
    txt = replace_all(txt, "\"assets\": [\n", "\"assets\": [\n" + extra_asset);
    txt = replace_all(txt, "\"local_only\": true,",
                      "\"local_only\": true,\n  \"restricted_metadata\": {\"k\": \"CANARY_MIXED_META\"},");
    src.write("pdk_manifest.json", txt);

    const auto val = validate_pdk_manifest(manifest);
    REQUIRE(val.valid);
    REQUIRE(val.redacted);
    REQUIRE(val.export_allowed);
    CHECK(val.json().find("CANARY_MIXED_") == std::string::npos);
    CHECK(val.json().find("private/") == std::string::npos);

    TempDir dst("mixed_dist");
    const fs::path dist_dir = dst.path / "exported_pdk";
    const auto exp = export_pdk_distribution(manifest, dist_dir);
    REQUIRE(exp.exported);
    CHECK(exp.omitted_restricted_assets == 1);
    CHECK(exp.copied_relative_paths.size() == 11);
    CHECK_FALSE(fs::exists(dist_dir / "private/CANARY_MIXED_NOTE.txt"));
    CHECK(read_text(dist_dir / "pdk_manifest.json").find("CANARY_MIXED_") == std::string::npos);
    CHECK(exp.json().find("CANARY_MIXED_") == std::string::npos);

    // Exported distribution itself validates cleanly offline with zero redaction needed
    const auto reval = validate_pdk_manifest(dist_dir / "pdk_manifest.json");
    REQUIRE(reval.valid);
    CHECK_FALSE(reval.redacted);
    CHECK(reval.unavailable_stages.empty());

    // Self-destination export refused
    const auto bad_dst = export_pdk_distribution(manifest, src.path / "subdir");
    CHECK_FALSE(bad_dst.exported);
    CHECK(bad_dst.refusal_code == "pdk.export_refused_destination");
}

TEST_CASE("PDK validator enforces local-only containment and rejects remote/traversal paths", "[pdk]") {
    SECTION("Remote URI, absolute path, and parent traversal rejected") {
        TempDir tmp("bad_paths");
        const fs::path manifest = copy_fixture_to(tmp);
        std::string txt = read_text(manifest);
        txt = replace_all(txt, "\"path\": \"README.txt\"",
                          "\"path\": \"https://foundry.example/README.txt\"");
        txt = replace_all(txt, "\"path\": \"decks/synth180_1p5m.pex\"",
                          "\"path\": \"../outside/escape.pex\"");
        tmp.write("pdk_manifest.json", txt);

        const auto res = validate_pdk_manifest(manifest);
        REQUIRE_FALSE(res.valid);
        CHECK(res.has_finding(FindingCode::RemotePathRejected));
        CHECK(res.has_finding(FindingCode::PathTraversalRejected));
    }

    SECTION("Restricted kit with local_only=false raises PolicyRestriction") {
        TempDir tmp("policy_local");
        const fs::path manifest = copy_fixture_to(tmp);
        std::string txt = read_text(manifest);
        txt = replace_all(txt, "\"permitted_use\": \"redistributable\"",
                          "\"permitted_use\": \"tapeout_licensed\"");
        txt = replace_all(txt, "\"local_only\": true", "\"local_only\": false");
        tmp.write("pdk_manifest.json", txt);

        const auto res = validate_pdk_manifest(manifest);
        REQUIRE_FALSE(res.valid);
        CHECK(res.has_finding(FindingCode::PolicyRestriction));
    }

    SECTION("Symlink asset rejected by default local-only policy") {
        TempDir tmp("symlink_reject");
        TempDir outside("symlink_target");
        const fs::path manifest = copy_fixture_to(tmp);
        const fs::path target = outside.write("ext.txt", read_text(tmp.path / "README.txt"));
        fs::remove(tmp.path / "README.txt");
        std::error_code ec;
        fs::create_symlink(target, tmp.path / "README.txt", ec);
        if (!ec) {
            const auto res = validate_pdk_manifest(manifest);
            REQUIRE_FALSE(res.valid);
            CHECK(res.has_finding(FindingCode::PathTraversalRejected));
        }
    }
}

TEST_CASE("PDK validator handles schema errors, broken references, and CLI hook", "[pdk]") {
    SECTION("Missing manifest, malformed JSON, unknown key, and wrong schema") {
        const auto missing = validate_pdk_manifest("/nonexistent/kr_pdk_missing_manifest.json");
        CHECK_FALSE(missing.valid);
        CHECK_FALSE(missing.schema_ok);
        CHECK(missing.has_finding(FindingCode::SchemaInvalid));
        CHECK(missing.unavailable_stages.size() == 7);

        TempDir tmp("schema_err");
        const fs::path bad_json = tmp.write("bad.json", "{not valid json");
        CHECK_FALSE(validate_pdk_manifest(bad_json).schema_ok);

        const fs::path bad_schema = tmp.write("wrong_schema.json", "{\"schema\":\"kr.pdk.v99\"}");
        CHECK_FALSE(validate_pdk_manifest(bad_schema).schema_ok);

        const fs::path unknown_key = tmp.write("unk.json", "{\"schema\":\"kr.pdk.v1\",\"rogue\":1}");
        CHECK_FALSE(validate_pdk_manifest(unknown_key).schema_ok);
    }

    SECTION("Broken asset references, wrong asset kind, and duplicate GDS pairs") {
        TempDir tmp("broken_refs");
        const fs::path manifest = copy_fixture_to(tmp);
        std::string txt = read_text(manifest);
        txt = replace_all(txt, "\"asset_id\": \"sym_core\"", "\"asset_id\": \"nonexistent_sym\"");
        txt = replace_all(txt, "\"asset_id\": \"pcell_mos\"", "\"asset_id\": \"doc_readme\"");
        txt = replace_all(txt, "\"gds_layer\": 30", "\"gds_layer\": 20");
        tmp.write("pdk_manifest.json", txt);

        const auto res = validate_pdk_manifest(manifest);
        REQUIRE_FALSE(res.valid);
        CHECK(res.has_finding(FindingCode::BrokenAssetReference));
        CHECK(res.has_finding(FindingCode::DuplicateIdentifier));
        CHECK_FALSE(res.stage_available(DesignStage::Schematic));
        CHECK_FALSE(res.stage_available(DesignStage::Layout));
    }

    SECTION("CLI --validate-pdk runs offline and returns expected exit codes") {
        std::ostringstream out, err;
        const int rc_ok = kr::run_cli(
            {"--validate-pdk", (fixture_dir() / "pdk_manifest.json").string()}, out, err);
        CHECK(rc_ok == kr::kExitOk);
        CHECK(out.str().find("\"valid\":true") != std::string::npos);

        std::ostringstream out2, err2;
        const int rc_bad = kr::run_cli({"--validate-pdk", "/nonexistent/pdk.json"}, out2, err2);
        CHECK(rc_bad == kr::kExitDrcFailed);
        CHECK(out2.str().find("\"valid\":false") != std::string::npos);

        std::ostringstream out3, err3;
        const int rc_usage = kr::run_cli({"--validate-pdk"}, out3, err3);
        CHECK(rc_usage == kr::kExitUsage);
    }

    SECTION("Enum label and parse round-trips cover all values") {
        CHECK(parse_permitted_use(permitted_use_label(PermittedUse::Redistributable)) == PermittedUse::Redistributable);
        CHECK(parse_permitted_use(permitted_use_label(PermittedUse::InternalEvaluation)) == PermittedUse::InternalEvaluation);
        CHECK(parse_permitted_use(permitted_use_label(PermittedUse::NdaRestricted)) == PermittedUse::NdaRestricted);
        CHECK(parse_permitted_use(permitted_use_label(PermittedUse::TapeoutLicensed)) == PermittedUse::TapeoutLicensed);
        CHECK_FALSE(parse_permitted_use("unknown").has_value());

        CHECK(parse_confidentiality(confidentiality_label(ConfidentialityLevel::Public)) == ConfidentialityLevel::Public);
        CHECK(parse_confidentiality(confidentiality_label(ConfidentialityLevel::Confidential)) == ConfidentialityLevel::Confidential);
        CHECK(parse_confidentiality(confidentiality_label(ConfidentialityLevel::RestrictedFoundry)) == ConfidentialityLevel::RestrictedFoundry);
        CHECK_FALSE(parse_confidentiality("unknown").has_value());

        for (AssetKind k : {AssetKind::DeviceLibrary, AssetKind::SymbolLibrary, AssetKind::PcellScript,
                            AssetKind::ModelCard, AssetKind::LayerMap, AssetKind::TechFile,
                            AssetKind::DrcDeck, AssetKind::LvsDeck, AssetKind::PexDeck,
                            AssetKind::TapeoutTemplate, AssetKind::Documentation}) {
            CHECK(parse_asset_kind(asset_kind_label(k)) == k);
        }
        CHECK_FALSE(parse_asset_kind("unknown").has_value());

        for (RuleDeckKind k : {RuleDeckKind::Drc, RuleDeckKind::Lvs, RuleDeckKind::Pex,
                               RuleDeckKind::Antenna, RuleDeckKind::Density}) {
            CHECK(parse_rule_deck_kind(rule_deck_kind_label(k)) == k);
        }
        CHECK_FALSE(parse_rule_deck_kind("unknown").has_value());

        for (DesignStage s : {DesignStage::Schematic, DesignStage::Simulation, DesignStage::Layout,
                              DesignStage::Drc, DesignStage::Lvs, DesignStage::Pex, DesignStage::Tapeout}) {
            CHECK(parse_design_stage(design_stage_label(s)) == s);
        }
        CHECK_FALSE(parse_design_stage("unknown").has_value());

        for (AssetCheckStatus st : {AssetCheckStatus::Verified, AssetCheckStatus::Missing,
                                    AssetCheckStatus::ChecksumMismatch, AssetCheckStatus::FileSizeMismatch,
                                    AssetCheckStatus::InvalidPath, AssetCheckStatus::SchemaInvalid,
                                    AssetCheckStatus::ReadError}) {
            CHECK(std::string(asset_status_label(st)).size() > 0);
        }
        CHECK(std::string(finding_severity_label(FindingSeverity::Error)) == "error");
        CHECK(std::string(finding_severity_label(FindingSeverity::Warning)) == "warning");
        for (FindingCode fc : {FindingCode::SchemaInvalid, FindingCode::RemotePathRejected,
                               FindingCode::PathTraversalRejected, FindingCode::MissingAsset,
                               FindingCode::ChecksumMismatch, FindingCode::FileSizeMismatch,
                               FindingCode::BrokenAssetReference, FindingCode::IncompatibleUnits,
                               FindingCode::IncompatibleGrid, FindingCode::RevisionMismatch,
                               FindingCode::MetalStackMismatch, FindingCode::IdentityMismatch,
                               FindingCode::UnauthorizedTool, FindingCode::UnsupportedToolVersion,
                               FindingCode::DuplicateIdentifier, FindingCode::PolicyRestriction}) {
            CHECK(std::string(finding_code_label(fc)).starts_with("pdk."));
        }
    }
}

TEST_CASE("PDK validator covers tool allowlists, stage-tool mismatches, internal errors, and JSON escaping", "[pdk]") {
    SECTION("Tool allowed_versions list, export serialization, and invalid tool constraints") {
        TempDir tmp("tool_allowlist");
        const fs::path manifest = copy_fixture_to(tmp);
        std::string txt = read_text(manifest);
        txt = replace_all(txt,
                          "\"tool\": \"ngspice\",\n      \"min_version\": \"40.0.0\",\n"
                          "      \"max_version\": \"49.9.9\",",
                          "\"tool\": \"ngspice\",\n      \"min_version\": \"40.0.0\",\n"
                          "      \"max_version\": \"49.9.9\",\n      \"allowed_versions\": [\"42.0.0\", \"43.0.0\"],");
        txt = replace_all(txt,
                          "\"notice\": \"100% synthetic clean-room redistributable test PDK for HyperRoute Item 1073.\"",
                          "\"notice\": \"Escapes: \\\"quote\\\" \\\\slash \\b\\f\\n\\r\\t \\u0007\"");
        tmp.write("pdk_manifest.json", txt);

        ValidationOptions ok_opts;
        ok_opts.active_tools = {{"ngspice", "43.0.0"}};
        const auto ok_res = validate_pdk_manifest(manifest, ok_opts);
        REQUIRE(ok_res.valid);
        CHECK(ok_res.json().find("\\u0007") != std::string::npos);

        // Export preserves allowed_versions
        TempDir dst("allowlist_dist");
        const auto exp = export_pdk_distribution(manifest, dst.path / "dist", ok_opts);
        REQUIRE(exp.exported);
        CHECK(read_text(dst.path / "dist/pdk_manifest.json").find("allowed_versions") != std::string::npos);

        // Version inside [min, max] but absent from allowed_versions rejected
        ValidationOptions bad_opts;
        bad_opts.active_tools = {{"ngspice", "41.0.0"}};
        const auto bad_res = validate_pdk_manifest(manifest, bad_opts);
        REQUIRE_FALSE(bad_res.valid);
        CHECK(bad_res.has_finding(FindingCode::UnsupportedToolVersion));
        CHECK(bad_res.json().find("pdk.unsupported_tool_version") != std::string::npos);

        // Invalid & duplicate tool constraints in manifest
        std::string bad_tc = txt;
        bad_tc = replace_all(bad_tc,
                             "\"min_version\": \"0.28.0\",\n      \"max_version\": \"0.35.9\",",
                             "\"min_version\": \"0.40.0\",\n      \"max_version\": \"0.35.9\",");
        bad_tc = replace_all(bad_tc,
                             "\"min_version\": \"8.3.0\",",
                             "\"min_version\": \"badver\",");
        bad_tc = replace_all(bad_tc,
                             "\"allowed_versions\": [\"42.0.0\", \"43.0.0\"]",
                             "\"allowed_versions\": [\"notsemver\"]");
        bad_tc = replace_all(bad_tc,
                             "\"tool\": \"netgen\",",
                             "\"tool\": \"hyperroute\",");
        tmp.write("pdk_manifest.json", bad_tc);
        const auto bad_tc_res = validate_pdk_manifest(manifest);
        REQUIRE_FALSE(bad_tc_res.valid);
        CHECK(bad_tc_res.has_finding(FindingCode::DuplicateIdentifier));
        CHECK(bad_tc_res.has_finding(FindingCode::SchemaInvalid));
        CHECK(bad_tc_res.has_finding(FindingCode::UnauthorizedTool));
        CHECK(bad_tc_res.json().find("pdk.unauthorized_tool") != std::string::npos);
    }

    SECTION("Asset anomalies, device-library mismatches, unknown devices, empty pins, and stage-wrong tools") {
        TempDir tmp("asset_anomalies");
        const fs::path manifest = copy_fixture_to(tmp);
        fs::create_directories(tmp.path / "tech/a_dir");
        std::string txt = read_text(manifest);
        // Duplicate asset id + bad sha256 + asset rev/stack mismatch + directory as asset + Windows drive + colon scheme
        const std::string bad_assets =
            "    {\"id\": \"doc_readme\", \"kind\": \"documentation\", \"path\": \"README.txt\", \"sha256\": \"0000000000000000000000000000000000000000000000000000000000000000\"},\n"
            "    {\"id\": \"bad_sha\", \"kind\": \"tech_file\", \"path\": \"README.txt\", \"sha256\": \"NOT_A_VALID_SHA256\", \"revision\": \"9.9.9\", \"metal_stack\": \"1P9M\"},\n"
            "    {\"id\": \"dir_asset\", \"kind\": \"tapeout_template\", \"path\": \"tech/a_dir\", \"sha256\": \"0000000000000000000000000000000000000000000000000000000000000000\"},\n"
            "    {\"id\": \"win_path\", \"kind\": \"documentation\", \"path\": \"C:/secret/file.txt\", \"sha256\": \"0000000000000000000000000000000000000000000000000000000000000000\"},\n"
            "    {\"id\": \"colon_uri\", \"kind\": \"documentation\", \"path\": \"http:remote.txt\", \"sha256\": \"0000000000000000000000000000000000000000000000000000000000000000\"},\n";
        txt = replace_all(txt, "\"assets\": [\n", "\"assets\": [\n" + bad_assets);
        // Device library revision mismatch
        txt = replace_all(txt,
                          "\"name\": \"synth180_core\",\n      \"asset_id\": \"dev_lib_core\",\n      \"revision\": \"1.0.0\"",
                          "\"name\": \"synth180_core\",\n      \"asset_id\": \"dev_lib_core\",\n      \"revision\": \"0.5.0\"");
        // Model corner referencing tool authorized for lvs (wrong stage for simulation)
        txt = replace_all(txt, "\"simulator\": \"ngspice\"", "\"simulator\": \"netgen\"");
        tmp.write("pdk_manifest.json", txt);

        const auto res = validate_pdk_manifest(manifest);
        REQUIRE_FALSE(res.valid);
        CHECK(res.has_finding(FindingCode::DuplicateIdentifier));
        CHECK(res.has_finding(FindingCode::SchemaInvalid));
        CHECK(res.has_finding(FindingCode::RevisionMismatch));
        CHECK(res.has_finding(FindingCode::MetalStackMismatch));
        CHECK(res.has_finding(FindingCode::PathTraversalRejected));
        CHECK(res.has_finding(FindingCode::RemotePathRejected));
        CHECK(res.has_finding(FindingCode::MissingAsset));
        CHECK(res.has_finding(FindingCode::UnauthorizedTool));
        CHECK_FALSE(res.stage_available(DesignStage::Schematic));
        CHECK_FALSE(res.stage_available(DesignStage::Simulation));
        CHECK_FALSE(res.stage_available(DesignStage::Tapeout));
        CHECK(res.json().find("pdk.metal_stack_mismatch") != std::string::npos);

        // Export refused on invalid kit and invalid schema
        TempDir exp_dir("exp_invalid");
        const auto exp_inv = export_pdk_distribution(manifest, exp_dir.path / "out");
        CHECK_FALSE(exp_inv.exported);
        CHECK(exp_inv.refusal_code == "pdk.export_refused_invalid");
        const auto exp_bad_schema = export_pdk_distribution(exp_dir.path / "missing.json", exp_dir.path / "out2");
        CHECK_FALSE(exp_bad_schema.exported);
        CHECK(exp_bad_schema.refusal_code == "pdk.export_refused_invalid");
    }

    SECTION("Unknown device in symbol/pcell, empty pins, and non-positive grid values") {
        TempDir tmp("unknown_dev_grid");
        const fs::path manifest = copy_fixture_to(tmp);
        std::string txt = read_text(manifest);
        txt = replace_all(txt, "\"device\": \"nmos_1v8\",\n      \"symbol_name\": \"synth180_nmos_1v8\",\n      \"asset_id\": \"sym_core\",\n      \"pins\": [\"D\", \"G\", \"S\", \"B\"]",
                          "\"device\": \"ghost_dev\",\n      \"symbol_name\": \"synth180_nmos_1v8\",\n      \"asset_id\": \"sym_core\",\n      \"pins\": []");
        txt = replace_all(txt, "\"name\": \"pcell_nmos_1v8\",\n      \"device\": \"nmos_1v8\"",
                          "\"name\": \"pcell_nmos_1v8\",\n      \"device\": \"ghost_pcell_dev\"");
        txt = replace_all(txt, "\"manufacturing_grid\": 0.005", "\"manufacturing_grid\": -1");
        txt = replace_all(txt, "\"dbu_per_um\": 1000", "\"dbu_per_um\": 0");
        tmp.write("pdk_manifest.json", txt);

        const auto res = validate_pdk_manifest(manifest);
        REQUIRE_FALSE(res.valid);
        CHECK(res.has_finding(FindingCode::BrokenAssetReference));
        CHECK(res.has_finding(FindingCode::SchemaInvalid));
        CHECK(res.has_finding(FindingCode::IncompatibleGrid));
    }

    SECTION("Strict JSON schema type validation rejects malformed field types") {
        TempDir tmp("schema_types");
        const auto check_bad = [&](const std::string& name, const std::string& body) {
            const fs::path p = tmp.write(name, body);
            const auto r = validate_pdk_manifest(p);
            CHECK_FALSE(r.schema_ok);
            CHECK_FALSE(r.valid);
        };
        const std::string hdr =
            "\"schema\":\"kr.pdk.v1\",\"pdk_id\":\"id\",\"foundry\":\"F\",\"process\":\"P\","
            "\"revision\":\"1.0\",\"metal_stack\":\"1P5M\",\"permitted_use\":\"redistributable\","
            "\"confidentiality\":\"public\"";
        check_bad("s1.json", "[]");
        check_bad("s2.json", "{" + hdr + ",\"restricted_metadata\":[]}");
        check_bad("s3.json", "{" + hdr + ",\"restricted_metadata\":{\"k\":123}}");
        check_bad("s4.json", "{" + hdr + "}");  // missing grid
        check_bad("s5.json", "{" + hdr + ",\"grid\":{\"length_unit\":\"um\",\"manufacturing_grid\":\"x\",\"dbu_per_um\":1000}}");
        check_bad("s6.json", "{" + hdr + ",\"grid\":{\"length_unit\":\"um\",\"manufacturing_grid\":0.005,\"dbu_per_um\":1.5}}");
        check_bad("s7.json", "{" + hdr + ",\"grid\":{\"length_unit\":\"um\",\"manufacturing_grid\":0.005,\"dbu_per_um\":1000}}");  // missing assets
        check_bad("s8.json", "{" + hdr + ",\"grid\":{\"length_unit\":\"um\",\"manufacturing_grid\":0.005,\"dbu_per_um\":1000},\"assets\":[{\"id\":\"a\",\"kind\":\"documentation\",\"path\":\"x\",\"sha256\":\"y\",\"bytes\":-1}]}");
        check_bad("s9.json", "{" + hdr + ",\"grid\":{\"length_unit\":\"um\",\"manufacturing_grid\":0.005,\"dbu_per_um\":1000},\"assets\":[],\"layer_purposes\":[{\"name\":\"m1\",\"purpose\":\"drawing\",\"gds_layer\":-1,\"gds_datatype\":0}]}");
        check_bad("s10.json", "{" + hdr + ",\"grid\":{\"length_unit\":\"um\",\"manufacturing_grid\":0.005,\"dbu_per_um\":1000},\"assets\":[],\"layer_purposes\":[{\"name\":\"m1\",\"purpose\":\"drawing\",\"gds_layer\":1,\"gds_datatype\":70000}]}");
        check_bad("s11.json", "{" + hdr + ",\"grid\":{\"length_unit\":\"um\",\"manufacturing_grid\":0.005,\"dbu_per_um\":1000},\"assets\":[],\"layer_purposes\":[{\"name\":\"m1\",\"purpose\":\"drawing\",\"gds_layer\":1,\"gds_datatype\":0,\"metal_level\":\"bad\"}]}");
        check_bad("s12.json", "{" + hdr + ",\"grid\":{\"length_unit\":\"um\",\"manufacturing_grid\":0.005,\"dbu_per_um\":1000},\"assets\":[],\"device_libraries\":[{\"name\":\"l\",\"asset_id\":\"a\",\"devices\":\"notarr\"}]}");
        check_bad("s13.json", "{" + hdr + ",\"grid\":{\"length_unit\":\"um\",\"manufacturing_grid\":0.005,\"dbu_per_um\":1000},\"assets\":[],\"device_libraries\":[{\"name\":\"l\",\"asset_id\":\"a\",\"devices\":[123]}]}");
        check_bad("s14.json", "{" + hdr + ",\"grid\":{\"length_unit\":\"um\",\"manufacturing_grid\":0.005,\"dbu_per_um\":1000},\"assets\":[],\"device_libraries\":[{\"name\":\"l\",\"asset_id\":\"a\"}]}");
        check_bad("s15.json", "{" + hdr + ",\"license_id\":42,\"grid\":{\"length_unit\":\"um\",\"manufacturing_grid\":0.005,\"dbu_per_um\":1000},\"assets\":[]}");
        // Also compare_tool_versions prerelease > and ==
        CHECK(compare_tool_versions("1.0.0-beta", "1.0.0-alpha") == 1);
        CHECK(compare_tool_versions("1.0.0-rc1", "1.0.0-rc1") == 0);
        // Optional fields omitted: local_only omitted, asset confidentiality omitted
        const fs::path min_p = tmp.write(
            "min.json",
            "{" + hdr + ",\"grid\":{\"length_unit\":\"um\",\"manufacturing_grid\":0.005,\"dbu_per_um\":1000},"
            "\"assets\":[{\"id\":\"a\",\"kind\":\"documentation\",\"path\":\"README.txt\",\"sha256\":\"" +
                kr::input_sha256("hi") + "\"}]}");
        tmp.write("README.txt", "hi");
        const auto min_res = validate_pdk_manifest(min_p);
        CHECK(min_res.schema_ok);
        CHECK(min_res.valid);
    }
}

