// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/land_pattern_audit.hpp"
#include "kr/ai_bom_datasheet_indexer.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/kicad_pcb.hpp"
#include "rule_json.hpp"
#include <algorithm>
#include <cmath>
#include <iterator>
#include <map>
#include <optional>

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
    Nm dx = 0, dy = 0;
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

LandPatternRegistry read_land_pattern_directory(const std::filesystem::path& directory,
                                                const std::filesystem::path& brands,
                                                std::vector<std::filesystem::path>& inputs) {
    namespace fs = std::filesystem;
    auto read_local = [&](const fs::path& path) {
        if (!bom_datasheet::local_path(path) || !fs::is_regular_file(path))
            throw std::invalid_argument("expected a local regular file: " + path.string());
        inputs.push_back(path);
        return read_file(path.string());
    };
    const auto allow = parse(read_local(brands), {"schema_version", "trusted_brands"});
    LandPatternRegistry registry;
    for (const auto& brand : get(allow, "trusted_brands", Kind::Array).arr_val)
        registry.trusted_brands.insert(text(brand));
    if (!bom_datasheet::local_path(directory) || !fs::is_directory(directory))
        throw std::invalid_argument("expected a local drawing directory");
    std::vector<fs::path> paths;
    const auto allow_path = fs::absolute(brands).lexically_normal();
    for (const auto& entry : fs::directory_iterator(directory)) {
        if (entry.path().extension() == ".json" && fs::absolute(entry.path()).lexically_normal() != allow_path)
            paths.push_back(entry.path());
    }
    std::sort(paths.begin(), paths.end());
    for (const auto& path : paths) {
        auto file = load_land_patterns(read_local(path), {});
        registry.records.insert(registry.records.end(), std::make_move_iterator(file.records.begin()),
                                std::make_move_iterator(file.records.end()));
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
        if (fp.mpn.empty() || r.order_code != fp.mpn || !matches(select.package, r.package) ||
            !matches(select.brand, r.brand) || !matches(select.drawing_revision, r.drawing_revision) ||
            !matches(select.datum, r.datum) || !matches(select.side, r.side) ||
            !matches(select.units, r.units) || !matches(select.source_sha256, r.source_sha256))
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
    result.brand = r.brand;
    result.package = r.package;
    result.drawing_revision = r.drawing_revision;
    result.datum = r.datum;
    result.side = r.side;
    result.units = r.units;
    const auto valid_limit = [](Nm value) { return value >= 0 && value <= extent; };
    if (!valid_limit(r.center_tol_nm) || !valid_limit(r.size_tol_nm) || !valid_limit(r.drill_tol_nm) ||
        !valid_limit(r.slot_tol_nm) || r.brand.empty() || r.package.empty() || r.drawing_revision.empty() ||
        r.datum.empty() || (r.side != "Front" && r.side != "Back") || r.units != "nm" || r.pads.empty())
        report(LandIssue::MissingReference, "drawing", "complete record", "incomplete", origin);
    else if (!registry.trusted_brands.contains(r.brand)) {
        result.status = AuditStatus::Untrusted;
        report(LandIssue::UntrustedBrand, "brand", "allowlisted", r.brand, origin);
    } else if (!r.reviewed)
        report(LandIssue::Unreviewed, "reviewed", "true", "false", origin);
    else if (r.source_sha256.size() != 64 ||
             r.source_sha256.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos)
        report(LandIssue::InvalidDigest, "source_sha256", "64 hex digits", r.source_sha256, origin);
    if (!result.findings.empty()) return result;

    Pads drawing, board;
    for (const auto& pad : r.pads) {
        // Callers can construct a registry directly, without the JSON reader.
        if (pad.pad_number.empty() || pad.x_nm < -extent || pad.x_nm > extent ||
            pad.y_nm < -extent || pad.y_nm > extent || pad.size_x <= 0 || pad.size_x > extent ||
            pad.size_y <= 0 || pad.size_y > extent || !valid_limit(pad.drill) ||
            !valid_limit(pad.slot_length) || !valid_limit(pad.slot_width) ||
            (pad.slot_angle_deg != 0 && pad.slot_angle_deg != 90))
            report(LandIssue::InvalidGeometry, "drawing", "valid pad", pad.pad_number, origin);
        else if (!drawing.emplace(pad.pad_number, pad).second)
            report(LandIssue::DuplicatePadNumber, "drawing", "unique", pad.pad_number, origin);
    }
    if (!result.findings.empty()) return result;
    result.status = AuditStatus::Mismatch;
    result.blocking = true;
    try {
        for (const auto& pad : fp.pads) {
            const auto observed = observe(pad);
            if (!board.emplace(pad.pad_number, observed).second)
                report(LandIssue::DuplicatePadNumber, "board", "unique", pad.pad_number, observed);
            if (pad.pad_type == "smd" && pad.has_layer_list &&
                (pad.copper_layers.size() != 1 || !pad.on_layer(fp.layer)))
                report(LandIssue::InvalidGeometry, "layer", fp.layer, "wrong copper side", observed);
            if (nm(pad.drill_offset_um.x) || nm(pad.drill_offset_um.y))
                report(LandIssue::InvalidGeometry, "drill_offset", "concentric", "offset", observed);
        }
    } catch (const std::invalid_argument& ex) {
        report(LandIssue::InvalidGeometry, "pad", "orthogonal, finite", ex.what(), origin);
    }
    if (fp.layer != "F.Cu" && fp.layer != "B.Cu")
        report(LandIssue::InvalidGeometry, "layer", "F.Cu or B.Cu", fp.layer, origin);
    if (!result.findings.empty()) return result;
    const bool mirror = (fp.layer == "B.Cu") != (r.side == "Back");
    // A pin permutation on a symmetric package can look like a perfect rotation.
    // Take the axes from the placement, never from a best fit to the pin labels.
    int degrees = select.rotation_deg;
    if (degrees == -1) {
        if (std::fmod(fp.rotation_deg, 90) != 0) {
            report(LandIssue::InvalidGeometry, "rotation", "quarter turn", "unsupported", origin);
            return result;
        }
        degrees = (360 - static_cast<int>(std::fmod(fp.rotation_deg, 360))) % 360;
    }
    if (degrees < 0 || degrees >= 360 || degrees % 90)
        throw std::invalid_argument("invalid datum rotation");
    const auto a = fit(drawing, board, {mirror, degrees}, r.center_tol_nm);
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
    if (result.findings.empty() && select.rotation_deg == -1 && drawing.size() == 1) {
        report(LandIssue::AmbiguousAlignment, "rotation", "independent datum", "one pad", origin);
        result.status = AuditStatus::Unknown;
        result.blocking = strict_mode;
        return result;
    }
    if (result.findings.empty() && a.outside) {
        for (int turn = 0; turn < 360; turn += 90) {
            if (!fit(drawing, board, {!mirror, turn}, r.center_tol_nm).outside) {
                report(LandIssue::MirroredPinOrder, "handedness", fp.layer, "reflected", origin);
                break;
            }
        }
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
    // Do not certify pin identity when the tolerance also admits another pin.
    if (result.findings.empty()) {
        std::multimap<Nm, const PatternPad*> by_x;
        for (const auto& entry : board) by_x.emplace(entry.second.x_nm, &entry.second);
        for (const auto& [id, pad] : drawing) {
            const auto q = a.transform(pad);
            const auto end = by_x.upper_bound(q.x_nm + r.center_tol_nm);
            for (auto it = by_x.lower_bound(q.x_nm - r.center_tol_nm); it != end; ++it) {
                const auto& other = *it->second;
                if (id != other.pad_number && std::abs(q.y_nm - other.y_nm) <= r.center_tol_nm) {
                    report(LandIssue::AmbiguousAlignment, "pad_number", id, other.pad_number, other);
                    result.status = AuditStatus::Unknown;
                    result.blocking = strict_mode;
                    return result;
                }
            }
        }
        result.status = AuditStatus::Ok;
        result.blocking = false;
    }
    return result;
}

namespace {
// The general KiCad reader takes the first MPN. For a trust decision all
// populated order-code aliases must agree. Only explicit drawing fields filter
// a lookup. A library nickname or a component value cannot select a drawing.
std::optional<LandPatternSelection> board_selection(const KiCadPcb& pcb, const KiCadFootprint& fp) {
    LandPatternSelection selection;
    if (fp.top_level_index >= pcb.root.size()) return selection;
    for (const auto* prop : pcb.root.items[fp.top_level_index].find_all("property")) {
        if (prop->size() < 3 || prop->items[1].is_list || prop->items[2].is_list) continue;
        const auto& key = prop->items[1].atom;
        const auto& value = prop->items[2].atom;
        if (value.empty()) continue;
        if (key == "MPN" || key == "mpn" || key == "Manufacturer_Part_Number" ||
            key == "Manufacturer Part Number" || key == "Mfr_Part_Number" || key == "Mfr Part Number" ||
            key == "PartNumber" || key == "Part Number") {
            if (value != fp.mpn) return std::nullopt;
            continue;
        }
        std::string* filter = nullptr;
        if (key == "Manufacturer") filter = &selection.brand;
        if (key == "Package") filter = &selection.package;
        if (key == "Drawing Revision") filter = &selection.drawing_revision;
        if (key == "Land Pattern Datum") filter = &selection.datum;
        if (key == "Land Pattern Side") filter = &selection.side;
        if (key == "Land Pattern Units") filter = &selection.units;
        if (key == "Land Pattern SHA256") filter = &selection.source_sha256;
        if (!filter) continue;
        if (!filter->empty() && *filter != value) return std::nullopt;
        *filter = value;
    }
    return selection;
}
} // namespace

std::vector<LandPatternAudit> audit_land_patterns(const KiCadPcb& pcb, const LandPatternRegistry& registry,
                                                  bool strict_mode) {
    std::vector<LandPatternAudit> results;
    for (const auto& fp : pcb.footprints) {
        if (const auto selection = board_selection(pcb, fp)) {
            results.push_back(audit_land_pattern(fp, registry, strict_mode, *selection));
        } else {
            auto& row = results.emplace_back();
            row.refdes = fp.reference;
            row.order_code = fp.mpn;
            row.blocking = strict_mode;
            const auto x = nm(fp.position_um.x), y = nm(fp.position_um.y);
            row.findings.push_back({LandIssue::AmbiguousReference, "properties", "consistent", "conflicting",
                                    x, y, {fp.layer, fp.reference, {}, x, y, 0, 0}});
        }
    }
    std::stable_sort(results.begin(), results.end(),
                     [](const auto& a, const auto& b) { return a.refdes < b.refdes; });
    return results;
}

namespace {
std::string quoted_text(std::string_view value) {
    constexpr char hex[] = "0123456789abcdef";
    std::string out = "\"";
    for (unsigned char c : value) {
        if (c < 32 || c == '<' || c == '>' || c == '&') {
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

std::string finding_json(const LandFinding& f) {
    static constexpr const char* issues[] = {
        "missing_reference", "ambiguous_reference", "unreviewed", "invalid_digest", "untrusted_brand",
        "duplicate_pad_number", "ambiguous_alignment", "mirrored_pin_order", "pad_count", "missing_pad",
        "extra_pad", "center", "size", "pad_type", "drill", "slot", "slot_orientation", "invalid_geometry"};
    static_assert(std::size(issues) == static_cast<unsigned>(LandIssue::InvalidGeometry) + 1);
    using std::to_string;
    const auto& h = f.highlight;
    return "{\"issue\":" + quoted_text(issues[static_cast<unsigned>(f.issue)]) +
           ",\"field\":" + quoted_text(f.field) + ",\"expected\":" + quoted_text(f.expected) +
           ",\"observed\":" + quoted_text(f.observed) + ",\"highlight\":{\"layer\":" + quoted_text(h.layer) +
           ",\"refdes\":" + quoted_text(h.refdes) + ",\"pad_number\":" + quoted_text(h.pad_number) +
           ",\"x_nm\":" + to_string(h.x_nm) + ",\"y_nm\":" + to_string(h.y_nm) +
           ",\"width_nm\":" + to_string(h.width_nm) + ",\"height_nm\":" + to_string(h.height_nm) + "}}";
}
} // namespace

std::string land_pattern_json(const std::vector<LandPatternAudit>& results, bool strict_mode) {
    static constexpr const char* states[] = {"ok", "unknown", "untrusted", "mismatch"};
    using std::to_string;
    std::string out = "{\"schema_version\":1,\"strict\":";
    out += strict_mode ? "true" : "false";
    out += ",\"footprints\":[";
    for (const auto& a : results) {
        if (out.back() != '[') out += ',';
        out += "{\"refdes\":" + quoted_text(a.refdes) + ",\"order_code\":" + quoted_text(a.order_code) +
               ",\"brand\":" + quoted_text(a.brand) + ",\"package\":" + quoted_text(a.package) +
               ",\"drawing_revision\":" + quoted_text(a.drawing_revision) + ",\"datum\":" + quoted_text(a.datum) +
               ",\"side\":" + quoted_text(a.side) + ",\"units\":" + quoted_text(a.units) +
               ",\"source_sha256\":" + quoted_text(a.source_sha256) +
               ",\"status\":" + quoted_text(states[static_cast<unsigned>(a.status)]) +
               ",\"blocking\":" + (strict_mode && a.blocking ? "true" : "false") +
               ",\"rotation_deg\":" + to_string(a.rotation_deg) + ",\"mirrored\":" + (a.mirrored ? "true" : "false") +
               ",\"translation_x_nm\":" + to_string(a.translation_x_nm) +
               ",\"translation_y_nm\":" + to_string(a.translation_y_nm) + ",\"findings\":[";
        for (const auto& f : a.findings) {
            if (out.back() != '[') out += ',';
            out += finding_json(f);
        }
        out += "]}";
    }
    return out + "]}";
}

std::string land_pattern_html(std::string_view json) {
    // Keep board text out of the markup, even for a literal closing script tag.
    std::string page = R"HTML(<!doctype html><meta charset="utf-8"><title>Land pattern audit</title>
<style>body{font:16px system-ui;margin:3%;color:#163043}svg{width:100%;height:360px;background:#eef4f8}
rect{fill:#ba4219;fill-opacity:.6}rect:hover{fill:#163043}li{margin:.5em}h2{font-size:1em}</style>
<h1>Land pattern audit</h1><p>Board coordinates in nm. X increases to the right. Y increases down.</p>
<svg id="map" aria-label="Finding locations"></svg><main></main>
<script type="application/json" id="audit">)HTML";
    for (char c : json) {
        if (c == '<') page += "\\u003c";
        else page += c;
    }
    return page + R"HTML(</script><script>
const audit=JSON.parse(document.querySelector('#audit').textContent);
const map=document.querySelector('#map'), main=document.querySelector('main');
for(const a of audit.footprints){
  const title=document.createElement('h2');
  title.textContent=[a.refdes,a.order_code,a.status].join(' / ');
  main.append(title);
  const list=document.createElement('ul');
  main.append(list);
  for(const f of a.findings){
    const h=f.highlight, row=document.createElement('li');
    row.textContent=[h.layer,h.pad_number,f.issue,f.field,'expected '+f.expected,'found '+f.observed,
                     '('+h.x_nm+', '+h.y_nm+')'].join(' / ');
    list.append(row);
    const box=document.createElementNS(map.namespaceURI,'rect');
    const w=h.width_nm||300000, d=h.height_nm||300000;
    box.setAttribute('x',h.x_nm-w/2);
    box.setAttribute('y',h.y_nm-d/2);
    box.setAttribute('width',w);
    box.setAttribute('height',d);
    box.onclick=()=>row.scrollIntoView({block:'center'});
    row.onmouseenter=()=>box.style.fill='#163043';
    row.onmouseleave=()=>box.style.fill='';
    map.append(box);
  }
}
if(map.childElementCount){
  const b=map.getBBox(), m=Math.max(b.width,b.height)/20;
  map.setAttribute('viewBox',[b.x-m,b.y-m,b.width+2*m,b.height+2*m].join(' '));
}else map.remove();
</script>)HTML";
}
} // namespace kr
