// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/pdk_registry.hpp"

#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <set>
#include <sstream>
#include <system_error>

namespace kr::pdk {
namespace {

using kr::detail::JsonValue;
using kr::detail::StrictJsonParser;

constexpr std::array<DesignStage, 7> kAllStages = {
    DesignStage::Schematic, DesignStage::Simulation, DesignStage::Layout,
    DesignStage::Drc,       DesignStage::Lvs,        DesignStage::Pex,
    DesignStage::Tapeout,
};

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

std::string json_string(std::string_view s) {
    return "\"" + json_escape(s) + "\"";
}

std::string format_double(double v) {
    if (!std::isfinite(v)) return "0";
    if (v == 0.0) return "0";
    std::ostringstream oss;
    oss << std::setprecision(12) << v;
    return oss.str();
}

bool is_lowercase_sha256_hex(std::string_view s) {
    if (s.size() != 64) return false;
    for (char c : s) {
        const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
        if (!ok) return false;
    }
    return true;
}

bool is_valid_ic_unit(std::string_view u) {
    return u == "nm" || u == "um" || u == "dbu";
}

bool is_integer_multiple(double value, double step) {
    if (!std::isfinite(value) || !std::isfinite(step) || value <= 0.0 || step <= 0.0) return false;
    const double ratio = value / step;
    if (!std::isfinite(ratio) || ratio < 1.0 - 1e-6) return false;
    return std::abs(ratio - std::round(ratio)) <= 1e-6;
}

bool has_remote_scheme(std::string_view p) {
    if (p.find("://") != std::string_view::npos) return true;
    const auto colon = p.find(':');
    if (colon != std::string_view::npos && colon >= 2) {
        std::string scheme;
        scheme.reserve(colon);
        for (std::size_t i = 0; i < colon; ++i) {
            scheme.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(p[i]))));
        }
        if (scheme == "http" || scheme == "https" || scheme == "ftp" || scheme == "ftps" ||
            scheme == "s3" || scheme == "gs" || scheme == "ssh" || scheme == "file" ||
            scheme == "smb" || scheme == "nfs" || scheme == "git") {
            return true;
        }
    }
    return false;
}

enum class PathSafety {
    Ok,
    Remote,
    Traversal,
};

PathSafety check_relative_asset_path(std::string_view p) {
    if (p.empty()) return PathSafety::Traversal;
    if (has_remote_scheme(p)) return PathSafety::Remote;
    if (p.find('\0') != std::string_view::npos) return PathSafety::Traversal;
    if (p.find('\\') != std::string_view::npos) return PathSafety::Traversal;
    if (p.front() == '/' || p.back() == '/') return PathSafety::Traversal;
    // Reject Windows drive prefix like "C:/..."
    if (p.size() >= 2 && std::isalpha(static_cast<unsigned char>(p[0])) && p[1] == ':') {
        return PathSafety::Traversal;
    }

    std::size_t start = 0;
    while (start <= p.size()) {
        const auto slash = p.find('/', start);
        const auto seg = (slash == std::string_view::npos)
                             ? p.substr(start)
                             : p.substr(start, slash - start);
        if (seg.empty() || seg == "." || seg == "..") return PathSafety::Traversal;
        if (slash == std::string_view::npos) break;
        start = slash + 1;
    }
    return PathSafety::Ok;
}

bool read_bounded_file(const std::filesystem::path& path, std::uint64_t max_bytes,
                       std::string& out_bytes, std::string& out_error) {
    std::error_code ec;
    const auto st = std::filesystem::status(path, ec);
    if (ec || !std::filesystem::exists(st)) {
        out_error = "file does not exist";
        return false;
    }
    if (!std::filesystem::is_regular_file(st)) {
        out_error = "path is not a regular file";
        return false;
    }
    const auto sz = std::filesystem::file_size(path, ec);
    if (ec) {
        out_error = "unable to stat file size";
        return false;
    }
    if (sz > max_bytes) {
        out_error = "file exceeds maximum size limit";
        return false;
    }
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) {
        out_error = "unable to open file";
        return false;
    }
    out_bytes.resize(static_cast<std::size_t>(sz));
    if (sz > 0) {
        ifs.read(out_bytes.data(), static_cast<std::streamsize>(sz));
        if (!ifs || static_cast<std::uint64_t>(ifs.gcount()) != sz) {
            out_error = "short read on file";
            return false;
        }
    }
    return true;
}

bool path_has_symlink_under_root(const std::filesystem::path& root,
                                 const std::filesystem::path& rel_path) {
    std::error_code ec;
    std::filesystem::path cur = root;
    for (const auto& part : rel_path) {
        cur /= part;
        const auto st = std::filesystem::symlink_status(cur, ec);
        if (ec) return false;
        if (std::filesystem::is_symlink(st)) return true;
    }
    return false;
}

bool is_within_root(const std::filesystem::path& root, const std::filesystem::path& target) {
    std::error_code ec1, ec2;
    const auto canon_root = std::filesystem::weakly_canonical(root, ec1);
    const auto canon_target = std::filesystem::weakly_canonical(target, ec2);
    if (ec1 || ec2) return false;
    auto rit = canon_root.begin();
    auto tit = canon_target.begin();
    for (; rit != canon_root.end(); ++rit, ++tit) {
        if (tit == canon_target.end() || *rit != *tit) return false;
    }
    return tit != canon_target.end();
}

std::optional<int> parse_metal_count_from_stack(std::string_view stack) {
    // Recognizes standard foundry stack codes such as "1P5M", "1p6m", "2P4M_1TM", "1P8M1RDL".
    std::string up;
    up.reserve(stack.size());
    for (char c : stack) up.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));

    for (std::size_t i = 0; i < up.size(); ++i) {
        if (up[i] != 'P') continue;
        // Must have at least one digit before 'P'
        if (i == 0 || !std::isdigit(static_cast<unsigned char>(up[i - 1]))) continue;
        std::size_t j = i + 1;
        while (j < up.size() && std::isdigit(static_cast<unsigned char>(up[j]))) ++j;
        if (j > i + 1 && j < up.size() && up[j] == 'M') {
            int metals = 0;
            const auto res = std::from_chars(up.data() + i + 1, up.data() + j, metals);
            if (res.ec == std::errc{} && metals > 0) return metals;
        }
    }
    return std::nullopt;
}

struct ParsedVersion {
    std::vector<std::uint64_t> core;
    std::string prerelease;
};

std::optional<ParsedVersion> parse_semver(std::string_view v) {
    if (v.empty()) return std::nullopt;
    // Drop optional +build metadata.
    const auto plus = v.find('+');
    if (plus != std::string_view::npos) {
        if (plus + 1 == v.size()) return std::nullopt;
        v = v.substr(0, plus);
    }
    ParsedVersion out;
    const auto dash = v.find('-');
    std::string_view core_part = v;
    if (dash != std::string_view::npos) {
        if (dash + 1 == v.size()) return std::nullopt;
        out.prerelease = std::string(v.substr(dash + 1));
        core_part = v.substr(0, dash);
    }
    if (core_part.empty()) return std::nullopt;
    std::size_t pos = 0;
    while (pos <= core_part.size()) {
        const auto dot = core_part.find('.', pos);
        const auto seg = (dot == std::string_view::npos)
                             ? core_part.substr(pos)
                             : core_part.substr(pos, dot - pos);
        if (seg.empty()) return std::nullopt;
        for (char c : seg) {
            if (!std::isdigit(static_cast<unsigned char>(c))) return std::nullopt;
        }
        std::uint64_t val = 0;
        const auto res = std::from_chars(seg.data(), seg.data() + seg.size(), val);
        if (res.ec != std::errc{} || res.ptr != seg.data() + seg.size()) return std::nullopt;
        out.core.push_back(val);
        if (dot == std::string_view::npos) break;
        pos = dot + 1;
    }
    if (out.core.empty()) return std::nullopt;
    return out;
}

const JsonValue* find_field(const JsonValue& obj, const std::string& key) {
    if (obj.kind != JsonValue::Kind::Object) return nullptr;
    const auto it = obj.obj_val.find(key);
    return (it == obj.obj_val.end()) ? nullptr : &it->second;
}

bool get_required_string(const JsonValue& obj, const std::string& key, std::string& out,
                         std::string& err) {
    const auto* v = find_field(obj, key);
    if (!v || v->kind != JsonValue::Kind::String || v->str_val.empty()) {
        err = "missing or invalid non-empty string field '" + key + "'";
        return false;
    }
    out = v->str_val;
    return true;
}

bool get_optional_string(const JsonValue& obj, const std::string& key, std::string& out,
                         std::string& err) {
    const auto* v = find_field(obj, key);
    if (!v) return true;
    if (v->kind != JsonValue::Kind::String) {
        err = "field '" + key + "' must be a string";
        return false;
    }
    out = v->str_val;
    return true;
}

bool get_string_array(const JsonValue& obj, const std::string& key, std::vector<std::string>& out,
                      bool required, std::string& err) {
    const auto* v = find_field(obj, key);
    if (!v) {
        if (required) {
            err = "missing required array field '" + key + "'";
            return false;
        }
        return true;
    }
    if (v->kind != JsonValue::Kind::Array) {
        err = "field '" + key + "' must be an array";
        return false;
    }
    out.clear();
    out.reserve(v->arr_val.size());
    for (const auto& elem : v->arr_val) {
        if (elem.kind != JsonValue::Kind::String || elem.str_val.empty()) {
            err = "field '" + key + "' elements must be non-empty strings";
            return false;
        }
        out.push_back(elem.str_val);
    }
    return true;
}

bool check_allowed_keys(const JsonValue& obj, const std::set<std::string>& allowed,
                        std::string_view context, std::string& err) {
    if (obj.kind != JsonValue::Kind::Object) {
        err = std::string(context) + " must be a JSON object";
        return false;
    }
    for (const auto& [k, _] : obj.obj_val) {
        if (!allowed.contains(k)) {
            err = "unknown field '" + k + "' in " + std::string(context);
            return false;
        }
    }
    return true;
}

std::string make_redacted_handle(std::size_t index) {
    std::ostringstream oss;
    oss << "[REDACTED:asset-" << std::setw(4) << std::setfill('0') << index << "]";
    return oss.str();
}

void add_reason(std::map<DesignStage, std::set<std::string>>& reasons, DesignStage stage,
                std::string reason) {
    reasons[stage].insert(std::move(reason));
}

void add_reason_all(std::map<DesignStage, std::set<std::string>>& reasons,
                    const std::string& reason) {
    for (DesignStage s : kAllStages) reasons[s].insert(reason);
}

DesignStage stage_for_rule_deck(RuleDeckKind kind) {
    switch (kind) {
        case RuleDeckKind::Drc:
        case RuleDeckKind::Antenna:
        case RuleDeckKind::Density:
            return DesignStage::Drc;
        case RuleDeckKind::Lvs:
            return DesignStage::Lvs;
        case RuleDeckKind::Pex:
            return DesignStage::Pex;
    }
    return DesignStage::Drc;
}

std::string serialize_public_manifest(const PdkManifest& m,
                                      const std::set<std::string>& public_asset_ids) {
    std::ostringstream oss;
    oss << "{\n";
    oss << "  \"schema\": " << json_string(m.identity.schema_version) << ",\n";
    oss << "  \"pdk_id\": " << json_string(m.identity.pdk_id) << ",\n";
    oss << "  \"foundry\": " << json_string(m.identity.foundry) << ",\n";
    oss << "  \"process\": " << json_string(m.identity.process) << ",\n";
    oss << "  \"revision\": " << json_string(m.identity.revision) << ",\n";
    oss << "  \"metal_stack\": " << json_string(m.identity.metal_stack) << ",\n";
    oss << "  \"permitted_use\": " << json_string(permitted_use_label(m.permitted_use)) << ",\n";
    oss << "  \"confidentiality\": " << json_string(confidentiality_label(m.confidentiality)) << ",\n";
    oss << "  \"local_only\": " << (m.local_only ? "true" : "false") << ",\n";
    if (!m.license_id.empty()) {
        oss << "  \"license_id\": " << json_string(m.license_id) << ",\n";
    }
    if (!m.notice.empty()) {
        oss << "  \"notice\": " << json_string(m.notice) << ",\n";
    }
    oss << "  \"grid\": {\n";
    oss << "    \"length_unit\": " << json_string(m.grid.length_unit) << ",\n";
    oss << "    \"manufacturing_grid\": " << format_double(m.grid.manufacturing_grid) << ",\n";
    oss << "    \"dbu_per_um\": " << m.grid.dbu_per_um << "\n";
    oss << "  },\n";

    // Assets (public only)
    oss << "  \"assets\": [";
    bool first = true;
    for (const auto& a : m.assets) {
        if (!public_asset_ids.contains(a.id)) continue;
        if (!first) oss << ",";
        first = false;
        oss << "\n    {\n";
        oss << "      \"id\": " << json_string(a.id) << ",\n";
        oss << "      \"kind\": " << json_string(asset_kind_label(a.kind)) << ",\n";
        oss << "      \"path\": " << json_string(a.relative_path) << ",\n";
        oss << "      \"sha256\": " << json_string(a.sha256) << ",\n";
        if (a.expected_bytes > 0) {
            oss << "      \"bytes\": " << a.expected_bytes << ",\n";
        }
        if (!a.revision.empty()) {
            oss << "      \"revision\": " << json_string(a.revision) << ",\n";
        }
        if (!a.metal_stack.empty()) {
            oss << "      \"metal_stack\": " << json_string(a.metal_stack) << ",\n";
        }
        if (!a.unit.empty()) {
            oss << "      \"unit\": " << json_string(a.unit) << ",\n";
        }
        oss << "      \"confidentiality\": \"public\",\n";
        oss << "      \"required\": " << (a.required ? "true" : "false") << "\n";
        oss << "    }";
    }
    if (!first) oss << "\n  ";
    oss << "],\n";

    // Device libraries referencing public assets
    oss << "  \"device_libraries\": [";
    first = true;
    for (const auto& dl : m.device_libraries) {
        if (!public_asset_ids.contains(dl.asset_id)) continue;
        if (!first) oss << ",";
        first = false;
        oss << "\n    {\"name\": " << json_string(dl.name)
            << ", \"asset_id\": " << json_string(dl.asset_id);
        if (!dl.revision.empty()) oss << ", \"revision\": " << json_string(dl.revision);
        oss << ", \"devices\": [";
        for (std::size_t i = 0; i < dl.devices.size(); ++i) {
            if (i) oss << ", ";
            oss << json_string(dl.devices[i]);
        }
        oss << "]}";
    }
    if (!first) oss << "\n  ";
    oss << "],\n";

    // Symbols referencing public assets
    oss << "  \"symbols\": [";
    first = true;
    for (const auto& sym : m.symbols) {
        if (!public_asset_ids.contains(sym.asset_id)) continue;
        if (!first) oss << ",";
        first = false;
        oss << "\n    {\"device\": " << json_string(sym.device)
            << ", \"symbol_name\": " << json_string(sym.symbol_name)
            << ", \"asset_id\": " << json_string(sym.asset_id)
            << ", \"pins\": [";
        for (std::size_t i = 0; i < sym.pins.size(); ++i) {
            if (i) oss << ", ";
            oss << json_string(sym.pins[i]);
        }
        oss << "]}";
    }
    if (!first) oss << "\n  ";
    oss << "],\n";

    // PCells referencing public assets
    oss << "  \"pcells\": [";
    first = true;
    for (const auto& pc : m.pcells) {
        if (!public_asset_ids.contains(pc.asset_id)) continue;
        if (!first) oss << ",";
        first = false;
        oss << "\n    {\"name\": " << json_string(pc.name)
            << ", \"device\": " << json_string(pc.device)
            << ", \"asset_id\": " << json_string(pc.asset_id);
        if (pc.grid_snap_nm > 0.0) {
            oss << ", \"grid_snap_nm\": " << format_double(pc.grid_snap_nm);
        }
        oss << ", \"parameters\": [";
        for (std::size_t i = 0; i < pc.parameters.size(); ++i) {
            if (i) oss << ", ";
            oss << json_string(pc.parameters[i]);
        }
        oss << "]}";
    }
    if (!first) oss << "\n  ";
    oss << "],\n";

    // Model corners referencing public assets
    oss << "  \"model_corners\": [";
    first = true;
    for (const auto& mc : m.model_corners) {
        if (!public_asset_ids.contains(mc.asset_id)) continue;
        if (!first) oss << ",";
        first = false;
        oss << "\n    {\"name\": " << json_string(mc.name)
            << ", \"section\": " << json_string(mc.section)
            << ", \"asset_id\": " << json_string(mc.asset_id);
        if (!mc.simulator.empty()) oss << ", \"simulator\": " << json_string(mc.simulator);
        oss << ", \"temp_c\": " << format_double(mc.temp_c);
        if (mc.vdd_v > 0.0) oss << ", \"vdd_v\": " << format_double(mc.vdd_v);
        oss << "}";
    }
    if (!first) oss << "\n  ";
    oss << "],\n";

    // Layer purposes
    oss << "  \"layer_purposes\": [";
    first = true;
    for (const auto& lp : m.layer_purposes) {
        if (!first) oss << ",";
        first = false;
        oss << "\n    {\"name\": " << json_string(lp.name)
            << ", \"purpose\": " << json_string(lp.purpose)
            << ", \"gds_layer\": " << lp.gds_layer
            << ", \"gds_datatype\": " << lp.gds_datatype;
        if (lp.metal_level.has_value()) oss << ", \"metal_level\": " << *lp.metal_level;
        if (lp.min_width_nm.has_value()) oss << ", \"min_width_nm\": " << format_double(*lp.min_width_nm);
        if (lp.min_spacing_nm.has_value()) oss << ", \"min_spacing_nm\": " << format_double(*lp.min_spacing_nm);
        oss << "}";
    }
    if (!first) oss << "\n  ";
    oss << "],\n";

    // Rule decks referencing public assets
    oss << "  \"rule_decks\": [";
    first = true;
    for (const auto& rd : m.rule_decks) {
        if (!public_asset_ids.contains(rd.asset_id)) continue;
        if (!first) oss << ",";
        first = false;
        oss << "\n    {\"name\": " << json_string(rd.name)
            << ", \"kind\": " << json_string(rule_deck_kind_label(rd.kind))
            << ", \"asset_id\": " << json_string(rd.asset_id);
        if (!rd.revision.empty()) oss << ", \"revision\": " << json_string(rd.revision);
        if (!rd.metal_stack.empty()) oss << ", \"metal_stack\": " << json_string(rd.metal_stack);
        if (!rd.tool.empty()) oss << ", \"tool\": " << json_string(rd.tool);
        if (!rd.unit.empty()) oss << ", \"unit\": " << json_string(rd.unit);
        oss << "}";
    }
    if (!first) oss << "\n  ";
    oss << "],\n";

    // Supported tools
    oss << "  \"supported_tools\": [";
    first = true;
    for (const auto& t : m.supported_tools) {
        if (!first) oss << ",";
        first = false;
        oss << "\n    {\"tool\": " << json_string(t.tool)
            << ", \"min_version\": " << json_string(t.min_version);
        if (!t.max_version.empty()) oss << ", \"max_version\": " << json_string(t.max_version);
        if (!t.allowed_versions.empty()) {
            oss << ", \"allowed_versions\": [";
            for (std::size_t i = 0; i < t.allowed_versions.size(); ++i) {
                if (i) oss << ", ";
                oss << json_string(t.allowed_versions[i]);
            }
            oss << "]";
        }
        oss << ", \"stages\": [";
        for (std::size_t i = 0; i < t.stages.size(); ++i) {
            if (i) oss << ", ";
            oss << json_string(design_stage_label(t.stages[i]));
        }
        oss << "], \"authorized\": " << (t.authorized ? "true" : "false") << "}";
    }
    if (!first) oss << "\n  ";
    oss << "]\n";
    oss << "}\n";
    return oss.str();
}

}  // namespace

const char* permitted_use_label(PermittedUse use) {
    switch (use) {
        case PermittedUse::Redistributable: return "redistributable";
        case PermittedUse::InternalEvaluation: return "internal_evaluation";
        case PermittedUse::NdaRestricted: return "nda_restricted";
        case PermittedUse::TapeoutLicensed: return "tapeout_licensed";
    }
    return "nda_restricted";
}

const char* confidentiality_label(ConfidentialityLevel level) {
    switch (level) {
        case ConfidentialityLevel::Public: return "public";
        case ConfidentialityLevel::Confidential: return "confidential";
        case ConfidentialityLevel::RestrictedFoundry: return "restricted_foundry";
    }
    return "restricted_foundry";
}

const char* asset_kind_label(AssetKind kind) {
    switch (kind) {
        case AssetKind::DeviceLibrary: return "device_library";
        case AssetKind::SymbolLibrary: return "symbol_library";
        case AssetKind::PcellScript: return "pcell_script";
        case AssetKind::ModelCard: return "model_card";
        case AssetKind::LayerMap: return "layer_map";
        case AssetKind::TechFile: return "tech_file";
        case AssetKind::DrcDeck: return "drc_deck";
        case AssetKind::LvsDeck: return "lvs_deck";
        case AssetKind::PexDeck: return "pex_deck";
        case AssetKind::TapeoutTemplate: return "tapeout_template";
        case AssetKind::Documentation: return "documentation";
    }
    return "documentation";
}

const char* rule_deck_kind_label(RuleDeckKind kind) {
    switch (kind) {
        case RuleDeckKind::Drc: return "drc";
        case RuleDeckKind::Lvs: return "lvs";
        case RuleDeckKind::Pex: return "pex";
        case RuleDeckKind::Antenna: return "antenna";
        case RuleDeckKind::Density: return "density";
    }
    return "drc";
}

const char* design_stage_label(DesignStage stage) {
    switch (stage) {
        case DesignStage::Schematic: return "schematic";
        case DesignStage::Simulation: return "simulation";
        case DesignStage::Layout: return "layout";
        case DesignStage::Drc: return "drc";
        case DesignStage::Lvs: return "lvs";
        case DesignStage::Pex: return "pex";
        case DesignStage::Tapeout: return "tapeout";
    }
    return "schematic";
}

const char* asset_status_label(AssetCheckStatus status) {
    switch (status) {
        case AssetCheckStatus::Verified: return "verified";
        case AssetCheckStatus::Missing: return "missing";
        case AssetCheckStatus::ChecksumMismatch: return "checksum_mismatch";
        case AssetCheckStatus::FileSizeMismatch: return "file_size_mismatch";
        case AssetCheckStatus::InvalidPath: return "invalid_path";
        case AssetCheckStatus::SchemaInvalid: return "schema_invalid";
        case AssetCheckStatus::ReadError: return "read_error";
    }
    return "read_error";
}

const char* finding_severity_label(FindingSeverity severity) {
    switch (severity) {
        case FindingSeverity::Error: return "error";
        case FindingSeverity::Warning: return "warning";
    }
    return "error";
}

const char* finding_code_label(FindingCode code) {
    switch (code) {
        case FindingCode::SchemaInvalid: return "pdk.schema_invalid";
        case FindingCode::RemotePathRejected: return "pdk.remote_path_rejected";
        case FindingCode::PathTraversalRejected: return "pdk.path_traversal_rejected";
        case FindingCode::MissingAsset: return "pdk.asset_missing";
        case FindingCode::ChecksumMismatch: return "pdk.checksum_mismatch";
        case FindingCode::FileSizeMismatch: return "pdk.file_size_mismatch";
        case FindingCode::BrokenAssetReference: return "pdk.broken_asset_reference";
        case FindingCode::IncompatibleUnits: return "pdk.incompatible_units";
        case FindingCode::IncompatibleGrid: return "pdk.incompatible_grid";
        case FindingCode::RevisionMismatch: return "pdk.revision_mismatch";
        case FindingCode::MetalStackMismatch: return "pdk.metal_stack_mismatch";
        case FindingCode::IdentityMismatch: return "pdk.identity_mismatch";
        case FindingCode::UnauthorizedTool: return "pdk.unauthorized_tool";
        case FindingCode::UnsupportedToolVersion: return "pdk.unsupported_tool_version";
        case FindingCode::DuplicateIdentifier: return "pdk.duplicate_identifier";
        case FindingCode::PolicyRestriction: return "pdk.policy_restriction";
    }
    return "pdk.schema_invalid";
}

std::optional<PermittedUse> parse_permitted_use(std::string_view s) {
    if (s == "redistributable") return PermittedUse::Redistributable;
    if (s == "internal_evaluation") return PermittedUse::InternalEvaluation;
    if (s == "nda_restricted") return PermittedUse::NdaRestricted;
    if (s == "tapeout_licensed") return PermittedUse::TapeoutLicensed;
    return std::nullopt;
}

std::optional<ConfidentialityLevel> parse_confidentiality(std::string_view s) {
    if (s == "public") return ConfidentialityLevel::Public;
    if (s == "confidential") return ConfidentialityLevel::Confidential;
    if (s == "restricted_foundry") return ConfidentialityLevel::RestrictedFoundry;
    return std::nullopt;
}

std::optional<AssetKind> parse_asset_kind(std::string_view s) {
    if (s == "device_library") return AssetKind::DeviceLibrary;
    if (s == "symbol_library") return AssetKind::SymbolLibrary;
    if (s == "pcell_script") return AssetKind::PcellScript;
    if (s == "model_card") return AssetKind::ModelCard;
    if (s == "layer_map") return AssetKind::LayerMap;
    if (s == "tech_file") return AssetKind::TechFile;
    if (s == "drc_deck") return AssetKind::DrcDeck;
    if (s == "lvs_deck") return AssetKind::LvsDeck;
    if (s == "pex_deck") return AssetKind::PexDeck;
    if (s == "tapeout_template") return AssetKind::TapeoutTemplate;
    if (s == "documentation") return AssetKind::Documentation;
    return std::nullopt;
}

std::optional<RuleDeckKind> parse_rule_deck_kind(std::string_view s) {
    if (s == "drc") return RuleDeckKind::Drc;
    if (s == "lvs") return RuleDeckKind::Lvs;
    if (s == "pex") return RuleDeckKind::Pex;
    if (s == "antenna") return RuleDeckKind::Antenna;
    if (s == "density") return RuleDeckKind::Density;
    return std::nullopt;
}

std::optional<DesignStage> parse_design_stage(std::string_view s) {
    if (s == "schematic") return DesignStage::Schematic;
    if (s == "simulation") return DesignStage::Simulation;
    if (s == "layout") return DesignStage::Layout;
    if (s == "drc") return DesignStage::Drc;
    if (s == "lvs") return DesignStage::Lvs;
    if (s == "pex") return DesignStage::Pex;
    if (s == "tapeout") return DesignStage::Tapeout;
    return std::nullopt;
}

std::optional<int> compare_tool_versions(std::string_view lhs, std::string_view rhs) {
    const auto a = parse_semver(lhs);
    const auto b = parse_semver(rhs);
    if (!a || !b) return std::nullopt;
    const std::size_t n = std::max(a->core.size(), b->core.size());
    for (std::size_t i = 0; i < n; ++i) {
        const std::uint64_t av = (i < a->core.size()) ? a->core[i] : 0;
        const std::uint64_t bv = (i < b->core.size()) ? b->core[i] : 0;
        if (av < bv) return -1;
        if (av > bv) return 1;
    }
    if (a->prerelease.empty() && b->prerelease.empty()) return 0;
    if (a->prerelease.empty()) return 1;   // release > prerelease
    if (b->prerelease.empty()) return -1;  // prerelease < release
    if (a->prerelease < b->prerelease) return -1;
    if (a->prerelease > b->prerelease) return 1;
    return 0;
}

bool PdkValidationResult::stage_available(DesignStage stage) const {
    for (const auto& s : stages) {
        if (s.stage == stage) return s.available;
    }
    return false;
}

bool PdkValidationResult::has_finding(FindingCode code) const {
    for (const auto& f : findings) {
        if (f.code == code) return true;
    }
    return false;
}

std::string PdkValidationResult::json() const {
    const bool kit_restricted = manifest.is_restricted() || !schema_ok;
    std::map<std::string, std::string> redacted_handles;
    std::set<std::string> restricted_asset_ids;
    std::size_t verified_count = 0;
    std::size_t missing_count = 0;
    std::size_t modified_count = 0;
    std::size_t restricted_count = 0;

    for (const auto& ar : asset_results) {
        redacted_handles[ar.asset_id] = ar.redacted_handle;
        if (ar.restricted) {
            restricted_asset_ids.insert(ar.asset_id);
            ++restricted_count;
        }
        if (ar.status == AssetCheckStatus::Verified) ++verified_count;
        if (ar.status == AssetCheckStatus::Missing) ++missing_count;
        if (ar.status == AssetCheckStatus::ChecksumMismatch ||
            ar.status == AssetCheckStatus::FileSizeMismatch) {
            ++modified_count;
        }
    }

    auto safe_asset_label = [&](const std::string& aid) -> std::string {
        if (kit_restricted || restricted_asset_ids.contains(aid)) {
            const auto it = redacted_handles.find(aid);
            return (it != redacted_handles.end()) ? it->second : "[REDACTED]";
        }
        return aid;
    };

    std::ostringstream oss;
    oss << "{";
    oss << "\"schema\":\"kr.pdk-validation.v1\"";
    oss << ",\"valid\":" << (valid ? "true" : "false");
    oss << ",\"schema_ok\":" << (schema_ok ? "true" : "false");
    oss << ",\"grid_ok\":" << (grid_ok ? "true" : "false");
    oss << ",\"redacted\":" << (redacted ? "true" : "false");
    oss << ",\"export_allowed\":" << (export_allowed ? "true" : "false");
    oss << ",\"local_only\":" << (manifest.local_only ? "true" : "false");
    oss << ",\"permitted_use\":" << json_string(permitted_use_label(manifest.permitted_use));
    oss << ",\"confidentiality\":" << json_string(confidentiality_label(manifest.confidentiality));
    oss << ",\"manifest_sha256\":" << json_string(manifest_sha256);
    oss << ",\"kit_fingerprint_sha256\":" << json_string(kit_fingerprint_sha256);
    oss << ",\"restricted_metadata_redacted\":"
        << ((!manifest.restricted_metadata.empty() || kit_restricted) ? "true" : "false");

    // Identity (redacted when kit is restricted)
    oss << ",\"identity\":{";
    if (kit_restricted) {
        oss << "\"pdk_id\":\"[REDACTED]\""
            << ",\"foundry\":\"[REDACTED]\""
            << ",\"process\":\"[REDACTED]\""
            << ",\"revision\":\"[REDACTED]\""
            << ",\"metal_stack\":\"[REDACTED]\""
            << ",\"license_id\":\"[REDACTED]\"";
    } else {
        oss << "\"pdk_id\":" << json_string(manifest.identity.pdk_id)
            << ",\"foundry\":" << json_string(manifest.identity.foundry)
            << ",\"process\":" << json_string(manifest.identity.process)
            << ",\"revision\":" << json_string(manifest.identity.revision)
            << ",\"metal_stack\":" << json_string(manifest.identity.metal_stack)
            << ",\"license_id\":" << json_string(manifest.license_id);
        if (!manifest.notice.empty()) {
            oss << ",\"notice\":" << json_string(manifest.notice);
        }
    }
    oss << "}";

    // Grid
    oss << ",\"grid\":{";
    oss << "\"length_unit\":" << json_string(manifest.grid.length_unit);
    oss << ",\"manufacturing_grid\":" << format_double(manifest.grid.manufacturing_grid);
    oss << ",\"dbu_per_um\":" << manifest.grid.dbu_per_um;
    oss << ",\"manufacturing_grid_nm\":" << format_double(manifest.grid.manufacturing_grid_nm);
    oss << "}";

    // Summary counts
    oss << ",\"summary\":{";
    oss << "\"asset_count\":" << asset_results.size();
    oss << ",\"verified_asset_count\":" << verified_count;
    oss << ",\"missing_asset_count\":" << missing_count;
    oss << ",\"modified_asset_count\":" << modified_count;
    oss << ",\"restricted_asset_count\":" << restricted_count;
    oss << ",\"device_library_count\":" << manifest.device_libraries.size();
    oss << ",\"symbol_count\":" << manifest.symbols.size();
    oss << ",\"pcell_count\":" << manifest.pcells.size();
    oss << ",\"model_corner_count\":" << manifest.model_corners.size();
    oss << ",\"layer_purpose_count\":" << manifest.layer_purposes.size();
    oss << ",\"rule_deck_count\":" << manifest.rule_decks.size();
    oss << ",\"supported_tool_count\":" << manifest.supported_tools.size();
    oss << "}";

    // Assets (never emit paths, IDs, or hashes for restricted assets/kits)
    oss << ",\"assets\":[";
    for (std::size_t i = 0; i < asset_results.size(); ++i) {
        const auto& ar = asset_results[i];
        if (i) oss << ",";
        oss << "{";
        if (kit_restricted || ar.restricted) {
            oss << "\"id\":" << json_string(ar.redacted_handle);
            oss << ",\"kind\":" << json_string(asset_kind_label(ar.kind));
            oss << ",\"confidentiality\":" << json_string(confidentiality_label(ar.confidentiality));
            oss << ",\"redacted\":true";
            oss << ",\"required\":" << (ar.required ? "true" : "false");
            oss << ",\"status\":" << json_string(asset_status_label(ar.status));
            oss << ",\"sha256_verified\":"
                << (ar.status == AssetCheckStatus::Verified ? "true" : "false");
        } else {
            oss << "\"id\":" << json_string(ar.asset_id);
            oss << ",\"kind\":" << json_string(asset_kind_label(ar.kind));
            oss << ",\"path\":" << json_string(ar.relative_path);
            oss << ",\"confidentiality\":\"public\"";
            oss << ",\"redacted\":false";
            oss << ",\"required\":" << (ar.required ? "true" : "false");
            oss << ",\"status\":" << json_string(asset_status_label(ar.status));
            oss << ",\"sha256_verified\":"
                << (ar.status == AssetCheckStatus::Verified ? "true" : "false");
            oss << ",\"expected_sha256\":" << json_string(ar.expected_sha256);
            oss << ",\"actual_sha256\":" << json_string(ar.actual_sha256);
            oss << ",\"bytes\":" << ar.actual_bytes;
        }
        oss << "}";
    }
    oss << "]";

    // Public-only domain mappings summary (omitted/redacted for restricted kits)
    if (!kit_restricted) {
        oss << ",\"mappings\":{";
        oss << "\"device_libraries\":[";
        for (std::size_t i = 0; i < manifest.device_libraries.size(); ++i) {
            const auto& dl = manifest.device_libraries[i];
            if (i) oss << ",";
            const bool r = restricted_asset_ids.contains(dl.asset_id);
            oss << "{\"name\":" << json_string(r ? "[REDACTED]" : dl.name)
                << ",\"asset_id\":" << json_string(safe_asset_label(dl.asset_id))
                << ",\"device_count\":" << dl.devices.size() << "}";
        }
        oss << "],\"model_corners\":[";
        for (std::size_t i = 0; i < manifest.model_corners.size(); ++i) {
            const auto& mc = manifest.model_corners[i];
            if (i) oss << ",";
            const bool r = restricted_asset_ids.contains(mc.asset_id);
            oss << "{\"name\":" << json_string(r ? "[REDACTED]" : mc.name)
                << ",\"asset_id\":" << json_string(safe_asset_label(mc.asset_id))
                << ",\"simulator\":" << json_string(mc.simulator) << "}";
        }
        oss << "],\"rule_decks\":[";
        for (std::size_t i = 0; i < manifest.rule_decks.size(); ++i) {
            const auto& rd = manifest.rule_decks[i];
            if (i) oss << ",";
            const bool r = restricted_asset_ids.contains(rd.asset_id);
            oss << "{\"name\":" << json_string(r ? "[REDACTED]" : rd.name)
                << ",\"kind\":" << json_string(rule_deck_kind_label(rd.kind))
                << ",\"asset_id\":" << json_string(safe_asset_label(rd.asset_id))
                << ",\"tool\":" << json_string(rd.tool) << "}";
        }
        oss << "]}";
    }

    // Stage availability
    oss << ",\"stages\":[";
    for (std::size_t i = 0; i < stages.size(); ++i) {
        const auto& st = stages[i];
        if (i) oss << ",";
        oss << "{\"stage\":" << json_string(design_stage_label(st.stage))
            << ",\"available\":" << (st.available ? "true" : "false")
            << ",\"unavailable_reasons\":[";
        for (std::size_t j = 0; j < st.unavailable_reasons.size(); ++j) {
            if (j) oss << ",";
            oss << json_string(st.unavailable_reasons[j]);
        }
        oss << "]}";
    }
    oss << "]";

    oss << ",\"unavailable_stages\":[";
    for (std::size_t i = 0; i < unavailable_stages.size(); ++i) {
        if (i) oss << ",";
        oss << json_string(design_stage_label(unavailable_stages[i]));
    }
    oss << "]";

    // Findings (all subjects & messages already strictly redacted)
    oss << ",\"findings\":[";
    for (std::size_t i = 0; i < findings.size(); ++i) {
        const auto& f = findings[i];
        if (i) oss << ",";
        oss << "{\"code\":" << json_string(finding_code_label(f.code))
            << ",\"severity\":" << json_string(finding_severity_label(f.severity));
        if (f.stage.has_value()) {
            oss << ",\"stage\":" << json_string(design_stage_label(*f.stage));
        } else {
            oss << ",\"stage\":null";
        }
        oss << ",\"subject\":" << json_string(f.subject)
            << ",\"message\":" << json_string(f.message) << "}";
    }
    oss << "]";

    oss << "}";
    return oss.str();
}

std::string DistributionExportResult::json() const {
    std::ostringstream oss;
    oss << "{";
    oss << "\"schema\":\"kr.pdk-distribution-export.v1\"";
    oss << ",\"exported\":" << (exported ? "true" : "false");
    oss << ",\"refusal_code\":" << json_string(refusal_code);
    oss << ",\"message\":" << json_string(message);
    oss << ",\"copied_file_count\":" << copied_relative_paths.size();
    oss << ",\"omitted_restricted_assets\":" << omitted_restricted_assets;
    oss << ",\"exported_manifest_sha256\":" << json_string(exported_manifest_sha256);
    oss << ",\"copied_relative_paths\":[";
    for (std::size_t i = 0; i < copied_relative_paths.size(); ++i) {
        if (i) oss << ",";
        oss << json_string(copied_relative_paths[i]);
    }
    oss << "]";
    oss << ",\"validation\":" << validation.json();
    oss << "}";
    return oss.str();
}

PdkValidationResult validate_pdk_manifest(const std::filesystem::path& manifest_path,
                                          const ValidationOptions& options) {
    PdkValidationResult res;
    std::map<DesignStage, std::set<std::string>> stage_reasons;

    auto finalize_stages = [&]() {
        res.stages.clear();
        res.unavailable_stages.clear();
        for (DesignStage s : kAllStages) {
            StageAvailability sa;
            sa.stage = s;
            const auto it = stage_reasons.find(s);
            if (it != stage_reasons.end() && !it->second.empty()) {
                sa.available = false;
                sa.unavailable_reasons.assign(it->second.begin(), it->second.end());
                res.unavailable_stages.push_back(s);
            } else {
                sa.available = true;
            }
            res.stages.push_back(std::move(sa));
        }
    };

    auto fail_schema = [&](const std::string& msg) -> PdkValidationResult {
        res.valid = false;
        res.schema_ok = false;
        res.redacted = true;
        res.export_allowed = false;
        res.findings.push_back(PdkFinding{FindingCode::SchemaInvalid, FindingSeverity::Error,
                                          std::nullopt, "manifest", msg});
        add_reason_all(stage_reasons, "manifest_schema_invalid");
        finalize_stages();
        return res;
    };

    // 1. Read manifest bytes offline
    std::string manifest_bytes;
    std::string read_err;
    if (!read_bounded_file(manifest_path, kMaxManifestBytes, manifest_bytes, read_err)) {
        return fail_schema("failed to read local PDK manifest: " + read_err);
    }
    res.manifest_sha256 = kr::input_sha256(manifest_bytes);

    // 2. Strict RFC-8259 JSON parse
    JsonValue root;
    std::string parse_err;
    StrictJsonParser parser(manifest_bytes);
    if (!parser.parse(root, parse_err)) {
        return fail_schema("manifest JSON parse error: " + parse_err);
    }

    static const std::set<std::string> kRootKeys = {
        "schema",           "pdk_id",           "foundry",         "process",
        "revision",         "metal_stack",      "permitted_use",   "confidentiality",
        "local_only",       "license_id",       "notice",          "restricted_metadata",
        "grid",             "assets",           "device_libraries","symbols",
        "pcells",           "model_corners",    "layer_purposes",  "rule_decks",
        "supported_tools",
    };
    std::string err;
    if (!check_allowed_keys(root, kRootKeys, "manifest root", err)) {
        return fail_schema(err);
    }

    auto& m = res.manifest;
    if (!get_required_string(root, "schema", m.identity.schema_version, err)) return fail_schema(err);
    if (m.identity.schema_version != kManifestSchema) {
        return fail_schema("unsupported PDK manifest schema '" + m.identity.schema_version +
                           "'; expected 'kr.pdk.v1'");
    }
    if (!get_required_string(root, "pdk_id", m.identity.pdk_id, err)) return fail_schema(err);
    if (!get_required_string(root, "foundry", m.identity.foundry, err)) return fail_schema(err);
    if (!get_required_string(root, "process", m.identity.process, err)) return fail_schema(err);
    if (!get_required_string(root, "revision", m.identity.revision, err)) return fail_schema(err);
    if (!get_required_string(root, "metal_stack", m.identity.metal_stack, err)) return fail_schema(err);

    std::string permitted_use_str;
    if (!get_required_string(root, "permitted_use", permitted_use_str, err)) return fail_schema(err);
    const auto parsed_use = parse_permitted_use(permitted_use_str);
    if (!parsed_use) return fail_schema("invalid permitted_use value '" + permitted_use_str + "'");
    m.permitted_use = *parsed_use;

    std::string conf_str;
    if (!get_required_string(root, "confidentiality", conf_str, err)) return fail_schema(err);
    const auto parsed_conf = parse_confidentiality(conf_str);
    if (!parsed_conf) return fail_schema("invalid confidentiality value '" + conf_str + "'");
    m.confidentiality = *parsed_conf;

    if (const auto* lo = find_field(root, "local_only")) {
        if (lo->kind != JsonValue::Kind::Bool) return fail_schema("field 'local_only' must be a boolean");
        m.local_only = lo->bool_val;
    } else {
        m.local_only = true;
    }

    if (!get_optional_string(root, "license_id", m.license_id, err)) return fail_schema(err);
    if (!get_optional_string(root, "notice", m.notice, err)) return fail_schema(err);

    if (const auto* rmeta = find_field(root, "restricted_metadata")) {
        if (rmeta->kind != JsonValue::Kind::Object) {
            return fail_schema("field 'restricted_metadata' must be a JSON object");
        }
        for (const auto& [k, v] : rmeta->obj_val) {
            if (v.kind != JsonValue::Kind::String) {
                return fail_schema("restricted_metadata values must be strings");
            }
            m.restricted_metadata.emplace(k, v.str_val);
        }
    }

    // Parse grid object
    const auto* grid_obj = find_field(root, "grid");
    if (!grid_obj || grid_obj->kind != JsonValue::Kind::Object) {
        return fail_schema("missing required 'grid' object");
    }
    static const std::set<std::string> kGridKeys = {"length_unit", "manufacturing_grid", "dbu_per_um"};
    if (!check_allowed_keys(*grid_obj, kGridKeys, "grid", err)) return fail_schema(err);
    if (!get_required_string(*grid_obj, "length_unit", m.grid.length_unit, err)) return fail_schema(err);
    const auto* mg_val = find_field(*grid_obj, "manufacturing_grid");
    const auto* dbu_val = find_field(*grid_obj, "dbu_per_um");
    if (!mg_val || mg_val->kind != JsonValue::Kind::Number) {
        return fail_schema("grid.manufacturing_grid must be a number");
    }
    if (!dbu_val || dbu_val->kind != JsonValue::Kind::Number || !dbu_val->is_int) {
        return fail_schema("grid.dbu_per_um must be an integer");
    }
    m.grid.manufacturing_grid = mg_val->num_val;
    m.grid.dbu_per_um = dbu_val->int_val;

    // Parse assets array
    const auto* assets_arr = find_field(root, "assets");
    if (!assets_arr || assets_arr->kind != JsonValue::Kind::Array) {
        return fail_schema("missing required 'assets' array");
    }
    static const std::set<std::string> kAssetKeys = {
        "id", "kind", "path", "sha256", "bytes", "revision", "metal_stack",
        "unit", "confidentiality", "required",
    };
    for (const auto& elem : assets_arr->arr_val) {
        if (!check_allowed_keys(elem, kAssetKeys, "asset entry", err)) return fail_schema(err);
        PdkAsset a;
        if (!get_required_string(elem, "id", a.id, err)) return fail_schema(err);
        std::string kind_str;
        if (!get_required_string(elem, "kind", kind_str, err)) return fail_schema(err);
        const auto pk = parse_asset_kind(kind_str);
        if (!pk) return fail_schema("invalid asset kind '" + kind_str + "'");
        a.kind = *pk;
        if (!get_required_string(elem, "path", a.relative_path, err)) return fail_schema(err);
        if (!get_required_string(elem, "sha256", a.sha256, err)) return fail_schema(err);
        if (const auto* bv = find_field(elem, "bytes")) {
            if (bv->kind != JsonValue::Kind::Number || !bv->is_int || bv->int_val < 0) {
                return fail_schema("asset 'bytes' must be a non-negative integer");
            }
            a.expected_bytes = static_cast<std::uint64_t>(bv->int_val);
        }
        if (!get_optional_string(elem, "revision", a.revision, err)) return fail_schema(err);
        if (!get_optional_string(elem, "metal_stack", a.metal_stack, err)) return fail_schema(err);
        if (!get_optional_string(elem, "unit", a.unit, err)) return fail_schema(err);
        if (const auto* cv = find_field(elem, "confidentiality")) {
            if (cv->kind != JsonValue::Kind::String) return fail_schema("asset 'confidentiality' must be a string");
            const auto pc = parse_confidentiality(cv->str_val);
            if (!pc) return fail_schema("invalid asset confidentiality '" + cv->str_val + "'");
            a.confidentiality = *pc;
        } else {
            a.confidentiality = m.confidentiality;
        }
        if (const auto* rv = find_field(elem, "required")) {
            if (rv->kind != JsonValue::Kind::Bool) return fail_schema("asset 'required' must be a boolean");
            a.required = rv->bool_val;
        }
        m.assets.push_back(std::move(a));
    }

    // Parse device_libraries
    if (const auto* dl_arr = find_field(root, "device_libraries")) {
        if (dl_arr->kind != JsonValue::Kind::Array) return fail_schema("'device_libraries' must be an array");
        static const std::set<std::string> kDlKeys = {"name", "asset_id", "revision", "devices"};
        for (const auto& elem : dl_arr->arr_val) {
            if (!check_allowed_keys(elem, kDlKeys, "device_library entry", err)) return fail_schema(err);
            DeviceLibrarySpec dl;
            if (!get_required_string(elem, "name", dl.name, err)) return fail_schema(err);
            if (!get_required_string(elem, "asset_id", dl.asset_id, err)) return fail_schema(err);
            if (!get_optional_string(elem, "revision", dl.revision, err)) return fail_schema(err);
            if (!get_string_array(elem, "devices", dl.devices, true, err)) return fail_schema(err);
            m.device_libraries.push_back(std::move(dl));
        }
    }

    // Parse symbols
    if (const auto* sym_arr = find_field(root, "symbols")) {
        if (sym_arr->kind != JsonValue::Kind::Array) return fail_schema("'symbols' must be an array");
        static const std::set<std::string> kSymKeys = {"device", "symbol_name", "asset_id", "pins"};
        for (const auto& elem : sym_arr->arr_val) {
            if (!check_allowed_keys(elem, kSymKeys, "symbol entry", err)) return fail_schema(err);
            SymbolMapEntry sym;
            if (!get_required_string(elem, "device", sym.device, err)) return fail_schema(err);
            if (!get_required_string(elem, "symbol_name", sym.symbol_name, err)) return fail_schema(err);
            if (!get_required_string(elem, "asset_id", sym.asset_id, err)) return fail_schema(err);
            if (!get_string_array(elem, "pins", sym.pins, true, err)) return fail_schema(err);
            m.symbols.push_back(std::move(sym));
        }
    }

    // Parse pcells
    if (const auto* pc_arr = find_field(root, "pcells")) {
        if (pc_arr->kind != JsonValue::Kind::Array) return fail_schema("'pcells' must be an array");
        static const std::set<std::string> kPcKeys = {"name", "device", "asset_id", "parameters", "grid_snap_nm"};
        for (const auto& elem : pc_arr->arr_val) {
            if (!check_allowed_keys(elem, kPcKeys, "pcell entry", err)) return fail_schema(err);
            PcellSpec pc;
            if (!get_required_string(elem, "name", pc.name, err)) return fail_schema(err);
            if (!get_required_string(elem, "device", pc.device, err)) return fail_schema(err);
            if (!get_required_string(elem, "asset_id", pc.asset_id, err)) return fail_schema(err);
            if (!get_string_array(elem, "parameters", pc.parameters, false, err)) return fail_schema(err);
            if (const auto* gs = find_field(elem, "grid_snap_nm")) {
                if (gs->kind != JsonValue::Kind::Number) return fail_schema("pcell 'grid_snap_nm' must be a number");
                pc.grid_snap_nm = gs->num_val;
            }
            m.pcells.push_back(std::move(pc));
        }
    }

    // Parse model_corners
    if (const auto* mc_arr = find_field(root, "model_corners")) {
        if (mc_arr->kind != JsonValue::Kind::Array) return fail_schema("'model_corners' must be an array");
        static const std::set<std::string> kMcKeys = {"name", "section", "asset_id", "simulator", "temp_c", "vdd_v"};
        for (const auto& elem : mc_arr->arr_val) {
            if (!check_allowed_keys(elem, kMcKeys, "model_corner entry", err)) return fail_schema(err);
            ModelCornerSpec mc;
            if (!get_required_string(elem, "name", mc.name, err)) return fail_schema(err);
            if (!get_required_string(elem, "section", mc.section, err)) return fail_schema(err);
            if (!get_required_string(elem, "asset_id", mc.asset_id, err)) return fail_schema(err);
            if (!get_optional_string(elem, "simulator", mc.simulator, err)) return fail_schema(err);
            if (const auto* tc = find_field(elem, "temp_c")) {
                if (tc->kind != JsonValue::Kind::Number) return fail_schema("model_corner 'temp_c' must be a number");
                mc.temp_c = tc->num_val;
            }
            if (const auto* vd = find_field(elem, "vdd_v")) {
                if (vd->kind != JsonValue::Kind::Number) return fail_schema("model_corner 'vdd_v' must be a number");
                mc.vdd_v = vd->num_val;
            }
            m.model_corners.push_back(std::move(mc));
        }
    }

    // Parse layer_purposes
    if (const auto* lp_arr = find_field(root, "layer_purposes")) {
        if (lp_arr->kind != JsonValue::Kind::Array) return fail_schema("'layer_purposes' must be an array");
        static const std::set<std::string> kLpKeys = {
            "name", "purpose", "gds_layer", "gds_datatype", "metal_level", "min_width_nm", "min_spacing_nm",
        };
        for (const auto& elem : lp_arr->arr_val) {
            if (!check_allowed_keys(elem, kLpKeys, "layer_purpose entry", err)) return fail_schema(err);
            LayerPurposeSpec lp;
            if (!get_required_string(elem, "name", lp.name, err)) return fail_schema(err);
            if (!get_required_string(elem, "purpose", lp.purpose, err)) return fail_schema(err);
            const auto* gl = find_field(elem, "gds_layer");
            const auto* gd = find_field(elem, "gds_datatype");
            if (!gl || gl->kind != JsonValue::Kind::Number || !gl->is_int || gl->int_val < 0 || gl->int_val > 65535) {
                return fail_schema("layer_purpose 'gds_layer' must be an integer in 0..65535");
            }
            if (!gd || gd->kind != JsonValue::Kind::Number || !gd->is_int || gd->int_val < 0 || gd->int_val > 65535) {
                return fail_schema("layer_purpose 'gds_datatype' must be an integer in 0..65535");
            }
            lp.gds_layer = static_cast<int>(gl->int_val);
            lp.gds_datatype = static_cast<int>(gd->int_val);
            if (const auto* ml = find_field(elem, "metal_level")) {
                if (ml->kind != JsonValue::Kind::Number || !ml->is_int) {
                    return fail_schema("layer_purpose 'metal_level' must be an integer");
                }
                lp.metal_level = static_cast<int>(ml->int_val);
            }
            if (const auto* mw = find_field(elem, "min_width_nm")) {
                if (mw->kind != JsonValue::Kind::Number) return fail_schema("layer_purpose 'min_width_nm' must be a number");
                lp.min_width_nm = mw->num_val;
            }
            if (const auto* ms = find_field(elem, "min_spacing_nm")) {
                if (ms->kind != JsonValue::Kind::Number) return fail_schema("layer_purpose 'min_spacing_nm' must be a number");
                lp.min_spacing_nm = ms->num_val;
            }
            m.layer_purposes.push_back(std::move(lp));
        }
    }

    // Parse rule_decks
    if (const auto* rd_arr = find_field(root, "rule_decks")) {
        if (rd_arr->kind != JsonValue::Kind::Array) return fail_schema("'rule_decks' must be an array");
        static const std::set<std::string> kRdKeys = {
            "name", "kind", "asset_id", "revision", "metal_stack", "tool", "unit",
        };
        for (const auto& elem : rd_arr->arr_val) {
            if (!check_allowed_keys(elem, kRdKeys, "rule_deck entry", err)) return fail_schema(err);
            RuleDeckSpec rd;
            if (!get_required_string(elem, "name", rd.name, err)) return fail_schema(err);
            std::string rk_str;
            if (!get_required_string(elem, "kind", rk_str, err)) return fail_schema(err);
            const auto pk = parse_rule_deck_kind(rk_str);
            if (!pk) return fail_schema("invalid rule_deck kind '" + rk_str + "'");
            rd.kind = *pk;
            if (!get_required_string(elem, "asset_id", rd.asset_id, err)) return fail_schema(err);
            if (!get_optional_string(elem, "revision", rd.revision, err)) return fail_schema(err);
            if (!get_optional_string(elem, "metal_stack", rd.metal_stack, err)) return fail_schema(err);
            if (!get_optional_string(elem, "tool", rd.tool, err)) return fail_schema(err);
            if (!get_optional_string(elem, "unit", rd.unit, err)) return fail_schema(err);
            m.rule_decks.push_back(std::move(rd));
        }
    }

    // Parse supported_tools
    if (const auto* st_arr = find_field(root, "supported_tools")) {
        if (st_arr->kind != JsonValue::Kind::Array) return fail_schema("'supported_tools' must be an array");
        static const std::set<std::string> kStKeys = {
            "tool", "min_version", "max_version", "allowed_versions", "stages", "authorized",
        };
        for (const auto& elem : st_arr->arr_val) {
            if (!check_allowed_keys(elem, kStKeys, "supported_tool entry", err)) return fail_schema(err);
            ToolVersionConstraint tc;
            if (!get_required_string(elem, "tool", tc.tool, err)) return fail_schema(err);
            if (!get_required_string(elem, "min_version", tc.min_version, err)) return fail_schema(err);
            if (!get_optional_string(elem, "max_version", tc.max_version, err)) return fail_schema(err);
            if (!get_string_array(elem, "allowed_versions", tc.allowed_versions, false, err)) {
                return fail_schema(err);
            }
            std::vector<std::string> stage_strs;
            if (!get_string_array(elem, "stages", stage_strs, true, err)) return fail_schema(err);
            for (const auto& ss : stage_strs) {
                const auto ps = parse_design_stage(ss);
                if (!ps) return fail_schema("invalid stage '" + ss + "' in supported_tools");
                tc.stages.push_back(*ps);
            }
            if (const auto* av = find_field(elem, "authorized")) {
                if (av->kind != JsonValue::Kind::Bool) return fail_schema("supported_tool 'authorized' must be boolean");
                tc.authorized = av->bool_val;
            }
            m.supported_tools.push_back(std::move(tc));
        }
    }

    res.schema_ok = true;
    const bool kit_restricted = m.is_restricted();

    // Enforce local-only policy for licensed/restricted kits
    if (kit_restricted && !m.local_only && options.enforce_local_only) {
        res.findings.push_back(PdkFinding{
            FindingCode::PolicyRestriction,
            FindingSeverity::Error,
            std::nullopt,
            "[REDACTED]",
            "restricted or licensed PDK must keep local_only=true",
        });
        m.local_only = true;
    }

    // 3. Identity / revision / metal stack expectations
    auto safe_id_subject = [&](std::string_view field) -> std::string {
        return kit_restricted ? "[REDACTED]" : std::string(field);
    };
    bool global_identity_mismatch = false;
    if (options.expected_foundry && m.identity.foundry != *options.expected_foundry) {
        global_identity_mismatch = true;
        res.findings.push_back(PdkFinding{
            FindingCode::IdentityMismatch, FindingSeverity::Error, std::nullopt,
            safe_id_subject("foundry"), "PDK foundry does not match expected foundry",
        });
    }
    if (options.expected_process && m.identity.process != *options.expected_process) {
        global_identity_mismatch = true;
        res.findings.push_back(PdkFinding{
            FindingCode::IdentityMismatch, FindingSeverity::Error, std::nullopt,
            safe_id_subject("process"), "PDK process does not match expected process",
        });
    }
    if (options.expected_revision && m.identity.revision != *options.expected_revision) {
        global_identity_mismatch = true;
        res.findings.push_back(PdkFinding{
            FindingCode::RevisionMismatch, FindingSeverity::Error, std::nullopt,
            safe_id_subject("revision"), "PDK revision does not match expected revision",
        });
    }
    if (options.expected_metal_stack && m.identity.metal_stack != *options.expected_metal_stack) {
        global_identity_mismatch = true;
        res.findings.push_back(PdkFinding{
            FindingCode::MetalStackMismatch, FindingSeverity::Error, std::nullopt,
            safe_id_subject("metal_stack"), "PDK metal stack does not match expected metal stack",
        });
    }
    if (global_identity_mismatch) {
        add_reason_all(stage_reasons, "identity_or_revision_mismatch");
    }

    // 4. Units & manufacturing grid validation
    bool grid_valid = true;
    if (!is_valid_ic_unit(m.grid.length_unit)) {
        grid_valid = false;
        res.findings.push_back(PdkFinding{
            FindingCode::IncompatibleUnits, FindingSeverity::Error, DesignStage::Layout, "grid.length_unit",
            "incompatible PDK length unit '" + m.grid.length_unit + "'; expected 'nm', 'um', or 'dbu'",
        });
    }
    if (options.expected_length_unit && m.grid.length_unit != *options.expected_length_unit) {
        grid_valid = false;
        res.findings.push_back(PdkFinding{
            FindingCode::IncompatibleUnits, FindingSeverity::Error, DesignStage::Layout, "grid.length_unit",
            "PDK length unit does not match expected unit '" + *options.expected_length_unit + "'",
        });
    }
    if (m.grid.dbu_per_um <= 0 || m.grid.dbu_per_um > 1000000000LL) {
        grid_valid = false;
        res.findings.push_back(PdkFinding{
            FindingCode::IncompatibleGrid, FindingSeverity::Error, DesignStage::Layout, "grid.dbu_per_um",
            "dbu_per_um must be a positive integer in 1..1000000000",
        });
    }
    if (options.expected_dbu_per_um && m.grid.dbu_per_um != *options.expected_dbu_per_um) {
        grid_valid = false;
        res.findings.push_back(PdkFinding{
            FindingCode::IncompatibleGrid, FindingSeverity::Error, DesignStage::Layout, "grid.dbu_per_um",
            "PDK dbu_per_um does not match expected database resolution",
        });
    }
    if (!std::isfinite(m.grid.manufacturing_grid) || m.grid.manufacturing_grid <= 0.0) {
        grid_valid = false;
        res.findings.push_back(PdkFinding{
            FindingCode::IncompatibleGrid, FindingSeverity::Error, DesignStage::Layout,
            "grid.manufacturing_grid", "manufacturing_grid must be finite and positive",
        });
    }
    if (grid_valid) {
        if (m.grid.length_unit == "nm") {
            m.grid.manufacturing_grid_nm = m.grid.manufacturing_grid;
        } else if (m.grid.length_unit == "um") {
            m.grid.manufacturing_grid_nm = m.grid.manufacturing_grid * 1000.0;
        } else {
            // dbu
            m.grid.manufacturing_grid_nm =
                (m.grid.manufacturing_grid * 1000.0) / static_cast<double>(m.grid.dbu_per_um);
        }
        const double grid_dbu =
            (m.grid.manufacturing_grid_nm / 1000.0) * static_cast<double>(m.grid.dbu_per_um);
        if (!std::isfinite(grid_dbu) || grid_dbu < 1.0 - 1e-6 ||
            std::abs(grid_dbu - std::round(grid_dbu)) > 1e-6) {
            grid_valid = false;
            res.findings.push_back(PdkFinding{
                FindingCode::IncompatibleGrid, FindingSeverity::Error, DesignStage::Layout, "grid",
                "manufacturing_grid is not an integer multiple of database unit resolution",
            });
        }
    }
    res.grid_ok = grid_valid;
    if (!grid_valid) {
        for (DesignStage s : {DesignStage::Layout, DesignStage::Drc, DesignStage::Lvs,
                              DesignStage::Pex, DesignStage::Tapeout}) {
            add_reason(stage_reasons, s, "incompatible_grid_or_units");
        }
    }

    // 5. Verify all local assets and checksums
    const std::filesystem::path pdk_root = manifest_path.parent_path().empty()
                                               ? std::filesystem::path(".")
                                               : manifest_path.parent_path();
    std::map<std::string, std::size_t> asset_index_by_id;
    std::map<std::string, bool> asset_usable;
    bool any_asset_restricted = false;

    for (std::size_t i = 0; i < m.assets.size(); ++i) {
        const auto& a = m.assets[i];
        AssetCheckResult ar;
        ar.asset_id = a.id;
        ar.redacted_handle = make_redacted_handle(i);
        ar.kind = a.kind;
        ar.relative_path = a.relative_path;
        ar.confidentiality = a.confidentiality;
        ar.restricted = m.is_asset_restricted(a);
        ar.required = a.required;
        ar.expected_sha256 = a.sha256;
        ar.expected_bytes = a.expected_bytes;
        if (ar.restricted) any_asset_restricted = true;

        const std::string subj = ar.restricted ? ar.redacted_handle : a.id;

        if (!asset_index_by_id.emplace(a.id, i).second) {
            ar.status = AssetCheckStatus::SchemaInvalid;
            res.findings.push_back(PdkFinding{
                FindingCode::DuplicateIdentifier, FindingSeverity::Error, std::nullopt, subj,
                "duplicate asset id in manifest",
            });
            res.asset_results.push_back(std::move(ar));
            continue;
        }

        bool ok = true;
        if (!is_lowercase_sha256_hex(a.sha256)) {
            ar.status = AssetCheckStatus::SchemaInvalid;
            ok = false;
            res.findings.push_back(PdkFinding{
                FindingCode::SchemaInvalid, FindingSeverity::Error, std::nullopt, subj,
                "asset sha256 must be 64 lowercase hexadecimal characters",
            });
        }

        const PathSafety ps = check_relative_asset_path(a.relative_path);
        if (ps == PathSafety::Remote) {
            ar.status = AssetCheckStatus::InvalidPath;
            ok = false;
            res.findings.push_back(PdkFinding{
                FindingCode::RemotePathRejected, FindingSeverity::Error, std::nullopt, subj,
                "remote URI asset paths are forbidden; keep all PDK assets local",
            });
        } else if (ps == PathSafety::Traversal) {
            ar.status = AssetCheckStatus::InvalidPath;
            ok = false;
            res.findings.push_back(PdkFinding{
                FindingCode::PathTraversalRejected, FindingSeverity::Error, std::nullopt, subj,
                "asset path must be a normalized relative path inside the PDK root",
            });
        } else {
            const std::filesystem::path rel_fs(a.relative_path);
            const std::filesystem::path full_path = pdk_root / rel_fs;
            if (!options.allow_symlinks && path_has_symlink_under_root(pdk_root, rel_fs)) {
                ar.status = AssetCheckStatus::InvalidPath;
                ok = false;
                res.findings.push_back(PdkFinding{
                    FindingCode::PathTraversalRejected, FindingSeverity::Error, std::nullopt, subj,
                    "symlink asset path rejected by local-only policy",
                });
            } else if (!is_within_root(pdk_root, full_path)) {
                ar.status = AssetCheckStatus::InvalidPath;
                ok = false;
                res.findings.push_back(PdkFinding{
                    FindingCode::PathTraversalRejected, FindingSeverity::Error, std::nullopt, subj,
                    "resolved asset path escapes local PDK root",
                });
            } else if (ok) {
                std::string bytes;
                std::string ferr;
                std::error_code exists_ec;
                if (!std::filesystem::exists(full_path, exists_ec)) {
                    ar.status = AssetCheckStatus::Missing;
                    ok = false;
                    res.findings.push_back(PdkFinding{
                        FindingCode::MissingAsset, FindingSeverity::Error, std::nullopt, subj,
                        "registered PDK asset file is missing",
                    });
                } else if (!read_bounded_file(full_path, kMaxAssetBytes, bytes, ferr)) {
                    ar.status = AssetCheckStatus::ReadError;
                    ok = false;
                    res.findings.push_back(PdkFinding{
                        FindingCode::MissingAsset, FindingSeverity::Error, std::nullopt, subj,
                        "unable to read registered PDK asset file",
                    });
                } else {
                    ar.actual_bytes = static_cast<std::uint64_t>(bytes.size());
                    ar.actual_sha256 = kr::input_sha256(bytes);
                    if (ar.actual_sha256 != a.sha256) {
                        ar.status = AssetCheckStatus::ChecksumMismatch;
                        ok = false;
                        res.findings.push_back(PdkFinding{
                            FindingCode::ChecksumMismatch, FindingSeverity::Error, std::nullopt, subj,
                            "asset SHA-256 digest does not match manifest checksum",
                        });
                    } else if (a.expected_bytes > 0 && ar.actual_bytes != a.expected_bytes) {
                        ar.status = AssetCheckStatus::FileSizeMismatch;
                        ok = false;
                        res.findings.push_back(PdkFinding{
                            FindingCode::FileSizeMismatch, FindingSeverity::Error, std::nullopt, subj,
                            "asset byte count does not match manifest size",
                        });
                    } else {
                        ar.status = AssetCheckStatus::Verified;
                    }
                }
            }
        }

        // Per-asset revision, metal_stack, and unit consistency
        if (!a.revision.empty() && a.revision != m.identity.revision) {
            ok = false;
            res.findings.push_back(PdkFinding{
                FindingCode::RevisionMismatch, FindingSeverity::Error, std::nullopt, subj,
                "asset revision does not match PDK revision",
            });
        }
        if (!a.metal_stack.empty() && a.metal_stack != m.identity.metal_stack) {
            ok = false;
            res.findings.push_back(PdkFinding{
                FindingCode::MetalStackMismatch, FindingSeverity::Error, std::nullopt, subj,
                "asset metal stack does not match PDK metal stack",
            });
        }
        if (!a.unit.empty() && (!is_valid_ic_unit(a.unit) || a.unit != m.grid.length_unit)) {
            ok = false;
            res.findings.push_back(PdkFinding{
                FindingCode::IncompatibleUnits, FindingSeverity::Error, std::nullopt, subj,
                "asset unit is incompatible with PDK grid length unit",
            });
        }

        asset_usable[a.id] = ok;
        res.asset_results.push_back(std::move(ar));
    }

    res.redacted = kit_restricted || any_asset_restricted || !m.restricted_metadata.empty();

    // Deterministic kit fingerprint over sorted asset verification state
    {
        std::ostringstream fp;
        fp << m.identity.schema_version << "|" << m.identity.pdk_id << "|" << m.identity.foundry
           << "|" << m.identity.process << "|" << m.identity.revision << "|"
           << m.identity.metal_stack << "|" << permitted_use_label(m.permitted_use) << "|"
           << confidentiality_label(m.confidentiality) << "|" << m.grid.length_unit << "|"
           << format_double(m.grid.manufacturing_grid) << "|" << m.grid.dbu_per_um << "\n";
        std::vector<const AssetCheckResult*> sorted_assets;
        sorted_assets.reserve(res.asset_results.size());
        for (const auto& ar : res.asset_results) sorted_assets.push_back(&ar);
        std::sort(sorted_assets.begin(), sorted_assets.end(),
                  [](const AssetCheckResult* x, const AssetCheckResult* y) {
                      return x->asset_id < y->asset_id;
                  });
        for (const auto* ar : sorted_assets) {
            fp << ar->asset_id << ":" << asset_kind_label(ar->kind) << ":"
               << (ar->actual_sha256.empty() ? ar->expected_sha256 : ar->actual_sha256) << "\n";
        }
        res.kit_fingerprint_sha256 = kr::input_sha256(fp.str());
    }

    auto asset_subject = [&](const std::string& aid, std::string_view fallback) -> std::string {
        const auto it = asset_index_by_id.find(aid);
        if (it != asset_index_by_id.end()) {
            const auto& ar = res.asset_results[it->second];
            return (kit_restricted || ar.restricted) ? ar.redacted_handle : std::string(fallback);
        }
        return kit_restricted ? "[REDACTED]" : std::string(fallback);
    };

    auto check_asset_ref = [&](const std::string& aid, AssetKind expected_kind,
                               DesignStage stage, std::string_view context) -> bool {
        const auto it = asset_index_by_id.find(aid);
        if (it == asset_index_by_id.end()) {
            res.findings.push_back(PdkFinding{
                FindingCode::BrokenAssetReference, FindingSeverity::Error, stage,
                kit_restricted ? "[REDACTED]" : std::string(context),
                "referenced asset id is not declared in manifest",
            });
            return false;
        }
        const auto& ar = res.asset_results[it->second];
        if (ar.kind != expected_kind) {
            res.findings.push_back(PdkFinding{
                FindingCode::BrokenAssetReference, FindingSeverity::Error, stage,
                (kit_restricted || ar.restricted) ? ar.redacted_handle : std::string(context),
                "referenced asset kind does not match mapping role",
            });
            return false;
        }
        return asset_usable[aid];
    };

    // 6. Supported tool version constraints & active tool authorization
    std::map<std::string, const ToolVersionConstraint*> tool_map;
    std::set<DesignStage> tool_blocked_stages;
    std::set<DesignStage> active_authorized_stages;
    bool any_unauthorized_active_tool = false;

    for (const auto& tc : m.supported_tools) {
        if (!tool_map.emplace(tc.tool, &tc).second) {
            res.findings.push_back(PdkFinding{
                FindingCode::DuplicateIdentifier, FindingSeverity::Error, std::nullopt, tc.tool,
                "duplicate tool constraint in supported_tools",
            });
            continue;
        }
        const auto min_ok = compare_tool_versions(tc.min_version, tc.min_version);
        if (!min_ok) {
            res.findings.push_back(PdkFinding{
                FindingCode::SchemaInvalid, FindingSeverity::Error, std::nullopt, tc.tool,
                "invalid min_version semantic version",
            });
            for (DesignStage s : tc.stages) tool_blocked_stages.insert(s);
        }
        if (!tc.max_version.empty()) {
            const auto cmp = compare_tool_versions(tc.min_version, tc.max_version);
            if (!cmp || *cmp > 0) {
                res.findings.push_back(PdkFinding{
                    FindingCode::SchemaInvalid, FindingSeverity::Error, std::nullopt, tc.tool,
                    "invalid or inverted min_version/max_version range",
                });
                for (DesignStage s : tc.stages) tool_blocked_stages.insert(s);
            }
        }
        for (const auto& av : tc.allowed_versions) {
            if (!compare_tool_versions(av, av)) {
                res.findings.push_back(PdkFinding{
                    FindingCode::SchemaInvalid, FindingSeverity::Error, std::nullopt, tc.tool,
                    "invalid semantic version in allowed_versions",
                });
                for (DesignStage s : tc.stages) tool_blocked_stages.insert(s);
            }
        }
    }

    for (const auto& [tool_name, active_ver] : options.active_tools) {
        const auto it = tool_map.find(tool_name);
        if (it == tool_map.end()) {
            any_unauthorized_active_tool = true;
            res.findings.push_back(PdkFinding{
                FindingCode::UnauthorizedTool, FindingSeverity::Error, std::nullopt, tool_name,
                "tool is not authorized in PDK supported_tools",
            });
            continue;
        }
        const ToolVersionConstraint& tc = *it->second;
        if (!tc.authorized) {
            any_unauthorized_active_tool = true;
            res.findings.push_back(PdkFinding{
                FindingCode::UnauthorizedTool, FindingSeverity::Error,
                tc.stages.empty() ? std::nullopt : std::optional<DesignStage>(tc.stages.front()),
                tool_name, "tool is explicitly marked unauthorized by PDK policy",
            });
            for (DesignStage s : tc.stages) tool_blocked_stages.insert(s);
            continue;
        }
        const auto cmp_min = compare_tool_versions(active_ver, tc.min_version);
        bool ver_ok = cmp_min.has_value() && (*cmp_min >= 0);
        if (ver_ok && !tc.max_version.empty()) {
            const auto cmp_max = compare_tool_versions(active_ver, tc.max_version);
            if (!cmp_max || *cmp_max > 0) ver_ok = false;
        }
        if (ver_ok && !tc.allowed_versions.empty()) {
            bool matched = false;
            for (const auto& av : tc.allowed_versions) {
                const auto c = compare_tool_versions(active_ver, av);
                if (c && *c == 0) {
                    matched = true;
                    break;
                }
            }
            if (!matched) ver_ok = false;
        }
        if (!ver_ok) {
            any_unauthorized_active_tool = true;
            res.findings.push_back(PdkFinding{
                FindingCode::UnsupportedToolVersion, FindingSeverity::Error,
                tc.stages.empty() ? std::nullopt : std::optional<DesignStage>(tc.stages.front()),
                tool_name, "active tool version is outside PDK authorized version range",
            });
            for (DesignStage s : tc.stages) tool_blocked_stages.insert(s);
        } else {
            for (DesignStage s : tc.stages) active_authorized_stages.insert(s);
        }
    }

    auto is_tool_authorized_for_stage = [&](const std::string& tool_name, DesignStage stage) -> bool {
        if (tool_name.empty()) return true;
        const auto it = tool_map.find(tool_name);
        if (it == tool_map.end() || !it->second->authorized) {
            res.findings.push_back(PdkFinding{
                FindingCode::UnauthorizedTool, FindingSeverity::Error, stage, tool_name,
                "referenced stage tool is not authorized in PDK supported_tools",
            });
            return false;
        }
        const auto& stages = it->second->stages;
        if (std::find(stages.begin(), stages.end(), stage) == stages.end()) {
            res.findings.push_back(PdkFinding{
                FindingCode::UnauthorizedTool, FindingSeverity::Error, stage, tool_name,
                "tool is not authorized for this design stage",
            });
            return false;
        }
        return true;
    };

    // 7. Validate domain mappings and compute per-stage readiness
    std::set<std::string> known_devices;
    std::size_t valid_device_libs = 0;
    for (const auto& dl : m.device_libraries) {
        bool ok = check_asset_ref(dl.asset_id, AssetKind::DeviceLibrary, DesignStage::Schematic, dl.name);
        if (!dl.revision.empty() && dl.revision != m.identity.revision) {
            ok = false;
            res.findings.push_back(PdkFinding{
                FindingCode::RevisionMismatch, FindingSeverity::Error, DesignStage::Schematic,
                asset_subject(dl.asset_id, dl.name),
                "device library revision does not match PDK revision",
            });
        }
        if (ok && !dl.devices.empty()) {
            ++valid_device_libs;
            for (const auto& d : dl.devices) known_devices.insert(d);
        }
    }

    std::size_t valid_symbols = 0;
    for (const auto& sym : m.symbols) {
        bool ok = check_asset_ref(sym.asset_id, AssetKind::SymbolLibrary, DesignStage::Schematic, sym.symbol_name);
        if (!known_devices.empty() && !known_devices.contains(sym.device)) {
            ok = false;
            res.findings.push_back(PdkFinding{
                FindingCode::BrokenAssetReference, FindingSeverity::Error, DesignStage::Schematic,
                asset_subject(sym.asset_id, sym.symbol_name),
                "symbol references a device not declared in any valid device library",
            });
        }
        if (sym.pins.empty()) {
            ok = false;
            res.findings.push_back(PdkFinding{
                FindingCode::SchemaInvalid, FindingSeverity::Error, DesignStage::Schematic,
                asset_subject(sym.asset_id, sym.symbol_name), "symbol has no pins",
            });
        }
        if (ok) ++valid_symbols;
    }

    std::size_t valid_pcells = 0;
    for (const auto& pc : m.pcells) {
        bool ok = check_asset_ref(pc.asset_id, AssetKind::PcellScript, DesignStage::Layout, pc.name);
        if (!known_devices.empty() && !known_devices.contains(pc.device)) {
            ok = false;
            res.findings.push_back(PdkFinding{
                FindingCode::BrokenAssetReference, FindingSeverity::Error, DesignStage::Layout,
                asset_subject(pc.asset_id, pc.name),
                "pcell references a device not declared in any valid device library",
            });
        }
        if (pc.grid_snap_nm > 0.0 && grid_valid &&
            !is_integer_multiple(pc.grid_snap_nm, m.grid.manufacturing_grid_nm)) {
            ok = false;
            res.findings.push_back(PdkFinding{
                FindingCode::IncompatibleGrid, FindingSeverity::Error, DesignStage::Layout,
                asset_subject(pc.asset_id, pc.name),
                "pcell grid_snap_nm is not an integer multiple of manufacturing grid",
            });
        }
        if (ok) ++valid_pcells;
    }

    std::size_t valid_corners = 0;
    for (const auto& mc : m.model_corners) {
        bool ok = check_asset_ref(mc.asset_id, AssetKind::ModelCard, DesignStage::Simulation, mc.name);
        if (!is_tool_authorized_for_stage(mc.simulator, DesignStage::Simulation)) {
            ok = false;
            tool_blocked_stages.insert(DesignStage::Simulation);
        }
        if (ok) ++valid_corners;
    }

    // Layer purposes and metal stack check
    const auto stack_metal_count = parse_metal_count_from_stack(m.identity.metal_stack);
    std::set<std::pair<int, int>> seen_gds_pairs;
    bool layers_ok = !m.layer_purposes.empty();
    for (const auto& lp : m.layer_purposes) {
        const std::string lsubj = kit_restricted ? "[REDACTED]" : (lp.name + "." + lp.purpose);
        if (!seen_gds_pairs.emplace(lp.gds_layer, lp.gds_datatype).second) {
            layers_ok = false;
            res.findings.push_back(PdkFinding{
                FindingCode::DuplicateIdentifier, FindingSeverity::Error, DesignStage::Layout, lsubj,
                "duplicate (gds_layer, gds_datatype) pair in layer_purposes",
            });
        }
        if (lp.metal_level.has_value()) {
            if (*lp.metal_level <= 0 ||
                (stack_metal_count.has_value() && *lp.metal_level > *stack_metal_count)) {
                layers_ok = false;
                res.findings.push_back(PdkFinding{
                    FindingCode::MetalStackMismatch, FindingSeverity::Error, DesignStage::Layout, lsubj,
                    "layer metal_level exceeds declared PDK metal_stack",
                });
            }
        }
        if (lp.min_width_nm.has_value() && grid_valid &&
            !is_integer_multiple(*lp.min_width_nm, m.grid.manufacturing_grid_nm)) {
            layers_ok = false;
            res.findings.push_back(PdkFinding{
                FindingCode::IncompatibleGrid, FindingSeverity::Error, DesignStage::Layout, lsubj,
                "layer min_width_nm is not on manufacturing grid",
            });
        }
        if (lp.min_spacing_nm.has_value() && grid_valid &&
            !is_integer_multiple(*lp.min_spacing_nm, m.grid.manufacturing_grid_nm)) {
            layers_ok = false;
            res.findings.push_back(PdkFinding{
                FindingCode::IncompatibleGrid, FindingSeverity::Error, DesignStage::Layout, lsubj,
                "layer min_spacing_nm is not on manufacturing grid",
            });
        }
    }

    // Check LayerMap / TechFile / TapeoutTemplate assets if declared
    bool layer_map_ok = true;
    bool has_layer_map_asset = false;
    bool tech_file_ok = true;
    bool tapeout_template_ok = true;
    for (const auto& a : m.assets) {
        if (a.kind == AssetKind::LayerMap) {
            has_layer_map_asset = true;
            if (!asset_usable[a.id]) layer_map_ok = false;
        } else if (a.kind == AssetKind::TechFile) {
            if (!asset_usable[a.id]) tech_file_ok = false;
        } else if (a.kind == AssetKind::TapeoutTemplate) {
            if (!asset_usable[a.id]) tapeout_template_ok = false;
        }
    }

    // Rule decks
    std::size_t valid_drc_decks = 0;
    std::size_t valid_lvs_decks = 0;
    std::size_t valid_pex_decks = 0;
    for (const auto& rd : m.rule_decks) {
        const DesignStage st = stage_for_rule_deck(rd.kind);
        AssetKind expected_kind = AssetKind::DrcDeck;
        if (rd.kind == RuleDeckKind::Lvs) expected_kind = AssetKind::LvsDeck;
        else if (rd.kind == RuleDeckKind::Pex) expected_kind = AssetKind::PexDeck;

        bool ok = check_asset_ref(rd.asset_id, expected_kind, st, rd.name);
        const std::string rsubj = asset_subject(rd.asset_id, rd.name);
        if (!rd.revision.empty() && rd.revision != m.identity.revision) {
            ok = false;
            res.findings.push_back(PdkFinding{
                FindingCode::RevisionMismatch, FindingSeverity::Error, st, rsubj,
                "rule deck revision does not match PDK revision",
            });
        }
        if (!rd.metal_stack.empty() && rd.metal_stack != m.identity.metal_stack) {
            ok = false;
            res.findings.push_back(PdkFinding{
                FindingCode::MetalStackMismatch, FindingSeverity::Error, st, rsubj,
                "rule deck metal stack does not match PDK metal stack",
            });
        }
        if (!rd.unit.empty() && (!is_valid_ic_unit(rd.unit) || rd.unit != m.grid.length_unit)) {
            ok = false;
            res.findings.push_back(PdkFinding{
                FindingCode::IncompatibleUnits, FindingSeverity::Error, st, rsubj,
                "rule deck unit is incompatible with PDK grid length unit",
            });
        }
        if (!is_tool_authorized_for_stage(rd.tool, st)) {
            ok = false;
            tool_blocked_stages.insert(st);
        }
        if (ok) {
            if (rd.kind == RuleDeckKind::Drc) ++valid_drc_decks;
            else if (rd.kind == RuleDeckKind::Lvs) ++valid_lvs_decks;
            else if (rd.kind == RuleDeckKind::Pex) ++valid_pex_decks;
        }
    }

    // 8. Compute exact stage availability
    for (DesignStage s : tool_blocked_stages) {
        add_reason(stage_reasons, s, "unauthorized_or_unsupported_tool");
    }
    if (any_unauthorized_active_tool) {
        add_reason(stage_reasons, DesignStage::Tapeout, "unauthorized_or_unsupported_tool");
    }
    if (options.require_active_tools_for_stages) {
        for (DesignStage s : kAllStages) {
            if (!active_authorized_stages.contains(s)) {
                add_reason(stage_reasons, s, "no_active_authorized_tool");
            }
        }
    }

    // Schematic
    if (valid_device_libs == 0) {
        add_reason(stage_reasons, DesignStage::Schematic, "missing_or_invalid_device_library");
    }
    if (valid_symbols == 0) {
        add_reason(stage_reasons, DesignStage::Schematic, "missing_or_invalid_symbol_library");
    }

    // Simulation
    if (valid_device_libs == 0) {
        add_reason(stage_reasons, DesignStage::Simulation, "missing_or_invalid_device_library");
    }
    if (valid_corners == 0) {
        add_reason(stage_reasons, DesignStage::Simulation, "missing_or_invalid_model_corner");
    }

    // Layout
    if (!layers_ok) {
        add_reason(stage_reasons, DesignStage::Layout, "missing_or_invalid_layer_purposes");
    }
    if (!layer_map_ok || !tech_file_ok) {
        add_reason(stage_reasons, DesignStage::Layout, "missing_or_invalid_layer_map");
    }
    if (valid_pcells == 0) {
        add_reason(stage_reasons, DesignStage::Layout, "missing_or_invalid_pcell");
    }

    // DRC
    if (!layers_ok || !layer_map_ok || !tech_file_ok) {
        add_reason(stage_reasons, DesignStage::Drc, "prerequisite_stage_unavailable");
    }
    if (valid_drc_decks == 0) {
        add_reason(stage_reasons, DesignStage::Drc, "missing_or_invalid_drc_deck");
    }

    // LVS
    if (!stage_reasons[DesignStage::Schematic].empty() || !layers_ok || !layer_map_ok) {
        add_reason(stage_reasons, DesignStage::Lvs, "prerequisite_stage_unavailable");
    }
    if (valid_lvs_decks == 0) {
        add_reason(stage_reasons, DesignStage::Lvs, "missing_or_invalid_lvs_deck");
    }

    // PEX
    if (!layers_ok || !layer_map_ok || !tech_file_ok) {
        add_reason(stage_reasons, DesignStage::Pex, "prerequisite_stage_unavailable");
    }
    if (valid_pex_decks == 0) {
        add_reason(stage_reasons, DesignStage::Pex, "missing_or_invalid_pex_deck");
    }

    // Tapeout requires Schematic, Simulation, Layout, DRC, LVS + LayerMap + TapeoutTemplate (if declared)
    for (DesignStage req : {DesignStage::Schematic, DesignStage::Simulation, DesignStage::Layout,
                            DesignStage::Drc, DesignStage::Lvs}) {
        if (!stage_reasons[req].empty()) {
            add_reason(stage_reasons, DesignStage::Tapeout, "prerequisite_stage_unavailable");
        }
    }
    if (!has_layer_map_asset || !layer_map_ok) {
        add_reason(stage_reasons, DesignStage::Tapeout, "missing_or_invalid_layer_map");
    }
    if (!tapeout_template_ok) {
        add_reason(stage_reasons, DesignStage::Tapeout, "missing_or_invalid_tapeout_template");
    }

    finalize_stages();

    bool has_error = false;
    for (const auto& f : res.findings) {
        if (f.severity == FindingSeverity::Error) {
            has_error = true;
            break;
        }
    }
    res.valid = res.schema_ok && !has_error;
    res.export_allowed = res.valid && !kit_restricted;
    return res;
}

DistributionExportResult export_pdk_distribution(const std::filesystem::path& manifest_path,
                                                 const std::filesystem::path& dest_dir,
                                                 const ValidationOptions& options) {
    DistributionExportResult out;
    out.validation = validate_pdk_manifest(manifest_path, options);

    if (!out.validation.schema_ok) {
        out.exported = false;
        out.refusal_code = "pdk.export_refused_invalid";
        out.message = "cannot export PDK with invalid manifest schema";
        return out;
    }
    if (out.validation.manifest.is_restricted()) {
        out.exported = false;
        out.refusal_code = "pdk.export_refused_restricted";
        out.message = "cannot copy restricted or non-redistributable PDK to a distribution";
        out.omitted_restricted_assets = out.validation.manifest.assets.size();
        return out;
    }
    if (!out.validation.valid) {
        out.exported = false;
        out.refusal_code = "pdk.export_refused_invalid";
        out.message = "cannot export PDK that failed offline validation";
        return out;
    }

    const std::filesystem::path src_root = manifest_path.parent_path().empty()
                                               ? std::filesystem::path(".")
                                               : manifest_path.parent_path();
    std::error_code ec;
    const auto canon_src = std::filesystem::weakly_canonical(src_root, ec);
    const auto canon_dst = std::filesystem::weakly_canonical(dest_dir, ec);
    if (!ec && (canon_src == canon_dst || is_within_root(canon_src, canon_dst))) {
        out.exported = false;
        out.refusal_code = "pdk.export_refused_destination";
        out.message = "distribution destination must be outside the source PDK directory";
        return out;
    }

    std::filesystem::create_directories(dest_dir, ec);
    if (ec) {
        out.exported = false;
        out.refusal_code = "pdk.export_io_error";
        out.message = "failed to create distribution destination directory";
        return out;
    }

    std::set<std::string> public_asset_ids;
    for (const auto& a : out.validation.manifest.assets) {
        if (a.confidentiality != ConfidentialityLevel::Public) {
            ++out.omitted_restricted_assets;
            continue;
        }
        const std::filesystem::path src_file = src_root / std::filesystem::path(a.relative_path);
        const std::filesystem::path dst_file = dest_dir / std::filesystem::path(a.relative_path);
        std::filesystem::create_directories(dst_file.parent_path(), ec);
        if (ec) {
            out.exported = false;
            out.refusal_code = "pdk.export_io_error";
            out.message = "failed to create asset directory in distribution";
            return out;
        }
        std::filesystem::copy_file(src_file, dst_file, std::filesystem::copy_options::overwrite_existing, ec);
        if (ec) {
            out.exported = false;
            out.refusal_code = "pdk.export_io_error";
            out.message = "failed to copy public redistributable asset";
            return out;
        }
        public_asset_ids.insert(a.id);
        out.copied_relative_paths.push_back(a.relative_path);
    }
    std::sort(out.copied_relative_paths.begin(), out.copied_relative_paths.end());

    const std::string clean_manifest = serialize_public_manifest(out.validation.manifest, public_asset_ids);
    const std::filesystem::path out_manifest = dest_dir / "pdk_manifest.json";
    std::ofstream ofs(out_manifest, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        out.exported = false;
        out.refusal_code = "pdk.export_io_error";
        out.message = "failed to write clean distribution manifest";
        return out;
    }
    ofs.write(clean_manifest.data(), static_cast<std::streamsize>(clean_manifest.size()));
    ofs.close();
    if (!ofs) {
        out.exported = false;
        out.refusal_code = "pdk.export_io_error";
        out.message = "failed to flush clean distribution manifest";
        return out;
    }

    out.exported_manifest_sha256 = kr::input_sha256(clean_manifest);
    out.exported = true;
    out.message = "exported verified redistributable PDK distribution";
    return out;
}

PdkValidationResult PdkRegistry::register_pdk(const std::filesystem::path& manifest_path,
                                              const ValidationOptions& options) {
    auto res = validate_pdk_manifest(manifest_path, options);
    if (!res.valid) return res;

    const std::string& id = res.manifest.identity.pdk_id;
    if (entries_.contains(id)) {
        res.valid = false;
        res.findings.push_back(PdkFinding{
            FindingCode::DuplicateIdentifier, FindingSeverity::Error, std::nullopt,
            res.manifest.is_restricted() ? "[REDACTED]" : id,
            "PDK id is already registered in local registry",
        });
        return res;
    }
    for (const auto& [_, existing] : entries_) {
        const auto& e = existing.validation.manifest.identity;
        const auto& n = res.manifest.identity;
        if (e.foundry == n.foundry && e.process == n.process &&
            e.revision == n.revision && e.metal_stack == n.metal_stack) {
            res.valid = false;
            res.findings.push_back(PdkFinding{
                FindingCode::DuplicateIdentifier, FindingSeverity::Error, std::nullopt,
                res.manifest.is_restricted() ? "[REDACTED]" : id,
                "PDK with same foundry, process, revision and metal stack is already registered",
            });
            return res;
        }
    }

    entries_.emplace(id, RegisteredPdk{manifest_path, res});
    return res;
}

std::optional<RegisteredPdk> PdkRegistry::find(std::string_view pdk_id) const {
    const auto it = entries_.find(std::string(pdk_id));
    if (it == entries_.end()) return std::nullopt;
    return it->second;
}

std::optional<RegisteredPdk> PdkRegistry::find(std::string_view foundry,
                                               std::string_view process,
                                               std::string_view revision,
                                               std::string_view metal_stack) const {
    for (const auto& [_, entry] : entries_) {
        const auto& id = entry.validation.manifest.identity;
        if (id.foundry == foundry && id.process == process &&
            id.revision == revision && id.metal_stack == metal_stack) {
            return entry;
        }
    }
    return std::nullopt;
}

bool PdkRegistry::unregister_pdk(std::string_view pdk_id) {
    return entries_.erase(std::string(pdk_id)) > 0;
}

std::vector<RegisteredPdk> PdkRegistry::list() const {
    std::vector<RegisteredPdk> out;
    out.reserve(entries_.size());
    for (const auto& [_, entry] : entries_) out.push_back(entry);
    return out;
}

std::string PdkRegistry::report_json() const {
    std::ostringstream oss;
    oss << "{\"schema\":\"kr.pdk-registry.v1\",\"count\":" << entries_.size() << ",\"pdks\":[";
    bool first = true;
    for (const auto& [_, entry] : entries_) {
        if (!first) oss << ",";
        first = false;
        oss << entry.validation.json();
    }
    oss << "]}";
    return oss.str();
}

}  // namespace kr::pdk
