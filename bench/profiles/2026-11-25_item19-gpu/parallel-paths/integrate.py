# SPDX-License-Identifier: AGPL-3.0-or-later
"""Add the correctness probe to an isolated CPU source tree using the existing weighted capture."""
from pathlib import Path
import subprocess
import sys

src = Path(sys.argv[1]).resolve()
base = Path(__file__).resolve().parents[1]
subprocess.run([sys.executable, base / "forward-batches/weighted_capture.py", src], check=True)
p = src / "src/forward_live.inc"
s = p.read_text()
guard = 'if (opt_.threads!=1)'
eligible = 'const bool eligible=samples<160'
if s.count(guard) != 1 or s.count(eligible) != 1:
    raise ValueError("weighted eligibility changed")
s = s.replace(guard, 'const bool enabled=std::getenv("HR_PARALLEL_CANDIDATES")!=nullptr;\nif (enabled && opt_.threads!=1)')
s = s.replace(eligible, 'const bool eligible=enabled && samples<160')
needle = '    if(!f) throw std::runtime_error("weighted capture failed");'
if s.count(needle) != 1:
    raise ValueError("weighted capture layout changed")
p.write_text(s.replace(needle, needle + r'''
    f.close();
    if(!f) throw std::runtime_error("could not commit weighted capture");
    if(!found) return;
    std::cout << "HR_CANDIDATE " << samples << std::endl;
    int serial = 0, length = 0;
    if(!(std::cin >> serial >> length) || serial != samples || length < 0 || length > fw*fh*nl_)
        throw std::runtime_error("invalid GPU candidate reply");
    ++forward_done_;
    forward_expansions_+=taken;
    if(!length) return;
    std::vector<int> candidate;
    for(int k=0;k<length;++k) {
        int cell;
        if(!(std::cin >> cell) || cell < 0 || cell >= fw*fh*nl_)
            throw std::runtime_error("invalid GPU candidate node");
        candidate.push_back(static_cast<int>(idx(cell/(fw*fh),rx0+cell%fw,ry0+cell/fw%fh)));
    }
    path=std::move(candidate);
'''))
