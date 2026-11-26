// SPDX-License-Identifier: AGPL-3.0-or-later
#include "owner_field.hpp"

#include <cstdlib>
#include <cstring>
#ifdef HR_OWNER_HIP
#include <stdexcept>
#include <string>
extern "C" int hr_build_hip_owners(const int32_t*, const int32_t*, const void*, int32_t*,
                                   uint32_t, uint32_t, uint32_t);
#endif

namespace kr::via_owners {
std::vector<int32_t> build(const std::vector<int32_t>& layers, const std::vector<int32_t>& centres,
                           const std::vector<Offset>& disk, int nx, int ny) {
#ifdef HR_OWNER_METAL
    const char* engine = std::getenv("HR_GPU_ENGINE");
    if (!engine || std::strcmp(engine, "cpu") != 0)
        return build_metal(layers, centres, disk, nx, ny);
#endif
    auto field = centres;
#ifdef HR_OWNER_HIP
    const char* engine = std::getenv("HR_GPU_ENGINE");
    if (engine && std::strcmp(engine, "hip") == 0 && !disk.empty()) {
        static_assert(sizeof(Offset) == 8);
        if (field.size() > UINT32_MAX || disk.size() > UINT32_MAX)
            throw std::length_error("HIP owner field exceeds 32-bit indexing");
        const int rc = hr_build_hip_owners(layers.data(), centres.data(), disk.data(), field.data(),
                                          nx, ny, static_cast<uint32_t>(disk.size()));
        if (rc) throw std::runtime_error("HIP via owner field failed, status " + std::to_string(rc));
        return field;
    }
#endif
    for (int y = 0; y < ny; ++y)
        for (int x = 0; x < nx; ++x) {
            const auto c = std::size_t(y) * nx + x;
            field[c] = scalar_site(layers, centres[c], disk, x, y, nx, ny);
        }
    return field;
}
}
