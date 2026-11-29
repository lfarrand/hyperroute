# SPDX-License-Identifier: AGPL-3.0-or-later
"""Collect the actual expansion and area distribution of every fine search on one worker."""
from pathlib import Path
import sys

src=Path(sys.argv[1])/"src"
p=src/"router_search.cpp"
s=p.read_text()
a=s.index("bool GridRouter::search_window(")
b=s.index("void GridRouter::mark_neck_zone(",a)
part=s[a:b]
needle="    ++cx.searches;"
part=part.replace(needle,needle+'''
    if (opt_.threads!=1) throw std::runtime_error("census requires one worker");
    static std::ofstream log("forward-census.tsv");
    static unsigned long long serial=0;
    if (!serial) log<<"call\\tphase\\tnet\\tnodes\\tdefault_class\\thard\\tconcurrent_clip\\tfound\\tactive_heuristic\\tforward_expansions\\tcoarse_expansions\\n";
    const auto call=++serial;
    const auto ex_start=cx.expansions, co_start=cx.coarse_expansions;
    bool seen_heur=false, reached=false;
    auto record=[&] {
        const bool standard=p.track_disk.size()==1 && p.track_disk[0].dx==0 && p.track_disk[0].dy==0 && !p.has_neck;
        log<<call<<'\\t'<<phase_open_.name<<'\\t'<<net<<'\\t'<<static_cast<int64_t>(rx1-rx0+1)*(ry1-ry0+1)*nl_
           <<'\\t'<<standard<<'\\t'<<hard_<<'\\t'<<(cx.concurrent && cx.clipped)<<'\\t'<<reached<<'\\t'<<seen_heur
           <<'\\t'<<(cx.expansions-ex_start)<<'\\t'<<(cx.coarse_expansions-co_start)<<'\\n';
    };
    struct Recorder { decltype(record)& emit; ~Recorder(){emit();} } recorder{record};
''',1)
part=part.replace("if (!activate_coarse_heuristic(","seen_heur=true;\n        if (!activate_coarse_heuristic(")
part=part.replace("std::reverse(path.begin(), path.end());","std::reverse(path.begin(), path.end());\n            reached=true;")
p.write_text("#include <fstream>\n"+s[:a]+part+s[b:])
