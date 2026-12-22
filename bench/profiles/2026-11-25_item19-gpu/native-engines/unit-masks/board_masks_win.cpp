// SPDX-License-Identifier: AGPL-3.0-or-later
#define NOMINMAX
#include <windows.h>
#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

namespace kr::grid_router {
std::vector<uint16_t> hip_track_blocks(const uint32_t* cells, int nx, int ny, int layers) {
    wchar_t image[32768]{};
    const auto len = GetModuleFileNameW(nullptr, image, 32768);
    if (!len || len >= 32768) throw std::runtime_error("missing experimental executable path");
    const auto path = std::filesystem::path(image).parent_path() / L"board-masks.dll";
    struct Module {
        HMODULE value;
        ~Module() { if (value) FreeLibrary(value); }
    } module{LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS)};
    if (!module.value) throw std::runtime_error("could not load private HIP board mask module");
    using Build = int (*)(const uint32_t*, uint16_t*, unsigned, unsigned, unsigned);
    const auto build = reinterpret_cast<Build>(GetProcAddress(module.value, "hr_board_masks"));
    if (!build) throw std::runtime_error("HIP board mask entry point missing");
    std::vector<uint16_t> result(size_t((nx+3u)/4) * ((ny+3u)/4) * layers);
    const int rc = build(cells, result.data(), nx, ny, layers);
    if (rc) throw std::runtime_error("HIP board mask dispatch failed with status " + std::to_string(rc));
    return result;
}
}
