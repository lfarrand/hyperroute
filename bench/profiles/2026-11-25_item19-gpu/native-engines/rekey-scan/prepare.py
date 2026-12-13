# SPDX-License-Identifier: AGPL-3.0-or-later
"""Prepare an experimental router that reads the old frontier in storage order on a heuristic change."""
import argparse
from pathlib import Path


def replace_once(text, original, replacement):
    if text.count(original) != 1:
        raise ValueError("unexpected source around " + original[:60])
    return text.replace(original, replacement)


def prepare(root, audit=False):
    header = root / "src/astar_heap.hpp"
    text = header.read_text()
    quad = "    std::size_t size() const { return v_.size(); }"
    text = replace_once(text, quad, quad + """
    template<class Visit>
    void for_each_key(Visit&& visit) const {
        for (uint64_t key : v_) visit(key);
    }""")
    radix = "    std::size_t size() const { return size_; }"
    text = replace_once(text, radix, radix + """
    template<class Visit>
    void for_each_key(Visit&& visit) const {
        low_.for_each_key(visit);
        for (const auto& bucket : buckets_)
            for (uint64_t key : bucket) visit(key);
    }""")

    search = root / "src/router_search.cpp"
    original = """            while (!open.empty()) {
                const uint64_t entry = open.pop();
                const int en = detail::heap_node(entry);
                if (cx.nodes[en].flags & kFlagExpanded) continue;
                cx.rekey_buf.push_back(en);
            }"""
    scan = """            open.for_each_key([&](uint64_t entry) {
                const int en = detail::heap_node(entry);
                if (!(cx.nodes[en].flags & kFlagExpanded)) cx.rekey_buf.push_back(en);
            });"""
    if audit:
        scan += """
            const auto old_size = open.size();
            std::vector<int> ordered;
            while (!open.empty()) {
                const int en = detail::heap_node(open.pop());
                if (!(cx.nodes[en].flags & kFlagExpanded)) ordered.push_back(en);
            }
            std::sort(ordered.begin(), ordered.end());
            std::sort(cx.rekey_buf.begin(), cx.rekey_buf.end());
            if (ordered != cx.rekey_buf) throw std::logic_error("rekey scan changed the surviving entries");
            std::fprintf(stderr, "hr_rekey_scan %zu %zu\\n", old_size, ordered.size());"""
    code = replace_once(search.read_text(), original, scan)
    if audit:
        include = '#include "router_internal.hpp"'
        code = replace_once(code, include, include + '\n#include <cstdio>\n#include <stdexcept>')
    header.write_text(text)
    search.write_text(code)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("--audit", action="store_true")
    args = parser.parse_args()
    prepare(args.root, args.audit)
