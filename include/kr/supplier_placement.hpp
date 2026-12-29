// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/assembly_variant.hpp"

#include <cstdint>
#include <map>

namespace kr {

enum class PlacementFormat { VariantCsv, KiCadCsv, KiCadPos, Json };
enum class PlacementEvidence { Unknown, Production, Transcription, Preview };

// Board X points right and Y points down. Angle signs are independent of
// coordinate signs. For example, a bottom X reflection can leave Rot intact.
struct PlacementFrame {
    std::string source;
    std::int64_t origin_x_nm = 0, origin_y_nm = 0;
    bool inches = false, y_up = false, negate_bottom_x = false;
    bool top_clockwise = false, bottom_clockwise = false;
};

struct PlacementFile {
    std::string bytes;
    PlacementFormat format = PlacementFormat::VariantCsv;
    std::optional<PlacementFrame> frame;  // Absent if the origin or conventions are unverified.
};

enum class PlacementMark { Unknown, Symmetric180, Pin1, Cathode };

// Angles are counterclockwise in the board view, in millionths of a degree.
// Supply the mounted side's mark direction at approved zero and the
// correction to add to the supplier angle after the frame conversion.
struct PlacementOrientation {
    PlacementMark mark = PlacementMark::Unknown;
    std::optional<int> direction_udeg, supplier_zero_udeg;
    std::string source;
};

struct PlacementBinding {
    std::string approved_sha256, supplier_sha256, context_sha256, object_id;
    bool operator==(const PlacementBinding&) const = default;
};

// Copy the binding from the review. An approval covers only this pickup offset.
struct PlacementApproval {
    PlacementBinding binding;
    std::int64_t dx_nm = 0, dy_nm = 0;
    std::string reviewer, reason;
};

struct SupplierPlacementOptions {
    PlacementFile approved, supplier;
    PlacementEvidence evidence = PlacementEvidence::Unknown;
    std::string production_source, transcribed_by;
    std::map<std::string, PlacementOrientation> orientations;  // AssemblyPart::object_id
    std::int64_t axis_tolerance_nm = 0;
    int rotation_tolerance_udeg = 0;
    std::vector<PlacementApproval> approvals;
};

struct PlacementReview {
    PlacementBinding binding;
    std::string reference, status = "pass", sign_off = "pending";
    std::size_t approved_row = 0, supplier_row = 0;
    std::optional<std::int64_t> dx_nm, dy_nm;
    std::optional<int> frame_delta_udeg, supplier_zero_udeg, rotation_delta_udeg;
    std::optional<int> approved_direction_udeg, supplier_direction_udeg;
    std::string mark, orientation_source, reviewer, reason;
    std::vector<std::string> findings;
};

struct SupplierPlacementReport {
    std::string status = "pass", variant, approved_sha256, supplier_sha256;
    std::string evidence, production_source, transcribed_by, approved_frame, supplier_frame;
    std::int64_t axis_tolerance_nm = 0;
    int rotation_tolerance_udeg = 0;
    std::vector<PlacementReview> reviews;
};

// Supply the selected variant and the original bytes of both local files.
// A pass does not grant human approval. A stale approval blocks sign-off.
SupplierPlacementReport compare_supplier_placement(const AssemblyVariantReport& assembly,
                                                    const SupplierPlacementOptions& options);
std::string format_supplier_placement_json(const SupplierPlacementReport& report);
std::string format_supplier_placement_csv(const SupplierPlacementReport& report);

}  // namespace kr
