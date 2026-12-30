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
enum class PreviewSupport { Preserve, UnknownStyle, InvalidScale, ScaledFootprint, LockedConstraint };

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
};

// Read-only sidecar. No schema upgrade and no re-serialization of the AST.
class KiCad11Schema {
   public:
    explicit KiCad11Schema(std::string bytes);
    const std::string& save() const { return bytes_; }
    const std::string& version() const { return version_; }
    const std::vector<PreviewPrimitive>& primitives() const { return primitives_; }

    // Call before routing or moving a footprint. An empty target means board-wide.
    // Use an object UUID or footprint reference. An unbound lock fails closed.
    std::optional<PreviewDiagnostic> check_mutation(std::string_view target = {}) const;

   private:
    std::string bytes_;
    std::string version_;
    std::vector<PreviewPrimitive> primitives_;
};

}  // namespace kr
