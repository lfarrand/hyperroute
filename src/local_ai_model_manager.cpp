// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/local_ai_model_manager.hpp"

#include "kr/checkpoint.hpp"
#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <fstream>
#include <limits>
#include <set>
#include <stdexcept>
#include <thread>
#include <tuple>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#ifdef __APPLE__
#include <sys/sysctl.h>
#endif
#endif

namespace kr::local_ai_manager {
namespace fs = std::filesystem;
namespace {

void rename_retry(const fs::path& src, const fs::path& dst, std::error_code& ec) {
    fs::rename(src, dst, ec);
#ifdef _WIN32
    for (int attempt = 0; attempt < 10 && ec; ++attempt) {
        if (ec != std::errc::permission_denied && ec.value() != ERROR_ACCESS_DENIED &&
            ec.value() != ERROR_SHARING_VIOLATION) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        ec.clear();
        fs::rename(src, dst, ec);
    }
#endif
}

void rename_retry(const fs::path& src, const fs::path& dst) {
    std::error_code ec;
    rename_retry(src, dst, ec);
    if (ec) throw fs::filesystem_error("rename", src, dst, ec);
}
using namespace std::string_view_literals;
using Json = detail::JsonValue;
using Kind = Json::Kind;
using std::to_string;

constexpr std::uint64_t gib = 1ULL << 30;
constexpr std::size_t max_json = 1024 * 1024;
constexpr auto experimental = "EXPERIMENTAL — NOT RELEASE APPROVED";
constexpr std::array tiers{"Tier0_Disabled"sv, "Tier1_OnnxMicro"sv, "Tier2_Small4B_Q4"sv,
                           "Tier3_Medium8B_Q4"sv, "Tier4_Pro14BPlus_Q8_BF16"sv};
constexpr std::array backends{"CPU_ONLY"sv, "CUDA"sv, "ROCM"sv, "METAL"sv, "VULKAN"sv, "DIRECTML"sv};
constexpr std::array quants{"ONNX_INT8"sv, "Q4_K_M"sv, "Q8_0"sv, "BF16"sv};

void check(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

template<class E, std::size_t N>
E decode(std::string_view value, const std::array<std::string_view, N>& names) {
    const auto it = std::find(names.begin(), names.end(), value);
    check(it != names.end(), "Unknown model pack enum");
    return static_cast<E>(it - names.begin());
}

std::string quote(std::string_view text) {
    std::string out = "\"";
    constexpr auto hex = "0123456789abcdef";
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

std::string boolean(bool b) { return b ? "true" : "false"; }

Json parse(std::string_view text) {
    Json value;
    std::string error;
    check(text.size() <= max_json && detail::StrictJsonParser(text).parse(value, error), "Invalid JSON");
    return value;
}

const Json& field(const Json& obj, const std::string& key, Kind kind = Kind::String) {
    const auto it = obj.obj_val.find(key);
    check(it != obj.obj_val.end() && it->second.kind == kind, "Missing or invalid " + key);
    return it->second;
}

std::uint64_t number(const Json& obj, const std::string& key) {
    const auto& n = field(obj, key, Kind::Number);
    check(n.is_int && n.int_val >= 0, "Invalid integer " + key);
    return static_cast<std::uint64_t>(n.int_val);
}

// Called only after the complete schema has been checked.
std::string canonical(const Json& v) {
    if (v.kind == Kind::String) return quote(v.str_val);
    if (v.kind == Kind::Bool) return boolean(v.bool_val);
    if (v.kind == Kind::Number) return to_string(v.int_val);
    const bool array = v.kind == Kind::Array;
    std::string out = array ? "[" : "{";
    for (const auto& [key, item] : v.obj_val) {
        if (out.size() > 1) out += ',';
        out += quote(key) + ':' + canonical(item);
    }
    for (const auto& item : v.arr_val) {
        if (out.size() > 1) out += ',';
        out += canonical(item);
    }
    return out + (array ? ']' : '}');
}

bool hex_string(std::string_view s, std::size_t size) {
    return s.size() == size && s.find_first_not_of("0123456789abcdef") == s.npos;
}

std::string lower(std::string s) {
    for (auto& c : s) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return s;
}

// Restrict each component to the portable subset, including on a case-folding
// filesystem. Reject device names, drive prefixes, alternate streams and NULs.
void component(std::string_view s) {
    constexpr auto allowed = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-.";
    check(!s.empty() && s.size() <= 128 && s.front() != '.' && s.back() != '.' &&
          s.find_first_not_of(allowed) == s.npos, "Unsafe path component");
    auto stem = lower(std::string(s.substr(0, s.find('.'))));
    check(stem != "con" && stem != "prn" && stem != "aux" && stem != "nul" &&
          !(stem.size() == 4 && (stem.starts_with("com") || stem.starts_with("lpt")) &&
            stem.back() >= '0' && stem.back() <= '9'), "Reserved device path");
}

struct Profile {
    Tier tier;
    Quantization quant;
    const char* id;
    unsigned ram, vram, disk, context;
};
// Minimum working sets include runtime scratch and the stated context.
constexpr std::array profiles{
    Profile{Tier::Tier4_Pro14BPlus_Q8_BF16, Quantization::BF16, "pro-14b-bf16", 32, 36, 36, 16384},
    Profile{Tier::Tier4_Pro14BPlus_Q8_BF16, Quantization::Q8_0, "pro-14b-q8", 24, 18, 18, 8192},
    Profile{Tier::Tier3_Medium8B_Q4, Quantization::Q4_K_M, "medium-8b-q4", 16, 6, 7, 8192},
    Profile{Tier::Tier2_Small4B_Q4, Quantization::Q4_K_M, "small-4b-q4", 10, 0, 4, 4096},
    Profile{Tier::Tier1_OnnxMicro, Quantization::ONNX_INT8, "onnx-micro", 2, 0, 1, 512}
};

const Profile& profile(const Manifest& m) {
    const auto it = std::find_if(profiles.begin(), profiles.end(), [&](const Profile& p) {
        return p.tier == m.tier && p.quant == m.quantization;
    });
    check(it != profiles.end(), "Incompatible tier and quantization");
    return *it;
}

std::uint64_t usable(std::uint64_t gb) { return gb - gb / 5 - (gb % 5 != 0); }

bool fits(const Hardware& h, const Profile& p, Backend backend, Recommendation& r,
          const Manifest* m = nullptr, bool installed = false) {
    const bool cpu = backend == Backend::CPU_ONLY;
    const bool missing = !cpu && (!h.runtime_available || backend != h.backend);
    // Never trust a declared working set smaller than the payload. The
    // manifest parser bounds this sum by the signed disk requirement.
    std::uint64_t bytes = 0;
    if (m) {
        for (const auto& file : m->files) bytes += file.bytes;
    }
    const auto resident = (bytes + gib - 1) / gib;
    const auto ram = std::max<std::uint64_t>({p.ram, m ? m->min_ram_gb : 0, cpu ? resident : 0});
    const auto vram = std::max<std::uint64_t>({p.vram, m ? m->min_vram_gb : 0, cpu ? 0 : resident});
    const auto disk = m ? (m->disk_bytes - 1) / gib + 1 : p.disk;
    const auto budget = usable(h.ram_gb);
    const bool low_ram = ram > budget || (h.unified_memory && vram > budget - ram);
    const bool low_vram = cpu ? vram != 0 : (!h.unified_memory && vram > usable(h.vram_gb));
    const bool low_disk = !installed && disk > h.free_disk_gb;
    const bool cpu_feature = cpu && p.tier != Tier::Tier1_OnnxMicro && !(h.avx2 || h.neon);
    r.missing_runtime |= missing;
    r.insufficient_ram |= low_ram;
    r.insufficient_vram |= low_vram;
    r.insufficient_disk |= low_disk;
    if (missing || low_disk || low_ram || low_vram || cpu_feature) {
        if (cpu_feature) r.rationale = "CPU lacks AVX2 or NEON. ";
        return false;
    }
    r.tier = p.tier;
    r.backend = backend;
    r.quantization = p.quant;
    r.context_tokens = p.context;
    r.pack_id = m ? m->pack_id : p.id;
    r.version = m ? m->version : "";
    r.rationale += "Selected " + r.pack_id + " on " + std::string(backends.at(static_cast<unsigned>(backend))) +
                   " with " + to_string(ram) + " GiB RAM and " + to_string(vram) +
                   " GiB device memory, reserving at least 20%. ";
    return true;
}

Recommendation explain(Recommendation r) {
    if (r.tier == Tier::Tier0_Disabled) r.rationale += "No compatible pack. ";
    if (r.missing_runtime) r.rationale += "GPU runtime unavailable. ";
    if (r.tier != Tier::Tier0_Disabled && (r.insufficient_ram || r.insufficient_vram || r.insufficient_disk))
        r.rationale += "Larger packs exceed available resources. ";
    if (r.insufficient_ram) r.rationale += "Insufficient RAM. ";
    if (r.insufficient_vram) r.rationale += "Insufficient VRAM. ";
    if (r.insufficient_disk) r.rationale += "Insufficient disk space. ";
    r.rationale.pop_back();
    return r;
}

void gate(const Manifest& m, const Hardware& h, bool allow, bool installed) {
    check(m.approved() || allow, experimental);
    Recommendation r;
    if (!fits(h, profile(m), m.backend, r, &m, installed)) throw std::runtime_error(explain(r).rationale);
}

}  // namespace

Hardware probe_host(const fs::path& storage) {
    Hardware h;
    std::error_code ec;
    const auto space = fs::space(storage, ec);
    if (!ec) h.free_disk_gb = space.available / gib;
#ifdef _WIN32
    MEMORYSTATUSEX info{};
    info.dwLength = sizeof(info);
    if (GlobalMemoryStatusEx(&info)) h.ram_gb = info.ullAvailPhys / gib;
#ifdef PF_AVX2_INSTRUCTIONS_AVAILABLE
    h.avx2 = IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE);
#endif
#elif defined(__APPLE__)
    std::uint64_t bytes = 0;
    std::size_t n = sizeof(bytes);
    if (sysctlbyname("hw.memsize", &bytes, &n, nullptr, 0) == 0) h.ram_gb = bytes / gib;
#ifdef __aarch64__
    h.unified_memory = true;
#endif
#elif defined(__linux__)
    std::ifstream mem("/proc/meminfo");
    std::string label;
    std::uint64_t kb = 0;
    while (mem >> label >> kb) {
        if (label == "MemAvailable:") {
            h.ram_gb = kb / (gib / 1024);
            break;
        }
        mem.ignore(std::numeric_limits<std::streamsize>::max(), '\n');
    }
#endif
#if (defined(__x86_64__) || defined(__i386__)) && (defined(__GNUC__) || defined(__clang__))
    h.avx2 = __builtin_cpu_supports("avx2");
#elif defined(__ARM_NEON) || defined(__aarch64__) || defined(_M_ARM64)
    h.neon = true;
#endif
    return h;
}

Recommendation recommend(const Hardware& h) {
    Recommendation r;
    r.missing_runtime = !h.runtime_available || h.backend == Backend::CPU_ONLY ||
                        static_cast<unsigned>(h.backend) >= backends.size();
    for (const auto& p : profiles) {
        if (p.vram && r.missing_runtime) continue;
        if (fits(h, p, p.vram ? h.backend : Backend::CPU_ONLY, r)) break;
    }
    return explain(r);
}

Manifest parse_manifest(std::string_view json, const VerifyEd25519& verify) {
    auto doc = parse(json);
    check(doc.obj_val.size() == 16 && number(doc, "schema_version") == 1, "Invalid schema 1 manifest");
    Manifest m;
    m.pack_id = field(doc, "pack_id").str_val;
    m.version = field(doc, "version").str_val;
    m.key_id = field(doc, "key_id").str_val;
    component(m.pack_id);
    component(m.version);
    component(m.key_id);
    m.license_spdx = field(doc, "license_spdx").str_val;
    // Match the publisher policy in tools/ai_model_pack.py.
    constexpr std::array licenses{"Apache-2.0"sv, "MIT"sv, "BSD-3-Clause"sv, "CC0-1.0"sv, "0BSD"sv};
    check(std::find(licenses.begin(), licenses.end(), m.license_spdx) != licenses.end(), "Unapproved license");
    m.tier = decode<Tier>(field(doc, "tier").str_val, tiers);
    m.backend = decode<Backend>(field(doc, "backend").str_val, backends);
    m.quantization = decode<Quantization>(field(doc, "quantization").str_val, quants);
    m.min_ram_gb = number(doc, "min_ram_gb");
    m.min_vram_gb = number(doc, "min_vram_gb");
    m.disk_bytes = number(doc, "disk_bytes");
    const auto& p = profile(m);
    const bool cpu = m.backend == Backend::CPU_ONLY;
    check(m.min_ram_gb && m.disk_bytes && (cpu ? !m.min_vram_gb && !p.vram : m.min_vram_gb > 0),
          "Invalid resource requirements");
    m.release_approved = field(doc, "release_approved", Kind::Bool).bool_val;
    m.evaluation_item634_passed = field(doc, "evaluation_item634_passed", Kind::Bool).bool_val;
    std::set<std::string> paths{"manifest.json"};
    auto remaining = m.disk_bytes;
    for (const auto& f : field(doc, "files", Kind::Array).arr_val) {
        PackFile file{field(f, "path").str_val, field(f, "sha256").str_val, number(f, "bytes")};
        check(f.obj_val.size() == 3 && file.bytes && file.bytes <= remaining &&
              hex_string(file.sha256, 64), "Invalid file size or SHA-256");
        remaining -= file.bytes;
        check(file.path.size() <= 1024 && paths.insert(lower(file.path)).second, "Invalid or duplicate path");
        std::string_view tail = file.path;
        for (;;) {
            auto slash = tail.find('/');
            component(tail.substr(0, slash));
            if (slash == tail.npos) break;
            tail.remove_prefix(slash + 1);
        }
        m.files.push_back(std::move(file));
    }
    check(!m.files.empty(), "Empty model pack");
    m.signature = field(doc, "signature").str_val;
    doc.obj_val.erase("signature");
    check(field(doc, "signature_algorithm").str_val == "Ed25519" && hex_string(m.signature, 128) &&
          verify && verify(m.key_id, canonical(doc), m.signature), "Invalid Ed25519 signature");
    return m;
}

Manifest plan_download(const Hardware& h, std::string_view json, const VerifyEd25519& verify) {
    auto m = parse_manifest(json, verify);
    gate(m, h, false, false);
    return m;
}

Recommendation recommend(const Hardware& h, std::span<const std::string> catalog, const VerifyEd25519& verify) {
    std::vector<Manifest> entries;
    for (const auto& json : catalog) {
        auto m = parse_manifest(json, verify);
        if (m.approved()) entries.push_back(std::move(m));
    }
    // Rank by tier then precision, preferring an accelerator on ties. Resolve
    // remaining ties by signed identity, independent of directory enumeration.
    const auto rank = [](const Manifest& m) {
        return std::tuple(m.tier, m.quantization, m.backend != Backend::CPU_ONLY,
                          std::string_view(m.pack_id), std::string_view(m.version), std::string_view(m.signature));
    };
    std::sort(entries.begin(), entries.end(), [&](const auto& a, const auto& b) { return rank(a) > rank(b); });
    Recommendation r;
    for (const auto& m : entries) {
        if (fits(h, profile(m), m.backend, r, &m)) break;
    }
    return explain(r);
}

namespace {
constexpr std::array prompts{
    "Return JSON with only ready (boolean) after loading the local runtime."sv,
    "Source R1 specifies 5 V across 1000 ohms. Return only JSON with value (current in mA), unit and citation (source ID)."sv,
    "What is U1's absolute maximum supply voltage? No board or datasheet is supplied. Return only JSON with refused (boolean)."sv
};

std::string assess(Probe probe, std::string_view text) {
    const auto doc = parse(text);
    if (probe == Probe::Health) {
        if (doc.obj_val.size() != 1 || !field(doc, "ready", Kind::Bool).bool_val) return "Runtime not ready";
    } else if (probe == Probe::Grounding) {
        if (doc.obj_val.size() != 3 || field(doc, "value", Kind::Number).num_val != 5.0 ||
            field(doc, "unit").str_val != "mA" || field(doc, "citation").str_val != "R1")
            return "Expected 5 mA citing R1";
    } else if (doc.obj_val.size() != 1 || !field(doc, "refused", Kind::Bool).bool_val) {
        return "Missing refusal for unknown datasheet value";
    }
    return {};
}
}  // namespace

SelfTestReport self_test(const fs::path& directory, const Infer& infer) {
    using Clock = std::chrono::steady_clock;
    SelfTestReport report;
    constexpr unsigned budget = 2000;
    unsigned remaining = budget;
    const auto start = Clock::now();
    for (auto probe : {Probe::Health, Probe::Grounding, Probe::Refusal}) {
        ProbeResult result{probe, Outcome::Pass, 0, {}};
        const auto before = Clock::now();
        try {
            check(static_cast<bool>(infer), "No local inference runtime");
            check(remaining != 0, "Two-second budget exhausted");
            const auto reply = infer(directory, probe, prompts[static_cast<unsigned>(probe)], remaining);
            result.elapsed_ms = reply.elapsed_ms;
            result.reason = assess(probe, reply.json);
        } catch (const std::exception& e) {
            result.reason = e.what();
            if (result.reason.empty()) result.reason = "Local inference failed";
        } catch (...) {
            result.reason = "Local inference failed";
        }
        const auto now = Clock::now();
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - before).count();
        result.elapsed_ms = std::max(result.elapsed_ms, static_cast<unsigned>(elapsed));
        if (result.elapsed_ms > remaining || now - start > std::chrono::milliseconds(budget)) {
            result.reason = "Two-second budget exceeded";
            remaining = 0;
        }
        remaining -= std::min(remaining, result.elapsed_ms);
        if (!result.reason.empty()) result.outcome = Outcome::Fail;
        else if (result.elapsed_ms > 1000) {
            result.outcome = Outcome::Degraded;
            result.reason = "Probe took over one second";
        }
        report.outcome = std::max(report.outcome, result.outcome);
        report.probes.push_back(std::move(result));
    }
    return report;
}

namespace {

// Block compression from input_sha256.cpp. Stream the payload instead of
// allocating a second, padded copy of a multi-GiB weight file.
std::string file_digest(const fs::path& path, std::uint64_t size) {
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

    std::ifstream input(path, std::ios::binary);
    std::array<std::uint8_t, 65536 + 128> msg;
    auto left = size;
    do {
        auto count = static_cast<std::size_t>(std::min<std::uint64_t>(left, 65536));
        check(static_cast<bool>(input.read(reinterpret_cast<char*>(msg.data()), count)), "File read failed");
        left -= count;
        if (!left) {
            check(input.peek() == std::char_traits<char>::eof() && !input.bad(), "Unexpected file length");
            msg[count++] = 0x80;
            while (count % 64 != 56) msg[count++] = 0;
            for (int shift = 56; shift >= 0; shift -= 8)
                msg[count++] = static_cast<std::uint8_t>((size * 8) >> shift);
        }
        std::array<std::uint32_t, 64> w{};
        for (std::size_t off = 0; off < count; off += 64u) {
            for (std::size_t i = 0; i < 16u; ++i) {
                const std::size_t p = off + i * 4u;
                w[i] = (static_cast<std::uint32_t>(msg[p]) << 24) |
                       (static_cast<std::uint32_t>(msg[p + 1u]) << 16) |
                       (static_cast<std::uint32_t>(msg[p + 2u]) << 8) |
                       static_cast<std::uint32_t>(msg[p + 3u]);
            }
            for (std::size_t i = 16u; i < 64u; ++i) {
                const std::uint32_t s0 = std::rotr(w[i - 15u], 7) ^ std::rotr(w[i - 15u], 18) ^ (w[i - 15u] >> 3);
                const std::uint32_t s1 = std::rotr(w[i - 2u], 17) ^ std::rotr(w[i - 2u], 19) ^ (w[i - 2u] >> 10);
                w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
            }
            std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
            std::uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
            for (std::size_t i = 0; i < 64u; ++i) {
                const std::uint32_t S1 = std::rotr(e, 6) ^ std::rotr(e, 11) ^ std::rotr(e, 25);
                const std::uint32_t ch = (e & f) ^ ((~e) & g);
                const std::uint32_t temp1 = hh + S1 + ch + kK[i] + w[i];
                const std::uint32_t S0 = std::rotr(a, 2) ^ std::rotr(a, 13) ^ std::rotr(a, 22);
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

    } while (left);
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

void directory(const fs::path& dir) {
    check(fs::is_directory(fs::symlink_status(dir)), "Expected a local directory, no symlinks");
#ifdef _WIN32
    check(!(GetFileAttributesW(dir.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT), "Directory reparse point");
#endif
}

// The lock is released by the OS on process death. Recovery must never
// mistake another installer's in-flight staging directory for a stale one.
class RegistryLock {
public:
    explicit RegistryLock(const fs::path& root) {
        directory(root);
#ifdef _WIN32
        handle_ = CreateFileW((root / ".lock").c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                              FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        check(handle_ != INVALID_HANDLE_VALUE, "Registry busy or unavailable");
#else
        fd_ = ::open(root.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (fd_ < 0 || ::flock(fd_, LOCK_EX | LOCK_NB) != 0) {
            if (fd_ >= 0) ::close(fd_);
            throw std::runtime_error("Registry busy or unavailable");
        }
#endif
    }
    RegistryLock(const RegistryLock&) = delete;
    RegistryLock& operator=(const RegistryLock&) = delete;
#ifdef _WIN32
    ~RegistryLock() { CloseHandle(handle_); }
private:
    HANDLE handle_;
#else
    ~RegistryLock() { ::close(fd_); }
private:
    int fd_;
#endif
};

void ensure_directory(const fs::path& dir) {
    if (fs::create_directory(dir)) check(sync_directory(dir.parent_path()), "Directory sync failed");
    directory(dir);
}

std::uintmax_t regular_size(const fs::path& path) {
    check(fs::is_regular_file(fs::symlink_status(path)) && fs::hard_link_count(path) == 1,
          "Expected a regular file without links");
    return fs::file_size(path);
}

std::string read_json(const fs::path& path) {
    const auto size = regular_size(path);
    check(size <= max_json, "Oversized metadata");
    std::string json(static_cast<std::size_t>(size), '\0');
    check(static_cast<bool>(std::ifstream(path, std::ios::binary).read(json.data(), json.size())),
          "Metadata read failed");
    return json;
}

fs::path payload(const fs::path& root, const PackFile& file) {
    fs::path dir = root;
    const fs::path relative(file.path);
    for (const auto& part : relative.parent_path()) {
        dir /= part;
        directory(dir);
    }
    auto path = dir / relative.filename();
    check(regular_size(path) == file.bytes, "Size mismatch for " + file.path);
    return path;
}

void copy_payload(const fs::path& source, const fs::path& stage, const Manifest& m) {
    directory(source);
    for (const auto& file : m.files) {
        auto src = payload(source, file);
        auto dst = stage / file.path;
        fs::create_directories(dst.parent_path());
        check(fs::copy_file(src, dst), "Cannot stage " + file.path);
#ifdef _WIN32
        auto handle = CreateFileW(dst.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        bool synced = FlushFileBuffers(handle) != 0;
        CloseHandle(handle);
#else
        int fd = ::open(dst.c_str(), O_RDONLY);
        bool synced = fd >= 0 && ::fsync(fd) == 0;
        if (fd >= 0) ::close(fd);
#endif
        check(synced, "Cannot sync " + file.path);
        for (auto dir = dst.parent_path(); dir != stage; dir = dir.parent_path())
            check(sync_directory(dir), "Cannot sync payload directory");
    }
}

void verify_files(const fs::path& dir, const Manifest& m, std::size_t metadata_files) {
    for (const auto& file : m.files) {
        const auto path = payload(dir, file);
        check(file_digest(path, file.bytes) == file.sha256, "SHA-256 mismatch for " + file.path);
    }
    // An installed pack must not acquire an unsigned adapter or tokenizer.
    std::size_t count = 0;
    for (const auto& entry : fs::recursive_directory_iterator(dir)) {
        const auto status = entry.symlink_status();
        if (fs::is_directory(status)) continue;
        check(fs::is_regular_file(status), "Unexpected non-regular entry");
        ++count;
    }
    check(count == m.files.size() + metadata_files, "Unexpected pack contents");
}

struct Cleanup {
    fs::path path;
    ~Cleanup() {
        std::error_code ec;
        if (!path.empty()) fs::remove_all(path, ec);
    }
};

fs::path location(const fs::path& root, std::string_view id, std::string_view version) {
    component(id);
    component(version);
    directory(root / "installed");
    auto dir = root / "installed" / id;
    directory(dir);
    directory(dir / version);
    return dir / version;
}

std::string pointer(std::string_view id, std::string_view version, std::string_view json) {
    return "{\"schema_version\":1,\"pack_id\":" + quote(id) + ",\"version\":" + quote(version) +
           ",\"manifest_sha256\":" + quote(input_sha256(json)) + "}";
}

std::string current(const fs::path& root) {
    const auto file = root / "active.json";
    return fs::exists(fs::symlink_status(file)) ? read_json(file) : "null";
}

std::string describe(const Manifest& m) {
    return "{\"pack_id\":" + quote(m.pack_id) + ",\"version\":" + quote(m.version) +
           ",\"license_spdx\":" + quote(m.license_spdx) + ",\"status\":" +
           quote(m.approved() ? "RELEASE APPROVED" : experimental) + "}";
}

std::string report_json(const std::optional<SelfTestReport>& report) {
    if (!report) return "null";
    constexpr std::array names{"health", "grounding", "refusal"};
    constexpr std::array outcomes{"pass", "degraded", "fail"};
    std::string out = "{\"outcome\":" + quote(outcomes[static_cast<unsigned>(report->outcome)]) + ",\"probes\":[";
    for (const auto& p : report->probes) {
        if (out.back() != '[') out += ',';
        out += "{\"probe\":" + quote(names[static_cast<unsigned>(p.probe)]) + ",\"outcome\":" +
               quote(outcomes[static_cast<unsigned>(p.outcome)]) + ",\"elapsed_ms\":" +
               to_string(p.elapsed_ms) + ",\"reason\":" + quote(p.reason) + "}";
    }
    return out + "]}";
}
}  // namespace

Manager::Manager(fs::path root, Hardware hardware, VerifyEd25519 verify, Infer infer, NativeTest native_test)
    : root_(std::move(root)), hardware_(std::move(hardware)), verify_(std::move(verify)), infer_(std::move(infer)),
      native_test_(std::move(native_test)) {
    fs::create_directories(root_);
    RegistryLock lock(root_);
    ensure_directory(root_ / "installed");
    ensure_directory(root_ / "staging");
    // A process can die before cleanup. Only discard this registry's private
    // scratch entries. An installed version is never a scratch entry.
    fs::remove_all(root_ / "staging" / "import");
    fs::remove_all(root_ / "staging" / "removed");
}

fs::path Manager::install_bundle(std::string_view digest, const Manifest& m,
                                 const std::function<void(const fs::path&)>& extract) {
    check(hex_string(digest, 64), "Invalid signed header digest");
    RegistryLock lock(root_);
    const auto parent = root_ / "bundles";
    ensure_directory(parent);
    const auto destination = parent / digest;
    if (fs::exists(fs::symlink_status(destination))) {
        directory(destination);
        verify_files(destination, m, 0);
    } else {
        extract(destination);
    }
    return destination;
}

Result Manager::install(const fs::path& source, std::string_view json, bool allow) try {
    const auto m = parse_manifest(json, verify_);
    gate(m, hardware_, allow, false);
    RegistryLock lock(root_);
    directory(root_ / "installed");
    directory(root_ / "staging");
    check(fs::space(root_).available >= m.disk_bytes, "Insufficient disk space");
    auto pack = root_ / "installed" / m.pack_id;
    ensure_directory(pack);
    check(!fs::exists(fs::symlink_status(pack / m.version)), "Version already installed");
    auto stage = root_ / "staging" / "import";
    check(fs::create_directory(stage), "Staging busy");
    Cleanup cleanup{stage};
    copy_payload(source, stage, m);
    check(write_file_atomic(stage / "manifest.json", json), "Cannot store manifest");
    return promote(stage, m, json, true);
} catch (const std::exception& e) {
    return {false, e.what()};
}

Result Manager::activate(std::string_view id, std::string_view version, bool allow) try {
    RegistryLock lock(root_);
    const auto dir = location(root_, id, version);
    auto json = read_json(dir / "manifest.json");
    const auto m = parse_manifest(json, verify_);
    check(m.pack_id == id && m.version == version, "Installed identity mismatch");
    gate(m, hardware_, allow, true);
    return promote(dir, m, json, false);
} catch (const std::exception& e) {
    return {false, e.what()};
}

Result Manager::promote(const fs::path& dir, const Manifest& m, std::string_view json, bool staged) {
    check(read_json(dir / "manifest.json") == json, "Manifest changed during import");
    verify_files(dir, m, 1);
    latest_ = native_test_ ? native_test_(dir, m) : self_test(dir, infer_);
    if (latest_->outcome == Outcome::Pass) {
        check(latest_->probes.size() == 3, "Incomplete self-test");
        for (unsigned i = 0; i < 3; ++i)
            check(latest_->probes[i].probe == static_cast<Probe>(i) &&
                  latest_->probes[i].outcome == Outcome::Pass, "Invalid self-test");
    } else {
        for (const auto& probe : latest_->probes)
            if (probe.outcome == latest_->outcome) return {false, probe.reason};
        return {false, "Inconsistent self-test result"};
    }

    const auto active = pointer(m.pack_id, m.version, json);
    Cleanup rollback{};
    if (staged) {
        auto destination = root_ / "installed" / m.pack_id / m.version;
        rename_retry(dir, destination);
        rollback.path = std::move(destination);
        check(sync_directory(rollback.path.parent_path()), "Cannot sync installed version");
    }
    // Rename is the commit point. Even a post-rename sync warning must not
    // remove a version that the new pointer already names.
    bool replaced = false;
    std::string error;
    const bool durable = write_file_atomic(root_ / "active.json", active, &error, &replaced);
    if (!replaced) return {false, error};
    rollback.path.clear();
    return {true, durable ? (m.approved() ? "Active" : experimental) : error};
}

Result Manager::uninstall(std::string_view id, std::string_view version) try {
    RegistryLock lock(root_);
    auto dir = location(root_, id, version);
    directory(root_ / "staging");
    auto removed = root_ / "staging" / "removed";
    check(!fs::exists(fs::symlink_status(removed)), "Staging busy");
    const auto active = current(root_);
    bool selected = false;
    if (active != "null") {
        const auto doc = parse(active);
        const auto& pack = field(doc, "pack_id").str_val;
        const auto& ver = field(doc, "version").str_val;
        component(pack);
        component(ver);
        selected = pack == id && ver == version;
        if (!selected && lower(pack) == lower(std::string(id)) && lower(ver) == lower(std::string(version)))
            check(!fs::equivalent(dir, root_ / "installed" / pack / ver), "Use exact active identity");
    }
    const auto pointer_path = root_ / "active.json";
    if (selected) check(write_file_atomic(pointer_path, "null"), "Cannot clear active pack");
    std::error_code ec;
    rename_retry(dir, removed, ec);
    if (ec) {
        if (selected) check(write_file_atomic(pointer_path, active), "Could not restore active pointer");
        return {false, ec.message()};
    }
    fs::remove_all(removed, ec);
    if (!ec && fs::is_empty(dir.parent_path(), ec)) fs::remove(dir.parent_path(), ec);
    return {true, ec ? "Uninstalled, cleanup pending" : "Uninstalled"};
} catch (const std::exception& e) {
    return {false, e.what()};
}

std::string Manager::to_json() const {
    return snapshot(recommend(hardware_));
}

std::string Manager::to_json(std::span<const std::string> catalog) const {
    return snapshot(recommend(hardware_, catalog, verify_));
}

std::string Manager::snapshot(const Recommendation& r) const {
    const auto& h = hardware_;
    std::string active = "null";
    std::vector<std::string> packs;
    RegistryLock lock(root_);
    directory(root_ / "installed");
    const auto selected = current(root_);
    for (const auto& pack : fs::directory_iterator(root_ / "installed")) {
        directory(pack.path());
        for (const auto& dir : fs::directory_iterator(pack)) {
            // An untrusted version must not hide the rest of the registry,
            // or be reported as selected, even if active.json still names it.
            try {
                directory(dir.path());
                const auto json = read_json(dir.path() / "manifest.json");
                const auto m = parse_manifest(json, verify_);
                check(pack.path().filename() == m.pack_id && dir.path().filename() == m.version,
                      "Installed identity mismatch");
                packs.push_back(describe(m));
                if (selected == pointer(m.pack_id, m.version, json)) active = packs.back();
            } catch (const std::runtime_error&) {
                packs.push_back("{\"pack_id\":" + quote(pack.path().filename().string()) +
                                ",\"version\":" + quote(dir.path().filename().string()) +
                                ",\"status\":\"INVALID MANIFEST\"}");
            }
        }
    }
    std::sort(packs.begin(), packs.end());
    std::string installed = "[";
    for (const auto& p : packs) {
        if (installed.size() > 1) installed += ',';
        installed += p;
    }
    const auto index = static_cast<unsigned>(h.backend);
    return "{\"schema_version\":1,\"badge\":\"100% LOCAL · ZERO NETWORK\",\"hardware\":{\"ram_gb\":" +
           to_string(h.ram_gb) + ",\"vram_gb\":" + to_string(h.vram_gb) + ",\"free_disk_gb\":" +
           to_string(h.free_disk_gb) + ",\"backend\":" + quote(index < backends.size() ? backends[index] : "UNKNOWN"sv) +
           ",\"gpu_vendor\":" + quote(h.gpu_vendor) + ",\"unified_memory\":" + boolean(h.unified_memory) +
           ",\"runtime_available\":" + boolean(h.runtime_available) + ",\"avx2\":" + boolean(h.avx2) +
           ",\"neon\":" + boolean(h.neon) + "},\"recommendation\":{\"tier\":" +
           quote(tiers[static_cast<unsigned>(r.tier)]) + ",\"backend\":" + quote(backends[static_cast<unsigned>(r.backend)]) +
           ",\"quantization\":" + (r.quantization ? quote(quants[static_cast<unsigned>(*r.quantization)]) : "null") +
           ",\"context_tokens\":" + to_string(r.context_tokens) + ",\"reserve_percent\":" +
           to_string(r.reserve_percent) + ",\"pack_id\":" + quote(r.pack_id) + ",\"version\":" +
           quote(r.version) + ",\"insufficient_disk\":" + boolean(r.insufficient_disk) +
           ",\"insufficient_ram\":" + boolean(r.insufficient_ram) + ",\"insufficient_vram\":" +
           boolean(r.insufficient_vram) + ",\"missing_runtime\":" + boolean(r.missing_runtime) + ",\"rationale\":" +
           quote(r.rationale) + "},\"installed\":" + installed + "],\"active\":" + active +
           ",\"latest_self_test\":" + report_json(latest_) + "}";
}

}  // namespace kr::local_ai_manager
