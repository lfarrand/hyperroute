// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include <string>
#include <string_view>

namespace kr {

// Both directions return the converted file and a mandatory JSON report.
// Invalid documents throw. A reported omission can leave a partial board.
struct CircuitJsonConversion {
    std::string data;
    std::string report;
};

CircuitJsonConversion circuit_json_to_kicad(std::string_view json);
CircuitJsonConversion kicad_to_circuit_json(std::string_view board);

}  // namespace kr
