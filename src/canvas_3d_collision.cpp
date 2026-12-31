// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/canvas_3d_collision.hpp"
#include "kr/portable_from_chars.hpp"
#include "kr/input_sha256.hpp"

#include "mech_geometry.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <bit>
#include <charconv>
#include <numeric>
#include <stdexcept>

namespace kr {
namespace {
using namespace mech;
using Json = detail::JsonValue;

void require(bool ok) {
    if (!ok) throw std::invalid_argument("Invalid mechanical geometry or change");
}

std::uint32_t word(std::string_view data, std::size_t i, int bytes = 4) {
    std::uint32_t n = 0;
    for (int j = 0; j < bytes; ++j) n |= std::uint32_t(static_cast<unsigned char>(data.at(i + j))) << (8 * j);
    return n;
}
std::size_t number(const Json& obj, const std::string& key) {
    const auto& n = obj.obj_val.at(key);
    require(n.is_int && n.int_val >= 0 && n.int_val <= UINT32_MAX);
    return n.int_val;
}
std::size_t offset(const Json& obj) {
    return obj.obj_val.contains("byteOffset") ? number(obj, "byteOffset") : 0;
}

// Flat indexed triangle profile. Reject external buffers, scene transforms,
// sparse accessors and unsupported primitives instead of dropping geometry.
std::vector<CanvasTriangle> glb(std::string_view bytes) {
    require(bytes.size() >= 28 && word(bytes, 4) == 2 && word(bytes, 8) == bytes.size() &&
            bytes.substr(16, 4) == "JSON");
    std::size_t header = word(bytes, 12);
    require(header % 4 == 0 && header <= bytes.size() - 28 &&
            bytes.substr(24 + header, 4) == std::string_view("BIN\0", 4));
    Json doc;
    std::string error;
    require(detail::StrictJsonParser(bytes.substr(20, header)).parse(doc, error));
    auto bin = bytes.substr(28 + header);
    auto list = [&](const char* key) -> const auto& { return doc.obj_val.at(key).arr_val; };
    const auto& nodes = list("scenes").at(0).obj_val.at("nodes").arr_val;
    const auto& gltf_asset = doc.obj_val.at("asset").obj_val.at("version").str_val;
    require(gltf_asset == "2.0" &&
            !doc.obj_val.contains("extensionsRequired") && !doc.obj_val.contains("animations") &&
            (!doc.obj_val.contains("scene") || number(doc, "scene") == 0) && list("scenes").size() == 1 &&
            nodes.size() == 1 && nodes.front().is_int && nodes.front().int_val == 0);
    require(bin.size() % 4 == 0 && word(bytes, 20 + header) == bin.size() && list("buffers").size() == 1 &&
            !list("buffers")[0].obj_val.contains("uri"));
    const auto declared = number(list("buffers")[0], "byteLength");
    require(declared <= bin.size() && bin.size() - declared <= 3);
    bin = bin.substr(0, declared);
    require(list("nodes").size() == 1 && list("nodes")[0].obj_val.size() == 1 &&
            number(list("nodes")[0], "mesh") == 0 && list("meshes").size() == 1);
    struct Stream {
        std::string_view data;
        std::size_t count, stride;
        int size;
    };
    auto stream = [&](std::size_t id, bool position) {
        const auto& a = list("accessors").at(id);
        const auto& view = list("bufferViews").at(number(a, "bufferView"));
        const auto type = number(a, "componentType");
        require(number(view, "buffer") == 0 && !a.obj_val.contains("sparse") &&
                a.obj_val.at("type").str_val == (position ? "VEC3" : "SCALAR") &&
                (position ? type == 5126 : (type == 5125 || type == 5123 || type == 5121)));
        int size = type == 5121 ? 1 : type == 5123 ? 2 : 4;
        const std::size_t width = position ? 12 : size;
        const auto stride = view.obj_val.contains("byteStride") ? number(view, "byteStride") : width;
        const auto count = number(a, "count"), len = number(view, "byteLength");
        require(offset(view) <= bin.size() && len <= bin.size() - offset(view) && offset(a) <= len &&
                offset(a) % size == 0 && (offset(view) + offset(a)) % size == 0 &&
                (!view.obj_val.contains("byteStride") || (position && stride <= 252 && stride % 4 == 0)) &&
                stride >= width && count && width <= len - offset(a) &&
                count - 1 <= (len - offset(a) - width) / stride);
        return Stream{bin.substr(offset(view) + offset(a), len - offset(a)), count, stride, size};
    };
    std::vector<CanvasTriangle> triangles;
    for (const auto& p : list("meshes")[0].obj_val.at("primitives").arr_val) {
        require(!p.obj_val.contains("targets") && !p.obj_val.contains("extensions") &&
                (!p.obj_val.contains("mode") || number(p, "mode") == 4));
        auto verts = stream(number(p.obj_val.at("attributes"), "POSITION"), true);
        auto indices = stream(number(p, "indices"), false);
        require(indices.count % 3 == 0);
        for (std::size_t i = 0; i < indices.count; ++i) {
            if (i % 3 == 0) triangles.emplace_back();
            auto j = word(indices.data, i * indices.stride, indices.size);
            require(j < verts.count);
            auto component = [&](int axis) {
                return 1000. * std::bit_cast<float>(word(verts.data, j * verts.stride + axis * 4));
            };
            triangles.back()[i % 3] = {component(0), -component(2), component(1)};
        }
    }
    return triangles;
}

// Millimetre faceted B-reps with shared point indices. Resolve topology
// from shell references, never from the order of coordinate records.
std::vector<MechBody> facets(std::string_view bytes, const std::string& name, MechGroup group) {
    std::string data;
    for (char c : bytes)
        if (!detail::is_ascii_space(c)) data += c;
    std::string_view input = data;
    const auto start = input.find("ENDSEC;DATA;");
    require(input.starts_with("ISO-10303-21;HEADER;") && start != input.npos);
    input.remove_prefix(start + 12);
    std::map<unsigned, std::string_view> records;
    std::vector<unsigned> solids;
    bool millimetres = false;
    auto take = [](std::string_view& s, std::string_view prefix) {
        require(s.starts_with(prefix));
        s.remove_prefix(prefix.size());
    };
    auto ref = [&](std::string_view& s) {
        take(s, "#");
        unsigned n = 0;
        auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), n);
        require(ec == std::errc{} && n > 0);
        s.remove_prefix(p - s.data());
        return n;
    };
    while (input.starts_with("#")) {
        auto id = ref(input);
        take(input, "=");
        auto end = input.find(';');
        require(end != input.npos);
        auto record = input.substr(0, end);
        require(records.emplace(id, record).second);
        if (record.starts_with("FACETED_BREP("))
            solids.push_back(id);
        else if (record.find("LENGTH_UNIT(") != record.npos) {
            require(record.find("SI_UNIT(.MILLI.,.METRE.)") != record.npos);
            millimetres = true;
        } else {
            constexpr std::string_view allowed[] = {"CLOSED_SHELL(",
                                                    "FACE(",
                                                    "FACE_OUTER_BOUND(",
                                                    "POLY_LOOP(",
                                                    "CARTESIAN_POINT(",
                                                    "SHAPE_REPRESENTATION(",
                                                    "FACETED_BREP_SHAPE_REPRESENTATION("};
            require(std::ranges::any_of(allowed, [&](auto tag) { return record.starts_with(tag); }));
        }
        input.remove_prefix(end + 1);
    }
    require(input == "ENDSEC;END-ISO-10303-21;" && millimetres && !solids.empty());
    auto entity = [&](unsigned id, std::string_view tag) {
        auto s = records.at(id);
        take(s, tag);
        take(s, "('");
        auto end = s.find("',");
        require(end != s.npos);
        return s.substr(end + 2);
    };
    auto refs = [&](unsigned id, std::string_view tag) {
        auto s = entity(id, tag);
        take(s, "(");
        std::vector<unsigned> ids;
        for (;;) {
            ids.push_back(ref(s));
            if (!s.starts_with(',')) break;
            s.remove_prefix(1);
        }
        require(s == "))");
        return ids;
    };
    std::vector<MechBody> result;
    for (auto solid : solids) {
        auto s = entity(solid, "FACETED_BREP");
        auto shell = ref(s);
        require(s == ")");
        auto& body = result.emplace_back();
        body.name = name + "#" + std::to_string(solid);
        body.group = group;
        std::map<unsigned, std::size_t> indices;
        for (auto face : refs(shell, "CLOSED_SHELL")) {
            auto bounds = refs(face, "FACE");
            require(bounds.size() == 1);
            auto b = entity(bounds[0], "FACE_OUTER_BOUND");
            auto loop = ref(b);
            require(b == ",.T.)" || b == ",.F.)");
            auto& polygon = body.faces.emplace_back();
            for (auto vertex : refs(loop, "POLY_LOOP")) {
                auto [it, added] = indices.emplace(vertex, indices.size());
                polygon.push_back(it->second);
                if (!added) continue;
                auto point = entity(vertex, "CARTESIAN_POINT");
                auto coordinate = [&](char separator) {
                    require(point.starts_with(separator));
                    point.remove_prefix(1);
                    double v = 0;
                    auto [p, ec] = kr::from_chars_double(point.data(), point.data() + point.size(), v);
                    require(ec == std::errc{} && std::isfinite(v));
                    point.remove_prefix(p - point.data());
                    return v;
                };
                body.vertices.push_back({coordinate('('), coordinate(','), coordinate(',')});
                require(point == "))");
            }
            if (b == ",.F.)") std::reverse(polygon.begin(), polygon.end());
        }
    }
    return result;
}

Solid validated(const MechBody& body) {
    MechAssembly assembly;
    assembly.bodies.push_back(body);
    auto solid = mech::solid(assembly, 0);
    require(solid.has_value());
    return std::move(*solid);
}
} // namespace

bool UnifiedCanvas::hotkey(char key) {
    if (key != '2' && key != '3') return false;
    mode = key == '2' ? CanvasViewMode::View2D : CanvasViewMode::View3D;
    return true;
}

std::vector<MechBody> canvas_mesh(std::span<const CanvasTriangle> triangles, std::string name,
                                  MechGroup group) {
    require(!triangles.empty());
    // Weld duplicated per-face vertices by exact value, then split shells
    // using shared edges. Vertex-only contact does not weld two solids.
    using Key = std::array<double, 3>;
    std::map<std::pair<Key, Key>, std::size_t> owner;
    std::vector<std::size_t> parent(triangles.size());
    std::iota(parent.begin(), parent.end(), 0);
    auto root = [&](std::size_t i) {
        while (parent[i] != i) i = parent[i] = parent[parent[i]];
        return i;
    };
    auto key = [](V v) {
        require(length(v) < 1e9);
        return Key{v.x, v.y, v.z};
    };
    for (std::size_t i = 0; i < triangles.size(); ++i) {
        const auto& t = triangles[i];
        for (int j = 0; j < 3; ++j) {
            auto a = key(t[j]), b = key(t[(j + 1) % 3]);
            const auto [it, added] = owner.emplace(std::pair{std::min(a, b), std::max(a, b)}, i);
            if (!added) {
                parent[root(i)] = root(it->second);
                // A later closed shell may share this edge (e.g. a lead
                // and its foot). Do not join it to the completed pair.
                owner.erase(it);
            }
        }
    }
    std::map<std::size_t, std::map<Key, std::size_t>> ids;
    std::map<std::size_t, MechBody> shells;
    for (std::size_t i = 0; i < triangles.size(); ++i) {
        auto& body = shells[root(i)];
        auto& map = ids[root(i)];
        auto& face = body.faces.emplace_back();
        for (auto v : triangles[i]) {
            auto [it, added] = map.emplace(key(v), map.size());
            if (added) body.vertices.push_back(v);
            face.push_back(it->second);
        }
    }
    std::vector<MechBody> bodies;
    for (auto& [id, body] : shells) {
        body.name = name + "#" + std::to_string(bodies.size());
        body.group = group;
        validated(body);
        bodies.push_back(std::move(body));
    }
    return bodies;
}

std::vector<MechBody> canvas_model(std::string_view bytes, std::string name, MechGroup group) {
    if (bytes.starts_with("glTF")) return canvas_mesh(glb(bytes), std::move(name), group);
    auto bodies = bytes.find("FACETED_BREP(") != bytes.npos ? facets(bytes, name, group)
                                                            : load_mech_step(bytes, std::move(name), group);
    require(!bodies.empty());
    for (const auto& b : bodies) validated(b);
    return bodies;
}

namespace {
using namespace mech;
using Axes = std::array<double, 3>;
Axes xyz(V p) {
    return {p.x, p.y, p.z};
}
struct Bounds {
    Axes lo{1e100, 1e100, 1e100}, hi{-1e100, -1e100, -1e100};
    void add(Axes p) {
        for (int i = 0; i < 3; ++i) {
            lo[i] = std::min(lo[i], p[i]);
            hi[i] = std::max(hi[i], p[i]);
        }
    }
    double distance(const Bounds& b) const {
        double sum = 0;
        for (int i = 0; i < 3; ++i) {
            double d = std::max({0., lo[i] - b.hi[i], b.lo[i] - hi[i]});
            sum += d * d;
        }
        return std::sqrt(sum);
    }
};

struct Piece {
    std::size_t instance, index;
    Solid solid;
    Bounds bounds{};
};

Piece place(Piece p, const AssemblyTransform& pose) {
    require(length(pose.origin) < 1e9 && std::abs(length(pose.x) - 1) < eps &&
            std::abs(length(pose.y) - 1) < eps && std::abs(dot(pose.x, pose.y)) < eps &&
            length(cross(pose.x, pose.y) - pose.z) < eps);
    auto rotate = [&](V v) { return pose.x * v.x + pose.y * v.y + pose.z * v.z; };
    for (auto& v : p.solid.points) {
        v = pose.apply(v);
        p.bounds.add(xyz(v));
    }
    for (auto& f : p.solid.faces) {
        for (auto& v : f.points) v = pose.apply(v);
        f.normal = rotate(f.normal);
    }
    for (auto& v : p.solid.directions) v = rotate(v);
    return p;
}

// The core returns an intersection witness for penetration. To show the
// two surface points recover the minimum separating translation and solve
// on the touching shells, then undo the translation on the second point.
V translation(const Solid& a, const Solid& b) {
    double best = 1e100;
    V normal;
    auto axis = [&](V n) {
        double hi = -1e100, lo = 1e100;
        for (auto v : a.points) hi = std::max(hi, dot(v, n));
        for (auto v : b.points) lo = std::min(lo, dot(v, n));
        if (hi - lo < best) {
            best = hi - lo;
            normal = n;
        }
    };
    auto both = [&](V n) {
        axis(n);
        axis(n * (-1));
    };
    for (const auto& f : a.faces) both(f.normal);
    for (const auto& f : b.faces) both(f.normal);
    for (auto u : a.directions)
        for (auto v : b.directions) {
            auto n = cross(u, v);
            if (length(n) > 1e-13) both(unit(n));
        }
    return normal * best;
}

// Clip each boundary face to the other solid. Sum the signed tetrahedra
// on the closed boundary. Count coincident planes only on the first solid.
double common_volume(const Solid& a, const Solid& b) {
    const auto origin = a.points.front();
    double sum = 0;
    auto accumulate = [&](const Solid& source, const Solid& clip, bool second) {
        for (const auto& face : source.faces) {
            auto poly = face.points;
            for (const auto& plane : clip.faces) {
                auto distance = [&](V p) {
                    const double d = dot(p - plane.points.front(), plane.normal);
                    return std::abs(d) <= eps ? 0. : d;
                };
                if (second && length(face.normal - plane.normal) < 1e-13 &&
                    std::abs(distance(face.points.front())) <= eps) {
                    poly.clear();
                    break;
                }
                std::vector<V> next;
                V prev = poly.back();
                double d = distance(prev);
                for (auto p : poly) {
                    const double e = distance(p);
                    if ((d > 0) != (e > 0)) next.push_back(prev + (p - prev) * (d / (d - e)));
                    if (e <= 0) next.push_back(p);
                    prev = p;
                    d = e;
                }
                poly.swap(next);
                if (poly.size() < 3) break;
            }
            for (std::size_t i = 2; i < poly.size(); ++i)
                sum += dot(poly.front() - origin, cross(poly[i - 1] - origin, poly[i] - origin));
        }
    };
    accumulate(a, b, false);
    accumulate(b, a, true);
    return std::abs(sum) / 6;
}

V closest_on(V p, const Face& f) {
    V answer{};
    double best = 1e100;
    bool inside = true;
    for (std::size_t i = 0; i < f.points.size(); ++i) {
        V a = f.points[i], d = f.next(i) - a;
        if (dot(cross(d, p - a), f.normal) < 0) inside = false;
        V q = a + d * std::clamp(dot(p - a, d) / dot(d, d), 0., 1.);
        if (length(p - q) < best) {
            best = length(p - q);
            answer = q;
        }
    }
    return inside ? p - f.normal * dot(p - f.points.front(), f.normal) : answer;
}
} // namespace

struct CanvasCollision::Index {
    struct Branch {
        Bounds bounds;
        std::size_t left = 0, right = 0, piece = 0;
    };
    std::vector<AssemblyInstance> instances;
    std::map<std::string, std::vector<Piece>> local;
    std::vector<Piece> flat;
    std::vector<Branch> tree;

    std::size_t build(std::size_t from, std::size_t to) {
        Branch branch;
        for (auto i = from; i < to; ++i) {
            branch.bounds.add(flat[i].bounds.lo);
            branch.bounds.add(flat[i].bounds.hi);
        }
        if (to - from == 1)
            branch.piece = from;
        else {
            auto size = [&](int i) { return branch.bounds.hi[i] - branch.bounds.lo[i]; };
            int axis = size(1) > size(0) ? 1 : 0;
            if (size(2) > size(axis)) axis = 2;
            auto key = [&](const Piece& p) {
                return std::tuple{p.bounds.lo[axis] + p.bounds.hi[axis], p.instance, p.index};
            };
            auto mid = from + (to - from) / 2;
            std::nth_element(flat.begin() + from, flat.begin() + mid, flat.begin() + to,
                             [&](const Piece& a, const Piece& b) { return key(a) < key(b); });
            branch.left = build(from, mid);
            branch.right = build(mid, to);
        }
        tree.push_back(branch);
        return tree.size() - 1;
    }

    explicit Index(std::vector<AssemblyInstance> scene) : instances(std::move(scene)) {
        require(!instances.empty());
        for (std::size_t i = 0; i < instances.size(); ++i) {
            auto& a = instances[i];
            require(!a.instance_path.empty() && !a.pieces.empty() && !local.contains(a.instance_path));
            auto& pieces = local[a.instance_path];
            for (std::size_t j = 0; j < a.pieces.size(); ++j) {
                pieces.push_back({i, j, validated(a.pieces[j])});
                flat.push_back(place(pieces.back(), a.assembled));
            }
        }
        build(0, flat.size());
    }

    CanvasQuery query(const CanvasPoses& poses, double limit, bool folding) const {
        require(limit >= 0 && std::isfinite(limit));
        CanvasQuery result;
        auto rank = [](const CanvasContact& c) {
            return std::tie(c.gap_mm, c.first, c.second, c.first_piece, c.second_piece);
        };
        auto radius = [&]() { return result.closest ? std::max(limit, result.closest->gap_mm) + eps : 1e100; };
        auto compare = [&](const Piece& a, const Piece& b) {
            const auto& x = instances[a.instance];
            const auto& y = instances[b.instance];
            if (a.instance == b.instance || (folding && x.motion_group == y.motion_group) ||
                a.bounds.distance(b.bounds) > radius())
                return;
            ++result.narrow_tests;
            V pa, pb;
            auto hit = clearance(a.solid, b.solid, limit, &pa);
            if (hit.measured < 0) {
                const auto delta = translation(a.solid, b.solid);
                auto moved = b.solid;
                for (auto& p : moved.points) p = p + delta;
                for (auto& f : moved.faces)
                    for (auto& p : f.points) p = p + delta;
                auto touch = clearance(a.solid, moved, 0, &pa);
                hit.first = touch.first;
                hit.second = touch.second;
                pb = pa - delta;
            } else
                pb = closest_on(pa, b.solid.faces[hit.second.face]);
            CanvasContact c{x.instance_path, y.instance_path, a.index, b.index, hit.first.face,
                            hit.second.face, hit.measured,    pa,      pb};
            if (hit.measured < 0) c.volume_mm3 = common_volume(a.solid, b.solid);
            if (!result.closest || rank(c) < rank(*result.closest)) result.closest = c;
            if (c.gap_mm <= limit + eps) result.contacts.push_back(c);
        };
        std::vector<Piece> moved;
        for (const auto& [name, pose] : poses)
            for (const auto& original : local.at(name)) {
                auto a = place(original, pose);
                auto visit = [&](auto& self, std::size_t node) -> void {
                    const auto& t = tree[node];
                    if (a.bounds.distance(t.bounds) > radius()) return;
                    if (!t.right) {
                        const auto& b = flat[t.piece];
                        if (!poses.contains(instances[b.instance].instance_path)) compare(a, b);
                        return;
                    }
                    auto l = t.left, r = t.right;
                    if (a.bounds.distance(tree[l].bounds) > a.bounds.distance(tree[r].bounds)) std::swap(l, r);
                    self(self, l);
                    self(self, r);
                };
                visit(visit, tree.size() - 1);
                for (const auto& b : moved) compare(a, b);
                moved.push_back(std::move(a));
            }
        std::sort(result.contacts.begin(), result.contacts.end(),
                  [&](const auto& a, const auto& b) { return rank(a) < rank(b); });
        return result;
    }
};

CanvasCollision::CanvasCollision(std::vector<AssemblyInstance> instances)
    : index_(std::make_shared<Index>(std::move(instances))) {
}

CanvasQuery CanvasCollision::drag(const CanvasPoses& poses, double limit) const {
    return index_->query(poses, limit, false);
}

CanvasFold CanvasCollision::scrub(std::span<const CanvasHinge> hinges, double fraction, double limit) const {
    require(fraction >= 0 && fraction <= 1);
    CanvasFold result;
    for (const auto& h : hinges) {
        require(length(h.axis) > eps && std::isfinite(h.degrees) && !h.moving_groups.empty() &&
                !h.moving_groups.contains(""));
        auto axis = unit(h.axis);
        double angle = h.degrees * fraction * radians;
        auto rotate = [&](V v) {
            return v * std::cos(angle) + cross(axis, v) * std::sin(angle) +
                   axis * (dot(axis, v) * (1 - std::cos(angle)));
        };
        require(h.radius_mm >= 0 && std::isfinite(h.radius_mm) && (h.radius_mm == 0 || std::abs(axis.z) < eps));
        const V up{0, 0, 1};
        const auto center = h.origin - up * std::copysign(h.radius_mm, h.degrees);
        const auto takeup = cross(axis, up) * (h.radius_mm * std::abs(angle));
        auto pending = h.moving_groups;
        for (const auto& a : index_->instances)
            if (h.moving_groups.contains(a.motion_group)) {
                pending.erase(a.motion_group);
                auto& p = result.poses.try_emplace(a.instance_path, a.assembled).first->second;
                p = {center + rotate(p.origin - center - takeup), rotate(p.x), rotate(p.y), rotate(p.z)};
            }
        require(pending.empty());
    }
    // A fixed wall can also touch the fixed board. Include it in the
    // query without adding it to the list of moving display transforms.
    auto probes = result.poses;
    for (const auto& part : index_->instances)
        if (part.pieces.front().group == MechGroup::Enclosure)
            probes.try_emplace(part.instance_path, part.assembled);
    result.query = index_->query(probes, limit, true);
    return result;
}

FoldReport CanvasCollision::sweep(std::string_view sidecar, const FoldLimits& limits) const {
    MechAssembly assembly;
    for (const auto& a : index_->instances)
        for (auto body : a.pieces) {
            for (auto& p : body.vertices) p = a.assembled.apply(body.pose.apply(p));
            body.pose = {};
            assembly.bodies.push_back(std::move(body));
        }
    return audit_rigid_flex_folds(assembly, sidecar, limits);
}

McadReviewPanel::McadReviewPanel(McadHostSession& host, McadInteractiveBridge::VerifyLock verify)
    : host_(host), bridge_(std::make_unique<McadInteractiveBridge>(host, std::move(verify))) {
    bridge_->handshake("ipc", host.board.board_sha256, host.datum);
}

const McadReview& McadReviewPanel::propose(McadProposal p) {
    const auto& row = bridge_->propose(std::move(p));
    rows_.push_back(row.request.proposal_id);
    return row;
}

void McadReviewPanel::import_idx(std::string_view data, const VerifyDocument& verify,
                                 const std::map<std::string, std::string>& acks) {
    require(verify && verify(data));
    auto doc = data.starts_with("<") ? read_idx_xml(data) : read_idx_json(data);
    const auto& base = host_.board;
    require(idx_json(doc) == idx_json(idx_propose(base, doc.transaction, doc.items)));
    auto trial = std::make_unique<McadInteractiveBridge>(*bridge_);
    auto ids = rows_;
    for (const auto& [id, item] : doc.items) {
        const auto& before = base.items.at(id);
        auto difference = [](std::int64_t a, std::int64_t b) {
            require(a - b >= INT32_MIN && a - b <= INT32_MAX);
            return static_cast<int>(a - b);
        };
        const auto p = item.points.front(), q = before.points.front();
        IdxPoint offset_nm{difference(p.x, q.x), difference(p.y, q.y)};
        McadDelta edit;
        switch (item.kind) {
        case IdxKind::Component:
            if (item.angle != before.angle)
                edit = RotateComponent{item.angle - before.angle};
            else
                edit = MoveComponent{offset_nm};
            break;
        case IdxKind::Outline:
            edit = EditBoardOutline{{p, item.points.at(1)}};
            break;
        case IdxKind::MountingHole:
            edit = EditMountingHole{offset_nm};
            break;
        case IdxKind::Keepout:
            edit = EditKeepoutRegion{{p, item.points.at(2)}};
            break;
        default:
            throw std::invalid_argument("Unsupported panel edit");
        }
        auto key = doc.transaction + "/" + id;
        auto ack = acks.contains(id) ? acks.at(id) : std::string{};
        const auto& row =
            trial->propose({key, McadSide::MCAD, base.board_sha256, "IDX review", id, edit, ack, {}});
        require(row.proposed == item && row.state != McadState::STALE_BASELINE);
        ids.push_back(key);
    }
    bridge_.swap(trial);
    rows_.swap(ids);
}

const McadReview& McadReviewPanel::decide(const std::string& id, McadSide reviewer, IdxDecision decision) {
    return bridge_->decide(id, reviewer, decision);
}

std::string McadReviewPanel::export_idx(const std::string& id) const {
    const auto& row = diff(id);
    require(row.request.baseline_sha256 == host_.board.board_sha256 &&
            (row.state == McadState::PROPOSED || row.state == McadState::COUNTER_PROPOSED ||
             row.state == McadState::ACCEPTED));
    auto item = row.proposed;
    if (row.counter_offset_nm) {
        item.points.front().x += row.counter_offset_nm->x;
        item.points.front().y += row.counter_offset_nm->y;
    }
    return idx_xml(idx_propose(host_.board, "edit-" + input_sha256(id), {{row.request.target, item}}));
}

std::string McadReviewPanel::commit() {
    std::vector<std::string> approved;
    for (const auto& id : rows_)
        if (diff(id).state == McadState::ACCEPTED) approved.push_back(id);
    return bridge_->commit(approved);
}
} // namespace kr
