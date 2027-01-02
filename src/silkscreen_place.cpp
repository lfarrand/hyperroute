// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/silkscreen_place.hpp"

#include "board_shapes.hpp"
#include "kr/gui_schematic.hpp"
#include "kr/placement_io.hpp"
#include "kr/text_collision_audit.hpp"
#include "obstacles.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

namespace kr {
namespace {

using Node = KiCadSExpr;
constexpr double kUmPerMm = 1000.0;
constexpr double kAngleTolDeg = 1e-4;
constexpr double kCoordTolUm = 0.5;
constexpr double kSizeTolMm = 1e-4;

std::string normalize_silk_layer(std::string_view raw) {
    if (raw == "F.Silkscreen") return "F.SilkS";
    if (raw == "B.Silkscreen") return "B.SilkS";
    return std::string(raw);
}

bool is_silk_layer(std::string_view layer) {
    return layer == "F.SilkS" || layer == "B.SilkS";
}

bool is_mask_layer(std::string_view layer) {
    return layer == "F.Mask" || layer == "B.Mask";
}

double normalize_angle_deg(double deg) {
    if (!std::isfinite(deg)) return 0.0;
    double a = std::fmod(deg, 360.0);
    if (a < 0.0) a += 360.0;
    if (a < kAngleTolDeg || std::abs(a - 360.0) < kAngleTolDeg) a = 0.0;
    return a;
}

bool is_upright_angle(double deg, bool allow_vertical) {
    const double a = normalize_angle_deg(deg);
    if (std::abs(a) < kAngleTolDeg) return true;
    if (allow_vertical && std::abs(a - 90.0) < kAngleTolDeg) return true;
    return false;
}

std::string format_double_classic(double v, int max_decimals = 6) {
    if (!std::isfinite(v)) return "0";
    if (std::abs(v) < 0.5e-9) v = 0.0;
    char buf[96];
    const auto res = std::to_chars(buf, buf + sizeof(buf), v, std::chars_format::fixed, max_decimals);
    std::string s;
    if (res.ec == std::errc{}) {
        s.assign(buf, res.ptr);
    } else {
        std::ostringstream os;
        os.imbue(std::locale::classic());
        os << std::fixed << std::setprecision(max_decimals) << v;
        s = os.str();
    }
    if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    if (s == "-0" || s.empty()) s = "0";
    return s;
}

std::string escape_json(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2);
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20u) {
                    static constexpr char kHex[] = "0123456789abcdef";
                    out += "\\u00";
                    out.push_back(kHex[(c >> 4) & 0x0Fu]);
                    out.push_back(kHex[c & 0x0Fu]);
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

bool has_atom(const Node* n, std::string_view key) {
    return n && std::any_of(n->items.begin(), n->items.end(), [&](const Node& item) {
        return !item.is_list && item.atom == key;
    });
}

bool read_flag(const Node* n, std::string_view key) {
    if (!n) return false;
    if (const auto* f = n->find(key)) {
        if (f->size() == 1) return true;
        if (f->size() >= 2 && !f->items[1].is_list) {
            const auto& v = f->items[1].atom;
            return v == "yes" || v == "true";
        }
    }
    return std::any_of(n->items.begin(), n->items.end(), [&](const Node& item) {
        return !item.is_list && !item.quoted && item.atom == key;
    });
}

double read_length_um(const Node* n, std::string_view key, double fallback_um = 0.0) {
    const auto* v = n ? n->find(key) : nullptr;
    if (!v || v->size() < 2) return fallback_um;
    const double mm = v->number_at(1);
    return std::isfinite(mm) ? mm * kUmPerMm : fallback_um;
}

Vec2 read_xy_um(const Node& n) {
    if (n.size() < 3) return {0.0, 0.0};
    return {n.number_at(1) * kUmPerMm, n.number_at(2) * kUmPerMm};
}

Vec2 box_center(const Box& b) {
    return {0.5 * (b.x0 + b.x1), 0.5 * (b.y0 + b.y1)};
}

Shape rect_shape(const Box& b) {
    return Shape::rect(b.x0, b.y0, b.x1, b.y1);
}

// Rotate a local text box around `anchor_um` by `angle_deg` (KiCad board angle,
// CCW on screen with +Y down) and return both the exact polygon and its AABB.
Shape world_text_shape(const Box& local, Vec2 anchor_um, double angle_deg) {
    const auto r = rect_shape(local);
    std::vector<Vec2> pts;
    pts.reserve(4);
    for (const auto& p : r.pts) {
        pts.push_back(anchor_um + rotate(p, -angle_deg));
    }
    return Shape::polygon(std::move(pts));
}

// Exact KiCad Newstroke glyph ink box in local text coordinates (um).
// Falls back to conservative stroke metrics for multi-line or non-ASCII text.
Box measure_text_ink_um(const std::string& text, const DrawingTextStyle& style,
                        double align_x = 0.5, double align_y = 0.5) {
    const bool ascii_single_line = !text.empty() &&
        text.find("${") == std::string::npos &&
        text.find("^{") == std::string::npos &&
        text.find("_{") == std::string::npos &&
        text.find("~{") == std::string::npos &&
        std::all_of(text.begin(), text.end(), [](unsigned char c) { return c >= 32 && c <= 126; });

    if (ascii_single_line && (style.face.empty() || style.face == "KiCad Font") &&
        style.width > 0.0 && style.height > 0.0 && style.thickness > 0.0) {
        schematic::Sheet sheet;
        sheet.texts.push_back({schematic::Ink::Label, {}, text, style.height, false, align_x, align_y, style});
        std::vector<DrawingBounds> bounds;
        const auto audit = audit_sheet(sheet, bounds);
        if (audit.unavailable.empty() && !bounds.empty()) {
            const auto& b = bounds.front();
            return {b.left * kUmPerMm, b.top * kUmPerMm, b.right * kUmPerMm, b.bottom * kUmPerMm};
        }
    }

    // Conservative fallback for non-ASCII / multi-line / custom-font labels.
    std::size_t lines = 1;
    std::size_t cur = 0;
    std::size_t max_len = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\n') {
            max_len = std::max(max_len, cur);
            cur = 0;
            ++lines;
        } else if (text[i] == '\\' && i + 1 < text.size() && text[i + 1] == 'n') {
            max_len = std::max(max_len, cur);
            cur = 0;
            ++lines;
            ++i;
        } else if (text[i] != '\r') {
            ++cur;
        }
    }
    max_len = std::max<std::size_t>(1, std::max(max_len, cur));
    const double h = std::max(0.2, style.height) * kUmPerMm;
    const double w = std::max(0.2, style.width) * kUmPerMm;
    const double pen = std::max(0.05, style.thickness) * kUmPerMm;
    const double total_w = static_cast<double>(max_len) * w * 1.02 + pen;
    const double total_h = h * 1.25 + static_cast<double>(lines - 1) * (1.5 * h) + pen;
    double x0 = -align_x * total_w;
    double x1 = (1.0 - align_x) * total_w;
    if (style.mirror) {
        const double nx0 = -x1;
        const double nx1 = -x0;
        x0 = nx0;
        x1 = nx1;
    }
    const double y0 = -align_y * total_h;
    const double y1 = (1.0 - align_y) * total_h;
    return {x0, y0, x1, y1};
}

// Minimum horizontal centreline separation between adjacent glyphs per mm of width.
double min_glyph_separation(const std::string& text) {
    static const auto bearings = [] {
        std::map<char, Vec2> table;
        const DrawingTextStyle unit{"", "", 1.0, 1.0, 1e-9, false};
        for (int c = 33; c <= 126; ++c) {
            const std::string g(1, static_cast<char>(c));
            const Box b0 = measure_text_ink_um(g, unit, 0.0, 0.5);
            const Box b1 = measure_text_ink_um(g, unit, 1.0, 0.5);
            table[g[0]] = {b0.x0 / kUmPerMm, -b1.x1 / kUmPerMm};
        }
        return table;
    }();
    double least = 1e30;
    double right = 1e30;
    for (char c : text) {
        if (c == ' ') {
            right = 1e30;
            continue;
        }
        const auto it = bearings.find(c);
        if (it == bearings.end()) {
            // Conservative fallback for non-ASCII characters.
            least = std::min(least, 0.2);
            right = 0.1;
            continue;
        }
        least = std::min(least, right + it->second.x);
        right = it->second.y;
    }
    return least;
}

std::vector<Vec2> convex_hull(std::vector<Vec2> pts) {
    if (pts.size() < 3) return pts;
    std::sort(pts.begin(), pts.end(), [](const Vec2& a, const Vec2& b) {
        return std::tie(a.x, a.y) < std::tie(b.x, b.y);
    });
    std::vector<Vec2> uniq;
    uniq.reserve(pts.size());
    for (const auto& p : pts) {
        if (uniq.empty() || norm(p - uniq.back()) > 1e-3) uniq.push_back(p);
    }
    if (uniq.size() < 3) return uniq;
    auto cross_z = [](Vec2 o, Vec2 a, Vec2 b) {
        return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x);
    };
    std::vector<Vec2> h(2 * uniq.size());
    std::size_t k = 0;
    for (const auto& p : uniq) {
        while (k >= 2 && cross_z(h[k - 2], h[k - 1], p) <= 0.0) --k;
        h[k++] = p;
    }
    const std::size_t lower_sz = k + 1;
    for (std::size_t i = uniq.size() - 1; i > 0; --i) {
        const auto& p = uniq[i - 1];
        while (k >= lower_sz && cross_z(h[k - 2], h[k - 1], p) <= 0.0) --k;
        h[k++] = p;
    }
    h.resize(k > 1 ? k - 1 : k);
    return h;
}

std::vector<Shape> extract_body_shapes(const Node& fp_node, const KiCadFootprint& fp,
                                       const Transform& world, std::string_view fab_layer) {
    std::vector<Shape> shapes;
    std::vector<Vec2> hull_pts;
    for (std::size_t i = 1; i < fp_node.size(); ++i) {
        const Node& sub = fp_node.items[i];
        if (!sub.is_list) continue;
        const auto* ln = sub.find("layer");
        if (!ln || ln->size() < 2 || ln->atom_at(1) != fab_layer) continue;
        const auto& h = sub.head();
        if (h == "fp_rect") {
            const auto* st = sub.find("start");
            const auto* en = sub.find("end");
            if (!st || !en) continue;
            const Vec2 a = read_xy_um(*st);
            const Vec2 b = read_xy_um(*en);
            shapes.push_back(Shape::polygon({
                world.apply({a.x, a.y}),
                world.apply({b.x, a.y}),
                world.apply({b.x, b.y}),
                world.apply({a.x, b.y}),
            }));
        } else if (h == "fp_poly") {
            const auto* pts_node = sub.find("pts");
            if (!pts_node) continue;
            std::vector<Vec2> pts;
            for (const auto* xy : pts_node->find_all("xy")) {
                pts.push_back(world.apply(read_xy_um(*xy)));
            }
            if (pts.size() >= 3) shapes.push_back(Shape::polygon(std::move(pts)));
        } else if (h == "fp_circle") {
            const auto* cen = sub.find("center");
            const auto* en = sub.find("end");
            if (!cen || !en) continue;
            const Vec2 c = world.apply(read_xy_um(*cen));
            const Vec2 e = world.apply(read_xy_um(*en));
            const double r = norm(e - c);
            if (r > 50.0) shapes.push_back(Shape::circle(c, r));
        } else if (h == "fp_line") {
            const auto* st = sub.find("start");
            const auto* en = sub.find("end");
            if (!st || !en) continue;
            hull_pts.push_back(world.apply(read_xy_um(*st)));
            hull_pts.push_back(world.apply(read_xy_um(*en)));
        } else if (h == "fp_arc") {
            if (const auto* st = sub.find("start")) hull_pts.push_back(world.apply(read_xy_um(*st)));
            if (const auto* md = sub.find("mid")) hull_pts.push_back(world.apply(read_xy_um(*md)));
            if (const auto* en = sub.find("end")) hull_pts.push_back(world.apply(read_xy_um(*en)));
        }
    }
    if (hull_pts.size() >= 3) {
        auto h = convex_hull(std::move(hull_pts));
        if (h.size() >= 3) shapes.push_back(Shape::polygon(std::move(h)));
    }
    if (shapes.empty()) {
        std::vector<Vec2> pad_centers;
        for (const auto& p : fp.pads) {
            if (p.pad_type == "np_thru_hole") continue;
            pad_centers.push_back(p.position_um);
        }
        if (pad_centers.size() >= 3) {
            auto h = convex_hull(std::move(pad_centers));
            if (h.size() >= 3) shapes.push_back(Shape::polygon(std::move(h)));
        } else if (pad_centers.size() == 2) {
            const double span = norm(pad_centers[1] - pad_centers[0]);
            if (span > 200.0 && span < 15000.0) {
                const double half_w = std::min(span * 0.25, 1000.0);
                shapes.push_back(Shape::capsule(pad_centers[0], pad_centers[1], half_w));
            }
        }
    }
    return shapes;
}

enum class ObstacleKind {
    MaskOpening,
    Hole,
    BoardEdge,
    FixedSilk,
    Body,
    Courtyard,
};

struct Obstacle {
    Shape shape;
    double gap_um = 0.0;
    ObstacleKind kind = ObstacleKind::MaskOpening;
};

struct FaceIndex {
    std::vector<Obstacle> hard;      // MaskOpening, Hole, BoardEdge, FixedSilk
    std::vector<Obstacle> bodies;    // Opaque F.Fab / B.Fab bodies
    std::vector<Obstacle> courtyards;
    detail::SpatialIndex hard_index;
    detail::SpatialIndex body_index;
    detail::SpatialIndex crtyd_index;
    std::vector<Vec2> fp_centers;    // Footprint centers on this face (for ambiguity penalty)
    std::vector<std::size_t> fp_ids;

    // Reserved RefDes shapes on this face (locked + already optimized).
    std::vector<std::pair<Shape, Box>> placed_labels;

    void build() {
        auto build_idx = [](const std::vector<Obstacle>& obs, detail::SpatialIndex& idx) {
            std::vector<Box> boxes;
            boxes.reserve(obs.size());
            for (const auto& o : obs) boxes.push_back(o.shape.bbox().inflated(o.gap_um + kZeroGap));
            idx.build(boxes, 2500.0);
        };
        build_idx(hard, hard_index);
        build_idx(bodies, body_index);
        build_idx(courtyards, crtyd_index);
    }

    void reserve_label(const Shape& shape) {
        placed_labels.emplace_back(shape, shape.bbox());
    }
};

struct BoardOutlineChecker {
    bool has_outline = false;
    const PlacementBoard* pboard = nullptr;
    std::vector<Vec2> fallback_outline;

    bool inside(Vec2 p) const {
        if (!has_outline) return true;
        if (pboard && pboard->has_outline()) return pboard->inside_outline(p);
        if (fallback_outline.size() >= 3) return point_in_polygon(p, fallback_outline);
        return true;
    }

    bool shape_inside(const Shape& s) const {
        if (!has_outline) return true;
        Vec2 sum{0.0, 0.0};
        for (const auto& pt : s.pts) {
            if (!inside(pt)) return false;
            sum = sum + pt;
        }
        if (!s.pts.empty()) {
            const Vec2 ctr = sum * (1.0 / static_cast<double>(s.pts.size()));
            if (!inside(ctr)) return false;
        }
        return true;
    }
};

struct RefItem {
    std::size_t fp_index = 0;
    const Node* fp_node = nullptr;
    const Node* text_node = nullptr;
    const Node* at_node = nullptr;
    const Node* effects_node = nullptr;
    Transform world;
    std::string ref;
    std::string uuid;
    std::string layer;  // normalized "F.SilkS" or "B.SilkS"
    bool is_back = false;
    bool locked = false;

    Box parent_anchor_box;
    Vec2 parent_center_um;
    int local_crowding = 0;

    // Original pose and font metrics.
    Vec2 orig_anchor_um;
    double orig_angle_deg = 0.0;
    double orig_height_mm = 1.0;
    double orig_width_mm = 1.0;
    double orig_stroke_mm = 0.15;
    double orig_align_x = 0.5;
    double orig_align_y = 0.5;
    bool orig_mirror = false;
    bool orig_has_trailing_unlocked = false;
    Shape orig_shape;
    Box orig_bbox;

    // Optimized pose and font metrics.
    Vec2 opt_anchor_um;
    double opt_angle_deg = 0.0;
    double opt_height_mm = 1.0;
    double opt_width_mm = 1.0;
    double opt_stroke_mm = 0.15;
    Shape opt_shape;
    Box opt_bbox;
    bool changed = false;
    bool moved = false;
    bool rotated = false;
    bool shrunk = false;
};

struct TextCheckFlags {
    bool clipped = false;
    bool overlap_fixed_silk = false;
    bool overlap_ref_silk = false;
    bool outside_board = false;
    bool under_body = false;
    bool overlaps_courtyard = false;
    bool non_upright = false;
    bool undersized = false;

    bool hard_clear() const {
        return !clipped && !overlap_fixed_silk && !overlap_ref_silk && !outside_board;
    }

    bool readable() const {
        return hard_clear() && !under_body && !non_upright && !undersized;
    }

    std::vector<std::string> issue_list() const {
        std::vector<std::string> out;
        if (clipped) out.emplace_back("clipped_mask_or_hole");
        if (overlap_fixed_silk) out.emplace_back("overlap_silk_graphic_or_polarity");
        if (overlap_ref_silk) out.emplace_back("overlap_refdes");
        if (outside_board) out.emplace_back("outside_board_or_edge_clearance");
        if (under_body) out.emplace_back("hidden_under_body");
        if (non_upright) out.emplace_back("non_upright_orientation");
        if (undersized) out.emplace_back("below_fab_min_size");
        return out;
    }
};

void validate_options(const SilkscreenPlaceOptions& o) {
    for (double v : {o.preferred_height_mm, o.min_height_mm, o.min_width_mm, o.min_stroke_mm,
                     o.min_ink_gap_mm, o.mask_clearance_mm, o.hole_clearance_mm,
                     o.edge_clearance_mm, o.silk_clearance_mm, o.courtyard_gap_mm,
                     o.max_search_radius_mm, o.min_readable_pct}) {
        if (!std::isfinite(v) || v < 0.0) {
            throw std::invalid_argument("Invalid silkscreen optimizer dimension or clearance");
        }
    }
    if (o.min_height_mm <= 0.0 || o.min_width_mm <= 0.0 || o.min_stroke_mm <= 0.0 ||
        o.min_ink_gap_mm <= 0.0 || o.preferred_height_mm < o.min_height_mm ||
        o.max_search_radius_mm <= 0.0 || o.min_readable_pct > 100.0) {
        throw std::invalid_argument("Invalid silkscreen readability limits");
    }
}

bool meets_fab_size(const std::string& text, double h_mm, double w_mm, double stroke_mm,
                    const SilkscreenPlaceOptions& o) {
    if (h_mm + 1e-6 < o.min_height_mm) return false;
    if (w_mm + 1e-6 < o.min_width_mm) return false;
    if (stroke_mm + 1e-6 < o.min_stroke_mm) return false;
    const double sep = min_glyph_separation(text);
    if (sep < 1e20 && sep * w_mm - stroke_mm + 1e-6 < o.min_ink_gap_mm) return false;
    return true;
}

struct QueryScratchSet {
    detail::QueryScratch hard;
    detail::QueryScratch body;
    detail::QueryScratch crtyd;
};

TextCheckFlags evaluate_shape_against_face(
    const Shape& shape,
    const Box& bbox,
    const FaceIndex& face,
    const BoardOutlineChecker& outline,
    double silk_gap_um,
    const std::vector<std::pair<Shape, Box>>* extra_refs,
    std::size_t skip_extra_idx,
    QueryScratchSet& scratch) {
    TextCheckFlags f;
    if (!outline.shape_inside(shape)) {
        f.outside_board = true;
    }
    face.hard_index.query(bbox, scratch.hard, [&](int idx) {
        const auto& obs = face.hard[static_cast<std::size_t>(idx)];
        if (dist_shape_shape(shape, obs.shape) <= obs.gap_um + kZeroGap) {
            switch (obs.kind) {
                case ObstacleKind::MaskOpening:
                case ObstacleKind::Hole:
                    f.clipped = true;
                    break;
                case ObstacleKind::BoardEdge:
                    f.outside_board = true;
                    break;
                case ObstacleKind::FixedSilk:
                    f.overlap_fixed_silk = true;
                    break;
                default:
                    break;
            }
        }
        return true;
    });
    face.body_index.query(bbox, scratch.body, [&](int idx) {
        const auto& obs = face.bodies[static_cast<std::size_t>(idx)];
        if (dist_shape_shape(shape, obs.shape) <= obs.gap_um + kZeroGap) {
            f.under_body = true;
            return false;
        }
        return true;
    });
    face.crtyd_index.query(bbox, scratch.crtyd, [&](int idx) {
        const auto& obs = face.courtyards[static_cast<std::size_t>(idx)];
        if (dist_shape_shape(shape, obs.shape) <= obs.gap_um + kZeroGap) {
            f.overlaps_courtyard = true;
            return false;
        }
        return true;
    });

    const auto check_label_list = [&](const std::vector<std::pair<Shape, Box>>& list,
                                      std::size_t skip_idx) {
        for (std::size_t i = 0; i < list.size(); ++i) {
            if (i == skip_idx) continue;
            const auto& [other_shape, other_box] = list[i];
            if (other_box.x1 + silk_gap_um < bbox.x0 || bbox.x1 + silk_gap_um < other_box.x0 ||
                other_box.y1 + silk_gap_um < bbox.y0 || bbox.y1 + silk_gap_um < other_box.y0) {
                continue;
            }
            if (dist_shape_shape(shape, other_shape) <= silk_gap_um + kZeroGap) {
                f.overlap_ref_silk = true;
                break;
            }
        }
    };

    if (extra_refs) {
        check_label_list(*extra_refs, skip_extra_idx);
    } else {
        check_label_list(face.placed_labels, static_cast<std::size_t>(-1));
    }
    return f;
}

void add_pad_obstacles(std::array<FaceIndex, 2>& faces, const KiCadPad& pad, const Node& pad_node,
                       double fp_mask_margin_um, const SilkscreenPlaceOptions& o) {
    if (auto hole = pad.hole_shape_world()) {
        for (auto& face : faces) {
            face.hard.push_back({*hole, o.hole_clearance_mm * kUmPerMm, ObstacleKind::Hole});
        }
    }
    const auto* layers = pad_node.find("layers");
    const bool both_mask = has_atom(layers, "*.Mask") || has_atom(layers, "F&B.Mask");
    const bool front_mask = both_mask || has_atom(layers, "F.Mask");
    const bool back_mask = both_mask || has_atom(layers, "B.Mask");
    if (!front_mask && !back_mask) return;

    const double margin_um = read_length_um(&pad_node, "solder_mask_margin", fp_mask_margin_um);
    auto opening = pad;
    if (pad.pad_shape != "custom") {
        opening.size_um = pad.size_um + Vec2{2.0 * margin_um, 2.0 * margin_um};
        if (std::min(opening.size_um.x, opening.size_um.y) <= 0.0) return;
    }
    std::vector<Shape> shapes = detail::checked_pad_copper(opening, &pad_node);
    if (shapes.empty()) {
        shapes.push_back(opening.copper_shape_world());
    } else if (pad.pad_shape == "roundrect" && margin_um != 0.0 && pad.roundrect_rratio.has_value()) {
        const double r = std::min(pad.size_um.x, pad.size_um.y) * (*pad.roundrect_rratio) + margin_um;
        shapes.clear();
        append_rounded_rect_shapes(pad.position_um + rotate(pad.drill_offset_um, -pad.rotation_deg),
                                   opening.size_um, std::max(0.0, r), pad.rotation_deg, shapes);
    }
    const double gap_um = o.mask_clearance_mm * kUmPerMm +
                          (pad.pad_shape == "custom" ? std::max(0.0, margin_um) : 0.0);
    for (const auto& shape : shapes) {
        if (front_mask) faces[0].hard.push_back({shape, gap_um, ObstacleKind::MaskOpening});
        if (back_mask) faces[1].hard.push_back({shape, gap_um, ObstacleKind::MaskOpening});
    }
}

void add_graphic_obstacle(FaceIndex& face, const Node& n, const Transform& world, bool is_mask,
                          const SilkscreenPlaceOptions& o, int& polarity_count) {
    const auto* stroke = n.find("stroke");
    const double radius_um = read_length_um(stroke ? stroke : &n, "width", 120.0) * 0.5;
    const auto* layer = n.find("layer");
    if (!layer || layer->size() < 2) return;
    const double gap_um = (is_mask ? o.mask_clearance_mm : o.silk_clearance_mm) * kUmPerMm;
    const ObstacleKind kind = is_mask ? ObstacleKind::MaskOpening : ObstacleKind::FixedSilk;
    if (!is_mask) ++polarity_count;

    const auto shape = detail::read_outline_shape(
        n, [&](Vec2 p) { return world.apply(p); }, layer->atom_at(1));
    if (shape.kind == detail::OutlineShape::Kind::NotEdge ||
        shape.kind == detail::OutlineShape::Kind::Unsupported) {
        return;
    }
    const auto* fill = n.find("fill");
    const bool solid = has_atom(fill, "yes") || has_atom(fill, "solid") ||
                       (!fill && n.head().ends_with("_poly"));
    if (shape.kind == detail::OutlineShape::Kind::Circle) {
        auto circle = Shape::circle(shape.center, shape.radius_um + radius_um);
        if (!solid && shape.radius_um > radius_um) {
            circle.holes.push_back(Shape::circle(shape.center, shape.radius_um - radius_um));
        }
        face.hard.push_back({std::move(circle), gap_um, kind});
        return;
    }
    const auto segments = detail::outline_segments(shape, radius_um);
    std::vector<Vec2> points;
    for (const auto& seg : segments) {
        face.hard.push_back({Shape::capsule(seg.a, seg.b, seg.half_stroke_um), gap_um, kind});
        if (solid) points.push_back(seg.a);
    }
    if (solid && points.size() >= 3) {
        face.hard.push_back({Shape::polygon(std::move(points)), gap_um, kind});
    }
}

void collect_node_items(
    std::array<FaceIndex, 2>& faces,
    std::vector<RefItem>& refs,
    const Node& parent,
    const KiCadFootprint* fp,
    std::size_t fp_index,
    const Box& parent_anchor_box,
    bool fp_locked,
    const SilkscreenPlaceOptions& o,
    int& hidden_skipped,
    int& non_silk_skipped,
    int& polarity_markers_protected) {
    const Transform world = fp ? Transform{fp->position_um, -fp->rotation_deg} : Transform{};
    for (const auto& n : parent.items) {
        if (!n.is_list) continue;
        const auto* layer_node = n.find("layer");
        if (!layer_node || layer_node->size() < 2) continue;
        const std::string raw_layer = layer_node->atom_at(1);
        const std::string layer = normalize_silk_layer(raw_layer);

        if (raw_layer == "Edge.Cuts") {
            const auto shape = detail::read_outline_shape(n, [&](Vec2 p) { return world.apply(p); });
            if (shape.kind != detail::OutlineShape::Kind::NotEdge &&
                shape.kind != detail::OutlineShape::Kind::Unsupported) {
                for (const auto& s : detail::outline_segments(shape, 0.0)) {
                    for (auto& face : faces) {
                        face.hard.push_back({Shape::capsule(s.a, s.b, s.half_stroke_um),
                                             o.edge_clearance_mm * kUmPerMm,
                                             ObstacleKind::BoardEdge});
                    }
                }
            }
            continue;
        }

        const auto& kind = n.head();
        const bool is_ref_node = fp &&
            ((kind == "property" && n.size() >= 3 && n.atom_at(1) == "Reference") ||
             (kind == "fp_text" && n.size() >= 3 && n.atom_at(1) == "reference"));

        if (is_ref_node) {
            if (read_flag(&n, "hide") || read_flag(n.find("effects"), "hide")) {
                ++hidden_skipped;
                continue;
            }
            if (!is_silk_layer(layer)) {
                ++non_silk_skipped;
                continue;
            }
            const auto* at = n.find("at");
            if (!at || at->size() < 3) continue;
            RefItem item;
            item.fp_index = fp_index;
            item.fp_node = &parent;
            item.text_node = &n;
            item.at_node = at;
            item.effects_node = n.find("effects");
            item.world = world;
            item.ref = n.atom_at(2);
            item.uuid = fp->uuid;
            item.layer = layer;
            item.is_back = (layer == "B.SilkS");
            item.locked = fp_locked || read_flag(&n, "locked");
            item.parent_anchor_box = parent_anchor_box;
            item.parent_center_um = box_center(parent_anchor_box);

            item.orig_anchor_um = world.apply(read_xy_um(*at));
            item.orig_angle_deg =
                (at->size() > 3 && !at->items[3].is_list) ? normalize_angle_deg(at->number_at(3)) : 0.0;
            for (std::size_t ai = 3; ai < at->size(); ++ai) {
                if (!at->items[ai].is_list && at->items[ai].atom == "unlocked") {
                    item.orig_has_trailing_unlocked = true;
                }
            }
            const auto style = drawing_text_style(n, "", false);
            item.orig_height_mm = style.height > 0.0 ? style.height : 1.0;
            item.orig_width_mm = style.width > 0.0 ? style.width : item.orig_height_mm;
            item.orig_stroke_mm = style.thickness > 0.0 ? style.thickness : 0.15;
            item.orig_mirror = style.mirror;
            const auto* j = item.effects_node ? item.effects_node->find("justify") : nullptr;
            item.orig_align_x = has_atom(j, "left") ? 0.0 : has_atom(j, "right") ? 1.0 : 0.5;
            item.orig_align_y = has_atom(j, "top") ? 0.0 : has_atom(j, "bottom") ? 1.0 : 0.5;

            DrawingTextStyle eff_style = style;
            eff_style.height = item.orig_height_mm;
            eff_style.width = item.orig_width_mm;
            eff_style.thickness = item.orig_stroke_mm;
            const Box local = measure_text_ink_um(item.ref, eff_style, item.orig_align_x, item.orig_align_y);
            item.orig_shape = world_text_shape(local, item.orig_anchor_um, item.orig_angle_deg);
            item.orig_bbox = item.orig_shape.bbox();

            item.opt_anchor_um = item.orig_anchor_um;
            item.opt_angle_deg = item.orig_angle_deg;
            item.opt_height_mm = item.orig_height_mm;
            item.opt_width_mm = item.orig_width_mm;
            item.opt_stroke_mm = item.orig_stroke_mm;
            item.opt_shape = item.orig_shape;
            item.opt_bbox = item.orig_bbox;

            refs.push_back(std::move(item));
            continue;
        }

        const bool mask = is_mask_layer(raw_layer);
        if (!mask && !is_silk_layer(layer)) continue;
        auto& face = faces[layer.front() == 'B' ? 1u : 0u];

        if (kind == "property" || kind == "fp_text" || kind == "gr_text") {
            if (read_flag(&n, "hide") || read_flag(n.find("effects"), "hide")) continue;
            const std::size_t val_idx = (kind == "gr_text") ? 1u : 2u;
            if (n.size() <= val_idx) continue;
            std::string text = n.atom_at(val_idx);
            if (text.empty()) continue;
            if (fp && (text == "%R" || text == "${REFERENCE}")) text = fp->reference;
            if (fp && (text == "%V" || text == "${VALUE}")) text = fp->value;
            const auto* at = n.find("at");
            if (!at || at->size() < 3) continue;
            const Vec2 anchor = world.apply(read_xy_um(*at));
            const double ang =
                (at->size() > 3 && !at->items[3].is_list) ? normalize_angle_deg(at->number_at(3)) : 0.0;
            DrawingTextStyle style = drawing_text_style(n, "", false);
            if (style.height <= 0.0) style.height = 1.0;
            if (style.width <= 0.0) style.width = style.height;
            if (style.thickness <= 0.0) style.thickness = 0.15;
            const auto* eff = n.find("effects");
            const auto* j = eff ? eff->find("justify") : nullptr;
            const double ax = has_atom(j, "left") ? 0.0 : has_atom(j, "right") ? 1.0 : 0.5;
            const double ay = has_atom(j, "top") ? 0.0 : has_atom(j, "bottom") ? 1.0 : 0.5;
            const Box local = measure_text_ink_um(text, style, ax, ay);
            const Shape text_sh = world_text_shape(local, anchor, ang);
            face.hard.push_back({text_sh,
                                 (mask ? o.mask_clearance_mm : o.silk_clearance_mm) * kUmPerMm,
                                 mask ? ObstacleKind::MaskOpening : ObstacleKind::FixedSilk});
            if (!mask) ++polarity_markers_protected;
        } else if (kind == "gr_text_box") {
            const auto* st = n.find("start");
            const auto* en = n.find("end");
            if (st && en) {
                const Vec2 a = world.apply(read_xy_um(*st));
                const Vec2 b = world.apply(read_xy_um(*en));
                Box bb;
                bb.add(a);
                bb.add(b);
                face.hard.push_back({rect_shape(bb),
                                     (mask ? o.mask_clearance_mm : o.silk_clearance_mm) * kUmPerMm,
                                     mask ? ObstacleKind::MaskOpening : ObstacleKind::FixedSilk});
                if (!mask) ++polarity_markers_protected;
            }
        } else {
            add_graphic_obstacle(face, n, world, mask, o, polarity_markers_protected);
        }
    }
}

struct SceneData {
    PlacementBoard pboard;
    detail::EdgeCuts edge_cuts;
    BoardOutlineChecker outline;
    std::array<FaceIndex, 2> faces;
    std::vector<RefItem> refs;
    int hidden_skipped = 0;
    int non_silk_skipped = 0;
    int polarity_markers_protected = 0;
};

SceneData build_scene(const KiCadPcb& pcb, const SilkscreenPlaceOptions& o) {
    SceneData scene;
    scene.pboard = extract_placement_board(pcb);
    scene.edge_cuts = detail::read_edge_cuts(pcb);
    scene.outline.pboard = &scene.pboard;
    scene.outline.fallback_outline = scene.edge_cuts.outline;
    scene.outline.has_outline =
        scene.pboard.has_outline() || scene.edge_cuts.outline.size() >= 3;

    const auto locked_groups = scene.pboard.locked_group_members();
    const double setup_mask_margin_um = read_length_um(pcb.root.find("setup"), "pad_to_mask_clearance", 0.0);

    std::map<std::size_t, const PlacementPart*> parts_by_idx;
    for (const auto& part : scene.pboard.parts) {
        parts_by_idx.emplace(part.top_level_index, &part);
    }

    // Collect board-level graphics, texts, and Edge.Cuts.
    collect_node_items(scene.faces, scene.refs, pcb.root, nullptr, 0, {}, false, o,
                       scene.hidden_skipped, scene.non_silk_skipped,
                       scene.polarity_markers_protected);

    // Collect per-footprint pads, courtyards, bodies, graphics, and RefDes nodes.
    for (std::size_t fi = 0; fi < pcb.footprints.size(); ++fi) {
        const auto& fp = pcb.footprints[fi];
        if (fp.top_level_index >= pcb.root.size()) continue;
        const Node& fp_node = pcb.root.items[fp.top_level_index];
        const auto pad_nodes = fp_node.find_all("pad");
        const double fp_mask_margin_um = read_length_um(&fp_node, "solder_mask_margin", setup_mask_margin_um);
        const bool fp_back = (fp.layer == "B.Cu");
        const std::size_t side_idx = fp_back ? 1u : 0u;
        const Transform world{fp.position_um, -fp.rotation_deg};

        Box pads_box;
        for (std::size_t pi = 0; pi < fp.pads.size(); ++pi) {
            const auto& pad = fp.pads[pi];
            if (pi < pad_nodes.size()) {
                add_pad_obstacles(scene.faces, pad, *pad_nodes[pi], fp_mask_margin_um, o);
            }
            pads_box.add(pad.copper_shape_world().bbox());
        }

        Box courtyard_box;
        if (auto it = parts_by_idx.find(fp.top_level_index); it != parts_by_idx.end()) {
            const auto& env = it->second->assembly_envelope();
            courtyard_box = env.bbox_um;
            for (const auto& sh : env.shapes_world) {
                scene.faces[side_idx].courtyards.push_back({sh, 0.0, ObstacleKind::Courtyard});
            }
        }

        const auto body_shapes = extract_body_shapes(fp_node, fp, world, fp_back ? "B.Fab" : "F.Fab");
        Box body_box;
        for (const auto& sh : body_shapes) {
            body_box.add(sh.bbox());
            scene.faces[side_idx].bodies.push_back({sh, 0.0, ObstacleKind::Body});
        }

        Box anchor_box;
        if (!courtyard_box.empty()) anchor_box.add(courtyard_box);
        if (!body_box.empty()) anchor_box.add(body_box);
        if (!pads_box.empty()) anchor_box.add(pads_box);
        if (anchor_box.empty()) anchor_box.add(fp.position_um);

        scene.faces[side_idx].fp_centers.push_back(box_center(anchor_box));
        scene.faces[side_idx].fp_ids.push_back(fi);

        const bool fp_locked = fp.locked || locked_groups.contains(fp.uuid);
        collect_node_items(scene.faces, scene.refs, fp_node, &fp, fi, anchor_box, fp_locked, o,
                           scene.hidden_skipped, scene.non_silk_skipped,
                           scene.polarity_markers_protected);
    }

    // Collect untented vias on outer copper layers as exposed mask openings.
    for (const auto& via : pcb.vias) {
        const auto prot = pcb.effective_protection(via);
        for (std::size_t side = 0; side < 2; ++side) {
            const bool back = (side == 1u);
            if (!via.spans_layer(back ? "B.Cu" : "F.Cu")) continue;
            const ViaFeature tent = back ? prot.tent_back : prot.tent_front;
            if (tent != ViaFeature::Yes) {
                scene.faces[side].hard.push_back(
                    {Shape::circle(via.position_um, via.size_um * 0.5),
                     o.mask_clearance_mm * kUmPerMm,
                     ObstacleKind::MaskOpening});
            }
        }
    }

    // Add interior cutouts from PlacementBoard as Edge obstacles too.
    for (const auto& cut : scene.pboard.cutouts) {
        for (auto& face : scene.faces) {
            face.hard.push_back({cut, o.edge_clearance_mm * kUmPerMm, ObstacleKind::BoardEdge});
        }
    }

    for (auto& face : scene.faces) face.build();
    return scene;
}

SilkscreenScoreMetrics score_refs(
    const std::vector<RefItem>& refs,
    const std::array<FaceIndex, 2>& faces,
    const BoardOutlineChecker& outline,
    const SilkscreenPlaceOptions& o,
    bool use_optimized,
    std::vector<TextCheckFlags>* per_ref_flags = nullptr) {
    SilkscreenScoreMetrics m;
    m.total_count = static_cast<int>(refs.size());
    if (per_ref_flags) per_ref_flags->assign(refs.size(), TextCheckFlags{});
    if (refs.empty()) {
        m.readable_pct = 100.0;
        return m;
    }

    std::array<std::vector<std::pair<Shape, Box>>, 2> side_shapes;
    std::vector<std::size_t> local_idx(refs.size(), 0);
    for (std::size_t i = 0; i < refs.size(); ++i) {
        const std::size_t s = refs[i].is_back ? 1u : 0u;
        local_idx[i] = side_shapes[s].size();
        side_shapes[s].emplace_back(use_optimized ? refs[i].opt_shape : refs[i].orig_shape,
                                    use_optimized ? refs[i].opt_bbox : refs[i].orig_bbox);
    }

    const double silk_gap_um = o.silk_clearance_mm * kUmPerMm;
    double dist_sum_mm = 0.0;
    QueryScratchSet scratch;

    for (std::size_t i = 0; i < refs.size(); ++i) {
        const auto& r = refs[i];
        const std::size_t s = r.is_back ? 1u : 0u;
        const Shape& sh = use_optimized ? r.opt_shape : r.orig_shape;
        const Box& bb = use_optimized ? r.opt_bbox : r.orig_bbox;
        const double ang = use_optimized ? r.opt_angle_deg : r.orig_angle_deg;
        const double h_mm = use_optimized ? r.opt_height_mm : r.orig_height_mm;
        const double w_mm = use_optimized ? r.opt_width_mm : r.orig_width_mm;
        const double st_mm = use_optimized ? r.opt_stroke_mm : r.orig_stroke_mm;

        TextCheckFlags fl = evaluate_shape_against_face(
            sh, bb, faces[s], outline, silk_gap_um, &side_shapes[s], local_idx[i], scratch);
        fl.non_upright = !is_upright_angle(ang, o.allow_vertical);
        fl.undersized = !meets_fab_size(r.ref, h_mm, w_mm, st_mm, o);
        if (per_ref_flags) (*per_ref_flags)[i] = fl;

        if (fl.clipped) ++m.clipped_count;
        if (fl.overlap_fixed_silk || fl.overlap_ref_silk) ++m.overlap_count;
        if (fl.outside_board) ++m.outside_board_count;
        if (fl.under_body) ++m.under_body_count;
        if (fl.non_upright) ++m.non_upright_count;
        if (fl.undersized) ++m.undersized_count;
        if (fl.readable()) ++m.readable_count;

        const double d_mm = norm(box_center(bb) - r.parent_center_um) / kUmPerMm;
        dist_sum_mm += d_mm;
        m.max_centroid_distance_mm = std::max(m.max_centroid_distance_mm, d_mm);
    }

    m.mean_centroid_distance_mm = dist_sum_mm / static_cast<double>(refs.size());
    m.readable_pct = 100.0 * static_cast<double>(m.readable_count) / static_cast<double>(refs.size());
    return m;
}

Vec2 snap_local_um(const Transform& world, Vec2 anchor_world_um) {
    // world.apply(local) = world.offset + rotate(local, world.rot_deg)
    // inverse: local = rotate(anchor_world - world.offset, -world.rot_deg)
    const Vec2 p = rotate(anchor_world_um - world.offset, -world.rot_deg);
    return {std::round(p.x * kUmPerMm) / kUmPerMm, std::round(p.y * kUmPerMm) / kUmPerMm};
}

double round_up_um_mm(double mm) {
    return std::ceil(mm * 1000.0 - 1e-9) / 1000.0;
}

struct FontTier {
    double height_mm = 1.0;
    double width_mm = 1.0;
    double stroke_mm = 0.15;
    bool is_shrunk = false;
    bool matches_original = false;
};

std::vector<FontTier> build_font_tiers(const RefItem& item, const SilkscreenPlaceOptions& o) {
    const double sep = min_glyph_separation(item.ref);
    auto make_tier = [&](double h_mm, double w_req_mm, double stroke_mm,
                         bool shrunk, bool matches_orig) -> FontTier {
        FontTier t;
        t.stroke_mm = std::max(round_up_um_mm(o.min_stroke_mm), round_up_um_mm(stroke_mm));
        t.height_mm = std::max(round_up_um_mm(o.min_height_mm), round_up_um_mm(h_mm));
        const double min_w_for_gap =
            (sep > 0.0 && sep < 1e20) ? (t.stroke_mm + o.min_ink_gap_mm) / sep : 0.0;
        t.width_mm = round_up_um_mm(std::max({w_req_mm, o.min_width_mm, min_w_for_gap}));
        t.is_shrunk = shrunk;
        t.matches_original = matches_orig;
        return t;
    };

    std::vector<FontTier> tiers;
    auto push_unique = [&](FontTier t) {
        for (const auto& e : tiers) {
            if (std::abs(e.height_mm - t.height_mm) < kSizeTolMm &&
                std::abs(e.width_mm - t.width_mm) < kSizeTolMm &&
                std::abs(e.stroke_mm - t.stroke_mm) < kSizeTolMm) {
                return;
            }
        }
        tiers.push_back(t);
    };

    // Tier 0: Keep original size if already within fab limits and not oversized.
    const bool orig_ok = meets_fab_size(item.ref, item.orig_height_mm, item.orig_width_mm,
                                        item.orig_stroke_mm, o);
    if (orig_ok && item.orig_height_mm <= o.preferred_height_mm * 1.5 + 1e-6) {
        push_unique(make_tier(item.orig_height_mm, item.orig_width_mm, item.orig_stroke_mm,
                              false, true));
    }

    // Tier 1: Preferred height.
    push_unique(make_tier(o.preferred_height_mm, std::max(o.preferred_height_mm, o.min_width_mm),
                          o.min_stroke_mm,
                          orig_ok && o.preferred_height_mm + kSizeTolMm < item.orig_height_mm,
                          false));

    // Tiers 2..3: Controlled shrink strictly within [min_height_mm, preferred_height_mm].
    if (o.allow_shrink && o.preferred_height_mm > o.min_height_mm + kSizeTolMm) {
        const double mid_h = 0.5 * (o.preferred_height_mm + o.min_height_mm);
        push_unique(make_tier(mid_h, std::max(mid_h, o.min_width_mm), o.min_stroke_mm, true, false));
        push_unique(make_tier(o.min_height_mm, std::max(o.min_height_mm, o.min_width_mm),
                              o.min_stroke_mm, true, false));
    } else if (o.allow_shrink && orig_ok && item.orig_height_mm > o.min_height_mm + kSizeTolMm) {
        push_unique(make_tier(o.min_height_mm, std::max(o.min_height_mm, o.min_width_mm),
                              o.min_stroke_mm, true, false));
    }
    return tiers;
}

struct CandidatePose {
    Vec2 anchor_um;
    double angle_deg = 0.0;
    double height_mm = 1.0;
    double width_mm = 1.0;
    double stroke_mm = 0.15;
    Shape shape;
    Box bbox;
    bool is_original = false;
    bool is_shrunk = false;
};

struct CandidateEval {
    bool hard_clear = false;
    bool body_clear = false;
    bool readable = false;
    int64_t cost_quantized = std::numeric_limits<int64_t>::max();
};

std::vector<CandidatePose> generate_candidates(const RefItem& item, const SilkscreenPlaceOptions& o) {
    std::vector<CandidatePose> out;
    const auto tiers = build_font_tiers(item, o);
    const double base_gap_um = o.courtyard_gap_mm * kUmPerMm;
    const Box pbox = item.parent_anchor_box;
    const Vec2 pc = item.parent_center_um;
    const double max_r_um = o.max_search_radius_mm * kUmPerMm;

    auto add_cand = [&](Vec2 raw_anchor, double angle_deg, const Box& local_box,
                        const FontTier& tier, bool is_orig) {
        const Vec2 loc = snap_local_um(item.world, raw_anchor);
        const Vec2 snapped_world = item.world.apply(loc);
        Shape sh = world_text_shape(local_box, snapped_world, angle_deg);
        Box bb = sh.bbox();
        if (norm(box_center(bb) - pc) > max_r_um + std::max(pbox.x1 - pbox.x0, pbox.y1 - pbox.y0)) {
            if (!is_orig) return;
        }
        out.push_back({snapped_world, angle_deg, tier.height_mm, tier.width_mm, tier.stroke_mm,
                       std::move(sh), bb, is_orig, tier.is_shrunk});
    };

    static constexpr double kRingOffsetsMm[] = {
        0.0, 0.35, 0.75, 1.25, 1.85, 2.6, 3.5, 4.6, 6.0, 7.8, 10.0, 12.0
    };

    for (const auto& tier : tiers) {
        const DrawingTextStyle style{"", "", tier.width_mm, tier.height_mm, tier.stroke_mm, item.is_back};
        const Box local_box = measure_text_ink_um(item.ref, style, 0.5, 0.5);

        // If keeping the original pose is upright & fab-compliant, include it first.
        if (tier.matches_original && is_upright_angle(item.orig_angle_deg, o.allow_vertical) &&
            item.orig_mirror == item.is_back) {
            const Box orig_local =
                measure_text_ink_um(item.ref, style, item.orig_align_x, item.orig_align_y);
            const Vec2 orig_center =
                item.orig_anchor_um + rotate(box_center(orig_local), -item.orig_angle_deg);
            const Vec2 centered_anchor = orig_center - rotate(box_center(local_box), -item.orig_angle_deg);
            add_cand(centered_anchor, item.orig_angle_deg, local_box, tier, true);
        }

        for (double angle : {0.0, 90.0}) {
            if (angle != 0.0 && !o.allow_vertical) continue;
            const Box rot_box = world_text_shape(local_box, {0.0, 0.0}, angle).bbox();
            const Vec2 rmid = box_center(rot_box);
            const double half_w = 0.5 * (rot_box.x1 - rot_box.x0);
            const double half_h = 0.5 * (rot_box.y1 - rot_box.y0);
            const double p_half_w = 0.5 * (pbox.x1 - pbox.x0);
            const double p_half_h = 0.5 * (pbox.y1 - pbox.y0);

            for (double dr_mm : kRingOffsetsMm) {
                if (dr_mm > o.max_search_radius_mm + 1e-6) break;
                const double pad = base_gap_um + dr_mm * kUmPerMm;
                const Box bound = pbox.inflated(pad);
                const double north = bound.y0 - rot_box.y1;
                const double south = bound.y1 - rot_box.y0;
                const double west = bound.x0 - rot_box.x1;
                const double east = bound.x1 - rot_box.x0;
                const Vec2 mid = pc - rmid;

                // 4 cardinals.
                add_cand({mid.x, north}, angle, local_box, tier, false);
                add_cand({mid.x, south}, angle, local_box, tier, false);
                add_cand({east, mid.y}, angle, local_box, tier, false);
                add_cand({west, mid.y}, angle, local_box, tier, false);

                // 4 corners.
                add_cand({east, north}, angle, local_box, tier, false);
                add_cand({west, north}, angle, local_box, tier, false);
                add_cand({east, south}, angle, local_box, tier, false);
                add_cand({west, south}, angle, local_box, tier, false);

                // Tangential shifts along the 4 edges so dense rows can stagger cleanly.
                const double shift_x = std::max(half_w * 0.85, p_half_w * 0.6 + dr_mm * 350.0);
                const double shift_y = std::max(half_h * 0.85, p_half_h * 0.6 + dr_mm * 350.0);
                add_cand({mid.x - shift_x, north}, angle, local_box, tier, false);
                add_cand({mid.x + shift_x, north}, angle, local_box, tier, false);
                add_cand({mid.x - shift_x, south}, angle, local_box, tier, false);
                add_cand({mid.x + shift_x, south}, angle, local_box, tier, false);
                add_cand({east, mid.y - shift_y}, angle, local_box, tier, false);
                add_cand({east, mid.y + shift_y}, angle, local_box, tier, false);
                add_cand({west, mid.y - shift_y}, angle, local_box, tier, false);
                add_cand({west, mid.y + shift_y}, angle, local_box, tier, false);
            }
        }
    }
    return out;
}

CandidateEval evaluate_candidate(
    const CandidatePose& cand,
    const RefItem& item,
    const FaceIndex& face,
    const BoardOutlineChecker& outline,
    const SilkscreenPlaceOptions& o,
    QueryScratchSet& scratch) {
    const double silk_gap_um = o.silk_clearance_mm * kUmPerMm;
    const TextCheckFlags fl = evaluate_shape_against_face(
        cand.shape, cand.bbox, face, outline, silk_gap_um, nullptr, static_cast<std::size_t>(-1), scratch);

    CandidateEval ev;
    ev.hard_clear = fl.hard_clear();
    ev.body_clear = !fl.under_body;
    ev.readable = ev.hard_clear && ev.body_clear;

    const Vec2 c = box_center(cand.bbox);
    const double dist_parent_um = norm(c - item.parent_center_um);

    // Check if another footprint on the same face is significantly closer than the parent.
    double min_other_um = std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < face.fp_centers.size(); ++i) {
        if (face.fp_ids[i] == item.fp_index) continue;
        const double d = norm(c - face.fp_centers[i]);
        if (d < min_other_um) min_other_um = d;
    }

    double cost_um = dist_parent_um;
    if (fl.overlaps_courtyard) cost_um += 1200.0;
    if (cand.is_shrunk) {
        const double frac = std::max(0.0, (o.preferred_height_mm - cand.height_mm) /
                                          std::max(0.1, o.preferred_height_mm));
        cost_um += 850.0 * frac + 250.0;
    }
    if (cand.angle_deg != 0.0) cost_um += 220.0;
    if (min_other_um + 250.0 < dist_parent_um) {
        cost_um += 2200.0 + (dist_parent_um - min_other_um);
    }
    if (!cand.is_original) cost_um += 40.0;

    // Quantize to 0.01 um integer units for strict cross-platform determinism.
    ev.cost_quantized = static_cast<int64_t>(std::llround(cost_um * 100.0));
    return ev;
}

std::vector<CandidatePose> generate_dense_grid_candidates(
    const RefItem& item,
    const BoardOutlineChecker& outline,
    const SilkscreenPlaceOptions& o) {
    std::vector<CandidatePose> out;
    const auto tiers = build_font_tiers(item, o);
    if (tiers.empty()) return out;
    // Use the most compact legal fab-floor tier so tight pockets open up.
    const FontTier& tier = tiers.back();
    const DrawingTextStyle style{"", "", tier.width_mm, tier.height_mm, tier.stroke_mm, item.is_back};
    const Box local_box = measure_text_ink_um(item.ref, style, 0.5, 0.5);

    Box search_box = item.parent_anchor_box.inflated(o.max_search_radius_mm * kUmPerMm);
    if (outline.pboard && outline.pboard->has_outline()) {
        const Box bb = outline.pboard->outline_bbox();
        if (!bb.empty()) {
            const double bw = bb.x1 - bb.x0;
            const double bh = bb.y1 - bb.y0;
            if (bw <= 60000.0 && bh <= 60000.0) {
                search_box = bb;
            } else {
                search_box.x0 = std::max(search_box.x0, bb.x0);
                search_box.x1 = std::min(search_box.x1, bb.x1);
                search_box.y0 = std::max(search_box.y0, bb.y0);
                search_box.y1 = std::min(search_box.y1, bb.y1);
            }
        }
    }
    if (search_box.empty() || search_box.x1 <= search_box.x0 || search_box.y1 <= search_box.y0) {
        return out;
    }

    const double bw_um = search_box.x1 - search_box.x0;
    const double bh_um = search_box.y1 - search_box.y0;
    const double area_um2 = bw_um * bh_um;
    // Choose grid pitch so the ENTIRE search_box is covered without cutting off open pockets.
    const double step_um = std::clamp(std::sqrt(area_um2 / 2400.0), 320.0, 1200.0);
    const int nx = std::max(1, static_cast<int>(std::floor(bw_um / step_um)));
    const int ny = std::max(1, static_cast<int>(std::floor(bh_um / step_um)));

    struct GridPt {
        int64_t dist2_q = 0;
        int ix = 0;
        int iy = 0;
        Vec2 pos;
    };
    std::vector<GridPt> pts;
    pts.reserve(static_cast<std::size_t>(nx + 1) * static_cast<std::size_t>(ny + 1));
    for (int iy = 0; iy <= ny; ++iy) {
        const double y = search_box.y0 + static_cast<double>(iy) * step_um;
        for (int ix = 0; ix <= nx; ++ix) {
            const double x = search_box.x0 + static_cast<double>(ix) * step_um;
            if (!outline.inside({x, y})) continue;
            const Vec2 d = Vec2{x, y} - item.parent_center_um;
            const int64_t d2 = static_cast<int64_t>(std::llround((d.x * d.x + d.y * d.y) * 0.001));
            pts.push_back({d2, ix, iy, {x, y}});
        }
    }
    std::sort(pts.begin(), pts.end(), [](const GridPt& a, const GridPt& b) {
        return std::tie(a.dist2_q, a.iy, a.ix) < std::tie(b.dist2_q, b.iy, b.ix);
    });

    for (double angle : {0.0, 90.0}) {
        if (angle != 0.0 && !o.allow_vertical) continue;
        const Box rot_box = world_text_shape(local_box, {0.0, 0.0}, angle).bbox();
        const Vec2 rmid = box_center(rot_box);
        for (const auto& pt : pts) {
            const Vec2 loc = snap_local_um(item.world, pt.pos - rmid);
            const Vec2 snapped_world = item.world.apply(loc);
            Shape sh = world_text_shape(local_box, snapped_world, angle);
            Box bb = sh.bbox();
            out.push_back({snapped_world, angle, tier.height_mm, tier.width_mm, tier.stroke_mm,
                           std::move(sh), bb, false, tier.is_shrunk});
        }
    }
    return out;
}

bool eval_better(const CandidateEval& a, std::size_t idx_a,
                 const CandidateEval& b, std::size_t idx_b) {
    if (a.hard_clear != b.hard_clear) return a.hard_clear;
    if (a.body_clear != b.body_clear) return a.body_clear;
    if (a.cost_quantized != b.cost_quantized) return a.cost_quantized < b.cost_quantized;
    return idx_a < idx_b;
}

struct ByteEdit {
    std::size_t start = 0;
    std::size_t end = 0;
    std::string replacement;
};

void emit_ref_edits(const RefItem& item, std::vector<ByteEdit>& edits) {
    if (!item.changed) return;
    const Vec2 local_um = snap_local_um(item.world, item.opt_anchor_um);
    std::string at_str = "(at " + format_double_classic(local_um.x / kUmPerMm) + " " +
                         format_double_classic(local_um.y / kUmPerMm);
    const double norm_ang = normalize_angle_deg(item.opt_angle_deg);
    at_str += " " + format_double_classic(norm_ang, 3);
    if (item.orig_has_trailing_unlocked) {
        at_str += " unlocked";
    }
    at_str += ")";
    edits.push_back({item.at_node->byte_start, item.at_node->byte_end, std::move(at_str)});

    const bool need_effects_patch =
        !item.effects_node ||
        std::abs(item.opt_height_mm - item.orig_height_mm) > kSizeTolMm ||
        std::abs(item.opt_width_mm - item.orig_width_mm) > kSizeTolMm ||
        std::abs(item.opt_stroke_mm - item.orig_stroke_mm) > kSizeTolMm ||
        item.orig_mirror != item.is_back ||
        std::abs(item.orig_align_x - 0.5) > 1e-6 ||
        std::abs(item.orig_align_y - 0.5) > 1e-6;

    if (need_effects_patch && item.effects_node) {
        std::string eff_str = "(effects (font (size " +
                              format_double_classic(item.opt_height_mm, 4) + " " +
                              format_double_classic(item.opt_width_mm, 4) + ") (thickness " +
                              format_double_classic(item.opt_stroke_mm, 4) + "))";
        if (item.is_back) {
            eff_str += " (justify mirror)";
        }
        eff_str += ")";
        edits.push_back({item.effects_node->byte_start, item.effects_node->byte_end, std::move(eff_str)});
    }
}

std::string_view node_raw_slice(const KiCadPcb& pcb, const Node& n) {
    if (n.byte_start > pcb.raw_text.size() || n.byte_end > pcb.raw_text.size() ||
        n.byte_end < n.byte_start) {
        return {};
    }
    return std::string_view(pcb.raw_text).substr(n.byte_start, n.byte_end - n.byte_start);
}

bool is_fp_reference_node(const Node& n) {
    if (!n.is_list || n.size() < 3) return false;
    return (n.head() == "property" && n.atom_at(1) == "Reference") ||
           (n.head() == "fp_text" && n.atom_at(1) == "reference");
}

void append_metrics_json(std::string& out, const SilkscreenScoreMetrics& m) {
    out += "{\"total_count\":" + std::to_string(m.total_count);
    out += ",\"readable_count\":" + std::to_string(m.readable_count);
    out += ",\"readable_pct\":" + format_double_classic(m.readable_pct, 2);
    out += ",\"clipped_count\":" + std::to_string(m.clipped_count);
    out += ",\"overlap_count\":" + std::to_string(m.overlap_count);
    out += ",\"outside_board_count\":" + std::to_string(m.outside_board_count);
    out += ",\"under_body_count\":" + std::to_string(m.under_body_count);
    out += ",\"non_upright_count\":" + std::to_string(m.non_upright_count);
    out += ",\"undersized_count\":" + std::to_string(m.undersized_count);
    out += ",\"max_centroid_distance_mm\":" + format_double_classic(m.max_centroid_distance_mm, 3);
    out += ",\"mean_centroid_distance_mm\":" + format_double_classic(m.mean_centroid_distance_mm, 3);
    out += "}";
}

}  // namespace

std::string SilkscreenPlaceReport::to_json() const {
    std::string out = "{\"schema_version\":" + std::to_string(schema_version);
    out += ",\"readable_count\":" + std::to_string(after.readable_count);
    out += ",\"total_count\":" + std::to_string(after.total_count);
    out += ",\"readable_pct\":" + format_double_classic(after.readable_pct, 2);
    out += ",\"clipped_count\":" + std::to_string(after.clipped_count);
    out += ",\"overlap_count\":" + std::to_string(after.overlap_count);
    out += ",\"outside_board_count\":" + std::to_string(after.outside_board_count);
    out += ",\"under_body_count\":" + std::to_string(after.under_body_count);
    out += ",\"max_centroid_distance_mm\":" + format_double_classic(after.max_centroid_distance_mm, 3);
    out += ",\"moved_count\":" + std::to_string(moved_count);
    out += ",\"rotated_count\":" + std::to_string(rotated_count);
    out += ",\"shrunk_count\":" + std::to_string(shrunk_count);
    out += ",\"locked_count\":" + std::to_string(locked_count);
    out += ",\"hidden_skipped_count\":" + std::to_string(hidden_skipped_count);
    out += ",\"non_silk_skipped_count\":" + std::to_string(non_silk_skipped_count);
    out += ",\"pin1_markers_protected\":" + std::to_string(pin1_markers_protected);
    out += ",\"zero_copper_mutations\":" + std::string(zero_copper_mutations ? "true" : "false");
    out += ",\"min_readable_pct\":" + format_double_classic(min_readable_pct, 2);
    out += ",\"gate_passed\":" + std::string(gate_passed ? "true" : "false");
    out += ",\"before\":";
    append_metrics_json(out, before);
    out += ",\"after\":";
    append_metrics_json(out, after);
    out += ",\"entries\":[";
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (i > 0) out += ",";
        const auto& e = entries[i];
        out += "{\"ref\":" + escape_json(e.ref);
        out += ",\"uuid\":" + escape_json(e.uuid);
        out += ",\"layer\":" + escape_json(e.layer);
        out += ",\"locked\":" + std::string(e.locked ? "true" : "false");
        out += ",\"moved\":" + std::string(e.moved ? "true" : "false");
        out += ",\"rotated\":" + std::string(e.rotated ? "true" : "false");
        out += ",\"shrunk\":" + std::string(e.shrunk ? "true" : "false");
        out += ",\"readable_before\":" + std::string(e.readable_before ? "true" : "false");
        out += ",\"readable_after\":" + std::string(e.readable_after ? "true" : "false");
        out += ",\"before_anchor_mm\":[" + format_double_classic(e.before_anchor_um.x / kUmPerMm, 4) +
               "," + format_double_classic(e.before_anchor_um.y / kUmPerMm, 4) + "]";
        out += ",\"before_angle_deg\":" + format_double_classic(e.before_angle_deg, 2);
        out += ",\"before_size_mm\":[" + format_double_classic(e.before_height_mm, 3) + "," +
               format_double_classic(e.before_width_mm, 3) + "]";
        out += ",\"before_stroke_mm\":" + format_double_classic(e.before_stroke_mm, 3);
        out += ",\"after_anchor_mm\":[" + format_double_classic(e.after_anchor_um.x / kUmPerMm, 4) +
               "," + format_double_classic(e.after_anchor_um.y / kUmPerMm, 4) + "]";
        out += ",\"after_angle_deg\":" + format_double_classic(e.after_angle_deg, 2);
        out += ",\"after_size_mm\":[" + format_double_classic(e.after_height_mm, 3) + "," +
               format_double_classic(e.after_width_mm, 3) + "]";
        out += ",\"after_stroke_mm\":" + format_double_classic(e.after_stroke_mm, 3);
        out += ",\"centroid_distance_mm\":" + format_double_classic(e.centroid_distance_mm, 3);
        out += ",\"issues_before\":[";
        for (std::size_t j = 0; j < e.issues_before.size(); ++j) {
            if (j > 0) out += ",";
            out += escape_json(e.issues_before[j]);
        }
        out += "],\"issues_after\":[";
        for (std::size_t j = 0; j < e.issues_after.size(); ++j) {
            if (j > 0) out += ",";
            out += escape_json(e.issues_after[j]);
        }
        out += "]}";
    }
    out += "]}\n";
    return out;
}

std::string SilkscreenPlaceReport::to_text_summary() const {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::fixed << std::setprecision(2);
    os << "Silkscreen RefDes placement: "
       << after.readable_count << "/" << after.total_count
       << " readable (" << after.readable_pct << "%, before "
       << before.readable_count << "/" << before.total_count
       << " = " << before.readable_pct << "%)"
       << " | clipped=" << after.clipped_count
       << " overlap=" << after.overlap_count
       << " outside_board=" << after.outside_board_count
       << " under_body=" << after.under_body_count
       << " | moved=" << moved_count
       << " rotated=" << rotated_count
       << " shrunk=" << shrunk_count
       << " | max_dist=" << std::setprecision(3) << after.max_centroid_distance_mm << " mm"
       << " | pin1_protected=" << pin1_markers_protected
       << " | zero_copper_mutations=" << (zero_copper_mutations ? "true" : "false")
       << " | gate=" << (gate_passed ? "PASS" : "FAIL") << "\n";
    return os.str();
}

bool verify_zero_copper_and_polarity_mutations(const KiCadPcb& before, const KiCadPcb& after,
                                               std::string* reason) {
    auto fail = [&](std::string msg) {
        if (reason) *reason = std::move(msg);
        return false;
    };

    if (before.nets.size() != after.nets.size()) return fail("net count changed");
    for (std::size_t i = 0; i < before.nets.size(); ++i) {
        if (before.nets[i].id != after.nets[i].id || before.nets[i].name != after.nets[i].name) {
            return fail("net definition changed");
        }
    }

    if (before.segments.size() != after.segments.size()) return fail("segment count changed");
    if (before.arcs.size() != after.arcs.size()) return fail("arc count changed");
    if (before.vias.size() != after.vias.size()) return fail("via count changed");
    if (before.zones.size() != after.zones.size()) return fail("zone count changed");
    if (before.footprints.size() != after.footprints.size()) return fail("footprint count changed");
    if (before.root.size() != after.root.size()) return fail("top-level S-expression count changed");

    for (std::size_t i = 1; i < before.root.size(); ++i) {
        const Node& bn = before.root.items[i];
        const Node& an = after.root.items[i];
        if (!bn.is_list || !an.is_list || bn.head() != an.head()) {
            return fail("top-level item head changed at index " + std::to_string(i));
        }
        if (bn.head() != "footprint") {
            if (node_raw_slice(before, bn) != node_raw_slice(after, an)) {
                return fail("non-footprint item mutated: " + bn.head());
            }
            continue;
        }
        if (bn.size() != an.size()) return fail("footprint child count changed");
        for (std::size_t ci = 1; ci < bn.size(); ++ci) {
            const Node& bc = bn.items[ci];
            const Node& ac = an.items[ci];
            if (!is_fp_reference_node(bc)) {
                if (node_raw_slice(before, bc) != node_raw_slice(after, ac)) {
                    return fail("footprint non-Reference child mutated: " +
                                (bc.is_list ? bc.head() : bc.atom));
                }
            } else {
                if (!is_fp_reference_node(ac)) return fail("Reference node kind mutated");
                if (bc.atom_at(2) != ac.atom_at(2)) return fail("Reference text string mutated");
                const auto* bl = bc.find("layer");
                const auto* al = ac.find("layer");
                if ((bl == nullptr) != (al == nullptr) ||
                    (bl && al && normalize_silk_layer(bl->atom_at(1)) != normalize_silk_layer(al->atom_at(1)))) {
                    return fail("Reference layer mutated");
                }
            }
        }
    }
    return true;
}

SilkscreenScoreMetrics evaluate_silkscreen_legibility(const KiCadPcb& pcb,
                                                      const SilkscreenPlaceOptions& options) {
    validate_options(options);
    const SceneData scene = build_scene(pcb, options);
    return score_refs(scene.refs, scene.faces, scene.outline, options, false);
}

SilkscreenPlaceResult optimize_silkscreen_placement(const KiCadPcb& pcb,
                                                    const SilkscreenPlaceOptions& options) {
    SilkscreenPlaceResult result;
    try {
        validate_options(options);
    } catch (const std::exception& e) {
        result.ok = false;
        result.errors.emplace_back(e.what());
        return result;
    }

    SceneData scene = build_scene(pcb, options);
    result.report.min_readable_pct = options.min_readable_pct;
    result.report.hidden_skipped_count = scene.hidden_skipped;
    result.report.non_silk_skipped_count = scene.non_silk_skipped;
    result.report.pin1_markers_protected = scene.polarity_markers_protected;

    // Sort references deterministically by (layer, ref, uuid, byte_start) for report stability.
    std::sort(scene.refs.begin(), scene.refs.end(), [](const RefItem& a, const RefItem& b) {
        return std::tie(a.layer, a.ref, a.uuid, a.text_node->byte_start) <
               std::tie(b.layer, b.ref, b.uuid, b.text_node->byte_start);
    });

    // Compute exact BEFORE score across all visible silkscreen RefDes.
    std::vector<TextCheckFlags> before_flags;
    result.report.before = score_refs(scene.refs, scene.faces, scene.outline, options, false, &before_flags);

    // Reserve locked RefDes upfront on each face (never moved).
    std::vector<std::size_t> unlocked_order;
    unlocked_order.reserve(scene.refs.size());
    for (std::size_t i = 0; i < scene.refs.size(); ++i) {
        auto& r = scene.refs[i];
        const std::size_t side = r.is_back ? 1u : 0u;
        if (r.locked) {
            scene.faces[side].reserve_label(r.orig_shape);
            ++result.report.locked_count;
            continue;
        }
        // Deterministic integer crowding count within 4 mm of parent anchor box.
        const Box probe = r.parent_anchor_box.inflated(4000.0);
        int crowd = 0;
        scene.faces[side].hard_index.query(probe, [&](int) {
            ++crowd;
            return true;
        });
        r.local_crowding = crowd;
        unlocked_order.push_back(i);
    }

    // Place more crowded / constrained footprints first, breaking ties deterministically.
    std::sort(unlocked_order.begin(), unlocked_order.end(), [&](std::size_t ia, std::size_t ib) {
        const auto& a = scene.refs[ia];
        const auto& b = scene.refs[ib];
        const double area_a = (a.parent_anchor_box.x1 - a.parent_anchor_box.x0) *
                              (a.parent_anchor_box.y1 - a.parent_anchor_box.y0);
        const double area_b = (b.parent_anchor_box.x1 - b.parent_anchor_box.x0) *
                              (b.parent_anchor_box.y1 - b.parent_anchor_box.y0);
        const int64_t bucket_a = static_cast<int64_t>(std::llround(area_a / 1e5));
        const int64_t bucket_b = static_cast<int64_t>(std::llround(area_b / 1e5));
        return std::tie(b.local_crowding, bucket_a, a.layer, a.ref, a.uuid, a.text_node->byte_start) <
               std::tie(a.local_crowding, bucket_b, b.layer, b.ref, b.uuid, b.text_node->byte_start);
    });

    const int n_threads = std::max(1, options.threads);

    auto score_batch = [&](const std::vector<CandidatePose>& cands,
                           const RefItem& item,
                           const FaceIndex& face,
                           std::vector<CandidateEval>& evals) -> std::size_t {
        evals.resize(cands.size());
        const std::size_t worker_count =
            (n_threads > 1 && cands.size() >= 32)
                ? std::min<std::size_t>(static_cast<std::size_t>(n_threads), cands.size())
                : 1u;
        if (worker_count == 1u) {
            QueryScratchSet scratch;
            for (std::size_t ci = 0; ci < cands.size(); ++ci) {
                evals[ci] = evaluate_candidate(cands[ci], item, face, scene.outline, options, scratch);
            }
        } else {
            std::vector<std::thread> pool;
            pool.reserve(worker_count - 1u);
            const std::size_t chunk = (cands.size() + worker_count - 1u) / worker_count;
            auto run_slice = [&](std::size_t begin_idx, std::size_t end_idx) {
                QueryScratchSet scratch;
                for (std::size_t ci = begin_idx; ci < end_idx; ++ci) {
                    evals[ci] = evaluate_candidate(cands[ci], item, face, scene.outline, options, scratch);
                }
            };
            for (std::size_t t = 1; t < worker_count; ++t) {
                const std::size_t b = t * chunk;
                const std::size_t e = std::min(cands.size(), b + chunk);
                if (b < e) pool.emplace_back(run_slice, b, e);
            }
            run_slice(0, std::min(cands.size(), chunk));
            for (auto& th : pool) th.join();
        }
        std::size_t best_ci = 0;
        for (std::size_t ci = 1; ci < cands.size(); ++ci) {
            if (eval_better(evals[ci], ci, evals[best_ci], best_ci)) {
                best_ci = ci;
            }
        }
        return best_ci;
    };

    for (std::size_t idx : unlocked_order) {
        auto& item = scene.refs[idx];
        const std::size_t side = item.is_back ? 1u : 0u;
        auto& face = scene.faces[side];

        auto candidates = generate_candidates(item, options);
        if (candidates.empty()) {
            face.reserve_label(item.orig_shape);
            continue;
        }

        std::vector<CandidateEval> evals;
        std::size_t best_ci = score_batch(candidates, item, face, evals);

        // Phase 2: if no ring candidate achieved a hard-clear & body-clear slot,
        // sweep a deterministic dense grid over open board pockets.
        if (!evals[best_ci].readable) {
            auto grid_cands = generate_dense_grid_candidates(item, scene.outline, options);
            if (!grid_cands.empty()) {
                std::vector<CandidateEval> grid_evals;
                const std::size_t best_grid = score_batch(grid_cands, item, face, grid_evals);
                if (eval_better(grid_evals[best_grid], 0, evals[best_ci], 1)) {
                    candidates = std::move(grid_cands);
                    evals = std::move(grid_evals);
                    best_ci = best_grid;
                }
            }
        }

        // Guard: never move a hard-clear original label onto a hard-violating pose.
        if (!evals[best_ci].hard_clear) {
            QueryScratchSet check_scratch;
            const TextCheckFlags orig_fl = evaluate_shape_against_face(
                item.orig_shape, item.orig_bbox, face, scene.outline,
                options.silk_clearance_mm * kUmPerMm, nullptr, static_cast<std::size_t>(-1),
                check_scratch);
            if (orig_fl.hard_clear()) {
                face.reserve_label(item.orig_shape);
                continue;
            }
        }

        const auto& chosen = candidates[best_ci];
        item.opt_anchor_um = chosen.anchor_um;
        item.opt_angle_deg = chosen.angle_deg;
        item.opt_height_mm = chosen.height_mm;
        item.opt_width_mm = chosen.width_mm;
        item.opt_stroke_mm = chosen.stroke_mm;
        item.opt_shape = chosen.shape;
        item.opt_bbox = chosen.bbox;

        item.moved = norm(item.opt_anchor_um - item.orig_anchor_um) > kCoordTolUm;
        item.rotated = std::abs(normalize_angle_deg(item.opt_angle_deg) -
                                normalize_angle_deg(item.orig_angle_deg)) > kAngleTolDeg;
        item.shrunk = (item.opt_height_mm + kSizeTolMm < item.orig_height_mm) ||
                      (item.opt_width_mm + kSizeTolMm < item.orig_width_mm);
        const bool size_or_style_changed =
            std::abs(item.opt_height_mm - item.orig_height_mm) > kSizeTolMm ||
            std::abs(item.opt_width_mm - item.orig_width_mm) > kSizeTolMm ||
            std::abs(item.opt_stroke_mm - item.orig_stroke_mm) > kSizeTolMm ||
            item.orig_mirror != item.is_back;
        item.changed = item.moved || item.rotated || size_or_style_changed;

        face.reserve_label(item.opt_shape);
    }

    // Apply surgical byte patches ONLY to modified Reference nodes.
    std::vector<ByteEdit> edits;
    for (const auto& item : scene.refs) {
        emit_ref_edits(item, edits);
    }

    std::string patched = pcb.raw_text;
    if (!edits.empty()) {
        std::sort(edits.begin(), edits.end(), [](const ByteEdit& a, const ByteEdit& b) {
            return a.start < b.start;
        });
        std::string rebuilt;
        rebuilt.reserve(pcb.raw_text.size() + edits.size() * 64);
        std::size_t pos = 0;
        for (const auto& e : edits) {
            rebuilt.append(pcb.raw_text, pos, e.start - pos);
            rebuilt += e.replacement;
            pos = e.end;
        }
        rebuilt.append(pcb.raw_text, pos);
        patched = std::move(rebuilt);
    }

    // Reparse patched board and strictly verify zero copper/polarity mutations.
    try {
        result.pcb = read_kicad_pcb(patched, UnknownBoardToken::Preserve);
        result.pcb_text = patched;
    } catch (const std::exception& e) {
        result.ok = false;
        result.errors.emplace_back(std::string("Reparse failed after silkscreen patching: ") + e.what());
        return result;
    }

    std::string mutation_reason;
    result.report.zero_copper_mutations =
        verify_zero_copper_and_polarity_mutations(pcb, result.pcb, &mutation_reason);
    if (!result.report.zero_copper_mutations) {
        result.ok = false;
        result.errors.push_back("Zero-copper/polarity mutation invariant violated: " + mutation_reason);
        return result;
    }

    // Re-score on the reparsed board to prove post-writeback legibility matches 100%.
    const SceneData after_scene = build_scene(result.pcb, options);
    auto sorted_after_refs = after_scene.refs;
    std::sort(sorted_after_refs.begin(), sorted_after_refs.end(),
              [](const RefItem& a, const RefItem& b) {
                  return std::tie(a.layer, a.ref, a.uuid, a.text_node->byte_start) <
                         std::tie(b.layer, b.ref, b.uuid, b.text_node->byte_start);
              });
    std::vector<TextCheckFlags> after_flags;
    result.report.after = score_refs(sorted_after_refs, after_scene.faces, after_scene.outline,
                                     options, false, &after_flags);

    result.report.entries.reserve(scene.refs.size());
    for (std::size_t i = 0; i < scene.refs.size(); ++i) {
        const auto& r = scene.refs[i];
        const auto& ar = (i < sorted_after_refs.size()) ? sorted_after_refs[i] : r;
        const TextCheckFlags bf = (i < before_flags.size()) ? before_flags[i] : TextCheckFlags{};
        const TextCheckFlags af = (i < after_flags.size()) ? after_flags[i] : TextCheckFlags{};

        if (r.moved) ++result.report.moved_count;
        if (r.rotated) ++result.report.rotated_count;
        if (r.shrunk) ++result.report.shrunk_count;

        SilkscreenRefEntry entry;
        entry.ref = r.ref;
        entry.uuid = r.uuid;
        entry.layer = r.layer;
        entry.locked = r.locked;
        entry.moved = r.moved;
        entry.rotated = r.rotated;
        entry.shrunk = r.shrunk;
        entry.readable_before = bf.readable();
        entry.readable_after = af.readable();
        entry.before_anchor_um = r.orig_anchor_um;
        entry.before_angle_deg = r.orig_angle_deg;
        entry.before_height_mm = r.orig_height_mm;
        entry.before_width_mm = r.orig_width_mm;
        entry.before_stroke_mm = r.orig_stroke_mm;
        entry.after_anchor_um = ar.orig_anchor_um;
        entry.after_angle_deg = ar.orig_angle_deg;
        entry.after_height_mm = ar.orig_height_mm;
        entry.after_width_mm = ar.orig_width_mm;
        entry.after_stroke_mm = ar.orig_stroke_mm;
        entry.centroid_distance_mm = norm(box_center(ar.orig_bbox) - r.parent_center_um) / kUmPerMm;
        entry.issues_before = bf.issue_list();
        entry.issues_after = af.issue_list();
        result.report.entries.push_back(std::move(entry));
    }

    result.report.gate_passed =
        result.report.zero_copper_mutations &&
        result.report.after.readable_pct + 1e-9 >= options.min_readable_pct &&
        result.report.after.clipped_count == 0 &&
        result.report.after.overlap_count == 0 &&
        result.report.after.outside_board_count == 0;
    result.ok = true;
    return result;
}

SilkscreenPlaceResult optimize_silkscreen_placement(std::string_view pcb_text,
                                                    const SilkscreenPlaceOptions& options) {
    SilkscreenPlaceResult result;
    try {
        const KiCadPcb pcb = read_kicad_pcb(pcb_text, UnknownBoardToken::Preserve);
        return optimize_silkscreen_placement(pcb, options);
    } catch (const std::exception& e) {
        result.ok = false;
        result.errors.emplace_back(e.what());
        return result;
    }
}

}  // namespace kr
