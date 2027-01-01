// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/eco_reqif_governance.hpp"
#include "kr/input_sha256.hpp"

#include <algorithm>
#include <bit>
#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <chrono>
#include <cmath>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace kr {
namespace {
using std::string;
using std::string_view;
using std::to_string;
using std::uint32_t;
using std::uint64_t;

constexpr string_view digits = "0123456789abcdef";

bool is_hex(string_view s, std::size_t n = 64) {
    return s.size() == n && s.find_first_not_of(digits) == string_view::npos;
}

string hex(string_view bytes) {
    string result;
    for (unsigned char b : bytes) {
        result += digits[b >> 4];
        result += digits[b & 15];
    }
    return result;
}

string unhex(string_view s) {
    string result;
    for (std::size_t i = 0; i < s.size(); i += 2)
        result += static_cast<char>(digits.find(s[i]) * 16 + digits.find(s[i + 1]));
    return result;
}

// FIPS 180-4 SHA-512 for the RFC 8032 nonce and challenge.
string sha512(string data) {
    static constexpr uint64_t k[] = {
        0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL,
        0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL, 0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL,
        0xd807aa98a3030242ULL, 0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
        0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL, 0xc19bf174cf692694ULL,
        0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL, 0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
        0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
        0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL,
        0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL, 0x06ca6351e003826fULL, 0x142929670a0e6e70ULL,
        0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
        0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
        0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL, 0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL,
        0xd192e819d6ef5218ULL, 0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
        0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL, 0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL,
        0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL, 0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL,
        0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
        0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL,
        0xca273eceea26619cULL, 0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL,
        0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL, 0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
        0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL,
        0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL,
    };
    std::array<uint64_t, 8> h = {
        0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
        0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL, 0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL,
    };
    const uint64_t bits = data.size() * uint64_t{8};
    data += '\x80';
    while (data.size() % 128 != 112)
        data += '\0';
    data.append(8, '\0');
    for (int i = 7; i >= 0; --i)
        data += static_cast<char>(bits >> (8 * i));
    using std::rotr;
    for (std::size_t offset = 0; offset < data.size(); offset += 128) {
        uint64_t w[80]{};
        for (int i = 0; i < 128; ++i)
            w[i / 8] = (w[i / 8] << 8) | static_cast<unsigned char>(data[offset + i]);
        for (int i = 16; i < 80; ++i) {
            const auto x = w[i - 15], y = w[i - 2];
            w[i] = w[i - 16] + (rotr(x, 1) ^ rotr(x, 8) ^ (x >> 7)) + w[i - 7] +
                   (rotr(y, 19) ^ rotr(y, 61) ^ (y >> 6));
        }
        auto [a, b, c, d, e, f, g, z] = h;
        for (int i = 0; i < 80; ++i) {
            const auto t = z + (rotr(e, 14) ^ rotr(e, 18) ^ rotr(e, 41)) + ((e & f) ^ (~e & g)) + k[i] + w[i];
            const auto u = (rotr(a, 28) ^ rotr(a, 34) ^ rotr(a, 39)) + ((a & b) ^ (a & c) ^ (b & c));
            z = g;
            g = f;
            f = e;
            e = d + t;
            d = c;
            c = b;
            b = a;
            a = t + u;
        }
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
        h[4] += e;
        h[5] += f;
        h[6] += g;
        h[7] += z;
    }
    string result;
    for (auto v : h)
        for (int i = 7; i >= 0; --i)
            result += static_cast<char>(v >> (8 * i));
    return result;
}

// RFC 8032 section 5.1. Both moduli are below 2^255. Eight little-endian
// words leave one spare bit for addition. No compiler-specific wide integers.
using Words = std::array<uint32_t, 8>;

Words words(string_view s) {
    Words w{};
    for (int i = 0; i < 32; ++i)
        w[i / 4] |= uint32_t(static_cast<unsigned char>(s[i])) << (8 * (i % 4));
    return w;
}

string bytes(const Words& n) {
    string s;
    for (auto x : n)
        for (int i = 0; i < 4; ++i)
            s += static_cast<char>(x >> (8 * i));
    return s;
}

constexpr Words choose(Words a, const Words& b, uint32_t bit) {
    for (int i = 0; i < 8; ++i)
        a[i] ^= (a[i] ^ b[i]) & (0u - bit);
    return a;
}

constexpr Words minus_if_ge(Words a, const Words& m) {
    Words d{};
    uint64_t borrow = 0;
    for (int i = 0; i < 8; ++i) {
        const uint64_t t = uint64_t(a[i]) - m[i] - borrow;
        d[i] = static_cast<uint32_t>(t);
        borrow = t >> 63;
    }
    return choose(d, a, static_cast<uint32_t>(borrow));
}

struct Modulus {
    Words m, r2;     // R = 2^256, r2 = R^2 mod m
    uint32_t factor; // -1/m modulo 2^32

    Words add(Words x, const Words& y) const {
        uint64_t carry = 0;
        for (int i = 0; i < 8; ++i) {
            carry += uint64_t(x[i]) + y[i];
            x[i] = static_cast<uint32_t>(carry);
            carry >>= 32;
        }
        return minus_if_ge(x, m);
    }

    // Montgomery product xy/R. Each inner sum fits exactly in 64 bits.
    constexpr Words mul(const Words& x, const Words& y) const {
        uint32_t t[16]{};
        for (int i = 0; i < 8; ++i) {
            uint64_t carry = 0;
            for (int j = 0; j < 8; ++j) {
                carry += uint64_t(x[i]) * y[j] + t[i + j];
                t[i + j] = static_cast<uint32_t>(carry);
                carry >>= 32;
            }
            t[i + 8] = static_cast<uint32_t>(carry);
        }
        Words result{};
        uint64_t high = 0;
        for (int i = 0; i < 8; ++i) {
            const uint32_t q = t[i] * factor;
            uint64_t carry = 0;
            for (int j = 0; j < 8; ++j) {
                carry += uint64_t(q) * m[j] + t[i + j];
                t[i + j] = static_cast<uint32_t>(carry);
                carry >>= 32;
            }
            high += carry + t[i + 8];
            t[i + 8] = static_cast<uint32_t>(high);
            high >>= 32;
        }
        std::copy_n(t + 8, 8, result.begin());
        return minus_if_ge(result, m);
    }

    Words reduce(string_view s) const {
        Words n{};
        for (auto it = s.rbegin(); it != s.rend(); ++it) {
            for (int i = 0; i < 8; ++i)
                n = add(n, n);
            n = add(n, Words{static_cast<unsigned char>(*it)});
        }
        return n;
    }
};

constexpr Modulus field{
    {0xffffffedu, 0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu, 0xffffffffu, 0x7fffffffu},
    {0x5a4u, 0x0u, 0x0u, 0x0u, 0x0u, 0x0u, 0x0u, 0x0u},
    0x286bca1bu};
constexpr Modulus order{
    {0x5cf5d3edu, 0x5812631au, 0xa2f79cd6u, 0x14def9deu, 0x0u, 0x0u, 0x0u, 0x10000000u},
    {0x449c0f01u, 0xa40611e3u, 0x68859347u, 0xd00e1ba7u, 0x17f5be65u, 0xceec73d2u, 0x7c309a3du, 0x399411bu},
    0x12547e1bu};
constexpr Words inverse_power = {0xffffffebu, 0xffffffffu, 0xffffffffu, 0xffffffffu,
                                 0xffffffffu, 0xffffffffu, 0xffffffffu, 0x7fffffffu};
constexpr Words sqrt_power = {0xfffffffeu, 0xffffffffu, 0xffffffffu, 0xffffffffu,
                              0xffffffffu, 0xffffffffu, 0xffffffffu, 0xfffffffu};
constexpr Words one = {0x26u, 0x0u, 0x0u, 0x0u, 0x0u, 0x0u, 0x0u, 0x0u};
constexpr Words curve_d = {0xdf47e9fau, 0x80ed8bfeu, 0xafc62973u, 0x10a18777u,
                           0xbc188690u, 0xe5939207u, 0x729fc526u, 0x2c822b5au};
constexpr Words sqrt_minus_one = {0xfe2bdb04u, 0x3b5807d4u, 0xb51be9edu, 0x3f590fdu,
                                  0x336202d1u, 0x6d6e16bfu, 0xd6c71ba8u, 0x75776b0bu};
constexpr Words base_x = {0x3f9da287u, 0xe2cabc55u, 0x2396e489u, 0x9ca59856u,
                          0xade4b5b7u, 0x9879936bu, 0x7e6077d0u, 0x759e2370u};
constexpr Words base_y = {0x3333334au, 0x33333333u, 0x33333333u, 0x33333333u,
                          0x33333333u, 0x33333333u, 0x33333333u, 0x33333333u};

Words sub(const Words& a, const Words& b) {
    Words neg{};
    uint64_t borrow = 0;
    for (int i = 0; i < 8; ++i) {
        const uint64_t t = uint64_t(field.m[i]) - b[i] - borrow;
        neg[i] = static_cast<uint32_t>(t);
        borrow = t >> 63;
    }
    return field.add(a, neg);
}

Words power(const Words& a, const Words& exponent) {
    Words result = one;
    for (int i = 255; i >= 0; --i) {
        result = field.mul(result, result);
        if ((exponent[i / 32] >> (i % 32)) & 1) result = field.mul(result, a);
    }
    return result;
}

struct Point {
    Words x{}, y = one, z = one, t{};
};

constexpr Point base{base_x, base_y, one, field.mul(base_x, base_y)};

Point sum(const Point& p, const Point& q) {
    const auto a = field.mul(sub(p.y, p.x), sub(q.y, q.x));
    const auto b = field.mul(field.add(p.y, p.x), field.add(q.y, q.x));
    const auto c = field.mul(field.mul(p.t, q.t), field.add(curve_d, curve_d));
    const auto d = field.mul(field.add(p.z, p.z), q.z);
    const auto e = sub(b, a), f = sub(d, c), g = field.add(d, c), h = field.add(b, a);
    return {field.mul(e, f), field.mul(g, h), field.mul(f, g), field.mul(e, h)};
}

Point scale(const Point& p, const Words& n) {
    Point r;
    for (int i = 255; i >= 0; --i) {
        const auto bit = (n[i / 32] >> (i % 32)) & 1u;
        const auto a = sum(r, r), b = sum(a, p);
        r = {choose(a.x, b.x, bit), choose(a.y, b.y, bit), choose(a.z, b.z, bit), choose(a.t, b.t, bit)};
    }
    return r;
}

string encode(const Point& p) {
    const auto inv = field.mul(power(p.z, inverse_power), Words{1});
    auto y = field.mul(p.y, inv);
    y[7] |= field.mul(p.x, inv)[0] << 31;
    return bytes(y);
}

bool decode_key(string_view raw, Point& p) {
    auto y = words(raw);
    const auto sign = y[7] >> 31;
    y[7] &= 0x7fffffffu;
    if (minus_if_ge(y, field.m) != y) return false;
    p.y = field.mul(y, field.r2);
    const auto yy = field.mul(p.y, p.y);
    const auto xx = field.mul(sub(yy, one), power(field.add(field.mul(curve_d, yy), one), inverse_power));
    p.x = power(xx, sqrt_power);
    if (field.mul(p.x, p.x) != xx) p.x = field.mul(p.x, sqrt_minus_one);
    if (field.mul(p.x, p.x) != xx || p.x == Words{}) return false;
    if ((field.mul(p.x, Words{1})[0] & 1) != sign) p.x = sub({}, p.x);
    p.t = field.mul(p.x, p.y);
    const auto check = scale(p, order.m);
    return check.x == Words{} && check.y == check.z;
}

string expand(const EcoSeed& seed) {
    auto secret = sha512(string(reinterpret_cast<const char*>(seed.data()), seed.size()));
    secret[0] = static_cast<char>(secret[0] & 248);
    secret[31] = static_cast<char>((secret[31] & 63) | 64);
    return secret;
}
} // namespace

std::string eco_public_key(const EcoSeed& seed) {
    return hex(encode(scale(base, words(expand(seed)))));
}

std::string eco_sign(const EcoSeed& seed, string_view message) {
    const auto secret = expand(seed);
    const auto a = words(secret);
    const auto r = order.reduce(sha512(secret.substr(32) + string(message)));
    const auto R = encode(scale(base, r));
    const auto k = order.reduce(sha512(R + encode(scale(base, a)) + string(message)));
    const auto ka = order.mul(order.mul(k, order.r2), order.reduce(secret.substr(0, 32)));
    return hex(R + bytes(order.add(r, ka)));
}

bool eco_verify(string_view key, string_view message, string_view signature) {
    if (!is_hex(key) || !is_hex(signature, 128)) return false;
    const auto A = unhex(key), R = unhex(signature.substr(0, 64));
    const auto s = words(unhex(signature.substr(64)));
    Point p;
    if (minus_if_ge(s, order.m) != s || !decode_key(A, p)) return false;
    const auto k = order.reduce(sha512(R + A + string(message)));
    p.x = sub({}, p.x);
    p.t = sub({}, p.t);
    // Compare canonical encodings, so R cannot have an alternate representation.
    return encode(sum(scale(base, s), scale(p, k))) == R;
}

namespace {
void require(bool condition, const char* reason) {
    if (!condition) throw std::invalid_argument(reason);
}

bool present(string_view s) {
    return s.find_first_not_of(" \t\r\n") != string_view::npos;
}

bool xml_char(uint32_t cp) {
    return cp == 9 || cp == 10 || cp == 13 ||
           (cp >= 32 && cp <= 0x10ffff && !(cp >= 0xd800 && cp <= 0xdfff) && cp != 0xfffe && cp != 0xffff);
}

void validate_text(string_view s, bool xml) {
    for (std::size_t i = 0; i < s.size();) {
        const unsigned char c = s[i++];
        if (c < 128) {
            require(!xml || xml_char(c), "invalid XML character");
            continue;
        }
        require(c >= 194 && c <= 244, "invalid UTF-8");
        const int count = c < 224 ? 1 : c < 240 ? 2 : 3;
        uint32_t cp = c & (63u >> count);
        for (int j = 0; j < count; ++j) {
            require(i < s.size() && (s[i] & 192) == 128, "invalid continuation");
            cp = (cp << 6) | (s[i++] & 63);
        }
        require(cp >= (count == 1   ? 128u
                       : count == 2 ? 2048u
                                    : 65536u) &&
                    xml_char(cp),
                "invalid code point");
    }
}

string quote(string_view s) {
    validate_text(s, false);
    string out = "\"";
    for (unsigned char c : s) {
        if (c < 32)
            out += "\\u00" + hex(string(1, static_cast<char>(c)));
        else {
            if (c == '"' || c == '\\') out += '\\';
            out += static_cast<char>(c);
        }
    }
    return out + '"';
}

template <class Range, class Fn> string array_json(const Range& items, Fn fn) {
    string s = "[";
    for (const auto& item : items) {
        if (s.size() > 1) s += ',';
        s += fn(item);
    }
    return s + "]";
}

string role_name(EcoRole role) {
    switch (role) {
    case EcoRole::ElectricalLead:
        return "ElectricalLead";
    case EcoRole::MechanicalLead:
        return "MechanicalLead";
    case EcoRole::ManufacturingQA:
        return "ManufacturingQA";
    case EcoRole::ComplianceOfficer:
        return "ComplianceOfficer";
    }
    throw std::invalid_argument("unknown ECO role");
}

string proposal_json(EcoProposal p) {
    require(present(p.eco_id) && present(p.variant_id) && !p.required_roles.empty() &&
                is_hex(p.baseline_snapshot_sha256) && is_hex(p.candidate_snapshot_sha256),
            "invalid ECO");
    std::sort(p.change_items.begin(), p.change_items.end());
    const auto items = array_json(p.change_items, [](const auto& c) {
        require(present(c.kind) && present(c.target), "invalid ECO change");
        return "[" + quote(c.kind) + "," + quote(c.target) + "," + quote(c.before) + "," + quote(c.after) +
               "]";
    });
    const auto files = array_json(p.file_sha256, [](const auto& pair) {
        require(present(pair.first) && is_hex(pair.second), "invalid file digest");
        return "[" + quote(pair.first) + "," + quote(pair.second) + "]";
    });
    return "{\"eco_id\":" + quote(p.eco_id) + ",\"variant_id\":" + quote(p.variant_id) +
           ",\"baseline_snapshot_sha256\":" + quote(p.baseline_snapshot_sha256) +
           ",\"candidate_snapshot_sha256\":" + quote(p.candidate_snapshot_sha256) +
           ",\"change_items\":" + items + ",\"files\":" + files +
           ",\"required_roles\":" + array_json(p.required_roles, [](auto r) { return quote(role_name(r)); }) +
           ",\"distinct_signers_required\":" + (p.distinct_signers_required ? "true" : "false") + "}";
}
} // namespace

EcoApprovalLedger::EcoApprovalLedger(EcoProposal p, EcoTrust trust) : trust_(std::move(trust)) {
    for (const auto& [name, key] : trust_) {
        require(present(name) && is_hex(key.public_key), "invalid signer");
        validate_text(name, false);
    }
    edit(std::move(p));
}

void EcoApprovalLedger::edit(EcoProposal p) {
    auto revision = proposal_json(p);
    if (!revisions_.empty() && revisions_.back() == revision) return;
    revisions_.push_back(std::move(revision));
    required_ = std::move(p.required_roles);
    distinct_ = p.distinct_signers_required;
}

string EcoApprovalLedger::payload(EcoRole role, const string& signer) const {
    return "[\"kr.eco.v1\"," + to_string(revisions_.size()) + "," + quote(role_name(role)) + "," +
           quote(signer) + "," + revisions_.back() + "]";
}

bool EcoApprovalLedger::approve(EcoRole role, const string& signer, const string& signature) {
    const auto key = trust_.find(signer);
    if (key == trust_.end() || !required_.contains(role) || !key->second.roles.contains(role)) return false;
    for (const auto& e : history_) {
        if (e.generation == revisions_.size() &&
            (role == e.role || (distinct_ && trust_.at(e.signer).public_key == key->second.public_key)))
            return false;
    }
    if (!eco_verify(key->second.public_key, payload(role, signer), signature)) return false;
    history_.push_back({role, signer, signature, revisions_.size()});
    return true;
}

bool EcoApprovalLedger::approved() const {
    std::size_t count = 0;
    for (const auto& e : history_)
        if (e.generation == revisions_.size()) ++count;
    return count == required_.size();
}

string EcoApprovalLedger::audit_json() const {
    return string("{\"schema\":\"kr.eco.v1\",\"approved\":") + (approved() ? "true" : "false") +
           ",\"revisions\":" + array_json(revisions_, [](const auto& s) { return s; }) + ",\"approvals\":" +
           array_json(history_,
                      [&](const auto& e) {
                          return "{\"generation\":" + to_string(e.generation) +
                                 ",\"role\":" + quote(role_name(e.role)) + ",\"signer\":" + quote(e.signer) +
                                 ",\"public_key\":" + quote(trust_.at(e.signer).public_key) +
                                 ",\"signature\":" + quote(e.signature) + ",\"status\":" +
                                 quote(e.generation == revisions_.size() ? "APPROVED" : "STALE_EDITED") + "}";
                      }) +
           "}";
}

namespace {
constexpr string_view space = " \t\r\n";

string trim(string_view s) {
    if (!present(s)) return {};
    auto start = s.find_first_not_of(space);
    return string(s.substr(start, s.find_last_not_of(space) - start + 1));
}

void append_codepoint(string& s, uint32_t cp) {
    require(xml_char(cp), "illegal character reference");
    if (cp < 128)
        s += static_cast<char>(cp);
    else {
        int n = cp < 2048 ? 1 : cp < 65536 ? 2 : 3;
        s += static_cast<char>((n == 1 ? 192 : n == 2 ? 224 : 240) | (cp >> (6 * n)));
        while (n-- > 0)
            s += static_cast<char>(128 | ((cp >> (6 * n)) & 63));
    }
}

string decode(string_view s) {
    string out;
    while (!s.empty()) {
        const auto pos = s.find('&');
        out += s.substr(0, pos);
        if (pos == s.npos) break;
        s.remove_prefix(pos + 1);
        const auto end = s.find(';');
        require(end != s.npos, "unterminated entity");
        auto e = s.substr(0, end);
        s.remove_prefix(end + 1);
        if (e == "amp")
            out += '&';
        else if (e == "lt")
            out += '<';
        else if (e == "gt")
            out += '>';
        else if (e == "quot")
            out += '"';
        else if (e == "apos")
            out += '\'';
        else {
            require(e.starts_with('#'), "custom entity refused");
            const bool hex_ref = e.starts_with("#x");
            e.remove_prefix(hex_ref ? 2 : 1);
            uint32_t cp = 0;
            auto [p, ec] = std::from_chars(e.data(), e.data() + e.size(), cp, hex_ref ? 16 : 10);
            require(ec == std::errc{} && p == e.data() + e.size(), "invalid character reference");
            append_codepoint(out, cp);
        }
    }
    return out;
}

string escape(string_view s) {
    string result;
    for (char c : s) {
        switch (c) {
        case '<':
            result += "&lt;";
            break;
        case '>':
            result += "&gt;";
            break;
        case '&':
            result += "&amp;";
            break;
        case '"':
            result += "&quot;";
            break;
        case '\t':
            result += "&#9;";
            break;
        case '\n':
            result += "&#10;";
            break;
        case '\r':
            result += "&#13;";
            break;
        default:
            result += c;
        }
    }
    return result;
}

struct Node {
    string name, text;
    std::map<string, string> attrs;
    std::vector<Node> children;

    string attr(const string& key) const {
        auto it = attrs.find(key);
        return it == attrs.end() ? string{} : it->second;
    }

    string id() const {
        auto value = attr("IDENTIFIER");
        require(present(value), "missing ReqIF identifier");
        return value;
    }

    const Node& child(string_view tag, bool optional = false) const {
        static const Node empty{};
        const Node* result = nullptr;
        for (const auto& c : children)
            if (c.name == tag) {
                require(!result, "duplicate ReqIF container");
                result = &c;
            }
        require(optional || result, "missing ReqIF element");
        return result ? *result : empty;
    }

    void write(string& s, bool semantic = false, const Node* omit = nullptr) const {
        s += "<" + name;
        for (const auto& [key, v] : attrs)
            if (!semantic || key != "LAST-CHANGE") s += " " + key + "=\"" + escape(v) + "\"";
        if (children.empty() && text.empty())
            s += "/>";
        else {
            s += ">" + escape(text);
            for (const auto& c : children)
                if (&c != omit) c.write(s, semantic, omit);
            s += "</" + name + ">";
        }
    }

    string digest(const Node* omit = nullptr) const {
        string s;
        // Export time changes when a specification is regenerated. Revision is
        // checked separately, including LAST-CHANGE when no revision was supplied.
        write(s, true, omit);
        return input_sha256(s);
    }
};

// A non-expanding XML subset. No DTD, processing instructions, mixed content,
// external resources or user-defined entities. Bound the tree independently of bytes.
class Reader {
    string_view rest;
    std::size_t nodes = 0;
    std::set<string> ids;

    bool take(string_view prefix) {
        if (!rest.starts_with(prefix)) return false;
        rest.remove_prefix(prefix.size());
        return true;
    }

    string_view until(string_view end) {
        const auto pos = rest.find(end);
        require(pos != rest.npos, "truncated XML");
        auto s = rest.substr(0, pos);
        rest.remove_prefix(pos + end.size());
        return s;
    }

    bool skip_space() {
        const auto n = std::min(rest.size(), rest.find_first_not_of(space));
        rest.remove_prefix(n);
        return n != 0;
    }

    void comments() {
        while (take("<!--")) {
            const auto body = until("-->");
            require(body.find("--") == string_view::npos && !body.ends_with('-'), "invalid comment");
        }
    }

    string name() {
        constexpr string_view letters = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz_";
        require(!rest.empty() && letters.find(rest.front()) != letters.npos,
                "invalid XML name or declaration");
        const auto n =
            rest.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz_0123456789-.:");
        require(n <= 128, "bad XML name");
        string value(rest.substr(0, n));
        rest.remove_prefix(n);
        return value;
    }

    Node element(int depth) {
        require(depth <= 48 && ++nodes <= 50000 && take("<"), "XML structure or size");
        Node node;
        node.name = name();
        for (;;) {
            bool separated = skip_space();
            if (take("/>")) return node;
            if (take(">")) break;
            require(separated && node.attrs.size() < 64, "invalid XML attributes");
            auto key = name();
            skip_space();
            require(take("="), "missing attribute assignment");
            skip_space();
            require(!rest.empty() && (rest.front() == '"' || rest.front() == '\''), "unquoted attribute");
            auto delimiter = rest.substr(0, 1);
            rest.remove_prefix(1);
            auto raw = until(delimiter);
            require(raw.find('<') == raw.npos, "invalid attribute");
            string normalized(raw);
            for (char& c : normalized)
                if (c == '\t' || c == '\r' || c == '\n') c = ' ';
            auto value = decode(normalized);
            require(depth == 1 || key != "xmlns", "nested default namespace");
            if (key == "IDENTIFIER")
                require(value.size() <= 256 && ids.insert(value).second, "invalid or duplicate identifier");
            require(node.attrs.emplace(key, value).second, "duplicate XML attribute");
        }
        for (;;) {
            if (take("</")) {
                require(name() == node.name, "mismatched tag");
                skip_space();
                require(take(">"), "invalid closing tag");
                if (!node.children.empty()) {
                    require(!present(node.text), "mixed content not supported");
                    node.text.clear();
                }
                return node;
            }
            if (rest.starts_with("<!--"))
                comments();
            else if (rest.starts_with('<'))
                node.children.push_back(element(depth + 1));
            else {
                auto n = rest.find('<');
                require(n != rest.npos && rest.substr(0, n).find("]]>") == rest.npos, "invalid XML text");
                node.text += decode(rest.substr(0, n));
                rest.remove_prefix(n);
            }
        }
    }

  public:
    explicit Reader(string_view xml) : rest(xml) {}

    Node read() {
        validate_text(rest, true);
        take("\xef\xbb\xbf");
        if (take("<?xml ")) {
            const auto decl = until("?>");
            require(decl.starts_with("version=") && decl.find('<') == decl.npos, "invalid XML declaration");
        }
        skip_space();
        while (rest.starts_with("<!--")) {
            comments();
            skip_space();
        }
        auto root = element(1);
        skip_space();
        while (rest.starts_with("<!--")) {
            comments();
            skip_space();
        }
        require(rest.empty() && root.name == "REQ-IF" &&
                    root.attr("xmlns") == "http://www.omg.org/spec/ReqIF/20110401/reqif.xsd",
                "expected ReqIF");
        return root;
    }
};

struct Object {
    string kind, name, digest;
    std::map<string, string> values;
};

using Index = std::map<string, const Node*>;

void index_nodes(const Node& node, Index& index) {
    if (node.attrs.contains("IDENTIFIER")) index.emplace(node.id(), &node);
    for (const auto& c : node.children)
        index_nodes(c, index);
}

const Node& resolve(const Index& index, const Node& ref, string_view kind) {
    const auto it = index.find(trim(ref.text));
    require(it != index.end() && it->second->name == kind, "missing or wrong ReqIF definition");
    return *it->second;
}

void check_hierarchy(const Node& node, const Index& index) {
    if (node.name == "SPEC-HIERARCHY") {
        node.id();
        resolve(index, node.child("OBJECT").child("SPEC-OBJECT-REF"), "SPEC-OBJECT");
    }
    for (const auto& c : node.children)
        check_hierarchy(c, index);
}

struct Types {
    std::map<string, string> hashes;
    std::map<string, const Node*> owners;

    explicit Types(const Node& content) {
        for (const auto& type : content.child("SPEC-TYPES").children) {
            hashes.emplace(type.id(), type.digest());
            for (const auto& def : type.child("SPEC-ATTRIBUTES", true).children)
                owners.emplace(def.id(), &type);
        }
    }
};

Object read_object(const Node& node, const Index& index, const Types& types) {
    const auto& type = resolve(index, node.child("TYPE").child("SPEC-OBJECT-TYPE-REF"), "SPEC-OBJECT-TYPE");
    Object obj{type.attr("LONG-NAME"), node.attr("LONG-NAME"), {}, {}};
    const Node* applicability = nullptr;
    require(obj.name.size() <= 512 && obj.kind.size() <= 128, "long ReqIF name");
    for (const auto& value : node.child("VALUES", true).children) {
        require(value.name == "ATTRIBUTE-VALUE-STRING" || value.name == "ATTRIBUTE-VALUE-REAL" ||
                    value.name == "ATTRIBUTE-VALUE-INTEGER" || value.name == "ATTRIBUTE-VALUE-BOOLEAN" ||
                    value.name == "ATTRIBUTE-VALUE-DATE",
                "unsupported ReqIF attribute type");
        const auto kind = "ATTRIBUTE-DEFINITION-" + value.name.substr(16);
        const auto& definition = resolve(index, value.child("DEFINITION").child(kind + "-REF"), kind);
        const auto owner = types.owners.find(definition.id());
        require(owner != types.owners.end() && owner->second == &type, "attribute belongs to another type");
        auto key = definition.attr("LONG-NAME");
        if (key.empty()) key = definition.id();
        // Evidence already binds its variant. Dropping assembly B must not
        // invalidate assembly A's unchanged requirement and check.
        if (key == "Variants" && obj.kind != "Design" && obj.kind != "Check") applicability = &value;
        require(key.size() <= 128 && value.attrs.contains("THE-VALUE") &&
                    obj.values.emplace(key, value.attr("THE-VALUE")).second,
                "ambiguous ReqIF attribute");
    }
    obj.digest = input_sha256(node.digest(applicability) + types.hashes.at(type.id()));
    return obj;
}
} // namespace

std::vector<ReqIfTraceabilityEngine::Attributes>
ReqIfTraceabilityEngine::verification_values(string_view xml) {
    require(xml.size() <= 4 * 1024 * 1024, "ReqIF exceeds 4 MiB");
    const auto root = Reader(xml).read();
    const auto& content = root.child("CORE-CONTENT").child("REQ-IF-CONTENT");
    Index index;
    index_nodes(root, index);
    check_hierarchy(content.child("SPECIFICATIONS"), index);
    const Types types(content);
    std::vector<Attributes> rows;
    for (const auto& node : content.child("SPEC-OBJECTS").children) {
        auto obj = read_object(node, index, types);
        require(node.name == "SPEC-OBJECT" && obj.kind == "Verification", "expected a verification record");
        rows.push_back(std::move(obj.values));
    }
    return rows;
}

// Emit a standalone scalar ReqIF exchange. Stable IDs keep unrelated evidence
// current when requirements are split or inserted elsewhere in the specification.
ReqIfTraceabilityEngine ReqIfTraceabilityEngine::create(std::vector<ReqIfRequirement> requirements,
                                                        string_view creation_time) {
    require(creation_time.size() == 20 && creation_time[4] == '-' && creation_time[7] == '-' &&
                creation_time[10] == 'T' && creation_time[13] == ':' && creation_time[16] == ':' &&
                creation_time[19] == 'Z',
            "expected UTC YYYY-MM-DDThh:mm:ssZ");
    const auto number = [&](int pos, int size = 2) {
        unsigned n = 0;
        const auto end = creation_time.data() + pos + size;
        auto [ptr, ec] = std::from_chars(creation_time.data() + pos, end, n);
        require(ec == std::errc{} && ptr == end, "invalid date digits");
        return n;
    };
    const std::chrono::year_month_day date{std::chrono::year(static_cast<int>(number(0, 4))),
                                           std::chrono::month(number(5)), std::chrono::day(number(8))};
    require(date.ok() && number(0, 4) > 0 && number(11) < 24 && number(14) < 60 && number(17) < 60,
            "invalid UTC date");
    const string changed = " LAST-CHANGE=\"" + escape(creation_time) + "\"";
    const auto tag = [&](const string& kind, const string& id, const string& name = "") {
        return "<" + kind + " IDENTIFIER=\"" + escape(id) + "\"" + changed +
               (name.empty() ? "" : " LONG-NAME=\"" + escape(name) + "\"");
    };
    string xml =
        "<REQ-IF xmlns=\"http://www.omg.org/spec/ReqIF/20110401/reqif.xsd\">"
        "<THE-HEADER><REQ-IF-HEADER IDENTIFIER=\"_header\"><CREATION-TIME>" +
        escape(creation_time) +
        "</CREATION-TIME><REQ-IF-TOOL-ID>HyperRoute</REQ-IF-TOOL-ID><REQ-IF-VERSION>1.0</REQ-IF-VERSION>"
        "<SOURCE-TOOL-ID>HyperRoute</SOURCE-TOOL-ID><TITLE>Requirements</TITLE></REQ-IF-HEADER></THE-HEADER>"
        "<CORE-CONTENT><REQ-IF-CONTENT><DATATYPES>" +
        tag("DATATYPE-DEFINITION-STRING", "_string") + " MAX-LENGTH=\"4194304\"/></DATATYPES><SPEC-TYPES>" +
        tag("SPEC-OBJECT-TYPE", "_req", "Requirement") + "><SPEC-ATTRIBUTES>";
    for (const string key : {"Text", "Revision", "Limit", "Unit", "Variants"})
        xml += tag("ATTRIBUTE-DEFINITION-STRING", "_" + key, key) +
               "><TYPE><DATATYPE-DEFINITION-STRING-REF>_string</DATATYPE-DEFINITION-STRING-REF>"
               "</TYPE></ATTRIBUTE-DEFINITION-STRING>";
    xml += "</SPEC-ATTRIBUTES></SPEC-OBJECT-TYPE>" + tag("SPEC-OBJECT-TYPE", "_Design", "Design") + "/>" +
           tag("SPEC-OBJECT-TYPE", "_Check", "Check") + "/>" + tag("SPEC-RELATION-TYPE", "_link") + "/>" +
           tag("SPECIFICATION-TYPE", "_spec_type") + "/></SPEC-TYPES><SPEC-OBJECTS>";
    std::sort(requirements.begin(), requirements.end(),
              [](const auto& a, const auto& b) { return a.id < b.id; });
    string links, hierarchy;
    std::set<string> emitted;
    for (const auto& req : requirements) {
        const string id = escape(req.id);
        require(!id.empty() &&
                    id.find_first_not_of(
                        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") == id.npos &&
                    string_view("0123456789.-").find(id.front()) == id.npos,
                "invalid ReqIF ID");
        xml += tag("SPEC-OBJECT", id) + "><VALUES>";
        const auto value = [&](const string& key, const string& v) {
            xml += "<ATTRIBUTE-VALUE-STRING THE-VALUE=\"" + escape(v) +
                   "\"><DEFINITION><ATTRIBUTE-DEFINITION-STRING-REF>_" + key +
                   "</ATTRIBUTE-DEFINITION-STRING-REF></DEFINITION></ATTRIBUTE-VALUE-STRING>";
        };
        value("Text", req.text);
        value("Revision", req.revision);
        value("Limit", req.limit);
        value("Unit", req.unit);
        string variants;
        for (const auto& v : req.variants) {
            require(present(v) && trim(v) == v && v.find(',') == v.npos, "invalid variant");
            if (!variants.empty()) variants += ',';
            variants += v;
        }
        value("Variants", variants);
        xml += "</VALUES><TYPE><SPEC-OBJECT-TYPE-REF>_req</SPEC-OBJECT-TYPE-REF></TYPE></SPEC-OBJECT>";
        hierarchy += tag("SPEC-HIERARCHY", "_h" + input_sha256(id)) + "><OBJECT><SPEC-OBJECT-REF>" + id +
                     "</SPEC-OBJECT-REF></OBJECT></SPEC-HIERARCHY>";
        const auto bind = [&](const string& kind, const std::set<string>& keys) {
            for (const auto& key : keys) {
                const auto target = "_" + kind + input_sha256(key);
                if (emitted.insert(target).second)
                    xml += tag("SPEC-OBJECT", target, key) + "><TYPE><SPEC-OBJECT-TYPE-REF>_" + kind +
                           "</SPEC-OBJECT-TYPE-REF></TYPE></SPEC-OBJECT>";
                links +=
                    tag("SPEC-RELATION", "_r" + input_sha256(id + target)) + "><SOURCE><SPEC-OBJECT-REF>" +
                    id +
                    "</SPEC-OBJECT-REF></SOURCE>"
                    "<TARGET><SPEC-OBJECT-REF>" +
                    target +
                    "</SPEC-OBJECT-REF></TARGET>"
                    "<TYPE><SPEC-RELATION-TYPE-REF>_link</SPEC-RELATION-TYPE-REF></TYPE></SPEC-RELATION>";
            }
        };
        bind("Design", req.targets);
        bind("Check", req.checks);
    }
    xml += "</SPEC-OBJECTS><SPEC-RELATIONS>" + links + "</SPEC-RELATIONS><SPECIFICATIONS>" +
           tag("SPECIFICATION", "_spec") + "><CHILDREN>" + hierarchy +
           "</CHILDREN><TYPE><SPECIFICATION-TYPE-REF>_spec_type</SPECIFICATION-TYPE-REF></TYPE>"
           "</SPECIFICATION></SPECIFICATIONS></REQ-IF-CONTENT></CORE-CONTENT></REQ-IF>";
    return parse(xml);
}

ReqIfTraceabilityEngine ReqIfTraceabilityEngine::parse(string_view xml) {
    // XML 1.0 end-of-line normalization precedes attribute normalization.
    require(xml.size() <= 4 * 1024 * 1024, "ReqIF exceeds 4 MiB");
    string normalized;
    if (xml.find('\r') != xml.npos) {
        for (std::size_t i = 0; i < xml.size(); ++i) {
            if (xml[i] != '\r')
                normalized += xml[i];
            else {
                normalized += '\n';
                if (i + 1 < xml.size() && xml[i + 1] == '\n') ++i;
            }
        }
        xml = normalized;
    }
    auto root = Reader(xml).read();
    const auto& header = root.child("THE-HEADER").child("REQ-IF-HEADER");
    header.id();
    require(trim(header.child("REQ-IF-VERSION").text) == "1.0", "unsupported ReqIF version");
    const auto& content = root.child("CORE-CONTENT").child("REQ-IF-CONTENT");
    Index index;
    index_nodes(root, index);
    check_hierarchy(content.child("SPECIFICATIONS", true), index);
    const Types types(content);
    ReqIfTraceabilityEngine engine;
    std::map<string, Object> objects;
    std::map<string, std::set<string>> bindings;
    for (const auto& node : content.child("SPEC-OBJECTS").children) {
        require(node.name == "SPEC-OBJECT", "expected SPEC-OBJECT");
        const auto id = node.id();
        auto& obj = objects[id];
        obj = read_object(node, index, types);
        if (obj.kind == "Design" || obj.kind == "Check") {
            require(present(obj.name), "unnamed target or check");
            continue;
        }
        auto& req = engine.requirements_[id];
        req.id = id;
        auto& v = obj.values;
        req.text = v.contains("Text") ? v["Text"] : obj.name;
        req.revision = v.contains("Revision") ? v["Revision"] : node.attr("LAST-CHANGE");
        req.limit = v["Limit"];
        req.unit = v["Unit"];
        string_view variants = v["Variants"];
        while (!variants.empty()) {
            const auto end = variants.find(',');
            auto variant = trim(variants.substr(0, end));
            require(!variant.empty() && req.variants.insert(variant).second, "invalid variant list");
            if (end == variants.npos) break;
            variants.remove_prefix(end + 1);
            require(!variants.empty(), "missing variant");
        }
        bindings[id].insert(obj.digest);
    }
    require(!engine.requirements_.empty(), "no requirements");
    for (const auto& link : content.child("SPEC-RELATIONS", true).children) {
        require(link.name == "SPEC-RELATION", "expected SPEC-RELATION");
        link.id();
        const auto& type =
            resolve(index, link.child("TYPE").child("SPEC-RELATION-TYPE-REF"), "SPEC-RELATION-TYPE");
        auto source = trim(link.child("SOURCE").child("SPEC-OBJECT-REF").text);
        auto target = trim(link.child("TARGET").child("SPEC-OBJECT-REF").text);
        if (!engine.requirements_.contains(source)) std::swap(source, target);
        if (!engine.requirements_.contains(source)) {
            require(objects.contains(source) && objects.contains(target), "unresolved relation");
            continue;
        }
        auto& req = engine.requirements_.at(source);
        auto it = objects.find(target);
        if (it == objects.end())
            engine.missing_[source].insert(target);
        else {
            const auto& obj = it->second;
            if (obj.kind == "Design") req.targets.insert(obj.name);
            if (obj.kind == "Check") req.checks.insert(obj.name);
            bindings[source].insert(link.digest() + types.hashes.at(type.id()) + obj.digest);
        }
    }
    for (auto& [id, req] : engine.requirements_)
        req.sha256 = input_sha256(array_json(bindings.at(id), quote));
    root.write(engine.xml_);
    require(engine.xml_.size() <= 4 * 1024 * 1024, "canonical ReqIF exceeds 4 MiB");
    return engine;
}

std::set<string> ReqIfTraceabilityEngine::linked_requirements(string_view key) const {
    std::set<string> ids;
    for (const auto& [id, req] : requirements_)
        if (req.targets.contains(string(key)) || req.checks.contains(string(key))) ids.insert(id);
    return ids;
}

string ReqIfEvidence::waiver_payload() const {
    return "[\"kr.waiver.v1\"," + quote(requirement) + "," + quote(variant) + "," + quote(check) + "," +
           quote(revision) + "," + quote(requirement_sha256) + "," + quote(board_sha256) + "," +
           quote(schematic_sha256) + "," + quote(report_id) + "," + quote(report_sha256) + "," +
           to_string(timestamp) + "," + quote(rationale) + "," + quote(signer) + "," + to_string(expiry) +
           "]";
}

namespace {
bool valid_waiver(const ReqIfEvidence& e, const EcoTrust& trust, std::int64_t now) {
    const auto it = trust.find(e.signer);
    return present(e.rationale) && present(e.signer) && e.expiry > now && e.timestamp > 0 &&
           e.timestamp <= now && it != trust.end() && it->second.roles.contains(EcoRole::ComplianceOfficer) &&
           eco_verify(it->second.public_key, e.waiver_payload(), e.signature);
}

bool valid_limit(const ReqIfRequirement& r) {
    if (r.limit.empty() && r.unit.empty()) return true;
    static const std::set<string> units = {"V",   "mV",  "A",  "mA",   "W",  "mW",  "Hz",     "kHz", "MHz",
                                           "GHz", "ohm", "mm", "um",   "nm", "mil", "s",      "ms",  "us",
                                           "ns",  "ps",  "K",  "degC", "dB", "dBm", "dBuV/m", "%"};
    double value = 0;
    const auto* end = r.limit.data() + r.limit.size();
    const auto [ptr, ec] = kr::from_chars_double(r.limit.data(), end, value);
    return ec == std::errc{} && ptr == end && std::isfinite(value) && units.contains(r.unit);
}

bool applies(const ReqIfRequirement& r, const string& variant) {
    return r.variants.empty() || r.variants.contains(variant);
}
} // namespace

ReqIfCoverage ReqIfTraceabilityEngine::coverage(const std::map<string, ReqIfBuild>& builds,
                                                const std::vector<ReqIfEvidence>& evidence, std::int64_t now,
                                                const EcoTrust& trust) const {
    ReqIfCoverage result;
    using Key = std::tuple<string, string, string>;
    std::map<Key, const ReqIfEvidence*> records;
    std::set<Key> invalid;
    for (const auto& e : evidence) {
        const auto req = requirements_.find(e.requirement);
        if (!builds.contains(e.variant) || (req != requirements_.end() && !applies(req->second, e.variant)))
            continue;
        const bool linked = req != requirements_.end() && req->second.checks.contains(e.check);
        const Key key{e.variant, e.requirement, e.check};
        if (e.verdict == ReqIfVerdict::Waived && (!linked || !valid_waiver(e, trust, now))) {
            result.orphan_waivers.insert(e.report_id);
            invalid.insert(key);
        }
        // Each offline release manifest must identify exactly one current report per check.
        if (!records.emplace(key, &e).second) records[key] = nullptr;
    }
    for (const auto& [variant, build] : builds) {
        require(present(variant), "missing build variant");
        result.variants.insert(variant);
        for (const auto& [id, req] : requirements_) {
            if (!applies(req, variant)) continue;
            ReqIfCoverage::Row row{variant, id, {}, {}, req.targets, {}};
            bool stale = false, failed = false, waived = false;
            if (req.targets.empty() || req.checks.empty()) {
                result.orphan_requirements.insert(id);
                row.issues.emplace_back("orphan_requirement");
            }
            if (!present(req.revision) || !present(req.text))
                row.issues.emplace_back("missing_text_or_revision");
            if (!valid_limit(req)) row.issues.emplace_back("invalid_limit_or_unit");
            if (auto it = missing_.find(id); it != missing_.end())
                for (const auto& key : it->second)
                    row.issues.push_back("missing_object:" + key);
            for (const auto& target : req.targets)
                if (!build.targets.contains(target)) row.issues.push_back("missing_target:" + target);
            for (const auto& check : req.checks) {
                const Key key{variant, id, check};
                const auto found = records.find(key);
                if (found == records.end() || !found->second) {
                    row.issues.push_back(
                        (found == records.end() ? "missing_evidence:" : "ambiguous_evidence:") + check);
                    continue;
                }
                const auto& e = *found->second;
                row.reports.emplace(check, e);
                auto report = build.report_sha256.find(e.report_id);
                if (!is_hex(e.board_sha256) || !is_hex(e.schematic_sha256) || !is_hex(e.report_sha256) ||
                    !present(e.report_id) || e.timestamp <= 0 || e.timestamp > now ||
                    report == build.report_sha256.end())
                    row.issues.push_back("missing_or_invalid_report:" + check + ":" + e.report_id);
                else if (e.requirement_sha256 != req.sha256 || e.revision != req.revision ||
                         e.board_sha256 != build.board_sha256 ||
                         e.schematic_sha256 != build.schematic_sha256 || e.report_sha256 != report->second) {
                    stale = true;
                    row.issues.push_back("stale_evidence:" + check + ":" + e.report_id);
                } else if (e.verdict == ReqIfVerdict::Fail) {
                    failed = true;
                    row.issues.push_back("failed:" + check);
                } else if (e.verdict == ReqIfVerdict::Waived) {
                    if (invalid.contains(key))
                        row.issues.push_back("orphan_waiver:" + e.report_id);
                    else
                        waived = true;
                } else if (e.verdict != ReqIfVerdict::Pass)
                    row.issues.push_back("unknown_verdict:" + check);
            }
            row.status = failed                ? "failed"
                         : stale               ? "stale_after_edit"
                         : !row.issues.empty() ? "unverified"
                         : waived              ? "waived_signed"
                                               : "verified";
            result.rows.push_back(std::move(row));
        }
    }
    return result;
}

bool ReqIfCoverage::complete() const {
    return !rows.empty() && orphan_waivers.empty() && orphan_requirements.empty() &&
           std::all_of(rows.begin(), rows.end(), [](const auto& row) {
               return row.status == "verified" || row.status == "waived_signed";
           });
}

string ReqIfCoverage::json() const {
    std::map<string, std::map<string, std::size_t>> counts;
    for (const auto& v : variants)
        counts.try_emplace(v);
    for (const auto& r : rows)
        ++counts[r.variant][r.status];
    const auto summary = array_json(counts, [](const auto& pair) {
        string s = "{\"variant\":" + quote(pair.first);
        for (const string_view status :
             {"verified", "failed", "waived_signed", "unverified", "stale_after_edit"}) {
            const auto it = pair.second.find(string(status));
            s += "," + quote(status) + ":" + to_string(it == pair.second.end() ? 0 : it->second);
        }
        return s + "}";
    });
    const auto report_json = [](const auto& pair) {
        const auto& [check, e] = pair;
        const string verdict = e.verdict == ReqIfVerdict::Pass     ? "pass"
                               : e.verdict == ReqIfVerdict::Fail   ? "fail"
                               : e.verdict == ReqIfVerdict::Waived ? "waived"
                                                                   : "unknown";
        string record =
            "{\"check\":" + quote(check) + ",\"report_id\":" + quote(e.report_id) +
            ",\"report_sha256\":" + quote(e.report_sha256) + ",\"board_sha256\":" + quote(e.board_sha256) +
            ",\"schematic_sha256\":" + quote(e.schematic_sha256) + ",\"revision\":" + quote(e.revision) +
            ",\"requirement_sha256\":" + quote(e.requirement_sha256) +
            ",\"timestamp\":" + to_string(e.timestamp) + ",\"verdict\":" + quote(verdict);
        if (e.verdict == ReqIfVerdict::Waived)
            record += ",\"rationale\":" + quote(e.rationale) + ",\"signer\":" + quote(e.signer) +
                      ",\"signature\":" + quote(e.signature) + ",\"expiry\":" + to_string(e.expiry);
        return record + "}";
    };
    const auto details = array_json(rows, [&](const Row& r) {
        return "{\"variant\":" + quote(r.variant) + ",\"requirement\":" + quote(r.requirement) +
               ",\"status\":" + quote(r.status) + ",\"issues\":" + array_json(r.issues, quote) +
               ",\"targets\":" + array_json(r.targets, quote) +
               ",\"reports\":" + array_json(r.reports, report_json) + "}";
    });
    return string("{\"complete\":") + (complete() ? "true" : "false") + ",\"summary\":" + summary +
           ",\"orphan_requirements\":" + array_json(orphan_requirements, quote) +
           ",\"orphan_waivers\":" + array_json(orphan_waivers, quote) + ",\"rows\":" + details + "}";
}

} // namespace kr
