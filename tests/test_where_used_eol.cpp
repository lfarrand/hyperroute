// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/where_used_eol.hpp"
#include "kr/assembly_variant.hpp"
#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <utility>

namespace {

using namespace kr;
const PartIdentity original{"Maker", "IC-47", "B"};
const PartIdentity alternate{"Second", "IC2", "A"};
const PartIdentity spare{"Third", "IC3", "A"};
const PartIdentity replacement{"New", "IC4", "C"};
const PartEnvelope limits{"SO8", "L8", "box", {{"1", "IN"}, {"2", "OUT"}},
                          5000, 100, 250, -40, 125, 5000, 3, 245, true, true, true};

const std::string header = "id,version,issued,manufacturer,mpn,revision,from,through,status,last_time_buy_date,evidence\n";
const std::string eol = "A,1,2026-01-01, MAKER ,ic-47,B,,,EOL,,doc-A\n";
const std::string active = "B,1,2026-01-01,Second,IC2,,,,ACTIVE,,doc-B\n";
const std::string qualified = "C,1,2026-01-01,New,IC4,,,,ACTIVE,,doc-C\n";
const std::string today = "2026-03-01";

ProjectSnapshot project(std::string id) {
    WhereUsedLine line{"pro", "U1", "P-100", "2026-02-02", true, 100, 15, original, {}, limits};
    return {std::move(id), "sensor", "r7", "ops", ProjectStage::Released, {"safety", "EMC"}, {line}};
}

Portfolio fixture() {
    auto a = project("a");
    a.stage = ProjectStage::InDevelopment;
    a.lines[0].approved_alternates = {alternate};
    auto b = project("b");
    b.lines[0].build_date = "2026-01-01";
    b.lines[0].annual_units = 300;
    b.lines[0].build_units = 20;
    auto dnp = b.lines[0];
    dnp.variant = "base";
    dnp.populated = false;
    b.lines.push_back(dnp);
    auto suffix = a.lines[0];
    suffix.primary.mpn += "-TR";
    suffix.reference = "U2";
    suffix.ipn = "P-101";
    suffix.approved_alternates.clear();
    b.lines.push_back(suffix);
    return {b, a};
}

PortfolioImpact sweep(const Portfolio& p, const std::string& rows) {
    return ObsolescenceImpactAnalyzer::analyze(WhereUsedIndex(p), p, header + rows, today);
}

std::vector<ProjectEco> stage(const Portfolio& p, const PartEnvelope& ratings = limits,
                              const std::string& rows = eol + qualified) {
    return ReplacementPropagationPlanner::stage(WhereUsedIndex(p), p, header + rows, today,
                                                original, {replacement, ratings});
}

void valid_json(const std::string& text) {
    detail::JsonValue root;
    std::string error;
    REQUIRE(detail::StrictJsonParser(text).parse(root, error));
    REQUIRE(root.kind == detail::JsonValue::Kind::Object);
}

TEST_CASE("Assembly imports bind the underlying board, project and BOM bytes", "[where_used_eol]") {
    AssemblyVariantReport assembly;
    assembly.board_sha256 = input_sha256("board");
    assembly.project_sha256 = input_sha256("project");
    assembly.bom_sha256 = input_sha256("BOM");
    assembly.revision = "r7";
    AssemblyPart part;
    part.manufacturer = "Maker";
    part.mpn = "IC-47";
    part.package = "L8";
    part.reference = "U1";
    assembly.parts.push_back(part);
    part.reference = "U2";
    part.dnp = true;
    assembly.parts.push_back(part);
    auto base = project("a");
    base.lines.clear();
    auto p = base;
    p.add_variant(assembly, today, 12, 3);
    CHECK_THROWS_AS(p.add_variant(assembly, today, 12, 3), std::invalid_argument);
    WhereUsedIndex index({p});
    CHECK(index.by_variant("").size() == 2);
    CHECK(index.by_footprint("L8").size() == 2);
    CHECK(sweep({p}, "N,1,2026-01-01,Maker,IC-47,,,,EOL,,doc\n").annual_units == 12);
    assembly.bom_sha256 = input_sha256("modified BOM");
    base.add_variant(assembly, today, 12, 3);
    CHECK_THROWS_AS(index.require_current({base}), std::invalid_argument);
    assembly.revision = "r8";
    CHECK_THROWS_AS(p.add_variant(assembly, today, 12, 3), std::invalid_argument);
}

TEST_CASE("Frozen usage distinguishes exact order codes, roles, stages and DNP", "[where_used_eol]") {
    auto p = fixture();
    WhereUsedIndex index(p);
    auto uses = index.by_part({" MAKER", "ic-47 ", ""});
    REQUIRE(uses.size() == 3);
    CHECK(uses[0].project == "a");
    CHECK(uses[0].stage == ProjectStage::InDevelopment);
    CHECK_FALSE(uses[0].approved_alternate);
    CHECK_FALSE(uses[1].populated);
    CHECK(uses[2].stage == ProjectStage::Released);
    CHECK(uses[2].revision == "r7");
    CHECK(index.by_part({"Maker", "IC-47", "A"}).empty());
    CHECK(index.by_part({"Maker", "IC47", ""}).empty());
    CHECK(index.by_part({"Other", "IC-47", ""}).empty());
    REQUIRE(index.by_part(alternate).size() == 1);
    CHECK(index.by_part(alternate).front().approved_alternate);
    CHECK(index.by_ipn("p-100").size() == 4);
    CHECK(index.by_package("so8").size() == 5);
    CHECK(index.by_footprint("l8").size() == 5);
    CHECK(index.by_variant("PRO").size() == 4);
    CHECK(index.baselines().at("a").size() == 64);
    std::reverse(p[0].lines.begin(), p[0].lines.end());
    std::reverse(p.begin(), p.end());
    CHECK_NOTHROW(index.require_current(p));
    p[0].lines[0].requirements.pin_signals["1"] = "RESET";
    CHECK_THROWS_AS(index.require_current(p), std::invalid_argument);
    CHECK_THROWS_AS(ObsolescenceImpactAnalyzer::analyze(index, p, header + eol, today), std::invalid_argument);
    CHECK_THROWS_AS(ReplacementPropagationPlanner::stage(index, p, header + eol, today, original,
                                                        {replacement, limits}), std::invalid_argument);
    p = fixture();
    p.pop_back();
    CHECK_THROWS_AS(index.require_current(p), std::invalid_argument);
}

TEST_CASE("EOL exposure counts fitted lines once and credits only evidenced active sources", "[where_used_eol]") {
    auto p = fixture();
    const auto report = sweep(p, active + eol + eol);
    REQUIRE(report.lines.size() == 2);
    CHECK(report.affected_projects == std::set<std::string>{"a", "b"});
    CHECK(report.annual_units == 400);
    CHECK(report.build_units == 35);
    const auto& b = report.lines[0];
    CHECK(b.project == "b");
    CHECK(b.severity == ImpactSeverity::Critical);
    CHECK(b.sole_source);
    CHECK_FALSE(b.all_alternates_at_risk);
    CHECK(b.certifications == p[0].certifications);
    REQUIRE(b.findings.size() == 1);
    CHECK(b.findings[0].evidence == "doc-A");
    CHECK(b.owner == "ops");
    CHECK(report.lines[1].severity == ImpactSeverity::Mitigated);
    CHECK(report.lines[1].active_sources == std::vector<PartIdentity>{alternate});
    valid_json(report.json());
    std::reverse(p.begin(), p.end());
    CHECK(sweep(p, eol + active).json() == report.json());
    CHECK(sweep(p, eol).lines[0].project == "a");
    p[0].lines[0].approved_alternates.push_back(spare);
    const std::string decline = "D,1,2026-02-01,Second,IC2,,,,NRND,,n\n"
                                "E,1,2026-02-01,Third,IC3,,,,OBSOLETE,,o\n";
    const auto both = sweep(p, eol + decline + active);
    REQUIRE(both.lines.size() == 2);
    CHECK(both.lines[0].all_alternates_at_risk);
    CHECK(both.lines[0].severity == ImpactSeverity::Critical);
    CHECK(both.lines[0].active_sources.empty());
    CHECK(both.lines[0].findings.size() == 3);
    CHECK(both.build_units == 35);
    std::reverse(p[0].lines[0].approved_alternates.begin(), p[0].lines[0].approved_alternates.end());
    CHECK(sweep(p, active + decline + eol).json() == both.json());
    CHECK(both.markdown().find("all alternates at risk") != std::string::npos);
    const auto alt_only = sweep(p, decline);
    REQUIRE(alt_only.lines.size() == 1);
    CHECK(alt_only.lines[0].findings.front().approved_alternate);
}

TEST_CASE("Corrected notice scope supersedes a replay as of its issue date", "[where_used_eol]") {
    auto p = fixture();
    const std::string corrected = "A,2,2026-02-20,Maker,IC-47,B,2026-02-02,2026-02-02,NRND,,v2\n";
    const std::string future = "A,3,2026-03-02,Maker,IC-47,B,,,ACTIVE,,v3\n";
    const auto r = sweep(p, future + corrected + eol + corrected);
    REQUIRE(r.lines.size() == 1);
    CHECK(r.lines.front().project == "a");
    CHECK(r.lines.front().severity == ImpactSeverity::High);
    CHECK(r.lines.front().findings.front().version == 2);
    CHECK(r.annual_units == 100);
    CHECK(sweep(p, corrected + eol).json() == r.json());
    CHECK(stage(p, limits, corrected + qualified).size() == 1);
    p[1].lines[0].primary.revision = "C";
    CHECK(sweep(p, corrected).lines.empty());
    p[1].lines[0].primary.revision.clear();
    CHECK(sweep(p, corrected).lines.at(0).severity == ImpactSeverity::Unassessed);
    p[1].lines[0].primary = original;
    p[1].lines[0].build_date.clear();
    CHECK(sweep(p, corrected).affected_projects.empty());
    CHECK(stage(p, limits, corrected + qualified).at(0).proposed_sha256.empty());
    CHECK_THROWS_AS(sweep(p, eol + "A,1,2026-01-01,Maker,IC-47,B,,,ACTIVE,,a\n"), std::invalid_argument);
}

TEST_CASE("Uncertain dates, identities and lifecycle facts cannot authorize replacement", "[where_used_eol]") {
    Portfolio p{project("a")};
    for (const std::string row : {"2026-02-29,Maker,IC-47,B,,,EOL,,a",
                                  "2026-02-01,,IC-47,B,,,EOL,,a",
                                  "2026-02-01,Maker,IC-47,B,invalid,,EOL,,a",
                                  "2026-02-01,Maker,IC-47,B,2026-02-10,2026-01-01,EOL,,a",
                                  "2026-02-01,Maker,IC-47,B,,,UNKNOWN,,a",
                                  "2026-02-01,Maker,IC-47,B,,,typo,,a",
                                  "2026-02-01,Maker,IC-47,B,,,EOL,,",
                                  "2026-02-01,Maker,IC-47,B,,,LTB,,a"}) {
        CAPTURE(row);
        const auto r = sweep(p, "N,1," + row + "\n");
        REQUIRE(r.lines.size() == 1);
        CHECK(r.lines[0].severity == ImpactSeverity::Unassessed);
        CHECK_FALSE(r.lines[0].findings.at(0).unresolved_reason.empty());
        CHECK(r.annual_units == 0);
        CHECK(r.affected_projects.empty());
        CHECK(r.json().find("unassessed") != std::string::npos);
    }
    CHECK(sweep(p, "N,1,2026-02-01,Other,IC-47,B,,,EOL,,a\n").lines.empty());
    p[0].lines[0].primary.manufacturer.clear();
    CHECK(sweep(p, eol).lines.at(0).severity == ImpactSeverity::Unassessed);
}

TEST_CASE("Discontinuation notices expose deadlines and distinguish unknown evidence", "[where_used_eol]") {
    const std::string notice = "P,1,2026-01-01,Maker,IC-47,,,,PDN,";
    const Portfolio p{project("a")};
    const auto urgent = sweep(p, notice + ",doc\n");
    CHECK(urgent.lines.at(0).severity == ImpactSeverity::Critical);
    const auto future = sweep(p, notice + "2026-05-01,doc\n");
    CHECK(future.lines.at(0).severity == ImpactSeverity::High);
    CHECK(future.lines[0].findings.at(0).days_to_ltb == 61);
    const auto bad = sweep(p, notice + "bad,doc\n");
    CHECK(bad.lines.at(0).severity == ImpactSeverity::Unassessed);
    CHECK(bad.lines[0].findings.at(0).reported_status == "PDN");
    CHECK(bad.lines[0].findings[0].unresolved_reason == "last_time_buy_date");
    CHECK(bad.markdown().find("last&#95;time&#95;buy&#95;date") != std::string::npos);
}

TEST_CASE("LTB uses calendar days and inclusive urgency boundaries", "[where_used_eol]") {
    struct Deadline { std::string date, tier; int days; };
    for (const auto& d : std::vector<Deadline>{{"2026-02-28", "expired", -1}, {"2026-03-01", "urgent", 0},
            {"2026-03-31", "urgent", 30}, {"2026-04-01", "soon", 31},
            {"2026-05-30", "soon", 90}, {"2026-05-31", "monitor", 91}}) {
        const auto r = sweep({project("a")}, "L,1,2026-01-01,Maker,IC-47,,,,LTB," + d.date + ",notice\n");
        const auto& f = r.lines.at(0).findings.at(0);
        CHECK(f.days_to_ltb == d.days);
        CHECK(f.urgency == d.tier);
        CHECK(r.lines[0].severity == (d.days <= 30 ? ImpactSeverity::Critical : ImpactSeverity::High));
        CHECK(r.html().find(d.tier) != std::string::npos);
        valid_json(r.json());
    }
}

TEST_CASE("Released ECOs preview exact primary and alternate changes and reverse without mutation",
          "[where_used_eol]") {
    auto p = fixture();
    auto extra = p[0].lines[0];
    extra.reference = "U3";
    extra.primary = alternate;
    extra.approved_alternates = {original, spare};
    p[0].lines.push_back(extra);
    const auto plans = stage(p, limits, qualified + eol + eol);
    REQUIRE(plans.size() == 2);
    CHECK(plans[0].project == "a");
    const auto& b = plans[1];
    CHECK(b.baseline_sha256 == WhereUsedIndex::digest(p[0]));
    REQUIRE(b.edits.size() == 2);
    CHECK(b.edits[1].approved_alternate);
    CHECK(b.edits[0].fit == ReplacementFit::DropIn);
    CHECK(b.edits[0].blockers.empty());
    valid_json(b.json());
    const auto proposed = b.preview(p[0]);
    CHECK(proposed.lines.at(0).primary == replacement);
    CHECK(proposed.lines.at(1).primary == original); // DNP
    CHECK(proposed.lines.at(2).primary.mpn == "IC-47-TR");
    CHECK(proposed.lines.at(3).approved_alternates.at(0) == replacement);
    CHECK(p[0].lines[0].primary == original);
    CHECK(b.proposed_sha256 == WhereUsedIndex::digest(proposed));
    const auto restored = b.preview(proposed, true);
    CHECK(WhereUsedIndex::digest(restored) == b.baseline_sha256);
    CHECK_THROWS_AS(b.preview(proposed), std::invalid_argument);
    auto stale = p[0];
    stale.owner = "new owner";
    CHECK_THROWS_AS(b.preview(stale), std::invalid_argument);
    auto bad = b;
    bad.edits[0].before = spare;
    CHECK_THROWS_AS(bad.preview(p[0]), std::invalid_argument);
    bad = b;
    bad.edits[1].before = replacement;
    CHECK_THROWS_AS(bad.preview(p[0]), std::invalid_argument);
    bad = b;
    bad.edits[0].after = spare;
    CHECK_THROWS_AS(bad.preview(p[0]), std::invalid_argument);
    bad = b;
    bad.edits[0].reference = "U9";
    CHECK_THROWS_AS(bad.preview(p[0]), std::invalid_argument);
    std::reverse(p[0].lines.begin(), p[0].lines.end());
    CHECK(stage(p)[1].json() == b.json());
}

TEST_CASE("PCNs retain incompatible locations for review and block a whole project", "[where_used_eol]") {
    auto p = fixture();
    const std::string pcn = "X,1,2026-02-01,Maker,IC-47,,,,PCN_PACKAGE_CHANGE,,pcn\n"
                            "Y,1,2026-02-01,Maker,IC-47,,,,PCN_DIE_SHRINK,,pcn2\n";
    auto extra = p[0].lines[0];
    extra.reference = "U3";
    extra.requirements.pin_signals["1"] = "OUTPUT";
    p[0].lines.push_back(extra);
    const auto r = sweep(p, pcn);
    CHECK(r.lines.size() == 3);
    CHECK(r.lines[0].findings.size() == 2);
    const auto plans = stage(p, limits, pcn + qualified);
    REQUIRE(plans.size() == 2);
    CHECK_FALSE(plans[0].proposed_sha256.empty());
    CHECK(plans[1].proposed_sha256.empty());
    REQUIRE(plans[1].edits.size() == 2);
    CHECK(plans[1].edits[0].fit == ReplacementFit::DropIn);
    CHECK(plans[1].edits[1].fit == ReplacementFit::SchematicRespin);
    CHECK_THROWS_AS(plans[1].preview(p[0]), std::invalid_argument);
    CHECK(plans[1].json().find("schematic_respin") != std::string::npos);
    auto ratings = limits;
    ratings.package = "SO10";
    ratings.courtyard = "larger";
    ratings.footprint = "L10";
    const auto physical = stage(p, ratings, pcn + qualified);
    const auto& e = physical.at(0).edits.at(0);
    CHECK(e.fit == ReplacementFit::FootprintRespin);
    CHECK(e.blockers == std::vector<std::string>{"package", "footprint", "courtyard"});
    CHECK(physical[0].json().find("footprint_respin") != std::string::npos);
    CHECK(stage(p, limits, qualified).empty());
}

TEST_CASE("No physical match bypasses envelope, process, compliance or sourcing gates", "[where_used_eol]") {
    Portfolio p{project("a")};
    auto weak = limits;
    --weak.voltage_mv;
    --weak.current_ma;
    --weak.power_mw;
    ++weak.minimum_c;
    ++weak.tolerance_ppm;
    ++weak.msl;
    --weak.peak_reflow_c;
    weak.rohs = weak.reach = weak.aec_q = false;
    const auto blocked = stage(p, weak);
    CHECK(blocked.at(0).proposed_sha256.empty());
    CHECK(blocked[0].edits.at(0).blockers == std::vector<std::string>{
        "voltage", "current", "power", "temperature", "tolerance", "msl", "reflow", "rohs", "reach", "aec_q"});
    CHECK(stage(p, limits, eol)[0].edits[0].blockers == std::vector<std::string>{"candidate_lifecycle"});
    CHECK(stage(p, {})[0].proposed_sha256.empty());
    p[0].lines[0].approved_alternates = {replacement};
    auto promotion = stage(p).at(0);
    CHECK(promotion.edits.at(0).promoted_alternate == replacement);
    valid_json(promotion.json());
    const auto copy = promotion.preview(p[0]);
    CHECK(copy.lines[0].approved_alternates.empty());
    CHECK(copy.lines[0].primary == replacement);
    const auto original_copy = promotion.preview(copy, true);
    CHECK(original_copy.lines[0].approved_alternates == p[0].lines[0].approved_alternates);
    promotion.edits[0].promoted_alternate = alternate;
    CHECK_THROWS_AS(promotion.preview(p[0]), std::invalid_argument);
    p[0].lines[0].approved_alternates[0].revision = "B";
    CHECK(stage(p)[0].edits[0].blockers == std::vector<std::string>{"duplicate_source"});
}

TEST_CASE("Portfolio outputs escape quoted evidence and table markup", "[where_used_eol]") {
    Portfolio p{project("a")};
    p[0].owner = "<ops>&|[x]";
    auto r = sweep(p, "N,1,2026-01-01,Maker,IC-47,,,,EOL,,\"a,\"\"b\"\"\"\r\n");
    CHECK(r.lines.at(0).findings.at(0).evidence == "a,\"b\"");
    valid_json(r.json());
    CHECK(r.markdown().find("&lt;ops&gt;&amp;&#124;&#91;x&#93;") != std::string::npos);
    CHECK(r.html().find("<ops>") == std::string::npos);
    CHECK(r.html().find("&lt;ops&gt;&amp;") != std::string::npos);
    CHECK(r.markdown().find("sole source") != std::string::npos);
}

TEST_CASE("Malformed and conflicting inputs fail before returning partial results", "[where_used_eol]") {
    auto p = fixture();
    CHECK_THROWS_AS(ObsolescenceImpactAnalyzer::analyze(WhereUsedIndex(p), p, header, "2026-04-31"),
                    std::invalid_argument);
    CHECK_THROWS_AS(sweep(p, "X,1\n"), std::invalid_argument);
    CHECK_THROWS_AS(sweep(p, "X,1a,2026-02-02,Maker,IC-47,,,,ACTIVE,,doc\n"), std::invalid_argument);
    CHECK_THROWS_AS(sweep(p, "X,1,2026-02-02,Maker,IC-47,,,,ACTIVE,,\"a\nb\"\n"), std::invalid_argument);
    CHECK_THROWS_AS(WhereUsedIndex(Portfolio{p[0], p[0]}), std::invalid_argument);
    p[0].lines[0].annual_units = std::numeric_limits<std::int64_t>::max();
    CHECK_THROWS_AS(sweep(p, eol), std::overflow_error);
    p[0].lines[0].annual_units = -1;
    CHECK_THROWS_AS(WhereUsedIndex{p}, std::invalid_argument);
    p = fixture();
    p[0].lines[0].approved_alternates = {{" maker ", "IC-47", "C"}};
    CHECK_THROWS_AS(WhereUsedIndex{p}, std::invalid_argument);
    p = fixture();
    p[0].lines.push_back(p[0].lines[0]);
    CHECK_THROWS_AS(WhereUsedIndex{p}, std::invalid_argument);
    p = fixture();
    p[0].lines[0].primary.mpn.clear();
    CHECK_THROWS_AS(WhereUsedIndex{p}, std::invalid_argument);
}

}  // namespace
