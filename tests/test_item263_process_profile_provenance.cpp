// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <limits>
#include <set>
#include <string_view>

#include "kr/fab_profile_audit.hpp"
#include "kr/layout_checks.hpp"
#include "kr/process_profile_provenance.hpp"

namespace {

using Board = kr::ProcessProfileBoard;
using Kind = kr::ProfileFindingKind;
using Verdict = kr::ProfileAuditVerdict;

const kr::VersionedProcessProfile& profile(std::string_view id) {
    const auto& rows = kr::shipped_process_profiles();
    const auto it = std::find_if(rows.begin(), rows.end(), [&](const auto& p) { return p.profile_id == id; });
    REQUIRE(it != rows.end());
    return *it;
}

Board board(double oz = 1, int layers = 2) {
    return {layers, oz, layers == 2 ? 0.0 : 0.5, "ENIG", 1.6, 500, 500, 500, 500, 500, layers == 8, false};
}

constexpr auto nan_value = std::numeric_limits<double>::quiet_NaN();
constexpr auto infinity = std::numeric_limits<double>::infinity();

void expect_mismatch(std::string_view id, const Board& b, std::string_view field) {
    CAPTURE(id, field);
    const auto& p = profile(id);
    const auto a = audit_process_profile(p, b);
    CHECK(a.exit_code() == 2);
    CHECK(a.verdict == Verdict::Incomplete);
    REQUIRE(a.findings.size() == p.limits.size());
    for (const auto& f : a.findings) {
        CHECK(f.kind == Kind::ConditionMismatch);
        CHECK(f.board_value.starts_with(field));
        CHECK(f.expected_condition.starts_with(field));
        CHECK(f.profile_version == p.version);
        CHECK(f.supplier_page_url.starts_with("https://"));
        CHECK(f.date_read_iso.starts_with("2026-12-"));
    }
}

}  // namespace

TEST_CASE("All service and reference profiles cite every populated value", "[item263][provenance]") {
    std::vector<std::string> ids{"2026-standard-2layer", "2026-standard-multilayer"};
    for (const auto& spec : kr::builtin_fab_profiles()) ids.push_back(spec.name);
    REQUIRE(ids.size() == 9);
    for (const auto& id : ids) {
        CAPTURE(id);
        const auto p = kr::lookup_fab_capability_profile(id);
        REQUIRE(p);
        REQUIRE(validate_builtin_fab_provenance(*p));
        for (std::size_t i = 0; i < p->sources.size(); ++i) {
            auto altered = *p;
            auto& s = altered.sources[i];
            CAPTURE(s.limit);
            s.conditions.clear();
            CHECK_FALSE(validate_builtin_fab_provenance(altered));
            altered.sources.erase(altered.sources.begin() + i);
            // A disputed multilayer slot has no populated numeric width.
            if (p->sources[i].limit != "min_plated_slot_width" || p->min_plated_slot_width_um)
                CHECK_FALSE(validate_builtin_fab_provenance(altered));
        }
        auto altered = *p;
        altered.min_surface_pad_width_um = 250;
        CHECK_FALSE(validate_builtin_fab_provenance(altered));
        altered = *p;
        altered.sources.push_back(p->sources.front());
        CHECK_FALSE(validate_builtin_fab_provenance(altered));
        altered = *p;
        altered.version.clear();
        CHECK_FALSE(validate_builtin_fab_provenance(altered));
    }
}

TEST_CASE("The process registry has unique services and explicit dated conditions", "[item263][provenance]") {
    std::set<std::string> ids;
    for (const auto& p : kr::shipped_process_profiles()) {
        CAPTURE(p.profile_id);
        CHECK(ids.insert(p.profile_id).second);
        REQUIRE(validate_profile_provenance(p));
        CHECK(p.version == (p.supplier == "Würth Elektronik" ? "2.0" : "2026-12-26.1"));
        for (const auto& l : p.limits) {
            CHECK(l.supplier_page_url.starts_with("https://"));
            CHECK(l.date_read_iso.size() == 10);
            CHECK(l.conditions.min_copper_oz > 0);
            CHECK(l.conditions.min_layers >= 2);
            CHECK(l.conditions.surface_finish == "ENIG");
            CHECK(l.conditions.board_thickness_mm_min == 1.6);
        }
    }
    for (const auto& spec : kr::builtin_fab_profiles()) CHECK(ids.contains(spec.name));
}

TEST_CASE("Incomplete evidence cannot produce a clean result", "[item263][provenance]") {
    const auto reject = [](auto mutate) {
        auto p = profile("jlcpcb_2l_standard");
        mutate(p);
        CHECK_FALSE(validate_profile_provenance(p));
        const auto a = audit_process_profile(p, board());
        CHECK(a.exit_code() == 2);
        REQUIRE_FALSE(a.findings.empty());
        CHECK(a.findings.front().kind == Kind::FabUnverifiedLimit);
    };
    reject([](auto& p) { p.version = "  "; });
    reject([](auto& p) { p.version.clear(); });
    reject([](auto& p) { p.supplier.clear(); });
    reject([](auto& p) { p.profile_id.clear(); });
    reject([](auto& p) { p.limits.clear(); });
    reject([](auto& p) { p.limits.push_back(p.limits.front()); });
    reject([](auto& p) { p.limits.back().key = "unknown"; });
    reject([](auto& p) {
        auto gap = p.limits.back();
        gap.key = "via_to_copper";
        p.limits.push_back(gap);
    });
    reject([](auto& p) { p.limits.back().value_um = nan_value; });
    reject([](auto& p) { p.limits.back().conditions = {}; });
    reject([](auto& p) { p.limits.back().conditions.max_layers = 1; });
    reject([](auto& p) { p.limits.back().conditions.max_copper_oz = infinity; });
    reject([](auto& p) { p.limits.back().conditions.surface_finish.clear(); });
    reject([](auto& p) { p.limits.back().conditions.board_thickness_mm_min = 2; });
    reject([](auto& p) { p.limits.back().conditions.hdi_class = kr::ProcessHdiClass::Unspecified; });
    for (auto url : {"", "http://example.org", "https://", "https:///x", "https://a b", "https://a..b", "https://a\nb"})
        reject([&](auto& p) { p.limits.back().supplier_page_url = url; });
    for (auto date : {"", "2026-2-01", "2026-02-29", "2100-02-29", "2024-13-01", "2024-04-31", "0000-01-01",
                      "202x-01-01", "2024/01/01"})
        reject([&](auto& p) { p.limits.back().date_read_iso = date; });
    auto p = profile("jlcpcb_2l_standard");
    p.limits.back().date_read_iso = "2000-02-29";
    CHECK(validate_profile_provenance(p));
}

TEST_CASE("A micron either side of every confirmed limit and equality", "[item263][provenance]") {
    struct Case {
        const char* id;
        int layers, oz;
        double width, spacing, ring, drill, gap;
    };
    const Case cases[] = {
        {"jlcpcb_2l_standard", 2, 1, 100, 100, 180, 150, 280},
        {"jlcpcb_2l_2oz", 2, 2, 160, 160, 254, 150, 280},
        {"jlcpcb_2l_2oz_preferred", 2, 2, 160, 160, 254, 150, 350},
        {"jlcpcb_4l_standard", 4, 1, 90, 90, 150, 150, 280},
        {"jlcpcb_6l_standard", 6, 1, 90, 90, 150, 150, 280},
        {"wuerth_basic_2l_2oz_outer", 2, 2, 125, 275, 0, 0, 0},
        {"wuerth_basic_2l_3oz_outer", 2, 3, 150, 390, 0, 0, 0},
    };
    for (const auto& t : cases) {
        CAPTURE(t.id);
        const auto& p = profile(t.id);
        REQUIRE(p.limits.size() == (t.ring ? 5 : 2));
        const auto check = [&](std::string_view key, double Board::*field, double floor) {
            for (int delta : {-1, 0, 1}) {
                CAPTURE(key, delta);
                auto b = board(t.oz, t.layers);
                b.*field = floor + delta;
                const auto a = audit_process_profile(p, b);
                if (delta < 0) {
                    CHECK(a.verdict == Verdict::Failed);
                    CHECK(a.exit_code() == 3);
                    REQUIRE(a.findings.size() == 1);
                    const auto& f = a.findings.front();
                    CHECK(f.kind == Kind::BelowLimit);
                    CHECK(f.limit_key == key);
                    CHECK(f.required_um == floor);
                    CHECK(f.board_value == std::to_string(static_cast<int>(floor) - 1));
                    CHECK(f.profile_version == p.version);
                    CHECK(f.supplier_page_url == p.limits.front().supplier_page_url);
                    CHECK(f.date_read_iso == p.limits.front().date_read_iso);
                } else {
                    CHECK(a.exit_code() == 0);
                    CHECK(a.verdict == Verdict::Pass);
                    CHECK(a.findings.empty());
                }
            }
        };
        check("min_track_width", &Board::min_trace_um, t.width);
        check("min_copper_spacing", &Board::min_space_um, t.spacing);
        if (t.ring) {
            check("min_pth_annular_ring", &Board::min_annular_ring_um, t.ring);
            check("min_via_drill", &Board::min_drill_um, t.drill);
            check("pth_to_copper_outer", &Board::min_drill_to_copper_um, t.gap);
        }
    }
}

TEST_CASE("Check applicability before comparing measurements", "[item263][provenance]") {
    const auto standard = "jlcpcb_2l_standard";
    expect_mismatch(standard, board(1, 4), "layer_count");
    for (double oz : {0.0, 1.5, 2.0, infinity, nan_value}) {
        auto b = board(oz);
        b.min_trace_um = 0;
        expect_mismatch(standard, b, "outer_copper_oz");
    }
    auto wrong = board();
    wrong.inner_copper_oz = 1;
    expect_mismatch(standard, wrong, "inner_copper_oz");
    wrong = board();
    wrong.has_microvias = true;
    expect_mismatch(standard, wrong, "has_microvias");
    for (auto id : {"jlcpcb_2l_2oz", "jlcpcb_2l_2oz_preferred", "wuerth_basic_2l_2oz_outer", "wuerth_basic_2l_3oz_outer"}) {
        expect_mismatch(id, board(), "outer_copper_oz");
        const auto oz = profile(id).limits.front().conditions.min_copper_oz;
        auto b = board(oz);
        b.surface_finish = "HASL";
        expect_mismatch(id, b, "surface_finish");
        for (double thickness : {0.8, 1.61, infinity, nan_value}) {
            b = board(oz);
            b.board_thickness_mm = thickness;
            expect_mismatch(id, b, "board_thickness_mm");
        }
    }
    auto four = board(1, 4);
    four.inner_copper_oz = 1;
    CHECK(audit_process_profile(profile("jlcpcb_4l_standard"), four).exit_code() == 0);
    expect_mismatch("oshpark_4l", four, "inner_copper_oz");
    four.inner_copper_oz = 0.75;
    expect_mismatch("jlcpcb_4l_standard", four, "inner_copper_oz");
    auto eight = board(1, 8);
    eight.has_microvias = false;
    expect_mismatch("jlcpcb_8l_hdi", eight, "has_microvias");
}

TEST_CASE("Unconfirmed inherited limits cannot clear HDI or inner-layer gaps", "[item263][provenance]") {
    auto eight = board(1, 8);
    eight.min_trace_um = eight.min_space_um = 75;
    const auto hdi = audit_process_profile(profile("jlcpcb_8l_hdi"), eight);
    REQUIRE(hdi.exit_code() == 2);
    REQUIRE(hdi.findings.size() == 2);
    for (const auto& f : hdi.findings) {
        CHECK(f.kind == Kind::FabUnverifiedLimit);
        CHECK(f.supplier_page_url == "https://jlcpcb.com/help/article/hdi-pcb-capabilities-faq");
        CHECK(f.date_read_iso == "2026-12-26");
    }
    auto four = board(1, 4);
    four.min_drill_to_copper_um = 240;
    four.copper_graphics_present = true;
    const auto a = audit_process_profile(profile("oshpark_4l"), four);
    CHECK(a.exit_code() == 2);
    REQUIRE(a.findings.size() == 3);
    CHECK(a.findings.back().limit_key == "via_to_copper");
    CHECK(a.findings.back().supplier_page_url == "https://docs.oshpark.com/services/four-layer/");
    CHECK(a.findings.back().board_value == "240");
    CHECK(a.findings.back().kind == Kind::FabUnverifiedLimit);
    CHECK(format_process_profile_json(a).find("FabUnverifiedLimit") != std::string::npos);
    CHECK(format_process_profile_text(a).find("Incomplete exit_code=2") == 0);
    four.min_trace_um = 126;
    CHECK(audit_process_profile(profile("oshpark_4l"), four).exit_code() == 3);
    auto two = board();
    two.min_trace_um = 152.39;
    CHECK(audit_process_profile(profile("oshpark_2l"), two).exit_code() == 3);
    two.min_trace_um = 152.4;
    CHECK(audit_process_profile(profile("oshpark_2l"), two).exit_code() == 2);
}

TEST_CASE("Separate supplier selections enforce the 26 December review values", "[item263][provenance]") {
    const auto& hdi = profile("jlcpcb_8l_hdi_3mil");
    const auto& osh = profile("oshpark_4l_plated_inner");
    for (int delta : {-1, 0, 1}) {
        const int expected = delta < 0 ? 3 : 0;
        auto eight = board(1, 8);
        eight.min_trace_um = 76.2 + delta;
        CHECK(audit_process_profile(hdi, eight).exit_code() == expected);
        eight.min_trace_um = 100;
        eight.min_space_um = 76.2 + delta;
        CHECK(audit_process_profile(hdi, eight).exit_code() == expected);
        auto four = board(1, 4);
        four.min_drill_to_copper_um = 254 + delta;
        CHECK(audit_process_profile(osh, four).exit_code() == expected);
        four.min_drill_to_copper_um = 254;
        four.min_annular_ring_um = 101.6 + delta;
        CHECK(audit_process_profile(osh, four).exit_code() == expected);
    }
    auto b = board(1, 4);
    b.min_drill_to_copper_um = 240;
    const auto a = audit_process_profile(osh, b);
    REQUIRE(a.findings.size() == 1);
    CHECK(a.findings.front().required_um == 254);
    CHECK(a.findings.front().supplier_page_url == "https://docs.oshpark.com/services/four-layer/");
    CHECK(a.findings.front().date_read_iso == "2026-12-26");
    b.min_drill_to_copper_um = 254;
    b.copper_graphics_present = true;
    CHECK(audit_process_profile(osh, b).exit_code() == 2);
}

TEST_CASE("Gaps, unmeasured data and per-limit mismatches preserve confirmed failures", "[item263][provenance]") {
    auto p = profile("jlcpcb_2l_standard");
    auto b = board();
    for (double v : {-1.0, nan_value, infinity}) {
        b.min_drill_um = v;
        const auto a = audit_process_profile(p, b);
        CHECK(a.exit_code() == 2);
        REQUIRE(a.findings.size() == 1);
        CHECK(a.findings.front().kind == Kind::FabUnverifiedLimit);
    }
    b.min_drill_um = 0;
    CHECK(audit_process_profile(p, b).exit_code() == 3);
    b = board();
    b.copper_graphics_present = true;
    const auto graphics = audit_process_profile(p, b);
    CHECK(graphics.exit_code() == 2);
    REQUIRE(graphics.findings.size() == 2);
    CHECK(graphics.findings.front().limit_key == "min_copper_spacing");
    CHECK(graphics.findings.back().limit_key == "pth_to_copper_outer");
    b = board();
    p.limits.front().conditions.board_thickness_mm_min = 0.8;
    p.limits.front().conditions.board_thickness_mm_max = 1.2;
    b.min_trace_um = 0;
    auto a = audit_process_profile(p, b);
    CHECK(a.exit_code() == 2);
    REQUIRE(a.findings.size() == 1);
    CHECK(a.findings.front().expected_condition == "board_thickness_mm=0.8..1.2");
    b.min_space_um = 99.99999;
    a = audit_process_profile(p, b);
    CHECK(a.exit_code() == 3);
    REQUIRE(a.findings.size() == 2);
    CHECK(a.findings.back().kind == Kind::BelowLimit);
}

TEST_CASE("JSON and text contain the exact revision and evidence on summary and finding", "[item263][provenance]") {
    auto p = profile("jlcpcb_2l_standard");
    p.limits.resize(1);
    auto b = board();
    b.min_trace_um = 99;
    const auto a = audit_process_profile(p, b);
    const std::string json = R"({"profile_id":"jlcpcb_2l_standard","profile_version":"2026-12-26.1",)"
        R"("supplier":"JLCPCB","verdict":"Failed","exit_code":3,"limits":[{"limit_key":"min_track_width",)"
        R"("required_um":100,"supplier_page_url":"https://jlcpcb.com/capabilities/pcb-capabilities",)"
        R"("date_read_iso":"2026-12-25"}],"findings":[{"kind":"BelowLimit","profile_version":"2026-12-26.1",)"
        R"("limit_key":"min_track_width","board_value":"99","expected_condition":">= 100 um","required_um":100,)"
        R"("supplier_page_url":"https://jlcpcb.com/capabilities/pcb-capabilities","date_read_iso":"2026-12-25"}]})";
    const std::string text =
        R"(Failed exit_code=3 profile_id="jlcpcb_2l_standard" profile_version="2026-12-26.1" supplier="JLCPCB")" "\n"
        R"(limit_key="min_track_width" required_um=100 supplier_page_url="https://jlcpcb.com/capabilities/pcb-capabilities")"
        " date_read_iso=\"2026-12-25\"\n"
        R"(BelowLimit profile_version="2026-12-26.1" limit_key="min_track_width" board_value="99" )"
        R"(expected_condition=">= 100 um" required_um=100 supplier_page_url="https://jlcpcb.com/capabilities/pcb-capabilities")"
        " date_read_iso=\"2026-12-25\"\n";
    CHECK(format_process_profile_json(a) == json);
    CHECK(format_process_profile_text(a) == text);
    b.min_trace_um = 100;
    const auto pass = audit_process_profile(p, b);
    CHECK(format_process_profile_json(pass).ends_with(R"("date_read_iso":"2026-12-25"}],"findings":[]})"));
    CHECK(format_process_profile_text(pass).starts_with("Pass exit_code=0"));
    b.surface_finish = "gold\"\\\n";
    const auto mismatch = audit_process_profile(p, b);
    const auto out = format_process_profile_json(mismatch);
    CHECK(out == format_process_profile_json(audit_process_profile(p, b)));
    CHECK(out.find(R"("kind":"ConditionMismatch")") != std::string::npos);
    CHECK(out.find(R"(surface_finish=gold\"\\\u000a)") != std::string::npos);
    CHECK(format_process_profile_text(mismatch).find(R"(surface_finish=gold\"\\\u000a)") != std::string::npos);
}
