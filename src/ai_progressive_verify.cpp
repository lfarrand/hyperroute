// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_progressive_verify.hpp"

#include <chrono>
#include <cmath>
#include <memory>
#include <utility>

namespace kr::ai_progressive {
namespace {

bool valid(const Draft& draft, const Proof& proof) {
    if (!proof.passed || proof.drc_violations != 0 || !std::isfinite(proof.cost)) return false;
    if ((draft.rf || draft.high_speed) && !proof.z0_ohm) return false;
    if (draft.power && !proof.drop_mv) return false;
    return (!proof.z0_ohm || (std::isfinite(*proof.z0_ohm) && *proof.z0_ohm > 0)) &&
           (!proof.drop_mv || (std::isfinite(*proof.drop_mv) && *proof.drop_mv >= 0));
}

Result verify(Draft draft, const DeepReview& review, const Check& check, std::stop_token stop) {
    Result out{Stage::Retracted, draft.candidate, {}, false, "Review rejected or unavailable"};
    if (stop.stop_requested() || !review || !check || draft.candidate.empty()) return out;
    const auto decision = review(draft, stop);
    if (!decision.accepted || stop.stop_requested()) return out;
    out.proof = check(draft, stop);
    out.reason = "Solver proof failed or incomplete";
    if (!valid(draft, *out.proof) || stop.stop_requested()) return out;

    if (decision.alternative && *decision.alternative != draft.candidate) {
        draft.candidate = *decision.alternative;
        if (draft.candidate.empty()) return out;
        const auto alternative = check(draft, stop);
        if (!valid(draft, alternative)) {
            out.reason = "Alternative failed verification";
            out.candidate = draft.candidate;
            out.proof = alternative;
            return out;
        }
        if (alternative.cost < out.proof->cost) {
            out.candidate = draft.candidate;
            out.proof = alternative;
            out.stage = Stage::Revised;
        }
    }
    if (out.stage != Stage::Revised) out.stage = Stage::Verified;
    out.reason.clear();
    out.apply_allowed = draft.edit;
    return out;
}

} // namespace

Verification::Verification(Draft draft, const Queue& enqueue, DeepReview review, Check check)
    : revision_(draft.revision), result_{Stage::Draft, draft.candidate, {}, false, {}} {
    // Even a low-risk edit needs proof. A confident read-only answer can stay Draft.
    if (!draft.edit && !draft.uncertain && !draft.power && !draft.rf && !draft.high_speed) return;
    auto task = std::make_shared<std::packaged_task<Result()>>(
        [draft = std::move(draft), review = std::move(review), check = std::move(check),
         token = stop_.get_token()]() mutable { return verify(std::move(draft), review, check, token); });
    pending_ = task->get_future();
    try {
        enqueue([task] { (*task)(); });
    } catch (const std::exception& e) {
        stop_.request_stop();
        result_.stage = Stage::Retracted;
        result_.reason = e.what();
    }
}

Verification::~Verification() { stop_.request_stop(); }

void Verification::cancel() {
    if (result_.stage != Stage::Draft && result_.stage != Stage::Checking) return;
    result_.stage = Stage::Cancelled;
    stop_.request_stop();
}

void Verification::board_changed(std::uint64_t revision) {
    if (revision == revision_ || result_.stage == Stage::Cancelled || result_.stage == Stage::Retracted) return;
    result_.stage = Stage::StaleBoard;
    result_.apply_allowed = false;
    stop_.request_stop();
}

void Verification::poll(std::uint64_t revision) {
    board_changed(revision);
    if (!pending_.valid()) return;
    if (result_.stage == Stage::Draft) {
        result_.stage = Stage::Checking;
        return;
    }
    if (result_.stage != Stage::Checking ||
        pending_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    try {
        result_ = pending_.get();
    } catch (const std::exception& e) {
        result_.stage = Stage::Retracted;
        result_.reason = e.what();
    }
}

} // namespace kr::ai_progressive
