// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/kicad_pcb.hpp"

#include <functional>
#include <memory>
#include <set>
#include <stop_token>
#include <string>
#include <vector>

namespace kr {

// Supply file contents. The runner never receives the path of the working board.
struct ZoneRefillInput {
    std::string board, project, rules;
};

struct ZoneRefillOutput {
    std::string board, drc_json;
};

enum class ZoneCheck { Saved, Refill };
using ZoneRefillRunner = std::function<ZoneRefillOutput(ZoneRefillInput, ZoneCheck, std::stop_token)>;
ZoneRefillRunner kicad_zone_runner(std::string executable = "kicad-cli");

struct ZoneFillView {
    // Each polygon gives the zone UUID, layer, vertices and KiCad island flag.
    std::vector<KiCadFilledPolygon> polygons;
    std::set<std::string> thermal_contacts;  // zone, layer and pad at each thermal connection
    std::multiset<std::string> opens, violations;
};

// Check the exact input bytes, including boards with no copper zones to refill.
ZoneFillView check_saved_board(const ZoneRefillInput& input, const ZoneRefillRunner& runner);

enum class ZoneRefillStatus { Incomplete, Cancelled, Fault, Verified };

class ZoneRefillResult {
public:
    ZoneRefillStatus status() const;
    const std::string& reason() const { return reason_; }
    const ZoneFillView& saved() const { return saved_; }
    const ZoneFillView& refilled() const { return refilled_; }
    const std::set<std::string>& changed_zones() const { return changed_; }
    const std::vector<std::string>& faults() const { return faults_; }

private:
    friend class ZoneRefillJob;
    friend class ZoneRefillPreview;
    explicit ZoneRefillResult(std::stop_token token) : token_(token) {}
    std::stop_token token_;
    ZoneRefillStatus status_ = ZoneRefillStatus::Incomplete;
    std::string reason_;
    ZoneFillView saved_, refilled_;
    std::set<std::string> changed_;
    std::vector<std::string> faults_;
    std::shared_ptr<const KiCadPcb> candidate_;
};

class ZoneRefillJob {
public:
    // This can run on a worker thread. It has no reference to the editor.
    ZoneRefillResult run(const ZoneRefillRunner& runner) const;

private:
    friend class ZoneRefillPreview;
    ZoneRefillJob(ZoneRefillInput input, std::stop_token token);
    ZoneRefillInput input_;
    std::stop_token token_;
};

// Use the controller on the editor thread. Each edit or new job cancels the old job.
class ZoneRefillPreview {
public:
    explicit ZoneRefillPreview(ZoneRefillInput input);
    ZoneRefillPreview(const ZoneRefillPreview&) = delete;
    ZoneRefillPreview& operator=(const ZoneRefillPreview&) = delete;

    // Call this after each copper, outline or rule change, including a project change.
    void edit(ZoneRefillInput input);
    bool stale() const { return stale_; }
    const std::vector<std::string>& affected_zones() const { return affected_; }
    // Use saved_bytes only for display and file operations.
    const std::string& saved_bytes() const { return board_->raw_text; }
    const std::string& project_bytes() const { return project_; }
    const std::string& rule_bytes() const { return rules_; }
    const KiCadPcb* electrical_board() const { return stale_ ? nullptr : board_.get(); }

    ZoneRefillJob begin();
    void cancel();
    bool apply(const ZoneRefillResult& result);
    bool undo();

private:
    std::shared_ptr<const KiCadPcb> board_, prior_;
    std::string project_, rules_;
    std::vector<std::string> affected_, prior_affected_;
    bool stale_ = true, prior_stale_ = true;
    std::stop_source active_{std::nostopstate};
};

}  // namespace kr
