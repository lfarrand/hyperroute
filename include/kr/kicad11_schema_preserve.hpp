// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/kicad_pcb.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

enum class PreviewKind { Ellipse, EndCap, Thieving, PinToPadMap, FootprintScale, Constraint };
enum class PreviewSupport { Preserve, UnknownStyle, InvalidScale, ScaledFootprint, LockedConstraint, Malformed };

struct PreviewDiagnostic {
    PreviewSupport code;
    std::size_t offset;
    std::string message;
};

struct PreviewPrimitive {
    PreviewKind kind;
    // Native, typed list with byte spans. Keeps the order of map entries and all
    // geometry/attribute children, including fields added after this preview.
    KiCadSExpr fields;
    std::vector<std::string> targets;
    PreviewDiagnostic diagnostic;
    std::vector<double> scale;
    std::string cap;
    std::vector<std::pair<std::string, std::string>> pin_map;
    std::size_t top_level_index = 0;
    bool unbound = false;
};

struct KiCad11Audit {
    std::vector<PreviewPrimitive> primitives;
    std::size_t count(PreviewKind kind) const;
    std::optional<PreviewDiagnostic> check_mutation(std::string_view target = {}) const;
};

namespace detail {
bool preview_version(int version, UnknownBoardToken policy);
bool preview_record(std::string_view head);
void inspect_preview(KiCadPcb& pcb, UnknownBoardToken policy);
KiCad11Audit inspect_preview_record(std::string_view bytes, std::size_t offset, int line, std::size_t index);
void check_preview_output(const KiCadPcb& board, std::string_view output);
}  // namespace detail

// Read-only sidecar. No schema upgrade and no re-serialization of the AST.
class KiCad11Schema {
   public:
    explicit KiCad11Schema(std::string bytes);
    const std::string& save() const { return bytes_; }
    const std::string& version() const { return version_; }
    const std::vector<PreviewPrimitive>& primitives() const { return audit_.primitives; }

    // Call before routing or moving a footprint. An empty target means board-wide.
    // Use an object UUID or footprint reference. An unbound lock fails closed.
    std::optional<PreviewDiagnostic> check_mutation(std::string_view target = {}) const;

   private:
    std::string bytes_;
    std::string version_;
    KiCad11Audit audit_;
};

}  // namespace kr
