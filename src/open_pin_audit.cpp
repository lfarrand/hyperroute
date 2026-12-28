// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/open_pin_audit.hpp"

#include "kr/assembly_variant.hpp"

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <utility>

namespace kr {

const char* open_pin_code_name(OpenPinIssue issue) {
    switch (issue) {
        case OpenPinIssue::Input: return "pin.open_input";
        case OpenPinIssue::Output: return "pin.open_output";
        case OpenPinIssue::MissingNumber: return "pin.missing_number";
    }
    throw std::logic_error("Unknown open pin issue");
}

namespace {

// The index of the footprint and the pad number. Two parts can share a reference.
using Pin = std::pair<std::size_t, std::string_view>;

// KiCad adds this to the type of a pin that has a no-connect mark in the schematic.
constexpr std::string_view kNoConnectMark = "+no_connect";

std::optional<OpenPinIssue> issue_of(std::string_view type) {
    if (type == "input" || type == "power_in") return OpenPinIssue::Input;
    if (type == "output" || type == "tri_state" || type == "bidirectional" || type == "open_collector" ||
        type == "open_emitter" || type == "power_out")
        return OpenPinIssue::Output;
    return std::nullopt;
}

auto order_of(const OpenPinFinding& f) {
    return std::tie(f.reference, f.pad_number, f.position_um.x, f.position_um.y, f.pin_uuid, f.net_name);
}

}  // namespace

std::string OpenPinReport::reason() const {
    if (pins_checked == 0 && unnumbered.empty())
        return "The check did not run. No fitted part has a pin type in the board file. This is not a pass.";
    std::string text;
    if (pins_without_type > 0)
        text = "The check did not examine " + std::to_string(pins_without_type) + " pin(s) without a pin type.";
    if (!unnumbered.empty()) {
        if (!text.empty()) text += " ";
        text += "The check cannot identify " + std::to_string(unnumbered.size()) + " typed pad(s) without a number.";
    }
    return text;
}

OpenPinReport audit_open_pins(const KiCadPcb& pcb, const AssemblyVariantReport* assembly) {
    OpenPinReport report;
    std::map<std::size_t, const AssemblyPart*> parts;
    if (assembly)
        for (const auto& part : assembly->parts) parts.emplace(part.top_level_index, &part);
    auto add = [&](std::size_t i, const KiCadPad& pad, OpenPinIssue issue, std::vector<OpenPinFinding>& list) {
        const auto& fp = pcb.footprints[i];
        const auto* part = assembly ? parts.at(fp.top_level_index) : nullptr;
        list.push_back({issue, part ? part->reference : fp.reference, part ? part->value : fp.value, pad.pad_number,
                        pad.pin_function, pad.pin_type, pad.net_name, fp.layer, pad.uuid, pad.position_um});
    };
    std::map<std::string_view, std::set<Pin>> nets;
    std::map<Pin, std::vector<const KiCadPad*>> pins;
    for (std::size_t i = 0; i < pcb.footprints.size(); ++i) {
        const auto& fp = pcb.footprints[i];
        // Without an assembly list, the board check counts the copper on a DNP footprint.
        if (assembly && parts.at(fp.top_level_index)->dnp) continue;
        for (const auto& pad : fp.pads) {
            if (pad.pad_type == "np_thru_hole" || pad.copper_layers.empty()) continue;
            if (!pad.net_name.empty()) nets[pad.net_name].insert({i, pad.pad_number});
            if (!assembly && fp.dnp) continue;
            if (!pad.pad_number.empty()) pins[{i, pad.pad_number}].push_back(&pad);
            else if (!pad.pin_type.empty()) add(i, pad, OpenPinIssue::MissingNumber, report.unnumbered);
        }
    }
    // A pad without a number in the same part (a thermal via, for example) is not a second pin.
    auto reaches_other_pin = [&](const Pin& pin, const KiCadPad& pad) {
        if (pad.net_name.empty()) return false;
        const auto& on_net = nets.at(pad.net_name);
        return std::any_of(on_net.begin(), on_net.end(), [&](const Pin& other) {
            return other.first != pin.first || (other.second != pin.second && !other.second.empty());
        });
    };

    for (const auto& [pin, pads] : pins) {
        const KiCadPad* shown = nullptr;  // The pad that gives the type and the position.
        std::optional<OpenPinIssue> issue;
        bool typed = false, marked = false, connected = false;
        for (const auto* pad : pads) {
            typed = typed || !pad->pin_type.empty();
            marked = marked || std::string_view(pad->pin_type).ends_with(kNoConnectMark);
            connected = connected || reaches_other_pin(pin, *pad);
            const auto found = issue_of(pad->pin_type);
            if (!found) continue;
            const auto rank = [](OpenPinIssue kind, const KiCadPad& p) {
                return std::tuple(kind, p.position_um.x, p.position_um.y, std::string_view(p.uuid));
            };
            if (!shown || rank(*found, *pad) < rank(*issue, *shown)) {
                shown = pad;
                issue = found;
            }
        }
        ++(typed ? report.pins_checked : report.pins_without_type);
        if (!shown || marked || connected) continue;
        add(pin.first, *shown, *issue, *issue == OpenPinIssue::Input ? report.findings : report.notes);
    }
    for (auto* list : {&report.findings, &report.notes, &report.unnumbered})
        std::sort(list->begin(), list->end(),
                  [](const OpenPinFinding& a, const OpenPinFinding& b) { return order_of(a) < order_of(b); });
    return report;
}

}  // namespace kr
