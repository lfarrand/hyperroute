# SPDX-License-Identifier: AGPL-3.0-or-later
"""Precompute the fixed terminal portion of net_window in a private owner-field build."""
import argparse
from pathlib import Path
from instrument import change


def prepare(tree, audit):
    src = tree / "src"
    header = src / "router_internal.hpp"
    grid = src / "router_grid.cpp"
    batch = src / "router_negotiate.cpp"
    router = src / "router.cpp"
    change(header, "struct NetPlan {", "struct NetPlan {\n    Box terminal_box;")
    loop = """    Box b;
    for (const auto& t : plans_[net].terms)
        for (int n : t) b.add(Vec2{static_cast<double>(node_x(n)), static_cast<double>(node_y(n))});"""
    old = "        add_existing_terms(cx, static_cast<int>(ni));"
    setup = """
        p.terminal_box = Box{};
        for (const auto& term : p.terms)
            for (int n : term)
                p.terminal_box.add(Vec2{static_cast<double>(node_x(n)), static_cast<double>(node_y(n))});"""
    if audit:
        change(header, "    Box terminal_box;", "    Box terminal_box;\n    uint64_t terminal_nodes = 0;")
        # form_batch is run on the scheduling thread. Worker batch_clip calls only read boxes.
        change(header, "    PhaseProfile phase_open_;", """    PhaseProfile phase_open_;
    mutable uint64_t batch_box_queries_ = 0, batch_box_terminals_ = 0;
    uint64_t prepared_boxes_ = 0, prepared_terminals_ = 0;""")
        setup += """
        p.terminal_nodes = 0;
        for (const auto& term : p.terms) p.terminal_nodes += term.size();
        ++prepared_boxes_;
        prepared_terminals_ += p.terminal_nodes;"""
        change(batch, loop, loop + """
    const Box& cached = plans_[net].terminal_box;
    if (b.x0 != cached.x0 || b.y0 != cached.y0 || b.x1 != cached.x1 || b.y1 != cached.y1)
        throw std::logic_error("terminal box differs from original scan");""")
        change(batch, "        Box w = net_window(todo[k]);", """        ++batch_box_queries_;
        batch_box_terminals_ += plans_[todo[k]].terminal_nodes;
        Box w = net_window(todo[k]);""")
        change(router, "    if (phase_is_open_) {", """    if (phase_is_open_) {
        std::cerr << "hr_terminal_box " << phase_open_.name << " " << batch_box_queries_
                  << " " << batch_box_terminals_ << " " << prepared_boxes_ << " " << prepared_terminals_ << "\\n";
        batch_box_queries_ = batch_box_terminals_ = prepared_boxes_ = prepared_terminals_ = 0;""")
    else:
        change(batch, loop, "    const Box& b = plans_[net].terminal_box;")
    change(grid, old, old + setup)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("--audit", action="store_true")
    args = parser.parse_args()
    prepare(args.source, args.audit)
