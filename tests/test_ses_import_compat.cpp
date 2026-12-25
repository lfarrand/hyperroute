// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "kr/cli.hpp"
#include "kr/cross_format.hpp"
#include "kr/ses_import_compat.hpp"

using namespace kr;
using Catch::Matchers::ContainsSubstring;

namespace {

namespace fs = std::filesystem;

fs::path cross_dir() { return fs::path(KR_SOURCE_DIR) / "tests" / "fixtures" / "cross_format"; }

std::string slurp(const fs::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    REQUIRE(ifs.good());
    std::ostringstream ss;
    ss << ifs.rdbuf();
    return ss.str();
}

void write_bytes(const fs::path& p, std::string_view data) {
    fs::create_directories(p.parent_path());
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    REQUIRE(ofs.good());
    ofs.write(data.data(), static_cast<std::streamsize>(data.size()));
    REQUIRE(ofs.good());
}

struct ScopedTempDir {
    fs::path dir;
    explicit ScopedTempDir(const std::string& tag) {
        dir = fs::temp_directory_path() / ("kr_ses_import_compat_" + tag);
        std::error_code ec;
        fs::remove_all(dir, ec);
        fs::create_directories(dir);
    }
    ~ScopedTempDir() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

bool has_issue(const SesImportCompatReport& rep, SesImportIssueCode code, std::string_view feature) {
    return std::any_of(rep.issues.begin(), rep.issues.end(), [&](const SesImportIssue& iss) {
        return iss.code == code && iss.feature == feature;
    });
}

std::string clean_altium_ses() {
    return R"SES((session board.ses
  (base_design board.dsn)
  (routes
    (resolution um 10)
    (parser
      (host_cad "hyperroute")
      (host_version "0.1.0")
      (string_quote ")
      (space_in_quoted_tokens on)
      (case_sensitive on)
    )
    (library_out
      (padstack Via_Thru
        (shape (circle TopLayer 6000 0 0))
        (shape (circle MidLayer1 6000 0 0))
        (shape (circle MidLayer2 6000 0 0))
        (shape (circle BottomLayer 6000 0 0))
        (attach off)
      )
      (padstack Via_Blind_0_1
        (shape (circle TopLayer 4500 0 0))
        (shape (circle MidLayer1 4500 0 0))
        (attach off)
      )
    )
    (network_out
      (net SIG_A
        (wire (path TopLayer 2000 50000 40000 100000 40000))
        (via Via_Thru 100000 40000)
        (wire (path BottomLayer 2000 100000 40000 195000 40000))
      )
      (net SIG_LOCKED
        (wire (path TopLayer 2000 50000 70000 90000 70000))
        (via Via_Blind_0_1 90000 70000)
        (wire (path MidLayer1 2000 90000 70000 140000 70000))
      )
    )
  )
)
)SES";
}

std::string clean_allegro_ses() {
    return R"SES((session board.ses
  (base_design board.dsn)
  (routes
    (resolution mm 10000)
    (parser
      (host_cad "hyperroute")
      (host_version "0.1.0")
    )
    (library_out
      (padstack VIA_THRU
        (shape (circle TOP 6000 0 0))
        (shape (circle IN1_GND 6000 0 0))
        (shape (circle IN2_SIG 6000 0 0))
        (shape (circle BOTTOM 6000 0 0))
        (attach off)
      )
      (padstack VIA_BLIND_0_1
        (shape (circle TOP 4500 0 0))
        (shape (circle IN1_GND 4500 0 0))
        (attach off)
      )
    )
    (network_out
      (net SIG_A
        (wire (path TOP 2000 50000 40000 100000 40000))
        (via VIA_THRU 100000 40000)
        (wire (polyline_path BOTTOM 2000 100000 40000 195000 40000) (type route))
      )
      (net SIG_LOCKED
        (wire (path TOP 2000 50000 70000 90000 70000) (type protect))
        (via VIA_BLIND_0_1 90000 70000)
        (wire (path IN1_GND 2000 90000 70000 140000 70000))
      )
    )
  )
)
)SES";
}

}  // namespace

TEST_CASE("ses_import_compat: target name parsing and code labels are deterministic", "[ses_import_compat]") {
    CHECK(parse_ses_import_target("altium") == SesImportTarget::Altium);
    CHECK(parse_ses_import_target("ALTIUM") == SesImportTarget::Altium);
    CHECK(parse_ses_import_target("allegro") == SesImportTarget::Allegro);
    CHECK(parse_ses_import_target("Allegro") == SesImportTarget::Allegro);
    CHECK_FALSE(parse_ses_import_target("kicad").has_value());
    CHECK_FALSE(parse_ses_import_target("").has_value());

    CHECK(std::string(ses_import_target_name(SesImportTarget::Altium)) == "altium");
    CHECK(std::string(ses_import_target_name(SesImportTarget::Allegro)) == "allegro");

    CHECK(std::string(ses_import_code_name(SesImportIssueCode::ParseError)) == "ses.import_parse_error");
    CHECK(std::string(ses_import_code_name(SesImportIssueCode::DroppedSection)) == "ses.import_dropped_section");
    CHECK(std::string(ses_import_code_name(SesImportIssueCode::UnsupportedWire)) == "ses.import_unsupported_wire");
    CHECK(std::string(ses_import_code_name(SesImportIssueCode::UnsupportedVia)) == "ses.import_unsupported_via");
    CHECK(std::string(ses_import_code_name(SesImportIssueCode::UnsupportedResolution)) ==
          "ses.import_unsupported_resolution");
    CHECK(std::string(ses_import_code_name(SesImportIssueCode::InvalidIdentifier)) == "ses.import_invalid_identifier");

    CHECK(std::string(ses_import_disposition_label(SesImportDisposition::Dropped)) == "dropped");
    CHECK(std::string(ses_import_disposition_label(SesImportDisposition::Altered)) == "altered");
    CHECK(std::string(ses_import_disposition_label(SesImportDisposition::Rejected)) == "rejected");
}

TEST_CASE("ses_import_compat: clean Altium and Allegro routed fixture sessions pass with zero issues",
          "[ses_import_compat]") {
    // 1. Altium cross-format fixture routed end-to-end by HyperRoute.
    {
        CrossFormatLoadOptions lopt;
        RouterOptions ropt;
        ropt.threads = 1;
        const CrossFormatRunReport cf =
            run_cross_format_pipeline(cross_dir() / "altium" / "hr_crossfmt_4l.PrjPcb", lopt, ropt);
        REQUIRE(cf.routed);
        REQUIRE(cf.ses_roundtrip.passed);
        REQUIRE_FALSE(cf.ses_text.empty());

        const SesImportCompatReport alt_rep = check_ses_import_compat(cf.ses_text, SesImportTarget::Altium);
        for (const auto& iss : alt_rep.issues) {
            UNSCOPED_INFO("altium issue: " << ses_import_code_name(iss.code) << " [" << iss.feature << "] "
                                           << iss.location << ": " << iss.message);
        }
        CHECK(alt_rep.compatible);
        CHECK_FALSE(alt_rep.live_vendor_verified);
        CHECK(alt_rep.issues.empty());
        CHECK(alt_rep.summary.padstacks_checked >= 2);
        CHECK(alt_rep.summary.nets_checked >= 4);
        CHECK(alt_rep.summary.wires_checked >= 4);
        CHECK(alt_rep.summary.vias_checked >= 2);

        const std::string json = format_ses_import_compat_json(alt_rep);
        CHECK_THAT(json, ContainsSubstring("\"target\": \"altium\""));
        CHECK_THAT(json, ContainsSubstring("\"compatible\": true"));
        CHECK_THAT(json, ContainsSubstring("\"live_vendor_verified\": false"));

        // Cross-check: Altium session must fail Allegro checker due to Altium mixed-case layer names.
        const SesImportCompatReport wrong_target = check_ses_import_compat(cf.ses_text, SesImportTarget::Allegro);
        CHECK_FALSE(wrong_target.compatible);
        CHECK(has_issue(wrong_target, SesImportIssueCode::InvalidIdentifier, "layer_name"));
    }

    // 2. Allegro cross-format fixture routed end-to-end by HyperRoute.
    {
        CrossFormatLoadOptions lopt;
        lopt.supplement_path = (cross_dir() / "allegro" / "hr_crossfmt_4l.extracta.txt").string();
        RouterOptions ropt;
        ropt.threads = 1;
        const CrossFormatRunReport cf =
            run_cross_format_pipeline(cross_dir() / "allegro" / "hr_crossfmt_4l.brd", lopt, ropt);
        REQUIRE(cf.routed);
        REQUIRE(cf.ses_roundtrip.passed);
        REQUIRE_FALSE(cf.ses_text.empty());

        const SesImportCompatReport alg_rep = check_ses_import_compat(cf.ses_text, SesImportTarget::Allegro);
        for (const auto& iss : alg_rep.issues) {
            UNSCOPED_INFO("allegro issue: " << ses_import_code_name(iss.code) << " [" << iss.feature << "] "
                                            << iss.location << ": " << iss.message);
        }
        CHECK(alg_rep.compatible);
        CHECK_FALSE(alg_rep.live_vendor_verified);
        CHECK(alg_rep.issues.empty());
        CHECK(alg_rep.summary.padstacks_checked >= 2);
        CHECK(alg_rep.summary.nets_checked >= 4);
        CHECK(alg_rep.summary.wires_checked >= 4);
        CHECK(alg_rep.summary.vias_checked >= 2);

        const std::string json = format_ses_import_compat_json(alg_rep);
        CHECK_THAT(json, ContainsSubstring("\"target\": \"allegro\""));
        CHECK_THAT(json, ContainsSubstring("\"compatible\": true"));
        CHECK_THAT(json, ContainsSubstring("\"live_vendor_verified\": false"));

        // Cross-check: Allegro session must fail Altium checker due to Allegro layer names (TOP, IN1_GND, ...).
        const SesImportCompatReport wrong_target = check_ses_import_compat(cf.ses_text, SesImportTarget::Altium);
        CHECK_FALSE(wrong_target.compatible);
        CHECK(has_issue(wrong_target, SesImportIssueCode::InvalidIdentifier, "layer_name"));
    }

    // 3. KiCad cross-format fixture session fails both Altium and Allegro due to KiCad layer names (F.Cu, etc.).
    {
        CrossFormatLoadOptions lopt;
        RouterOptions ropt;
        ropt.threads = 1;
        const CrossFormatRunReport cf =
            run_cross_format_pipeline(cross_dir() / "kicad" / "hr_crossfmt_4l.kicad_pcb", lopt, ropt);
        REQUIRE(cf.routed);
        const SesImportCompatReport ki_alt = check_ses_import_compat(cf.ses_text, SesImportTarget::Altium);
        const SesImportCompatReport ki_alg = check_ses_import_compat(cf.ses_text, SesImportTarget::Allegro);
        CHECK_FALSE(ki_alt.compatible);
        CHECK_FALSE(ki_alg.compatible);
        CHECK(has_issue(ki_alt, SesImportIssueCode::InvalidIdentifier, "layer_name"));
        CHECK(has_issue(ki_alg, SesImportIssueCode::InvalidIdentifier, "layer_name"));
    }
}

TEST_CASE("ses_import_compat: detects syntax errors, missing sections, and dropped top-level sections",
          "[ses_import_compat]") {
    // Malformed S-expression syntax.
    {
        const auto rep = check_ses_import_compat("(session broken", SesImportTarget::Altium);
        CHECK_FALSE(rep.compatible);
        CHECK(has_issue(rep, SesImportIssueCode::ParseError, "syntax"));
    }
    // Wrong root keyword.
    {
        const auto rep = check_ses_import_compat("(pcb board.dsn)", SesImportTarget::Allegro);
        CHECK_FALSE(rep.compatible);
        CHECK(has_issue(rep, SesImportIssueCode::ParseError, "session"));
    }
    // Missing base_design and routes, plus invalid session name.
    {
        const auto rep = check_ses_import_compat("(session \"\" )", SesImportTarget::Altium);
        CHECK_FALSE(rep.compatible);
        CHECK(has_issue(rep, SesImportIssueCode::InvalidIdentifier, "session_name"));
        CHECK(has_issue(rep, SesImportIssueCode::ParseError, "base_design.missing"));
        CHECK(has_issue(rep, SesImportIssueCode::ParseError, "routes.missing"));
    }
    // Dropped (placement ...), (was_is ...), unknown top-level section, duplicate base_design/routes,
    // and top-level stray atom.
    const std::string dropped = R"SES((session board.ses
  (base_design board.dsn)
  (base_design board2.dsn)
  stray_token
  (placement (component U1 (place U1 0 0 front 0)))
  (was_is (pins (pin U1-1 U1-2)))
  (keepout (rect TopLayer 0 0 100 100))
  (routes
    (resolution um 10)
    (resolution um 10)
    (parser (host_cad "hr") (string_quote ') (routes_include foo) stray_parser)
    (parser (host_cad "hr"))
    (class Default SIG_A)
    (teardrop (ratio 0.5))
    stray_routes
    (library_out
      (image U1)
    )
    (library_out)
    (network_out
      (supply_pin U1-1)
    )
    (network_out)
  )
  (routes (resolution um 10) (network_out))
)
)SES";
    for (SesImportTarget target : {SesImportTarget::Altium, SesImportTarget::Allegro}) {
        CAPTURE(ses_import_target_name(target));
        const auto rep = check_ses_import_compat(dropped, target);
        CHECK_FALSE(rep.compatible);
        CHECK(has_issue(rep, SesImportIssueCode::ParseError, "base_design.duplicate"));
        CHECK(has_issue(rep, SesImportIssueCode::DroppedSection, "session.atom"));
        CHECK(has_issue(rep, SesImportIssueCode::DroppedSection, "placement"));
        CHECK(has_issue(rep, SesImportIssueCode::DroppedSection, "was_is"));
        CHECK(has_issue(rep, SesImportIssueCode::DroppedSection, "session.keepout"));
        CHECK(has_issue(rep, SesImportIssueCode::ParseError, "routes.duplicate"));
        CHECK(has_issue(rep, SesImportIssueCode::ParseError, "resolution.duplicate"));
        CHECK(has_issue(rep, SesImportIssueCode::ParseError, "parser.duplicate"));
        CHECK(has_issue(rep, SesImportIssueCode::InvalidIdentifier, "parser.string_quote"));
        CHECK(has_issue(rep, SesImportIssueCode::DroppedSection, "parser.routes_include"));
        CHECK(has_issue(rep, SesImportIssueCode::DroppedSection, "parser.atom"));
        CHECK(has_issue(rep, SesImportIssueCode::DroppedSection, "routes.class"));
        CHECK(has_issue(rep, SesImportIssueCode::DroppedSection, "routes.teardrop"));
        CHECK(has_issue(rep, SesImportIssueCode::DroppedSection, "routes.atom"));
        CHECK(has_issue(rep, SesImportIssueCode::DroppedSection, "library_out.image"));
        CHECK(has_issue(rep, SesImportIssueCode::ParseError, "library_out.duplicate"));
        CHECK(has_issue(rep, SesImportIssueCode::DroppedSection, "network_out.supply_pin"));
        CHECK(has_issue(rep, SesImportIssueCode::ParseError, "network_out.duplicate"));
    }
}

TEST_CASE("ses_import_compat: checks resolution units and scale per target", "[ses_import_compat]") {
    // Missing resolution and missing network_out.
    {
        const auto rep = check_ses_import_compat("(session s.ses (base_design s.dsn) (routes))", SesImportTarget::Altium);
        CHECK_FALSE(rep.compatible);
        CHECK(has_issue(rep, SesImportIssueCode::UnsupportedResolution, "resolution.missing"));
        CHECK(has_issue(rep, SesImportIssueCode::ParseError, "network_out.missing"));
    }
    // Malformed resolution arity.
    {
        const auto rep = check_ses_import_compat(
            "(session s.ses (base_design s.dsn) (routes (resolution um) (network_out)))", SesImportTarget::Altium);
        CHECK_FALSE(rep.compatible);
        CHECK(has_issue(rep, SesImportIssueCode::UnsupportedResolution, "resolution.format"));
    }
    // cm is accepted by Allegro (standard Cadence SPECCTRA unit) but rejected by Altium.
    const std::string cm_ses = R"SES((session s.ses
  (base_design s.dsn)
  (routes
    (resolution cm 1000)
    (network_out
      (net SIG_A
        (wire (path TOP 20 0 0 100 0))
      )
    )
  )
))SES";
    CHECK(check_ses_import_compat(cm_ses, SesImportTarget::Allegro).compatible);
    const auto cm_alt = check_ses_import_compat(cm_ses, SesImportTarget::Altium);
    CHECK_FALSE(cm_alt.compatible);
    CHECK(has_issue(cm_alt, SesImportIssueCode::UnsupportedResolution, "resolution.unit"));

    // Non-positive or invalid scale value and unknown unit fail both targets.
    const std::string bad_res =
        "(session s.ses (base_design s.dsn) (routes (resolution furlong -5) (network_out)))";
    for (SesImportTarget target : {SesImportTarget::Altium, SesImportTarget::Allegro}) {
        const auto rep = check_ses_import_compat(bad_res, target);
        CHECK_FALSE(rep.compatible);
        CHECK(has_issue(rep, SesImportIssueCode::UnsupportedResolution, "resolution.unit"));
        CHECK(has_issue(rep, SesImportIssueCode::UnsupportedResolution, "resolution.value"));
    }
}

TEST_CASE("ses_import_compat: checks wire primitives and Altium vs Allegro differences", "[ses_import_compat]") {
    // Baseline clean synthetic sessions pass.
    CHECK(check_ses_import_compat(clean_altium_ses(), SesImportTarget::Altium).compatible);
    CHECK(check_ses_import_compat(clean_allegro_ses(), SesImportTarget::Allegro).compatible);

    // Altium rejects (polyline_path ...) and (type ...), whereas Allegro accepts them.
    const std::string alt_poly = R"SES((session b.ses
  (base_design b.dsn)
  (routes
    (resolution um 10)
    (network_out
      (net SIG_A
        (wire (polyline_path TopLayer 2000 0 0 10000 0) (type protect))
      )
    )
  )
))SES";
    const auto alt_poly_rep = check_ses_import_compat(alt_poly, SesImportTarget::Altium);
    CHECK_FALSE(alt_poly_rep.compatible);
    CHECK(has_issue(alt_poly_rep, SesImportIssueCode::UnsupportedWire, "wire.polyline_path"));
    CHECK(has_issue(alt_poly_rep, SesImportIssueCode::UnsupportedWire, "wire.type"));

    // Allegro rejects unknown (type ...) qualifier.
    const std::string alg_bad_type = R"SES((session b.ses
  (base_design b.dsn)
  (routes
    (resolution mm 10000)
    (network_out
      (net SIG_A
        (wire (path TOP 2000 0 0 10000 0) (type magic_mode))
      )
    )
  )
))SES";
    const auto alg_bad_type_rep = check_ses_import_compat(alg_bad_type, SesImportTarget::Allegro);
    CHECK_FALSE(alg_bad_type_rep.compatible);
    CHECK(has_issue(alg_bad_type_rep, SesImportIssueCode::UnsupportedWire, "wire.type"));

    // Arcs, curves, polygons, rects, windows, teardrops, clearance_class, bad widths, odd coords, empty wires.
    const std::string bad_wires = R"SES((session b.ses
  (base_design b.dsn)
  (routes
    (resolution um 10)
    (network_out
      (net SIG_A
        (wire (arc TopLayer 2000 0 0 1000 1000 500 500))
        (wire (curve TopLayer 2000 0 0 1000 1000))
        (wire (polygon TopLayer 0 0 0 1000 0 1000 1000 0 0))
        (wire (window (rect TopLayer 10 10 20 20)))
        (wire (path TopLayer 2000 0 0 1000 0) (teardrop (ratio 0.5)) (clearance_class HV) stray_wire_tok)
        (wire (path TopLayer -10 0 0 1000 0))
        (wire (path TopLayer 2000 0 0 1000 0 500))
        (wire (path TopLayer 2000 0 0))
        (wire (path TopLayer 2000 0 0 badnum 100))
        (wire (path (bad_layer_list) 2000 0 0 1000 0))
        (wire)
        (polygon TopLayer 0 0 0 100 0 100 100)
        stray_net_tok
      )
    )
  )
))SES";
    const auto rep = check_ses_import_compat(bad_wires, SesImportTarget::Altium);
    CHECK_FALSE(rep.compatible);
    CHECK(has_issue(rep, SesImportIssueCode::UnsupportedWire, "wire.arc"));
    CHECK(has_issue(rep, SesImportIssueCode::UnsupportedWire, "wire.curve"));
    CHECK(has_issue(rep, SesImportIssueCode::UnsupportedWire, "wire.polygon"));
    CHECK(has_issue(rep, SesImportIssueCode::UnsupportedWire, "wire.window"));
    CHECK(has_issue(rep, SesImportIssueCode::UnsupportedWire, "wire.teardrop"));
    CHECK(has_issue(rep, SesImportIssueCode::UnsupportedWire, "wire.clearance_class"));
    CHECK(has_issue(rep, SesImportIssueCode::UnsupportedWire, "wire.atom"));
    CHECK(has_issue(rep, SesImportIssueCode::UnsupportedWire, "wire.width"));
    CHECK(has_issue(rep, SesImportIssueCode::UnsupportedWire, "wire.coordinates"));
    CHECK(has_issue(rep, SesImportIssueCode::UnsupportedWire, "wire.path"));
    CHECK(has_issue(rep, SesImportIssueCode::UnsupportedWire, "wire.missing_path"));
    CHECK(has_issue(rep, SesImportIssueCode::DroppedSection, "net.polygon"));
    CHECK(has_issue(rep, SesImportIssueCode::DroppedSection, "net.atom"));
}

TEST_CASE("ses_import_compat: checks padstack shapes, spans, microvia/backdrill, and via references",
          "[ses_import_compat]") {
    const std::string bad_vias_alt = R"SES((session b.ses
  (base_design b.dsn)
  (routes
    (resolution um 10)
    (library_out
      (padstack Via_NonCirc
        (shape (rect TopLayer -100 -100 100 100))
        (shape (circle BottomLayer 6000 0 0))
        (attach off)
      )
      (padstack Via_NonCirc
        (shape (circle TopLayer 6000 0 0))
        (shape (circle BottomLayer 6000 0 0))
        (attach off)
      )
      (padstack Via_OffsetAndVary
        (shape (circle TopLayer 6000 50 0))
        (shape (circle MidLayer1 4500 0 0))
        (attach on)
      )
      (padstack Via_Wildcard
        (shape (circle signal 6000 0 0))
        (attach off)
      )
      (padstack Via_Single
        (shape (circle TopLayer 6000 0 0))
        (attach off)
      )
      (padstack Via_Empty
        (attach off)
      )
      (padstack Via_Buried
        (shape (circle MidLayer1 4500 0 0))
        (shape (circle MidLayer2 4500 0 0))
        (attach off)
      )
      (padstack Via_Skip
        (shape (circle TopLayer 4500 0 0))
        (shape (circle MidLayer2 4500 0 0))
        (shape (circle MidLayer4 4500 0 0))
        (attach off)
      )
      (padstack Via_Ext
        (shape (circle TopLayer 4500 0 0))
        (shape (circle TopLayer 4500 0 0))
        (shape (circle MidLayer1 4500 0 0))
        (microvia on)
        (backdrill BottomLayer MidLayer2)
        (rotate on)
        stray_ps
      )
      (padstack Via_BadGeom
        (shape)
        (shape (circle TopLayer 0))
        (shape (circle MidLayer1 5000 bad 0))
        (shape (circle BottomLayer 5000 0))
      )
    )
    (network_out
      (net SIG_A
        (via UndeclaredVia 100 200)
        (via Via_OffsetAndVary 100 200 (type protect) (teardrop on))
        (via Via_OffsetAndVary badx 200)
        (via Via_OffsetAndVary 100)
      )
    )
  )
))SES";
    const auto rep = check_ses_import_compat(bad_vias_alt, SesImportTarget::Altium);
    CHECK_FALSE(rep.compatible);
    CHECK(has_issue(rep, SesImportIssueCode::UnsupportedVia, "padstack.non_circular"));
    CHECK(has_issue(rep, SesImportIssueCode::UnsupportedVia, "padstack.duplicate"));
    CHECK(has_issue(rep, SesImportIssueCode::UnsupportedVia, "padstack.offset_circle"));
    CHECK(has_issue(rep, SesImportIssueCode::UnsupportedVia, "padstack.non_uniform_diameter"));
    CHECK(has_issue(rep, SesImportIssueCode::UnsupportedVia, "padstack.attach"));
    CHECK(has_issue(rep, SesImportIssueCode::UnsupportedVia, "layer.wildcard"));
    CHECK(has_issue(rep, SesImportIssueCode::UnsupportedVia, "padstack.single_layer"));
    CHECK(has_issue(rep, SesImportIssueCode::UnsupportedVia, "padstack.empty"));
    CHECK(has_issue(rep, SesImportIssueCode::UnsupportedVia, "padstack.buried_via"));
    CHECK(has_issue(rep, SesImportIssueCode::UnsupportedVia, "padstack.non_contiguous_span"));
    CHECK(has_issue(rep, SesImportIssueCode::UnsupportedVia, "padstack.duplicate_layer"));
    CHECK(has_issue(rep, SesImportIssueCode::UnsupportedVia, "padstack.microvia"));
    CHECK(has_issue(rep, SesImportIssueCode::UnsupportedVia, "padstack.backdrill"));
    CHECK(has_issue(rep, SesImportIssueCode::UnsupportedVia, "padstack.rotate"));
    CHECK(has_issue(rep, SesImportIssueCode::UnsupportedVia, "padstack.extension"));
    CHECK(has_issue(rep, SesImportIssueCode::UnsupportedVia, "padstack.shape"));
    CHECK(has_issue(rep, SesImportIssueCode::UnsupportedVia, "padstack.diameter"));
    CHECK(has_issue(rep, SesImportIssueCode::UnsupportedVia, "padstack.circle_format"));
    CHECK(has_issue(rep, SesImportIssueCode::UnsupportedVia, "via.undeclared_padstack"));
    CHECK(has_issue(rep, SesImportIssueCode::UnsupportedVia, "via.type"));
    CHECK(has_issue(rep, SesImportIssueCode::UnsupportedVia, "via.teardrop"));
    CHECK(has_issue(rep, SesImportIssueCode::UnsupportedVia, "via.coordinates"));
    CHECK(has_issue(rep, SesImportIssueCode::UnsupportedVia, "via.format"));
}

TEST_CASE("ses_import_compat: checks net, layer, and padstack identifier rules", "[ses_import_compat]") {
    // Net with slash is rejected on Allegro; net with space/wildcard/duplicate fails on both.
    const std::string slash_net = R"SES((session b.ses
  (base_design b.dsn)
  (routes
    (resolution mm 10000)
    (network_out
      (net /sheet/SIG_A
        (wire (path TOP 2000 0 0 10000 0))
      )
      (net "BAD NET"
        (wire (path TOP 2000 0 0 10000 0))
      )
      (net SIG_DUP
        (wire (path TOP 2000 0 0 10000 0))
      )
      (net SIG_DUP
        (wire (path BOTTOM 2000 0 0 10000 0))
      )
    )
  )
))SES";
    const auto alg = check_ses_import_compat(slash_net, SesImportTarget::Allegro);
    CHECK_FALSE(alg.compatible);
    CHECK(has_issue(alg, SesImportIssueCode::InvalidIdentifier, "net_name"));
    CHECK(has_issue(alg, SesImportIssueCode::InvalidIdentifier, "net.duplicate"));

    // Verify InternalPlane1 is valid in Altium (including with MidLayer2 in a through padstack),
    // while MidLayer01 or MidLayer31 is rejected.
    const std::string plane_test = R"SES((session b.ses
  (base_design b.dsn)
  (routes
    (resolution um 10)
    (library_out
      (padstack Via_WithPlane
        (shape (circle TopLayer 6000 0 0))
        (shape (circle InternalPlane1 6000 0 0))
        (shape (circle MidLayer2 6000 0 0))
        (shape (circle BottomLayer 6000 0 0))
        (attach off)
      )
    )
    (network_out
      (net GND
        (wire (path InternalPlane1 2000 0 0 10000 0))
        (via Via_WithPlane 5000 0)
      )
    )
  )
))SES";
    CHECK(check_ses_import_compat(plane_test, SesImportTarget::Altium).compatible);

    // Malformed (base_design), unnamed (padstack), unnamed (net), and invalid padstack names (spaces, slashes).
    const std::string unnamed_entries = R"SES((session b.ses
  (base_design)
  (routes
    (resolution um 10)
    (library_out
      (padstack)
      (padstack "BAD VIA"
        (shape (circle TopLayer 6000 0 0))
        (shape (circle BottomLayer 6000 0 0))
        (attach off)
      )
    )
    (network_out
      (net)
      (net SIG_A
        (via Via/Slash 100 200)
      )
    )
  )
))SES";
    const auto unnamed_rep = check_ses_import_compat(unnamed_entries, SesImportTarget::Altium);
    CHECK_FALSE(unnamed_rep.compatible);
    CHECK(has_issue(unnamed_rep, SesImportIssueCode::InvalidIdentifier, "base_design"));
    CHECK(has_issue(unnamed_rep, SesImportIssueCode::InvalidIdentifier, "padstack_name"));
    CHECK(has_issue(unnamed_rep, SesImportIssueCode::InvalidIdentifier, "net_name"));

    const std::string bad_mid = R"SES((session b.ses
  (base_design b.dsn)
  (routes
    (resolution um 10)
    (network_out
      (net GND
        (wire (path MidLayer31 2000 0 0 10000 0))
        (wire (path MidLayer01 2000 0 0 10000 0))
      )
    )
  )
))SES";
    const auto bad_mid_rep = check_ses_import_compat(bad_mid, SesImportTarget::Altium);
    CHECK_FALSE(bad_mid_rep.compatible);
    CHECK(bad_mid_rep.issues.size() == 2);
}

TEST_CASE("ses_import_compat: CLI --check-ses-target end-to-end pass, fail, and error handling",
          "[ses_import_compat][cli]") {
    ScopedTempDir tmp("cli");
    const fs::path alt_ses = tmp.dir / "altium.ses";
    const fs::path alg_ses = tmp.dir / "allegro.ses";
    const fs::path bad_ses = tmp.dir / "bad.ses";
    const fs::path alt_rep = tmp.dir / "altium_compat.json";
    const fs::path alg_rep = tmp.dir / "allegro_compat.json";
    const fs::path bad_rep = tmp.dir / "bad_compat.json";

    // Route real Altium & Allegro cross-format fixtures via CLI first.
    {
        std::ostringstream out, err;
        const int rc = run_cli(
            {"--input", (cross_dir() / "altium" / "hr_crossfmt_4l.PrjPcb").string(),
             "--cross-format-report", (tmp.dir / "cf_alt.json").string(),
             "--output", alt_ses.string(), "--threads", "1"},
            out, err);
        INFO("stderr: " << err.str());
        REQUIRE(rc == 0);
        REQUIRE(fs::exists(alt_ses));
    }
    {
        std::ostringstream out, err;
        const int rc = run_cli(
            {"--input", (cross_dir() / "allegro" / "hr_crossfmt_4l.brd").string(),
             "--input-supplement", (cross_dir() / "allegro" / "hr_crossfmt_4l.extracta.txt").string(),
             "--cross-format-report", (tmp.dir / "cf_alg.json").string(),
             "--output", alg_ses.string(), "--threads", "1"},
            out, err);
        INFO("stderr: " << err.str());
        REQUIRE(rc == 0);
        REQUIRE(fs::exists(alg_ses));
    }

    // 1. Clean Altium .ses passes --check-ses-target altium (exit 0).
    {
        std::ostringstream out, err;
        const int rc = run_cli(
            {"--input", alt_ses.string(), "--check-ses-target", "altium", "--report", alt_rep.string()}, out, err);
        INFO("stderr: " << err.str());
        CHECK(rc == 0);
        REQUIRE(fs::exists(alt_rep));
        const std::string json = slurp(alt_rep);
        CHECK_THAT(json, ContainsSubstring("\"target\": \"altium\""));
        CHECK_THAT(json, ContainsSubstring("\"compatible\": true"));
        CHECK_THAT(json, ContainsSubstring("\"issues\": []"));
    }

    // 2. Clean Allegro .ses passes --check-ses-target allegro (exit 0, stdout when --report omitted).
    {
        std::ostringstream out, err;
        const int rc = run_cli({"--input", alg_ses.string(), "--check-ses-target", "allegro"}, out, err);
        INFO("stderr: " << err.str());
        CHECK(rc == 0);
        CHECK_THAT(out.str(), ContainsSubstring("\"target\": \"allegro\""));
        CHECK_THAT(out.str(), ContainsSubstring("\"compatible\": true"));
    }

    // 3. Unsupported features fail with non-zero exit code (3) and report explicit codes & locations.
    write_bytes(bad_ses, R"SES((session bad.ses
  (base_design bad.dsn)
  (was_is (pins (pin U1-1 U1-2)))
  (routes
    (resolution um 10)
    (network_out
      (net SIG_A
        (wire (arc TopLayer 2000 0 0 1000 1000 500 500))
      )
    )
  )
))SES");
    {
        std::ostringstream out, err;
        const int rc = run_cli(
            {"--input", bad_ses.string(), "--check-ses-target", "altium", "--report", bad_rep.string()}, out, err);
        CHECK(rc == 3);
        CHECK_THAT(err.str(), ContainsSubstring("ses.import_dropped_section"));
        CHECK_THAT(err.str(), ContainsSubstring("ses.import_unsupported_wire"));
        REQUIRE(fs::exists(bad_rep));
        const std::string json = slurp(bad_rep);
        CHECK_THAT(json, ContainsSubstring("\"compatible\": false"));
        CHECK_THAT(json, ContainsSubstring("\"feature\": \"was_is\""));
        CHECK_THAT(json, ContainsSubstring("\"feature\": \"wire.arc\""));
    }

    // 4. Invalid or missing target name returns usage exit code 64.
    {
        std::ostringstream out, err;
        const int rc = run_cli({"--input", alt_ses.string(), "--check-ses-target", "unknown_eda"}, out, err);
        CHECK(rc == 64);
        CHECK_THAT(err.str(), ContainsSubstring("altium"));
        CHECK_THAT(err.str(), ContainsSubstring("allegro"));
    }
    {
        std::ostringstream out, err;
        const int rc = run_cli({"--input", alt_ses.string(), "--check-ses-target"}, out, err);
        CHECK(rc == 64);
    }

    // 5. Missing --input or --report aliasing --input returns usage exit code 64.
    {
        std::ostringstream out, err;
        const int rc = run_cli({"--check-ses-target", "altium"}, out, err);
        CHECK(rc == 64);
        CHECK_THAT(err.str(), ContainsSubstring("--input"));
    }
    {
        std::ostringstream out, err;
        const int rc = run_cli(
            {"--input", alt_ses.string(), "--check-ses-target", "altium", "--report", alt_ses.string()}, out, err);
        CHECK(rc == 64);
    }

    // 6. Conflicting --output returns usage exit code 64.
    {
        std::ostringstream out, err;
        const int rc = run_cli(
            {"--input", alt_ses.string(), "--check-ses-target", "altium", "--output", (tmp.dir / "o.ses").string()},
            out, err);
        CHECK(rc == 64);
        CHECK_THAT(err.str(), ContainsSubstring("read-only"));
    }

    // 7. Missing input file returns error exit code 1.
    {
        std::ostringstream out, err;
        const int rc = run_cli(
            {"--input", (tmp.dir / "does_not_exist.ses").string(), "--check-ses-target", "allegro",
             "--report", alg_rep.string()},
            out, err);
        CHECK(rc == 1);
        CHECK_THAT(err.str(), ContainsSubstring("cannot open"));
    }
}
