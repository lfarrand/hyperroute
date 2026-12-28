// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// CUDA and cuDSS >= 0.8 are supplied by the operator. No NVIDIA binaries ship here.
#include "spice_gpu_internal.hpp"
#include <cuda_runtime_api.h>
#include <cudss.h>
#include <limits>

namespace kr::spice {
namespace {
void checked(cudaError_t code) {
    if (code != cudaSuccess)
        throw Failure(code == cudaErrorMemoryAllocation ? SpiceRefusal::Memory : SpiceRefusal::NoDevice,
                      cudaGetErrorString(code));
}
void checked(cudssStatus_t code) {
    if (code != CUDSS_STATUS_SUCCESS)
        throw Failure(SpiceRefusal::Solver, "cuDSS status " + std::to_string(static_cast<int>(code)));
}

struct Session {
    cudssHandle_t handle{};
    cudssConfig_t config{};
    cudssData_t data{};
    cudssMatrix_t matrix{}, x{}, b{};
    Index *row{}, *col{};
    double *values{}, *rhs{}, *solution{};

    ~Session() {
        if (x) cudssMatrixDestroy(x);
        if (b) cudssMatrixDestroy(b);
        if (matrix) cudssMatrixDestroy(matrix);
        if (data) cudssDataDestroy(handle, data);
        if (config) cudssConfigDestroy(config);
        if (handle) cudssDestroy(handle);
        for (auto ptr : {values, rhs, solution})
            if (ptr) cudaFree(ptr);
        for (auto ptr : {row, col})
            if (ptr) cudaFree(ptr);
    }
    template <class T> void upload(T*& dst, const std::vector<T>& src) {
        const auto bytes = sizeof(T) * src.size();
        checked(cudaMalloc(reinterpret_cast<void**>(&dst), bytes));
        checked(cudaMemcpy(dst, src.data(), bytes, cudaMemcpyHostToDevice));
    }
};
}  // namespace

Vec cudss(const Matrix& a, const Vec& values, const Vec& rhs) {
    if (a.col.size() > std::numeric_limits<int>::max())
        throw Failure(SpiceRefusal::Memory, "cuDSS needs signed 32-bit CSR indices");
    Session s;
    const auto n = a.size();
    s.upload(s.row, a.row);
    s.upload(s.col, a.col);
    s.upload(s.values, values);
    s.upload(s.rhs, rhs);
    Vec x(n);
    s.upload(s.solution, x);
    checked(cudssCreate(&s.handle));
    checked(cudssConfigCreate(&s.config));
    checked(cudssDataCreate(s.handle, &s.data));
    checked(cudssMatrixCreateCsr(&s.matrix, n, n, a.col.size(), s.row, nullptr, s.col, s.values, CUDSS_R_32I,
                                 CUDSS_R_32I, CUDSS_R_64F, CUDSS_MTYPE_GENERAL, CUDSS_MVIEW_FULL,
                                 CUDSS_BASE_ZERO));
    checked(cudssMatrixCreateDn(&s.b, n, 1, n, s.rhs, CUDSS_R_64F, CUDSS_LAYOUT_COL_MAJOR));
    checked(cudssMatrixCreateDn(&s.x, n, 1, n, s.solution, CUDSS_R_64F, CUDSS_LAYOUT_COL_MAJOR));
    for (auto phase : {CUDSS_PHASE_ANALYSIS, CUDSS_PHASE_FACTORIZATION, CUDSS_PHASE_SOLVE})
        checked(cudssExecute(s.handle, phase, s.config, s.data, s.matrix, s.x, s.b));
    checked(cudaMemcpy(x.data(), s.solution, sizeof(double) * n, cudaMemcpyDeviceToHost));
    return x;
}
}  // namespace kr::spice
