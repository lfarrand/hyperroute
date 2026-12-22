# SPDX-License-Identifier: AGPL-3.0-or-later
"""Prepare a private build with per-layer 2x2 node storage during second chance."""
import argparse
from pathlib import Path
import os
import re
import shutil
from instrument import change


def prepare(tree, audit=False):
    src = tree / "src"
    header = src / "router_internal.hpp"
    search = src / "router_search.cpp"
    phase = src / "router_negotiate.cpp"

    # Redirect logical-ID access in helpers, including the hard-path checker.
    for path in (header, search, src / "router.cpp"):
        data = path.read_text()
        data = re.sub(r"cx\.nodes\[([^\[\]\n]+)\]", r"cx.node_at(\1)", data)
        if "cx.nodes[" in data:
            raise ValueError(f"unhandled node access in {path}")
        path.write_text(data)
    change(search, "        const NodeRec* const nodes = cx.nodes.data();\n", "")
    start = search.read_text().index("bool GridRouter::search_window(")
    before, body = search.read_text()[:start], search.read_text()[start:]
    before = re.sub(r"(?<![\w.])nodes\[([nuv])\]\.flags", r"cx.node_at(\1).flags", before)
    search.write_text(before + body)

    anchor = "        detail::PageVec<NodeRec> nodes;"
    change(header, anchor, anchor + """
        bool tiled = false;
        uint32_t node_width = 0, node_height = 0;
        detail::FastDiv node_div_x, node_div_y;
        std::size_t tile_pitch = 0, plane_stride = 0;
        std::size_t tile_id(int layer, int x, int y) const {
            return layer * plane_stride + ((y / 2) * tile_pitch + x / 2) * 4 + (y % 2) * 2 + x % 2;
        }
        std::size_t tile_id(uint32_t id) const {
            const auto row = node_div_x.div(id);
            const auto layer = node_div_y.div(row);
            return tile_id(layer, id - row * node_width, row - layer * node_height);
        }
        NodeRec& node_at(uint32_t id) { return nodes[tiled ? tile_id(id) : id]; }
        const NodeRec& node_at(uint32_t id) const { return nodes[tiled ? tile_id(id) : id]; }
""")
    # One dispatch per window keeps the original address arithmetic in the flat fine loop.
    decl = re.search(r"    bool search_window\(Ctx& cx,[^;]+;", header.read_text()).group()
    change(header, decl, decl + "\n    template<bool Tiled>\n" + decl.replace("search_window(", "layout_window("))
    signature = re.search(r"bool GridRouter::search_window\(Ctx& cx,[^{}]+\{", search.read_text()).group()
    args = "(cx, net, sources, tbox, rx0, ry0, rx1, ry1, path)"
    replacement = (signature + "\n    if (cx.tiled) return layout_window<true>" + args +
                   ";\n    return layout_window<false>" + args + ";\n}\n\ntemplate<bool Tiled>\n" +
                   signature.replace("::search_window(", "::layout_window("))
    change(search, signature, replacement)
    data = search.read_text()
    start = data.index("bool GridRouter::layout_window(")
    end = data.index("\nvoid GridRouter::mark_neck_zone", start)
    body = data[start:end]
    body = body.replace("                NodeRec* const nodes = cx.nodes.data();\n", "")
    body = body.replace("cx.node_at(n);", "node_xyz(n, l, x, y);")
    body = body.replace("nodes[nb];", "node_xyz(nb, l, xx, yy);")
    body = body.replace("cx.node_at(nb);", "node_xyz(nb, l, xx, yy);", 1)
    body = body.replace("cx.node_at(nb);", "node_xyz(nb, l2, x, y);")
    if body.count("node_xyz(") != 5:
        raise ValueError("fine planar/via loop changed")
    body = body.replace("cx.node_at(", "node_id(")
    body = body.replace("    ++cx.search_gen;", """    auto node_xyz = [&](int id, int l, int x, int y) -> NodeRec& {
        if constexpr (Tiled) return cx.nodes[cx.tile_id(l, x, y)];
        return cx.nodes[id];
    };
    auto node_id = [&](int id) -> NodeRec& {
        if constexpr (Tiled) return cx.nodes[cx.tile_id(id)];
        return cx.nodes[id];
    };
    ++cx.search_gen;""")
    search.write_text(data[:start] + body + data[end:])

    anchor = "    second_chance(cx, order, 0, t);"
    change(phase, anchor, """    // Keep logical node IDs, parent IDs and heap ties. Charge both full-table
    // copies and the padded allocation to the same phase as the search.
    cx.node_width = nx_;
    cx.node_height = ny_;
    cx.node_div_x = div_x_;
    cx.node_div_y = div_y_;
    cx.tile_pitch = (static_cast<std::size_t>(nx_) + 1) / 2;
    cx.plane_stride = cx.tile_pitch * ((static_cast<std::size_t>(ny_) + 1) / 2) * 4;
    detail::PageVec<NodeRec> flat(cx.nodes.get_allocator());
    if (!cx.nodes.empty()) {
        flat.resize(cx.plane_stride * nl_);
        for (std::size_t i = 0; i < cx.nodes.size(); ++i) flat[cx.tile_id(i)] = cx.nodes[i];
        flat.swap(cx.nodes);
        cx.tiled = true;
    }
    second_chance(cx, order, 0, t);
    if (cx.tiled) {
        for (std::size_t i = 0; i < flat.size(); ++i) flat[i] = cx.nodes[cx.tile_id(i)];
        cx.nodes.swap(flat);
        cx.tiled = false;
        std::fprintf(stderr, "hr_chance_tiles %zu %zu %zu\\n", cx.nodes.size(), flat.size(), sizeof(NodeRec));
    }""")
    # Release the temporary table before closing the second-chance phase.
    body = phase.read_text()
    start = body.index("    // Keep logical node IDs")
    end = body.index("    check_maps();", start)
    phase.write_text(body[:start] + "    {\n" + "".join("    " + line for line in body[start:end].splitlines(True))
                     + "    }\n" + body[end:])
    if audit:
        trace = Path(__file__).resolve().parent.parent / "indexed-search/live_queue_trace.hpp"
        if os.name == "nt":
            trace = Path(__file__).with_name("chance_windows_trace.hpp")
            cmake = tree / "CMakeLists.txt"
            with cmake.open("a") as out:
                out.write("\ntarget_link_libraries(kr_core PUBLIC bcrypt)\n")
        shutil.copyfile(trace, src / "live_queue_trace.hpp")
        change(search, '#include "router_internal.hpp"', '#include "router_internal.hpp"\n#include "live_queue_trace.hpp"\n#include <optional>')
        change(search, "    auto node_xyz =", """    std::optional<indexed_search::WindowTrace> trace;
    if constexpr (Tiled) trace.emplace(net, rx0, ry0, rx1, ry1);
    auto node_xyz =""")
        change(search, "        ++cx.expansions;", "        if constexpr (Tiled) trace->accepted(top);\n        ++cx.expansions;")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("tree", type=Path)
    parser.add_argument("--audit", action="store_true")
    args = parser.parse_args()
    prepare(args.tree, args.audit)
