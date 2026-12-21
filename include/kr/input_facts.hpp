// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <map>
#include <string>
#include <vector>

namespace kr {

// A reader must account for each required fact. An empty set of objects can be
// complete (for example, a single-layer board with no vias).
enum class InputFact { Units, Layers, Geometry, Outline, Nets, Spans, Locks, Rules, Fills, Materials };
enum class InputState { Absent, Unknown, Unsupported, Supplied, Defaulted };
enum class InputOperation { Inspect, Connectivity, Thermal, Route };

struct InputIssue {
    InputFact fact;
    InputState state;
    std::string object;
    std::string message;
    bool operator==(const InputIssue&) const = default;
};

struct InputSource {
    std::string name;
    std::string sha256;
    std::string scope;
};

struct InputFacts {
    unsigned version = 1;
    InputSource source;
    std::string unit;
    bool y_down = false;
    double precision_um = 0;
    std::map<InputFact, InputState> states;
    std::vector<InputIssue> issues;
    // Record a supplement only after the reader has applied it to the model.
    std::vector<InputSource> supplements;
};

struct InputEligibility {
    std::vector<InputIssue> reasons;
    bool allowed() const { return reasons.empty(); }
};

const char* refusal_code(InputFact fact);
InputEligibility eligibility(const InputFacts& input, InputOperation operation);

// Charge sizes before decompression, allocation or expansion of references.
// A container reader must also check the actual size against the declared size.
struct InputBudget {
    std::size_t bytes = 256u << 20;
    std::size_t members = 65536;
    std::size_t primitives = 4000000;
    void member(std::size_t declared, std::size_t available);
    void expand(std::size_t count, std::size_t per_object);
};

}  // namespace kr
