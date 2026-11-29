// SPDX-License-Identifier: AGPL-3.0-or-later
// Host loader and lockstep wide-batch dispatcher for hr_gpu_wb.dll (RX 9070 XT).
#pragma once
#include "gpu_wb_abi.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#ifdef _WIN32
extern "C" {
__declspec(dllimport) void* __stdcall LoadLibraryA(const char* lpLibFileName);
__declspec(dllimport) void* __stdcall GetProcAddress(void* hModule, const char* lpProcName);
__declspec(dllimport) int __stdcall FreeLibrary(void* hLibModule);
}
#else
#include <dlfcn.h>
#endif

namespace kr::gpu_wb {

struct Api {
    using CreateFn = HrGpuWbCtx* (*)(const HrGpuBoardStatic*, char*, int, char*, int);
    using SyncFn = int (*)(HrGpuWbCtx*, const HrGpuBoardDynamic*, char*, int);
    using UploadOwnFn = int (*)(HrGpuWbCtx*, const uint32_t*, uint32_t, const uint32_t*, uint32_t, char*, int);
    using SolveFn = int (*)(HrGpuWbCtx*, const HrGpuBatchReq*, HrGpuJobRes*, int32_t*, char*, int);
    using StatsFn = void (*)(const HrGpuWbCtx*, HrGpuStats*);
    using DestroyFn = void (*)(HrGpuWbCtx*);

    void* handle = nullptr;
    CreateFn create = nullptr;
    SyncFn sync_dynamic = nullptr;
    UploadOwnFn upload_own = nullptr;
    SolveFn solve_batch = nullptr;
    StatsFn stats = nullptr;
    DestroyFn destroy = nullptr;

    HrGpuWbCtx* ctx = nullptr;
    std::string device_name;
    bool attempted = false;
    bool ready = false;

    uint64_t gpu_accepted = 0;
    uint64_t gpu_via_reject = 0;
    uint64_t gpu_miss_fallback = 0;
    uint64_t cpu_fallback_other = 0;
    double init_ms = 0.0;
    double prep_ms = 0.0;
    double fallback_ms = 0.0;

    bool load(const char* path) {
        if (handle) return true;
#ifdef _WIN32
        handle = LoadLibraryA(path);
        auto sym = [&](const char* name) -> void* { return GetProcAddress(handle, name); };
#else
        handle = dlopen(path, RTLD_NOW);
        auto sym = [&](const char* name) -> void* { return dlsym(handle, name); };
#endif
        if (!handle) {
            std::cerr << "[gpu_wb] failed to load " << path << "\n";
            return false;
        }
        create = reinterpret_cast<CreateFn>(sym("hr_gpu_wb_create"));
        sync_dynamic = reinterpret_cast<SyncFn>(sym("hr_gpu_wb_sync_dynamic"));
        upload_own = reinterpret_cast<UploadOwnFn>(sym("hr_gpu_wb_upload_own"));
        solve_batch = reinterpret_cast<SolveFn>(sym("hr_gpu_wb_solve_batch"));
        stats = reinterpret_cast<StatsFn>(sym("hr_gpu_wb_stats"));
        destroy = reinterpret_cast<DestroyFn>(sym("hr_gpu_wb_destroy"));
        if (!create || !sync_dynamic || !upload_own || !solve_batch || !stats || !destroy) {
            std::cerr << "[gpu_wb] missing symbols in " << path << "\n";
            return false;
        }
        return true;
    }

    void dump_stats() const {
        if (!ready || !ctx) return;
        HrGpuStats st{};
        stats(ctx, &st);
        const char* out_path = std::getenv("HR_GPU_STATS_JSON");
        std::string json = "{\n"
            "  \"device\": \"" + device_name + "\",\n"
            "  \"batches\": " + std::to_string(st.batches) + ",\n"
            "  \"jobs_total\": " + std::to_string(st.jobs_total) + ",\n"
            "  \"jobs_found\": " + std::to_string(st.jobs_found) + ",\n"
            "  \"gpu_accepted\": " + std::to_string(gpu_accepted) + ",\n"
            "  \"gpu_via_reject\": " + std::to_string(gpu_via_reject) + ",\n"
            "  \"gpu_miss_fallback\": " + std::to_string(gpu_miss_fallback) + ",\n"
            "  \"cpu_fallback_other\": " + std::to_string(cpu_fallback_other) + ",\n"
            "  \"sync_calls\": " + std::to_string(st.sync_calls) + ",\n"
            "  \"init_ms\": " + std::to_string(init_ms) + ",\n"
            "  \"sync_ms\": " + std::to_string(st.sync_ms) + ",\n"
            "  \"own_upload_ms\": " + std::to_string(st.own_upload_ms) + ",\n"
            "  \"batch_upload_ms\": " + std::to_string(st.batch_upload_ms) + ",\n"
            "  \"kernel_ms\": " + std::to_string(st.kernel_ms) + ",\n"
            "  \"readback_ms\": " + std::to_string(st.readback_ms) + ",\n"
            "  \"prep_ms\": " + std::to_string(prep_ms) + ",\n"
            "  \"fallback_ms\": " + std::to_string(fallback_ms) + "\n"
            "}\n";
        if (out_path && *out_path) {
            std::ofstream f(out_path);
            f << json;
        }
        std::cerr << "[gpu_wb] device=" << device_name << " batches=" << st.batches
                  << " jobs=" << st.jobs_total << " accepted=" << gpu_accepted
                  << " miss_fb=" << gpu_miss_fallback << " via_rej=" << gpu_via_reject
                  << " init_ms=" << init_ms << " sync_ms=" << st.sync_ms
                  << " kernel_ms=" << st.kernel_ms << " readback_ms=" << st.readback_ms
                  << " prep_ms=" << prep_ms << " fb_ms=" << fallback_ms << "\n";
    }

    ~Api() {
        dump_stats();
        if (ctx && destroy) destroy(ctx);
        ctx = nullptr;
#ifdef _WIN32
        if (handle) FreeLibrary(handle);
#else
        if (handle) dlclose(handle);
#endif
        handle = nullptr;
    }
};

}  // namespace kr::gpu_wb
