# SPDX-License-Identifier: AGPL-3.0-or-later
"""Install the native Vulkan experiment into a separate source checkout only."""
from pathlib import Path
import shutil
import sys

root=Path(sys.argv[1])
p=root/"src/router_grid.cpp"
s=p.read_text()
start=s.index("        for (int y = vc.r;",s.index("void GridRouter::build_via_classes()"))
end=s.index("        p.via_class = ",start)
original=s[start:end]
s=s[:start]+'''        using Clock = std::chrono::steady_clock;
        auto start = Clock::now();
        const char* shader = std::getenv("HR_VIA_SHADER");
        const bool verify = std::getenv("HR_VIA_VERIFY") != nullptr;
        std::vector<ViaClass::Site> saved, gpu_result;
        if (shader && *shader) {
            if (verify) saved = vc.sites;
            static via_probe::Kernel kernel(shader);
            kernel.run(nx_, ny_, vc.r, vc.lin, free2d.data(), no_via_.data(),
                       reinterpret_cast<uint8_t*>(vc.sites.data()));
            for (auto [c, owner] : vc.mask_owners)
                if (vc.sites[c] == ViaClass::Site::Free) vc.sites[c] = ViaClass::Site::CheckStatic;
            if (verify) { gpu_result = vc.sites; vc.sites.swap(saved); }
        }
        if (!shader || !*shader || verify) {
'''+original+'''        }
        if (verify && shader && *shader && gpu_result != vc.sites) throw std::runtime_error("via-site mismatch");
        auto elapsed = std::chrono::duration<double,std::milli>(Clock::now()-start).count();
        std::cerr << "via scan " << layer_cells << " " << vc.lin.size() << " " << elapsed << " ms\\n";
'''+s[end:]
p.write_text('#include "via_gpu.hpp"\n'+s)
shutil.copy(Path(__file__).with_name("via_gpu.hpp"),root/"src/via_gpu.hpp")
with (root/"CMakeLists.txt").open("a") as f:
    f.write("\nfind_package(Vulkan REQUIRED)\ntarget_link_libraries(kr_core PRIVATE Vulkan::Vulkan)\n")
