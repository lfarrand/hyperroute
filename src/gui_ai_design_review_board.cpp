// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_ai_design_review_board.hpp"
#include "kr/input_sha256.hpp"

#include <algorithm>
#include <array>
#include <stdexcept>
#include <string>

namespace kr::gui_ai {
namespace {
using Action = Signoff::Action;
bool blank(std::string_view s) {
    return s.find_first_not_of(" \t\r\n\v\f") == s.npos;
}
std::string jstr(std::string_view s) {
    constexpr char hex[] = "0123456789abcdef";
    std::string out = "\"";
    for (const unsigned char ch : s) {
        if (ch == '"') out += "\\\"";
        else if (ch == '\\') out += "\\\\";
        else if (ch == '\b') out += "\\b";
        else if (ch == '\f') out += "\\f";
        else if (ch == '\n') out += "\\n";
        else if (ch == '\r') out += "\\r";
        else if (ch == '\t') out += "\\t";
        else if (ch < 32) {
            out += "\\u00";
            out += hex[ch >> 4];
            out += hex[ch & 15];
        } else {
            out += static_cast<char>(ch);
        }
    }
    return out + '"';
}
} // namespace

DesignReviewBoard::DesignReviewBoard(std::string bytes, Check check) : check_(std::move(check)) {
    refresh(std::move(bytes));
}

DesignReviewBoard::Snapshot DesignReviewBoard::evaluate(std::string bytes) const {
    Snapshot next;
    next.board = std::move(bytes);
    next.sha = input_sha256(next.board);
    next.cursor = state_.cursor;
    for (std::size_t i = 0; i < next.domains.size(); ++i) {
        auto& domain = next.domains[i];
        domain.checks = check_(static_cast<ReviewDomain>(i), next.board);
        if (domain.checks.empty()) throw std::invalid_argument("missing domain proof");
        std::ranges::sort(domain.checks, {}, &ReviewCheckpoint::id);
        const auto& old = state_.domains[i];
        std::string previous;
        for (const auto& c : domain.checks) {
            if (blank(c.id) || c.id == previous || blank(c.proof) || blank(c.solver) ||
                blank(c.targets.layer) || blank(c.targets.sheet) || blank(c.targets.reference) ||
                c.affected_sha256.size() != 64 ||
                c.affected_sha256.find_first_not_of("0123456789abcdef") != std::string::npos)
                throw std::invalid_argument("invalid review checkpoint");
            previous = c.id;
            // Carry a signature only over identical evidence. Once removed,
            // reverting copper in a later revision cannot revive it.
            auto it = std::ranges::lower_bound(old.checks, c.id, {}, &ReviewCheckpoint::id);
            domain.decisions.push_back(
                it != old.checks.end() && *it == c ? old.decisions[it - old.checks.begin()] : Signoff{});
        }
        if (domain.checks != old.checks) next.cursor = std::min(next.cursor, i);
    }
    return next;
}

void DesignReviewBoard::refresh(std::string bytes) {
    state_ = evaluate(std::move(bytes));
    history_.clear();
}

std::optional<ReviewDomain> DesignReviewBoard::current() const {
    if (state_.cursor == review_titles.size()) return {};
    return static_cast<ReviewDomain>(state_.cursor);
}

const std::vector<ReviewCheckpoint>& DesignReviewBoard::checkpoints(ReviewDomain d) const {
    return state_.domains.at(static_cast<std::size_t>(d)).checks;
}

std::optional<std::size_t> DesignReviewBoard::find(std::string_view id) const {
    if (!current()) return {};
    const auto& list = checkpoints(*current());
    auto it = std::ranges::find(list, id, &ReviewCheckpoint::id);
    if (it == list.end()) return {};
    return it - list.begin();
}

bool DesignReviewBoard::accept(std::string_view id) {
    auto index = find(id);
    if (!index) return false;
    auto& domain = state_.domains[state_.cursor];
    if (domain.checks[*index].hard_error) return false;
    domain.decisions[*index] = {Action::Accept, {}, state_.sha, domain.checks[*index].affected_sha256};
    return true;
}

bool DesignReviewBoard::waive_with_reason(std::string_view id, std::string rationale,
                                          std::string_view board_sha256, std::string_view affected_sha256) {
    auto index = find(id);
    if (!index || blank(rationale) || board_sha256 != state_.sha) return false;
    auto& domain = state_.domains[state_.cursor];
    const auto& c = domain.checks[*index];
    if (!c.hard_error || c.affected_sha256 != affected_sha256) return false;
    domain.decisions[*index] = {Action::WaiveWithReason, std::move(rationale), state_.sha, c.affected_sha256};
    return true;
}

bool DesignReviewBoard::apply_ghost_fix(std::string_view id, const GhostFix& edit) {
    auto index = find(id);
    if (!index || !edit) return false;
    const auto& original = checkpoints(*current())[*index];
    if (!original.hard_error) return false;
    auto draft = state_.board;
    edit(draft, original);
    if (draft == state_.board) return false;
    auto next = evaluate(std::move(draft));
    auto& domain = next.domains[state_.cursor];
    auto it = std::ranges::find(domain.checks, id, &ReviewCheckpoint::id);
    if (it == domain.checks.end() || it->hard_error) return false;
    domain.decisions[it - domain.checks.begin()] = {Action::ApplyGhostFix, {}, next.sha, it->affected_sha256};
    history_.push_back(std::move(state_));
    state_ = std::move(next);
    return true;
}

bool DesignReviewBoard::undo() {
    if (history_.empty()) return false;
    // Reversing geometry must not revive a waiver invalidated by the edit.
    auto& prior = history_.back();
    for (std::size_t i = 0; i < prior.domains.size(); ++i) {
        auto& domain = prior.domains[i];
        for (std::size_t j = 0; j < domain.checks.size(); ++j) {
            if (domain.decisions[j].action != Action::WaiveWithReason) continue;
            const auto& current_checks = state_.domains[i].checks;
            if (std::ranges::find(current_checks, domain.checks[j]) == current_checks.end()) {
                domain.decisions[j] = {};
                prior.cursor = std::min(prior.cursor, i);
            }
        }
    }
    state_ = std::move(prior);
    history_.pop_back();
    return true;
}

bool DesignReviewBoard::pass() {
    if (!current()) return false;
    const auto& d = state_.domains[state_.cursor];
    for (std::size_t j = 0; j < d.checks.size(); ++j) {
        const auto& decision = d.decisions[j];
        if (decision.action == Action::Pending ||
            (d.checks[j].hard_error && (decision.action != Action::WaiveWithReason ||
                                        decision.affected_sha256 != d.checks[j].affected_sha256)))
            return false;
    }
    ++state_.cursor;
    return true;
}

std::string DesignReviewBoard::manifest(bool dossier) const {
    constexpr std::array names{"Pending", "Accept", "ApplyGhostFix", "WaiveWithReason"};
    auto format_row = [&](std::size_t domain_idx, const ReviewCheckpoint& c, const Signoff& a) {
        const auto& t = c.targets;
        std::string row = "{";
        row += "\"action\":" + jstr(names[static_cast<int>(a.action)]);
        row += ",\"affected_sha256\":" + jstr(c.affected_sha256);
        row += ",\"domain\":" + std::to_string(domain_idx);
        row += ",\"hard_error\":" + std::string(c.hard_error ? "true" : "false");
        row += ",\"id\":" + jstr(c.id);
        row += ",\"layer\":" + jstr(t.layer);
        row += ",\"pcb_nm\":[" + std::to_string(t.x_nm) + "," + std::to_string(t.y_nm) + "]";
        row += ",\"proof\":" + jstr(c.proof);
        row += ",\"rationale\":" + jstr(a.rationale);
        row += ",\"reference\":" + jstr(t.reference);
        row += ",\"schematic_nm\":[" + std::to_string(t.schematic_x_nm) + "," +
               std::to_string(t.schematic_y_nm) + "]";
        row += ",\"sheet\":" + jstr(t.sheet);
        row += ",\"signing_board_sha256\":" + jstr(a.signing_board_sha256);
        row += ",\"solver\":" + jstr(c.solver);
        row += ",\"waiver_active\":" + std::string(a.action == Action::WaiveWithReason ? "true" : "false");
        row += ",\"xyz_nm\":[" + std::to_string(t.x_nm) + "," + std::to_string(t.y_nm) + "," +
               std::to_string(t.z_nm) + "]";
        row += "}";
        return row;
    };
    std::string hazards = "[", domains = "[";
    bool first_hazard = true;
    for (std::size_t i = 0; i < review_titles.size(); ++i) {
        const auto& d = state_.domains[i];
        std::string rows = "[";
        for (std::size_t j = 0; j < d.checks.size(); ++j) {
            std::string row = format_row(i, d.checks[j], d.decisions[j]);
            if (d.checks[j].hard_error) {
                if (!first_hazard) hazards += ',';
                first_hazard = false;
                hazards += row;
            }
            if (j > 0) rows += ',';
            rows += row;
        }
        rows += ']';
        if (i > 0) domains += ',';
        const char* status = i < state_.cursor ? "Passed" : i == state_.cursor ? "Active" : "Pending";
        domains += "{\"checkpoints\":" + rows + ",\"status\":" + jstr(status) +
                   ",\"title\":" + jstr(review_titles[i]) + "}";
    }
    hazards += ']';
    domains += ']';
    std::string out = "{\"board_sha256\":" + jstr(state_.sha) +
                      ",\"complete\":" + std::string(!current() ? "true" : "false");
    if (dossier) out += ",\"domains\":" + domains;
    out += ",\"hazards\":" + hazards + "}";
    return out;
}
std::string DesignReviewBoard::hazard_explorer_json() const {
    return manifest(false);
}
std::string DesignReviewBoard::release_dossier_json() const {
    return manifest(true);
}
} // namespace kr::gui_ai
