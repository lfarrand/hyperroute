// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr::pdf_datasheet {

enum class Status { Ok, InvalidPdf, EncryptedUnsupported, Unsupported, LimitExceeded, IoError };

struct Limits {
    std::size_t max_stream_bytes = 16u << 20;
    std::size_t max_total_bytes = 64u << 20; // decoded page content, including repeated references
    std::size_t max_pages = 2000;
    std::size_t max_file_bytes = 128u << 20;
};

// One-based page and baseline origin in unrotated PDF user space (points).
struct Location {
    std::size_t page;
    double x_pt, y_pt;
};

struct TextSpan : Location {
    std::string text;
};

enum class PinRole { Power, Ground, Input, Output, Bidirectional, Passive, NC, Unknown };

struct PinSpec : Location {
    std::string number, name;
    PinRole role;
    std::string description;
};

struct ElectricalLimit : Location {
    std::string parameter, unit;
    std::optional<double> min, max, typical;
};
using OperatingCondition = ElectricalLimit;

struct ThermalValue : Location {
    double value;
};

struct Extraction {
    Status status = Status::InvalidPdf;
    std::string pdf_sha256;
    std::vector<std::array<double, 4>> media_boxes;
    std::vector<TextSpan> spans;
    std::optional<std::string> mpn, manufacturer, package;
    std::vector<PinSpec> pins;
    std::vector<ElectricalLimit> absolute_maximum_ratings;
    std::vector<OperatingCondition> operating_conditions;
    std::optional<ThermalValue> theta_ja_c_per_w, theta_jc_c_per_w, tj_max_c;
    std::vector<TextSpan> application_notes;
    std::size_t sanitized_spans = 0;
    std::vector<std::string> missing_sections;
};

struct Citation : Location {
    std::string snippet_text, pdf_sha256;
};

// Classic xref PDFs with plain or Flate page streams. Text is untrusted data,
// even after suspicious rows have been removed. No actions or URLs are followed.
Extraction extract(std::string_view pdf_bytes, Limits limits = {});
Extraction extract_file(const std::filesystem::path& path, Limits limits = {});
std::optional<Citation> resolve_citation(const Extraction&, std::size_t page);
std::optional<Citation> resolve_citation(const Extraction&, std::string_view query);
std::string to_json(const Extraction&);

} // namespace kr::pdf_datasheet
