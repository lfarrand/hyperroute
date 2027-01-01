// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/studio_component_pbr.hpp"
#include "kr/package_3d.hpp"
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <numbers>
#include <set>
#include <tuple>

namespace kr {
using namespace studio_math;
namespace {
using S = StudioSurface;
using T = StepTransform;
using Str = std::string_view;
namespace fs = std::filesystem;
constexpr double rad = std::numbers::pi / 180;
void check(bool ok) {
    if (!ok) throw std::invalid_argument("invalid or unsupported model geometry");
}
T compose(const T& a, const T& b) {
    T out{};
    for (int i : {0, 4, 8})
        for (int j = 0; j < 4; ++j)
            out[i + j] =
                a[i] * b[j] + a[i + 1] * b[4 + j] + a[i + 2] * b[8 + j] + (j == 3 ? a[i + 3] : 0);
    return out;
}
T translate(Vec3 a) { return {1, 0, 0, a.x, 0, 1, 0, a.y, 0, 0, 1, a.z}; }
T scale(Vec3 a) {
    check(std::isfinite(a.x * a.y * a.z) && std::abs(a.x * a.y * a.z) > 1e-15);
    return {a.x, 0, 0, 0, 0, a.y, 0, 0, 0, 0, a.z, 0};
}
T rotate(Vec3 axis, double angle) {
    auto [x, y, z] = unit(axis);
    double c = cos(angle), s = sin(angle), d = 1 - c;
    return {c + x * x * d,     x * y * d - z * s, x * z * d + y * s, 0,
            y * x * d + z * s, c + y * y * d,     y * z * d - x * s, 0,
            z * x * d - y * s, z * y * d + x * s, c + z * z * d,     0};
}
T rz(double deg) { return rotate({0, 0, 1}, deg * rad); }
Vec3 xyz(const KiCadSExpr& m, Str key, Vec3 fallback = {}) {
    auto n = m.find(key);
    if (!n) return fallback;
    auto v = n->find("xyz");
    check(v && v->size() == 4);
    return {v->number_at(1), v->number_at(2), v->number_at(3)};
}
T model_transform(const KiCadSExpr& m) {
    // KiCad stores clockwise model rotations in degrees. Local STEP Y
    // is up. The footprint transform below reflects into board Y-down.
    auto a = mul(xyz(m, "rotate"), -rad);
    auto r = compose(rotate({0, 0, 1}, a.z), compose(rotate({0, 1, 0}, a.y), rotate({1, 0, 0}, a.x)));
    auto o = m.find("offset") ? mul(xyz(m, "offset"), 1000) : mul(xyz(m, "at"), 25400);
    return compose(translate(o), compose(r, scale(xyz(m, "scale", {1, 1, 1}))));
}
std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return s;
}
S body(const KiCadFootprint& f) {
    auto id = lower(f.library_id);
    auto has = [&](Str s) { return id.find(s) != std::string::npos; };
    if (has("led")) return S::Lens;
    if (has("standoff") || has("shield") || has("hdmi") || has("usb")) return S::Steel;
    if (has("jst") || has("white")) return S::Cream;
    if (has("inductor") || f.reference.starts_with('L')) return S::Ferrite;
    if (f.reference.starts_with('C')) return S::Ceramic;
    if (f.reference.starts_with('U') || has("qfn") || has("bga")) return S::Epoxy;
    return S::Nylon;
}
struct Paint {
    Vec3 rgb{-1, 0, 0};
    double shine = -1, spec = 0, alpha = 1;
    int solid = -1;
    void set_rgb(Vec3 color) {
        auto [lo, hi] = std::minmax({color.x, color.y, color.z});
        check(lo >= 0 && hi <= 1);
        rgb = color;
    }
    StudioOptics finish(S kind) const {
        if (solid >= 0) return studio_optics(solid == 0 ? kind : solid == 1 ? S::Etch : S::Steel);
        if (rgb.x < 0) return studio_optics(kind);
        auto [lo, hi] = std::minmax({rgb.x, rgb.y, rgb.z});
        if (alpha < .99)
            kind = S::Lens;
        else if (rgb.x > .8 && rgb.y > .65 && rgb.y < .8 && rgb.z < .55)
            kind = S::Steel; // Gold plate on header pins.
        else if (hi - lo < .12 && lo > .48 && hi < .89 && (spec > .25 || kind != S::Cream))
            kind = S::Steel;
        else if (lo > .84 && kind != S::Ceramic)
            kind = S::Cream;
        else if (hi < .15 && kind == S::Steel)
            kind = S::Nylon;
        auto p = studio_optics(kind);
        p.base_rgb = {rgb.x * rgb.x, rgb.y * rgb.y, rgb.z * rgb.z};
        if (shine >= 0)
            p.roughness = std::clamp(.65 * p.roughness + .35 * sqrt(2 / (2 + 128 * shine)), .08, .85);
        p.clearcoat = std::max(p.clearcoat, spec * .35);
        if (alpha < 1) p.transmission = 1 - alpha;
        return p;
    }
};
struct Piece {
    StepMesh mesh{0xffffffff, {}, {}};
    Paint paint;
    T local = step_identity;
    size_t geometry = 0;
};
using Pieces = std::vector<Piece>;
void tri(StepMesh& m, StepVertex a, StepVertex b, StepVertex c) {
    auto n = cross(sub(b.position_um, a.position_um), sub(c.position_um, a.position_um));
    if (dot(n, n) < 1e-14) return;
    auto i = m.vertices.size();
    check(i < 3000000);
    m.vertices.insert(m.vertices.end(), {a, b, c});
    m.triangles.push_back({i, i + 1, i + 2});
}
// Clip ears in the plane of the face. A simple fan crosses concave lead outlines.
void polygon(StepMesh& m, std::vector<StepVertex> p) {
    if (p.size() < 3) return;
    check(p.size() <= 8192);
    auto v = [&](size_t i) { return p[i].position_um; };
    Vec3 n{};
    for (size_t i = 0; i < p.size(); ++i)
        n = add(n, cross(v(i), v((i + 1) % p.size())));
    n = unit(n);
    auto side = [&](size_t i, size_t j, size_t k) {
        return dot(n, cross(sub(v(j), v(i)), sub(v(k), v(i))));
    };
    while (p.size() > 3) {
        bool cut = false;
        for (size_t i = 0; i < p.size(); ++i) {
            auto j = (i + 1) % p.size(), k = (i + 2) % p.size();
            if (side(i, j, k) < -1e-8) continue;
            bool inside = false;
            for (size_t l = 0; l < p.size(); ++l)
                if (l != i && l != j && l != k && side(i, j, l) > 0 && side(j, k, l) > 0 &&
                    side(k, i, l) >= 0) {
                    inside = true;
                    break;
                }
            if (inside) continue;
            tri(m, p[i], p[j], p[k]);
            p.erase(p.begin() + j);
            cut = true;
            break;
        }
        check(cut);
    }
    tri(m, p[0], p[1], p[2]);
}
double number(Str s) {
    if (s.starts_with('+')) s.remove_prefix(1);
    double d = 0;
    check(parse_number(s, d) && std::abs(d) < 1e10);
    return d;
}
int integer(Str s) {
    double d = number(s);
    check(d >= -1 && d <= 2147483647 && trunc(d) == d);
    return int(d);
}
std::vector<Str> lex(Str s, bool step) {
    std::vector<Str> t;
    while (!s.empty()) {
        auto c = s.front();
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == ',') {
            s.remove_prefix(1);
            continue;
        }
        if (!step && c == '#') {
            s.remove_prefix(std::min(s.size(), s.find('\n')));
            continue;
        }
        if (step && s.starts_with("/*")) {
            auto end = s.find("*/");
            check(end != Str::npos);
            s.remove_prefix(end + 2);
            continue;
        }
        size_t len = 1;
        if (c == '"' || (step && c == '\'')) {
            len = s.find(c, 1);
            check(len != Str::npos);
            ++len;
        } else if (Str("(){}[]=;").find(c) == Str::npos)
            len = std::min(s.size(), s.find_first_of(" \t\r\n,(){}[]=;"));
        check(t.size() < 8000000);
        t.push_back(s.substr(0, len));
        s.remove_prefix(len);
    }
    return t;
}
struct Entity {
    Str type;
    std::vector<int> refs;
    std::vector<double> values;
    bool forward = true;
    int ref(size_t i = 0) const { return refs.at(i); }
    Vec3 vec() const { return {values.at(0), values.at(1), values.at(2)}; }
};
Pieces step_file(Str input, bool generated = false, int slices = 30) {
    std::map<int, Entity> entities;
    auto t = lex(input, true);
    for (size_t i = 0; i + 2 < t.size(); ++i) {
        if (!t[i].starts_with('#') || t[i + 1] != "=") continue;
        int id = integer(t[i].substr(1));
        check(!entities.contains(id));
        auto& e = entities[id];
        e.type = t[i + 2];
        for (i += 3; t.at(i) != ";"; ++i) {
            auto a = t[i];
            if (a.starts_with('#'))
                e.refs.push_back(integer(a.substr(1)));
            else if (a == ".F.")
                e.forward = false;
            else if (Str("+-0123456789").find(a[0]) != Str::npos ||
                     (a.starts_with('.') && a.size() > 1 && a[1] >= '0' && a[1] <= '9'))
                e.values.push_back(number(a));
        }
    }
    auto get = [&](int id) -> const Entity& { return entities.at(id); };
    std::map<int, Paint> colors;
    for (auto& [id, e] : entities)
        if (e.type == "STYLED_ITEM" && e.refs.size() >= 2) {
            std::vector<int> todo{e.ref()};
            std::set<int> seen;
            while (!todo.empty()) {
                auto j = todo.back();
                todo.pop_back();
                if (!seen.insert(j).second) continue;
                auto& x = get(j);
                if (x.type == "COLOUR_RGB") {
                    colors[e.refs.back()].set_rgb(x.vec());
                    break;
                }
                todo.insert(todo.end(), x.refs.begin(), x.refs.end());
            }
        }
    int solid = 0;
    for (auto& [id, e] : entities)
        if (e.type == "MANIFOLD_SOLID_BREP" || e.type == "FACETED_BREP") {
            if (generated) colors[id].solid = solid++;
            if (colors.contains(id)) colors.try_emplace(e.ref(), colors.at(id));
        }
    for (auto& [id, e] : entities)
        if ((e.type == "CLOSED_SHELL" || e.type == "OPEN_SHELL") && colors.contains(id))
            for (int face : e.refs)
                colors.try_emplace(face, colors.at(id));
    Pieces out;
    std::map<std::array<double, 4>, size_t> index;
    auto cart = [&](int id) {
        auto& p = get(id);
        check(p.type == "CARTESIAN_POINT");
        return mul(p.vec(), 1000);
    };
    for (auto& [id, e] : entities) {
        if (e.type != "ADVANCED_FACE" && e.type != "FACE_SURFACE" && e.type != "FACE") continue;
        auto paint = colors[id];
        auto [r, g, b] = paint.rgb;
        auto [it, fresh] = index.try_emplace({r, g, b, double(paint.solid)}, out.size());
        if (fresh) {
            out.emplace_back();
            out.back().paint = paint;
        }
        auto& mesh = out[it->second].mesh;
        auto& bound = get(e.ref());
        auto& loop = get(bound.ref());
        std::vector<StepVertex> p;
        std::vector<std::vector<StepVertex>> arcs;
        std::map<int, size_t> circular;
        std::optional<size_t> seam;
        for (auto edge : loop.refs) {
            if (loop.type == "POLY_LOOP") {
                p.push_back({cart(edge), {}});
                continue;
            }
            auto& o = get(edge);
            auto& curve = get(o.ref());
            auto a = cart(get(curve.ref(o.forward ? 0 : 1)).ref());
            auto bpt = cart(get(curve.ref(o.forward ? 1 : 0)).ref());
            auto& geom = get(curve.ref(2));
            if (geom.type != "CIRCLE") {
                p.push_back({a, {}});
                continue;
            }
            auto& frame = get(geom.ref());
            auto center = cart(frame.ref());
            auto axis = unit(get(frame.ref(1)).vec());
            if (o.forward != curve.forward) axis = mul(axis, -1);
            auto x = sub(a, center), y = cross(axis, x), v = sub(bpt, center);
            double angle = atan2(dot(y, v), dot(x, v));
            if (angle < 1e-8) angle += 360 * rad;
            int count = int(ceil(angle / (360 * rad / slices)));
            auto [prior, firstUse] = circular.try_emplace(o.ref(), arcs.size());
            if (!firstUse) seam = prior->second;
            auto& arc = arcs.emplace_back();
            for (int j = 0; j < count; ++j) {
                double h = j * angle / count;
                auto pos = add(center, add(mul(x, cos(h)), mul(y, sin(h))));
                p.push_back({pos, {}});
                arc.push_back(p.back());
            }
            arc.push_back({bpt, {}});
        }
        // A closed fillet or rolled rim traverses its meridian twice.
        // Sweep that profile about the surface's axis instead of filling
        // a self-overlapping boundary in a single plane.
        auto& surface = get(e.refs.back());
        if (seam && (surface.type == "TOROIDAL_SURFACE" || surface.type == "SURFACE_OF_REVOLUTION")) {
            auto& frame = get(surface.ref(surface.type == "TOROIDAL_SURFACE" ? 0 : 1));
            Vec3 center = cart(frame.ref()), axis = unit(get(frame.ref(1)).vec());
            auto& profile = arcs.at(*seam);
            auto ring = [&](int i, size_t j) {
                auto r = rotate(axis, (i % slices) * (360 * rad / slices));
                auto p = profile[j].position_um;
                return StepVertex{add(center, point(r, sub(p, center))), {}};
            };
            for (int i = 0; i < slices; ++i)
                for (size_t j = 1; j < profile.size(); ++j) {
                    tri(mesh, ring(i, j - 1), ring(i + 1, j - 1), ring(i + 1, j));
                    tri(mesh, ring(i, j - 1), ring(i + 1, j), ring(i, j));
                }
        } else if (e.refs.size() > 1 && surface.type == "CYLINDRICAL_SURFACE" && arcs.size() == 2 &&
                   arcs[0].size() == arcs[1].size()) {
            auto& first = arcs[0];
            auto& last = arcs[1];
            std::reverse(last.begin(), last.end());
            for (size_t j = 1; j < first.size(); ++j) {
                tri(mesh, first[j - 1], first[j], last[j]);
                tri(mesh, first[j - 1], last[j], last[j - 1]);
            }
        } else {
            if (!bound.forward) std::reverse(p.begin(), p.end());
            polygon(mesh, std::move(p));
        }
    }
    return out;
}
// Token ranges retain DEF nodes. USE traverses the same range with the
// current parent transform, so nested placements don't bake into the mesh.
struct Vrml {
    std::vector<Str> t;
    std::map<Str, size_t> defs;
    std::vector<size_t> end;
    Pieces out;
    size_t visits = 0;
    struct Group {
        size_t geometry;
        std::optional<Vec3> color;
    };
    std::map<size_t, std::vector<Group>> parsed;
    explicit Vrml(Str s) : t(lex(s, false)), end(t.size()) {
        std::vector<size_t> stack;
        for (size_t i = 0; i < t.size(); ++i) {
            if (t[i] == "DEF") defs[t.at(i + 1)] = i + 2;
            if (t[i] == "[" || t[i] == "{") stack.push_back(i);
            if (t[i] == "]" || t[i] == "}") {
                check(!stack.empty() && t[stack.back()] == (t[i] == "]" ? "[" : "{"));
                end[stack.back()] = i;
                stack.pop_back();
            }
        }
        check(stack.empty());
    }
    size_t node(size_t i) const {
        if (t.at(i) == "DEF") i += 2;
        if (t.at(i) == "USE") i = defs.at(t.at(i + 1));
        check(t.at(i + 1) == "{");
        return i;
    }
    size_t field(size_t n, Str key) const {
        for (size_t i = n + 2; i < end.at(n + 1); ++i) {
            if (t[i] == key) return i + 1;
            if (end[i]) i = end[i];
        }
        return 0;
    }
    Vec3 vec(size_t i) const { return {number(t.at(i)), number(t.at(i + 1)), number(t.at(i + 2))}; }
    std::vector<Vec3> vectors(size_t i, Str key) const {
        std::vector<Vec3> v;
        if (i) {
            auto j = field(node(i), key);
            check(j && t.at(j) == "[");
            for (size_t k = j + 1; k < end[j]; k += 3)
                v.push_back(vec(k));
        }
        return v;
    }
    void shape(size_t n, const T& tr) {
        auto geo = field(n, "geometry");
        if (!geo) return;
        auto g = node(geo);
        if (t[g] != "IndexedFaceSet") return;
        Paint paint;
        if (auto ap = field(n, "appearance"))
            if (auto mat = field(node(ap), "material")) {
                auto m = node(mat);
                auto& p = paint;
                if (auto i = field(m, "diffuseColor")) p.set_rgb(vec(i));
                if (auto i = field(m, "specularColor")) {
                    auto v = vec(i);
                    p.spec = std::max({v.x, v.y, v.z});
                }
                if (auto i = field(m, "shininess")) p.shine = number(t.at(i));
                if (auto i = field(m, "transparency")) p.alpha = 1 - number(t.at(i));
                check(p.alpha >= 0 && p.alpha <= 1 && p.shine <= 1 && p.spec <= 1);
            }
        // A USE node can change the material. Face colors belong to the geometry.
        auto [entry, fresh] = parsed.try_emplace(g);
        auto& groups = entry->second;
        auto add_group = [&](const Group& group) {
            auto& piece = out.emplace_back();
            piece.local = tr;
            piece.paint = paint;
            piece.geometry = group.geometry;
            if (group.color) piece.paint.set_rgb(*group.color);
        };
        if (!fresh) {
            for (const auto& group : groups) add_group(group);
            return;
        }
        auto binding = field(g, "colorPerVertex"), indices = field(g, "colorIndex");
        std::vector<Vec3> colors;
        if (binding && t.at(binding) == "FALSE") colors = vectors(field(g, "color"), "color");
        std::map<size_t, size_t> by_color;
        auto coords = vectors(field(g, "coord"), "point"),
             normals = vectors(field(g, "normal"), "vector");
        auto ci = field(g, "coordIndex"), ni = field(g, "normalIndex"),
             per = field(g, "normalPerVertex"), ccw = field(g, "ccw");
        check(ci && t.at(ci) == "[");
        std::vector<StepVertex> poly;
        size_t face = 0;
        for (size_t i = ci + 1; i <= end[ci]; ++i) {
            auto id = i == end[ci] ? -1 : integer(t[i]);
            if (id < 0) {
                if (poly.empty()) continue;
                if (ccw && t.at(ccw) == "FALSE") std::reverse(poly.begin(), poly.end());
                size_t color = 0;
                if (!colors.empty()) {
                    color = face;
                    if (indices && end.at(indices) > indices + 1) {
                        check(indices + 1 + face < end[indices]);
                        color = size_t(integer(t.at(indices + 1 + face)));
                    }
                }
                auto [it, first] = by_color.try_emplace(color, out.size());
                if (first) {
                    Group group{out.size() + 1, {}};
                    if (!colors.empty()) group.color = colors.at(color);
                    groups.push_back(group);
                    add_group(group);
                }
                polygon(out[it->second].mesh, std::move(poly));
                poly.clear();
                ++face;
                continue;
            }
            Vec3 normal{};
            if (!normals.empty()) {
                bool flat = per && t.at(per) == "FALSE";
                size_t j = flat ? face : size_t(id);
                if (ni) {
                    auto at = ni + (flat ? face + 1 : i - ci);
                    check(at < end.at(ni));
                    j = integer(t.at(at));
                }
                normal = unit(normals.at(j));
            }
            poly.push_back({mul(coords.at(id), 2540), normal});
        }
    }
    void walk(size_t start, size_t stop, T tr, int depth = 0) {
        check(depth < 64);
        for (size_t i = start; i < stop; ++i) {
            if (t[i] == "DEF") i += 2;
            bool use = t.at(i) == "USE";
            if (!use && (i + 1 >= stop || t[i + 1] != "{")) continue;
            auto n = node(i);
            check(++visits < 50000);
            if (t[n] == "Shape")
                shape(n, tr);
            else if (t[n] == "Group" || t[n] == "Transform" || t[n] == "Separator") {
                auto local = tr;
                if (auto j = field(n, "translation"))
                    local = compose(local, translate(mul(vec(j), 2540)));
                auto c = field(n, "center");
                Vec3 pivot = c ? mul(vec(c), 2540) : Vec3{};
                local = compose(local, translate(pivot));
                if (auto j = field(n, "rotation"))
                    local = compose(local, rotate(vec(j), number(t.at(j + 3))));
                auto so = field(n, "scaleOrientation");
                if (so) local = compose(local, rotate(vec(so), number(t.at(so + 3))));
                if (auto j = field(n, "scale")) local = compose(local, scale(vec(j)));
                if (so) local = compose(local, rotate(vec(so), -number(t.at(so + 3))));
                walk(n + 2, end[n + 1], compose(local, translate(mul(pivot, -1))), depth + 1);
            }
            i = use ? i + 1 : end[n + 1];
        }
    }
};
fs::path resolve(std::string name, const StudioModelRoots& roots) {
    std::replace(name.begin(), name.end(), '\\', '/');
    check(name.find("://") == std::string::npos && !name.starts_with("//") && !name.empty());
    auto dirs = roots.libraries;
    if (name.starts_with("${KIPRJMOD}/")) {
        dirs = {roots.project};
        name.erase(0, 12);
    } else if (name.starts_with("${KICAD") && name.find("_3DMODEL_DIR}/") != std::string::npos) {
        auto stop = name.find('}');
        check(stop == name.find("_3DMODEL_DIR}/") + 12);
        auto key = name.substr(2, stop - 2);
        check(key.find_first_not_of("0123456789", 5) == key.find('_'));
        if (auto env = std::getenv(key.c_str()))
            dirs.emplace_back(env);
        else if (auto current = std::getenv("KICAD10_3DMODEL_DIR"))
            dirs.emplace_back(current);
#ifdef __APPLE__
        else
            dirs.emplace_back("/Applications/KiCad/KiCad.app/Contents/SharedSupport/3dmodels");
#elif defined(_WIN32)
        else if (auto program = std::getenv("ProgramFiles"))
            dirs.push_back(fs::path(program) / "KiCad/10.0/share/kicad/3dmodels");
#else
        else
            dirs.emplace_back("/usr/share/kicad/3dmodels");
#endif
        name.erase(0, stop + 2);
    } else
        dirs.insert(dirs.begin(), roots.project);
    check(name.find('$') == std::string::npos && !name.starts_with("//") &&
          name.find("://") == std::string::npos &&
          name.find('\0') == std::string::npos);
    for (auto& dir : dirs) {
        auto root = dir.string();
        std::replace(root.begin(), root.end(), '\\', '/');
        if (root.empty() || root.starts_with("//") || root.find("://") != std::string::npos) continue;
        std::error_code ec;
        auto base = fs::canonical(dir, ec);
        if (ec) continue;
        auto p = fs::canonical(base / name, ec);
        if (ec) continue;
        auto rel = p.lexically_relative(base);
        if (!rel.empty() && *rel.begin() != ".." && fs::is_regular_file(p)) return p;
    }
    throw std::invalid_argument("model missing or outside local roots");
}
Pieces load(const fs::path& path, size_t remaining) {
    auto ext = lower(path.extension().string());
    check(ext == ".step" || ext == ".stp" || ext == ".wrl");
    auto size = fs::file_size(path);
    check(size <= 64 * 1024 * 1024);
    std::ifstream file(path, std::ios::binary);
    std::string s(size, '\0');
    check(bool(file.read(s.data(), size)));
    if (ext != ".wrl") {
        auto pieces = step_file(s);
        size_t count = 0;
        for (const auto& piece : pieces) count += piece.mesh.triangles.size();
        if (count <= remaining) return pieces;
        // Reduce the arc resolution. Keep all edges of the package.
        return step_file(s, false, 12);
    }
    Vrml vrml(s);
    vrml.walk(0, vrml.t.size(), step_identity);
    return std::move(vrml.out);
}
struct Layout {
    GeneratedFootprint part;
    T origin;
};
Layout layout(const KiCadFootprint& f) {
    using F = PackageFamily;
    Layout l{};
    auto& fp = l.part;
    auto& s = fp.spec;
    Box3 box;
    bool back = f.layer == "B.Cu";
    auto nm = [](double x) {
        check(std::abs(x) < 1e8);
        return std::llround(x * 1000);
    };
    for (auto& p : f.pads) {
        if (p.pad_type != "smd" && p.pad_type != "thru_hole") continue;
        FootprintPad q{};
        q.number = p.pad_number;
        q.shape = p.pad_shape;
        q.type = p.pad_type;
        auto v = p.local_position_um;
        if (back) v.y = -v.y;
        q.x_nm = nm(v.x);
        q.y_nm = nm(v.y);
        q.width_nm = nm(p.size_um.x);
        q.height_nm = nm(p.size_um.y);
        if (std::abs(sin((p.rotation_deg - f.rotation_deg) * rad)) > .707)
            std::swap(q.width_nm, q.height_nm);
        q.drill_nm = nm(p.drill_um);
        if (q.width_nm > 0 && q.height_nm > 0) {
            fp.pads.push_back(q);
            box.add({v.x, v.y, 0});
        }
    }
    check(!fp.pads.empty());
    auto center = mul(add(box.min, box.max), .5);
    auto span = sub(box.max, box.min);
    bool header = fp.pads[0].type == "thru_hole";
    bool chip = !header && fp.pads.size() == 2;
    bool turn = span.y > span.x && chip;
    l.origin = compose(translate({center.x, -center.y, 0}), rz(turn ? -90 : 0));
    if (turn) std::swap(span.x, span.y);
    for (auto& q : fp.pads) {
        q.x_nm -= nm(center.x);
        q.y_nm -= nm(center.y);
        if (turn) {
            std::swap(q.x_nm, q.y_nm);
            q.y_nm = -q.y_nm;
            std::swap(q.width_nm, q.height_nm);
        }
    }
    auto& p = fp.pads[0];
    double a = p.width_nm / 1000., b = p.height_nm / 1000.;
    auto id = lower(f.library_id);
    bool quad = id.find("qfp") != std::string::npos || id.find("qfn") != std::string::npos;
    s.family = header ? F::PinHeader
               : chip ? F::Chip
               : quad ? (id.find("qfn") != std::string::npos ? F::Qfn : F::Qfp)
               : id.find("bga") != std::string::npos ? F::Bga
                                                     : F::Soic;
    s.pins_y = std::max(1, int(fp.pads.size() / 4));
    s.pins_x = s.pins_y;
    s.body_x_nm.nominal_nm = nm(header ? span.x + a * 1.35
                                : chip ? span.x + a * .4
                                       : std::max(a, span.x - a));
    s.body_y_nm.nominal_nm = nm(header ? span.y + b * 1.35
                                : chip ? b * .82
                                : quad ? std::max(b, span.y - b)
                                       : span.y + b);
    s.body_height_nm = nm(header ? 8300
                          : chip ? std::clamp(b * (body(f) == S::Ferrite ? .88 : .52), 120., 3200.)
                                 : 1400.);
    s.lead_span_x_nm.nominal_nm = nm(span.x + .4 * a);
    s.lead_span_y_nm.nominal_nm = nm(span.y + .4 * a);
    s.lead_width_nm.nominal_nm = nm(b * .72);
    s.lead_length_nm.nominal_nm = nm(chip ? std::min(span.x * .4, a * .45) : a * .53);
    s.lead_diameter_nm = nm(p.drill_nm > 0 ? p.drill_nm * .00085 : std::min(a, b) * .45);
    s.ball_diameter_nm = nm(std::min({a, b, 900.}) * .86);
    s.pitch_nm = nm(a * 1.4);
    return l;
}
// Replace the generated pin-one ink disk with a recessed circular bowl.
// Project each ring vertex to the edge of the rectangular lid. Including
// the four corner angles closes the lid without overlapping the recess.
void pin_one(Pieces& pieces) {
    auto& lid = pieces.at(0).mesh;
    auto& mark = pieces.at(1).mesh;
    Box3 body, disk;
    for (auto& v : lid.vertices)
        body.add(v.position_um);
    for (auto& v : mark.vertices)
        disk.add(v.position_um);
    Vec3 center = mul(add(disk.min, disk.max), .5);
    center.z = body.max.z;
    double radius = (disk.max.x - disk.min.x) * .5;
    std::erase_if(lid.triangles, [&](auto t) {
        return std::all_of(t.begin(), t.end(),
                           [&](auto i) { return lid.vertices[i].position_um.z == center.z; });
    });
    std::vector<double> angles;
    for (int i = 0; i < 24; ++i)
        angles.push_back(i * 15 * rad);
    for (double x : {body.min.x, body.max.x})
        for (double y : {body.min.y, body.max.y}) {
            auto a = atan2(y - center.y, x - center.x);
            angles.push_back(a < 0 ? a + 360 * rad : a);
        }
    std::sort(angles.begin(), angles.end());
    auto ring = [&](double a) {
        double x = cos(a), y = sin(a);
        double tx = (x > 0 ? body.max.x - center.x : center.x - body.min.x) / std::max(1e-12, std::abs(x));
        double ty = (y > 0 ? body.max.y - center.y : center.y - body.min.y) / std::max(1e-12, std::abs(y));
        auto at = [&](double r, double z) {
            return StepVertex{{center.x + x * r, center.y + y * r, center.z - z}, {}};
        };
        return std::array{at(std::min(tx, ty), 0), at(radius, 0), at(radius * .76, radius * .27),
                          at(0, radius * .35)};
    };
    mark = {0xffffffff, {}, {}};
    for (size_t i = 0; i < angles.size(); ++i) {
        auto a = ring(angles[i]), b = ring(angles[(i + 1) % angles.size()]);
        for (int j = 0; j < 3; ++j) {
            auto& mesh = j ? mark : lid;
            tri(mesh, a[j], b[j], b[j + 1]);
            if (j != 2) tri(mesh, a[j], b[j + 1], a[j + 1]);
        }
    }
    pieces[1].paint.solid = 0;
}
StepMesh marking(Str text, const Box3& top) {
    // One octal digit per row in 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ order.
    constexpr unsigned glyphs[] = {
        075557, 026227, 071747, 071717, 055711, 074717, 074757, 071111, 075757, 075717, 025755, 065656,
        074447, 065556, 074647, 074644, 074557, 055755, 072227, 011152, 055655, 044447, 057755, 057775,
        075557, 075744, 075573, 065655, 074717, 072222, 055557, 055552, 055775, 055255, 055222, 071247};
    StepMesh m{0xbcbcbcff, {}, {}};
    double size =
        std::min((top.max.x - top.min.x) * .72 / (4 * text.size()), (top.max.y - top.min.y) * .105);
    if (!(size > 0)) return m;
    auto center = mul(add(top.min, top.max), .5);
    for (size_t j = 0; j < text.size(); ++j) {
        char c = text[j];
        if (c >= 'a' && c <= 'z') c -= 32;
        int k = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'Z' ? c - 'A' + 10 : -1;
        if (k < 0) continue;
        for (int i = 0; i < 15; ++i)
            if (glyphs[k] & (1u << (14 - i))) {
                auto v = [&](int dx, int dy) {
                    return StepVertex{{center.x + size * (4 * j + i % 3 + dx - 2. * text.size() + .5),
                                       center.y + size * (2.5 - i / 3 - dy), top.max.z + 1},
                                      {0, 0, 1}};
                };
                tri(m, v(0, 0), v(0, 1), v(1, 1));
                tri(m, v(0, 0), v(1, 1), v(1, 0));
            }
    }
    return m;
}
// Cut the installed leads in the pad frame. Use the cut for the wetting line.
using Cut = std::vector<std::pair<Vec2, Vec2>>;
Cut section(const StudioParts& parts, size_t id, const T& world, double height) {
    Cut edges;
    for (size_t i = parts.footprints.size(); i > 0 && parts.footprints[i - 1] == id; --i) {
        const auto& inst = parts.assembly.instances[i - 1];
        const auto& mesh = parts.assembly.prototypes.at(inst.prototype);
        for (auto indices : mesh.triangles) {
            std::array<Vec3, 3> points;
            for (size_t j = 0; j < 3; ++j) {
                auto p = point(inst.transform, mesh.vertices[indices[j]].position_um);
                auto d = sub(p, point(world, {}));
                auto axis = [&](int k) { return dot(d, {world[k], world[4 + k], world[8 + k]}); };
                points[j] = {axis(0), axis(1), axis(2) - height};
            }
            std::optional<Vec2> start;
            auto a = points.back();
            for (auto b : points) {
                if ((a.z < 0) != (b.z < 0)) {
                    auto p = add(a, mul(sub(b, a), a.z / (a.z - b.z)));
                    if (start) edges.emplace_back(*start, Vec2{p.x, p.y});
                    start = Vec2{p.x, p.y};
                }
                a = b;
            }
        }
    }
    return edges;
}

StepMesh fillet(double radius, Vec2 center, const Cut& pins, bool pin) {
    StepMesh m{0xb9bec4ff, {}, {}};
    std::array<double, 24> wall{};
    for (int j = 0; j < 24; ++j) {
        if (!pin) {
            wall[j] = radius * .54;
            continue;
        }
        Vec2 ray{cos(j * 15 * rad), sin(j * 15 * rad)};
        double nearest = radius;
        for (auto [a, b] : pins) {
            Vec2 edge = b - a;
            double den = cross(ray, edge);
            if (std::abs(den) < 1.e-9) continue;
            double t = cross(a - center, ray) / den;
            double r = cross(a - center, edge) / den;
            if (t >= -1.e-8 && t <= 1.00000001 && r > 0) nearest = std::min(nearest, r);
        }
        if (nearest == radius) return m;
        wall[j] = nearest;
    }
    auto v = [&](int i, int j) {
        j %= 24;
        double t = i / 6., a = j * 15 * rad;
        double r = wall[j] + (radius - wall[j]) * t * t;
        double rise = pin ? 120. : radius - wall[j];
        return StepVertex{{r * cos(a), r * sin(a), rise * (1 - t) * (1 - t)}, {}};
    };
    for (int j = 0; j < 24; ++j)
        for (int i = 0; i < 6; ++i) {
            tri(m, v(i, j), v(i + 1, j), v(i + 1, j + 1));
            tri(m, v(i, j), v(i + 1, j + 1), v(i, j + 1));
        }
    studio_smooth(m);
    return m;
}
void solder(StudioParts& out, size_t id, const KiCadFootprint& f, const Layout& l, const T& world,
            double thickness, size_t& remaining) {
    auto& fp = l.part;
    auto& s = fp.spec;
    auto append = [&](StepMesh m, T tr) {
        if (m.triangles.size() > remaining) return;
        remaining -= m.triangles.size();
        out.assembly.stored_triangles += m.triangles.size();
        out.assembly.prototypes.push_back(std::move(m));
        out.place(out.assembly.prototypes.size() - 1, tr, studio_optics(S::Solder), id);
        ++out.joints;
    };
    // Measure the installed end caps in the pad frame. For asymmetric
    // offsets the two toes need independent planes, even on equal pads.
    Box3 contact;
    if (s.family == PackageFamily::Chip) {
        for (size_t j = out.footprints.size(); j > 0 && out.footprints[j - 1] == id; --j) {
            auto& inst = out.assembly.instances[j - 1];
            for (auto& v : out.assembly.prototypes.at(inst.prototype).vertices) {
                auto delta = sub(point(inst.transform, v.position_um), point(world, {}));
                auto axis = [&](int k) { return dot(delta, {world[k], world[4 + k], world[8 + k]}); };
                Vec3 p{axis(0), axis(1), axis(2)};
                if (p.z >= -1 && p.z <= std::max(200., s.body_height_nm * .00065)) contact.add(p);
            }
        }
        if (contact.empty() || contact.min.z > 25) return;
        SolderComponent c{f.reference, true, {}, step_identity};
        for (auto& q : fp.pads) {
            double x = q.x_nm * .001, y = -q.y_nm * .001;
            bool round = q.shape == "circle" || q.shape == "oval";
            double a = q.width_nm * (round ? .00034 : .00044),
                   b = q.height_nm * (round ? .00032 : .00034);
            double w = x < 0 ? contact.min.x : contact.max.x, h = s.body_height_nm * .00065;
            b = std::min({b, contact.max.y - y, y - contact.min.y});
            if (b <= 0) return;
            c.pads.push_back(
                {{x - a, y - b},
                 {x + a, y + b},
                 0,
                 w,
                 {{{x - a, y - b, 0}, {x + a, y - b, 0}, {x + a, y + b, 0}, {x - a, y + b, 0}}},
                 {{{w, y - b, 0}, {w, y + b, 0}, {w, y + b, h}, {w, y - b, h}}}});
        }
        SolderPreview preview;
        preview.set_enabled(true, {&c, 1});
        for (auto& m : preview.meshes)
            append(std::move(m), world);
        if (preview.joints) return;
    }
    bool through = std::any_of(fp.pads.begin(), fp.pads.end(),
                               [](const auto& pad) { return pad.type == "thru_hole"; });
    Cut pins = through ? section(out, id, world, -thickness - 40 - 120) : Cut{};
    Cut feet;
    if (s.family != PackageFamily::Chip && s.family != PackageFamily::Bga && !through)
        feet = section(out, id, world, 60);
    // The preview owns R/C toes. Extend its same quadratic profile to
    // ferrite terminations and individual gull-wing feet.
    for (auto& q : fp.pads) {
        bool pin = q.type == "thru_hole";
        if (!pin && s.family != PackageFamily::Bga) {
            bool along_y = (s.family == PackageFamily::Qfp || s.family == PackageFamily::Qfn) &&
                           std::abs(q.y_nm) > std::abs(q.x_nm);
            double center = (along_y ? q.y_nm : q.x_nm) * .001;
            bool round = q.shape == "circle" || q.shape == "oval";
            double extent = (along_y ? q.height_nm : q.width_nm) * (round ? .00034 : .00044);
            double outer = -1.e30;
            double half = std::min(.00045 * s.lead_width_nm.nominal_nm,
                                   .00032 * (along_y ? q.width_nm : q.height_nm));
            if (s.family == PackageFamily::Chip) {
                outer = center < 0 ? -contact.min.x : contact.max.x;
            } else {
                // Find the outer wall of this lead at the wetting height.
                double offset = (along_y ? q.x_nm : -q.y_nm) * .001;
                for (auto [a, b] : feet) {
                    if (along_y) {
                        a = {-a.y, a.x};
                        b = {-b.y, b.x};
                    }
                    if (a.y > b.y) std::swap(a, b);
                    if (a.y > offset || b.y < offset || b.y == a.y) continue;
                    double x = a.x + (b.x - a.x) * (offset - a.y) / (b.y - a.y);
                    if (std::abs(x - center) < extent) outer = std::max(outer, center < 0 ? -x : x);
                }
            }
            double reach = std::abs(center) + extent - outer;
            if (reach <= 0 || reach >= 2 * extent) continue;
            auto local = compose(translate({q.x_nm * .001, -q.y_nm * .001, 0}),
                                 rz((along_y ? -90 : 0) + (center < 0 ? 180 : 0)));
            StepMesh toe{0xb9bec4ff, {}, {}};
            auto v = [&](double t, double y) {
                return StepVertex{
                    {extent - reach * (1 - t * t), y, 60. * (1 - t) * (1 - t)}, {}};
            };
            for (int j = 0; j < 6; ++j) {
                double a = j / 6., b = (j + 1) / 6.;
                tri(toe, v(a, -half), v(b, -half), v(b, half));
                tri(toe, v(a, -half), v(b, half), v(a, half));
            }
            studio_smooth(toe);
            append(std::move(toe), compose(world, local));
            continue;
        }
        double r = .00046 * std::min(q.width_nm, q.height_nm);
        Vec2 center{q.x_nm * .001, -q.y_nm * .001};
        auto m = fillet(r, center, pins, pin);
        if (m.triangles.empty()) continue;
        auto tr = compose(world, translate({center.x, center.y, pin ? -thickness - 40 : 0}));
        append(std::move(m), pin ? compose(tr, scale({1, 1, -1})) : tr);
    }
}
} // namespace
StudioOptics studio_optics(StudioSurface s) {
    StudioOptics p;
    p.surface = s;
    switch (s) {
    case S::Nylon:
        break;
    case S::Cream:
        p.base_rgb = {.87, .82, .7};
        p.roughness = .35;
        p.subsurface_tint = {.085, .06, .028};
        break;
    case S::Steel:
        p.base_rgb = {.56, .59, .62};
        p.metalness = 1;
        p.roughness = .22;
        break;
    case S::Ceramic:
        p.base_rgb = {.57, .35, .18};
        p.roughness = .38;
        p.clearcoat = .12;
        break;
    case S::Lens:
        p.base_rgb = {.82, .94, .97};
        p.transmission = .8;
        p.ior = 1.49;
        p.roughness = .09;
        p.clearcoat = .9;
        break;
    case S::Epoxy:
        p.base_rgb = {.018, .019, .021};
        p.roughness = .54;
        break;
    case S::Ferrite:
        p.base_rgb = {.14, .145, .15};
        p.roughness = .56;
        break;
    case S::Etch:
        p.base_rgb = {.52, .5, .46};
        p.roughness = .7;
        break;
    case S::Solder:
        p.base_rgb = {.72, .74, .76};
        p.metalness = 1;
        p.roughness = .14;
        break;
    case S::Mask:
        p.base_rgb = {.012, .18, .07};
        p.clearcoat = .55;
        p.roughness = .26;
        break;
    }
    return p;
}
Vec3 studio_interpolate(Vec3 a, Vec3 b, Vec3 c, double u, double v) {
    return unit(add(mul(a, 1 - u - v), add(mul(b, u), mul(c, v))));
}
void studio_smooth(StepMesh& m, double deg) {
    using Key = std::array<double, 3>;
    std::map<Key, std::vector<Vec3>> fans;
    auto key = [](Vec3 p) { return Key{p.x, p.y, p.z}; };
    StepMesh split{m.rgba, {}, {}};
    std::vector<Vec3> normals;
    for (auto& t : m.triangles) {
        auto a = m.vertices.at(t[0]), b = m.vertices.at(t[1]), c = m.vertices.at(t[2]);
        auto before = split.triangles.size();
        tri(split, a, b, c);
        if (before == split.triangles.size()) continue;
        auto n = unit(cross(sub(b.position_um, a.position_um), sub(c.position_um, a.position_um)));
        normals.push_back(n);
        for (auto v : {a, b, c}) {
            auto& fan = fans[key(v.position_um)];
            if (std::find(fan.begin(), fan.end(), n) == fan.end()) {
                check(fan.size() < 1024);
                fan.push_back(n);
            }
        }
    }
    double limit = cos(std::clamp(deg, 0., 180.) * rad);
    for (size_t i = 0; i < split.vertices.size(); ++i) {
        auto& v = split.vertices[i];
        if (v.normal == Vec3{})
            for (auto other : fans.at(key(v.position_um)))
                if (dot(normals[i / 3], other) >= limit - 1e-12) v.normal = add(v.normal, other);
        v.normal = unit(v.normal);
    }
    m = std::move(split);
}
void StudioParts::place(size_t p, const T& tr, StudioOptics mat, size_t id) {
    assembly.instances.push_back({p, tr});
    materials.push_back(mat);
    footprints.push_back(id);
}
std::array<Vec3, 3> studio_normal_matrix(const StepTransform& t) {
    Vec3 x{t[0], t[4], t[8]}, y{t[1], t[5], t[9]}, z{t[2], t[6], t[10]};
    double det = dot(x, cross(y, z));
    check(std::isfinite(det) && std::abs(det) > 1e-15);
    return {mul(cross(y, z), 1 / det), mul(cross(z, x), 1 / det), mul(cross(x, y), 1 / det)};
}

void studio_faces(const StepMesh& mesh, const StepTransform& tr,
                  const std::function<void(const StudioFace&)>& emit) {
    auto [x, y, z] = studio_normal_matrix(tr);
    for (auto indices : mesh.triangles) {
        StudioFace face;
        for (size_t i = 0; i < face.size(); ++i) {
            auto& v = mesh.vertices.at(indices[i]);
            auto n = v.normal;
            face[i] = {point(tr, v.position_um), add(add(mul(x, n.x), mul(y, n.y)), mul(z, n.z))};
        }
        emit(face);
    }
}

StudioModels StudioParts::take_models() && {
    auto library = std::make_shared<const std::vector<StepMesh>>(std::move(assembly.prototypes));
    StudioModels result;
    for (size_t i = 0; i < assembly.instances.size(); ++i) {
        auto& dst = result[footprints.at(i)];
        dst.library = library;
        dst.instances.push_back(assembly.instances[i]);
        dst.materials.push_back(materials.at(i));
    }
    return result;
}

StudioModels StudioParts::models() const {
    StudioModels result;
    std::map<std::tuple<size_t, size_t, unsigned>, size_t> seen;
    for (size_t i = 0; i < assembly.instances.size(); ++i) {
        auto inst = assembly.instances[i];
        auto& dst = result[footprints.at(i)];
        auto rgb = materials.at(i).base_rgb;
        auto byte = [](double x) { return unsigned(255 * sqrt(std::clamp(x, 0., 1.)) + .5); };
        unsigned rgba = byte(rgb.x) << 24 | byte(rgb.y) << 16 | byte(rgb.z) << 8 | 255;
        auto [it, fresh] =
            seen.try_emplace(std::tuple{footprints[i], inst.prototype, rgba}, dst.prototypes.size());
        if (fresh) {
            auto mesh = assembly.prototypes.at(inst.prototype);
            mesh.rgba = rgba;
            dst.stored_triangles += mesh.triangles.size();
            dst.prototypes.push_back(std::move(mesh));
        }
        inst.prototype = it->second;
        dst.instances.push_back(inst);
        dst.materials.push_back(materials.at(i));
    }
    return result;
}
StudioParts studio_load_parts(const KiCadPcb& board, const StudioModelRoots& roots) {
    StudioParts out;
    auto& assembly = out.assembly;
    struct Ref {
        size_t id;
        Paint paint;
        T tr;
    };
    std::map<fs::path, std::vector<Ref>> cache;
    std::map<std::string, std::vector<Ref>> generated;
    size_t remaining = roots.triangle_budget;
    auto store = [&](Pieces pieces) {
        size_t count = 0;
        std::map<size_t, size_t> sizes;
        for (const auto& p : pieces) {
            for (double value : p.local) check(std::abs(value) < 1e15);
            auto n = p.mesh.triangles.size();
            if (p.geometry) n = sizes.try_emplace(p.geometry, n).first->second;
            count += n;
        }
        if (count > remaining) throw std::length_error("Studio triangle budget exceeded");
        std::map<size_t, size_t> unique;
        std::vector<Ref> refs;
        for (auto& p : pieces) {
            if (p.geometry && unique.contains(p.geometry)) {
                refs.push_back({unique.at(p.geometry), p.paint, p.local});
                continue;
            }
            studio_smooth(p.mesh, roots.crease_deg);
            if (p.mesh.triangles.empty()) continue;
            if (p.geometry) unique.emplace(p.geometry, assembly.prototypes.size());
            refs.push_back({assembly.prototypes.size(), p.paint, p.local});
            assembly.stored_triangles += p.mesh.triangles.size();
            assembly.prototypes.push_back(std::move(p.mesh));
        }
        check(!refs.empty());
        return refs;
    };
    double thickness = std::clamp(board.stackup.board_thickness_um.value_or(1600), 200., 10000.);
    for (size_t i = 0; i < board.footprints.size(); ++i) {
        auto& f = board.footprints[i];
        if (f.dnp) continue;
        double side = f.layer == "B.Cu" ? -1 : 1;
        auto world = compose(translate({f.position_um.x, f.position_um.y, side * (thickness * .5 + 20)}),
                             compose(rz(-f.rotation_deg), scale({1, -side, side})));
        auto kind = body(f);
        auto place = [&](const std::vector<Ref>& refs, const T& tr) {
            size_t count = 0;
            for (auto& ref : refs) count += assembly.prototypes[ref.id].triangles.size();
            if (count > remaining) throw std::length_error("Studio triangle budget exceeded");
            remaining -= count;
            Box3 top;
            for (auto& ref : refs) {
                auto mat = ref.paint.finish(kind);
                out.place(ref.id, compose(world, compose(tr, ref.tr)), mat, i);
                if ((kind == S::Ferrite || kind == S::Epoxy) && mat.surface == kind) {
                    for (auto& v : assembly.prototypes[ref.id].vertices) {
                        auto p = point(ref.tr, v.position_um);
                        if (p.z > top.max.z + .01) top = {};
                        if (p.z >= top.max.z - .01) top.add(p);
                    }
                }
            }
            if (!top.empty()) {
                auto label = kind == S::Epoxy ? f.reference + " " + f.value : f.value;
                if (!label.empty()) {
                    auto m = marking(label.substr(0, 16), top);
                    if (!m.triangles.empty() && m.triangles.size() <= remaining) {
                        remaining -= m.triangles.size();
                        assembly.stored_triangles += m.triangles.size();
                        assembly.prototypes.push_back(std::move(m));
                        out.place(assembly.prototypes.size() - 1, compose(world, tr),
                                  studio_optics(S::Etch), i);
                    }
                }
            }
        };
        bool loaded = false;
        if (f.top_level_index < board.root.size())
            for (auto m : board.root.items[f.top_level_index].find_all("model")) {
                const auto* hide = m->find("hide");
                if ((hide && (hide->size() == 1 || hide->items[1].atom == "yes")) ||
                    std::any_of(m->items.begin() + 1, m->items.end(),
                                [](const auto& item) { return !item.quoted && item.atom == "hide"; }))
                    continue;
                std::string name;
                try {
                    name = m->atom_at(1);
                    auto path = resolve(name, roots);
                    auto tr = model_transform(*m);
                    if (!cache.contains(path)) cache.emplace(path, store(load(path, remaining)));
                    place(cache.at(path), tr);
                    loaded = true;
                    ++out.loaded;
                } catch (const std::exception& e) {
                    out.diagnostics.push_back(f.reference + " " + name + " " + e.what());
                }
            }
        if (loaded && !roots.solder) continue;
        try {
            auto l = layout(f);
            if (!loaded) {
                auto key = generate_package_3d(l.part).step;
                if (!generated.contains(key)) {
                    auto pieces = step_file(key, true);
                    if (l.part.spec.family != PackageFamily::Chip &&
                        l.part.spec.family != PackageFamily::PinHeader)
                        pin_one(pieces);
                    auto refs = store(std::move(pieces));
                    if (l.part.spec.family == PackageFamily::PinHeader)
                        for (auto& ref : refs)
                            if (ref.paint.solid >= 2)
                                for (auto& v : assembly.prototypes[ref.id].vertices)
                                    if (v.position_um.z == 0) v.position_um.z = -thickness - 900;
                    generated.emplace(key, std::move(refs));
                }
                place(generated.at(key), l.origin);
                ++out.fallback;
            }
            if (roots.solder) solder(out, i, f, l, compose(world, l.origin), thickness, remaining);
        } catch (const std::exception& e) {
            out.diagnostics.push_back(f.reference + " " + e.what());
        }
    }
    return out;
}
} // namespace kr
