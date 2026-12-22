// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace kr::detail {

using Row = std::vector<std::string>;

inline std::vector<Row> read_csv(std::string_view csv, const std::string& source,
                                 bool keep_blank_rows = false) {
    if (csv.starts_with("\xef\xbb\xbf")) csv.remove_prefix(3);
    std::vector<Row> rows;
    Row row;
    std::string cell;
    bool quoted = false, closed = false;
    for (std::size_t i = 0; i < csv.size(); ++i) {
        const char c = csv[i];
        if (quoted) {
            if (c != '"') cell += c;
            else if (i + 1 < csv.size() && csv[i + 1] == '"') { cell += c; ++i; }
            else { quoted = false; closed = true; }
        } else if (c == ',' || c == '\n' || c == '\r') {
            row.push_back(cell);
            cell.clear();
            closed = false;
            if (c != ',') {
                if (keep_blank_rows || row.size() != 1 || !row.front().empty())
                    rows.push_back(std::move(row));
                row.clear();
                if (c == '\r' && i + 1 < csv.size() && csv[i + 1] == '\n') ++i;
            }
        } else if (closed || (c == '"' && !cell.empty())) {
            throw std::invalid_argument("Invalid quote in " + source);
        } else if (c == '"') quoted = true;
        else cell += c;
    }
    if (quoted) throw std::invalid_argument("Unclosed quote in " + source);
    if (!row.empty() || !cell.empty() || closed) {
        row.push_back(cell);
        rows.push_back(std::move(row));
    }
    return rows;
}

}  // namespace kr::detail
