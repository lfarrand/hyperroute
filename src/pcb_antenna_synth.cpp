// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/pcb_antenna_synth.hpp"

#include "kr/kicad_pcb.hpp"
#include "kr/length_match.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <numbers>
#include <sstream>
#include <stdexcept>

namespace kr {
namespace {
using Nm = std::int64_t;
using Kind = PcbAntennaKind;
using Match = AntennaMatchLayout;
constexpr Nm mm = 1000000;
constexpr double light_nm_s = 299792458e9;

void require(bool ok, const char* why) {
    if (!ok) throw std::invalid_argument(why);
}

bool balanced(Kind k) {
    return k == Kind::Dipole || k == Kind::DifferentialLoop || k == Kind::Bowtie || k == Kind::Vivaldi;
}

bool wideband(Kind k) {
    return k == Kind::Disc || k == Kind::Vivaldi || k == Kind::Bowtie;
}

bool shorted(Kind k) {
    return k == Kind::Ifa || k == Kind::Mifa || k == Kind::Pifa || k == Kind::BranchedIfa ||
           k == Kind::Slot || k == Kind::DifferentialLoop;
}

void validate(const PcbAntennaSpec& p) {
    require(p.kind >= Kind::Ifa && p.kind <= Kind::Vivaldi && p.match >= Match::Pi0402 &&
            p.match <= Match::T0201, "antenna.topology");
    const bool multi = p.kind == Kind::BranchedIfa || p.kind == Kind::CoupledMonopole;
    require(multi ? p.bands.size() == 2 || p.bands.size() == 3 : p.bands.size() == 1, "antenna.band_count");
    Nm previous = 0;
    for (const auto& b : p.bands) {
        require(b.low_hz >= 400000000 && b.low_hz > previous && b.low_hz < b.high_hz &&
                b.high_hz <= 10600000000, "antenna.band");
        previous = b.high_hz;
    }
    require((p.layers == 2 || p.layers == 4) && p.copper_nm >= 5000 && p.copper_nm <= 150000 &&
            p.board_nm >= p.layers * p.copper_nm + (p.layers - 1) * 50000 && p.board_nm <= 5 * mm &&
            p.dk > 1 && p.dk <= 30 && p.loss_tangent >= 0 && p.loss_tangent < 1, "antenna.stackup");
    require(p.mask_nm >= 0 && p.mask_nm <= 200000 && p.mask_dk >= 0 && p.mask_dk <= 30 &&
            (!p.mask_nm || p.mask_dk >= 1), "antenna.mask");
    require(p.trace_nm >= 200000 && p.trace_nm <= mm && p.spacing_nm >= 100000 &&
            p.spacing_nm <= 500000 && p.feed_short_pitch_nm >= 2 * mm && p.feed_short_pitch_nm <= 8 * mm &&
            p.ground_width_nm >= 20 * mm && p.ground_width_nm <= 500 * mm &&
            p.ground_depth_nm >= 10 * mm && p.ground_depth_nm <= 500 * mm, "antenna.dimensions");
    require(p.tab_nm >= 0 && p.tab_nm <= 30 * mm &&
            (!p.tab_nm || (!wideband(p.kind) && p.kind != Kind::Slot && p.kind != Kind::DifferentialLoop)),
            "antenna.trim");
    require((!p.box_width_nm && !p.box_depth_nm) ||
            (p.box_width_nm > 0 && p.box_width_nm <= 1000 * mm &&
             p.box_depth_nm > 0 && p.box_depth_nm <= 1000 * mm), "antenna.box");
}

std::string metadata(const PcbAntennaSpec& p) {
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << std::setprecision(17) << "v1 " << static_cast<int>(p.kind) << ' ' << static_cast<int>(p.match)
      << ' ' << p.layers << ' ' << p.board_nm << ' ' << p.copper_nm << ' ' << p.dk << ' ' << p.loss_tangent
      << ' ' << p.mask_nm << ' ' << p.mask_dk << ' ' << p.open_mask << ' ' << p.trace_nm << ' '
      << p.spacing_nm << ' ' << p.feed_short_pitch_nm << ' ' << p.ground_width_nm << ' '
      << p.ground_depth_nm << ' ' << p.tab_nm << ' ' << p.box_width_nm << ' ' << p.box_depth_nm
      << ' ' << p.bands.size();
    for (auto b : p.bands) s << ' ' << b.low_hz << ' ' << b.high_hz;
    return s.str();
}

// Reuse the delay model for bare microstrip. Estimate how much of its
// air-side fringe is occupied by the mask. The same stack without a
// continuous return beneath a radiator gives only a starting length.
double effective_dk(const PcbAntennaSpec& p, Nm width) {
    const double h = (p.board_nm - p.layers * p.copper_nm) / 1000.0;
    const double bare = microstrip_effective_er(width / 1000.0, h, p.copper_nm / 1000.0, p.dk);
    const double air = (p.dk - bare) / (p.dk - 1);
    const double coating = p.open_mask ? 0 : p.mask_nm / (p.mask_nm + width / 2.0);
    return bare + air * coating * (p.mask_dk - 1);
}

// Invert the quasi-static line model on the integer grid. This applies
// only to the uniform single-ended input over the finite back plane.
Nm input_width(const PcbAntennaSpec& p) {
    auto impedance = [&](Nm width) {
        const double u = static_cast<double>(width) / (p.board_nm - p.layers * p.copper_nm);
        const double f = 6 + (2 * std::numbers::pi - 6) * std::exp(-std::pow(30.666 / u, 0.7528));
        return 60 / std::sqrt(effective_dk(p, width)) * std::log(f / u + std::sqrt(1 + 4 / (u * u)));
    };
    Nm lo = 200000, hi = p.ground_width_nm / 2;
    require(impedance(lo) >= 50 && impedance(hi) <= 50, "antenna.input_width");
    while (lo < hi) {
        const Nm mid = (lo + hi) / 2;
        if (impedance(mid) > 50) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

struct Point { Nm x, y; };
using Polygon = std::vector<Point>;

Polygon rect(Nm left, Nm top, Nm right, Nm bottom) {
    require(left < right && top < bottom, "antenna.feature_too_small");
    return {{left, top}, {right, top}, {right, bottom}, {left, bottom}};
}

struct Pad {
    std::string number, net;
    Point at, size;
    std::vector<Polygon> copper = {};
    bool hole = false, back = false;
};

struct Layout {
    std::vector<Pad> pads;
    Nm left = 0, top = 0, right = 0;
    Polygon slot;
};

void meander(Pad& feed, Nm y, Nm length, Nm width, Nm pitch, Nm tab) {
    // Three parallel runs, with the two turns counted in the centreline length.
    const Nm run = (length - 2 * pitch) / 3;
    const Nm end = length - 2 * pitch - 2 * run + tab;
    require(run > width, "antenna.meander_too_short");
    const Nm a = width / 2, b = width - a;
    for (int i = 0; i < 3; ++i) {
        feed.copper.push_back(rect(-a, y - a, (i == 2 ? end : run) + b, y + b));
        const Nm x = i == 0 ? run : 0;
        if (i < 2) feed.copper.push_back(rect(x - a, y - pitch - a, x + b, y + b));
        y -= pitch;
    }
}

void flare(Pad& pad, int sign, Nm length, Nm width, Kind k) {
    const Nm x = pad.at.x;
    const Nm a = width / 2;
    if (k == Kind::Bowtie) {
        const Nm tip = x + sign * length;
        pad.copper.push_back({{x, -length - a}, {tip, -length - length / 2},
                              {tip, -length / 2}, {x, -length + a}});
    } else {
        // Direct balanced excitation at the narrow end of an exponential slot.
        Polygon wing;
        for (int i = 0; i <= 32; ++i) {
            const double f = (std::exp(i / 8.0) - 1) / (std::exp(4.0) - 1);
            wing.push_back({x + sign * (std::llround(length * f) - a), -2 * length * i / 32});
        }
        wing.push_back({x + sign * (length + 2 * width), -2 * length});
        wing.push_back({x + sign * (length + 2 * width), 0});
        pad.copper.push_back(wing);
    }
}

void radiator(Layout& out, const PcbAntennaSpec& p, const std::vector<AntennaScreen>& bands) {
    const Nm w = p.trace_nm, a = w / 2, b = w - a, d = p.feed_short_pitch_nm;
    const Nm q = bands.front().quarter_wave_nm, pitch = w + p.spacing_nm;
    const Nm rise = std::min(4 * mm, q / 4);
    require(rise >= w, "antenna.rise");
    const auto k = p.kind;
    Pad feed{"1", "ANT", {0, 0}, {2 * a, 2 * a}};
    Pad ret{"2", balanced(k) ? "ANT_N" : "GND", {-d, 0}, {2 * a, 2 * a}};
    const Nm up = k == Kind::Bowtie ? q : k == Kind::Vivaldi ? 0 : rise;
    feed.copper.push_back(rect(-a, -up - a, b, mm));
    ret.copper.push_back(rect(-d - a, -a, -d + b, 6 * mm));
    if (shorted(k) && k != Kind::Slot && k != Kind::DifferentialLoop) {
        ret.copper.push_back(rect(-d - a, -rise - a, -d + b, b));
        feed.copper.push_back(rect(-d - a, -rise - a, b, -rise + b));
        require(q > rise + d + w, "antenna.short_offset");
    }
    switch (k) {
    case Kind::Monopole:
        feed.copper.push_back(rect(-a, -q - p.tab_nm, b, 0));
        break;
    case Kind::Mifa:
    case Kind::MeanderedMonopole:
        meander(feed, -rise, q - rise - (k == Kind::Mifa ? d : 0), w, pitch, p.tab_nm);
        break;
    case Kind::Pifa:
    case Kind::Ifa:
    case Kind::BranchedIfa:
    case Kind::CoupledMonopole: {
        const Nm start = shorted(k) ? d : 0;
        const Nm end = q - rise - start + p.tab_nm;
        const Nm plate = k == Kind::Pifa ? q / 4 : a;
        feed.copper.push_back(rect(-a, -rise - plate, end + b, -rise + b));
        for (std::size_t i = 1; i < bands.size(); ++i) {
            const Nm y = -rise + static_cast<Nm>(i) * pitch;
            const Nm span = bands[i].quarter_wave_nm + (shorted(k) ? y : 0);
            require(span > pitch && y + b < 0, "antenna.branch_spacing");
            if (shorted(k)) feed.copper.push_back(rect(-a, y - a, span + b, y + b));
            else out.pads.push_back({"P" + std::to_string(i), "", {pitch + a, y}, {2 * a, 2 * a},
                                     {rect(pitch, y - a, pitch + span, y + b)}});
        }
        break;
    }
    case Kind::Dipole: {
        const Nm arm = q - rise + p.tab_nm;
        feed.copper.push_back(rect(-a, -rise - a, arm, -rise + b));
        ret.copper.push_back(rect(-d - a, -rise - a, -d + b, b));
        ret.copper.push_back(rect(-d - arm, -rise - a, -d + b, -rise + b));
        break;
    }
    case Kind::Slot:
    case Kind::DifferentialLoop: {
        // Open mouth at the feed. Close only the far end. The wide banks
        // form a quarter-wave slot, the narrow version a split loop.
        const Nm bank = k == Kind::Slot ? q / 3 : b;
        const Nm depth = k == Kind::Slot ? q : 2 * q - d;
        require(depth > rise && bank >= b, "antenna.aperture");
        feed.copper.push_back(rect(-a, -depth - bank, bank, 0));
        ret.copper.push_back(rect(-d - bank, -depth - bank, -d + b, 0));
        ret.copper.push_back(rect(-d - bank, -depth - bank, bank, -depth));
        out.slot = rect(-d + b, -depth, -a, 0);
        break;
    }
    case Kind::Disc: {
        Polygon disc;
        for (int i = 0; i < 64; ++i) {
            const double angle = i * std::numbers::pi / 32;
            disc.push_back({std::llround(q * 0.5 * std::cos(angle)),
                            -rise + a + std::llround(q * 0.5 * (std::sin(angle) - 1))});
        }
        feed.copper.push_back(disc);
        break;
    }
    case Kind::Bowtie:
    case Kind::Vivaldi:
        if (k == Kind::Bowtie) ret.copper.push_back(rect(-d - a, -q - a, -d + b, 0));
        flare(feed, 1, q, w, k);
        flare(ret, -1, q, w, k);
        break;
    }
    out.pads.push_back(feed);
    out.pads.push_back(ret);
    for (const auto& pad : out.pads)
        for (const auto& poly : pad.copper)
            for (Point pt : poly) {
                out.left = std::min(out.left, pt.x - p.spacing_nm);
                out.top = std::min(out.top, pt.y - p.spacing_nm);
                out.right = std::max(out.right, pt.x + p.spacing_nm);
            }
}

// The component lands alone have paste apertures. The feed, common node,
// input and return use separate copper-only links beneath the lands.
void matching(Layout& layout, const PcbAntennaSpec& p, Nm input) {
    auto& pads = layout.pads;
    const bool tiny = p.match == Match::Pi0201 || p.match == Match::T0201;
    const bool pi = p.match == Match::Pi0201 || p.match == Match::Pi0402;
    const Nm pitch = tiny ? 700000 : 1100000;
    const Nm land = tiny ? 320000 : 600000;
    const Nm d = p.feed_short_pitch_nm, r = land / 2;
    const std::string ref = balanced(p.kind) ? "ANT_N" : "GND";
    auto smd = [&](const std::string& num, const std::string& net, Nm x, Nm y) {
        pads.push_back({num, net, {x, y}, {land, land}});
    };
    auto shunt = [&](const std::string& num, const std::string& net, Nm y) {
        smd(num, net, 0, y);
        smd("G", ref, -pitch, y);
        pads.push_back({"G", ref, {-pitch, y}, {land, land},
                        {rect(-d, y - r, -pitch, y + r)}});
    };
    const Nm first = pi ? 2 * mm : mm;
    const Nm last = pi ? first : 4 * mm;
    smd("A", "ANT", 0, first);
    smd("R", "RF", 0, last + pitch);
    if (pi) {
        shunt("A", "ANT", mm);
        shunt("R", "RF", 5 * mm);
        pads.push_back({"A", "ANT", {0, mm}, {land, land}, {rect(-r, mm, r, first)}});
    } else {
        smd("M", "MID", 0, first + pitch);
        smd("M", "MID", 0, last);
        shunt("M", "MID", 3 * mm);
        pads.push_back({"M", "MID", {0, last}, {land, land}, {rect(-r, first + pitch, r, last)}});
    }
    pads.push_back({"R", "RF", {0, 6 * mm}, {land, land}, {rect(-r, last + pitch, r, 6 * mm)}});
    if (balanced(p.kind)) return;

    const Nm l = -input / 2, right = l + input;
    pads.back().copper.push_back({{-r, 6 * mm}, {r, 6 * mm}, {right, 8 * mm},
                                  {right, 9 * mm}, {l, 9 * mm}, {l, 8 * mm}});

    // Plated holes are legal in a footprint. The first pair bonds the
    // short/return to the finite bottom counterpoise immediately at the feed.
    for (Nm y : {500000, 1500000, 3500000, 5500000})
        pads.push_back({"G", ref, {-d, y}, {600000, 600000}, {}, true});
    const Nm left = -p.ground_width_nm / 2;
    const Nm top = p.kind == Kind::Pifa ? layout.top : 0;
    if (p.kind == Kind::Pifa)
        require(layout.left >= left && layout.right <= left + p.ground_width_nm, "antenna.plate_overhang");
    pads.push_back({"G", ref, {-d, mm}, {500000, 500000},
                    {rect(left, top, left + p.ground_width_nm, p.ground_depth_nm)}, false, true});
}

Vec2 um(Point p) { return {p.x / 1000.0, p.y / 1000.0}; }

Shape shape(const Polygon& poly) {
    std::vector<Vec2> v;
    for (auto point : poly) v.push_back(um(point));
    return Shape::polygon(v);
}

// Check each physical primitive, including every link and plated contact.
// Only the two radiator pads may join different nets, and only on a DC-short
// topology. The signal and return must each be continuous without that tie.
void check(const Layout& layout, const PcbAntennaSpec& p) {
    struct Part { const Pad* pad; Shape copper; std::size_t component; };
    std::vector<Part> parts;
    bool tie = false;
    for (const auto& pad : layout.pads) {
        const auto at = um(pad.at), size = um(pad.size);
        auto add = [&](Shape copper) {
            parts.push_back({&pad, std::move(copper), parts.size()});
        };
        if (!pad.hole && pad.copper.empty())
            add(Shape::rect(at.x - size.x / 2, at.y - size.y / 2, at.x + size.x / 2, at.y + size.y / 2));
        else add(Shape::circle(at, size.x / 2));
        for (const auto& poly : pad.copper) add(shape(poly));
    }
    for (std::size_t i = 0; i < parts.size(); ++i) {
        auto& a = parts[i];
        for (std::size_t j = 0; j < i; ++j) {
            auto& b = parts[j];
            const auto& x = *a.pad;
            const auto& y = *b.pad;
            if (!x.hole && !y.hole && x.back != y.back) continue;
            const double gap = dist_shape_shape(a.copper, b.copper);
            if (&x == &y || (!x.net.empty() && x.net == y.net)) {
                if (gap <= kZeroGap && a.component != b.component) {
                    const auto old = a.component;
                    for (auto& part : parts)
                        if (part.component == old) part.component = b.component;
                }
            } else if (shorted(p.kind) && x.number == "2" && y.number == "1" && gap <= kZeroGap) {
                tie = true;
            } else require(gap + kZeroGap >= p.spacing_nm / 1000.0, "antenna.clearance");
        }
    }
    require(tie == shorted(p.kind), "antenna.short");
    for (const auto& a : parts)
        for (const auto& b : parts)
            if (a.pad == b.pad || (!a.pad->net.empty() && a.pad->net == b.pad->net))
                require(a.component == b.component, "antenna.open");
}

std::string dimension(Nm n) {
    const auto magnitude = std::abs(n);
    return std::string(n < 0 ? "-" : "") + std::to_string(magnitude / mm) + "." +
           std::to_string(mm + magnitude % mm).substr(1);
}

std::string xy(Point pt) { return dimension(pt.x) + " " + dimension(pt.y); }

std::string points(const Polygon& poly, Point origin = {}) {
    std::string s = "(pts";
    for (auto pt : poly) s += " (xy " + xy({pt.x - origin.x, pt.y - origin.y}) + ")";
    return s + ")";
}

std::string layer(int i, int count) {
    if (i == 0) return "F.Cu";
    if (i == count - 1) return "B.Cu";
    return "In" + std::to_string(i) + ".Cu";
}

std::string footprint(const Layout& layout, const PcbAntennaSpec& p, bool placed) {
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << "(footprint \"PCB_Antenna\"";
    if (!placed) s << " (version 20260206) (generator hyperroute)";
    s << " (layer \"F.Cu\")";
    if (placed) s << " (at 0 0)";
    auto property = [&](std::string_view key, std::string_view value) {
        s << "\n (property \"" << key << "\" " << quote_kicad_string(value)
          << " (at 0 0) (layer \"F.Fab\") (hide yes))";
    };
    property("Reference", placed ? "AE1" : "AE**");
    property("Value", "PCB_Antenna");
    property("kr_antenna_primitive", metadata(p));
    property("kr_verification", PcbAntenna::verification);
    s << "\n (attr board_only exclude_from_pos_files exclude_from_bom)";
    if (shorted(p.kind)) s << "\n (net_tie_pad_groups \"1,2\")";
    std::size_t index = 0;
    for (const auto& pad : layout.pads) {
        const bool land = !pad.hole && pad.copper.empty();
        s << "\n (pad \"" << pad.number << "\" " << (pad.hole ? "thru_hole circle" : land ? "smd rect" : "smd custom")
          << " (at " << xy(pad.at) << ") (size " << xy(pad.size) << ")";
        if (pad.hole) s << " (drill 0.3)";
        s << " (layers \"" << (pad.hole ? "*.Cu" : pad.back ? "B.Cu" : "F.Cu") << "\"";
        if (land) s << " \"F.Paste\" \"F.Mask\"";
        else if ((p.open_mask || !p.mask_nm) && !pad.hole && !pad.back &&
                 (pad.number == "1" || pad.number == "2" || pad.number == "R" || pad.net.empty())) s << " \"F.Mask\"";
        s << ")";
        if (placed && !pad.net.empty()) s << " (net \"" << pad.net << "\")";
        s << " (uuid \"" << deterministic_zone_uuid("kr_antenna_primitive", "AE1", ++index) << "\")";
        if (!pad.copper.empty()) {
            s << " (options (clearance outline) (anchor circle)) (primitives";
            for (const auto& poly : pad.copper)
                s << "\n  (gr_poly " << points(poly, pad.at) << " (width 0) (fill yes))";
            s << ")";
        }
        s << ")";
    }
    auto keepout = [&](const std::string& name, const Polygon& poly, bool block_pads) {
        s << "\n (zone (net \"\") (layer \"" << name << "\") (hatch edge 0.5)"
          << " (connect_pads (clearance 0)) (min_thickness 0.1)"
          << " (keepout (tracks not_allowed) (vias not_allowed) (pads " << (block_pads ? "not_allowed" : "allowed")
          << ") (copperpour not_allowed) (footprints not_allowed)) (polygon " << points(poly) << "))";
    };
    const auto region = rect(layout.left, layout.top, layout.right, 0);
    for (int i = 0; i < p.layers; ++i) {
        if (p.kind == Kind::Pifa && i == p.layers - 1) continue;
        keepout(layer(i, p.layers), region, i != 0);
    }
    if (!layout.slot.empty()) keepout("F.Cu", layout.slot, true);
    return s.str() + "\n)\n";
}

std::string coupon(const Layout& layout, const PcbAntennaSpec& p, Point lo, Point hi) {
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << std::setprecision(17) << "(kicad_pcb (version 20260206) (generator hyperroute)"
      << "\n (general (thickness " << dimension(p.board_nm) << ")) (layers";
    for (int i = 0; i < p.layers; ++i)
        s << " (" << (i == 0 ? 0 : i == p.layers - 1 ? 2 : 2 * i + 2)
          << " \"" << layer(i, p.layers) << "\" signal)";
    s << " (1 \"F.Mask\" user) (13 \"F.Paste\" user) (35 \"F.Fab\" user) (25 \"Edge.Cuts\" user))\n (setup (stackup";
    if (p.mask_nm)
        s << " (layer \"F.Mask\" (type \"Top Solder Mask\") (thickness " << dimension(p.mask_nm)
          << ") (epsilon_r " << p.mask_dk << "))";
    const Nm substrate = p.board_nm - p.layers * p.copper_nm;
    for (int i = 0; i < p.layers; ++i) {
        if (i) {
            const Nm h = substrate * i / (p.layers - 1) - substrate * (i - 1) / (p.layers - 1);
            s << "\n  (layer \"dielectric " << i << "\" (type \"core\") (material \"Laminate\") (thickness "
              << dimension(h) << ") (epsilon_r " << p.dk << ") (loss_tangent " << p.loss_tangent << "))";
        }
        s << "\n  (layer \"" << layer(i, p.layers) << "\" (type \"copper\") (thickness "
          << dimension(p.copper_nm) << "))";
    }
    s << "))\n";
    s << "\n (gr_rect (start " << xy(lo) << ") (end " << xy(hi)
      << ") (stroke (width 0.05) (type default)) (fill no) (layer \"Edge.Cuts\"))\n"
      << footprint(layout, p, true) << ")\n";
    return s.str();
}

// KiCad sorts pads, layers and rule areas, assigns UUIDs and omits
// trailing decimal zeroes. Preserve polygon winding and every grid digit.
std::string feature(const KiCadSExpr& node) {
    const auto& key = node.head();
    std::vector<std::string> fields;
    for (std::size_t i = 1; i < node.size(); ++i) {
        const auto& child = node.items[i];
        if (child.is_list) {
            const auto& name = child.head();
            if (name == "uuid") continue;
            if (key == "pad" && name == "remove_unused_layers" && child.atom_at(1) == "no") continue;
            if (key == "zone" && (name == "fill" || name == "placement" ||
                                (name == "net" && child.atom_at(1).empty()))) continue;
            fields.push_back(feature(child));
        } else {
            auto value = child.atom;
            if ((key == "xy" || key == "at" || key == "size" || key == "drill") &&
                value.find('.') != std::string::npos) {
                while (value.back() == '0') value.pop_back();
                if (value.back() == '.') value.pop_back();
            }
            fields.push_back(quote_kicad_string(value));
        }
    }
    if (key == "layers" || key == "zone") std::sort(fields.begin(), fields.end());
    std::string result = "(" + key;
    for (const auto& field : fields) result += " " + field;
    return result + ")";
}

std::vector<std::string> features(const KiCadSExpr& root) {
    std::vector<std::string> fields;
    for (const auto& item : root.items) {
        const auto& k = item.head();
        if (k == "property") {
            if (item.atom_at(1) == "kr_verification" || item.atom_at(1) == "Reference")
                fields.push_back(item.atom_at(1) + "=" + item.atom_at(2));
        } else if (k == "pad" || k == "zone" || k == "net_tie_pad_groups" || k == "layer" ||
                   k == "at" || k.starts_with("fp_") || k == "filled_polygon") {
            fields.push_back(feature(item));
        }
    }
    std::sort(fields.begin(), fields.end());
    return fields;
}

}  // namespace

PcbAntenna PcbAntennaSynthesizer::synthesize(const PcbAntennaSpec& p) {
    validate(p);
    PcbAntenna out;
    out.effective_dk = effective_dk(p, p.trace_nm);
    if (!balanced(p.kind)) out.input_width_nm = input_width(p);
    for (auto b : p.bands) {
        const double f = wideband(p.kind) ? static_cast<double>(b.low_hz) : (b.low_hz + b.high_hz) * 0.5;
        out.screens.push_back({std::llround(light_nm_s / (4 * f * std::sqrt(out.effective_dk))), 0, 0, 0, false});
    }
    Layout layout;
    radiator(layout, p, out.screens);
    matching(layout, p, out.input_width_nm);
    check(layout, p);
    const Nm left = -p.ground_width_nm / 2;
    const Point lo{std::min(left, layout.left) - mm, layout.top - mm};
    const Point hi{std::max(left + p.ground_width_nm, layout.right) + mm, p.ground_depth_nm + mm};
    const Nm width = p.box_width_nm ? p.box_width_nm : hi.x - lo.x;
    const Nm depth = p.box_depth_nm ? p.box_depth_nm : hi.y - lo.y;
    if (width < hi.x - lo.x || depth < hi.y - lo.y) out.warnings.emplace_back("antenna.exceeds_requested_box");
    // Enclose all radiating currents in a free-space sphere. Compare the
    // requested fractional bandwidth to the single-mode 1/Q scale only.
    const auto square = [](double v) { return v * v; };
    const double diameter = std::sqrt(square(static_cast<double>(width)) +
                                      square(static_cast<double>(depth)) +
                                      square(static_cast<double>(p.board_nm)));
    for (std::size_t i = 0; i < p.bands.size(); ++i) {
        const auto b = p.bands[i];
        auto& screen = out.screens[i];
        const double centre = (b.low_hz + b.high_hz) * 0.5;
        screen.ka = std::numbers::pi * diameter * centre / light_nm_s;
        const double inv = 1 / screen.ka;
        screen.chu_q_min = inv * inv * inv + inv;
        screen.fractional_bandwidth = (b.high_hz - b.low_hz) / centre;
        screen.bandwidth_warning = screen.ka < 1 && screen.fractional_bandwidth * screen.chu_q_min > 1;
        if (screen.bandwidth_warning)
            out.warnings.push_back("Chu-Harrington single-mode bandwidth warning at " + std::to_string(b.low_hz) + " Hz");
    }
    out.kicad_mod = footprint(layout, p, false);
    out.coupon = coupon(layout, p, lo, hi);
    out.cutout.box_um = Box{um(lo).x, um(lo).y, um(hi).x, um(hi).y};
    out.cutout.boundary_padding_um = std::ceil(light_nm_s / (4000 * static_cast<double>(p.bands[0].low_hz)));
    out.cutout.plating_um = 20;
    out.cutout.ports.push_back({"feed", {{"AE1", "1"}, "F.Cu", "ANT", Vec2{0, 0}},
        {{"AE1", "2"}, "F.Cu", balanced(p.kind) ? "ANT_N" : "GND", um({-p.feed_short_pitch_nm, 0})}});
    return out;
}

PcbAntennaSpec PcbAntennaSynthesizer::parameters(std::string_view mod) {
    const auto root = parse_kicad_sexpr(mod);
    std::string encoded;
    require(root.head() == "footprint", "antenna.footprint");
    for (const auto* prop : root.find_all("property")) {
        if (prop->atom_at(1) != "kr_antenna_primitive") continue;
        require(encoded.empty(), "antenna.duplicate");
        encoded = prop->atom_at(2);
    }
    std::istringstream s(encoded);
    s.imbue(std::locale::classic());
    PcbAntennaSpec p;
    std::string version;
    int kind = 0, match = 0, count = 0;
    s >> version >> kind >> match >> p.layers >> p.board_nm >> p.copper_nm >> p.dk >> p.loss_tangent
      >> p.mask_nm >> p.mask_dk >> p.open_mask >> p.trace_nm >> p.spacing_nm >> p.feed_short_pitch_nm
      >> p.ground_width_nm >> p.ground_depth_nm >> p.tab_nm >> p.box_width_nm >> p.box_depth_nm >> count;
    require(s && version == "v1" && count >= 1 && count <= 3, "antenna.metadata");
    p.kind = static_cast<Kind>(kind);
    p.match = static_cast<Match>(match);
    p.bands.resize(static_cast<std::size_t>(count));
    for (auto& b : p.bands) s >> b.low_hz >> b.high_hz;
    require(!s.fail() && (s >> std::ws).eof(), "antenna.metadata");
    validate(p);
    return p;
}

void PcbAntennaSynthesizer::verify(std::string_view mod) {
    const auto root = parse_kicad_sexpr(mod);
    const bool placed = root.head() == "kicad_pcb";
    if (placed) {
        require(root.find_all("footprint").size() == 1, "antenna.coupon");
        for (const auto& item : root.items) {
            const auto& key = item.head();
            require(key != "zone" && key != "segment" && key != "arc" && key != "via" &&
                    (!key.starts_with("gr_") || (item.find("layer") && item.find("layer")->atom_at(1) == "Edge.Cuts")),
                    "antenna.foreign_copper");
        }
    }
    const auto& fp = placed ? *root.find("footprint") : root;
    const auto expected = synthesize(parameters(mod.substr(fp.byte_start, fp.byte_end - fp.byte_start)));
    const auto original = parse_kicad_sexpr(placed ? expected.coupon : expected.kicad_mod);
    require(features(fp) == features(placed ? *original.find("footprint") : original), "antenna.footprint_changed");
}

}  // namespace kr
