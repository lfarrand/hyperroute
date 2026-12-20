#pragma once

// Portable wavefront / SIMD abstraction for zero-LDS block stealing,
// exclusive scans, reductions, and compacted enqueue.
//
// Primary targets:
//   - RDNA Wave32 (HIP, locked via -mwavefrontsize32 or Vulkan subgroup size control)
//   - Apple Silicon SIMD-32 (Metal)
//   - CPU AVX2 fallback (via cpu_simd.hpp specialization)
//
// All helpers are designed for fully inlined, zero-LDS execution.

#if defined(__METAL_VERSION__) || defined(__METAL__)
#  define KR_METAL 1
#elif defined(__HIP_DEVICE_COMPILE__) || defined(__HIPCC__) || defined(__HIP_PLATFORM_AMD__)
#  define KR_HIP 1
#elif defined(__CUDACC__)
#  define KR_CUDA 1
#else
// Host / CPU path
#  define KR_HOST 1
#endif

#include <cstdint>

namespace kr {

#if defined(KR_METAL)

struct Wavefront {
    uint32_t lane_id;
    uint32_t size;  // 32 on Apple Silicon

    static Wavefront this_wavefront() {
        return { static_cast<uint32_t>(thread_index_in_simdgroup), 32u };
    }

    uint32_t lane() const { return lane_id; }
    uint32_t wave_size() const { return size; }
    bool is_first() const { return simd_is_first(); }

    template <typename T>
    T broadcast(T val, uint32_t src_lane) const {
        return simd_shuffle(val, src_lane);
    }

    uint32_t butterfly_reduce(uint32_t val) const {
        #pragma unroll
        for (uint32_t offset = size / 2; offset > 0; offset >>= 1)
            val += simd_shuffle_xor(val, offset);
        return val;
    }

    uint32_t exclusive_scan(uint32_t contribution) const {
        return simd_prefix_exclusive_sum(contribution);
    }

    struct ScanResult { uint32_t exclusive; uint32_t total; };
    ScanResult exclusive_scan_and_total(uint32_t contribution) const {
        uint32_t exclusive = simd_prefix_exclusive_sum(contribution);
        uint32_t total     = simd_sum(contribution);
        return {exclusive, total};
    }

    uint32_t steal_block(device atomic_uint* steal_index) const {
        uint32_t base = 0;
        if (is_first())
            base = atomic_fetch_add_explicit(steal_index, size, memory_order_relaxed);
        return broadcast(base, 0);
    }

    uint32_t enqueue(device atomic_uint* frontier,
                     device atomic_uint* queue_size,
                     uint32_t node_id,
                     bool wants_to_push) const
    {
        uint32_t contribution = wants_to_push ? 1u : 0u;
        uint32_t local_offset = simd_prefix_exclusive_sum(contribution);
        uint32_t group_total  = simd_sum(contribution);

        uint32_t base = 0;
        if (group_total > 0 && is_first())
            base = atomic_fetch_add_explicit(queue_size, group_total, memory_order_relaxed);
        base = broadcast(base, 0);

        if (wants_to_push)
            atomic_store_explicit(&frontier[base + local_offset], node_id, memory_order_relaxed);
        return base + local_offset;
    }
};

#elif defined(KR_HIP) || defined(KR_CUDA)

struct Wavefront {
    int lane_id;
    int size;  // warpSize (prefer 32 on RDNA)

    static Wavefront this_wavefront() {
        return { static_cast<int>(threadIdx.x % warpSize), static_cast<int>(warpSize) };
    }

    int lane() const { return lane_id; }
    int wave_size() const { return size; }
    bool is_first() const { return lane_id == 0; }

    template <typename T>
    T broadcast(T val, int src_lane) const {
        return __shfl_sync(__activemask(), val, src_lane, size);
    }

    uint32_t butterfly_reduce(uint32_t val) const {
        const unsigned long long mask = __activemask();
        #pragma unroll
        for (int offset = size / 2; offset > 0; offset >>= 1)
            val += __shfl_xor_sync(mask, val, offset);
        return val;
    }

    uint32_t exclusive_scan(uint32_t contribution) const {
        uint32_t val = contribution;
        const int lane = lane_id;
        const unsigned long long mask = __activemask();
        #pragma unroll
        for (int offset = 1; offset < size; offset <<= 1) {
            uint32_t other = __shfl_up_sync(mask, val, offset);
            if (lane >= offset)
                val += other;
        }
        return val - contribution;
    }

    struct ScanResult { uint32_t exclusive; uint32_t total; };
    ScanResult exclusive_scan_and_total(uint32_t contribution) const {
        uint32_t exclusive = exclusive_scan(contribution);
        uint32_t inclusive_last = exclusive + contribution;
        uint32_t total = __shfl_sync(__activemask(), inclusive_last, size - 1);
        return {exclusive, total};
    }

    uint32_t steal_block(unsigned int* steal_index) const {
        uint32_t base = 0;
        if (is_first())
            base = atomicAdd(steal_index, static_cast<unsigned int>(size));
        return broadcast(base, 0);
    }

    uint32_t enqueue(unsigned int* frontier,
                     unsigned int* queue_size,
                     uint32_t node_id,
                     bool wants_to_push) const
    {
        unsigned long long mask = __activemask();
        unsigned long long ballot = __ballot_sync(mask, wants_to_push ? 1 : 0);
        uint32_t group_total  = __popcll(ballot & ((1ull << size) - 1ull));
        uint32_t local_offset = __popcll(ballot & ((1ull << lane_id) - 1ull));

        uint32_t base = 0;
        if (group_total > 0 && is_first())
            base = atomicAdd(queue_size, group_total);
        base = broadcast(base, 0);

        if (wants_to_push)
            frontier[base + local_offset] = node_id;
        return base + local_offset;
    }
};

#else  // KR_HOST — CPU scalar fallback (AVX path in cpu_simd.hpp)

struct Wavefront {
    // Host-side placeholder; real CPU path uses vectorized helpers in cpu_simd.hpp
    static Wavefront this_wavefront() { return {}; }
    int lane() const { return 0; }
    int wave_size() const { return 1; }
    bool is_first() const { return true; }

    template <typename T>
    T broadcast(T val, int) const { return val; }

    uint32_t butterfly_reduce(uint32_t val) const { return val; }
    uint32_t exclusive_scan(uint32_t contribution) const { return 0; }

    struct ScanResult { uint32_t exclusive; uint32_t total; };
    ScanResult exclusive_scan_and_total(uint32_t contribution) const {
        return {0, contribution};
    }
};

#endif

} // namespace kr
