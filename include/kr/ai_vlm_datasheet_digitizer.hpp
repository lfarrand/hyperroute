// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/ai_native_worker_protocol.hpp"
#include "kr/ai_project_memory.hpp"

#include <cstdint>
#include <functional>
#include <span>
#include <string_view>

namespace kr::ai_vlm {

enum class RegionKind { Pinout, BallMap, AbsoluteMaximum, DcBias, ThermalDerating, Efficiency, SafeOperatingArea };
enum class ConfirmationState { PendingReview, UserConfirmed, UserEdited, Rejected };
enum class DigitizeStatus { Unassessed, Refused, ReadyForReview };

// Zero-based PDF page, top-left origin, half-open edges in millionths of the full page.
struct OverlayBox {
    std::uint32_t page_index, left, top, right, bottom;
    bool operator==(const OverlayBox&) const = default;
};

struct RasterPage {
    std::string pdf_sha256;
    std::uint32_t page_index, width, height, dpi;
    std::span<const std::uint8_t> gray8; // tightly packed, white = 255
};

struct PageCrop {
    OverlayBox box;
    std::uint32_t left, top, right, bottom, dpi; // outward-rounded pixel edges
    std::string pdf_sha256, page_sha256, crop_sha256;
    std::vector<std::uint8_t> gray8;
};

// A local PDF layout reader can supply a heading and its block, or the user
// can select the region and kind explicitly on image-only pages.
std::optional<RegionKind> detect_region(std::string_view heading);
std::optional<PageCrop> prepare_crop(const RasterPage&, OverlayBox);

struct Target {
    RegionKind kind;
    std::size_t symbol_pin_count = 0;
    std::string skipped_letters;
    std::map<std::string, std::string> expected_units; // property -> compatible SI dimension
    int soa_limit_watts = 0; // optional independent power limit from the engineer
    std::vector<std::string> symbol_pins = {}; // exact physical pin numbers, including sparse BGA grids
};

struct Cell {
    OverlayBox box;
    std::string text;
    int confidence = -1; // percent, -1 if the source did not supply a score
};

// Rows reference cells by index. A merged cell has ONE overlay and review
// shared by every row it spans. A ball's two fields can share the same box.
// Pins: [number, assignment]. Ratings: [property, min, typ, max, unit].
// Curves: two axis rows [min, max, linear|log, unit], then [x, y] samples
// in physical units. For thermal curves append a knee to the X axis row.
struct Extraction {
    std::vector<Cell> cells;
    std::vector<std::vector<std::size_t>> rows;
};

struct MtmdWorker {
    // Host attestation after probe_capabilities and verified local loads.
    ai_worker_proto::Response capabilities;
    bool weights_loaded = false, projector_loaded = false;
    std::function<Extraction(const PageCrop&, RegionKind)> infer;
};

struct ReviewCell : Cell {
    ConfirmationState state = ConfirmationState::PendingReview;
};

class Digitization {
public:
    DigitizeStatus status() const { return status_; }
    const std::string& unassessed_reason() const { return reason_; }
    std::span<const ReviewCell> cells() const { return cells_; }
    const auto& rows() const { return rows_; }
    bool confirmed() const;
    const auto& warnings() const { return warnings_; }
    const std::string& error() const { return error_; }
    const std::string& audit_sha256() const { return audit_; }

    // Full-resolution RGBA8 crop with one-pixel review outlines. Stale pages
    // and invalid overlays yield no preview, even when the PDF name matches.
    std::vector<std::uint8_t> render_review(const RasterPage&) const;

    // Only the UI calls review. A correction revalidates the whole extraction.
    bool review(std::size_t index, ConfirmationState decision, std::string replacement = {});
    // Milli-units, rounded toward the lower-X sample. No extrapolation.
    // A log axis describes the drawing. Samples are already decoded to physical values.
    std::optional<std::int64_t> interpolate(std::int64_t x_milli) const;
    bool commit_to_datasheet_index(ai_memory::DatasheetSpec&) const;

private:
    friend Digitization digitize(const RasterPage&, OverlayBox, const Target&, const MtmdWorker&);
    void validate();
    DigitizeStatus status_ = DigitizeStatus::Unassessed;
    std::string reason_ = "mtmd_weights_absent", error_, audit_;
    Target target_{};
    OverlayBox region_{};
    std::uint32_t width_ = 0, height_ = 0, dpi_ = 0;
    std::string pdf_, page_, crop_;
    std::vector<ReviewCell> cells_;
    std::vector<std::vector<std::size_t>> rows_;
    std::vector<std::string> facts_, warnings_;
    std::vector<std::pair<std::int64_t, std::int64_t>> samples_;
};

Digitization digitize(const RasterPage&, OverlayBox, const Target&, const MtmdWorker&);

} // namespace kr::ai_vlm
