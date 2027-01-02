// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ic_layout_stream.hpp"

#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace kr::ic_stream {
namespace {

using kr::analog_ic_layout::AnalogIcLayout;
using kr::analog_ic_layout::ContactKind;
using kr::analog_ic_layout::ContactVia;
using kr::analog_ic_layout::LayerPurposeRef;
using kr::analog_ic_layout::LayoutCell;
using kr::analog_ic_layout::Orientation;
using kr::analog_ic_layout::PlacedDevice;
using kr::analog_ic_layout::PointDbu;
using kr::analog_ic_layout::RectDbu;
using kr::analog_ic_layout::RouteSegment;
using kr::analog_ic_layout::TransformDbu;
using kr::detail::JsonValue;
using kr::detail::StrictJsonParser;

std::string to_lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char ch : s) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    return out;
}

bool has_remote_scheme(std::string_view path) {
    const std::string lower = to_lower_ascii(path);
    return lower.starts_with("http://") || lower.starts_with("https://") ||
           lower.starts_with("ftp://") || lower.starts_with("s3://") ||
           lower.starts_with("file://") || lower.starts_with("ssh://");
}

std::string json_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (const unsigned char c : s) {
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
                    out.push_back(kHex[(c >> 4) & 0xFu]);
                    out.push_back(kHex[c & 0xFu]);
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    return out;
}

std::string json_str(std::string_view s) {
    return "\"" + json_escape(s) + "\"";
}

std::string json_double(double v) {
    std::ostringstream oss;
    oss << std::setprecision(15) << v;
    return oss.str();
}

void write_stats_json(std::ostringstream& oss, const StreamStats& s) {
    oss << "{\"cell_count\":" << s.cell_count
        << ",\"polygon_count\":" << s.polygon_count
        << ",\"path_count\":" << s.path_count
        << ",\"text_count\":" << s.text_count
        << ",\"sref_count\":" << s.sref_count
        << ",\"aref_count\":" << s.aref_count << "}";
}

void write_findings_json(std::ostringstream& oss, const std::vector<StreamFinding>& findings) {
    oss << "[";
    for (std::size_t i = 0; i < findings.size(); ++i) {
        if (i > 0) oss << ",";
        const auto& f = findings[i];
        oss << "{\"code\":" << json_str(finding_code_name(f.code))
            << ",\"severity\":" << json_str(finding_severity_label(f.severity))
            << ",\"cell\":" << json_str(f.cell)
            << ",\"subject\":" << json_str(f.subject)
            << ",\"message\":" << json_str(f.message) << "}";
    }
    oss << "]";
}

bool is_valid_sha256_hex(std::string_view s) {
    if (s.size() != 64) return false;
    for (char ch : s) {
        const bool ok = (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f');
        if (!ok) return false;
    }
    return true;
}

bool read_file_bytes(const std::filesystem::path& path, std::string& out, std::string& err) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || ec) {
        err = "file does not exist: " + path.string();
        return false;
    }
    const auto sz = std::filesystem::file_size(path, ec);
    if (ec) {
        err = "unable to stat file: " + path.string();
        return false;
    }
    if (sz > kMaxStreamBytes) {
        err = "file exceeds maximum allowed size";
        return false;
    }
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) {
        err = "unable to open file for reading: " + path.string();
        return false;
    }
    out.resize(static_cast<std::size_t>(sz));
    if (sz > 0) {
        ifs.read(out.data(), static_cast<std::streamsize>(sz));
        if (!ifs) {
            err = "failed to read file bytes: " + path.string();
            return false;
        }
    }
    return true;
}

bool scale_coord_exact(std::int64_t val,
                       std::int64_t src_dbu,
                       std::int64_t dst_dbu,
                       std::int64_t& out) {
    if (src_dbu <= 0 || dst_dbu <= 0) return false;
    if (src_dbu == dst_dbu) {
        out = val;
        return true;
    }
    const __int128 num = static_cast<__int128>(val) * static_cast<__int128>(dst_dbu);
    if ((num % static_cast<__int128>(src_dbu)) != 0) return false;
    const __int128 q = num / static_cast<__int128>(src_dbu);
    if (q < static_cast<__int128>(std::numeric_limits<std::int64_t>::min()) ||
        q > static_cast<__int128>(std::numeric_limits<std::int64_t>::max())) {
        return false;
    }
    out = static_cast<std::int64_t>(q);
    return true;
}

bool check_grid_coord(std::int64_t coord, std::int64_t grid_step_dbu, StreamFormat format) {
    if (grid_step_dbu > 1 && (coord % grid_step_dbu) != 0) return false;
    if (format == StreamFormat::Gdsii) {
        if (coord < static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::min()) ||
            coord > static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::max())) {
            return false;
        }
    }
    return true;
}

bool check_layer_range(std::int32_t layer, std::int32_t datatype, StreamFormat format) {
    if (layer < 0 || datatype < 0) return false;
    if (format == StreamFormat::Gdsii && (layer > 32767 || datatype > 32767)) return false;
    return true;
}

double normalize_angle(double deg) {
    if (!std::isfinite(deg)) return 0.0;
    double a = std::fmod(deg, 360.0);
    if (a < 0.0) a += 360.0;
    if (std::fabs(a - 360.0) < 1e-9 || std::fabs(a) < 1e-9) a = 0.0;
    return a;
}

StreamPolygon make_rect_polygon(std::int32_t layer, std::int32_t datatype, const RectDbu& r) {
    StreamPolygon p;
    p.layer = layer;
    p.datatype = datatype;
    p.points = {{r.x1, r.y1}, {r.x2, r.y1}, {r.x2, r.y2}, {r.x1, r.y2}};
    return p;
}

std::vector<StreamPoint> canonical_polygon_points(const std::vector<StreamPoint>& in) {
    std::vector<StreamPoint> pts = in;
    if (pts.size() >= 2 && pts.front() == pts.back()) pts.pop_back();
    if (pts.size() < 3) return pts;

    // Ensure CCW signed area so clockwise vs counter-clockwise rings compare identically.
    __int128 area2 = 0;
    for (std::size_t i = 0; i < pts.size(); ++i) {
        const auto& a = pts[i];
        const auto& b = pts[(i + 1) % pts.size()];
        area2 += static_cast<__int128>(a.x) * static_cast<__int128>(b.y) -
                 static_cast<__int128>(b.x) * static_cast<__int128>(a.y);
    }
    if (area2 < 0) std::reverse(pts.begin(), pts.end());

    // Rotate so lexicographically smallest vertex comes first.
    auto min_it = std::min_element(pts.begin(), pts.end());
    std::rotate(pts.begin(), min_it, pts.end());
    return pts;
}

std::string format_transform_key(const StreamTransform& tf) {
    std::ostringstream oss;
    oss << tf.x_dbu << "," << tf.y_dbu << "," << (tf.mirror_x ? 1 : 0) << ","
        << std::fixed << std::setprecision(6) << normalize_angle(tf.angle_deg) << ","
        << std::fixed << std::setprecision(6) << tf.magnification;
    return oss.str();
}

std::string canonical_polygon_key(const StreamPolygon& p) {
    const auto pts = canonical_polygon_points(p.points);
    std::ostringstream oss;
    oss << p.layer << ":" << p.datatype << ":";
    for (const auto& pt : pts) oss << pt.x << "," << pt.y << ";";
    return oss.str();
}

std::string canonical_path_key(const StreamPath& p) {
    std::ostringstream oss;
    oss << p.layer << ":" << p.datatype << ":" << p.width_dbu << ":"
        << static_cast<int>(p.end_type) << ":";
    for (const auto& pt : p.points) oss << pt.x << "," << pt.y << ";";
    return oss.str();
}

std::string canonical_text_key(const StreamText& t) {
    std::ostringstream oss;
    oss << t.layer << ":" << t.texttype << ":" << t.text << ":"
        << t.transform.x_dbu << "," << t.transform.y_dbu;
    return oss.str();
}

std::string canonical_instance_key(const StreamInstance& inst) {
    return inst.cell_name + "@" + format_transform_key(inst.transform);
}

std::string canonical_array_key(const StreamArrayRef& arr) {
    std::ostringstream oss;
    oss << arr.cell_name << "@" << format_transform_key(arr.transform)
        << "[" << arr.cols << "x" << arr.rows
        << ":" << arr.col_step_x_dbu << "," << arr.col_step_y_dbu
        << ";" << arr.row_step_x_dbu << "," << arr.row_step_y_dbu << "]";
    return oss.str();
}

std::string compute_audit_payload_json(const StreamAuditRecord& r, bool include_self_hash) {
    std::ostringstream oss;
    oss << "{\"schema\":" << json_str(r.schema)
        << ",\"format\":" << json_str(stream_format_label(r.format))
        << ",\"stream_sha256\":" << json_str(r.stream_sha256)
        << ",\"stream_bytes\":" << r.stream_bytes
        << ",\"layout_sha256\":" << json_str(r.layout_sha256)
        << ",\"schematic_revision_sha256\":" << json_str(r.schematic_revision_sha256)
        << ",\"pdk_id\":" << json_str(r.pdk_id)
        << ",\"pdk_fingerprint_sha256\":" << json_str(r.pdk_fingerprint_sha256)
        << ",\"redacted\":" << (r.redacted ? "true" : "false")
        << ",\"library_name\":" << json_str(r.library_name)
        << ",\"top_cell\":" << json_str(r.top_cell)
        << ",\"dbu_per_um\":" << r.dbu_per_um
        << ",\"grid_step_dbu\":" << r.grid_step_dbu
        << ",\"user_unit_um\":" << json_double(r.user_unit_um)
        << ",\"stats\":";
    write_stats_json(oss, r.stats);
    oss << ",\"verified\":" << (r.verified ? "true" : "false")
        << ",\"stream_path\":" << json_str(r.stream_path)
        << ",\"layout_path\":" << json_str(r.layout_path);
    if (include_self_hash) {
        oss << ",\"audit_record_sha256\":" << json_str(r.audit_record_sha256);
    }
    oss << "}";
    return oss.str();
}

std::string compute_downstream_payload_json(const DownstreamAuditEnvelope& e, bool include_self_hash) {
    std::ostringstream oss;
    oss << "{\"schema\":" << json_str(e.schema)
        << ",\"stage\":" << json_str(downstream_stage_label(e.stage))
        << ",\"stream_format\":" << json_str(stream_format_label(e.stream_format))
        << ",\"stream_sha256\":" << json_str(e.stream_sha256)
        << ",\"stream_bytes\":" << e.stream_bytes
        << ",\"audit_record_sha256\":" << json_str(e.audit_record_sha256)
        << ",\"layout_sha256\":" << json_str(e.layout_sha256)
        << ",\"schematic_revision_sha256\":" << json_str(e.schematic_revision_sha256)
        << ",\"pdk_id\":" << json_str(e.pdk_id)
        << ",\"pdk_fingerprint_sha256\":" << json_str(e.pdk_fingerprint_sha256)
        << ",\"top_cell\":" << json_str(e.top_cell)
        << ",\"checker_tool\":" << json_str(e.checker_tool)
        << ",\"checker_version\":" << json_str(e.checker_version)
        << ",\"rule_deck_sha256\":" << json_str(e.rule_deck_sha256)
        << ",\"passed\":" << (e.passed ? "true" : "false")
        << ",\"summary\":" << json_str(e.summary)
        << ",\"stream_path\":" << json_str(e.stream_path);
    if (include_self_hash) {
        oss << ",\"envelope_sha256\":" << json_str(e.envelope_sha256);
    }
    oss << "}";
    return oss.str();
}

std::string sanitize_cell_token(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (char ch : raw) {
        const unsigned char u = static_cast<unsigned char>(ch);
        if (std::isalnum(u) || ch == '_' || ch == '-' || ch == '$') out.push_back(ch);
        else out.push_back('_');
    }
    return out;
}

const JsonValue* get_field(const JsonValue& obj, const std::string& key) {
    if (obj.kind != JsonValue::Kind::Object) return nullptr;
    auto it = obj.obj_val.find(key);
    return (it == obj.obj_val.end()) ? nullptr : &it->second;
}

bool get_req_string(const JsonValue& obj, const std::string& key, std::string& out) {
    const JsonValue* v = get_field(obj, key);
    if (!v || v->kind != JsonValue::Kind::String) return false;
    out = v->str_val;
    return true;
}

bool get_opt_string(const JsonValue& obj, const std::string& key, std::string& out) {
    const JsonValue* v = get_field(obj, key);
    if (!v || v->kind == JsonValue::Kind::Null) return true;
    if (v->kind != JsonValue::Kind::String) return false;
    out = v->str_val;
    return true;
}

bool get_req_i64(const JsonValue& obj, const std::string& key, std::int64_t& out) {
    const JsonValue* v = get_field(obj, key);
    if (!v || v->kind != JsonValue::Kind::Number || !v->is_int) return false;
    out = static_cast<std::int64_t>(v->int_val);
    return true;
}

bool get_req_u64(const JsonValue& obj, const std::string& key, std::uint64_t& out) {
    std::int64_t iv = 0;
    if (!get_req_i64(obj, key, iv) || iv < 0) return false;
    out = static_cast<std::uint64_t>(iv);
    return true;
}

bool get_req_bool(const JsonValue& obj, const std::string& key, bool& out) {
    const JsonValue* v = get_field(obj, key);
    if (!v || v->kind != JsonValue::Kind::Bool) return false;
    out = v->bool_val;
    return true;
}

}  // namespace

// ---------------------------------------------------------------------------
// Enum labels & parsers
// ---------------------------------------------------------------------------

const char* stream_format_label(StreamFormat format) {
    switch (format) {
        case StreamFormat::Gdsii: return "gdsii";
        case StreamFormat::Oasis: return "oasis";
    }
    return "gdsii";
}

const char* path_end_type_label(PathEndType end_type) {
    switch (end_type) {
        case PathEndType::Flush: return "flush";
        case PathEndType::HalfWidth: return "half_width";
        case PathEndType::Round: return "round";
    }
    return "half_width";
}

const char* downstream_stage_label(DownstreamStage stage) {
    switch (stage) {
        case DownstreamStage::Drc: return "drc";
        case DownstreamStage::Lvs: return "lvs";
        case DownstreamStage::Pex: return "pex";
        case DownstreamStage::Tapeout: return "tapeout";
    }
    return "drc";
}

const char* finding_severity_label(FindingSeverity severity) {
    switch (severity) {
        case FindingSeverity::Error: return "error";
        case FindingSeverity::Warning: return "warning";
    }
    return "error";
}

const char* finding_code_name(FindingCode code) {
    switch (code) {
        case FindingCode::SchemaInvalid: return "ic_stream.schema_invalid";
        case FindingCode::PdkUnavailable: return "ic_stream.pdk_unavailable";
        case FindingCode::FoundryFormatMismatch: return "ic_stream.foundry_format_mismatch";
        case FindingCode::PrecisionOrOverflow: return "ic_stream.precision_or_overflow";
        case FindingCode::UnmappedLayerDatatype: return "ic_stream.unmapped_layer_datatype";
        case FindingCode::MissingCellReference: return "ic_stream.missing_cell_reference";
        case FindingCode::CyclicHierarchy: return "ic_stream.cyclic_hierarchy";
        case FindingCode::TruncatedStream: return "ic_stream.truncated_stream";
        case FindingCode::CorruptedStream: return "ic_stream.corrupted_stream";
        case FindingCode::VerificationMismatch: return "ic_stream.verification_mismatch";
        case FindingCode::AuditBindingMismatch: return "ic_stream.audit_binding_mismatch";
        case FindingCode::IoError: return "ic_stream.io_error";
    }
    return "ic_stream.schema_invalid";
}

std::optional<StreamFormat> parse_stream_format(std::string_view s) {
    const std::string low = to_lower_ascii(s);
    if (low == "gds" || low == "gdsii" || low == "gds2") return StreamFormat::Gdsii;
    if (low == "oas" || low == "oasis") return StreamFormat::Oasis;
    return std::nullopt;
}

std::optional<DownstreamStage> parse_downstream_stage(std::string_view s) {
    const std::string low = to_lower_ascii(s);
    if (low == "drc") return DownstreamStage::Drc;
    if (low == "lvs") return DownstreamStage::Lvs;
    if (low == "pex") return DownstreamStage::Pex;
    if (low == "tapeout") return DownstreamStage::Tapeout;
    return std::nullopt;
}

// ---------------------------------------------------------------------------
// D4 <-> StreamTransform conversions
// ---------------------------------------------------------------------------

StreamTransform stream_transform_from_d4(const TransformDbu& tf) {
    StreamTransform out;
    out.x_dbu = tf.x_dbu;
    out.y_dbu = tf.y_dbu;
    out.magnification = 1.0;
    switch (tf.orientation) {
        case Orientation::R0: out.mirror_x = false; out.angle_deg = 0.0; break;
        case Orientation::R90: out.mirror_x = false; out.angle_deg = 90.0; break;
        case Orientation::R180: out.mirror_x = false; out.angle_deg = 180.0; break;
        case Orientation::R270: out.mirror_x = false; out.angle_deg = 270.0; break;
        case Orientation::MX: out.mirror_x = true; out.angle_deg = 0.0; break;
        case Orientation::MXR90: out.mirror_x = true; out.angle_deg = 90.0; break;
        case Orientation::MY: out.mirror_x = true; out.angle_deg = 180.0; break;
        case Orientation::MYR90: out.mirror_x = true; out.angle_deg = 270.0; break;
    }
    return out;
}

std::optional<TransformDbu> stream_transform_to_d4(const StreamTransform& tf) {
    if (std::fabs(tf.magnification - 1.0) > 1e-9) return std::nullopt;
    const double a = normalize_angle(tf.angle_deg);
    TransformDbu out;
    out.x_dbu = tf.x_dbu;
    out.y_dbu = tf.y_dbu;
    if (std::fabs(a - 0.0) < 1e-9) {
        out.orientation = tf.mirror_x ? Orientation::MX : Orientation::R0;
        return out;
    }
    if (std::fabs(a - 90.0) < 1e-9) {
        out.orientation = tf.mirror_x ? Orientation::MXR90 : Orientation::R90;
        return out;
    }
    if (std::fabs(a - 180.0) < 1e-9) {
        out.orientation = tf.mirror_x ? Orientation::MY : Orientation::R180;
        return out;
    }
    if (std::fabs(a - 270.0) < 1e-9) {
        out.orientation = tf.mirror_x ? Orientation::MYR90 : Orientation::R270;
        return out;
    }
    return std::nullopt;
}

// ---------------------------------------------------------------------------
// Layer mapping & statistics
// ---------------------------------------------------------------------------

LayerMappingTable build_layer_mapping_from_pdk(const kr::pdk::PdkManifest& manifest) {
    LayerMappingTable tbl;
    for (const auto& lp : manifest.layer_purposes) {
        const LayerPurposeRef ref{lp.name, lp.purpose};
        const LayerDatatype ld{lp.gds_layer, lp.gds_datatype};
        tbl.layer_map[ref] = ld;
        const std::string low = to_lower_ascii(lp.name);
        if (lp.purpose == "drawing") {
            if (low == "cont" || low == "contact" || low == "licon" || low == "mcon") {
                tbl.cut_layer_map["contact"] = ld;
            } else if (low.starts_with("via")) {
                tbl.cut_layer_map[low] = ld;
            }
        }
        if (lp.purpose == "pin" || lp.purpose == "label") {
            tbl.text_map[LayerPurposeRef{lp.name, "drawing"}] = ld;
            tbl.text_map[ref] = ld;
        }
    }
    return tbl;
}

StreamStats compute_stream_stats(const StreamLibrary& library) {
    StreamStats s;
    s.cell_count = library.cells.size();
    for (const auto& cell : library.cells) {
        s.polygon_count += cell.polygons.size();
        s.path_count += cell.paths.size();
        s.text_count += cell.texts.size();
        s.sref_count += cell.instances.size();
        s.aref_count += cell.arrays.size();
    }
    return s;
}

// ---------------------------------------------------------------------------
// Validation (hierarchy, cycles, precision/grid/overflow, layers)
// ---------------------------------------------------------------------------

std::vector<StreamFinding> validate_stream_library(const StreamLibrary& library,
                                                   StreamFormat format,
                                                   std::int64_t grid_step_dbu) {
    std::vector<StreamFinding> findings;

    if (library.dbu_per_um <= 0 || !std::isfinite(library.user_unit_um) ||
        library.user_unit_um <= 0.0) {
        findings.push_back({FindingCode::PrecisionOrOverflow, FindingSeverity::Error, "", "units",
                            "dbu_per_um and user_unit_um must be positive finite values"});
    }
    if (grid_step_dbu <= 0) {
        findings.push_back({FindingCode::PrecisionOrOverflow, FindingSeverity::Error, "", "grid",
                            "grid_step_dbu must be positive"});
    }
    if (library.cells.empty()) {
        findings.push_back({FindingCode::MissingCellReference, FindingSeverity::Error, "", "cells",
                            "stream library contains no cells"});
        return findings;
    }

    std::map<std::string, const StreamCell*> cell_map;
    for (const auto& cell : library.cells) {
        if (cell.name.empty()) {
            findings.push_back({FindingCode::CorruptedStream, FindingSeverity::Error, "", "cell",
                                "stream cell has empty name"});
            continue;
        }
        if (cell_map.contains(cell.name)) {
            findings.push_back({FindingCode::CorruptedStream, FindingSeverity::Error, cell.name,
                                "cell", "duplicate cell name in stream library"});
            continue;
        }
        cell_map[cell.name] = &cell;
    }

    if (!library.top_cell.empty() && !cell_map.contains(library.top_cell)) {
        findings.push_back({FindingCode::MissingCellReference, FindingSeverity::Error,
                            library.top_cell, "top_cell",
                            "selected top_cell '" + library.top_cell + "' does not exist in library"});
    }

    for (const auto& cell : library.cells) {
        for (const auto& poly : cell.polygons) {
            if (!check_layer_range(poly.layer, poly.datatype, format)) {
                findings.push_back({FindingCode::UnmappedLayerDatatype, FindingSeverity::Error,
                                    cell.name, "polygon", "polygon layer/datatype out of valid range"});
            }
            if (poly.points.size() < 3) {
                findings.push_back({FindingCode::CorruptedStream, FindingSeverity::Error, cell.name,
                                    "polygon", "polygon has fewer than 3 vertices"});
            }
            for (const auto& pt : poly.points) {
                if (!check_grid_coord(pt.x, grid_step_dbu, format) ||
                    !check_grid_coord(pt.y, grid_step_dbu, format)) {
                    findings.push_back({FindingCode::PrecisionOrOverflow, FindingSeverity::Error,
                                        cell.name, "polygon",
                                        "polygon vertex off-grid or overflows stream integer range"});
                    break;
                }
            }
        }

        for (const auto& path : cell.paths) {
            if (!check_layer_range(path.layer, path.datatype, format)) {
                findings.push_back({FindingCode::UnmappedLayerDatatype, FindingSeverity::Error,
                                    cell.name, "path", "path layer/datatype out of valid range"});
            }
            if (path.width_dbu <= 0 || !check_grid_coord(path.width_dbu, grid_step_dbu, format)) {
                findings.push_back({FindingCode::PrecisionOrOverflow, FindingSeverity::Error,
                                    cell.name, "path",
                                    "path width must be positive, on-grid, and within integer range"});
            }
            if (format == StreamFormat::Oasis && (path.width_dbu % 2) != 0) {
                findings.push_back({FindingCode::PrecisionOrOverflow, FindingSeverity::Error,
                                    cell.name, "path",
                                    "OASIS path requires even integer DBU width to preserve exact half-width"});
            }
            if (path.points.size() < 2) {
                findings.push_back({FindingCode::CorruptedStream, FindingSeverity::Error, cell.name,
                                    "path", "path has fewer than 2 vertices"});
            }
            for (const auto& pt : path.points) {
                if (!check_grid_coord(pt.x, grid_step_dbu, format) ||
                    !check_grid_coord(pt.y, grid_step_dbu, format)) {
                    findings.push_back({FindingCode::PrecisionOrOverflow, FindingSeverity::Error,
                                        cell.name, "path",
                                        "path vertex off-grid or overflows stream integer range"});
                    break;
                }
            }
        }

        for (const auto& txt : cell.texts) {
            if (!check_layer_range(txt.layer, txt.texttype, format)) {
                findings.push_back({FindingCode::UnmappedLayerDatatype, FindingSeverity::Error,
                                    cell.name, "text", "text layer/texttype out of valid range"});
            }
            if (!check_grid_coord(txt.transform.x_dbu, grid_step_dbu, format) ||
                !check_grid_coord(txt.transform.y_dbu, grid_step_dbu, format) ||
                !std::isfinite(txt.transform.angle_deg) ||
                !std::isfinite(txt.transform.magnification) || txt.transform.magnification <= 0.0) {
                findings.push_back({FindingCode::PrecisionOrOverflow, FindingSeverity::Error,
                                    cell.name, "text",
                                    "text transform coordinate/angle/magnification invalid or off-grid"});
            }
        }

        for (const auto& inst : cell.instances) {
            if (!cell_map.contains(inst.cell_name)) {
                findings.push_back({FindingCode::MissingCellReference, FindingSeverity::Error,
                                    cell.name, inst.cell_name,
                                    "SREF references missing cell '" + inst.cell_name + "'"});
            }
            if (!check_grid_coord(inst.transform.x_dbu, grid_step_dbu, format) ||
                !check_grid_coord(inst.transform.y_dbu, grid_step_dbu, format) ||
                !std::isfinite(inst.transform.angle_deg) ||
                !std::isfinite(inst.transform.magnification) || inst.transform.magnification <= 0.0) {
                findings.push_back({FindingCode::PrecisionOrOverflow, FindingSeverity::Error,
                                    cell.name, inst.cell_name,
                                    "SREF transform invalid, off-grid, or overflows stream integer range"});
            }
        }

        for (const auto& arr : cell.arrays) {
            if (!cell_map.contains(arr.cell_name)) {
                findings.push_back({FindingCode::MissingCellReference, FindingSeverity::Error,
                                    cell.name, arr.cell_name,
                                    "AREF references missing cell '" + arr.cell_name + "'"});
            }
            if (arr.cols <= 0 || arr.rows <= 0 ||
                (format == StreamFormat::Gdsii && (arr.cols > 32767 || arr.rows > 32767))) {
                findings.push_back({FindingCode::PrecisionOrOverflow, FindingSeverity::Error,
                                    cell.name, arr.cell_name,
                                    "AREF cols/rows out of valid range"});
            }
            if (!check_grid_coord(arr.transform.x_dbu, grid_step_dbu, format) ||
                !check_grid_coord(arr.transform.y_dbu, grid_step_dbu, format) ||
                !check_grid_coord(arr.col_step_x_dbu, grid_step_dbu, format) ||
                !check_grid_coord(arr.col_step_y_dbu, grid_step_dbu, format) ||
                !check_grid_coord(arr.row_step_x_dbu, grid_step_dbu, format) ||
                !check_grid_coord(arr.row_step_y_dbu, grid_step_dbu, format) ||
                !std::isfinite(arr.transform.angle_deg) ||
                !std::isfinite(arr.transform.magnification) || arr.transform.magnification <= 0.0) {
                findings.push_back({FindingCode::PrecisionOrOverflow, FindingSeverity::Error,
                                    cell.name, arr.cell_name,
                                    "AREF transform/pitch invalid, off-grid, or overflows integer range"});
            }
        }
    }

    // 3-color DFS cycle detection across the entire cell graph.
    std::map<std::string, int> color;  // 0=unvisited, 1=visiting, 2=done
    bool cycle_found = false;
    auto dfs = [&](auto&& self, const std::string& cname) -> void {
        if (cycle_found) return;
        color[cname] = 1;
        auto it = cell_map.find(cname);
        if (it != cell_map.end()) {
            const StreamCell* cell = it->second;
            auto visit_child = [&](const std::string& child) {
                if (cycle_found || !cell_map.contains(child)) return;
                const int st = color[child];
                if (st == 1) {
                    cycle_found = true;
                    findings.push_back({FindingCode::CyclicHierarchy, FindingSeverity::Error, cname,
                                        child,
                                        "cyclic cell hierarchy detected: '" + cname + "' -> '" +
                                            child + "'"});
                } else if (st == 0) {
                    self(self, child);
                }
            };
            for (const auto& inst : cell->instances) visit_child(inst.cell_name);
            for (const auto& arr : cell->arrays) visit_child(arr.cell_name);
        }
        color[cname] = 2;
    };
    for (const auto& [name, _] : cell_map) {
        if (color[name] == 0) dfs(dfs, name);
    }

    return findings;
}

// ---------------------------------------------------------------------------
// AnalogIcLayout + PdkRegistry -> StreamLibrary conversion
// ---------------------------------------------------------------------------

LayoutToStreamResult layout_to_stream_library(const AnalogIcLayout& layout,
                                              const kr::pdk::PdkRegistry& registry,
                                              const StreamExportOptions& options) {
    LayoutToStreamResult out;
    out.layout_sha256 = kr::analog_ic_layout::compute_layout_sha256(layout);

    // 1. Check required foundry format gate
    if (options.required_format.has_value() && *options.required_format != options.format) {
        out.findings.push_back({FindingCode::FoundryFormatMismatch, FindingSeverity::Error, "",
                                "format",
                                std::string("foundry requires ") +
                                    stream_format_label(*options.required_format) +
                                    " stream format, but " + stream_format_label(options.format) +
                                    " was requested"});
        return out;
    }

    // 2. Look up bound PDK
    const auto pdk_opt = registry.find(layout.pdk_id);
    if (!pdk_opt.has_value() || !pdk_opt->validation.valid) {
        out.findings.push_back({FindingCode::PdkUnavailable, FindingSeverity::Error, "",
                                layout.pdk_id,
                                "bound local PDK is unregistered or failed offline validation"});
        return out;
    }
    const auto& pdk_val = pdk_opt->validation;
    out.pdk_fingerprint_sha256 = pdk_val.kit_fingerprint_sha256;
    out.redacted = pdk_val.redacted;

    if (options.require_tapeout_stage &&
        !pdk_val.stage_available(kr::pdk::DesignStage::Tapeout)) {
        out.findings.push_back({FindingCode::PdkUnavailable, FindingSeverity::Error, "",
                                layout.pdk_id,
                                "bound PDK does not provide an authorized 'tapeout' stage"});
        return out;
    }

    // 3. Validate DBU & manufacturing grid precision
    const std::int64_t src_dbu = layout.dbu_per_um;
    const std::int64_t dst_dbu = options.target_dbu_per_um.value_or(src_dbu);
    if (src_dbu <= 0 || dst_dbu <= 0 || !std::isfinite(options.user_unit_um) ||
        options.user_unit_um <= 0.0) {
        out.findings.push_back({FindingCode::PrecisionOrOverflow, FindingSeverity::Error, "",
                                "dbu_per_um",
                                "invalid DBU or user unit specification"});
        return out;
    }
    if (pdk_val.manifest.grid.dbu_per_um > 0 && pdk_val.manifest.grid.dbu_per_um != src_dbu) {
        out.findings.push_back({FindingCode::PrecisionOrOverflow, FindingSeverity::Error, "",
                                "dbu_per_um",
                                "layout dbu_per_um disagrees with bound PDK grid.dbu_per_um"});
        return out;
    }
    std::int64_t dst_grid_step = 1;
    if (layout.grid_step_dbu <= 0 ||
        !scale_coord_exact(layout.grid_step_dbu, src_dbu, dst_dbu, dst_grid_step) ||
        dst_grid_step <= 0) {
        out.findings.push_back({FindingCode::PrecisionOrOverflow, FindingSeverity::Error, "",
                                "grid_step_dbu",
                                "manufacturing grid loses integer precision under target DBU scaling"});
        return out;
    }

    // 4. Build layer/datatype mapping table
    const LayerMappingTable layer_tbl =
        options.custom_layer_map.value_or(build_layer_mapping_from_pdk(pdk_val.manifest));

    auto resolve_layer = [&](const LayerPurposeRef& lp, const std::string& cell,
                             const std::string& subject, LayerDatatype& ld) -> bool {
        auto it = layer_tbl.layer_map.find(lp);
        if (it == layer_tbl.layer_map.end() || !it->second.valid() ||
            !check_layer_range(it->second.layer, it->second.datatype, options.format)) {
            out.findings.push_back({FindingCode::UnmappedLayerDatatype, FindingSeverity::Error,
                                    cell, subject,
                                    "unmapped or out-of-range layer/purpose '" + lp.layer + "/" +
                                        lp.purpose + "'"});
            return false;
        }
        ld = it->second;
        return true;
    };

    auto resolve_text_layer = [&](const LayerPurposeRef& lp, const std::string& cell,
                                  const std::string& subject, LayerDatatype& ld) -> bool {
        auto tit = layer_tbl.text_map.find(lp);
        if (tit != layer_tbl.text_map.end() && tit->second.valid() &&
            check_layer_range(tit->second.layer, tit->second.datatype, options.format)) {
            ld = tit->second;
            return true;
        }
        return resolve_layer(lp, cell, subject, ld);
    };

    auto scale_and_check = [&](std::int64_t val, const std::string& cell,
                               const std::string& subject, std::int64_t& dst) -> bool {
        if (!scale_coord_exact(val, src_dbu, dst_dbu, dst)) {
            out.findings.push_back({FindingCode::PrecisionOrOverflow, FindingSeverity::Error, cell,
                                    subject,
                                    "coordinate loses exact integer precision when scaling to target DBU"});
            return false;
        }
        if (!check_grid_coord(dst, dst_grid_step, options.format)) {
            out.findings.push_back({FindingCode::PrecisionOrOverflow, FindingSeverity::Error, cell,
                                    subject,
                                    "coordinate is off manufacturing grid or overflows integer bounds"});
            return false;
        }
        return true;
    };

    auto scale_rect = [&](const RectDbu& r, const std::string& cell, const std::string& subject,
                          RectDbu& dst) -> bool {
        if (!r.valid()) {
            out.findings.push_back({FindingCode::PrecisionOrOverflow, FindingSeverity::Error, cell,
                                    subject, "non-positive rectangle width or height"});
            return false;
        }
        return scale_and_check(r.x1, cell, subject, dst.x1) &&
               scale_and_check(r.y1, cell, subject, dst.y1) &&
               scale_and_check(r.x2, cell, subject, dst.x2) &&
               scale_and_check(r.y2, cell, subject, dst.y2);
    };

    // 5. Index source layout cells and verify top cell + hierarchy
    std::map<std::string, const LayoutCell*> src_cells;
    for (const auto& cell : layout.cells) {
        if (cell.name.empty() || src_cells.contains(cell.name)) {
            out.findings.push_back({FindingCode::CorruptedStream, FindingSeverity::Error, cell.name,
                                    "cell", "empty or duplicate layout cell name"});
            return out;
        }
        src_cells[cell.name] = &cell;
    }

    const std::string chosen_top =
        options.top_cell_override.empty() ? layout.top_cell : options.top_cell_override;
    if (chosen_top.empty() || !src_cells.contains(chosen_top)) {
        out.findings.push_back({FindingCode::MissingCellReference, FindingSeverity::Error,
                                chosen_top, "top_cell",
                                "selected top cell '" + chosen_top + "' not found in layout"});
        return out;
    }

    // Check missing references and cycles on the layout hierarchy before building stream.
    std::map<std::string, int> color;
    std::set<std::string> reachable;
    auto check_hier = [&](auto&& self, const std::string& cname) -> void {
        color[cname] = 1;
        reachable.insert(cname);
        const LayoutCell* c = src_cells.at(cname);
        for (const auto& sc : c->subcells) {
            if (!src_cells.contains(sc.cell_name)) {
                out.findings.push_back({FindingCode::MissingCellReference, FindingSeverity::Error,
                                        cname, sc.cell_name,
                                        "subcell instance references missing cell '" + sc.cell_name +
                                            "'"});
                continue;
            }
            if (color[sc.cell_name] == 1) {
                out.findings.push_back({FindingCode::CyclicHierarchy, FindingSeverity::Error, cname,
                                        sc.cell_name,
                                        "cyclic subcell hierarchy detected: '" + cname + "' -> '" +
                                            sc.cell_name + "'"});
            } else if (color[sc.cell_name] == 0) {
                self(self, sc.cell_name);
            }
        }
        color[cname] = 2;
    };
    check_hier(check_hier, chosen_top);
    if (!options.prune_unreachable_cells) {
        for (const auto& [cname, _] : src_cells) {
            if (color[cname] == 0) check_hier(check_hier, cname);
        }
    }
    if (!out.findings.empty()) return out;

    // 6. Build StreamLibrary
    StreamLibrary lib;
    lib.name = layout.name.empty() ? "HYPERROUTE_IC" : sanitize_cell_token(layout.name);
    lib.dbu_per_um = dst_dbu;
    lib.user_unit_um = options.user_unit_um;
    lib.top_cell = chosen_top;

    // Reusable auxiliary cells (PCell device cells + contact/via cut cells) keyed by signature
    std::map<std::string, StreamCell> aux_cells;
    std::map<std::string, std::string> device_proto_sig_to_name;
    std::map<std::string, std::string> cut_sig_to_name;

    auto ensure_device_subcell = [&](const PlacedDevice& dev,
                                     const std::string& parent_cell,
                                     std::string& out_cell_name) -> bool {
        // Canonical signature of the device's local shapes so identical devices share one PCell subcell.
        std::ostringstream sig;
        sig << dev.pcell_name << "|" << dev.device_name << "|" << dev.w_dbu << "|" << dev.l_dbu
            << "|" << dev.nf << "|";
        std::vector<StreamPolygon> polys;
        polys.reserve(dev.shapes.size());
        for (const auto& sh : dev.shapes) {
            LayerDatatype ld;
            if (!resolve_layer(sh.layer_purpose, parent_cell, dev.instance_id + "/" + sh.id, ld)) {
                return false;
            }
            RectDbu sr;
            if (!scale_rect(sh.bbox, parent_cell, dev.instance_id + "/" + sh.id, sr)) return false;
            polys.push_back(make_rect_polygon(ld.layer, ld.datatype, sr));
            sig << ld.layer << ":" << ld.datatype << ":" << sr.x1 << "," << sr.y1 << "," << sr.x2
                << "," << sr.y2 << ";";
        }
        const std::string key = sig.str();
        auto it = device_proto_sig_to_name.find(key);
        if (it != device_proto_sig_to_name.end()) {
            out_cell_name = it->second;
            return true;
        }
        const std::string hash8 = kr::input_sha256(key).substr(0, 8);
        const std::string base =
            sanitize_cell_token(dev.pcell_name.empty() ? dev.device_name : dev.pcell_name);
        out_cell_name = "PCELL_" + base + "_" + hash8;
        StreamCell dc;
        dc.name = out_cell_name;
        dc.polygons = std::move(polys);
        aux_cells[out_cell_name] = std::move(dc);
        device_proto_sig_to_name[key] = out_cell_name;
        return true;
    };

    auto ensure_cut_subcell = [&](const LayerDatatype& ld,
                                  std::int64_t cw,
                                  std::int64_t ch,
                                  std::string& out_cell_name) {
        std::ostringstream sig;
        sig << ld.layer << "_" << ld.datatype << "_" << cw << "x" << ch;
        const std::string key = sig.str();
        auto it = cut_sig_to_name.find(key);
        if (it != cut_sig_to_name.end()) {
            out_cell_name = it->second;
            return;
        }
        out_cell_name = "CUT_" + key;
        StreamCell cc;
        cc.name = out_cell_name;
        const std::int64_t hw = cw / 2;
        const std::int64_t hh = ch / 2;
        cc.polygons.push_back(make_rect_polygon(ld.layer, ld.datatype, {-hw, -hh, cw - hw, ch - hh}));
        aux_cells[out_cell_name] = std::move(cc);
        cut_sig_to_name[key] = out_cell_name;
    };

    for (const auto& cell : layout.cells) {
        if (options.prune_unreachable_cells && !reachable.contains(cell.name)) continue;

        StreamCell sc;
        sc.name = cell.name;

        // 6a. Cell shapes
        for (const auto& sh : cell.shapes) {
            LayerDatatype ld;
            if (!resolve_layer(sh.layer_purpose, cell.name, sh.id, ld)) continue;
            RectDbu sr;
            if (!scale_rect(sh.bbox, cell.name, sh.id, sr)) continue;
            sc.polygons.push_back(make_rect_polygon(ld.layer, ld.datatype, sr));
        }

        // 6b. Cell ports (geometry + text label)
        for (const auto& port : cell.ports) {
            LayerDatatype ld;
            if (!resolve_layer(port.layer_purpose, cell.name, "port:" + port.name, ld)) continue;
            RectDbu sr;
            if (!scale_rect(port.bbox, cell.name, "port:" + port.name, sr)) continue;
            sc.polygons.push_back(make_rect_polygon(ld.layer, ld.datatype, sr));
            if (options.emit_port_labels) {
                LayerDatatype tld;
                if (!resolve_text_layer(port.layer_purpose, cell.name, "port_label:" + port.name, tld)) {
                    continue;
                }
                const std::int64_t cx =
                    kr::analog_ic_layout::snap_to_grid((sr.x1 + sr.x2) / 2, dst_grid_step);
                const std::int64_t cy =
                    kr::analog_ic_layout::snap_to_grid((sr.y1 + sr.y2) / 2, dst_grid_step);
                StreamText txt;
                txt.layer = tld.layer;
                txt.texttype = tld.datatype;
                txt.text = port.name.empty() ? port.net : port.name;
                txt.transform.x_dbu = cx;
                txt.transform.y_dbu = cy;
                sc.texts.push_back(std::move(txt));
            }
        }

        // 6c. Placed devices
        for (const auto& dev : cell.devices) {
            std::int64_t tx = 0, ty = 0;
            if (!scale_and_check(dev.transform.x_dbu, cell.name, dev.instance_id, tx) ||
                !scale_and_check(dev.transform.y_dbu, cell.name, dev.instance_id, ty)) {
                continue;
            }
            if (options.emit_device_subcells && !dev.shapes.empty()) {
                std::string pcell_sub;
                if (ensure_device_subcell(dev, cell.name, pcell_sub)) {
                    TransformDbu scaled_tf = dev.transform;
                    scaled_tf.x_dbu = tx;
                    scaled_tf.y_dbu = ty;
                    sc.instances.push_back({pcell_sub, stream_transform_from_d4(scaled_tf)});
                }
            } else {
                for (const auto& sh : dev.shapes) {
                    LayerDatatype ld;
                    if (!resolve_layer(sh.layer_purpose, cell.name, dev.instance_id + "/" + sh.id, ld)) {
                        continue;
                    }
                    const RectDbu world = kr::analog_ic_layout::apply_transform(dev.transform, sh.bbox);
                    RectDbu sr;
                    if (!scale_rect(world, cell.name, dev.instance_id + "/" + sh.id, sr)) continue;
                    sc.polygons.push_back(make_rect_polygon(ld.layer, ld.datatype, sr));
                }
            }

            if (options.emit_terminal_labels) {
                for (const auto& term : dev.terminals) {
                    if (term.net.empty()) continue;
                    LayerDatatype tld;
                    if (!resolve_text_layer(term.layer_purpose, cell.name,
                                            dev.instance_id + "." + term.name, tld)) {
                        continue;
                    }
                    const RectDbu world =
                        kr::analog_ic_layout::apply_transform(dev.transform, term.bbox);
                    RectDbu sr;
                    if (!scale_rect(world, cell.name, dev.instance_id + "." + term.name, sr)) {
                        continue;
                    }
                    const std::int64_t cx =
                        kr::analog_ic_layout::snap_to_grid((sr.x1 + sr.x2) / 2, dst_grid_step);
                    const std::int64_t cy =
                        kr::analog_ic_layout::snap_to_grid((sr.y1 + sr.y2) / 2, dst_grid_step);
                    StreamText txt;
                    txt.layer = tld.layer;
                    txt.texttype = tld.datatype;
                    txt.text = term.net;
                    txt.transform.x_dbu = cx;
                    txt.transform.y_dbu = cy;
                    sc.texts.push_back(std::move(txt));
                }
            }
        }

        // 6d. Contacts & Vias (supports single cuts and AREF/OASIS repetition arrays)
        for (const auto& cv : cell.contacts_vias) {
            if (!cv.bottom_layer.empty()) {
                LayerDatatype bld;
                if (!resolve_layer(cv.bottom_layer, cell.name, cv.id + ":bottom", bld)) continue;
            }
            LayerDatatype cut_ld;
            bool mapped = false;
            if (cv.kind == ContactKind::Via) {
                const std::string key = "via" + to_lower_ascii(cv.bottom_layer.layer);
                auto cit = layer_tbl.cut_layer_map.find(key);
                if (cit != layer_tbl.cut_layer_map.end() && cit->second.valid()) {
                    cut_ld = cit->second;
                    mapped = true;
                }
            } else {
                auto cit = layer_tbl.cut_layer_map.find("contact");
                if (cit != layer_tbl.cut_layer_map.end() && cit->second.valid()) {
                    cut_ld = cit->second;
                    mapped = true;
                }
            }
            if (!mapped) {
                if (!resolve_layer(cv.top_layer, cell.name, cv.id + ":top", cut_ld)) continue;
            }
            if (cv.rows <= 0 || cv.cols <= 0 || cv.cut_width_dbu <= 0 || cv.cut_height_dbu <= 0) {
                out.findings.push_back({FindingCode::PrecisionOrOverflow, FindingSeverity::Error,
                                        cell.name, cv.id,
                                        "contact/via dimensions or array counts must be positive"});
                continue;
            }
            std::int64_t cx = 0, cy = 0, cw = 0, ch = 0, px = 0, py = 0;
            if (!scale_and_check(cv.center.x, cell.name, cv.id, cx) ||
                !scale_and_check(cv.center.y, cell.name, cv.id, cy) ||
                !scale_and_check(cv.cut_width_dbu, cell.name, cv.id, cw) ||
                !scale_and_check(cv.cut_height_dbu, cell.name, cv.id, ch)) {
                continue;
            }
            if ((cw % 2) != 0 || (ch % 2) != 0) {
                out.findings.push_back({FindingCode::PrecisionOrOverflow, FindingSeverity::Error,
                                        cell.name, cv.id,
                                        "contact/via cut width and height must be even DBU integers"});
                continue;
            }
            const std::int64_t hw = cw / 2;
            const std::int64_t hh = ch / 2;
            if (!check_grid_coord(hw, dst_grid_step, options.format) ||
                !check_grid_coord(hh, dst_grid_step, options.format)) {
                out.findings.push_back({FindingCode::PrecisionOrOverflow, FindingSeverity::Error,
                                        cell.name, cv.id,
                                        "contact/via half-cut dimension falls off manufacturing grid"});
                continue;
            }
            if (cv.rows == 1 && cv.cols == 1) {
                sc.polygons.push_back(
                    make_rect_polygon(cut_ld.layer, cut_ld.datatype,
                                      {cx - hw, cy - hh, cx + hw, cy + hh}));
            } else {
                if (cv.pitch_x_dbu <= 0 || cv.pitch_y_dbu <= 0 ||
                    !scale_and_check(cv.pitch_x_dbu, cell.name, cv.id + ":pitch_x", px) ||
                    !scale_and_check(cv.pitch_y_dbu, cell.name, cv.id + ":pitch_y", py)) {
                    out.findings.push_back({FindingCode::PrecisionOrOverflow, FindingSeverity::Error,
                                            cell.name, cv.id,
                                            "multi-cut contact/via requires positive on-grid pitch"});
                    continue;
                }
                const std::int64_t span_x = static_cast<std::int64_t>(cv.cols - 1) * px;
                const std::int64_t span_y = static_cast<std::int64_t>(cv.rows - 1) * py;
                if ((span_x % 2) != 0 || (span_y % 2) != 0) {
                    out.findings.push_back({FindingCode::PrecisionOrOverflow, FindingSeverity::Error,
                                            cell.name, cv.id,
                                            "contact/via array span center falls off integer DBU grid"});
                    continue;
                }
                const std::int64_t ox = cx - span_x / 2;
                const std::int64_t oy = cy - span_y / 2;
                if (!check_grid_coord(ox, dst_grid_step, options.format) ||
                    !check_grid_coord(oy, dst_grid_step, options.format)) {
                    out.findings.push_back({FindingCode::PrecisionOrOverflow, FindingSeverity::Error,
                                            cell.name, cv.id,
                                            "contact/via array origin falls off manufacturing grid"});
                    continue;
                }
                if (options.compact_contact_arrays) {
                    std::string cut_cell;
                    ensure_cut_subcell(cut_ld, cw, ch, cut_cell);
                    StreamArrayRef arr;
                    arr.cell_name = cut_cell;
                    arr.transform.x_dbu = ox;
                    arr.transform.y_dbu = oy;
                    arr.cols = cv.cols;
                    arr.rows = cv.rows;
                    arr.col_step_x_dbu = (cv.cols > 1) ? px : 0;
                    arr.col_step_y_dbu = 0;
                    arr.row_step_x_dbu = 0;
                    arr.row_step_y_dbu = (cv.rows > 1) ? py : 0;
                    sc.arrays.push_back(std::move(arr));
                } else {
                    for (int r = 0; r < cv.rows; ++r) {
                        for (int c = 0; c < cv.cols; ++c) {
                            const std::int64_t x = ox + static_cast<std::int64_t>(c) * px;
                            const std::int64_t y = oy + static_cast<std::int64_t>(r) * py;
                            sc.polygons.push_back(make_rect_polygon(
                                cut_ld.layer, cut_ld.datatype, {x - hw, y - hh, x + hw, y + hh}));
                        }
                    }
                }
            }
        }

        // 6e. Metal route segments -> PATH
        for (const auto& rt : cell.routes) {
            LayerDatatype ld;
            if (!resolve_layer(rt.layer_purpose, cell.name, rt.id, ld)) continue;
            std::int64_t x1 = 0, y1 = 0, x2 = 0, y2 = 0, w = 0;
            if (!scale_and_check(rt.p1.x, cell.name, rt.id, x1) ||
                !scale_and_check(rt.p1.y, cell.name, rt.id, y1) ||
                !scale_and_check(rt.p2.x, cell.name, rt.id, x2) ||
                !scale_and_check(rt.p2.y, cell.name, rt.id, y2) ||
                !scale_and_check(rt.width_dbu, cell.name, rt.id, w)) {
                continue;
            }
            if (w <= 0) {
                out.findings.push_back({FindingCode::PrecisionOrOverflow, FindingSeverity::Error,
                                        cell.name, rt.id, "route width must be positive"});
                continue;
            }
            if (options.format == StreamFormat::Oasis && (w % 2) != 0) {
                out.findings.push_back({FindingCode::PrecisionOrOverflow, FindingSeverity::Error,
                                        cell.name, rt.id,
                                        "OASIS route width must be an even integer DBU"});
                continue;
            }
            StreamPath path;
            path.layer = ld.layer;
            path.datatype = ld.datatype;
            path.width_dbu = w;
            path.end_type = PathEndType::HalfWidth;
            path.points = {{x1, y1}, {x2, y2}};
            sc.paths.push_back(std::move(path));
        }

        // 6f. Hierarchical subcell instances -> SREF
        for (const auto& sub : cell.subcells) {
            std::int64_t tx = 0, ty = 0;
            if (!scale_and_check(sub.transform.x_dbu, cell.name, sub.instance_id, tx) ||
                !scale_and_check(sub.transform.y_dbu, cell.name, sub.instance_id, ty)) {
                continue;
            }
            TransformDbu scaled_tf = sub.transform;
            scaled_tf.x_dbu = tx;
            scaled_tf.y_dbu = ty;
            sc.instances.push_back({sub.cell_name, stream_transform_from_d4(scaled_tf)});
        }

        lib.cells.push_back(std::move(sc));
    }

    for (auto& [_, ac] : aux_cells) {
        lib.cells.push_back(std::move(ac));
    }

    std::sort(lib.cells.begin(), lib.cells.end(),
              [](const StreamCell& a, const StreamCell& b) { return a.name < b.name; });

    if (!out.findings.empty()) return out;

    auto val = validate_stream_library(lib, options.format, dst_grid_step);
    if (!val.empty()) {
        out.findings = std::move(val);
        return out;
    }

    out.library = std::move(lib);
    out.ok = true;
    return out;
}

// ---------------------------------------------------------------------------
// Format detection & unified write/read
// ---------------------------------------------------------------------------

std::optional<StreamFormat> detect_stream_format(std::string_view bytes,
                                                 const std::filesystem::path& path_hint) {
    if (bytes.size() >= 13 && bytes.substr(0, 13) == "%SEMI-OASIS\r\n") {
        return StreamFormat::Oasis;
    }
    if (bytes.size() >= 4 &&
        static_cast<unsigned char>(bytes[0]) == 0x00 &&
        static_cast<unsigned char>(bytes[1]) == 0x06 &&
        static_cast<unsigned char>(bytes[2]) == 0x00 &&
        static_cast<unsigned char>(bytes[3]) == 0x02) {
        return StreamFormat::Gdsii;
    }
    const std::string ext = to_lower_ascii(path_hint.extension().string());
    if (ext == ".gds" || ext == ".gdsii" || ext == ".gds2") return StreamFormat::Gdsii;
    if (ext == ".oas" || ext == ".oasis") return StreamFormat::Oasis;
    return std::nullopt;
}

StreamWriteResult write_stream_bytes(const StreamLibrary& library,
                                     StreamFormat format,
                                     std::int64_t grid_step_dbu,
                                     bool oasis_use_crc32) {
    if (format == StreamFormat::Oasis) {
        return write_oasis_bytes(library, grid_step_dbu, oasis_use_crc32);
    }
    return write_gdsii_bytes(library, grid_step_dbu);
}

StreamReadResult read_stream_bytes(std::string_view bytes,
                                   std::optional<StreamFormat> expected_format) {
    const auto detected = detect_stream_format(bytes);
    if (expected_format.has_value()) {
        if (detected.has_value() && *detected != *expected_format) {
            StreamReadResult out;
            out.format = *expected_format;
            out.stream_bytes = bytes.size();
            out.stream_sha256 = kr::input_sha256(bytes);
            out.findings.push_back({FindingCode::FoundryFormatMismatch, FindingSeverity::Error, "",
                                    "format",
                                    std::string("expected ") +
                                        stream_format_label(*expected_format) + " stream, found " +
                                        stream_format_label(*detected)});
            return out;
        }
        return (*expected_format == StreamFormat::Oasis) ? read_oasis_bytes(bytes)
                                                         : read_gdsii_bytes(bytes);
    }
    if (!detected.has_value()) {
        StreamReadResult out;
        out.stream_bytes = bytes.size();
        out.stream_sha256 = kr::input_sha256(bytes);
        out.findings.push_back({FindingCode::CorruptedStream, FindingSeverity::Error, "", "magic",
                                "unable to detect GDSII or OASIS stream magic header"});
        return out;
    }
    return (*detected == StreamFormat::Oasis) ? read_oasis_bytes(bytes) : read_gdsii_bytes(bytes);
}

// ---------------------------------------------------------------------------
// Deterministic StreamLibrary comparison
// ---------------------------------------------------------------------------

StreamComparison compare_stream_libraries(const StreamLibrary& lhs, const StreamLibrary& rhs) {
    StreamComparison cmp;

    if (lhs.dbu_per_um != rhs.dbu_per_um) {
        cmp.differences.push_back("dbu_per_um mismatch: " + std::to_string(lhs.dbu_per_um) +
                                  " vs " + std::to_string(rhs.dbu_per_um));
    }
    if (std::fabs(lhs.user_unit_um - rhs.user_unit_um) > 1e-6) {
        cmp.differences.push_back("user_unit_um mismatch");
    }
    if (!lhs.top_cell.empty() && !rhs.top_cell.empty() && lhs.top_cell != rhs.top_cell) {
        cmp.differences.push_back("top_cell mismatch: " + lhs.top_cell + " vs " + rhs.top_cell);
    }

    std::map<std::string, const StreamCell*> lcells, rcells;
    for (const auto& c : lhs.cells) lcells[c.name] = &c;
    for (const auto& c : rhs.cells) rcells[c.name] = &c;

    for (const auto& [name, lc] : lcells) {
        auto rit = rcells.find(name);
        if (rit == rcells.end()) {
            cmp.differences.push_back("cell missing in rhs: " + name);
            continue;
        }
        const StreamCell* rc = rit->second;

        auto compare_multiset = [&](const std::string& kind,
                                    std::vector<std::string> a,
                                    std::vector<std::string> b) {
            std::sort(a.begin(), a.end());
            std::sort(b.begin(), b.end());
            if (a != b) {
                cmp.differences.push_back("cell '" + name + "' " + kind + " mismatch (" +
                                          std::to_string(a.size()) + " vs " +
                                          std::to_string(b.size()) + ")");
            }
        };

        std::vector<std::string> lp, rp;
        for (const auto& x : lc->polygons) lp.push_back(canonical_polygon_key(x));
        for (const auto& x : rc->polygons) rp.push_back(canonical_polygon_key(x));
        compare_multiset("polygons", std::move(lp), std::move(rp));

        std::vector<std::string> lpa, rpa;
        for (const auto& x : lc->paths) lpa.push_back(canonical_path_key(x));
        for (const auto& x : rc->paths) rpa.push_back(canonical_path_key(x));
        compare_multiset("paths", std::move(lpa), std::move(rpa));

        std::vector<std::string> lt, rt;
        for (const auto& x : lc->texts) lt.push_back(canonical_text_key(x));
        for (const auto& x : rc->texts) rt.push_back(canonical_text_key(x));
        compare_multiset("texts", std::move(lt), std::move(rt));

        std::vector<std::string> li, ri;
        for (const auto& x : lc->instances) li.push_back(canonical_instance_key(x));
        for (const auto& x : rc->instances) ri.push_back(canonical_instance_key(x));
        compare_multiset("instances", std::move(li), std::move(ri));

        std::vector<std::string> la, ra;
        for (const auto& x : lc->arrays) la.push_back(canonical_array_key(x));
        for (const auto& x : rc->arrays) ra.push_back(canonical_array_key(x));
        compare_multiset("arrays", std::move(la), std::move(ra));
    }

    for (const auto& [name, _] : rcells) {
        if (!lcells.contains(name)) {
            cmp.differences.push_back("extra cell in rhs: " + name);
        }
    }

    cmp.equivalent = cmp.differences.empty();
    return cmp;
}

// ---------------------------------------------------------------------------
// Full export + round-trip verification + cryptographic SHA-256 audit binding
// ---------------------------------------------------------------------------

StreamExportAndVerifyResult export_and_verify_layout_stream(const AnalogIcLayout& layout,
                                                            const kr::pdk::PdkRegistry& registry,
                                                            const StreamExportOptions& options) {
    StreamExportAndVerifyResult out;
    out.audit.format = options.format;

    const auto conv = layout_to_stream_library(layout, registry, options);
    out.audit.layout_sha256 = conv.layout_sha256;
    out.audit.schematic_revision_sha256 = layout.schematic_revision_sha256;
    out.audit.pdk_fingerprint_sha256 = conv.pdk_fingerprint_sha256;
    out.audit.redacted = conv.redacted;
    out.audit.pdk_id = conv.redacted ? "REDACTED" : layout.pdk_id;

    if (!conv.ok) {
        out.findings = conv.findings;
        return out;
    }

    const std::int64_t src_dbu = layout.dbu_per_um;
    const std::int64_t dst_dbu = conv.library.dbu_per_um;
    std::int64_t dst_grid = 1;
    (void)scale_coord_exact(layout.grid_step_dbu, src_dbu, dst_dbu, dst_grid);

    const auto wr = write_stream_bytes(conv.library, options.format, dst_grid, options.oasis_use_crc32);
    if (!wr.ok) {
        out.findings = wr.findings;
        return out;
    }

    out.emitted_library = conv.library;
    out.bytes = wr.bytes;

    if (options.verify_roundtrip) {
        const auto rd = read_stream_bytes(out.bytes, options.format);
        if (!rd.ok) {
            out.findings = rd.findings;
            return out;
        }
        if (rd.stream_sha256 != wr.stream_sha256) {
            out.findings.push_back({FindingCode::AuditBindingMismatch, FindingSeverity::Error, "",
                                    "stream_sha256", "readback stream SHA-256 diverged"});
            return out;
        }
        out.readback_library = rd.library;
        out.comparison = compare_stream_libraries(out.emitted_library, out.readback_library);
        if (!out.comparison.equivalent) {
            for (const auto& d : out.comparison.differences) {
                out.findings.push_back({FindingCode::VerificationMismatch, FindingSeverity::Error,
                                        out.emitted_library.top_cell, "roundtrip", d});
            }
            return out;
        }
    } else {
        out.comparison.equivalent = true;
    }

    out.audit.schema = std::string(kStreamAuditSchema);
    out.audit.format = options.format;
    out.audit.stream_sha256 = wr.stream_sha256;
    out.audit.stream_bytes = out.bytes.size();
    out.audit.library_name = out.emitted_library.name;
    out.audit.top_cell = out.emitted_library.top_cell;
    out.audit.dbu_per_um = out.emitted_library.dbu_per_um;
    out.audit.grid_step_dbu = dst_grid;
    out.audit.user_unit_um = out.emitted_library.user_unit_um;
    out.audit.stats = wr.stats;
    out.audit.verified = options.verify_roundtrip && out.comparison.equivalent;
    out.audit.audit_record_sha256 =
        kr::input_sha256(compute_audit_payload_json(out.audit, /*include_self_hash=*/false));

    out.ok = true;
    return out;
}

// ---------------------------------------------------------------------------
// File I/O
// ---------------------------------------------------------------------------

bool write_stream_file(const std::filesystem::path& path,
                       std::string_view bytes,
                       std::string* error_out) {
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
        if (ec) {
            if (error_out) *error_out = "failed to create parent directories: " + ec.message();
            return false;
        }
    }
    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        if (error_out) *error_out = "failed to open output stream file for writing: " + path.string();
        return false;
    }
    ofs.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    if (!ofs) {
        if (error_out) *error_out = "failed to write output stream bytes: " + path.string();
        return false;
    }
    return true;
}

StreamReadResult read_stream_file(const std::filesystem::path& path,
                                  std::optional<StreamFormat> expected_format) {
    std::string bytes;
    std::string err;
    if (!read_file_bytes(path, bytes, err)) {
        StreamReadResult out;
        out.findings.push_back({FindingCode::IoError, FindingSeverity::Error, "", path.string(), err});
        return out;
    }
    const auto fmt = expected_format.has_value() ? expected_format : detect_stream_format(bytes, path);
    return read_stream_bytes(bytes, fmt);
}

// ---------------------------------------------------------------------------
// Cryptographic Audit Record & Downstream DRC/LVS/PEX Binding
// ---------------------------------------------------------------------------

std::string serialize_audit_record_json(const StreamAuditRecord& record) {
    StreamAuditRecord copy = record;
    if (copy.audit_record_sha256.empty()) {
        copy.audit_record_sha256 =
            kr::input_sha256(compute_audit_payload_json(copy, /*include_self_hash=*/false));
    }
    return compute_audit_payload_json(copy, /*include_self_hash=*/true);
}

AuditParseResult parse_audit_record_json(std::string_view json_text) {
    AuditParseResult out;
    StrictJsonParser parser(json_text);
    JsonValue root;
    std::string perr;
    if (!parser.parse(root, perr) || root.kind != JsonValue::Kind::Object) {
        out.findings.push_back({FindingCode::SchemaInvalid, FindingSeverity::Error, "", "json",
                                "invalid JSON syntax for stream audit record: " + perr});
        return out;
    }
    StreamAuditRecord r;
    std::string fmt_str;
    const JsonValue* stats_v = get_field(root, "stats");
    const JsonValue* uu_v = get_field(root, "user_unit_um");

    if (!get_req_string(root, "schema", r.schema) || r.schema != kStreamAuditSchema ||
        !get_req_string(root, "format", fmt_str) ||
        !get_req_string(root, "stream_sha256", r.stream_sha256) ||
        !get_req_u64(root, "stream_bytes", r.stream_bytes) ||
        !get_req_string(root, "layout_sha256", r.layout_sha256) ||
        !get_req_string(root, "schematic_revision_sha256", r.schematic_revision_sha256) ||
        !get_req_string(root, "pdk_id", r.pdk_id) ||
        !get_req_string(root, "pdk_fingerprint_sha256", r.pdk_fingerprint_sha256) ||
        !get_req_bool(root, "redacted", r.redacted) ||
        !get_req_string(root, "library_name", r.library_name) ||
        !get_req_string(root, "top_cell", r.top_cell) ||
        !get_req_i64(root, "dbu_per_um", r.dbu_per_um) ||
        !get_req_i64(root, "grid_step_dbu", r.grid_step_dbu) ||
        !uu_v || uu_v->kind != JsonValue::Kind::Number ||
        !stats_v || stats_v->kind != JsonValue::Kind::Object ||
        !get_req_bool(root, "verified", r.verified) ||
        !get_opt_string(root, "stream_path", r.stream_path) ||
        !get_opt_string(root, "layout_path", r.layout_path) ||
        !get_req_string(root, "audit_record_sha256", r.audit_record_sha256)) {
        out.findings.push_back({FindingCode::SchemaInvalid, FindingSeverity::Error, "", "schema",
                                "stream audit JSON missing required fields or wrong types"});
        return out;
    }
    const auto fmt = parse_stream_format(fmt_str);
    if (!fmt.has_value()) {
        out.findings.push_back({FindingCode::SchemaInvalid, FindingSeverity::Error, "", "format",
                                "unknown stream format in audit record"});
        return out;
    }
    r.format = *fmt;
    r.user_unit_um = uu_v->num_val;

    std::uint64_t cc = 0, pc = 0, pac = 0, tc = 0, sc = 0, ac = 0;
    if (!get_req_u64(*stats_v, "cell_count", cc) ||
        !get_req_u64(*stats_v, "polygon_count", pc) ||
        !get_req_u64(*stats_v, "path_count", pac) ||
        !get_req_u64(*stats_v, "text_count", tc) ||
        !get_req_u64(*stats_v, "sref_count", sc) ||
        !get_req_u64(*stats_v, "aref_count", ac)) {
        out.findings.push_back({FindingCode::SchemaInvalid, FindingSeverity::Error, "", "stats",
                                "invalid stats block in stream audit record"});
        return out;
    }
    r.stats = {static_cast<std::size_t>(cc), static_cast<std::size_t>(pc),
               static_cast<std::size_t>(pac), static_cast<std::size_t>(tc),
               static_cast<std::size_t>(sc), static_cast<std::size_t>(ac)};

    if (!is_valid_sha256_hex(r.stream_sha256) || !is_valid_sha256_hex(r.audit_record_sha256)) {
        out.findings.push_back({FindingCode::AuditBindingMismatch, FindingSeverity::Error, "",
                                "sha256", "malformed SHA-256 hex digest in stream audit record"});
        return out;
    }

    const std::string recomputed =
        kr::input_sha256(compute_audit_payload_json(r, /*include_self_hash=*/false));
    if (recomputed != r.audit_record_sha256) {
        out.findings.push_back({FindingCode::AuditBindingMismatch, FindingSeverity::Error, "",
                                "audit_record_sha256",
                                "stream audit record digest mismatch (tampered audit record)"});
        return out;
    }

    out.record = std::move(r);
    out.ok = true;
    return out;
}

DownstreamAuditEnvelope bind_downstream_audit(const StreamAuditRecord& stream_audit,
                                              DownstreamStage stage,
                                              std::string_view checker_tool,
                                              std::string_view checker_version,
                                              std::string_view rule_deck_sha256,
                                              bool passed,
                                              std::string_view summary) {
    DownstreamAuditEnvelope env;
    env.schema = std::string(kDownstreamAuditSchema);
    env.stage = stage;
    env.stream_format = stream_audit.format;
    env.stream_sha256 = stream_audit.stream_sha256;
    env.stream_bytes = stream_audit.stream_bytes;
    env.audit_record_sha256 = stream_audit.audit_record_sha256.empty()
                                  ? kr::input_sha256(compute_audit_payload_json(stream_audit, false))
                                  : stream_audit.audit_record_sha256;
    env.layout_sha256 = stream_audit.layout_sha256;
    env.schematic_revision_sha256 = stream_audit.schematic_revision_sha256;
    env.pdk_id = stream_audit.pdk_id;
    env.pdk_fingerprint_sha256 = stream_audit.pdk_fingerprint_sha256;
    env.top_cell = stream_audit.top_cell;
    env.checker_tool = std::string(checker_tool);
    env.checker_version = std::string(checker_version);
    env.rule_deck_sha256 = std::string(rule_deck_sha256);
    env.passed = passed;
    env.summary = std::string(summary);
    env.stream_path = stream_audit.stream_path;
    env.envelope_sha256 =
        kr::input_sha256(compute_downstream_payload_json(env, /*include_self_hash=*/false));
    return env;
}

std::string serialize_downstream_audit_json(const DownstreamAuditEnvelope& envelope) {
    DownstreamAuditEnvelope copy = envelope;
    if (copy.envelope_sha256.empty()) {
        copy.envelope_sha256 =
            kr::input_sha256(compute_downstream_payload_json(copy, /*include_self_hash=*/false));
    }
    return compute_downstream_payload_json(copy, /*include_self_hash=*/true);
}

DownstreamAuditParseResult parse_downstream_audit_json(std::string_view json_text) {
    DownstreamAuditParseResult out;
    StrictJsonParser parser(json_text);
    JsonValue root;
    std::string perr;
    if (!parser.parse(root, perr) || root.kind != JsonValue::Kind::Object) {
        out.findings.push_back({FindingCode::SchemaInvalid, FindingSeverity::Error, "", "json",
                                "invalid JSON syntax for downstream audit envelope: " + perr});
        return out;
    }
    DownstreamAuditEnvelope e;
    std::string stage_s, fmt_s;
    if (!get_req_string(root, "schema", e.schema) || e.schema != kDownstreamAuditSchema ||
        !get_req_string(root, "stage", stage_s) ||
        !get_req_string(root, "stream_format", fmt_s) ||
        !get_req_string(root, "stream_sha256", e.stream_sha256) ||
        !get_req_u64(root, "stream_bytes", e.stream_bytes) ||
        !get_req_string(root, "audit_record_sha256", e.audit_record_sha256) ||
        !get_req_string(root, "layout_sha256", e.layout_sha256) ||
        !get_req_string(root, "schematic_revision_sha256", e.schematic_revision_sha256) ||
        !get_req_string(root, "pdk_id", e.pdk_id) ||
        !get_req_string(root, "pdk_fingerprint_sha256", e.pdk_fingerprint_sha256) ||
        !get_req_string(root, "top_cell", e.top_cell) ||
        !get_req_string(root, "checker_tool", e.checker_tool) ||
        !get_req_string(root, "checker_version", e.checker_version) ||
        !get_req_string(root, "rule_deck_sha256", e.rule_deck_sha256) ||
        !get_req_bool(root, "passed", e.passed) ||
        !get_req_string(root, "summary", e.summary) ||
        !get_opt_string(root, "stream_path", e.stream_path) ||
        !get_req_string(root, "envelope_sha256", e.envelope_sha256)) {
        out.findings.push_back({FindingCode::SchemaInvalid, FindingSeverity::Error, "", "schema",
                                "downstream audit envelope missing required fields"});
        return out;
    }
    const auto st = parse_downstream_stage(stage_s);
    const auto fmt = parse_stream_format(fmt_s);
    if (!st.has_value() || !fmt.has_value()) {
        out.findings.push_back({FindingCode::SchemaInvalid, FindingSeverity::Error, "", "stage",
                                "invalid stage or stream_format in downstream audit envelope"});
        return out;
    }
    e.stage = *st;
    e.stream_format = *fmt;
    if (!is_valid_sha256_hex(e.stream_sha256) || !is_valid_sha256_hex(e.envelope_sha256)) {
        out.findings.push_back({FindingCode::AuditBindingMismatch, FindingSeverity::Error, "",
                                "sha256", "malformed SHA-256 digest in downstream audit envelope"});
        return out;
    }
    const std::string recomputed =
        kr::input_sha256(compute_downstream_payload_json(e, /*include_self_hash=*/false));
    if (recomputed != e.envelope_sha256) {
        out.findings.push_back({FindingCode::AuditBindingMismatch, FindingSeverity::Error, "",
                                "envelope_sha256",
                                "downstream audit envelope digest mismatch (tampered envelope)"});
        return out;
    }
    out.envelope = std::move(e);
    out.ok = true;
    return out;
}

AuditVerifyResult verify_stream_audit_binding(const StreamAuditRecord& record,
                                              std::string_view stream_bytes) {
    AuditVerifyResult out;
    out.format = record.format;
    out.expected_stream_sha256 = record.stream_sha256;
    out.actual_stream_sha256 = kr::input_sha256(stream_bytes);
    out.stream_bytes = stream_bytes.size();
    out.top_cell = record.top_cell;

    if (!is_valid_sha256_hex(record.stream_sha256)) {
        out.findings.push_back({FindingCode::AuditBindingMismatch, FindingSeverity::Error, "",
                                "stream_sha256", "audit record has invalid stream_sha256"});
        return out;
    }
    if (out.actual_stream_sha256 != record.stream_sha256 ||
        stream_bytes.size() != record.stream_bytes) {
        out.findings.push_back({FindingCode::AuditBindingMismatch, FindingSeverity::Error, "",
                                "stream_sha256",
                                "stream bytes do not match audit record stream_sha256"});
        return out;
    }
    const std::string expected_self =
        kr::input_sha256(compute_audit_payload_json(record, /*include_self_hash=*/false));
    if (!record.audit_record_sha256.empty() && record.audit_record_sha256 != expected_self) {
        out.findings.push_back({FindingCode::AuditBindingMismatch, FindingSeverity::Error, "",
                                "audit_record_sha256",
                                "stream audit record internal digest mismatch"});
        return out;
    }

    const auto rd = read_stream_bytes(stream_bytes, record.format);
    if (!rd.ok) {
        out.findings = rd.findings;
        return out;
    }
    out.stats = rd.stats;
    if (rd.stats != record.stats) {
        out.findings.push_back({FindingCode::VerificationMismatch, FindingSeverity::Error,
                                record.top_cell, "stats",
                                "parsed stream element counts disagree with audit record"});
        return out;
    }
    out.valid = true;
    return out;
}

AuditVerifyResult verify_downstream_audit_binding(const DownstreamAuditEnvelope& envelope,
                                                  std::string_view stream_bytes,
                                                  const StreamAuditRecord* expected_stream_audit) {
    AuditVerifyResult out;
    out.format = envelope.stream_format;
    out.expected_stream_sha256 = envelope.stream_sha256;
    out.actual_stream_sha256 = kr::input_sha256(stream_bytes);
    out.stream_bytes = stream_bytes.size();
    out.top_cell = envelope.top_cell;

    const std::string recomputed_env =
        kr::input_sha256(compute_downstream_payload_json(envelope, /*include_self_hash=*/false));
    if (!envelope.envelope_sha256.empty() && recomputed_env != envelope.envelope_sha256) {
        out.findings.push_back({FindingCode::AuditBindingMismatch, FindingSeverity::Error, "",
                                "envelope_sha256", "downstream audit envelope was tampered"});
        return out;
    }
    if (out.actual_stream_sha256 != envelope.stream_sha256 ||
        stream_bytes.size() != envelope.stream_bytes) {
        out.findings.push_back({FindingCode::AuditBindingMismatch, FindingSeverity::Error, "",
                                "stream_sha256",
                                "downstream audit stream_sha256 does not match exported stream bytes"});
        return out;
    }
    if (expected_stream_audit != nullptr) {
        if (envelope.stream_sha256 != expected_stream_audit->stream_sha256 ||
            envelope.audit_record_sha256 != expected_stream_audit->audit_record_sha256 ||
            envelope.layout_sha256 != expected_stream_audit->layout_sha256 ||
            envelope.top_cell != expected_stream_audit->top_cell ||
            envelope.stream_format != expected_stream_audit->format) {
            out.findings.push_back({FindingCode::AuditBindingMismatch, FindingSeverity::Error, "",
                                    "audit_record_sha256",
                                    "downstream audit envelope disagrees with bound stream audit record"});
            return out;
        }
    }

    const auto rd = read_stream_bytes(stream_bytes, envelope.stream_format);
    if (!rd.ok) {
        out.findings = rd.findings;
        return out;
    }
    out.stats = rd.stats;
    out.valid = true;
    return out;
}

// ---------------------------------------------------------------------------
// JSON serialization methods on result structs
// ---------------------------------------------------------------------------

bool StreamWriteResult::has_finding(FindingCode code) const {
    return std::any_of(findings.begin(), findings.end(),
                       [code](const StreamFinding& f) { return f.code == code; });
}

std::string StreamWriteResult::json() const {
    std::ostringstream oss;
    oss << "{\"ok\":" << (ok ? "true" : "false")
        << ",\"format\":" << json_str(stream_format_label(format))
        << ",\"stream_sha256\":" << json_str(stream_sha256)
        << ",\"stream_bytes\":" << bytes.size()
        << ",\"stats\":";
    write_stats_json(oss, stats);
    oss << ",\"findings\":";
    write_findings_json(oss, findings);
    oss << "}";
    return oss.str();
}

bool StreamReadResult::has_finding(FindingCode code) const {
    return std::any_of(findings.begin(), findings.end(),
                       [code](const StreamFinding& f) { return f.code == code; });
}

std::string StreamReadResult::json() const {
    std::ostringstream oss;
    oss << "{\"ok\":" << (ok ? "true" : "false")
        << ",\"format\":" << json_str(stream_format_label(format))
        << ",\"stream_sha256\":" << json_str(stream_sha256)
        << ",\"stream_bytes\":" << stream_bytes
        << ",\"top_cell\":" << json_str(library.top_cell)
        << ",\"dbu_per_um\":" << library.dbu_per_um
        << ",\"user_unit_um\":" << json_double(library.user_unit_um)
        << ",\"stats\":";
    write_stats_json(oss, stats);
    oss << ",\"findings\":";
    write_findings_json(oss, findings);
    oss << "}";
    return oss.str();
}

std::string StreamComparison::json() const {
    std::ostringstream oss;
    oss << "{\"equivalent\":" << (equivalent ? "true" : "false") << ",\"differences\":[";
    for (std::size_t i = 0; i < differences.size(); ++i) {
        if (i > 0) oss << ",";
        oss << json_str(differences[i]);
    }
    oss << "]}";
    return oss.str();
}

std::string StreamAuditRecord::json() const {
    return serialize_audit_record_json(*this);
}

std::string DownstreamAuditEnvelope::json() const {
    return serialize_downstream_audit_json(*this);
}

bool StreamExportAndVerifyResult::has_finding(FindingCode code) const {
    return std::any_of(findings.begin(), findings.end(),
                       [code](const StreamFinding& f) { return f.code == code; });
}

std::string StreamExportAndVerifyResult::json() const {
    std::ostringstream oss;
    oss << "{\"ok\":" << (ok ? "true" : "false")
        << ",\"audit\":" << audit.json()
        << ",\"comparison\":" << comparison.json()
        << ",\"findings\":";
    write_findings_json(oss, findings);
    oss << "}";
    return oss.str();
}

bool AuditVerifyResult::has_finding(FindingCode code) const {
    return std::any_of(findings.begin(), findings.end(),
                       [code](const StreamFinding& f) { return f.code == code; });
}

std::string AuditVerifyResult::json() const {
    std::ostringstream oss;
    oss << "{\"valid\":" << (valid ? "true" : "false")
        << ",\"format\":"
        << (format.has_value() ? json_str(stream_format_label(*format)) : "null")
        << ",\"actual_stream_sha256\":" << json_str(actual_stream_sha256)
        << ",\"expected_stream_sha256\":" << json_str(expected_stream_sha256)
        << ",\"stream_bytes\":" << stream_bytes
        << ",\"top_cell\":" << json_str(top_cell)
        << ",\"stats\":";
    write_stats_json(oss, stats);
    oss << ",\"findings\":";
    write_findings_json(oss, findings);
    oss << "}";
    return oss.str();
}

// ---------------------------------------------------------------------------
// Standalone offline CLI entrypoints (--export-ic-stream & --verify-ic-stream)
// ---------------------------------------------------------------------------

StreamExportAndVerifyResult export_stream_job_file(const std::filesystem::path& job_or_layout_path) {
    StreamExportAndVerifyResult out;
    std::string text;
    std::string io_err;
    if (!read_file_bytes(job_or_layout_path, text, io_err)) {
        out.findings.push_back({FindingCode::IoError, FindingSeverity::Error, "",
                                job_or_layout_path.string(), io_err});
        return out;
    }

    StrictJsonParser parser(text);
    JsonValue root;
    std::string perr;
    if (!parser.parse(root, perr) || root.kind != JsonValue::Kind::Object) {
        out.findings.push_back({FindingCode::SchemaInvalid, FindingSeverity::Error, "", "json",
                                "failed to parse JSON input: " + perr});
        return out;
    }

    const std::filesystem::path base_dir = job_or_layout_path.parent_path();
    std::string schema;
    (void)get_req_string(root, "schema", schema);

    std::filesystem::path layout_path;
    std::string pdk_override;
    std::string output_stream_rel;
    std::string output_audit_rel;
    StreamExportOptions opts;

    if (schema == kStreamJobSchema) {
        std::string layout_rel;
        std::string fmt_s = "gdsii";
        std::string req_fmt_s;
        if (!get_req_string(root, "layout_path", layout_rel) || layout_rel.empty()) {
            out.findings.push_back({FindingCode::SchemaInvalid, FindingSeverity::Error, "",
                                    "layout_path", "kr.ic-stream-job.v1 requires local layout_path"});
            return out;
        }
        if (has_remote_scheme(layout_rel)) {
            out.findings.push_back({FindingCode::SchemaInvalid, FindingSeverity::Error, "",
                                    "layout_path", "remote URI rejected for layout_path"});
            return out;
        }
        (void)get_opt_string(root, "pdk_manifest", pdk_override);
        (void)get_opt_string(root, "format", fmt_s);
        (void)get_opt_string(root, "required_format", req_fmt_s);
        (void)get_opt_string(root, "top_cell", opts.top_cell_override);
        (void)get_opt_string(root, "output_path", output_stream_rel);
        (void)get_opt_string(root, "audit_output_path", output_audit_rel);

        const auto fmt = parse_stream_format(fmt_s);
        if (!fmt.has_value()) {
            out.findings.push_back({FindingCode::SchemaInvalid, FindingSeverity::Error, "",
                                    "format", "unsupported stream format: " + fmt_s});
            return out;
        }
        opts.format = *fmt;
        if (!req_fmt_s.empty()) {
            const auto rfmt = parse_stream_format(req_fmt_s);
            if (!rfmt.has_value()) {
                out.findings.push_back({FindingCode::SchemaInvalid, FindingSeverity::Error, "",
                                        "required_format",
                                        "unsupported required_format: " + req_fmt_s});
                return out;
            }
            opts.required_format = *rfmt;
        }
        if (const JsonValue* td = get_field(root, "target_dbu_per_um")) {
            if (td->kind != JsonValue::Kind::Number || !td->is_int || td->int_val <= 0) {
                out.findings.push_back({FindingCode::PrecisionOrOverflow, FindingSeverity::Error, "",
                                        "target_dbu_per_um",
                                        "target_dbu_per_um must be a positive integer"});
                return out;
            }
            opts.target_dbu_per_um = static_cast<std::int64_t>(td->int_val);
        }
        if (const JsonValue* ed = get_field(root, "emit_device_subcells")) {
            if (ed->kind == JsonValue::Kind::Bool) opts.emit_device_subcells = ed->bool_val;
        }
        if (const JsonValue* rt = get_field(root, "require_tapeout_stage")) {
            if (rt->kind == JsonValue::Kind::Bool) opts.require_tapeout_stage = rt->bool_val;
        }
        if (const JsonValue* oc = get_field(root, "oasis_use_crc32")) {
            if (oc->kind == JsonValue::Kind::Bool) opts.oasis_use_crc32 = oc->bool_val;
        }
        layout_path = base_dir / layout_rel;
    } else if (schema == kr::analog_ic_layout::kLayoutSchema) {
        layout_path = job_or_layout_path;
    } else {
        out.findings.push_back({FindingCode::SchemaInvalid, FindingSeverity::Error, "", "schema",
                                "expected kr.ic-stream-job.v1 or kr.analog-ic-layout.v1"});
        return out;
    }

    const auto lay_parsed = kr::analog_ic_layout::read_layout_file(layout_path);
    if (!lay_parsed.ok) {
        out.findings.push_back({FindingCode::SchemaInvalid, FindingSeverity::Error, "",
                                layout_path.string(), "failed to parse local analog IC layout JSON"});
        return out;
    }

    const std::string pdk_rel =
        pdk_override.empty() ? lay_parsed.layout.pdk_manifest : pdk_override;
    if (pdk_rel.empty() || has_remote_scheme(pdk_rel)) {
        out.findings.push_back({FindingCode::PdkUnavailable, FindingSeverity::Error, "",
                                "pdk_manifest",
                                "valid local pdk_manifest path is required for stream export"});
        return out;
    }

    kr::pdk::PdkRegistry reg;
    const std::filesystem::path pdk_base =
        pdk_override.empty() ? layout_path.parent_path() : base_dir;
    (void)reg.register_pdk(pdk_base / pdk_rel);

    out = export_and_verify_layout_stream(lay_parsed.layout, reg, opts);
    if (!out.ok) return out;

    if (!output_stream_rel.empty()) {
        if (has_remote_scheme(output_stream_rel)) {
            out.ok = false;
            out.findings.push_back({FindingCode::IoError, FindingSeverity::Error, "", "output_path",
                                    "remote URI rejected for output_path"});
            return out;
        }
        const std::filesystem::path out_file = base_dir / output_stream_rel;
        std::string werr;
        if (!write_stream_file(out_file, out.bytes, &werr)) {
            out.ok = false;
            out.findings.push_back({FindingCode::IoError, FindingSeverity::Error, "", "output_path",
                                    werr});
            return out;
        }
        out.audit.stream_path = output_stream_rel;
        out.audit.layout_path = layout_path.filename().string();
        out.audit.audit_record_sha256 =
            kr::input_sha256(compute_audit_payload_json(out.audit, /*include_self_hash=*/false));
    }

    if (!output_audit_rel.empty()) {
        if (has_remote_scheme(output_audit_rel)) {
            out.ok = false;
            out.findings.push_back({FindingCode::IoError, FindingSeverity::Error, "",
                                    "audit_output_path",
                                    "remote URI rejected for audit_output_path"});
            return out;
        }
        const std::filesystem::path audit_file = base_dir / output_audit_rel;
        std::string werr;
        if (!write_stream_file(audit_file, out.audit.json() + "\n", &werr)) {
            out.ok = false;
            out.findings.push_back({FindingCode::IoError, FindingSeverity::Error, "",
                                    "audit_output_path", werr});
            return out;
        }
    }

    return out;
}

AuditVerifyResult verify_stream_path(const std::filesystem::path& stream_or_audit_path) {
    AuditVerifyResult out;
    std::string bytes;
    std::string io_err;
    if (!read_file_bytes(stream_or_audit_path, bytes, io_err)) {
        out.findings.push_back({FindingCode::IoError, FindingSeverity::Error, "",
                                stream_or_audit_path.string(), io_err});
        return out;
    }

    // Detect if this is a JSON audit / downstream envelope vs raw binary GDSII/OASIS stream.
    const std::string ext = to_lower_ascii(stream_or_audit_path.extension().string());
    if (ext == ".json" || (!bytes.empty() && bytes.front() == '{')) {
        StrictJsonParser parser(bytes);
        JsonValue root;
        std::string perr;
        if (!parser.parse(root, perr) || root.kind != JsonValue::Kind::Object) {
            out.findings.push_back({FindingCode::SchemaInvalid, FindingSeverity::Error, "", "json",
                                    "invalid JSON audit file: " + perr});
            return out;
        }
        std::string schema;
        (void)get_req_string(root, "schema", schema);
        const std::filesystem::path base_dir = stream_or_audit_path.parent_path();

        if (schema == kStreamAuditSchema) {
            const auto ap = parse_audit_record_json(bytes);
            if (!ap.ok) {
                out.findings = ap.findings;
                return out;
            }
            if (ap.record.stream_path.empty() || has_remote_scheme(ap.record.stream_path)) {
                out.findings.push_back({FindingCode::AuditBindingMismatch, FindingSeverity::Error,
                                        "", "stream_path",
                                        "audit record requires a local stream_path for file verification"});
                return out;
            }
            std::string sbytes;
            std::string serr;
            if (!read_file_bytes(base_dir / ap.record.stream_path, sbytes, serr)) {
                out.findings.push_back({FindingCode::IoError, FindingSeverity::Error, "",
                                        ap.record.stream_path, serr});
                return out;
            }
            return verify_stream_audit_binding(ap.record, sbytes);
        }

        if (schema == kDownstreamAuditSchema) {
            const auto dp = parse_downstream_audit_json(bytes);
            if (!dp.ok) {
                out.findings = dp.findings;
                return out;
            }
            if (dp.envelope.stream_path.empty() || has_remote_scheme(dp.envelope.stream_path)) {
                out.findings.push_back({FindingCode::AuditBindingMismatch, FindingSeverity::Error,
                                        "", "stream_path",
                                        "downstream audit envelope requires local stream_path"});
                return out;
            }
            std::string sbytes;
            std::string serr;
            if (!read_file_bytes(base_dir / dp.envelope.stream_path, sbytes, serr)) {
                out.findings.push_back({FindingCode::IoError, FindingSeverity::Error, "",
                                        dp.envelope.stream_path, serr});
                return out;
            }
            return verify_downstream_audit_binding(dp.envelope, sbytes);
        }

        out.findings.push_back({FindingCode::SchemaInvalid, FindingSeverity::Error, "", "schema",
                                "unrecognized audit JSON schema"});
        return out;
    }

    // Raw binary GDSII or OASIS stream file
    const auto fmt = detect_stream_format(bytes, stream_or_audit_path);
    const auto rd = read_stream_bytes(bytes, fmt);
    out.format = fmt;
    out.actual_stream_sha256 = rd.stream_sha256;
    out.expected_stream_sha256 = rd.stream_sha256;
    out.stream_bytes = rd.stream_bytes;
    out.top_cell = rd.library.top_cell;
    out.stats = rd.stats;
    out.findings = rd.findings;
    out.valid = rd.ok;
    return out;
}

}  // namespace kr::ic_stream
