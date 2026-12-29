// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/engine_activity.hpp"

#include <chrono>
#include <filesystem>
#include <functional>

namespace kr::activity {

// Supplied by the host, never read from a project. Python is the trusted interpreter.
struct AdvisorFile {
    std::filesystem::path path;
    std::string sha256, license;
    int version = 1;
};

struct AdvisorManifest {
    std::filesystem::path python;
    AdvisorFile runtime, memory, model, tokenizer;
};

// The inspector binds this export and its read grants to the selected footprint.
// The revision file digest is distinct from the item 409 input manifest.
struct CircuitSelection {
    Selection selected;
    std::filesystem::path project, library, facts, revision;
    std::string revision_sha256;
    std::vector<std::string> refs, allow_read;
    std::vector<std::filesystem::path> exclude_projects;
    bool operator==(const CircuitSelection&) const = default;
};

struct CircuitAdvice {
    enum class Verdict { unknown, verified };
    Verdict verdict = Verdict::unknown;
    std::string reason;
    std::vector<std::string> sources;  // Current selection, then the approved correction.
    std::string explanation, without_example, check, refute_if;
    std::vector<std::string> prerequisites;
};

struct AnswerHost;
class AnswerReview;

class CircuitAdvisorBridge {
public:
    explicit CircuitAdvisorBridge(AdvisorManifest manifest);
    static AnswerReview answer(const Inspector& inspector, const AnswerHost& host);
    // Off by default through Inspector. Read a fresh host snapshot before and after
    // the blocking comparison. A missing snapshot means consent was withdrawn.
    using Current = std::function<std::optional<CircuitSelection>()>;
    CircuitAdvice explain(const Inspector& inspector, CircuitSelection selection,
                          const Current& current,
                          std::chrono::milliseconds timeout = std::chrono::seconds(12)) const;

private:
    AdvisorManifest manifest_;
};

}  // namespace kr::activity
