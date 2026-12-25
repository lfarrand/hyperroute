// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Structure-aware libFuzzer harness for the Altium .PcbDoc and .PrjPcb reader (plan item 314).
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <map>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "kr/altium_reader.hpp"
#include "kr/board_input.hpp"

extern "C" size_t LLVMFuzzerMutate(uint8_t* data, size_t size, size_t max_size);

namespace {
using namespace kr;

constexpr std::size_t kMaxFuzzInputBytes = 262144;
constexpr std::array<std::uint8_t, 8> kCfbMagic = {0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1};

bool is_cfb_magic(const uint8_t* data, size_t size) {
    if (size < 8) return false;
    for (std::size_t i = 0; i < 8; ++i) {
        if (data[i] != kCfbMagic[i]) return false;
    }
    return true;
}

bool has_refusal_code(std::string_view msg) {
    return msg.starts_with("input.") || msg.starts_with("preflight.");
}

void put_u8(std::string& buf, std::uint8_t v) { buf.push_back(static_cast<char>(v)); }
void put_u16(std::string& buf, std::uint16_t v) {
    buf.push_back(static_cast<char>(v & 0xFFu));
    buf.push_back(static_cast<char>((v >> 8u) & 0xFFu));
}
void put_i16(std::string& buf, std::int16_t v) { put_u16(buf, static_cast<std::uint16_t>(v)); }
void put_u32(std::string& buf, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) buf.push_back(static_cast<char>((v >> (8 * i)) & 0xFFu));
}
void put_i32(std::string& buf, std::int32_t v) { put_u32(buf, static_cast<std::uint32_t>(v)); }
void put_u64(std::string& buf, std::uint64_t v) {
    for (int i = 0; i < 8; ++i) buf.push_back(static_cast<char>((v >> (8 * i)) & 0xFFu));
}
void put_f64(std::string& buf, double v) {
    std::uint64_t bits = 0;
    std::memcpy(&bits, &v, sizeof(double));
    put_u64(buf, bits);
}
void set_u32(std::string& buf, std::size_t off, std::uint32_t v) {
    for (std::size_t i = 0; i < 4; ++i) buf[off + i] = static_cast<char>((v >> (8u * i)) & 0xFFu);
}

std::string pipe_record(const std::string& body) {
    std::string out;
    put_u32(out, static_cast<std::uint32_t>(body.size() + 1u));
    out += body;
    out.push_back('\0');
    return out;
}

std::string u32_header(std::uint32_t count) {
    std::string out;
    put_u32(out, count);
    return out;
}

// Pack a map of "Storage/Stream" or "Stream" entries into a valid MS-CFB v3 or v4 binary.
std::string pack_cfb(const std::map<std::string, std::string>& streams, bool use_minifat,
                     std::uint16_t major_version) {
    const std::size_t sec_sz = (major_version == 4u) ? 4096u : 512u;
    const std::uint16_t sec_shift = (major_version == 4u) ? 12u : 9u;
    const std::size_t mini_sz = 64u;
    const std::uint32_t mini_cutoff = use_minifat ? 4096u : 0u;

    struct Node {
        std::string name;
        std::uint8_t obj_type = 0;
        std::uint32_t left = 0xFFFFFFFFu;
        std::uint32_t right = 0xFFFFFFFFu;
        std::uint32_t child = 0xFFFFFFFFu;
        std::uint32_t start_sector = 0xFFFFFFFEu;
        std::uint64_t size = 0;
        std::string data;
        std::vector<std::uint32_t> children;
    };
    std::vector<Node> nodes;
    nodes.push_back({"Root Entry", 5u, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFEu, 0, {}, {}});

    std::map<std::string, std::uint32_t> storage_ids;
    auto ensure_storage = [&](const std::string& name) -> std::uint32_t {
        if (auto it = storage_ids.find(name); it != storage_ids.end()) return it->second;
        const std::uint32_t id = static_cast<std::uint32_t>(nodes.size());
        nodes.push_back({name, 1u, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFEu, 0, {}, {}});
        nodes[0].children.push_back(id);
        storage_ids[name] = id;
        return id;
    };

    for (const auto& [path, content] : streams) {
        if (path.empty()) continue;
        const std::size_t slash = path.find('/');
        std::uint32_t parent = 0;
        std::string leaf = path;
        if (slash != std::string::npos) {
            const std::string st = path.substr(0, slash);
            leaf = path.substr(slash + 1);
            if (st.empty() || leaf.empty()) continue;
            parent = ensure_storage(st.substr(0, 31));
        }
        leaf = leaf.substr(0, 31);
        const std::uint32_t id = static_cast<std::uint32_t>(nodes.size());
        nodes.push_back(
            {leaf, 2u, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFEu, content.size(), content, {}});
        nodes[parent].children.push_back(id);
    }

    for (auto& n : nodes) {
        if (n.children.empty()) continue;
        n.child = n.children[0];
        for (std::size_t i = 0; i + 1 < n.children.size(); ++i) {
            nodes[n.children[i]].right = n.children[i + 1];
        }
    }

    std::vector<std::string> sectors;
    std::vector<std::uint32_t> fat;
    auto alloc_sector = [&](std::string content) -> std::uint32_t {
        content.resize(sec_sz, '\0');
        const std::uint32_t idx = static_cast<std::uint32_t>(sectors.size());
        sectors.push_back(std::move(content));
        fat.push_back(0xFFFFFFFEu);
        return idx;
    };
    auto write_chain = [&](const std::string& bytes) -> std::uint32_t {
        if (bytes.empty()) return 0xFFFFFFFEu;
        std::uint32_t first = 0xFFFFFFFEu;
        std::uint32_t prev = 0xFFFFFFFEu;
        for (std::size_t off = 0; off < bytes.size(); off += sec_sz) {
            const std::uint32_t sec = alloc_sector(bytes.substr(off, std::min(sec_sz, bytes.size() - off)));
            if (first == 0xFFFFFFFEu) first = sec;
            if (prev != 0xFFFFFFFEu) fat[prev] = sec;
            prev = sec;
        }
        return first;
    };

    std::string mini_stream;
    std::vector<std::uint32_t> minifat;
    auto write_mini_chain = [&](const std::string& bytes) -> std::uint32_t {
        if (bytes.empty()) return 0xFFFFFFFEu;
        std::uint32_t first = 0xFFFFFFFEu;
        std::uint32_t prev = 0xFFFFFFFEu;
        for (std::size_t off = 0; off < bytes.size(); off += mini_sz) {
            const std::uint32_t msec = static_cast<std::uint32_t>(minifat.size());
            std::string chunk = bytes.substr(off, std::min(mini_sz, bytes.size() - off));
            chunk.resize(mini_sz, '\0');
            mini_stream += chunk;
            minifat.push_back(0xFFFFFFFEu);
            if (first == 0xFFFFFFFEu) first = msec;
            if (prev != 0xFFFFFFFEu) minifat[prev] = msec;
            prev = msec;
        }
        return first;
    };

    for (std::size_t i = 1; i < nodes.size(); ++i) {
        if (nodes[i].obj_type != 2u || nodes[i].size == 0) continue;
        if (use_minifat && nodes[i].size < mini_cutoff) {
            nodes[i].start_sector = write_mini_chain(nodes[i].data);
        } else {
            nodes[i].start_sector = write_chain(nodes[i].data);
        }
    }

    std::uint32_t first_minifat_sector = 0xFFFFFFFEu;
    std::uint32_t num_minifat_sectors = 0;
    if (!minifat.empty()) {
        nodes[0].start_sector = write_chain(mini_stream);
        nodes[0].size = mini_stream.size();
        std::string mf_bytes;
        const std::size_t per_sec = sec_sz / 4u;
        const std::size_t padded = ((minifat.size() + per_sec - 1u) / per_sec) * per_sec;
        mf_bytes.reserve(padded * 4u);
        for (std::size_t i = 0; i < padded; ++i) {
            put_u32(mf_bytes, i < minifat.size() ? minifat[i] : 0xFFFFFFFFu);
        }
        first_minifat_sector = write_chain(mf_bytes);
        num_minifat_sectors = static_cast<std::uint32_t>(padded / per_sec);
    }

    std::string dir_bytes;
    const std::size_t dirs_per_sec = sec_sz / 128u;
    const std::size_t total_dirs = ((nodes.size() + dirs_per_sec - 1u) / dirs_per_sec) * dirs_per_sec;
    dir_bytes.reserve(total_dirs * 128u);
    for (std::size_t i = 0; i < total_dirs; ++i) {
        std::string entry(128u, '\0');
        if (i < nodes.size()) {
            const auto& n = nodes[i];
            const std::size_t chars = std::min<std::size_t>(n.name.size(), 31u);
            for (std::size_t c = 0; c < chars; ++c) {
                entry[c * 2u] = n.name[c];
                entry[c * 2u + 1u] = '\0';
            }
            const std::uint16_t name_bytes = static_cast<std::uint16_t>((chars + 1u) * 2u);
            entry[64] = static_cast<char>(name_bytes & 0xFFu);
            entry[65] = static_cast<char>((name_bytes >> 8u) & 0xFFu);
            entry[66] = static_cast<char>(n.obj_type);
            entry[67] = 1;  // black
            set_u32(entry, 68, n.left);
            set_u32(entry, 72, n.right);
            set_u32(entry, 76, n.child);
            set_u32(entry, 116, n.start_sector);
            set_u32(entry, 120, static_cast<std::uint32_t>(n.size & 0xFFFFFFFFu));
            set_u32(entry, 124, static_cast<std::uint32_t>((n.size >> 32u) & 0xFFFFFFFFu));
        }
        dir_bytes += entry;
    }
    const std::uint32_t first_dir_sector = write_chain(dir_bytes);
    const std::uint32_t num_dir_sectors = (major_version == 4u)
                                              ? static_cast<std::uint32_t>(dir_bytes.size() / sec_sz)
                                              : 0u;

    const std::size_t fat_per_sec = sec_sz / 4u;
    std::size_t num_fat_sectors = std::max<std::size_t>(1u, (fat.size() + fat_per_sec - 1u) / fat_per_sec);
    while ((fat.size() + num_fat_sectors + fat_per_sec - 1u) / fat_per_sec > num_fat_sectors) {
        ++num_fat_sectors;
    }
    if (num_fat_sectors > 109u) return {};

    std::vector<std::uint32_t> fat_sector_ids;
    fat_sector_ids.reserve(num_fat_sectors);
    for (std::size_t i = 0; i < num_fat_sectors; ++i) {
        const std::uint32_t fsec = alloc_sector({});
        fat[fsec] = 0xFFFFFFFDu;
        fat_sector_ids.push_back(fsec);
    }
    for (std::size_t i = 0; i < num_fat_sectors; ++i) {
        std::string fbuf;
        fbuf.reserve(sec_sz);
        for (std::size_t k = 0; k < fat_per_sec; ++k) {
            const std::size_t idx = i * fat_per_sec + k;
            put_u32(fbuf, idx < fat.size() ? fat[idx] : 0xFFFFFFFFu);
        }
        sectors[fat_sector_ids[i]] = std::move(fbuf);
    }

    std::string hdr(sec_sz, '\0');
    for (std::size_t i = 0; i < 8; ++i) hdr[i] = static_cast<char>(kCfbMagic[i]);
    hdr[24] = 0x3E;
    hdr[26] = static_cast<char>(major_version & 0xFFu);
    hdr[28] = static_cast<char>(0xFEu);
    hdr[29] = static_cast<char>(0xFFu);
    hdr[30] = static_cast<char>(sec_shift & 0xFFu);
    hdr[32] = 6;
    set_u32(hdr, 40, num_dir_sectors);
    set_u32(hdr, 44, static_cast<std::uint32_t>(num_fat_sectors));
    set_u32(hdr, 48, first_dir_sector);
    set_u32(hdr, 56, mini_cutoff);
    set_u32(hdr, 60, first_minifat_sector);
    set_u32(hdr, 64, num_minifat_sectors);
    set_u32(hdr, 68, 0xFFFFFFFEu);
    set_u32(hdr, 72, 0u);
    for (std::size_t i = 0; i < 109u; ++i) {
        set_u32(hdr, 76u + i * 4u, i < fat_sector_ids.size() ? fat_sector_ids[i] : 0xFFFFFFFFu);
    }

    std::string out;
    out.reserve(sec_sz * (1u + sectors.size()));
    out += hdr;
    for (const auto& s : sectors) out += s;
    return out;
}

std::string random_pipe_kv(std::mt19937& rng) {
    static constexpr std::array<const char*, 34> kKeys = {
        "NAME", "LAYER", "X", "Y", "ROTATION", "LOCKED", "FITTED", "DNP", "NET", "NETINDEX",
        "COMPONENT", "XSIZE", "YSIZE", "HOLESIZE", "SHAPE", "PLATED", "KIND", "M0", "M1",
        "ORIGINX", "ORIGINY", "VX0", "VY0", "VX1", "VY1", "VX2", "VY2", "POURED", "POURORDER",
        "RULEKIND", "PRIORITY", "ENABLED", "SCOPE1EXPRESSION", "GAP",
    };
    static constexpr std::array<const char*, 24> kVals = {
        "0mil", "10mil", "-5mm", "100um", "1in", "1e300mil", "nanmm", "0", "1", "-1",
        "TRUE", "FALSE", "TopLayer", "BottomLayer", "MidLayer1", "InternalPlane1", "MultiLayer",
        "KeepOutLayer", "Clearance", "Width", "RoutingViaStyle", "All", "InNet('SIG1')", "InNetClass('PWR')",
    };
    return std::string(kKeys[rng() % kKeys.size()]) + "=" + kVals[rng() % kVals.size()];
}

std::string make_synthetic_binary_record(const std::string& section, std::mt19937& rng) {
    std::string out;
    auto put_common = [&](std::string& b, std::uint8_t layer, std::uint16_t flags, std::int16_t net,
                          std::int16_t comp, std::int16_t poly) {
        put_u8(b, layer);
        put_u16(b, flags);
        put_i16(b, net);
        put_i16(b, 0);
        put_i16(b, comp);
        put_i16(b, poly);
        put_i16(b, 0);
    };
    static constexpr std::array<std::uint8_t, 6> kLayers = {1, 2, 32, 39, 55, 74};
    const std::uint8_t layer = kLayers[rng() % kLayers.size()];
    const std::uint16_t flags = static_cast<std::uint16_t>(rng() & 0xFFFFu);
    const std::int16_t net_idx = static_cast<std::int16_t>(static_cast<int>(rng() % 6) - 1);

    if (section == "Tracks6") {
        std::string body;
        put_common(body, layer, flags, net_idx, -1, -1);
        for (int i = 0; i < 4; ++i) put_i32(body, static_cast<std::int32_t>((rng() % 4000000) - 1000000));
        put_i32(body, static_cast<std::int32_t>(10000 + (rng() % 500000)));
        put_u8(out, 4u);
        put_u32(out, static_cast<std::uint32_t>(body.size()));
        out += body;
    } else if (section == "Arcs6") {
        std::string body;
        put_common(body, layer, flags, net_idx, -1, -1);
        put_i32(body, static_cast<std::int32_t>((rng() % 4000000) - 1000000));
        put_i32(body, static_cast<std::int32_t>((rng() % 4000000) - 1000000));
        put_i32(body, static_cast<std::int32_t>(5000 + (rng() % 500000)));
        const double a0 = (rng() % 4 == 0) ? 1e200 : static_cast<double>(rng() % 720) - 360.0;
        const double a1 = (rng() % 4 == 0) ? -1e200 : static_cast<double>(rng() % 720) - 360.0;
        put_f64(body, a0);
        put_f64(body, a1);
        put_i32(body, static_cast<std::int32_t>(10000 + (rng() % 200000)));
        put_u8(out, 1u);
        put_u32(out, static_cast<std::uint32_t>(body.size()));
        out += body;
    } else if (section == "Vias6") {
        std::string body;
        put_common(body, 74u, flags, net_idx, -1, -1);
        put_i32(body, static_cast<std::int32_t>((rng() % 4000000) - 1000000));
        put_i32(body, static_cast<std::int32_t>((rng() % 4000000) - 1000000));
        put_i32(body, static_cast<std::int32_t>(200000 + (rng() % 300000)));
        put_i32(body, static_cast<std::int32_t>(100000 + (rng() % 150000)));
        put_u8(body, kLayers[rng() % 4]);
        put_u8(body, kLayers[rng() % 4]);
        put_u8(out, 3u);
        put_u32(out, static_cast<std::uint32_t>(body.size()));
        out += body;
    } else if (section == "Regions6") {
        std::string body;
        put_common(body, layer, flags, net_idx, -1, static_cast<std::int16_t>(static_cast<int>(rng() % 4) - 1));
        put_u32(body, static_cast<std::uint32_t>(rng() % 4));
        const std::string params = "|ISKEEPOUT=FALSE|SPLITPLANE=FALSE|";
        put_u32(body, static_cast<std::uint32_t>(params.size()));
        body += params;
        put_u32(body, 4u);
        const double pts[4][2] = {{0.0, 0.0}, {1000000.0, 0.0}, {1000000.0, 1000000.0}, {0.0, 1000000.0}};
        for (const auto& pt : pts) {
            put_f64(body, pt[0]);
            put_f64(body, pt[1]);
        }
        put_u32(body, 0u);
        put_u8(out, 11u);
        put_u32(out, static_cast<std::uint32_t>(body.size()));
        out += body;
    } else {
        // Pads6 binary record
        put_u8(out, 2u);
        std::string sub0;
        put_u8(sub0, 1u);
        sub0.push_back('1');
        auto put_sub = [&](const std::string& s) {
            put_u32(out, static_cast<std::uint32_t>(s.size()));
            out += s;
        };
        put_sub(sub0);
        put_sub("");
        put_sub("");
        put_sub("");
        std::string body;
        put_common(body, layer, flags, net_idx, 0, -1);
        for (int i = 0; i < 9; ++i) put_i32(body, static_cast<std::int32_t>(100000 + (rng() % 300000)));
        put_u8(body, static_cast<std::uint8_t>(1 + (rng() % 4)));
        put_u8(body, static_cast<std::uint8_t>(1 + (rng() % 4)));
        put_u8(body, static_cast<std::uint8_t>(1 + (rng() % 4)));
        put_f64(body, static_cast<double>(rng() % 360));
        put_u8(body, static_cast<std::uint8_t>(rng() % 2));
        put_u8(body, static_cast<std::uint8_t>(rng() % 3));
        put_i32(body, static_cast<std::int32_t>(rng() % 3));
        put_i32(body, 200000);
        put_f64(body, 0.0);
        put_i32(body, 0);
        put_i32(body, 0);
        put_i32(body, 25);
        put_sub(body);
        if ((rng() % 2) == 0) {
            put_sub("|L0_LAYER=TopLayer|L0_XSIZE=30mil|L0_YSIZE=30mil|L0_SHAPE=RECTANGULAR|");
        } else {
            put_sub("");
        }
    }
    return out;
}

void mutate_stream_bytes(std::string& s, std::mt19937& rng, std::size_t max_len) {
    if (s.empty()) {
        s = pipe_record("|" + random_pipe_kv(rng) + "|");
        return;
    }
    std::vector<uint8_t> buf(s.begin(), s.end());
    const std::size_t cap = std::min<std::size_t>(max_len, std::max<std::size_t>(buf.size() + 128, 256));
    buf.resize(cap);
    const std::size_t new_sz = LLVMFuzzerMutate(buf.data(), s.size(), cap);
    s.assign(reinterpret_cast<const char*>(buf.data()), new_sz);
}

void mutate_altium_streams(std::map<std::string, std::string>& streams, std::mt19937& rng) {
    static constexpr std::array<const char*, 12> kPipeSections = {
        "Board6", "Nets6", "Classes6", "Components6", "Polygons6", "Rules6",
        "ShapeBasedRegions6", "UniqueIDPrimitiveInformation", "FileVersionInfo",
        "Pads6", "Board6", "Rules6",
    };
    static constexpr std::array<const char*, 5> kBinSections = {
        "Pads6", "Tracks6", "Arcs6", "Vias6", "Regions6",
    };

    const unsigned op = rng() % 7;
    if (op == 0 && !streams.empty()) {
        // Mutate an existing stream in place.
        auto it = streams.begin();
        std::advance(it, rng() % streams.size());
        mutate_stream_bytes(it->second, rng, 16384);
    } else if (op == 1) {
        // Insert or mutate a pipe-delimited record inside a pipe section.
        const std::string sec = kPipeSections[rng() % kPipeSections.size()];
        const std::string key = sec + "/Data";
        std::string rec = "|";
        const unsigned nkv = 1 + (rng() % 5);
        for (unsigned k = 0; k < nkv; ++k) rec += random_pipe_kv(rng) + "|";
        std::string& dst = streams[key];
        if ((rng() % 3) == 0 || dst.empty()) {
            dst = pipe_record(rec);
            if ((rng() % 5) != 0) streams[sec + "/Header"] = u32_header(1u);
        } else if (dst.size() < 16384) {
            dst += pipe_record(rec);
            if (auto hit = streams.find(sec + "/Header"); hit != streams.end() && hit->second.size() >= 4 && (rng() % 5) != 0) {
                std::uint32_t cnt = 0;
                for (std::size_t i = 0; i < 4; ++i) {
                    cnt |= static_cast<std::uint32_t>(static_cast<std::uint8_t>(hit->second[i])) << (8u * i);
                }
                streams[sec + "/Header"] = u32_header(cnt + 1u);
            }
        }
    } else if (op == 2) {
        // Append or replace a synthetic binary primitive record.
        const std::string sec = kBinSections[rng() % kBinSections.size()];
        const std::string key = sec + "/Data";
        std::string& dst = streams[key];
        const std::string rec = make_synthetic_binary_record(sec, rng);
        if ((rng() % 3) == 0 || dst.empty()) {
            dst = rec;
            if ((rng() % 5) != 0) streams[sec + "/Header"] = u32_header(1u);
        } else if (dst.size() + rec.size() < 16384) {
            dst += rec;
            if (auto hit = streams.find(sec + "/Header"); hit != streams.end() && hit->second.size() >= 4 && (rng() % 5) != 0) {
                std::uint32_t cnt = 0;
                for (std::size_t i = 0; i < 4; ++i) {
                    cnt |= static_cast<std::uint32_t>(static_cast<std::uint8_t>(hit->second[i])) << (8u * i);
                }
                streams[sec + "/Header"] = u32_header(cnt + 1u);
            }
        }
    } else if (op == 3 && !streams.empty()) {
        // Remove a random stream (exercises missing-stream refusals).
        auto it = streams.begin();
        std::advance(it, rng() % streams.size());
        streams.erase(it);
    } else if (op == 4) {
        // Mutate FileHeader between valid/pipe/unsupported headers.
        static constexpr std::array<const char*, 4> kHeaders = {
            "PCB 6.0 Binary File",
            "|HEADER=PCB 6.0 Binary File|",
            "PCB 5.0 Binary File",
            "",
        };
        const std::string h = kHeaders[rng() % kHeaders.size()];
        std::string payload;
        if (!h.empty() && h[0] != '|') put_u8(payload, static_cast<std::uint8_t>(h.size()));
        payload += h;
        std::string s;
        put_u32(s, static_cast<std::uint32_t>(payload.size()));
        s += payload;
        streams["FileHeader"] = std::move(s);
    } else if (op == 5) {
        // Inject a rule record with optional u16 prefix.
        static constexpr std::array<const char*, 5> kRules = {
            "|NAME=ClrAll|RULEKIND=Clearance|PRIORITY=1|ENABLED=TRUE|SCOPE1EXPRESSION=All|SCOPE2EXPRESSION=All|GAP=6mil|",
            "|NAME=WAll|RULEKIND=Width|PRIORITY=1|ENABLED=TRUE|SCOPE1EXPRESSION=All|MINLIMIT=5mil|PREFLIMIT=8mil|MAXLIMIT=20mil|",
            "|NAME=Via1|RULEKIND=RoutingViaStyle|PRIORITY=1|ENABLED=TRUE|SCOPE1EXPRESSION=InNet('SIG1')|WIDTH=24mil|HOLEWIDTH=12mil|",
            "|NAME=Bad|RULEKIND=Clearance|PRIORITY=2|ENABLED=TRUE|SCOPE1EXPRESSION=InNet('A')|SCOPE2EXPRESSION=InNet('B')|GAP=10mil|",
            "|NAME=Unk|RULEKIND=MatchedLengths|PRIORITY=1|ENABLED=TRUE|SCOPE1EXPRESSION=All|",
        };
        std::string rec;
        if ((rng() % 2) == 0) put_u16(rec, 0u);
        rec += pipe_record(kRules[rng() % kRules.size()]);
        streams["Rules6/Data"] = std::move(rec);
        streams["Rules6/Header"] = u32_header(1u);
    } else {
        // Inject ShapeBasedRegions6 custom pad polygon.
        std::string rec = pipe_record(
            "|PADINDEX=0|LAYER=TopLayer|ISBOARDCOORDS=FALSE|VX0=0mil|VY0=0mil|VX1=20mil|VY1=0mil|VX2=10mil|VY2=20mil|");
        streams["ShapeBasedRegions6/Data"] = std::move(rec);
    }
}

void verify_board_input(const BoardInput& bi) {
    if (!bi.board.input) std::abort();
    for (InputOperation op : {InputOperation::Inspect, InputOperation::Connectivity,
                              InputOperation::Thermal, InputOperation::Route}) {
        const auto el = eligibility(*bi.board.input, op);
        for (const auto& reason : el.reasons) {
            const char* code = refusal_code(reason.fact);
            if (!code || !has_refusal_code(code)) std::abort();
        }
    }
    try {
        (void)bi.reference_pads();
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

    if (!is_cfb_magic(data, size)) {
        // Text .PrjPcb mutation: occasionally inject structured INI lines.
        if ((rng() % 3) == 0) {
            static constexpr std::array<const char*, 8> kPrjSnips = {
                "\n[Document2]\nDocumentPath=sub/board.PcbDoc\n",
                "\n[Document3]\nDocumentPath=../escape.PcbDoc\n",
                "\n[ProjectVariant1]\nDescription=VarA\nVariation1=Designator=U1|Kind=1|\n",
                "\n[ProjectVariant2]\nDescription=VarB\nParamVariation1=Designator=R1|ParameterName=Comment|VariantValue=10k|\n",
                "\n[Variation1]\nDesignator=R1\nKind=2\nAlternatePart=ALT_R1\n",
                "\n[Document1]\nDocumentPath=C:\\abs.PcbDoc\n",
                "\n[ProjectVariant1]\nDescription=VarC\nVariation1=Designator=R1|Kind=invalid|\n",
                "\n[Design]\nVersion=1.0\n",
            };
            std::string s(reinterpret_cast<const char*>(data), size);
            s += kPrjSnips[rng() % kPrjSnips.size()];
            if (s.size() <= max_size) {
                std::memcpy(data, s.data(), s.size());
                return s.size();
            }
        }
        return LLVMFuzzerMutate(data, size, max_size);
    }

    try {
        InputBudget budget;
        budget.bytes = 16u << 20;
        budget.members = 2048;
        budget.primitives = 100000;
        AltiumCfbArchive cfb = read_altium_cfb(
            std::string_view(reinterpret_cast<const char*>(data), size), budget);
        auto streams = std::move(cfb.streams);
        const unsigned rounds = 1 + (rng() % 3);
        for (unsigned r = 0; r < rounds; ++r) mutate_altium_streams(streams, rng);
        const bool use_minifat = (rng() % 4) != 0;
        const std::uint16_t major = ((rng() % 5) == 0) ? 4u : 3u;
        std::string packed = pack_cfb(streams, use_minifat, major);
        if (packed.empty() || packed.size() > max_size) {
            return LLVMFuzzerMutate(data, size, max_size);
        }
        // Occasionally corrupt 1-2 bytes of the packed CFB container to exercise FAT/dir validation.
        if ((rng() % 10) == 0 && packed.size() > 64) {
            const std::size_t off = 8 + (rng() % (packed.size() - 8));
            packed[off] = static_cast<char>(rng() & 0xFFu);
        }
        std::memcpy(data, packed.data(), packed.size());
        return packed.size();
    } catch (const std::exception&) {
        return LLVMFuzzerMutate(data, size, max_size);
    }
}

extern "C" size_t LLVMFuzzerCustomCrossOver(const uint8_t* data1, size_t size1,
                                            const uint8_t* data2, size_t size2, uint8_t* out,
                                            size_t max_out_size, unsigned int seed) {
    if (max_out_size == 0 || size1 == 0) return 0;
    std::mt19937 rng(seed);
    if (is_cfb_magic(data1, size1) && is_cfb_magic(data2, size2)) {
        try {
            InputBudget budget;
            budget.bytes = 16u << 20;
            budget.members = 2048;
            budget.primitives = 100000;
            AltiumCfbArchive a = read_altium_cfb(
                std::string_view(reinterpret_cast<const char*>(data1), size1), budget);
            AltiumCfbArchive b = read_altium_cfb(
                std::string_view(reinterpret_cast<const char*>(data2), size2), budget);
            for (const auto& [k, v] : b.streams) {
                if ((rng() % 2) == 0) a.streams[k] = v;
            }
            std::string packed = pack_cfb(a.streams, true, 3u);
            if (!packed.empty() && packed.size() <= max_out_size) {
                std::memcpy(out, packed.data(), packed.size());
                return packed.size();
            }
        } catch (const std::exception&) {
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
    budget.primitives = 100000;

    try {
        BoardInput bi = read_altium_input(sv, "fuzz.PcbDoc", budget);
        verify_board_input(bi);
    } catch (const std::exception& e) {
        if (!has_refusal_code(e.what())) {
            std::cerr << "Altium reader threw without refusal code: " << e.what() << '\n';
            std::abort();
        }
    }

    if (!is_cfb_magic(data, size)) {
        // Also exercise .PrjPcb parsing, path validation, and board selection on non-CFB inputs.
        try {
            AltiumProject proj = parse_altium_project(sv, "fuzz.PrjPcb");
            if (!proj.pcb_documents.empty()) {
                (void)resolve_altium_project_board(proj, "");
            }
            for (const auto& doc : proj.pcb_documents) {
                (void)validate_altium_relative_path(doc);
            }
        } catch (const std::exception& e) {
            if (!has_refusal_code(e.what())) {
                std::cerr << "Altium project parser threw without refusal code: " << e.what() << '\n';
                std::abort();
            }
        }
    }
    return 0;
}
