// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Item 96 calibration experiment only. No router or placement code uses these hints.
#include "kr/region_infer.hpp"

#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace motor_trial {

struct Path {
    std::string connector;
    int phase;
    std::string driver;
    std::string control;
    std::string output;
};

// Follow a complete four-phase connector back through the TPL7407L to the
// parallel outputs of a 74HC595. A label, a net name or a package cannot
// establish the direction of a path. Reject incomplete or ambiguous paths.
inline std::vector<Path> trace(const kr::InferBoard& board) {
    if (!board.floorplan.blocks.empty()) return {};
    using Part = kr::InferPart;
    using Pin = std::pair<const Part*, std::string>;
    std::map<std::string, std::vector<Pin>> pads;
    std::set<std::string> refs;
    for (const auto& part : board.parts) {
        if (part.refdes.empty() || !refs.insert(part.refdes).second) return {};
        for (const auto& pin : part.pins) pads[pin.net_name].emplace_back(&part, pin.pad_number);
    }

    auto net = [](const Part& part, int pad) {
        const std::string* name = nullptr;
        for (const auto& pin : part.pins) {
            if (pin.pad_number != std::to_string(pad)) continue;
            if (name) return std::string{};
            name = &pin.net_name;
        }
        return name ? *name : std::string{};
    };
    auto peer = [&](const Part& part, const std::string& name) -> Pin {
        const auto it = pads.find(name);
        if (name.empty() || it == pads.end() || it->second.size() != 2) return {};
        const auto& pair = it->second;
        return pair[pair[0].first == &part ? 1 : 0];
    };
    std::vector<Path> paths;
    for (const auto& plug : board.parts) {
        if (plug.value != "Motor") continue;
        if (plug.is_dnp || plug.pad_count != 5 || net(plug, 5) != "+12V") return {};
        for (int phase = 1; phase <= 4; ++phase) {
            const auto output = net(plug, phase);
            const auto [driver, pad] = peer(plug, output);
            if (!driver || driver->value != "TPL7407L" || driver->is_dnp || driver->pad_count != 16 ||
                net(*driver, 8) != "GND" || net(*driver, 9) != net(plug, 5)) return {};
            // Outputs 16..10 correspond to inputs 1..7.
            int input = 1;
            while (input <= 7 && std::to_string(17 - input) != pad) ++input;
            if (input > 7 || net(*driver, 17 - input) != output) return {};
            const auto control = net(*driver, input);
            const auto [source, q] = peer(*driver, control);
            if (!source || source->value != "74HC595" || source->is_dnp || source->pad_count != 16 ||
                !(q == "15" || (q.size() == 1 && q[0] >= '1' && q[0] <= '7'))) return {};
            const int source_pad = q == "15" ? 15 : q[0] - '0';
            if (net(*source, source_pad) != control) return {};
            paths.push_back({plug.refdes, phase, driver->refdes, control, output});
        }
    }
    return paths;
}

// Connected components on the load side only. A shared driver joins two
// connectors. Neither the common rail nor the logic source joins groups.
inline void group_loads(kr::InferBoard& board, const std::vector<Path>& paths) {
    std::map<std::string, std::set<std::string>> edges;
    for (const auto& path : paths) {
        edges[path.connector].insert(path.driver);
        edges[path.driver].insert(path.connector);
    }
    std::set<std::string> seen;
    for (const auto& entry : edges) {
        if (!seen.insert(entry.first).second) continue;
        std::vector<std::string> members{entry.first};
        for (std::size_t i = 0; i < members.size(); ++i) {
            for (const auto& ref : edges.at(members[i])) {
                if (seen.insert(ref).second) members.push_back(ref);
            }
        }
        board.floorplan.blocks.push_back({"load_" + entry.first, "", members});
    }
}

// Use the control suffix on a copy of the board.
// Keep the original name as a path prefix. Restore it by index before the score calculation.
inline kr::RegionInferReport with_inputs(kr::InferBoard board, const std::set<std::string>& inputs) {
    if (inputs.empty()) return kr::discover_functional_regions(board);
    std::vector<std::string> names;
    auto rename = [&](std::string& name) {
        if (inputs.contains(name)) name += "/input_CTL";
    };
    std::set<std::string> unique;
    for (auto& net : board.nets) {
        names.push_back(net.name);
        rename(net.name);
        if (!unique.insert(net.name).second) throw std::runtime_error("Duplicate trial net");
    }
    for (auto& part : board.parts) {
        for (auto& pin : part.pins) rename(pin.net_name);
    }
    auto report = kr::discover_functional_regions(board);
    for (auto& net : report.nets) net.net_name = names.at(net.net_index);
    for (auto& weight : report.placement_rules.net_weights) weight.net_name = names.at(weight.net_index);
    return report;
}

inline kr::RegionInferReport with_controls(kr::InferBoard board, const std::vector<Path>& paths) {
    std::set<std::string> inputs;
    for (const auto& path : paths) inputs.insert(path.control);
    return with_inputs(std::move(board), inputs);
}

// Separate sensitivity check. Pins 3 and 4 are inputs in the clean-room
// fixture only. These pin numbers do not describe the physical ICs.
inline std::set<std::string> fixture_inputs(const kr::InferBoard& board) {
    std::set<std::string> inputs;
    for (const auto& part : board.parts) {
        if (part.value != "DRV8701" && part.value != "DRV8305") continue;
        for (const auto& pin : part.pins) {
            if (pin.pad_number == "3" || pin.pad_number == "4") inputs.insert(pin.net_name);
        }
    }
    return inputs;
}

}  // namespace motor_trial
