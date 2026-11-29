# SPDX-License-Identifier: AGPL-3.0-or-later
"""Use only persistent flags on entry and the native device path on exit for selected video nets."""
import argparse
import json
from pathlib import Path
import shutil
from instrument import change
from node_access import selected_windows
from sparse_pages import prepare as sparse_prepare


def selected_nets():
    selected = selected_windows() + selected_windows(holdout=True)
    return {phase: sorted({r["net"] for r in selected if r["phase"].startswith(phase)})
            for phase in ("negotiate", "second chance")}


def prepare(tree):
    sparse_prepare(tree, split_flags=True)
    groups = selected_nets()
    (tree / "page-windows.json").unlink()
    (tree / "path-nets.json").write_text(json.dumps(groups, indent=2) + "\n")
    src = tree / "src"
    shutil.copyfile(Path(__file__).with_name("path_exit.mm"), src / "path_exit.mm")
    search = src / "router_search.cpp"
    text = search.read_text()
    start = text.index("    switch (ordinal) {")
    end = text.index("    int page_goal = -1;", start)
    conditions = []
    for phase, nets in groups.items():
        test = 'phase_open_.name.starts_with("negotiate ")' if phase == "negotiate" else 'phase_open_.name == "second chance"'
        conditions.append(f"({test} && (" + " || ".join(f"net == {n}" for n in nets) + "))")
    search.write_text(text[:start] + "    if (" + "\n        || ".join(conditions)
                      + ") cx.nodes.start(ordinal);\n" + text[end:])
    change(search, "            path.clear();\n            for (int c = n;", """            if (cx.nodes.active) {
                page_goal = n;
                return true;
            }
            path.clear();
            for (int c = n;""")
    change(search, "            std::reverse(path.begin(), path.end());\n            page_goal = n;",
           "            std::reverse(path.begin(), path.end());")
    header = src / "sparse_pages.hpp"
    change(header, "template<class T>", """struct PathReply {
    std::vector<int> path;
    U dispatches = 0;
    std::size_t output_words = 0;
};
PathReply recover_path(const std::vector<Buffer>&, const Buffer&, const std::vector<std::uint64_t>&,
                       U board, U touched, U goal, U generation);

template<class T>""")
    change(header, "        std::vector<Entry> entries;", "        U touched = 0;")
    change(header, "                std::memcpy(&record, &original, sizeof(T));", """                std::construct_at(&record);
                record.flags = static_cast<std::uint8_t>(original.flags & 15u);""")
    change(header, "                entries.push_back({id, physical});", "                ++touched;")
    change(search, "    const auto ordinal = page_window_++;", """    static_assert((kFlagTerm | kFlagGoal | kFlagNeck | kFlagTarget) == 15 && kFlagExpanded == 16);
    const auto ordinal = page_window_++;""")
    text = header.read_text()
    start = text.index("        const auto reply = gather(")
    end = text.index("        active.reset();", start)
    header.write_text(text[:start] + '''        PathReply reply;
        if (goal >= 0) {
            reply = recover_path(a.slabs, a.directory, a.masks, static_cast<U>(backing.size()),
                                 a.touched, static_cast<U>(goal), generation);
            path = std::move(reply.path);
        }
        const std::size_t length = goal >= 0 ? path.size() : 0;
        if (length) save("path-" + std::to_string(a.ordinal) + ".bin", path.data(), length*sizeof(int));
        std::fprintf(stderr,"hr_path_exit %u %zu %u %d %u %zu %zu %zu %u %zu\\n",
                     a.ordinal, backing.size(), generation, goal, a.touched, a.masks.size(),
                     a.slabs.size(), length, reply.dispatches, reply.output_words);
''' + text[end:])
    cmake = tree / "CMakeLists.txt"
    change(cmake, "target_sources(kr_core PRIVATE src/sparse_pages.mm)",
           "target_sources(kr_core PRIVATE src/sparse_pages.mm src/path_exit.mm)")
    change(cmake, "set_source_files_properties(src/sparse_pages.mm PROPERTIES",
           "set_source_files_properties(src/sparse_pages.mm src/path_exit.mm PROPERTIES")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    prepare(parser.parse_args().source)
