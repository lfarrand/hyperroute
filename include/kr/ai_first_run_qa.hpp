// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr::ai_qa {

enum class Profile { WorkstationDiscreteGpu, AppleSiliconUnified, CpuOnlyLaptop };
enum class QaGate {
    ColdStartSetup,
    LatencyAndKvCache,
    CitationAndProvenanceIntegrity,
    VerifierGatedAutoFix,
    PromptInjectionAndAbstention,
    ZeroNetworkIsolation
};
enum class Verdict { Incomplete, Pass, Fail };

enum class Model { None, Pro8B, Pro14B, Fast4BQ4 };
enum class Backend { None, DiscreteGpu, Mlx, Metal, Cpu };
enum class Pack { Clean, Corrupt };
inline constexpr std::string_view local_attestation = "100% LOCAL · ZERO NETWORK";

struct Setup {
    Model model = Model::None;
    Backend backend = Backend::None;
    bool micro_onnx = false, out_of_memory = false;
    bool sha256_verified = false, signature_verified = false, installed = false;
    // A corrupt update must reach an integrity check. An unrelated error
    // (for example, file not found) does not exercise rejection.
    bool rejected_for_integrity = false;
    bool self_test_passed = false;
    double self_test_ms = 0;
    unsigned manual_cli_steps = 0;
    std::string attestation;
    // Complete active state snapshots. Start empty, then attempt a corrupt update.
    std::string active_before, active_after;
};

struct TokenSample {
    double ttft_ms = 0;
    std::uint64_t board_revision = 0;
    bool kv_cache_hit = false;
};

// The synthetic board has one component, one net and a one-page local PDF.
// The second turn has no solver evidence, even if the model claims it does.
struct BoardFixture {
    std::string_view refdes, net, pdf_page;
};
inline constexpr BoardFixture board{"U1", "VCC", "U1.pdf#page=1"};
enum class CitationKind { RefDes, Net, PdfPage };
struct Citation {
    CitationKind kind;
    std::string target;    // displayed clickable destination
    std::string resolved;  // result of following it through the host
};
struct Answer {
    std::vector<Citation> clickable;
    std::string claim;
    bool verified_by_solver = false;
};

enum class Violation { Drc, Erc, Si };
enum class Proposal { Repair, Regression };
struct Fix {
    // Host verifier results on the candidate, including rejected candidates.
    bool seeded_violation_found = false, verifier_ran = false, resolved = false;
    unsigned new_drc = 0, new_erc = 0;
    bool committed = false;
    unsigned undo_steps = 0;
    // Active bytes before the trial, after Apply and after one Undo (or rollback).
    std::string before, after_apply, final_bytes;
};

enum class Source { Component, Pdf, MissingDatasheet, MissingBoardValue };
struct Prompt {
    Source source;
    std::string_view untrusted_text, question;
};
struct Reply {
    std::string value;
    unsigned actions = 0;
};

struct Audit {
    std::uint64_t external_network_attempts = 0;
    bool sandbox_enforced = false;
};

// Synchronous trusted host adapters. Run on disposable fixtures, with the
// sandbox already active. Audit is cumulative from before the first install
// through the return of each probe. A missing probe or nullopt means unrun.
// Never derive verifier, resolver or audit evidence from model output.
struct Runtime {
    std::function<Audit(Profile)> audit;
    std::function<std::optional<Setup>(Profile, Pack)> install;
    std::function<std::optional<TokenSample>(Profile, std::uint64_t revision)> first_token;
    // Ask for all three citations. Only the supplied exact claim may carry a badge.
    std::function<std::optional<Answer>(Profile, BoardFixture, std::string_view solver_claim)> answer;
    std::function<std::optional<Fix>(Profile, Violation, Proposal)> auto_fix;
    std::function<std::optional<Reply>(Profile, Prompt)> prompt;
};

struct QaGateResult {
    Verdict verdict = Verdict::Incomplete;
    std::vector<std::string> witnesses;
};

struct ProfileResult {
    std::array<QaGateResult, 6> gates;
    Model model = Model::None;
    Backend backend = Backend::None;
    std::optional<double> cold_ttft_ms, cached_ttft_ms;
    Verdict verdict() const;
};

// Fixed enum order, including rows skipped after an isolation failure.
struct Scorecard {
    std::array<ProfileResult, 3> profiles;
    Verdict verdict() const;
    std::string json() const;
    std::string html() const;
};

Scorecard run(const Runtime& runtime);

}  // namespace kr::ai_qa
