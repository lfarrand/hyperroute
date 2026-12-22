# SPDX-License-Identifier: AGPL-3.0-or-later
"""Mark the router's actual run_batch intervals in the existing one-worker ordered-key audit."""
import argparse
from pathlib import Path

from live_queue import replace


def mark(src):
    search = src / "router_search.cpp"
    text = replace(search.read_text(), "    indexed_search::WindowTrace trace(",
                   """    if (opt_.threads != 1) throw std::logic_error("batch trace requires one worker");
    std::fprintf(stderr, "hr_window_phase\\t%s\\t%d\\n", phase_open_.name.c_str(), int(cx.concurrent));
    indexed_search::WindowTrace trace(""")
    search.write_text(text)
    negotiate = src / "router_negotiate.cpp"
    before, marker, body = negotiate.read_text().partition("std::vector<char> GridRouter::run_batch(")
    if not marker:
        raise ValueError("missing run_batch")
    idx = body.index("    return deferred;")
    section, rest = body[:idx], body[idx:]
    section = replace(section, "    const bool several =", """    std::fprintf(stderr, "hr_batch_begin\\t%s\\t%zu\\n", phase_open_.name.c_str(), batch.size());
    const bool several =""")
    section = replace(section, "        route_batch_net(cx, batch, k);", """        std::fprintf(stderr, "hr_member_begin\\t%zu\\t%d\\n", k, batch[k]);
        route_batch_net(cx, batch, k);
        std::fprintf(stderr, "hr_member_end\\n");""")
    negotiate.write_text('#include <cstdio>\n' + before + marker + section + '    std::fprintf(stderr, "hr_batch_end\\n");\n' + rest)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("src", type=Path)
    mark(parser.parse_args().src)
