// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 267: the via protection type from import, through routing, to export.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

#include "fixtures.hpp"
#include "kr/audit_report.hpp"
#include "kr/cli.hpp"
#include "kr/cross_format.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/fab_profile_audit.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/router.hpp"
#include "kr/ses_reader.hpp"
#include "route_checks.hpp"

using namespace kr;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

namespace {

constexpr auto Y = ViaFeature::Yes;
constexpr auto N = ViaFeature::No;
constexpr auto B = ViaFeature::FromBoard;

std::string fixture(const std::string& name) {
    return std::string(KR_SOURCE_DIR) + "/tests/fixtures/via_protection/" + name + ".kicad_pcb";
}

std::string slurp(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    REQUIRE(in);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

struct TempDir {
    fs::path path;
    TempDir() {
        path = fs::temp_directory_path() / ("kr_viaprot_" + std::to_string(reinterpret_cast<std::uintptr_t>(this)));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    std::string at(const std::string& name) const { return (path / name).string(); }
    std::string file(const std::string& name, const std::string& text) const {
        std::ofstream(at(name), std::ios::binary) << text;
        return at(name);
    }
};

struct Run {
    int code;
    std::string err;
};
Run cli(const std::vector<std::string>& args) {
    std::ostringstream out, err;
    const int code = run_cli(args, out, err);
    return {code, err.str()};
}

KiCadPcb board(const std::string& setup, const std::string& via, int version = 20260206) {
    return read_kicad_pcb("(kicad_pcb (version " + std::to_string(version) +
                          ") (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal)) (setup " + setup +
                          ") (via (at 1 2) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") " + via + " (net \"A\")))");
}

std::string type_of(const KiCadPcb& pcb) {
    return via_protection_label(pcb.effective_protection(pcb.vias.at(0)));
}

const std::string kBottomPad =
    "    (image SMDB (pin Rect[B]Pad_800x1000_um 1 0 0))\n"
    "    (padstack Rect[B]Pad_800x1000_um (shape (rect B.Cu -400 -500 400 500)) (attach off))\n"
    "    (padstack \"Via[0-1]_800:400_um\" (shape (circle F.Cu 800)) (shape (circle B.Cu 800)) (attach off))\n";

// The routing input of the fixtures. The Y axis of a DSN points up.
std::string fixture_dsn(double u2_x = 15000) {
    krtest::BoardSpec s;
    s.comps = {{"SMD1", "U1", 5000, -5000}, {"SMDB", "U2", u2_x, -5000}};
    s.nets = {{"SIG", {"U1-1", "U2-1"}}};
    s.extra_library = kBottomPad;
    s.extra_structure = "    (via \"Via[0-1]_800:400_um\")\n";
    std::string dsn = krtest::make_dsn(s);
    const std::string outline = "0 0  20000 0  20000 10000  0 10000  0 0";
    const auto at = dsn.find(outline);
    REQUIRE(at != std::string::npos);
    return dsn.replace(at, outline.size(), "0 0  20000 0  20000 -10000  0 -10000  0 0");
}

// Complete copper with one via of the given padstack and x position.
std::string session(const std::string& padstack, int via_x) {
    const std::string x = std::to_string(via_x * 10);
    return "(session a.ses (base_design a.dsn) (routes (resolution um 10) (library_out (padstack \"" + padstack +
           "\" (shape (circle F.Cu 8000)) (shape (circle B.Cu 8000)))) (network_out (net \"SIG\""
           " (wire (path F.Cu 2500 50000 -50000 " + x + " -50000))"
           " (wire (path B.Cu 2500 " + x + " -50000 150000 -50000))"
           " (via \"" + padstack + "\" " + x + " -50000)))))";
}

}  // namespace

TEST_CASE("Via protection maps to the IPC-4761 types", "[via_protection]") {
    struct Case {
        ViaProtection p;
        const char* label;
    };
    // tent front/back, cover front/back, plug front/back, capped, filled
    const std::vector<Case> cases = {
        {{N, N, N, N, N, N, N, N}, "none"}, {{B, B, B, B, B, B, B, B}, "none"},
        {{Y, N, N, N, N, N, N, N}, "I-a"},  {{Y, Y, N, N, N, N, N, N}, "I-b"},
        {{Y, N, Y, N, N, N, N, N}, "II-a"}, {{Y, Y, Y, Y, N, N, N, N}, "II-b"},
        {{N, N, Y, N, N, N, N, N}, "other"}, {{Y, N, N, Y, N, N, N, N}, "other"},
        {{N, N, N, N, N, Y, N, N}, "III-a"}, {{N, N, N, N, Y, Y, N, N}, "III-b"},
        {{Y, Y, N, N, Y, N, N, N}, "IV-a"}, {{Y, Y, N, N, Y, Y, N, N}, "IV-b"},
        {{Y, N, N, N, N, Y, N, N}, "other"}, {{N, N, N, N, N, N, N, Y}, "V"},
        // Both faces have a plug and only one has a mask, so one plug is open.
        {{Y, N, N, N, Y, Y, N, N}, "other"}, {{N, Y, N, N, Y, Y, N, N}, "other"},
        {{N, N, Y, N, Y, Y, N, N}, "other"}, {{N, N, N, Y, Y, Y, N, N}, "other"},
        {{Y, N, N, Y, Y, Y, N, N}, "IV-b"}, {{N, Y, N, N, N, Y, N, N}, "IV-a"},
        // Each covered face needs its own tent.
        {{Y, N, Y, Y, N, N, N, N}, "other"}, {{N, Y, Y, Y, N, N, N, N}, "other"},
        {{Y, Y, N, Y, N, N, N, N}, "II-a"},
        // Type VI counts a face once, for a tent, a cover or both.
        {{Y, N, N, Y, N, N, N, Y}, "VI-b"}, {{N, Y, Y, N, N, N, N, Y}, "VI-b"},
        {{Y, N, Y, N, N, N, N, Y}, "VI-a"}, {{N, N, N, Y, N, N, N, Y}, "VI-a"},
        {{N, Y, N, N, N, N, N, Y}, "VI-a"}, {{Y, Y, Y, Y, N, N, N, Y}, "VI-b"},
        {{Y, Y, N, N, N, N, Y, Y}, "VII"},  {{N, N, N, N, N, N, Y, N}, "other"},
    };
    for (const auto& c : cases) {
        INFO(c.label);
        CHECK(via_protection_label(c.p) == c.label);
    }
    CHECK_FALSE(ViaProtection{}.stated());
    CHECK(ViaProtection{B, B, B, B, B, B, B, N}.stated());
    CHECK(std::string(via_protection_type_name(static_cast<ViaProtectionType>(99))) == "other");
}

TEST_CASE("The reader takes unstated via protection from the board", "[via_protection][kicad_pcb]") {
    // Each expected value is what KiCad 10.0.9 resolves for the same text.
    CHECK(type_of(board("", "")) == "I-b");
    CHECK(type_of(board("(tenting front)", "")) == "I-a");
    CHECK(type_of(board("(tenting (front yes) (back no))", "")) == "I-a");
    CHECK(type_of(board("(tenting none)", "")) == "none");
    // In KiCad 10.0.9, (tenting ...) and (pcbplotparams (viasonmask ...)) apply in document order.
    CHECK(type_of(board("(tenting front back) (pcbplotparams (viasonmask yes))", "")) == "none");
    CHECK(type_of(board("(pcbplotparams (viasonmask yes)) (tenting front back)", "")) == "I-b");
    CHECK(type_of(board("(tenting none) (pcbplotparams (viasonmask no))", "")) == "I-b");
    CHECK(type_of(board("(pcbplotparams (viasonmask no)) (tenting none)", "")) == "none");
    CHECK(type_of(board("(pcbplotparams (viasonmask no))", "")) == "I-b");
    CHECK(type_of(board("(tenting (front yes) (back no)) (pcbplotparams (layerselection 0x1))", "")) == "I-a");
    CHECK(type_of(board("(covering (front yes) (back yes))", "")) == "II-b");
    CHECK(type_of(board("(plugging (front yes) (back no))", "")) == "IV-a");
    CHECK(type_of(board("(capping yes) (filling yes)", "")) == "VII");
    CHECK(type_of(board("(capping yes) (filling yes)", "(capping no) (filling no)")) == "I-b");
    // KiCad 10 reads an older via without these fields as "no".
    CHECK(type_of(board("(capping yes) (filling yes) (covering front) (plugging front)", "", 20241229)) == "I-b");
    CHECK(type_of(board("", "(capping yes) (filling yes)", 20241229)) == "VII");

    // Plan item 327: across KiCad 5..10 file versions, omitted tenting defaults both faces to tented,
    // explicit board tenting and viasonmask apply in order, and per-via overrides win per face.
    for (int ver : {20171130, 20211014, 20221018, 20230121, 20240108, 20241229, 20250227, 20250228, 20260206}) {
        INFO("version=" << ver);
        const KiCadPcb no_setup = read_kicad_pcb(
            "(kicad_pcb (version " + std::to_string(ver) +
            ") (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal)) "
            "(via (at 1 2) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net \"A\")))");
        CHECK(no_setup.via_defaults.tent_front == Y);
        CHECK(no_setup.via_defaults.tent_back == Y);
        CHECK(type_of(no_setup) == "I-b");

        CHECK(type_of(board("(pad_to_mask_clearance 0.05)", "", ver)) == "I-b");
        CHECK(type_of(board("(tenting none)", "", ver)) == "none");
        CHECK(type_of(board("(tenting none)", "(tenting front)", ver)) == "I-a");
        CHECK(type_of(board("(tenting front back)", "(tenting (front no) (back none))", ver)) == "I-a");
        CHECK(type_of(board("(tenting front back)", "(tenting (front no) (back no))", ver)) == "none");
        CHECK(type_of(board("(pad_to_mask_clearance 0.05)", "(tenting (front no) (back yes))", ver)) == "I-a");
        CHECK(type_of(board("(tenting front back) (pcbplotparams (viasonmask true))", "", ver)) == "none");
        CHECK(type_of(board("(tenting none) (pcbplotparams (viasonmask false))", "", ver)) == "I-b");
    }

    const auto p = board("", "(tenting front) (covering (front none) (back no)) (plugging (front bad) (back)) (capping none)")
                       .vias.at(0).protection;
    CHECK(p == ViaProtection{Y, B, B, N, B, B, B, B});
}

TEST_CASE("Three via protection fixtures return from an edit without change", "[via_protection][kicad_pcb]") {
    for (const auto& [name, type] : {std::pair{"tented_only", "I-b"}, {"filled_capped", "VII"}, {"not_stated", "I-b"}}) {
        INFO(name);
        const std::string text = slurp(fixture(name));
        const KiCadPcb pcb = read_kicad_pcb(text);
        REQUIRE(pcb.vias.size() == 1);
        CHECK(pcb.serialize() == text);
        CHECK(type_of(pcb) == type);
        CHECK(pcb.vias[0].protection.stated() == (std::string(name) != "not_stated"));

        // A router removes the via and writes a new one at the same place, which states nothing.
        KiCadEditSet edits;
        edits.remove_top_level_indices = {pcb.vias[0].top_level_index};
        KiCadVia via;
        via.position_um = {pcb.vias[0].position_um.x + 0.3, pcb.vias[0].position_um.y - 0.3};
        via.size_um = 800;
        via.drill_um = 400;
        via.start_layer = "B.Cu";
        via.end_layer = "F.Cu";
        via.net_name = "SIG";
        edits.add_vias = {via};
        const std::string out = pcb.write_with_edits(edits);
        const KiCadPcb after = read_kicad_pcb(out);
        REQUIRE(after.vias.size() == 1);
        CHECK(after.vias[0].protection == pcb.vias[0].protection);
        CHECK(after.vias[0].protection_raw == pcb.vias[0].protection_raw);
        CHECK(lost_via_protection(pcb, out).empty());

        // Another net, another place and another layer pair do not match.
        for (int k = 0; k < 3; ++k) {
            KiCadVia other = via;
            if (k == 0) other.net_name = "B";
            if (k == 1) other.position_um.x += 1.0;
            if (k == 2) other.end_layer = "In1.Cu";
            edits.add_vias = {other};
            CHECK(read_kicad_pcb(pcb.write_with_edits(edits)).vias.at(0).protection_raw.empty());
        }
        // A type that the new via states wins.
        KiCadVia open = via;
        open.protection = {N, N, B, B, B, B, B, B};
        edits.add_vias = {open};
        CHECK(type_of(read_kicad_pcb(pcb.write_with_edits(edits))) == "none");
    }
}

TEST_CASE("The writer keeps each via protection value", "[via_protection][kicad_pcb]") {
    const KiCadPcb pcb = board("", "");
    for (const ViaProtection& p : {ViaProtection{Y, N, N, Y, B, Y, N, Y}, ViaProtection{B, Y, B, B, B, B, B, B},
                                   ViaProtection{B, B, B, B, N, B, Y, B}, ViaProtection{}}) {
        KiCadEditSet edits;
        KiCadVia via = pcb.vias.at(0);
        via.protection = p;
        via.position_um.x += 5000;
        edits.add_vias = {via};
        CHECK(read_kicad_pcb(pcb.write_with_edits(edits)).vias.at(1).protection == p);
    }
}

TEST_CASE("A lost via protection type has a finding", "[via_protection][kicad_pcb]") {
    const KiCadPcb pcb = read_kicad_pcb(slurp(fixture("filled_capped")));
    KiCadEditSet edits;
    edits.remove_top_level_indices = {pcb.vias[0].top_level_index};
    const auto gone = lost_via_protection(pcb, pcb.write_with_edits(edits));
    REQUIRE(gone.size() == 1);
    CHECK(gone[0].code == "via_protection_dropped");
    CHECK(gone[0].net_name == "SIG");
    CHECK(gone[0].type == "VII");
    CHECK(gone[0].position_um.x == 10000.0);
    CHECK_THAT(gone[0].message, ContainsSubstring("no via at this place"));

    KiCadVia via = pcb.vias[0];
    via.protection_raw.clear();
    via.protection = {N, N, B, B, B, B, B, B};
    edits.add_vias = {via};
    const auto changed = lost_via_protection(pcb, pcb.write_with_edits(edits));
    REQUIRE(changed.size() == 1);
    CHECK_THAT(changed[0].message, ContainsSubstring("another type"));

    const auto ses = uncarried_via_protection(pcb, "the session file");
    REQUIRE(ses.size() == 1);
    CHECK(ses[0].code == "via_protection_not_carried");
    // A via with the board default loses nothing, stated or not.
    for (const char* name : {"tented_only", "not_stated"}) {
        const KiCadPcb plain = read_kicad_pcb(slurp(fixture(name)));
        CHECK(uncarried_via_protection(plain, "x").empty());
        CHECK(lost_via_protection(plain, "not a board").empty());
    }
}

TEST_CASE("The profile audit names vias of a type that the profile does not offer", "[via_protection][fab_profile_audit]") {
    const auto codes = [](const KiCadPcb& pcb, const FabCapabilityProfile& profile) {
        std::vector<std::string> out;
        const auto report = audit_board_fab_profile(pcb, profile);
        CHECK(report.via_protection_checked);
        for (const auto& f : report.via_protection_findings) out.push_back(f.code + " " + f.type + " " + f.overlap_target);
        return out;
    };
    const auto standard = standard_2layer_fab_profile_2026();
    auto tent_only = standard;
    tent_only.via_protection_types = {ViaProtectionType::None, ViaProtectionType::I};
    using V = std::vector<std::string>;
    CHECK(codes(board("", ""), standard).empty());
    CHECK(codes(board("", "(plugging (front yes) (back yes))"), standard).empty());
    CHECK(codes(board("", "(filling yes)"), standard) == V{"via_protection_not_offered VI-b "});
    CHECK(codes(board("", "(capping yes) (filling yes)"), standard).empty());
    CHECK(codes(board("", "(capping yes) (filling yes)"), tent_only) == V{"via_protection_not_offered VII "});

    const auto in_pad = [](const std::string& via) {
        return read_kicad_pcb(
            "(kicad_pcb (version 20260206) (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal))"
            " (footprint \"T:S\" (layer \"F.Cu\") (at 1 2) (property \"Reference\" \"U1\")"
            " (pad \"1\" smd rect (at 0 0) (size 1 1) (layers \"F.Cu\" \"F.Paste\") (net \"A\")))"
            " (via (at 1 2) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") " + via + " (net \"A\")))");
    };
    CHECK(codes(in_pad(""), standard) == V{"via_in_pad_not_permitted I-b U1-1"});
    CHECK(codes(in_pad("(capping yes) (filling yes)"), standard).empty());
    CHECK(codes(in_pad("(capping yes) (filling yes)"), tent_only) ==
          V{"via_in_pad_not_permitted VII U1-1", "via_protection_not_offered VII "});

    UnifiedAuditOptions opt;
    const auto result = run_unified_board_audit(in_pad(""), nullptr, opt);
    CHECK_THAT(format_unified_audit_json(result), ContainsSubstring("\"code\":\"via_in_pad_not_permitted\",\"type\":\"I-b\""));
    CHECK_THAT(render_unified_audit_html(result), ContainsSubstring("<h3>Via Protection</h3>"));
    CHECK_THAT(render_unified_audit_html(result), ContainsSubstring("<code>U1-1</code>"));
    CHECK_THAT(render_unified_audit_html(result), ContainsSubstring("<code>via_in_pad_not_permitted</code>"));
    const auto filled = run_unified_board_audit(board("", "(filling yes)"), nullptr, opt);
    CHECK_THAT(format_unified_audit_json(filled), ContainsSubstring("\"code\":\"via_protection_not_offered\",\"type\":\"VI-b\""));
    CHECK_THAT(render_unified_audit_html(filled), ContainsSubstring("<code>via_protection_not_offered</code>"));
}

TEST_CASE("A profile without a dated source does not give a clean pass", "[via_protection][fab_profile_audit]") {
    const auto supplier = [](const std::string& id) {
        auto p = standard_2layer_fab_profile_2026();
        p.id = id;
        set_supplier_via_protection(p);
        return p;
    };
    for (const char* id : {"jlcpcb_2l_standard", "jlcpcb_4l_standard", "jlcpcb_6l_standard", "jlcpcb_8l_hdi"}) {
        CHECK(supplier(id).via_protection_confirmed);
        CHECK(supplier(id).offers(ViaProtectionType::VII));
    }
    for (const char* id : {"oshpark_2l", "oshpark_4l"}) {
        CHECK_FALSE(supplier(id).via_protection_confirmed);
        CHECK_FALSE(supplier(id).offers(ViaProtectionType::VII));
    }
    CHECK_THAT(supplier("oshpark_4l").via_protection_source, ContainsSubstring("without a date"));
    CHECK_FALSE(supplier("new_supplier").via_protection_confirmed);

    TempDir t;
    const auto audit = [&](const std::string& profile, const std::string& vias) {
        const std::string pcb = t.file("a.kicad_pcb",
            "(kicad_pcb (version 20260206) (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (25 \"Edge.Cuts\" user))"
            " (gr_rect (start 0 0) (end 20 20) (stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\")) " + vias + ")");
        const Run r = cli({"--pcb-in", pcb, "--audit-board", "--fab-profile", profile, "--audit-json", t.at("a.json"),
                           "--report-html", t.at("a.html")});
        INFO(r.err);
        REQUIRE(fs::exists(t.at("a.json")));
        return std::pair{slurp(t.at("a.json")), slurp(t.at("a.html"))};
    };
    const auto via = [](const std::string& x, const std::string& fields) {
        return "(via (at " + x + " 5) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") " + fields + " (net \"A\"))";
    };
    const std::string open = "(tenting (front no) (back no))";
    for (const auto& [fields, type] : {std::pair{open, "none"}, {std::string(), "I-b"}}) {
        INFO(type);
        const auto [json, html] = audit("oshpark_2l", via("5", fields) + via("9", fields));
        CHECK_THAT(json, ContainsSubstring("\"via_protection\":{\"types\":[\"none\",\"I\"],\"confirmed\":false,"
                                           "\"source\":\"OSH Park service page without a date, read 2026-12-25. Tenting only confirmed\"}"));
        CHECK_THAT(json, ContainsSubstring("\"via_protection_checked\":true,\"via_protection_count\":1}"));
        CHECK_THAT(json, ContainsSubstring(std::string("\"code\":\"via_protection_not_confirmed\",\"type\":\"") + type +
                                           "\",\"x_um\":5000"));
        CHECK_THAT(json, ContainsSubstring("\"subject\":\"2 vias\""));
        CHECK_THAT(html, ContainsSubstring("<strong>Not confirmed</strong>: OSH Park service page"));
        CHECK_THAT(html, ContainsSubstring("<code>via_protection_not_confirmed</code>"));
        CHECK_THAT(html, !ContainsSubstring("No hole-class hard limits"));

        const auto [ok_json, ok_html] = audit("jlcpcb_2l_standard", via("5", fields));
        CHECK_THAT(ok_json, ContainsSubstring("\"confirmed\":true,\"source\":\"JLCPCB help page, 10 November 2026\""));
        CHECK_THAT(ok_json, ContainsSubstring("\"via_protection_count\":0}"));
        CHECK_THAT(ok_html, ContainsSubstring("Source: JLCPCB help page, 10 November 2026"));
    }
    // One finding for each type, and a type that the list does not have keeps its own code.
    const std::string mixed = audit("oshpark_2l", via("5", open) + via("9", "") + via("13", "(capping yes) (filling yes)")).first;
    CHECK_THAT(mixed, ContainsSubstring("\"via_protection_count\":3}"));
    CHECK_THAT(mixed, ContainsSubstring("\"code\":\"via_protection_not_offered\",\"type\":\"VII\""));
}

TEST_CASE("The CLI keeps the via protection type and reports a loss", "[via_protection][cli]") {
    for (const auto& [name, type] : {std::pair{"tented_only", "I-b"}, {"filled_capped", "VII"}, {"not_stated", "I-b"}}) {
        INFO(name);
        TempDir t;
        const std::string dsn = t.file("a.dsn", fixture_dsn());
        const std::string pcb = t.file("a.kicad_pcb", slurp(fixture(name)));
        const KiCadPcb before = read_kicad_pcb(slurp(pcb));
        const bool own = std::string(type) == "VII";
        const auto route = [&](const std::string& ses, const std::string& out) {
            std::vector<std::string> args = {"--input", dsn, "--output", t.at("o.ses"), "--pcb-in", pcb,
                                             "--initial-session", t.file("i.ses", ses), "--report", t.at("r.json"),
                                             "--threads", "1"};
            if (!out.empty()) args.insert(args.end(), {"--pcb-out", out});
            const Run r = cli(args);
            INFO(r.err);
            REQUIRE(r.code == kExitOk);
            return r.err;
        };
        // The same via, then a larger via at the same place, which the writer must make again.
        for (const char* padstack : {"Via[0-1]_600:300_um", "Via[0-1]_800:400_um"}) {
            INFO(padstack);
            CHECK_THAT(route(session(padstack, 10000), t.at("o.kicad_pcb")), !ContainsSubstring("via_protection_"));
            const KiCadPcb after = read_kicad_pcb(slurp(t.at("o.kicad_pcb")));
            REQUIRE(after.vias.size() == 1);
            CHECK(after.vias[0].protection_raw == before.vias[0].protection_raw);
            CHECK(type_of(after) == type);
            CHECK_THAT(slurp(t.at("r.json")), !ContainsSubstring("via_protection_findings"));
        }
        // The via moves by 2 mm.
        const std::string moved = route(session("Via[0-1]_600:300_um", 12000), t.at("o.kicad_pcb"));
        CHECK((moved.find("via_protection_dropped") != std::string::npos) == own);
        CHECK((moved.find("docs/troubleshooting/blocked-pad-entry.md") != std::string::npos) == own);
        CHECK_THAT(slurp(t.at("r.json")), !ContainsSubstring("troubleshooting"));
        CHECK((slurp(t.at("r.json")).find("\"code\": \"via_protection_dropped\"") != std::string::npos) == own);
        // A session file alone cannot carry the type.
        const std::string alone = route(session("Via[0-1]_600:300_um", 10000), "");
        CHECK((alone.find("via_protection_not_carried") != std::string::npos) == own);
        CHECK((slurp(t.at("r.json")).find("\"code\": \"via_protection_not_carried\"") != std::string::npos) == own);
    }
}

TEST_CASE("A fabrication profile keeps new vias out of pads", "[via_protection][cli]") {
    TempDir t;
    // The two pads are one above the other, so the shortest route is a via in both pads.
    const std::string dsn = t.file("a.dsn", fixture_dsn(5000));
    const std::string vii = t.file("vii.kicad_pcb", "(kicad_pcb (version 20260206) (layers (0 \"F.Cu\" signal)"
                                                    " (2 \"B.Cu\" signal)) (setup (capping yes) (filling yes)))");
    const Board b = read_dsn(slurp(dsn));
    const auto in_pad = [&](std::vector<std::string> extra, const std::string& threads = "1") {
        std::vector<std::string> args = {"--input", dsn, "--output", t.at("o.ses"), "--threads", threads};
        args.insert(args.end(), extra.begin(), extra.end());
        const Run r = cli(args);
        INFO(r.err);
        REQUIRE(r.code == kExitOk);
        CHECK((r.err.find("no new via goes in a pad") != std::string::npos) ==
              (std::find(extra.begin(), extra.end(), "--fab-profile") != extra.end() &&
               (extra.size() == 2 || extra[1] == "oshpark_2l")));
        CHECK((r.err.find("no dated source confirms this") != std::string::npos) ==
              (extra.size() > 1 && extra[1] == "oshpark_2l"));
        const SesData ses = read_ses_file(t.at("o.ses"));
        bool hit = false;
        for (const auto& v : ses.vias)
            for (const auto& pad : b.pads)
                for (const auto& c : pad.copper) hit = hit || dist_point_shape(v.pos, c.shape) < 300.0;
        CHECK(ses.vias.size() == 1);
        return hit;
    };
    CHECK(in_pad({}));
    CHECK_FALSE(in_pad({"--fab-profile", "2026-standard-2layer"}));
    const std::string one = slurp(t.at("o.ses"));
    CHECK_FALSE(in_pad({"--fab-profile", "2026-standard-2layer"}, "4"));
    CHECK(slurp(t.at("o.ses")) == one);
    // The board gives new vias type VII and the profile offers it.
    CHECK(in_pad({"--fab-profile", "2026-standard-2layer", "--pcb-in", vii}));
    CHECK_FALSE(in_pad({"--fab-profile", "oshpark_2l", "--pcb-in", vii}));

    // The verifier refuses the via that the default run puts in the pad.
    Board strict = b;
    RouterOptions opt;
    const RouteResult r = route_board(b, opt);
    CHECK(verify_routes(b, r, opt).empty());
    strict.forbid_via_in_pad = true;
    const auto violations = verify_routes(strict, r, opt);
    REQUIRE_FALSE(violations.empty());
    CHECK_THAT(violations[0].what, ContainsSubstring("does not permit"));
}

TEST_CASE("The place and route loop and the common model report a lost via type", "[via_protection][place_route_loop]") {
    const std::string text = slurp(fixture("filled_capped"));
    const KiCadPcb pcb = read_kicad_pcb(text);
    Board b = read_dsn(fixture_dsn());
    RouteResult rr;
    rr.nets.resize(b.nets.size());
    RoutedVia v;
    v.pos = {10000, -5000};
    v.padstack = 0;
    rr.nets[0].vias = {v};
    const KiCadPcb same = read_kicad_pcb(write_placed_routed_kicad_pcb(pcb, {}, b, rr, true, nullptr));
    REQUIRE(same.vias.size() == 1);
    CHECK(type_of(same) == "VII");

    PlaceRouteLoopOptions opt;
    opt.max_rounds = 1;
    const auto loop = run_place_route_verify_loop(pcb, opt);
    REQUIRE_FALSE(loop.final_pcb_text.empty());
    const bool lost = !lost_via_protection(pcb, loop.final_pcb_text).empty();
    CHECK(lost);
    CHECK(std::any_of(loop.notes.begin(), loop.notes.end(), [](const std::string& n) {
              return n.find("via_protection_dropped") != std::string::npos;
          }) == lost);
    CHECK((format_place_route_loop_json(loop).find("\"notes\":[\"via_protection_dropped") != std::string::npos) == lost);

    const auto has_loss = [](const std::string& name) {
        const auto loaded = load_cross_format_file(fixture(name));
        return std::any_of(loaded.facts.expected_losses.begin(), loaded.facts.expected_losses.end(),
                           [](const CanonicalLossRecord& l) { return l.category == "via_protection"; });
    };
    CHECK(has_loss("filled_capped"));
    CHECK_FALSE(has_loss("not_stated"));
}
