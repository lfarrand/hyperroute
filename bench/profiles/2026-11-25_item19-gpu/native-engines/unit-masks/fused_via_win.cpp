// SPDX-License-Identifier: AGPL-3.0-or-later
#define NOMINMAX
#include <windows.h>
#include "owner_field.hpp"
#include <filesystem>
#include <stdexcept>
#include <string>

namespace kr::via_owners {
std::vector<int32_t> build_fused(const std::vector<int32_t>& layers, const std::vector<int32_t>& centres,
                                 const std::vector<Offset>& disk, int nx, int ny, std::vector<uint32_t>& words) {
    static_assert(sizeof(Offset) == 2*sizeof(int32_t));
    if (nx <= 0 || ny <= 0 || size_t(nx)*ny != centres.size() || layers.size() != centres.size() ||
        centres.size() > UINT32_MAX || disk.size() > UINT32_MAX)
        throw std::length_error("invalid fused via field dimensions");
    struct Module {
        HMODULE handle{};
        Module() {
            wchar_t image[32768]{};
            const auto len = GetModuleFileNameW(nullptr, image, 32768);
            if (!len || len >= 32768) throw std::runtime_error("missing experimental executable path");
            const auto path = std::filesystem::path(image).parent_path() / L"via-fused.dll";
            handle = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
            if (!handle) throw std::runtime_error("could not load via-fused.dll");
        }
        ~Module() { FreeLibrary(handle); }
    };
    static const Module module;
    using Build = int (*)(const int32_t*, const int32_t*, const void*, int32_t*, uint32_t*, uint32_t, uint32_t, uint32_t);
    static const auto build = reinterpret_cast<Build>(GetProcAddress(module.handle, "hr_fused_via"));
    if (!build) throw std::runtime_error("missing fused HIP entry point");
    std::vector<int32_t> owners(centres.size());
    words.resize(size_t((uint32_t(nx)+3)/4) * ((uint32_t(ny)+3)/4));
    const int status = build(layers.data(), centres.data(), disk.data(), owners.data(), words.data(), nx, ny,
                             static_cast<unsigned>(disk.size()));
    if (status) throw std::runtime_error("HIP via owner/word dispatch failed: "+std::to_string(status));
    return owners;
}
}
