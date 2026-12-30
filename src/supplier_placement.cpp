// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/supplier_placement.hpp"

#include "assembly_csv.hpp"
#include "kr/board_input.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <cmath>
#include <iterator>
#include <locale>
#include <sstream>
#include <stdexcept>

namespace kr {
namespace {

using Number = std::int64_t;
constexpr int turn = 360'000'000;

int wrap(Number angle) {
    return static_cast<int>((angle % turn + turn) % turn);
}

int delta(Number angle) {
    return wrap(angle + turn / 2) - turn / 2;
}

bool blank(const std::string& text) {
    return text.find_first_not_of(" \t\r\n") == text.npos;
}

struct Position {
    std::size_t row = 0;
    std::string ref, value, package, side;
    std::optional<std::string> variant, mpn;
    bool dnp = false;
    Number x = 0, y = 0;
    int angle = 0;
};

struct Entry {
    const AssemblyPart* part = nullptr;
    std::optional<Position> approved, supplier;
    bool duplicate_part = false, duplicate_approved = false, duplicate_supplier = false;
};

using Entries = std::map<std::string, Entry>;

void require(bool valid, const std::string& message) {
    if (!valid) throw std::invalid_argument(message);
}

double decimal(const std::string& s) {
    double value = 0;
    const auto end = s.data() + s.size();
    const auto parsed = kr::from_chars_double(s.data(), end, value);
    require(parsed.ec == std::errc{} && parsed.ptr == end, "Invalid placement number");
    return value;
}

void convert(Position& p, const PlacementFrame& frame, double x, double y, double angle) {
    require(!blank(p.ref) && !blank(p.package) && !blank(p.value), "Incomplete placement identity");
    require(p.side == "front" || p.side == "back", "Invalid placement side");
    require(std::abs(x) <= 1e7 && std::abs(y) <= 1e7 && std::abs(angle) <= 1e7,
            "Placement number outside range");
    const bool back = p.side == "back";
    const double scale = frame.inches ? 25'400'000 : 1'000'000;
    p.x = frame.origin_x_nm + std::llround((back && frame.negate_bottom_x ? -x : x) * scale);
    p.y = frame.origin_y_nm + std::llround((frame.y_up ? -y : y) * scale);
    const bool clockwise = back ? frame.bottom_clockwise : frame.top_clockwise;
    p.angle = wrap(std::llround((clockwise ? -angle : angle) * 1e6));
}

void insert(Entries& entries, Position p, bool approved) {
    auto& entry = entries[p.ref];
    auto& slot = approved ? entry.approved : entry.supplier;
    auto& duplicate = approved ? entry.duplicate_approved : entry.duplicate_supplier;
    if (slot) duplicate = true;
    else slot = std::move(p);
}

void read_json(const PlacementFile& file, Entries& entries, bool approved) {
    using Kind = detail::JsonValue::Kind;
    detail::JsonValue root;
    std::string error;
    require(detail::StrictJsonParser(file.bytes).parse(root, error) && root.kind == Kind::Array,
            "Expected a JSON array of positions");
    std::size_t row = 0;
    for (const auto& item : root.arr_val) {
        Position p;
        p.row = ++row;
        auto field = [&](const std::string& name, Kind kind = Kind::String) -> const detail::JsonValue& {
            const auto it = item.obj_val.find(name);
            require(it != item.obj_val.end() && it->second.kind == kind, "Invalid JSON field " + name);
            return it->second;
        };
        p.ref = field("ref").str_val;
        p.value = field("value").str_val;
        p.package = field("footprint").str_val;
        p.side = field("side").str_val;
        if (item.obj_val.contains("variant")) p.variant = field("variant").str_val;
        if (item.obj_val.contains("mpn")) p.mpn = field("mpn").str_val;
        if (item.obj_val.contains("dnp")) p.dnp = field("dnp", Kind::Bool).bool_val;
        require(item.obj_val.size() == 7 + p.variant.has_value() + p.mpn.has_value() +
                item.obj_val.count("dnp"), "Unknown JSON placement field");
        convert(p, *file.frame, field("x", Kind::Number).num_val, field("y", Kind::Number).num_val,
                field("angle", Kind::Number).num_val);
        insert(entries, std::move(p), approved);
    }
}

const detail::Row kicad_header{"Ref", "Val", "Package", "PosX", "PosY", "Rot", "Side"};

detail::Row tokens(const std::string& line) {
    std::istringstream in(line);
    in.imbue(std::locale::classic());
    return {std::istream_iterator<std::string>(in), std::istream_iterator<std::string>()};
}

void read_table(const PlacementFile& file, Entries& entries, bool approved) {
    const bool variant = file.format == PlacementFormat::VariantCsv;
    auto add = [&](const detail::Row& row, std::size_t index, std::size_t width) {
        if (row.size() == 1 && row.front().empty()) return;
        require(row.size() == width, "Invalid placement row " + std::to_string(index));
        Position p;
        p.row = index;
        if (variant) {
            p.variant = row[0];
            p.ref = row[1];
            p.value = row[2];
            p.mpn = row[3];
            p.package = row[4];
            p.side = row[8];
            if (width == 10) {
                require(row[9] == "true" || row[9] == "false", "Invalid DNP flag");
                p.dnp = row[9] == "true";
            }
        } else {
            p.ref = row[0];
            p.value = row[1];
            p.package = row[2];
            require(row[6] == "top" || row[6] == "bottom", "Invalid KiCad side");
            p.side = row[6] == "top" ? "front" : "back";
        }
        const std::size_t x = variant ? 5 : 3;
        convert(p, *file.frame, decimal(row[x]), decimal(row[x + 1]), decimal(row[x + 2]));
        insert(entries, std::move(p), approved);
    };
    if (file.format == PlacementFormat::KiCadPos) {
        std::istringstream in(file.bytes);
        std::size_t index = 0;
        bool units = false, header = false, end = false;
        for (std::string line; std::getline(in, line);) {
            ++index;
            if (line.ends_with('\r')) line.pop_back();
            if (blank(line)) continue;
            require(!end, "Data after position file end");
            if (line.starts_with("## Unit")) {
                require(!units && line == (file.frame->inches ? "## Unit = inches, Angle = deg."
                                                              : "## Unit = mm, Angle = deg."),
                        "Incorrect position units");
                units = true;
            } else if (line.starts_with("# Ref")) {
                require(!header && units && tokens(line.substr(1)) == kicad_header, "Invalid position header");
                header = true;
            } else if (line == "## End") end = true;
            else if (!line.starts_with("##")) {
                require(header, "Missing position header");
                add(tokens(line), index, 7);
            }
        }
        require(header && end, "Incomplete position file");
        return;
    }
    const auto rows = detail::read_csv(file.bytes, "placement CSV", true);
    detail::Row header = variant ? detail::Row{"variant", "ref", "value", "mpn", "footprint",
                                               "x", "y", "angle", "side"} : kicad_header;
    if (variant && !rows.empty() && rows.front().size() == 10) header.push_back("dnp");
    require(!rows.empty() && rows.front() == header, "Invalid placement CSV header");
    for (std::size_t i = 1; i < rows.size(); ++i) add(rows[i], i + 1, header.size());
}

void read_file(const PlacementFile& file, Entries& entries, bool approved) {
    constexpr Number limit = 1'000'000'000'000'000;
    require(file.frame && !blank(file.frame->source),
            approved ? "Unverified approved frame" : "Unverified supplier frame");
    const auto& f = *file.frame;
    require(f.origin_x_nm >= -limit && f.origin_x_nm <= limit &&
            f.origin_y_nm >= -limit && f.origin_y_nm <= limit, "Invalid placement origin");
    if (file.format == PlacementFormat::Json) read_json(file, entries, approved);
    else read_table(file, entries, approved);
}

std::string quote(std::string_view text) {
    std::string out = "\"";
    constexpr char hex[] = "0123456789abcdef";
    for (unsigned char c : text) {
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

std::string describe(const PlacementFile& file) {
    if (!file.frame) return {};
    const auto& f = *file.frame;
    return f.source + " | origin_nm=" + std::to_string(f.origin_x_nm) + "," + std::to_string(f.origin_y_nm)
        + (f.inches ? " in" : " mm") + (f.y_up ? " y_up" : " y_down")
        + (f.negate_bottom_x ? " bottom_x_negated" : " bottom_x_normal")
        + (f.top_clockwise ? " top_cw" : " top_ccw") + (f.bottom_clockwise ? " bottom_cw" : " bottom_ccw");
}

std::string context(const AssemblyVariantReport& assembly, const SupplierPlacementOptions& opt,
                    const SupplierPlacementReport& report) {
    return input_sha256(quote(assembly.variant) + quote(assembly.revision) + quote(assembly.board_sha256)
        + quote(assembly.project_sha256) + quote(assembly.bom_sha256) + quote(report.evidence)
        + quote(opt.production_source) + quote(opt.transcribed_by)
        + std::to_string(static_cast<int>(opt.approved.format)) + quote(report.approved_frame)
        + std::to_string(static_cast<int>(opt.supplier.format)) + quote(report.supplier_frame)
        + std::to_string(opt.axis_tolerance_nm) + "," + std::to_string(opt.rotation_tolerance_udeg));
}

void issue(PlacementReview& review, std::string message, bool unknown = false) {
    review.findings.push_back(std::move(message));
    if (!unknown) review.status = "fail";
    else if (review.status == "pass") review.status = "unknown";
}

void check_identity(PlacementReview& r, const Position& p, const AssemblyPart& part,
                    const std::string& variant, const std::string& source) {
    auto compare = [&](const std::string& field, const std::string& expected, const std::string& actual) {
        if (expected != actual) issue(r, source + "." + field + " expected " + expected + ", got " + actual);
    };
    if (p.variant) compare("variant", variant.empty() ? "base" : variant, *p.variant);
    if (p.dnp) issue(r, source + ".unfitted");
    if (p.mpn) compare("mpn", part.mpn, *p.mpn);
    compare("value", part.value, p.value);
    const auto package = p.package.find(':') != std::string::npos
        ? part.package : part.package.substr(part.package.rfind(':') + 1);
    compare("package", package, p.package);
    if (part.layer == "F.Cu" || part.layer == "B.Cu")
        compare("side", part.layer == "F.Cu" ? "front" : "back", p.side);
    else issue(r, "unknown_assembly_side", true);
}

void check_rotation(PlacementReview& r, const Position& a, const Position& b,
                    const PlacementOrientation& orientation, int tolerance) {
    r.frame_delta_udeg = delta(b.angle - a.angle);
    r.supplier_zero_udeg = orientation.supplier_zero_udeg;
    r.orientation_source = orientation.source;
    const bool symmetric = orientation.mark == PlacementMark::Symmetric180;
    if (orientation.mark == PlacementMark::Pin1) r.mark = "pin1";
    if (orientation.mark == PlacementMark::Cathode) r.mark = "cathode";
    if (symmetric) r.mark = "symmetric180";
    if (r.mark.empty() || blank(orientation.source) || !orientation.supplier_zero_udeg ||
        (!symmetric && !orientation.direction_udeg)) {
        issue(r, "unknown_orientation", true);
        return;
    }
    const int corrected = wrap(Number{b.angle} + *orientation.supplier_zero_udeg);
    r.rotation_delta_udeg = delta(corrected - a.angle);
    if (symmetric) {
        const int difference = std::abs(*r.rotation_delta_udeg);
        if (std::min(difference, turn / 2 - difference) > tolerance) issue(r, "rotation");
        return;
    }
    // A package mark is a directed ray. Never reduce it modulo a half turn.
    r.approved_direction_udeg = wrap(Number{a.angle} + *orientation.direction_udeg);
    r.supplier_direction_udeg = wrap(Number{corrected} + *orientation.direction_udeg);
    if (std::abs(delta(*r.supplier_direction_udeg - *r.approved_direction_udeg)) > tolerance)
        issue(r, "polarity");
}

using Approvals = std::map<std::string, std::vector<const PlacementApproval*>>;

void check_offset(PlacementReview& r, const SupplierPlacementOptions& opt, Approvals& approvals) {
    bool signed_offset = false;
    auto node = approvals.extract(r.binding.object_id);
    if (!node.empty()) {
        const auto& approval = *node.mapped().front();
        if (node.mapped().size() != 1) issue(r, "duplicate_approval");
        else if (approval.binding != r.binding || approval.dx_nm != r.dx_nm || approval.dy_nm != r.dy_nm)
            issue(r, "stale_approval");
        else if (blank(approval.reviewer) || blank(approval.reason)) issue(r, "incomplete_approval");
        else {
            r.reviewer = approval.reviewer;
            r.reason = approval.reason;
            signed_offset = true;
        }
    }
    if (!signed_offset && r.dx_nm &&
        (std::abs(*r.dx_nm) > opt.axis_tolerance_nm || std::abs(*r.dy_nm) > opt.axis_tolerance_nm))
        issue(r, "offset");
    if (signed_offset && r.status == "pass") r.sign_off = "approved";
}

PlacementReview review_part(const Entry& entry, const AssemblyPart& part, const SupplierPlacementOptions& opt,
                            const SupplierPlacementReport& report, const std::string& common, Approvals& approvals) {
    PlacementReview r;
    r.reference = part.reference;
    const auto& a = entry.approved;
    const auto& b = entry.supplier;
    if (a) r.approved_row = a->row;
    if (b) r.supplier_row = b->row;
    if (entry.duplicate_approved) issue(r, "approved.duplicate");
    if (entry.duplicate_supplier) issue(r, "supplier.duplicate");
    r.binding = {report.approved_sha256, report.supplier_sha256, {}, part.object_id};
    if (entry.duplicate_part || blank(part.object_id) || blank(part.reference)) {
        issue(r, "ambiguous_part", true);
    } else if (part.dnp || !part.in_position_file) {
        if (a) issue(r, part.dnp ? "approved.dnp" : "approved.excluded");
        if (b) issue(r, part.dnp ? "supplier.dnp" : "supplier.excluded");
        if (!a && !b) r.sign_off = "excluded";
    } else {
        if (a) check_identity(r, *a, part, report.variant, "approved");
        else issue(r, "approved.missing");
        if (b) check_identity(r, *b, part, report.variant, "supplier");
        else issue(r, "supplier.missing");
        if (a && b) {
            r.dx_nm = b->x - a->x;
            r.dy_nm = b->y - a->y;
            const auto it = opt.orientations.find(part.object_id);
            const PlacementOrientation empty;
            const auto& o = it == opt.orientations.end() ? empty : it->second;
            check_rotation(r, *a, *b, o, opt.rotation_tolerance_udeg);
            auto angle = [](std::optional<int> value) {
                return value ? std::to_string(*value) : "unknown";
            };
            r.binding.context_sha256 = input_sha256(common + quote(part.reference) + quote(part.package)
                + quote(part.value) + quote(part.mpn) + quote(part.layer) + quote(r.mark) + quote(o.source)
                + angle(o.direction_udeg) + "," + angle(o.supplier_zero_udeg));
        }
    }
    check_offset(r, opt, approvals);
    return r;
}

void append(SupplierPlacementReport& report, PlacementReview r) {
    if (report.status == "pass" || r.status == "fail") report.status = r.status;
    if (r.status != "pass") r.sign_off = "blocked";
    report.reviews.push_back(std::move(r));
}

}  // namespace

SupplierPlacementReport compare_supplier_placement(const AssemblyVariantReport& assembly,
                                                    const SupplierPlacementOptions& opt) {
    SupplierPlacementReport report;
    report.variant = assembly.variant;
    report.approved_sha256 = input_sha256(opt.approved.bytes);
    report.supplier_sha256 = input_sha256(opt.supplier.bytes);
    report.production_source = opt.production_source;
    report.transcribed_by = opt.transcribed_by;
    report.approved_frame = describe(opt.approved);
    report.supplier_frame = describe(opt.supplier);
    report.axis_tolerance_nm = opt.axis_tolerance_nm;
    report.rotation_tolerance_udeg = opt.rotation_tolerance_udeg;
    report.evidence = "unknown";
    if (opt.evidence == PlacementEvidence::Preview) report.evidence = "preview";
    if (opt.evidence == PlacementEvidence::Production) report.evidence = "production";
    if (opt.evidence == PlacementEvidence::Transcription) report.evidence = "transcription";
    Entries entries;
    try {
        require(opt.evidence == PlacementEvidence::Production || opt.evidence == PlacementEvidence::Transcription,
                "Production evidence required");
        require(!blank(opt.production_source) &&
                (opt.evidence != PlacementEvidence::Transcription || !blank(opt.transcribed_by)),
                "Missing production provenance");
        require(opt.axis_tolerance_nm >= 0 && opt.rotation_tolerance_udeg >= 0 &&
                opt.rotation_tolerance_udeg < turn / 4, "Invalid placement tolerance");
        require(!assembly.parts.empty(), "Missing assembly");
        read_file(opt.approved, entries, true);
        read_file(opt.supplier, entries, false);
    } catch (const std::invalid_argument& error) {
        PlacementReview r;
        issue(r, error.what(), true);
        append(report, std::move(r));
        return report;
    }

    for (const auto& finding : assembly.findings) {
        PlacementReview r;
        r.reference = finding.reference;
        r.binding.object_id = finding.object_id;
        issue(r, finding.message, finding.issue == AssemblyIssue::Unassessed);
        append(report, std::move(r));
    }
    Approvals approvals;
    for (const auto& approval : opt.approvals) approvals[approval.binding.object_id].push_back(&approval);
    std::map<std::string, Entry*> ids;
    for (const auto& part : assembly.parts) {
        auto& entry = entries[part.reference];
        const auto [it, unique] = ids.emplace(part.object_id, &entry);
        if (!unique) it->second->duplicate_part = true;
        if (entry.part || !unique) entry.duplicate_part = true;
        entry.part = &part;
    }
    const auto common = context(assembly, opt, report);
    for (const auto& [ref, entry] : entries) {
        if (entry.part) {
            append(report, review_part(entry, *entry.part, opt, report, common, approvals));
        } else {
            PlacementReview r;
            r.reference = ref;
            if (entry.approved) { r.approved_row = entry.approved->row; issue(r, "approved.extra"); }
            if (entry.supplier) { r.supplier_row = entry.supplier->row; issue(r, "supplier.extra"); }
            append(report, std::move(r));
        }
    }
    for (const auto& [id, unused] : approvals) {
        PlacementReview r;
        r.binding.object_id = id;
        issue(r, "orphaned_approval");
        append(report, std::move(r));
    }
    return report;
}

namespace {

std::string csv(std::string_view value) {
    std::string result = "\"";
    for (char c : value) {
        if (c == '"') result += '"';
        result += c;
    }
    return result + '"';
}

std::string findings(const PlacementReview& r) {
    std::string list = "[";
    for (const auto& finding : r.findings) {
        if (list.size() > 1) list += ',';
        list += quote(finding);
    }
    return list + ']';
}

// Keep the two reports in the same field order. A missing measurement is
// null in JSON and an empty cell in CSV. Zero is a measured result.
struct Fields {
    bool json;
    std::string names, values;

    void add(const std::string& key, const std::string& value) {
        if (!names.empty()) {
            names += ',';
            values += ',';
        }
        names += key;
        if (json) values += quote(key) + ':';
        values += value;
    }
    void text(const std::string& key, const std::string& value) {
        add(key, json ? quote(value) : csv(value));
    }
    template<class T>
    void number(const std::string& key, const std::optional<T>& value) {
        add(key, value ? std::to_string(*value) : json ? "null" : "");
    }
};

Fields summary(const SupplierPlacementReport& report, bool json) {
    Fields out{json, {}, {}};
    out.text("status", report.status);
    out.text("variant", report.variant);
    out.text("approved_sha256", report.approved_sha256);
    out.text("supplier_sha256", report.supplier_sha256);
    out.text("evidence", report.evidence);
    out.text("production_source", report.production_source);
    out.text("transcribed_by", report.transcribed_by);
    out.text("approved_frame", report.approved_frame);
    out.text("supplier_frame", report.supplier_frame);
    out.add("axis_tolerance_nm", std::to_string(report.axis_tolerance_nm));
    out.add("rotation_tolerance_udeg", std::to_string(report.rotation_tolerance_udeg));
    return out;
}

Fields details(const PlacementReview& r, bool json) {
    Fields out{json, {}, {}};
    out.text("reference", r.reference);
    out.text("object_id", r.binding.object_id);
    out.text("context_sha256", r.binding.context_sha256);
    out.text("part_status", r.status);
    out.text("sign_off", r.sign_off);
    out.add("approved_row", std::to_string(r.approved_row));
    out.add("supplier_row", std::to_string(r.supplier_row));
    out.number("dx_nm", r.dx_nm);
    out.number("dy_nm", r.dy_nm);
    out.number("frame_delta_udeg", r.frame_delta_udeg);
    out.number("supplier_zero_udeg", r.supplier_zero_udeg);
    out.number("rotation_delta_udeg", r.rotation_delta_udeg);
    out.text("mark", r.mark);
    out.number("approved_direction_udeg", r.approved_direction_udeg);
    out.number("supplier_direction_udeg", r.supplier_direction_udeg);
    out.text("orientation_source", r.orientation_source);
    out.text("reviewer", r.reviewer);
    out.text("reason", r.reason);
    const auto list = findings(r);
    out.add("findings", json ? list : csv(list));
    return out;
}

}  // namespace

std::string format_supplier_placement_json(const SupplierPlacementReport& report) {
    std::string out = "{" + summary(report, true).values + ",\"reviews\":[";
    for (const auto& r : report.reviews) {
        if (out.back() != '[') out += ',';
        out += "{" + details(r, true).values + "}";
    }
    return out + "]}\n";
}

std::string format_supplier_placement_csv(const SupplierPlacementReport& report) {
    const auto common = summary(report, false);
    std::string out = common.names + "," + details({}, false).names + "\n";
    for (const auto& r : report.reviews) out += common.values + "," + details(r, false).values + "\n";
    return out;
}

}  // namespace kr
