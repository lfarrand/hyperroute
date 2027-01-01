// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/ai_project_memory.hpp"
#include "kr/native_pdf_datasheet.hpp"

#include <map>
#include <span>

namespace kr::bom_datasheet {

// Shared with the folder index so a BOM lookup and a citation use the same key.
std::string normalize_mpn(std::string_view mpn);

// Reject network spellings and traversal before asking the filesystem, then
// inspect every existing component for symlinks and Windows reparse points.
bool local_path(const std::filesystem::path& path);

struct Component {
    std::string refdes, mpn, value;
    std::vector<std::string> connected_rails;
    std::optional<std::size_t> observed_pin_count;
    std::map<std::string, double> rail_voltages_v;
};

struct Finding {
    std::string code, filename;
    std::size_t page = 0; // one-based, zero if no document evidence
    std::string rail;
    std::optional<double> observed, bound;
    std::optional<double> baseline = {};
};

struct Match {
    std::string refdes, mpn, value;
    std::vector<std::string> candidates; // sorted project-relative UTF-8 paths
    std::vector<Finding> findings;
    std::vector<std::size_t> ocr_callback_pages; // one-based, successful OCR only
};

struct Index {
    std::vector<Match> components;
    std::vector<ai_memory::DatasheetSpec> records; // one per matched filename and BOM MPN
};

// Read only local regular PDFs in project_root and below project_root/datasheets. No project
// memory is written. Callers can ingest the cited records under stable IDs.
Index index(const std::filesystem::path& project_root, std::span<const Component> components,
            const pdf_datasheet::OcrPageCallback& ocr = {}, pdf_datasheet::Limits limits = {},
            bool require_boxes = false);
std::string to_json(const Index&);

} // namespace kr::bom_datasheet
