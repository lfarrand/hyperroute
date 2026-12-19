// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "doctor.hpp"

#include <cstdlib>
#include <filesystem>
#include <memory>
#include <new>
#include <ostream>
#include <string>
#include <vector>

#include "exact_copper_simd.hpp"
#include "kr/cli.hpp"
#include "page_alloc.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace kr::detail {
namespace {

bool ordinary_pages() {
    // Use the same allocator as the CPU router. Do not enable large-page privileges.
    try {
        PagePool pool;
        constexpr std::size_t bytes = 4096;
        void* block = pool.allocate("doctor", bytes);
        pool.deallocate(block, bytes);
        return true;
    } catch (const std::bad_alloc&) {
        return false;
    }
}

LargePages large_pages() {
#ifdef _WIN32
    if (!PagePool::system_page_bytes()) return LargePages::Unknown;
    // A disabled privilege is sufficient. The allocator can enable it for a real route.
    LUID lock{};
    if (!LookupPrivilegeValueW(nullptr, L"SeLockMemoryPrivilege", &lock)) return LargePages::Unknown;
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return LargePages::Unknown;
    const std::unique_ptr<void, decltype(&CloseHandle)> handle(token, &CloseHandle);
    DWORD size = 0;
    GetTokenInformation(token, TokenPrivileges, nullptr, 0, &size);
    std::vector<unsigned char> buffer(size);
    const BOOL read = GetTokenInformation(token, TokenPrivileges, buffer.data(), size, &size);
    if (!read || buffer.empty()) return LargePages::Unknown;
    const auto* privileges = reinterpret_cast<const TOKEN_PRIVILEGES*>(buffer.data());
    for (DWORD i = 0; i < privileges->PrivilegeCount; ++i) {
        const auto id = privileges->Privileges[i].Luid;
        if (id.LowPart == lock.LowPart && id.HighPart == lock.HighPart) return LargePages::Supported;
    }
    return LargePages::NoPrivilege;
#elif defined(__linux__)
    PagePool pool;
    pool.configure(true);  // Linux reads the THP settings in sysfs.
    const auto status = pool.stats().status;
    if (status == "thp never") return LargePages::Disabled;
    return status == "ok" ? LargePages::Supported : LargePages::Unknown;
#else
    return LargePages::Unknown;
#endif
}

// Use only the standard install directories. PATH and the working directory can point
// to network shares. Do not follow a link or a Windows junction to another location.
bool local_cli(const std::filesystem::path& file) {
    namespace fs = std::filesystem;
    auto current = file.root_path();
    for (const auto& part : file.relative_path()) {
        current /= part;
#ifdef _WIN32
        const DWORD attrs = GetFileAttributesW(current.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
#else
        std::error_code ec;
        const auto status = fs::symlink_status(current, ec);
        if (ec || fs::is_symlink(status)) return false;
#endif
    }
    std::error_code ec;
    if (!fs::is_regular_file(file, ec)) return false;
#ifdef _WIN32
    return true;
#else
    return access(file.c_str(), X_OK) == 0;
#endif
}

bool has_kicad_cli() {
#ifdef _WIN32
    return GetDriveTypeW(L"C:\\") == DRIVE_FIXED &&
           (local_cli("C:/Program Files/KiCad/10.0/bin/kicad-cli.exe") ||
            local_cli("C:/Program Files/KiCad/bin/kicad-cli.exe"));
#elif defined(__APPLE__)
    return local_cli("/Applications/KiCad/KiCad.app/Contents/MacOS/kicad-cli");
#else
    return local_cli("/usr/bin/kicad-cli") || local_cli("/usr/local/bin/kicad-cli");
#endif
}

bool is_set(const char* name) {
#ifdef _WIN32
    return GetEnvironmentVariableA(name, nullptr, 0) > 1;
#else
    const char* value = std::getenv(name);
    return value && *value;
#endif
}

}  // namespace

DoctorChecks check_host() {
    return {ordinary_pages(), large_pages(), has_kicad_cli(),
            is_set("KICAD_API_SOCKET"), is_set("KICAD_API_TOKEN")};
}

int report_doctor(const DoctorChecks& checks, std::ostream& out) {
    using namespace grid_router::exact_simd;
    out << (checks.ordinary_pages ? "ok ordinary-pages The CPU router allocated 4096 bytes.\n"
                                  : "fail ordinary-pages The CPU router could not allocate 4096 bytes.\n");
    switch (checks.large_pages) {
        case LargePages::Supported:
            out << "ok large-pages The system supports large pages. Allocation was not tested.\n";
            break;
        case LargePages::NoPrivilege:
            out << "info large-pages The process lacks the Lock pages in memory right.\n";
            break;
        case LargePages::Disabled:
            out << "info large-pages The Linux kernel disabled transparent huge pages.\n";
            break;
        case LargePages::Unknown:
            out << "info large-pages The system did not confirm support for large pages.\n";
            break;
    }
    const auto level = exact_copper_ops().level;
    out << (level == SimdLevel::Scalar ? "info" : "ok") << " simd The copper check uses "
        << simd_level_name(level) << ".\n";
#ifdef KR_PERSISTENT_RT
    out << "info gpu This build includes the Vulkan ray index. The device was not tested.\n";
#else
    out << "info gpu This CPU router has no GPU backend.\n";
#endif
    out << (checks.kicad_cli ? "info kicad-cli Found the standard executable. The version was not tested.\n"
                            : "info kicad-cli No executable found in the standard local directories.\n");
    if (!checks.ipc_socket)
        out << "info kicad-ipc KICAD_API_SOCKET is missing or empty.\n";
    else if (!checks.ipc_token)
        out << "info kicad-ipc The socket is set. KICAD_API_TOKEN is missing or empty.\n";
    else
        out << "info kicad-ipc The socket and token are set. The server was not contacted.\n";
    out.flush();
    return checks.ordinary_pages && out ? kExitOk : kExitError;
}

}  // namespace kr::detail
