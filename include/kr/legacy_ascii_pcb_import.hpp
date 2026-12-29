// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "kr/kicad_pcb.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

enum class LegacyAsciiProfile { LegacySectionAsciiPcb, GenCad14Ascii };
enum class ConversionFidelity {
    exact,
    approximated_with_bounds,
    unsupported_non_electrical,
    blocked_electrical_loss
};

struct LegacyConversionRecord {
    std::size_t line;
    ConversionFidelity fidelity;
    std::string detail;
};

struct LegacyAsciiPcbImport {
    std::optional<KiCadPcb> board; // Absent on any structural or electrical loss.
    std::vector<LegacyConversionRecord> records;
    bool connectivity_verified = false;
    std::string report_json() const;
};

class LegacyAsciiPcbImporter {
  public:
    // Coordinates are Cartesian. The native board uses downward-positive Y.
    // The supported record grammar and limits are in docs/ARCHITECTURE.md.
    static LegacyAsciiPcbImport parse(std::string_view bytes, LegacyAsciiProfile profile);
};

} // namespace kr
