// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Structure-aware libFuzzer harness for the Gerber RS-274X, .gbrjob, supplement, and Excellon reader (plan item 314).
#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "kr/gerber_reader.hpp"

extern "C" size_t LLVMFuzzerMutate(uint8_t* data, size_t size, size_t max_size);

namespace {
using namespace kr;

constexpr std::size_t kMaxFuzzInputBytes = 131072;
constexpr std::string_view kPkgHeader = "===GERBER_PKG===";
constexpr std::string_view kFilePrefix = "===FILE:";
constexpr std::string_view kFileSuffix = "===";

bool has_refusal_code(std::string_view msg) {
    return msg.starts_with("input.") || msg.starts_with("preflight.");
}

std::string_view ltrim(std::string_view sv) {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) sv.remove_prefix(1);
    return sv;
}

bool looks_like_excellon(std::string_view sv) {
    const std::string_view t = ltrim(sv);
    if (t.starts_with("M48") || t.starts_with("METRIC") || t.starts_with("INCH") || t.starts_with(";#@!")) {
        return true;
    }
    return t.find("\nM48") != std::string_view::npos || t.find("\nT01C") != std::string_view::npos;
}

struct BundleFile {
    std::string name;
    std::string content;
};

bool unpack_bundle(std::string_view sv, std::vector<BundleFile>& files) {
    if (!sv.starts_with(kPkgHeader)) return false;
    files.clear();
    std::size_t pos = kPkgHeader.size();
    while (pos < sv.size() && (sv[pos] == '\r' || sv[pos] == '\n')) ++pos;
    while (pos < sv.size()) {
        if (sv.substr(pos, kFilePrefix.size()) != kFilePrefix) break;
        pos += kFilePrefix.size();
        const std::size_t end_hdr = sv.find(kFileSuffix, pos);
        if (end_hdr == std::string_view::npos) break;
        std::string name(sv.substr(pos, end_hdr - pos));
        pos = end_hdr + kFileSuffix.size();
        if (pos < sv.size() && sv[pos] == '\r') ++pos;
        if (pos < sv.size() && sv[pos] == '\n') ++pos;
        const std::size_t next_file = sv.find("\n===FILE:", pos);
        std::string_view body;
        if (next_file == std::string_view::npos) {
            body = sv.substr(pos);
            pos = sv.size();
        } else {
            body = sv.substr(pos, next_file - pos);
            pos = next_file + 1;
        }
        if (!name.empty()) files.push_back({std::move(name), std::string(body)});
    }
    return !files.empty();
}

std::string pack_bundle(const std::vector<BundleFile>& files) {
    std::string out(kPkgHeader);
    out.push_back('\n');
    for (const auto& f : files) {
        out.append(kFilePrefix);
        out.append(f.name);
        out.append(kFileSuffix);
        out.push_back('\n');
        out.append(f.content);
        if (out.empty() || out.back() != '\n') out.push_back('\n');
    }
    return out;
}

std::string mutate_gerber_text(const std::string& input, std::mt19937& rng, std::size_t max_len) {
    static constexpr std::array<const char*, 24> kSnippets = {
        "%FSLAX46Y46*%",
        "%MOMM*%",
        "%MOIN*%",
        "%LPD*%",
        "%LPC*%",
        "%LMX*%",
        "%LMY*%",
        "%LR45*%",
        "%LS1.25*%",
        "%SRX2Y2I5.0J5.0*%",
        "%SR*%",
        "%TF.FileFunction,Copper,L1,Top*%",
        "%TF.FilePolarity,Negative*%",
        "%TO.N,SIG1*%",
        "%TD*%",
        "%AMM1*$3=$1+$2x0.5*21,1,$1,$3,0,0,0*1,0,$2,0,0*%",
        "%AMM2*4,1,3,0,0,2,0,1,2,0,0,0*5,1,6,0,0,1.5,15*7,0,0,2.0,1.0,0.3,0*%",
        "%ADD10C,0.5*%",
        "%ADD11R,1.2X0.8X0.3*%",
        "%ADD12O,2.0X1.0*%",
        "%ADD13P,1.5X6X30*%",
        "%ADD14M1,2.0X0.8*%",
        "G36*X1000000Y1000000D02*X3000000Y1000000D01*X3000000Y3000000D01*X1000000Y3000000D01*X1000000Y1000000D01*G37*",
        "D10*G75*G03*X2000000Y1000000D02*X1000000Y2000000I-1000000J0D01*G01*",
    };

    // Split into lines so headers (%FS, %MO) stay intact while blocks mutate.
    std::vector<std::string> lines;
    std::size_t pos = 0;
    while (pos < input.size()) {
        std::size_t nl = input.find('\n', pos);
        if (nl == std::string::npos) nl = input.size();
        lines.push_back(input.substr(pos, nl - pos));
        pos = nl + 1;
    }
    if (lines.empty()) lines.push_back("%FSLAX46Y46*%");

    const unsigned op = rng() % 6;
    if (op == 0) {
        const std::size_t at = rng() % (lines.size() + 1);
        lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(at), kSnippets[rng() % kSnippets.size()]);
    } else if (op == 1 && lines.size() > 2) {
        const std::size_t at = 1 + (rng() % (lines.size() - 1));
        lines.erase(lines.begin() + static_cast<std::ptrdiff_t>(at));
    } else if (op == 2 && !lines.empty()) {
        const std::size_t at = rng() % lines.size();
        lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(at), lines[at]);
    } else if (op == 3 && lines.size() >= 2) {
        const std::size_t a = rng() % lines.size();
        const std::size_t b = rng() % lines.size();
        std::swap(lines[a], lines[b]);
    } else if (op == 4 && !lines.empty()) {
        // Mutate a numeric digit inside one line.
        std::string& ln = lines[rng() % lines.size()];
        for (std::size_t k = 0; k < ln.size(); ++k) {
            if (std::isdigit(static_cast<unsigned char>(ln[k])) && (rng() % 3) == 0) {
                ln[k] = static_cast<char>('0' + (rng() % 10));
                break;
            }
        }
    } else if (!lines.empty()) {
        // Byte-mutate a single line.
        std::string& ln = lines[rng() % lines.size()];
        std::vector<uint8_t> buf(ln.begin(), ln.end());
        const std::size_t cap = std::min<std::size_t>(512u, buf.size() + 64u);
        buf.resize(cap);
        const std::size_t n = LLVMFuzzerMutate(buf.data(), ln.size(), cap);
        ln.assign(reinterpret_cast<const char*>(buf.data()), n);
    }

    std::string out;
    out.reserve(std::min<std::size_t>(max_len, input.size() + 128));
    for (const auto& ln : lines) {
        if (out.size() + ln.size() + 1 > max_len) break;
        out += ln;
        out.push_back('\n');
    }
    return out;
}

std::string mutate_excellon_text(const std::string& input, std::mt19937& rng, std::size_t max_len) {
    static constexpr std::array<const char*, 12> kDrillSnips = {
        "METRIC,TZ",
        "METRIC,LZ",
        "INCH,TZ",
        ";FILE_FORMAT=3:3",
        ";TYPE=PLATED",
        ";TYPE=NON_PLATED",
        ";DRILL_SPAN=1-4",
        ";#@! TF.FileFunction,Plated,1,2,PTH",
        "T02C0.5",
        "X5.0Y5.0",
        "X2.0Y2.0G85X4.0Y2.0",
        "G00X1.0Y1.0\nM15\nG01X3.0Y1.0\nM16",
    };
    std::vector<std::string> lines;
    std::size_t pos = 0;
    while (pos < input.size()) {
        std::size_t nl = input.find('\n', pos);
        if (nl == std::string::npos) nl = input.size();
        lines.push_back(input.substr(pos, nl - pos));
        pos = nl + 1;
    }
    if (lines.empty()) lines.push_back("M48");
    const unsigned op = rng() % 4;
    if (op == 0) {
        const std::size_t at = rng() % (lines.size() + 1);
        lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(at), kDrillSnips[rng() % kDrillSnips.size()]);
    } else if (op == 1 && lines.size() > 2) {
        lines.erase(lines.begin() + static_cast<std::ptrdiff_t>(rng() % lines.size()));
    } else if (op == 2 && !lines.empty()) {
        std::string& ln = lines[rng() % lines.size()];
        for (char& ch : ln) {
            if (std::isdigit(static_cast<unsigned char>(ch)) && (rng() % 3) == 0) {
                ch = static_cast<char>('0' + (rng() % 10));
                break;
            }
        }
    } else {
        std::vector<uint8_t> buf(input.begin(), input.end());
        const std::size_t cap = std::min<std::size_t>(max_len, buf.size() + 64u);
        buf.resize(cap);
        const std::size_t n = LLVMFuzzerMutate(buf.data(), input.size(), cap);
        return std::string(reinterpret_cast<const char*>(buf.data()), n);
    }
    std::string out;
    for (const auto& ln : lines) {
        if (out.size() + ln.size() + 1 > max_len) break;
        out += ln;
        out.push_back('\n');
    }
    return out;
}

void verify_gerber_result(const GerberReadResult& res) {
    if (!res.board.input) std::abort();
    for (InputOperation op : {InputOperation::Inspect, InputOperation::Connectivity,
                              InputOperation::Thermal, InputOperation::Route}) {
        const auto el = res.check(op);
        for (const auto& reason : el.reasons) {
            const char* code = refusal_code(reason.fact);
            if (!code || !has_refusal_code(code)) std::abort();
        }
    }
    try {
        (void)res.reference_pads();
        (void)build_gerber_physical_connectivity(res);
        (void)gerber_inspect_json(res);
    } catch (const std::exception& e) {
        if (!has_refusal_code(e.what())) std::abort();
    }
}

}  // namespace

extern "C" size_t LLVMFuzzerCustomMutator(uint8_t* data, size_t size, size_t max_size,
                                          unsigned int seed) {
    if (max_size == 0) return 0;
    std::mt19937 rng(seed);
    if (size == 0 || (rng() % 100) < 15) {
        return LLVMFuzzerMutate(data, size, max_size);
    }

    const std::string_view sv(reinterpret_cast<const char*>(data), size);
    std::vector<BundleFile> files;
    if (unpack_bundle(sv, files)) {
        const std::size_t idx = rng() % files.size();
        auto& f = files[idx];
        const std::size_t budget_len = max_size / std::max<std::size_t>(1, files.size()) + 1024;
        if (f.name.ends_with(".drl")) {
            f.content = mutate_excellon_text(f.content, rng, budget_len);
        } else if (f.name.ends_with(".gbrjob") || f.name.ends_with(".json")) {
            std::vector<uint8_t> buf(f.content.begin(), f.content.end());
            const std::size_t cap = std::min<std::size_t>(budget_len, buf.size() + 128u);
            buf.resize(cap);
            const std::size_t n = LLVMFuzzerMutate(buf.data(), f.content.size(), cap);
            f.content.assign(reinterpret_cast<const char*>(buf.data()), n);
        } else {
            f.content = mutate_gerber_text(f.content, rng, budget_len);
        }
        if ((rng() % 12) == 0 && files.size() > 2) {
            files.erase(files.begin() + static_cast<std::ptrdiff_t>(1 + (rng() % (files.size() - 1))));
        }
        const std::string packed = pack_bundle(files);
        if (!packed.empty() && packed.size() <= max_size) {
            std::memcpy(data, packed.data(), packed.size());
            return packed.size();
        }
        return LLVMFuzzerMutate(data, size, max_size);
    }

    const std::string_view trimmed = ltrim(sv);
    if (!trimmed.empty() && trimmed.front() == '{') {
        return LLVMFuzzerMutate(data, size, max_size);
    }

    std::string mutated = looks_like_excellon(sv)
                              ? mutate_excellon_text(std::string(sv), rng, max_size)
                              : mutate_gerber_text(std::string(sv), rng, max_size);
    if (mutated.empty() || mutated.size() > max_size) {
        return LLVMFuzzerMutate(data, size, max_size);
    }
    std::memcpy(data, mutated.data(), mutated.size());
    return mutated.size();
}

extern "C" size_t LLVMFuzzerCustomCrossOver(const uint8_t* data1, size_t size1,
                                            const uint8_t* data2, size_t size2, uint8_t* out,
                                            size_t max_out_size, unsigned int seed) {
    if (max_out_size == 0 || size1 == 0) return 0;
    std::mt19937 rng(seed);
    std::vector<BundleFile> f1, f2;
    const std::string_view sv1(reinterpret_cast<const char*>(data1), size1);
    const std::string_view sv2(reinterpret_cast<const char*>(data2), size2);
    if (unpack_bundle(sv1, f1) && unpack_bundle(sv2, f2)) {
        const auto& donor = f2[rng() % f2.size()];
        bool replaced = false;
        for (auto& dst : f1) {
            if (dst.name == donor.name) {
                dst.content = donor.content;
                replaced = true;
                break;
            }
        }
        if (!replaced && f1.size() < 12) f1.push_back(donor);
        const std::string packed = pack_bundle(f1);
        if (!packed.empty() && packed.size() <= max_out_size) {
            std::memcpy(out, packed.data(), packed.size());
            return packed.size();
        }
    }
    const std::size_t n = std::min(size1, max_out_size);
    std::memcpy(out, data1, n);
    return LLVMFuzzerMutate(out, n, max_out_size);
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size > kMaxFuzzInputBytes) return 0;
    const std::string_view sv(reinterpret_cast<const char*>(data), size);

    InputBudget budget;
    budget.bytes = 16u << 20;
    budget.members = 4096;
    budget.primitives = 10000;

    std::vector<BundleFile> bundle;
    if (unpack_bundle(sv, bundle)) {
        GerberPackage pkg;
        pkg.budget = budget;
        std::string sup_text;
        std::string sup_name;
        for (const auto& f : bundle) {
            if (pkg.job_text.empty() &&
                (f.name.ends_with(".gbrjob") || f.name == "manifest.json")) {
                pkg.job_path = f.name;
                pkg.job_text = f.content;
            } else if (sup_text.empty() && f.name.find("supplement") != std::string::npos) {
                sup_name = f.name;
                sup_text = f.content;
            } else {
                pkg.files[f.name] = f.content;
            }
        }
        if (pkg.job_text.empty()) {
            pkg.job_path = bundle.front().name;
            pkg.job_text = bundle.front().content;
        }
        try {
            if (!sup_text.empty()) {
                pkg.supplement = parse_gerber_supplement(sup_text, sup_name);
            }
            GerberReadResult res = read_gerber_package(pkg);
            verify_gerber_result(res);
        } catch (const std::exception& e) {
            if (!has_refusal_code(e.what())) {
                std::cerr << "Gerber package reader threw without refusal code: " << e.what() << '\n';
                std::abort();
            }
        }
        return 0;
    }

    const std::string_view trimmed = ltrim(sv);
    if (!trimmed.empty() && trimmed.front() == '{') {
        try {
            (void)parse_gerber_job(sv, "fuzz.gbrjob");
            GerberPackage pkg;
            pkg.job_path = "fuzz.gbrjob";
            pkg.job_text = std::string(sv);
            pkg.budget = budget;
            GerberReadResult res = read_gerber_package(pkg);
            verify_gerber_result(res);
        } catch (const std::exception& e) {
            if (!has_refusal_code(e.what())) {
                std::cerr << "Gerber job parser threw without refusal code: " << e.what() << '\n';
                std::abort();
            }
        }
        try {
            (void)parse_gerber_supplement(sv, "fuzz.supplement.json");
        } catch (const std::exception& e) {
            if (!has_refusal_code(e.what())) {
                std::cerr << "Gerber supplement parser threw without refusal code: " << e.what() << '\n';
                std::abort();
            }
        }
        return 0;
    }

    if (looks_like_excellon(sv)) {
        try {
            InputBudget db = budget;
            (void)parse_excellon_drill(sv, "fuzz.drl", db, 4);
        } catch (const std::exception& e) {
            if (!has_refusal_code(e.what())) {
                std::cerr << "Excellon drill parser threw without refusal code: " << e.what() << '\n';
                std::abort();
            }
        }
    }

    try {
        InputBudget lb = budget;
        GerberLayerData ld = parse_gerber_layer(sv, "fuzz.gtl", lb);
        if (!ld.ops.empty() && ld.ops.size() <= 128 && ld.has_format && !ld.unit.empty()) {
            GerberPackage pkg;
            pkg.budget = budget;
            pkg.job_path = "manifest.json";
            pkg.job_text =
                R"({"manifest_version":1,"unit":"mm","drills_not_required":true,"copper_layers":["F.Cu"],"files":[{"path":"fuzz.gtl","role":"copper","layer":"F.Cu","copper_index":0},{"path":"profile.gm1","role":"profile"}]})";
            pkg.files["fuzz.gtl"] = std::string(sv);
            pkg.files["profile.gm1"] =
                "%FSLAX46Y46*%\n%MOMM*%\n%ADD10C,0.1*%\nD10*\n"
                "X0Y0D02*\nX50000000Y0D01*\nX50000000Y50000000D01*\nX0Y50000000D01*\nX0Y0D01*\nM02*\n";
            GerberReadResult res = read_gerber_package(pkg);
            verify_gerber_result(res);
        }
    } catch (const std::exception& e) {
        if (!has_refusal_code(e.what())) {
            std::cerr << "Gerber layer parser threw without refusal code: " << e.what() << '\n';
            std::abort();
        }
    }
    return 0;
}
