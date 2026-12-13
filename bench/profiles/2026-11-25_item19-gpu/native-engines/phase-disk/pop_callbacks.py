# SPDX-License-Identifier: AGPL-3.0-or-later
"""Mark real host callbacks within accepted fine pops and rekeys between them."""
import argparse
from pathlib import Path
import shutil
from instrument import change
from node_access import selected_windows
from window_modes import prepare as record_modes


def prepare(tree):
    record_modes(tree)
    src = tree/"src"
    shutil.copyfile(Path(__file__).with_name("pop_callbacks.hpp"), src/"pop_callbacks.hpp")
    search = src/"router_search.cpp"
    change(search, '#include "router_internal.hpp"', '#include "router_internal.hpp"\n#include "pop_callbacks.hpp"')
    change(src/"router_internal.hpp", "    PhaseProfile phase_open_;",
           "    unsigned callback_window_ = 0;\n    PhaseProfile phase_open_;")
    windows = selected_windows()+selected_windows(holdout=True)
    cases = ' '.join(f"case {w['ordinal']}:" for w in windows)
    change(search, "    ++cx.search_gen;", f"""    const auto ordinal = callback_window_++;
    const bool save_callbacks = [ordinal]() {{
        switch (ordinal) {{ {cases} return true; default: return false; }}
    }}();
    pop_callbacks::Window callbacks{{ordinal,
        phase_open_.name.starts_with("negotiate ") || phase_open_.name == "second chance", save_callbacks}};
    ++cx.search_gen;""")
    change(search, "        trace.accepted(top);", "        pop_callbacks::Window::Pop callback_pop(callbacks);\n        trace.accepted(top);")
    anchor = "auto trigger_rekey = [&](bool fine_stage) -> bool {"
    change(search, anchor, anchor+"\n            callbacks.rekey_pending = true;")
    for anchor,event in [("    ++cx.edge_misses;", "edge_miss"), ("double width) const {\n    ++cx.exact_checks;", "exact"),
                         ("int GridRouter::via_check(Ctx& cx, int net, int x, int y) {", "via_request"),
                         ("    ++cx.via_checks;", "via_miss"),
                         ("bool GridRouter::recent_via_near(const Ctx& cx, int n, int x, int y, double spacing) const {", "parent_walk")]:
        change(search, anchor, anchor+f"\n    pop_callbacks::mark(pop_callbacks::{event});")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    prepare(parser.parse_args().source)
