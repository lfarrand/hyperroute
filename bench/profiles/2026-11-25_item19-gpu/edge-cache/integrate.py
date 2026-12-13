# SPDX-License-Identifier: AGPL-3.0-or-later
"""Build a separate native router that accepts GPU certificates for cached edge checks."""
from pathlib import Path
import shutil
import sys

here = Path(__file__).resolve().parent
root = Path(sys.argv[1])
src = root / "src"

# Use the same Vulkan device, pipeline, memory and submission code as the via experiment.
adapter = (here.parent / "native-via/via_gpu.hpp").read_text()
a = adapter.index("    void run(")
b = adapter.index("        VkBufferCreateInfo", a)
adapter = adapter[:a] + """    void edges(uint32_t w,uint32_t h,uint32_t tx,uint32_t ty,uint32_t nodes,
               const std::vector<int32_t>& input,std::vector<int32_t>& output) {
        VkDeviceSize bytes=(input.size()+output.size())*sizeof(int32_t);
        if(bytes>properties.limits.maxStorageBufferRange) throw std::runtime_error("edge buffer exceeds device limit");
""" + adapter[b:]
a = adapter.index("        ptr[3*words")
b = adapter.index("        VkDescriptorBufferInfo", a)
adapter = adapter[:a] + "        std::memcpy(ptr,input.data(),input.size()*4);\n" + adapter[b:]
adapter = adapter.replace("(words+63)/64", "(uint64_t(nodes)+63)/64")
adapter = adapter.replace("w,h,radius,static_cast<uint32_t>(disk.size()),static_cast<uint32_t>(words),gx", "w,h,tx,ty,nodes,gx")
adapter = adapter.replace("std::memcpy(sites,ptr+2*words,n);", "std::memcpy(output.data(),ptr+input.size(),output.size()*4);")
(src / "edge_gpu.hpp").write_text(adapter)
shutil.copy(here / "bounds.inc", src)
p = src / "router_grid.cpp"
s = p.read_text()
a = s.index("\n}", s.index("void GridRouter::allocate_edge_cache()"))
p.write_text('#include "edge_gpu.hpp"\n' + s[:a] + '\n#include "bounds.inc"\n' + s[a:])
p = src / "router_internal.hpp"
s = p.read_text().replace("    void allocate_edge_cache();", """    void allocate_edge_cache();
    std::vector<int32_t> edge_probe_expected_;
    uint64_t edge_probe_checked_ = 0;""")
p.write_text(s)
p = src / "router_search.cpp"
s = p.read_text().replace("    if (v) v->store(res,", """    if (v && !edge_probe_expected_.empty()) {
        const auto certificate = edge_probe_expected_[v - edge_val_.data()];
        if (certificate != kUnknown) {
            if (certificate != res) throw std::runtime_error("edge GPU certificate mismatch");
            ++edge_probe_checked_;
        }
    }
    if (v) v->store(res,""", 1)
p.write_text(s)
p = src / "router.cpp"
s = p.read_text()
start = s.index("void GridRouter::finish_profile(")
a = s.index("{", start)
p.write_text('#include <iostream>\n'+s[:a+1]+'\n    if (!edge_probe_expected_.empty()) std::cerr << "edge certificates verified " << edge_probe_checked_ << "\\n";'+s[a+1:])
with (root/"CMakeLists.txt").open("a") as f:
    f.write("\nfind_package(Vulkan REQUIRED)\ntarget_link_libraries(kr_core PRIVATE Vulkan::Vulkan)\n")
