// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/footprint_gen.hpp"
#include "kr/schematic_writer.hpp"

#include <array>
#include <iosfwd>
#include <span>

namespace kr {

enum class WorkspaceTab { Project, Schematic, PCB, ThreeD, Symbol, Footprint, Mech };
inline constexpr std::array<std::string_view, 7> workspace_tab_names{
    "Project", "Schematic", "PCB", "3D", "Symbol", "Footprint", "Mech"};

struct LibraryPart {
    SchematicLibSymbol symbol;
    FootprintSpec footprint;
    // One entry per symbol pin, in symbol order. Pad identifiers are opaque strings.
    std::vector<std::string> pad_numbers;
};

struct PartImpact {
    SchematicSymbol instance;
    std::vector<std::string> pins, pads; // Added, removed, changed or remapped numbers.
};

enum class LibrarySave { Automatic, Explicit };

class LibraryPartEditor {
public:
    explicit LibraryPartEditor(LibraryPart part);
    const LibraryPart& part() const { return history_[cursor_]; }
    GeneratedFootprint footprint() const { return generate_footprint(part().footprint); }
    void edit(LibraryPart replacement);
    bool undo();
    bool redo();
    std::vector<PartImpact> preview(std::span<const SchematicSymbol> instances) const;

    // The caller owns the destination. Automatic requests emit no bytes. The editor
    // never opens a library path. Reload reads one complete versioned part record.
    bool save(LibrarySave request, std::ostream& destination);
    static LibraryPartEditor reload(std::istream& source);

private:
    LibraryPart saved_;
    std::vector<LibraryPart> history_;
    std::size_t cursor_ = 0;
};

struct MechPoint {
    double x = 0, y = 0, z = 0;
};

// Active right-handed rotations about X, Y, Z in order, then translation (mm).
struct MechPose {
    MechPoint degrees, translation;
    MechPoint apply(MechPoint point) const;
};

enum class MechGroup { PCB, Connectors, Cells, Switches, Enclosure };
struct MechBody {
    std::string name;
    MechGroup group = MechGroup::PCB;
    MechPose pose;
    bool visible = true;
    bool complete = true;
    std::vector<MechPoint> vertices;
    // One closed convex solid. Faces are CCW viewed from outside.
    std::vector<std::vector<std::size_t>> faces;
};

// Reads the flat, millimetre, straight-edge STEP B-reps emitted by package_3d.
// An unsupported or broken representation yields an incomplete body.
std::vector<MechBody> load_mech_step(std::string_view step, std::string name, MechGroup group);

struct MechAssembly {
    MechPose board, enclosure, orientation;
    std::array<bool, 5> visible{true, true, true, true, true};
    std::vector<MechBody> bodies;
    bool shown(std::size_t body) const;
    MechPoint position(std::size_t body, MechPoint local) const;
};

enum class MechStatus { Unknown, Pass, Fail };
enum class MechCheck { Clearance, Wall, Overhang };
struct MechLimits {
    double clearance_mm, wall_mm, overhang_deg;
    MechPoint build_direction;
    // If set, a face on this plane normal to build_direction is supported.
    std::optional<double> build_plate_mm;
};

struct MechFace {
    std::size_t body, face; // Indices in the assembly and the body's face list.
};
struct MechFinding {
    MechCheck check;
    MechStatus status;
    MechFace first, second; // Same face twice for an overhang.
    double measured, limit; // Negative clearance is penetration.
};
struct MechReport {
    MechStatus status = MechStatus::Unknown;
    std::vector<std::size_t> unknown_bodies;
    std::vector<MechFinding> findings;
    std::optional<MechFinding> closest;
};

// Checks every board-side solid against every enclosure solid. Print limits apply
// to enclosure walls (one convex solid per wall, thickness by support planes).
// Both PCB and enclosure are required. Incomplete hidden parts preclude a pass.
MechReport audit_mech(const MechAssembly& assembly, const MechLimits& limits);

}  // namespace kr
