// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gpu_wave_tables_hip.hpp"
#include "kr/gpu_bvh_solver_amd.hpp"
#include <hip/hip_runtime.h>
#include <algorithm>
#include <numeric>
#include <exception>
#include <stdexcept>

namespace kr::gpu::detail {
namespace {
void check(hipError_t e) {
    if (e != hipSuccess) throw std::runtime_error(std::string("HIP: ") + hipGetErrorString(e));
}
struct Device {
    int id = -1, previous{};
    std::string name;
    Device() {
        int count = 0;
        check(hipGetDeviceCount(&count));
        check(hipGetDevice(&previous));
        size_t best = 0;
        for (int i = 0; i < count; ++i) {
            hipDeviceProp_t p{};
            check(hipGetDeviceProperties(&p, i));
            if (!p.integrated && p.totalGlobalMem > best) {
                name = std::string(p.name) + " " + p.gcnArchName;
                id = i;
                best = p.totalGlobalMem;
            }
        }
        if (id < 0) throw std::runtime_error("HIP: no discrete device");
        check(hipSetDevice(id));
    }
    ~Device() { (void)hipSetDevice(previous); }
};
// On a failed enqueue, drain outstanding copies before their host buffers
// unwind. The normal path synchronizes explicitly and checks the status.
struct DrainOnFailure {
    hipStream_t stream;
    ~DrainOnFailure() {
        if (std::uncaught_exceptions()) (void)hipStreamSynchronize(stream);
    }
};
struct Stream {
    hipStream_t s{};
    Stream() { check(hipStreamCreateWithFlags(&s, hipStreamNonBlocking)); }
    ~Stream() {
        (void)hipStreamSynchronize(s);
        (void)hipStreamDestroy(s);
    }
};
template <class U> struct Buffer {
    U* p = nullptr;
    hipStream_t stream;
    Buffer(hipStream_t s, size_t n) : stream(s) {
        if (n) check(hipMallocAsync(reinterpret_cast<void**>(&p), n * sizeof(U), s));
    }
    Buffer(hipStream_t s, std::span<const U> input) : Buffer(s, input.size()) {
        if (p) check(hipMemcpyAsync(p, input.data(), input.size_bytes(), hipMemcpyHostToDevice, s));
    }
    Buffer(const Buffer&) = delete;
    ~Buffer() {
        if (p) (void)hipFreeAsync(p, stream);
    }
    void read(std::vector<U>& v) const {
        check(hipMemcpyAsync(v.data(), p, v.size() * sizeof(U), hipMemcpyDeviceToHost, stream));
    }
};
constexpr unsigned threads = 128;
unsigned blocks(size_t n) { return (n + threads - 1) / threads; }
__device__ unsigned index1d() { return blockIdx.x * blockDim.x + threadIdx.x; }

__global__ void pad(const uint32_t* cells, const uint16_t* counts, const uint8_t* rim, const WaveSpan* disk,
                    unsigned spans, unsigned w, unsigned h, const uint32_t* ids, unsigned n, uint32_t* blockers,
                    uint16_t* occupancy) {
    const auto k = index1d();
    if (k >= n) return;
    const unsigned i = ids[k], base = i / (w * h) * (w * h);
    const int64_t x = i % w, y = i / w % h;
    uint32_t owner = wave_free;
    uint16_t peak = 0;
    for (unsigned r = 0; r < spans; ++r) {
        const auto s = disk[r];
        const int64_t row = y + s.dy, left = x + s.left, right = x + s.right;
        if (row < 0 || row >= h || left < 0 || right >= w) owner = wave_blocked;
        if (row < 0 || row >= h) continue;
        for (int64_t col = left < 0 ? 0 : left; col <= right && col < w; ++col) {
            const auto j = base + row * w + col;
            if (counts[j] > peak) peak = counts[j];
            const auto sc = cells[j], net = sc & 0x0fffffffu;
            if ((sc & (1u << 28)) || net == 0x0ffffffe) owner = wave_blocked;
            if (net != 0x0fffffff) {
                if (owner == wave_free)
                    owner = net;
                else if (owner != net)
                    owner = wave_blocked;
            }
        }
    }
    blockers[k] = owner;
    occupancy[k] = (counts[i] || rim[i]) ? peak : 0;
}

// Jacobi relaxation reads only the previous iteration. With at most
// INT32_MAX vertices and 32-bit edge weights every finite sum fits.
__device__ void offer(uint64_t& best, uint64_t d, uint32_t price) {
    if (d != wave_infinity && d + price < best) best = d + price;
}
__global__ void relax(unsigned n, unsigned w, unsigned h, const uint8_t* legal, const uint32_t* prices,
                      const uint32_t* offsets, const WaveVia* vias, const uint64_t* prev, uint64_t* next,
                      unsigned* changed) {
    const unsigned u = index1d();
    if (u >= n) return;
    constexpr int dx[] = {1, 1, 0, -1, -1, -1, 0, 1}, dy[] = {0, 1, 1, 1, 0, -1, -1, -1};
    const unsigned layer = u / (w * h);
    uint64_t best = prev[u];
    for (unsigned d = 0; d < 8; ++d) {
        if (!(legal[u] & (1u << d))) continue;
        const int x = int(u % w) + dx[d], y = int(u / w % h) + dy[d];
        if (unsigned(x) < w && unsigned(y) < h)
            offer(best, prev[layer * w * h + y * w + x], prices[size_t(layer) * 8 + d]);
    }
    for (auto j = offsets[u]; j < offsets[u + 1]; ++j) offer(best, prev[vias[j].to], vias[j].cost);
    next[u] = best;
    if (changed && best != prev[u]) atomicExch(changed, 1u);
}
__global__ void gather(const uint64_t* dist, const uint32_t* ids, unsigned n, uint64_t* result) {
    const auto i = index1d();
    if (i < n) result[i] = dist[ids[i]];
}

struct Resident final : WaveDevice {
    Device device;
    Stream streams[2];
    Buffer<uint32_t> cells;
    Buffer<uint16_t> counts;
    unsigned w, h, n;
    explicit Resident(const FrozenWave& b)
        : cells(streams[0].s, b.cells), counts(streams[0].s, b.counts), w(b.width), h(b.height),
          n(b.cells.size()) {
        check(hipStreamSynchronize(streams[0].s));
        // Worker threads bind independently. Leave the submitter on its
        // original device for other router workloads between waves.
        check(hipSetDevice(device.previous));
    }
    ~Resident() override {
        (void)hipGetDevice(&device.previous);
        (void)hipSetDevice(device.id);
    }
    void run(unsigned slot, const WaveRequest& q, WaveResult& out) override {
        check(hipSetDevice(device.id));
        auto s = streams[slot].s;
        const unsigned k = out.indices.size();
        std::vector<uint64_t> initial(n, wave_infinity);
        for (auto g : q.goals) initial[g] = 0;
        std::vector<uint32_t> prices, offsets(size_t(n) + 1);
        for (auto& c : q.costs) prices.insert(prices.end(), c.begin(), c.end());
        auto vias = q.vias;
        std::sort(vias.begin(), vias.end(), [](auto a, auto b) { return a.from < b.from; });
        for (auto v : vias) ++offsets[v.from + 1];
        std::partial_sum(offsets.begin(), offsets.end(), offsets.begin());
        DrainOnFailure drain{s};
        Buffer<uint32_t> ids(s, out.indices), cost(s, prices), rows(s, offsets), flag(s, 1), owner(s, k);
        Buffer<uint16_t> peak(s, k);
        Buffer<uint8_t> rim(s, q.rim_conflict), legal(s, q.directions);
        Buffer<WaveSpan> disk(s, q.disk);
        Buffer<WaveVia> via(s, vias);
        Buffer<uint64_t> a(s, initial), b(s, n), result(s, k);
        pad<<<blocks(k), threads, 0, s>>>(cells.p, counts.p, rim.p, disk.p, q.disk.size(), w, h, ids.p, k,
                                          owner.p, peak.p);
        check(hipGetLastError());
        auto prev = a.p, next = b.p;
        for (unsigned step = 1; step < n; ++step) {
            const bool poll = step % 16 == 0 && step + 1 < n;
            if (poll) check(hipMemsetAsync(flag.p, 0, sizeof(unsigned), s));
            relax<<<blocks(n), threads, 0, s>>>(n, w, h, legal.p, cost.p, rows.p, via.p, prev, next,
                                                poll ? flag.p : nullptr);
            check(hipGetLastError());
            std::swap(prev, next);
            if (poll) {
                unsigned changed;
                check(hipMemcpyAsync(&changed, flag.p, sizeof(changed), hipMemcpyDeviceToHost, s));
                check(hipStreamSynchronize(s));
                out.control_bytes_read += sizeof(changed);
                if (!changed) break;
            }
        }
        gather<<<blocks(k), threads, 0, s>>>(prev, ids.p, k, result.p);
        check(hipGetLastError());
        out.blocker.resize(k);
        out.occupancy.resize(k);
        out.distance.resize(k);
        owner.read(out.blocker);
        peak.read(out.occupancy);
        result.read(out.distance);
        check(hipStreamSynchronize(s));
        out.table_bytes_read = uint64_t(k) * (sizeof(uint32_t) + sizeof(uint16_t) + sizeof(uint64_t));
        out.backend = "hip";
        out.device_name = device.name;
    }
};

__global__ void linear(unsigned n, double* out, double a, const double* u, double b, const double* v) {
    const auto i = index1d();
    if (i < n) out[i] = a * u[i] + b * v[i];
}
__global__ void jacobi(unsigned n, double* out, const double* u, const double* diag) {
    const auto i = index1d();
    if (i < n) out[i] = u[i] / diag[i];
}
__global__ void spmv(unsigned n, const uint32_t* row, const uint32_t* col, const double* val, double* out,
                     const double* u) {
    const auto i = index1d();
    if (i >= n) return;
    double sum = 0;
    for (auto j = row[i]; j < row[i + 1]; ++j) sum += val[j] * u[col[j]];
    out[i] = sum;
}
__global__ void products(unsigned n, const double* u, const double* v, double* partial) {
    __shared__ double lane[threads];
    const auto i = index1d(), t = threadIdx.x;
    lane[t] = i < n ? u[i] * v[i] : 0;
    for (unsigned step = threads / 2; step; step /= 2) {
        __syncthreads();
        if (t < step) lane[t] += lane[t + step];
    }
    if (!t) partial[blockIdx.x] = lane[0];
}
struct HipKrylov final : Krylov {
    Device device;
    Stream stream;
    const hipStream_t s = stream.s;
    unsigned n;
    Buffer<uint32_t> row, col;
    Buffer<double> val, diag, work, partial;
    std::vector<double> sums;
    double* ptr(VectorId id) { return work.p + size_t(id) * n; }
    HipKrylov(const AmdCsr& a, std::span<const double> rhs, std::span<const double> d)
        : n(rhs.size()), row(s, a.offsets), col(s, a.columns), val(s, a.values), diag(s, d),
          work(s, size_t(VectorCount) * n), partial(s, blocks(n)), sums(blocks(n)) {
        check(hipMemsetAsync(work.p, 0, size_t(VectorCount) * n * sizeof(double), s));
        for (auto id : {R, Shadow})
            check(hipMemcpyAsync(ptr(id), rhs.data(), rhs.size_bytes(), hipMemcpyHostToDevice, s));
        check(hipStreamSynchronize(s));
    }
    void combine(VectorId out, double a, VectorId u, double b, VectorId v) override {
        linear<<<blocks(n), threads, 0, s>>>(n, ptr(out), a, ptr(u), b, ptr(v));
        check(hipGetLastError());
    }
    void precondition(VectorId out, VectorId u) override {
        jacobi<<<blocks(n), threads, 0, s>>>(n, ptr(out), ptr(u), diag.p);
        check(hipGetLastError());
    }
    void multiply(VectorId out, VectorId u) override {
        spmv<<<blocks(n), threads, 0, s>>>(n, row.p, col.p, val.p, ptr(out), ptr(u));
        check(hipGetLastError());
    }
    double dot(VectorId u, VectorId v) override {
        products<<<blocks(n), threads, 0, s>>>(n, ptr(u), ptr(v), partial.p);
        check(hipGetLastError());
        DrainOnFailure drain{s};
        partial.read(sums);
        check(hipStreamSynchronize(s));
        return std::accumulate(sums.begin(), sums.end(), 0.0);
    }
    std::vector<double> solution() override {
        std::vector<double> x(n);
        DrainOnFailure drain{s};
        check(hipMemcpyAsync(x.data(), ptr(X), n * sizeof(double), hipMemcpyDeviceToHost, s));
        check(hipStreamSynchronize(s));
        return x;
    }
};
} // namespace
std::unique_ptr<WaveDevice> open_wave(const FrozenWave& b) { return std::make_unique<Resident>(b); }
std::unique_ptr<Krylov> open_solver(const AmdCsr& a, std::span<const double> rhs, std::span<const double> d,
                                    std::string& name) {
    auto op = std::make_unique<HipKrylov>(a, rhs, d);
    name = op->device.name;
    return op;
}
} // namespace kr::gpu::detail
