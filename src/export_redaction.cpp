// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "disclosure_internal.hpp"

#include "kr/idx_exchange.hpp"
#include "kr/input_sha256.hpp"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <limits>
#include <stdexcept>

namespace kr::disclosure {
namespace {

// Remove ASCII space before each pass. Decode nested escapes in the private manifest.
std::string compact(std::string_view text) {
    std::string out;
    while (!text.empty()) {
        const auto c = static_cast<unsigned char>(text.front());
        text.remove_prefix(1);
        if (c == ' ' || (c >= '\t' && c <= '\r')) continue;
        // Handle nonbreaking, thin and zero-width spaces in private names.
        if (c == 0xc2 && text.starts_with("\xa0")) {
            text.remove_prefix(1);
            continue;
        }
        if (c == 0xe2 && text.size() >= 2 && text.front() == '\x80' &&
            static_cast<unsigned char>(text[1]) >= 0x80 && static_cast<unsigned char>(text[1]) <= 0x8b) {
            text.remove_prefix(2);
            continue;
        }
        out += static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
    }
    return out;
}

std::string normalize(std::string_view text) {
    std::string s = compact(text);
    for (int pass = 0; pass < 8; ++pass) {
        std::string out;
        for (size_t i = 0; i < s.size();) {
            std::string_view tail(s.data() + i, s.size() - i);
            auto decode = [&](size_t start, size_t end, int base, size_t skip) {
                if (end > tail.size() || end <= start) return false;
                unsigned n = 0;
                auto [p, ec] = std::from_chars(tail.data() + start, tail.data() + end, n, base);
                if (ec != std::errc{} || p != tail.data() + end) return false;
                if (n > 127 && !tail.starts_with('%')) throw std::invalid_argument("Unsupported escape");
                out += static_cast<char>(n);
                i += end + skip;
                return true;
            };
            if (tail.starts_with("&#")) {
                const bool hex = tail.starts_with("&#x");
                if (decode(hex ? 3 : 2, tail.find(';'), hex ? 16 : 10, 1)) continue;
            }
            if (tail.starts_with('%') && decode(1, 3, 16, 0)) continue;
            if (tail.starts_with("\\u") && decode(2, 6, 16, 0)) continue;
            if (tail.starts_with("\\x2\\") || tail.starts_with("\\x4\\")) {
                const auto end = tail.find("\\x0\\", 4);
                const size_t width = tail[2] == '2' ? 4 : 8;
                if (end == tail.npos || (end - 4) % width != 0)
                    throw std::invalid_argument("Invalid STEP escape");
                for (size_t j = 4; j < end; j += width) {
                    unsigned value = 0;
                    const auto* first = tail.data() + j;
                    const auto parsed = std::from_chars(first, first + width, value, 16);
                    if (parsed.ec != std::errc{} || parsed.ptr != first + width || value > 127)
                        throw std::invalid_argument("Unsupported STEP character");
                    out += static_cast<char>(value);
                }
                i += end + 4;
                continue;
            }
            if (tail.starts_with("\\x\\") && decode(3, 5, 16, 0)) continue;
            if (tail.starts_with("\\x") && decode(2, 4, 16, 0)) continue;
            out += s[i++];
        }
        if (out == s) return s;
        s = compact(out);
    }
    throw std::invalid_argument("Too many escape levels");
}

// Frame each field with its byte count. Preserve duplicates in unordered input lists.
struct Record {
    std::string bytes;

    void put(std::string_view s) {
        bytes += std::to_string(s.size()) + ":";
        bytes += s;
    }
    void number(int n) { put(std::to_string(n)); }
    void list(const auto& values) {
        put(std::to_string(values.size()));
        for (const auto& value : values) put(value);
    }
    void polygon(const Polygon& p) {
        put(std::to_string(p.size()));
        for (auto [x, y] : p) {
            number(x);
            number(y);
        }
    }
    void polygons(const std::vector<Polygon>& areas) {
        std::vector<std::string> rows;
        for (const auto& p : areas) {
            Record row;
            row.polygon(p);
            rows.push_back(std::move(row.bytes));
        }
        std::sort(rows.begin(), rows.end());
        list(rows);
    }
};

std::string policy_hash(const Profile& p, const Manifest& m) {
    Record r;
    r.put("disclosure-policy-v1");
    r.number(static_cast<int>(p.recipient));
    r.list(p.copper);
    r.list(p.mechanical);
    r.list(p.black_box_groups);
    r.put(std::to_string(p.formats.size()));
    for (auto f : p.formats) r.number(static_cast<int>(f));
    r.number(p.anonymize);
    r.number(p.allow_public_mpn);
    r.number(p.allow_public_value);
    r.number(p.public_conductivity_mw_per_mk);
    r.polygons(p.black_boxes);
    r.list(m.forbidden);
    r.list(m.secret_nets);
    r.list(m.restricted_layers);
    r.list(m.secret_bom);
    r.polygons(m.secret_polygons);
    return input_sha256(r.bytes);
}

std::string design_hash(const Design& design) {
    Record r;
    r.put("disclosure-design-v1");
    r.number(design.thermal.has_value());
    if (design.thermal) {
        r.put(input_sha256(design.thermal->board_bytes));
        r.put(input_sha256(design.thermal->ecxml));
    }
    std::vector<std::string> rows;
    for (const auto& f : design.features) {
        Record row;
        row.put(f.layer);
        row.put(f.net);
        row.put(f.group);
        row.number(f.copper);
        row.polygon(f.outline);
        row.number(f.height_um);
        rows.push_back(std::move(row.bytes));
    }
    std::sort(rows.begin(), rows.end());
    r.list(rows);
    rows.clear();
    for (const auto& part : design.parts) {
        Record row;
        row.put(part.ref);
        row.put(part.group);
        row.put(part.mpn);
        row.put(part.unit_cost);
        row.put(part.distributor);
        row.put(part.internal_notes);
        row.number(part.restricted_mpn);
        row.put(part.value);
        row.number(part.restricted_value);
        row.polygon(part.body);
        rows.push_back(std::move(row.bytes));
    }
    std::sort(rows.begin(), rows.end());
    r.list(rows);
    return input_sha256(r.bytes);
}

// Inspect only the closed grammar from the trusted writers. The caller also
// checks exact file bytes. This check catches a writer that emits other points.
bool geometry_matches(const Artifacts& files, const std::multiset<Polygon>& approved,
                      const std::multiset<Polygon>& elevated) {
    for (const auto& [path, bytes] : files) {
        std::multiset<Polygon> found;
        std::string_view text = bytes;
        const bool step = path == "outline.step";
        const bool ipc = path == "board.xml" && text.starts_with("<IPC-2581 revision=");
        if (path == "outline.idx" && text.starts_with("<?xml")) {
            const auto msg = read_idx_xml(text);
            for (const auto& [id, item] : msg.items) {
                Polygon points;
                for (auto p : item.points) {
                    if (p.x % 1000 || p.y % 1000) return false;
                    points.emplace_back(p.x / 1000, p.y / 1000);
                }
                found.insert(std::move(points));
            }
        } else if (step || path == "board.xml" || path == "outline.idx" ||
                   (path == "thermal.ecxml" && text.starts_with("<ECXML"))) {
            auto take = [](std::string_view& input, std::string_view marker) {
                const auto at = input.find(marker);
                if (at == input.npos) return false;
                input.remove_prefix(at + marker.size());
                return true;
            };
            auto number = [&](std::string_view& input, char end, bool negate) {
                const auto at = input.find(end);
                if (at == input.npos) throw std::invalid_argument("Missing coordinate");
                std::string digits(input.substr(0, at));
                input.remove_prefix(at + 1);
                if (ipc && digits.size() >= 5 && digits[digits.size() - 4] == '.')
                    digits.erase(digits.size() - 4, 1);
                std::int64_t n = 0;
                auto [p, ec] = std::from_chars(digits.data(), digits.data() + digits.size(), n);
                if (ec != std::errc{} || p != digits.data() + digits.size() ||
                    n == std::numeric_limits<std::int64_t>::min()) throw std::invalid_argument("Invalid coordinate");
                if (negate) n = -n;
                if (!std::in_range<int>(n)) throw std::invalid_argument("Coordinate out of range");
                return static_cast<int>(n);
            };
            const std::string_view stop = step ? "=POLYLINE(" : "</Polygon>";
            if (!step && !take(text, "<Polygon") && !approved.empty()) return false;
            while (true) {
                const auto at = text.find(stop);
                if (at == text.npos) break;
                auto row = text.substr(0, at);
                Polygon points;
                while (take(row, step ? "=CARTESIAN_POINT('',(" : " x=\"")) {
                    const int x = number(row, step ? '.' : '"', false);
                    if (!take(row, step ? "," : " y=\"")) return false;
                    points.emplace_back(x, number(row, step ? '.' : '"', ipc));
                }
                // A vertical STEP edge refers to two existing points.
                if (!points.empty()) {
                    if (ipc) {
                        if (points.front() != points.back()) return false;
                        points.pop_back();
                    }
                    found.insert(std::move(points));
                }
                text.remove_prefix(at + stop.size());
                if (!step && !take(text, "<Polygon")) break;
            }
        } else {
            continue;
        }
        if (step) {
            for (const auto& p : elevated) {
                auto it = found.find(p);
                if (it == found.end()) return false;
                found.erase(it);
            }
        }
        if (found != approved) return false;
    }
    return true;
}

constexpr auto manifest = "jobset-manifest.json";

// Only the renderer can supply public file names. Hash unknown names in local failure reports.
Certificate certificate(const Artifacts& files, const Design& d, const Profile& p, const Manifest& m,
                        std::string_view job, bool pass) {
    std::string json = "{\"schema_version\":1,\"policy_sha256\":\"" + policy_hash(p, m) +
                       "\",\"input_sha256\":\"" + design_hash(d) +
                       "\",\"job_sha256\":\"" + input_sha256(job) + "\",\"files\":{";
    for (const auto& [name, bytes] : files) {
        if (json.back() != '{') json += ',';
        json += "\"" + (pass ? name : input_sha256(name)) + "\":\"" + input_sha256(bytes) + "\"";
    }
    json += "},\"zero_leakage_verified\":";
    json += pass ? "true}\n" : "false}\n";
    return {pass, std::move(json)};
}

}  // namespace

std::string internal::normalized_token(std::string_view token) {
    return normalize(token);
}

bool internal::Package::clean(const Artifacts& artifacts) const {
    std::set<std::string> keys;
    for (const auto& token : forbidden) {
        keys.insert(compact(token));
        keys.insert(normalize(token));
    }
    std::set<std::string> layers;
    for (const auto& layer : excluded_layers) layers.insert(normalize(layer));
    if (keys.contains("") || layers.contains("")) return false;
    auto safe = [&](const std::string& text) {
        // The writers use plain ASCII. Reject all escape channels, even in comments.
        if (text.find_first_of("&%\\") != text.npos) return false;
        for (unsigned char c : text)
            if ((c < 32 && c != '\n') || c > 126) return false;
        auto body = compact(text);
        for (const auto& key : keys)
            if (body.find(key) != body.npos) return false;
        // IDX uses a mandatory Body element. It carries no layer name.
        // Keep the tags in the explicit manifest scan above.
        for (std::string_view tag : {"<f:body>", "</f:body>"}) {
            const auto at = body.find(tag);
            if (at != body.npos) body.erase(at, tag.size());
        }
        for (const auto& layer : layers)
            if (body.find(layer) != body.npos) return false;
        return true;
    };
    for (const auto& [path, bytes] : artifacts)
        if (!safe(path) || !safe(bytes)) return false;
    return artifacts == files && geometry_matches(artifacts, approved, elevated);
}

Certificate verify_jobset(const Artifacts& files, const Design& d, const Profile& p, const Manifest& m,
                          std::string_view job) {
    try {
        auto expected = internal::render(d, p, m, true);
        auto proof = certificate(expected.files, d, p, m, job, true);
        expected.files.emplace(manifest, proof.json);
        // Exact reconstruction also checks each point, each link and the complete inventory.
        if (!compact(job).empty() && expected.clean(files)) return proof;
    } catch (const std::invalid_argument&) {
        // Never copy rejected input text into the report.
    }
    return certificate(files, d, p, m, job, false);
}

Artifacts release_jobset(const Design& d, const Profile& p, const Manifest& m, std::string_view job,
                         PrivateLedger* local) {
    auto output = internal::render(d, p, m, true);
    auto proof = certificate(output.files, d, p, m, job, true);
    output.files.emplace(manifest, std::move(proof.json));
    if (!verify_jobset(output.files, d, p, m, job).zero_leakage_verified)
        throw std::invalid_argument("Recipient disclosure check failed");
    if (local) *local = std::move(output.local);
    return std::move(output.files);
}

}  // namespace kr::disclosure
