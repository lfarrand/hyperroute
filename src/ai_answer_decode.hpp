// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/ai_answer_verifier.hpp"
#include "strict_json.hpp"

#include <algorithm>

namespace kr::activity::answer_detail {
using Rows = std::vector<std::size_t>;
inline constexpr std::size_t max_rows = 64, max_items = 16, max_bytes = 1024;

inline bool proposal(const AnswerRow& row) {
    const auto* sheet = std::get_if<SheetClaim>(&row.item);
    return std::holds_alternative<CheckOpens>(row.item) || (sheet && sheet->kind != SheetClaim::Kind::fault);
}

inline std::string role(const AnswerRow& row) {
    if (proposal(row)) return "check";
    return row.prerequisite ? "requires" : "claim";
}

// Parse independently. The mask is not evidence that the reply is valid.
inline std::optional<Rows> decode(std::string_view frame, const AnswerTurn& turn) {
    detail::JsonValue root;
    std::string error;
    if (turn.rows.size() > max_rows || frame.size() > max_bytes || !detail::StrictJsonParser(frame).parse(root, error) ||
        root.obj_val.size() != 2 || root.obj_val["turn"].str_val != turn.id) return {};
    // An empty row list represents only an explicit refusal.
    Rows rows;
    if (root.obj_val.contains("refuse")) {
        if (!root.obj_val.at("refuse").bool_val) return {};
        return rows;
    }
    const auto& items = root.obj_val["items"].arr_val;
    if (items.empty() || items.size() > max_items) return {};
    for (const auto& item : items) {
        if (item.obj_val.size() != 1) return {};
        const auto& [key, index] = *item.obj_val.begin();
        if (!index.is_int || index.int_val < 0 || index.int_val >= static_cast<long long>(turn.rows.size()))
            return {};
        const auto i = static_cast<std::size_t>(index.int_val);
        if (key != role(turn.rows[i]) || std::find(rows.begin(), rows.end(), i) != rows.end()) return {};
        rows.push_back(i);
    }
    return rows;
}

}  // namespace kr::activity::answer_detail
