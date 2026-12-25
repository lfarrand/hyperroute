// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "doctor.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <memory>
#include <new>
#include <ostream>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "exact_copper_simd.hpp"
#include "kr/cli.hpp"
#include "kr/version.hpp"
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
    // PagePool::stats would replace the last route's thread-local allocation report.
    if (!PagePool::system_page_bytes()) return LargePages::Unknown;
    std::ifstream policy("/sys/kernel/mm/transparent_hugepage/enabled");
    std::string mode;
    while (policy >> mode) {
        if (mode == "[never]") return LargePages::Disabled;
        if (mode == "[always]" || mode == "[madvise]") return LargePages::Supported;
    }
    return LargePages::Unknown;
#else
    return LargePages::Unknown;
#endif
}

// Use only the standard install directories. PATH and the working directory can point
// to network shares. Do not follow a link or a Windows junction to another location.
bool local_file(const std::filesystem::path& file, bool executable = false) {
    namespace fs = std::filesystem;
#ifdef _WIN32
    if (GetDriveTypeW(file.root_path().make_preferred().c_str()) != DRIVE_FIXED) return false;
#endif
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
    (void)executable;
    return true;
#else
    return access(file.c_str(), executable ? X_OK : R_OK) == 0;
#endif
}

// Match use_no_swig() in tools/kicad_roundtrip.py without starting Python.
Harness harness_mode() {
    const char* raw = std::getenv("KR_NO_SWIG");
    if (!raw) return Harness::Auto;
    std::string_view value(raw);
    constexpr auto space = " \t\n\r\v\f";
    const auto start = value.find_first_not_of(space);
    if (start == std::string_view::npos) return Harness::Auto;
    value = value.substr(start, value.find_last_not_of(space) - start + 1);
    if (value.size() > 5) return Harness::Auto;
    std::string mode(value);
    for (char& c : mode) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    if (mode == "1" || mode == "true" || mode == "yes" || mode == "on") return Harness::SwigFree;
    if (mode == "0" || mode == "false" || mode == "no" || mode == "off") return Harness::Swig;
    return Harness::Auto;
}

void check_kicad(DoctorChecks& checks) {
    checks.harness = harness_mode();
#ifdef _WIN32
    checks.kicad_cli = local_file("C:/Program Files/KiCad/10.0/bin/kicad-cli.exe", true) ||
                       local_file("C:/Program Files/KiCad/bin/kicad-cli.exe", true);
    const std::filesystem::path modules = "C:/Program Files/KiCad/10.0/bin/Lib/site-packages";
#elif defined(__APPLE__)
    checks.kicad_cli = local_file("/Applications/KiCad/KiCad.app/Contents/MacOS/kicad-cli", true);
    // The bundled Python framework uses a Current symlink. Do not follow it.
    const std::filesystem::path modules;
#else
    checks.kicad_cli = local_file("/usr/bin/kicad-cli", true) || local_file("/usr/local/bin/kicad-cli", true);
    const std::filesystem::path modules = "/usr/lib/python3/dist-packages";
#endif
    if (!modules.empty()) {
        checks.pcbnew = local_file(modules / "pcbnew.py");
        checks.kipy = local_file(modules / "kipy/__init__.py");
    }
}

// As in ab_bench.py, L3 sharing groups are a clue to CCD layout, not a die count.
void check_cpu(DoctorChecks& checks) {
    checks.threads = std::thread::hardware_concurrency();
#ifdef _WIN32
    DWORD bytes = 0;
    GetLogicalProcessorInformationEx(RelationAll, nullptr, &bytes);
    if (!bytes) return;
    std::vector<unsigned char> data(bytes);
    using Entry = SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX;
    if (!GetLogicalProcessorInformationEx(RelationAll, reinterpret_cast<Entry*>(data.data()), &bytes)) return;
    for (DWORD pos = 0; pos < bytes;) {
        const auto* entry = reinterpret_cast<const Entry*>(data.data() + pos);
        if (!entry->Size || entry->Size > bytes - pos) return;
        if (entry->Relationship == RelationNumaNode) ++checks.numa_nodes;
        if (entry->Relationship == RelationCache && entry->Cache.Level == 3) ++checks.l3_groups;
        pos += entry->Size;
    }
#elif defined(__linux__)
    namespace fs = std::filesystem;
    std::error_code ec;
    std::set<std::string> groups;
    const fs::path system = "/sys/devices/system";
    for (fs::directory_iterator it(system / "node", ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().filename().string().starts_with("node")) ++checks.numa_nodes;
    }
    for (fs::directory_iterator it(system / "cpu", ec), end; !ec && it != end; it.increment(ec)) {
        const auto name = it->path().filename().string();
        if (!name.starts_with("cpu") || name.size() < 4 || name[3] < '0' || name[3] > '9') continue;
        std::error_code cache_error;
        for (fs::directory_iterator cache(it->path() / "cache", cache_error); !cache_error && cache != end;
             cache.increment(cache_error)) {
            if (!cache->path().filename().string().starts_with("index")) continue;
            int level = 0;
            std::ifstream(cache->path() / "level") >> level;
            std::string cpus;
            if (level == 3 && (std::ifstream(cache->path() / "shared_cpu_list") >> cpus)) groups.insert(cpus);
        }
    }
    checks.l3_groups = static_cast<unsigned>(groups.size());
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
    DoctorChecks checks{ordinary_pages(), large_pages(), false,
                        is_set("KICAD_API_SOCKET"), is_set("KICAD_API_TOKEN")};
    check_cpu(checks);
    check_kicad(checks);
    return checks;
}

int report_doctor(const DoctorChecks& checks, std::ostream& out, bool json) {
    using namespace grid_router::exact_simd;
    // Only fixed text and decimal counts enter the report. Never copy paths or environment values.
    bool first = true;
    if (json) out << "{\"schema_version\":1,\"checks\":[";
    const auto emit = [&](const char* status, const char* name, const std::string& reason) {
        if (json) {
            if (!first) out << ',';
            first = false;
            out << "{\"status\":" << std::quoted(status) << ",\"capability\":" << std::quoted(name)
                << ",\"reason\":" << std::quoted(reason) << '}';
        } else {
            out << status << ' ' << name << ' ' << reason << '\n';
        }
    };
    if (checks.ordinary_pages)
        emit("ok", "ordinary-pages", "The CPU router allocated 4096 bytes.");
    else
        emit("fail", "ordinary-pages", "The CPU router could not allocate 4096 bytes.");
    switch (checks.large_pages) {
        case LargePages::Supported:
            emit("ok", "large-pages", "The system permits large pages. Allocation is unverified.");
            break;
        case LargePages::NoPrivilege:
            emit("info", "large-pages", "The process lacks the Lock pages in memory right.");
            break;
        case LargePages::Disabled:
            emit("info", "large-pages", "The Linux kernel disabled transparent huge pages.");
            break;
        case LargePages::Unknown:
            emit("info", "large-pages", "The system did not confirm support for large pages.");
            break;
    }
#if defined(__clang__)
    const auto compiler = "Clang " + std::to_string(__clang_major__) + "." + std::to_string(__clang_minor__);
#elif defined(_MSC_VER)
    const auto compiler = "MSVC " + std::to_string(_MSC_VER);
#elif defined(__GNUC__)
    const auto compiler = "GCC " + std::to_string(__GNUC__) + "." + std::to_string(__GNUC_MINOR__);
#else
    const std::string compiler = "unknown compiler";
#endif
#ifdef NDEBUG
    const char* mode = "assertions off";
#else
    const char* mode = "assertions on";
#endif
    emit("info", "build", "HyperRoute " KR_VERSION " (" KR_BUILD_COMMIT "), " + compiler + ", " + mode + ".");
    const auto count = [](unsigned n) { return n ? std::to_string(n) : "unknown"; };
    emit("info", "cpu", "Hardware threads " + count(checks.threads) + ", NUMA nodes " + count(checks.numa_nodes) +
                        ", L3 groups " + count(checks.l3_groups) + " (CCD estimate only).");
    const auto level = exact_copper_ops().level;
    emit(level == SimdLevel::Scalar ? "info" : "ok", "simd",
         std::string("The copper check uses ") + simd_level_name(level) + ".");
#if defined(KR_NATIVE_GPU) && defined(KR_PERSISTENT_RT)
    emit("info", "gpu", "This build includes native GPU and Vulkan support. The runtimes are unverified.");
#elif defined(KR_NATIVE_GPU)
    emit("info", "gpu", "This build includes native GPU support. The runtime is unverified.");
#elif defined(KR_PERSISTENT_RT)
    emit("info", "gpu", "This build includes the Vulkan ray index. The runtime is unverified.");
#else
    emit("info", "gpu", "This CPU build uses no GPU runtime.");
#endif
    emit("info", "kicad-cli", checks.kicad_cli
        ? "Found the standard executable. Verify version 10.0.9 with kicad-cli version."
        : "No executable found in the standard local directories. The reference version is 10.0.9.");
    emit("info", "harness", checks.harness == Harness::SwigFree ? "KR_NO_SWIG selects the SWIG-free harness."
                          : checks.harness == Harness::Swig ? "KR_NO_SWIG selects the SWIG harness."
                          : "Automatic selection uses SWIG if Python can import pcbnew.");
    emit("info", "swig", checks.pcbnew ? "Found pcbnew.py. Python import is unverified."
                                      : "No pcbnew.py confirmed in a standard local directory.");
    emit("info", "swig-free", checks.kicad_cli
        ? "Found the CLI for the Python harness. Use KR_NO_SWIG=1 to select it."
        : "The Python harness needs kicad-cli for DRC.");
    emit("info", "kipy", checks.kipy ? "Found the kipy package. Python import is unverified."
                                    : "No kipy package confirmed in a standard local directory.");
    if (!checks.ipc_socket)
        emit("info", "kicad-ipc", "KICAD_API_SOCKET is missing or empty.");
    else if (!checks.ipc_token)
        emit("info", "kicad-ipc", "The socket is set. KICAD_API_TOKEN is missing or empty.");
    else
        emit("info", "kicad-ipc", "The socket and token are set. The server was not contacted.");
    if (json) out << "]}\n";
    out.flush();
    return checks.ordinary_pages && out ? kExitOk : kExitError;
}

}  // namespace kr::detail
