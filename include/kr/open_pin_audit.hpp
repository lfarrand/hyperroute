// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
//
// Pins that have no connection, from the pin types in the board file (plan item 379).
#pragma once

#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"

#include <string>
#include <vector>

namespace kr {

struct AssemblyVariantReport;

// An open input has no defined level, so it is a fault. An open pin that can drive is a note.
enum class OpenPinIssue { Input, Output, MissingNumber };

const char* open_pin_code_name(OpenPinIssue issue);

struct OpenPinFinding {
    OpenPinIssue issue = OpenPinIssue::Input;
    std::string reference, value, pad_number, pin_function, pin_type, net_name, layer, pin_uuid;
    Vec2 position_um;
};

struct OpenPinReport {
    int pins_checked = 0;       // Pins of fitted parts that have a type.
    int pins_without_type = 0;  // Pins of fitted parts that the check cannot judge.
    std::vector<OpenPinFinding> findings;  // OpenPinIssue::Input
    std::vector<OpenPinFinding> notes;     // OpenPinIssue::Output
    std::vector<OpenPinFinding> unnumbered;  // One entry for each typed pad without a number.

    const char* status() const {
        if (pins_checked == 0) return "not_run";
        return pins_without_type > 0 || !unnumbered.empty() ? "partial" : "complete";
    }
    std::string reason() const;  // Why the status is not "complete"; otherwise empty.
};

// Pads with one number in one part are one pin. The check reads the nets of the pads, not the copper.
OpenPinReport audit_open_pins(const KiCadPcb& pcb, const AssemblyVariantReport* assembly = nullptr);

}  // namespace kr
