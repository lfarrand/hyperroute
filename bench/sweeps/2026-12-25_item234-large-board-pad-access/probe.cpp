// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Use the geometry checks of item 127 with the class limits of the large boards.
#ifndef PAD_ACCESS_TEST
#define PAD_ACCESS_TEST
#define LARGE_BOARD_MAIN
#endif
#include "../2026-12-19_item127-pad-access/probe.cpp"

namespace {
RuleFloor class_floor(const std::string& val) {
    const auto eq = val.rfind('=');
    if (eq == std::string::npos || eq == 0)
        throw std::runtime_error("Invalid class limit " + val);
    RuleFloor f;
    f.target = RuleFloor::Target::Class;
    f.pattern = val.substr(0, eq);
    f.clearance = std::stod(val.substr(eq + 1));
    if (!valid_length_um(f.clearance) || f.clearance <= 0)
        throw std::runtime_error("Invalid clearance " + val);
    return f;
}

[[maybe_unused]] void large_probe(Board board, const SesData& ses, const RouterOptions& raw,
                                  const std::vector<RuleFloor>& floors) {
    apply_rule_floors(board, floors);
    const auto opt = detail::with_margin(raw);
    const Board snapshot = freeze(board, ses);
    const StaticChecker bare(board, opt), frozen(snapshot, opt);
    double narrow = 1e300;
    for (const auto& net : board.nets) {
        if (net.pads.size() < 2) continue;
        int on = 0;
        for (int p : net.pads)
            if (board.pad_place(board.pads.at(p)) == PadPlace::OnBoard && ++on == 2) break;
        if (on == 2) narrow = std::min(narrow, net.width > 0 ? net.width : board.default_width);
    }
    std::string line;
    while (std::getline(std::cin, line)) {
        const auto split = line.find('\t');
        if (split == std::string::npos || split + 3 >= line.size() || line[split + 2] != '\t' ||
            (line[split + 1] != '0' && line[split + 1] != '1'))
            throw std::runtime_error("bad request");
        const int n = board.net_index(line.substr(0, split));
        if (n < 0) throw std::runtime_error("unknown net " + line.substr(0, split));
        const auto& net = board.nets.at(n);
        const std::string pin_name = line.substr(split + 3);
        const Pad* target = nullptr;
        for (int index : net.pads) {
            const Pad& pad = board.pads.at(index);
            if (pad.ref + "-" + pad.pin != pin_name) continue;
            if (target) throw std::runtime_error("ambiguous pad " + line);
            target = &pad;
        }
        if (!target || target->net != n || target->copper.empty())
            throw std::runtime_error("unknown pad " + line);
        const double width = net.width > 0 ? net.width : board.default_width;
        const auto result = audit(board, bare, frozen, *target, line[split + 1] == '1',
                                  width, narrow, opt.neckdown_um);
        std::cout << std::setprecision(17) << detail::net_clearance(board, n, opt) << '\t' << width << '\t' << narrow << '\t'
                  << result.category << '\t' << result.evidence << '\t';
        if (const auto& e = result.stub)
            std::cout << board.layers.at(e.layer).name << '\t' << e.width << '\t'
                      << e.a.x << '\t' << e.a.y << '\t' << e.b.x << '\t' << e.b.y;
        else
            std::cout << "\t\t\t\t\t";
        std::cout << '\n';
    }
}
}  // namespace

#ifdef LARGE_BOARD_MAIN
int main(int argc, char** argv) try {
    if (argc < 3 || argc % 2 == 0)
        throw std::runtime_error("expected DSN SES and project rule pairs");
    kr::RouterOptions opt;
    std::vector<kr::RuleFloor> floors;
    for (int i = 3; i < argc; i += 2) {
        const std::string key = argv[i];
        const std::string val = argv[i + 1];
        if (key == "--class-clearance-um") {
            floors.push_back(class_floor(val));
            continue;
        }
        const double v = std::stod(val);
        if (!kr::valid_length_um(v)) throw std::runtime_error("invalid rule value");
        if (key == "--edge-clearance-um") opt.edge_clearance_um = v;
        else if (key == "--min-clearance-um") opt.min_clearance_um = v;
        else if (key == "--hole-clearance-um") opt.hole_clearance_um = v;
        else if (key == "--hole-to-hole-um") opt.hole_to_hole_um = v;
        else throw std::runtime_error("unsupported project rule " + key);
    }
    large_probe(kr::read_dsn(kr::read_file(argv[1])), kr::read_ses_file(argv[2]), opt, floors);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
#endif
