// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Optional CUDA 12 plugin. Compile --shared --cudart shared --fmad=false
// -Xcompiler -fPIC. KR_OPTIX, KR_CUDSS and KR_AMGX enable SDK adapters.
// KR_OPTIX_DEVICE selects the separate --ptx build for optixModuleCreate.
#include <cuda_runtime.h>
#if defined(KR_OPTIX) || defined(KR_OPTIX_DEVICE)
#include <optix.h>

struct Rays {
    OptixTraversableHandle gas;
    const OptixAabb* bounds;
    unsigned char* mask;
    unsigned count;
};
#endif

#ifdef KR_OPTIX_DEVICE
#include <optix_device.h>
extern "C" {
__constant__ Rays rays;
}

extern "C" __global__ void __raygen__boxes() {
    unsigned i = optixGetLaunchIndex().x;
    auto box = rays.bounds[i];
    // Query both directions. Of two overlapping intervals, the lower
    // upper endpoint lies inside the other interval.
    float y = nextafterf(box.maxY, box.minY);
    optixTrace(rays.gas, make_float3(box.minX, y, 0), make_float3(1, 0, 0), 0.f,
               nextafterf(box.maxX - box.minX, INFINITY), 0.f, 255, OPTIX_RAY_FLAG_DISABLE_ANYHIT, 0, 1, 0);
}

extern "C" __global__ void __miss__empty() {}

extern "C" __global__ void __intersection__record() {
    // No optixReportIntersection, so traversal cannot prune later candidates.
    unsigned i = optixGetLaunchIndex().x, j = optixGetPrimitiveIndex();
    rays.mask[i * rays.count + j] = 1;
}
#else
#include <cuda/barrier>
#include <mma.h>
#include <algorithm>
#include <cstring>
#include <memory>
#include <vector>
#include <dlfcn.h>

namespace {
template <class T> struct Buffer {
    T* p = nullptr;
    Buffer() = default;
    Buffer(const Buffer&) = delete;

    ~Buffer() {
        if (p) cudaFree(p);
    }

    bool allocate(size_t n, const T* input = nullptr) {
        if (p) {
            cudaFree(p);
            p = nullptr;
        }
        return !cudaMalloc(&p, n * sizeof(T)) &&
               (!input || !cudaMemcpy(p, input, n * sizeof(T), cudaMemcpyHostToDevice));
    }

    bool read(T* output, size_t n) { return !cudaMemcpy(output, p, n * sizeof(T), cudaMemcpyDeviceToHost); }
};

struct Replay {
    cudaStream_t stream{};
    cudaGraphExec_t exec{};

    ~Replay() {
        if (exec) cudaGraphExecDestroy(exec);
        if (stream) cudaStreamDestroy(stream);
    }

    template <class Record> bool capture(Record record) {
        if (!stream && cudaStreamCreate(&stream)) return false;
        if (cudaStreamBeginCapture(stream, cudaStreamCaptureModeThreadLocal)) return false;
        record(stream);
        cudaGraph_t graph{};
        if (cudaStreamEndCapture(stream, &graph)) return false;
        cudaGraphExecUpdateResultInfo info{};
        bool ok = exec ? !cudaGraphExecUpdate(exec, graph, &info) && info.result == cudaGraphExecUpdateSuccess
                       : !cudaGraphInstantiate(&exec, graph, 0);
        cudaGraphDestroy(graph);
        return ok;
    }

    bool launch(unsigned repeats) {
        for (unsigned i = 0; i < repeats; ++i)
            if (cudaGraphLaunch(exec, stream)) return false;
        return !cudaStreamSynchronize(stream);
    }
};

__global__ void wave(const unsigned* a, unsigned* b, unsigned n, unsigned width) {
    unsigned i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= n) return;
    unsigned v = a[i];
    if (i % width && a[i - 1] < v) v = a[i - 1] + 1;
    if ((i + 1) % width && a[i + 1] < v) v = a[i + 1] + 1;
    if (i >= width && a[i - width] < v) v = a[i - width] + 1;
    if (i + width < n && a[i + width] < v) v = a[i + width] + 1;
    b[i] = v;
}

__global__ void winner(const unsigned* cost, unsigned n, unsigned* id) {
    unsigned best = 0;
    for (unsigned i = 1; i < n; ++i)
        if (cost[i] < cost[best]) best = i;
    *id = best;
}

__global__ void newton(const double* drive, const double* old, double* v, double* defect, unsigned n) {
    unsigned i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= n) return;
    double x = v[i];
    double r = (2 * x + x * x * x) - (drive[i] + old[i]);
    defect[i] = fabs(r);
    v[i] = x - r / (2 + 3 * x * x);
}

__global__ void ordered_sum(const double* r, unsigned n, double* sum) {
    double v = 0;
    for (unsigned i = 0; i < n; ++i) v += r[i];
    *sum = v;
}

__global__ void tile(const double* input, double* output) {
#if __CUDA_ARCH__ >= 900
    namespace tma = cuda::device::experimental;
    __shared__ alignas(16) double a[512];
    using Barrier = cuda::barrier<cuda::thread_scope_block>;
    __shared__ alignas(Barrier) unsigned char storage[sizeof(Barrier)];
    auto& ready = *reinterpret_cast<Barrier*>(storage);
    size_t base = size_t(blockIdx.x) * 512;
    if (!threadIdx.x) {
        new (&ready) Barrier(blockDim.x);
        tma::fence_proxy_async_shared_cta();
    }
    __syncthreads();
    if (!threadIdx.x) {
        tma::cp_async_bulk_global_to_shared(a, input + base, sizeof(a), ready);
        ready.wait(cuda::device::barrier_arrive_tx(ready, 1, sizeof(a)));
    } else
        ready.arrive_and_wait();
    for (unsigned i = threadIdx.x; i < 512; i += blockDim.x) {
        double v = a[i];
        if (i % 8 && i % 8 != 7 && i / 8 % 8 && i / 8 % 8 != 7 && i >= 64 && i < 448)
            v += 0.125 * (a[i - 1] + a[i + 1] + a[i - 8] + a[i + 8] + a[i - 64] + a[i + 64] - 6 * a[i]);
        output[base + i] = v;
    }
#else
    // kr_cq_tile rejects this image using its PTX target before launch.
    asm volatile("trap;");
#endif
}

// FP64 Tensor Core block Jacobi. Eight identical RHS columns keep the WMMA
// fragment layout independent of the warp's lane-to-element mapping.
__global__ void jacobi8(const double* a, const double* rhs, double* x) {
#if __CUDA_ARCH__ >= 800
    using namespace nvcuda;
    __shared__ alignas(32) double y[64], product[64];
    for (int i = threadIdx.x; i < 64; i += 32) y[i] = 0;
    __syncwarp();
    for (int step = 0; step < 64; ++step) {
        wmma::fragment<wmma::accumulator, 8, 8, 4, double> sum;
        wmma::fill_fragment(sum, 0.);
        for (int k = 0; k < 8; k += 4) {
            wmma::fragment<wmma::matrix_a, 8, 8, 4, double, wmma::row_major> left;
            wmma::fragment<wmma::matrix_b, 8, 8, 4, double, wmma::row_major> right;
            wmma::load_matrix_sync(left, a + k, 8);
            wmma::load_matrix_sync(right, y + 8 * k, 8);
            wmma::mma_sync(sum, left, right, sum);
        }
        wmma::store_matrix_sync(product, sum, 8, wmma::mem_row_major);
        __syncwarp();
        for (int i = threadIdx.x; i < 64; i += 32) y[i] += (rhs[i / 8] - product[i]) / a[9 * (i / 8)];
        __syncwarp();
    }
    if (threadIdx.x < 8) x[threadIdx.x] = y[threadIdx.x * 8];
#endif
}
} // namespace

extern "C" bool kr_cq_route(unsigned* cost, unsigned n, unsigned width, unsigned rounds, unsigned* best) {
    Buffer<unsigned> a, b, id;
    if (!a.allocate(n, cost) || !b.allocate(n) || !id.allocate(1)) return false;
    Replay graph;
    if (!graph.capture([&](cudaStream_t s) {
            wave<<<(n + 255) / 256, 256, 0, s>>>(a.p, b.p, n, width);
            winner<<<1, 1, 0, s>>>(b.p, n, id.p);
            cudaMemcpyAsync(a.p, b.p, n * sizeof(unsigned), cudaMemcpyDeviceToDevice, s);
        }))
        return false;
    return graph.launch(rounds) && a.read(cost, n) && id.read(best, 1);
}

extern "C" bool kr_cq_newton(const double* drive, unsigned total, unsigned n, unsigned iterations,
                             double* volts, double* defect) {
    Buffer<double> d, old, v, r, sum;
    if (!d.allocate(total, drive) || !old.allocate(n) || !v.allocate(n) || !r.allocate(n) ||
        !sum.allocate(1) || cudaMemset(v.p, 0, n * sizeof(double)) || cudaDeviceSynchronize())
        return false;
    Replay graph;
    for (unsigned t = 0; t < total; t += n) {
        if (cudaMemcpy(old.p, v.p, n * sizeof(double), cudaMemcpyDeviceToDevice) || cudaDeviceSynchronize())
            return false;
        if (!graph.capture([&](cudaStream_t s) {
                newton<<<(n + 255) / 256, 256, 0, s>>>(d.p + t, old.p, v.p, r.p, n);
                ordered_sum<<<1, 1, 0, s>>>(r.p, n, sum.p);
            }) ||
            !graph.launch(iterations))
            return false;
    }
    return v.read(volts, n) && sum.read(defect, 1);
}

extern "C" bool kr_cq_tile(const double* input, double* output, unsigned n) {
    cudaFuncAttributes attr{};
    if (cudaFuncGetAttributes(&attr, tile) || attr.binaryVersion < 90 || attr.ptxVersion < 90) return false;
    Buffer<double> a, b;
    size_t count = size_t(n) * 512;
    if (!a.allocate(count, input) || !b.allocate(count)) return false;
    tile<<<n, 128>>>(a.p, b.p);
    return !cudaGetLastError() && b.read(output, count);
}

extern "C" bool kr_cq_tensor(int n, const int* row, const int* col, const double* a, const double* b,
                             double* x) {
    if (n != 8) return false;
    double dense[64] = {};
    for (int i = 0; i < 8; ++i)
        for (int k = row[i]; k < row[i + 1]; ++k) dense[i * 8 + col[k]] = a[k];
    Buffer<double> matrix, rhs, result;
    if (!matrix.allocate(64, dense) || !rhs.allocate(8, b) || !result.allocate(8)) return false;
    jacobi8<<<1, 32>>>(matrix.p, rhs.p, result.p);
    return !cudaGetLastError() && result.read(x, 8);
}

#if defined(KR_CUDSS) || defined(KR_AMGX)
#include <mutex>

namespace {
struct Library {
    void* h;

    explicit Library(const char* name) : h(dlopen(name, RTLD_NOW | RTLD_LOCAL)) {}

    ~Library() {
        if (h) dlclose(h);
    }
};

// Resolve the entire ABI before creating any resources. A partially installed
// SDK therefore fails exactly like a missing one.
#define KR_LOAD(name)                                                                                        \
    auto name##_fn = reinterpret_cast<decltype(&name)>(dlsym(lib.h, #name));                                 \
    if (!name##_fn) return false
} // namespace
#endif
#ifdef KR_CUDSS
#include <cudss.h>

extern "C" bool kr_cq_cudss(int n, const int* row, const int* col, const double* a, const double* b,
                            double* x) {
    Library lib("libcudss.so.0");
    if (!lib.h) return false;
    KR_LOAD(cudssCreate);
    KR_LOAD(cudssDestroy);
    KR_LOAD(cudssConfigCreate);
    KR_LOAD(cudssConfigDestroy);
    KR_LOAD(cudssConfigSet);
    KR_LOAD(cudssDataCreate);
    KR_LOAD(cudssDataDestroy);
    KR_LOAD(cudssMatrixCreateCsr);
    KR_LOAD(cudssMatrixCreateDn);
    KR_LOAD(cudssMatrixDestroy);
    KR_LOAD(cudssExecute);
    Buffer<int> offsets, cols;
    Buffer<double> values, rhs, solution;
    if (!offsets.allocate(n + 1, row) || !cols.allocate(row[n], col) || !values.allocate(row[n], a) ||
        !rhs.allocate(n, b) || !solution.allocate(n))
        return false;
    cudssHandle_t handle{};
    cudssConfig_t config{};
    cudssData_t data{};
    cudssMatrix_t A{}, B{}, X{};
    int on = 1;
    bool ok = !cudssCreate_fn(&handle) && !cudssConfigCreate_fn(&config) &&
              !cudssConfigSet_fn(config, CUDSS_CONFIG_DETERMINISTIC_MODE, &on, sizeof(on)) &&
              !cudssDataCreate_fn(handle, &data) &&
              !cudssMatrixCreateCsr_fn(&A, n, n, row[n], offsets.p, nullptr, cols.p, values.p, CUDA_R_32I,
                                       CUDA_R_64F, CUDSS_MTYPE_GENERAL, CUDSS_MVIEW_FULL, CUDSS_BASE_ZERO) &&
              !cudssMatrixCreateDn_fn(&B, n, 1, n, rhs.p, CUDA_R_64F, CUDSS_LAYOUT_COL_MAJOR) &&
              !cudssMatrixCreateDn_fn(&X, n, 1, n, solution.p, CUDA_R_64F, CUDSS_LAYOUT_COL_MAJOR);
    for (auto phase : {CUDSS_PHASE_ANALYSIS, CUDSS_PHASE_FACTORIZATION, CUDSS_PHASE_SOLVE})
        ok = ok && !cudssExecute_fn(handle, phase, config, data, A, X, B);
    ok = ok && !cudaDeviceSynchronize() && solution.read(x, n);
    if (A) cudssMatrixDestroy_fn(A);
    if (B) cudssMatrixDestroy_fn(B);
    if (X) cudssMatrixDestroy_fn(X);
    if (data) cudssDataDestroy_fn(handle, data);
    if (config) cudssConfigDestroy_fn(config);
    if (handle) cudssDestroy_fn(handle);
    return ok;
}
#endif
#ifdef KR_AMGX
#include <amgx_c.h>

extern "C" bool kr_cq_amgx(int n, const int* row, const int* col, const double* a, const double* b,
                           double* x) {
    static std::mutex mutex;
    std::lock_guard<std::mutex> lock(mutex);
    Library lib("libamgxsh.so");
    if (!lib.h) return false;
    KR_LOAD(AMGX_initialize);
    KR_LOAD(AMGX_finalize);
    KR_LOAD(AMGX_config_create);
    KR_LOAD(AMGX_config_destroy);
    KR_LOAD(AMGX_resources_create_simple);
    KR_LOAD(AMGX_resources_destroy);
    KR_LOAD(AMGX_matrix_create);
    KR_LOAD(AMGX_matrix_destroy);
    KR_LOAD(AMGX_matrix_upload_all);
    KR_LOAD(AMGX_vector_create);
    KR_LOAD(AMGX_vector_destroy);
    KR_LOAD(AMGX_vector_upload);
    KR_LOAD(AMGX_vector_download);
    KR_LOAD(AMGX_vector_set_zero);
    KR_LOAD(AMGX_solver_create);
    KR_LOAD(AMGX_solver_destroy);
    KR_LOAD(AMGX_solver_setup);
    KR_LOAD(AMGX_solver_solve);
    KR_LOAD(AMGX_solver_get_status);
    if (AMGX_initialize_fn()) return false;
    AMGX_config_handle config{};
    AMGX_resources_handle resources{};
    AMGX_matrix_handle A{};
    AMGX_vector_handle B{}, X{};
    AMGX_solver_handle solver{};
    AMGX_SOLVE_STATUS status{};
    constexpr auto mode = AMGX_mode_dDDI;
    bool ok =
        !AMGX_config_create_fn(&config,
                               "config_version=2,determinism_flag=1,solver=PCG,"
                               "max_iters=128,tolerance=1e-13,monitor_residual=1,preconditioner=NOSOLVER") &&
        !AMGX_resources_create_simple_fn(&resources, config) && !AMGX_matrix_create_fn(&A, resources, mode) &&
        !AMGX_matrix_upload_all_fn(A, n, row[n], 1, 1, row, col, a, nullptr) &&
        !AMGX_vector_create_fn(&B, resources, mode) && !AMGX_vector_create_fn(&X, resources, mode) &&
        !AMGX_vector_upload_fn(B, n, 1, b) && !AMGX_vector_set_zero_fn(X, n, 1) &&
        !AMGX_solver_create_fn(&solver, resources, mode, config) && !AMGX_solver_setup_fn(solver, A) &&
        !AMGX_solver_solve_fn(solver, B, X) && !AMGX_solver_get_status_fn(solver, &status) &&
        status == AMGX_SOLVE_SUCCESS && !AMGX_vector_download_fn(X, x);
    if (solver) AMGX_solver_destroy_fn(solver);
    if (X) AMGX_vector_destroy_fn(X);
    if (B) AMGX_vector_destroy_fn(B);
    if (A) AMGX_matrix_destroy_fn(A);
    if (resources) AMGX_resources_destroy_fn(resources);
    if (config) AMGX_config_destroy_fn(config);
    AMGX_finalize_fn();
    return ok;
}
#endif

#ifdef KR_OPTIX
#include <optix_function_table_definition.h>
#include <optix_stubs.h>

namespace {
struct alignas(OPTIX_SBT_RECORD_ALIGNMENT) Record {
    char header[OPTIX_SBT_RECORD_HEADER_SIZE];
};

template <class T> CUdeviceptr address(const Buffer<T>& b) { return reinterpret_cast<CUdeviceptr>(b.p); }

struct Scene {
    OptixDeviceContext context{};
    OptixModule module{};
    OptixPipeline pipeline{};
    OptixProgramGroup groups[3]{};
    OptixShaderBindingTable table{};
    Buffer<Record> records;
    Buffer<OptixAabb> boxes;
    Buffer<unsigned char> storage, scratch, hits;
    Buffer<Rays> params;
    OptixTraversableHandle gas{};
    unsigned count = 0;
    size_t temp_size = 0, storage_size = 0;

    ~Scene() {
        if (pipeline) optixPipelineDestroy(pipeline);
        for (auto group : groups)
            if (group) optixProgramGroupDestroy(group);
        if (module) optixModuleDestroy(module);
        if (context) optixDeviceContextDestroy(context);
    }

    bool init(const char* ptx) {
        static const auto loaded = optixInit();
        if (loaded || cudaFree(nullptr) || optixDeviceContextCreate(nullptr, nullptr, &context)) return false;
        OptixModuleCompileOptions mc{};
        OptixPipelineCompileOptions pc{};
        pc.traversableGraphFlags = OPTIX_TRAVERSABLE_GRAPH_FLAG_ALLOW_SINGLE_GAS;
        pc.numAttributeValues = 2;
        pc.pipelineLaunchParamsVariableName = "rays";
        pc.usesPrimitiveTypeFlags = OPTIX_PRIMITIVE_TYPE_FLAGS_CUSTOM;
        if (optixModuleCreate(context, &mc, &pc, ptx, strlen(ptx), nullptr, nullptr, &module)) return false;
        OptixProgramGroupDesc desc[3]{};
        desc[0].kind = OPTIX_PROGRAM_GROUP_KIND_RAYGEN;
        desc[0].raygen = {module, "__raygen__boxes"};
        desc[1].kind = OPTIX_PROGRAM_GROUP_KIND_MISS;
        desc[1].miss = {module, "__miss__empty"};
        desc[2].kind = OPTIX_PROGRAM_GROUP_KIND_HITGROUP;
        desc[2].hitgroup.moduleIS = module;
        desc[2].hitgroup.entryFunctionNameIS = "__intersection__record";
        OptixProgramGroupOptions options{};
        if (optixProgramGroupCreate(context, desc, 3, &options, nullptr, nullptr, groups)) return false;
        OptixPipelineLinkOptions link{};
        link.maxTraceDepth = 1;
        if (optixPipelineCreate(context, &pc, &link, groups, 3, nullptr, nullptr, &pipeline) ||
            optixPipelineSetStackSize(pipeline, 0, 0, 4096, 1))
            return false;
        Record host[3]{};
        for (unsigned i = 0; i < 3; ++i)
            if (optixSbtRecordPackHeader(groups[i], host + i)) return false;
        if (!records.allocate(3, host) || !params.allocate(1)) return false;
        table.raygenRecord = address(records);
        table.missRecordBase = address(records) + sizeof(Record);
        table.hitgroupRecordBase = address(records) + 2 * sizeof(Record);
        table.missRecordStrideInBytes = table.hitgroupRecordStrideInBytes = sizeof(Record);
        table.missRecordCount = table.hitgroupRecordCount = 1;
        return true;
    }

    bool query(const float* input, unsigned n, bool update, unsigned char* mask) {
        static_assert(sizeof(OptixAabb) == 6 * sizeof(float));
        if (update && count != n) return false;
        if (!update && (!boxes.allocate(n) || !hits.allocate(n * n))) return false;
        if (cudaMemcpy(boxes.p, input, n * sizeof(OptixAabb), cudaMemcpyHostToDevice)) return false;
        unsigned flags = OPTIX_GEOMETRY_FLAG_REQUIRE_SINGLE_ANYHIT_CALL;
        CUdeviceptr aabb = address(boxes);
        OptixBuildInput build{};
        build.type = OPTIX_BUILD_INPUT_TYPE_CUSTOM_PRIMITIVES;
        build.customPrimitiveArray.aabbBuffers = &aabb;
        build.customPrimitiveArray.numPrimitives = n;
        build.customPrimitiveArray.flags = &flags;
        build.customPrimitiveArray.numSbtRecords = 1;
        OptixAccelBuildOptions options{};
        options.buildFlags = OPTIX_BUILD_FLAG_ALLOW_UPDATE;
        options.operation = update ? OPTIX_BUILD_OPERATION_UPDATE : OPTIX_BUILD_OPERATION_BUILD;
        if (!update) {
            OptixAccelBufferSizes sizes{};
            if (optixAccelComputeMemoryUsage(context, &options, &build, 1, &sizes)) return false;
            temp_size = std::max(sizes.tempSizeInBytes, sizes.tempUpdateSizeInBytes);
            storage_size = sizes.outputSizeInBytes;
            if (!scratch.allocate(temp_size) || !storage.allocate(storage_size)) return false;
            count = n;
        }
        if (optixAccelBuild(context, nullptr, &options, &build, 1, address(scratch), temp_size,
                            address(storage), storage_size, &gas, nullptr, 0))
            return false;
        Rays r{gas, boxes.p, hits.p, n};
        return !cudaMemset(hits.p, 0, n * n) &&
               !cudaMemcpy(params.p, &r, sizeof(r), cudaMemcpyHostToDevice) &&
               !optixLaunch(pipeline, nullptr, address(params), sizeof(r), &table, n, 1, 1) &&
               hits.read(mask, n * n);
    }
};
} // namespace

extern "C" void* kr_cq_optix_create(const char* ptx) {
    auto scene = std::make_unique<Scene>();
    return scene->init(ptx) ? scene.release() : nullptr;
}

extern "C" bool kr_cq_optix_query(void* scene, const float* bounds, unsigned n, bool update,
                                  unsigned char* mask) {
    return static_cast<Scene*>(scene)->query(bounds, n, update, mask);
}

extern "C" void kr_cq_optix_destroy(void* scene) { delete static_cast<Scene*>(scene); }
#endif
#endif // KR_OPTIX_DEVICE
