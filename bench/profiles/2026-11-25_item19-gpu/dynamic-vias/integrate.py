# SPDX-License-Identifier: AGPL-3.0-or-later
"""Cache and batch the exact occupancy part of dynamic via checks in a separate native build."""
from pathlib import Path
import shutil
import sys

here=Path(__file__).resolve().parent
root=Path(sys.argv[1]);src=root/"src"
sys.path.insert(0,str(here.parent/"native-via"))
from word_kernel import adapter
vk = adapter().replace("class Kernel {", "class Kernel {\nprotected:", 1)
vk = vk.replace("        check(vkCreateInstance", """#ifdef __APPLE__
        const char* portability = VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME;
        ici.flags = VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
        ici.enabledExtensionCount = 1;
        ici.ppEnabledExtensionNames = &portability;
#endif
        check(vkCreateInstance""").replace("            if(properties.deviceType", """#ifdef __APPLE__
            if(properties.deviceType==VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) { physical=adapter; break; }
#endif
            if(properties.deviceType""").replace("        check(vkCreateDevice", """#ifdef __APPLE__
        const char* subset = "VK_KHR_portability_subset";
        dci.enabledExtensionCount = 1;
        dci.ppEnabledExtensionNames = &subset;
#endif
        check(vkCreateDevice""")
(src/"dynamic_vk.hpp").write_text(vk)
shutil.copy(here/"resident.hpp",src/"resident.hpp")
shutil.copy(here/"persistent.hpp",src/"persistent.hpp")
shutil.copy(here/"cache.hpp",src/"dynamic_cache.hpp")
p=src/"router_internal.hpp"
s=p.read_text().replace("    void allocate_edge_cache();","""    void allocate_edge_cache();
    std::unique_ptr<dyn_via::Cache> dynamic_vias_;""")
key="            if (mx == 0) --blk_nz_[blk_idx(x, y)];\n        }"
assert s.count(key)==1
s=s.replace(key,key+"\n        if (dynamic_vias_ && old_max!=site_occ_[c]) dynamic_vias_->changed(x,y,0,map_epoch_);")
s=s.replace("            if (site_m_nz_[c]++ == 0) ++blk_nz_m_[blk_idx(x, y)];","""            if (site_m_nz_[c]++ == 0) {
                ++blk_nz_m_[blk_idx(x, y)];
                if(dynamic_vias_) dynamic_vias_->changed(x,y,1,map_epoch_);
            }""").replace("            if (--site_m_nz_[c] == 0) --blk_nz_m_[blk_idx(x, y)];","""            if (--site_m_nz_[c] == 0) {
                --blk_nz_m_[blk_idx(x, y)];
                if(dynamic_vias_) dynamic_vias_->changed(x,y,1,map_epoch_);
            }""")
p.write_text(s.replace('#pragma once','#pragma once\n#include "dynamic_cache.hpp"',1))
p=src/"router_search.cpp";s=p.read_text()
key="    layer_cells_ = layer_cells;"
pos=s.index(key,s.index("void GridRouter::allocate()"))+len(key)
s=s[:pos]+'''
    if (const char* mode=std::getenv("HR_DYNAMIC_VIA")) {
        if (opt_.threads!=1 || opt_.speculate!=1) throw std::runtime_error("tile probe requires a single non-speculating worker");
        int r=0;
        for(const auto& vc:via_classes_) r=std::max(r,vc.r);
        dynamic_vias_=std::make_unique<dyn_via::Cache>(nx_,ny_,static_cast<int>(via_classes_.size()),r,mode);
    }'''+s[pos:]
a=s.index("        if (any_blk) {",s.index("int GridRouter::via_check("))
b=s.index("    cx.sites[c].occ = ",a)
part=s[a:b]
key="            const bool interior ="
pos=part.index(key)
part=part[:pos]+'''            dyn_via::Entry entry{};
            if(dynamic_vias_ && (hard_ || !soft_margin_on_)) {
                entry=dynamic_vias_->lookup(p.via_class,hard_,x,y,vc.r,vc.disk,
                                             hard_ ? site_m_nz_.data() : site_occ_.data());
            }
            if(entry.hot && !dynamic_vias_->verify) {
                occ=entry.value;
            } else {
'''+part[pos:]
key="        }\n    }\n"
assert part.endswith(key)
part=part[:-len(key)]+'''                if(entry.field) {
                    if(entry.hot && entry.value!=occ) throw std::runtime_error("stale or incorrect dynamic via occupancy");
                    dynamic_vias_->remember(entry,static_cast<uint16_t>(occ));
                }
            }
'''+key
s=s[:a]+part+s[b:];p.write_text(s)
p=src/"router.cpp";s=p.read_text()
i=s.index("{",s.index("void GridRouter::finish_profile("))+1
p.write_text(s[:i]+'''
    if(dynamic_vias_) dynamic_vias_->finish();
    if(dynamic_vias_) std::cerr << "dynamic vias " << dynamic_vias_->queries << " queries "
            << dynamic_vias_->hits << " hits " << dynamic_vias_->flushes << " flushes "
            << dynamic_vias_->tiles_filled << " tiles " << dynamic_vias_->discarded << " discarded " << dynamic_vias_->input_words() << " input words\\n";
'''+s[i:])
with (root/"CMakeLists.txt").open("a") as f:
    f.write("\nfind_package(Vulkan REQUIRED)\ntarget_link_libraries(kr_core PRIVATE Vulkan::Vulkan)\n")
