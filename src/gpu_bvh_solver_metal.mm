// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gpu_bvh_solver_metal.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <stdexcept>

namespace kr::gpu::metal {
namespace {
// Squared lengths fit signed 64 bits. Compare area squared to length
// squared times radius squared as (high,low), including on hosts with
// no 128-bit integer type. Each partial product is 32 by 32 bits.
std::pair<uint64_t, uint64_t> product(uint64_t x, uint64_t y) {
    const uint64_t a = x >> 32, b = uint32_t(x), c = y >> 32, d = uint32_t(y);
    const uint64_t lo = b * d;
    const uint64_t middle = (lo >> 32) + uint32_t(a * d) + uint32_t(b * c);
    return {a * c + (a * d >> 32) + (b * c >> 32) + (middle >> 32), (middle << 32) | uint32_t(lo)};
}
struct Delta {
    int64_t x, y;
};
Delta operator-(Point a, Point b) { return {int64_t(a.x) - b.x, int64_t(a.y) - b.y}; }
int64_t dot(Delta a, Delta b) { return a.x * b.x + a.y * b.y; }
int64_t cross(Delta a, Delta b) { return a.x * b.y - a.y * b.x; }

bool near(Point p, Copper s, int64_t rr) {
    auto v = s.b - s.a, w = p - s.a;
    auto along = dot(w, v);
    if (along <= 0) return dot(w, w) < rr;
    if (along >= dot(v, v)) return dot(p - s.b, p - s.b) < rr;
    auto area = std::abs(cross(v, w));
    return product(area, area) < product(rr, dot(v, v));
}

bool violates(Copper a, Copper b, uint32_t clearance) {
    int64_t r = int64_t(a.radius) + b.radius + clearance;
    if (!r) return false;
    auto straddles = [](Copper s, Copper t) {
        auto d = s.b - s.a;
        auto u = cross(d, t.a - s.a), v = cross(d, t.b - s.a);
        return (u < 0 && v > 0) || (u > 0 && v < 0);
    };
    if (straddles(a, b) && straddles(b, a)) return true;
    return near(a.a, b, r * r) || near(a.b, b, r * r) || near(b.a, a, r * r) || near(b.b, a, r * r);
}

void validate(std::span<const Copper> group) {
    constexpr int limit = 1000000000;
    if (group.size() > UINT32_MAX) throw std::invalid_argument("too many segments");
    for (auto s : group)
        if (std::min({s.a.x, s.a.y, s.b.x, s.b.y}) < -limit || std::max({s.a.x, s.a.y, s.b.x, s.b.y}) > limit ||
            s.radius > limit)
            throw std::invalid_argument("copper outside exact nm range");
}

#ifdef KR_METAL_TABLES
using detail::Device;
constexpr auto filter_source = R"metal(
#include <metal_stdlib>
#include <metal_raytracing>
using namespace metal;
using namespace metal::raytracing;
kernel void candidates(primitive_acceleration_structure tree [[buffer(0)]],
                       device const float2* centres [[buffer(1)]],
                       device uint* bits [[buffer(2)]], constant uint& stride [[buffer(3)]],
                       uint i [[thread_position_in_grid]]) {
    ray r(float3(centres[i],-1.0f),float3(0,0,1),0,2);
    intersection_params params;
    params.assume_geometry_type(geometry_type::bounding_box);
    intersection_query<> q;
    q.reset(r,tree,params);
    // Never commit or shorten the ray. Visit every overlapping primitive.
    device uint* row = bits + size_t(i)*stride;
    while (q.next()) {
        uint j = q.get_candidate_primitive_id();
        row[j/32] |= 1u << (j%32);
    }
}
)metal";

// A vertical ray at each query midpoint tests overlap with boxes expanded
// by the largest query half-extent on each axis (rounded up), including width.
// This Minkowski sum contains every midpoint of a violating query. Convert
// only AFTER the integer expansion. Monotone rounding preserves containment,
// then one extra outward float step keeps the rounded midpoint in the interior
// even when a float ULP is much larger than one nanometre.
float bound(int64_t x, int sign) {
    return std::nextafter(float(x + sign), sign * std::numeric_limits<float>::infinity());
}

void filter(std::span<const Copper> copper, std::span<const Copper> queries, uint32_t nm, Clearance& out) {
    @autoreleasepool {
        Device d;
        if (!d.gpu.supportsRaytracing) throw std::runtime_error("Metal ray queries unavailable");
        auto pipeline = d.pipeline(filter_source, @"candidates");
        struct XY {
            float x, y;
        };
        auto centres = d.buffer(queries.size() * sizeof(XY));
        int64_t rx = 0, ry = 0;
        for (std::size_t i = 0; i < queries.size(); ++i) {
            auto [a, b, r] = queries[i];
            static_cast<XY*>(centres.contents)[i] = {float((a.x + b.x) / 2), float((a.y + b.y) / 2)};
            rx = std::max(rx, (std::abs((a - b).x) + 1) / 2 + r);
            ry = std::max(ry, (std::abs((a - b).y) + 1) / 2 + r);
        }
        struct Box {
            float lo[3], hi[3];
        };
        static_assert(sizeof(Box) == 24);
        auto boxes = d.buffer(copper.size() * sizeof(Box));
        for (std::size_t j = 0; j < copper.size(); ++j) {
            auto [a, b, r] = copper[j];
            int64_t x = rx + nm + r, y = ry + nm + r;
            static_cast<Box*>(boxes.contents)[j] = {
                {bound(std::min(a.x, b.x) - x, -1), bound(std::min(a.y, b.y) - y, -1), -0.5f},
                {bound(std::max(a.x, b.x) + x, 1), bound(std::max(a.y, b.y) + y, 1), 0.5f}};
        }

        auto geom = [MTLAccelerationStructureBoundingBoxGeometryDescriptor descriptor];
        geom.boundingBoxBuffer = boxes;
        geom.boundingBoxStride = sizeof(Box);
        geom.boundingBoxCount = copper.size();
        geom.opaque = NO;
        auto desc = [MTLPrimitiveAccelerationStructureDescriptor descriptor];
        desc.geometryDescriptors = @[ geom ];
        auto size = [d.gpu accelerationStructureSizesWithDescriptor:desc];
        auto tree = [d.gpu newAccelerationStructureWithSize:size.accelerationStructureSize];
        auto scratch = d.buffer(std::max<NSUInteger>(1, size.buildScratchBufferSize));
        auto cmd = [d.queue commandBuffer];
        auto builder = [cmd accelerationStructureCommandEncoder];
        if (!tree || !builder) throw std::runtime_error("Metal BVH allocation failed");
        [builder buildAccelerationStructure:tree descriptor:desc scratchBuffer:scratch scratchBufferOffset:0];
        [builder endEncoding];
        Device::finish(cmd);

        uint32_t stride = uint32_t((copper.size() + 31) / 32);
        // Each ray owns its row, so no atomics are needed.
        auto mask = d.buffer(queries.size() * stride * sizeof(uint32_t));
        std::fill_n(static_cast<uint32_t*>(mask.contents), queries.size() * stride, 0u);
        d.launch(pipeline, queries.size(), [&](auto enc) {
            [enc setAccelerationStructure:tree atBufferIndex:0];
            [enc setBuffer:centres offset:0 atIndex:1];
            [enc setBuffer:mask offset:0 atIndex:2];
            [enc setBytes:&stride length:sizeof(stride) atIndex:3];
        });
        const auto words = static_cast<const uint32_t*>(mask.contents);
        for (std::size_t i = 0; i < queries.size(); ++i)
            for (std::size_t k = 0; k < stride; ++k)
                for (auto bits = words[i * stride + k]; bits; bits &= bits - 1)
                    out.candidates.emplace_back(i, 32 * k + __builtin_ctz(bits));
        out.run = {"metal", d.gpu.name.UTF8String, {}};
    }
}
#endif
} // namespace

Clearance clearance(std::span<const Copper> copper, std::span<const Copper> queries, uint32_t nm, Mode mode) {
    validate(copper);
    validate(queries);
    if (nm > 1000000000) throw std::invalid_argument("clearance outside exact nm range");
    Clearance out;
    if (copper.empty() || queries.empty()) return out;
    if (mode != Mode::cpu) {
#ifdef KR_METAL_TABLES
        try {
            filter(copper, queries, nm, out);
        } catch (const std::runtime_error& e) {
            if (mode == Mode::required) throw;
            out.run.reason = e.what();
        }
#else
        out.run.reason = "Metal BVH not built";
        if (mode == Mode::required) throw std::runtime_error(out.run.reason);
#endif
    }
    if (out.run.backend == "cpu")
        for (uint32_t i = 0; i < queries.size(); ++i)
            for (uint32_t j = 0; j < copper.size(); ++j) out.candidates.emplace_back(i, j);
    for (auto [i, j] : out.candidates)
        if (violates(queries[i], copper[j], nm)) out.violations.emplace_back(i, j);
    return out;
}

namespace {
using Vector = std::vector<double>;

Vector diagonal(const System& a) {
    const auto n = a.rhs.size();
    if (!n || n > UINT32_MAX / 4 || a.row.size() != n + 1 || a.row.front() || a.row.back() != a.value.size() ||
        a.column.size() != a.value.size() || !std::is_sorted(a.row.begin(), a.row.end()))
        throw std::invalid_argument("invalid CSR offsets");
    Vector diag(n);
    for (std::size_t i = 0; i < n; ++i) {
        for (auto j = a.row[i]; j < a.row[i + 1]; ++j) {
            if (a.column[j] >= n || (j > a.row[i] && a.column[j] <= a.column[j - 1]) || !std::isfinite(a.value[j]))
                throw std::invalid_argument("invalid CSR entry");
            if (a.column[j] == i) diag[i] = a.value[j];
        }
        if (!(diag[i] > 0) || !std::isfinite(a.rhs[i])) throw std::invalid_argument("invalid conductance row");
    }
    return diag;
}

double norm(const Vector& x) {
    double n = 0;
    for (double v : x) n = std::hypot(n, v);
    return n;
}

void multiply(const System& a, const Vector& x, Vector& y) {
    for (std::size_t i = 0; i < x.size(); ++i) {
        double sum = 0;
        for (auto j = a.row[i]; j < a.row[i + 1]; ++j) sum += a.value[j] * x[a.column[j]];
        y[i] = sum;
    }
}

// Never certify with a recursive Krylov residual, even for CPU fallback.
bool residual(const System& a, Solution& result, Vector& r, double scale) {
    multiply(a, result.x, r);
    for (std::size_t i = 0; i < r.size(); ++i) r[i] = a.rhs[i] - r[i];
    result.relative_residual = norm(r) / scale;
    return result.relative_residual <= result.tolerance;
}

void cpu_solve(const System& a, const Vector& diag, Solution& result, double scale) {
    const auto n = diag.size();
    result.x.assign(n, 0);
    Vector r = a.rhs, p(n), ap(n), z(n);
    double old = 0;
    for (std::size_t step = 0; step < 4 * n + 32; ++step) {
        for (std::size_t i = 0; i < n; ++i) z[i] = r[i] / diag[i];
        double rho = std::inner_product(r.begin(), r.end(), z.begin(), 0.0);
        if (!(rho > 0)) break;
        for (std::size_t i = 0; i < n; ++i) p[i] = z[i] + (old ? rho / old * p[i] : 0);
        multiply(a, p, ap);
        double curvature = std::inner_product(p.begin(), p.end(), ap.begin(), 0.0);
        if (!(curvature > 0)) break;
        double alpha = rho / curvature;
        for (std::size_t i = 0; i < n; ++i) {
            result.x[i] += alpha * p[i];
            r[i] -= alpha * ap[i];
        }
        ++result.inner_iterations;
        old = rho;
        if (norm(r) / scale <= result.tolerance || (step + 1) % n == 0) {
            if (residual(a, result, r, scale)) return;
            old = 0;
        }
    }
    throw std::runtime_error("binary64 solver could not certify tolerance");
}

#ifdef KR_METAL_TABLES
// One threadgroup owns a correction. Grid-stride rows and a fixed binary
// reduction tree make the dot products independent of SIMD scheduling.
constexpr auto solver_source = R"metal(
#include <metal_stdlib>
using namespace metal;
float reduce_sum(float value, uint lane, threadgroup float* sums) {
    sums[lane] = value;
    threadgroup_barrier(mem_flags::mem_device | mem_flags::mem_threadgroup);
    for (uint offset=64; offset; offset/=2) {
        if (lane<offset) sums[lane] += sums[lane+offset];
        threadgroup_barrier(mem_flags::mem_threadgroup);
    }
    float total = sums[0];
    threadgroup_barrier(mem_flags::mem_threadgroup);
    return total;
}

kernel void pcg(device const uint* row, device const uint* column, device const float* value,
                device const float* diag, device float* r, device float* dx,
                device float* work, device uint* count, constant uint& n,
                uint t [[thread_index_in_threadgroup]]) {
    threadgroup float sums[128];
    device float* p = work;
    device float* ap = work+n;
    float sum=0;
    for (uint i=t; i<n; i+=128) {
        dx[i]=0;
        p[i]=r[i]/diag[i];
        sum+=r[i]*p[i];
    }
    float rho=reduce_sum(sum,t,sums);
    float target=rho*1.e-6f;
    uint step=0;
    while (step<min(n,128u) && rho>target) {
        sum=0;
        for (uint i=t; i<n; i+=128) {
            float v=0;
            for (uint j=row[i]; j<row[i+1]; ++j) v+=value[j]*p[column[j]];
            ap[i]=v;
            sum+=p[i]*v;
        }
        float curvature=reduce_sum(sum,t,sums);
        if (!(curvature>0)) break;
        float alpha=rho/curvature;
        sum=0;
        for (uint i=t; i<n; i+=128) {
            dx[i]+=alpha*p[i];
            r[i]-=alpha*ap[i];
            sum+=r[i]*(r[i]/diag[i]);
        }
        float next=reduce_sum(sum,t,sums);
        float beta=next/rho;
        for (uint i=t; i<n; i+=128) p[i]=r[i]/diag[i]+beta*p[i];
        threadgroup_barrier(mem_flags::mem_device);
        rho=next;
        ++step;
    }
    if (!t) *count=step;
}
)metal";

bool refine(const System& a, const Vector& diag, Solution& result, double scale) {
    @autoreleasepool {
        Device d;
        result.device_name = d.gpu.name.UTF8String;
        auto state = d.pipeline(solver_source, @"pcg");
        if (state.maxTotalThreadsPerThreadgroup < 128) throw std::runtime_error("Metal PCG needs 128 lanes");
        auto upload = [&](const auto& data, auto sample) {
            using T = decltype(sample);
            auto b = d.buffer(data.size() * sizeof(T));
            std::copy(data.begin(), data.end(), static_cast<T*>(b.contents));
            return b;
        };
        auto rows = upload(a.row, uint32_t{}), cols = upload(a.column, uint32_t{});
        auto values = upload(a.value, float{}), diagonal = upload(diag, float{});
        uint32_t n = uint32_t(diag.size());
        auto rhs = d.buffer(n * sizeof(float)), dx = d.buffer(n * sizeof(float));
        auto work = d.buffer(2 * n * sizeof(float)), count = d.buffer(sizeof(uint32_t));
        Vector r = a.rhs;
        double previous = 1;
        for (unsigned pass = 0; pass < 12; ++pass) {
            // Normalize each correction before narrowing, including the last tiny residual.
            double magnitude = norm(r);
            for (uint32_t i = 0; i < n; ++i) static_cast<float*>(rhs.contents)[i] = float(r[i] / magnitude);
            d.launch(state, 128, [&](auto enc) {
                [enc setBuffer:rows offset:0 atIndex:0];
                [enc setBuffer:cols offset:0 atIndex:1];
                [enc setBuffer:values offset:0 atIndex:2];
                [enc setBuffer:diagonal offset:0 atIndex:3];
                [enc setBuffer:rhs offset:0 atIndex:4];
                [enc setBuffer:dx offset:0 atIndex:5];
                [enc setBuffer:work offset:0 atIndex:6];
                [enc setBuffer:count offset:0 atIndex:7];
                [enc setBytes:&n length:sizeof(n) atIndex:8];
            });
            result.inner_iterations += *static_cast<uint32_t*>(count.contents);
            ++result.outer_refinements;
            for (uint32_t i = 0; i < n; ++i) result.x[i] += magnitude * static_cast<float*>(dx.contents)[i];
            if (residual(a, result, r, scale)) return true;
            if (!(result.relative_residual < previous)) break;
            previous = result.relative_residual;
        }
        return false;
    }
}
#endif
} // namespace

Solution solve(const System& a, double tolerance, Mode mode) {
    if (!(tolerance > 0 && tolerance < 1)) throw std::invalid_argument("invalid residual tolerance");
    Vector diag = diagonal(a);
    Solution result;
    result.tolerance = tolerance;
    result.x.assign(diag.size(), 0);
    double scale = norm(a.rhs);
    if (!std::isfinite(scale)) throw std::invalid_argument("RHS norm overflow");
    if (!scale) return result;
    const auto [low, high] = std::minmax_element(diag.begin(), diag.end());
    if (mode != Mode::cpu) {
        // Diagonal spread is a lower bound on the SPD condition number.
        if (*low <= *high * std::numeric_limits<float>::epsilon() || *low < std::numeric_limits<float>::min() ||
            *high > std::numeric_limits<float>::max()) {
            result.reason = "unsafe FP32 diagonal range";
        } else {
#ifdef KR_METAL_TABLES
            try {
                if (refine(a, diag, result, scale)) {
                    result.backend = "metal";
                    result.precision = "fp32-metal+fp64-cpu-residual";
                    return result;
                }
                result.reason = "FP32 refinement stalled";
            } catch (const std::runtime_error& e) {
                if (mode == Mode::required) throw;
                result.reason = e.what();
            }
#else
            result.reason = "Metal solver not built";
            if (mode == Mode::required) throw std::runtime_error(result.reason);
#endif
        }
    }
    cpu_solve(a, diag, result, scale);
    return result;
}
} // namespace kr::gpu::metal
