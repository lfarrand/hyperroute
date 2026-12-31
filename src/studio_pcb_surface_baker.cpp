// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/studio_pcb_surface_baker.hpp"
#include "board_shapes.hpp"
#include "kr/gui_schematic.hpp"
#include "kr/gui_xray_view.hpp"
#include <numbers>
#include <stdexcept>
#ifdef KR_STUDIO_FREETYPE
#include <ft2build.h>
#include FT_FREETYPE_H
#endif

namespace kr::studio {
namespace {
using Node = KiCadSExpr;
using Ring = std::vector<Vec2>;
constexpr double pi = std::numbers::pi;
bool has(const Node* n, std::string_view key) {
    if (!n) return false;
    if (auto f = n->find(key)) return f->size() == 1 || f->atom_at(1) == "yes";
    return std::any_of(n->items.begin(), n->items.end(), [&](auto& a) { return !a.is_list && a.atom == key; });
}
double margin(const Node* n, std::string_view key, double fallback) {
    auto f = n ? n->find(key) : nullptr;
    return f ? 1000 * f->number_at(1) : fallback;
}
struct Raster {
    Board& b;
    unsigned side;
    double x(int i) const { return b.bounds.x0 + (i + 0.5) * b.pitch_um; }
    double y(int j) const { return b.bounds.y0 + (j + 0.5) * b.pitch_um; }
    int col(double u) const {
        return int(std::clamp(std::ceil((u - b.bounds.x0) / b.pitch_um - 0.5), 0., double(b.width)));
    }
    int row(double v) const {
        return int(std::clamp(std::ceil((v - b.bounds.y0) / b.pitch_um - 0.5), 0., double(b.height)));
    }
    unsigned& pixel(int i, int j) { return b.texels[(side * b.height + j) * b.width + i]; }

    // Parity scan conversion handles cutouts and the doubled bridges of zone fills.
    void polygon(const Ring& ring, unsigned bits, bool flip = false) {
        std::vector<std::vector<double>> spans(b.height);
        Vec2 a = ring.back();
        for (auto c : ring) {
            for (int j = row(std::min(a.y, c.y)); j < row(std::max(a.y, c.y)); ++j)
                spans[j].push_back(a.x + (c.x - a.x) * ((y(j) - a.y) / (c.y - a.y)));
            a = c;
        }
        for (unsigned j = 0; j < b.height; ++j) {
            auto& s = spans[j];
            std::sort(s.begin(), s.end());
            for (size_t k = 1; k < s.size(); k += 2)
                for (int i = col(s[k - 1]), end = col(s[k]); i < end; ++i) {
                    auto& p = pixel(i, j);
                    p = flip ? p ^ bits : p | bits;
                }
        }
    }
    void draw(const Shape& s, unsigned bits, double expand = 0) {
        if (s.kind == Shape::Kind::Polygon && s.pts.size() > 20 && s.holes.empty() && !expand) {
            polygon(s.pts, bits);
            return;
        }
        Box r = s.bbox().inflated(std::max(0., expand));
        for (int j = row(r.y0); j < row(r.y1); ++j)
            for (int i = col(r.x0); i < col(r.x1); ++i) {
                Vec2 p{x(i), y(j)};
                bool inside = point_in_shape(p, s);
                if (expand > 0) inside = dist_point_shape(p, s) <= expand;
                if (expand < 0 && inside) {
                    double depth =
                        s.kind == Shape::Kind::Polygon
                            ? dist_point_polyline_closed(p, s.pts)
                            : s.r - (s.kind == Shape::Kind::Circle ? norm(p - s.a) : dist_point_segment(p, s.a, s.b));
                    inside = depth >= -expand;
                }
                if (inside) pixel(i, j) |= bits;
            }
    }
};

struct Font {
#ifdef KR_STUDIO_FREETYPE
    FT_Library lib{};
    FT_Face face{};
    ~Font() {
        if (face) FT_Done_Face(face);
        if (lib) FT_Done_FreeType(lib);
    }
    // Rasterize at 96 pixels per em. Inverse-map texel centres into each
    // glyph bitmap so that rotated diagonals cannot leave gaps.
    void print(Raster raster, std::string_view line, DrawingTextStyle style, Vec2 anchor, double angle, double ax,
               double ay, unsigned bits) {
        std::vector<unsigned> codes;
        for (unsigned char c : line) {
            if (c < 128)
                codes.push_back(c);
            else if (c >= 192)
                codes.push_back(c & (c < 224 ? 31 : c < 240 ? 15 : 7));
            else if (!codes.empty())
                codes.back() = (codes.back() << 6) | (c & 63);
        }
        double sx = style.width * 1000 / 70 * (style.mirror ? -1 : 1), sy = style.height * 1000 / 70;
        auto load = [&](unsigned c) {
            if (FT_Load_Char(face, c, FT_LOAD_RENDER | FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP))
                throw std::runtime_error("Glyph load failed");
            return face->glyph;
        };
        double width = 0;
        for (auto c : codes)
            width += load(c)->advance.x / 64.;
        double cursor = -ax * width;
        for (auto c : codes) {
            auto g = load(c);
            auto& m = g->bitmap;
            Vec2 origin{(cursor + g->bitmap_left) * sx, ((1 - ay) * 70 - g->bitmap_top) * sy};
            Box box;
            for (double u : {0., m.width * sx})
                for (double v : {0., m.rows * sy})
                    box.add(anchor + rotate(origin + Vec2{u, v}, -angle));
            for (int j = raster.row(box.y0); j < raster.row(box.y1); ++j)
                for (int i = raster.col(box.x0); i < raster.col(box.x1); ++i) {
                    auto p = rotate(Vec2{raster.x(i), raster.y(j)} - anchor, angle) - origin;
                    double u = p.x / sx, v = p.y / sy;
                    if (u >= 0 && u < m.width && v >= 0 && v < m.rows && m.buffer[int(v) * m.pitch + int(u)] >= 128)
                        raster.pixel(i, j) |= bits;
                }
            cursor += g->advance.x / 64.;
        }
    }
    void init(std::span<const unsigned char> data) {
        if (FT_Init_FreeType(&lib) || FT_New_Memory_Face(lib, data.data(), data.size(), 0, &face) ||
            FT_Set_Pixel_Sizes(face, 0, 96))
            throw std::invalid_argument("Invalid studio typeface");
    }
#else
    void init(std::span<const unsigned char>) {
        throw std::invalid_argument("Build with KR_STUDIO_FREETYPE for font data");
    }
#endif
};
void lettering(Raster raster, const Node& n, const KiCadFootprint* fp, unsigned bits, [[maybe_unused]] Font& font) {
    auto at = n.find("at"), e = n.find("effects");
    if (!at || !e || has(&n, "hide") || has(e, "hide")) return;
    auto value = n.atom_at(n.head() == "gr_text" ? 1 : 2);
    if (fp && (value == "${REFERENCE}" || value == "%R")) value = fp->reference;
    if (fp && (value == "${VALUE}" || value == "%V")) value = fp->value;
    auto style = drawing_text_style(n, "", false);
    if (style.width <= 0 || style.height <= 0) return;
    Vec2 anchor{at->number_at(1) * 1000, at->number_at(2) * 1000};
    if (fp) anchor = fp->position_um + rotate(anchor, -fp->rotation_deg);
    double angle = at->size() > 3 ? at->number_at(3) : 0;
    auto j = e->find("justify");
    double ax = has(j, "left") ? 0 : has(j, "right") ? 1 : 0.5, ay = has(j, "top") ? 0 : has(j, "bottom") ? 1 : 0.5;
    double dy = -ay * std::count(value.begin(), value.end(), '\n');
    for (size_t start = 0; start < value.size();) {
        size_t end = value.find('\n', start);
        auto line = value.substr(start, end - start);
        start = end == std::string::npos ? value.size() : end + 1;
        auto base = anchor + rotate({0, dy++ * 1500 * style.height}, -angle);
#ifdef KR_STUDIO_FREETYPE
        bool unicode = std::any_of(line.begin(), line.end(), [](unsigned char c) { return c >= 128; });
        if (font.face && (unicode || (!style.face.empty() && style.face != "KiCad Font"))) {
            font.print(raster, line, style, base, angle, ax, ay, bits);
            continue;
        }
#endif
        style.face.clear();
        for (char& c : line)
            if (c < 32 || c > 126) c = '?';
        schematic::Sheet sheet{};
        sheet.texts.push_back({schematic::Ink::Label, {}, line, style.height, false, ax, ay, style});
        std::vector<DrawingBounds> bounds;
        std::vector<schematic::Stroke> strokes;
        audit_sheet(sheet, bounds, &strokes);
        for (auto& stroke : strokes) {
            auto point = [&](int k) {
                auto p = stroke.points[k];
                return base + rotate({1000 * p.x, 1000 * p.y}, -angle);
            };
            raster.draw(Shape::capsule(point(0), point(1), stroke.width * 500), bits);
        }
    }
}
void artwork(Raster raster, const Node& root, const KiCadFootprint* fp, Font& font) {
    for (auto& n : root.items) {
        if (!n.is_list) continue;
        auto layer = n.find("layer");
        if (!layer) continue;
        auto& name = layer->atom_at(1);
        unsigned bits = 0;
        if (name == (raster.side ? "B.SilkS" : "F.SilkS")) bits = Ink;
        if (name == (raster.side ? "B.Mask" : "F.Mask")) bits = Opening;
        if (name == (raster.side ? "B.Cu" : "F.Cu")) bits = Copper;
        if (!bits) continue;
        auto& kind = n.head();
        if (kind == "gr_text" || kind == "fp_text" || kind == "property")
            lettering(raster, n, fp, bits, font);
        else if (kind.starts_with("gr_") || kind.starts_with("fp_")) {
            std::vector<Shape> shapes;
            if (kind.ends_with("_curve")) {
                auto world = [&](Vec2 v) { return fp ? fp->position_um + rotate(v, -fp->rotation_deg) : v; };
                auto shape = detail::read_outline_shape(n, world, name);
                auto stroke = n.find("stroke");
                double width = margin(stroke ? stroke : &n, "width", 100);
                for (auto& segment : detail::outline_segments(shape, width / 2))
                    shapes.push_back(Shape::capsule(segment.a, segment.b, segment.half_stroke_um));
            } else {
                detail::copper_graphic_shapes(n, fp, shapes);
            }
            for (auto& s : shapes)
                raster.draw(s, bits);
        }
    }
}
Ring drill(const Shape& s) {
    Ring path;
    Vec2 a = s.a, b = s.kind == Shape::Kind::Circle ? a : s.b;
    double phase = std::atan2(b.y - a.y, b.x - a.x) - pi / 2;
    int steps = arc_chord_count(s.r, pi, 1, 12);
    for (int k = 0; k < 2; ++k)
        for (int i = 0; i <= steps; ++i) {
            double t = phase + pi * (k + double(i) / steps);
            path.push_back((k ? a : b) + Vec2{std::cos(t), std::sin(t)} * s.r);
        }
    return path;
}
struct Cut {
    Ring path;
    bool plated;
};
void mesh(Board& b, const std::vector<Cut>& cuts) {
    Ring path;
    float z = static_cast<float>(b.thickness_um / 2);
    auto point = [](Vec2 p, float h) { return Float3{float(p.x), float(p.y), h}; };
    for (auto& cut : cuts) {
        auto& loop = cut.path;
        // Retrace bridges outside the board so the parity sweep leaves
        // uninterrupted spans on either side of each drill.
        Vec2 link{b.bounds.x0 - 1, loop.front().y};
        path.push_back(link);
        path.insert(path.end(), loop.begin(), loop.end());
        path.push_back(loop.front());
        path.push_back(link);
        Vec2 a = loop.back();
        Surface s = cut.plated ? Surface::Barrel : Surface::Edge;
        for (Vec2 c : loop) {
            if (norm(a - c) > 0.001) {
                b.triangles.push_back({point(a, z), point(c, z), point(a, -z), s});
                b.triangles.push_back({point(c, z), point(c, -z), point(a, -z), s});
            }
            a = c;
        }
    }
    for (auto& t : xray_triangulate(path)) {
        b.triangles.push_back({point(t[0], z), point(t[1], z), point(t[2], z), Surface::Front});
        b.triangles.push_back({point(t[0], -z), point(t[2], -z), point(t[1], -z), Surface::Back});
    }
}
// Smooth the height field only. The stencil remains exact, even along
// negative mask expansions, drill rims and sub-texel bevels.
void relief(Raster r, double copper, double mask) {
    auto& b = r.b;
    int w = b.width, h = b.height;
    int radius = std::clamp(int(std::min(32., std::round(20 / b.pitch_um))), 1, 32);
    std::vector<float> temp(w * h);
    auto height = [&](unsigned p) {
        return p & Void ? 0. : (p & Copper ? copper : 0) + (p & Opening ? 0 : mask) + (p & Ink ? 12. : 0);
    };
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i) {
            auto& p = r.pixel(i, j);
            if (p & Void) p = Void;
            if (p & (Opening | Pad | Void)) p &= ~Ink;
        }
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i) {
            double v = 0;
            for (int k = -radius; k <= radius; ++k)
                v += height(r.pixel(std::clamp(i + k, 0, w - 1), j)) * (radius + 1 - std::abs(k));
            temp[j * w + i] = static_cast<float>(v / ((radius + 1) * (radius + 1)));
        }
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i) {
            double v = 0;
            for (int k = -radius; k <= radius; ++k)
                v += temp[std::clamp(j + k, 0, h - 1) * w + i] * (radius + 1 - std::abs(k));
            r.pixel(i, j) |= unsigned(std::clamp(std::round(v / ((radius + 1) * (radius + 1))), 0., 255.)) << 8;
        }
    auto z = [&](int i, int j) {
        return double((r.pixel(std::clamp(i, 0, w - 1), std::clamp(j, 0, h - 1)) >> 8) & 255);
    };
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i) {
            double dx = z(i - 1, j) - z(i + 1, j), dy = z(i, j - 1) - z(i, j + 1);
            double scale = 127 / std::hypot(dx, dy, 2 * b.pitch_um);
            r.pixel(i, j) |=
                (unsigned(std::round(128 + scale * dx)) << 16) | (unsigned(std::round(128 + scale * dy)) << 24);
        }
}
void face(Board& b, const KiCadPcb& pcb, unsigned side, const std::vector<Cut>& cuts, Font& font, Mask colour) {
    Raster r{b, side};
    auto cu = side ? "B.Cu" : "F.Cu", mask = side ? "B.Mask" : "F.Mask";
    for (auto& c : cuts)
        r.polygon(c.path, Void, true);
    for (auto& s : pcb.segments)
        if (s.layer == cu) r.draw(Shape::capsule(s.start_um, s.end_um, s.width_um / 2), Copper);
    for (auto& arc : pcb.arcs)
        if (arc.layer == cu)
            for (auto& s : arc.chords())
                r.draw(Shape::capsule(s.start_um, s.end_um, s.width_um / 2), Copper);
    for (auto& z : pcb.zones) {
        if (z.is_keepout) continue;
        for (auto& p : z.filled_polygons)
            if (p.layer == cu || p.layer == mask) r.draw(Shape::polygon(p.pts_um), p.layer == cu ? Copper : Opening);
        // An unfilled copper outline is not evidence of poured copper.
        if (z.on_layer(mask) && z.filled_polygons.empty()) r.draw(z.area(), Opening);
    }
    for (auto& v : pcb.vias)
        if (v.spans_layer(cu) || v.span_layers.empty()) {
            auto p = resolve_via_protection(v.protection, pcb.via_defaults);
            bool exposed = (side ? p.tent_back : p.tent_front) == ViaFeature::No;
            r.draw(Shape::circle(v.position_um, v.size_um / 2), Copper | Pad | (exposed ? unsigned(Opening) : 0u));
        }
    artwork(r, pcb.root, nullptr, font);
    double global = margin(pcb.root.find("setup"), "pad_to_mask_clearance", 0);
    for (auto& fp : pcb.footprints) {
        auto& n = pcb.root.items.at(fp.top_level_index);
        auto pads = n.find_all("pad");
        double local = margin(&n, "solder_mask_margin", global);
        for (size_t i = 0; i < fp.pads.size(); ++i) {
            auto& pad = fp.pads[i];
            auto pn = i < pads.size() ? pads[i] : nullptr;
            auto layers = pn ? pn->find("layers") : nullptr;
            bool open = has(layers, "*.Mask") || has(layers, mask);
            if (!open && !pad.on_layer(cu)) continue;
            auto shapes = detail::checked_pad_copper(pad, pn);
            if (pad.pad_shape == "trapezoid") shapes = {detail::trapezoid_pad_shape(pad, pn)};
            if (shapes.empty()) shapes.push_back(pad.copper_shape_world());
            double expansion = margin(pn, "solder_mask_margin", local);
            // Shrink the whole rounded land. Eroding each of its component
            // bars separately would leave gaps at their joins.
            if (open && expansion < 0 && pad.pad_shape == "roundrect" && pad.roundrect_rratio) {
                Vec2 size = pad.size_um + Vec2{2 * expansion, 2 * expansion};
                if (size.x > 0 && size.y > 0) {
                    double radius = std::min(pad.size_um.x, pad.size_um.y) * *pad.roundrect_rratio;
                    std::vector<Shape> window;
                    auto centre = pad.position_um + rotate(pad.drill_offset_um, -pad.rotation_deg);
                    append_rounded_rect_shapes(centre, size, std::max(0., radius + expansion), pad.rotation_deg,
                                               window);
                    for (auto& piece : window)
                        r.draw(piece, Opening);
                }
                open = false;
            }
            for (auto& s : shapes) {
                unsigned bits = Pad;
                if (pad.on_layer(cu) && pad.pad_type != "np_thru_hole") bits |= Copper;
                r.draw(s, bits);
                if (open) r.draw(s, Opening, expansion);
            }
        }
        artwork(r, n, &fp, font);
    }
    double film = 15;
    for (auto& layer : pcb.stackup.solder_masks)
        if (layer.name == mask) film = layer.thickness_um.value_or(film);
    auto layer = pcb.stackup.find_copper(cu);
    relief(r, layer ? layer->thickness_um.value_or(35) : 35, film);
    // Linear reflectance at nominal film thickness, with a two-way
    // Beer-Lambert substrate contribution through the tinted film.
    constexpr std::array<Float3, 6> tints{{{.012f, .14f, .045f},
                                           {.012f, .014f, .016f},
                                           {.74f, .76f, .72f},
                                           {.009f, .044f, .27f},
                                           {.36f, .014f, .009f},
                                           {.16f, .025f, .23f}}};
    auto tint = tints.at(unsigned(colour));
    auto pigment = [&](Float3 base) {
        auto channel = [&](float v, float x) {
            float t = .32f * std::pow(v, float(film / 30));
            return v * (1 - t) + x * t;
        };
        return Float3{channel(tint.x, base.x), channel(tint.y, base.y), channel(tint.z, base.z)};
    };
    b.mask_rgb[side] = pigment({.19f, .18f, .08f});
    b.masked_copper_rgb[side] = pigment({.95f, .61f, .46f});
}
} // namespace
Board bake(const KiCadPcb& pcb, BakeOptions opt) {
    Board b;
    auto loops = detail::density_contours(pcb);
    if (loops.empty()) throw std::invalid_argument("A closed board outline is required");
    std::vector<Cut> cuts;
    for (auto& ring : loops) {
        for (auto p : ring)
            b.bounds.add(p);
        cuts.push_back({std::move(ring), false});
    }
    for (auto& fp : pcb.footprints)
        for (auto& pad : fp.pads)
            if (auto s = pad.hole_shape_world()) cuts.push_back({drill(*s), pad.pad_type != "np_thru_hole"});
    for (auto& v : pcb.vias)
        if (v.drill_um > 0) cuts.push_back({drill(Shape::circle(v.position_um, v.drill_um / 2)), true});
    auto limit = std::min(4096u, opt.max_dimension);
    double w = b.bounds.x1 - b.bounds.x0, h = b.bounds.y1 - b.bounds.y0;
    if (!(opt.pitch_um > 0 && std::isfinite(opt.pitch_um) && limit && w > 0 && h > 0 && opt.texture_budget >= 8))
        throw std::invalid_argument("Invalid bake dimensions");
    b.pitch_um = std::max({std::min(25., opt.pitch_um), w / limit, h / limit});
    for (;;) {
        b.width = std::min(limit, unsigned(std::ceil(w / b.pitch_um)));
        b.height = std::min(limit, unsigned(std::ceil(h / b.pitch_um)));
        if (8ull * b.width * b.height <= opt.texture_budget) break;
        b.pitch_um *= std::max(1.01, std::sqrt(8. * b.width * b.height / opt.texture_budget));
    }
    b.texels.resize(2 * b.width * b.height, Void);
    b.thickness_um = pcb.stackup.board_thickness_um.value_or(margin(pcb.root.find("general"), "thickness", 1600));
    if (!(b.thickness_um > 0 && std::isfinite(b.thickness_um)))
        throw std::invalid_argument("Invalid board thickness");
    mesh(b, cuts);
    Font font;
    if (!opt.font.empty()) font.init(opt.font);
    for (unsigned side : {0u, 1u})
        face(b, pcb, side, cuts, font, opt.mask);
    b.coat_roughness = opt.mask == Mask::MatteBlack ? .56f : .23f;
    // Approximate normal-incidence linear RGB F0 and perceptual roughness.
    constexpr std::array<Float3, 4> metal{{{.98f, .78f, .34f}, {.75f, .76f, .74f}, {.97f, .96f, .92f}, {.95f, .64f, .54f}}};
    b.metal_rgb = metal.at(unsigned(opt.finish));
    b.metal_roughness = std::array{.29f, .38f, .21f, .32f}.at(unsigned(opt.finish));
    return b;
}
} // namespace kr::studio
