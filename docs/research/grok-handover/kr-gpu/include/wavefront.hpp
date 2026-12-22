#pragma once

// Thin wavefront / SIMD abstraction for block stealing and queue compaction.
// Works for Metal (Apple Silicon SIMD-32) and HIP (RDNA wave32 / CDNA wave64).
//
// Usage in a persistent kernel:
//   auto wf = Wavefront::this_wavefront();
//   uint base = wf.steal_block(steal_index);   // claims warpSize items, broadcasts
//   uint idx  = base + wf.lane();
//   ...
//   wf.enqueue(next_frontier, next_size, node_id, wants_to_push);
//
// General exclusive scan (arbitrary integer contribution):
//   uint off = wf.exclusive_scan(contribution);
//   auto res = wf.exclusive_scan_and_total(contribution);  // res.exclusive, res.total
//
// Broadcast / reduction helpers:
//   T v = wf.broadcast(val, src_lane);
//   uint sum = wf.butterfly_reduce(val);

#if defined(__METAL_VERSION__) || defined(__METAL__)
#  define KR_METAL 1
#elif defined(__HIP_DEVICE_COMPILE__) || defined(__HIPCC__) || defined(__HIP_PLATFORM_AMD__)
#  define KR_HIP 1
#else
#  error "wavefront.hpp: unsupported platform (need Metal or HIP)"
#endif

namespace kr {

#if KR_METAL

struct Wavefront {
    uint lane_id;
    uint size;   // always 32 on Apple Silicon

    static Wavefront this_wavefront() {
        return { thread_index_in_simdgroup, 32u };
    }

    uint lane() const { return lane_id; }
    uint wave_size() const { return size; }
    bool is_first() const { return simd_is_first(); }

    template <typename T>
    T broadcast_first(T val) const {
        return simd_broadcast_first(val);
    }

    // Broadcast an arbitrary lane's value to all lanes in the SIMD group.
    template <typename T>
    T broadcast(T val, uint src_lane) const {
        return simd_shuffle(val, src_lane);
    }

    // Butterfly (XOR) reduction of an integer value across the SIMD group.
    // Returns the sum in every lane.
    uint butterfly_reduce(uint val) const {
        #pragma unroll
        for (uint offset = size / 2; offset > 0; offset >>= 1)
            val += simd_shuffle_xor(val, offset);
        return val;
    }


    // General exclusive prefix sum for arbitrary integer contributions.
    // Metal provides a native hardware path.
    uint exclusive_scan(uint contribution) const {
        return simd_prefix_exclusive_sum(contribution);
    }

    // General exclusive prefix sum + group total for arbitrary integer contributions.
    // Returns {exclusive_offset, group_total}.
    struct ScanResult { uint exclusive; uint total; };
    ScanResult exclusive_scan_and_total(uint contribution) const {
        uint exclusive = simd_prefix_exclusive_sum(contribution);
        uint total     = simd_sum(contribution);
        return {exclusive, total};
    }


    // Claim a contiguous block of `size` work items. Returns the base index
    // for this wavefront (already broadcast). Caller adds lane() to get its index.
    uint steal_block(device atomic_uint* steal_index) const {
        uint base = 0;
        if (is_first()) {
            base = atomic_fetch_add_explicit(steal_index, size, memory_order_relaxed);
        }
        return broadcast_first(base);
    }

    // Compacted enqueue of nodes that want to push (binary specialization).
    // Only lanes with wants_to_push == true write; one atomic per wavefront.
    uint enqueue(device atomic_uint* frontier,
                 device atomic_uint* queue_size,
                 uint node_id,
                 bool wants_to_push) const
    {
        uint contribution = wants_to_push ? 1u : 0u;
        uint local_offset = simd_prefix_exclusive_sum(contribution);
        uint group_total  = simd_sum(contribution);

        uint base = 0;
        if (group_total > 0 && is_first()) {
            base = atomic_fetch_add_explicit(queue_size, group_total, memory_order_relaxed);
        }
        base = broadcast_first(base);

        if (wants_to_push) {
            atomic_store_explicit(&frontier[base + local_offset], node_id, memory_order_relaxed);
        }
        return base + local_offset;
    }
};

#elif KR_HIP

struct Wavefront {
    int lane_id;
    int size;   // warpSize (32 on RDNA, 64 on CDNA)

    static Wavefront this_wavefront() {
        return { threadIdx.x % warpSize, warpSize };
    }

    int lane() const { return lane_id; }
    int wave_size() const { return size; }
    bool is_first() const { return lane_id == 0; }

    template <typename T>
    T broadcast_first(T val) const {
        // Use the non-sync form for maximum compatibility; switch to _sync if
        // the wavefront can be divergent.
        return __shfl(val, 0, size);
    }

    // Broadcast an arbitrary lane's value to all lanes in the wavefront.
    template <typename T>
    T broadcast(T val, int src_lane) const {
        return __shfl_sync(__activemask(), val, src_lane, size);
    }

    // Butterfly (XOR) reduction of an integer value across the wavefront.
    // Returns the sum in every lane.
    uint butterfly_reduce(uint val) const {
        const unsigned long long mask = __activemask();
        #pragma unroll
        for (int offset = size / 2; offset > 0; offset >>= 1)
            val += __shfl_xor_sync(mask, val, offset);
        return val;
    }


    // General exclusive prefix sum for arbitrary integer contributions.
    // Hillis–Steele inclusive scan + integer specialization (exclusive = inclusive - original).
    uint exclusive_scan(uint contribution) const {
        uint val = contribution;
        const int lane = lane_id;
        const unsigned long long mask = __activemask();

        #pragma unroll
        for (int offset = 1; offset < size; offset <<= 1) {
            uint other = __shfl_up_sync(mask, val, offset);
            if (lane >= offset)
                val += other;
        }
        // Integer specialization: exclusive = inclusive - original contribution
        return val - contribution;
    }

    // General exclusive prefix sum + group total for arbitrary integer contributions.
    // Returns {exclusive_offset, group_total}.
    struct ScanResult { uint exclusive; uint total; };
    ScanResult exclusive_scan_and_total(uint contribution) const {
        uint exclusive = exclusive_scan(contribution);
        // Last lane holds the inclusive sum; broadcast it
        uint inclusive_last = exclusive + contribution;
        uint total = __shfl_sync(__activemask(), inclusive_last, size - 1);
        return {exclusive, total};
    }


    uint steal_block(unsigned int* steal_index) const {
        uint base = 0;
        if (is_first()) {
            base = atomicAdd(steal_index, static_cast<unsigned int>(size));
        }
        return broadcast_first(base);
    }

    uint enqueue(unsigned int* frontier,
                 unsigned int* queue_size,
                 uint node_id,
                 bool wants_to_push) const
    {
        unsigned long long mask = __activemask();
        unsigned long long ballot = __ballot_sync(mask, wants_to_push ? 1 : 0);

        // Only the lower `size` bits matter on RDNA (wave32).
        uint group_total  = __popcll(ballot & ((1ull << size) - 1ull));
        uint local_offset = __popcll(ballot & ((1ull << lane_id) - 1ull));

        uint base = 0;
        if (group_total > 0 && is_first()) {
            base = atomicAdd(queue_size, group_total);
        }
        base = broadcast_first(base);

        if (wants_to_push) {
            frontier[base + local_offset] = node_id;
        }
        return base + local_offset;
    }
};

#endif

} // namespace kr

// Convenience aliases
using kr::Wavefront;
