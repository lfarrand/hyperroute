// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/nfc_coil_synth.hpp"

#include <algorithm>
#include <cmath>
#include <complex>
#include <iomanip>
#include <locale>
#include <numbers>
#include <sstream>
#include <stdexcept>

namespace kr {
namespace {
using Nm = std::int64_t;
using Z = std::complex<double>;
constexpr double pi = std::numbers::pi, mu0 = 4e-7 * pi, eps0 = 8.8541878128e-12;
constexpr double f0 = NfcCoilSynthesizer::frequency_hz, w0 = 2 * pi * f0;
constexpr Nm via = 700000, drill = 300000;

void require(bool ok, const char* reason) {
    if (!ok) throw std::invalid_argument(reason);
}

bool between(Nm x, Nm low, Nm high) {
    return x >= low && x <= high;
}

bool between(double x, double low, double high) {
    return x >= low && x <= high;
}

// Fixed quadrant samples avoid platform-dependent trigonometric rounding at half a nm.
Nm arc(Nm radius, int i) {
    constexpr Nm sine[]{0, 98017140, 195090322, 290284677, 382683432, 471396737,
                        555570233, 634393284, 707106781, 773010453, 831469612,
                        881921264, 923879533, 956940336, 980785280, 995184727, 1000000000};
    return (radius * sine[i] + 500000000) / 1000000000;
}

Nm layout(const NfcWinding& g, NfcCoilResult& out) {
    const bool circle = g.shape == NfcShape::Circle;
    const bool rounded = g.shape == NfcShape::RoundedRectangle;
    require((circle || rounded || g.shape == NfcShape::Rectangle) &&
            between(g.width_nm, 5000000, 200000000) && between(g.height_nm, 5000000, 200000000) &&
            (!circle || g.width_nm == g.height_nm) && between(g.trace_nm, 150000, 3000000) &&
            between(g.gap_nm, 150000, 3000000) && between(g.thickness_nm, 9000, 105000) &&
            between(g.layer_spacing_nm, 150000, 4000000) && between(g.substrate_er, 1, 12) &&
            g.turns >= 2 && g.turns <= 20, "Invalid NFC winding dimensions");
    // Reserve normal clearance on the sloped transition between adjacent turns.
    const Nm pitch = (g.trace_nm + g.gap_nm) * 104 / 100 + 2;
    const Nm hx = (g.width_nm - g.trace_nm) / 2, hy = (g.height_nm - g.trace_nm) / 2;
    const Nm inset = (g.turns - 1) * pitch;
    require(std::min(hx, hy) >= inset + (circle ? 10 : 5) * pitch, "No room for spiral and via");
    require(!rounded || (g.corner_nm >= inset + pitch && g.corner_nm < std::min(hx - 3*pitch, hy)),
            "Invalid corner radius");
    auto& path = out.front;
    for (int n = 0; n < g.turns; ++n) {
        const Nm x = hx - n*pitch, y = hy - n*pitch;
        const Nm r = circle ? x : rounded ? g.corner_nm - n*pitch : 0;
        const Nm opening = circle ? arc(r, 2) : 3*pitch;
        if (!n) path.push_back({opening, -hy - 2*pitch});
        if (!circle) path.push_back({opening, -y});
        for (int q = 0; q < 4; ++q) {
            const Nm cx = q < 2 ? x-r : r-x, cy = q == 0 || q == 3 ? r-y : y-r;
            if (!r) {
                path.push_back({cx, cy});
                continue;
            }
            for (int i = circle && q == 0 ? 2 : 0; i <= (circle && q == 3 ? 14 : 16); ++i) {
                const Nm a = arc(r, i), b = arc(r, 16-i);
                const NfcPoint pt{cx + (q == 0 ? a : q == 1 ? b : q == 2 ? -a : -b),
                                  cy + (q == 0 ? -b : q == 1 ? a : q == 2 ? b : -a)};
                if (pt != path.back()) path.push_back(pt);
            }
        }
        if (!circle) path.push_back({-opening, -y});
    }
    path.push_back({0, -hy + inset + 2*pitch});
    // Reflection followed by reversal keeps both layers series-aiding.
    if (g.stacked) {
        for (auto p : path) out.back.push_back({-p.x_nm, p.y_nm});
    } else {
        out.back = {{-path.front().x_nm, path.front().y_nm}, path.back()};
    }
    return pitch;
}

struct Segment {
    double x, y, ux, uy, length;
    bool back;
};

// Integrate the signed Neumann kernel along the longer segment analytically.
// Parallel pairs have a closed second integral. For skew pairs integrate the
// remaining smooth asinh difference with eight-point Gauss-Legendre quadrature.
double mutual(Segment a, Segment b, double gmd, double height) {
    if (a.length < b.length) std::swap(a, b);
    const double dot = a.ux*b.ux + a.uy*b.uy;
    if (dot == 0) return 0;
    const double dx = b.x-a.x, dy = b.y-a.y;
    const double along = dx*a.ux + dy*a.uy, across = dy*a.ux - dx*a.uy;
    const double cross = a.ux*b.uy - a.uy*b.ux;
    const double d2 = gmd*gmd + (a.back == b.back ? 0 : height*height);
    if (std::abs(cross) < 1e-12) {
        const double d = std::sqrt(d2 + across*across);
        auto integral = [d](double s) { return s*std::asinh(s/d) - std::hypot(s, d); };
        const double end = along + dot*b.length;
        return integral(end) - integral(along) - integral(end-a.length) + integral(along-a.length);
    }
    constexpr double x[]{0.18343464249565, 0.52553240991633, 0.79666647741363, 0.96028985649754};
    constexpr double weight[]{0.36268378337836, 0.31370664587789, 0.22238103445337, 0.10122853629038};
    double sum = 0;
    for (int i = 0; i < 4; ++i) {
        for (int sign : {-1, 1}) {
            const double s = b.length*(1 + sign*x[i])/2;
            const double t = along + dot*s, p = across + cross*s;
            const double d = std::sqrt(d2 + p*p);
            sum += weight[i]*(std::asinh((a.length-t)/d) + std::asinh(t/d));
        }
    }
    return dot*b.length*sum/2;
}

void winding(const NfcWinding& g, NfcCoilResult& out) {
    const double pitch = layout(g, out)*1e-9;
    const double width = g.trace_nm*1e-9, thick = g.thickness_nm*1e-9;
    const double h = g.layer_spacing_nm*1e-9, gmd = 0.2235*(width+thick);
    std::vector<Segment> segments;
    double length = 0;
    auto append = [&](NfcPoint a, NfcPoint b, bool back) {
        const double x = (b.x_nm-a.x_nm)*1e-9, y = (b.y_nm-a.y_nm)*1e-9;
        const double l = std::hypot(x, y);
        segments.push_back({a.x_nm*1e-9, a.y_nm*1e-9, x/l, y/l, l, back});
        length += l;
    };
    for (std::size_t i = 1; i < out.front.size(); ++i) append(out.front[i-1], out.front[i], false);
    const double front_length = length;
    for (std::size_t i = out.back.size()-1; i; --i) append(out.back[i], out.back[i-1], true);
    require((length+h)*f0*std::sqrt((g.substrate_er+1)/2) <= 299792458.0/10,
            "Distributed winding exceeds a tenth of the effective wavelength");
    double same = 0, opposite = 0;
    for (std::size_t i = 0; i < segments.size(); ++i) {
        const auto& a = segments[i];
        same += mutual(a, a, gmd, h);
        for (std::size_t j = 0; j < i; ++j) {
            const auto& b = segments[j];
            (a.back == b.back ? same : opposite) += 2*mutual(a, b, gmd, h);
        }
    }
    // The vertical barrel is perpendicular to every in-plane element.
    const Segment barrel{0, 0, 1, 0, h, false};
    out.greenhouse_h = 1e-7*(same + opposite + mutual(barrel, barrel, drill*0.5e-9, h));
    const double band = width + (g.turns-1)*pitch;
    const double mean = (g.width_nm + g.height_nm)*0.5e-9 - band;
    const double fill = band/mean, scale = mu0*g.turns*g.turns*mean;
    const double square = 2.34*scale/(1 + 2.75*fill);
    const double round = 2.23*scale/(1 + 3.45*fill);
    if (g.shape == NfcShape::Circle && !g.stacked) {
        const double radius = mean/2;
        out.circular_h = 31.33*mu0*g.turns*g.turns*radius*radius/(8*radius + 11*band);
    }
    const double blend = g.shape == NfcShape::Circle ? 1 : g.shape == NfcShape::Rectangle ? 0 :
                         (2*g.corner_nm*1e-9 - band + width)/mean;
    const double single = square + blend*(round-square);
    out.wheeler_h = g.stacked ? 2*single + opposite*1e-7 : single;
    out.discrepancy_pct = 100*std::abs(out.wheeler_h/out.greenhouse_h - 1);

    constexpr double rho = 1.724e-8;
    const double skin = std::sqrt(2*rho/(w0*mu0));
    const double barrel_r = rho*h/(pi*drill*1e-9*25e-6);
    out.r_dc_ohm = rho*length/(width*thick) + barrel_r;
    const double effective = 2*skin*(-std::expm1(-thick/(2*skin)));
    const double proximity = 1 + (1-1.0/g.turns)*std::pow(width/pitch, 2)*thick/(thick+skin);
    const double ac = rho*length/(width*effective)*proximity + barrel_r;
    // Electrostatic energy with linear winding voltage. Adjacent turns see
    // 1/N of the total voltage; facing windings average a squared fraction of 1/3.
    const int turns = g.turns*(g.stacked ? 2 : 1);
    const double gap = pitch-width, er = (g.substrate_er+1)/2;
    const double edge = eps0*er*(thick/gap + 2/pi*std::log1p(2*width/gap));
    out.interturn_f = edge*front_length*(g.turns-1)/g.turns/(turns*g.turns);
    const double overlap = g.stacked ? front_length*width : g.turns*width*width;
    out.substrate_f = eps0*g.substrate_er*overlap/(3*h);
    out.bare = {out.greenhouse_h, ac, out.interturn_f + out.substrate_f};
}

std::string footprint(const NfcWinding& g, const NfcCoilResult& out) {
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << std::fixed << std::setprecision(6)
      << "(footprint \"NFC_Loop\" (version 20260206) (generator \"hyperroute\") (layer \"F.Cu\")\n"
         " (property \"Reference\" \"LREF\" (at 0 0) (layer \"F.SilkS\") (hide yes))\n"
         " (net_tie_pad_groups \"1,2\")\n";
    auto pad = [&](const auto& path, const char* layer) {
        const auto origin = path.front();
        const double w = g.trace_nm*1e-6;
        s << " (pad \"1\" smd custom (at " << origin.x_nm*1e-6 << ' '
          << origin.y_nm*1e-6 << ") (size " << w << ' ' << w << ") (layers \"" << layer
          << ".Cu\") (options (clearance outline) (anchor circle)) (primitives\n";
        auto point = [&](NfcPoint p) {
            s << (p.x_nm-origin.x_nm)*1e-6 << ' ' << (p.y_nm-origin.y_nm)*1e-6;
        };
        for (std::size_t i = 1; i < path.size(); ++i) {
            s << "  (gr_line (start ";
            point(path[i-1]);
            s << ") (end ";
            point(path[i]);
            s << ") (width " << w << "))\n";
        }
        s << " ))\n (fp_circle (center " << origin.x_nm*1e-6 << ' ' << origin.y_nm*1e-6
          << ") (end " << (origin.x_nm+g.trace_nm/2)*1e-6 << ' ' << origin.y_nm*1e-6
          << ") (stroke (width 0) (type solid)) (fill yes) (layer \"" << layer << ".Mask\"))\n";
    };
    pad(out.front, "F");
    pad(out.back, "B");
    // Tie at the return feed, away from the plated drill's hole-clearance rule.
    s << " (pad \"2\" smd circle (at " << out.back.front().x_nm*1e-6 << ' ' << out.back.front().y_nm*1e-6
      << ") (size " << g.trace_nm*1e-6 << ' ' << g.trace_nm*1e-6 << ") (layers \"B.Cu\"))\n";
    s << " (pad \"1\" thru_hole circle (at 0 " << out.front.back().y_nm*1e-6 << ") (size "
      << via*1e-6 << ' ' << via*1e-6 << ") (drill " << drill*1e-6 << ") (layers \"*.Cu\"))\n";
    // Leave room to route into the feed openings even at the minimum pitch.
    const double x = g.width_nm*0.5e-6 + 1;
    const double y = g.height_nm*0.5e-6 + std::min(1.0, g.gap_nm*1e-6);
    s << " (zone (net 0) (net_name \"\") (layers \"*.Cu\") (hatch edge 0.5) (min_thickness 0.1)"
         " (keepout (tracks not_allowed) (vias not_allowed) (pads allowed) (copperpour not_allowed)"
         " (footprints allowed)) (polygon (pts";
    for (int i : {0, 1, 2, 3}) s << " (xy " << (i == 0 || i == 3 ? -x : x) << ' ' << (i < 2 ? -y : y) << ')';
    s << ")))\n)\n";
    return s.str();
}

double srf(const NfcCoil& c) {
    require(between(c.l_h, 1e-9, 1e-3) && between(c.r_ac_ohm, 1e-5, 1e4) &&
            between(c.cp_f, 1e-16, 1e-6), "Invalid coil data");
    const double resonance = 1/(c.l_h*c.cp_f) - std::pow(c.r_ac_ohm/c.l_h, 2);
    require(resonance >= 9*w0*w0, "SRF below three times the carrier");
    return std::sqrt(resonance)/(2*pi);
}

void install(const NfcEnvironment& e, NfcCoilResult& out) {
    auto& c = out.installed;
    c = out.bare;
    double shielding = 1;
    require(between(e.keepout_mm, 0.1, 1000), "Invalid metal keepout");
    if (e.ferrite) {
        const auto& sheet = *e.ferrite;
        require(between(e.min_sheet_mm, 0.01, 10) && between(e.min_mu, 1, 1000) &&
                between(e.max_mu, e.min_mu, 1000) && between(e.max_mu_loss, 0.001, 100) &&
                between(sheet.mu_real, e.min_mu, e.max_mu) && sheet.mu_loss >= 0 &&
                sheet.mu_loss < e.max_mu_loss && between(sheet.thickness_mm, e.min_sheet_mm, 10) &&
                between(sheet.participation, 1e-8, 1), "Ferrite thickness, permeability or loss outside limits");
        shielding += (sheet.mu_real-1)*sheet.thickness_mm/e.keepout_mm;
        c.r_ac_ohm += w0*c.l_h*sheet.participation*sheet.mu_loss;
        c.l_h *= 1 + sheet.participation*(sheet.mu_real-1);
    }
    if (e.metal_distance_mm) {
        const double distance = *e.metal_distance_mm;
        require(between(distance, 0, 1e5) && between(e.metal_contact_k, 0.001, 0.999) &&
                between(e.metal_q, 0.01, 1000), "Invalid metal coupling");
        require(distance >= e.keepout_mm || e.ferrite, "Metal inside keepout requires characterized ferrite");
        // Reflect a shorted lossy turn. Distance is scaled by the declared keepout.
        const double k = e.metal_contact_k/shielding/std::pow(1+std::pow(distance/e.keepout_mm, 2), 1.5);
        const double drop = c.l_h*k*k/(1+1/(e.metal_q*e.metal_q));
        c.l_h -= drop;
        c.r_ac_ohm += w0*drop/e.metal_q;
    }
    out.srf_hz = srf(c);
}

struct Profile {
    const char* name;
    double q, offset;
};

Profile profile(NfcMode mode) {
    switch (mode) {
    case NfcMode::Iso14443A: return {"ISO14443A", 18, f0/16};
    case NfcMode::Iso14443B: return {"ISO14443B", 16, f0/16};
    case NfcMode::Iso15693: return {"ISO15693", 30, f0/32};
    case NfcMode::NfcF: return {"NFC-F", 15, f0/32};
    }
    throw std::invalid_argument("Unknown NFC mode");
}

struct Response {
    double current, load_v, reflected, receiver_v, cap_v, cap_a;
};

// Differential odd-mode equivalent. The two shunt EMC capacitors are in
// series through AC ground. Rq sits between the match and the physical coil.
Response response(const NfcCoilSpec& s, const NfcCoil& c, const NfcTank& t,
                  double hz, double mutual_h = 0, double load = 0) {
    const Z jw{0, 2*pi*hz};
    const auto& peer = s.peer;
    const double tuning = 1/(w0*w0*peer.l_h) - peer.cp_f;
    const Z termination = load + 1.0/(jw*tuning);
    const Z z2 = 1.0/(1.0/termination + jw*peer.cp_f);
    const Z secondary = peer.r_ac_ohm + jw*peer.l_h + z2;
    const Z ratio = -jw*mutual_h/secondary;
    const Z reflected = jw*mutual_h*ratio;
    const Z wire = c.r_ac_ohm + jw*c.l_h + reflected;
    const Z coil = 1.0/(1.0/wire + jw*c.cp_f);
    const Z damped = coil + t.legs*t.r_q_ohm;
    const double rx = s.rx_top_ohm + s.rx_bottom_ohm;
    const Z parallel = 1.0/(1.0/damped + 1/rx + jw*t.c_p_match_f);
    const Z branch = parallel + double(t.legs)/(jw*t.c_s_f);
    const Z filter = 1.0/(1.0/branch + jw*(t.c_emc_f/t.legs));
    const Z vf = s.drive_rms_v*filter/(s.driver_ohm + jw*(t.legs*t.l_emc_h) + filter);
    const Z is = vf/branch, vp = is*parallel, current = vp/damped*coil/wire;
    return {std::abs(current), std::abs(current*ratio*z2/termination)*load, reflected.real(),
            std::abs(vp)*s.rx_bottom_ohm/rx,
            std::max({std::abs(vf)/t.legs, std::abs(vf-vp)/t.legs, std::abs(vp)}),
            std::max({std::abs(jw*t.c_emc_f*vf)/t.legs, std::abs(is), std::abs(jw*t.c_p_match_f*vp)})};
}

struct Band {
    double peak, width;
};

// Resolve a contiguous half-power lobe, including split peaks on coupled coils.
template<class Amplitude>
Band bandwidth(Amplitude amplitude) {
    constexpr double step = f0/400;
    double peak = f0;
    double best = amplitude(peak);
    for (int i = -120; i <= 120; ++i) {
        const double hz = f0 + i*step;
        const double value = amplitude(hz);
        if (value > best) {
            peak = hz;
            best = value;
        }
    }
    double left = peak-step, right = peak+step;
    for (int i = 0; i < 32; ++i) {
        const double a = (2*left+right)/3, b = (left+2*right)/3;
        if (amplitude(a) < amplitude(b)) left = a;
        else right = b;
    }
    peak = (left+right)/2;
    const double threshold = amplitude(peak)/std::sqrt(2.0);
    auto crossing = [&](double delta) {
        double a = peak, b = peak+delta;
        while (between(b, f0*0.6, f0*1.4) && amplitude(b) > threshold) {
            a = b;
            b += delta;
        }
        require(between(b, f0*0.6, f0*1.4), "Unresolved loaded bandwidth");
        for (int i = 0; i < 32; ++i) {
            const double mid = (a+b)/2;
            if (amplitude(mid) > threshold) a = mid;
            else b = mid;
        }
        return (a+b)/2;
    };
    return {peak, crossing(step)-crossing(-step)};
}

void tune(const NfcCoilSpec& s, NfcCoilResult& out) {
    auto& t = out.tank;
    const auto p = profile(s.mode);
    const auto& c = out.installed;
    t.legs = s.drive == NfcDrive::Differential ? 2 : 1;
    t.target_q = s.target_q == 0 ? p.q : s.target_q;
    const double offset = s.sideband_hz == 0 ? p.offset : s.sideband_hz;
    require((t.legs == 2 || s.drive == NfcDrive::SingleEnded) && between(s.target_ohm, 1, 1000) &&
            between(s.driver_ohm, 0.01, 1000) && between(s.drive_rms_v, 0.001, 100) &&
            between(s.rx_top_ohm, 1, 1e9) && between(s.rx_bottom_ohm, 1, 1e9) &&
            between(s.capacitor_limit_rms_v, 0.001, 1e5) && between(s.capacitor_limit_rms_a, 1e-6, 1e4),
            "Invalid driver, divider or capacitor ratings");
    require(between(offset, 1e4, f0/4) && between(s.max_sideband_loss_db, 0.1, 30) &&
            between(t.target_q, 5, 60) &&
            10*std::log10(1+std::pow(2*t.target_q*offset/f0, 2)) <= s.max_sideband_loss_db,
            "Excessive Q for modulation sidebands");
    require(between(s.l_emc_h, 1e-9, 1e-5) && s.pole_hz > f0+offset && s.pole_hz <= 100e6,
            "EMC pole must clear upper sideband");
    t.ideal_total_f = 1/(w0*w0*c.l_h);
    t.l_emc_h = s.l_emc_h;
    t.c_emc_f = 1/(std::pow(2*pi*s.pole_hz, 2)*s.l_emc_h);

    // Invert the EMC section at the carrier. A series capacitor cannot
    // change resistance, fixing the shunt susceptance up to its sign.
    const Z jw{0, w0};
    const Z branch = 1.0/(1.0/(s.target_ohm-jw*(t.legs*t.l_emc_h)) - jw*(t.c_emc_f/t.legs));
    const Z coil = 1.0/(1.0/(c.r_ac_ohm+jw*c.l_h) + jw*c.cp_f);
    auto trial = [&](double r) {
        const Z y = 1.0/(coil+r) + 1/(s.rx_top_ohm+s.rx_bottom_ohm);
        const double g = y.real(), square = g/branch.real()-g*g;
        if (square <= 0) return false;
        const double b = -std::sqrt(square);
        const double x = (1.0/Z(g, b)).imag() - branch.imag();
        if (b <= y.imag() || x <= 0) return false;
        t.c_p_match_f = (b-y.imag())/w0;
        t.c_s_f = t.legs/(w0*x);
        t.r_q_ohm = r/t.legs;
        const Band band = bandwidth([&](double hz) { return response(s, c, t, hz).current; });
        t.peak_hz = band.peak;
        t.bandwidth_hz = band.width;
        t.loaded_q = band.peak/band.width;
        return true;
    };
    require(trial(0) && t.loaded_q >= t.target_q, "Cannot reach loaded Q with passive damping");
    double lo = 0, hi = 2*w0*c.l_h/t.target_q;
    for (int i = 0; i < 42; ++i) {
        const double r = (lo+hi)/2;
        if (trial(r) && t.loaded_q > t.target_q) lo = r;
        else hi = r;
    }
    require(trial(lo) && std::abs(t.loaded_q-t.target_q) < 0.001, "No positive capacitive match at target Q");
    const auto carrier = response(s, c, t, f0);
    const auto peak = response(s, c, t, t.peak_hz);
    const auto low = response(s, c, t, f0-offset), high = response(s, c, t, f0+offset);
    require(carrier.current*std::sqrt(2.0) >= peak.current, "Carrier outside loaded passband");
    t.sideband_loss_db = 20*std::log10(carrier.current/std::min(low.current, high.current));
    require(t.sideband_loss_db <= s.max_sideband_loss_db, "Loaded tank suppresses modulation sidebands");
    t.receiver_rms_v = carrier.receiver_v;
    t.max_cap_rms_v = std::max({carrier.cap_v, peak.cap_v, low.cap_v, high.cap_v});
    t.max_cap_rms_a = std::max({carrier.cap_a, peak.cap_a, low.cap_a, high.cap_a});
    require(t.max_cap_rms_v <= s.capacitor_limit_rms_v && t.max_cap_rms_a <= s.capacitor_limit_rms_a,
            "Capacitor voltage or current rating exceeded");
}

void sweep(const NfcCoilSpec& s, NfcCoilResult& out) {
    const auto& c = out.installed;
    const auto& t = out.tank;
    for (const auto& a : s.sweep) {
        require(between(a.k, -0.5, 0.5) && between(a.separation_mm, 0, 1e5) &&
                between(a.tilt_deg, -180, 180) && between(a.load_ohm, 0.01, 1e6),
                "Invalid coupling sample");
        const double k = a.k*std::cos(a.tilt_deg*pi/180)/
                         std::pow(1+std::pow(a.separation_mm/s.peer_radius_mm, 2), 1.5);
        const double m = k*std::sqrt(c.l_h*s.peer.l_h);
        const auto carrier = response(s, c, t, f0, m, a.load_ohm);
        const Band band = bandwidth([&](double hz) {
            auto r = response(s, c, t, hz, m, a.load_ohm);
            return m == 0 ? r.current : r.load_v;
        });
        out.coupling.push_back({k, m, carrier.reflected, carrier.load_v, band.peak, band.width,
                                band.peak/band.width});
    }
}

std::string deck(const NfcCoilSpec& s, const NfcCoilResult& out) {
    const auto& t = out.tank;
    const auto& c = out.installed;
    std::ostringstream d;
    d.imbue(std::locale::classic());
    d << std::setprecision(15) << "Vin source 0 ac " << s.drive_rms_v
      << "\nRdriver source port " << s.driver_ohm << "\nLemc port filter " << t.legs*t.l_emc_h
      << "\nCemc filter 0 " << t.c_emc_f/t.legs << "\nCs filter tank " << t.c_s_f/t.legs
      << "\nCmatch tank 0 " << t.c_p_match_f << "\nRtop tank rx " << s.rx_top_ohm
      << "\nRbottom rx 0 " << s.rx_bottom_ohm;
    if (t.r_q_ohm > 0) d << "\nRq tank coil " << t.legs*t.r_q_ohm;
    const char* node = t.r_q_ohm > 0 ? "coil" : "tank";
    d << "\nCpar " << node << " 0 " << c.cp_f << "\nLcoil " << node << " sense " << c.l_h
      << "\nRcoil sense 0 " << c.r_ac_ohm
      << "\n.probe sense port filter tank rx\n.ac lin 2001 11560000 15560000\n.end\n";
    return d.str();
}

std::string report(const NfcCoilSpec& s, const NfcCoilResult& out) {
    const auto& t = out.tank;
    std::ostringstream j;
    j.imbue(std::locale::classic());
    j << std::setprecision(12) << std::boolalpha
      << "{\"schema\":\"kr.nfc_coil.v1\",\"frequency_hz\":" << f0
      << ",\"mode\":\"" << profile(s.mode).name << "\",\"target_ohm\":" << s.target_ohm
      << ",\"driver_ohm\":" << s.driver_ohm << ",\"drive_rms_v\":" << s.drive_rms_v
      << ",\"external\":" << s.external.has_value();
    if (!s.external) {
        j << ",\"wheeler_h\":" << out.wheeler_h << ",\"greenhouse_h\":" << out.greenhouse_h
          << ",\"discrepancy_pct\":" << out.discrepancy_pct << ",\"r_dc_ohm\":" << out.r_dc_ohm
          << ",\"interturn_f\":" << out.interturn_f << ",\"substrate_f\":" << out.substrate_f;
    }
    if (out.circular_h) j << ",\"circular_h\":" << *out.circular_h;
    if (s.peec) {
        j << ",\"peec_l_h\":" << s.peec->l_h << ",\"peec_r_ac_ohm\":" << s.peec->r_ac_ohm
          << ",\"peec_delta_pct\":" << 100*(out.greenhouse_h/s.peec->l_h-1);
    }
    j << ",\"peer\":{\"l_h\":" << s.peer.l_h << ",\"r_ac_ohm\":" << s.peer.r_ac_ohm
      << ",\"cp_f\":" << s.peer.cp_f << ",\"radius_mm\":" << s.peer_radius_mm << '}'
      << ",\"sideband_hz\":" << (s.sideband_hz == 0 ? profile(s.mode).offset : s.sideband_hz)
      << ",\"metal_keepout_mm\":" << s.environment.keepout_mm;
    if (s.environment.ferrite) {
        const auto& sheet = *s.environment.ferrite;
        j << ",\"sheet\":{\"mu_real\":" << sheet.mu_real << ",\"mu_loss\":" << sheet.mu_loss
          << ",\"thickness_mm\":" << sheet.thickness_mm << ",\"participation\":" << sheet.participation << '}';
    }
    if (s.environment.metal_distance_mm) j << ",\"metal_distance_mm\":" << *s.environment.metal_distance_mm;
    j << ",\"ferrite\":" << s.environment.ferrite.has_value()
      << ",\"bare_l_h\":" << out.bare.l_h << ",\"bare_r_ac_ohm\":" << out.bare.r_ac_ohm
      << ",\"l_h\":" << out.installed.l_h << ",\"r_ac_ohm\":" << out.installed.r_ac_ohm
      << ",\"cp_f\":" << out.installed.cp_f << ",\"srf_hz\":" << out.srf_hz
      << ",\"ideal_total_f\":" << t.ideal_total_f << ",\"target_q\":" << t.target_q
      << ",\"loaded_q\":" << t.loaded_q << ",\"bandwidth_hz\":" << t.bandwidth_hz
      << ",\"peak_hz\":" << t.peak_hz << ",\"sideband_loss_db\":" << t.sideband_loss_db
      << ",\"receiver_rms_v\":" << t.receiver_rms_v << ",\"max_cap_rms_v\":" << t.max_cap_rms_v
      << ",\"max_cap_rms_a\":" << t.max_cap_rms_a << ",\"pole_hz\":" << s.pole_hz
      << ",\"bom\":{\"legs\":" << t.legs << ",\"per_leg\":{\"l_emc_h\":" << t.l_emc_h
      << ",\"c_emc_f\":" << t.c_emc_f << ",\"c_s_f\":" << t.c_s_f << ",\"r_q_ohm\":" << t.r_q_ohm
      << "},\"c_p_match_f\":" << t.c_p_match_f << ",\"rx_top_ohm\":" << s.rx_top_ohm
      << ",\"rx_bottom_ohm\":" << s.rx_bottom_ohm << "},\"coupling\":[";
    for (std::size_t i = 0; i < out.coupling.size(); ++i) {
        const auto& a = out.coupling[i];
        const auto& b = s.sweep[i];
        if (i) j << ',';
        j << "{\"k\":" << a.k << ",\"separation_mm\":" << b.separation_mm << ",\"tilt_deg\":" << b.tilt_deg
          << ",\"load_ohm\":" << b.load_ohm << ",\"mutual_h\":" << a.mutual_h
          << ",\"reflected_ohm\":" << a.reflected_ohm << ",\"load_rms_v\":" << a.load_rms_v
          << ",\"peak_hz\":" << a.peak_hz << ",\"bandwidth_hz\":" << a.bandwidth_hz
          << ",\"loaded_q\":" << a.loaded_q << '}';
    }
    j << "],\"bench_tuning_required\":true,\"scope\":\"Quasistatic estimate. Measure installed L, R, SRF and "
         "modulation with the final enclosure and counterpart. No read range or compliance prediction.\"}\n";
    return j.str();
}
}  // namespace

NfcCoilResult NfcCoilSynthesizer::synthesize(const NfcCoilSpec& s) {
    require(s.sweep.size() <= 256 && between(s.peer_radius_mm, 0.1, 1000), "Invalid coupling sweep");
    srf(s.peer);
    NfcCoilResult out;
    if (s.external) {
        require(!s.peec, "An external coil has no layout to cross-check");
        out.bare = *s.external;
    } else {
        winding(s.winding, out);
        if (s.peec) {
            require(s.peec->frequency_hz == f0 && between(s.peec->l_h, 1e-9, 1e-3) &&
                    between(s.peec->r_ac_ohm, 1e-5, 1e4), "Invalid isolated extraction");
            require(std::abs(out.greenhouse_h/s.peec->l_h-1) <= 0.05, "Inductance differs from extraction by over 5%");
        }
        out.kicad_mod = footprint(s.winding, out);
    }
    srf(out.bare);
    install(s.environment, out);
    tune(s, out);
    sweep(s, out);
    out.spice_deck = deck(s, out);
    out.json = report(s, out);
    return out;
}

}  // namespace kr
