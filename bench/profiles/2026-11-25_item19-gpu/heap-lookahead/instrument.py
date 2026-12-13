# SPDX-License-Identifier: AGPL-3.0-or-later
"""Instrument a clean CPU source copy for a single-worker forward-expansion sample."""
from pathlib import Path
import shutil
import sys

src = Path(sys.argv[1]) / "src"
shutil.copy(Path(__file__).with_name("observe.hpp"), src / "observe.hpp")
for filename in ("router_search.cpp", "router.cpp"):
    target = src / filename
    code = target.read_text().replace('#include "router_internal.hpp"', '#include "router_internal.hpp"\n#include "observe.hpp"')
    if filename == "router_search.cpp":
        start = code.index("bool GridRouter::search_window(")
        pos = code.index("    ++cx.search_gen;", start)
        code = code[:pos] + '''    if (opt_.threads != 1 || opt_.speculate != 1)
        throw std::runtime_error("lookahead sample needs one non-speculating worker");
    lookahead::Window lookahead_window;
''' + code[pos:]
        pos = code.index("        ++cx.expansions;", pos)
        code = code[:pos] + '''        lookahead_window.observe(open, cx.nodes, top, hard_ ? 2 : (penalised() ? 1 : 0),
                                 kFlagExpanded, nx_, ny_);
''' + code[pos:]
    else:
        pos = code.index("{", code.index("void GridRouter::finish_profile(")) + 1
        code = code[:pos] + '''
    if (const char* dest=std::getenv("HR_LOOKAHEAD_CSV")) lookahead::write(dest);
''' + code[pos:]
    target.write_text(code)
