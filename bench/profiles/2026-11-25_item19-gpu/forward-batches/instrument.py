# SPDX-License-Identifier: AGPL-3.0-or-later
from pathlib import Path
import shutil
import sys

src=Path(sys.argv[1])/"src"
p=src/"router_internal.hpp"
s=p.read_text().replace("    void allocate_edge_cache();","""    void allocate_edge_cache();
    int forward_batch_ = 0;
    std::set<int> forward_nets_;""")
p.write_text("#include <set>\n"+s)
p=src/"router_negotiate.cpp"
s=p.read_text()
pos=s.index("    const bool several = batch.size() > 1;",s.index("std::vector<char> GridRouter::run_batch("))
p.write_text(s[:pos]+"    ++forward_batch_;\n"+s[pos:])
p=src/"router_search.cpp"
s=p.read_text()
start=s.index("bool GridRouter::search_window(")
end=s.index("void GridRouter::mark_neck_zone(",start)
part=s[start:end]
for old,new in [
    ("    ++cx.search_gen;","    if (opt_.threads!=1) throw std::runtime_error(\"capture requires one worker\");\n    ++cx.search_gen;"),
    ("    const long long e_start = cx.expansions;", '#include "forward_capture.inc"\n    const long long e_start = cx.expansions;'),
    ("        ++cx.expansions;", """        if(record) {
            ++taken;
            trace=(trace^local(n))*16777619u;
            trace=(trace^std::bit_cast<uint32_t>(f_pop))*16777619u;
            touched|=(x==rx0 || x==rx1 || y==ry0 || y==ry1);
        }
        ++cx.expansions;"""),
    ("            std::reverse(path.begin(), path.end());","            std::reverse(path.begin(), path.end());\n            finish_forward(true);"),
    ("    }\n    return false;\n}\n\n","    }\n    finish_forward(false);\n    return false;\n}\n\n")]:
    if part.count(old)!=1: raise ValueError(old)
    part=part.replace(old,new)
p.write_text("#include <fstream>\n"+s[:start]+part+s[end:])
shutil.copy(Path(__file__).with_name("capture.inc"),src/"forward_capture.inc")
