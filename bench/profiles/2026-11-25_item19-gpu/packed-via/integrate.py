# SPDX-License-Identifier: AGPL-3.0-or-later
"""Install the packed CPU/GPU comparison into a separate CPU source tree."""
from pathlib import Path
import shutil
import subprocess
import sys

here = Path(__file__).resolve().parent
root = Path(sys.argv[1]).resolve()
via = here.parent / "native-via"
for script in ("integrate.py", "stage.py"):
    subprocess.run([sys.executable, via/script, root], check=True)

p = root / "src/via_gpu.hpp"
s = p.read_text()
a = s.index("    void run(")
b = s.index("        VkBufferCreateInfo", a)
s = s[:a] + """    void packed(uint32_t cols,uint32_t rows,uint32_t radius,uint32_t pad,uint32_t count,
                const std::vector<uint32_t>& input,std::vector<uint32_t>& output) {
        const VkDeviceSize bytes=(input.size()+output.size())*4;
        if(bytes>properties.limits.maxStorageBufferRange) throw std::runtime_error("map exceeds GPU buffer limit");
""" + s[b:]
a = s.index("        ptr[3*words")
b = s.index("        VkDescriptorBufferInfo", a)
s = s[:a] + "        std::memcpy(ptr,input.data(),4*input.size());\n" + s[b:]
s = s.replace("(words+63)/64", "(output.size()+63)/64").replace(
    "w,h,radius,static_cast<uint32_t>(disk.size()),static_cast<uint32_t>(words),gx",
    "cols,rows,radius,pad,count,gx").replace("std::memcpy(sites,ptr+2*words,n);",
                                            "std::memcpy(output.data(),ptr+input.size(),4*output.size());")
p.write_text(s)
p = root / "src/router_grid.cpp"
s = p.read_text()
a = s.index("        auto gpu_scan = ")
b = s.index("        p.via_class = ", a)
s = s[:a] + '''#include "packed.inc"
        const char* mode = std::getenv("HR_PACKED_VIA");
        if (mode && std::string(mode)=="verify") {
            const auto initial=vc.sites;
            std::vector<ViaClass::Site> reference;
            for(int round=0;round<6;++round) for(int i=0;i<3;++i) {
                const int arm=(i+round)%3;
                vc.sites=initial;
                auto t=Clock::now();
                if(arm==0) cpu_scan(); else packed_scan(arm==2);
                const double ms=std::chrono::duration<double,std::milli>(Clock::now()-t).count();
                if(round==0 && i==0) reference=vc.sites;
                if(vc.sites!=reference) throw std::runtime_error("packed via mismatch");
                std::cerr << "packed-pair " << via_classes_.size() << " " << layer_cells << " "
                          << vc.disk.size() << " " << round << " " << arm << " " << ms << "\\n";
            }
        } else if (mode && std::string(mode)=="gpu") packed_scan(true);
        else if (mode && std::string(mode)=="cpu") packed_scan(false);
        else cpu_scan();
''' + s[b:]
p.write_text(s)
shutil.copy(here/"packed.inc", root/"src")
