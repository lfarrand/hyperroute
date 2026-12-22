# SPDX-License-Identifier: AGPL-3.0-or-later
"""Replay live fine-window sources in the GPU seed-list order using the original host heap."""
from pathlib import Path
import sys

from live_queue import prepare, replace


def instrument(root):
    prepare(root, indexed=False)
    path = root / "src/router_search.cpp"
    code = path.read_text()
    marker = """    for (int s : sources) {
        int l, x, y;
        decode(s, l, x, y);
        if (cx.nodes[s].seen != cx.search_gen) continue;"""
    code = replace(code, marker, """    struct Entry { unsigned local, cost, priority; };
    std::array<std::vector<Entry>, 32> seed_lanes;
    unsigned offered = 0;
    const unsigned width = rx1 - rx0 + 1, height = ry1 - ry0 + 1;
""" + marker)
    code = replace(code, "        push(hv, s);", """        const unsigned local_x = unsigned(x - rx0), local_y = unsigned(y - ry0);
        const unsigned local = (unsigned(l) * height + local_y) * width + local_x;
        auto& lane = seed_lanes[(local_x + 5 * local_y + 8 * unsigned(l)) & 31];
        lane.push_back({local, std::bit_cast<unsigned>(cx.nodes[s].g), std::bit_cast<unsigned>(hv)});
        ++offered;""")
    marker = "    const int layer_stride = nx_ * ny_;\n    const long long e_start"
    code = replace(code, marker, """    unsigned unique = 0, nonempty = 0, peak = 0;
    for (auto& lane : seed_lanes) {
        std::stable_sort(lane.begin(), lane.end(), [](Entry a, Entry b) { return a.local < b.local; });
        unsigned lane_count = 0;
        for (std::size_t i = 0; i < lane.size(); ++i) {
            const auto& e = lane[i];
            if (i + 1 < lane.size() && lane[i + 1].local == e.local) {
                if (lane[i+1].cost != e.cost || lane[i+1].priority != e.priority)
                    throw std::runtime_error("duplicate live seed has incompatible cost or priority");
                continue;
            }
            const unsigned row = e.local / width;
            const int global = idx(int(row / height), rx0 + int(e.local % width), ry0 + int(row % height));
            if (std::bit_cast<unsigned>(cx.nodes[global].g) != e.cost)
                throw std::runtime_error("seed path cost changed during packing");
            push(std::bit_cast<float>(e.priority), global);
            ++lane_count;
        }
        nonempty += lane_count != 0;
        peak = std::max(peak, lane_count);
        unique += lane_count;
    }
    std::fprintf(stderr, "hr_seed_list %d %d %d %d %d %u %u %u %u\\n",
                 net, rx0, ry0, rx1, ry1, offered, unique, nonempty, peak);
""" + marker)
    path.write_text("#include <bit>\n" + code)


if __name__ == "__main__":
    instrument(Path(sys.argv[1]))
