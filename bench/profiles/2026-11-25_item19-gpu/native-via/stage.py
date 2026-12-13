# SPDX-License-Identifier: AGPL-3.0-or-later
"""Add prewarming and stage-only measurement to a copy of the native-via experiment."""
from pathlib import Path
import sys

root=Path(sys.argv[1])
p=root/"src/via_gpu.hpp"
with p.open("a") as f:
    f.write('''
#include <future>
#include <memory>
namespace via_probe {
// Called early only in the overlap arm. Normal first use runs deferred on the calling thread.
inline auto& device(const char* path, bool early) {
    static auto job = std::async(early ? std::launch::async : std::launch::deferred,
        [file=std::string(path)] { return std::make_shared<Kernel>(file.c_str()); }).share();
    return job;
}
}
''')
p=root/"src/router.cpp"
s=p.read_text()
s=s.replace("    plan_nets();",'''    const auto gpu_stage_start = std::chrono::steady_clock::now();
    if (const char* shader = std::getenv("HR_VIA_SHADER"); shader && std::getenv("HR_VIA_EARLY"))
        via_probe::device(shader,true);
    plan_nets();''',1)
s=s.replace("    build_via_classes();",'''    build_via_classes();
    if (std::getenv("HR_VIA_STAGE_ONLY")) {
        const double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-gpu_stage_start).count();
        std::cerr << "prepare to via end " << ms << " ms\\n";
        std::exit(0);
    }''',1)
p.write_text('#include "via_gpu.hpp"\n'+s)
p=root/"src/router_grid.cpp"
s=p.read_text()
a=s.index("        using Clock = ")
b=s.index("        p.via_class = ",a)
loop_start=s.index("        for (int y = vc.r;",a)
loop_end=s.index("        }\n        if (verify",loop_start)
original=s[loop_start:loop_end]
s=s[:a]+'''        using Clock=std::chrono::steady_clock;
        const char* shader=std::getenv("HR_VIA_SHADER");
        auto cpu_scan = [&] {
'''+original+'''        };
        auto gpu_scan = [&] {
            via_probe::device(shader,false).get()->run(nx_,ny_,vc.r,vc.lin,free2d.data(),no_via_.data(),
                                                       reinterpret_cast<uint8_t*>(vc.sites.data()));
            for (auto [c,owner] : vc.mask_owners)
                if (vc.sites[c]==ViaClass::Site::Free) vc.sites[c]=ViaClass::Site::CheckStatic;
        };
        if (std::getenv("HR_VIA_STAGE_PAIRS")) {
            if (!shader) throw std::runtime_error("paired check requires shader");
            const auto initial=vc.sites;
            std::vector<ViaClass::Site> expected;
            for (int round=0;round<6;++round) {
                for (int arm=0;arm<2;++arm) {
                    const bool gpu=(round+arm)%2!=0;
                    vc.sites=initial;
                    auto t=Clock::now();
                    if(gpu) gpu_scan(); else cpu_scan();
                    const double ms=std::chrono::duration<double,std::milli>(Clock::now()-t).count();
                    if(round==0 && arm==0) expected=vc.sites;
                    if(vc.sites!=expected) throw std::runtime_error("GPU/CPU via classification mismatch");
                    std::cerr << "class-pair " << via_classes_.size() << " " << layer_cells << " " << vc.lin.size()
                              << " " << round << " " << (gpu ? "gpu" : "cpu") << " " << ms << "\\n";
                }
            }
        } else {
            auto t=Clock::now();
            if(shader) gpu_scan(); else cpu_scan();
            const double ms=std::chrono::duration<double,std::milli>(Clock::now()-t).count();
            std::cerr << "class-scan " << via_classes_.size() << " " << layer_cells << " " << vc.lin.size()
                      << " " << ms << "\\n";
        }
'''+s[b:]
p.write_text(s)
