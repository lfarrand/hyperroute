// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "kr/geometry.hpp"
#include "kr/save_review_markers.hpp"

namespace kr {

struct Violation;

enum class CopperFaultKind { clearance, short_circuit, open };
enum class CopperSource { preview, checks };

// Supply only the pieces that the check identifies on this layer.
// Use board coordinates and micrometres for all positions and distances.
struct CopperPiece {
    std::string object, net, layer;
    Shape shape;
};

struct CopperFault {
    CopperFaultKind kind = CopperFaultKind::clearance;
    std::string layer, rule;
    std::optional<double> actual_um, limit_um;
    std::optional<Vec2> point;  // The report can give a common point for several errors.
    std::array<std::string, 2> nets;  // The two net names in the short report.
    std::array<std::vector<CopperPiece>, 2> sides;  // One side can include a bend.
    std::optional<ReviewMarker> marker;  // Required for a saved check.
};

// Use one measured obstacle from TracePreview::obstacles. The two origins in
// the verifier report do not specify the edges. Supply the exact pieces.
CopperFault trace_clearance(const Violation& obstacle, std::span<const std::string> layers,
                            std::string rule, double limit_um, std::vector<CopperPiece> trace,
                            CopperPiece other);

struct CopperGap {
    Vec2 edge_a, edge_b;
};

struct CopperRow {
    std::uint64_t id;
    std::string scope;
    CopperFaultKind kind;
    std::string layer, rule;
    std::optional<double> actual_um, limit_um;
    static constexpr const char* units = "um";
    std::optional<Vec2> point;
    std::optional<CopperGap> gap;
    std::string reason;
};

struct CopperList {
    std::size_t source_count = 0;
    std::vector<CopperRow> rows;
    std::size_t visible_count() const { return rows.size(); }
};

struct CopperLists {
    CopperList clearance_errors, connectivity_errors;
};

struct CopperLabel {
    Vec2 position;
    std::string text;
};

struct CopperSelection {
    std::optional<Box> viewport;
    std::vector<CopperLabel> labels;
    std::vector<CopperPiece> marks;
    std::string reason;
};

struct CopperHit {
    Vec2 point;
    double radius_um;
};

class CopperFaultOverlay {
public:
    explicit CopperFaultOverlay(std::uint64_t revision) : revision_(revision) {}
    void changed(std::uint64_t revision);
    void preview(std::uint64_t revision, std::vector<CopperFault> faults);
    void check(std::string scope, const ReviewResult& result, std::vector<CopperFault> faults);
    CopperLists lists(CopperSource source, const std::string& layer = {},
                      std::optional<CopperHit> hit = {}) const;
    CopperSelection select(std::uint64_t id) const;

private:
    struct Entry {
        CopperRow row;
        CopperSelection selection;
    };
    std::vector<Entry> prepare(const std::string& scope, const ReviewResult* result,
                               std::vector<CopperFault> faults);
    std::uint64_t revision_, next_id_ = 1;
    std::vector<Entry> preview_;
    std::map<std::string, std::vector<Entry>> checks_;
};

}  // namespace kr
