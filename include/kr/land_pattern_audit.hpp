// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include <cstdint>
#include <filesystem>
#include <set>
#include <string>
#include <string_view>
#include <vector>
namespace kr {
struct KiCadFootprint;
struct KiCadPcb;
enum class AuditStatus { Ok, Unknown, Untrusted, Mismatch };
enum class LandIssue {
    MissingReference,
    AmbiguousReference,
    Unreviewed,
    InvalidDigest,
    UntrustedBrand,
    DuplicatePadNumber,
    AmbiguousAlignment,
    MirroredPinOrder,
    PadCount,
    MissingPad,
    ExtraPad,
    Center,
    Size,
    PadType,
    Drill,
    Slot,
    SlotOrientation,
    InvalidGeometry
};

struct LandPatternPad {
    std::string pad_number, pad_type;
    std::int64_t x_nm = 0, y_nm = 0, size_x = 0, size_y = 0, drill = 0, slot_length = 0, slot_width = 0;
    int slot_angle_deg = 0; // major axis in drawing frame, 0 or 90
};
struct LandPatternRecord {
    std::string order_code, package, drawing_revision, datum, side, units, brand, source_sha256;
    bool reviewed = false;
    std::int64_t center_tol_nm = 0, size_tol_nm = 0, drill_tol_nm = 0, slot_tol_nm = 0;
    std::vector<LandPatternPad> pads;
};
// schema_version 1, records[] with the fields above. Dimensions are integer nm.
// The local allowlist is separate from the registry. Review verifies the drawing
// against source_sha256 offline. This reader checks the digest syntax only.
struct LandPatternRegistry {
    std::set<std::string> trusted_brands;
    std::vector<LandPatternRecord> records;
};
LandPatternRegistry load_land_patterns(std::string_view json, std::set<std::string> trusted_brands);
// Read all top-level *.json files. Keep the input paths for output alias checks.
LandPatternRegistry read_land_pattern_directory(const std::filesystem::path& directory,
                                                const std::filesystem::path& brands,
                                                std::vector<std::filesystem::path>& inputs);
struct LandPatternSelection {
    // Empty filters leave that axis unspecified. Multiple candidates never pass.
    std::string package, drawing_revision, datum, brand, side;
    int rotation_deg = -1; // clockwise. -1 uses the KiCad placement angle
    std::string units, source_sha256;
};
struct LandOverlay {
    std::string layer, refdes, pad_number;
    std::int64_t x_nm, y_nm, width_nm, height_nm;
};
struct LandFinding {
    LandIssue issue;
    std::string field, expected, observed;
    std::int64_t x_nm, y_nm;
    LandOverlay highlight;
};
struct LandPatternAudit {
    std::string refdes, order_code, source_sha256;
    std::string brand, package, drawing_revision, datum, side, units;
    AuditStatus status = AuditStatus::Unknown;
    bool blocking = false;
    int rotation_deg = 0;
    bool mirrored = false;
    std::int64_t translation_x_nm = 0, translation_y_nm = 0;
    std::vector<LandFinding> findings;
};
// KiCad world (+Y down), exact mpn. On side change mirror across X before
// clockwise rotation. Center tolerance applies independently on each axis.
LandPatternAudit audit_land_pattern(const KiCadFootprint&, const LandPatternRegistry&,
                                    bool strict_mode = false, const LandPatternSelection& = {});
std::vector<LandPatternAudit> audit_land_patterns(const KiCadPcb&, const LandPatternRegistry&,
                                                  bool strict_mode = false);
std::string land_pattern_json(const std::vector<LandPatternAudit>& results, bool strict_mode);
std::string land_pattern_html(std::string_view json);
} // namespace kr
