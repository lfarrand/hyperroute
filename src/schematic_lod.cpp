// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/schematic_lod.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <iterator>
#include <limits>
#include <locale>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <utility>

namespace kr {
namespace {

using Lod = SchematicOverviewLod;
using Box = Lod::Box;
using Label = Lod::Label;
using Kind = Lod::Kind;
using Tier = Lod::Tier;
using Placement = Lod::Placement;
using Pixel = std::int64_t;

struct Policy {
    std::string_view name;
    int priority;
    Tier first;
};

constexpr Policy policies[] = {
    {"Power", 1, Tier::Overview}, {"GlobalLabel", 1, Tier::Overview},
    {"HierarchicalSheetPin", 2, Tier::Overview},
    {"CriticalClock", 3, Tier::Overview}, {"DiffNet", 3, Tier::Overview},
    {"LocalNetLabel", 4, Tier::Overview}, {"RefDes", 5, Tier::Overview},
    {"Value", 6, Tier::SheetMid}, {"MPN", 6, Tier::CloseUp}, {"Footprint", 6, Tier::CloseUp},
    {"PinName", 7, Tier::Detail}, {"PinNumber", 8, Tier::Detail}
};

const Policy& policy(Kind kind) {
    const auto index = static_cast<std::size_t>(kind);
    if (index >= std::size(policies)) throw std::invalid_argument("Unknown schematic label kind");
    return policies[index];
}

int priority(const Placement& p) {
    return p.focused ? 0 : policy(p.label.kind).priority;
}

bool canonical(const Placement& a, const Placement& b) {
    if (priority(a) != priority(b)) return priority(a) < priority(b);
    const auto key = [](const Label& l) {
        return std::tie(l.object_id, l.y_px, l.x_px, l.kind, l.text, l.net_id, l.component_id,
                        l.width_px, l.font_px, l.vertical);
    };
    return key(a.label) < key(b.label);
}

Box anchored(const Label& label, int font, int pad) {
    Pixel width = (Pixel(label.width_px) * font + label.font_px - 1) / label.font_px;
    if (width > std::numeric_limits<int>::max()) throw std::invalid_argument("Label too wide");
    Pixel height = font;
    if (label.vertical) std::swap(width, height);
    const Pixel x = label.x_px - width / 2, y = label.y_px - height / 2;
    return {x - pad, y - pad, x + width + pad, y + height + pad};
}

Box shifted(Box box, Pixel dx, Pixel dy) {
    return {box.left + dx, box.top + dy, box.right + dx, box.bottom + dy};
}

void extend(Box& bounds, Box box) {
    bounds.left = std::min(bounds.left, box.left);
    bounds.top = std::min(bounds.top, box.top);
    bounds.right = std::max(bounds.right, box.right);
    bounds.bottom = std::max(bounds.bottom, box.bottom);
}

double area(Box box) {
    return double(box.right - box.left) * double(box.bottom - box.top);
}

// Each padded box spans at most four cells, including for long vertical labels.
// Indices refer to the canonical placement order, independent of cell traversal.
class Grid {
    using Cell = std::pair<Pixel, Pixel>;
    std::map<Cell, std::vector<std::size_t>> cells_;
    Pixel width_ = 1, height_ = 1;
    const std::vector<Placement>& placed_;

    void visit(Box b, auto visit_cell) const {
        for (Pixel y = b.top / height_; y <= (b.bottom - 1) / height_; ++y)
            for (Pixel x = b.left / width_; x <= (b.right - 1) / width_; ++x)
                visit_cell(Cell{x, y});
    }

public:
    explicit Grid(const std::vector<Placement>& placed) : placed_(placed) {}

    void size_for(Box b) {
        width_ = std::max(width_, b.right - b.left);
        height_ = std::max(height_, b.bottom - b.top);
    }

    std::optional<std::size_t> blocker(Box box) const {
        std::optional<std::size_t> first;
        visit(box, [&](Cell cell) {
            const auto found = cells_.find(cell);
            if (found == cells_.end()) return;
            for (auto i : found->second) {
                if (first && i >= *first) break;
                if (placed_[i].box.overlaps(box)) first = i;
            }
        });
        return first;
    }

    std::size_t insert(std::size_t index) {
        const Box box = placed_[index].box;
        std::size_t overlaps = 0;
        visit(box, [&](Cell cell) {
            auto& entries = cells_[cell];
            for (auto i : entries) {
                // Count a pair only in the cell containing the intersection's top left.
                const Box other = placed_[i].box;
                const Cell start{std::max(box.left, other.left) / width_,
                                 std::max(box.top, other.top) / height_};
                overlaps += start == cell && box.overlaps(other);
            }
            entries.push_back(index);
        });
        return overlaps;
    }
};

// A leader moves only the display box. If the five local slots are full,
// skip past whole blocking rows until a focused label fits.
std::optional<std::size_t> place(Placement& p, const Grid& grid, const std::vector<Placement>& placed) {
    const Box b = p.box;
    const auto first = grid.blocker(b);
    if (!first) return {};
    const Pixel w = b.right - b.left, h = b.bottom - b.top;
    for (Box box : {shifted(b, 0, -h), shifted(b, 0, h), shifted(b, w, 0), shifted(b, -w, 0)}) {
        if (!grid.blocker(box)) {
            p.box = box;
            return {};
        }
    }
    if (!p.focused) return first;
    p.extended_leader = true;
    while (auto hit = grid.blocker(p.box))
        p.box = shifted(p.box, 0, placed[*hit].box.bottom - p.box.top);
    return {};
}

}  // namespace

bool SchematicOverviewLod::Box::overlaps(const Box& other) const {
    return left < other.right && right > other.left && top < other.bottom && bottom > other.top;
}

SchematicOverviewLod::Tier SchematicOverviewLod::classify(const Options& options) {
    if (!(options.scale_factor > 0)) throw std::invalid_argument("Invalid scale factor");
    const double scale = options.px_per_mm / options.scale_factor;
    if (!(scale > 0 && std::isfinite(scale)))
        throw std::invalid_argument("Invalid schematic scale");
    if (options.symbol_count && *options.symbol_count < 40) return Tier::CloseUp;
    if (scale < 3) return Tier::Overview;
    if (scale < 6) return Tier::SheetMid;
    if (scale < 12) return Tier::Detail;
    return Tier::CloseUp;
}

SchematicOverviewLod::Layout SchematicOverviewLod::layout(std::span<const Label> labels,
                                                          const Options& options) {
    Layout result{classify(options), options.pad_px, {}, {}, {}};
    if (options.pad_px < 0) throw std::invalid_argument("Negative label padding");
    auto nets = options.focused_nets;
    const auto selected = [&](const Label& l) {
        return !l.component_id.empty() && options.focused_components.contains(l.component_id);
    };
    for (const auto& l : labels)
        if (selected(l) && !l.net_id.empty()) nets.insert(l.net_id);

    auto& visible = result.visible_labels;
    auto& metrics = result.readability_metrics;
    Grid grid(visible);
    std::vector<Placement> ordered;
    ordered.reserve(labels.size());
    std::size_t requested = 0, preserved = 0;
    for (const auto& l : labels) {
        if (l.object_id.empty() || l.text.empty() || l.font_px <= 0 || l.width_px <= 0)
            throw std::invalid_argument("Invalid schematic label");
        const bool focused = selected(l) || (!l.net_id.empty() && nets.contains(l.net_id));
        const int font = std::max({9, options.min_font_px, l.font_px});
        const Box box = anchored(l, font, options.pad_px);
        Placement p{l, box, font, focused, false};
        if (policy(l.kind).first <= result.tier || focused) grid.size_for(box);
        requested += focused;
        ordered.push_back(std::move(p));
    }
    std::sort(ordered.begin(), ordered.end(), canonical);
    Box bounds{};
    double occupied = 0;
    for (auto& p : ordered) {
        if (!p.focused && policy(p.label.kind).first > result.tier) {
            result.culled_labels.push_back({std::move(p), std::nullopt});
            continue;
        }
        if (auto hit = place(p, grid, visible)) {
            result.culled_labels.push_back({std::move(p), visible[*hit].label.object_id});
            continue;
        }
        p.dimmed = requested && !p.focused;
        preserved += p.focused;
        occupied += area(p.box);
        if (visible.empty()) bounds = p.box;
        else extend(bounds, p.box);
        visible.push_back(std::move(p));
        metrics.overlap_count += grid.insert(visible.size() - 1);
    }
    if (requested) metrics.selected_net_preserved_pct = 100.0 * preserved / requested;
    if (!visible.empty()) metrics.label_density = occupied / area(bounds);
    return result;
}

namespace {

std::string quoted_json(std::string_view s) {
    constexpr char hex[] = "0123456789abcdef";
    std::string out = "\"";
    for (unsigned char c : s) {
        if (c < 32) {
            out += "\\u00";
            out += hex[c >> 4];
            out += hex[c & 15];
        } else {
            if (c == '"' || c == '\\') out += '\\';
            out += static_cast<char>(c);
        }
    }
    return out + '"';
}

void write_label(std::ostream& out, const Placement& p) {
    const auto& l = p.label;
    out << "{\"object_id\":" << quoted_json(l.object_id) << ",\"kind\":\"" << policy(l.kind).name
        << "\",\"text\":" << quoted_json(l.text) << ",\"net_id\":" << quoted_json(l.net_id)
        << ",\"component_id\":" << quoted_json(l.component_id) << ",\"priority\":" << priority(p)
        << ",\"x_px\":" << l.x_px << ",\"y_px\":" << l.y_px << ",\"width_px\":" << l.width_px
        << ",\"source_font_px\":" << l.font_px << ",\"vertical\":" << l.vertical
        << ",\"font_px\":" << p.font_px << ",\"focused\":" << p.focused << ",\"dimmed\":" << p.dimmed
        << ",\"extended_leader\":" << p.extended_leader
        << ",\"box\":[" << p.box.left << ',' << p.box.top << ',' << p.box.right << ',' << p.box.bottom << ']';
}

std::string xml_text(std::string_view s) {
    std::string out;
    for (unsigned char c : s) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else out += c < 32 ? ' ' : static_cast<char>(c);
    }
    return out;
}

void draw_leader(std::ostream& out, const Placement& p) {
    const auto& l = p.label;
    const auto& b = p.box;
    const auto x = std::clamp<Pixel>(l.x_px, b.left, b.right);
    const auto y = std::clamp<Pixel>(l.y_px, b.top, b.bottom);
    if (x != l.x_px || y != l.y_px)
        out << "<path stroke=\"#92a5b4\" d=\"M" << l.x_px << ' ' << l.y_px << " L" << x << ' ' << y << "\"/>";
}

void draw_label(std::ostream& out, const Placement& p, int pad, bool before) {
    const auto& l = p.label;
    const Box b = before ? anchored(l, l.font_px, pad) : p.box;
    const Pixel x = b.left + (b.right - b.left) / 2, y = b.top + (b.bottom - b.top) / 2;
    const Pixel width = (l.vertical ? b.bottom - b.top : b.right - b.left) - 2LL * pad;
    const char* colour = p.focused ? "#00695c" : (!before && p.dimmed ? "#798897" : "#243549");
    out << "<text transform=\"translate(" << x << ' ' << y << ')';
    if (l.vertical) out << " rotate(-90)";
    out << "\" fill=\"" << colour << "\" font-size=\"" << (before ? l.font_px : p.font_px)
        << "\" textLength=\"" << width << "\" lengthAdjust=\"spacingAndGlyphs\">"
        << xml_text(l.text) << "</text>\n";
}

}  // namespace

std::string SchematicOverviewLod::Layout::json() const {
    constexpr std::array names{"Overview", "SheetMid", "Detail", "CloseUp"};
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::boolalpha << std::setprecision(std::numeric_limits<double>::max_digits10)
        << "{\"tier\":\"" << names.at(static_cast<std::size_t>(tier)) << "\",\"pad_px\":" << pad_px
        << ",\"visible_labels\":[";
    for (std::size_t i = 0; i < visible_labels.size(); ++i) {
        if (i) out << ',';
        write_label(out, visible_labels[i]);
        out << '}';
    }
    out << "],\"culled_labels\":[";
    for (std::size_t i = 0; i < culled_labels.size(); ++i) {
        if (i) out << ',';
        const auto& c = culled_labels[i];
        write_label(out, c.placement);
        out << ",\"reason\":\"" << (c.occluded_by_id ? "occluded" : "lod") << "\",\"occluded_by_id\":"
            << (c.occluded_by_id ? quoted_json(*c.occluded_by_id) : "null") << '}';
    }
    out << "],\"readability_metrics\":{\"overlap_count\":" << readability_metrics.overlap_count
        << ",\"selected_net_preserved_pct\":" << readability_metrics.selected_net_preserved_pct
        << ",\"label_density\":" << readability_metrics.label_density << "}}";
    return out.str();
}

std::string SchematicOverviewLod::Layout::svg() const {
    std::optional<Box> bounds;
    const auto include = [&](Box box) {
        if (bounds) extend(*bounds, box);
        else bounds = box;
    };
    for (const auto& p : visible_labels) {
        include(anchored(p.label, p.label.font_px, pad_px));
        include(p.box);
    }
    for (const auto& c : culled_labels) include(c.placement.box);
    const Box b = bounds.value_or(Box{});
    const Pixel width = std::max<Pixel>(120, b.right - b.left + 32), height = b.bottom - b.top + 64;
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 " << 2 * width << ' ' << height
        << "\" font-family=\"monospace\" text-anchor=\"middle\" dominant-baseline=\"central\">\n"
        << "<rect width=\"100%\" height=\"100%\" fill=\"white\"/>"
        << "<path stroke=\"#ccd6df\" d=\"M" << width << " 0v" << height << "\"/>\n";
    for (bool before : {true, false}) {
        const Pixel offset = before ? 0 : width;
        out << "<text x=\"" << offset + width / 2 << "\" y=\"20\" font-size=\"14\">"
            << (before ? "Before" : "After") << "</text>\n<g transform=\"translate("
            << offset + (width - (b.right - b.left)) / 2 - b.left << ' ' << 48 - b.top << ")\">\n";
        if (before) {
            for (const auto& c : culled_labels) draw_label(out, c.placement, pad_px, true);
        } else {
            for (const auto& p : visible_labels) draw_leader(out, p);
        }
        for (const auto& p : visible_labels) draw_label(out, p, pad_px, before);
        out << "</g>\n";
    }
    return out.str() + "</svg>\n";
}

}  // namespace kr
