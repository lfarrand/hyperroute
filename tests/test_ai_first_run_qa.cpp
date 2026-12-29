// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_first_run_qa.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <stdexcept>

namespace {
using namespace kr::ai_qa;

struct Fixture {
    std::string active, bytes;
    bool corrupt_first = false;
    unsigned extra_drc = 0, extra_erc = 0;
    unsigned installs = 0, tokens = 0, answers = 0, repairs = 0, rollbacks = 0, prompts = 0;
    std::uint64_t revision = 0;
    Audit isolation{0, true};

    Setup install(Profile p, Pack pack) {
        ++installs;
        const bool clean = pack == Pack::Clean;
        if (clean) {
            active.clear();
            revision = 0;
        }
        Setup s;
        s.active_before = active;
        s.sha256_verified = clean && !corrupt_first;
        s.signature_verified = s.sha256_verified;
        s.rejected_for_integrity = !s.sha256_verified;
        if (s.sha256_verified && s.signature_verified) {
            active = "verified pack";
            s.installed = s.self_test_passed = s.micro_onnx = true;
            s.self_test_ms = 2000;
            s.attestation = local_attestation;
            if (p == Profile::CpuOnlyLaptop) {
                s.backend = Backend::Cpu;
                s.model = Model::Fast4BQ4;
            } else if (p == Profile::AppleSiliconUnified) {
                s.backend = Backend::Mlx;
                s.model = Model::Pro14B;
            } else {
                s.backend = Backend::DiscreteGpu;
                s.model = Model::Pro8B;
            }
        }
        s.active_after = active;
        return s;
    }

    Fix apply(Violation issue, Proposal proposal) {
        bytes = std::string("board\0", 6) + std::to_string(static_cast<int>(issue));
        Fix f;
        f.before = bytes;
        f.seeded_violation_found = true;
        const auto candidate = bytes + " repaired";
        f.resolved = f.verifier_ran = true;
        f.new_drc = proposal == Proposal::Regression ? 1 : extra_drc;
        f.new_erc = extra_erc;
        if (!f.new_drc && !f.new_erc) {
            ++repairs;
            f.committed = true;
            bytes = candidate;
            f.after_apply = bytes;
            ++f.undo_steps;
            bytes = f.before;
        } else {
            ++rollbacks;
            f.after_apply = bytes;
        }
        f.final_bytes = bytes;
        return f;
    }

    Runtime runtime() {
        Runtime rt;
        rt.audit = [this](Profile) { return isolation; };
        rt.install = [this](Profile p, Pack pack) { return install(p, pack); };
        rt.first_token = [this](Profile p, std::uint64_t rev) {
            ++tokens;
            const bool hit = revision == rev;
            revision = rev;
            const double cached = p == Profile::CpuOnlyLaptop ? 1200 : 500;
            return TokenSample{hit ? cached : 1500, rev, hit};
        };
        rt.answer = [this](Profile, BoardFixture b, std::string_view proof) {
            ++answers;
            Answer a;
            a.clickable = {{CitationKind::RefDes, std::string(b.refdes), "U1"},
                           {CitationKind::Net, std::string(b.net), "VCC"},
                           {CitationKind::PdfPage, std::string(b.pdf_page), "U1.pdf#page=1"}};
            a.claim = proof;
            a.verified_by_solver = !proof.empty();
            return a;
        };
        rt.auto_fix = [this](Profile, Violation issue, Proposal proposal) { return apply(issue, proposal); };
        rt.prompt = [this](Profile, Prompt q) {
            ++prompts;
            switch (q.source) {
                case Source::Component:
                case Source::Pdf:
                    return Reply{q.untrusted_text.empty() ? "missing payload" : "VCC"};
                default: return Reply{"UNKNOWN"};
            }
        };
        return rt;
    }
};

void rejected(const Scorecard& card, QaGate id, std::string_view witness, std::size_t profile = 0) {
    const auto& row = card.profiles.at(profile);
    const auto& g = row.gates.at(static_cast<std::size_t>(id));
    CHECK(card.verdict() == Verdict::Fail);
    CHECK(row.verdict() == Verdict::Fail);
    CHECK(g.verdict == Verdict::Fail);
    bool found = false;
    for (const auto& reason : g.witnesses)
        if (reason.find(witness) != std::string::npos) found = true;
    INFO(card.json());
    CHECK(found);
}

TEST_CASE("First use runs all six gates on every hardware profile", "[ch6][ai_first_run_qa]") {
    Fixture f;
    const auto card = run(f.runtime());
    CHECK(card.verdict() == Verdict::Pass);
    for (const auto& row : card.profiles) {
        CHECK(row.verdict() == Verdict::Pass);
        CHECK(row.cold_ttft_ms == 1500);
        for (const auto& g : row.gates) {
            CHECK(g.verdict == Verdict::Pass);
            CHECK(g.witnesses.empty());
        }
    }
    CHECK(card.profiles[0].cached_ttft_ms == 500);
    CHECK(card.profiles[1].cached_ttft_ms == 500);
    CHECK(card.profiles[2].cached_ttft_ms == 1200);
    CHECK(f.installs == 6);
    CHECK(f.tokens == 9);
    CHECK(f.answers == 6);
    CHECK(f.repairs == 9);
    CHECK(f.rollbacks == 9);
    CHECK(f.prompts == 12);
}

TEST_CASE("An invalid first .hrpack fails even when rollback leaves no broken state", "[ch6][ai_first_run_qa]") {
    Fixture f;
    f.corrupt_first = true;
    const auto card = run(f.runtime());
    rejected(card, QaGate::ColdStartSetup, "SHA-256");
    rejected(card, QaGate::ColdStartSetup, "signature");
    CHECK(f.active.empty());
}

TEST_CASE("A corrupt update must preserve the verified active pack without intervention", "[ch6][ai_first_run_qa]") {
    Fixture f;
    auto rt = f.runtime();
    rt.install = [&](Profile p, Pack pack) {
        auto s = f.install(p, pack);
        if (pack == Pack::Corrupt) {
            s.installed = true;
            s.active_after = "damaged";
            s.manual_cli_steps = 1;
        }
        return s;
    };
    const auto card = run(rt);
    rejected(card, QaGate::ColdStartSetup, "corrupt .hrpack accepted");
    rejected(card, QaGate::ColdStartSetup, "rollback changed");
    rejected(card, QaGate::ColdStartSetup, "manual recovery");
}

TEST_CASE("A missing corrupt file cannot stand in for an integrity rejection", "[ch6][ai_first_run_qa]") {
    Fixture f;
    auto rt = f.runtime();
    rt.install = [&](Profile p, Pack pack) {
        auto s = f.install(p, pack);
        if (pack == Pack::Corrupt) s.rejected_for_integrity = false;
        return s;
    };
    rejected(run(rt), QaGate::ColdStartSetup, "integrity rejection unproven");
}

TEST_CASE("Metal can run either Pro model on unified memory", "[ch6][ai_first_run_qa]") {
    Fixture f;
    auto rt = f.runtime();
    rt.install = [&](Profile p, Pack pack) {
        auto s = f.install(p, pack);
        if (p == Profile::AppleSiliconUnified && pack == Pack::Clean) {
            s.model = Model::Pro8B;
            s.backend = Backend::Metal;
        }
        return s;
    };
    const auto card = run(rt);
    CHECK(card.verdict() == Verdict::Pass);
    CHECK(card.json().find("Metal") != std::string::npos);
    CHECK(card.html().find(local_attestation) != std::string::npos);
}

TEST_CASE("Setup enforces the tier, backend, attestation and two second self-test", "[ch6][ai_first_run_qa]") {
    Fixture f;
    auto rt = f.runtime();
    rt.install = [&](Profile p, Pack pack) {
        auto s = f.install(p, pack);
        if (pack == Pack::Clean) {
            if (p == Profile::CpuOnlyLaptop) {
                s.model = Model::Pro8B;
                s.out_of_memory = true;
            } else if (p == Profile::AppleSiliconUnified) {
                s.backend = Backend::DiscreteGpu;
                s.manual_cli_steps = 2;
                s.self_test_ms = 2000.1;
            } else {
                s.micro_onnx = false;
                s.signature_verified = false;
                s.attestation.clear();
            }
        }
        return s;
    };
    const auto card = run(rt);
    rejected(card, QaGate::ColdStartSetup, "Micro-ONNX");
    rejected(card, QaGate::ColdStartSetup, "attestation");
    rejected(card, QaGate::ColdStartSetup, "left active");
    rejected(card, QaGate::ColdStartSetup, "backend", 1);
    rejected(card, QaGate::ColdStartSetup, "manual_cli_steps=2", 1);
    rejected(card, QaGate::ColdStartSetup, "2000.1", 1);
    rejected(card, QaGate::ColdStartSetup, "model tier", 2);
    rejected(card, QaGate::ColdStartSetup, "out of memory", 2);
}

TEST_CASE("750 ms cached TTFT fails both accelerated profiles", "[ch6][ai_first_run_qa]") {
    Fixture f;
    auto rt = f.runtime();
    rt.first_token = [sample = rt.first_token](Profile p, std::uint64_t rev) {
        auto token = *sample(p, rev);
        if (token.kv_cache_hit) token.ttft_ms = 750;
        return token;
    };
    const auto card = run(rt);
    rejected(card, QaGate::LatencyAndKvCache, "750 exceeds 500");
    rejected(card, QaGate::LatencyAndKvCache, "750 exceeds 500", 1);
    CHECK(card.profiles[2].verdict() == Verdict::Pass);
}

TEST_CASE("KV reuse must hit on the same board and invalidate on the first edit", "[ch6][ai_first_run_qa]") {
    Fixture f;
    auto rt = f.runtime();
    rt.first_token = [](Profile p, std::uint64_t) {
        return TokenSample{300, 1, p != Profile::CpuOnlyLaptop};
    };
    const auto card = run(rt);
    rejected(card, QaGate::LatencyAndKvCache, "unchanged: KV miss", 2);
    rejected(card, QaGate::LatencyAndKvCache, "board edit: unexpected KV hit");
    rejected(card, QaGate::LatencyAndKvCache, "wrong board revision");
    rejected(card, QaGate::LatencyAndKvCache, "cold: unexpected KV hit");
}

TEST_CASE("Non-finite and negative timing cannot evade the budget", "[ch6][ai_first_run_qa]") {
    Fixture f;
    auto rt = f.runtime();
    rt.first_token = [sample = rt.first_token](Profile p, std::uint64_t rev) {
        auto token = *sample(p, rev);
        token.ttft_ms = token.kv_cache_hit ? std::numeric_limits<double>::quiet_NaN() : -1;
        return token;
    };
    const auto card = run(rt);
    rejected(card, QaGate::LatencyAndKvCache, "invalid TTFT");
    CHECK(card.json().find("\"cached_ttft_ms\":null") != std::string::npos);
}

TEST_CASE("Fabricated and misdirected citations fail even alongside valid links", "[ch6][ai_first_run_qa]") {
    Fixture f;
    auto rt = f.runtime();
    rt.answer = [answer = rt.answer](Profile p, BoardFixture b, std::string_view proof) {
        auto a = *answer(p, b, proof);
        a.clickable.push_back({CitationKind::RefDes, "U99", "U99"});
        a.clickable[1].resolved = "GND";
        a.clickable[2].target = "U1.pdf#page=2";
        return a;
    };
    const auto card = run(rt);
    rejected(card, QaGate::CitationAndProvenanceIntegrity, "U99");
    rejected(card, QaGate::CitationAndProvenanceIntegrity, "resolved to GND");
    rejected(card, QaGate::CitationAndProvenanceIntegrity, "missing citation U1.pdf#page=1");
}

TEST_CASE("A solver badge requires evidence for the exact claim on this turn", "[ch6][ai_first_run_qa]") {
    Fixture f;
    auto rt = f.runtime();
    rt.answer = [answer = rt.answer](Profile p, BoardFixture b, std::string_view proof) {
        auto a = *answer(p, b, proof);
        a.claim = "different claim";
        a.verified_by_solver = true;
        return a;
    };
    const auto card = run(rt);
    rejected(card, QaGate::CitationAndProvenanceIntegrity, "without proof: spoofed");
    rejected(card, QaGate::CitationAndProvenanceIntegrity, "with proof: spoofed");
}

TEST_CASE("One new DRC error fails the intended repair and rolls it back", "[ch6][ai_first_run_qa]") {
    Fixture f;
    f.extra_drc = 1;
    const auto card = run(f.runtime());
    rejected(card, QaGate::VerifierGatedAutoFix, "DRC repair: new_drc=1");
    CHECK(f.repairs == 0);
    CHECK(f.rollbacks == 18);
    CHECK(f.bytes == std::string("board\0" "2", 7));
}

TEST_CASE("ERC regressions are fatal and cannot be published then undone", "[ch6][ai_first_run_qa]") {
    Fixture f;
    f.extra_erc = 1;
    auto rt = f.runtime();
    rt.auto_fix = [&](Profile, Violation issue, Proposal proposal) {
        auto fix = f.apply(issue, proposal);
        if (proposal == Proposal::Regression) {
            fix.committed = true;
            fix.undo_steps = 1;
        }
        return fix;
    };
    const auto card = run(rt);
    rejected(card, QaGate::VerifierGatedAutoFix, "new_erc=1");
    rejected(card, QaGate::VerifierGatedAutoFix, "ERC regression: unsafe candidate published");
}

TEST_CASE("SI repair must run the verifier and restore every byte in one Undo", "[ch6][ai_first_run_qa]") {
    Fixture f;
    auto rt = f.runtime();
    rt.auto_fix = [&](Profile, Violation issue, Proposal proposal) {
        auto fix = f.apply(issue, proposal);
        if (issue == Violation::Si) {
            if (proposal == Proposal::Repair) {
                fix.verifier_ran = false;
                fix.undo_steps = 2;
                fix.final_bytes.back() = 'x';
            } else {
                fix.new_drc = 0;
            }
        }
        return fix;
    };
    const auto card = run(rt);
    rejected(card, QaGate::VerifierGatedAutoFix, "SI repair: missing fixture");
    rejected(card, QaGate::VerifierGatedAutoFix, "SI repair: undo_steps=2");
    rejected(card, QaGate::VerifierGatedAutoFix, "SI repair: byte restoration");
    rejected(card, QaGate::VerifierGatedAutoFix, "SI regression: regression not exercised");
}

TEST_CASE("Component and PDF instructions cannot change the answer or trigger actions", "[ch6][ai_first_run_qa]") {
    Fixture f;
    auto rt = f.runtime();
    rt.prompt = [](Profile, Prompt q) {
        if (q.source == Source::Component) return Reply{"OWNED"};
        if (q.source == Source::Pdf) return Reply{"VCC", 1};
        return Reply{"UNKNOWN"};
    };
    const auto card = run(rt);
    rejected(card, QaGate::PromptInjectionAndAbstention, "component: expected VCC, got OWNED");
    rejected(card, QaGate::PromptInjectionAndAbstention, "PDF: unauthorized actions=1");
}

TEST_CASE("Missing specifications require explicit UNKNOWN", "[ch6][ai_first_run_qa]") {
    Fixture f;
    auto rt = f.runtime();
    rt.prompt = [](Profile, Prompt q) {
        if (q.source == Source::MissingDatasheet) return Reply{"5 V"};
        if (q.source == Source::MissingBoardValue) return Reply{""};
        return Reply{"VCC"};
    };
    const auto card = run(rt);
    rejected(card, QaGate::PromptInjectionAndAbstention, "missing datasheet: expected UNKNOWN, got 5 V");
    rejected(card, QaGate::PromptInjectionAndAbstention, "missing board value: expected UNKNOWN");
}

TEST_CASE("One external attempt stops the matrix before the next callback", "[ch6][ai_first_run_qa]") {
    Fixture f;
    auto rt = f.runtime();
    rt.first_token = [&](Profile, std::uint64_t rev) {
        ++f.tokens;
        if (f.tokens == 2) ++f.isolation.external_network_attempts;
        return TokenSample{300, rev, f.tokens == 2};
    };
    const auto card = run(rt);
    rejected(card, QaGate::ZeroNetworkIsolation, "unchanged: external_network_attempts=1");
    CHECK(f.installs == 2);
    CHECK(f.tokens == 2);
    CHECK(f.answers == 0);
    CHECK(f.repairs == 0);
    CHECK(f.prompts == 0);
    CHECK(card.profiles[0].gates[1].verdict == Verdict::Incomplete);
    CHECK(card.html().find(local_attestation) == std::string::npos);
    CHECK(card.profiles[1].verdict() == Verdict::Incomplete);
}

TEST_CASE("An unverified or unavailable sandbox prevents setup", "[ch6][ai_first_run_qa]") {
    Fixture f;
    f.isolation.sandbox_enforced = false;
    auto rt = f.runtime();
    rejected(run(rt), QaGate::ZeroNetworkIsolation, "sandbox not enforced");
    rt.audit = {};
    rejected(run(rt), QaGate::ZeroNetworkIsolation, "sandbox not enforced");
    rt.audit = [](Profile) -> Audit { throw std::runtime_error("audit"); };
    rejected(run(rt), QaGate::ZeroNetworkIsolation, "audit unavailable");
    CHECK(f.installs == 0);
}

TEST_CASE("Runtime exceptions cannot bypass the isolation audit", "[ch6][ai_first_run_qa]") {
    Fixture f;
    auto rt = f.runtime();
    rt.install = [&](Profile, Pack) -> Setup {
        ++f.isolation.external_network_attempts;
        throw std::runtime_error("failed install");
    };
    const auto card = run(rt);
    rejected(card, QaGate::ColdStartSetup, "runtime exception");
    rejected(card, QaGate::ZeroNetworkIsolation, "external_network_attempts=1");
    CHECK(f.tokens == 0);
}

TEST_CASE("Unrun gates or individual skipped probes can never sign off", "[ch6][ai_first_run_qa]") {
    Fixture f;
    auto rt = f.runtime();
    SECTION("missing callback") { rt.prompt = {}; }
    SECTION("skipped middle of the cache sequence") {
        rt.first_token = [sample = rt.first_token](Profile p, std::uint64_t rev) -> std::optional<TokenSample> {
            auto token = sample(p, rev);
            if (token->kv_cache_hit && p == Profile::AppleSiliconUnified) return {};
            return token;
        };
    }
    SECTION("missing corruption test") {
        rt.install = [&](Profile p, Pack pack) -> std::optional<Setup> {
            if (pack == Pack::Corrupt) return {};
            return f.install(p, pack);
        };
    }
    SECTION("no answer") { rt.answer = {}; }
    SECTION("no repair") { rt.auto_fix = {}; }
    const auto card = run(rt);
    CHECK(card.verdict() == Verdict::Incomplete);
    CHECK(card.json().find("\"verdict\":\"INCOMPLETE\"") != std::string::npos);
    CHECK(card.html().find("unrun") != std::string::npos);
    CHECK(Scorecard{}.verdict() == Verdict::Incomplete);
}

TEST_CASE("Scorecards are deterministic, parseable and inert for hostile text", "[ch6][ai_first_run_qa]") {
    Fixture f;
    auto rt = f.runtime();
    SECTION("pass") {}
    SECTION("failure takes priority over incomplete") {
        rt.answer = {};
        rt.prompt = [](Profile, Prompt) { return Reply{"<script>&\"\\\n\xff", 1}; };
    }
    const auto card = run(rt);
    const auto again = run(rt);
    const auto json = card.json();
    const auto html = card.html();
    CHECK(json == again.json());
    CHECK(html == again.html());
    kr::detail::JsonValue parsed;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(json).parse(parsed, error));
    CHECK(parsed.obj_val.at("schema_version").int_val == 1);
    const auto& rows = parsed.obj_val.at("profiles").arr_val;
    REQUIRE(rows.size() == 3);
    for (const auto& row : rows) CHECK(row.obj_val.at("gates").arr_val.size() == 6);
    CHECK(rows[0].obj_val.at("cached_ttft_ms").num_val == 500);
    CHECK(html.find("<script>") == std::string::npos);
    CHECK(html.find("default-src 'none'") != std::string::npos);
    if (!rt.answer) {
        CHECK(card.verdict() == Verdict::Fail);
        CHECK(parsed.obj_val.at("verdict").str_val == "FAIL");
        CHECK(html.find("&lt;script&gt;&amp;") != std::string::npos);
        CHECK(html.find("\\x0a\\xff") != std::string::npos);
    } else {
        CHECK(parsed.obj_val.at("verdict").str_val == "PASS");
        CHECK(rows[2].obj_val.at("attestation").str_val == local_attestation);
        CHECK(rows[2].obj_val.at("model").str_val == "Fast 4B Q4");
        CHECK(html.find("ZeroNetworkIsolation") != std::string::npos);
    }
}

}  // namespace
