# SPDX-License-Identifier: AGPL-3.0-or-later
"""Route eighteen selected fine searches through first-touch, Metal-visible node pages."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
from instrument import change
from node_access import selected_windows
from window_modes import prepare as record_modes


def prepare(tree, split_flags=False):
    record_modes(tree)
    here = Path(__file__).resolve().parent
    src = tree / "src"
    windows = selected_windows() + selected_windows(holdout=True)
    if split_flags:
        # Largest accepted stream in each original weighted stratum and greatest
        # touched/current-generation ratio in the first-touch holdout for each phase.
        selected = {3775, 11422, 19950, 20411}
        windows = [w for w in windows if w["ordinal"] in selected]
        if len(windows) != 4:
            raise ValueError("sparse flag comparison windows changed")
    (tree/"page-windows.json").write_text(json.dumps(windows, indent=2)+"\n")
    for name in ("sparse_pages.hpp","sparse_pages.mm"):
        shutil.copyfile(here/name, src/name)
    header = src/"router_internal.hpp"
    change(header, '#include "page_alloc.hpp"', '#include "page_alloc.hpp"\n#include "sparse_pages.hpp"')
    change(header, 'detail::PageVec<NodeRec> nodes;', 'sparse_pages::Store<NodeRec> nodes;')
    change(header, 'for (auto& r : cx.nodes) r.*mark = 0;', 'for (auto& r : cx.nodes.backing) r.*mark = 0;')
    change(header, '    PhaseProfile phase_open_;', '    unsigned page_window_ = 0;\n    PhaseProfile phase_open_;')
    search = src/"router_search.cpp"
    change(search, "cx.nodes = detail::", "cx.nodes.backing = detail::")
    change(search, "cx.nodes.assign(n, NodeRec{});", "cx.nodes.backing.assign(n, NodeRec{});")
    change(search, "        const NodeRec* const nodes = cx.nodes.data();", "        const auto& nodes = cx.nodes;")
    change(search, "                NodeRec* const nodes = cx.nodes.data();", "                auto& nodes = cx.nodes;")
    if split_flags:
        text = search.read_text()
        start = text.index("bool GridRouter::activate_coarse_heuristic(")
        end = text.index("bool GridRouter::search_window(", start)
        coarse = text[start:end]
        # These are reads of kFlagTerm and kFlagNeck, both fixed inside the window.
        # Pin the reviewed scope, including the local alias and the combined two-node mask.
        expected = "59338c848aafa62f65b94d9701326b4dc97c0ee3363e1f0f9dd779be59cb832f"
        if hashlib.sha256(coarse.encode()).hexdigest() != expected:
            raise ValueError("coarse flag lookup changed")
        coarse = coarse.replace("cx.nodes[", "cx.nodes.backing[").replace(
            "const auto& nodes = cx.nodes;", "const auto& nodes = cx.nodes.backing;")
        search.write_text(text[:start]+coarse+text[end:])
    cases = "\n".join(f"    case {w['ordinal']}:" for w in windows)
    change(search, "    ++cx.searches;", """    ++cx.searches;
    const auto ordinal = page_window_++;
    switch (ordinal) {
CASES
        cx.nodes.start(ordinal);
        break;
    }
    int page_goal = -1;
    struct ReturnPages {
        Ctx& cx;
        int& goal;
        std::vector<int>& path;
        ~ReturnPages() noexcept(false) {
            if (!std::uncaught_exceptions()) cx.nodes.finish(goal, cx.search_gen, path);
        }
    } return_pages{cx, page_goal, path};""".replace("CASES",cases))
    change(search, "            std::reverse(path.begin(), path.end());", "            std::reverse(path.begin(), path.end());\n            page_goal = n;")
    with (tree/"CMakeLists.txt").open("a") as f:
        f.write("""
target_sources(kr_core PRIVATE src/sparse_pages.mm)
set_property(TARGET kr_core PROPERTY OBJCXX_STANDARD 20)
set_source_files_properties(src/sparse_pages.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc;-ffp-contract=off")
""")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source",type=Path)
    parser.add_argument("--split-flags", action="store_true")
    args = parser.parse_args()
    prepare(args.source, args.split_flags)
