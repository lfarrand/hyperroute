// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_design_review_room.hpp"
#include "kr/input_sha256.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <future>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace {
using namespace kr::ai_design;
using std::string;
using std::to_string;

const Revision live{"copper A", "sheet A", "image A"};
const Anchor at{"F.Cu", "U1", "VCC", 11, -8};
const string contract = R"({
"schema_version":1,
"requirements":[
{"id":"volts","metric":"voltage_mv","object":"VCC","limit":3300},
{"id":"drop","metric":"max_ir_drop_mv","object":"VCC","limit":50},
{"id":"ripple","metric":"max_ripple_mv","object":"VCC","limit":12},
{"id":"load","metric":"max_current_ma","object":"VCC","limit":500},
{"id":"creep","metric":"min_creepage_nm","object":"HV","limit":3000000,"standard":"IEC60664-1","working_mv":240000},
{"id":"gap","metric":"min_clearance_nm","object":"HV","limit":2000000,"standard":"IEC60664-1","working_mv":240000},
{"id":"tj","metric":"max_junction_mc","object":"U1","limit":95000},
{"id":"case","metric":"max_case_mc","object":"U1","limit":70000},
{"id":"ambient","metric":"max_ambient_mc","object":"U1","limit":40000},
{"id":"zone","metric":"keepout","object":"RF","excluded_nets":["VCC","CLK"],"layers":["F.Cu","B.Cu"],"polygon_nm":[[0,0],[12000,12000]]},
{"id":"quiet","metric":"quiet_analog","object":"ADC","excluded_nets":["VCC"],"layers":["F.Cu"],"polygon_nm":[[0,0],[10000,0],[10000,10000],[0,10000]]},
{"id":"mux","metric":"pinmux","object":"U1.2","expected":"UART_RX"},
{"id":"order","metric":"min_sequence_us","object":"VCC:PLL","limit":200},
{"id":"boot","metric":"boot_polarity","object":"U1.1","expected":"low"}
]})";
string replace(string s, const string& from, const string& to) {
    s.replace(s.find(from), from.size(), to);
    return s;
}

Reading measure(const Revision& rev, const Requirement& r) {
    Reading sample{at, r.limit, r.expected, std::vector<CopperSpan>{}};
    if (rev.board == "fixed") return sample;
    sample.value = r.metric == Metric::MinCreepageNm || r.metric == Metric::MinClearanceNm ||
                           r.metric == Metric::MinSequenceUs
                       ? r.limit - 1
                       : r.limit + 1;
    sample.state = r.metric == Metric::BootPolarity ? "high" : "GPIO";
    sample.copper->push_back({at, {-1000, 5000}, {14000, 5000}});
    return sample;
}
CopyChecks copies() {
    return {
        [](std::string_view id, string& board) {
            board = "fixed";
            return "fix/" + string(id);
        },
        [](const Revision& copy) -> std::optional<unsigned> { return copy.board == "fixed" ? 0 : 1; }};
}

TEST_CASE("Canonical intent round trips all engineering domains and rejects partial loads") {
    auto c = IntentContract::author(contract);
    auto json = c.json();
    REQUIRE(c.pins().size() == 14);
    CHECK(json.starts_with("{\"requirements\":[\n  {\"id\":\"ambient\""));
    CHECK(json.find("[\"CLK\",\"VCC\"]") != string::npos);
    CHECK(IntentContract::parse(json).json() == json);
    auto grammar = IntentContract::gbnf();
    CHECK(grammar.find(R"(\"metric\":\"max_ir_drop_mv\")") != string::npos);
    CHECK(grammar.find("pos ::= [1-9]") != string::npos);
    for (auto& s :
         std::vector<string>{"keep it cool",
                             "good clearance",
                             contract + "!",
                             replace(contract, "\"schema_version\":1", "\"schema_version\":2"),
                             replace(contract, "\"volts\"", "\"drop\""),
                             replace(contract, "\"limit\":50", "\"limit\":0"),
                             replace(contract, "\"limit\":50", "\"limit\":-2"),
                             replace(contract, "\"limit\":50", "\"limit\":0.5"),
                             replace(contract, "\"limit\":50", "\"limit\":\"good clearance\""),
                             replace(contract, "\"limit\":50", "\"limit\":50,\"limit\":51"),
                             replace(contract, "\"limit\":50", "\"limit\":50,\"note\":true"),
                             replace(contract, "\"limit\":50", "\"quantity\":50"),
                             replace(contract, "\"working_mv\":240000", "\"working_mv\":0"),
                             replace(contract, "max_case_mc", "max_case"),
                             replace(contract, "UART_RX", "keep it cool"),
                             replace(contract, "\"low\"", "\"maybe\""),
                             replace(contract, "[\"VCC\",\"CLK\"]", "[]"),
                             replace(contract, "[\"VCC\",\"CLK\"]", "[\"CLK\",\"CLK\"]"),
                             replace(contract, "[12000,12000]", "[0,12000]"),
                             replace(contract, "[12000,12000]", "[2000000000,1]"),
                             replace(contract, "[12000,12000]", "[1]"),
                             replace(contract, "[10000,0],[10000,10000]", "[10000,10000],[10000,0]"),
                             R"({"requirements":[],"schema_version":1})"}) {
        REQUIRE_THROWS_AS(IntentContract::parse(s), std::invalid_argument);
        REQUIRE_THROWS_AS(IntentContract::author(s), std::invalid_argument);
    }
}

TEST_CASE("Watch measures each pin, gates proposed copies and never passes absent telemetry") {
    auto c = IntentContract::parse(contract);
    auto report = check_intent(c, live, measure, copies());
    auto pass = check_intent(c, {"fixed", "sheet A", "image A"}, measure);
    auto missing = check_intent(c, live, {});
    REQUIRE(report.size() == c.pins().size());
    for (auto& [id, v] : report) {
        REQUIRE(v.assessment == Assessment::Drift);
        REQUIRE(v.pill);
        auto& p = *v.pill;
        CHECK(p.requirement_id == id);
        CHECK(p.object == c.pins().at(id).object);
        CHECK(p.measured != p.limit);
        CHECK(p.anchor.x_um == 11);
        CHECK(p.anchor.net == "VCC");
        REQUIRE(p.fix);
        CHECK(p.fix->zero_drc_verified);
        CHECK(p.fix->before_sha256 == kr::input_sha256("copper A"));
        CHECK(p.fix->after_sha256 == kr::input_sha256("fixed"));
        CHECK(pass.at(id).assessment == Assessment::Pass);
        CHECK(missing.at(id).assessment == Assessment::Unassessed);
        CHECK_FALSE(missing.at(id).pill);
        CHECK(v.verification_sha256 != pass.at(id).verification_sha256);
    }
    CHECK(live.board == "copper A");
    CHECK(report.at("creep").pill->measured == "2999999");
    CHECK(report.at("drop").pill->limit == "50");
    CHECK(report.at("boot").pill->measured == "high");
    auto gated = [&](const CopyChecks& checks) {
        auto results = check_intent(c, live, measure, checks);
        for (auto& [id, v] : results)
            CHECK_FALSE(v.pill->fix);
    };
    auto checks = copies();
    checks.drc = [](auto&) { return 2; };
    gated(checks);
    checks.drc = [](auto&) { return std::optional<unsigned>{}; };
    gated(checks);
    checks = copies();
    checks.propose = [](auto, string& b) {
        b = "still broken";
        return "fix";
    };
    gated(checks);
    checks.propose = [](auto, string&) { return "noop"; };
    gated(checks);
    gated({});
    REQUIRE_THROWS_AS(check_intent(c, {}, measure), std::invalid_argument);
}

TEST_CASE("Mismatched or invalid telemetry cannot authorize a pin") {
    auto c = IntentContract::parse(contract);
    auto wrong = check_intent(c, live, [](auto&, const Requirement& r) {
        return Reading{{"F.Cu", "U2", "VDD", 0, 0}, r.limit, "unknown", {}};
    });
    CHECK(wrong.at("volts").assessment == Assessment::Unassessed);
    CHECK(wrong.at("tj").assessment == Assessment::Unassessed);
    CHECK(wrong.at("boot").assessment == Assessment::Unassessed);
    auto readings = check_intent(c, live, [](auto&, const Requirement& r) {
        return Reading{at, r.metric == Metric::MaxJunctionMc ? -300000 : 0, {}, {}};
    });
    CHECK(readings.at("tj").assessment == Assessment::Unassessed);
    CHECK(readings.at("drop").assessment == Assessment::Pass);
    CHECK(readings.at("volts").assessment == Assessment::Drift);
}

TEST_CASE("Quiet zones distinguish containment, touching, irrelevant spans and incomplete geometry") {
    auto c = IntentContract::parse(contract);
    auto check = [&](CopperSpan span) {
        return check_intent(
            c, live, [&](auto&, auto&) { return Reading{at, -1, {}, std::vector<CopperSpan>{span}}; });
    };
    CHECK(check({at, {100, 100}, {100, 100}}).at("quiet").assessment == Assessment::Drift);
    CHECK(check({at, {-1, -1}, {0, 0}}).at("zone").assessment == Assessment::Drift);
    CHECK(check({at, {-1, -1}, {-2, 10}}).at("zone").assessment == Assessment::Pass);
    auto other = at;
    other.net = "GND";
    CHECK(check({other, {1, 1}, {2, 2}}).at("quiet").assessment == Assessment::Pass);
    other = at;
    other.layer = "B.Cu";
    CHECK(check({other, {1, 1}, {2, 2}}).at("quiet").assessment == Assessment::Pass);
    std::vector<CopperSpan> spans{{at, {1, 1}, {2, 2}}, {other, {2, 2}, {3, 3}}};
    auto both = [&] {
        return check_intent(c, live, [&](auto&, auto&) { return Reading{at, {}, {}, spans}; })
            .at("zone");
    };
    auto first = both();
    REQUIRE(first.pill);
    CHECK(first.pill->anchor.layer == "B.Cu");
    CHECK(first.pill->measured == "2");
    std::reverse(spans.begin(), spans.end());
    CHECK(both().verification_sha256 == first.verification_sha256);
    auto incomplete = check({at, {1, 1}, {2000000000, 1}});
    CHECK(incomplete.at("quiet").assessment == Assessment::Unassessed);
    CHECK(incomplete.at("drop").assessment == Assessment::Unassessed);
    CHECK(incomplete.at("order").assessment == Assessment::Drift);
    CHECK(incomplete.at("mux").assessment == Assessment::Unassessed);
}

TEST_CASE("ECO tracks removed, added and revised pins including old and new subject bindings") {
    EcoRevision a{live,
                  IntentContract::parse(contract),
                  {{"trace", {"A", {"VCC"}}}},
                  {{"U1", {"A", {}}}, {"deleted", {"A", {"HV"}}}},
                  {}};
    auto b = a;
    b.revision = {"fixed", "sheet B", "image B"};
    b.layout.at("trace") = {"B", {"CLK"}};
    b.schematic.erase("deleted");
    b.schematic["new"] = {"B", {"U1.1"}};
    b.contract = IntentContract::parse(
        replace(replace(contract, "\"volts\"", "\"volts2\""), "\"limit\":50", "\"limit\":45"));
    auto log = eco_changelog(a, b, measure);
    CHECK(log == eco_changelog(a, b, measure));
    CHECK(eco_changelog(a, a, measure).empty());
    REQUIRE(log.size() == 7);
    CHECK(log[0].domain == "layout");
    CHECK(log[0].verification.contains("zone"));
    auto& proofs = log[0].verification;
    CHECK(proofs.at("drop").first != proofs.at("drop").second);
    CHECK(proofs.at("volts").second.empty());
    CHECK(proofs.at("volts2").first.empty());
    CHECK(log[1].verification.contains("creep"));
    CHECK(log[2].verification.contains("boot"));
    CHECK(log[3].domain == "firmware");
    CHECK(log[4].domain == "contract");
}
} // namespace

namespace {
using Samples = std::vector<ReviewEvidence>;
std::optional<Samples> engine(const Revision& rev, EngineCheck check) {
    bool min = check == EngineCheck::AgedMlccPf || check == EngineCheck::ElectrolyticLifeHours ||
               check == EngineCheck::PadSpacingUm || check == EngineCheck::AvailableUnits ||
               check == EngineCheck::SequenceUs || check == EngineCheck::TestPointCoveragePermille;
    int limit = min ? 1 : 0;
    int value = rev.board == "fixed" ? limit : 1 - limit;
    return Samples{{"U1", at, value, limit, {{-100, 30, 100, -30}}, {-30, 10, 11, -5, 40}}};
}
const string drop = "power.ir_drop_mv/U1";
const string boot = "fw.boot_conflict/U1";

TEST_CASE("Four specialist passes use typed limits and require grounded, unique local evidence") {
    ReviewRoom room;
    REQUIRE_THROWS_AS(room.export_packet(), std::logic_error);
    REQUIRE_THROWS_AS(room.evaluate(live, {}), std::invalid_argument);
    room.evaluate(live, engine, copies());
    REQUIRE(room.findings().size() == 20);
    for (auto& pass : room.passes()) {
        REQUIRE(pass.assessed == 5);
        CHECK(pass.unassessed.empty());
        CHECK(pass.sha256.size() == 64);
    }
    std::array<unsigned, 4> counts{};
    for (auto& [id, f] : room.findings()) {
        ++counts[static_cast<unsigned>(f.specialist)];
        CHECK_FALSE(f.engine_check_id.empty());
        CHECK(f.evidence.anchor.valid());
        CHECK(f.evidence.measured != f.evidence.limit);
        REQUIRE(f.fix);
        CHECK(f.fix->before_sha256 == live.board_sha256());
    }
    for (auto n : counts)
        CHECK(n == 5);
    auto previous = room.export_packet();
    auto reject = [&](auto alter) {
        ReviewEngine bad = [&](auto& rev, auto check) {
            auto values = engine(rev, check);
            alter(values->front());
            return values;
        };
        CHECK_THROWS_AS(room.evaluate(live, bad), std::invalid_argument);
        CHECK(room.verify_packet(previous));
    };
    reject([](auto& e) { e.anchor = {}; });
    reject([](auto& e) { e.object_id = " "; });
    reject([](auto& e) { e.measured.reset(); });
    reject([](auto& e) { e.limit.reset(); });
    reject([](auto& e) { e.measured = -2; });
    reject([](auto& e) { e.measured = 2; });
    ReviewEngine duplicates = [](auto& rev, auto check) {
        auto values = engine(rev, check);
        values->push_back(values->front());
        return values;
    };
    REQUIRE_THROWS_AS(room.evaluate(live, duplicates), std::invalid_argument);
    room.evaluate(live, [](auto&, auto) { return std::optional<Samples>{}; });
    CHECK(room.findings().empty());
    for (auto& pass : room.passes())
        CHECK(pass.unassessed.size() == 5);
    CHECK(room.export_packet().html.find("si.return_gap_um") != string::npos);
    room.evaluate({"fixed", "sheet", "firmware"}, engine);
    CHECK(room.findings().empty());
}

TEST_CASE("Triage rechecks copies, records withdrawals and invalidates stale board and scope waivers") {
    ReviewRoom room;
    room.evaluate(live, engine);
    REQUIRE_THROWS_AS(room.triage(drop, Triage::AcceptGhostFix), std::invalid_argument);
    REQUIRE_THROWS_AS(room.triage("absent", Triage::Defer), std::out_of_range);
    auto waive = Triage::WaiveWithRationale;
    REQUIRE_THROWS_AS(room.triage(drop, waive, "reviewer", "now", "   "), std::invalid_argument);
    REQUIRE_THROWS_AS(room.triage(drop, waive, "", "now", "reason"), std::invalid_argument);
    REQUIRE_THROWS_AS(room.triage(drop, waive, "reviewer", "", "reason"), std::invalid_argument);
    REQUIRE(room.audit().empty());
    room.evaluate(live, engine, copies());
    room.triage(drop, Triage::AcceptGhostFix);
    room.triage(boot, Triage::Defer);
    room.evaluate(live, engine, copies());
    CHECK(room.findings().at(drop).triage == Triage::AcceptGhostFix);
    CHECK(room.findings().at(boot).triage == Triage::Defer);
    room.evaluate(live, engine);
    CHECK(room.findings().at(drop).triage == Triage::Open);
    room.triage(boot, waive, "R", "2026-12-30T10:00Z", "strap verified");
    room.triage(boot, Triage::Open);
    CHECK(room.audit().back().waiver == WaiverState::Withdrawn);
    for (auto revision : std::vector<Revision>{{"B", live.schematic, live.firmware},
                                               {live.board, "B", live.firmware},
                                               {live.board, live.schematic, "B"},
                                               live}) {
        room.evaluate(live, engine);
        room.triage(drop, waive, "R", "2026-12-30T10:01Z", "sample only");
        CHECK(room.audit().back().board_sha256 == live.board_sha256());
        CHECK(room.audit().back().scope_sha256 == room.findings().at(drop).scope_sha256);
        room.evaluate(live, engine);
        CHECK(room.findings().at(drop).waiver == WaiverState::Active);
        if (revision.digest() == live.digest()) {
            room.evaluate(revision, [](auto& rev, auto check) {
                auto v = engine(rev, check);
                v->front().anchor.x_um++;
                return v;
            });
        } else
            room.evaluate(revision, engine);
        CHECK(room.findings().at(drop).waiver == WaiverState::StaleInvalidated);
        CHECK(room.findings().at(drop).triage == Triage::Open);
        CHECK(room.audit().back().waiver == WaiverState::StaleInvalidated);
    }
    room.triage(drop, waive, "R", "T", "exception");
    room.evaluate({"fixed", "S", "F"}, engine);
    CHECK(room.findings().empty());
    CHECK(room.audit().back().waiver == WaiverState::StaleInvalidated);
    room.evaluate(live, engine);
    CHECK(room.findings().at(drop).triage == Triage::Open);
}

TEST_CASE("A clean DRC alone cannot certify an absent or failing recheck") {
    for (int i = 0; i < 3; ++i) {
        ReviewRoom room;
        room.evaluate(
            live,
            [i](const Revision& rev, EngineCheck check) -> std::optional<Samples> {
                if (rev.board == "fixed") {
                    if (i == 0) return {};
                    if (i == 1) return Samples{};
                }
                return engine(live, check);
            },
            copies());
        CHECK_FALSE(room.findings().at(drop).fix);
    }
}

void validate_pdf(const string& pdf) {
    REQUIRE(pdf.starts_with("%PDF-1.4\n%"));
    REQUIRE(pdf.ends_with("%%EOF\n"));
    REQUIRE(pdf.find("Waiver audit") != string::npos);
    REQUIRE(pdf.find("Findings") != string::npos);
    auto xref = std::stoull(pdf.substr(pdf.rfind("startxref\n") + 10));
    REQUIRE(pdf.substr(xref, 5) == "xref\n");
    std::istringstream input(pdf.substr(xref + 5));
    size_t first, count;
    REQUIRE(bool(input >> first >> count));
    REQUIRE(first == 0);
    REQUIRE(count >= 6);
    for (size_t i = 0; i < count; ++i) {
        size_t offset, generation;
        char flag;
        REQUIRE(bool(input >> offset >> generation >> flag));
        if (i == 0) {
            CHECK(flag == 'f');
            CHECK(generation == 65535);
            continue;
        }
        CHECK(flag == 'n');
        CHECK(generation == 0);
        CHECK(pdf.compare(offset, to_string(i).size() + 6, to_string(i) + " 0 obj") == 0);
    }
    string trailer;
    input >> trailer;
    CHECK(trailer == "trailer");
    size_t pos = 0;
    while ((pos = pdf.find("/Length ", pos)) != string::npos) {
        auto length = std::stoull(pdf.substr(pos + 8));
        pos = pdf.find("stream\n", pos) + 7;
        CHECK(pdf.substr(pos + length, 9) == "endstream");
    }
}

TEST_CASE(
    "Air-gapped packet escapes metadata and binds every artifact and signature to the live room") {
    ReviewRoom room;
    room.evaluate(live, engine, copies());
    for (auto& [id, f] : room.findings()) {
        room.triage(id, Triage::WaiveWithRationale, "R (1)\\", "2026-12-30",
                    "<script src=https://x> & http://x");
    }
    auto p = room.export_packet();
    CHECK(p.state == "unsigned_dry_run");
    CHECK_FALSE(p.signature);
    CHECK(room.verify_packet(p));
    CHECK(p.html.find("http://") == string::npos);
    CHECK(p.html.find("https://") == string::npos);
    CHECK(p.html.find("<script") == string::npos);
    CHECK(p.html.find("<svg") != string::npos);
    CHECK(p.html.find("SPICE") != string::npos);
    CHECK(p.html.find("Board crop") != string::npos);
    CHECK(p.html.find("default-src 'none'") != string::npos);
    CHECK(p.html.find("&lt;script") != string::npos);
    validate_pdf(p.pdf);
    CHECK(p.pdf.find("/Count 1 ") == string::npos);
    CHECK(p.pdf.find("R \\(1\\)\\\\") != string::npos);
    CHECK(p.manifest_sha256 == kr::input_sha256(p.manifest));
    for (auto& pass : room.passes())
        CHECK(p.manifest.find(pass.sha256) != string::npos);
    for (auto& digest : {kr::input_sha256(p.html), kr::input_sha256(p.pdf), live.board_sha256()})
        CHECK(p.manifest.find(digest) != string::npos);
    for (auto field : {&SignOffPacket::html, &SignOffPacket::pdf, &SignOffPacket::state,
                       &SignOffPacket::manifest, &SignOffPacket::manifest_sha256}) {
        auto corrupt = p;
        (corrupt.*field) += '!';
        CHECK_FALSE(room.verify_packet(corrupt));
    }

    // Test the host envelope boundary. No private key material in the room.
    string signed_bytes;
    kr::ReviewSignature signature{};
    signature[2] = 37;
    auto signed_packet = room.export_packet([&](std::string_view bytes) {
        signed_bytes = bytes;
        return signature;
    });
    auto verify = [&](std::string_view bytes, const kr::ReviewSignature& s) {
        return s == signature && bytes == signed_bytes;
    };
    CHECK(signed_packet.state == "signed");
    CHECK(signed_packet.manifest.find("Ed25519") != string::npos);
    CHECK(signed_bytes == signed_packet.manifest_sha256);
    CHECK(room.verify_packet(signed_packet, verify));
    CHECK_FALSE(room.verify_packet(signed_packet));
    CHECK_FALSE(room.verify_packet(p, verify));
    signed_packet.signature->at(0)++;
    CHECK_FALSE(room.verify_packet(signed_packet, verify));
    room.triage(boot, Triage::Defer);
    CHECK_FALSE(room.verify_packet(p));
}

TEST_CASE("Independent concurrent revisions and reversed input orders produce identical bytes") {
    auto run = [](bool reverse) {
        auto c = IntentContract::parse(contract);
        ReviewRoom room;
        room.evaluate(
            live,
            [reverse](const Revision& rev, EngineCheck check) {
                auto v = engine(rev, check);
                auto other = v->front();
                other.object_id = "U2";
                other.crop_um.clear();
                other.spice_mv.clear();
                v->push_back(other);
                if (reverse) std::reverse(v->begin(), v->end());
                return v;
            },
            copies());
        room.triage(drop, Triage::WaiveWithRationale, "R", "T", "test");
        auto p = room.export_packet();
        return std::array{c.json(),   check_intent(c, live, measure).at("drop").verification_sha256,
                          p.html,     p.pdf,
                          p.manifest, p.manifest_sha256};
    };
    auto serial = run(false);
    std::vector<std::future<decltype(serial)>> workers;
    for (int i = 0; i < 4; ++i)
        workers.push_back(std::async(std::launch::async, run, i % 2 != 0));
    for (auto& worker : workers)
        CHECK(serial == worker.get());
}
} // namespace
