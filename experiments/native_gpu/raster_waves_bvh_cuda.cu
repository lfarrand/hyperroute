// SPDX-License-Identifier: AGPL-3.0-or-later
// Prepend #version 450 for glslang. Both backends use the same packed words,
// push parameters and stages. Dispatch in order with a storage barrier between
// stages (one stream on CUDA). All offsets and counts are in 32-bit words.
// p[0..4] = stage, invocation count, cell/pair count n, width, height.
// Stages 0..6 use pitch, stamp count, total shapes in p[5..7]. Planes
// of n words hold stamps, zone, parents, root ranks, IDs, row EDT, EDT,
// seeds, followed by height row counts and the packed shape records.
// Stages 7..8 use disk start, change flag, old and new distance offsets.
// Layout is count, static, rim, peak, blocker, two distance planes, CSR
// row offsets (absolute), destination/cost pairs, disk triples and flag.
// Stages 9..10 use obstacle offset, box offset, clearance. Pair flags
// precede query segments, obstacles and group bounds (four words each).
#ifdef __CUDACC__
#include <cuda_runtime.h>
using I64 = long long;
using U64 = unsigned long long;
#define FN __device__ __forceinline__
#define BUFFER uint *w,
#define PASS w,
#define READ(i) atomicAdd(w + i, 0u)
#define LINK(i, a, b) atomicCAS(w + i, a, b)
#define CHANGED(i) atomicExch(w + (i), 1u)
struct Params {
    uint words[12];
};
#else
#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require
#define I64 int64_t
#define U64 uint64_t
#define FN
#define BUFFER
#define PASS
#define READ(i) atomicAdd(w[i], 0u)
#define LINK(i, a, b) atomicCompSwap(w[i], a, b)
#define CHANGED(i) atomicExchange(w[i], 1u)
layout(local_size_x = 64) in;
layout(std430, binding = 0) buffer Data { uint w[]; };
layout(push_constant) uniform Params { uint p[12]; };
#endif

// Four 32x32 products. Carry into the high limb includes both middle products.
FN U64 highProduct(U64 a, U64 b) {
    U64 lo = U64(uint(a)) * uint(b);
    U64 mid = (a >> 32) * uint(b) + (lo >> 32);
    U64 rest = U64(uint(a)) * (b >> 32) + uint(mid);
    return (a >> 32) * (b >> 32) + (mid >> 32) + (rest >> 32);
}

FN I64 length2(int x, int y) { return I64(x) * x + I64(y) * y; }

// Coordinates are strictly inside +/-2^30. Differences fit signed int,
// dot and determinant fit signed 64, but their squares need 128 bits.
FN bool contact(int dx, int dy, int x, int y, I64 det, uint r, bool closed) {
    I64 projection = I64(dx) * x + I64(dy) * y;
    I64 len = length2(dx, dy);
    U64 rr = U64(r) * r;
    if (projection <= 0 || projection >= len) {
        U64 d = U64(projection <= 0 ? length2(x, y) : length2(x - dx, y - dy));
        return d < rr || (closed && d == rr);
    }
    U64 area = U64(det < 0 ? -det : det);
    U64 a = highProduct(area, area), b = highProduct(rr, U64(len));
    if (a != b) return a < b;
    U64 lhs = area * area, rhs = rr * U64(len);
    return lhs < rhs || (closed && lhs == rhs);
}

// Record = test, effective radius, vertex count, xy pairs.
FN bool hit(BUFFER uint base, int x, int y) {
    uint test = w[base], r = w[base + 1], n = w[base + 2];
    bool inside = false;
    uint j = base + 3 + 2 * (n - 1);
    for (uint k = 0; k < n; ++k) {
        uint i = base + 3 + 2 * k;
        int ax = int(w[j]), ay = int(w[j + 1]), by = int(w[i + 1]);
        int dx = int(w[i]) - ax, dy = by - ay;
        I64 det = I64(dx) * (y - ay) - I64(dy) * (x - ax);
        if (test != 1 && contact(dx, dy, x - ax, y - ay, det, r, test == 2)) return true;
        if (n == 2) break;
        if ((ay > y) != (by > y) && (by > ay ? det > 0 : det < 0)) inside = !inside;
        j = i;
    }
    return inside;
}

// CAS only links a current root to a smaller index. Concurrent traversal
// uses atomic reads too. A failed link retries from the new ancestor.
FN uint rootOf(BUFFER uint base, uint a) {
    for (;;) {
        uint next = READ(base + a);
        if (next == a || next == 0xffffffffu) return next;
        a = next;
    }
}
FN void joinCells(BUFFER uint base, uint a, uint b) {
    for (;;) {
        a = rootOf(PASS base, a);
        b = rootOf(PASS base, b);
        if (a == b || a == 0xffffffffu || b == 0xffffffffu) return;
        uint hi = max(a, b);
        if (LINK(base + hi, hi, min(a, b)) == hi) return;
    }
}

FN int lower(BUFFER uint s, uint axis) { return min(int(w[s + axis]), int(w[s + axis + 2])); }
FN int upper(BUFFER uint s, uint axis) { return max(int(w[s + axis]), int(w[s + axis + 2])); }
FN int gap(BUFFER uint a, uint b, uint axis) {
    return max(0, max(lower(PASS a, axis) - upper(PASS b, axis), lower(PASS b, axis) - upper(PASS a, axis)));
}

#ifdef __CUDACC__
extern "C" __global__ void raster_waves_bvh(uint* w, Params args) {
    const uint* p = args.words;
    uint i = blockIdx.x * blockDim.x + threadIdx.x;
#else
void main() {
    uint i = gl_GlobalInvocationID.x;
#endif
    uint op = p[0], n = p[2], width = p[3], height = p[4];
    if (i >= p[1]) return;
    uint x = i % width, y = (i / width) % height;
    if (op == 0) {
        uint base = 8 * n + height;
        bool copper = false, zone = false;
        for (uint k = 0; k < p[7]; ++k) {
            bool yes = hit(PASS base, int(x * p[5]), int(y * p[5]));
            if (k < p[6])
                copper = copper || yes;
            else if (k == p[6])
                zone = yes;
            else
                zone = zone && !yes;
            base += 3 + 2 * w[base + 2];
        }
        w[i] = uint(copper);
        w[n + i] = uint(zone);
        w[2 * n + i] = zone && !copper ? i : 0xffffffffu;
    } else if (op == 1) {
        if (x > 0) joinCells(PASS 2 * n, i, i - 1);
        if (y > 0) joinCells(PASS 2 * n, i, i - width);
    } else if (op == 2) {
        // Prefix of row-major roots, first within a row, then across rows.
        uint count = 0;
        for (uint a = i * width; a < (i + 1) * width; ++a)
            if (w[2 * n + a] == a) w[3 * n + a] = count++;
        w[8 * n + i] = count;
    } else if (op == 3) {
        uint before = 0;
        for (uint j = 0; j < i; ++j)
            before += w[8 * n + j];
        for (uint a = i * width; a < (i + 1) * width; ++a)
            if (w[2 * n + a] == a) w[3 * n + a] += before;
    } else if (op == 4) {
        uint a = w[2 * n + i];
        if (a != 0xffffffffu) {
            while (a != w[2 * n + a])
                a = w[2 * n + a];
            a = w[3 * n + a];
        }
        w[4 * n + i] = a;
    } else if (op == 5) {
        // Separable min of squared offsets. No finite sentinel is added.
        uint best = 0xffffffffu;
        for (uint j = 0; j < width; ++j)
            if (w[7 * n + y * width + j] != 0) best = min(best, (x - j) * (x - j));
        w[5 * n + i] = best;
    } else if (op == 6) {
        uint best = 0xffffffffu;
        for (uint j = 0; j < height; ++j) {
            uint d = w[5 * n + j * width + x];
            if (d != 0xffffffffu) best = min(best, d + (y - j) * (y - j));
        }
        w[6 * n + i] = best;
    } else if (op == 7) {
        uint peak = 0;
        int blocker = -1;
        for (uint j = p[5]; j < p[6]; j += 3) {
            int yy = int(y) + int(w[j]);
            for (int xx = int(x) + int(w[j + 1]); xx <= int(x) + int(w[j + 2]); ++xx) {
                if (xx < 0 || yy < 0 || xx >= int(width) || yy >= int(height)) {
                    blocker = -2;
                    continue;
                }
                uint a = i - y * width - x + uint(yy) * width + uint(xx);
                peak = max(peak, w[a]);
                uint sc = w[n + a];
                int owner = int(sc & 0x0fffffffu);
                if ((sc & 0x10000000u) != 0 || owner == 0x0ffffffe)
                    blocker = -2;
                else if (owner != 0x0fffffff)
                    blocker = (blocker == -1 || blocker == owner) ? owner : -2;
            }
        }
        w[3 * n + i] = (w[i] != 0 || w[2 * n + i] != 0) ? peak : 0u;
        w[4 * n + i] = uint(blocker);
    } else if (op == 8) {
        // Synchronous reverse relaxation, destination legality encoded in CSR.
        uint old = w[p[7] + i], best = old;
        for (uint j = w[7 * n + i]; j < w[7 * n + i + 1]; j += 2) {
            uint d = w[p[7] + w[j]], cost = w[j + 1];
            if (d < 0xffffffffu - cost) best = min(best, d + cost);
        }
        w[p[8] + i] = best;
        if (best != old) CHANGED(p[6]);
    } else if (op == 9) {
        // One bounding box per consecutive group of 16 obstacles.
        uint start = i * 16, a = p[5] + 4 * start;
        for (uint axis = 0; axis < 2; ++axis) {
            int lo = lower(PASS a, axis), hi = upper(PASS a, axis);
            for (uint j = start + 1; j < min(start + 16, width); ++j) {
                lo = min(lo, lower(PASS p[5] + 4 * j, axis));
                hi = max(hi, upper(PASS p[5] + 4 * j, axis));
            }
            w[p[6] + 4 * i + axis] = uint(lo);
            w[p[6] + 4 * i + axis + 2] = uint(hi);
        }
    } else if (op == 10) {
        uint a = n + 4 * y, box = p[6] + 4 * (x / 16), b = p[5] + 4 * x;
        I64 rr = I64(p[7]) * p[7];
        bool possible = length2(gap(PASS a, box, 0), gap(PASS a, box, 1)) < rr;
        if (possible) possible = length2(gap(PASS a, b, 0), gap(PASS a, b, 1)) < rr;
        w[i] = uint(possible);
    }
}

#ifdef __CUDACC__
// Binary64 Jacobi step. Submit with disjoint previous and next vectors.
// As in the CPU fallback each CSR row has one nonzero diagonal.
extern "C" __global__ void jacobi_fp64(uint n, const uint* row, const uint* column, const double* value,
                                       const double* rhs, const double* previous, double* next) {
    uint i = blockIdx.x * blockDim.x + threadIdx.x;
    if (i >= n) return;
    double sum = rhs[i], diagonal = 0.0;
    for (uint j = row[i]; j < row[i + 1]; ++j) {
        if (column[j] == i)
            diagonal = value[j];
        else
            sum -= value[j] * previous[column[j]];
    }
    next[i] = sum / diagonal;
}
#endif
