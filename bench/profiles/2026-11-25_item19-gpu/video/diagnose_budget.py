# SPDX-License-Identifier: AGPL-3.0-or-later
"""Count CPU re-settlements using the production search and a captured video window."""
import argparse
import json
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("window",type=Path)
    parser.add_argument("--cxx",default="c++")
    args=parser.parse_args()
    with TemporaryDirectory() as td:
        d=Path(td)
        # Only this standalone diagnostic is instrumented. The timed binary stays untouched.
        code=(HERE/"cpu.cpp").read_text()
        needle="        auto start = Clock::now();"
        code=code.replace(needle, """        size_t skip = sources.size()+goals.size();
        std::vector<uint8_t> visited(n,0);
        int repeats=0, observed=0;
        auto trace_decode = [&](int u,int& l,int& x,int& y) {
            decode(u,l,x,y);
            if (skip) { --skip; return; }
            ++observed;
            if (visited[u]) ++repeats;
            visited[u]=1;
        };
"""+needle).replace("steps,decode,","steps,trace_decode,")
        start=code.index("        std::cout << std::chrono::duration")
        code=code[:start]+'''        if(observed!=expanded) return 3;
        std::cout << expanded << ' ' << (expanded-repeats) << ' ' << repeats << std::endl;
    }
}
'''
        src=d/"diagnose.cpp"
        src.write_text(code)
        exe=d/"diag.exe"
        subprocess.run([args.cxx,"-std=c++20","-O2","-ffp-contract=off","-I",ROOT/"src",src,"-o",exe],check=True)
        lines=subprocess.check_output([exe,args.window],input="run\n",text=True).splitlines()
        expanded,distinct,repeats=map(int,lines[-1].split())
        print(json.dumps(dict(window=args.window.name,expansions=expanded,distinct=distinct,repeats=repeats),indent=2))


if __name__=="__main__":
    main()
