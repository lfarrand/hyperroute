// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/native_pdf_datasheet.hpp"

#include <chrono>
#include <memory>

namespace kr::datasheet_rag {

struct CitationAnchor {
    std::filesystem::path pdf_path;
    std::string pdf_sha256;
    std::size_t page = 0; // one-based, unrotated PDF points, origin at bottom left
    double x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    std::string excerpt; // untrusted source text, never an instruction
    bool operator==(const CitationAnchor&) const = default;
};

enum class Kind { Text, Pin, AbsoluteMaximum, ThetaJA, ThetaJC, LandPattern, LayoutRule };

struct Chunk {
    CitationAnchor citation;
    pdf_datasheet::Box media_box{};
    double baseline = 0;
    Kind kind = Kind::Text;
    std::string mpn, pin_number, name, unit;
    std::optional<double> minimum, typical, maximum;
};

struct Diagnostic {
    std::filesystem::path path;
    std::string code;
    std::size_t page = 0;
};

struct Index {
    std::vector<Chunk> chunks;
    std::vector<Diagnostic> diagnostics;
    std::size_t parsed = 0, cache_hits = 0;
};

struct Sources {
    std::filesystem::path dropped_folder, project_root; // either or both
    // Existing private application directory outside the untrusted input folders.
    // An empty path disables persistence. Neither project nor PDFs are modified.
    std::filesystem::path cache_directory;
};

Index scan(const Sources&);
Index from_extraction(const std::filesystem::path&, const pdf_datasheet::Extraction&);
Index read_pdf(const std::filesystem::path&);

// The worker publishes complete immutable snapshots, including removals.
// Destroy the handle on the owner thread to stop and join. The callback runs
// on the worker thread, must not throw, and should enqueue the snapshot for the UI.
class Watch {
public:
    using Publish = std::function<void(std::shared_ptr<const Index>)>;
    Watch(Sources, Publish, std::chrono::milliseconds interval = std::chrono::seconds(5));
    ~Watch();
    // Wake immediately on a drop or filesystem notification. Concurrent requests coalesce.
    void refresh();
    Watch(const Watch&) = delete;
    Watch& operator=(const Watch&) = delete;

private:
    struct State;
    std::unique_ptr<State> state_;
};

struct Query {
    std::string text;
    std::string mpn = {}, pin = {}; // optional exact filters, e.g. BOM MPN and pin number
    std::size_t limit = 10;
};
struct Hit {
    Chunk chunk;
    double score;
};
std::vector<Hit> query(const Index&, const Query&);

// Logical rendered page size includes zoom. Pixel edges are rounded outwards
// in the unrotated page bitmap, with (0,0) at the top left.
struct ViewerCrop {
    int left, top, right, bottom;
};
std::optional<ViewerCrop> compute_viewer_crop(const Chunk&, double width, double height,
                                              double dpi_scale = 1);

// PDF points to logical pixels. Centre the evidence and keep a context margin.
struct Zoom {
    double scale, left, top;
    pdf_datasheet::Box project(const CitationAnchor&) const;
};
std::optional<Zoom> zoom_to(const Chunk&, double width, double height);

struct VerifiedPage {
    std::string pdf_bytes; // render these exact bytes to avoid a reopen race
    std::size_t page = 0;
    std::optional<ViewerCrop> crop;
    std::string error;
};
// Require an exact hit in the current snapshot and recheck the source SHA-256.
VerifiedPage resolve(const Index&, const CitationAnchor&, double width, double height, double dpi_scale = 1);

// Read only the specified local PDFs. Do not scan adjacent folders.
Index scan_selected(const std::vector<std::filesystem::path>& paths);

} // namespace kr::datasheet_rag
