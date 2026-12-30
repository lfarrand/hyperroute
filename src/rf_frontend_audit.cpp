// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/rf_frontend_audit.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {

using Findings = std::vector<RfFinding>;
using Kind = RfStageKind;
using Value = std::optional<double>;
constexpr double c_um_s = 299792458e6;

bool positive(double x) { return std::isfinite(x) && x > 0; }
bool nonnegative(double x) { return std::isfinite(x) && x >= 0; }

void require(bool ok) {
    if (!ok) throw std::invalid_argument("invalid RF audit geometry, identity or limit");
}

void missing(Findings& f, const std::string& code, const std::string& id) {
    f.push_back({code, id, true, {}, {}});
}

void warn(Findings& f, const std::string& code, const std::string& id, Value actual = {}, Value limit = {}) {
    f.push_back({code, id, false, actual, limit});
}

double wavelength(const RfGround& g, double hz) {
    require(!g.net.empty() && !g.surface.empty() && !g.plane.empty() && g.surface != g.plane &&
            positive(g.effective_er) && positive(hz));
    const double lambda = c_um_s / hz / std::sqrt(g.effective_er);
    require(positive(lambda));
    return lambda;
}

double pitch(const RfGround& g, double hz) {
    return wavelength(g, hz) / (g.high_isolation ? 20 : 10);
}

bool grounded(const KiCadVia& via, const RfGround& g) {
    return via.net_name == g.net && via.spans_layer(g.surface) && via.spans_layer(g.plane);
}

double largest_gap(std::vector<double> positions, double length, bool closed) {
    if (positions.empty()) return length;
    std::sort(positions.begin(), positions.end());
    double gap = closed ? (length - positions.back()) + positions.front()
                        : std::max(positions.front(), length - positions.back());
    for (std::size_t i = 1; i < positions.size(); ++i)
        gap = std::max(gap, positions[i] - positions[i - 1]);
    return gap;
}

bool feed(Kind kind) { return kind == Kind::Microstrip || kind == Kind::Cpwg; }
bool splitter(Kind kind) { return kind == Kind::Switch || kind == Kind::Diplexer || kind == Kind::Triplexer; }
bool amplifier(Kind kind) { return kind == Kind::Pa || kind == Kind::Lna; }

// Matched stages, uncorrelated noise, and the usual coherent IM3 power
// intercept cascade. A missing gain invalidates downstream input referrals.
void cascade(const std::vector<const RfStage*>& path, bool tx, RfBranchBudget& b) {
    double gain = 0, loss = 0, factor = 1, inverse_mw = 0;
    bool have_gain = true, have_nf = true, have_ip = true, have_loss = true;
    for (const auto* s : path) {
        const double preceding = std::pow(10.0, gain / 10);
        if (!s->nf_db || !nonnegative(*s->nf_db)) {
            missing(b.findings, "nf_db", s->id);
            have_nf = false;
        } else {
            factor += (std::pow(10.0, *s->nf_db / 10) - 1) / preceding;
        }
        if (!s->iip3_dbm || !std::isfinite(*s->iip3_dbm)) {
            missing(b.findings, "iip3_dbm", s->id);
            have_ip = false;
        } else {
            inverse_mw += preceding / std::pow(10.0, *s->iip3_dbm / 10);
        }
        if (!s->gain_db || !std::isfinite(*s->gain_db) || (!amplifier(s->kind) && *s->gain_db > 0)) {
            missing(b.findings, "s21_db", s->id);
            have_gain = false;
            if (!amplifier(s->kind)) have_loss = false;
        } else {
            gain += *s->gain_db;
            if (!amplifier(s->kind)) loss -= *s->gain_db;
        }
    }
    if (have_gain && std::isfinite(gain)) {
        b.gain_db = gain;
        if (have_nf && positive(factor)) b.nf_total_db = 10 * std::log10(factor);
        if (have_ip && positive(inverse_mw)) b.iip3_dbm = -10 * std::log10(inverse_mw);
    }
    if (tx && have_loss && std::isfinite(loss)) b.tx_loss_db = loss;
    if ((have_gain && (!b.gain_db || (have_nf && !b.nf_total_db) || (have_ip && !b.iip3_dbm))) ||
        (tx && have_loss && !b.tx_loss_db))
        missing(b.findings, "cascade_range", b.state);
}

// Conservative test: a single connected fill must contain the entire
// straight strip. Any boundary entering the strip breaks the proof.
bool covers(const KiCadFilledPolygon& fill, const KiCadSegment& track) {
    const auto& pts = fill.pts_um;
    if (fill.is_island || pts.size() < 3 || !point_in_polygon(track.start_um, pts)) return false;
    auto last = pts.back();
    for (auto v : pts) {
        if (dist_segment_segment(last, v, track.start_um, track.end_um) < track.width_um / 2) return false;
        last = v;
    }
    return true;
}

struct Layout {
    const KiCadPcb& pcb;
    const RfFrontend& rules;
    double hz;
    Findings& findings;

    void ground(const std::string& uuid, const std::string& id) const {
        const auto* pad = pcb.find_pad_by_uuid(uuid);
        if (!pad || pad->net_name != rules.ground.net || !pad->on_layer(rules.ground.surface)) {
            missing(findings, "ground_pad", id);
            return;
        }
        for (const auto& via : pcb.vias)
            if (grounded(via, rules.ground) && norm(pad->position_um - via.position_um) <= rules.max_ground_via_um)
                return;
        warn(findings, "ground_via", uuid, {}, rules.max_ground_via_um);
    }

    void check_return(const KiCadSegment& t) const {
        const auto& g = rules.ground;
        const auto fills = pcb.filled_polygons_on_layer(g.plane, g.net);
        if (fills.empty()) missing(findings, "return_fill", t.uuid);
        else if (std::none_of(fills.begin(), fills.end(), [&](auto* p) { return covers(*p, t); }))
            warn(findings, "plane_gap", t.uuid);
    }

    // Follow signal order even if a segment was drawn backwards. Count a via
    // once at its nearest projection, so a split cannot restart the pitch.
    void fence(const std::vector<KiCadSegment>& tracks, double length, const std::string& id) const {
        std::vector<double> left, right;
        for (const auto& v : pcb.vias) {
            if (!grounded(v, rules.ground)) continue;
            double best = std::numeric_limits<double>::max(), at = 0, offset = 0, start = 0;
            for (const auto& t : tracks) {
                const double span = t.length_um();
                const Vec2 axis = (t.end_um - t.start_um) * (1 / span);
                const Vec2 d = v.position_um - t.start_um;
                const double side = cross(axis, d), x = dot(axis, d);
                if (x >= 0 && x <= span && std::abs(side) < best) {
                    best = std::abs(side);
                    offset = best > t.width_um / 2 ? side : 0;
                    at = start + x;
                }
                start += span;
            }
            if (offset && best <= rules.fence_reach_um) (offset < 0 ? left : right).push_back(at);
        }
        const double limit = pitch(rules.ground, hz);
        auto check = [&](const std::vector<double>& along, const std::string& side) {
            const double gap = largest_gap(along, length, false);
            if (along.empty() || gap > limit) warn(findings, side, id, gap, limit);
        };
        check(left, "fence_left");
        check(right, "fence_right");
    }

    Value leg(const RfStage& s, const KiCadPad& a, const KiCadPad& b,
              const std::vector<std::string>& ids) const {
        Vec2 at = a.position_um;
        double length = 0;
        std::vector<KiCadSegment> tracks;
        std::set<std::string> seen;
        for (const auto& id : ids) {
            auto it = std::find_if(pcb.segments.begin(), pcb.segments.end(), [&](const auto& t) { return t.uuid == id; });
            if (it == pcb.segments.end() || id.empty() || !seen.insert(id).second ||
                it->layer != rules.ground.surface || it->net_name != a.net_name ||
                !positive(it->length_um()) || !positive(it->width_um)) return {};
            auto& t = tracks.emplace_back(*it);
            if (norm(t.end_um - at) <= kZeroGap) std::swap(t.start_um, t.end_um);
            if (norm(t.start_um - at) > kZeroGap) return {};
            at = t.end_um;
            check_return(t);
            length += it->length_um();
        }
        if (tracks.empty() || b.net_name != a.net_name || norm(at - b.position_um) > kZeroGap) return {};
        if (s.kind == Kind::Cpwg) fence(tracks, length, a.uuid);
        for (const auto& shunt : s.shunts) {
            if (shunt.mate != (a.uuid == s.in.mate)) continue;
            ground(shunt.ground_pad, s.id);
            const auto* pad = pcb.find_pad_by_uuid(shunt.signal_pad);
            if (!pad || pad->net_name != a.net_name || !pad->on_layer(rules.ground.surface)) {
                missing(findings, "shunt_pad", s.id);
                continue;
            }
            double stub = std::numeric_limits<double>::max();
            for (const auto& t : tracks)
                stub = std::min(stub, dist_point_segment(pad->position_um, t.start_um, t.end_um));
            if (stub > rules.max_stub_um) warn(findings, "shunt_stub_um", pad->uuid, stub, rules.max_stub_um);
        }
        return length;
    }

    void stage(const RfStage& s) const {
        const auto* a = pcb.find_pad_by_uuid(s.in.pad);
        const auto* b = pcb.find_pad_by_uuid(s.out.pad);
        auto valid = [&](const KiCadPad* p) {
            return p && !p->net_name.empty() && p->net_name != rules.ground.net && p->on_layer(rules.ground.surface);
        };
        if (!valid(a) || !valid(b)) {
            missing(findings, "signal_pad", s.id);
            return;
        }
        const bool pair_in = !s.in.mate.empty(), pair_out = !s.out.mate.empty();
        auto mate = [&](const RfTerminal& port, const KiCadPad& pad) {
            const auto* other = pcb.find_pad_by_uuid(port.mate);
            return valid(other) && other->net_name != pad.net_name ? other : nullptr;
        };
        const auto* ma = mate(s.in, *a);
        const auto* mb = mate(s.out, *b);
        if ((pair_in && !ma) || (pair_out && !mb) || ((pair_in != pair_out) != (s.kind == Kind::Balun))) {
            missing(findings, "differential_port", s.id);
            return;
        }
        if (feed(s.kind)) {
            if (!ma && (!s.mate_tracks.empty() || std::any_of(s.shunts.begin(), s.shunts.end(),
                                                              [](const auto& shunt) { return shunt.mate; })))
                missing(findings, "differential_port", s.id);
            const auto length = leg(s, *a, *b, s.tracks);
            if (!length) missing(findings, "feed_path", s.id);
            if (ma && mb) {
                const auto other = leg(s, *ma, *mb, s.mate_tracks);
                if (!other) missing(findings, "mate_path", s.id);
                if (!length || !other) return;
                const double skew = std::abs(*length - *other);
                const double phase = 360 * skew / wavelength(rules.ground, hz);
                if (skew > rules.max_skew_um) warn(findings, "skew_um", s.id, skew, rules.max_skew_um);
                if (phase > rules.max_phase_deg) warn(findings, "phase_deg", s.id, phase, rules.max_phase_deg);
            }
            return;
        }
        if (s.kind != Kind::Series && (s.kind != Kind::Balun || !s.ground_pad.empty()))
            ground(s.ground_pad, s.id);
        if (splitter(s.kind)) {
            if (!s.isolation_db || !nonnegative(*s.isolation_db)) missing(findings, "isolation_db", s.id);
            else if (*s.isolation_db < rules.min_isolation_db)
                warn(findings, "isolation_db", s.id, s.isolation_db, rules.min_isolation_db);
        }
        if (s.kind == Kind::Series) {
            const Vec2 axis = b->position_um - a->position_um;
            for (const auto& t : pcb.segments) {
                const auto* pad = t.net_name == a->net_name ? a : b;
                if (t.net_name != pad->net_name || t.layer != rules.ground.surface) continue;
                if (dist_point_segment(pad->position_um, t.start_um, t.end_um) <= kZeroGap &&
                    std::abs(cross(axis, t.end_um - t.start_um)) > kZeroGap * norm(axis)) {
                    warn(findings, "series_alignment", s.id);
                    break;
                }
            }
        } else if (s.kind == Kind::Saw || s.kind == Kind::Baw || s.kind == Kind::LowPass || splitter(s.kind)) {
            double gap = norm(a->position_um - b->position_um);
            const auto outputs = pcb.segments_on_net(b->net_name);
            for (const auto* x : pcb.segments_on_net(a->net_name))
                for (const auto* y : outputs)
                    if (x->layer == y->layer)
                        gap = std::min(gap, dist_segment_segment(x->start_um, x->end_um, y->start_um, y->end_um)
                                              - (x->width_um + y->width_um) / 2);
            if (gap < rules.min_filter_separation_um)
                warn(findings, "bypass_gap_um", s.id, gap, rules.min_filter_separation_um);
        }
    }
};

RfBranchBudget trace(const KiCadPcb& pcb, const RfFrontend& rules, const RfBranch& branch) {
    RfBranchBudget b;
    b.state = branch.state;
    b.frequency_hz = branch.frequency_hz;
    b.transmit = branch.transmit;
    if (branch.blocker) {
        require(!branch.transmit && positive(branch.blocker->frequency_hz) && std::isfinite(branch.blocker->input_dbm));
        b.blocker_hz = branch.blocker->frequency_hz;
    }
    std::map<RfTerminal, std::vector<const RfStage*>> outgoing;
    for (const auto& s : rules.stages)
        if (s.states.empty() || std::find(s.states.begin(), s.states.end(), b.state) != s.states.end())
            outgoing[s.in].push_back(&s);

    std::vector<const RfStage*> path;
    std::set<RfTerminal> visited;
    RfTerminal port = branch.source;
    while (port != branch.sink) {
        const auto& next = outgoing[port];
        if (!visited.insert(port).second || next.size() != 1) {
            missing(b.findings, next.empty() ? "open_path" : next.size() > 1 ? "ambiguous_path" : "cycle", port.pad);
            return b;
        }
        const auto* s = next.front();
        path.push_back(s);
        b.path.push_back(s->id);
        port = s->out;
    }

    Layout layout{pcb, rules, branch.frequency_hz, b.findings};
    Value previous;
    for (auto* s : path) {
        if (!s->input_ohm || !positive(*s->input_ohm) || !s->output_ohm || !positive(*s->output_ohm))
            missing(b.findings, "port_ohm", s->id);
        if (previous && positive(*previous) && s->input_ohm && positive(*s->input_ohm)) {
            const double step = std::abs(*previous - *s->input_ohm);
            if (step > rules.max_step_ohm) warn(b.findings, "step_ohm", s->id, step, rules.max_step_ohm);
        }
        previous = s->output_ohm;
        layout.stage(*s);
    }
    cascade(path, branch.transmit, b);
    // The in-band loss of a filter is not its rejection at a blocker.
    if (branch.blocker) {
        double power = branch.blocker->input_dbm;
        for (auto* s : path) {
            if (s->kind == Kind::Lna) {
                b.first_lna_blocker_dbm = power;
                break;
            }
            if (!s->blocker_gain_db || !std::isfinite(power + *s->blocker_gain_db)) {
                missing(b.findings, "blocker_gain_db", s->id);
                return b;
            }
            power += *s->blocker_gain_db;
        }
        if (!b.first_lna_blocker_dbm) missing(b.findings, "first_lna", b.state);
    }
    return b;
}

// Project once onto the nearest wall. Arc length follows the frame clockwise
// from its minimum corner, including the return from the last via to the first.
double perimeter_gap(const KiCadPcb& pcb, const ShieldCan& can, double x, double y, Findings& findings) {
    const Vec2 origin{can.frame_um.x0, can.frame_um.y0};
    std::vector<double> positions;
    for (const auto& via : pcb.vias) {
        if (!grounded(via, can.ground)) continue;
        const Vec2 v = via.position_um - origin;
        const double u = std::clamp(v.x, 0.0, x), w = std::clamp(v.y, 0.0, y);
        std::pair<double, double> nearest = std::min({
            std::pair{norm(v - Vec2{u, 0}), u}, {norm(v - Vec2{x, w}), x + w},
            {norm(v - Vec2{u, y}), 2 * x + y - u}, {norm(v - Vec2{0, w}), 2 * (x + y) - w}});
        if (nearest.first <= can.via_reach_um) positions.push_back(nearest.second);
    }
    if (positions.empty()) warn(findings, "missing_fence", "frame");
    return largest_gap(positions, 2 * (x + y), true);
}

void modes(const ShieldCan& can, double x, double y, double highest, ShieldCanReport& r) {
    const double k = c_um_s / (2 * std::sqrt(can.cavity_er));
    const double max_hz = highest * can.harmonics;
    // A band may be one line. Allow for rounding the dimensions and square root.
    constexpr double tol = 8 * std::numeric_limits<double>::epsilon();
    // Include one index beyond the bound so rounding cannot drop a band edge.
    auto count = [&](double size) { return std::ceil(max_hz * size / k) + 1; };
    const double nx = count(x), ny = count(y), nz = count(can.height_um);
    if (!(nx * ny * nz * can.bands.size() * can.harmonics <= 4000000)) {
        missing(r.findings, "mode_budget", "cavity");
        return;
    }
    for (unsigned m = 0; m < nx; ++m)
        for (unsigned n = 0; n < ny; ++n)
            for (unsigned p = 0; p < nz; ++p) {
                const bool te = m && (n || p), tm = n && p;
                if (!te && !tm) continue;
                const double a = m / x, b = n / y, d = p / can.height_um;
                const double hz = k * std::sqrt(a * a + b * b + d * d);
                if (hz > max_hz * (1 + tol)) continue;
                for (const auto& band : can.bands) {
                    for (unsigned h = 1; h <= can.harmonics; ++h) {
                        if (hz < band.low_hz * h * (1 - tol) || hz > band.high_hz * h * (1 + tol)) continue;
                        if (te) r.hits.push_back({CavityFamily::TE, m, n, p, hz, band.id, h});
                        if (tm) r.hits.push_back({CavityFamily::TM, m, n, p, hz, band.id, h});
                        warn(r.findings, "cavity_hz", band.id, hz);
                    }
                }
            }
}

std::string quote(const std::string& s) {
    std::string out = "\"";
    constexpr char hex[] = "0123456789abcdef";
    for (unsigned char ch : s) {
        if (ch < 32) {
            out += "\\u00";
            out += hex[ch >> 4];
            out += hex[ch & 15];
        } else {
            if (ch == '"' || ch == '\\') out += '\\';
            out += static_cast<char>(ch);
        }
    }
    return out + '"';
}

std::ostringstream json_stream() {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::setprecision(15);
    return o;
}

std::string number(Value v) {
    if (!v || !std::isfinite(*v)) return "null";
    auto out = json_stream();
    out << *v;
    return out.str();
}

template<class Range, class Write>
void array(std::ostream& out, const Range& range, Write write) {
    out << '[';
    bool first = true;
    for (const auto& item : range) {
        if (!first) out << ',';
        write(item);
        first = false;
    }
    out << ']';
}

void issues(std::ostream& out, const Findings& f) {
    array(out, f, [&](const auto& i) {
        out << R"({"code":)" << quote(i.code) << R"(,"object":)" << quote(i.object)
            << R"(,"status":")" << (i.unassessed ? "unassessed" : "warning")
            << R"(","measured":)" << number(i.measured) << R"(,"limit":)" << number(i.limit) << '}';
    });
}

}  // namespace

RfFrontendReport RfFrontendAuditor::audit(const KiCadPcb& pcb, const RfFrontend& rules) {
    require(!rules.branches.empty() && nonnegative(rules.max_step_ohm) && nonnegative(rules.min_isolation_db) &&
            nonnegative(rules.max_stub_um) && nonnegative(rules.max_ground_via_um) &&
            nonnegative(rules.min_filter_separation_um) && nonnegative(rules.max_skew_um) &&
            nonnegative(rules.max_phase_deg) && positive(rules.fence_reach_um));
    std::set<std::string> ids, states;
    for (const auto& s : rules.stages)
        require(!s.id.empty() && ids.insert(s.id).second && !s.in.pad.empty() && !s.out.pad.empty());
    RfFrontendReport r;
    for (const auto& branch : rules.branches) {
        require(!branch.state.empty() && states.insert(branch.state).second &&
                !branch.source.pad.empty() && !branch.sink.pad.empty() && branch.source != branch.sink);
        wavelength(rules.ground, branch.frequency_hz);
        r.branches.push_back(trace(pcb, rules, branch));
    }
    std::sort(r.branches.begin(), r.branches.end(), [](const auto& a, const auto& b) { return a.state < b.state; });
    return r;
}

bool RfFrontendReport::passed() const {
    return !branches.empty() && std::all_of(branches.begin(), branches.end(), [](const auto& b) {
        return b.findings.empty();
    });
}

ShieldCanReport ShieldCanAuditor::audit(const KiCadPcb& pcb, const ShieldCan& can) {
    const double x = can.frame_um.x1 - can.frame_um.x0, y = can.frame_um.y1 - can.frame_um.y0;
    require(positive(x) && positive(y) && positive(2 * (x + y)) && positive(can.height_um) &&
            positive(can.cavity_er) && nonnegative(can.via_reach_um) && !can.bands.empty() && can.harmonics > 0);
    double highest = 0;
    std::set<std::string> ids;
    for (const auto& band : can.bands) {
        require(!band.id.empty() && ids.insert(band.id).second && positive(band.low_hz) &&
                positive(band.high_hz) && band.high_hz >= band.low_hz);
        highest = std::max(highest, band.high_hz);
    }
    ShieldCanReport r;
    r.pitch_limit_um = pitch(can.ground, highest);
    r.aperture_limit_um = c_um_s / highest / 20;
    r.max_pitch_um = perimeter_gap(pcb, can, x, y, r.findings);
    if (r.max_pitch_um > r.pitch_limit_um)
        warn(r.findings, "perimeter_pitch_um", "frame", r.max_pitch_um, r.pitch_limit_um);
    if (!can.mask_open) missing(r.findings, "mask_open", "frame");
    else if (!*can.mask_open) warn(r.findings, "mask_open", "frame");
    for (const auto& n : can.notches) {
        require(!n.id.empty() && nonnegative(n.width_um) && nonnegative(n.height_um) &&
                positive(n.feed_width_um) && nonnegative(n.feed_height_um) &&
                nonnegative(n.side_clearance_um) && nonnegative(n.ceiling_clearance_um));
        const double side = (n.width_um - n.feed_width_um) / 2;
        const double top = n.height_um - n.feed_height_um;
        if (side < n.side_clearance_um) warn(r.findings, "notch_side_um", n.id, side, n.side_clearance_um);
        if (top < n.ceiling_clearance_um) warn(r.findings, "notch_ceiling_um", n.id, top, n.ceiling_clearance_um);
        const double aperture = std::max(n.width_um, n.height_um);
        if (!n.shielded && aperture > r.aperture_limit_um)
            warn(r.findings, "slot_um", n.id, aperture, r.aperture_limit_um);
    }
    modes(can, x, y, highest, r);
    return r;
}

std::string RfFrontendReport::json() const {
    auto o = json_stream();
    o << R"({"passed":)" << std::boolalpha << passed() << R"(,"branches":)";
    array(o, branches, [&](const auto& b) {
        o << R"({"state":)" << quote(b.state) << R"(,"frequency_hz":)" << number(b.frequency_hz)
          << R"(,"transmit":)" << b.transmit << R"(,"path":)";
        array(o, b.path, [&](const auto& id) { o << quote(id); });
        o << R"(,"gain_db":)" << number(b.gain_db) << R"(,"nf_total_db":)" << number(b.nf_total_db)
          << R"(,"iip3_dbm":)" << number(b.iip3_dbm) << R"(,"tx_loss_db":)" << number(b.tx_loss_db)
          << R"(,"blocker_hz":)" << number(b.blocker_hz)
          << R"(,"first_lna_blocker_dbm":)" << number(b.first_lna_blocker_dbm)
          << R"(,"findings":)";
        issues(o, b.findings);
        o << '}';
    });
    return o.str() + '}';
}

std::string ShieldCanReport::json() const {
    auto o = json_stream();
    o << R"({"passed":)" << std::boolalpha << passed() << R"(,"pitch_limit_um":)" << number(pitch_limit_um)
      << R"(,"max_pitch_um":)" << number(max_pitch_um) << R"(,"aperture_limit_um":)" << number(aperture_limit_um)
      << R"(,"hits":)";
    array(o, hits, [&](const auto& h) {
        o << R"({"family":")" << (h.family == CavityFamily::TE ? "TE" : "TM") << R"(","m":)" << h.m
          << R"(,"n":)" << h.n << R"(,"p":)" << h.p << R"(,"frequency_hz":)" << number(h.frequency_hz)
          << R"(,"band":)" << quote(h.band) << R"(,"harmonic":)" << h.harmonic << '}';
    });
    o << R"(,"findings":)";
    issues(o, findings);
    return o.str() + '}';
}

}  // namespace kr
