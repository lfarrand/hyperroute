// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/hw_auto_calibrator.hpp"
#include "kr/input_sha256.hpp"
#include "rule_json.hpp"
#if __has_include("kr/version.hpp")
#include "kr/version.hpp"
#endif

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <fstream>
#include <future>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <thread>
#include <utility>

#if defined(__linux__) || defined(__APPLE__)
#include <dlfcn.h>
#include <sys/utsname.h>
#if __has_include(<vulkan/vulkan_core.h>)
#include <vulkan/vulkan_core.h>
#endif
#endif
#ifdef __APPLE__
#include <sys/sysctl.h>
#ifdef __OBJC__
#import <Metal/Metal.h>
#endif
#endif
#ifdef __HIPCC__
#include <hip/hip_runtime.h>
#endif

namespace kr::hw {
namespace {
namespace fs = std::filesystem;
using namespace std::chrono_literals;
using Steady = std::chrono::steady_clock;
constexpr std::uint64_t budget_ns = 10'000'000'000ULL;
constexpr std::array tier_names{"Small", "Medium", "Large"};
constexpr std::size_t max_profile = 1024 * 1024;
static_assert(std::numeric_limits<double>::is_iec559 && sizeof(double) == 8);

std::size_t index(ResultClass kind) {
    return static_cast<unsigned>(kind) - static_cast<unsigned>(ResultClass::Exact);
}
std::size_t index(Tier tier) {
    return static_cast<std::size_t>(tier);
}
int width(Tier tier) {
    return std::array{8, 16, 32}.at(index(tier));
}

std::string read_file(const fs::path& path, std::size_t limit) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    const auto len = in.tellg();
    if (len <= 0 || static_cast<std::uint64_t>(len) > limit) return {};
    std::string bytes(static_cast<std::size_t>(len), '\0');
    in.seekg(0);
    if (!in.read(bytes.data(), len)) return {};
    return bytes;
}

std::string line(const fs::path& path) {
    std::ifstream in(path);
    std::string result;
    std::getline(in, result);
    return result;
}

#if defined(__linux__) || defined(__APPLE__)
template <class T> T symbol(void* lib, const char* name) {
    return reinterpret_cast<T>(dlsym(lib, name));
}

#ifdef VK_VERSION_1_2
void vulkan(std::vector<Device>& devices) {
    static void* lib = dlopen("libvulkan.so.1", RTLD_LOCAL | RTLD_NOW);
    if (!lib) return;
    const auto create = symbol<PFN_vkCreateInstance>(lib, "vkCreateInstance");
    const auto destroy = symbol<PFN_vkDestroyInstance>(lib, "vkDestroyInstance");
    const auto list = symbol<PFN_vkEnumeratePhysicalDevices>(lib, "vkEnumeratePhysicalDevices");
    const auto query = symbol<PFN_vkGetPhysicalDeviceProperties2>(lib, "vkGetPhysicalDeviceProperties2");
    if (!create || !destroy || !list || !query) return;
    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.apiVersion = VK_API_VERSION_1_2;
    VkInstanceCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    info.pApplicationInfo = &app;
    VkInstance instance{};
    if (create(&info, nullptr, &instance) != VK_SUCCESS) return;
    std::uint32_t count = 0;
    list(instance, &count, nullptr);
    std::vector<VkPhysicalDevice> physical(count);
    if (count && list(instance, &count, physical.data()) == VK_SUCCESS) {
        for (std::uint32_t i = 0; i < count; ++i) {
            VkPhysicalDeviceDriverProperties driver{};
            driver.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES;
            VkPhysicalDeviceIDProperties id{};
            id.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES;
            id.pNext = &driver;
            VkPhysicalDeviceProperties2 p{};
            p.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
            p.pNext = &id;
            query(physical[i], &p);
            if (p.properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) continue;
            const std::string_view uuid(reinterpret_cast<const char*>(id.deviceUUID), VK_UUID_SIZE);
            devices.push_back({"Vulkan", p.properties.deviceName,
                               std::to_string(p.properties.driverVersion) + "/" + driver.driverInfo,
                               input_sha256(uuid)});
        }
    }
    destroy(instance, nullptr);
}
#endif

// Use the runtime's device ordinal for dispatch and PCI address for identity.
// No SDK, shell command, window system or display server is needed.
void compute_devices(std::vector<Device>& devices, bool hip) {
    static void* amd = dlopen("libamdhip64.so", RTLD_NOW | RTLD_LOCAL);
    static void* cuda = dlopen("libcuda.so.1", RTLD_NOW | RTLD_LOCAL);
    static void* versioned = amd ? amd : dlopen("libamdhip64.so.7", RTLD_NOW | RTLD_LOCAL);
    void* lib = hip ? versioned : cuda;
    if (!lib) return;
    auto init = symbol<int (*)(unsigned)>(lib, hip ? "hipInit" : "cuInit");
    auto count = symbol<int (*)(int*)>(lib, hip ? "hipGetDeviceCount" : "cuDeviceGetCount");
    auto version = symbol<int (*)(int*)>(lib, hip ? "hipDriverGetVersion" : "cuDriverGetVersion");
    using Query = int (*)(char*, int, int);
    auto name = symbol<Query>(lib, hip ? "hipDeviceGetName" : "cuDeviceGetName");
    auto bus = symbol<Query>(lib, hip ? "hipDeviceGetPCIBusId" : "cuDeviceGetPCIBusId");
    int n = 0, v = 0;
    if (!init || !count || !version || !name || !bus || init(0) || count(&n) || version(&v)) return;
    std::string driver = std::to_string(v);
    if (hip) {
        auto runtime = symbol<int (*)(int*)>(lib, "hipRuntimeGetVersion");
        if (runtime && !runtime(&v)) driver += "/" + std::to_string(v);
    } else
        driver += "/" + line("/proc/driver/nvidia/version");
    for (int i = 0; i < n; ++i) {
        char label[256]{}, pci[64]{};
        if (!name(label, sizeof(label), i) && !bus(pci, sizeof(pci), i))
            devices.push_back({hip ? "HIP" : "CUDA", label, driver, pci});
    }
}
#endif
} // namespace

HostFingerprint probe_host(std::string_view build, std::vector<Device> additional) {
    HostFingerprint host;
    host.devices = std::move(additional);
    std::string identity(build);
#ifdef KR_VERSION
    identity += std::string(KR_VERSION) + "/" + KR_BUILD_COMMIT;
#endif
#if defined(__linux__) || defined(__APPLE__)
    utsname os{};
    uname(&os);
    host.os = std::string(os.sysname) + "/" + os.release;
    host.arch = os.machine;
#ifdef VK_VERSION_1_2
    vulkan(host.devices);
#endif
    compute_devices(host.devices, true);
    compute_devices(host.devices, false);
#endif
#ifdef __linux__
    if (build.empty()) identity += input_sha256(read_file("/proc/self/exe", 512ULL << 20));
    std::ifstream cpu("/proc/cpuinfo");
    for (std::string s; std::getline(cpu, s);) {
        const auto pos = s.find(": ");
        if (pos == s.npos) continue;
        if (s.starts_with("model name") || s.starts_with("Hardware")) host.cpu = s.substr(pos + 2);
        if (s.starts_with("flags") || s.starts_with("Features")) host.simd = s.substr(pos + 2);
        if (!host.cpu.empty() && !host.simd.empty()) break;
    }
    std::error_code ec;
    for (const auto& item : fs::directory_iterator("/sys/class/accel", ec)) {
        const auto path = item.path() / "device";
        const auto driver = fs::read_symlink(path / "driver", ec).filename().string();
        host.devices.push_back({"NPU", driver + "/" + line(path / "vendor") + "/" + line(path / "device"),
                                host.os + "/" + line(path / "fw_version"), fs::canonical(path, ec).string()});
    }
#endif
#ifdef __APPLE__
    auto sys = [](const char* key) {
        std::size_t size = 0;
        if (sysctlbyname(key, nullptr, &size, nullptr, 0) || size == 0) return std::string{};
        std::string value(size, '\0');
        if (sysctlbyname(key, value.data(), &size, nullptr, 0)) return std::string{};
        value.resize(size - 1);
        return value;
    };
    host.cpu = sys("machdep.cpu.brand_string");
    host.simd = host.arch == "arm64" ? "NEON" : sys("machdep.cpu.features");
#ifdef __OBJC__
    // Metal drivers ship with the OS. Include the full OS build number.
    @autoreleasepool {
        NSArray<id<MTLDevice>>* devices = MTLCopyAllDevices();
        for (id<MTLDevice> gpu in devices)
            host.devices.push_back(
                {"Metal", gpu.name.UTF8String, sys("kern.osversion"), std::to_string(gpu.registryID)});
#if !__has_feature(objc_arc)
        [devices release];
#endif
    }
#endif
#endif
    host.version_digest = input_sha256(identity);
    return host;
}

std::string HostFingerprint::sha256() const {
    std::string bytes;
    auto add = [&](const std::string& value) { bytes += std::to_string(value.size()) + ":" + value; };
    for (const auto* value : {&os, &arch, &cpu, &simd, &version_digest}) add(*value);
    auto ordered = devices;
    std::sort(ordered.begin(), ordered.end());
    for (const auto& d : ordered)
        for (const auto* value : {&d.api, &d.name, &d.driver, &d.id}) add(*value);
    return input_sha256(bytes);
}

// CPU oracle: rasterize three occupied sites, enumerate all intersecting
// closed boxes, minimize Manhattan cost with lower site ID winning ties,
// and evaluate a resistive divider in binary64.
Output reference(ResultClass kind, Tier tier) {
    const int n = width(tier);
    Output out;
    for (int y = 0; y < n; ++y) {
        for (int x = 0; x < n; ++x) {
            switch (kind) {
            case ResultClass::Exact: {
                int best = 2 * n * n;
                for (auto [a, b] : {std::pair{1, 2}, {n / 2, n / 2}, {n - 1, 0}})
                    best = std::min(best, (x - a) * (x - a) + (y - b) * (y - b));
                out.cells.push_back(best);
                break;
            }
            case ResultClass::Filter: {
                const int ax = 3 * x, ay = x % 5, bx = 3 * y, by = y % 5;
                out.cells.push_back(x < y && ax + 7 >= bx && bx + 7 >= ax && ay + 3 >= by && by + 3 >= ay);
                break;
            }
            case ResultClass::Advice: {
                std::pair best{3 * n, n};
                for (int site = 0; site < n; ++site)
                    best = std::min(best, std::pair{std::abs(x - site) + std::abs(y - site), site});
                out.cells.push_back(best.second);
                break;
            }
            case ResultClass::Analysis:
                out.values.push_back(3.3 * (y + 1) / (x + y + 2));
                break;
            }
        }
    }
    return out;
}

#ifdef __HIPCC__
namespace {
__global__ void miniature(char kind, int n, int* cells, double* values) {
    const int i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= n * n) return;
    const int x = i % n, y = i / n;
    if (kind == 'A') {
        const int a = (x - 1) * (x - 1) + (y - 2) * (y - 2);
        const int b = (x - n / 2) * (x - n / 2) + (y - n / 2) * (y - n / 2);
        const int c = (x - n + 1) * (x - n + 1) + y * y;
        cells[i] = min(a, min(b, c));
    } else if (kind == 'B') {
        cells[i] = x < y && 3 * (y - x) <= 7 && abs(x % 5 - y % 5) <= 3;
    } else if (kind == 'C') {
        // Every site between x and y is optimal.
        cells[i] = min(x, y);
    } else {
        values[i] = 3.3 * (y + 1) / (x + y + 2);
    }
}

Output hip_run(int device, ResultClass kind, Tier tier) {
    const int n = width(tier);
    const bool fp = kind == ResultClass::Analysis;
    const auto bytes = n * n * (fp ? sizeof(double) : sizeof(int));
    Output output;
    if (fp)
        output.values.resize(n * n);
    else
        output.cells.resize(n * n);
    void* ptr = nullptr;
    if (hipSetDevice(device) != hipSuccess || hipMalloc(&ptr, bytes) != hipSuccess) return {};
    miniature<<<(n * n + 63) / 64, 64>>>(static_cast<char>(kind), n, static_cast<int*>(ptr),
                                         static_cast<double*>(ptr));
    void* dst = fp ? static_cast<void*>(output.values.data()) : output.cells.data();
    const bool ok =
        hipGetLastError() == hipSuccess && hipMemcpy(dst, ptr, bytes, hipMemcpyDeviceToHost) == hipSuccess;
    if (hipFree(ptr) != hipSuccess || !ok) return {};
    return output;
}
} // namespace
#endif

std::vector<Backend> native_backends(const HostFingerprint& host) {
    std::vector<Backend> result;
#ifdef __HIPCC__
    for (const auto& d : host.devices) {
        if (d.api != "HIP") continue;
        int device = 0;
        if (hipDeviceGetByPCIBusId(&device, d.id.c_str()) != hipSuccess) continue;
        for (auto kind : classes)
            result.push_back({"hip-" + d.id, kind, [=](Tier t) { return hip_run(device, kind, t); }});
    }
#else
    (void)host;
#endif
    return result;
}

namespace {
std::string mismatch(ResultClass kind, const Output& cpu, const Output& test) {
    if (test.cells.size() != cpu.cells.size() || test.values.size() != cpu.values.size())
        return "invalid_shape";
    if (kind == ResultClass::Filter) {
        for (std::size_t i = 0; i < test.cells.size(); ++i) {
            if (test.cells[i] != 0 && test.cells[i] != 1) return "invalid_pair_mask";
            if (cpu.cells[i] && !test.cells[i]) return "missed_pair";
        }
    } else if (test.cells != cpu.cells) {
        return kind == ResultClass::Exact ? "cell_mismatch" : "tie_break_mismatch";
    }
    for (std::size_t i = 0; i < test.values.size(); ++i)
        if (!std::isfinite(test.values[i]) || std::abs(test.values[i] - cpu.values[i]) > 1e-12)
            return "binary64_residual";
    return {};
}

std::string digest(const Output& out) {
    std::string bytes;
    for (int cell : out.cells) bytes += std::to_string(cell) + ",";
    for (double v : out.values) bytes += std::to_string(std::bit_cast<std::uint64_t>(v)) + ",";
    return input_sha256(bytes);
}

bool identifier(const std::string& name) {
    return !name.empty() && name.size() <= 128 &&
           name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._:-") ==
               name.npos;
}

Profile fallback(const HostFingerprint& host) {
    Profile profile;
    profile.fingerprint = host.sha256();
    profile.version_digest = host.version_digest;
    profile.timed_out = true;
    return profile;
}

std::uint64_t monotonic() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Steady::now().time_since_epoch()).count();
}

struct Deadline {
    Clock now;
    Steady::time_point end;
    std::uint64_t start, last;
    std::uint64_t check() {
        const auto t = now();
        if (t < last || t - start >= budget_ns || Steady::now() >= end)
            throw std::runtime_error("calibration_deadline");
        return last = t;
    }
};

// A blocked SDK cannot hold up startup. The worker owns the snapshot,
// callbacks and private output. Only the caller publishes a completed cache.
template <class T, class Work> T bounded(T timeout, Work work) {
    const auto end = Steady::now() + 9950ms;
    std::packaged_task<T(Steady::time_point)> task(std::move(work));
    auto result = task.get_future();
    std::thread worker(std::move(task), end);
    if (result.wait_until(end) != std::future_status::ready) {
        worker.detach();
        return timeout;
    }
    worker.join();
    try {
        return result.get();
    } catch (const std::runtime_error&) {
        return timeout;
    }
}

using Oracles = std::array<Output, 3>;
std::string check_runner(const Backend& b, const Oracles& cpu, Deadline& deadline,
                         std::array<Selection, 3>* measurements) {
    // Pass every untimed tier before collecting even the first timing.
    std::array<std::array<std::uint64_t, 3>, 3> times{};
    for (int pass = 0; pass < (measurements ? 4 : 1); ++pass) {
        for (auto tier : tiers) {
            const auto t = index(tier);
            deadline.check();
            // The gate observes the budget, but takes no timing samples.
            const auto before = pass ? deadline.check() : 0;
            Output actual;
            try {
                actual = b.run(tier);
            } catch (...) {
                return "runner_failed";
            }
            const auto after = deadline.check();
            auto reason = mismatch(b.kind, cpu[t], actual);
            if (!reason.empty()) return reason;
            if (pass == 0 && measurements) (*measurements)[t] = {b.name, digest(cpu[t]), 0};
            if (pass > 0) times[t][pass - 1] = after - before;
            if (pass == 3) {
                std::sort(times[t].begin(), times[t].end());
                (*measurements)[t].median_ns = times[t][1];
            }
        }
    }
    return {};
}

Profile measure(const HostFingerprint& host, const std::vector<Backend>& candidates, Deadline& deadline) {
    auto p = fallback(host);
    p.timed_out = false;
    for (auto kind : classes) {
        Oracles cpu;
        for (auto tier : tiers) cpu[index(tier)] = reference(kind, tier);
        auto& winners = p.selected[index(kind)];
        auto trial = [&](const Backend& b) {
            std::array<Selection, 3> results;
            auto reason = check_runner(b, cpu, deadline, &results);
            p.trials.push_back({b.name, kind, reason.empty(), reason});
            if (!reason.empty()) return;
            for (auto tier : tiers) {
                auto& winner = winners[index(tier)];
                const auto& row = results[index(tier)];
                if (winner.parity_sha256.empty() || row.median_ns < winner.median_ns) winner = row;
            }
        };
        trial({"cpu", kind, [kind](Tier tier) { return reference(kind, tier); }});
        if (!p.trials.back().admitted) throw std::runtime_error("cpu_reference_failed");
        std::set<std::string> seen{"cpu"};
        for (const auto& b : candidates) {
            if (b.kind != kind) continue;
            if (!identifier(b.name) || !seen.insert(b.name).second)
                throw std::invalid_argument("invalid or duplicate calibration backend");
            trial(b);
        }
    }
    deadline.check();
    return p;
}

bool recheck(const Profile& p, const std::vector<Backend>& candidates, Deadline& deadline) {
    for (auto kind : classes) {
        Oracles cpu;
        std::set<std::string> names;
        for (auto tier : tiers) {
            cpu[index(tier)] = reference(kind, tier);
            names.insert(p.choice(kind, tier).backend);
        }
        for (const auto& name : names) {
            if (name == "cpu") continue;
            auto it = std::find_if(candidates.begin(), candidates.end(),
                                   [&](const Backend& b) { return b.name == name && b.kind == kind; });
            if (it == candidates.end() || !check_runner(*it, cpu, deadline, nullptr).empty()) return false;
        }
    }
    return true;
}
} // namespace

const Selection& Profile::choice(ResultClass kind, Tier tier) const {
    return selected.at(index(kind)).at(index(tier));
}

Profile calibrate(const HostFingerprint& host, std::vector<Backend> candidates, Clock clock) {
    return bounded(fallback(host),
                   [host, candidates = std::move(candidates), clock = std::move(clock)](auto end) {
                       Clock now = clock ? clock : monotonic;
                       const auto start = now();
                       Deadline deadline{now, end, start, start};
                       return measure(host, candidates, deadline);
                   });
}

std::string canonical_output_sha256(const Profile& p, const std::vector<Backend>& backends, Tier tier) {
    std::string bytes;
    for (auto kind : {ResultClass::Exact, ResultClass::Filter, ResultClass::Advice}) {
        auto out = reference(kind, tier);
        const auto& selection = p.choice(kind, tier);
        for (const auto& b : backends) {
            if (b.kind != kind || b.name != selection.backend || b.name == "cpu" ||
                selection.parity_sha256 != digest(out))
                continue;
            try {
                auto candidate = b.run(tier);
                if (!mismatch(kind, out, candidate).empty()) break;
                if (kind == ResultClass::Filter) {
                    for (std::size_t i = 0; i < out.cells.size(); ++i) out.cells[i] &= candidate.cells[i];
                } else if (kind == ResultClass::Exact)
                    out = std::move(candidate);
                // Class C only proposes a site. The CPU decides ties.
            } catch (...) {
                // Retain the CPU result if a previously admitted driver fails.
            }
            break;
        }
        bytes += digest(out);
    }
    return input_sha256(bytes);
}

std::string profile_json(const Profile& p) {
    std::string out = "{\"schema_version\":1,\"host_fingerprint\":\"" + p.fingerprint +
                      "\",\"version_digest\":\"" + p.version_digest +
                      "\",\"timed_out\":" + (p.timed_out ? "true" : "false") + ",\"selected\":[";
    for (auto kind : classes) {
        for (auto tier : tiers) {
            const auto& row = p.choice(kind, tier);
            if (out.back() != '[') out += ',';
            out += "{\"class\":\"";
            out += static_cast<char>(kind);
            out += "\",\"tier\":\"";
            out += tier_names[index(tier)];
            out += "\",\"backend\":\"" + row.backend + "\",\"parity_sha256\":\"" + row.parity_sha256 +
                   "\",\"median_ns\":" + std::to_string(row.median_ns) + "}";
        }
    }
    out += "],\"trials\":[";
    for (const auto& trial : p.trials) {
        if (out.back() != '[') out += ',';
        out += "{\"class\":\"";
        out += static_cast<char>(trial.kind);
        out += "\",\"backend\":\"" + trial.backend + "\",\"admitted\":" + (trial.admitted ? "true" : "false") +
               ",\"reason\":\"" + trial.reason + "\"}";
    }
    return out + "]}";
}

std::string report_json(const Profile& p) {
    return "{\"hw_calibration\":" + profile_json(p) + "}";
}

bool save_profile(const fs::path& file, const Profile& p) {
    if (p.timed_out || file.empty()) return false;
    auto tmp = file;
    tmp += ".tmp";
    std::error_code ec;
    if (fs::is_symlink(tmp, ec) || fs::exists(tmp, ec)) return false;
    std::ofstream out(tmp, std::ios::binary);
    if (!out) return false;
    out << profile_json(p);
    out.close();
    if (out) fs::rename(tmp, file, ec);
    if (out && !ec) return true;
    fs::remove(tmp, ec);
    return false;
}

Cache load_profile(const fs::path& file, const HostFingerprint& host) {
    namespace json = rule_json;
    using json::Kind;
    std::error_code ec;
    if (!fs::exists(file, ec)) return {};
    const Cache stale{CacheState::Stale, {}};
    try {
        const auto bytes = read_file(file, max_profile);
        const auto root = json::parse(
            bytes, {"schema_version", "host_fingerprint", "version_digest", "timed_out", "selected", "trials"});
        auto p = fallback(host);
        if (json::text(root, "host_fingerprint") != p.fingerprint ||
            json::text(root, "version_digest") != p.version_digest ||
            json::get(root, "timed_out", Kind::Bool).bool_val)
            return stale;
        p.timed_out = false;
        std::map<std::pair<ResultClass, std::string>, bool> verified;
        for (const auto& row : json::get(root, "trials", Kind::Array).arr_val) {
            const auto& id = json::text(row, "class");
            const auto kind = static_cast<ResultClass>(id.front());
            const auto& name = json::text(row, "backend");
            const auto& reason = json::get(row, "reason", Kind::String).str_val;
            const bool ok = json::get(row, "admitted", Kind::Bool).bool_val;
            if (index(kind) >= classes.size() || !identifier(name) || ok != reason.empty() ||
                (!ok && !identifier(reason)) || !verified.emplace(std::pair{kind, name}, ok).second)
                return stale;
            p.trials.push_back({name, kind, ok, reason});
        }
        const auto& rows = json::get(root, "selected", Kind::Array).arr_val;
        if (rows.size() != classes.size() * tiers.size()) return stale;
        std::size_t i = 0;
        for (auto kind : classes) {
            if (!verified[{kind, "cpu"}]) return stale;
            for (auto tier : tiers) {
                const auto& row = rows[i++];
                auto& selection = p.selected[index(kind)][index(tier)];
                selection.backend = json::text(row, "backend");
                selection.parity_sha256 = digest(reference(kind, tier));
                const auto& median = json::get(row, "median_ns", Kind::Number);
                if (!verified[{kind, selection.backend}] || !median.is_int || median.int_val < 0 ||
                    static_cast<std::uint64_t>(median.int_val) >= budget_ns)
                    return stale;
                selection.median_ns = median.int_val;
            }
        }
        // Enforce canonical order, exact oracle hashes and no unknown fields.
        if (profile_json(p) != bytes) return stale;
        return {CacheState::Hit, std::move(p)};
    } catch (const std::invalid_argument&) {
        return stale;
    }
}

Calibration first_run(const fs::path& path, bool force) {
    auto result = bounded(Calibration{fallback({}), CacheState::Missing, false}, [path, force](auto end) {
        const auto start = monotonic();
        Deadline deadline{monotonic, end, start, start};
        const auto host = probe_host();
        auto candidates = native_backends(host);
        auto cache = force ? Cache{CacheState::Forced, {}} : load_profile(path, host);
        if (cache.profile && recheck(*cache.profile, candidates, deadline))
            return Calibration{std::move(*cache.profile), CacheState::Hit, true};
        if (cache.profile) cache.state = CacheState::Stale;
        return Calibration{measure(host, candidates, deadline), cache.state, false};
    });
    if (!result.persisted) result.persisted = save_profile(path, result.profile);
    return result;
}

} // namespace kr::hw

// Standalone diagnostic build only. The integrated CLI calls first_run and
// places report_json's object alongside its existing provenance.
#ifdef KR_HW_CALIBRATOR_STANDALONE
#include <iostream>
int main(int argc, char** argv) {
    bool force = false, report = false;
    std::filesystem::path cache = "hw-calibration.json";
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--calibrate-hw")
            force = true;
        else if (arg == "--report")
            report = true;
        else if (arg == "--cache" && i + 1 < argc)
            cache = argv[++i];
        else {
            std::cerr << "usage: calibrator [--calibrate-hw] [--cache FILE] [--report]\n";
            return 2;
        }
    }
    const auto run = kr::hw::first_run(cache, force);
    if (report) std::cout << kr::hw::report_json(run.profile) << '\n';
    if (run.profile.timed_out)
        std::cerr << "Calibration timed out. Using CPU reference.\n";
    else if (!run.persisted)
        std::cerr << "Unable to save local hardware profile.\n";
    return run.persisted ? 0 : 1;
}
#endif
