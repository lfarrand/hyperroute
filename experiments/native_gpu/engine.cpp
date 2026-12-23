// SPDX-License-Identifier: AGPL-3.0-or-later
#include "engine.hpp"
#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <limits>
#include <map>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#else
#include <dlfcn.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#endif

namespace kr::gpu {
namespace {
constexpr long long activation_expansions = 10'000'000;
std::filesystem::path executable_dir() {
#ifdef _WIN32
    std::wstring path(32768, L'\0');
    const auto n = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (!n || n == path.size()) throw std::runtime_error("cannot locate HyperRoute executable");
    path.resize(n);
    return std::filesystem::path(path).parent_path();
#elif defined(__APPLE__)
    std::uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::vector<char> path(size);
    if (_NSGetExecutablePath(path.data(), &size)) throw std::runtime_error("cannot locate HyperRoute executable");
    return std::filesystem::canonical(path.data()).parent_path();
#else
    return std::filesystem::read_symlink("/proc/self/exe").parent_path();
#endif
}
struct Module {
    std::shared_ptr<void> library;
    Probe probe{};
    Open open{};
};
Module load_module(std::string_view name) {
    Module module;
#ifdef _WIN32
    const auto file = executable_dir() / ("hr_gpu_" + std::string(name) + ".dll");
    const auto library = LoadLibraryExW(file.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!library) return module;
    module.library.reset(library, [](void* handle) { FreeLibrary(static_cast<HMODULE>(handle)); });
    module.probe = reinterpret_cast<Probe>(GetProcAddress(library, HR_GPU_PROBE_SYMBOL));
    module.open = reinterpret_cast<Open>(GetProcAddress(library, HR_GPU_OPEN_SYMBOL));
#else
    const auto file = executable_dir() / ("hr_gpu_" + std::string(name) + ".so");
    void* const library = dlopen(file.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!library) return module;
    module.library.reset(library, [](void* handle) { dlclose(handle); });
    module.probe = reinterpret_cast<Probe>(dlsym(library, HR_GPU_PROBE_SYMBOL));
    module.open = reinterpret_cast<Open>(dlsym(library, HR_GPU_OPEN_SYMBOL));
#endif
    return module;
}
}

std::unique_ptr<Engine> Engine::open_module(std::string_view name, std::string_view variant, Report& report) {
    const auto module = load_module(name);
    if (!module.probe || !module.open) throw std::runtime_error("module or native runtime unavailable");
    char reason[512] = "unknown error";
    Device device;
    if (!module.probe(&device, reason, sizeof(reason))) throw std::runtime_error(reason);
    report.engine = name;
    report.device = device;
    const auto start = [&](std::string_view chosen) {
        auto engine = std::unique_ptr<Engine>(new Engine);
        engine->library_ = module.library;
        if (!module.open(capacity, std::string(chosen).c_str(), &engine->queue_, reason, sizeof(reason)))
            throw std::runtime_error(reason);
        return engine;
    };
    // A process has many routers (one for each replica of the crew). Prove and time the variants
    // of a device one time, without a second calibration beside it on the same device.
    static std::mutex mutex;
    static std::map<std::string, WorkloadReport> proved;
    const std::string key = std::string(name) + '\n' + device.name + '\n' + device.driver + '\n' + std::string(variant);
    const std::lock_guard lock(mutex);
    if (const auto known = proved.find(key); known != proved.end()) {
        report.workloads = {known->second};
        return start(known->second.variant);
    }
    std::map<std::string_view, std::unique_ptr<Engine>> opened;
    auto selected = select_variant(cell_prices(), name, device.flags, variant, [&](const Variant& candidate) {
        Trial trial;
        try {
            auto engine = start(candidate.name);
            trial.class_test = false;
            engine->class_test();
            trial.class_test = true;
            trial.microseconds = engine->calibrate();
            opened[candidate.name] = std::move(engine);
        } catch (const std::runtime_error& e) {
            trial.failure = e.what();
        }
        return trial;
    });
    report.workloads = {selected};
    const auto best = opened.find(selected.variant);
    if (best == opened.end()) {
        std::string why = "no permitted variant";
        for (const auto& row : selected.variants) why += "; " + row.name + ": " + row.reason;
        throw std::runtime_error(why);
    }
    proved.emplace(key, std::move(selected));
    return std::move(best->second);
}

std::unique_ptr<Engine> Engine::open(std::string_view choice, std::string_view variant, Report& report) {
    Report cpu;
    auto& prices = cpu.workloads.emplace_back();
    prices.name = cell_prices().name;
    prices.result_class = cell_prices().result_class;
    report = cpu;
    if (choice == "cpu") {
        report.status = "cpu_selected";
        return {};
    }
    std::string failures;
    std::unique_ptr<Engine> integrated;
    Report integrated_report;
    const auto announce = [](const Report& r) {
        std::cerr << "HyperRoute GPU " << r.engine << " on " << r.device->name << " (variant "
                  << r.workloads.front().variant << ")\n";
    };
    for (const std::string_view name : {"metal", "hip", "cuda", "level-zero"}) {
        if (choice != "auto" && choice != name) continue;
        Report found = cpu;
        try {
            auto engine = open_module(name, variant, found);
            found.status = "active";
            if (choice == "auto" && found.device->flags.unified_memory == Flag::Yes) {
                if (!integrated) {
                    integrated = std::move(engine);
                    integrated_report = std::move(found);
                }
                continue;
            }
            report = std::move(found);
            announce(report);
            return engine;
        } catch (const std::runtime_error& e) {
            failures += " " + std::string(name) + " (" + e.what() + ")";
        }
    }
    if (integrated) {
        report = std::move(integrated_report);
        announce(report);
        return integrated;
    }
    if (choice != "auto" || !variant.empty())
        throw std::runtime_error("cannot open GPU engine " + std::string(choice) +
                                 (variant.empty() ? "" : ", variant " + std::string(variant)) + failures);
    report.status = "unavailable";
    report.reason = failures.substr(1);
    std::cerr << "HyperRoute using CPU." << failures << '\n';
    return {};
}

Engine::~Engine() {
    if (queue_.close) queue_.close(queue_.context);
}
bool Engine::ready() {
    if (!pending_) return true;
    const int status = queue_.poll(queue_.context);
    if (status < 0) throw std::runtime_error("native GPU command failed");
    pending_ = status == 0;
    return !pending_;
}
void Engine::submit(unsigned count, float pressure) {
    if (pending_ || !count || count > capacity) throw std::logic_error("invalid native GPU batch");
    if (!queue_.submit(queue_.context, count, pressure)) throw std::runtime_error("native GPU submission failed");
    pending_ = true;
}
void Engine::wait() {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (!ready()) {
        if (std::chrono::steady_clock::now() > deadline) throw std::runtime_error("device timeout");
        std::this_thread::yield();
    }
}
void Engine::class_test() {
    for (const unsigned n : {1u, 63u, 256u, 257u, capacity, 17u}) {
        const float pressure = std::bit_cast<float>(n == 1 ? 0x3f59999au : 0x3e99999au);
        std::vector<float> expected(n);
        for (unsigned i = 0; i < n; ++i) {
            auto& c = input()[i];
            c.history = static_cast<float>((i * 479u) % 7937u) * 0.013f;
            c.occupancy = i % 4 == 0 ? 0u : ((i * 17u + 7u) & 65535u);
            const float h = 1.0f + c.history;
            expected[i] = c.occupancy == 0 ? h : h * (1.0f + pressure * static_cast<float>(c.occupancy));
        }
        if (n == 1) {
            // Captured from video. Fusing pressure*9+1 raises the result by one ULP.
            input()[0] = {0.0f, 9};
            expected[0] = std::bit_cast<float>(0x410a6666u);
        }
        submit(n, pressure);
        wait();
        for (unsigned i = 0; i < n; ++i)
            if (std::bit_cast<unsigned>(expected[i]) != std::bit_cast<unsigned>(output()[i]))
                throw std::runtime_error("binary32 mismatch at cell " + std::to_string(i));
    }
}
double Engine::calibrate() {
    double best = std::numeric_limits<double>::infinity();
    std::vector<float> received(capacity);
    for (int round = 0; round < 3; ++round) {
        const auto start = std::chrono::steady_clock::now();
        for (unsigned i = 0; i < capacity; ++i) input()[i] = {static_cast<float>(i & 255u), i & 3u};
        submit(capacity, 0.5f);
        wait();
        std::copy_n(output(), capacity, received.begin());
        best = std::min(best, std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count());
    }
    return best;
}
void Prices::configure() {
    const char* value = std::getenv("HR_GPU_DEFER_INIT");
    deferred_ = value && std::string_view(value) == "1";
    if (deferred_)
        std::cerr << "native GPU activation deferred to " << activation_expansions << " fine expansions\n";
    else
        open();
}
void Prices::open() {
    const char* choice = std::getenv("HR_GPU_ENGINE");
    const char* variant = std::getenv("HR_GPU_VARIANT");
    verify=std::getenv("HR_GPU_VERIFY")!=nullptr;
    allow_fallback_=!choice || std::string_view(choice)=="auto";
#ifdef KR_NATIVE_GPU_PROFILE
    const auto start = HostProfile::Clock::now();
#endif
    engine_ = Engine::open(choice ? choice : "auto", variant ? variant : "", profile_.report);
#ifdef KR_NATIVE_GPU_PROFILE
    profile_.open += HostProfile::Clock::now() - start;
#endif
}
bool Prices::ready() {
#ifdef KR_NATIVE_GPU_PROFILE
    const auto start = HostProfile::Clock::now();
#endif
    const bool result = engine_->ready();
#ifdef KR_NATIVE_GPU_PROFILE
    profile_.poll += HostProfile::Clock::now() - start;
    ++profile_.polls;
#endif
    return result;
}
bool Prices::begin(long long expansions, int x0, int y0, int x1, int y1, int layers, int nx, int ny,
                   const float* history, const std::uint16_t* occupancy, float pressure) {
    const auto count = static_cast<std::uint64_t>(x1-x0+1) * (y1-y0+1) * layers;
    if (count < 256 || count > Engine::capacity) return false;
    if (deferred_) {
        if (expansions < activation_expansions) return false;
        deferred_ = false;
        open();
    }
    if (!engine_) return false;
    try {
#ifdef KR_NATIVE_GPU_PROFILE
        ++profile_.eligible;
#endif
        if (!ready()) {
#ifdef KR_NATIVE_GPU_PROFILE
            ++profile_.busy;
#endif
            return false;
        }
    } catch (const std::runtime_error& e) { failed(e); return false; }
#ifdef KR_NATIVE_GPU_PROFILE
    const auto pack_start = HostProfile::Clock::now();
#endif
    Cell* dest = engine_->input();
    for (int l=0; l<layers; ++l) {
        for (int y=y0; y<=y1; ++y) {
            auto pos = (static_cast<std::size_t>(l)*ny + y)*nx + x0;
            for (int x=x0; x<=x1; ++x, ++pos) *dest++ = {history[pos], occupancy[pos]};
        }
    }
#ifdef KR_NATIVE_GPU_PROFILE
    const auto submit_start = HostProfile::Clock::now();
    profile_.pack += submit_start - pack_start;
    profile_.cells += count;
#endif
    try { engine_->submit(static_cast<unsigned>(count), pressure); }
    catch (const std::runtime_error& e) { failed(e); return false; }
#ifdef KR_NATIVE_GPU_PROFILE
    profile_.submit += HostProfile::Clock::now() - submit_start;
#endif
    ++submitted;
    return true;
}
void Prices::failed(const std::runtime_error& error) {
    if (!allow_fallback_) throw;
    std::cerr << error.what() << "; continuing on CPU\n";
    engine_.reset();
    profile_.report.status = "failed";
    profile_.report.reason = error.what();
}
Report Prices::report() const {
    Report result = profile_.report;
    if (!result.workloads.empty()) {
        result.workloads.front().batches = submitted;
        result.workloads.front().results_used = consumed;
    }
    return result;
}
const float* Prices::poll() {
    try {
        if (!engine_ || !ready()) return nullptr;
#ifdef KR_NATIVE_GPU_PROFILE
        ++profile_.ready_windows;
#endif
        return engine_->output();
    }
    catch (const std::runtime_error& e) { failed(e); return nullptr; }
}
#ifdef KR_NATIVE_GPU_PROFILE
void Prices::report_phase(std::string_view phase) {
    if (!engine_) return;
    const auto ms = [](HostProfile::Duration value) {
        return std::chrono::duration<double, std::milli>(value).count();
    };
    std::cerr << "native GPU phase " << phase << " | open_ms=" << ms(profile_.open)
              << " pack_ms=" << ms(profile_.pack) << " submit_ms=" << ms(profile_.submit)
              << " poll_ms=" << ms(profile_.poll) << " polls=" << profile_.polls
              << " eligible=" << profile_.eligible << " busy=" << profile_.busy
              << " batches=" << submitted - profile_.previous_submitted << " cells=" << profile_.cells
              << " ready_windows=" << profile_.ready_windows
              << " consumed=" << consumed - profile_.previous_consumed << '\n';
    auto kept = std::move(profile_.report);
    profile_ = {};
    profile_.report = std::move(kept);
    profile_.previous_submitted = submitted;
    profile_.previous_consumed = consumed;
}
#endif
}
