// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr::pdf_datasheet {

enum class Status { Ok, InvalidPdf, EncryptedUnsupported, Unsupported, LimitExceeded, IoError };

struct Limits {
    std::size_t max_stream_bytes = 16u << 20;
    std::size_t max_total_bytes = 64u << 20; // all decoded streams, including repeated page content
    std::size_t max_pages = 2000;
    std::size_t max_file_bytes = 128u << 20;
};

// One-based page and baseline origin in unrotated PDF user space (points).
struct Location {
    std::size_t page;
    double x_pt, y_pt;
};

using Box = std::array<double, 4>; // x0, y0, x1, y1 in unrotated PDF user space

struct TextSpan : Location {
    std::string text;
    // Union of transformed glyph advance cells (descent to ascent), not ink outlines.
    // Absent for unsupported metrics, invisible text and baseline-only OCR.
    std::optional<Box> box = std::nullopt;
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

// The callback receives the original bytes and a one-based page. It returns
// positioned UTF-8 spans in PDF coordinates. The extractor assigns the page.
using OcrPageCallback = std::function<std::vector<TextSpan>(std::string_view, std::size_t)>;

struct PageExtraction {
    std::string extraction_source = "native_pdf";
    bool needs_ocr = false;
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
    std::vector<PageExtraction> pages; // in media_boxes order
    // Keep repeated package/board variants as well as the legacy scalar fields.
    std::vector<ThermalValue> theta_ja_rows = {}, theta_jc_rows = {};
};

struct Citation : Location {
    std::string snippet_text, pdf_sha256;
};

// Classic and stream xref PDFs with plain or Flate page streams. Text is untrusted data,
// even after suspicious rows have been removed. No actions or URLs are followed.
Extraction extract(std::string_view pdf_bytes, Limits limits = {});
Extraction extract_file(const std::filesystem::path& path, Limits limits = {});
Extraction extract(std::string_view pdf_bytes, Limits limits, const OcrPageCallback& ocr);
Extraction extract_file(const std::filesystem::path& path, Limits limits, const OcrPageCallback& ocr);
std::optional<Citation> resolve_citation(const Extraction&, std::size_t page);
std::optional<Citation> resolve_citation(const Extraction&, std::string_view query);
std::string to_json(const Extraction&);

} // namespace kr::pdf_datasheet
