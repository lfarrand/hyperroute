// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr::ai_house {

enum class Safety { Allowed, Blocked, Unchecked };
// Local hard DRC/safety evaluator receives the effective key and all its
// values together. Only an explicit Allowed releases a preference.
using Check = std::function<Safety(std::string_view, const std::vector<std::string>&)>;
struct Preference {
    Safety safety = Safety::Unchecked;
    std::vector<std::string> values; // Empty when blocked or unchecked.
    std::string rationale; // Includes scope, .hrstyle.json and exact field.
};
using Playbook = std::map<std::string, Preference>;
// Missing file = nullopt. Strict schema_version plus string or nonempty
// string-list fields. Project replaces the complete user field before checks.
Playbook playbook(std::optional<std::string_view> user, std::optional<std::string_view> project,
                  const Check& check);

enum class Feedback { Reject, Tweak };
enum class Dimension { TraceWidth, PinDistance };
struct GhostEdit {
    Feedback feedback;
    Dimension dimension;
    std::string target; // Stable net, or part and pin pair.
    std::int64_t proposed_nm;
    std::optional<std::int64_t> chosen_nm; // Required for a manual tweak only.
};
// A reject excludes only the exact proposal. A tweak records the chosen
// preference. Neither changes a board or bypasses the host's DRC.
class IntentEdit {
public:
    const std::string& preview() const { return after_; }
    void apply() const;
    void undo() const;
private:
    friend IntentEdit capture(const std::filesystem::path&, const GhostEdit&);
    IntentEdit() = default;
    std::filesystem::path file_;
    std::optional<std::string> before_;
    std::string after_;
};
// Preview an append to project/.hrintent.json. Apply and undo compare the
// expected bytes under a writer lock and atomically replace or remove the file.
IntentEdit capture(const std::filesystem::path& project, const GhostEdit&);

struct BoardJump {
    std::int64_t x_nm, y_nm;
    std::string layer, refdes, net;
    bool operator==(const BoardJump&) const = default;
};
struct NetState {
    BoardJump at;
    std::optional<std::int64_t> impedance_mohm, thermal_margin_mc, drc_margin_nm;
    std::optional<std::string> return_path; // Empty = verified break, nullopt = unknown.
    bool operator==(const NetState&) const = default;
};
using Snapshot = std::map<std::string, NetState>; // Stable routed feature ID.
enum class Change { Added, Removed, Moved, Impedance, ReturnChanged, ReturnBroken,
                    ThermalMargin, DrcMargin };
struct Impact {
    std::string id;
    Change change;
    BoardJump jump; // After, except for removals (before).
    std::optional<std::int64_t> delta; // After minus before in the field's units.
    bool operator==(const Impact&) const = default;
};
struct Brief {
    std::string before_sha256, after_sha256;
    Snapshot before, after; // Inspect exact evidence by Impact::id.
    std::vector<Impact> changes;
    bool operator==(const Brief&) const = default;
};
// Default project JSON has schema_version and a "nets" object keyed by ID.
// Each value has the BoardJump fields (refdes optional) and any measured
// NetState fields by name. Supply a trusted local decoder for native boards.
Snapshot decode_snapshot(std::string_view);
using Decode = std::function<Snapshot(std::string_view)>;
Brief impact_brief(std::string_view before, std::string_view after, const Decode& = decode_snapshot);
// POSIX Git worktree root. Full commit IDs only, no revision expressions,
// checkout, lazy fetch, text conversion, shell or network transports.
Brief git_brief(const std::filesystem::path& repository, std::string_view before_commit,
                std::string_view after_commit, std::string_view relative_file,
                const Decode& = decode_snapshot);

} // namespace kr::ai_house
