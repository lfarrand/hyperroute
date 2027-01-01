// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/ipc4761_dfsc_audit.hpp"

#include "aperture_check.hpp"
#include "insulation_surface.hpp"
#include "kr/input_sha256.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace kr::dfsc {
namespace {
using Status = AssessmentStatus;
using Values = std::map<std::string, double>;

void require(bool ok) {
    if (!ok) throw std::invalid_argument("Invalid factory audit geometry, identifier or process");
}

bool named(const std::string& s) { return s.find_first_not_of(" \t\r\n") != std::string::npos; }
bool positive(double v) { return std::isfinite(v) && v > 0; }
bool ordered(Range r) { return std::isfinite(r.min) && std::isfinite(r.max) && r.min <= r.max; }
bool size(const std::optional<Range>& r) { return r && ordered(*r) && r->min > 0; }
bool located(const std::optional<Centre>& c) { return c && ordered(c->x_um) && ordered(c->y_um); }
bool finite(Vec2 p) { return std::isfinite(p.x) && std::isfinite(p.y); }

Witness& add(AuditReport& report, std::string rule, const std::string& layer, const std::string& id, Vec2 at) {
    require(named(layer) && named(id) && finite(at));
    auto& row = report.witnesses.emplace_back();
    row.rule = std::move(rule);
    row.layer = layer;
    row.id = id;
    row.at = at;
    return row;
}

void unknown(Witness& row, const char* reason) {
    if (row.status == Status::Pass) row.status = Status::Unassessed;
    row.reasons.emplace_back(reason);
}

void check(Witness& row, bool ok, const std::string& reason) {
    if (ok) return;
    if (row.status == Status::Pass) row.status = Status::Fail;
    if (std::find(row.reasons.begin(), row.reasons.end(), reason) == row.reasons.end())
        row.reasons.push_back(reason);
}

void apply_result(Witness& row, const Assessment& result) {
    if (result.status != Status::Pass) row.status = result.status;
    for (const auto& reason : result.reasons) check(row, false, reason);
}

Values dimensions(const Dimensions& d) {
    return {{"annular_ring", d.ring}, {"trace", d.trace}, {"space", d.space},
            {"hole_to_copper", d.hole_to_copper}, {"toe", d.toe}, {"heel", d.heel}, {"side", d.side}};
}

void via_check(AuditReport& report, const ViaCheck& site) {
    const auto& v = site.via;
    const auto& limits = site.limits;
    require(v.required >= Protection::TypeI_Tented && v.required <= Protection::TypeVII_FilledCapped_VIPPO);
    const auto result = assess_via(v, limits);
    auto& row = add(report, "IPC-4761", site.layer, v.id, site.at);
    row.related = via_protection_label(v.resolved);
    row.rule += std::string(" ") + via_protection_type_name(
        static_cast<ViaProtectionType>(static_cast<int>(v.required) + 1));
    row.values = {{"mask_overlap", v.mask_overlap_um}, {"min_overlap", limits.min_overlap_um},
                  {"encroachment", v.pad_encroachment_um}, {"max_encroachment", limits.max_encroachment_um},
                  {"deviation", v.surface_deviation_um}, {"max_deviation", limits.max_deviation_um},
                  {"in_pad", v.in_pad}, {"paste_over_hole", v.paste_over_hole}};
    apply_result(row, result);
    // Paste over the bore needs a real, planar, filled cap, even on a VIPPO drawing.
    if (v.paste_over_hole && v.in_pad && v.required == Protection::TypeVII_FilledCapped_VIPPO)
        check(row, via_protection_type(v.resolved) == ViaProtectionType::VII &&
                   std::abs(v.surface_deviation_um) <= limits.max_deviation_um, "paste over defective cap");
}

void validate_void(const Shape& s) {
    require(s.holes.empty());
    if (s.kind != Shape::Kind::Polygon) {
        require((s.kind == Shape::Kind::Circle || s.kind == Shape::Kind::Capsule) &&
                finite(s.a) && finite(s.b) && positive(s.r));
        return;
    }
    const auto& p = s.pts;
    require(p.size() >= 3);
    double area = 0;
    for (std::size_t i = 0; i < p.size(); ++i) {
        const auto next = (i + 1) % p.size();
        require(finite(p[i]) && positive(norm(p[next] - p[i])));
        area += cross(p[i] - p.front(), p[next] - p.front());
        for (auto j = i + 2; j < p.size(); ++j) {
            const auto end = (j + 1) % p.size();
            require(end == i || !segments_intersect(p[i], p[next], p[j], p[end]));
        }
    }
    require(positive(std::abs(area)));
}

void planes(AuditReport& report, const AuditJob& job) {
    if (job.negative_plane_voids.empty()) return;
    std::map<std::pair<std::string, std::string>, const Shape*> shapes;
    for (const auto& v : job.negative_plane_voids) {
        validate_void(v.outline);
        require(shapes.emplace(std::pair{v.layer, v.id}, &v.outline).second);
        const Box box = v.outline.bbox();
        add(report, "negative plane void", v.layer, v.id, {(box.x0 + box.x1) / 2, (box.y0 + box.y1) / 2});
    }
    for (const auto& gap : slivers(job.negative_plane_voids, job.min_web_um)) {
        Vec2 a, b;
        detail::closest_points_shape_shape(*shapes.at({gap.layer, gap.first}), 0,
                                           *shapes.at({gap.layer, gap.second}), 0, a, b);
        require(finite(b));
        auto& row = add(report, "photoresist web", gap.layer, gap.first, a);
        row.related = gap.second;
        row.other = b;
        row.values = {{"web", gap.web_um}, {"min_web", job.min_web_um}};
        check(row, false, "photoresist sliver");
    }
}

double offset(Range r, double centre) {
    return std::max(std::abs(r.min - centre), std::abs(r.max - centre));
}

void surface(Witness& row, const AuditJob& job, const KiCadPad& pad, const Foot& f) {
    if (!located(f.centre) || !size(f.width_um) || !size(f.length_um) ||
        !f.toe || *f.toe < Toe::Left || *f.toe > Toe::Down)
        return unknown(row, "missing or invalid foot dimensions");
    if (pad.pad_shape != "rect" || pad.drill_um != 0 || std::fmod(pad.rotation_deg, 90) != 0 ||
        !pad.on_layer(row.layer) || pad.drill_offset_um.x != 0 || pad.drill_offset_um.y != 0)
        return unknown(row, "unsupported surface land");
    const bool horizontal = *f.toe == Toe::Right || *f.toe == Toe::Left;
    const bool forward = *f.toe == Toe::Right || *f.toe == Toe::Down;
    Vec2 half = pad.size_um * 0.5;
    if (std::fmod(pad.rotation_deg, 180) != 0) std::swap(half.x, half.y);
    const auto along = horizontal ? f.centre->x_um : f.centre->y_um;
    const double centre = horizontal ? row.at.x : row.at.y;
    const double spare = (horizontal ? half.x : half.y) - f.length_um->max / 2;
    const double low = spare + (along.min - centre);
    const double high = spare - (along.max - centre);
    const double toe = forward ? high : low;
    const double heel = forward ? low : high;
    const double side = (horizontal ? half.y - offset(f.centre->y_um, row.at.y)
                                    : half.x - offset(f.centre->x_um, row.at.x)) - f.width_um->max / 2;
    row.values = {{"toe", toe}, {"heel", heel}, {"side", side}, {"min_width", f.width_um->min}};
    const auto& limits = job.profile.minimum;
    check(row, toe >= limits.toe, "toe");
    check(row, heel >= limits.heel, "heel");
    check(row, side >= limits.side, "side");
    if (!job.min_foot_width_um) return unknown(row, "missing process width limit");
    check(row, f.width_um->min >= *job.min_foot_width_um, "narrow foot");
}

void through(Witness& row, const AuditJob& job, const KiCadPad& pad, const Pin& pin) {
    if (!located(pin.centre) || !size(pin.diameter_um) || !size(pin.length_um) ||
        !pin.standoff_um || !ordered(*pin.standoff_um) || pin.standoff_um->min < 0)
        return unknown(row, "missing or invalid pin dimensions");
    const double hole = pad.drill_um;
    const auto drill = pad.drill_size_um;
    if (!pad.on_layer("F.Cu") || !pad.on_layer("B.Cu") ||
        ((drill.x != 0 || drill.y != 0) && (drill.x != hole || drill.y != hole)) ||
        !positive(hole) || pad.drill_is_oval || pad.drill_offset_um.x != 0 || pad.drill_offset_um.y != 0 ||
        (pad.pad_shape != "circle" && pad.pad_shape != "rect" && pad.pad_shape != "oval"))
        return unknown(row, "unsupported bore or land");
    const double error = norm({offset(pin.centre->x_um, row.at.x), offset(pin.centre->y_um, row.at.y)});
    const double clearance = (hole - pin.diameter_um->max) / 2 - error;
    const double ring = (std::min(pad.size_um.x, pad.size_um.y) - hole) / 2;
    row.values = {{"hole", hole}, {"clearance", clearance}, {"annular_ring", ring},
                  {"min_ratio", pin.diameter_um->min / hole}, {"max_ratio", pin.diameter_um->max / hole}};
    check(row, clearance > 0, "pin clearance");
    check(row, ring >= job.profile.minimum.ring, "annular ring");
    if (!job.wave) return unknown(row, "missing wave process");
    const auto& w = *job.wave;
    // The shortest lead at maximum standoff gives the least insertion.
    for (bool high : {false, true}) {
        const Insertion pin_at_limit{w.thickness_um, high ? pin.standoff_um->min : pin.standoff_um->max,
                                     high ? pin.length_um->max : pin.length_um->min,
                                     high ? pin.diameter_um->max : pin.diameter_um->min, hole};
        const double depth = pin_at_limit.lead_um - pin_at_limit.standoff_um;
        row.values[high ? "max_depth" : "min_depth"] = depth;
        row.values[high ? "max_protrusion" : "min_protrusion"] = depth - w.thickness_um;
        check(row, high ? depth <= w.depth_um.max : depth >= w.depth_um.min,
              high ? "excess wave depth" : "insufficient wave depth");
        apply_result(row, assess_insertion(row.mpn, pin_at_limit, w.limits));
    }
}

void assembly(AuditReport& report, const AuditJob& job, const Assembly& a) {
    const auto& fp = a.footprint;
    require(fp.layer == "F.Cu" || fp.layer == "B.Cu");
    std::map<std::string, const KiCadPad*> pads;
    for (const auto& pad : fp.pads) {
        require(named(pad.pad_number) && pads.emplace(pad.pad_number, &pad).second);
        require(positive(pad.size_um.x) && positive(pad.size_um.y) && finite(pad.position_um));
    }
    auto orders = a.approved;
    orders.insert(fp.mpn);
    for (const auto& mpn : orders) {
        const auto first = report.witnesses.size();
        const auto it = a.drawings.find(mpn);
        const auto* drawing = it == a.drawings.end() ? nullptr : &it->second;
        auto witness = [&](const std::string& id, Vec2 at) -> Witness& {
            auto& row = add(report, "terminal fit", fp.layer, id, at);
            row.reference = fp.reference;
            row.mpn = mpn;
            return row;
        };
        if (!named(mpn) || !drawing || !named(drawing->source_revision) || pads.empty()) {
            unknown(witness(fp.reference, fp.position_um), "missing order code, drawing, revision or pads");
        } else {
            for (const auto& [id, pad] : pads) {
                auto& row = witness(id, pad->position_um);
                const auto spec = drawing->terminals.find(id);
                if (spec == drawing->terminals.end()) {
                    unknown(row, "missing terminal");
                } else if (pad->pad_type == "smd" && std::holds_alternative<Foot>(spec->second)) {
                    surface(row, job, *pad, std::get<Foot>(spec->second));
                } else if (pad->pad_type == "thru_hole" && std::holds_alternative<Pin>(spec->second)) {
                    through(row, job, *pad, std::get<Pin>(spec->second));
                } else {
                    check(row, false, "terminal type mismatch");
                }
            }
            for (const auto& entry : drawing->terminals)
                if (!pads.contains(entry.first))
                    check(witness(entry.first, fp.position_um), false, "no matching pad");
        }
        // Preserve known faults on individual pins even if the drawing is incomplete.
        Status status = Status::Pass;
        for (auto i = first; i < report.witnesses.size(); ++i) {
            const auto s = report.witnesses[i].status;
            if (s == Status::Unassessed || (s == Status::Fail && status == Status::Pass)) status = s;
        }
        report.alternates.push_back({fp.reference, mpn, drawing ? drawing->source_revision : "", status});
    }
}

const char* label(Status status) {
    if (status == Status::Pass) return "pass";
    return status == Status::Fail ? "fail" : "unassessed";
}

void write_values(std::ostream& out, const Values& values) {
    out << '{';
    bool comma = false;
    for (const auto& [name, v] : values) {
        require(std::isfinite(v));
        if (comma) out << ',';
        out << detail::plot_json_string(name) << ':' << v;
        comma = true;
    }
    out << '}';
}

std::string encode(const AuditJob& job, const AuditReport& report) {
    const auto q = detail::plot_json_string;
    const auto& p = job.profile;
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<double>::max_digits10);
    out << R"({"schema_version":1,"units":"um","status":")" << label(report.status)
        << R"(","profile_id":"DFSC-)" << p.ipc_class << p.level << "-r" << p.revision
        << R"(","source":)" << q(p.provenance)
        << R"(,"source_commit":"cc7cdce8fad4ddb34684054ab7da03299c839f65","minimum":)";
    write_values(out, dimensions(p.minimum));
    out << R"(,"process_revision":)" << q(job.process_revision) << R"(,"limits":)";
    Values limits;
    if (!job.negative_plane_voids.empty()) limits["min_web"] = job.min_web_um;
    if (job.min_foot_width_um) limits["min_foot_width"] = *job.min_foot_width_um;
    if (job.wave) {
        const auto& w = *job.wave;
        limits.insert({{"thickness", w.thickness_um}, {"min_depth", w.depth_um.min},
                       {"max_depth", w.depth_um.max}, {"min_protrusion", w.limits.min_protrusion_um},
                       {"max_protrusion", w.limits.max_protrusion_um}, {"min_ratio", w.limits.min_ratio},
                       {"max_ratio", w.limits.max_ratio}});
    }
    write_values(out, limits);
    out << R"(,"alternates":[)";
    bool comma = false;
    for (const auto& fit : report.alternates) {
        if (comma) out << ',';
        out << R"({"reference":)" << q(fit.reference) << R"(,"mpn":)" << q(fit.mpn)
            << R"(,"source_revision":)" << q(fit.source_revision) << R"(,"status":")" << label(fit.status) << R"("})";
        comma = true;
    }
    out << R"(],"witnesses":[)";
    comma = false;
    for (const auto& row : report.witnesses) {
        if (comma) out << ',';
        out << R"({"rule":)" << q(row.rule) << R"(,"layer":)" << q(row.layer)
            << R"(,"id":)" << q(row.id) << R"(,"related":)" << q(row.related)
            << R"(,"reference":)" << q(row.reference) << R"(,"mpn":)" << q(row.mpn)
            << R"(,"at":[)" << row.at.x << ',' << row.at.y << ']';
        if (row.other) out << R"(,"other":[)" << row.other->x << ',' << row.other->y << ']';
        out << R"(,"status":")" << label(row.status) << R"(","values":)";
        write_values(out, row.values);
        out << R"(,"reasons":[)";
        for (std::size_t i = 0; i < row.reasons.size(); ++i) out << (i ? "," : "") << q(row.reasons[i]);
        out << "]}";
        comma = true;
    }
    out << "]}";
    return out.str();
}
}  // namespace

AuditReport audit_factory(const AuditJob& job) {
    require(named(job.process_revision) &&
            std::find(profiles().begin(), profiles().end(), job.profile) != profiles().end());
    if (job.min_foot_width_um) require(positive(*job.min_foot_width_um));
    if (job.wave) {
        const auto& w = *job.wave;
        const auto& l = w.limits;
        require(positive(w.thickness_um) && ordered(w.depth_um) && w.depth_um.min >= 0 &&
                ordered({l.min_protrusion_um, l.max_protrusion_um}) && l.min_protrusion_um >= 0 &&
                ordered({l.min_ratio, l.max_ratio}) && l.min_ratio >= 0 && l.max_ratio <= 1);
    }
    AuditReport report;
    for (const auto& v : job.vias) via_check(report, v);
    for (const auto& d : job.dimensions) {
        auto& row = add(report, "DFSC", d.layer, d.id, d.at);
        row.values = dimensions(d.measured);
        apply_result(row, assess_dimensions(job.profile, d.id, d.measured));
    }
    planes(report, job);
    std::set<std::string> refs;
    for (const auto& a : job.assemblies) {
        require(named(a.footprint.reference) && refs.insert(a.footprint.reference).second);
        assembly(report, job, a);
    }
    // A known defect blocks the job. Incomplete evidence blocks a pass.
    if (!report.witnesses.empty()) report.status = Status::Pass;
    for (const auto& row : report.witnesses)
        if (row.status == Status::Fail || report.status == Status::Pass) report.status = row.status;
    report.json = encode(job, report);
    report.sha256 = input_sha256(report.json);
    return report;
}
}  // namespace kr::dfsc
