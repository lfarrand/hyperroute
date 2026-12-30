// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/studio_gpu_path_tracer.hpp"

#include "board_shapes.hpp"
#include "kr/gui_xray_view.hpp"
#include "kr/placement_io.hpp"

#include <cmath>
#include <exception>
#include <numbers>
#include <stdexcept>

namespace kr {
namespace {

using uint = std::uint32_t;
using Word = std::uint64_t;
struct alignas(16) V {
    float x, y, z, pad_ = 0;
};
V operator+(V a, V b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V operator-(V a, V b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V operator*(V a, V b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }
V operator*(V a, float b) { return {a.x * b, a.y * b, a.z * b}; }
float dot(V a, V b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V cross(V a, V b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
V normalize(V a) { return a * (1.0f / std::sqrt(dot(a, a))); }
using std::min, std::max, std::sqrt, std::cos, std::sin, std::floor, std::abs;
V min(V a, V b) { return {min(a.x, b.x), min(a.y, b.y), min(a.z, b.z)}; }
V max(V a, V b) { return {max(a.x, b.x), max(a.y, b.y), max(a.z, b.z)}; }

// Compile the same scalar expressions on both targets. Stringification
// precedes expansion of the address space qualifiers used by the shader.
// clang-format off
#define KR_DEVICE
#define KR_THREAD
#define KR_STUDIO_CODE(name, ...) __VA_ARGS__ [[maybe_unused]] constexpr char name[] = #__VA_ARGS__;

KR_STUDIO_CODE(layout_code,
struct Node {
    V lo, hi;
    uint skip, first, count, pad;
};
struct Triangle {
    V a, ab, ac, colour;
    float metalness, roughness;
    uint material, pad;
};
struct Params {
    V centre, right, down, eye;
    Word seed;
    uint width, height, pass, nodes;
    float scale, distance, aperture, focus, transmission, mat, up;
    uint pad0, pad1, pad2;
};
struct Hit {
    V normal;
    float t;
    uint index, pad0, pad1;
};
)

static_assert(sizeof(Node) == 48 && sizeof(Triangle) == 80 && sizeof(Params) == 128);

KR_STUDIO_CODE(trace_code,
float random01(KR_THREAD Word& state) {
    state += 0x9e3779b97f4a7c15ULL;
    Word z = state;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return float((z ^ (z >> 31)) >> 40) * 0x1p-24f;
}

V disk(KR_THREAD Word& state) {
    float r = random01(state);
    float a = 6.28318530718f * random01(state);
    return V{sqrt(r)*cos(a), sqrt(r)*sin(a), sqrt(1.0f-r)};
}

float inverse(float x) { return abs(x) < 1e-18f ? 1e18f : 1.0f/x; }

// Depth-first layout with an escape index for a missed subtree. No private
// traversal stack, no stack-depth limit and no recursion on the device.
Hit trace(KR_DEVICE const Node* nodes, KR_DEVICE const Triangle* tris,
          Params p, V o, V d) {
    Hit hit{V{0,0,p.up}, 1e25f, 0xffffffffu, 0, 0};
    if (d.z*p.up < 0) {
        float t = (p.mat-o.z)/d.z;
        if (t > 0.01f) hit.t = t;
    }
    V inv{inverse(d.x),inverse(d.y),inverse(d.z)};
    for (uint i = 0; i < p.nodes;) {
        Node n = nodes[i];
        V a = (n.lo-o)*inv, b = (n.hi-o)*inv;
        V lo = min(a,b), hi = max(a,b);
        float start = max(max(lo.x,lo.y),max(lo.z,0.01f));
        float end = min(min(hi.x,hi.y),min(hi.z,hit.t));
        if (start > end) {
            i = n.skip;
            continue;
        }
        ++i;
        for (uint j = n.first; j < n.first+n.count; ++j) {
            KR_DEVICE const Triangle& f = tris[j];
            V h = cross(d,f.ac);
            float det = dot(f.ab,h);
            if (abs(det) < 1e-8f) continue;
            V s = o-f.a;
            float u = dot(s,h)/det;
            if (u < 0 || u > 1) continue;
            V q = cross(s,f.ab);
            float v = dot(d,q)/det;
            if (v < 0 || u+v > 1) continue;
            float t = dot(f.ac,q)/det;
            if (t <= 0.01f || t >= hit.t) continue;
            hit = Hit{normalize(cross(f.ab,f.ac)) * (det > 0 ? 1.0f : -1.0f), t, j, 0, 0};
        }
    }
    return hit;
}

// Two rectangular softboxes in the distant studio environment. Sampling
// the BRDF also samples their visibility, including indirect paths.
float studio_light(V d, float up) {
    float z = d.z*up;
    float key = abs(d.x+0.48f*z) < 0.60f*z && abs(d.y+0.36f*z) < 0.50f*z ? 3.4f : 0.0f;
    float rim = abs(d.x-0.94f*z) < 0.32f*z && abs(d.y-0.65f*z) < 1.1f*z ? 2.8f : 0.0f;
    return 0.42f + 0.32f*abs(z) + key + rim;
}
float grid_distance(float x) { return abs(x-1000.0f*floor(x*0.001f+0.5f)); }
)

KR_STUDIO_CODE(sample_code,
V sample_pixel(KR_DEVICE const Node* nodes, KR_DEVICE const Triangle* tris,
               Params p, uint i) {
    Word state = p.seed ^ ((Word(p.pass)<<32) | Word(i));
    float x = float(i%p.width) + random01(state) - 0.5f*float(p.width);
    float y = float(i/p.width) + random01(state) - 0.5f*float(p.height);
    V pixel = p.centre + (p.right*x+p.down*y)*p.scale;
    V lens = disk(state)*p.aperture;
    V shift = p.right*lens.x + p.down*lens.y;
    V o = pixel + p.eye*p.distance + shift;
    V d = normalize(p.eye*(p.focus-p.distance)-shift);
    V weight{1,1,1};
    for (uint bounce = 0; bounce < 5; ++bounce) {
        Hit hit = trace(nodes,tris,p,o,d);
        if (hit.t >= 1e25f) return weight*studio_light(d,p.up);
        V n = hit.normal;
        V point = o+d*hit.t;
        V base;
        float metalness = 0, roughness = 0.75f;
        if (hit.index == 0xffffffffu) {
            float line = min(grid_distance(point.x),grid_distance(point.y));
            base = line < 25 ? V{0.20f,0.27f,0.31f} : V{0.052f,0.081f,0.11f};
        } else {
            KR_DEVICE const Triangle& f = tris[hit.index];
            base = f.colour;
            metalness = f.metalness;
            roughness = f.roughness;
            if (f.material == 1 || (f.material == 2 && abs(n.z)>0.9f)) {
                float t = p.transmission;
                V mask{0.008f,0.174f,0.064f};
                base = mask*(1.0f-t) + base*V{0.045f,0.69f,0.27f}*t;
                roughness = 0.27f;
            }
        }
        // Schlick reflectance and a sampled GGX microfacet normal. The
        // diffuse lobe uses a cosine-weighted hemisphere about the surface.
        V axis = abs(n.z)<0.9f ? V{0,0,1} : V{1,0,0};
        V tangent = normalize(cross(axis,n));
        V bitangent = cross(n,tangent);
        V r = disk(state);
        V radial = tangent*r.x + bitangent*r.y;
        float grazing = 1.0f-min(1.0f,abs(dot(d,n)));
        float f = 0.04f+0.96f*grazing*grazing*grazing*grazing*grazing;
        if (random01(state) < f + (1.0f-f)*metalness) {
            V h = normalize(radial*(roughness*roughness)+n*r.z);
            d = d - h*(2.0f*dot(d,h));
            if (dot(n,d)<=0) return V{0,0,0};
            if (metalness > 0) weight = weight*(base*(1.0f-f)+V{f,f,f});
        } else {
            d = radial+n*r.z;
            weight = weight*base;
        }
        o = point+n*0.08f;
    }
    return V{0,0,0};
}
)
#undef KR_STUDIO_CODE
#undef KR_THREAD
#undef KR_DEVICE
// clang-format on

V narrow(Vec3 v) {
    if (!(std::abs(v.x) < 1e9 && std::abs(v.y) < 1e9 && std::abs(v.z) < 1e9))
        throw std::invalid_argument("Invalid studio coordinate");
    return {float(v.x), float(v.y), float(v.z)};
}

struct Finish {
    V colour;
    float metalness = 0, roughness = 0.5f;
    uint material = 0;
};

Finish finish(const Scene3DPrimitive& obj) {
    if (obj.layer.ends_with(".SilkS")) return {{0.89f, 0.90f, 0.83f}};
    switch (obj.selection.kind) {
    case GuiPcbKind::Part: {
        auto& ref = obj.selection.reference;
        if (ref.starts_with("R")) return {{0.62f, 0.40f, 0.19f}};
        if (ref.starts_with("C")) return {{0.035f, 0.106f, 0.24f}};
        if (ref.starts_with("D")) return {{0.38f, 0.045f, 0.015f}, 0, 0.19f};
        if (ref.starts_with("J") || ref.starts_with("SH")) return {{0.69f, 0.71f, 0.74f}, 1, 0.32f};
        return {{0.035f, 0.039f, 0.048f}, 0, 0.44f};
    }
    case GuiPcbKind::Pad:
        return {{0.98f, 0.65f, 0.24f}, 1, 0.24f};
    case GuiPcbKind::Via:
        return {{0.94f, 0.48f, 0.22f}, 1, 0.31f};
    case GuiPcbKind::Edge:
        return {{0.42f, 0.32f, 0.145f}, 0, 0.64f, 2};
    default:
        return {{0.94f, 0.46f, 0.18f}, 0, 0.3f, 1};
    }
}

template <class Emit> std::size_t model_faces(const StudioModels* models, std::size_t id, Emit emit) {
    if (!models || !models->contains(id)) return 0;
    const auto& assembly = models->at(id);
    std::size_t count = 0;
    for (const auto& instance : assembly.instances) {
        const auto& mesh = assembly.prototypes.at(instance.prototype);
        const auto& m = instance.transform;
        auto world = [&](std::size_t index) {
            const auto p = mesh.vertices.at(index).position_um;
            auto row = [&](int i) { return m[i] * p.x + m[i + 1] * p.y + m[i + 2] * p.z + m[i + 3]; };
            return Vec3{row(0), row(4), row(8)};
        };
        auto linear = [&](int shift) {
            float c = float((mesh.rgba >> shift) & 255) / 255.0f;
            return c * c;
        };
        for (const auto& face : mesh.triangles) {
            auto a = world(face[0]), b = world(face[1]), c = world(face[2]);
            auto normal = cross(narrow(b) - narrow(a), narrow(c) - narrow(a));
            if (dot(normal, normal) == 0) continue;
            emit(a, b, c, Finish{{linear(24), linear(16), linear(8)}});
            ++count;
        }
    }
    return count;
}

std::vector<Vec2> contour(const Shape& s) {
    if (s.kind == Shape::Kind::Polygon) return s.pts;
    auto b = s.kind == Shape::Kind::Circle ? s.a : s.b;
    double angle = std::atan2(b.y - s.a.y, b.x - s.a.x);
    std::vector<Vec2> ring;
    for (int end = 0; end < 2; ++end) {
        for (int i = 0; i <= 10; ++i) {
            double t = angle + std::numbers::pi * (end - 0.5 + i * 0.1);
            ring.push_back((end ? s.a : b) + Vec2{std::cos(t), std::sin(t)} * s.r);
        }
    }
    return ring;
}

struct Bounds {
    V lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
    void add(V v) {
        lo = min(lo, v);
        hi = max(hi, v);
    }
    void join(const Bounds& b) {
        lo = min(lo, b.lo);
        hi = max(hi, b.hi);
    }
    float area() const {
        V d = hi - lo;
        return d.x * d.y + d.y * d.z + d.z * d.x;
    }
};

Bounds bounds(const Triangle& t) {
    Bounds b;
    b.add(t.a);
    b.add(t.a + t.ab);
    b.add(t.a + t.ac);
    return b;
}

struct Index {
    std::vector<Node> nodes;
    std::vector<Triangle> tris;

    void add(Vec3 a, Vec3 b, Vec3 c, Finish f) {
        V v = narrow(a), u = narrow(b) - v, w = narrow(c) - v;
        const auto normal = cross(u, w);
        if (tris.size() >= 10000000) throw std::length_error("Studio triangle budget exceeded");
        if (dot(normal, normal) > 0)
            tris.push_back({v, u, w, f.colour, f.metalness, f.roughness, f.material, 0});
    }

    void extrude(const Scene3DPrimitive& obj) {
        const auto [lo, hi] = obj.bounds_um;
        const auto f = finish(obj);
        auto ring = obj.shape_2d
                        ? contour(*obj.shape_2d)
                        : std::vector<Vec2>{{lo.x, lo.y}, {hi.x, lo.y}, {hi.x, hi.y}, {lo.x, hi.y}};
        if (ring.size() < 3) throw std::invalid_argument("Empty studio outline");
        auto at = [](Vec2 p, double z) { return Vec3{p.x, p.y, z}; };
        auto sides = [&](const auto& lower, const auto& upper, double z0, double z1) {
            for (std::size_t i = 0; i < lower.size(); ++i) {
                auto j = (i + 1) % lower.size();
                auto a = at(lower[i], z0), b = at(lower[j], z0);
                auto c = at(upper[j], z1), d = at(upper[i], z1);
                add(a, b, c, f);
                add(c, d, a, f);
            }
        };
        auto cap = [&](const auto& path, double z) {
            for (const auto& t : xray_triangulate(path))
                add(at(t[0], z), at(t[1], z), at(t[2], z), f);
        };
        if (obj.selection.kind == GuiPcbKind::Part && ring.size() == 4 &&
            (!obj.shape_2d || obj.shape_2d->holes.empty())) {
            Vec2 centre{(lo.x + hi.x) / 2, (lo.y + hi.y) / 2};
            double bevel = 0.075 * std::min({hi.x - lo.x, hi.y - lo.y, hi.z - lo.z});
            auto inner = ring;
            for (auto& p : inner)
                p = centre + (p - centre) * 0.94;
            sides(inner, ring, lo.z, lo.z + bevel);
            sides(ring, ring, lo.z + bevel, hi.z - bevel);
            sides(ring, inner, hi.z - bevel, hi.z);
            cap(inner, lo.z);
            cap(inner, hi.z);
            return;
        }
        sides(ring, ring, lo.z, hi.z);
        if (obj.shape_2d) {
            for (const auto& hole : obj.shape_2d->holes) {
                auto path = contour(hole);
                if (path.empty()) continue;
                sides(path, path, lo.z, hi.z);
                // Duplicate the bridge in reverse for the parity sweep.
                ring.push_back(ring.front());
                ring.insert(ring.end(), path.begin(), path.end());
                ring.push_back(path.front());
            }
        }
        cap(ring, lo.z);
        cap(ring, hi.z);
    }

    // Binned surface-area split. Stable partition preserves the order of
    // coincident faces. Padded boxes tolerate rounding at grazing incidence.
    bool build(uint first, uint end, const StudioCancel& cancel, unsigned depth = 0) {
        if (cancel && cancel()) return false;
        Bounds box;
        for (uint i = first; i < end; ++i)
            box.join(bounds(tris[i]));
        uint index = uint(nodes.size());
        V pad{0.04f, 0.04f, 0.04f};
        nodes.push_back({box.lo - pad, box.hi + pad, index + 1, first, end - first, 0});
        if (end - first <= 4 || depth >= 48) return true;
        constexpr int bins = 12;
        auto coord = [](V v, int k) { return k == 0 ? v.x : k == 1 ? v.y : v.z; };
        auto bin = [&](const Triangle& t, int k) {
            float c = coord(t.a + (t.ab + t.ac) * (1.0f / 3), k);
            float pos = (c - coord(box.lo, k)) / coord(box.hi - box.lo, k);
            return std::clamp(int(bins * pos), 0, bins - 1);
        };
        float cost = 1e35f;
        int best = -1, split = 0;
        for (int axis = 0; axis < 3; ++axis) {
            if (coord(box.hi - box.lo, axis) < 0.001f) continue;
            Bounds group[bins], left;
            uint count[bins]{};
            for (uint i = first; i < end; ++i) {
                int b = bin(tris[i], axis);
                group[b].join(bounds(tris[i]));
                ++count[b];
            }
            uint size = 0;
            for (int i = 0; i < bins - 1; ++i) {
                left.join(group[i]);
                size += count[i];
                if (!size || size == end - first) continue;
                Bounds right;
                for (int j = i + 1; j < bins; ++j)
                    right.join(group[j]);
                float score = left.area() * size + right.area() * (end - first - size);
                if (score < cost) {
                    cost = score;
                    best = axis;
                    split = i;
                }
            }
        }
        if (best < 0) return true;
        auto mid = std::stable_partition(tris.begin() + first, tris.begin() + end,
                                         [&](const auto& t) { return bin(t, best) <= split; });
        uint centre = uint(mid - tris.begin());
        nodes[index].count = 0;
        if (!build(first, centre, cancel, depth + 1) || !build(centre, end, cancel, depth + 1))
            return false;
        nodes[index].skip = uint(nodes.size());
        return true;
    }
};

struct Backend {
    StudioGpuOptions options;
    Index index;
    const Scene3DGeometry* current = nullptr;
    std::uint64_t revision = 0;
#ifdef __APPLE__
    studio_detail::Dispatch dispatch;
#endif

    bool prepare(const Scene3DGeometry& scene, const StudioCancel& cancel) {
        current = nullptr;
        index = {};
        for (const auto& obj : scene.primitives) {
            if (cancel && cancel()) return false;
            if (obj.selection.kind == GuiPcbKind::Part &&
                model_faces(options.models.get(), obj.selection.index,
                            [&](auto... args) { index.add(args...); }))
                continue;
            if (obj.bounds_um.empty()) return false;
            narrow(obj.bounds_um.min);
            narrow(obj.bounds_um.max);
            index.extrude(obj);
        }
        if (!index.tris.empty() && !index.build(0, uint(index.tris.size()), cancel)) return false;
#ifdef __APPLE__
        if (!options.cpu_reference) {
            std::string source = std::string(layout_code) + trace_code + sample_code;
            dispatch = studio_detail::make_metal_dispatch(
                source.c_str(), std::as_bytes(std::span(index.nodes)),
                std::as_bytes(std::span(index.tris)), options.tile_pixels);
            if (!dispatch) return false;
        }
#endif
        current = &scene;
        revision = scene.revision_id;
        return true;
    }

    bool operator()(const Scene3DGeometry& scene, const StudioSettings& s, uint pass,
                    std::span<Vec3> out, const StudioCancel& cancel) {
        if (out.size() != std::uint64_t(s.width) * s.height || pass >= s.sample_count ||
            !options.tile_pixels || (cancel && cancel()))
            return false;
#ifndef __APPLE__
        if (!options.cpu_reference) return false;
#endif
        auto view = studio_view(scene.board_bounds_um, s);
        if ((!pass || current != &scene || revision != scene.revision_id) && !prepare(scene, cancel))
            return false;
        bool bottom = s.camera == StudioCamera::Bottom;
        Params p{narrow(view.centre_um),
                 narrow(view.right),
                 narrow(view.down),
                 narrow(view.towards_eye),
                 s.seed,
                 s.width,
                 s.height,
                 pass,
                 uint(index.nodes.size()),
                 float(view.um_per_pixel),
                 float(view.distance_um),
                 float(s.aperture_um),
                 float(s.focus_offset_um),
                 float(s.mask_transmission),
                 float(bottom ? scene.board_bounds_um.max.z + 200 : scene.board_bounds_um.min.z - 200),
                 bottom ? -1.0f : 1.0f,
                 0,
                 0,
                 0};
#ifdef __APPLE__
        if (!options.cpu_reference) return dispatch(std::as_bytes(std::span(&p, 1)), out, cancel);
#endif
        std::atomic<uint> next{0};
        std::atomic<bool> stop{false};
        std::mutex poll;
        std::exception_ptr failure;
        uint tile = std::min(2048u, options.tile_pixels);
        auto work = [&] {
            while (!stop) {
                uint i = next.fetch_add(tile);
                if (i >= out.size()) break;
                if (cancel) {
                    // The callback belongs to the studio worker. A caller may
                    // supply a stateful cancellation predicate.
                    std::lock_guard lock(poll);
                    if (stop) break;
                    try {
                        if (cancel()) {
                            stop = true;
                            break;
                        }
                    } catch (...) {
                        failure = std::current_exception();
                        stop = true;
                        break;
                    }
                }
                for (uint end = min(i + tile, uint(out.size())); i < end; ++i) {
                    auto c = sample_pixel(index.nodes.data(), index.tris.data(), p, i);
                    out[i] = {c.x, c.y, c.z};
                }
            }
        };
        {
            std::vector<std::jthread> workers;
            for (uint i = 1; i < min(options.cpu_threads, 64u) && i * tile < out.size(); ++i)
                workers.emplace_back(work);
            work();
        }
        if (failure) std::rethrow_exception(failure);
        return !stop && !(cancel && cancel());
    }
};

} // namespace

Scene3DGeometry enrich_scene_with_component_meshes(const Scene3DGeometry& scene,
                                                   StudioMeshReport& report,
                                                   const PlacementBoard* placement,
                                                   const PartHeights* heights,
                                                   const StudioModels* models, const KiCadPcb* artwork) {
    auto out = scene;
    report = {};
    out.total_triangles = 0;
    std::map<std::size_t, Box> pads;
    for (const auto& obj : scene.primitives) {
        if (obj.selection.kind != GuiPcbKind::Pad) continue;
        auto& box = pads[obj.selection.index];
        const auto [lo, hi] = obj.bounds_um;
        box.add(Box{lo.x, lo.y, hi.x, hi.y});
    }
    if (artwork) {
        auto silk = [&](const KiCadSExpr& drawing, const KiCadFootprint* fp) {
            if (!drawing.is_list) return;
            const auto* layer = drawing.find("layer");
            if (!layer || layer->size() < 2) return;
            auto name = layer->atom_at(1);
            if (name != "F.SilkS" && name != "B.SilkS") return;
            std::vector<Shape> shapes;
            detail::copper_graphic_shapes(drawing, fp, shapes);
            double z = (name == "F.SilkS" ? 1 : -1) * (out.board_thickness_um * 0.5 + 38);
            for (auto& shape : shapes) {
                auto b = shape.bbox();
                Scene3DPrimitive mark;
                mark.layer = name;
                mark.selection.kind = GuiPcbKind::Segment;
                mark.bounds_um = {{b.x0, b.y0, z - 4}, {b.x1, b.y1, z + 4}};
                mark.selectable = false;
                mark.shape_2d = std::move(shape);
                mark.triangle_count = 12;
                out.board_bounds_um.merge(mark.bounds_um);
                out.primitives.push_back(std::move(mark));
            }
        };
        for (const auto& item : artwork->root.items)
            silk(item, nullptr);
        for (const auto& fp : artwork->footprints)
            for (const auto& item : artwork->root.items.at(fp.top_level_index).items)
                silk(item, &fp);
    }
    for (auto& obj : out.primitives) {
        if (obj.selection.kind == GuiPcbKind::Pad || obj.selection.kind == GuiPcbKind::Via) {
            // Keep exposed metal just above tracks and pours on the same layer.
            obj.bounds_um.min.z -= 4;
            obj.bounds_um.max.z += 4;
            out.board_bounds_um.merge(obj.bounds_um);
        }
        if (obj.selection.kind == GuiPcbKind::Edge && placement && placement->outlines.size() == 1) {
            obj.shape_2d = Shape::polygon(placement->outlines.front());
            obj.shape_2d->holes = placement->cutouts;
        }
        if (obj.selection.kind == GuiPcbKind::Part) {
            const auto id = obj.selection.index;
            Box3 mesh;
            auto count = model_faces(models, id, [&](Vec3 a, Vec3 b, Vec3 c, Finish) {
                mesh.add(a);
                mesh.add(b);
                mesh.add(c);
            });
            if (count) {
                obj.bounds_um = mesh;
                obj.shape_2d.reset();
                obj.triangle_count = uint(count);
                ++report.model_body_count;
            } else {
                ++report.fallback_body_count;
                auto& [lo, hi] = obj.bounds_um;
                Box box;
                if (placement && id < placement->parts.size()) {
                    const auto& part = placement->parts[id];
                    box = part.body_world.bbox_um;
                    if (box.empty()) box = part.active_courtyard().bbox_um;
                    if (part.pads.size() == 2 && !box.empty()) {
                        // Keep the ends of axial leads visible outside the body.
                        auto delta = part.pads[1].position_um - part.pads[0].position_um;
                        double dx = 0.14 * std::abs(delta.x), dy = 0.14 * std::abs(delta.y);
                        box = {box.x0 + dx, box.y0 + dy, box.x1 - dx, box.y1 - dy};
                    }
                }
                if (box.empty() && pads.contains(id)) {
                    box = pads.at(id);
                    double inset = 0.12 * min(box.x1 - box.x0, box.y1 - box.y0);
                    box = box.inflated(-inset);
                }
                if (box.x1 > box.x0 && box.y1 > box.y0) {
                    lo.x = box.x0;
                    lo.y = box.y0;
                    hi.x = box.x1;
                    hi.y = box.y1;
                    obj.shape_2d = Shape::rect(lo.x, lo.y, hi.x, hi.y);
                }
                double height = hi.z - lo.z;
                if (placement && id < placement->parts.size()) {
                    const auto& part = placement->parts[id];
                    if (std::any_of(part.pads.begin(), part.pads.end(),
                                    [](const auto& pad) { return pad.drill_um > 0; }))
                        height = std::clamp(0.65 * min(hi.x - lo.x, hi.y - lo.y), 1000.0, 8000.0);
                }
                if (heights && id < heights->parts.size() && heights->parts[id].mm)
                    height = 1000 * *heights->parts[id].mm;
                if (!(height > 0 && std::isfinite(height))) height = 1000;
                if (obj.layer.starts_with("B."))
                    lo.z = hi.z - height;
                else
                    hi.z = lo.z + height;
                obj.triangle_count = 28;
            }
            out.board_bounds_um.merge(obj.bounds_um);
        }
        out.total_triangles += obj.triangle_count;
    }
    return out;
}

StudioGpu make_studio_gpu_backend(StudioGpuOptions options) {
    auto backend = std::make_shared<Backend>();
    backend->options = std::move(options);
    return [backend](const auto& scene, const auto& s, uint pass, auto out, const auto& cancel) {
        return (*backend)(scene, s, pass, out, cancel);
    };
}

} // namespace kr

// Standalone process for the hub until the application CLI registers this
// command. Define only when compiling the dedicated renderer executable.
#ifdef KR_STUDIO_RENDER_MAIN
#include <charconv>
#include <chrono>
#include <fstream>
#include <iostream>

int main(int argc, char** argv) {
    using namespace kr;
    try {
        if (argc != 13 || std::string_view(argv[1]) != "--studio-render")
            throw std::invalid_argument("Expected a board and five studio options");
        std::map<std::string_view, std::string_view> args;
        for (int i = 3; i < argc; i += 2)
            args.emplace(argv[i], argv[i + 1]);
        auto number = [&](std::string_view name, std::uint32_t limit) {
            auto text = args.at(name);
            std::uint32_t value = 0;
            auto end = text.data() + text.size();
            auto parsed = std::from_chars(text.data(), end, value);
            if (parsed.ec != std::errc{} || parsed.ptr != end || !value || value > limit)
                throw std::invalid_argument("Invalid studio size or sample count");
            return value;
        };
        StudioSettings s;
        s.width = number("--width", 4096);
        s.height = number("--height", 4096);
        s.sample_count = number("--spp", 256);
        if (s.width * s.height > 8388608) throw std::invalid_argument("Studio image too large");
        const std::map<std::string_view, StudioCamera> cameras{{"Studio", StudioCamera::Studio},
                                                               {"Iso", StudioCamera::Iso},
                                                               {"Top", StudioCamera::Top},
                                                               {"Bottom", StudioCamera::Bottom}};
        s.camera = cameras.at(args.at("--camera"));
        s.use_gpu = true;
        const std::filesystem::path output(args.at("--output"));
        std::ifstream file(argv[2], std::ios::binary);
        if (!file) throw std::runtime_error("Cannot read studio board");
        auto design = std::make_shared<GuiDesign>();
        design->board.assign(std::istreambuf_iterator<char>(file), {});
        auto scene = build_scene_3d_geometry({1, design}).value();
        auto board = read_kicad_pcb(design->board, UnknownBoardToken::Preserve);
        auto placement = extract_placement_board(board);
        auto heights = resolve_part_heights(board, placement, {});
        StudioMeshReport report;
        auto geometry = std::make_shared<Scene3DGeometry>(
            enrich_scene_with_component_meshes(scene, report, &placement, &heights, nullptr, &board));
        StudioRenderer renderer(make_studio_gpu_backend());
        renderer.submit(geometry, s);
        StudioProgress status;
        while ((status = renderer.progress()).busy)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        if (!status.frame) throw std::runtime_error(status.error);
        write_studio_still(*status.frame, output);
        std::cout << "fallback_body_count=" << report.fallback_body_count << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
#endif
