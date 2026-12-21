// SPDX-License-Identifier: AGPL-3.0-or-later
// Item 175. Compile with the frozen item 96 header. See refdes-controls.md.
#include "motor_trial.hpp"

#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

// Only trace() inputs. No PCB, labels, inferred net roles or floorplan hints.
kr::InferBoard channel() {
    kr::InferBoard board;
    auto add = [&](const char* ref, const char* value, int pads,
                   std::vector<kr::InferPinIncidence> pins) {
        kr::InferPart part;
        part.refdes = ref;
        part.value = value;
        part.pad_count = pads;
        part.pins = std::move(pins);
        board.parts.push_back(std::move(part));
    };
    add("J1", "Motor", 5, {{"1", "A"}, {"2", "B"}, {"3", "C"}, {"4", "D"}, {"5", "+12V"}});
    add("U1", "TPL7407L", 16, {{"1", "a"}, {"2", "b"}, {"3", "c"}, {"4", "d"},
                               {"8", "GND"}, {"9", "+12V"},
                               {"16", "A"}, {"15", "B"}, {"14", "C"}, {"13", "D"}});
    add("U2", "74HC595", 16, {{"15", "a"}, {"1", "b"}, {"2", "c"}, {"3", "d"}});
    add("REF**", "MountingHole", 1, {});
    add("H2", "MountingHole", 1, {});
    add("TP1", "TestPoint", 1, {{"1", "GND"}});
    add("TP2", "TestPoint", 1, {{"1", "GND"}});
    return board;
}

kr::InferPart& part(kr::InferBoard& board, const std::string& ref) {
    for (auto& p : board.parts) {
        if (p.refdes == ref) return p;
    }
    throw std::runtime_error("Missing synthetic part " + ref);
}

void check(const std::string& name, kr::InferBoard board, bool complete) {
    for (int order = 0; order < 2; ++order) {
        const auto paths = motor_trial::trace(board);
        const auto label = name + (order ? " reversed" : " forward");
        std::cout << label << ": " << paths.size() << '\n';
        if (paths.size() != (complete ? 4u : 0u)) throw std::runtime_error(label);
        for (std::size_t i = 0; i < paths.size(); ++i) {
            const auto& p = paths[i];
            if (p.connector != "J1" || p.driver != "U1" || p.phase != static_cast<int>(i + 1) ||
                p.control != std::string(1, "abcd"[i]) || p.output != std::string(1, "ABCD"[i])) {
                throw std::runtime_error(label + " returned a wrong path");
            }
        }
        std::reverse(board.parts.begin(), board.parts.end());
    }
}

}  // namespace

int main() {
    // Cross output fanout with reference identity. Each row starts from a fresh copy.
    for (bool extra : {false, true}) {
        auto base = channel();
        if (extra) part(base, "TP2").pins.at(0).net_name = "D";
        const std::string prefix = extra ? "three endpoints, " : "two endpoints, ";
        check(prefix + "unique", base, !extra);

        auto holes = base;
        part(holes, "H2").refdes = "REF**";
        check(prefix + "duplicate holes", holes, false);

        auto points = base;
        part(points, "TP2").refdes = "TP1";
        check(prefix + "duplicate test points", points, false);

        auto devices = base;
        part(devices, "U2").refdes = "U1";
        check(prefix + "duplicate driver and source", devices, false);
    }

    auto mixed = channel();
    part(mixed, "TP2").refdes = "REF**";
    check("duplicate hole and test point", mixed, false);

    // Four pad incidences on three parts. The two added pads share one part.
    auto pair = channel();
    auto& point = part(pair, "TP2");
    point.pad_count = 2;
    point.pins = {{"1", "D"}, {"2", "D"}};
    check("four pads on three parts", pair, false);

    auto plug = channel();
    part(plug, "J1").value = "43045-0402";
    check("different connector value", plug, false);

    auto supply = channel();
    part(supply, "J1").pins.pop_back();  // Still five physical pads, only four connected.
    check("no pin 5 supply", supply, false);

    auto driver = channel();
    part(driver, "U1").value = "DRV8711DCP";
    check("different driver value", driver, false);
}
