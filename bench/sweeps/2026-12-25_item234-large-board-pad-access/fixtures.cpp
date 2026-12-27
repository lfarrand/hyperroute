// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// These dimensions are synthetic. The unit is the micrometer.
#define PAD_ACCESS_TEST
#include "probe.cpp"

namespace {
void require(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

Board fixture(double gap, bool close) {
    Board b;
    b.layers.resize(2);
    b.layers[0].name = "F.Cu";
    b.layers[1].name = "B.Cu";
    b.nets.resize(2);
    b.nets[0].name = "A";
    b.nets[0].class_name = "85Ohm-diff_PCIE";
    b.nets[1].name = "B";
    b.nets[1].class_name = "Default";
    for (auto& net : b.nets) net.clearance = 10;
    b.pads.push_back({"U", "1", 0, {0, 50}, {{0, Shape::rect(-20, 10, 20, 90)}}});
    b.nets[0].pads.push_back(0);
    auto wall = [&](double x0, double y0, double x1, double y1) {
        Keepout k;
        k.layer = 0;
        k.shape = Shape::rect(x0, y0, x1, y1);
        b.keepouts.push_back(k);
    };
    wall(-200, -200, 200, 50 - gap);
    wall(-200, 50 + gap, 200, 300);
    wall(-200, -200, -65, 300);
    if (close) wall(65, -200, 200, 300);
    return b;
}

Result check(Board b, bool no_terminal = true, double narrow = 80, const SesData& ses = {},
             const std::vector<RuleFloor>& floors = {}) {
    apply_rule_floors(b, floors);
    const auto opt = detail::with_margin(RouterOptions{});
    const Board frozen = freeze(b, ses);
    const StaticChecker before(b, opt), after(frozen, opt);
    auto result = audit(b, before, after, b.pads.front(), no_terminal, 80, narrow, opt.neckdown_um);
    if (const auto& e = result.stub) {
        require(distance(b.pads.front(), e.layer, e.a) == 0, "stub missed pad");
        const double d = distance(b.pads.front(), e.layer, e.b);
        require(d > 0 && ((d <= e.width / 2) == (result.evidence == "rim")), "wrong exit depth");
        const bool clear = after.clear(0, e.layer, false, Shape::capsule(e.a, e.b, e.width / 2), 0);
        require(clear == (result.evidence != "bare only"), "saved copper check");
    }
    return result;
}
}  // namespace

int main() try {
    auto open = fixture(65, false);
    for (int y : {0, 100})
        require(distance(open.pads[0], 0, {0, double(y)}) > 0, "unexpected terminal");
    auto result = check(open);
    require(result.category == "grid-only" && result.stub.b.x > 60, "between grid lines");
    require(check(open, false).category == "other", "terminal present");

    // The class limit closes the gap.
    std::vector<RuleFloor> diff_floor{class_floor("*diff*=1000.0")};
    require(check(open, true, 80, {}, diff_floor).category == "walled", "class clearance floor");

    auto closed = fixture(65, true);
    require(check(closed).category == "walled", "sealed perimeter");

    auto rim = fixture(65, false);
    Keepout end;
    end.layer = 0;
    end.shape = Shape::rect(90, -200, 200, 300);
    rim.keepouts.push_back(end);
    result = check(rim, false);
    require(result.category == "other" && result.evidence == "rim", "rim exit");

    closed.pads[0].copper[0].layer = -1;
    require(check(closed).stub.layer == 1, "second face is free");

    auto tight = fixture(55, false);
    require(check(tight).category == "walled", "missing margin");
    result = check(tight, true, 60);
    require(result.category == "neck-down" && result.stub.width == 60, "legal neck-down");
    tight.nets[0].min_width = 61;
    require(check(tight, true, 60).category == "walled", "net width floor");

    SesData ses;
    ses.wires.push_back({"B", "F.Cu", 10, {{100, -50}, {100, 150}}});
    result = check(open, true, 80, ses);
    require(result.category == "other" && result.evidence == "bare only", "removable wire");
    ses.wires.front().net = "A";
    require(check(open, true, 80, ses).category == "grid-only", "own wire");

    std::cout << "Item 234 pad access fixtures passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
