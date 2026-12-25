// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
// Find the example circuit of a datasheet on a board (plan item 388).
// The IC comes from its part number, its pin numbers and its pin functions. The supporting parts come
// from the nets that they join. A reference gives only the kind of a part, for example C or L.

#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "kr/kicad_pcb.hpp"
#include "kr/layout_template.hpp"
#include "kr/placement_io.hpp"
#include "kr/placer.hpp"

namespace kr {

// What the placer model of a part does not hold.
struct LayoutPartFacts {
    std::string ref;
    std::string mpn;
    std::string value;
    bool fitted = true;
    std::map<std::string, std::string> pin_functions;  // pad number -> name in the schematic
};

std::vector<LayoutPartFacts> layout_part_facts(const KiCadPcb& pcb, const PlacementBoard& placement);

// True if `text` is the part number, or its start up to the end of a group of digits or after it.
// "ZX100DSG" and "ZX100" match ZX100DSGR. "ZX10" does not.
bool layout_part_number_matches(std::string_view mpn, std::string_view text);

// Match each IC and make the targets of its supporting parts. The function reads the position of
// a part only if the part and its IC are locked.
LayoutPlan build_layout_plan(const PlacerBoard& board, const std::vector<LayoutPartFacts>& facts,
                             const std::vector<LayoutTemplate>& templates);

}  // namespace kr
