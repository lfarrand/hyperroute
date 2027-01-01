// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#ifndef KR_SHADER
#include "kr/studio_rt_pathtracer.hpp"
#include <atomic>
#include <bit>
#include <thread>
#include <numeric>
#include <stdexcept>
#ifdef KR_STUDIO_VULKAN
#include <vulkan/vulkan.h>
#include <cstring>
#include <deque>
#endif
namespace kr::studio {
namespace {
using uint = std::uint32_t;
using std::exp, std::abs, std::max, std::min, std::sqrt, std::cos, std::sin, std::floor, std::clamp;
struct alignas(16) V {
    float x, y, z, w;
    V(float a = 0) : x(a), y(a), z(a), w(0) {}
    V(float a, float b, float c, float d = 0) : x(a), y(b), z(c), w(d) {}
    V(Float3 v) : V(v.x, v.y, v.z) {}
    operator Float3() const { return {x, y, z}; }
};
V operator+(V a, V b) {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}
V operator-(V a, V b) {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}
V operator-(V a) {
    return V(0) - a;
}
V operator*(V a, V b) {
    return {a.x * b.x, a.y * b.y, a.z * b.z};
}
V operator/(V a, float b) {
    return a * (1.f / b);
}
void operator+=(V& a, V b) {
    a = a + b;
}
float dot(V a, V b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
V cross(V a, V b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
float length(V a) {
    return sqrt(dot(a, a));
}
V normalize(V a) {
    return a / max(1e-20f, length(a));
}
uint reverseBits(uint x) {
    x = ((x & 0x55555555u) << 1) | ((x >> 1) & 0x55555555u);
    x = ((x & 0x33333333u) << 2) | ((x >> 2) & 0x33333333u);
    x = ((x & 0x0f0f0f0fu) << 4) | ((x >> 4) & 0x0f0f0f0fu);
    x = ((x & 0xff00ffu) << 8) | ((x >> 8) & 0xff00ffu);
    return (x << 16) | (x >> 16);
}
struct Hit {
    float t;
    uint id;
    float u, v;
};
struct Node {
    V lo, hi;
    uint start, count, left, right;
};
struct Tree {
    const std::vector<Triangle>& tris;
    std::vector<uint> order;
    std::vector<Node> nodes;
    explicit Tree(const std::vector<Triangle>& faces) : tris(faces), order(tris.size()) {
        std::iota(order.begin(), order.end(), 0u);
        build(0, static_cast<uint>(order.size()));
    }
    uint build(uint start, uint count) {
        Node n{V(1e30f), V(-1e30f), start, count, 0, 0};
        for (uint k = start; k < start + count; ++k) {
            auto& t = tris[order[k]];
            for (auto v : {t.a, t.b, t.c}) {
                n.lo = {min(n.lo.x, v.x), min(n.lo.y, v.y), min(n.lo.z, v.z)};
                n.hi = {max(n.hi.x, v.x), max(n.hi.y, v.y), max(n.hi.z, v.z)};
            }
        }
        if (count > 6) {
            V d = n.hi - n.lo;
            V axis = d.x >= max(d.y, d.z) ? V(1, 0, 0) : d.y >= d.z ? V(0, 1, 0) : V(0, 0, 1);
            auto key = [&](uint id) {
                auto& t = tris[id];
                return dot(V(t.a) + t.b + t.c, axis);
            };
            auto first = order.begin() + start;
            std::nth_element(first, first + count / 2, first + count,
                             [&](uint a, uint b) { return key(a) < key(b); });
            n.left = build(start, count / 2);
            n.right = build(start + count / 2, count - count / 2);
            n.count = 0;
        }
        nodes.push_back(n);
        return static_cast<uint>(nodes.size() - 1);
    }
    Hit trace(V o, V d, float limit) const {
        auto inv = [](float v) { return abs(v) > 1e-20f ? 1 / v : 1e20f; };
        V inverse{inv(d.x), inv(d.y), inv(d.z)};
        Hit hit{limit, ~0u, 0, 0};
        uint stack[64] = {uint(nodes.size() - 1)}, size = 1;
        while (size) {
            auto& n = nodes[stack[--size]];
            V a = (n.lo - o) * inverse, b = (n.hi - o) * inverse;
            if (max({.04f, min(a.x, b.x), min(a.y, b.y), min(a.z, b.z)}) >
                min({hit.t, max(a.x, b.x), max(a.y, b.y), max(a.z, b.z)}))
                continue;
            if (!n.count) {
                stack[size++] = n.left;
                stack[size++] = n.right;
                continue;
            }
            for (uint i = n.start; i < n.start + n.count; ++i) {
                auto& t = tris[order[i]];
                V e = V(t.b) - t.a, f = V(t.c) - t.a, h = cross(d, f), s = o - t.a, q = cross(s, e);
                float det = dot(e, h);
                if (abs(det) < 1e-12f) continue;
                float u = dot(s, h) / det, v = dot(d, q) / det, z = dot(f, q) / det;
                if (u >= 0 && v >= 0 && u + v <= 1 && z >= .04f && z < hit.t) hit = {z, order[i], u, v};
            }
        }
        return hit;
    }
};
#define REF(T) T&
#define V4 V
#else
#define V4 vec4
#endif

// std430 storage layout. The fourth component carries scalar parameters.
struct Lamp {
    V4 centre, u, v, power;
};
struct Params {
    uint width, height, seed, depth;
    uint nx, ny, lights, blades;
    V4 eye, forward, right, down;
    V4 grid, metal, mask[2], under[2], optics, stage, extent;
    Lamp boxes[8];
    uint directions[10 * 32];
};
#ifdef KR_METAL_SHADER
struct Kernel {
    constant Params& p;
    device const float4* normals;
    device const uint* texels;
    primitive_acceleration_structure scene;
    Hit closest(V o, V d, float limit) {
        intersector<triangle_data> tracer;
        tracer.assume_geometry_type(geometry_type::triangle);
        tracer.force_opacity(forced_opacity::opaque);
        auto h = tracer.intersect(ray(o, d, .04f, limit), scene);
        if (h.type == intersection_type::none) return {limit, 0xffffffffu, 0, 0};
        return {h.distance, h.primitive_id, h.triangle_barycentric_coord.x, h.triangle_barycentric_coord.y};
    }
#elif defined(KR_SHADER)
layout(std430, binding = 4) readonly buffer Parameters {
    Params p;
};
#else
struct Kernel {
    const Params& p;
    const V* normals;
    const uint* texels;
    const Tree* tree;
    Hit closest(V o, V d, float t) { return tree->trace(o, d, t); }
#endif

struct Primary {
    V o, d;
};
struct Material {
    V colour, n;
    float rough, metallic, coat, transmission, ior;
};
struct LightHit {
    V radiance;
    float t, pdf;
    uint id;
};
struct Eval {
    V value;
    float pdf;
};
uint hash32(uint x) {
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    return x ^ (x >> 16);
}
// Nested binary permutations. Each flip depends only on the more
// significant prefix. Later bounces use independently scrambled nets.
float sobol(uint index, uint dim, uint key) {
    uint bits = 0u, k = (dim % 10u) * 32u;
    for (; index != 0u; index >>= 1u, ++k)
        if ((index & 1u) != 0u) bits ^= p.directions[k];
    uint seed = hash32(key ^ hash32(dim + 1u));
    // Triangular (MSB first) Owen scrambling via reversed-bit permutations.
    uint x = reverseBits(bits);
    x ^= x * 0x3d20adeau;
    x += seed;
    x *= ((seed >> 16u) | 1u);
    x ^= x * 0x05526c56u;
    x ^= x * 0x53a22864u;
    return float(reverseBits(x) >> 8u) * (1.0f / 16777216.0f);
}
V xyz(V4 v) {
    return V(v.x, v.y, v.z);
}
Primary primary(uint pixel, uint pass) {
    uint key = hash32(pixel ^ p.seed);
    float x = float(pixel % p.width) + sobol(pass, 0u, key) - float(p.width) * 0.5f;
    float y = float(pixel / p.width) + sobol(pass, 1u, key) - float(p.height) * 0.5f;
    V shift = (xyz(p.right) * x + xyz(p.down) * y) * p.right.w;
    Primary r;
    r.o = xyz(p.eye);
    r.d = xyz(p.forward);
    if (p.down.w > 0.0f) {
        r.o += shift;
        return r;
    }
    V lens = V(0.0f);
    if (p.eye.w > 0.0f) {
        float u = sobol(pass, 2u, key), v = sobol(pass, 3u, key);
        float phi = 6.283185307f * u;
        float a = cos(phi), b = sin(phi);
        if (p.blades >= 3u) {
            float sector = u * float(p.blades), t = sector - floor(sector);
            float stepAngle = 6.283185307f / float(p.blades), theta = floor(sector) * stepAngle;
            a = (1.0f - t) * cos(theta) + t * cos(theta + stepAngle);
            b = (1.0f - t) * sin(theta) + t * sin(theta + stepAngle);
        }
        lens = (xyz(p.right) * a + xyz(p.down) * b) * (p.eye.w * sqrt(v));
    }
    r.o += lens;
    r.d = normalize((r.d + shift) * p.forward.w - lens);
    return r;
}
Material surface(V point, V geom, uint id) {
    Material m;
    m.n = geom;
    m.ior = p.optics.y;
    m.metallic = 0.0f;
    m.coat = 0.0f;
    m.transmission = 0.0f;
    m.colour = V(0.38f, 0.29f, 0.12f);
    m.rough = 0.64f;
    if (id == 3u) {
        m.colour = V(0.95f, 0.61f, 0.46f);
        m.metallic = 1.0f;
        m.rough = 0.32f;
    } else if (id == 2u) {
        float weave = sin((point.x + point.y) * 0.024f) * sin(point.z * 0.038f);
        m.colour = m.colour * (1.0f + 0.26f * weave);
        m.transmission = 0.18f;
    } else {
        uint x = uint(clamp((point.x - p.grid.x) * p.grid.z, 0.0f, float(p.nx - 1u)));
        uint y = uint(clamp((point.y - p.grid.y) * p.grid.z, 0.0f, float(p.ny - 1u)));
        uint i = (id * p.ny + y) * p.nx + x;
        uint t = texels[i];
        float dx = (float((t >> 16u) & 255u) - 128.0f) / 127.0f;
        float dy = (float(t >> 24u) - 128.0f) / 127.0f;
        m.n = normalize(V(dx, dy, geom.z * sqrt(max(0.001f, 1.0f - dx * dx - dy * dy))));
        if ((t & 8u) != 0u) {
            m.colour = V(0.85f, 0.84f, 0.78f);
            m.rough = 0.53f;
        } else if ((t & 3u) == 3u) {
            m.metallic = 1.0f;
            m.colour = xyz(p.metal);
            // Grain runs along the rolling direction of the foil.
            float grain = float(hash32(y * p.nx + x / 12u) & 255u) / 255.0f;
            float micro = float(hash32(i) & 255u) / 255.0f;
            m.rough = p.metal.w + 0.025f * (grain - 0.5f) + 0.015f * (micro - 0.5f);
        } else if ((t & 2u) == 0u) {
            m.colour = (t & 1u) != 0u ? xyz(p.under[id]) : xyz(p.mask[id]);
            m.rough = 0.57f;
            m.coat = p.optics.x;
        }
    }
    return m;
}
float sq(float x) {
    return x * x;
}
float fifth(float x) {
    return sq(sq(x)) * x;
}
float ggx(float nh, float rough) {
    float a2 = sq(sq(rough));
    return a2 / (3.141592654f * sq((1.0f - nh * nh) + nh * nh * a2));
}
float smith(float nv, float rough) {
    return (2.0f * nv) / (nv + sqrt(nv * nv + sq(sq(rough)) * (1.0f - nv * nv)));
}
float specChance(Material m, float nv) {
    return m.metallic > 0.0f ? 1.0f : min(0.95f, 0.12f + 0.83f * fifth(1.0f - nv));
}
// Return f * |n.l| and the complete mixture density, both in solid angle.
// Clearcoat replaces part of the broad dielectric interface. Diffuse
// transmission approximates scattering through the woven edge plies.
Eval evaluate(Material m, V v, V l) {
    float nv = clamp(dot(m.n, v), 0.0001f, 1.0f), nl = dot(m.n, l);
    float spec = specChance(m, nv);
    float diffuse = abs(nl) * 0.318309886f * (nl > 0.0f ? 1.0f - m.transmission : m.transmission);
    Eval e;
    e.pdf = (1.0f - spec) * diffuse;
    float base = sq((m.ior - 1.0f) / (m.ior + 1.0f));
    float fv = base + (1.0f - base) * fifth(1.0f - nv);
    e.value = m.colour * ((1.0f - m.metallic) * (1.0f - fv) * diffuse);
    if (nl <= 0.0f) return e;
    V h = normalize(l + v);
    float nh = clamp(dot(m.n, h), 0.0f, 1.0f), vh = clamp(dot(v, h), 0.00001f, 1.0f);
    float broad = ggx(nh, m.rough) * (1.0f - m.coat);
    float coat = ggx(nh, p.grid.w) * m.coat;
    float distribution =
        broad * smith(nv, m.rough) * smith(nl, m.rough) + coat * smith(nv, p.grid.w) * smith(nl, p.grid.w);
    V normalF = m.metallic > 0.0f ? m.colour : V(base);
    V fresnel = normalF + (V(1.0f) - normalF) * fifth(1.0f - vh);
    e.value += fresnel * (distribution / (4.0f * nv));
    e.pdf += spec * (broad + coat) * nh / (4.0f * vh);
    return e;
}
V around(V n, float phi, float z) {
    V tangent = normalize(cross(abs(n.z) < 0.9f ? V(0, 0, 1) : V(1, 0, 0), n));
    return (tangent * cos(phi) + cross(n, tangent) * sin(phi)) * sqrt(max(0.0f, 1.0f - z * z)) + n * z;
}
V scatter(Material m, V v, float choice, float u, float w) {
    float spec = specChance(m, dot(m.n, v)), phi = 6.283185307f * w;
    if (choice < spec) {
        float rough = choice < spec * m.coat ? p.grid.w : m.rough;
        V h = around(m.n, phi, sqrt((1.0f - u) / (1.0f - u + sq(sq(rough)) * u)));
        V l = h * (2.0f * dot(v, h)) - v;
        return dot(m.n, l) > 0.0f ? l : V(0.0f);
    }
    return around(m.n, phi, sqrt(u) * (choice - spec < (1.0f - spec) * m.transmission ? -1.0f : 1.0f));
}
LightHit emitter(V o, V d, bool camera) {
    LightHit hit;
    hit.id = p.lights;
    hit.t = 1e25f;
    float selectPdf = 1.0f / float(p.lights + 1u);
    hit.pdf = 0.0795774715f * selectPdf;
    // A cool gradient dome and a high-dynamic-range studio strip.
    float strip = sq(sq(sq(max(0.0f, 1.0f - abs(d.x + 0.42f * d.z))))) * max(0.0f, d.z);
    hit.radiance = p.optics.w > 0.0f
                       ? V(1.0f)
                       : (V(0.22f, 0.27f, 0.35f) * (1.0f + 0.6f * d.z) + V(3.5f, 3.2f, 2.8f) * strip) * p.optics.z;
    // Keep the softboxes out of the camera view. Keep their reflections.
    if (camera && p.stage.y > 0.0f) return hit;
    for (uint i = 0u; i < p.lights; ++i) {
        Lamp b = p.boxes[i];
        V u = xyz(b.u), v = xyz(b.v), delta = xyz(b.centre) - o, n = cross(u, v);
        float den = dot(d, n);
        if (abs(den) < 1e-10f) continue;
        float t = dot(delta, n) / den;
        if (t <= 0.04f || t >= hit.t) continue;
        V q = d * t - delta;
        if (abs(dot(q, u)) > dot(u, u) || abs(dot(q, v)) > dot(v, v)) continue;
        hit.t = t;
        hit.id = i;
        hit.radiance = xyz(b.power);
        hit.pdf = selectPdf * t * t / (4.0f * abs(den));
    }
    return hit;
}
// Integrate the ink over the full pixel. Keep the fractional periods at each end.
float inkIntegral(float x, float period, float ink) {
    float k = floor(x / period);
    return k * ink + min(ink, x - k * period);
}
float stripe(float x, float w, float period, float ink) {
    x += ink * .5f;
    return clamp((inkIntegral(x + w * .5f, period, ink) - inkIntegral(x - w * .5f, period, ink)) / w,
                 0.0f, 1.0f);
}
float wave(float x, float w, float frequency) {
    return sin(frequency * x) * exp(-.125f * sq(frequency * w));
}
Material tabletop(float x, float y, float w, float h, float side) {
    Material m;
    m.n = V(0, 0, side);
    m.ior = 1.5f;
    m.metallic = m.transmission = m.coat = 0.0f;
    if (p.stage.y == 1.0f) {
        float a = stripe(x, w, 5.0f, .09f), b = stripe(y, h, 5.0f, .09f);
        float c = stripe(x, w, 10.0f, .14f), e = stripe(y, h, 10.0f, .14f);
        float ticks = stripe(x, w, 1.0f, .075f) * stripe(y, h, 10.0f, 1.4f) +
                      stripe(y, h, 1.0f, .075f) * stripe(x, w, 10.0f, 1.4f);
        float value = 1.0f + 1.2f * (a + b - a * b) + 2.2f * (c + e - c * e) + .9f * ticks;
        if (p.stage.z > 0.0f) {
            // A small ring at the lower right corner of the board.
            float r = sqrt(sq(x - p.extent.z - 3.0f) + sq(y - p.extent.w - 3.0f));
            float width = max(w, h);
            value += 2.0f * max(0.0f, min(.25f, r - 1.0f + width * .5f) -
                                        max(0.0f, r - 1.0f - width * .5f)) / width;
        }
        m.colour = V(.023f, .045f, .05f) * (value / (1.0f + .000005f * (x * x + y * y)));
        m.rough = .77f + .035f * wave(x + y, w + h, 30.0f);
    } else if (p.stage.y == 2.0f) {
        m.colour = V(.48f, .5f, .52f) * (.95f + .05f * wave(y, h, 45.0f));
        m.rough = .33f + .06f * wave(y, h, 70.0f);
        m.metallic = 1.0f;
    } else if (p.stage.y == 3.0f) {
        m.colour = V(.22f, .094f, .039f) * (1.0f + .16f * wave(y + .7f * wave(x, w, .13f), h + .09f * w, 3.0f));
        m.rough = .44f;
    } else {
        m.colour = V(.58f, .59f, .62f);
        m.rough = .86f;
    }
    return m;
}
V path(uint pixel, uint pass, REF(V) albedo, REF(V) normal) {
    Primary ray = primary(pixel, pass);
    V o = ray.o, d = ray.d, weight = V(1.0f), sum = V(0.0f);
    float previous = 0.0f;
    uint key = hash32(pixel ^ p.seed);
    for (uint bounce = 0u; bounce <= p.depth; ++bounce) {
        LightHit light = emitter(o, d, bounce == 0u);
        Hit hit = closest(o, d, light.t);
        bool floorHit = false;
        if (p.stage.y > 0.0f && abs(d.z) > 1.e-5f) {
            float t = (p.stage.x - o.z) / d.z;
            floorHit = t > .04f && t < hit.t;
            if (floorHit) hit.t = t;
        }
        if (!floorHit && hit.id == 0xffffffffu) {
            float mis = bounce == 0u ? 1.0f : previous / (previous + light.pdf);
            return sum + weight * light.radiance * mis;
        }
        if (bounce == p.depth) break;
        V point = o + d * hit.t, v = -d;
        // Each face has five float4 records in binding 1. See render().
        uint k = floorHit ? 0u : 5u * hit.id;
        V4 data = normals[k];
        V geom = xyz(data);
        if (dot(geom, v) < 0.0f) geom = -geom;
        Material m;
        if (floorHit) {
            float x = (point.x - p.extent.x) * .001f, y = (point.y - p.extent.y) * .001f;
            float w = max(.0001f, .001f * p.right.w * (p.down.w > 0.0f ? 1.0f : hit.t) / abs(d.z));
            m = tabletop(x, y, w, w, d.z < 0.0f ? 1.0f : -1.0f);
            float gap = sq(max(abs(x) - p.extent.z, 0.0f)) + sq(max(abs(y) - p.extent.w, 0.0f));
            weight = weight * (1.0f - .24f * exp(-.12f * gap));
        } else if (data.w < 4.0f) {
            m = surface(point, geom, uint(data.w));
        } else {
            V4 a0 = normals[k + 1u], a1 = normals[k + 2u], a2 = normals[k + 3u];
            V n = xyz(a0) * (1.0f - hit.u - hit.v) + xyz(a1) * hit.u + xyz(a2) * hit.v;
            m.n = dot(n, n) > 1.e-20f ? normalize(n) : geom;
            if (dot(m.n, v) < 0.0f) m.n = -m.n;
            m.metallic = a0.w;
            m.rough = a1.w;
            m.coat = a2.w;
            m.ior = data.w - 4.0f;
            m.colour = xyz(normals[k + 4u]);
            m.transmission = normals[k + 4u].w;
        }
        if (!floorHit && dot(m.n, v) < 0.0001f) m.n = geom;
        if (bounce == 0u) {
            albedo += m.colour;
            normal += m.n;
        }
        uint dim = 4u + 6u * bounce;
        uint id = min(p.lights, uint(sobol(pass, dim, key) * float(p.lights + 1u)));
        float a = sobol(pass, dim + 1u, key) * 2.0f - 1.0f, b = sobol(pass, dim + 2u, key) * 2.0f - 1.0f;
        V l;
        if (id == p.lights)
            l = around(V(0, 0, 1), 3.141592654f * b, a);
        else {
            Lamp box = p.boxes[id];
            l = normalize(xyz(box.centre) + xyz(box.u) * a + xyz(box.v) * b - point);
        }
        LightHit direct = emitter(point, l, false);
        Eval e = evaluate(m, v, l);
        // Balance MIS: f*cos/p_light times p_light/(p_light+p_bsdf).
        if (id == direct.id && e.pdf > 0.0f && closest(point, l, direct.t).id == 0xffffffffu)
            sum += weight * direct.radiance * e.value / (direct.pdf + e.pdf);
        d = scatter(m, v, sobol(pass, dim + 3u, key), sobol(pass, dim + 4u, key), sobol(pass, dim + 5u, key));
        if (dot(d, d) < 0.5f) break;
        e = evaluate(m, v, d);
        if (e.pdf <= 0.0f) break;
        previous = e.pdf;
        weight = weight * e.value / e.pdf;
        o = point;
    }
    return sum;
}

#ifdef KR_METAL_SHADER
};
#elif !defined(KR_SHADER)
};
#undef V4
#undef REF
static_assert(sizeof(Params) == 32 + 13 * 16 + 8 * 64 + 1280);
void sampling(Params& p) {
    // Primitive polynomials (including the leading and constant bits)
    // and odd initial direction numerators for ten Sobol dimensions.
    constexpr uint poly[] = {1, 3, 7, 11, 13, 19, 25, 37, 41, 47};
    constexpr uint initial[][5] = {{},           {1},           {1, 3},           {1, 3, 1},       {1, 1, 1},
                                   {1, 1, 3, 3}, {1, 3, 5, 13}, {1, 1, 5, 5, 17}, {1, 1, 5, 5, 5}, {1, 1, 7, 11, 19}};
    for (uint d = 0; d < 10; ++d) {
        auto* v = p.directions + 32 * d;
        uint s = std::bit_width(poly[d]) - 1;
        for (uint i = 0; i < 32; ++i) {
            if (d == 0)
                v[i] = 1u << (31 - i);
            else if (i < s)
                v[i] = initial[d][i] << (31 - i);
            else {
                v[i] = v[i - s] ^ (v[i - s] >> s);
                for (uint j = 1; j < s; ++j)
                    if (poly[d] & (1u << (s - j))) v[i] ^= v[i - j];
            }
        }
    }
}
Params parameters(const Settings& s) {
    auto& c = s.camera;
    if (!s.width || !s.height || s.width > 16384 || s.height > 16384 || !s.spp || s.spp > (1u << 24) ||
        s.first_sample > (1u << 24) - s.spp || !s.bounces ||
        s.bounces > 32 || s.lights.size() > 8 ||
        !(s.ior >= 1 && s.ior <= 3 && s.clearcoat >= 0 && s.clearcoat <= 1 && s.dome >= 0 && c.focal_length_mm > 0 &&
          c.f_stop >= 0 && c.fov_deg >= 0 && c.fov_deg < 179 && c.ortho_width_um >= 0))
        throw std::invalid_argument("Invalid studio settings");
    Params p{};
    p.width = s.width;
    p.height = s.height;
    p.seed = s.seed;
    p.depth = s.bounces;
    p.blades = c.blades;
    p.eye = c.eye_um;
    p.forward = normalize(V(c.target_um) - p.eye);
    p.right = normalize(cross(p.forward, c.down));
    p.down = cross(p.right, p.forward);
    float slope = c.fov_deg > 0 ? 2 * std::tan(c.fov_deg * 0.00872664626f) : 36 / c.focal_length_mm;
    p.right.w = (c.ortho_width_um > 0 ? c.ortho_width_um : slope) / s.width;
    p.down.w = c.ortho_width_um;
    p.forward.w = c.focus_distance_um > 0 ? c.focus_distance_um
                                          : dot(V(c.focus_point_um.value_or(c.target_um)) - p.eye, p.forward);
    p.eye.w = c.f_stop > 0 ? (c.fov_deg > 0 ? 36 / slope : c.focal_length_mm) * 500 / c.f_stop : 0;
    if (!(length(p.down) > .99f && p.forward.w > 0 && std::isfinite(p.forward.w + p.right.w + p.eye.w + s.dome)))
        throw std::invalid_argument("Invalid camera or focal plane");
    p.stage = {s.floor_z, s.stage ? float(*s.stage) + 1 : 0, float(s.emblem), float(s.first_sample)};
    p.optics = {s.clearcoat, s.ior, s.dome, float(s.white_furnace)};
    if (!s.white_furnace)
        for (auto& l : s.lights) {
            V u = l.half_u_um, v = l.half_v_um;
            if (!(length(cross(u, v)) > 0 && abs(dot(u, v)) <= 1e-5f * length(u) * length(v)))
                throw std::invalid_argument("Invalid softbox");
            p.boxes[p.lights++] = {l.centre_um, u, v, l.radiance};
        }
    sampling(p);
    return p;
}
struct Sample {
    V rgb, albedo, normal;
};
static_assert(sizeof(Sample) == 48);
Frame resolve(const Settings& s, const Sample* data) {
    Frame f;
    size_t count = s.width * s.height;
    f.rgb.resize(count);
    f.albedo.resize(count);
    f.normal.resize(count);
    for (size_t i = 0; i < count; ++i) {
        f.rgb[i] = data[i].rgb / static_cast<float>(s.spp);
        f.albedo[i] = data[i].albedo / static_cast<float>(s.spp);
        f.normal[i] = normalize(data[i].normal);
    }
    return f;
}

#ifdef KR_STUDIO_VULKAN
template <typename T> T info(VkStructureType type) {
    T t{};
    t.sType = type;
    return t;
}
void check(VkResult result) {
    if (result != VK_SUCCESS) throw std::runtime_error("Studio Vulkan result " + std::to_string(result));
}
struct Buffer {
    VkBuffer handle{};
    VkDeviceMemory memory{};
    VkDeviceAddress address{};
    void* mapped{};
};
struct Device {
    VkInstance instance{};
    VkPhysicalDevice physical{};
    VkDevice device{};
    VkQueue queue{};
    VkCommandPool commands{};
    VkDescriptorSetLayout layout{};
    VkDescriptorPool pool{};
    VkPipelineLayout pipelineLayout{};
    VkPipeline pipeline{};
    VkShaderModule shader{};
    VkCommandBuffer cmd{};
    VkPhysicalDeviceMemoryProperties memory{};
    VkPhysicalDeviceProperties props{};
    uint alignment{};
    PFN_vkCreateAccelerationStructureKHR createAS{};
    PFN_vkDestroyAccelerationStructureKHR destroyAS{};
    PFN_vkGetAccelerationStructureBuildSizesKHR sizes{};
    PFN_vkCmdBuildAccelerationStructuresKHR buildAS{};
    PFN_vkGetAccelerationStructureDeviceAddressKHR addressAS{};
    std::deque<Buffer> buffers;
    VkAccelerationStructureKHR blas{}, tlas{};
    ~Device() {
        if (device) {
            vkDeviceWaitIdle(device);
            vkDestroyCommandPool(device, commands, nullptr);
            vkDestroyPipeline(device, pipeline, nullptr);
            vkDestroyShaderModule(device, shader, nullptr);
            vkDestroyPipelineLayout(device, pipelineLayout, nullptr);
            vkDestroyDescriptorPool(device, pool, nullptr);
            vkDestroyDescriptorSetLayout(device, layout, nullptr);
            if (tlas) destroyAS(device, tlas, nullptr);
            if (blas) destroyAS(device, blas, nullptr);
            for (auto& b : buffers) {
                if (b.mapped) vkUnmapMemory(device, b.memory);
                vkDestroyBuffer(device, b.handle, nullptr);
                vkFreeMemory(device, b.memory, nullptr);
            }
            vkDestroyDevice(device, nullptr);
        }
        vkDestroyInstance(instance, nullptr);
    }
    Device() = default;
    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;
    void open(const std::string& filter) {
        auto app = info<VkApplicationInfo>(VK_STRUCTURE_TYPE_APPLICATION_INFO);
        app.apiVersion = VK_API_VERSION_1_2;
        auto ci = info<VkInstanceCreateInfo>(VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO);
        ci.pApplicationInfo = &app;
        check(vkCreateInstance(&ci, nullptr, &instance));
        uint count = 0;
        check(vkEnumeratePhysicalDevices(instance, &count, nullptr));
        std::vector<VkPhysicalDevice> devices(count);
        check(vkEnumeratePhysicalDevices(instance, &count, devices.data()));
        uint family = 0;
        auto query =
            info<VkPhysicalDeviceRayQueryFeaturesKHR>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR);
        auto as = info<VkPhysicalDeviceAccelerationStructureFeaturesKHR>(
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR);
        auto addr = info<VkPhysicalDeviceBufferDeviceAddressFeatures>(
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES);
        auto features = info<VkPhysicalDeviceFeatures2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2);
        features.pNext = &query;
        query.pNext = &as;
        as.pNext = &addr;
        for (auto candidate : devices) {
            VkPhysicalDeviceProperties prop{};
            vkGetPhysicalDeviceProperties(candidate, &prop);
            if (prop.apiVersion < app.apiVersion ||
                std::string_view(prop.deviceName).find(filter) == std::string_view::npos)
                continue;
            vkGetPhysicalDeviceFeatures2(candidate, &features);
            if (prop.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU || !query.rayQuery || !as.accelerationStructure ||
                !addr.bufferDeviceAddress)
                continue;
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &count, nullptr);
            std::vector<VkQueueFamilyProperties> queues(count);
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &count, queues.data());
            for (uint i = 0; i < count; ++i)
                if (queues[i].queueFlags & VK_QUEUE_COMPUTE_BIT) {
                    if (!physical || prop.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
                        physical = candidate;
                        props = prop;
                        family = i;
                    }
                    break;
                }
        }
        if (!physical) throw std::runtime_error("No matching Vulkan ray query device");
        auto asp = info<VkPhysicalDeviceAccelerationStructurePropertiesKHR>(
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR);
        auto properties = info<VkPhysicalDeviceProperties2>(VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2);
        properties.pNext = &asp;
        vkGetPhysicalDeviceProperties2(physical, &properties);
        alignment = asp.minAccelerationStructureScratchOffsetAlignment;
        vkGetPhysicalDeviceMemoryProperties(physical, &memory);
        float priority = 1;
        auto q = info<VkDeviceQueueCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO);
        q.queueFamilyIndex = family;
        q.queueCount = 1;
        q.pQueuePriorities = &priority;
        const char* extensions[] = {VK_KHR_RAY_QUERY_EXTENSION_NAME, VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
                                    VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME};
        auto dc = info<VkDeviceCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO);
        as = info<VkPhysicalDeviceAccelerationStructureFeaturesKHR>(as.sType);
        addr = info<VkPhysicalDeviceBufferDeviceAddressFeatures>(addr.sType);
        as.pNext = &addr;
        query.rayQuery = as.accelerationStructure = addr.bufferDeviceAddress = VK_TRUE;
        dc.pNext = &query;
        dc.queueCreateInfoCount = 1;
        dc.pQueueCreateInfos = &q;
        dc.enabledExtensionCount = 3;
        dc.ppEnabledExtensionNames = extensions;
        check(vkCreateDevice(physical, &dc, nullptr, &device));
        vkGetDeviceQueue(device, family, 0, &queue);
#define LOAD(member, fn)                                                                                             \
    member = reinterpret_cast<PFN_##fn>(vkGetDeviceProcAddr(device, #fn));                                           \
    if (!member) throw std::runtime_error(#fn)
        LOAD(createAS, vkCreateAccelerationStructureKHR);
        LOAD(destroyAS, vkDestroyAccelerationStructureKHR);
        LOAD(sizes, vkGetAccelerationStructureBuildSizesKHR);
        LOAD(buildAS, vkCmdBuildAccelerationStructuresKHR);
        LOAD(addressAS, vkGetAccelerationStructureDeviceAddressKHR);
#undef LOAD
        auto cp = info<VkCommandPoolCreateInfo>(VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO);
        cp.queueFamilyIndex = family;
        cp.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        check(vkCreateCommandPool(device, &cp, nullptr, &commands));
        auto alloc = info<VkCommandBufferAllocateInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO);
        alloc.commandPool = commands;
        alloc.commandBufferCount = 1;
        check(vkAllocateCommandBuffers(device, &alloc, &cmd));
    }
    Buffer& buffer(size_t bytes, VkBufferUsageFlags usage, const void* data = nullptr, bool output = false) {
        auto& b = buffers.emplace_back();
        auto ci = info<VkBufferCreateInfo>(VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO);
        ci.size = bytes;
        ci.usage = usage | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
        check(vkCreateBuffer(device, &ci, nullptr, &b.handle));
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(device, b.handle, &req);
        VkMemoryPropertyFlags flags = (data || output)
                                          ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
                                          : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
        auto alloc = info<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
        auto ext = info<VkMemoryAllocateFlagsInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO);
        ext.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
        alloc.pNext = &ext;
        alloc.allocationSize = req.size;
        uint i = 0;
        for (; i < memory.memoryTypeCount; ++i)
            if ((req.memoryTypeBits & (1u << i)) && (memory.memoryTypes[i].propertyFlags & flags) == flags) break;
        if (i == memory.memoryTypeCount) throw std::runtime_error("Missing Vulkan buffer memory type");
        alloc.memoryTypeIndex = i;
        check(vkAllocateMemory(device, &alloc, nullptr, &b.memory));
        check(vkBindBufferMemory(device, b.handle, b.memory, 0));
        if (data || output) {
            check(vkMapMemory(device, b.memory, 0, bytes, 0, &b.mapped));
            if (data) std::memcpy(b.mapped, data, bytes);
        }
        auto address = info<VkBufferDeviceAddressInfo>(VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO);
        address.buffer = b.handle;
        b.address = vkGetBufferDeviceAddress(device, &address);
        return b;
    }
    void begin() {
        auto start = info<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
        start.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        check(vkBeginCommandBuffer(cmd, &start));
    }
    void submit() {
        auto si = info<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cmd;
        check(vkEndCommandBuffer(cmd));
        check(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE));
        check(vkQueueWaitIdle(queue));
    }
    void build(VkAccelerationStructureKHR& object, VkAccelerationStructureGeometryKHR& geom, uint count) {
        auto bi = info<VkAccelerationStructureBuildGeometryInfoKHR>(
            VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR);
        bi.type = geom.geometryType == VK_GEOMETRY_TYPE_TRIANGLES_KHR
                      ? VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR
                      : VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
        bi.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
        bi.geometryCount = 1;
        bi.pGeometries = &geom;
        auto sz = info<VkAccelerationStructureBuildSizesInfoKHR>(
            VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR);
        sizes(device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &bi, &count, &sz);
        auto ci =
            info<VkAccelerationStructureCreateInfoKHR>(VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR);
        ci.type = bi.type;
        ci.size = sz.accelerationStructureSize;
        ci.buffer = buffer(ci.size, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR).handle;
        check(createAS(device, &ci, nullptr, &object));
        bi.dstAccelerationStructure = object;
        auto scratch = buffer(sz.buildScratchSize + alignment, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT).address;
        bi.scratchData.deviceAddress = (scratch + alignment - 1) / alignment * alignment;
        VkAccelerationStructureBuildRangeInfoKHR range{count, 0, 0, 0};
        const auto* ranges = &range;
        buildAS(cmd, 1, &bi, &ranges);
        auto barrier = info<VkMemoryBarrier>(VK_STRUCTURE_TYPE_MEMORY_BARRIER);
        barrier.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
        barrier.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                             VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR |
                                 VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             0, 1, &barrier, 0, nullptr, 0, nullptr);
    }
    void geometry(const std::vector<Triangle>& faces) {
        std::vector<Float3> vertices;
        for (auto& t : faces)
            vertices.insert(vertices.end(), {t.a, t.b, t.c});
        constexpr auto usage = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
        auto g = info<VkAccelerationStructureGeometryKHR>(VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR);
        g.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
        g.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
        auto& tri = g.geometry.triangles;
        tri = info<VkAccelerationStructureGeometryTrianglesDataKHR>(
            VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR);
        tri.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
        tri.vertexStride = sizeof(Float3);
        tri.vertexData.deviceAddress = buffer(vertices.size() * sizeof(Float3), usage, vertices.data()).address;
        tri.maxVertex = static_cast<uint>(vertices.size() - 1);
        tri.indexType = VK_INDEX_TYPE_NONE_KHR;
        begin();
        build(blas, g, static_cast<uint>(faces.size()));
        auto ai = info<VkAccelerationStructureDeviceAddressInfoKHR>(
            VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR);
        ai.accelerationStructure = blas;
        VkAccelerationStructureInstanceKHR inst{};
        inst.transform.matrix[0][0] = inst.transform.matrix[1][1] = inst.transform.matrix[2][2] = 1;
        inst.mask = 255;
        inst.accelerationStructureReference = addressAS(device, &ai);
        g.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
        auto& instances = g.geometry.instances;
        instances = info<VkAccelerationStructureGeometryInstancesDataKHR>(
            VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR);
        instances.data.deviceAddress = buffer(sizeof(inst), usage, &inst).address;
        build(tlas, g, 1);
        submit();
    }
    VkDescriptorSet setup(const Settings& settings, const std::array<Buffer*, 4>& inputs) {
        auto sc = info<VkShaderModuleCreateInfo>(VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO);
        sc.codeSize = settings.spirv.size_bytes();
        sc.pCode = settings.spirv.data();
        check(vkCreateShaderModule(device, &sc, nullptr, &shader));
        constexpr auto stage = VK_SHADER_STAGE_COMPUTE_BIT;
        constexpr auto storage = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                       accel = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
        VkDescriptorSetLayoutBinding bindings[5]{};
        for (uint i = 0; i < 5; ++i)
            bindings[i] = {i, i ? storage : accel, 1, stage, nullptr};
        auto ds = info<VkDescriptorSetLayoutCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
        ds.bindingCount = 5;
        ds.pBindings = bindings;
        check(vkCreateDescriptorSetLayout(device, &ds, nullptr, &layout));
        VkPushConstantRange range{stage, 0, 8};
        auto pl = info<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
        pl.setLayoutCount = 1;
        pl.pSetLayouts = &layout;
        pl.pushConstantRangeCount = 1;
        pl.pPushConstantRanges = &range;
        check(vkCreatePipelineLayout(device, &pl, nullptr, &pipelineLayout));
        auto cp = info<VkComputePipelineCreateInfo>(VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO);
        cp.stage = info<VkPipelineShaderStageCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO);
        cp.stage.stage = stage;
        cp.stage.module = shader;
        cp.stage.pName = "main";
        cp.layout = pipelineLayout;
        check(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &cp, nullptr, &pipeline));
        VkDescriptorPoolSize slots[] = {{accel, 1}, {storage, 4}};
        auto dp = info<VkDescriptorPoolCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO);
        dp.maxSets = 1;
        dp.poolSizeCount = 2;
        dp.pPoolSizes = slots;
        check(vkCreateDescriptorPool(device, &dp, nullptr, &pool));
        auto alloc = info<VkDescriptorSetAllocateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO);
        alloc.descriptorPool = pool;
        alloc.descriptorSetCount = 1;
        alloc.pSetLayouts = &layout;
        VkDescriptorSet set{};
        check(vkAllocateDescriptorSets(device, &alloc, &set));
        auto as = info<VkWriteDescriptorSetAccelerationStructureKHR>(
            VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR);
        as.accelerationStructureCount = 1;
        as.pAccelerationStructures = &tlas;
        for (uint i = 0; i < 5; ++i) {
            auto write = info<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
            write.dstSet = set;
            write.dstBinding = i;
            write.descriptorCount = 1;
            write.descriptorType = bindings[i].descriptorType;
            VkDescriptorBufferInfo desc{};
            if (i) {
                desc = {inputs[i - 1]->handle, 0, VK_WHOLE_SIZE};
                write.pBufferInfo = &desc;
            } else
                write.pNext = &as;
            vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
        }
        return set;
    }
    Frame run(const Board& b, const Settings& s, const Params& p, const std::vector<V>& normals,
              const std::vector<Triangle>& faces) {
        if (s.spirv.size() < 5 || s.spirv.front() != 0x07230203u)
            throw std::invalid_argument("Missing or invalid studio SPIR-V");
        open(s.device);
        geometry(faces);
        auto storage = [&](size_t bytes, const void* data) {
            if (bytes > props.limits.maxStorageBufferRange)
                throw std::length_error("Studio buffer exceeds device range");
            return &buffer(bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, data, !data);
        };
        auto output = storage(sizeof(Sample) * s.width * s.height, nullptr);
        auto set =
            setup(s, {storage(normals.size() * sizeof(V), normals.data()),
                      storage(b.texels.size() * sizeof(uint), b.texels.data()), output, storage(sizeof(p), &p)});
        for (uint pass = 0; pass < s.spp; pass += 16) {
            if (s.cancelled && s.cancelled()) return {};
            begin();
            auto barrier = info<VkMemoryBarrier>(VK_STRUCTURE_TYPE_MEMORY_BARRIER);
            barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0,
                                 1, &barrier, 0, nullptr, 0, nullptr);
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipelineLayout, 0, 1, &set, 0, nullptr);
            uint batch[] = {pass, min(16u, s.spp - pass)};
            vkCmdPushConstants(cmd, pipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 8, batch);
            vkCmdDispatch(cmd, (s.width + 7) / 8, (s.height + 7) / 8, 1);
            barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1,
                                 &barrier, 0, nullptr, 0, nullptr);
            submit();
        }
        auto frame = resolve(s, static_cast<const Sample*>(output->mapped));
        frame.device = props.deviceName;
        frame.used_gpu = true;
        return frame;
    }
};
#endif
} // namespace
Ray camera_ray(const Settings& s, unsigned pixel, unsigned pass) {
    auto p = parameters(s);
    auto r = Kernel{p, nullptr, nullptr, nullptr}.primary(pixel, pass);
    return {r.o, r.d};
}
Settings studio_setup(const Board& b, unsigned width, unsigned height) {
    Settings s;
    s.width = width;
    s.height = height;
    auto box = b.bounds;
    float cx = static_cast<float>((box.x0 + box.x1) / 2), cy = static_cast<float>((box.y0 + box.y1) / 2);
    float w = static_cast<float>(box.x1 - box.x0), h = static_cast<float>(box.y1 - box.y0);
    bool portrait = h > w && width > height;
    float scale = max(portrait ? h : w, (portrait ? w : h) * width / max(1u, height));
    s.camera.target_um = {cx, cy, 0};
    s.camera.eye_um = {cx + (portrait ? .59f : 0.f) * scale, cy + (portrait ? 0.f : .59f) * scale, 1.52f * scale};
    if (portrait) s.camera.down = {1, 0, 0};
    s.lights = {{{cx - .45f * scale, cy - .32f * scale, .8f * scale},
                 {.38f * scale, 0, 0},
                 {0, .29f * scale, 0},
                 {6, 5.7f, 5}},
                {{cx + .68f * scale, cy, .56f * scale}, {.12f * scale, 0, 0}, {0, .57f * scale, 0}, {3, 3.4f, 4}}};
    return s;
}
Frame render_pcb(const KiCadPcb& pcb, const Settings& s, const StudioModelRoots& roots) {
    return render(bake(pcb), s, studio_load_parts(pcb, roots));
}
Frame render(const Board& b, const Settings& s, const StudioParts& parts) {
    auto p = parameters(s);
    if (s.cancelled && s.cancelled()) return {};
    if (b.triangles.empty() || !b.width || !b.height || b.width > 4096 || b.height > 4096 ||
        b.texels.size() != 2ull * b.width * b.height || !(b.pitch_um > 0))
        throw std::invalid_argument("Invalid baked board");
    p.extent = {float((b.bounds.x0 + b.bounds.x1) * .5), float((b.bounds.y0 + b.bounds.y1) * .5),
                float((b.bounds.x1 - b.bounds.x0) * .0005), float((b.bounds.y1 - b.bounds.y0) * .0005)};
    p.nx = b.width;
    p.ny = b.height;
    p.grid = {float(b.bounds.x0), float(b.bounds.y0), float(1 / b.pitch_um),
              s.clearcoat_roughness.value_or(b.coat_roughness)};
    if (!(p.grid.w >= .08f && p.grid.w <= 1 && b.metal_roughness >= .08f && b.metal_roughness <= 1))
        throw std::invalid_argument("Invalid surface roughness");
    p.metal = b.metal_rgb;
    p.metal.w = b.metal_roughness;
    for (uint i = 0; i < 2; ++i) {
        p.mask[i] = b.mask_rgb[i];
        p.under[i] = b.masked_copper_rgb[i];
    }
    // Keep the primitive order identical in the tree, the BLAS and binding 1.
    std::vector<Triangle> combined;
    if (!parts.assembly.instances.empty()) {
        combined = b.triangles;
        // The bake stores pad relief in the texture. Move the two faces and the
        // barrel ends to the same copper planes as the installed components.
        for (auto& t : combined)
            for (auto v : {&t.a, &t.b, &t.c}) v->z += std::copysign(20.f, v->z);
    }
    const auto& faces = combined.empty() ? b.triangles : combined;
    std::vector<V> normals(5 * b.triangles.size());
    size_t k = 0;
    for (auto& t : faces) {
        V n = normalize(cross(V(t.b) - t.a, V(t.c) - t.a));
        n.w = float(t.surface);
        normals[k] = n;
        k += 5;
    }
    auto pack = [](Vec3 v, double w = 0) {
        return V(float(v.x), float(v.y), float(v.z), float(w));
    };
    for (size_t i = 0; i < parts.assembly.instances.size(); ++i) {
        const auto& inst = parts.assembly.instances[i];
        const auto& m = parts.materials.at(i);
        const auto& mesh = parts.assembly.prototypes.at(inst.prototype);
        studio_faces(mesh, inst.transform, [&](const StudioFace& face) {
            auto [a, b1, c] = face;
            V x = pack(a.position_um), y = pack(b1.position_um), z = pack(c.position_um);
            V n = normalize(cross(y - x, z - x));
            if (!(dot(n, n) > .5f)) return;
            combined.push_back({x, y, z, Surface::Edge});
            // Values 0 to 3 select board surfaces. Store the component IOR above that range.
            n.w = 4.f + float(m.ior);
            auto base = studio_math::add(m.base_rgb, studio_math::mul(m.subsurface_tint, .18));
            normals.insert(normals.end(), {n, pack(a.normal, m.metalness), pack(b1.normal, m.roughness),
                                           pack(c.normal, m.clearcoat), pack(base, m.transmission)});
        });
    }
    if (s.cancelled && s.cancelled()) return {};
    if (s.gpu) {
        Frame error;
#ifdef __APPLE__
        if (s.metal) {
            try {
                return metal_frame(s, faces, std::as_bytes(std::span(&p, 1)), std::as_bytes(std::span(normals)),
                                   std::as_bytes(std::span(b.texels)));
            } catch (const std::runtime_error& e) {
                error.error = e.what();
                return error;
            }
        }
#endif
#ifdef KR_STUDIO_VULKAN
        try {
            return Device{}.run(b, s, p, normals, faces);
        } catch (const std::exception& e) {
            error.error = e.what();
        }
#else
        error.error = "Studio Vulkan support disabled at build time";
#endif
        return error;
    }
    Tree tree(faces);
    Kernel kernel{p, normals.data(), b.texels.data(), &tree};
    std::vector<Sample> samples(s.width * s.height);
    // A single worker owns each pixel for all passes. Scheduling cannot
    // change floating-point accumulation order.
    std::atomic<uint> next{};
    auto rows = [&] {
        for (uint j = next++; j < s.height; j = next++) {
            for (uint i = j * s.width; i < (j + 1) * s.width; ++i) {
                if ((i & 31u) == 0 && s.cancelled && s.cancelled()) return;
                for (uint pass = 0; pass < s.spp; ++pass)
                    samples[i].rgb += kernel.path(i, s.first_sample + pass, samples[i].albedo, samples[i].normal);
            }
        }
    };
    {
        std::vector<std::jthread> workers;
        auto count = min({32u, s.threads ? s.threads : std::thread::hardware_concurrency(), s.height});
        for (uint i = 1; i < count; ++i)
            workers.emplace_back(rows);
        rows();
    }
    if (s.cancelled && s.cancelled()) return {};
    return resolve(s, samples.data());
}
} // namespace kr::studio

namespace kr {
StudioOptics studio_table(StudioStage stage, Vec2 xy, Vec2 footprint) {
    studio::Params params{};
    params.stage.y = float(stage) + 1;
    studio::Kernel kernel{params, nullptr, nullptr, nullptr};
    auto m = kernel.tabletop(float(xy.x), float(xy.y), std::max(.0001f, float(std::abs(footprint.x))),
                             std::max(.0001f, float(std::abs(footprint.y))), 1);
    auto result = studio_optics(m.metallic > 0 ? StudioSurface::Steel : StudioSurface::Nylon);
    result.base_rgb = {m.colour.x, m.colour.y, m.colour.z};
    result.roughness = m.rough;
    return result;
}
} // namespace kr
#endif
