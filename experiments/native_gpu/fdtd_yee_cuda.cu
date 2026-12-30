// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Compile with --fmad=false. Grid::describe supplies the six staggered 3D
// components, material factors, symmetry planes and graded cell distances.
#include "kr/fdtd_spice_intel_cuda_qual.hpp"

#include <cuda_runtime.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

namespace kr::gpu::qual {
namespace {
using detail::Difference;
using detail::Phasors;
using Index = std::size_t;
constexpr unsigned lanes = 64;

struct Update {
    Index target, history;
    double scale;
    Difference u, v;
    Index first_wall{}, end_wall{};
};

__device__ double derivative(const double* fields, Difference d, double* psi) {
    const double hi = d.hi == Difference::zero ? 0.0 : fields[d.hi];
    const double lo = d.lo == Difference::zero ? 0.0 : fields[d.lo];
    const double delta = (hi - lo) / d.spacing;
    if (d.a == 0.0) return delta;
    *psi = d.b * *psi + d.a * delta;
    return delta + *psi;
}

// Each launch writes one half-step. No thread reads another thread's
// destination. Absorber cells may be interleaved or in their own launch.
__global__ void curl(double* state, const Update* updates, Index count, const MurWall* walls) {
    const Index i = Index(blockIdx.x) * blockDim.x + threadIdx.x;
    if (i >= count) return;
    const auto& s = updates[i];
    const double u = derivative(state, s.u, state + s.history);
    const double v = derivative(state, s.v, state + s.history + 1);
    const double old = state[s.target];
    const double next = old + s.scale * (u - v);
    state[s.target] = next;
    // In combined mode the unique inward writer already has both time levels.
    for (Index j = s.first_wall; j < s.end_wall; ++j) {
        const auto& w = walls[j];
        state[w.wall] = old + w.ratio * (next - state[w.wall]);
    }
}

// Save the old interior before E changes. Mur only writes inactive wall
// entries, so all walls can read the new interior concurrently.
__global__ void mur(double* state, const MurWall* walls, Index count, double* previous, bool save) {
    const Index i = Index(blockIdx.x) * blockDim.x + threadIdx.x;
    if (i >= count) return;
    const auto& w = walls[i];
    if (save) previous[i] = state[w.inward];
    else state[w.wall] = previous[i] + w.ratio * (state[w.inward] - state[w.wall]);
}

__global__ void accumulate_terms(double* d, Index count) {
    const Index i = Index(blockIdx.x) * blockDim.x + threadIdx.x;
    if (i >= count) return;
    const double total = d[count + i];
    const double y = d[i] - d[2 * count + i];
    const double next = total + y;
    d[2 * count + i] = (next - total) - y;
    d[count + i] = next;
}

void check(cudaError_t status) {
    if (status != cudaSuccess)
        throw std::runtime_error(std::string("CUDA Yee: ") + cudaGetErrorString(status));
}

unsigned blocks(Index n) {
    const Index count = 1 + (n - 1) / lanes;
    if (count > 0x7fffffff) throw std::length_error("CUDA Yee grid too large");
    return static_cast<unsigned>(count);
}

template<class T> struct Buffer {
    T* ptr = nullptr;
    Buffer() = default;
    Buffer(const Buffer&) = delete;
    Buffer& operator=(const Buffer&) = delete;
    ~Buffer() { if (ptr) cudaFree(ptr); }

    void allocate(Index n) {
        if (!n) return;
        if (n > std::numeric_limits<Index>::max() / sizeof(T)) throw std::length_error("CUDA Yee allocation");
        check(cudaMalloc(&ptr, n * sizeof(T)));
    }
    void upload(std::span<const T> source) {
        allocate(source.size());
        if (ptr) check(cudaMemcpy(ptr, source.data(), source.size_bytes(), cudaMemcpyHostToDevice));
    }
};

struct Yee final : detail::FieldKernel {
    Index nodes, history, dft{}, terms{};
    bool separate;
    std::array<std::vector<Update>, 4> groups;
    std::array<Buffer<Update>, 4> updates;
    std::vector<double> planes;
    Buffer<double> data;
    Buffer<MurWall> walls;
    std::vector<MurWall> boundary_poses;
    Index wall_count;

    Yee(Index n, bool split, std::span<const MurWall> boundary)
        : nodes(n), history(6 * n), separate(split), wall_count(boundary.size()) {
        if (!n || n > planes.max_size() / 21) throw std::length_error("Invalid CUDA Yee node count");
        int devices = 0;
        check(cudaGetDeviceCount(&devices));
        if (!devices) check(cudaErrorNoDevice);
        if (!wall_count) return;
        std::vector<bool> assigned(3 * n);
        for (const auto& w : boundary) {
            if (w.wall >= 3 * n || w.inward >= 3 * n || w.wall / n != w.inward / n ||
                assigned[w.wall] || !(std::abs(w.ratio) <= 1.0))
                throw std::invalid_argument("Invalid CUDA Mur wall");
            assigned[w.wall] = true;
        }
        // Validate the two roles once the mesh has described its active edges.
        boundary_poses.assign(boundary.begin(), boundary.end());
    }

    void add(Index target, double scale, Difference u, Difference v) override {
        if (data.ptr || target >= 6 * nodes) throw std::out_of_range("CUDA Yee target");
        auto resolve = [&](std::ptrdiff_t& offset) {
            if (offset == Difference::zero) return;
            if (offset >= static_cast<std::ptrdiff_t>(6 * nodes)) throw std::out_of_range("CUDA Yee offset");
            offset += static_cast<std::ptrdiff_t>(target % nodes);
            if (offset < 0 || Index(offset) >= 6 * nodes) throw std::out_of_range("CUDA Yee neighbour");
        };
        resolve(u.hi);
        resolve(u.lo);
        resolve(v.hi);
        resolve(v.lo);
        const bool cpml = u.a != 0 || v.a != 0;
        auto& group = groups[(target < 3 * nodes ? 2 : 0) + (separate && cpml)];
        group.push_back({target, cpml ? history : 0, scale, u, v});
        if (cpml) history += 2;
    }

    void prepare(FdtdResult& result, Index bins) override {
        if (result.fields.size() != nodes || data.ptr) throw std::invalid_argument("CUDA Yee mesh mismatch");
        if (wall_count) {
            std::sort(boundary_poses.begin(), boundary_poses.end(),
                      [](const auto& a, const auto& b) { return a.inward < b.inward; });
            std::vector<bool> active(3 * nodes);
            for (int g : {2, 3}) {
                for (auto& s : groups[g]) {
                    active[s.target] = true;
                    if (separate) continue;
                    const auto first = std::lower_bound(boundary_poses.begin(), boundary_poses.end(), s.target,
                        [](const auto& w, Index pos) { return w.inward < pos; });
                    s.first_wall = s.end_wall = first - boundary_poses.begin();
                    while (s.end_wall < wall_count && boundary_poses[s.end_wall].inward == s.target)
                        ++s.end_wall;
                }
            }
            for (const auto& w : boundary_poses)
                if (active[w.wall] || !active[w.inward]) throw std::invalid_argument("CUDA Mur edge conflict");
            walls.upload(boundary_poses);
        }
        dft = history + (separate ? wall_count : 0);
        if (bins > (planes.max_size() - dft) / 12) throw std::length_error("CUDA Yee transform");
        terms = 4 * bins;
        planes.resize(6 * nodes);
        const Index words = dft + 3 * terms;
        data.allocate(words);
        check(cudaMemset(data.ptr, 0, words * sizeof(double)));
        for (Index i = 0; i < groups.size(); ++i) updates[i].upload(groups[i]);
    }

    void advance(FdtdResult& result) override {
        const Index components = result.steps ? 3 : 6;
        for (Index c = 0; c < components; ++c)
            for (Index i = 0; i < nodes; ++i) planes[c * nodes + i] = result.fields[i][c];
        check(cudaMemcpy(data.ptr, planes.data(), components * nodes * sizeof(double), cudaMemcpyHostToDevice));
        auto boundary = [&](bool save) {
            if (!separate || !wall_count) return;
            mur<<<blocks(wall_count), lanes>>>(data.ptr, walls.ptr, wall_count, data.ptr + history, save);
            check(cudaGetLastError());
        };
        for (Index i = 0; i < groups.size(); ++i) {
            if (i == 2) boundary(true);
            const auto n = groups[i].size();
            if (!n) continue;
            curl<<<blocks(n), lanes>>>(data.ptr, updates[i].ptr, n, walls.ptr);
            check(cudaGetLastError());
        }
        boundary(false);
        check(cudaMemcpy(planes.data(), data.ptr, planes.size() * sizeof(double), cudaMemcpyDeviceToHost));
        for (Index c = 0; c < 6; ++c)
            for (Index i = 0; i < nodes; ++i) result.fields[i][c] = planes[c * nodes + i];
    }

    void accumulate(std::span<Phasors> samples) override {
        static_assert(sizeof(Phasors) == 4 * sizeof(double));
        if (samples.size() != terms / 4) throw std::invalid_argument("CUDA Yee bin mismatch");
        if (!terms) return;
        double* d = data.ptr + dft;
        check(cudaMemcpy(d, samples.data(), samples.size_bytes(), cudaMemcpyHostToDevice));
        accumulate_terms<<<blocks(terms), lanes>>>(d, terms);
        check(cudaGetLastError());
        check(cudaMemcpy(samples.data(), d + terms, samples.size_bytes(), cudaMemcpyDeviceToHost));
    }
};
}  // namespace

std::unique_ptr<detail::FieldKernel> cuda_yee(Index nodes, bool separate, std::span<const MurWall> walls) {
    return std::make_unique<Yee>(nodes, separate, walls);
}
}  // namespace kr::gpu::qual
