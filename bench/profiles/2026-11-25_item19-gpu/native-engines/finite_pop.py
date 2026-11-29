# SPDX-License-Identifier: AGPL-3.0-or-later
"""Apply the finite-heuristic pop experiment to an isolated native router source tree."""
import argparse
from pathlib import Path


def replace(path, old, new):
    code = path.read_text()
    if code.count(old) != 1:
        raise ValueError(f"expected one occurrence of {old!r} in {path}")
    path.write_text(code.replace(old, new))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("--audit", action="store_true", help="shadow the removed check and hash every accepted pop")
    args = parser.parse_args()
    src = args.source / "src"
    search = src / "router_search.cpp"
    old = """        int l, x, y;
        decode(n, l, x, y);
        NodeRec& nrec = cx.nodes[n];
        float gn = nrec.g;
        const float hn = h(l, x, y);
        if (!std::isfinite(hn) || (nrec.flags & kFlagExpanded)) continue;
        ++cx.expansions;"""
    shadow = ""
    trace = ""
    if args.audit:
        replace(src / "router_internal.hpp", "    void allocate_edge_cache();", """    void allocate_edge_cache();
    uint64_t pop_trace_ = 14695981039346656037ull, accepted_pops_ = 0, pop_windows_ = 0;
    uint64_t popped_by_stage_[3]{}, stale_by_stage_[3]{};""")
        replace(search, """    ++cx.search_gen;""", """    if (opt_.threads != 1 || opt_.speculate != 1)
        throw std::runtime_error("finite-pop audit requires one non-speculating worker");
    ++pop_windows_;
    ++cx.search_gen;""")
        shadow = """        const unsigned stage = heur_fine_active ? 2 : heur_b4_active ? 1 : 0;
        ++popped_by_stage_[stage];
        if (nrec.flags & kFlagExpanded) ++stale_by_stage_[stage];
        int old_l, old_x, old_y;
        decode(n, old_l, old_x, old_y);
        if (!std::isfinite(h(old_l, old_x, old_y)))
            throw std::runtime_error("nonfinite heuristic on queued node");
"""
        trace = """        ++accepted_pops_;
        pop_trace_ = (pop_trace_ ^ pop_windows_) * 1099511628211ull;
        pop_trace_ = (pop_trace_ ^ top) * 1099511628211ull;
"""
        router = src / "router.cpp"
        text = router.read_text()
        begin = text.index("{", text.index("void GridRouter::finish_profile(")) + 1
        router.write_text("#include <iostream>\n" + text[:begin] + """
    std::cerr << "finite-pop trace " << pop_trace_ << ' ' << accepted_pops_ << ' ' << pop_windows_ << '\\n';
    for (int i = 0; i < 3; ++i)
        std::cerr << "finite-pop stage " << i << ' ' << popped_by_stage_[i] << ' ' << stale_by_stage_[i] << '\\n';
""" + text[begin:])
    new = """        // Every push checked h. Activating a new map rebuilds the queue
        // from finite entries before expansion resumes.
        NodeRec& nrec = cx.nodes[n];
""" + shadow + """        if (nrec.flags & kFlagExpanded) continue;
        int l, x, y;
        decode(n, l, x, y);
        const float gn = nrec.g;
""" + trace + """        ++cx.expansions;"""
    replace(search, old, new)


if __name__ == "__main__":
    main()
