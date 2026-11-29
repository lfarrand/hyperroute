# SPDX-License-Identifier: AGPL-3.0-or-later
"""Add the experimental immutable via owner field to an isolated source copy."""
from pathlib import Path
import shutil
import sys


def change(path, old, new):
    text = path.read_text()
    if text.count(old) != 1:
        raise ValueError(f"unexpected source in {path}: {old}")
    path.write_text(text.replace(old, new))


def main(tree):
    src = tree / "src"
    for name in ("owner_field.hpp", "owner_field.cpp", "owner_field.mm", "owner_field.hip"):
        shutil.copyfile(Path(__file__).with_name(name), src / name)
    change(src / "router_internal.hpp", "    std::vector<Offset> disk;\n    std::vector<int> lin;",
           "#ifdef HR_OWNER_FIELD\n    std::vector<int32_t> owner_field;\n#endif\n    std::vector<Offset> disk;\n    std::vector<int> lin;")
    grid = src / "router_grid.cpp"
    change(grid, '#include "router_internal.hpp"', '#include "router_internal.hpp"\n#include "owner_field.hpp"\n#include <cstdio>')
    marker = "    std::vector<const StaticItem*> masks;"
    change(grid, marker, """#ifdef HR_OWNER_FIELD
    std::vector<int32_t> layer_owner;
#endif
""" + marker)
    marker = "        p.via_class = static_cast<int>(via_classes_.size());"
    change(grid, marker, """#ifdef HR_OWNER_FIELD
        // All layers must admit the same net. A free cell admits any net.
        if (layer_owner.empty()) {
            layer_owner.assign(layer_cells, via_owners::any);
            for (int l = 0; l < nl_; ++l)
                for (std::size_t c = 0; c < layer_cells; ++c) {
                    const auto owner = cell_owner(static_cell_[l * layer_cells + c]);
                    if (owner != kCellFree)
                        layer_owner[c] = via_owners::intersect(layer_owner[c], static_cast<int32_t>(owner));
                }
        }
        std::vector<int32_t> centres(layer_cells, via_owners::any);
        for (auto [cell, owner] : vc.mask_owners) centres[cell] = owner;
        for (std::size_t c = 0; c < layer_cells; ++c)
            if (no_via_[c] || vc.sites[c] == ViaClass::Site::MaskBlocked) centres[c] = via_owners::none;
        std::vector<via_owners::Offset> offsets;
        for (auto [dx, dy] : vc.disk) offsets.push_back({dx, dy});
        vc.owner_field = via_owners::build(layer_owner, centres, offsets, nx_, ny_);
#ifdef HR_OWNER_AUDIT
        for (int y = 0; y < ny_; ++y)
            for (int x = 0; x < nx_; ++x) {
                const auto c = std::size_t(y) * nx_ + x;
                if (vc.owner_field[c] != via_owners::scalar_site(layer_owner, centres[c], offsets, x, y, nx_, ny_))
                    throw std::runtime_error("incorrect via owner field");
            }
        std::fprintf(stderr, "via owner field checked %zu sites\\n", layer_cells);
#endif
#endif
""" + marker)
    search = src / "router_search.cpp"
    marker = "    // Free sites clear the whole disk on every layer and have no mask restriction."
    change(search, marker, """#ifdef HR_OWNER_FIELD
    const int32_t owner = vc.owner_field[c];
    const bool allowed = owner == kFree || owner == net;
#endif
#if !defined(HR_OWNER_FIELD) || defined(HR_OWNER_AUDIT)
""" + marker)
    marker = "    int occ = 0;\n    // Occupancy only matters"
    change(search, marker, """#ifdef HR_OWNER_AUDIT
    if (ok != allowed) throw std::runtime_error("via owner differs from original static scan");
#endif
#else
    const bool ok = allowed;
#endif
    int occ = 0;
    // Occupancy only matters""")
    native = tree / "experiments/native_gpu"
    with (native / "stream_kernels.hip").open("a") as stream:
        stream.write('\n#ifdef _WIN32\n#include "../../src/owner_field.hip"\n#endif\n')
    change(native / "CMakeLists.txt", "DEPENDS stream_kernels.hip stream_kernels.cu",
           "DEPENDS ${CMAKE_SOURCE_DIR}/src/owner_field.hip stream_kernels.hip stream_kernels.cu")
    change(native / "engine.cpp", "std::unique_ptr<Engine> Engine::open", r'''#ifdef _WIN32
// Bind the optional owner operation from the same sibling module as the pricing operation.
// Loading at the first field keeps the native runtime off the CPU-only path.
extern "C" int hr_build_hip_owners(const int32_t* layers, const int32_t* centres, const void* disk,
                                   int32_t* output, uint32_t nx, uint32_t ny, uint32_t offsets) {
    struct OwnerModule {
        HMODULE handle = LoadLibraryExW((executable_dir() / "hr_gpu_hip.dll").c_str(), nullptr,
                                        LOAD_WITH_ALTERED_SEARCH_PATH);
        ~OwnerModule() { unload(handle); }
    };
    static const OwnerModule module;
    using Build = decltype(&hr_build_hip_owners);
    static const auto build = module.handle
        ? reinterpret_cast<Build>(GetProcAddress(module.handle, "hr_build_hip_owners")) : nullptr;
    if (!build) throw std::runtime_error("HIP module has no via owner operation");
    return build(layers, centres, disk, output, nx, ny, offsets);
}
#endif

std::unique_ptr<Engine> Engine::open''')
    with (tree / "CMakeLists.txt").open("a") as f:
        f.write("""
option(HR_OWNER_FIELD "Prepare via owner fields in this isolated build" ON)
if(HR_OWNER_FIELD)
  target_compile_definitions(kr_core PUBLIC HR_OWNER_FIELD)
endif()
option(HR_OWNER_METAL "Prepare exact static via owners in parallel on Metal" OFF)
option(HR_OWNER_HIP "Enable ROCm via owner fields on StudyPC" OFF)
option(HR_OWNER_AUDIT "Compare every prepared owner and every live via decision" OFF)
target_sources(kr_core PRIVATE src/owner_field.cpp)
if(HR_OWNER_METAL)
  set_property(SOURCE src/owner_field.cpp APPEND PROPERTY COMPILE_DEFINITIONS HR_OWNER_METAL)
  enable_language(OBJCXX)
  target_sources(kr_core PRIVATE src/owner_field.mm)
  set_property(TARGET kr_core PROPERTY OBJCXX_STANDARD 17)
  set_source_files_properties(src/owner_field.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
  target_link_libraries(kr_core PRIVATE "-framework Metal" "-framework Foundation")
elseif(HR_OWNER_HIP)
  set_property(SOURCE src/owner_field.cpp APPEND PROPERTY COMPILE_DEFINITIONS HR_OWNER_HIP)
endif()
if(HR_OWNER_AUDIT AND HR_OWNER_FIELD)
  target_compile_definitions(kr_core PRIVATE HR_OWNER_AUDIT)
endif()
""")


if __name__ == "__main__":
    main(Path(sys.argv[1]))
