// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "kr/altium_reader.hpp"
#include "kr/board_input.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"

using namespace kr;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

using F = InputFact;
using Op = InputOperation;
using S = InputState;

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

std::int32_t mil_to_internal(double mil) {
    return static_cast<std::int32_t>(std::llround(mil * 10000.0));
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

std::string file_header_stream(const std::string& version_text = "PCB 6.0 Binary File") {
    std::string payload;
    put_u8(payload, static_cast<std::uint8_t>(version_text.size()));
    payload += version_text;
    std::string out;
    put_u32(out, static_cast<std::uint32_t>(payload.size()));
    out += payload;
    return out;
}

void put_common_header(std::string& buf, std::uint8_t layer, std::uint16_t flags,
                       std::int16_t net_idx, std::int16_t comp_idx = -1, std::int16_t poly_idx = -1) {
    put_u8(buf, layer);
    put_u16(buf, flags);
    put_i16(buf, net_idx);
    put_i16(buf, 0);
    put_i16(buf, comp_idx);
    put_i16(buf, poly_idx);
    put_i16(buf, 0);
}

struct PadSpec {
    std::string name;
    std::uint8_t layer = 1;
    std::uint16_t flags = 0x0004u;  // unlocked by default
    std::int16_t net_idx = -1;
    std::int16_t comp_idx = -1;
    double x_mil = 0.0, y_mil = 0.0;
    double top_x_mil = 30.0, top_y_mil = 30.0;
    double mid_x_mil = 30.0, mid_y_mil = 30.0;
    double bot_x_mil = 30.0, bot_y_mil = 30.0;
    double hole_mil = 0.0;
    std::uint8_t top_shape = 2;  // Rectangular
    std::uint8_t mid_shape = 1;
    std::uint8_t bot_shape = 2;
    double rotation_deg = 0.0;
    bool plated = true;
    std::uint8_t mode = 0;       // 0=Simple, 1=TMB, 2=FullStack
    std::int32_t hole_type = 0;  // 0=Round, 1=Square, 2=Slot
    double slot_len_mil = 0.0;
    double slot_rot_deg = 0.0;
    double off_x_mil = 0.0, off_y_mil = 0.0;
    std::int32_t corner_pct = 0;
    std::string sub5;
};

std::string encode_pad(const PadSpec& p) {
    std::string out;
    put_u8(out, 2u);
    std::string sub0;
    put_u8(sub0, static_cast<std::uint8_t>(p.name.size()));
    sub0 += p.name;
    auto put_sub = [&](const std::string& s) {
        put_u32(out, static_cast<std::uint32_t>(s.size()));
        out += s;
    };
    put_sub(sub0);
    put_sub("");
    put_sub("");
    put_sub("");
    std::string body;
    put_common_header(body, p.layer, p.flags, p.net_idx, p.comp_idx, -1);
    put_i32(body, mil_to_internal(p.x_mil));
    put_i32(body, mil_to_internal(p.y_mil));
    put_i32(body, mil_to_internal(p.top_x_mil));
    put_i32(body, mil_to_internal(p.top_y_mil));
    put_i32(body, mil_to_internal(p.mid_x_mil));
    put_i32(body, mil_to_internal(p.mid_y_mil));
    put_i32(body, mil_to_internal(p.bot_x_mil));
    put_i32(body, mil_to_internal(p.bot_y_mil));
    put_i32(body, mil_to_internal(p.hole_mil));
    put_u8(body, p.top_shape);
    put_u8(body, p.mid_shape);
    put_u8(body, p.bot_shape);
    put_f64(body, p.rotation_deg);
    put_u8(body, p.plated ? 1u : 0u);
    put_u8(body, p.mode);
    put_i32(body, p.hole_type);
    put_i32(body, mil_to_internal(p.slot_len_mil));
    put_f64(body, p.slot_rot_deg);
    put_i32(body, mil_to_internal(p.off_x_mil));
    put_i32(body, mil_to_internal(p.off_y_mil));
    put_i32(body, p.corner_pct);
    put_sub(body);
    put_sub(p.sub5);
    return out;
}

std::string encode_track(std::uint8_t layer, std::uint16_t flags, std::int16_t net_idx,
                         double x1_mil, double y1_mil, double x2_mil, double y2_mil, double width_mil) {
    std::string body;
    put_common_header(body, layer, flags, net_idx);
    put_i32(body, mil_to_internal(x1_mil));
    put_i32(body, mil_to_internal(y1_mil));
    put_i32(body, mil_to_internal(x2_mil));
    put_i32(body, mil_to_internal(y2_mil));
    put_i32(body, mil_to_internal(width_mil));
    std::string out;
    put_u8(out, 4u);
    put_u32(out, static_cast<std::uint32_t>(body.size()));
    out += body;
    return out;
}

std::string encode_arc(std::uint8_t layer, std::uint16_t flags, std::int16_t net_idx,
                       double cx_mil, double cy_mil, double r_mil,
                       double a0_deg, double a1_deg, double width_mil) {
    std::string body;
    put_common_header(body, layer, flags, net_idx);
    put_i32(body, mil_to_internal(cx_mil));
    put_i32(body, mil_to_internal(cy_mil));
    put_i32(body, mil_to_internal(r_mil));
    put_f64(body, a0_deg);
    put_f64(body, a1_deg);
    put_i32(body, mil_to_internal(width_mil));
    std::string out;
    put_u8(out, 1u);
    put_u32(out, static_cast<std::uint32_t>(body.size()));
    out += body;
    return out;
}

std::string encode_via(std::uint16_t flags, std::int16_t net_idx, double x_mil, double y_mil,
                       double diam_mil, double hole_mil, std::uint8_t from_layer, std::uint8_t to_layer) {
    std::string body;
    put_common_header(body, 74u, flags, net_idx);
    put_i32(body, mil_to_internal(x_mil));
    put_i32(body, mil_to_internal(y_mil));
    put_i32(body, mil_to_internal(diam_mil));
    put_i32(body, mil_to_internal(hole_mil));
    put_u8(body, from_layer);
    put_u8(body, to_layer);
    std::string out;
    put_u8(out, 3u);
    put_u32(out, static_cast<std::uint32_t>(body.size()));
    out += body;
    return out;
}

std::string encode_region(std::uint8_t layer, std::uint16_t flags, std::int16_t net_idx,
                          std::int16_t poly_idx, std::uint32_t kind, const std::string& params,
                          const std::vector<std::pair<double, double>>& outline_mil,
                          const std::vector<std::vector<std::pair<double, double>>>& holes_mil = {}) {
    std::string body;
    put_common_header(body, layer, flags, net_idx, -1, poly_idx);
    put_u32(body, kind);
    put_u32(body, static_cast<std::uint32_t>(params.size()));
    body += params;
    put_u32(body, static_cast<std::uint32_t>(outline_mil.size()));
    for (const auto& [x, y] : outline_mil) {
        put_f64(body, x * 10000.0);
        put_f64(body, y * 10000.0);
    }
    put_u32(body, static_cast<std::uint32_t>(holes_mil.size()));
    for (const auto& hole : holes_mil) {
        put_u32(body, static_cast<std::uint32_t>(hole.size()));
        for (const auto& [x, y] : hole) {
            put_f64(body, x * 10000.0);
            put_f64(body, y * 10000.0);
        }
    }
    std::string out;
    put_u8(out, 11u);
    put_u32(out, static_cast<std::uint32_t>(body.size()));
    out += body;
    return out;
}

// Clean-room MS-CFB v3/v4 binary builder for tests.
// Supports nested storages ("Board6/Data"), regular FAT streams, and MiniFAT streams.
std::string build_cfb(const std::map<std::string, std::string>& streams,
                      bool use_minifat = true,
                      std::uint16_t major_version = 3u) {
    const std::size_t sec_sz = (major_version == 4u) ? 4096u : 512u;
    const std::uint16_t sec_shift = (major_version == 4u) ? 12u : 9u;
    const std::size_t mini_sz = 64u;
    const std::uint32_t mini_cutoff = use_minifat ? 4096u : 0u;

    struct Node {
        std::string name;
        std::uint8_t obj_type = 0;  // 5=root, 1=storage, 2=stream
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
        const std::size_t slash = path.find('/');
        std::uint32_t parent = 0;
        std::string leaf = path;
        if (slash != std::string::npos) {
            parent = ensure_storage(path.substr(0, slash));
            leaf = path.substr(slash + 1);
        }
        const std::uint32_t id = static_cast<std::uint32_t>(nodes.size());
        nodes.push_back({leaf, 2u, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFEu, content.size(), content, {}});
        nodes[parent].children.push_back(id);
    }

    // Link children as a simple right-skewed chain per storage.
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
        const std::uint32_t sec = static_cast<std::uint32_t>(sectors.size());
        sectors.push_back(std::move(content));
        fat.push_back(0xFFFFFFFEu);
        return sec;
    };
    auto write_regular_stream = [&](const std::string& data) -> std::uint32_t {
        if (data.empty()) return 0xFFFFFFFEu;
        std::uint32_t first = 0xFFFFFFFEu;
        std::uint32_t prev = 0xFFFFFFFEu;
        for (std::size_t off = 0; off < data.size(); off += sec_sz) {
            const std::size_t take = std::min(sec_sz, data.size() - off);
            const std::uint32_t s = alloc_sector(data.substr(off, take));
            if (first == 0xFFFFFFFEu) first = s;
            if (prev != 0xFFFFFFFEu) fat[prev] = s;
            prev = s;
        }
        return first;
    };

    // Write stream data into mini-stream or regular sectors.
    std::string mini_stream;
    std::vector<std::uint32_t> minifat;
    for (std::size_t i = 1; i < nodes.size(); ++i) {
        auto& n = nodes[i];
        if (n.obj_type != 2u || n.data.empty()) continue;
        if (use_minifat && n.data.size() < mini_cutoff) {
            std::uint32_t first = 0xFFFFFFFEu;
            std::uint32_t prev = 0xFFFFFFFEu;
            for (std::size_t off = 0; off < n.data.size(); off += mini_sz) {
                const std::uint32_t ms = static_cast<std::uint32_t>(minifat.size());
                std::string chunk = n.data.substr(off, std::min(mini_sz, n.data.size() - off));
                chunk.resize(mini_sz, '\0');
                mini_stream += chunk;
                minifat.push_back(0xFFFFFFFEu);
                if (first == 0xFFFFFFFEu) first = ms;
                if (prev != 0xFFFFFFFEu) minifat[prev] = ms;
                prev = ms;
            }
            n.start_sector = first;
        } else {
            n.start_sector = write_regular_stream(n.data);
        }
    }

    // Write Mini-stream into Root Entry and MiniFAT sectors.
    std::uint32_t first_minifat_sec = 0xFFFFFFFEu;
    std::uint32_t num_minifat_secs = 0u;
    if (!mini_stream.empty()) {
        nodes[0].start_sector = write_regular_stream(mini_stream);
        nodes[0].size = mini_stream.size();
        std::string mf_raw;
        for (std::uint32_t e : minifat) put_u32(mf_raw, e);
        while (mf_raw.size() % sec_sz != 0u) put_u32(mf_raw, 0xFFFFFFFFu);
        first_minifat_sec = write_regular_stream(mf_raw);
        num_minifat_secs = static_cast<std::uint32_t>(mf_raw.size() / sec_sz);
    }

    // Serialize directory entries.
    std::string dir_raw;
    for (const auto& n : nodes) {
        std::string e(128u, '\0');
        std::size_t nbytes = 0;
        for (char c : n.name) {
            if (nbytes + 4u > 64u) break;
            e[nbytes] = c;
            e[nbytes + 1] = '\0';
            nbytes += 2;
        }
        e[nbytes] = '\0';
        e[nbytes + 1] = '\0';
        nbytes += 2;
        e[64] = static_cast<char>(nbytes & 0xFFu);
        e[65] = static_cast<char>((nbytes >> 8u) & 0xFFu);
        e[66] = static_cast<char>(n.obj_type);
        e[67] = 1;  // black node
        set_u32(e, 68, n.left);
        set_u32(e, 72, n.right);
        set_u32(e, 76, n.child);
        set_u32(e, 116, n.start_sector);
        set_u32(e, 120, static_cast<std::uint32_t>(n.size & 0xFFFFFFFFu));
        if (major_version == 4u) {
            set_u32(e, 124, static_cast<std::uint32_t>((n.size >> 32u) & 0xFFFFFFFFu));
        }
        dir_raw += e;
    }
    const std::uint32_t first_dir_sec = write_regular_stream(dir_raw);

    // Allocate FAT sector(s).
    const std::size_t fat_per_sec = sec_sz / 4u;
    std::vector<std::uint32_t> fat_sec_ids;
    std::size_t needed_fat = (fat.size() + fat_per_sec - 1u) / fat_per_sec;
    while (true) {
        const std::size_t total_entries = fat.size() + needed_fat;
        const std::size_t next_needed = (total_entries + fat_per_sec - 1u) / fat_per_sec;
        if (next_needed == needed_fat) break;
        needed_fat = next_needed;
    }
    for (std::size_t i = 0; i < needed_fat; ++i) {
        const std::uint32_t s = static_cast<std::uint32_t>(sectors.size());
        sectors.emplace_back(sec_sz, '\0');
        fat.push_back(0xFFFFFFFDu);  // FATSECT
        fat_sec_ids.push_back(s);
    }
    while (fat.size() < needed_fat * fat_per_sec) fat.push_back(0xFFFFFFFFu);
    for (std::size_t fi = 0; fi < fat_sec_ids.size(); ++fi) {
        std::string& sec = sectors[fat_sec_ids[fi]];
        for (std::size_t j = 0; j < fat_per_sec; ++j) {
            set_u32(sec, j * 4u, fat[fi * fat_per_sec + j]);
        }
    }

    // Build 512/4096-byte header.
    std::string header(sec_sz, '\0');
    const std::uint8_t magic[8] = {0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1};
    std::memcpy(header.data(), magic, 8);
    header[24] = 0x3E;
    header[25] = 0x00;
    header[26] = static_cast<char>(major_version);
    header[27] = 0x00;
    header[28] = static_cast<char>(0xFEu);
    header[29] = static_cast<char>(0xFFu);
    header[30] = static_cast<char>(sec_shift);
    header[31] = 0x00;
    header[32] = 6;
    header[33] = 0;
    set_u32(header, 40, major_version == 4u ? static_cast<std::uint32_t>((dir_raw.size() + sec_sz - 1u) / sec_sz) : 0u);
    set_u32(header, 44, static_cast<std::uint32_t>(fat_sec_ids.size()));
    set_u32(header, 48, first_dir_sec);
    set_u32(header, 56, mini_cutoff);
    set_u32(header, 60, first_minifat_sec);
    set_u32(header, 64, num_minifat_secs);
    set_u32(header, 68, 0xFFFFFFFEu);
    set_u32(header, 72, 0u);
    for (std::size_t i = 0; i < 109; ++i) {
        const std::uint32_t val = i < fat_sec_ids.size() ? fat_sec_ids[i] : 0xFFFFFFFFu;
        set_u32(header, 76 + i * 4u, val);
    }

    std::string out = std::move(header);
    for (const auto& s : sectors) out += s;
    return out;
}

// Build a complete realistic nonzero-origin Altium .PcbDoc stream map.
struct FixtureOptions {
    bool include_unpoured_polygon = true;
    bool include_thermal_k = true;
    bool include_unsupported_rule = false;
    bool shuffle_pads = false;
};

std::map<std::string, std::string> make_reference_pcbdoc_streams(const FixtureOptions& opt = {}) {
    std::map<std::string, std::string> st;
    st["FileHeader"] = file_header_stream("PCB 6.0 Binary File");
    st["FileVersionInfo/Data"] = pipe_record("|VERSION=6|MINORVERSION=21|");

    // Origin = (1000mil, 500mil) = (25400um, 12700um).
    // Board outline in sheet coords: [1000..1800]mil x [500..1100]mil
    // => board frame: [0..800]mil x [0..600]mil = [0..20320]um x [0..15240]um.
    std::string board6 =
        "|ORIGINX=1000mil|ORIGINY=500mil"
        "|VX0=1000mil|VY0=500mil|VX1=1800mil|VY1=500mil|VX2=1800mil|VY2=1100mil|VX3=1000mil|VY3=1100mil";
    const std::string k_cu = opt.include_thermal_k ? "|STACKPLY0_THERMALCOND=390" : "";
    const std::string k_core = opt.include_thermal_k ? "|STACKPLY1_THERMALCOND=0.35" : "";
    const std::string k_pl = opt.include_thermal_k ? "|STACKPLY2_THERMALCOND=390" : "";
    const std::string k_pp = opt.include_thermal_k ? "|STACKPLY3_THERMALCOND=0.35" : "";
    const std::string k_mid = opt.include_thermal_k ? "|STACKPLY4_THERMALCOND=390" : "";
    const std::string k_pp2 = opt.include_thermal_k ? "|STACKPLY5_THERMALCOND=0.35" : "";
    const std::string k_bot = opt.include_thermal_k ? "|STACKPLY6_THERMALCOND=390" : "";
    board6 += "|STACKPLY0_NAME=TopLayer|STACKPLY0_TYPE=Copper|STACKPLY0_THICKNESS=35um|STACKPLY0_MATERIAL=Copper" + k_cu +
              "|STACKPLY1_NAME=Prepreg1|STACKPLY1_TYPE=Prepreg|STACKPLY1_THICKNESS=200um|STACKPLY1_MATERIAL=FR4|STACKPLY1_ER=4.2|STACKPLY1_DF=0.018" + k_core +
              "|STACKPLY2_NAME=InternalPlane1|STACKPLY2_TYPE=InternalPlane|STACKPLY2_THICKNESS=35um|STACKPLY2_MATERIAL=Copper" + k_pl +
              "|STACKPLY3_NAME=Core1|STACKPLY3_TYPE=Core|STACKPLY3_THICKNESS=800um|STACKPLY3_MATERIAL=FR4|STACKPLY3_ER=4.4|STACKPLY3_DF=0.020" + k_pp +
              "|STACKPLY4_NAME=MidLayer1|STACKPLY4_TYPE=Copper|STACKPLY4_THICKNESS=35um|STACKPLY4_MATERIAL=Copper" + k_mid +
              "|STACKPLY5_NAME=Prepreg2|STACKPLY5_TYPE=Prepreg|STACKPLY5_THICKNESS=200um|STACKPLY5_MATERIAL=FR4|STACKPLY5_ER=4.2|STACKPLY5_DF=0.018" + k_pp2 +
              "|STACKPLY6_NAME=BottomLayer|STACKPLY6_TYPE=Copper|STACKPLY6_THICKNESS=35um|STACKPLY6_MATERIAL=Copper" + k_bot + "|";
    st["Board6/Data"] = pipe_record(board6);

    // Nets: 0=SIG_A, 1=SIG_B, 2=HV_NET, 3=GND
    st["Nets6/Header"] = u32_header(4);
    st["Nets6/Data"] = pipe_record("|NAME=SIG_A|UNIQUEID=NET-A|") +
                       pipe_record("|NAME=SIG_B|UNIQUEID=NET-B|") +
                       pipe_record("|NAME=HV_NET|UNIQUEID=NET-HV|") +
                       pipe_record("|NAME=GND|UNIQUEID=NET-GND|");

    // Classes: Signal = {SIG_A, SIG_B}, HighVoltage = {HV_NET}, Power = {GND}
    st["Classes6/Header"] = u32_header(3);
    st["Classes6/Data"] = pipe_record("|KIND=Net|NAME=Signal|M0=SIG_A|M1=SIG_B|") +
                          pipe_record("|KIND=Net|NAME=HighVoltage|M0=HV_NET|") +
                          pipe_record("|KIND=Net|NAME=Power|M0=GND|");

    // Components: 0=U1 (TopLayer), 1=U2 (BottomLayer mirrored), 2=R1 (TopLayer), 3=R2 (TopLayer)
    st["Components6/Header"] = u32_header(4);
    st["Components6/Data"] =
        pipe_record("|SOURCEDESIGNATOR=U1|PATTERN=SOIC8|COMMENT=MCU|X=1150mil|Y=800mil|LAYER=TopLayer|ROTATION=0|LOCKED=FALSE|UNIQUEID=COMP-U1|POWER=0.25W|") +
        pipe_record("|SOURCEDESIGNATOR=U2|PATTERN=CUSTOM_BOT|COMMENT=DRV|X=1650mil|Y=800mil|LAYER=BottomLayer|ROTATION=90|LOCKED=FALSE|UNIQUEID=COMP-U2|POWER=0.5W|") +
        pipe_record("|SOURCEDESIGNATOR=R1|PATTERN=R0603|COMMENT=10k|X=1400mil|Y=950mil|LAYER=TopLayer|ROTATION=0|LOCKED=FALSE|UNIQUEID=COMP-R1|VALUE=10k|") +
        pipe_record("|SOURCEDESIGNATOR=R2|PATTERN=R0603|COMMENT=1k|X=1400mil|Y=650mil|LAYER=TopLayer|ROTATION=0|LOCKED=TRUE|UNIQUEID=COMP-R2|VALUE=1k|");

    // Pads (sheet coordinates -> board coords subtract (1000, 500) mil):
    // 0: U1-1 (TopLayer, SIG_A) @ (1150, 850) mil -> (150, 350) mil = (3810, 8890) um
    // 1: U1-2 (TopLayer, SIG_B) @ (1150, 750) mil -> (150, 250) mil = (3810, 6350) um
    // 2: U2-1 (BottomLayer mirrored, custom L-pad, rot 90 deg, SIG_A) @ (1650, 850) mil -> (650, 350) mil = (16510, 8890) um
    // 3: U2-2 (BottomLayer mirrored, RoundedRect, SIG_B) @ (1650, 750) mil -> (650, 250) mil = (16510, 6350) um
    // 4: R1-1 (MultiLayer TMB, HV_NET) @ (1300, 980) mil -> (300, 480) mil = (7620, 12192) um
    // 5: R1-2 (MultiLayer FullStack slot, HV_NET) @ (1500, 980) mil -> (500, 480) mil = (12700, 12192) um
    // 6: R2-1 (TopLayer Octagonal, GND) @ (1300, 620) mil -> (300, 120) mil = (7620, 3048) um
    // 7: R2-2 (MultiLayer NPTH mounting hole, no net) @ (1720, 1020) mil -> (720, 520) mil = (18288, 13208) um
    std::vector<PadSpec> pspecs;
    {
        PadSpec p;
        p.name = "1"; p.layer = 1; p.net_idx = 0; p.comp_idx = 0;
        p.x_mil = 1150; p.y_mil = 850; p.top_x_mil = 40; p.top_y_mil = 30; p.top_shape = 2;
        pspecs.push_back(p);
    }
    {
        PadSpec p;
        p.name = "2"; p.layer = 1; p.net_idx = 1; p.comp_idx = 0;
        p.x_mil = 1150; p.y_mil = 750; p.top_x_mil = 40; p.top_y_mil = 30; p.top_shape = 2;
        pspecs.push_back(p);
    }
    {
        PadSpec p;
        p.name = "1"; p.layer = 32; p.net_idx = 0; p.comp_idx = 1;
        p.x_mil = 1650; p.y_mil = 850; p.top_x_mil = 40; p.top_y_mil = 40; p.bot_x_mil = 40; p.bot_y_mil = 40;
        p.rotation_deg = 90.0;
        pspecs.push_back(p);
    }
    {
        PadSpec p;
        p.name = "2"; p.layer = 32; p.net_idx = 1; p.comp_idx = 1;
        p.x_mil = 1650; p.y_mil = 750; p.top_x_mil = 40; p.top_y_mil = 30; p.bot_x_mil = 40; p.bot_y_mil = 30;
        p.top_shape = 9; p.bot_shape = 9; p.corner_pct = 25;
        pspecs.push_back(p);
    }
    {
        PadSpec p;
        p.name = "1"; p.layer = 74; p.net_idx = 2; p.comp_idx = 2;
        p.x_mil = 1300; p.y_mil = 980; p.top_x_mil = 48; p.top_y_mil = 48; p.mid_x_mil = 40; p.mid_y_mil = 40;
        p.bot_x_mil = 52; p.bot_y_mil = 52; p.hole_mil = 20; p.top_shape = 1; p.mid_shape = 1; p.bot_shape = 2;
        p.mode = 1;
        pspecs.push_back(p);
    }
    {
        PadSpec p;
        p.name = "2"; p.layer = 74; p.net_idx = 2; p.comp_idx = 2;
        p.x_mil = 1500; p.y_mil = 980; p.top_x_mil = 56; p.top_y_mil = 44; p.hole_mil = 20;
        p.top_shape = 1; p.mode = 2; p.hole_type = 2; p.slot_len_mil = 34; p.slot_rot_deg = 0.0;
        p.sub5 = "|L0_LAYER=TopLayer|L0_XSIZE=56mil|L0_YSIZE=44mil|L0_SHAPE=Round"
                 "|L1_LAYER=BottomLayer|L1_XSIZE=60mil|L1_YSIZE=48mil|L1_SHAPE=Rectangular|";
        pspecs.push_back(p);
    }
    {
        PadSpec p;
        p.name = "1"; p.layer = 1; p.net_idx = 3; p.comp_idx = 3;
        p.x_mil = 1300; p.y_mil = 620; p.top_x_mil = 40; p.top_y_mil = 40; p.top_shape = 3;  // Octagonal
        pspecs.push_back(p);
    }
    {
        PadSpec p;
        p.name = "MH1"; p.layer = 74; p.net_idx = -1; p.comp_idx = 3;
        p.x_mil = 1720; p.y_mil = 1020; p.top_x_mil = 0; p.top_y_mil = 0; p.hole_mil = 40;
        p.plated = false; p.hole_type = 0;
        pspecs.push_back(p);
    }

    std::vector<std::string> uids = {"PAD-U1-1", "PAD-U1-2", "PAD-U2-1", "PAD-U2-2",
                                     "PAD-R1-1", "PAD-R1-2", "PAD-R2-1", "PAD-MH1"};
    std::vector<std::size_t> order = {0, 1, 2, 3, 4, 5, 6, 7};
    if (opt.shuffle_pads) std::reverse(order.begin(), order.end());

    std::string pads_data;
    std::string uid_data;
    int u2_1_index = -1;
    for (std::size_t new_i = 0; new_i < order.size(); ++new_i) {
        const std::size_t orig = order[new_i];
        pads_data += encode_pad(pspecs[orig]);
        uid_data += pipe_record("|PRIMITIVEOBJECTID=Pad|PRIMITIVEINDEX=" + std::to_string(new_i) +
                                "|UNIQUEID=" + uids[orig] + "|");
        if (orig == 2) u2_1_index = static_cast<int>(new_i);
    }
    st["Pads6/Header"] = u32_header(static_cast<std::uint32_t>(order.size()));
    st["Pads6/Data"] = pads_data;
    st["UniqueIDPrimitiveInformation/Data"] = uid_data;

    // Asymmetric custom L-shaped pad attached to U2-1 (BottomLayer, mirrored, rot 90 deg).
    // Local vertices (um):
    //   v0 = (-200, -200), v1 = (600, -200), v2 = (600, 100),
    //   v3 = (100, 100),   v4 = (100, 500),  v5 = (-200, 500)
    // After mirror_x (-x, y) then rot +90 deg (-y, x) => (lx, ly) -> (-ly, -lx) + pad_pos(16510, 8890).
    st["ShapeBasedRegions6/Data"] = pipe_record(
        "|PADINDEX=" + std::to_string(u2_1_index) + "|LAYER=BottomLayer"
        "|VX0=-200um|VY0=-200um|VX1=600um|VY1=-200um|VX2=600um|VY2=100um"
        "|VX3=100um|VY3=100um|VX4=100um|VY4=500um|VX5=-200um|VY5=500um|");

    // Locked track (SIG_A stub on TopLayer) + Keepout track on KeepOutLayer.
    st["Tracks6/Header"] = u32_header(2);
    st["Tracks6/Data"] =
        encode_track(1u, 0x0000u, 0, 1150.0, 850.0, 1210.0, 850.0, 8.0) +       // locked (bit 0x04 clear)
        encode_track(55u, 0x0024u, -1, 1400.0, 550.0, 1400.0, 580.0, 10.0);     // keepout track

    // Copper arc on TopLayer (SIG_A continuation)
    st["Arcs6/Header"] = u32_header(1);
    st["Arcs6/Data"] = encode_arc(1u, 0x0000u, 0, 1210.0, 870.0, 20.0, 270.0, 360.0, 8.0);

    // Blind via on GND (TopLayer -> InternalPlane1)
    st["Vias6/Header"] = u32_header(1);
    st["Vias6/Data"] = encode_via(0x0000u, 3, 1300.0, 620.0, 24.0, 12.0, 1u, 39u);

    // Polygons:
    // 0: PolyPoured (GND, BottomLayer, POURED=TRUE, HAS actual Regions6 copper + void)
    // 1: PolyUnpoured (GND, TopLayer, POURED=TRUE in metadata, NO Regions6 copper!)
    std::string poly_data = pipe_record(
        "|NAME=PolyPoured|NET=GND|LAYER=BottomLayer|POURORDER=1|LOCKED=FALSE|POURED=TRUE|UNIQUEID=POLY-0"
        "|VX0=1040mil|VY0=540mil|VX1=1360mil|VY1=540mil|VX2=1360mil|VY2=680mil|VX3=1040mil|VY3=680mil|");
    std::uint32_t poly_count = 1;
    if (opt.include_unpoured_polygon) {
        poly_data += pipe_record(
            "|NAME=PolyUnpoured|NET=GND|LAYER=TopLayer|POURORDER=2|LOCKED=FALSE|POURED=TRUE|UNIQUEID=POLY-1"
            "|VX0=1550mil|VY0=540mil|VX1=1750mil|VY1=540mil|VX2=1750mil|VY2=620mil|VX3=1550mil|VY3=620mil|");
        poly_count = 2;
    }
    st["Polygons6/Header"] = u32_header(poly_count);
    st["Polygons6/Data"] = poly_data;

    // Regions6:
    // 0: Actual poured copper for PolyPoured (poly_idx=0) with a void inside it!
    // 1: Split plane on InternalPlane1 (GND)
    // 2: Board cutout (kind=3) at bottom-right away from pads
    // 3: Keepout region on KeepOutLayer at top-left away from pads
    st["Regions6/Header"] = u32_header(4);
    st["Regions6/Data"] =
        encode_region(32u, 0x0004u, 3, 0, 0u, "|UNIQUEID=REG-POUR|",
                      {{1040, 540}, {1360, 540}, {1360, 680}, {1040, 680}},
                      {{{1120, 570}, {1220, 570}, {1220, 640}, {1120, 640}}}) +
        encode_region(39u, 0x0004u, 3, -1, 0u, "|UNIQUEID=REG-SPLIT|SPLITPLANE=TRUE|",
                      {{1020, 520}, {1780, 520}, {1780, 1080}, {1020, 1080}}) +
        encode_region(57u, 0x0004u, -1, -1, 3u, "|UNIQUEID=REG-CUTOUT|",
                      {{1680, 540}, {1760, 540}, {1760, 600}, {1680, 600}}) +
        encode_region(55u, 0x0024u, -1, -1, 0u, "|UNIQUEID=REG-KO|ISKEEPOUT=TRUE|KEEPOUTRESTRICTIONS=Track,Via|",
                      {{1040, 1010}, {1110, 1010}, {1110, 1060}, {1040, 1060}});

    // Rules6 with explicit priorities (1 = highest):
    // Deliberately write lower-priority rules BEFORE higher-priority rules to prove priority sorting!
    std::string rules_data =
        pipe_record("|NAME=Clearance_Default|RULEKIND=Clearance|ENABLED=TRUE|PRIORITY=3|SCOPE1EXPRESSION=All|SCOPE2EXPRESSION=All|GAP=6mil|") +
        pipe_record("|NAME=Clearance_Signal|RULEKIND=Clearance|ENABLED=TRUE|PRIORITY=2|SCOPE1EXPRESSION=InNetClass('Signal')|SCOPE2EXPRESSION=All|GAP=10mil|") +
        pipe_record("|NAME=Clearance_HV|RULEKIND=Clearance|ENABLED=TRUE|PRIORITY=1|SCOPE1EXPRESSION=InNet('HV_NET')|SCOPE2EXPRESSION=All|GAP=20mil|") +
        pipe_record("|NAME=Width_Default|RULEKIND=Width|ENABLED=TRUE|PRIORITY=2|SCOPE1EXPRESSION=All|MINLIMIT=6mil|PREFLIMIT=8mil|MAXLIMIT=20mil|") +
        pipe_record("|NAME=Width_HV|RULEKIND=Width|ENABLED=TRUE|PRIORITY=1|SCOPE1EXPRESSION=InNet('HV_NET')|MINLIMIT=12mil|PREFLIMIT=16mil|MAXLIMIT=30mil|") +
        pipe_record("|NAME=Via_Default|RULEKIND=RoutingViaStyle|ENABLED=TRUE|PRIORITY=1|SCOPE1EXPRESSION=All|WIDTH=24mil|HOLEWIDTH=12mil|") +
        pipe_record("|NAME=Disabled_Room_Rule|RULEKIND=Clearance|ENABLED=FALSE|PRIORITY=1|SCOPE1EXPRESSION=InRoom('Ignored')|SCOPE2EXPRESSION=All|GAP=50mil|");
    std::uint32_t rule_count = 7;
    if (opt.include_unsupported_rule) {
        rules_data += pipe_record(
            "|NAME=HV_Room_Clearance|RULEKIND=Clearance|ENABLED=TRUE|PRIORITY=1|SCOPE1EXPRESSION=InRoom('HV_Zone')|SCOPE2EXPRESSION=All|GAP=40mil|");
        ++rule_count;
    }
    st["Rules6/Header"] = u32_header(rule_count);
    st["Rules6/Data"] = rules_data;

    return st;
}

std::string make_prjpcb_two_variants(const std::vector<std::string>& pcb_docs) {
    std::ostringstream os;
    os << "[Design]\nVersion=1.0\n";
    for (std::size_t i = 0; i < pcb_docs.size(); ++i) {
        os << "[Document" << (i + 1) << "]\nDocumentPath=" << pcb_docs[i] << "\n";
    }
    os << "[ProjectVariant1]\n"
       << "UniqueID=VAR-FULL\n"
       << "Description=FullBuild\n"
       << "VariationCount=1\n"
       << "Variation1=Designator=R1|UniqueId=COMP-R1|Kind=0|\n"
       << "ParamVariation1=Designator=R1|ParameterName=Value|VariantValue=10k|\n"
       << "[ProjectVariant2]\n"
       << "UniqueID=VAR-MIN\n"
       << "Description=MinimalBuild\n"
       << "VariationCount=2\n"
       << "Variation1=Designator=R1|UniqueId=COMP-R1|Kind=1|\n"
       << "Variation2=Designator=R2|UniqueId=COMP-R2|Kind=2|AlternatePart=R0603-ALT|\n"
       << "ParamVariation1=Designator=R2|ParameterName=Comment|VariantValue=4.7k|\n";
    return os.str();
}

}  // namespace

TEST_CASE("altium: nonzero-origin board, mirrored asymmetric custom pad, polygons and variants match reference facts",
          "[altium]") {
    const auto streams = make_reference_pcbdoc_streams({});
    const std::string pcb_bytes = build_cfb(streams, /*use_minifat=*/true, /*major_version=*/3u);
    const std::string prj_text = make_prjpcb_two_variants({"boards\\main.PcbDoc"});
    const std::map<std::string, std::string> files = {{"boards/main.PcbDoc", pcb_bytes}};

    const BoardInput full_var = read_altium_project_input(
        prj_text, "demo.PrjPcb", files, {"", "FullBuild", {}});
    const BoardInput min_var = read_altium_project_input(
        prj_text, "demo.PrjPcb", files, {"", "MinimalBuild", {}});

    const auto& ab_full = std::get<AltiumBoard>(full_var.records);
    const auto& ab_min = std::get<AltiumBoard>(min_var.records);

    // Source provenance and coordinate frame.
    REQUIRE(full_var.board.input.has_value());
    CHECK(full_var.board.input->version == 1u);
    CHECK(full_var.board.input->source.sha256 == input_sha256(pcb_bytes));
    CHECK(full_var.board.input->unit == "mil");
    CHECK_FALSE(full_var.board.input->y_down);
    CHECK(full_var.board.input->precision_um == Approx(0.00254));
    REQUIRE(full_var.board.input->supplements.size() == 1u);
    CHECK(full_var.board.input->supplements[0].sha256 == input_sha256(prj_text));
    CHECK(full_var.board.input->supplements[0].scope == "prjpcb:variant=FullBuild");
    CHECK(min_var.board.input->supplements[0].scope == "prjpcb:variant=MinimalBuild");

    // Origin applied once: (1000mil, 500mil) = (25400um, 12700um).
    CHECK(ab_full.origin_um.x == Approx(25400.0));
    CHECK(ab_full.origin_um.y == Approx(12700.0));
    REQUIRE(ab_full.outlines_um.size() == 1u);
    CHECK(ab_full.outlines_um[0].at(0).x == Approx(0.0));
    CHECK(ab_full.outlines_um[0].at(0).y == Approx(0.0));
    CHECK(ab_full.outlines_um[0].at(2).x == Approx(20320.0));
    CHECK(ab_full.outlines_um[0].at(2).y == Approx(15240.0));

    // Stack plies preserved in physical order with materials.
    REQUIRE(ab_full.stack_plies.size() == 7u);
    CHECK(ab_full.copper_layers == std::vector<std::string>{"TopLayer", "InternalPlane1", "MidLayer1", "BottomLayer"});
    CHECK(ab_full.stack_plies[1].kind == AltiumStackPlyKind::Prepreg);
    CHECK(ab_full.stack_plies[1].thickness_um.value() == Approx(200.0));
    CHECK(ab_full.stack_plies[1].epsilon_r.value() == Approx(4.2));
    CHECK(ab_full.stack_plies[2].kind == AltiumStackPlyKind::InternalPlane);

    // Independent reference pad coordinates in board frame (um).
    const auto pads = full_var.reference_pads();
    REQUIRE(pads.size() == 8u);
    auto find_pad = [&](const std::string& uid) -> const InputPad& {
        for (const auto& p : pads) {
            if (p.source_id == uid) return p;
        }
        FAIL("missing pad " << uid);
        return pads[0];
    };
    CHECK(find_pad("PAD-U1-1").x_um == Approx(3810.0));
    CHECK(find_pad("PAD-U1-1").y_um == Approx(8890.0));
    CHECK(find_pad("PAD-U1-1").net == "SIG_A");
    CHECK(find_pad("PAD-U1-1").layers == std::vector<std::string>{"TopLayer"});

    CHECK(find_pad("PAD-U2-1").x_um == Approx(16510.0));
    CHECK(find_pad("PAD-U2-1").y_um == Approx(8890.0));
    CHECK(find_pad("PAD-U2-1").net == "SIG_A");
    CHECK(find_pad("PAD-U2-1").layers == std::vector<std::string>{"BottomLayer"});

    CHECK(find_pad("PAD-R1-1").x_um == Approx(7620.0));
    CHECK(find_pad("PAD-R1-1").y_um == Approx(12192.0));
    CHECK(find_pad("PAD-R1-1").layers.size() == 4u);

    // Record-order independence of reference_pads().
    FixtureOptions shuffled_opt;
    shuffled_opt.shuffle_pads = true;
    const BoardInput shuffled = read_altium_input(build_cfb(make_reference_pcbdoc_streams(shuffled_opt)), "shuffled.PcbDoc");
    CHECK(shuffled.reference_pads() == pads);

    // Independently check bottom-mirrored, 90-deg rotated asymmetric custom pad vertices on U2-1:
    // Local (lx, ly) -> mirror_x (-lx, ly) -> rot +90 (-ly, -lx) + (16510, 8890).
    const std::vector<Vec2> expected_custom = {
        {16510.0 - (-200.0), 8890.0 - (-200.0)},  // (16710, 9090)
        {16510.0 - (-200.0), 8890.0 - 600.0},     // (16710, 8290)
        {16510.0 - 100.0,    8890.0 - 600.0},     // (16410, 8290)
        {16510.0 - 100.0,    8890.0 - 100.0},     // (16410, 8790)
        {16510.0 - 500.0,    8890.0 - 100.0},     // (16010, 8790)
        {16510.0 - 500.0,    8890.0 - (-200.0)},  // (16010, 9090)
    };
    const AltiumPad* u2_1 = nullptr;
    for (const auto& p : ab_full.pads) {
        if (p.unique_id == "PAD-U2-1") u2_1 = &p;
    }
    REQUIRE(u2_1 != nullptr);
    CHECK(u2_1->mirrored);
    REQUIRE(u2_1->layer_shapes.size() == 1u);
    CHECK(u2_1->layer_shapes[0].shape == AltiumPadShapeKind::Custom);
    REQUIRE(u2_1->layer_shapes[0].custom_outline_um.size() == expected_custom.size());
    for (std::size_t i = 0; i < expected_custom.size(); ++i) {
        CHECK(u2_1->layer_shapes[0].custom_outline_um[i].x == Approx(expected_custom[i].x).margin(1e-6));
        CHECK(u2_1->layer_shapes[0].custom_outline_um[i].y == Approx(expected_custom[i].y).margin(1e-6));
    }

    // Rule priority evaluation (Priority 1 > Priority 2 > Priority 3).
    const Board& b = full_var.board;
    CHECK(b.default_clearance == Approx(152.4));  // 6mil
    CHECK(b.default_width == Approx(203.2));      // 8mil
    CHECK(b.nets.at(static_cast<std::size_t>(b.net_index("SIG_A"))).clearance == Approx(254.0));   // 10mil (Signal class)
    CHECK(b.nets.at(static_cast<std::size_t>(b.net_index("SIG_B"))).clearance == Approx(254.0));   // 10mil (Signal class)
    CHECK(b.nets.at(static_cast<std::size_t>(b.net_index("HV_NET"))).clearance == Approx(508.0));  // 20mil (HV_NET)
    CHECK(b.nets.at(static_cast<std::size_t>(b.net_index("HV_NET"))).width == Approx(406.4));      // 16mil pref
    CHECK(b.nets.at(static_cast<std::size_t>(b.net_index("HV_NET"))).min_width == Approx(304.8));  // 12mil min
    CHECK(b.nets.at(static_cast<std::size_t>(b.net_index("GND"))).clearance == Approx(152.4));     // 6mil default

    // Locked copper, arcs, blind via, cutouts, keepouts, split planes.
    REQUIRE(ab_full.tracks.size() == 2u);
    CHECK(ab_full.tracks[0].locked);
    CHECK_FALSE(ab_full.tracks[0].keepout);
    CHECK(ab_full.tracks[1].keepout);
    REQUIRE(ab_full.arcs.size() == 1u);
    CHECK(ab_full.arcs[0].locked);
    REQUIRE(ab_full.vias.size() == 1u);
    CHECK(ab_full.vias[0].from_layer == "TopLayer");
    CHECK(ab_full.vias[0].to_layer == "InternalPlane1");
    CHECK(b.cutouts.size() == 1u);

    // Polygon boundary vs actual poured copper distinction.
    REQUIRE(ab_full.polygons.size() == 2u);
    CHECK(ab_full.polygons[0].name == "PolyPoured");
    CHECK(ab_full.polygons[0].has_actual_fill);
    CHECK(ab_full.polygons[1].name == "PolyUnpoured");
    CHECK(ab_full.polygons[1].metadata_poured);
    CHECK_FALSE(ab_full.polygons[1].has_actual_fill);
    // Poured polygon region preserves its void/hole in AltiumRegion and Board::planes.
    REQUIRE(b.planes.size() == 2u);  // poured polygon + split plane (NOT the unpoured polygon!)
    CHECK(b.planes[0].windows.size() == 1u);

    // Unpoured polygon blocks Connectivity and Thermal with input.fills, while Inspect and Route stay allowed.
    CHECK(eligibility(*b.input, Op::Inspect).allowed());
    CHECK(eligibility(*b.input, Op::Route).allowed());
    const auto conn_el = eligibility(*b.input, Op::Connectivity);
    CHECK_FALSE(conn_el.allowed());
    CHECK(std::any_of(conn_el.reasons.begin(), conn_el.reasons.end(), [](const InputIssue& iss) {
        return iss.fact == F::Fills && iss.object == "PolyUnpoured";
    }));

    // Variant differences across FullBuild vs MinimalBuild (populated/DNP parts and overrides).
    auto find_comp = [](const AltiumBoard& ab, const std::string& ref) -> const AltiumComponent& {
        for (const auto& c : ab.components) {
            if (c.designator == ref) return c;
        }
        FAIL("missing component " << ref);
        return ab.components[0];
    };
    CHECK(find_comp(ab_full, "R1").fitted);
    CHECK(find_comp(ab_full, "R1").variant_state == AltiumVariantState::Fitted);
    CHECK_FALSE(find_comp(ab_min, "R1").fitted);
    CHECK(find_comp(ab_min, "R1").variant_state == AltiumVariantState::NotFitted);
    CHECK(find_comp(ab_full, "R2").comment == "1k");
    CHECK(find_comp(ab_min, "R2").fitted);
    CHECK(find_comp(ab_min, "R2").variant_state == AltiumVariantState::Alternate);
    CHECK(find_comp(ab_min, "R2").alternate_part == "R0603-ALT");
    CHECK(find_comp(ab_min, "R2").comment == "4.7k");

    // When all polygons are poured and thermal conductivity is present, all four operations pass.
    FixtureOptions all_poured_opt;
    all_poured_opt.include_unpoured_polygon = false;
    const BoardInput all_poured = read_altium_input(
        build_cfb(make_reference_pcbdoc_streams(all_poured_opt), /*use_minifat=*/false, /*major_version=*/4u),
        "all_poured_v4.PcbDoc");
    CHECK(eligibility(*all_poured.board.input, Op::Inspect).allowed());
    CHECK(eligibility(*all_poured.board.input, Op::Connectivity).allowed());
    CHECK(eligibility(*all_poured.board.input, Op::Thermal).allowed());
    CHECK(eligibility(*all_poured.board.input, Op::Route).allowed());

    // Without thermal conductivity, Thermal is blocked while Route and Connectivity stay allowed.
    FixtureOptions no_k_opt;
    no_k_opt.include_unpoured_polygon = false;
    no_k_opt.include_thermal_k = false;
    const BoardInput no_k = read_altium_input(build_cfb(make_reference_pcbdoc_streams(no_k_opt)), "no_k.PcbDoc");
    CHECK(eligibility(*no_k.board.input, Op::Connectivity).allowed());
    CHECK(eligibility(*no_k.board.input, Op::Route).allowed());
    CHECK_FALSE(eligibility(*no_k.board.input, Op::Thermal).allowed());
}

TEST_CASE("altium: supported board converts to kr::Board and routes deterministically headless (1t == 4t)",
          "[altium]") {
    FixtureOptions opt;
    opt.include_unpoured_polygon = false;
    const std::string pcb_bytes = build_cfb(make_reference_pcbdoc_streams(opt));
    const std::string prj_text = make_prjpcb_two_variants({"board.PcbDoc"});
    const BoardInput model = read_altium_project_input(
        prj_text, "demo.PrjPcb", {{"board.PcbDoc", pcb_bytes}}, {"", "FullBuild", {}});
    const Board& board = model.board;
    REQUIRE(eligibility(*board.input, Op::Route).allowed());

    auto run_and_ses = [&](int threads) {
        RouterOptions ro;
        ro.threads = threads;
        const RouteResult res = route_board(board, ro);
        REQUIRE(res.nets.size() == board.nets.size());
        for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
            if (board.nets[ni].pads.size() < 2u) continue;
            CAPTURE(board.nets[ni].name, threads);
            REQUIRE(res.nets[ni].complete());
            CHECK(krtest::copper_connected(board, res, static_cast<int>(ni), /*existing=*/true));
        }
        CHECK(verify_routes(board, res, ro).empty());
        std::ostringstream os;
        write_ses(os, board, res, "altium.ses", "altium.dsn");
        return os.str();
    };

    const std::string ses_1t = run_and_ses(1);
    const std::string ses_4t = run_and_ses(4);
    CHECK_FALSE(ses_1t.empty());
    CHECK(ses_1t == ses_4t);
}

TEST_CASE("altium: ambiguous project, missing streams, corrupt CFB, invalid lengths and unsafe rules fail closed",
          "[altium]") {
    const auto base_streams = make_reference_pcbdoc_streams({});
    const std::string valid_pcb = build_cfb(base_streams);

    SECTION("ambiguous multi-board .PrjPcb refuses implicit first-board selection") {
        const std::string multi_prj = make_prjpcb_two_variants({"a.PcbDoc", "b.PcbDoc"});
        const std::map<std::string, std::string> files = {{"a.PcbDoc", valid_pcb}, {"b.PcbDoc", valid_pcb}};
        CHECK_THROWS_WITH(read_altium_project_input(multi_prj, "multi.PrjPcb", files, {}),
                          ContainsSubstring("input.project"));
        // Explicit board selection succeeds.
        const BoardInput explicit_sel = read_altium_project_input(
            multi_prj, "multi.PrjPcb", files, {"b.PcbDoc", "FullBuild", {}});
        CHECK(std::get<AltiumBoard>(explicit_sel.records).selected_board_path == "b.PcbDoc");
        CHECK_THROWS_WITH(read_altium_project_input(multi_prj, "multi.PrjPcb", files, {"missing.PcbDoc", "", {}}),
                          ContainsSubstring("input.project"));
        CHECK_THROWS_WITH(read_altium_project_input(multi_prj, "multi.PrjPcb", files, {"b.PcbDoc", "NoSuchVar", {}}),
                          ContainsSubstring("input.variant"));
    }

    SECTION("missing required CFB streams stay inspectable with named diagnostics and emit no copper") {
        for (const char* dropped : {"FileHeader", "Board6/Data"}) {
            CAPTURE(dropped);
            auto broken = base_streams;
            broken.erase(dropped);
            const BoardInput res = read_altium_input(build_cfb(broken), "missing_stream.PcbDoc");
            CHECK(eligibility(*res.board.input, Op::Inspect).allowed());
            CHECK_FALSE(eligibility(*res.board.input, Op::Connectivity).allowed());
            CHECK_FALSE(eligibility(*res.board.input, Op::Route).allowed());
            CHECK(res.board.pads.empty());
            const auto route_el = eligibility(*res.board.input, Op::Route);
            CHECK(std::any_of(route_el.reasons.begin(), route_el.reasons.end(), [&](const InputIssue& iss) {
                return iss.object == dropped && iss.state == S::Absent;
            }));
            RouterOptions ro;
            CHECK_THROWS(route_board(res.board, ro));
            RouteResult dummy;
            dummy.nets.resize(1);
            std::ostringstream os;
            CHECK_THROWS(write_ses(os, res.board, dummy, "x", "x"));
            CHECK(os.str().empty());
        }

        // Unsupported FileHeader version.
        auto old_ver = base_streams;
        old_ver["FileHeader"] = file_header_stream("PCB 3.0 Binary File");
        const BoardInput old_res = read_altium_input(build_cfb(old_ver), "old.PcbDoc");
        CHECK(eligibility(*old_res.board.input, Op::Inspect).allowed());
        const auto old_el = eligibility(*old_res.board.input, Op::Route);
        CHECK_FALSE(old_el.allowed());
        CHECK(std::any_of(old_el.reasons.begin(), old_el.reasons.end(), [](const InputIssue& iss) {
            return iss.fact == F::Geometry && iss.state == S::Unsupported && iss.object == "FileHeader";
        }));
        CHECK_THROWS(require_routing_input(old_res.board));
    }

    SECTION("corrupt or cyclic CFB containers are rejected before expansion") {
        // Invalid magic
        std::string bad_magic = valid_pcb;
        bad_magic[0] = 0x00;
        CHECK_THROWS_WITH(read_altium_cfb(bad_magic), ContainsSubstring("input.geometry"));

        // Truncated below 512 bytes
        CHECK_THROWS_WITH(read_altium_cfb(std::string_view(valid_pcb).substr(0, 100)),
                          ContainsSubstring("input.size"));

        // Cyclic FAT chain: corrupt FAT entry of directory sector to point to itself.
        std::string cyclic_fat = valid_pcb;
        const std::uint32_t first_dir =
            static_cast<std::uint8_t>(cyclic_fat[48]) |
            (static_cast<std::uint32_t>(static_cast<std::uint8_t>(cyclic_fat[49])) << 8u) |
            (static_cast<std::uint32_t>(static_cast<std::uint8_t>(cyclic_fat[50])) << 16u) |
            (static_cast<std::uint32_t>(static_cast<std::uint8_t>(cyclic_fat[51])) << 24u);
        const std::uint32_t fat_sec =
            static_cast<std::uint8_t>(cyclic_fat[76]) |
            (static_cast<std::uint32_t>(static_cast<std::uint8_t>(cyclic_fat[77])) << 8u) |
            (static_cast<std::uint32_t>(static_cast<std::uint8_t>(cyclic_fat[78])) << 16u) |
            (static_cast<std::uint32_t>(static_cast<std::uint8_t>(cyclic_fat[79])) << 24u);
        const std::size_t fat_off = 512u + static_cast<std::size_t>(fat_sec) * 512u;
        set_u32(cyclic_fat, fat_off + static_cast<std::size_t>(first_dir) * 4u, first_dir);
        CHECK_THROWS_WITH(read_altium_cfb(cyclic_fat), ContainsSubstring("input.cycle"));

        // Cyclic directory tree: point Root Entry child's right sibling back to itself.
        std::string cyclic_dir = valid_pcb;
        const std::size_t dir_off = 512u + static_cast<std::size_t>(first_dir) * 512u;
        set_u32(cyclic_dir, dir_off + 128u + 72u, 1u);  // entry 1 right -> entry 1
        CHECK_THROWS_WITH(read_altium_cfb(cyclic_dir), ContainsSubstring("input.cycle"));

        // Truncated stream: inflate directory entry 1 stream size beyond its chain.
        std::string trunc_stream = valid_pcb;
        // Find a stream entry (obj_type == 2) in the first directory sector and inflate its size.
        for (std::size_t i = 1; i < 4; ++i) {
            const std::size_t eoff = dir_off + i * 128u;
            if (static_cast<std::uint8_t>(trunc_stream[eoff + 66]) == 2u) {
                set_u32(trunc_stream, eoff + 120u, 999999u);
                break;
            }
        }
        CHECK_THROWS_WITH(read_altium_cfb(trunc_stream), ContainsSubstring("input.size"));
    }

    SECTION("invalid and non-finite lengths are rejected cleanly") {
        // Overflowing record length in Board6/Data
        auto bad_rec = base_streams;
        bad_rec["Board6/Data"] = std::string("\xFF\xFF\x00\x00|ORIGINX=0mil|", 18);
        CHECK_THROWS_WITH(read_altium_input(build_cfb(bad_rec), "bad_len.PcbDoc"),
                          ContainsSubstring("input.size"));

        // Unknown unit token in Board6/Data
        auto bad_unit = base_streams;
        bad_unit["Board6/Data"] = pipe_record("|ORIGINX=10widgets|ORIGINY=0mil|");
        CHECK_THROWS_WITH(read_altium_input(build_cfb(bad_unit), "bad_unit.PcbDoc"),
                          ContainsSubstring("input.units"));

        // Non-finite (NaN) arc start angle
        auto bad_arc = base_streams;
        bad_arc["Arcs6/Data"] = encode_arc(1u, 0x0004u, 0, 1200.0, 800.0, 20.0,
                                           std::numeric_limits<double>::quiet_NaN(), 90.0, 8.0);
        CHECK_THROWS_WITH(read_altium_input(build_cfb(bad_arc), "bad_arc.PcbDoc"),
                          ContainsSubstring("input.geometry"));

        // Zero copper track width
        auto bad_track = base_streams;
        bad_track["Tracks6/Data"] = encode_track(1u, 0x0004u, 0, 1150.0, 850.0, 1200.0, 850.0, 0.0);
        bad_track["Tracks6/Header"] = u32_header(1);
        CHECK_THROWS_WITH(read_altium_input(build_cfb(bad_track), "zero_width.PcbDoc"),
                          ContainsSubstring("input.geometry"));

        // Extreme coordinate exceeding kMaxLengthUm
        auto bad_coord = base_streams;
        bad_coord["Board6/Data"] = pipe_record("|ORIGINX=1e12mm|ORIGINY=0mil|");
        CHECK_THROWS_WITH(read_altium_input(build_cfb(bad_coord), "huge_coord.PcbDoc"),
                          ContainsSubstring("input.geometry"));
    }

    SECTION("unsupported high-priority rule blocks routing and emits no copper while staying inspectable") {
        FixtureOptions unsup_opt;
        unsup_opt.include_unpoured_polygon = false;
        unsup_opt.include_unsupported_rule = true;
        const BoardInput refused = read_altium_input(
            build_cfb(make_reference_pcbdoc_streams(unsup_opt)), "unsup_rule.PcbDoc");

        CHECK(eligibility(*refused.board.input, Op::Inspect).allowed());
        CHECK(eligibility(*refused.board.input, Op::Connectivity).allowed());
        const auto route_el = eligibility(*refused.board.input, Op::Route);
        CHECK_FALSE(route_el.allowed());
        CHECK(std::any_of(route_el.reasons.begin(), route_el.reasons.end(), [](const InputIssue& iss) {
            return iss.fact == F::Rules && iss.state == S::Unsupported && iss.object == "HV_Room_Clearance";
        }));

        RouterOptions ro;
        bool started = false;
        ro.on_checkpoint = [&](const auto&, const auto&, int) { started = true; };
        ro.checkpoint = true;
        CHECK_THROWS_WITH(route_board(refused.board, ro), ContainsSubstring("preflight.rules"));
        CHECK_FALSE(started);

        RouteResult dummy;
        dummy.nets.resize(1);
        std::ostringstream os;
        CHECK_THROWS_WITH(write_ses(os, refused.board, dummy, "blocked.ses", "blocked.dsn"),
                          ContainsSubstring("preflight.rules"));
        CHECK(os.str().empty());
    }

    SECTION("paths escaping outside selected .PrjPcb directory are rejected (lexical and symlink)") {
        CHECK_THROWS_WITH(validate_altium_relative_path("../outside.PcbDoc"), ContainsSubstring("input.path"));
        CHECK_THROWS_WITH(validate_altium_relative_path("boards/../../outside.PcbDoc"), ContainsSubstring("input.path"));
        CHECK_THROWS_WITH(validate_altium_relative_path("/etc/outside.PcbDoc"), ContainsSubstring("input.path"));
        CHECK_THROWS_WITH(validate_altium_relative_path("C:\\outside.PcbDoc"), ContainsSubstring("input.path"));

        const std::string escape_prj = make_prjpcb_two_variants({"..\\outside.PcbDoc"});
        CHECK_THROWS_WITH(read_altium_project_input(escape_prj, "esc.PrjPcb", {}, {}),
                          ContainsSubstring("input.path"));

        // Filesystem test including nested relative file and symlink escape.
        const std::filesystem::path tmp_root =
            std::filesystem::temp_directory_path() / "kr_altium_test_item165";
        std::error_code ec;
        std::filesystem::remove_all(tmp_root, ec);
        const std::filesystem::path proj_dir = tmp_root / "project";
        const std::filesystem::path sub_dir = proj_dir / "boards";
        std::filesystem::create_directories(sub_dir);
        const std::filesystem::path outside_file = tmp_root / "secret.PcbDoc";
        {
            std::ofstream ofs(outside_file, std::ios::binary);
            ofs << valid_pcb;
        }
        {
            std::ofstream ofs(sub_dir / "main.PcbDoc", std::ios::binary);
            ofs << valid_pcb;
        }
        const std::filesystem::path prj_ok = proj_dir / "ok.PrjPcb";
        {
            std::ofstream ofs(prj_ok, std::ios::binary);
            ofs << make_prjpcb_two_variants({"boards\\main.PcbDoc"});
        }
        const BoardInput loaded = read_altium_project_file(prj_ok, {"", "MinimalBuild", {}});
        CHECK(std::get<AltiumBoard>(loaded.records).selected_variant == "MinimalBuild");

        // Symlink escape inside project directory pointing to outside_file.
        const std::filesystem::path link_path = proj_dir / "escape_link.PcbDoc";
        std::filesystem::create_symlink(outside_file, link_path, ec);
        if (!ec) {
            const std::filesystem::path prj_sym = proj_dir / "sym.PrjPcb";
            {
                std::ofstream ofs(prj_sym, std::ios::binary);
                ofs << make_prjpcb_two_variants({"escape_link.PcbDoc"});
            }
            CHECK_THROWS_WITH(read_altium_project_file(prj_sym, {}), ContainsSubstring("input.path"));
        }
        std::filesystem::remove_all(tmp_root, ec);
    }
}

TEST_CASE("altium: alternate stream formats, DIFAT/MiniFAT guards, standalone variations and diagnostics",
          "[altium]") {
    SECTION("classic LAYER stackup, pipe Pads6, custom pad hole, buried via, keepout variants and direct reader") {
        std::map<std::string, std::string> st;
        // Pipe-delimited FileHeader
        st["FileHeader"] = pipe_record("|HEADER=PCB 6.0 Binary File|WEIGHT=1|");
        // Classic LAYER{i} stackup + OUTLIN0 / CUTOUT0 + VX1 1-based outline
        st["Board6/Data"] = pipe_record(
            "|ORIGINX=0.5in|ORIGINY=10mm"
            "|VX1=0.5in|VY1=10mm|VX2=1.5in|VY2=10mm|VX3=1.5in|VY3=30mm|VX4=0.5in|VY4=30mm"
            "|CUTOUT0_VX0=1.2in|CUTOUT0_VY0=22mm|CUTOUT0_VX1=1.3in|CUTOUT0_VY1=22mm|CUTOUT0_VX2=1.3in|CUTOUT0_VY2=25mm"
            "|LAYER1NAME=TopLayer|LAYER1COPTHICK=35um|LAYER1MATERIAL=Cu|LAYER1THERMALCOND=390"
            "|LAYER1DIELHEIGHT=200um|LAYER1DIELTYPE=Core|LAYER1DIELMATERIAL=FR4|LAYER1DIELCONST=4.3|LAYER1DIELTHERMALCOND=0.35"
            "|LAYER2NAME=MidLayer1|LAYER2COPTHICK=35um|LAYER2MATERIAL=Cu|LAYER2THERMALCOND=390"
            "|LAYER2DIELHEIGHT=200um|LAYER2DIELTYPE=Prepreg|LAYER2DIELMATERIAL=FR4|LAYER2DIELCONST=4.1|LAYER2DIELTHERMALCOND=0.35"
            "|LAYER3NAME=MidLayer2|LAYER3COPTHICK=35um|LAYER3MATERIAL=Cu|LAYER3THERMALCOND=390"
            "|LAYER3DIELHEIGHT=200um|LAYER3DIELTYPE=Core|LAYER3DIELMATERIAL=FR4|LAYER3DIELCONST=4.3|LAYER3DIELTHERMALCOND=0.35"
            "|LAYER4NAME=BottomLayer|LAYER4COPTHICK=35um|LAYER4MATERIAL=Cu|LAYER4THERMALCOND=390|");
        st["Nets6/Data"] = pipe_record("|NAME=N1|") + pipe_record("|NAME=N2|");
        st["Components6/Data"] = pipe_record("|DESIGNATOR=J1|X=0.6in|Y=15mm|LAYER=TopLayer|");
        // Pipe-delimited Pads6/Data with MultiLayer and TopLayer
        st["Pads6/Header"] = u32_header(2);
        st["Pads6/Data"] =
            pipe_record("|NAME=1|COMPONENT=0|LAYER=TopLayer|NET=N1|X=0.6in|Y=15mm|XSIZE=20mil|YSIZE=40mil|SHAPE=Round|UNIQUEID=P-OVAL|") +
            pipe_record("|NAME=2|COMPONENTREF=J1|LAYER=MultiLayer|NETINDEX=1|X=0.8in|Y=15mm|XSIZE=40mil|YSIZE=40mil|HOLESIZE=16mil|SHAPE=Octagonal|UNIQUEID=P-THT|");
        // Custom pad shape referencing PADUNIQUEID with an inner HOLE0 and adding a new layer entry
        st["ShapeBasedRegions6/Data"] = pipe_record(
            "|PADUNIQUEID=P-OVAL|LAYER=TopLayer"
            "|VX0=-500um|VY0=-500um|VX1=500um|VY1=-500um|VX2=500um|VY2=500um|VX3=-500um|VY3=500um"
            "|HOLE0_VX0=-100um|HOLE0_VY0=-100um|HOLE0_VX1=100um|HOLE0_VY1=-100um|HOLE0_VX2=100um|HOLE0_VY2=100um|");
        // Buried via (MidLayer1 -> MidLayer2)
        st["Vias6/Data"] = encode_via(0x0004u, 0, 700.0, 600.0, 20.0, 10.0, 2u, 3u);
        // Keepout arc + Via-only and Track-only keepout regions
        st["Arcs6/Data"] = encode_arc(55u, 0x0024u, -1, 700.0, 700.0, 50.0, 0.0, 90.0, 6.0);
        st["Regions6/Data"] =
            encode_region(1u, 0x0024u, -1, -1, 0u, "|ISKEEPOUT=TRUE|KEEPOUTRESTRICTIONS=Via|",
                          {{550, 450}, {600, 450}, {600, 500}}) +
            encode_region(1u, 0x0024u, -1, -1, 0u, "|ISKEEPOUT=TRUE|KEEPOUTRESTRICTIONS=Track|",
                          {{650, 450}, {700, 450}, {700, 500}});
        // Rules6 with 2-byte rule prefix before [uint32 len]
        std::string r0;
        put_u16(r0, 0x0001u);
        r0 += pipe_record("|NAME=Clr|RULEKIND=Clearance|ENABLED=TRUE|PRIORITY=1|SCOPE1EXPRESSION=All|SCOPE2EXPRESSION=All|GAP=6mil|");
        std::string r1;
        put_u16(r1, 0x0002u);
        r1 += pipe_record("|NAME=Wid|RULEKIND=Width|ENABLED=TRUE|PRIORITY=1|SCOPE1EXPRESSION=All|MINLIMIT=6mil|PREFLIMIT=8mil|MAXLIMIT=20mil|");
        st["Rules6/Data"] = r0 + r1;

        const std::string cfb = build_cfb(st, /*use_minifat=*/true, /*major_version=*/3u);
        const AltiumBoard direct = read_altium_pcbdoc(cfb);
        CHECK(direct.file_header == "PCB 6.0 Binary File");
        CHECK(direct.copper_layers.size() == 4u);
        CHECK(direct.stack_plies.size() == 7u);
        CHECK(direct.cutouts_um.size() == 1u);
        REQUIRE(direct.pads.size() == 2u);
        CHECK(direct.pads[0].layer_shapes[0].custom_holes_um.size() == 1u);

        const BoardInput inp = read_altium_input(cfb, "classic.PcbDoc");
        CHECK(eligibility(*inp.board.input, Op::Route).allowed());
        CHECK(eligibility(*inp.board.input, Op::Thermal).allowed());
        REQUIRE(inp.board.vias.size() == 1u);
        CHECK(inp.board.vias[0].kind == ViaKind::Buried);
        CHECK(std::any_of(inp.board.keepouts.begin(), inp.board.keepouts.end(),
                          [](const Keepout& k) { return k.kind == Keepout::Kind::Via; }));
        CHECK(std::any_of(inp.board.keepouts.begin(), inp.board.keepouts.end(),
                          [](const Keepout& k) { return k.kind == Keepout::Kind::Wire; }));
        // The chords of the keepout arc (radius 50 mil, width 6 mil) enclose its copper.
        // The reader subtracts the sheet origin (0.5 in, 10 mm) from the centre (700 mil, 700 mil).
        const Vec2 arc_center{(700.0 - 500.0) * 25.4, 700.0 * 25.4 - 10000.0};
        for (int i = 0; i <= 900; ++i) {
            const double angle = i * 0.1 * 3.14159265358979323846 / 180.0;
            const double radius = 53.0 * 25.4;
            const Vec2 p{arc_center.x + radius * std::cos(angle), arc_center.y + radius * std::sin(angle)};
            CAPTURE(i);
            CHECK(std::any_of(inp.board.keepouts.begin(), inp.board.keepouts.end(), [&](const Keepout& k) {
                return k.name == "Altium keepout arc" && dist_point_shape(p, k.shape) <= 0.001;
            }));
        }

        // Binary FullStack subrecord 5 (32x9 bytes) + square hole + vertical oval pad
        PadSpec fs_pad;
        fs_pad.name = "FS"; fs_pad.layer = 74; fs_pad.net_idx = 0; fs_pad.comp_idx = 0;
        fs_pad.x_mil = 650; fs_pad.y_mil = 600; fs_pad.top_x_mil = 30; fs_pad.top_y_mil = 50;
        fs_pad.hole_mil = 16; fs_pad.top_shape = 1; fs_pad.mode = 2; fs_pad.hole_type = 1;
        std::string bin_sub5;
        for (int li = 0; li < 32; ++li) {
            put_i32(bin_sub5, li == 0 ? mil_to_internal(32.0) : 0);
            put_i32(bin_sub5, li == 0 ? mil_to_internal(52.0) : 0);
            put_u8(bin_sub5, 1u);
        }
        fs_pad.sub5 = bin_sub5;
        st["Pads6/Header"] = u32_header(1);
        st["Pads6/Data"] = encode_pad(fs_pad);
        st.erase("ShapeBasedRegions6/Data");
        const BoardInput fs_inp = read_altium_input(build_cfb(st), "fs.PcbDoc");
        CHECK(fs_inp.board.pads.size() == 1u);
        CHECK(fs_inp.board.pad_clearances.size() == 1u);
    }

    SECTION("standalone PrjPcb [Variation] sections, parameter-only overrides, empty project and path edge cases") {
        const std::string valid_pcb = build_cfb(make_reference_pcbdoc_streams({}));
        const std::string prj =
            "[Design]\nVersion=1.0\n"
            "[Document1]\nDocumentPath=sub/board.PcbDoc\n"
            "[ProjectVariant1]\nDescription=StandaloneVar\nUniqueID=V-ST\n"
            "ParamVariation1=Designator=U1|ParameterName=Note|VariantValue=Populated|\n"
            "[Variation1]\nDesignator=R1\nUniqueID=COMP-R1\nKind=1\nAlternatePart=NONE\nParam_Value=DNP\n";
        const BoardInput bi = read_altium_project_input(
            prj, "st.PrjPcb", {{"sub/board.PcbDoc", valid_pcb}}, {"", "V-ST", {}});
        const auto& ab = std::get<AltiumBoard>(bi.records);
        CHECK(ab.selected_variant == "StandaloneVar");
        for (const auto& c : ab.components) {
            if (c.designator == "R1") {
                CHECK_FALSE(c.fitted);
                CHECK(c.properties.at("VALUE") == "DNP");
            }
            if (c.designator == "U1") {
                CHECK(c.properties.at("NOTE") == "Populated");
            }
        }
        // Empty project (no .PcbDoc) and missing file in project map
        CHECK_THROWS_WITH(read_altium_project_input("[Design]\nVersion=1.0\n", "empty.PrjPcb", {}, {}),
                          ContainsSubstring("input.project"));
        CHECK_THROWS_WITH(read_altium_project_input(prj, "st.PrjPcb", {}, {}),
                          ContainsSubstring("input.project"));
        // Path edge cases: empty, NUL, dot-only
        CHECK_THROWS_WITH(validate_altium_relative_path(""), ContainsSubstring("input.path"));
        CHECK_THROWS_WITH(validate_altium_relative_path(std::string("a\0b", 3)), ContainsSubstring("input.path"));
        CHECK_THROWS_WITH(validate_altium_relative_path("./."), ContainsSubstring("input.path"));
    }

    SECTION("CFB DIFAT, MiniFAT cycle, header count mismatch, duplicate net/layer and unsupported rule kinds") {
        auto st = make_reference_pcbdoc_streams({});
        // Header count mismatch
        auto bad_hdr = st;
        bad_hdr["Nets6/Header"] = u32_header(99);
        CHECK_THROWS_WITH(read_altium_input(build_cfb(bad_hdr), "bad_cnt.PcbDoc"), ContainsSubstring("input.size"));

        // Duplicate net, duplicate copper layer, MultiLayer zero-hole pad, invalid via span, unsupported rule kinds
        auto diag_st = st;
        diag_st["Board6/Data"] = pipe_record(
            "|ORIGINX=0mil|ORIGINY=0mil|VX0=0mil|VY0=0mil|VX1=500mil|VY1=0mil|VX2=500mil|VY2=500mil"
            "|STACKPLY0_NAME=TopLayer|STACKPLY0_TYPE=Copper|STACKPLY1_NAME=TopLayer|STACKPLY1_TYPE=Copper|");
        diag_st["Nets6/Header"] = u32_header(2);
        diag_st["Nets6/Data"] = pipe_record("|NAME=DUP|") + pipe_record("|NAME=DUP|");
        PadSpec bad_pad;
        bad_pad.name = "1"; bad_pad.layer = 74; bad_pad.net_idx = 5; bad_pad.hole_mil = 0.0;
        diag_st["Pads6/Header"] = u32_header(1);
        diag_st["Pads6/Data"] = encode_pad(bad_pad);
        diag_st.erase("UniqueIDPrimitiveInformation/Data");
        diag_st["ShapeBasedRegions6/Data"] = pipe_record("|PADINDEX=99|LAYER=TopLayer|VX0=0mil|VY0=0mil|");
        diag_st["Vias6/Header"] = u32_header(1);
        diag_st["Vias6/Data"] = encode_via(0x0004u, 0, 100.0, 100.0, 10.0, 20.0, 1u, 1u);
        diag_st["Rules6/Header"] = u32_header(4);
        diag_st["Rules6/Data"] =
            pipe_record("|NAME=PairClr|RULEKIND=Clearance|ENABLED=TRUE|PRIORITY=1|SCOPE1EXPRESSION=InNet('DUP')|SCOPE2EXPRESSION=InNet('DUP')|GAP=6mil|") +
            pipe_record("|NAME=BadWid|RULEKIND=Width|ENABLED=TRUE|PRIORITY=1|SCOPE1EXPRESSION=OnLayer('TopLayer')|MINLIMIT=10mil|PREFLIMIT=8mil|") +
            pipe_record("|NAME=BadVia|RULEKIND=RoutingViaStyle|ENABLED=TRUE|PRIORITY=1|SCOPE1EXPRESSION=All|WIDTH=10mil|HOLEWIDTH=12mil|") +
            pipe_record("|NAME=ShortOk|RULEKIND=ShortCircuit|ENABLED=TRUE|PRIORITY=1|SCOPE1EXPRESSION=All|SCOPE2EXPRESSION=All|");
        diag_st.erase("Tracks6/Header"); diag_st.erase("Tracks6/Data");
        diag_st.erase("Arcs6/Header"); diag_st.erase("Arcs6/Data");
        diag_st.erase("Polygons6/Header"); diag_st.erase("Polygons6/Data");
        diag_st.erase("Regions6/Header"); diag_st.erase("Regions6/Data");
        const BoardInput diag = read_altium_input(build_cfb(diag_st), "diag.PcbDoc");
        CHECK(eligibility(*diag.board.input, Op::Inspect).allowed());
        const auto rel = eligibility(*diag.board.input, Op::Route);
        CHECK_FALSE(rel.allowed());
        CHECK(std::any_of(rel.reasons.begin(), rel.reasons.end(), [](const InputIssue& i) { return i.fact == F::Layers; }));
        CHECK(std::any_of(rel.reasons.begin(), rel.reasons.end(), [](const InputIssue& i) { return i.fact == F::Nets; }));
        CHECK(std::any_of(rel.reasons.begin(), rel.reasons.end(), [](const InputIssue& i) { return i.fact == F::Spans; }));
        CHECK(std::any_of(rel.reasons.begin(), rel.reasons.end(), [](const InputIssue& i) { return i.fact == F::Rules; }));

        // CFB MiniFAT cycle & bad byte order / version / Root Entry / cyclic DIFAT
        std::string cfb = build_cfb(st, /*use_minifat=*/true, /*major_version=*/3u);
        {
            std::string bad_bo = cfb;
            bad_bo[28] = 0x00;
            CHECK_THROWS_WITH(read_altium_cfb(bad_bo), ContainsSubstring("input.geometry"));
        }
        {
            std::string bad_ver = cfb;
            bad_ver[26] = 5;
            CHECK_THROWS_WITH(read_altium_cfb(bad_ver), ContainsSubstring("input.geometry"));
        }
        {
            // Point first_difat_sector to a sector that points back to itself -> cyclic DIFAT
            std::string cyc_difat = cfb;
            const std::uint32_t difat_sec = static_cast<std::uint32_t>((cyc_difat.size() - 512u) / 512u);
            std::string dsec(512u, '\xFF');
            set_u32(dsec, 508u, difat_sec);  // next DIFAT -> self
            cyc_difat += dsec;
            set_u32(cyc_difat, 68u, difat_sec);
            set_u32(cyc_difat, 72u, 1u);
            CHECK_THROWS_WITH(read_altium_cfb(cyc_difat), ContainsSubstring("input.cycle"));
        }
        {
            // Corrupt MiniFAT entry 0 -> 0 -> cyclic MiniFAT
            std::string cyc_mf = cfb;
            const std::uint32_t first_mf =
                static_cast<std::uint8_t>(cyc_mf[60]) |
                (static_cast<std::uint32_t>(static_cast<std::uint8_t>(cyc_mf[61])) << 8u) |
                (static_cast<std::uint32_t>(static_cast<std::uint8_t>(cyc_mf[62])) << 16u) |
                (static_cast<std::uint32_t>(static_cast<std::uint8_t>(cyc_mf[63])) << 24u);
            set_u32(cyc_mf, 512u + static_cast<std::size_t>(first_mf) * 512u, 0u);
            CHECK_THROWS_WITH(read_altium_cfb(cyc_mf), ContainsSubstring("input.cycle"));
        }
    }
}

TEST_CASE("altium reader: fuzz regressions and refusal codes (item 314)", "[altium][fuzz]") {
    std::map<std::string, std::string> base;
    base["FileHeader"] = file_header_stream();
    base["Board6/Data"] = pipe_record(
        "|ORIGINX=0mil|ORIGINY=0mil|VX0=0mil|VY0=0mil|VX1=500mil|VY1=0mil|VX2=500mil|VY2=500mil"
        "|STACKPLY0_NAME=TopLayer|STACKPLY0_TYPE=Copper|STACKPLY1_NAME=BottomLayer|STACKPLY1_TYPE=Copper|");
    base["Nets6/Header"] = u32_header(1);
    base["Nets6/Data"] = pipe_record("|NAME=SIG1|");
    base["Rules6/Header"] = u32_header(2);
    base["Rules6/Data"] =
        pipe_record("|NAME=C|RULEKIND=Clearance|ENABLED=TRUE|PRIORITY=1|SCOPE1EXPRESSION=All|SCOPE2EXPRESSION=All|GAP=6mil|") +
        pipe_record("|NAME=W|RULEKIND=Width|ENABLED=TRUE|PRIORITY=1|SCOPE1EXPRESSION=All|PREFLIMIT=8mil|");

    SECTION("huge finite arc angles terminate in O(1) without infinite loop") {
        auto st = base;
        st["Arcs6/Header"] = u32_header(1);
        st["Arcs6/Data"] = encode_arc(1u, 0x0004u, 0, 100.0, 100.0, 50.0, 1e200, -1e200, 10.0);
        const BoardInput bi = read_altium_input(build_cfb(st), "huge_arc_angle.PcbDoc");
        REQUIRE(bi.board.input.has_value());
        CHECK(bi.board.fixed_wires.size() == 1);
    }

    SECTION("pipe Pads6 missing X or Y refuses with input.geometry code") {
        auto st = base;
        st["Pads6/Header"] = u32_header(1);
        st["Pads6/Data"] = pipe_record("|NAME=1|LAYER=TopLayer|XSIZE=20mil|YSIZE=20mil|");
        CHECK_THROWS_WITH(read_altium_input(build_cfb(st), "missing_xy.PcbDoc"),
                          ContainsSubstring("input.geometry"));
    }

    SECTION("FullStack Pads6 sub5 missing XSIZE or YSIZE refuses with input.geometry code") {
        auto st = base;
        PadSpec ps;
        ps.name = "1";
        ps.layer = 74;
        ps.mode = 2;  // FullStack
        ps.hole_mil = 12.0;
        ps.sub5 = "|L0_LAYER=TopLayer|";
        st["Pads6/Header"] = u32_header(1);
        st["Pads6/Data"] = encode_pad(ps);
        CHECK_THROWS_WITH(read_altium_input(build_cfb(st), "missing_fs_size.PcbDoc"),
                          ContainsSubstring("input.geometry"));
    }

    SECTION("Arcs6 center exceeding range after origin subtraction refuses with input.geometry") {
        auto st = base;
        st["Board6/Data"] = pipe_record(
            "|ORIGINX=-900000000um|ORIGINY=0um|VX0=0mil|VY0=0mil|VX1=500mil|VY1=0mil|VX2=500mil|VY2=500mil"
            "|STACKPLY0_NAME=TopLayer|STACKPLY0_TYPE=Copper|");
        st["Arcs6/Header"] = u32_header(1);
        st["Arcs6/Data"] = encode_arc(1u, 0x0004u, 0, 5000000.0, 0.0, 50.0, 0.0, 90.0, 10.0);
        CHECK_THROWS_WITH(read_altium_input(build_cfb(st), "arc_origin_overflow.PcbDoc"),
                          ContainsSubstring("input.geometry"));
    }

    SECTION("saved fuzz regression fixture replays without hanging") {
        const std::filesystem::path repro =
            std::filesystem::path(KR_SOURCE_DIR) / "fuzz" / "regressions" / "altium-arc-huge-angle.PcbDoc";
        std::ifstream ifs(repro, std::ios::binary);
        REQUIRE(ifs.good());
        const std::string bytes((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        try {
            const BoardInput bi = read_altium_input(bytes, repro.string());
            CHECK(bi.board.input.has_value());
        } catch (const std::exception& e) {
            const std::string_view msg(e.what());
            CHECK((msg.starts_with("input.") || msg.starts_with("preflight.")));
        }
    }
}
