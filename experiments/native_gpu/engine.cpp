// SPDX-License-Identifier: AGPL-3.0-or-later
#include "engine.hpp"
#include <array>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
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
void unload(void* handle) {
    if (!handle) return;
#ifdef _WIN32
    FreeLibrary(static_cast<HMODULE>(handle));
#else
    dlclose(handle);
#endif
}
}

std::unique_ptr<Engine> Engine::open(std::string_view choice) {
    if (choice == "cpu") return {};
    constexpr std::array names = {"metal","hip","cuda","level-zero"};
    std::string failures;
    std::unique_ptr<Engine> integrated;
    const char* integrated_name=nullptr;
    const auto dir = executable_dir();
    for (const char* name : names) {
        if (choice != "auto" && choice != name) continue;
        auto engine = std::unique_ptr<Engine>(new Engine);
#ifdef _WIN32
        auto file = dir / (std::string("hr_gpu_") + name + ".dll");
        auto lib = LoadLibraryExW(file.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        engine->library_ = lib;
        auto create = lib ? reinterpret_cast<Open>(GetProcAddress(lib, "hr_open_gpu_v1")) : nullptr;
#else
        auto file = dir / (std::string("hr_gpu_") + name + ".so");
        engine->library_ = dlopen(file.c_str(), RTLD_NOW | RTLD_LOCAL);
        auto create = engine->library_ ? reinterpret_cast<Open>(dlsym(engine->library_, "hr_open_gpu_v1")) : nullptr;
#endif
        char reason[512] = "module or native runtime unavailable";
        if (create && create(capacity, &engine->queue_, reason, sizeof(reason))) {
            if (choice=="auto" && engine->queue_.integrated) {
                if (!integrated) {integrated=std::move(engine); integrated_name=name;}
                continue;
            }
            std::cerr << "HyperRoute GPU " << name << " on " << engine->device() << '\n';
            return engine;
        }
        failures += std::string(" ") + name + " (" + reason + ")";
    }
    if (integrated) {
        std::cerr << "HyperRoute GPU " << integrated_name << " on " << integrated->device() << '\n';
        return integrated;
    }
    if (choice != "auto") throw std::runtime_error("cannot open GPU engine " + std::string(choice) + failures);
    std::cerr << "HyperRoute using CPU." << failures << '\n';
    return {};
}

Engine::~Engine() {
    if (queue_.close) queue_.close(queue_.context);
    unload(library_);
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
    verify=std::getenv("HR_GPU_VERIFY")!=nullptr;
    allow_fallback_=!choice || std::string_view(choice)=="auto";
#ifdef KR_NATIVE_GPU_PROFILE
    const auto start = HostProfile::Clock::now();
#endif
    engine_ = Engine::open(choice ? choice : "auto");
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
    profile_ = {};
    profile_.previous_submitted = submitted;
    profile_.previous_consumed = consumed;
}
#endif
}
