# SPDX-License-Identifier: AGPL-3.0-or-later
"""Capture the first 160 qualifying weighted requests in video negotiation passes 2 and 3."""
from pathlib import Path
import sys
import subprocess
subprocess.run([sys.executable,Path(__file__).with_name("live.py"),sys.argv[1],"--capture-only"],check=True)
src=Path(sys.argv[1])/'src'
p=src/'forward_live.inc';s=p.read_text().replace('const char* shader=std::getenv("HR_FORWARD_SHADER");\n', "")
a=s.index('const bool weighted=')
b=s.index('auto local=',a)
s=s[:a]+'''static int samples=0;
if (opt_.threads!=1) throw std::runtime_error("weighted capture requires --threads 1");
const bool weighted=true;
const bool phase_ok=phase_open_.name=="negotiate 2" || phase_open_.name=="negotiate 3";
const bool eligible=samples<160 && phase_ok && !use_heur && !hard_ && !count_dom && single && !p.has_neck &&
        static_cast<int64_t>(fw)*fh*nl_<=32768;
std::vector<uint32_t> reply;
uint32_t taken=0,trace=2166136261u;
const bool verify_gpu=eligible;
std::vector<uint32_t> words;
'''+s[b:]
s=s.replace('    std::vector<uint32_t> words;','')
a=s.index('    static via_probe::Kernel device')
s=s[:a]+'''
}
auto compare_gpu=[&](bool found) {
    if(!eligible)return;
    ++samples;
    words.push_back(taken);words.push_back(trace);words.push_back(cx.met_edge);words.push_back(found?path.size():0);
    if(found) for(int n:path) words.push_back(local(n));
    std::ofstream f("w-"+std::to_string(samples)+".bin",std::ios::binary);
    f.write(reinterpret_cast<const char*>(words.data()),words.size()*4);
    if(!f) throw std::runtime_error("weighted capture failed");
};
'''
p.write_text(s)
