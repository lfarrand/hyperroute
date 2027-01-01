// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/geometry.hpp"

#include <array>
#include <compare>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

enum class WatchEvidence { Unverified, SolverVerified, DatasheetCited };

struct ReviewCitation {
    std::string file;
    unsigned page = 0;
};

// Project-local identity. Preserve case in electrical names and keep fields
// separate so separators in a hierarchical net cannot alias another target.
struct HazardKey {
    std::string kind, net, ref, layer;
    auto operator<=>(const HazardKey&) const = default;
};

struct PillSilence {
    std::string geometry_fingerprint;
    std::optional<std::uint64_t> until_revision;
    std::optional<std::string> session;
};
using PillMemory = std::map<HazardKey, PillSilence>;

struct WatchAdvisory {
    std::string rule, object, net, note;
    Vec2 location;  // micrometres, like all Vec2 and Box values below
    bool critical = false;
    WatchEvidence evidence = WatchEvidence::Unverified;
    double confidence = 0;
    ReviewCitation citation;
    // Estimated old / target loop inductance at fixed stackup and return geometry.
    std::optional<double> improvement_ratio;
    // Supply a local, material geometry ID, independent of prose and board
    // revision. If absent, submit uses the location on a 50 um grid.
    std::string layer = {}, geometry_fingerprint = {};
    bool advisory_only = false;
    HazardKey fingerprint() const;
};

struct WatchPreferences {
    std::uint64_t debounce_ms = 250;
    double min_confidence = 0.9;
    double decoupling_target_mm = 2;
    double hot_exclusion_mm = 5;
    double clearance_warning_mm = 0.05;
    std::vector<std::string> disabled_rules;
};

struct WatchBadge {
    std::size_t critical_count = 0, advisory_count = 0, suppressed_count = 0;
    bool stale_revision = false;
};

struct WatchReport {
    std::uint64_t revision = 0;
    WatchBadge badge;
    std::vector<WatchAdvisory> advisories;
};

// The controller lives on the editor thread. Move a pass to a worker, then
// return it to the editor for publication. No callbacks into the editor.
inline constexpr std::size_t max_watch_pills = 3;

class AiWatchController {
    struct Finding {
        Box bounds;
        WatchAdvisory advisory;
        bool operator<(const Finding& other) const;
    };
    struct Mute {
        std::string rule, object;
        std::optional<std::uint64_t> until;
    };

public:
    class Pass {
        friend class AiWatchController;
        Pass(std::uint64_t revision, Box dirty, std::stop_token stop, WatchPreferences preferences);
        std::uint64_t revision_;
        Box dirty_;
        std::stop_token stop_;
        WatchPreferences preferences_;
        std::set<Finding> findings_;
        std::size_t limit_ = max_watch_pills;

    public:
        Pass(Pass&&) = default;
        bool cancelled() const { return stop_.stop_requested(); }
        std::uint64_t revision() const { return revision_; }
        Box dirty() const { return dirty_; }

        // Supply every dependency intersecting dirty(), including unchanged
        // partners. Evidence labels are assigned only by trusted host checks.
        // A view can reduce the shared display limit for this pass.
        void limit_pills(std::size_t count);
        void submit(Box bounds, WatchAdvisory advisory);
        void decoupling(std::string capacitor, std::string vdd_pin, Vec2 cap, Vec2 pin);
        void return_path(std::string net, Vec2 start, Vec2 end, Box ground_void, bool high_speed);
        void thermal(std::string hot, std::string sensitive, Vec2 source, Vec2 victim);
        void clearance(std::string object, Vec2 at, double previous_mm, double current_mm,
                       double required_mm);
    };

    explicit AiWatchController(WatchPreferences preferences = {}, PillMemory memory = {},
                               std::string session = {});
    // Call on pointer capture/release, even for a drag with no new edits.
    bool set_dragging(bool dragging, std::uint64_t now_ms);
    // Dirty covers both old and new geometry. All times are host logical milliseconds.
    bool edit(std::uint64_t revision, std::uint64_t now_ms, Box dirty);
    std::optional<Pass> begin_pass(std::uint64_t now_ms, bool immediate = false);
    bool publish(Pass&& pass);
    // Empty object matches the whole rule. No expiry means dismissal.
    void mute(std::string rule, std::string object = {},
              std::optional<std::uint64_t> until_ms = {});
    // Full evidence for explicit review and export. Only inline_pills feeds
    // the passive overlay. Replace the entire overlay on each read.
    WatchReport report(std::uint64_t now_ms) const;

    std::vector<WatchAdvisory> inline_pills(std::uint64_t now_ms) const;
    void dismiss(const WatchAdvisory& pill);
    void snooze(const WatchAdvisory& pill, std::optional<std::uint64_t> until_revision = {},
                bool this_session_only = false);
    void clear_silence(const HazardKey& key);
    // Store with project memory and restore with a fresh session identifier.
    const PillMemory& pill_memory() const { return memory_; }

private:
    WatchPreferences preferences_;
    PillMemory memory_;
    std::string session_;
    bool dragging_ = false;
    std::optional<std::uint64_t> latest_;
    std::uint64_t published_ = 0, edited_ms_ = 0;
    Box dirty_;
    std::optional<std::stop_source> active_;
    std::set<Finding> findings_;
    std::vector<Mute> mutes_;
    std::vector<WatchAdvisory> ranked_;
    std::size_t limit_ = max_watch_pills;
    bool suppressed(const WatchAdvisory& a, std::uint64_t now_ms) const;
};

struct ReviewFinding {
    std::string severity, object, net, note;
};

struct ReviewDelta {
    std::string object, metric, unit;
    double before = 0, after = 0;
};

struct ReviewCheck {
    std::string name, detail;
    bool passed = false;
};

struct ReviewLedgerEntry {
    std::string event, previous_sha256, sha256;
};

struct DesignReviewInput {
    std::string board, revision_sha256, notes, baseline_sha256;
    std::vector<ReviewFinding> red_team;
    WatchReport watch;
    std::vector<ReviewDelta> parasitic_deltas, thermal_deltas;
    std::vector<ReviewCheck> preflight;
    std::vector<ReviewCitation> citations;
    std::vector<ReviewLedgerEntry> ledger;

    void append_event(std::string event);
};

// Host owns the keys. Sign the 64 lowercase ASCII bytes of the manifest digest.
// A signer must throw on failure. Supplying a verifier requires a signed pack.
using ReviewSignature = std::array<unsigned char, 64>;
using ReviewSigner = std::function<ReviewSignature(std::string_view)>;
using ReviewVerifier = std::function<bool(std::string_view, const ReviewSignature&)>;

struct AiWatchReviewPack {
    std::string html, markdown, json, manifest, manifest_sha256;
    std::optional<ReviewSignature> signature;
    const std::string& to_json() const { return json; }
};

// Throws std::invalid_argument for invalid metadata, evidence, numbers or ledger.
AiWatchReviewPack export_design_review_pack(const DesignReviewInput& input,
                                          const ReviewSigner& sign = {});
bool verify_design_review_pack(const AiWatchReviewPack& pack, const ReviewVerifier& verify = {});

}  // namespace kr
