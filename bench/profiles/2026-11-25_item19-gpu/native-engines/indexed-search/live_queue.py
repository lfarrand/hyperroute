# SPDX-License-Identifier: AGPL-3.0-or-later
"""Use the frozen search's indexed frontier in the live CPU search; compare per-window SHA-256."""
import argparse
from pathlib import Path
import shutil


def replace(src, old, new):
    if src.count(old) != 1:
        raise ValueError("unexpected pinned code around " + old[:60])
    return src.replace(old, new)


def prepare(src, indexed):
    here = Path(__file__).resolve().parent
    output = src / "src"
    search = output / "router_search.cpp"
    code = search.read_text()
    include = '#include "router_internal.hpp"'
    headers = [include, '#include "live_queue_trace.hpp"']
    shutil.copyfile(here / "live_queue_trace.hpp", output / "live_queue_trace.hpp")
    if indexed:
        # Keep the frozen model's offer, minimum selection, sift and tie rules.
        header = (here.parent / "queue-replay/indexed.hpp").read_text()
        header = replace(header, "    std::ostream& trace_;\n", "")
        start = header.index("    explicit IndexedFrontier")
        end = header.index("    bool empty()", start)
        header = header[:start] + '''    void clear() {
        for (auto& heap : heaps_) {
            for (Key k : heap) position_[node(k)] = -1;
            heap.clear();
        }
        size_ = 0;
    }
    void begin(int width, int height, int layers) {
        clear();
        width_ = width;
        height_ = height;
        position_.resize(std::size_t(width) * height * layers, -1);
        peak_ = peak_lane_ = offers_ = decreases_ = retained_ = 0;
    }
''' + header[end:]
        header = replace(header, '        trace_ << "pop " << first << \'\\n\';\n', "")
        start = header.index("    void finish()")
        header = header[:start] + "};\n"
        (output / "live_frontier.hpp").write_text(header)
        headers.append('#include "live_frontier.hpp"')
        code = replace(code, '    detail::RadixHeap& open = cx.heap;\n    open.clear();',
                       '    static thread_local IndexedFrontier open;\n    open.begin(nx_, ny_, nl_);')
        # A thread_local object can be referenced without capture.
        code = replace(code, 'auto push = [&open](float f, int node)', 'auto push = [](float f, int node)')
    code = replace(code, include, "\n".join(headers))
    code = replace(code, '    ++cx.search_gen;', '    indexed_search::WindowTrace trace(net, rx0, ry0, rx1, ry1);\n    ++cx.search_gen;')
    code = replace(code, '        if (!std::isfinite(hn) || (nrec.flags & kFlagExpanded)) continue;\n        ++cx.expansions;',
                   '        if (!std::isfinite(hn) || (nrec.flags & kFlagExpanded)) continue;\n'
                   '        trace.accepted(top);\n        ++cx.expansions;')
    search.write_text(code)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("src", type=Path)
    p.add_argument("--indexed", action="store_true")
    a = p.parse_args()
    prepare(a.src, a.indexed)
