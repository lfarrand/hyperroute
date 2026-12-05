# SPDX-License-Identifier: AGPL-3.0-or-later
"""Specialize the existing fine search for the two most frequent measured window modes."""
import argparse
import os
from pathlib import Path

from instrument import change
from window_modes import prepare as record_modes


def prepare(tree, audit):
    if audit:
        if os.name == "nt":
            record_modes(tree, Path(__file__).with_name("chance_windows_trace.hpp"))
            with (tree / "CMakeLists.txt").open("a") as cmake:
                cmake.write("\ntarget_link_libraries(kr_core PUBLIC bcrypt)\n")
        else:
            record_modes(tree)
    header = tree / "src/router_internal.hpp"
    search = tree / "src/router_search.cpp"
    declaration = """    bool search_window(Ctx& cx, int net, const std::vector<int>& sources, const Box& tbox, int rx0, int ry0, int rx1,
                       int ry1, std::vector<int>& path);"""
    change(header, declaration, declaration + """
    enum class WindowMode { general, soft_corridor, penalised_forbid };
    template<WindowMode mode>
    bool search_window_mode(Ctx& cx, int net, const std::vector<int>& sources, const Box& tbox, int rx0, int ry0,
                            int rx1, int ry1, std::vector<int>& path);""")
    signature = """bool GridRouter::search_window(Ctx& cx, int net, const std::vector<int>& sources, const Box& tbox, int rx0, int ry0, int rx1,
                               int ry1, std::vector<int>& path) {"""
    source = search.read_text()
    start = source.index(signature)
    end = source.index("\nvoid GridRouter::mark_neck_zone", start)
    body = source[start+len(signature):end]
    # Keep the original condition in the general instantiation. Each specialised value
    # follows directly from the entry guard. Costs, visits and all queue operations stay in order.
    names = {"hard_": "(mode == WindowMode::general && hard_)",
             "p.has_neck": "(mode == WindowMode::general && p.has_neck)",
             "opt_.count_cost_first": "(mode == WindowMode::general && opt_.count_cost_first)",
             "cx.corr_on": "(mode == WindowMode::general ? cx.corr_on : mode == WindowMode::soft_corridor)",
             "cx.forbid_on": "(mode == WindowMode::general ? cx.forbid_on : mode == WindowMode::penalised_forbid)",
             "penalised()": "(mode == WindowMode::general ? penalised() : mode == WindowMode::penalised_forbid)"}
    for old, new in names.items():
        if old not in body:
            raise ValueError(f"missing search condition {old}")
        body = body.replace(old, new)
    predicate = "p.track_disk.size() == 1 && p.track_disk[0].dx == 0 && p.track_disk[0].dy == 0"
    if body.count(predicate) != 1:
        raise ValueError("single-cell condition changed")
    body = body.replace(predicate, f"mode != WindowMode::general || ({predicate})")
    if audit:
        # The existing full-window trace labels its local counter 'mode'.
        body = body.replace("} mode{", "} observation{").replace("mode.", "observation.")
        body = '\n    std::fprintf(stderr, "hr_search_mode %d\\n", static_cast<int>(mode));' + body
    call = "(cx, net, sources, tbox, rx0, ry0, rx1, ry1, path)"
    stub = signature + """
    const NetPlan& p = plans_[net];
    if (!hard_ && !opt_.count_cost_first && !p.has_neck && """ + predicate + """) {
        if (cx.corr_on && !cx.forbid_on && !penalised())
            return search_window_mode<WindowMode::soft_corridor>CALL;
        if (!cx.corr_on && cx.forbid_on && penalised())
            return search_window_mode<WindowMode::penalised_forbid>CALL;
    }
    return search_window_mode<WindowMode::general>CALL;
}

template<GridRouter::WindowMode mode>
"""
    method = signature.replace("::search_window(", "::search_window_mode(")
    search.write_text(source[:start] + stub.replace("CALL", call) + method + body + source[end:])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("--audit", action="store_true")
    args = parser.parse_args()
    prepare(args.source, args.audit)
