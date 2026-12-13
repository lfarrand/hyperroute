// SPDX-License-Identifier: AGPL-3.0-or-later
#include <hip/hip_runtime.h>
#include "refill_input.hpp"
#include <chrono>
#include <iomanip>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>

namespace {
using Key = uint64_t;
using Count = uint32_t;
constexpr Count lanes = 64, bins = 65;
using Buckets = std::array<std::vector<Key>, bins>;
void check(hipError_t err) {
    if (err != hipSuccess) throw std::runtime_error(hipGetErrorString(err));
}
template<class T> struct Buffer {
    explicit Buffer(size_t n) : bytes(n * sizeof(T)) { check(hipMalloc(&data, bytes)); }
    Buffer(const Buffer&) = delete;
    Buffer& operator=(const Buffer&) = delete;
    ~Buffer() { if (data) (void)hipFree(data); }
    T* data = nullptr;
    size_t bytes;
};

__device__ Key reduce_min(Key* shared, Key value) {
    unsigned lane = threadIdx.x;
    shared[lane] = value;
    __syncthreads();
    for (unsigned step = lanes / 2; step; step /= 2) {
        if (lane < step && shared[lane + step] < shared[lane]) shared[lane] = shared[lane + step];
        __syncthreads();
    }
    return shared[0];
}
__global__ void tile_min(const Key* keys, Count n, Key* minima) {
    __shared__ Key shared[lanes];
    unsigned i = blockIdx.x * lanes + threadIdx.x;
    Key value = reduce_min(shared, i < n ? keys[i] : UINT64_MAX);
    if (threadIdx.x == 0) minima[blockIdx.x] = value;
}
__global__ void final_min(const Key* minima, Count groups, Key* pivot) {
    __shared__ Key shared[lanes];
    Key value = UINT64_MAX;
    for (unsigned i = threadIdx.x; i < groups; i += lanes)
        if (minima[i] < value) value = minima[i];
    value = reduce_min(shared, value);
    if (threadIdx.x == 0) *pivot = value;
}
__global__ void classify(const Key* keys, Count n, const Key* pivot, Count* tags, Count* offsets) {
    __shared__ Count local_bins[lanes], counts[bins];
    unsigned lane = threadIdx.x, group = blockIdx.x, i = group * lanes + lane;
    for (unsigned b = lane; b < bins; b += lanes) counts[b] = 0;
    unsigned bin = bins;
    if (i < n) {
        Key delta = keys[i] ^ *pivot;
        bin = delta ? 64 - __clzll(delta) : 0;
    }
    local_bins[lane] = bin;
    __syncthreads();
    if (i < n) {
        atomicAdd(&counts[bin], 1u);
        unsigned rank = 0;
        for (unsigned j = 0; j < lane; ++j) rank += local_bins[j] == bin;
        tags[i] = bin * lanes + rank;
    }
    __syncthreads();
    for (unsigned b = lane; b < bins; b += lanes) offsets[size_t(b) * gridDim.x + group] = counts[b];
}
__global__ void prefix(Count* offsets, Count groups, Count* totals) {
    __shared__ Count sums[lanes];
    unsigned lane = threadIdx.x, bin = blockIdx.x;
    unsigned width = (groups + lanes - 1) / lanes;
    unsigned begin = lane * width, end = min(begin + width, groups);
    Count* row = offsets + size_t(bin) * groups;
    Count sum = 0;
    for (unsigned i = begin; i < end; ++i) sum += row[i];
    sums[lane] = sum;
    __syncthreads();
    for (unsigned step = 1; step < lanes; step *= 2) {
        Count prev = lane >= step ? sums[lane - step] : 0;
        __syncthreads();
        sums[lane] += prev;
        __syncthreads();
    }
    if (lane == lanes - 1) totals[bin] = sums[lane];
    Count start = sums[lane] - sum;
    for (unsigned i = begin; i < end; ++i) {
        Count count = row[i];
        row[i] = start;
        start += count;
    }
}
__global__ void scatter(const Key* keys, Count n, const Count* tags, const Count* offsets,
                        const Count* totals, Key* out) {
    __shared__ Count base[bins];
    unsigned lane = threadIdx.x;
    for (unsigned b = lane; b < bins; b += lanes) {
        Count start = 0;
        for (unsigned k = 0; k < b; ++k) start += totals[k];
        base[b] = start;
    }
    __syncthreads();
    unsigned group = blockIdx.x, i = group * lanes + lane;
    if (i >= n) return;
    unsigned tag = tags[i], bin = tag / lanes;
    Count at = base[bin] + offsets[size_t(bin) * gridDim.x + group] + tag % lanes;
    if (at) out[at - 1] = keys[i];
}

Key cpu_refill(const std::vector<Key>& keys, Buckets& dest) {
    Key pivot = *std::min_element(keys.begin(), keys.end());
    bool skipped = false;
    for (Key k : keys) {
        if (!skipped && k == pivot) skipped = true;
        else dest[std::bit_width(k ^ pivot)].push_back(k);
    }
    return pivot;
}

class Session {
public:
    explicit Session(const char* file) : capture(refill::load(file)), n(static_cast<Count>(capture.keys.size())),
        groups(1 + (n - 1) / lanes), keys(n), minima(groups), pivot(1), output(size_t(n) + 1),
        tags(n), offsets(size_t(groups) * bins), totals(bins), flat(n - 1) {
        std::cout << "ready " << n << ' ' << capture.expected.minimum << std::endl;
    }
    void measure(const std::string& mode) {
        bool cpu = mode == "cpu", resident = mode == "resident";
        if (!cpu && !resident && mode != "staged") throw std::invalid_argument("unknown mode");
        for (auto& bucket : dest) bucket.clear();  // preserves capacity between trials
        if (!cpu) {
            check(hipMemset(output.data, 0xa5, output.bytes));
            if (resident) upload();
            else check(hipMemset(keys.data, 0, keys.bytes));
            check(hipDeviceSynchronize());
        }
        auto start = std::chrono::steady_clock::now();
        if (cpu) value = cpu_refill(capture.keys, dest);
        else {
            if (!resident) upload();
            tile_min<<<groups,lanes>>>(keys.data, n, minima.data);
            final_min<<<1,lanes>>>(minima.data, groups, pivot.data);
            classify<<<groups,lanes>>>(keys.data, n, pivot.data, tags.data, offsets.data);
            prefix<<<bins,lanes>>>(offsets.data, groups, totals.data);
            scatter<<<groups,lanes>>>(keys.data, n, tags.data, offsets.data, totals.data, output.data);
            check(hipGetLastError());
            check(hipDeviceSynchronize());
            if (!resident) {
                download();
                size_t begin = 0;
                for (unsigned b = 0; b < bins; ++b) {
                    if (counts[b] > flat.size() - begin) throw std::runtime_error("invalid device count");
                    dest[b].assign(flat.begin() + begin, flat.begin() + begin + counts[b]);
                    begin += counts[b];
                }
            }
        }
        double ms = std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        if (resident) download();
        if (value != capture.expected.minimum) throw std::runtime_error("incorrect popped key");
        if (!cpu) {
            Key guards[2];
            check(hipMemcpy(guards, output.data + n - 1, sizeof(guards), hipMemcpyDeviceToHost));
            if (counts != capture.expected.counts || flat != capture.expected.survivors ||
                guards[0] != 0xa5a5a5a5a5a5a5a5ull || guards[1] != guards[0])
                throw std::runtime_error("incorrect stable partition");
        }
        if (!resident) {
            size_t at = 0;
            for (unsigned b = 0; b < bins; ++b) {
                if (dest[b].size() != capture.expected.counts[b] ||
                    !std::equal(dest[b].begin(), dest[b].end(), capture.expected.survivors.begin()+at))
                    throw std::runtime_error("incorrect host buckets");
                at += dest[b].size();
            }
        }
        std::cout << "ok " << mode << ' ' << n << ' ' << std::setprecision(12) << ms << std::endl;
    }
private:
    refill::Capture capture;
    Count n, groups;
    Buffer<Key> keys, minima, pivot, output;
    Buffer<Count> tags, offsets, totals;
    std::vector<Key> flat;
    Buckets dest;
    Key value = 0;
    std::array<Count, bins> counts{};

    void upload() { check(hipMemcpy(keys.data, capture.keys.data(), keys.bytes, hipMemcpyHostToDevice)); }
    void download() {
        check(hipMemcpy(&value, pivot.data, sizeof(value), hipMemcpyDeviceToHost));
        check(hipMemcpy(counts.data(), totals.data, totals.bytes, hipMemcpyDeviceToHost));
        if (!counts[0]) throw std::runtime_error("missing popped minimum");
        --counts[0];
        if (!flat.empty()) check(hipMemcpy(flat.data(), output.data, flat.size() * sizeof(Key), hipMemcpyDeviceToHost));
    }
};
}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    try {
        int count = 0, ordinal = 0;
        check(hipGetDeviceCount(&count));
        hipDeviceProp_t device{};
        for (; ordinal < count; ++ordinal) {
            check(hipGetDeviceProperties(&device, ordinal));
            if (std::string_view(device.name) == "AMD Radeon RX 9070 XT") break;
        }
        if (ordinal == count) throw std::runtime_error("RX 9070 XT unavailable");
        check(hipSetDevice(ordinal));
        std::cout << "device " << device.name << std::endl;
        std::vector<std::unique_ptr<Session>> sessions;
        for (int i = 1; i < argc; ++i) sessions.push_back(std::make_unique<Session>(argv[i]));
        size_t index;
        std::string mode;
        while (std::cin >> index >> mode) sessions.at(index)->measure(mode);
        if (!std::cin.eof()) throw std::runtime_error("invalid trial command");
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
