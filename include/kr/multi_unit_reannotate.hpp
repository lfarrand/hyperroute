// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <map>
#include <string>
#include <vector>

namespace kr {

// A slot is a physical unit (A = index 0). Its occupant is the full sheet
// UUID path plus symbol UUID, excluding the root UUID, as in a PCB path.
// Only explicitly equivalent slots may exchange occupants. The library
// supplies the pin positions and electrical classes for that check.
struct UnitSlot {
    std::string path;
    std::string swap_group;
    bool power = false;
    bool operator==(const UnitSlot&) const = default;
};

struct UnitPackage {
    std::vector<UnitSlot> slots;
    bool fixed_reference = false;
    bool operator==(const UnitPackage&) const = default;
};

struct UnitBomRow {
    std::string reference;
    std::string part_number;
    bool dnp = false;
    bool operator==(const UnitBomRow&) const = default;
};

// One editor revision. The physical component UUID is the stable footprint
// UUID. All three component tables use it, including sparse variant overrides.
// An omitted base BOM can be regenerated from the board.
struct UnitProject {
    std::string root_file;
    std::map<std::string, std::string> sheets;
    std::string pcb;
    std::map<std::string, UnitPackage> packages;
    using Bom = std::map<std::string, UnitBomRow>;
    Bom bom;
    std::map<std::string, Bom> variants;
    bool operator==(const UnitProject&) const = default;
    friend void swap(UnitProject& a, UnitProject& b) noexcept {
        a.root_file.swap(b.root_file);
        a.sheets.swap(b.sheets);
        a.pcb.swap(b.pcb);
        a.packages.swap(b.packages);
        a.bom.swap(b.bom);
        a.variants.swap(b.variants);
    }
};

struct UnitPinMove {
    std::string path, electrical_type, net;
    std::string from_uuid, from_pad, to_uuid, to_pad;
    bool operator==(const UnitPinMove&) const = default;
};

struct RefDesRename {
    std::string old_ref, new_ref;
    bool operator==(const RefDesRename&) const = default;
};

// Immutable preview. Apply and Undo compare every input byte and table,
// including the unmodified sheets, before replacing the entire revision.
// Invalid inputs and stale previews throw std::invalid_argument.
class UnitEdit {
public:
    const auto& renames() const { return renames_; }  // UUID -> old/new, including fixed points
    const auto& moves() const { return moves_; }
    const UnitProject& result() const { return after_; }
    void apply(UnitProject& project) const;
    void undo(UnitProject& project) const;

private:
    friend class MultiUnitPackager;
    friend class GeoReannotator;
    explicit UnitEdit(const UnitProject& project) : before_(project), after_(project) {}
    UnitProject before_, after_;
    std::map<std::string, RefDesRename> renames_;
    std::vector<UnitPinMove> moves_;
};

class MultiUnitPackager {
public:
    // Check complete slot, library, pad, power, reference and net ownership.
    static void validate(const UnitProject& project);
    static UnitEdit preview_swap(const UnitProject& project, const std::string& first_path,
                                 const std::string& second_path);
};

struct GeoScan {
    enum class Axis { X, Y };
    Axis along = Axis::X;  // X scans rows, Y scans columns
    bool snake = false;    // alternate direction on successive lines of each face
    bool bottom_first = false;
    bool reverse_x = false;
    bool reverse_y = false;
    bool fix_dnp = false;  // reserve references omitted in any assembly
};

class GeoReannotator {
public:
    static UnitEdit preview(const UnitProject& project, GeoScan scan = {});
};

}  // namespace kr
