// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/part_data.hpp"
#include "kr/spice_sim.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <locale>
#include <set>
#include <sstream>
#include <stdexcept>
#include <system_error>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <process.h>
#else
#include <unistd.h>
#endif

namespace kr {
namespace {

// ---------------------------------------------------------------------------
// ASCII & string helpers
// ---------------------------------------------------------------------------

char to_upper_ascii(char c) {
    if (c >= 'a' && c <= 'z') return static_cast<char>(c - ('a' - 'A'));
    return c;
}

char to_lower_ascii(char c) {
    if (c >= 'A' && c <= 'Z') return static_cast<char>(c + ('a' - 'A'));
    return c;
}

using detail::is_ascii_space;

std::string trim_ascii(std::string_view sv) {
    std::size_t b = 0;
    while (b < sv.size() && is_ascii_space(sv[b])) ++b;
    std::size_t e = sv.size();
    while (e > b && is_ascii_space(sv[e - 1])) --e;
    return std::string(sv.substr(b, e - b));
}

std::string normalize_identity_token(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    bool in_ws = true;
    for (char c : sv) {
        if (is_ascii_space(c)) {
            if (!in_ws) {
                out.push_back(' ');
                in_ws = true;
            }
        } else {
            if (c == '|') c = '/';
            out.push_back(to_upper_ascii(c));
            in_ws = false;
        }
    }
    if (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

std::string lower_ascii_str(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) out.push_back(to_lower_ascii(c));
    return out;
}

std::string upper_ascii_str(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) out.push_back(to_upper_ascii(c));
    return out;
}

// ---------------------------------------------------------------------------
// Clean-room FIPS 180-4 SHA-256 (bit-identical to Python hashlib.sha256)
// ---------------------------------------------------------------------------

std::uint32_t rotr32(std::uint32_t x, unsigned n) {
    return (x >> n) | (x << (32u - n));
}

}  // namespace

std::string input_sha256(std::string_view input) {
    static constexpr std::array<std::uint32_t, 64> kK = {
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
        0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
        0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
        0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
        0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
        0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
        0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
        0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
        0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
        0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
        0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
        0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
        0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
        0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
        0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
        0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
    };

    std::array<std::uint32_t, 8> h = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
    };

    const std::uint64_t bit_len = static_cast<std::uint64_t>(input.size()) * 8u;
    std::vector<std::uint8_t> msg(input.size());
    for (std::size_t i = 0; i < input.size(); ++i) {
        msg[i] = static_cast<std::uint8_t>(static_cast<unsigned char>(input[i]));
    }
    msg.push_back(0x80u);
    while ((msg.size() % 64u) != 56u) msg.push_back(0x00u);
    for (int shift = 56; shift >= 0; shift -= 8) {
        msg.push_back(static_cast<std::uint8_t>((bit_len >> shift) & 0xFFu));
    }

    std::array<std::uint32_t, 64> w{};
    for (std::size_t off = 0; off < msg.size(); off += 64u) {
        for (std::size_t i = 0; i < 16u; ++i) {
            const std::size_t p = off + i * 4u;
            w[i] = (static_cast<std::uint32_t>(msg[p]) << 24) |
                   (static_cast<std::uint32_t>(msg[p + 1u]) << 16) |
                   (static_cast<std::uint32_t>(msg[p + 2u]) << 8) |
                   static_cast<std::uint32_t>(msg[p + 3u]);
        }
        for (std::size_t i = 16u; i < 64u; ++i) {
            const std::uint32_t s0 = rotr32(w[i - 15u], 7) ^ rotr32(w[i - 15u], 18) ^ (w[i - 15u] >> 3);
            const std::uint32_t s1 = rotr32(w[i - 2u], 17) ^ rotr32(w[i - 2u], 19) ^ (w[i - 2u] >> 10);
            w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
        }
        std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
        std::uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
        for (std::size_t i = 0; i < 64u; ++i) {
            const std::uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
            const std::uint32_t ch = (e & f) ^ ((~e) & g);
            const std::uint32_t temp1 = hh + S1 + ch + kK[i] + w[i];
            const std::uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
            const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const std::uint32_t temp2 = S0 + maj;
            hh = g;
            g = f;
            f = e;
            e = d + temp1;
            d = c;
            c = b;
            b = a;
            a = temp1 + temp2;
        }
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
        h[4] += e;
        h[5] += f;
        h[6] += g;
        h[7] += hh;
    }

    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(64);
    for (std::uint32_t word : h) {
        for (int shift = 28; shift >= 0; shift -= 4) {
            out.push_back(kHex[(word >> shift) & 0xFu]);
        }
    }
    return out;
}

namespace {
// ---------------------------------------------------------------------------
// Deterministic ISO-8601 UTC timestamp parser (no timezone/locale dependence)
// ---------------------------------------------------------------------------

bool parse_int_fixed(std::string_view sv, int& out) {
    if (sv.empty()) return false;
    int val = 0;
    for (char c : sv) {
        if (c < '0' || c > '9') return false;
        val = val * 10 + (c - '0');
    }
    out = val;
    return true;
}

std::int64_t days_from_civil(int y, unsigned m, unsigned d) {
    y -= (m <= 2u) ? 1 : 0;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153u * (m + (m > 2u ? static_cast<unsigned>(-3) : 9u)) + 2u) / 5u + d - 1u;
    const unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return static_cast<std::int64_t>(era) * 146097 + static_cast<std::int64_t>(doe) - 719468;
}

std::optional<std::int64_t> parse_iso8601_utc_seconds(std::string_view ts) {
    // Accepts "YYYY-MM-DD" or "YYYY-MM-DDTHH:MM:SSZ"
    if (ts.size() < 10) return std::nullopt;
    if (ts[4] != '-' || ts[7] != '-') return std::nullopt;
    int year = 0, month = 0, day = 0;
    if (!parse_int_fixed(ts.substr(0, 4), year) ||
        !parse_int_fixed(ts.substr(5, 2), month) ||
        !parse_int_fixed(ts.substr(8, 2), day)) {
        return std::nullopt;
    }
    if (month < 1 || month > 12 || day < 1 || day > 31) return std::nullopt;
    int hour = 0, minute = 0, second = 0;
    if (ts.size() > 10) {
        if (ts.size() < 19 || (ts[10] != 'T' && ts[10] != 't') || ts[13] != ':' || ts[16] != ':') {
            return std::nullopt;
        }
        if (!parse_int_fixed(ts.substr(11, 2), hour) ||
            !parse_int_fixed(ts.substr(14, 2), minute) ||
            !parse_int_fixed(ts.substr(17, 2), second)) {
            return std::nullopt;
        }
        if (hour > 23 || minute > 59 || second > 60) return std::nullopt;
    }
    const std::int64_t days = days_from_civil(year, static_cast<unsigned>(month), static_cast<unsigned>(day));
    return days * 86400 + static_cast<std::int64_t>(hour) * 3600 +
           static_cast<std::int64_t>(minute) * 60 + static_cast<std::int64_t>(second);
}

using detail::JsonValue;
using detail::StrictJsonParser;

// ---------------------------------------------------------------------------
// Canonical locale-independent JSON writer helpers
// ---------------------------------------------------------------------------

void append_json_string(std::string& out, std::string_view s) {
    out.push_back('"');
    for (unsigned char c : s) {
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
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
}

void append_json_number(std::string& out, double v) {
    if (v == 0.0) v = 0.0;  // canonicalize -0.0 -> 0.0
    char buf[64];
    const auto res = std::to_chars(buf, buf + sizeof(buf), v);
    if (res.ec == std::errc{}) {
        out.append(buf, res.ptr);
    } else {
        out += "0";
    }
}

void append_indent(std::string& out, int level) {
    out.append(static_cast<std::size_t>(level) * 2u, ' ');
}

// ---------------------------------------------------------------------------
// Rating field descriptors (shared by validation, serialization, parsing, audit)
// ---------------------------------------------------------------------------

struct RatingFieldSpec {
    const char* name;
    const char* default_unit;
    PartQualifiedValue PartThermalElectricalRecord::*member;
    bool require_non_negative;
    bool require_unit_interval;
    bool forbid_typical_only;
};

const std::array<RatingFieldSpec, 24>& rating_field_specs() {
    // Sorted lexicographically by JSON key name for canonical JSON emission.
    static const std::array<RatingFieldSpec, 24> kSpecs = {{
        {"dc_resistance_ohm", "ohm", &PartThermalElectricalRecord::dc_resistance_ohm, true, false, false},
        {"dropout_v", "V", &PartThermalElectricalRecord::dropout_v, true, false, false},
        {"efficiency_typical", "ratio", &PartThermalElectricalRecord::efficiency_typical, true, true, false},
        {"esl_h", "H", &PartThermalElectricalRecord::esl_h, true, false, false},
        {"max_current_a", "A", &PartThermalElectricalRecord::max_current_a, true, false, true},
        {"max_power_w", "W", &PartThermalElectricalRecord::max_power_w, true, false, true},
        {"nominal_capacitance_f", "F", &PartThermalElectricalRecord::nominal_capacitance_f, true, false, false},
        {"nominal_inductance_h", "H", &PartThermalElectricalRecord::nominal_inductance_h, true, false, false},
        {"nominal_resistance_ohm", "ohm", &PartThermalElectricalRecord::nominal_resistance_ohm, true, false, false},
        {"quiescent_current_a", "A", &PartThermalElectricalRecord::quiescent_current_a, true, false, false},
        {"rated_voltage_v", "V", &PartThermalElectricalRecord::rated_voltage_v, true, false, true},
        {"rds_on_max_ohm", "ohm", &PartThermalElectricalRecord::rds_on_max_ohm, true, false, true},
        {"rms_current_a", "A", &PartThermalElectricalRecord::rms_current_a, true, false, false},
        {"saturation_current_a", "A", &PartThermalElectricalRecord::saturation_current_a, true, false, false},
        {"t_ambient_max_c", "C", &PartThermalElectricalRecord::t_ambient_max_c, false, false, true},
        {"t_case_max_c", "C", &PartThermalElectricalRecord::t_case_max_c, false, false, true},
        {"t_j_max_c", "C", &PartThermalElectricalRecord::t_j_max_c, false, false, true},
        {"theta_ja_c_per_w", "C/W", &PartThermalElectricalRecord::theta_ja_c_per_w, true, false, false},
        {"theta_jb_c_per_w", "C/W", &PartThermalElectricalRecord::theta_jb_c_per_w, true, false, false},
        {"theta_jc_c_per_w", "C/W", &PartThermalElectricalRecord::theta_jc_c_per_w, true, false, false},
        {"v_in_max_v", "V", &PartThermalElectricalRecord::v_in_max_v, false, false, false},
        {"v_in_min_v", "V", &PartThermalElectricalRecord::v_in_min_v, false, false, false},
        {"v_out_nominal_v", "V", &PartThermalElectricalRecord::v_out_nominal_v, false, false, false},
        {"v_ref_v", "V", &PartThermalElectricalRecord::v_ref_v, false, false, false},
    }};
    return kSpecs;
}

const RatingFieldSpec* find_rating_spec(std::string_view name) {
    for (const auto& spec : rating_field_specs()) {
        if (name == spec.name) return &spec;
    }
    return nullptr;
}

// ---------------------------------------------------------------------------
// JSON serialization & deserialization of PartProvenance & records
// ---------------------------------------------------------------------------

void serialize_provenance(std::string& out, const PartProvenance& p, int indent) {
    out += "{\n";
    append_indent(out, indent + 1);
    out += "\"datasheet_ref\": ";
    append_json_string(out, p.datasheet_ref);
    out += ",\n";
    append_indent(out, indent + 1);
    out += "\"excerpt\": ";
    append_json_string(out, p.excerpt);
    out += ",\n";
    append_indent(out, indent + 1);
    out += "\"fetched_utc\": ";
    append_json_string(out, p.fetched_utc);
    out += ",\n";
    append_indent(out, indent + 1);
    out += "\"provider\": ";
    append_json_string(out, p.provider);
    out += ",\n";
    append_indent(out, indent + 1);
    out += "\"read_method\": ";
    append_json_string(out, p.read_method);
    out += ",\n";
    append_indent(out, indent + 1);
    out += "\"reviewed_by_manufacturer\": ";
    out += (p.reviewed_by_manufacturer ? "true" : "false");
    out += ",\n";
    append_indent(out, indent + 1);
    out += "\"schema_version\": ";
    out += std::to_string(p.schema_version);
    out += ",\n";
    append_indent(out, indent + 1);
    out += "\"source_url\": ";
    append_json_string(out, p.source_url);
    out += ",\n";
    append_indent(out, indent + 1);
    out += "\"typical_vs_max_warning\": ";
    out += (p.typical_vs_max_warning ? "true" : "false");
    out += ",\n";
    append_indent(out, indent + 1);
    out += "\"user_corrected\": ";
    out += (p.user_corrected ? "true" : "false");
    out += "\n";
    append_indent(out, indent);
    out += "}";
}

bool get_opt_string(const std::map<std::string, JsonValue>& obj, const char* key,
                    std::string& out, std::string& error) {
    const auto it = obj.find(key);
    if (it == obj.end() || it->second.kind == JsonValue::Kind::Null) {
        out.clear();
        return true;
    }
    if (it->second.kind != JsonValue::Kind::String) {
        error = std::string("expected string for field '") + key + "'";
        return false;
    }
    out = it->second.str_val;
    return true;
}

bool get_opt_bool(const std::map<std::string, JsonValue>& obj, const char* key,
                  bool& out, bool default_val, std::string& error) {
    const auto it = obj.find(key);
    if (it == obj.end() || it->second.kind == JsonValue::Kind::Null) {
        out = default_val;
        return true;
    }
    if (it->second.kind != JsonValue::Kind::Bool) {
        error = std::string("expected boolean for field '") + key + "'";
        return false;
    }
    out = it->second.bool_val;
    return true;
}

bool parse_provenance(const JsonValue& jv, PartProvenance& out, std::string& error) {
    if (jv.kind != JsonValue::Kind::Object) {
        error = "provenance must be a JSON object";
        return false;
    }
    const auto& obj = jv.obj_val;
    if (!get_opt_string(obj, "provider", out.provider, error) ||
        !get_opt_string(obj, "source_url", out.source_url, error) ||
        !get_opt_string(obj, "datasheet_ref", out.datasheet_ref, error) ||
        !get_opt_string(obj, "excerpt", out.excerpt, error) ||
        !get_opt_string(obj, "fetched_utc", out.fetched_utc, error) ||
        !get_opt_string(obj, "read_method", out.read_method, error) ||
        !get_opt_bool(obj, "reviewed_by_manufacturer", out.reviewed_by_manufacturer, false, error) ||
        !get_opt_bool(obj, "typical_vs_max_warning", out.typical_vs_max_warning, false, error) ||
        !get_opt_bool(obj, "user_corrected", out.user_corrected, false, error)) {
        return false;
    }
    const auto sv_it = obj.find("schema_version");
    if (sv_it != obj.end()) {
        if (sv_it->second.kind != JsonValue::Kind::Number ||
            std::floor(sv_it->second.num_val) != sv_it->second.num_val) {
            error = "provenance.schema_version must be an integer";
            return false;
        }
        out.schema_version = static_cast<int>(sv_it->second.num_val);
    } else {
        out.schema_version = kPartDataSchemaVersion;
    }
    return true;
}

bool parse_record_json(const JsonValue& jv, PartThermalElectricalRecord& rec, std::string& error) {
    if (jv.kind != JsonValue::Kind::Object) {
        error = "cache entry must be a JSON object";
        return false;
    }
    const auto& obj = jv.obj_val;

    // key
    const auto key_it = obj.find("key");
    if (key_it == obj.end() || key_it->second.kind != JsonValue::Kind::Object) {
        error = "cache entry missing object 'key'";
        return false;
    }
    const auto& kobj = key_it->second.obj_val;
    if (!get_opt_string(kobj, "mpn", rec.key.mpn, error) ||
        !get_opt_string(kobj, "manufacturer", rec.key.manufacturer, error) ||
        !get_opt_string(kobj, "value", rec.key.value, error) ||
        !get_opt_string(kobj, "footprint_name", rec.key.footprint_name, error) ||
        !get_opt_string(kobj, "package_hint", rec.key.package_hint, error)) {
        return false;
    }

    // role
    std::string role_str;
    if (!get_opt_string(obj, "role", role_str, error)) return false;
    if (role_str.empty()) {
        rec.role = PartRole::Unknown;
    } else {
        const auto parsed_role = parse_part_role(role_str);
        if (!parsed_role) {
            error = "unknown part role '" + role_str + "'";
            return false;
        }
        rec.role = *parsed_role;
    }

    if (!get_opt_bool(obj, "not_found", rec.not_found, false, error)) return false;

    // provenance
    const auto prov_it = obj.find("provenance");
    if (prov_it == obj.end()) {
        error = "cache entry missing 'provenance'";
        return false;
    }
    if (!parse_provenance(prov_it->second, rec.provenance, error)) return false;

    // secondary_provenances (optional)
    const auto sp_it = obj.find("secondary_provenances");
    if (sp_it != obj.end() && sp_it->second.kind != JsonValue::Kind::Null) {
        if (sp_it->second.kind != JsonValue::Kind::Array) {
            error = "secondary_provenances must be a JSON array";
            return false;
        }
        for (const auto& elem : sp_it->second.arr_val) {
            PartProvenance sp;
            if (!parse_provenance(elem, sp, error)) return false;
            rec.secondary_provenances.push_back(std::move(sp));
        }
    }

    // ratings
    const auto rat_it = obj.find("ratings");
    if (rat_it != obj.end() && rat_it->second.kind != JsonValue::Kind::Null) {
        if (rat_it->second.kind != JsonValue::Kind::Object) {
            error = "ratings must be a JSON object";
            return false;
        }
        for (const auto& [fname, fval] : rat_it->second.obj_val) {
            const RatingFieldSpec* spec = find_rating_spec(fname);
            if (!spec) {
                error = "unknown rating field '" + fname + "'";
                return false;
            }
            if (fval.kind == JsonValue::Kind::Null) continue;
            if (fval.kind != JsonValue::Kind::Object) {
                error = "rating '" + fname + "' must be a JSON object";
                return false;
            }
            PartQualifiedValue qv;
            const auto& fobj = fval.obj_val;
            const auto val_it = fobj.find("value");
            if (val_it != fobj.end() && val_it->second.kind != JsonValue::Kind::Null) {
                if (val_it->second.kind != JsonValue::Kind::Number) {
                    error = "rating '" + fname + ".value' must be a number";
                    return false;
                }
                qv.value = val_it->second.num_val;
            }
            std::string qstr;
            if (!get_opt_string(fobj, "qualification", qstr, error)) return false;
            if (!qstr.empty()) {
                const auto parsed_q = parse_part_value_qualification(qstr);
                if (!parsed_q) {
                    error = "unknown qualification '" + qstr + "' on rating '" + fname + "'";
                    return false;
                }
                qv.qualification = *parsed_q;
            }
            if (!get_opt_string(fobj, "conditions", qv.conditions, error) ||
                !get_opt_string(fobj, "unit", qv.unit, error)) {
                return false;
            }
            rec.*(spec->member) = std::move(qv);
        }
    }

    // dc_bias_capacitance (optional, Plan item 342)
    const auto dcb_it = obj.find("dc_bias_capacitance");
    if (dcb_it != obj.end() && dcb_it->second.kind != JsonValue::Kind::Null) {
        if (dcb_it->second.kind != JsonValue::Kind::Object) {
            error = "dc_bias_capacitance must be a JSON object";
            return false;
        }
        const auto& dobj = dcb_it->second.obj_val;
        std::string qstr;
        if (!get_opt_string(dobj, "qualification", qstr, error) ||
            !get_opt_string(dobj, "conditions", rec.dc_bias_capacitance.conditions, error) ||
            !get_opt_string(dobj, "source", rec.dc_bias_capacitance.source, error) ||
            !get_opt_string(dobj, "unit", rec.dc_bias_capacitance.unit, error)) {
            return false;
        }
        if (rec.dc_bias_capacitance.unit.empty()) rec.dc_bias_capacitance.unit = "F";
        if (!qstr.empty()) {
            const auto parsed_q = parse_part_value_qualification(qstr);
            if (!parsed_q) {
                error = "unknown qualification '" + qstr + "' on dc_bias_capacitance";
                return false;
            }
            rec.dc_bias_capacitance.qualification = *parsed_q;
        }
        const auto pts_it = dobj.find("points");
        if (pts_it != dobj.end() && pts_it->second.kind != JsonValue::Kind::Null) {
            if (pts_it->second.kind != JsonValue::Kind::Array) {
                error = "dc_bias_capacitance.points must be a JSON array";
                return false;
            }
            for (const auto& pt_val : pts_it->second.arr_val) {
                if (pt_val.kind != JsonValue::Kind::Object) {
                    error = "dc_bias_capacitance point must be a JSON object";
                    return false;
                }
                const auto& pobj = pt_val.obj_val;
                const auto v_it = pobj.find("dc_voltage_v");
                const auto c_it = pobj.find("capacitance_f");
                if (v_it == pobj.end() || v_it->second.kind != JsonValue::Kind::Number ||
                    c_it == pobj.end() || c_it->second.kind != JsonValue::Kind::Number) {
                    error = "dc_bias_capacitance point requires numeric 'dc_voltage_v' and 'capacitance_f'";
                    return false;
                }
                rec.dc_bias_capacitance.points.push_back({v_it->second.num_val, c_it->second.num_val});
            }
        }
    }

    // derating_curve
    const auto dc_it = obj.find("derating_curve");
    if (dc_it != obj.end() && dc_it->second.kind != JsonValue::Kind::Null) {
        if (dc_it->second.kind != JsonValue::Kind::Array) {
            error = "derating_curve must be a JSON array";
            return false;
        }
        for (const auto& pt_val : dc_it->second.arr_val) {
            if (pt_val.kind != JsonValue::Kind::Object) {
                error = "derating_curve element must be a JSON object";
                return false;
            }
            const auto& pobj = pt_val.obj_val;
            const auto t_it = pobj.find("temp_c");
            const auto f_it = pobj.find("derating_factor");
            if (t_it == pobj.end() || t_it->second.kind != JsonValue::Kind::Number ||
                f_it == pobj.end() || f_it->second.kind != JsonValue::Kind::Number) {
                error = "derating_curve point requires numeric 'temp_c' and 'derating_factor'";
                return false;
            }
            rec.derating_curve.push_back({t_it->second.num_val, f_it->second.num_val});
        }
    }

    // pin_roles
    const auto pr_it = obj.find("pin_roles");
    if (pr_it != obj.end() && pr_it->second.kind != JsonValue::Kind::Null) {
        if (pr_it->second.kind != JsonValue::Kind::Object) {
            error = "pin_roles must be a JSON object";
            return false;
        }
        for (const auto& [pin, rval] : pr_it->second.obj_val) {
            if (rval.kind != JsonValue::Kind::String) {
                error = "pin_roles['" + pin + "'] must be a string";
                return false;
            }
            rec.pin_roles[pin] = rval.str_val;
        }
    }

    // layout_rules (optional, Plan item 115)
    const auto lr_it = obj.find("layout_rules");
    if (lr_it != obj.end() && lr_it->second.kind != JsonValue::Kind::Null) {
        if (lr_it->second.kind != JsonValue::Kind::Array) {
            error = "layout_rules must be a JSON array";
            return false;
        }
        for (const auto& elem : lr_it->second.arr_val) {
            if (elem.kind != JsonValue::Kind::Object) {
                error = "layout_rules element must be a JSON object";
                return false;
            }
            PartLayoutRuleNote note;
            if (!get_opt_string(elem.obj_val, "text", note.text, error)) return false;
            if (!get_opt_string(elem.obj_val, "section_ref", note.section_ref, error)) return false;
            const auto pg_it = elem.obj_val.find("page_number");
            if (pg_it != elem.obj_val.end() && pg_it->second.kind != JsonValue::Kind::Null) {
                if (pg_it->second.kind != JsonValue::Kind::Number) {
                    error = "layout_rules.page_number must be numeric";
                    return false;
                }
                note.page_number = static_cast<int>(pg_it->second.num_val);
            }
            if (!note.text.empty()) rec.layout_rules.push_back(std::move(note));
        }
    }

    return true;
}

// ---------------------------------------------------------------------------
// Package hint & role inference for board extraction
// ---------------------------------------------------------------------------

std::string infer_package_hint(std::string_view footprint_name) {
    // Strip library prefix before ':' if present.
    const std::size_t colon = footprint_name.find(':');
    const std::string_view local = (colon != std::string_view::npos)
                                       ? footprint_name.substr(colon + 1)
                                       : footprint_name;
    const std::string up = upper_ascii_str(local);

    // Check common named IC / discrete packages first.
    static constexpr const char* kNamedPrefixes[] = {
        "LQFP-", "TQFP-", "PQFP-", "QFP-", "QFN-", "WQFN-", "DFN-", "WSON-", "VSON-",
        "BGA-", "TFBGA-", "LFBGA-", "SOIC-", "SOP-", "SSOP-", "TSSOP-", "MSOP-", "VSSOP-",
        "SOT-23", "SOT-223", "SOT-89", "SOT-323", "SOT-363", "SOT-563", "SC-70",
        "SOD-123", "SOD-323", "SOD-523", "TO-220", "TO-252", "TO-263", "TO-92",
        "DPAK", "D2PAK", "SMA", "SMB", "SMC", "DIP-",
    };
    for (const char* pref : kNamedPrefixes) {
        const std::string_view psv(pref);
        const std::size_t pos = up.find(psv);
        if (pos != std::string::npos) {
            std::size_t end = pos + psv.size();
            if (psv.back() == '-') {
                while (end < up.size() && (std::isdigit(static_cast<unsigned char>(up[end])) || up[end] == '-')) {
                    ++end;
                }
                if (end > pos + psv.size() && up[end - 1] == '-') --end;
            } else if (end < up.size() && up[end] == '-') {
                ++end;
                while (end < up.size() && std::isdigit(static_cast<unsigned char>(up[end]))) ++end;
            }
            return up.substr(pos, end - pos);
        }
    }

    // Check imperial SMD passive size codes (0201..2512) bounded by non-digits.
    static constexpr const char* kImperialSizes[] = {
        "0201", "0402", "0603", "0805", "1206", "1210", "1812", "2010", "2512",
    };
    for (const char* code : kImperialSizes) {
        std::size_t pos = 0;
        while ((pos = up.find(code, pos)) != std::string::npos) {
            const bool left_ok = (pos == 0) || !std::isdigit(static_cast<unsigned char>(up[pos - 1]));
            const std::size_t end = pos + 4;
            const bool right_ok = (end == up.size()) || !std::isdigit(static_cast<unsigned char>(up[end]));
            if (left_ok && right_ok) return std::string(code);
            pos += 1;
        }
    }
    return trim_ascii(local);
}

PartRole infer_part_role(std::string_view ref, std::string_view value, std::string_view fp_name) {
    // Extract leading alphabetic prefix of reference designator.
    std::string prefix;
    for (char c : ref) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) {
            prefix.push_back(to_upper_ascii(c));
        } else {
            break;
        }
    }
    const std::string val_up = upper_ascii_str(value);
    const std::string fp_up = upper_ascii_str(fp_name);

    if (prefix == "FB") return PartRole::FerriteBead;
    if (prefix == "LED") return PartRole::Led;
    if (prefix == "R" || prefix == "RN" || prefix == "RV") return PartRole::Resistor;
    if (prefix == "C") return PartRole::Capacitor;
    if (prefix == "L") return PartRole::Inductor;
    if (prefix == "F" || prefix == "FU") return PartRole::Fuse;
    if (prefix == "Y" || prefix == "X") return PartRole::Crystal;
    if (prefix == "J" || prefix == "P" || prefix == "CON" || prefix == "CN") return PartRole::Connector;
    if (prefix == "D") {
        if (val_up.find("LED") != std::string::npos || fp_up.find("LED") != std::string::npos) {
            return PartRole::Led;
        }
        return PartRole::Diode;
    }
    if (prefix == "Q") {
        if (val_up.find("2N") != std::string::npos || val_up.find("BC") != std::string::npos ||
            val_up.find("MMBT") != std::string::npos || val_up.find("NPN") != std::string::npos ||
            val_up.find("PNP") != std::string::npos) {
            return PartRole::Bjt;
        }
        return PartRole::Mosfet;
    }
    if (prefix == "U" || prefix == "IC") {
        if (val_up.find("LDO") != std::string::npos || val_up.find("AMS1117") != std::string::npos ||
            val_up.find("LM1117") != std::string::npos || val_up.find("AP2112") != std::string::npos) {
            return PartRole::LdoRegulator;
        }
        if (val_up.find("TPS54") != std::string::npos || val_up.find("TPS62") != std::string::npos ||
            val_up.find("MP1584") != std::string::npos || val_up.find("LM2596") != std::string::npos ||
            val_up.find("BUCK") != std::string::npos || val_up.find("BOOST") != std::string::npos) {
            return PartRole::SwitchingRegulator;
        }
        if (val_up.find("STM32") != std::string::npos || val_up.find("RP2040") != std::string::npos ||
            val_up.find("RP2350") != std::string::npos || val_up.find("ESP32") != std::string::npos ||
            val_up.find("ATMEGA") != std::string::npos || val_up.find("PIC1") != std::string::npos) {
            return PartRole::Microcontroller;
        }
        if (val_up.find("ICE40") != std::string::npos || val_up.find("ECP5") != std::string::npos ||
            val_up.find("XC6") != std::string::npos || val_up.find("XC7") != std::string::npos ||
            val_up.find("FPGA") != std::string::npos) {
            return PartRole::Fpga;
        }
        return PartRole::IcOther;
    }
    return PartRole::Unknown;
}

bool is_property_alias(std::string_view key_lower, std::initializer_list<const char*> aliases) {
    for (const char* a : aliases) {
        if (key_lower == a) return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Merging records across layered providers (manufacturer datasheet first)
// ---------------------------------------------------------------------------

bool record_missing_thermal_or_core(const PartThermalElectricalRecord& rec) {
    if (rec.not_found) return true;
    // Active / power parts often need thermal data from a second provider (e.g. Zenode).
    return !rec.theta_ja_c_per_w.has_value() || !rec.t_j_max_c.has_value();
}

void merge_provider_records(PartThermalElectricalRecord& dst, const PartThermalElectricalRecord& src) {
    if (src.not_found) return;
    if (dst.not_found) {
        dst = src;
        return;
    }
    const bool src_more_authoritative =
        src.provenance.reviewed_by_manufacturer && !dst.provenance.reviewed_by_manufacturer;

    if (dst.role == PartRole::Unknown && src.role != PartRole::Unknown) {
        dst.role = src.role;
    }
    for (const auto& spec : rating_field_specs()) {
        PartQualifiedValue& d = dst.*(spec.member);
        const PartQualifiedValue& s = src.*(spec.member);
        if (!s.has_value()) continue;
        if (!d.has_value()) {
            d = s;
        } else if (src_more_authoritative &&
                   !(d.qualification == PartValueQualification::ExactMax &&
                     s.qualification == PartValueQualification::TypicalOnly)) {
            d = s;
        } else if (d.qualification == PartValueQualification::TypicalOnly &&
                   s.qualification == PartValueQualification::ExactMax) {
            d = s;
        }
    }
    if (dst.derating_curve.empty() && !src.derating_curve.empty()) {
        dst.derating_curve = src.derating_curve;
    }
    if (dst.dc_bias_capacitance.empty() && !src.dc_bias_capacitance.empty()) {
        dst.dc_bias_capacitance = src.dc_bias_capacitance;
    }
    for (const auto& [pin, role] : src.pin_roles) {
        if (dst.pin_roles.find(pin) == dst.pin_roles.end()) {
            dst.pin_roles.emplace(pin, role);
        }
    }
    const bool combined_warn =
        dst.provenance.typical_vs_max_warning || src.provenance.typical_vs_max_warning;
    if (src_more_authoritative) {
        PartProvenance old_primary = dst.provenance;
        dst.provenance = src.provenance;
        dst.secondary_provenances.push_back(std::move(old_primary));
    } else {
        dst.secondary_provenances.push_back(src.provenance);
    }
    dst.provenance.typical_vs_max_warning = combined_warn;
}

// ---------------------------------------------------------------------------
// Atomic file write helper
// ---------------------------------------------------------------------------

std::atomic<std::uint64_t> g_temp_file_counter{0};

std::uint64_t current_pid() {
#ifdef _WIN32
    return static_cast<std::uint64_t>(_getpid());
#else
    return static_cast<std::uint64_t>(getpid());
#endif
}

}  // namespace

std::string lint_spice_model(std::string_view bytes, std::string_view source) {
    const auto text = lower_ascii_str(bytes);
    for (unsigned char c : text)
        if ((c < 32 && !is_ascii_space(static_cast<char>(c))) || c == 127)
            throw std::runtime_error("Binary SPICE model");
    for (const auto* marker : {"<html", "<!doctype", "<body", "<form", "<script", ".prot",
                               ".unprotect", "encrypted", "begin_protected"})
        if (text.find(marker) != std::string::npos)
            throw std::runtime_error("HTML or protected SPICE model");

    // Resolve forward references after reading the entire local library.
    struct Scope {
        std::set<std::string> models, parameters, devices, expressions;
    };
    std::map<std::string, Scope> scopes;
    auto& global = scopes[""];
    auto* scope = &global;
    std::set<std::string> calls;
    std::vector<std::string> cards;
    std::istringstream input(text);
    for (std::string line; std::getline(input, line);) {
        line = trim_ascii(line.substr(0, line.find_first_of(";$")));
        if (line.empty() || line.front() == '*') continue;
        if (line.front() != '+') cards.push_back(line);
        else if (cards.empty()) throw std::runtime_error("Unexpected model continuation");
        else cards.back() += " " + line.substr(1);
    }

    for (auto& line : cards) {
        // Keep assignments visible so spaces in expressions cannot turn an
        // operand into a declaration, or hide the next parameter.
        const auto original = line;
        for (char& c : line)
            if (c == '(' || c == ')' || c == ',' || c == '=') c = ' ';
        std::istringstream row(line);
        row.imbue(std::locale::classic());
        std::vector<std::string> w;
        for (std::string word; row >> word;) {
            double value{};
            const auto* end = word.data()+word.size();
            const auto parsed = std::from_chars(word.data()+word.starts_with('+'), end, value);
            if (parsed.ec == std::errc{} && std::string_view(parsed.ptr, end) == "adc")
                throw std::runtime_error("ngspice reads " + word + " as attoamperes. Use DC and a number.");
            w.push_back(word);
        }
        if (w.empty()) continue;
        const auto& op = w.front();
        if (op == ".subckt") {
            if (scope != &global || w.size() < 3 || scopes.contains(w[1]))
                throw std::runtime_error("Invalid SPICE subcircuit");
            scope = &scopes[w[1]];
        } else if (op == ".ends") {
            if (scope == &global) throw std::runtime_error("Unexpected .ends");
            scope = &global;
        } else if (op == ".model") {
            if (w.size() < 3 || !scope->models.insert(w[1]).second)
                throw std::runtime_error("Invalid or duplicate .model");
        } else if (op.front() == 'x') {
            const auto params = std::find(w.begin(), w.end(), "params:");
            if (params-w.begin() < 3) throw std::runtime_error("Invalid SPICE subcircuit call");
            calls.insert(*(params-1));
        } else if (op.front() != '.') {
            const auto pos = std::string_view("djqmsw").find(op.front());
            if (pos != std::string_view::npos) {
                constexpr std::size_t model_at[] = {3,4,4,5,5,4};
                const auto index = model_at[pos];
                if (w.size() <= index) throw std::runtime_error("Missing .model name");
                scope->devices.insert(w[index]);
            }
        }
        if (op == ".param" || op == ".subckt") {
            for (auto i = original.find('='); i != std::string::npos; i = original.find('=', i+1)) {
                const auto end = original.find_last_not_of(" \t", i-1);
                const auto start = original.find_last_of(" \t,", end);
                if (start == std::string::npos || original.find_first_not_of(" \t", i+1) == std::string::npos)
                    throw std::runtime_error("Invalid parameter declaration");
                scope->parameters.insert(original.substr(start+1, end-start));
            }
        }
        for (auto i = line.find('{'); i != std::string::npos; i = line.find('{', i+1)) {
            const auto end = line.find('}', i+1);
            if (end == std::string::npos) throw std::runtime_error("Unclosed model expression");
            while (++i < end) {
                if (!std::isalpha(static_cast<unsigned char>(line[i])) && line[i] != '_') continue;
                const auto begin = i;
                while (i+1 < end && (std::isalnum(static_cast<unsigned char>(line[i+1])) || line[i+1] == '_')) ++i;
                if (std::isdigit(static_cast<unsigned char>(line[begin-1]))) continue;  // SI suffix or exponent
                const auto name = line.substr(begin, i+1-begin);
                if (name != "pi" && name != "temp" && name != "time") scope->expressions.insert(name);
            }
        }
    }
    if (scope != &global) throw std::runtime_error("Missing .ends");
    for (const auto& name : calls)
        if (!scopes.contains(name)) throw std::runtime_error("Undefined .subckt " + name);
    for (const auto& [name, local] : scopes) {
        for (const auto& device : local.devices)
            if (!local.models.contains(device) && !global.models.contains(device))
                throw std::runtime_error("Undefined .model " + device);
        for (const auto& parameter : local.expressions)
            if (!local.parameters.contains(parameter) && !global.parameters.contains(parameter))
                throw std::runtime_error("Undefined parameter " + parameter);
    }
    if (global.models.empty() && scopes.size() == 1) throw std::runtime_error("No local .model or .subckt");

    const auto digest = input_sha256(bytes);
    JsonValue record;
    std::string error;
    if (!source.empty() && (!StrictJsonParser(source).parse(record, error) || record.kind != JsonValue::Kind::Object))
        throw std::runtime_error("Invalid SPICE model source record: " + error);
    const auto& fields = record.obj_val;
    if (fields.contains("sha256") && fields.at("sha256").str_val != digest)
        throw std::runtime_error("SPICE model SHA-256 mismatch");
    // Keep all supplier-specific fields and their spelling. Append only
    // missing fields to the validated JSON object.
    std::string missing;
    if (!fields.contains("sha256")) missing = "\"sha256\":\"" + digest + "\"";
    for (const auto* key : {"url", "license", "fetched_at"}) {
        if (fields.contains(key)) {
            const auto kind = fields.at(key).kind;
            if (kind != JsonValue::Kind::Null && kind != JsonValue::Kind::String)
                throw std::runtime_error("Invalid SPICE model source field");
            continue;
        }
        if (!missing.empty()) missing += ',';
        append_json_string(missing, key);
        missing += ":null";
    }
    if (missing.empty()) return std::string(source);
    if (source.empty()) return "{" + missing + "}\n";
    std::string result(source);
    result.insert(result.rfind('}'), (fields.empty() ? "" : ",") + missing);
    return result;
}

// ---------------------------------------------------------------------------
// Enum conversions
// ---------------------------------------------------------------------------

const char* part_value_qualification_name(PartValueQualification q) {
    switch (q) {
        case PartValueQualification::ExactMax: return "exact_max";
        case PartValueQualification::TypicalOnly: return "typical_only";
        case PartValueQualification::MinGuaranteed: return "min_guaranteed";
        case PartValueQualification::Nominal: return "nominal";
        case PartValueQualification::InferredFallback: return "inferred_fallback";
        case PartValueQualification::Unknown: return "unknown";
    }
    return "unknown";
}

std::optional<PartValueQualification> parse_part_value_qualification(std::string_view text) {
    const std::string s = lower_ascii_str(trim_ascii(text));
    if (s == "exact_max") return PartValueQualification::ExactMax;
    if (s == "typical_only") return PartValueQualification::TypicalOnly;
    if (s == "min_guaranteed") return PartValueQualification::MinGuaranteed;
    if (s == "nominal") return PartValueQualification::Nominal;
    if (s == "inferred_fallback") return PartValueQualification::InferredFallback;
    if (s == "unknown") return PartValueQualification::Unknown;
    return std::nullopt;
}

const char* part_role_name(PartRole role) {
    switch (role) {
        case PartRole::Unknown: return "unknown";
        case PartRole::Resistor: return "resistor";
        case PartRole::Capacitor: return "capacitor";
        case PartRole::Inductor: return "inductor";
        case PartRole::FerriteBead: return "ferrite_bead";
        case PartRole::Fuse: return "fuse";
        case PartRole::Diode: return "diode";
        case PartRole::Mosfet: return "mosfet";
        case PartRole::Bjt: return "bjt";
        case PartRole::LdoRegulator: return "ldo_regulator";
        case PartRole::SwitchingRegulator: return "switching_regulator";
        case PartRole::Microcontroller: return "microcontroller";
        case PartRole::Fpga: return "fpga";
        case PartRole::Connector: return "connector";
        case PartRole::Led: return "led";
        case PartRole::Crystal: return "crystal";
        case PartRole::IcOther: return "ic_other";
    }
    return "unknown";
}

std::optional<PartRole> parse_part_role(std::string_view text) {
    const std::string s = lower_ascii_str(trim_ascii(text));
    if (s == "unknown") return PartRole::Unknown;
    if (s == "resistor") return PartRole::Resistor;
    if (s == "capacitor") return PartRole::Capacitor;
    if (s == "inductor") return PartRole::Inductor;
    if (s == "ferrite_bead") return PartRole::FerriteBead;
    if (s == "fuse") return PartRole::Fuse;
    if (s == "diode") return PartRole::Diode;
    if (s == "mosfet") return PartRole::Mosfet;
    if (s == "bjt") return PartRole::Bjt;
    if (s == "ldo_regulator") return PartRole::LdoRegulator;
    if (s == "switching_regulator") return PartRole::SwitchingRegulator;
    if (s == "microcontroller") return PartRole::Microcontroller;
    if (s == "fpga") return PartRole::Fpga;
    if (s == "connector") return PartRole::Connector;
    if (s == "led") return PartRole::Led;
    if (s == "crystal") return PartRole::Crystal;
    if (s == "ic_other") return PartRole::IcOther;
    return std::nullopt;
}

const char* part_lookup_status_name(PartLookupStatus status) {
    switch (status) {
        case PartLookupStatus::Found: return "found";
        case PartLookupStatus::NotFound: return "not_found";
        case PartLookupStatus::ProviderUnavailable: return "provider_unavailable";
        case PartLookupStatus::BudgetExceeded: return "budget_exceeded";
        case PartLookupStatus::InvalidResponse: return "invalid_response";
    }
    return "not_found";
}

// ---------------------------------------------------------------------------
// Canonical key & hashing
// ---------------------------------------------------------------------------

PartQueryKey normalize_part_query_key(const PartQueryKey& key) {
    PartQueryKey norm = key;
    norm.mpn = normalize_identity_token(key.mpn);
    norm.manufacturer = normalize_identity_token(key.manufacturer);
    norm.value = normalize_identity_token(key.value);
    norm.footprint_name = normalize_identity_token(key.footprint_name);
    norm.package_hint = normalize_identity_token(key.package_hint);
    return norm;
}

std::string canonical_part_key(const PartQueryKey& key) {
    const PartQueryKey n = normalize_part_query_key(key);
    return "mpn=" + n.mpn + "|mfr=" + n.manufacturer + "|val=" + n.value +
           "|fp=" + n.footprint_name + "|pkg=" + n.package_hint;
}

std::string canonical_part_hash(const PartQueryKey& key) {
    return input_sha256(canonical_part_key(key));
}

// ---------------------------------------------------------------------------
// Passive component value parser
// ---------------------------------------------------------------------------

std::optional<ParsedPassiveValue> parse_passive_value(
    std::string_view value_text,
    std::string_view ref_hint) {
    std::string s = trim_ascii(value_text);
    if (s.empty()) return std::nullopt;

    // Take only the leading value token (ignore trailing tolerance/voltage like "100nF 16V X7R").
    const std::size_t sp = s.find_first_of(" \t/;,");
    if (sp != std::string::npos) s = s.substr(0, sp);
    if (s.empty()) return std::nullopt;

    // Normalize UTF-8 micro (U+00B5, U+03BC) -> 'u' and ohm (U+03A9, U+2126) -> 'R'.
    std::string cleaned;
    cleaned.reserve(s.size());
    for (std::size_t i = 0; i < s.size();) {
        const unsigned char c0 = static_cast<unsigned char>(s[i]);
        if (c0 == 0xC2u && i + 1 < s.size() && static_cast<unsigned char>(s[i + 1]) == 0xB5u) {
            cleaned.push_back('u');
            i += 2;
        } else if (c0 == 0xCEu && i + 1 < s.size() && static_cast<unsigned char>(s[i + 1]) == 0xBCu) {
            cleaned.push_back('u');
            i += 2;
        } else if (c0 == 0xCEu && i + 1 < s.size() && static_cast<unsigned char>(s[i + 1]) == 0xA9u) {
            cleaned.push_back('R');
            i += 2;
        } else if (c0 == 0xE2u && i + 2 < s.size() &&
                   static_cast<unsigned char>(s[i + 1]) == 0x84u &&
                   static_cast<unsigned char>(s[i + 2]) == 0xA6u) {
            cleaned.push_back('R');
            i += 3;
        } else {
            cleaned.push_back(s[i]);
            ++i;
        }
    }

    // Determine hint role from ref designator prefix.
    std::string ref_prefix;
    for (char c : ref_hint) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) {
            ref_prefix.push_back(to_upper_ascii(c));
        } else {
            break;
        }
    }
    PartRole hint_role = PartRole::Unknown;
    if (ref_prefix == "R" || ref_prefix == "RN" || ref_prefix == "RV") hint_role = PartRole::Resistor;
    else if (ref_prefix == "C") hint_role = PartRole::Capacitor;
    else if (ref_prefix == "L" || ref_prefix == "FB") hint_role = PartRole::Inductor;

    // Helper to parse leading integer/decimal digits + optional embedded multiplier notation (e.g. 4k7, 0R05, R05).
    auto multiplier_for = [](char ch, double& mult) -> bool {
        switch (ch) {
            case 'p': case 'P': mult = 1e-12; return true;
            case 'n': case 'N': mult = 1e-9; return true;
            case 'u': case 'U': mult = 1e-6; return true;
            case 'm': mult = 1e-3; return true;
            case 'r': case 'R': mult = 1.0; return true;
            case 'k': case 'K': mult = 1e3; return true;
            case 'M': mult = 1e6; return true;
            case 'g': case 'G': mult = 1e9; return true;
            default: return false;
        }
    };

    // Pattern A: Leading 'R' decimal notation, e.g. "R05" -> 0.05 ohm, "R1" -> 0.1 ohm.
    if (cleaned.size() >= 2 && (cleaned[0] == 'R' || cleaned[0] == 'r') &&
        std::isdigit(static_cast<unsigned char>(cleaned[1]))) {
        std::size_t idx = 1;
        while (idx < cleaned.size() && std::isdigit(static_cast<unsigned char>(cleaned[idx]))) ++idx;
        if (idx == cleaned.size()) {
            const std::string num_str = "0." + cleaned.substr(1);
            double v = 0.0;
            const auto res = std::from_chars(num_str.data(), num_str.data() + num_str.size(), v);
            if (res.ec == std::errc{} && std::isfinite(v) && v >= 0.0) {
                ParsedPassiveValue out;
                out.role = PartRole::Resistor;
                out.resistance_ohm = v;
                return out;
            }
        }
        return std::nullopt;
    }

    // Must start with a digit.
    if (!std::isdigit(static_cast<unsigned char>(cleaned[0]))) return std::nullopt;

    std::size_t pos = 0;
    bool has_dot = false;
    while (pos < cleaned.size()) {
        const char c = cleaned[pos];
        if (c >= '0' && c <= '9') {
            ++pos;
        } else if (c == '.' && !has_dot) {
            has_dot = true;
            ++pos;
        } else {
            break;
        }
    }
    const std::string_view int_part = std::string_view(cleaned).substr(0, pos);
    const std::string_view tail = std::string_view(cleaned).substr(pos);

    double mantissa = 0.0;
    double scale = 1.0;
    PartRole resolved_role = PartRole::Unknown;

    if (tail.empty()) {
        // Bare number: only accept when ref_hint identifies a resistor/capacitor/inductor.
        if (hint_role != PartRole::Resistor) return std::nullopt;
        const auto res = std::from_chars(int_part.data(), int_part.data() + int_part.size(), mantissa);
        if (res.ec != std::errc{} || !std::isfinite(mantissa) || mantissa < 0.0) return std::nullopt;
        ParsedPassiveValue out;
        out.role = PartRole::Resistor;
        out.resistance_ohm = mantissa;
        return out;
    }

    // Check embedded multiplier notation (no dot in int_part, e.g. "4k7", "0R05", "2u2", "1M2", "4p7").
    if (!has_dot && tail.size() >= 2 && std::isdigit(static_cast<unsigned char>(tail[1]))) {
        double m = 1.0;
        if (!multiplier_for(tail[0], m)) return std::nullopt;
        std::size_t fpos = 1;
        while (fpos < tail.size() && std::isdigit(static_cast<unsigned char>(tail[fpos]))) ++fpos;
        const std::string_view frac_part = tail.substr(1, fpos - 1);
        const std::string_view unit_tail = tail.substr(fpos);

        const std::string num_str = std::string(int_part) + "." + std::string(frac_part);
        const auto res = std::from_chars(num_str.data(), num_str.data() + num_str.size(), mantissa);
        if (res.ec != std::errc{} || !std::isfinite(mantissa) || mantissa < 0.0) return std::nullopt;
        scale = m;

        const std::string ulow = lower_ascii_str(unit_tail);
        if (tail[0] == 'R' || tail[0] == 'r') {
            if (!ulow.empty()) return std::nullopt;
            resolved_role = PartRole::Resistor;
        } else if (ulow == "f") {
            resolved_role = PartRole::Capacitor;
        } else if (ulow == "h") {
            resolved_role = PartRole::Inductor;
        } else if (ulow == "r" || ulow == "ohm" || ulow == "ohms") {
            resolved_role = PartRole::Resistor;
        } else if (ulow.empty()) {
            if (tail[0] == 'k' || tail[0] == 'K' || tail[0] == 'M' || tail[0] == 'g' || tail[0] == 'G') {
                resolved_role = PartRole::Resistor;
            } else if (hint_role != PartRole::Unknown) {
                resolved_role = hint_role;
            } else if (tail[0] == 'p' || tail[0] == 'P' || tail[0] == 'n' || tail[0] == 'N' ||
                       tail[0] == 'u' || tail[0] == 'U') {
                resolved_role = PartRole::Capacitor;
            } else {
                return std::nullopt;
            }
        } else {
            return std::nullopt;
        }
    } else {
        // Standard "<number><prefix><unit>" e.g. "10k", "4.7uF", "100n", "2.2uH", "100mR", "470ohm".
        const auto res = std::from_chars(int_part.data(), int_part.data() + int_part.size(), mantissa);
        if (res.ec != std::errc{} || !std::isfinite(mantissa) || mantissa < 0.0) return std::nullopt;

        const std::string tlow = lower_ascii_str(tail);
        if (tlow == "ohm" || tlow == "ohms" || tlow == "r") {
            scale = 1.0;
            resolved_role = PartRole::Resistor;
        } else if (tlow == "f") {
            scale = 1.0;
            resolved_role = PartRole::Capacitor;
        } else if (tlow == "h") {
            scale = 1.0;
            resolved_role = PartRole::Inductor;
        } else {
            double m = 1.0;
            if (!multiplier_for(tail[0], m)) return std::nullopt;
            scale = m;
            const std::string unit_low = lower_ascii_str(tail.substr(1));
            if (unit_low == "r" || unit_low == "ohm" || unit_low == "ohms") {
                resolved_role = PartRole::Resistor;
            } else if (unit_low == "f") {
                resolved_role = PartRole::Capacitor;
            } else if (unit_low == "h") {
                resolved_role = PartRole::Inductor;
            } else if (unit_low.empty()) {
                if (tail[0] == 'k' || tail[0] == 'K' || tail[0] == 'M' ||
                    tail[0] == 'g' || tail[0] == 'G' || tail[0] == 'r' || tail[0] == 'R') {
                    resolved_role = PartRole::Resistor;
                } else if (hint_role != PartRole::Unknown) {
                    resolved_role = hint_role;
                } else if (tail[0] == 'p' || tail[0] == 'P' || tail[0] == 'n' || tail[0] == 'N' ||
                           tail[0] == 'u' || tail[0] == 'U') {
                    resolved_role = PartRole::Capacitor;
                } else {
                    return std::nullopt;
                }
            } else {
                return std::nullopt;
            }
        }
    }

    const double total = mantissa * scale;
    if (!std::isfinite(total) || total < 0.0) return std::nullopt;

    ParsedPassiveValue out;
    out.role = resolved_role;
    out.qualification = PartValueQualification::Nominal;
    if (resolved_role == PartRole::Resistor) {
        out.resistance_ohm = total;
    } else if (resolved_role == PartRole::Capacitor) {
        out.capacitance_f = total;
    } else if (resolved_role == PartRole::Inductor) {
        out.inductance_h = total;
    } else {
        return std::nullopt;
    }
    return out;
}

// ---------------------------------------------------------------------------
// KiCad board part query extraction
// ---------------------------------------------------------------------------

PartQueryKey extract_footprint_part_query(const KiCadPcb& pcb, const KiCadFootprint& fp) {
    PartQueryKey q;
    q.value = trim_ascii(fp.value);
    q.footprint_name = trim_ascii(fp.library_id);
    q.package_hint = infer_package_hint(q.footprint_name);
    q.inferred_role = infer_part_role(fp.reference, q.value, q.footprint_name);

    // Extract custom properties from matching KiCadSExpr footprint node when present.
    if (pcb.root.is_list && fp.top_level_index < pcb.root.items.size()) {
        const KiCadSExpr& node = pcb.root.items[fp.top_level_index];
        if (node.is_list && (node.head() == "footprint" || node.head() == "module")) {
            for (const auto* pn : node.find_all("property")) {
                if (pn->size() < 3 || pn->items[1].is_list || pn->items[2].is_list) continue;
                const std::string klow = lower_ascii_str(trim_ascii(pn->items[1].atom));
                const std::string val = trim_ascii(pn->items[2].atom);
                if (val.empty() || val == "~") continue;
                if (q.mpn.empty() &&
                    is_property_alias(klow, {"mpn", "mfr_part", "manufacturer_part_number",
                                             "manufacturer part number", "partnumber",
                                             "part_number", "pn", "mnp"})) {
                    q.mpn = val;
                } else if (q.manufacturer.empty() &&
                           is_property_alias(klow, {"manufacturer", "mfr", "mf", "vendor", "manf"})) {
                    q.manufacturer = val;
                } else if (q.lcsc_pn.empty() &&
                           is_property_alias(klow, {"lcsc", "lcsc part", "lcsc_part", "jlcpcb", "jlc"})) {
                    q.lcsc_pn = val;
                } else if (q.digikey_pn.empty() &&
                           is_property_alias(klow, {"digikey", "digi-key", "digikey_pn", "dk",
                                                    "digikey part number"})) {
                    q.digikey_pn = val;
                } else if (q.mouser_pn.empty() &&
                           is_property_alias(klow, {"mouser", "mouser_pn", "mouser part number"})) {
                    q.mouser_pn = val;
                } else if (q.datasheet_url.empty() && klow == "datasheet") {
                    q.datasheet_url = val;
                }
            }
        }
    }

    if (const auto passive = parse_passive_value(q.value, fp.reference)) {
        if (q.inferred_role == PartRole::Unknown) q.inferred_role = passive->role;
        q.nominal_resistance_ohm = passive->resistance_ohm;
        q.nominal_capacitance_f = passive->capacitance_f;
        q.nominal_inductance_h = passive->inductance_h;
    }

    const std::string ref = trim_ascii(fp.reference);
    if (!ref.empty()) q.references.push_back(ref);
    return q;
}

std::vector<PartQueryKey> extract_board_part_queries(const KiCadPcb& pcb) {
    std::map<std::string, PartQueryKey> dedup;

    for (const auto& fp : pcb.footprints) {
        PartQueryKey q = extract_footprint_part_query(pcb, fp);
        const std::string ref = trim_ascii(fp.reference);
        const std::string ckey = canonical_part_key(q);
        auto it = dedup.find(ckey);
        if (it == dedup.end()) {
            dedup.emplace(ckey, std::move(q));
        } else {
            PartQueryKey& existing = it->second;
            if (!ref.empty() &&
                std::find(existing.references.begin(), existing.references.end(), ref) == existing.references.end()) {
                existing.references.push_back(ref);
            }
            if (existing.lcsc_pn.empty() && !q.lcsc_pn.empty()) existing.lcsc_pn = q.lcsc_pn;
            if (existing.digikey_pn.empty() && !q.digikey_pn.empty()) existing.digikey_pn = q.digikey_pn;
            if (existing.mouser_pn.empty() && !q.mouser_pn.empty()) existing.mouser_pn = q.mouser_pn;
            if (existing.datasheet_url.empty() && !q.datasheet_url.empty()) existing.datasheet_url = q.datasheet_url;
        }
    }

    std::vector<PartQueryKey> result;
    result.reserve(dedup.size());
    for (auto& [k, q] : dedup) {
        std::sort(q.references.begin(), q.references.end());
        result.push_back(std::move(q));
    }
    return result;
}

// ---------------------------------------------------------------------------
// Record helpers & strict validation
// ---------------------------------------------------------------------------

std::optional<double> PartThermalElectricalRecord::derated_limit_at(double temp_c) const {
    if (derating_curve.empty() || !std::isfinite(temp_c)) return std::nullopt;
    for (std::size_t i = 0; i < derating_curve.size(); ++i) {
        const auto& pt = derating_curve[i];
        if (!std::isfinite(pt.temp_c) || !std::isfinite(pt.derating_factor) ||
            pt.derating_factor < 0.0 || pt.derating_factor > 1.0) {
            return std::nullopt;
        }
        if (i > 0) {
            if (pt.temp_c <= derating_curve[i - 1].temp_c) return std::nullopt;
            if (pt.derating_factor > derating_curve[i - 1].derating_factor + 1e-12) return std::nullopt;
        }
    }
    if (temp_c <= derating_curve.front().temp_c) return derating_curve.front().derating_factor;
    if (temp_c >= derating_curve.back().temp_c) return derating_curve.back().derating_factor;
    for (std::size_t i = 1; i < derating_curve.size(); ++i) {
        const auto& a = derating_curve[i - 1];
        const auto& b = derating_curve[i];
        if (temp_c <= b.temp_c) {
            const double t = (temp_c - a.temp_c) / (b.temp_c - a.temp_c);
            const double f = a.derating_factor + t * (b.derating_factor - a.derating_factor);
            return std::clamp(f, 0.0, 1.0);
        }
    }
    return derating_curve.back().derating_factor;
}

std::optional<double> PartThermalElectricalRecord::derated_current_limit_a(double temp_c) const {
    if (!max_current_a.is_usable_as_max_bound()) return std::nullopt;
    const auto factor = derated_limit_at(temp_c);
    if (!factor) return std::nullopt;
    return (*max_current_a.value) * (*factor);
}

std::optional<double> PartThermalElectricalRecord::derated_power_limit_w(double temp_c) const {
    if (!max_power_w.is_usable_as_max_bound()) return std::nullopt;
    const auto factor = derated_limit_at(temp_c);
    if (!factor) return std::nullopt;
    return (*max_power_w.value) * (*factor);
}

std::optional<double> PartThermalElectricalRecord::capacitance_at_dc_bias_f(double dc_voltage_v) const {
    const auto& pts = dc_bias_capacitance.points;
    if (pts.empty() || !std::isfinite(dc_voltage_v)) return std::nullopt;
    for (std::size_t i = 0; i < pts.size(); ++i) {
        if (!std::isfinite(pts[i].dc_voltage_v) || !std::isfinite(pts[i].capacitance_f) ||
            pts[i].dc_voltage_v < 0.0 || pts[i].capacitance_f < 0.0) {
            return std::nullopt;
        }
        if (i > 0 && pts[i].dc_voltage_v <= pts[i - 1].dc_voltage_v) {
            return std::nullopt;
        }
    }
    const double abs_v = std::abs(dc_voltage_v);
    if (abs_v < pts.front().dc_voltage_v - 1e-12 || abs_v > pts.back().dc_voltage_v + 1e-12) {
        return std::nullopt;
    }
    if (abs_v <= pts.front().dc_voltage_v) return pts.front().capacitance_f;
    if (abs_v >= pts.back().dc_voltage_v) return pts.back().capacitance_f;
    for (std::size_t i = 1; i < pts.size(); ++i) {
        const auto& a = pts[i - 1];
        const auto& b = pts[i];
        if (abs_v <= b.dc_voltage_v) {
            const double t = (abs_v - a.dc_voltage_v) / (b.dc_voltage_v - a.dc_voltage_v);
            const double c = a.capacitance_f + t * (b.capacitance_f - a.capacitance_f);
            return std::max(0.0, c);
        }
    }
    return pts.back().capacitance_f;
}

bool PartThermalElectricalRecord::has_typical_warning() const {
    if (provenance.typical_vs_max_warning) return true;
    for (const auto& spec : rating_field_specs()) {
        if ((this->*(spec.member)).is_typical_only()) return true;
    }
    return false;
}

bool validate_part_record(const PartThermalElectricalRecord& record,
                          std::vector<std::string>* errors) {
    auto add_err = [&](std::string msg) {
        if (errors) errors->push_back(std::move(msg));
    };

    bool ok = true;
    if (record.provenance.schema_version != kPartDataSchemaVersion) {
        add_err("unsupported schema_version: " + std::to_string(record.provenance.schema_version));
        ok = false;
    }

    if (record.provenance.read_method == "datasheet_answer" &&
        trim_ascii(record.provenance.datasheet_ref).empty() &&
        trim_ascii(record.provenance.source_url).empty()) {
        add_err("datasheet_answer record requires a non-empty datasheet_ref or source_url citation");
        ok = false;
    }

    for (const auto& spec : rating_field_specs()) {
        const PartQualifiedValue& qv = record.*(spec.member);
        if (!qv.has_value()) continue;
        const double v = *qv.value;
        if (!std::isfinite(v)) {
            add_err(std::string("non-finite value in rating '") + spec.name + "'");
            ok = false;
            continue;
        }
        if (spec.require_non_negative && v < 0.0) {
            add_err(std::string("negative value in rating '") + spec.name + "'");
            ok = false;
        }
        if (spec.require_unit_interval && (v < 0.0 || v > 1.0)) {
            add_err(std::string("out-of-range [0,1] value in rating '") + spec.name + "'");
            ok = false;
        }
        if (spec.forbid_typical_only && qv.qualification == PartValueQualification::TypicalOnly) {
            add_err(std::string("typical_only value cannot populate maximum field '") + spec.name + "'");
            ok = false;
        }
    }

    if (record.v_in_min_v.has_value() && record.v_in_max_v.has_value() &&
        std::isfinite(*record.v_in_min_v.value) && std::isfinite(*record.v_in_max_v.value) &&
        *record.v_in_min_v.value > *record.v_in_max_v.value) {
        add_err("v_in_min_v exceeds v_in_max_v");
        ok = false;
    }

    for (std::size_t i = 0; i < record.derating_curve.size(); ++i) {
        const auto& pt = record.derating_curve[i];
        if (!std::isfinite(pt.temp_c) || !std::isfinite(pt.derating_factor)) {
            add_err("non-finite derating_curve point at index " + std::to_string(i));
            ok = false;
            continue;
        }
        if (pt.derating_factor < 0.0 || pt.derating_factor > 1.0) {
            add_err("derating_factor out of [0, 1] at index " + std::to_string(i));
            ok = false;
        }
        if (i > 0) {
            if (pt.temp_c <= record.derating_curve[i - 1].temp_c) {
                add_err("derating_curve temp_c must be strictly increasing at index " + std::to_string(i));
                ok = false;
            }
            if (pt.derating_factor > record.derating_curve[i - 1].derating_factor + 1e-12) {
                add_err("derating_curve derating_factor must be monotonically non-increasing at index " +
                        std::to_string(i));
                ok = false;
            }
        }
    }

    if (!record.dc_bias_capacitance.empty()) {
        const auto& dcb = record.dc_bias_capacitance;
        if (dcb.qualification == PartValueQualification::Unknown) {
            add_err("dc_bias_capacitance requires a known qualification (cannot be omitted or unknown)");
            ok = false;
        }
        if (trim_ascii(dcb.source).empty() &&
            trim_ascii(record.provenance.datasheet_ref).empty() &&
            trim_ascii(record.provenance.source_url).empty()) {
            add_err("dc_bias_capacitance requires a source citation (dc_bias_capacitance.source or provenance citation)");
            ok = false;
        }
        for (std::size_t i = 0; i < dcb.points.size(); ++i) {
            const auto& pt = dcb.points[i];
            if (!std::isfinite(pt.dc_voltage_v) || !std::isfinite(pt.capacitance_f)) {
                add_err("non-finite dc_bias_capacitance point at index " + std::to_string(i));
                ok = false;
                continue;
            }
            if (pt.dc_voltage_v < 0.0) {
                add_err("negative dc_voltage_v in dc_bias_capacitance at index " + std::to_string(i));
                ok = false;
            }
            if (pt.capacitance_f < 0.0) {
                add_err("negative capacitance_f in dc_bias_capacitance at index " + std::to_string(i));
                ok = false;
            }
            if (i > 0 && pt.dc_voltage_v <= dcb.points[i - 1].dc_voltage_v) {
                add_err("dc_bias_capacitance dc_voltage_v must be strictly increasing at index " + std::to_string(i));
                ok = false;
            }
        }
    }

    return ok;
}

PartThermalElectricalRecord make_nominal_fallback_record(const PartQueryKey& key) {
    PartThermalElectricalRecord rec;
    rec.key = normalize_part_query_key(key);
    rec.role = key.inferred_role;
    rec.provenance.provider = "nominal_fallback";
    rec.provenance.read_method = "default";
    rec.provenance.schema_version = kPartDataSchemaVersion;

    if (key.nominal_resistance_ohm.has_value()) {
        rec.nominal_resistance_ohm = {key.nominal_resistance_ohm, PartValueQualification::Nominal, "parsed_value", "ohm"};
        if (rec.role == PartRole::Unknown) rec.role = PartRole::Resistor;
    }
    if (key.nominal_capacitance_f.has_value()) {
        rec.nominal_capacitance_f = {key.nominal_capacitance_f, PartValueQualification::Nominal, "parsed_value", "F"};
        if (rec.role == PartRole::Unknown) rec.role = PartRole::Capacitor;
    }
    if (key.nominal_inductance_h.has_value()) {
        rec.nominal_inductance_h = {key.nominal_inductance_h, PartValueQualification::Nominal, "parsed_value", "H"};
        if (rec.role == PartRole::Unknown) rec.role = PartRole::Inductor;
    }
    return rec;
}

const PartQualifiedValue* find_part_rating_field(const PartThermalElectricalRecord& record,
                                                 std::string_view field_name) {
    const RatingFieldSpec* spec = find_rating_spec(field_name);
    if (!spec) return nullptr;
    return &(record.*(spec->member));
}

// ---------------------------------------------------------------------------
// PartDataCache implementation
// ---------------------------------------------------------------------------

bool PartDataCache::load_from_string(std::string_view json_text, std::string* error) {
    JsonValue root;
    std::string parse_err;
    StrictJsonParser parser(json_text);
    if (!parser.parse(root, parse_err)) {
        ++stats_.rejected_entries;
        if (error) *error = parse_err;
        return false;
    }
    if (root.kind != JsonValue::Kind::Object) {
        ++stats_.rejected_entries;
        if (error) *error = "cache root must be a JSON object";
        return false;
    }

    const auto sv_it = root.obj_val.find("schema_version");
    if (sv_it == root.obj_val.end() || sv_it->second.kind != JsonValue::Kind::Number ||
        sv_it->second.num_val != static_cast<double>(kPartDataSchemaVersion)) {
        ++stats_.rejected_entries;
        if (error) *error = "invalid or unsupported cache schema_version";
        return false;
    }

    const auto ent_it = root.obj_val.find("entries");
    if (ent_it == root.obj_val.end() || ent_it->second.kind != JsonValue::Kind::Object) {
        ++stats_.rejected_entries;
        if (error) *error = "cache root missing object 'entries'";
        return false;
    }

    std::map<std::string, PartThermalElectricalRecord> loaded;
    for (const auto& [ckey, entry_val] : ent_it->second.obj_val) {
        PartThermalElectricalRecord rec;
        std::string rec_err;
        if (!parse_record_json(entry_val, rec, rec_err)) {
            ++stats_.rejected_entries;
            if (error) *error = "entry '" + ckey + "': " + rec_err;
            return false;
        }
        std::vector<std::string> val_errs;
        if (!validate_part_record(rec, &val_errs)) {
            ++stats_.rejected_entries;
            if (error) {
                *error = "entry '" + ckey + "' failed validation: " +
                         (val_errs.empty() ? "invalid record" : val_errs.front());
            }
            return false;
        }
        const std::string computed_key = canonical_part_key(rec.key);
        if (ckey != computed_key) {
            ++stats_.rejected_entries;
            if (error) {
                *error = "entry key '" + ckey + "' does not match canonical_part_key '" + computed_key + "'";
            }
            return false;
        }
        rec.key = normalize_part_query_key(rec.key);
        loaded.emplace(computed_key, std::move(rec));
    }

    entries_ = std::move(loaded);
    return true;
}

bool PartDataCache::load_from_file(const std::string& path, std::string* error) {
    std::ifstream ifs(std::filesystem::path(path), std::ios::binary);
    if (!ifs.is_open()) {
        if (error) *error = "failed to open cache file for reading: " + path;
        return false;
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    if (ifs.bad()) {
        if (error) *error = "I/O error reading cache file: " + path;
        return false;
    }
    return load_from_string(oss.str(), error);
}

std::string PartDataCache::serialize_canonical_json() const {
    std::string out;
    out.reserve(512 + entries_.size() * 512);
    out += "{\n";
    out += "  \"entries\": {";
    if (!entries_.empty()) out += "\n";

    std::size_t entry_idx = 0;
    for (const auto& [ckey, rec] : entries_) {
        const PartQueryKey nkey = normalize_part_query_key(rec.key);
        append_indent(out, 2);
        append_json_string(out, ckey);
        out += ": {\n";

        // 0. dc_bias_capacitance (only emitted when non-empty to keep existing caches byte-identical)
        if (!rec.dc_bias_capacitance.empty()) {
            const auto& dcb = rec.dc_bias_capacitance;
            append_indent(out, 3);
            out += "\"dc_bias_capacitance\": {\n";
            append_indent(out, 4);
            out += "\"conditions\": ";
            append_json_string(out, dcb.conditions);
            out += ",\n";
            append_indent(out, 4);
            out += "\"points\": [\n";
            for (std::size_t i = 0; i < dcb.points.size(); ++i) {
                append_indent(out, 5);
                out += "{\"capacitance_f\": ";
                append_json_number(out, dcb.points[i].capacitance_f);
                out += ", \"dc_voltage_v\": ";
                append_json_number(out, dcb.points[i].dc_voltage_v);
                out += "}";
                if (i + 1 < dcb.points.size()) out += ",";
                out += "\n";
            }
            append_indent(out, 4);
            out += "],\n";
            append_indent(out, 4);
            out += "\"qualification\": ";
            append_json_string(out, part_value_qualification_name(dcb.qualification));
            out += ",\n";
            append_indent(out, 4);
            out += "\"source\": ";
            append_json_string(out, dcb.source);
            out += ",\n";
            append_indent(out, 4);
            out += "\"unit\": ";
            append_json_string(out, dcb.unit.empty() ? std::string_view("F") : std::string_view(dcb.unit));
            out += "\n";
            append_indent(out, 3);
            out += "},\n";
        }

        // 1. derating_curve
        append_indent(out, 3);
        out += "\"derating_curve\": [";
        if (!rec.derating_curve.empty()) out += "\n";
        for (std::size_t i = 0; i < rec.derating_curve.size(); ++i) {
            append_indent(out, 4);
            out += "{\"derating_factor\": ";
            append_json_number(out, rec.derating_curve[i].derating_factor);
            out += ", \"temp_c\": ";
            append_json_number(out, rec.derating_curve[i].temp_c);
            out += "}";
            if (i + 1 < rec.derating_curve.size()) out += ",";
            out += "\n";
        }
        if (!rec.derating_curve.empty()) append_indent(out, 3);
        out += "],\n";

        // 2. key (sorted keys)
        append_indent(out, 3);
        out += "\"key\": {\n";
        append_indent(out, 4);
        out += "\"footprint_name\": ";
        append_json_string(out, nkey.footprint_name);
        out += ",\n";
        append_indent(out, 4);
        out += "\"manufacturer\": ";
        append_json_string(out, nkey.manufacturer);
        out += ",\n";
        append_indent(out, 4);
        out += "\"mpn\": ";
        append_json_string(out, nkey.mpn);
        out += ",\n";
        append_indent(out, 4);
        out += "\"package_hint\": ";
        append_json_string(out, nkey.package_hint);
        out += ",\n";
        append_indent(out, 4);
        out += "\"value\": ";
        append_json_string(out, nkey.value);
        out += "\n";
        append_indent(out, 3);
        out += "},\n";

        // 2b. layout_rules (only emitted when non-empty to keep existing caches byte-identical)
        if (!rec.layout_rules.empty()) {
            append_indent(out, 3);
            out += "\"layout_rules\": [\n";
            for (std::size_t li = 0; li < rec.layout_rules.size(); ++li) {
                const auto& lr = rec.layout_rules[li];
                append_indent(out, 4);
                out += "{\"page_number\": " + std::to_string(lr.page_number) + ", \"section_ref\": ";
                append_json_string(out, lr.section_ref);
                out += ", \"text\": ";
                append_json_string(out, lr.text);
                out += "}";
                if (li + 1 < rec.layout_rules.size()) out += ",";
                out += "\n";
            }
            append_indent(out, 3);
            out += "],\n";
        }

        // 3. not_found
        append_indent(out, 3);
        out += "\"not_found\": ";
        out += (rec.not_found ? "true" : "false");
        out += ",\n";

        // 4. pin_roles (std::map is already lexicographically sorted)
        append_indent(out, 3);
        out += "\"pin_roles\": {";
        if (!rec.pin_roles.empty()) out += "\n";
        std::size_t pin_idx = 0;
        for (const auto& [pin, prole] : rec.pin_roles) {
            append_indent(out, 4);
            append_json_string(out, pin);
            out += ": ";
            append_json_string(out, prole);
            if (++pin_idx < rec.pin_roles.size()) out += ",";
            out += "\n";
        }
        if (!rec.pin_roles.empty()) append_indent(out, 3);
        out += "},\n";

        // 5. provenance
        append_indent(out, 3);
        out += "\"provenance\": ";
        serialize_provenance(out, rec.provenance, 3);
        out += ",\n";

        // 6. ratings (sorted by RatingFieldSpec order; omit unset fields so missing != 0.0)
        append_indent(out, 3);
        out += "\"ratings\": {";
        std::vector<const RatingFieldSpec*> present;
        for (const auto& spec : rating_field_specs()) {
            if ((rec.*(spec.member)).has_value()) present.push_back(&spec);
        }
        if (!present.empty()) out += "\n";
        for (std::size_t i = 0; i < present.size(); ++i) {
            const auto& spec = *present[i];
            const PartQualifiedValue& qv = rec.*(spec.member);
            append_indent(out, 4);
            append_json_string(out, spec.name);
            out += ": {\"conditions\": ";
            append_json_string(out, qv.conditions);
            out += ", \"qualification\": ";
            append_json_string(out, part_value_qualification_name(qv.qualification));
            out += ", \"unit\": ";
            append_json_string(out, qv.unit.empty() ? std::string_view(spec.default_unit)
                                                    : std::string_view(qv.unit));
            out += ", \"value\": ";
            append_json_number(out, *qv.value);
            out += "}";
            if (i + 1 < present.size()) out += ",";
            out += "\n";
        }
        if (!present.empty()) append_indent(out, 3);
        out += "},\n";

        // 7. role
        append_indent(out, 3);
        out += "\"role\": ";
        append_json_string(out, part_role_name(rec.role));
        out += ",\n";

        // 8. secondary_provenances
        append_indent(out, 3);
        out += "\"secondary_provenances\": [";
        if (!rec.secondary_provenances.empty()) out += "\n";
        for (std::size_t i = 0; i < rec.secondary_provenances.size(); ++i) {
            append_indent(out, 4);
            serialize_provenance(out, rec.secondary_provenances[i], 4);
            if (i + 1 < rec.secondary_provenances.size()) out += ",";
            out += "\n";
        }
        if (!rec.secondary_provenances.empty()) append_indent(out, 3);
        out += "]\n";

        append_indent(out, 2);
        out += "}";
        if (++entry_idx < entries_.size()) out += ",";
        out += "\n";
    }
    if (!entries_.empty()) out += "  ";
    out += "},\n";
    out += "  \"schema_version\": " + std::to_string(kPartDataSchemaVersion) + "\n";
    out += "}\n";
    return out;
}

bool PartDataCache::save_to_file(const std::string& path, std::string* error) const {
    if (path.empty()) {
        if (error) *error = "cache save path is empty";
        return false;
    }
    const std::filesystem::path dst(path);
    const std::filesystem::path parent = dst.parent_path();
    std::error_code ec;
    if (!parent.empty()) {
        std::filesystem::create_directories(parent, ec);
        if (ec) {
            if (error) *error = "failed to create parent directory: " + ec.message();
            return false;
        }
    }

    const std::uint64_t seq = g_temp_file_counter.fetch_add(1u, std::memory_order_relaxed);
    const std::filesystem::path tmp =
        dst.parent_path() / (dst.filename().string() + ".tmp." + std::to_string(current_pid()) +
                             "." + std::to_string(seq));

    const std::string payload = serialize_canonical_json();
    {
        std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            if (error) *error = "failed to open temp cache file for writing: " + tmp.string();
            return false;
        }
        ofs.write(payload.data(), static_cast<std::streamsize>(payload.size()));
        ofs.flush();
        if (!ofs.good()) {
            ofs.close();
            std::filesystem::remove(tmp, ec);
            if (error) *error = "failed writing temp cache file: " + tmp.string();
            return false;
        }
    }

#ifdef _WIN32
    const std::wstring tmp_w = tmp.wstring();
    const std::wstring dst_w = dst.wstring();
    if (!MoveFileExW(tmp_w.c_str(), dst_w.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        const DWORD win_err = GetLastError();
        std::filesystem::rename(tmp, dst, ec);
        if (ec) {
            std::error_code rm_ec;
            std::filesystem::remove(tmp, rm_ec);
            if (error) {
                *error = "atomic rename failed (MoveFileExW error " + std::to_string(win_err) +
                         ", fallback: " + ec.message() + ")";
            }
            return false;
        }
    }
#else
    std::filesystem::rename(tmp, dst, ec);
    if (ec) {
        std::error_code rm_ec;
        std::filesystem::remove(tmp, rm_ec);
        if (error) *error = "atomic rename failed: " + ec.message();
        return false;
    }
#endif
    return true;
}

std::optional<PartThermalElectricalRecord> PartDataCache::get(
    const PartQueryKey& key,
    std::string_view now_utc,
    int negative_cache_ttl_days) {
    ++stats_.lookups;
    const std::string ckey = canonical_part_key(key);
    const auto it = entries_.find(ckey);
    if (it == entries_.end()) {
        ++stats_.misses;
        return std::nullopt;
    }
    const PartThermalElectricalRecord& rec = it->second;
    if (rec.not_found && negative_cache_ttl_days >= 0 && !now_utc.empty() &&
        !rec.provenance.fetched_utc.empty()) {
        const auto now_s = parse_iso8601_utc_seconds(now_utc);
        const auto fetched_s = parse_iso8601_utc_seconds(rec.provenance.fetched_utc);
        if (now_s && fetched_s) {
            const std::int64_t ttl_s = static_cast<std::int64_t>(negative_cache_ttl_days) * 86400;
            if ((*now_s - *fetched_s) >= ttl_s) {
                ++stats_.misses;
                ++stats_.stale_misses;
                return std::nullopt;
            }
        }
    }
    ++stats_.hits;
    return rec;
}

bool PartDataCache::contains(const PartQueryKey& key) const {
    return entries_.find(canonical_part_key(key)) != entries_.end();
}

const PartThermalElectricalRecord* PartDataCache::peek(const PartQueryKey& key) const {
    const auto it = entries_.find(canonical_part_key(key));
    return (it == entries_.end()) ? nullptr : &(it->second);
}

bool PartDataCache::put(const PartThermalElectricalRecord& record,
                        bool force_overwrite_user,
                        std::string* error) {
    if (record.provenance.read_method == "default") {
        ++stats_.rejected_entries;
        if (error) *error = "default fallback records are never cached";
        return false;
    }
    std::vector<std::string> errs;
    if (!validate_part_record(record, &errs)) {
        ++stats_.rejected_entries;
        if (error) *error = errs.empty() ? "record failed validation" : errs.front();
        return false;
    }
    const std::string ckey = canonical_part_key(record.key);
    const auto existing = entries_.find(ckey);
    if (existing != entries_.end() && existing->second.provenance.user_corrected && !force_overwrite_user) {
        if (error) *error = "existing user_corrected cache entry is protected";
        return false;
    }
    PartThermalElectricalRecord copy = record;
    copy.key = normalize_part_query_key(record.key);
    entries_[ckey] = std::move(copy);
    return true;
}

bool PartDataCache::erase(const PartQueryKey& key) {
    return entries_.erase(canonical_part_key(key)) > 0;
}

void PartDataCache::clear() {
    entries_.clear();
}

std::vector<PartThermalElectricalRecord> PartDataCache::entries() const {
    std::vector<PartThermalElectricalRecord> out;
    out.reserve(entries_.size());
    for (const auto& [k, v] : entries_) out.push_back(v);
    return out;
}

// ---------------------------------------------------------------------------
// Providers & CompositeCacheProvider
// ---------------------------------------------------------------------------

PartLookupOutcome OfflineOnlyProvider::lookup(const PartQueryKey& key) {
    PartLookupOutcome out;
    out.status = PartLookupStatus::ProviderUnavailable;
    out.from_cache = false;
    out.error = "offline mode: provider disabled for part " + canonical_part_key(key);
    return out;
}

CompositeCacheProvider::CompositeCacheProvider(PartDataCache& cache,
                                               std::vector<PartLookupProvider*> providers,
                                               CompositeLookupOptions options)
    : cache_(cache), providers_(std::move(providers)), options_(std::move(options)) {}

void CompositeCacheProvider::reset_run_state() {
    run_provider_calls_ = 0;
    run_memo_.clear();
}

PartLookupOutcome CompositeCacheProvider::lookup(const PartQueryKey& key) {
    const std::string ckey = canonical_part_key(key);

    // 1. In-run deduplication: never ask a provider twice for the same part in one run.
    const auto memo_it = run_memo_.find(ckey);
    if (memo_it != run_memo_.end()) {
        return memo_it->second;
    }

    // 2. Cache check (user_corrected entries always win even under refresh == true).
    if (options_.refresh) {
        if (const PartThermalElectricalRecord* existing = cache_.peek(key)) {
            if (existing->provenance.user_corrected) {
                ++cache_.mutable_stats().lookups;
                ++cache_.mutable_stats().hits;
                PartLookupOutcome hit;
                hit.status = existing->not_found ? PartLookupStatus::NotFound : PartLookupStatus::Found;
                hit.record = *existing;
                hit.from_cache = true;
                run_memo_.emplace(ckey, hit);
                return hit;
            }
        }
        ++cache_.mutable_stats().lookups;
        ++cache_.mutable_stats().misses;
    } else {
        if (const auto cached = cache_.get(key, options_.now_utc, options_.negative_cache_ttl_days)) {
            PartLookupOutcome hit;
            hit.status = cached->not_found ? PartLookupStatus::NotFound : PartLookupStatus::Found;
            hit.record = *cached;
            hit.from_cache = true;
            run_memo_.emplace(ckey, hit);
            return hit;
        }
    }

    // 3. Query ordered providers.
    std::optional<PartThermalElectricalRecord> merged;
    bool any_unavailable = false;
    bool any_budget_exceeded = false;
    bool any_invalid = false;
    std::string last_error;

    for (PartLookupProvider* prov : providers_) {
        if (!prov) continue;
        if (merged && !record_missing_thermal_or_core(*merged)) break;

        if (options_.max_provider_calls >= 0 &&
            run_provider_calls_ >= static_cast<std::uint64_t>(options_.max_provider_calls)) {
            any_budget_exceeded = true;
            last_error = "provider call budget exceeded (" + std::to_string(options_.max_provider_calls) + ")";
            break;
        }

        ++run_provider_calls_;
        ++cache_.mutable_stats().provider_calls;
        PartLookupOutcome res = prov->lookup(key);

        if (res.status == PartLookupStatus::Found && res.record.has_value()) {
            PartThermalElectricalRecord rec = *res.record;
            rec.key = normalize_part_query_key(key);
            if (rec.provenance.fetched_utc.empty()) rec.provenance.fetched_utc = options_.now_utc;
            if (rec.provenance.provider.empty()) rec.provenance.provider = prov->name();

            std::vector<std::string> val_errs;
            if (!validate_part_record(rec, &val_errs)) {
                ++cache_.mutable_stats().rejected_entries;
                any_invalid = true;
                last_error = prov->name() + " returned invalid record: " +
                             (val_errs.empty() ? "validation failed" : val_errs.front());
                continue;
            }
            if (!merged) {
                merged = std::move(rec);
            } else {
                merge_provider_records(*merged, rec);
            }
        } else if (res.status == PartLookupStatus::ProviderUnavailable) {
            any_unavailable = true;
            if (!res.error.empty()) last_error = res.error;
        } else if (res.status == PartLookupStatus::BudgetExceeded) {
            any_budget_exceeded = true;
            if (!res.error.empty()) last_error = res.error;
            break;
        } else if (res.status == PartLookupStatus::InvalidResponse) {
            ++cache_.mutable_stats().rejected_entries;
            any_invalid = true;
            if (!res.error.empty()) last_error = res.error;
        }
    }

    PartLookupOutcome final_out;
    if (merged) {
        std::string put_err;
        cache_.put(*merged, false, &put_err);
        final_out.status = PartLookupStatus::Found;
        final_out.record = std::move(*merged);
        final_out.from_cache = false;
    } else if (any_budget_exceeded) {
        final_out.status = PartLookupStatus::BudgetExceeded;
        final_out.error = last_error;
        if (options_.allow_fallback_on_unavailable) {
            final_out.record = make_nominal_fallback_record(key);
        }
    } else if (any_unavailable || providers_.empty()) {
        final_out.status = PartLookupStatus::ProviderUnavailable;
        final_out.error = last_error.empty() ? "no providers available" : last_error;
        if (options_.allow_fallback_on_unavailable) {
            final_out.record = make_nominal_fallback_record(key);
        }
    } else if (any_invalid) {
        final_out.status = PartLookupStatus::InvalidResponse;
        final_out.error = last_error;
    } else {
        // Authoritatively not found across all reachable providers -> negative cache entry.
        PartThermalElectricalRecord nf;
        nf.key = normalize_part_query_key(key);
        nf.role = key.inferred_role;
        nf.not_found = true;
        nf.provenance.provider = providers_.back()->name();
        nf.provenance.fetched_utc = options_.now_utc;
        nf.provenance.read_method = "structured_field";
        nf.provenance.schema_version = kPartDataSchemaVersion;
        cache_.put(nf, false, nullptr);

        final_out.status = PartLookupStatus::NotFound;
        final_out.record = std::move(nf);
        final_out.from_cache = false;
    }

    run_memo_.emplace(ckey, final_out);
    return final_out;
}

std::vector<PartLookupOutcome> CompositeCacheProvider::resolve_all(
    const std::vector<PartQueryKey>& keys) {
    std::vector<PartLookupOutcome> results;
    results.reserve(keys.size());
    for (const auto& k : keys) {
        results.push_back(lookup(k));
    }
    return results;
}

// ---------------------------------------------------------------------------
// Independent reference audit comparison (Plan Item 43 <= 2 / 50 gate)
// ---------------------------------------------------------------------------

AuditSummary compare_against_reference(
    const PartDataCache& cache,
    const std::vector<PartAuditReferenceField>& reference,
    int max_allowed_mismatches) {
    AuditSummary summary;
    summary.max_allowed_mismatches = max_allowed_mismatches;
    summary.total_checked = static_cast<int>(reference.size());

    for (const auto& ref : reference) {
        const std::string ckey = canonical_part_key(ref.key);
        const PartThermalElectricalRecord* rec = cache.peek(ref.key);
        if (!rec || rec->not_found) {
            ++summary.mismatches;
            ++summary.missing_fields;
            summary.details.push_back({ckey, ref.field_name, "missing_entry",
                                       ref.expected_value, std::nullopt,
                                       ref.expected_qualification, PartValueQualification::Unknown});
            continue;
        }
        const auto* spec = find_rating_spec(ref.field_name);
        const PartQualifiedValue* actual = spec ? &(rec->*(spec->member)) : nullptr;
        if (!actual || !actual->has_value()) {
            ++summary.mismatches;
            ++summary.missing_fields;
            summary.details.push_back({ckey, ref.field_name, "missing_field",
                                       ref.expected_value, std::nullopt,
                                       ref.expected_qualification, PartValueQualification::Unknown});
            continue;
        }

        const bool expect_max =
            ref.is_max_bound_field || ref.expected_qualification == PartValueQualification::ExactMax;
        if (expect_max && actual->qualification == PartValueQualification::TypicalOnly) {
            ++summary.mismatches;
            ++summary.typical_as_max_violations;
            summary.details.push_back({ckey, ref.field_name, "typical_used_as_max",
                                       ref.expected_value, actual->value,
                                       ref.expected_qualification, actual->qualification});
            continue;
        }

        if (actual->qualification != ref.expected_qualification ||
            (expect_max && !actual->is_usable_as_max_bound())) {
            ++summary.mismatches;
            summary.details.push_back({ckey, ref.field_name, "qualification_mismatch",
                                       ref.expected_value, actual->value,
                                       ref.expected_qualification, actual->qualification});
            continue;
        }

        if (!actual->unit.empty() && actual->unit != spec->default_unit) {
            ++summary.mismatches;
            summary.details.push_back({ckey, ref.field_name, "unit_mismatch",
                                       ref.expected_value, actual->value,
                                       ref.expected_qualification, actual->qualification});
            continue;
        }

        const double diff = std::abs(*actual->value - ref.expected_value);
        const double tol = std::max(ref.abs_tol, std::abs(ref.expected_value) * ref.rel_tol);
        if (diff <= tol) {
            ++summary.exact_matches;
        } else {
            ++summary.mismatches;
            summary.details.push_back({ckey, ref.field_name, "value_mismatch",
                                       ref.expected_value, actual->value,
                                       ref.expected_qualification, actual->qualification});
        }
    }

    summary.passed = (summary.mismatches <= summary.max_allowed_mismatches) &&
                     (summary.typical_as_max_violations == 0);
    return summary;
}

}  // namespace kr
