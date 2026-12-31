// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/land_pattern_audit.hpp"
#include "kr/kicad_pcb.hpp"
#include "rule_json.hpp"
#include <algorithm>
#include <cmath>
#include <map>

namespace kr {
namespace {
using namespace rule_json;
using Nm = std::int64_t;
using PatternPad = LandPatternPad;
using Pads = std::map<std::string, PatternPad>;
// Bound coordinates before arithmetic or conversion.
constexpr Nm extent = 1'000'000'000'000;
Nm integer(const Value& v, const char* key, Nm lo = 0) {
    const auto& n = get(v, key, Kind::Number);
    if (!n.is_int || n.int_val < lo || n.int_val > extent)
        throw std::invalid_argument(std::string("invalid dimension: ") + key);
    return n.int_val;
}

PatternPad read_pad(const Value& v) {
    fields(v, {"pad_number", "pad_type", "x_nm", "y_nm", "size_x", "size_y", "drill", "slot_length",
               "slot_width", "slot_angle_deg"});
    PatternPad p{text(v, "pad_number"),       text(v, "pad_type"),     integer(v, "x_nm", -extent),
                 integer(v, "y_nm", -extent), integer(v, "size_x", 1), integer(v, "size_y", 1)};
    if (v.obj_val.contains("drill")) p.drill = integer(v, "drill", 1);
    if (v.obj_val.contains("slot_length") || v.obj_val.contains("slot_width") ||
        v.obj_val.contains("slot_angle_deg")) {
        p.slot_length = integer(v, "slot_length", 1);
        p.slot_width = integer(v, "slot_width", 1);
        auto angle = integer(v, "slot_angle_deg");
        if ((angle != 0 && angle != 90) || p.slot_length <= p.slot_width || p.drill)
            throw std::invalid_argument("invalid slot");
        p.slot_angle_deg = static_cast<int>(angle);
    }
    if (p.pad_type != "smd" && p.pad_type != "thru_hole" && p.pad_type != "np_thru_hole")
        throw std::invalid_argument("invalid pad type");
    if ((p.pad_type == "smd") == (p.drill || p.slot_length))
        throw std::invalid_argument("hole incompatible with pad type");
    return p;
}

Nm nm(double um) {
    if (!std::isfinite(um) || std::abs(um) > extent / 1000) throw std::invalid_argument("invalid dimension");
    return std::llround(um * 1000);
}
PatternPad observe(const KiCadPad& p) {
    PatternPad out{p.pad_number,        p.pad_type,      nm(p.position_um.x),
                   nm(p.position_um.y), nm(p.size_um.x), nm(p.size_um.y)};
    if (std::fmod(p.rotation_deg, 90) != 0 || out.size_x <= 0 || out.size_y <= 0)
        throw std::invalid_argument("invalid pad geometry");
    bool turn = std::fmod(p.rotation_deg, 180) != 0;
    if (turn) std::swap(out.size_x, out.size_y);
    if (p.drill_is_oval) {
        Nm x = nm(p.drill_size_um.x), y = nm(p.drill_size_um.y);
        out.slot_length = std::max(x, y);
        out.slot_width = std::min(x, y);
        out.slot_angle_deg = ((x < y) != turn) ? 90 : 0;
        if (out.slot_width <= 0 || x == y) throw std::invalid_argument("degenerate slot");
    } else {
        out.drill = nm(p.drill_um);
        if (out.drill < 0) throw std::invalid_argument("negative drill");
    }
    return out;
}
struct Alignment {
    bool mirror;
    int degrees;
    Nm dx = 0, dy = 0, worst = 0;
    std::size_t outside = 0;
    PatternPad transform(PatternPad p) const {
        if (mirror) p.y_nm = -p.y_nm;
        for (int i = 0; i < degrees; i += 90) {
            std::swap(p.x_nm, p.y_nm);
            p.x_nm = -p.x_nm;
            std::swap(p.size_x, p.size_y);
            p.slot_angle_deg = 90 - p.slot_angle_deg;
        }
        p.x_nm += dx;
        p.y_nm += dy;
        return p;
    }
    auto rank() const { return std::pair{outside, worst}; }
};
// Each named pin votes for an origin. The median resists a single bad pin.
// Using a centroid could hide a tol+1 error on small packages.
Alignment fit(const Pads& drawing, const Pads& board, Alignment a, Nm tol) {
    std::vector<Nm> xs, ys;
    for (const auto& [id, p] : drawing) {
        if (!board.contains(id)) continue;
        auto q = a.transform(p);
        xs.push_back(board.at(id).x_nm - q.x_nm);
        ys.push_back(board.at(id).y_nm - q.y_nm);
    }
    if (xs.empty()) return a;
    auto median = [](auto values) {
        std::sort(values.begin(), values.end());
        return values[(values.size() - 1) / 2];
    };
    a.dx = median(xs);
    a.dy = median(ys);
    for (std::size_t i = 0; i < xs.size(); ++i) {
        auto delta = std::max(std::abs(xs[i] - a.dx), std::abs(ys[i] - a.dy));
        a.worst = std::max(a.worst, delta);
        a.outside += delta > tol;
    }
    return a;
}
} // namespace

LandPatternRegistry load_land_patterns(std::string_view json, std::set<std::string> trusted_brands) {
    auto root = parse(json, {"schema_version", "records"});
    LandPatternRegistry registry{std::move(trusted_brands), {}};
    for (const auto& v : get(root, "records", Kind::Array).arr_val) {
        fields(v, {"order_code", "package", "drawing_revision", "datum", "side", "units", "brand",
                   "source_sha256", "reviewed", "center_tol_nm", "size_tol_nm", "drill_tol_nm", "slot_tol_nm",
                   "pads"});
        LandPatternRecord r;
        r.order_code = text(v, "order_code");
        r.package = text(v, "package");
        r.drawing_revision = text(v, "drawing_revision");
        r.datum = text(v, "datum");
        r.side = text(v, "side");
        r.units = text(v, "units");
        if ((r.side != "Front" && r.side != "Back") || r.units != "nm")
            throw std::invalid_argument("invalid side or units");
        r.brand = text(v, "brand");
        if (v.obj_val.contains("source_sha256"))
            r.source_sha256 = get(v, "source_sha256", Kind::String).str_val;
        if (v.obj_val.contains("reviewed")) r.reviewed = get(v, "reviewed", Kind::Bool).bool_val;
        r.center_tol_nm = integer(v, "center_tol_nm");
        r.size_tol_nm = integer(v, "size_tol_nm");
        r.drill_tol_nm = integer(v, "drill_tol_nm");
        r.slot_tol_nm = integer(v, "slot_tol_nm");
        for (const auto& pad : get(v, "pads", Kind::Array).arr_val)
            r.pads.push_back(read_pad(pad));
        if (r.pads.empty()) throw std::invalid_argument("empty pad list");
        registry.records.push_back(std::move(r));
    }
    return registry;
}

LandPatternAudit audit_land_pattern(const KiCadFootprint& fp, const LandPatternRegistry& registry,
                                    bool strict_mode, const LandPatternSelection& select) {
    LandPatternAudit result;
    result.refdes = fp.reference;
    result.order_code = fp.mpn;
    result.blocking = strict_mode;
    auto report = [&](LandIssue issue, std::string field, std::string expected, std::string observed,
                      const PatternPad& p) {
        LandOverlay overlay{fp.layer, fp.reference, p.pad_number, p.x_nm, p.y_nm, p.size_x, p.size_y};
        result.findings.push_back({issue, field, expected, observed, p.x_nm, p.y_nm, overlay});
    };
    PatternPad origin;
    origin.x_nm = nm(fp.position_um.x);
    origin.y_nm = nm(fp.position_um.y);
    const LandPatternRecord* record = nullptr;
    auto matches = [](const auto& filter, const auto& value) { return filter.empty() || filter == value; };
    for (const auto& r : registry.records) {
        if (r.order_code != fp.mpn || !matches(select.package, r.package) ||
            !matches(select.brand, r.brand) || !matches(select.drawing_revision, r.drawing_revision) ||
            !matches(select.datum, r.datum) || !matches(select.side, r.side))
            continue;
        if (record) {
            report(LandIssue::AmbiguousReference, "order_code", "unique", fp.mpn, origin);
            return result;
        }
        record = &r;
    }
    if (!record) {
        report(LandIssue::MissingReference, "order_code", "approved reference", fp.mpn, origin);
        return result;
    }
    const auto& r = *record;
    result.source_sha256 = r.source_sha256;
    if (!registry.trusted_brands.contains(r.brand)) {
        result.status = AuditStatus::Untrusted;
        report(LandIssue::UntrustedBrand, "brand", "allowlisted", r.brand, origin);
    } else if (!r.reviewed)
        report(LandIssue::Unreviewed, "reviewed", "true", "false", origin);
    else if (r.source_sha256.size() != 64 ||
             r.source_sha256.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos)
        report(LandIssue::InvalidDigest, "source_sha256", "64 hex digits", r.source_sha256, origin);
    if (!result.findings.empty()) return result;

    Pads drawing, board;
    for (const auto& pad : r.pads)
        if (!drawing.emplace(pad.pad_number, pad).second)
            report(LandIssue::DuplicatePadNumber, "drawing", "unique", pad.pad_number, origin);
    if (!result.findings.empty()) return result;
    result.status = AuditStatus::Mismatch;
    result.blocking = true;
    try {
        for (const auto& pad : fp.pads)
            if (!board.emplace(pad.pad_number, observe(pad)).second)
                report(LandIssue::DuplicatePadNumber, "board", "unique", pad.pad_number, observe(pad));
    } catch (const std::invalid_argument& ex) {
        report(LandIssue::InvalidGeometry, "pad", "orthogonal, finite", ex.what(), origin);
    }
    if (fp.layer != "F.Cu" && fp.layer != "B.Cu")
        report(LandIssue::InvalidGeometry, "layer", "F.Cu or B.Cu", fp.layer, origin);
    if (!result.findings.empty()) return result;
    const bool mirror = (fp.layer == "B.Cu") != (r.side == "Back");
    std::vector<Alignment> legal;
    bool reflected_fit = false;
    for (int degrees = 0; degrees < 360; degrees += 90) {
        if (select.rotation_deg != -1 && select.rotation_deg != degrees) continue;
        legal.push_back(fit(drawing, board, {mirror, degrees}, r.center_tol_nm));
        if (!fit(drawing, board, {!mirror, degrees}, r.center_tol_nm).outside) reflected_fit = true;
    }
    if (legal.empty()) throw std::invalid_argument("invalid datum rotation");
    std::stable_sort(legal.begin(), legal.end(), [](auto a, auto b) { return a.rank() < b.rank(); });
    const auto& a = legal.front();
    result.rotation_deg = a.degrees;
    result.mirrored = mirror;
    result.translation_x_nm = a.dx;
    result.translation_y_nm = a.dy;
    using std::to_string;
    if (drawing.size() != board.size())
        report(LandIssue::PadCount, "pads", to_string(drawing.size()), to_string(board.size()), origin);
    for (const auto& [id, p] : board)
        if (!drawing.contains(id)) report(LandIssue::ExtraPad, "pad_number", "absent", id, p);
    for (const auto& [id, p] : drawing)
        if (!board.contains(id)) report(LandIssue::MissingPad, "pad_number", id, "absent", a.transform(p));
    if (result.findings.empty() && a.outside && reflected_fit)
        report(LandIssue::MirroredPinOrder, "handedness", fp.layer, "reflected", origin);
    else if (legal.size() > 1 && (a.rank() == legal[1].rank() || legal[1].outside == 0)) {
        report(LandIssue::AmbiguousAlignment, "rotation", "unique", "tie", origin);
        if (result.findings.size() == 1) {
            result.status = AuditStatus::Unknown;
            result.blocking = strict_mode;
        }
        return result;
    }
    for (const auto& [id, p] : board) {
        if (!drawing.contains(id)) continue;
        auto q = a.transform(drawing.at(id));
        auto check = [&](LandIssue issue, const char* field, Nm want, Nm have, Nm tol) {
            if (std::abs(want - have) > tol) report(issue, field, to_string(want), to_string(have), p);
        };
        check(LandIssue::Center, "x_nm", q.x_nm, p.x_nm, r.center_tol_nm);
        check(LandIssue::Center, "y_nm", q.y_nm, p.y_nm, r.center_tol_nm);
        check(LandIssue::Size, "size_x", q.size_x, p.size_x, r.size_tol_nm);
        check(LandIssue::Size, "size_y", q.size_y, p.size_y, r.size_tol_nm);
        if (q.pad_type != p.pad_type) report(LandIssue::PadType, "pad_type", q.pad_type, p.pad_type, p);
        check(LandIssue::Drill, "drill", q.drill, p.drill, q.drill && p.drill ? r.drill_tol_nm : 0);
        Nm tol = q.slot_length && p.slot_length ? r.slot_tol_nm : 0;
        check(LandIssue::Slot, "slot_length", q.slot_length, p.slot_length, tol);
        check(LandIssue::Slot, "slot_width", q.slot_width, p.slot_width, tol);
        if (p.slot_length && q.slot_length)
            check(LandIssue::SlotOrientation, "slot_angle_deg", q.slot_angle_deg, p.slot_angle_deg, 0);
    }
    if (result.findings.empty()) {
        result.status = AuditStatus::Ok;
        result.blocking = false;
    }
    return result;
}

std::vector<LandPatternAudit> audit_land_patterns(const KiCadPcb& pcb, const LandPatternRegistry& registry,
                                                  bool strict_mode) {
    std::vector<LandPatternAudit> results;
    for (const auto& fp : pcb.footprints)
        results.push_back(audit_land_pattern(fp, registry, strict_mode));
    std::stable_sort(results.begin(), results.end(),
                     [](const auto& a, const auto& b) { return a.refdes < b.refdes; });
    return results;
}
} // namespace kr
