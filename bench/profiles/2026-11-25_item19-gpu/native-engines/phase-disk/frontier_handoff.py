# SPDX-License-Identifier: AGPL-3.0-or-later
"""Round-trip the live fine-node records and queue inside a complete M4 video route."""
import argparse
from pathlib import Path
import shutil
from instrument import change


def prepare(tree):
    src = tree / "src"
    shutil.copyfile(Path(__file__).resolve().parent.parent / "indexed-search/live_queue_trace.hpp",
                    src / "live_queue_trace.hpp")
    path = src / "router_search.cpp"
    anchor = '#include "router_internal.hpp"'
    change(path, anchor, anchor + '\n#include "live_queue_trace.hpp"')
    change(src / "router_internal.hpp", "    PhaseProfile phase_open_;",
           "    unsigned handoff_ordinal_ = 0;\n    PhaseProfile phase_open_;")
    change(path, "    ++cx.search_gen;", """    if (opt_.threads != 1) throw std::logic_error("single worker required for frontier audit");
    const unsigned ordinal = handoff_ordinal_++;
    indexed_search::WindowTrace trace(net, rx0, ry0, rx1, ry1);
    const bool handoff_phase = phase_open_.name.starts_with("negotiate ") || phase_open_.name == "second chance";
    ++cx.search_gen;""")
    change(path, "        ++cx.expansions;", """        trace.accepted(top);
        if (handoff_phase && cx.expansions - e_start == 8192) {
            // Pop 8193 is in the current stack frame. The heap contains only its successors
            // in pop order, including stale entries. Keep the current key separately.
            std::vector<uint64_t> keys;
            const auto pending = open.size();
            keys.reserve(pending);
            while (!open.empty()) keys.push_back(open.pop());
            if (keys.size() != pending || !std::is_sorted(keys.begin(), keys.end()))
                throw std::logic_error("pending queue count or order changed");
            open.clear();
            for (uint64_t key : keys) open.push(key);

            // Save two streams of logical IDs. A cell unseen in this generation still
            // needs its terminal, goal, neck and target flags. Expanded is generation-local.
            std::vector<uint32_t> seen_ids, flag_ids;
            std::vector<NodeRec> seen_values;
            std::vector<uint8_t> flag_values;
            for (int layer = 0; layer < nl_; ++layer) {
                for (int yy = ry0; yy <= ry1; ++yy) {
                    for (int xx = rx0; xx <= rx1; ++xx) {
                        const auto id = static_cast<uint32_t>(idx(layer, xx, yy));
                        NodeRec& record = cx.nodes[id];
                        if (record.seen == cx.search_gen) {
                            seen_ids.push_back(id);
                            seen_values.push_back(record);
                        } else if (const uint8_t flags = record.flags & ~kFlagExpanded) {
                            flag_ids.push_back(id);
                            flag_values.push_back(flags);
                        }
                        record = NodeRec{};
                    }
                }
            }
            for (std::size_t i = 0; i < seen_ids.size(); ++i) cx.nodes[seen_ids[i]] = seen_values[i];
            for (std::size_t i = 0; i < flag_ids.size(); ++i) cx.nodes[flag_ids[i]].flags = flag_values[i];
            std::fprintf(stderr, "hr_frontier_handoff %u %d %zu %zu %zu %llu\\n",
                         ordinal, nl_, seen_ids.size(), flag_ids.size(), keys.size(),
                         static_cast<unsigned long long>(top));
        }
        ++cx.expansions;""")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("tree", type=Path)
    prepare(parser.parse_args().tree)
