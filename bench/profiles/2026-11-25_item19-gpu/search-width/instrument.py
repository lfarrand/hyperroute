# SPDX-License-Identifier: AGPL-3.0-or-later
from pathlib import Path
import shutil
import sys

root=Path(sys.argv[1])/"src"
p=root/"router_search.cpp"
s=p.read_text()
start=s.index("bool GridRouter::search_window(")
end=s.index("void GridRouter::mark_neck_zone(",start)
part=s[start:end]
for old,new in [
    ("    ++cx.search_gen;", "    if (opt_.threads != 1) throw std::runtime_error(\"width probe requires --threads 1\");\n    width_probe::Window width(phase_open_.name,cx.nodes.size());\n    ++cx.search_gen;"),
    ("auto push = [&open](float f, int node) {", "auto push = [&open,&width](float f, int node) { width.push(node);"),
    ("            cx.rekey_buf.clear();", "            width.flush();\n            cx.rekey_buf.clear();"),
    ("        ++cx.expansions;", "        width.expand(std::bit_cast<uint32_t>(f_pop),n);\n        ++cx.expansions;"),
]:
    if part.count(old)!=1: raise ValueError(f"Unexpected patch point {old!r}")
    part=part.replace(old,new)
p.write_text('#include "probe.hpp"\n'+s[:start]+part+s[end:])
shutil.copy(Path(__file__).with_name("probe.hpp"),root/"probe.hpp")
