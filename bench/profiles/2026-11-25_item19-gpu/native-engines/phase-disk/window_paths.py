# SPDX-License-Identifier: AGPL-3.0-or-later
"""Capture original parent paths and failures in order from a complete single-worker route."""
import argparse
from pathlib import Path
from instrument import change
from window_modes import prepare as record_modes


def prepare(tree):
    record_modes(tree)
    search = tree / "src/router_search.cpp"
    change(search, '#include "live_queue_trace.hpp"', '#include "live_queue_trace.hpp"\n#include <fstream>')
    change(search, "    ++cx.searches;", """    ++cx.searches;
    struct PathJournal {
        const std::vector<int>& path;
        unsigned ordinal;
        bool found = false;
        ~PathJournal() noexcept(false) {
            if (std::uncaught_exceptions()) return;
            static std::ofstream out("window-paths.bin", std::ios::binary);
            out.exceptions(std::ios::badbit | std::ios::failbit);
            const uint32_t size = found ? static_cast<uint32_t>(path.size()) : 0u;
            if (found && !size) throw std::logic_error("successful window without a path");
            const uint32_t header[] = {ordinal, size};
            out.write(reinterpret_cast<const char*>(header), sizeof(header));
            if (size) out.write(reinterpret_cast<const char*>(path.data()), size*sizeof(int));
        }
    } journal{path, path_window_++};""")
    change(search, "            std::reverse(path.begin(), path.end());",
           "            std::reverse(path.begin(), path.end());\n            journal.found = true;")
    change(tree / "src/router_internal.hpp", "    PhaseProfile phase_open_;",
           "    unsigned path_window_ = 0;\n    PhaseProfile phase_open_;")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    prepare(parser.parse_args().source)
