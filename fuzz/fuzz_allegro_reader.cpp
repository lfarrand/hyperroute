// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Structure-aware libFuzzer harness for the Cadence Allegro binary .brd and Extracta reader (plan item 314).
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "kr/allegro_reader.hpp"
#include "kr/board_input.hpp"

extern "C" size_t LLVMFuzzerMutate(uint8_t* data, size_t size, size_t max_size);

namespace {
using namespace kr;

constexpr std::size_t kMaxFuzzInputBytes = 262144;

bool has_refusal_code(std::string_view msg) {
    return msg.starts_with("input.") || msg.starts_with("preflight.");
}

std::uint32_t rd_u32(const uint8_t* p, bool be) {
    if (be) {
        return (static_cast<std::uint32_t>(p[0]) << 24u) | (static_cast<std::uint32_t>(p[1]) << 16u) |
               (static_cast<std::uint32_t>(p[2]) << 8u) | static_cast<std::uint32_t>(p[3]);
    }
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8u) |
           (static_cast<std::uint32_t>(p[2]) << 16u) | (static_cast<std::uint32_t>(p[3]) << 24u);
}

std::uint16_t rd_u16(const uint8_t* p, bool be) {
    if (be) return static_cast<std::uint16_t>((static_cast<std::uint16_t>(p[0]) << 8u) | p[1]);
    return static_cast<std::uint16_t>(p[0] | (static_cast<std::uint16_t>(p[1]) << 8u));
}

void put_u8(std::string& dst, std::uint8_t v) { dst.push_back(static_cast<char>(v)); }
void put_u16(std::string& dst, std::uint16_t v, bool be) {
    if (be) {
        dst.push_back(static_cast<char>((v >> 8u) & 0xFFu));
        dst.push_back(static_cast<char>(v & 0xFFu));
    } else {
        dst.push_back(static_cast<char>(v & 0xFFu));
        dst.push_back(static_cast<char>((v >> 8u) & 0xFFu));
    }
}
void put_u32(std::string& dst, std::uint32_t v, bool be) {
    if (be) {
        dst.push_back(static_cast<char>((v >> 24u) & 0xFFu));
        dst.push_back(static_cast<char>((v >> 16u) & 0xFFu));
        dst.push_back(static_cast<char>((v >> 8u) & 0xFFu));
        dst.push_back(static_cast<char>(v & 0xFFu));
    } else {
        dst.push_back(static_cast<char>(v & 0xFFu));
        dst.push_back(static_cast<char>((v >> 8u) & 0xFFu));
        dst.push_back(static_cast<char>((v >> 16u) & 0xFFu));
        dst.push_back(static_cast<char>((v >> 24u) & 0xFFu));
    }
}
void put_i32(std::string& dst, std::int32_t v, bool be) { put_u32(dst, static_cast<std::uint32_t>(v), be); }
void put_i64(std::string& dst, std::int64_t v, bool be) {
    const auto u = static_cast<std::uint64_t>(v);
    if (be) {
        put_u32(dst, static_cast<std::uint32_t>(u >> 32u), true);
        put_u32(dst, static_cast<std::uint32_t>(u & 0xFFFFFFFFu), true);
    } else {
        put_u32(dst, static_cast<std::uint32_t>(u & 0xFFFFFFFFu), false);
        put_u32(dst, static_cast<std::uint32_t>(u >> 32u), false);
    }
}

struct AllegroContainer {
    bool big_endian = false;
    std::uint32_t magic = 0x00140E00u;
    std::uint32_t container_sig = kAllegroContainerSignature;
    std::uint16_t format_minor = kAllegroFormatMinor;
    std::uint8_t unit_code = static_cast<std::uint8_t>(AllegroUnit::Mm);
    std::uint8_t accuracy = 4;
    std::uint32_t design_flags = 0;
    std::int64_t origin_x_dbu = 0;
    std::int64_t origin_y_dbu = 0;
    std::uint32_t design_name_str = 0;
    std::uint32_t banner_str = 0;
    std::array<std::uint32_t, 10> heads{};
    std::string strings;
    struct Rec {
        std::uint32_t id = 0;
        std::uint16_t type = 0;
        std::uint16_t flags = 0;
        std::string payload;
    };
    std::vector<Rec> records;
};

bool unpack_allegro(const uint8_t* data, size_t size, AllegroContainer& out) {
    if (size < kAllegroHeaderBytes) return false;
    std::uint32_t rev = 0;
    bool be = false;
    if (detect_brd_dialect(std::string_view(reinterpret_cast<const char*>(data), size), &rev, &be) !=
        BrdDialect::AllegroBinary) {
        return false;
    }
    const std::uint32_t sig = rd_u32(data + 4, be);
    if (sig != kAllegroContainerSignature) return false;

    out.big_endian = be;
    out.magic = rd_u32(data + 0, be);
    out.container_sig = sig;
    out.format_minor = rd_u16(data + 8, be);
    out.unit_code = data[10];
    out.accuracy = data[11];
    out.design_flags = rd_u32(data + 12, be);
    const std::uint64_t ox_a = rd_u32(data + 16, be);
    const std::uint64_t ox_b = rd_u32(data + 20, be);
    const std::uint64_t oy_a = rd_u32(data + 24, be);
    const std::uint64_t oy_b = rd_u32(data + 28, be);
    out.origin_x_dbu = static_cast<std::int64_t>(be ? ((ox_a << 32u) | ox_b) : (ox_a | (ox_b << 32u)));
    out.origin_y_dbu = static_cast<std::int64_t>(be ? ((oy_a << 32u) | oy_b) : (oy_a | (oy_b << 32u)));
    out.design_name_str = rd_u32(data + 32, be);
    out.banner_str = rd_u32(data + 36, be);
    const std::uint32_t str_off = rd_u32(data + 40, be);
    const std::uint32_t str_sz = rd_u32(data + 44, be);
    const std::uint32_t dir_off = rd_u32(data + 48, be);
    const std::uint32_t dir_cnt = rd_u32(data + 52, be);
    const std::uint32_t data_off = rd_u32(data + 56, be);
    const std::uint32_t data_sz = rd_u32(data + 60, be);
    for (std::size_t i = 0; i < 10; ++i) out.heads[i] = rd_u32(data + 64 + i * 4u, be);

    if (dir_cnt > 4096u || str_off > size || str_sz > size - str_off || dir_off > size ||
        static_cast<std::size_t>(dir_cnt) * 16u > size - dir_off || data_off > size || data_sz > size - data_off) {
        return false;
    }

    out.strings.assign(reinterpret_cast<const char*>(data + str_off), str_sz);
    if (out.strings.empty()) out.strings.push_back('\0');
    out.records.clear();
    out.records.reserve(dir_cnt);
    for (std::uint32_t i = 0; i < dir_cnt; ++i) {
        const uint8_t* ent = data + dir_off + static_cast<std::size_t>(i) * 16u;
        AllegroContainer::Rec r;
        r.id = rd_u32(ent + 0, be);
        r.type = rd_u16(ent + 4, be);
        r.flags = rd_u16(ent + 6, be);
        const std::uint32_t poff = rd_u32(ent + 8, be);
        const std::uint32_t psz = rd_u32(ent + 12, be);
        if (poff > data_sz || psz > data_sz - poff) return false;
        r.payload.assign(reinterpret_cast<const char*>(data + data_off + poff), psz);
        out.records.push_back(std::move(r));
    }
    return true;
}

std::string pack_allegro(const AllegroContainer& c, bool corrupt_size = false) {
    const bool be = c.big_endian;
    std::string dir_blob;
    std::string data_blob;
    dir_blob.reserve(c.records.size() * 16u);
    for (const auto& r : c.records) {
        const std::uint32_t off = static_cast<std::uint32_t>(data_blob.size());
        const std::uint32_t sz = static_cast<std::uint32_t>(r.payload.size());
        data_blob.append(r.payload);
        put_u32(dir_blob, r.id, be);
        put_u16(dir_blob, r.type, be);
        put_u16(dir_blob, r.flags, be);
        put_u32(dir_blob, off, be);
        put_u32(dir_blob, sz, be);
    }

    const std::uint32_t str_off = static_cast<std::uint32_t>(kAllegroHeaderBytes);
    const std::uint32_t str_sz = static_cast<std::uint32_t>(c.strings.size());
    const std::uint32_t dir_off = str_off + str_sz;
    const std::uint32_t dir_cnt = static_cast<std::uint32_t>(c.records.size());
    const std::uint32_t data_off = dir_off + static_cast<std::uint32_t>(dir_blob.size());
    const std::uint32_t data_sz = static_cast<std::uint32_t>(data_blob.size());
    const std::uint32_t total_sz = data_off + data_sz;

    std::string hdr;
    hdr.reserve(kAllegroHeaderBytes);
    put_u32(hdr, c.magic, be);
    put_u32(hdr, c.container_sig, be);
    put_u16(hdr, c.format_minor, be);
    put_u8(hdr, c.unit_code);
    put_u8(hdr, c.accuracy);
    put_u32(hdr, c.design_flags, be);
    put_i64(hdr, c.origin_x_dbu, be);
    put_i64(hdr, c.origin_y_dbu, be);
    put_u32(hdr, c.design_name_str, be);
    put_u32(hdr, c.banner_str, be);
    put_u32(hdr, str_off, be);
    put_u32(hdr, str_sz, be);
    put_u32(hdr, dir_off, be);
    put_u32(hdr, dir_cnt, be);
    put_u32(hdr, data_off, be);
    put_u32(hdr, data_sz, be);
    for (std::uint32_t h : c.heads) put_u32(hdr, h, be);
    put_u32(hdr, corrupt_size ? (total_sz + 17u) : total_sz, be);
    put_u32(hdr, 0u, be);

    std::string out;
    out.reserve(total_sz);
    out += hdr;
    out += c.strings;
    out += dir_blob;
    out += data_blob;
    return out;
}

std::uint32_t add_string(AllegroContainer& c, const std::string& s) {
    const std::uint32_t off = static_cast<std::uint32_t>(c.strings.size());
    c.strings += s;
    c.strings.push_back('\0');
    return off;
}

std::uint32_t next_free_id(const AllegroContainer& c) {
    std::uint32_t m = 0;
    for (const auto& r : c.records) m = std::max(m, r.id);
    return m + 1u;
}

void mutate_container(AllegroContainer& c, std::mt19937& rng) {
    const bool be = c.big_endian;
    const unsigned op = rng() % 8;

    if (op == 0 && !c.records.empty()) {
        // Mutate bytes inside a record payload (preserving next_id 80% of the time).
        auto& r = c.records[rng() % c.records.size()];
        if (r.payload.size() > 4 && (rng() % 5) != 0) {
            const std::size_t tail_sz = r.payload.size() - 4u;
            std::vector<uint8_t> buf(r.payload.begin() + 4, r.payload.end());
            const std::size_t cap = std::min<std::size_t>(4096u, tail_sz + 64u);
            buf.resize(cap);
            const std::size_t new_tail = LLVMFuzzerMutate(buf.data(), tail_sz, cap);
            r.payload.resize(4u);
            r.payload.append(reinterpret_cast<const char*>(buf.data()), new_tail);
        } else if (!r.payload.empty()) {
            const std::size_t idx = rng() % r.payload.size();
            r.payload[idx] = static_cast<char>(rng() & 0xFFu);
        }
        if ((rng() % 4) == 0) r.flags ^= static_cast<std::uint16_t>(1u << (rng() % 8));
    } else if (op == 1) {
        // Mutate header fields (revision, unit, accuracy, flags, origin).
        const unsigned f = rng() % 5;
        if (f == 0) {
            const auto& revs = supported_allegro_revisions();
            if ((rng() % 5) == 0) {
                c.magic = 0x00150000u + (rng() % 16u);  // unsupported family revision
            } else {
                c.magic = revs[rng() % revs.size()].magic;
            }
        } else if (f == 1) {
            c.unit_code = static_cast<std::uint8_t>(rng() % 7);
            c.accuracy = static_cast<std::uint8_t>(rng() % 8);
        } else if (f == 2) {
            c.design_flags ^= static_cast<std::uint32_t>(1u << (rng() % 3));
        } else if (f == 3) {
            c.origin_x_dbu = static_cast<std::int64_t>(static_cast<int>(rng() % 200000) - 100000);
            c.origin_y_dbu = static_cast<std::int64_t>(static_cast<int>(rng() % 200000) - 100000);
        } else {
            // Flip endianness on the container header/directory (payload bytes stay mutated).
            c.big_endian = !c.big_endian;
        }
    } else if (op == 2 && c.records.size() < 256) {
        // Prepend a valid synthetic record into one of the root lists.
        const std::uint32_t id = next_free_id(c);
        const unsigned kind = rng() % 5;
        std::string p;
        if (kind == 0) {
            // LayerPly
            put_u32(p, c.heads[0], be);
            put_u32(p, add_string(c, "LYR_" + std::to_string(id)), be);
            put_u8(p, static_cast<std::uint8_t>(rng() % 5));
            put_u8(p, 0);
            put_u8(p, 0);
            put_u8(p, 0);
            put_i64(p, 350, be);
            put_u32(p, 4200, be);
            put_u32(p, 58000, be);
            put_u32(p, add_string(c, "COPPER"), be);
            c.records.push_back({id, static_cast<std::uint16_t>(AllegroRecordType::LayerPly), 0, std::move(p)});
            c.heads[0] = id;
        } else if (kind == 1) {
            // ConstraintSet
            put_u32(p, c.heads[5], be);
            put_u8(p, static_cast<std::uint8_t>(rng() % 5));
            put_u8(p, 0);
            put_u8(p, 0);
            put_u8(p, 0);
            put_u32(p, add_string(c, "CS_" + std::to_string(id)), be);
            put_u32(p, add_string(c, "DEFAULT"), be);
            put_i64(p, 2000, be);
            put_i64(p, 2500, be);
            put_i64(p, 1500, be);
            put_i64(p, 3000, be);
            put_u32(p, add_string(c, "ext.dcfx"), be);
            c.records.push_back({id, static_cast<std::uint16_t>(AllegroRecordType::ConstraintSet),
                                 static_cast<std::uint16_t>((rng() % 2) ? kAllegroFlagUnsupportedRule : 0),
                                 std::move(p)});
            c.heads[5] = id;
        } else if (kind == 2) {
            // Property
            static constexpr std::array<const char*, 4> kPropKeys = {"FIXED", "DNP", "DCFX_EXTERNAL", "NOTE"};
            put_u32(p, c.heads[9], be);
            put_u32(p, add_string(c, kPropKeys[rng() % kPropKeys.size()]), be);
            put_u32(p, add_string(c, "YES"), be);
            c.records.push_back({id, static_cast<std::uint16_t>(AllegroRecordType::Property), 0, std::move(p)});
            c.heads[9] = id;
        } else if (kind == 3) {
            // Shape with 4 vertices (outline, copper, keepout, or cutout)
            put_u32(p, c.heads[6], be);
            put_u8(p, static_cast<std::uint8_t>(rng() % 9));
            put_u8(p, 0);
            put_u8(p, 0);
            put_u8(p, 0);
            put_i32(p, static_cast<std::int32_t>(static_cast<int>(rng() % 5) - 1), be);
            put_u32(p, c.heads[4], be);  // net_id (0 or head_net)
            put_i64(p, 2000, be);
            put_u32(p, 0u, be);  // first_void
            put_u32(p, 4u, be);  // vcount
            const std::int64_t pts[4][2] = {{0, 0}, {100000, 0}, {100000, 100000}, {0, 100000}};
            for (const auto& pt : pts) {
                put_i64(p, pt[0], be);
                put_i64(p, pt[1], be);
            }
            c.records.push_back({id, static_cast<std::uint16_t>(AllegroRecordType::Shape),
                                 static_cast<std::uint16_t>((rng() % 3 == 0) ? kAllegroFlagUnfilled : 0),
                                 std::move(p)});
            c.heads[6] = id;
        } else {
            // Cline + ArcSeg
            const std::uint32_t seg_id = id + 1u;
            std::string sp;
            put_u32(sp, 0u, be);
            put_i32(sp, 0, be);
            put_i64(sp, 2000, be);
            put_i64(sp, 10000, be);
            put_i64(sp, 10000, be);
            put_i64(sp, 20000, be);
            put_i64(sp, 20000, be);
            put_i64(sp, 10000, be);
            put_i64(sp, 20000, be);
            c.records.push_back({seg_id, static_cast<std::uint16_t>(AllegroRecordType::ArcSeg),
                                 static_cast<std::uint16_t>((rng() % 2) ? kAllegroFlagClockwise : 0),
                                 std::move(sp)});
            put_u32(p, c.heads[7], be);
            put_u32(p, c.heads[4], be);
            put_u32(p, seg_id, be);
            put_u32(p, 0u, be);
            c.records.push_back({id, static_cast<std::uint16_t>(AllegroRecordType::Cline), 0, std::move(p)});
            c.heads[7] = id;
        }
    } else if (op == 3 && !c.records.empty()) {
        // Introduce a cycle or dangling pointer to exercise check_input_references.
        auto& r = c.records[rng() % c.records.size()];
        if (r.payload.size() >= 4) {
            const std::uint32_t target = (rng() % 2 == 0) ? r.id : 999999u;
            std::string tmp;
            put_u32(tmp, target, be);
            std::memcpy(r.payload.data(), tmp.data(), 4u);
        }
    } else if (op == 4 && !c.records.empty()) {
        // Change a record's raw_type to test type mismatch / unsupported record refusals.
        auto& r = c.records[rng() % c.records.size()];
        r.type = static_cast<std::uint16_t>(rng() % 64u);
    } else if (op == 5 && !c.strings.empty()) {
        // Mutate the string table (including removing NUL terminator occasionally).
        const std::size_t idx = rng() % c.strings.size();
        c.strings[idx] = static_cast<char>((rng() % 95) + 32);
    } else if (op == 6 && !c.records.empty()) {
        // Truncate a record's payload to test BinCursor truncation refusal.
        auto& r = c.records[rng() % c.records.size()];
        if (!r.payload.empty()) r.payload.resize(rng() % r.payload.size());
    } else if (!c.records.empty()) {
        // Swap two root head pointers to exercise wrong-root-type refusal.
        const std::size_t a = rng() % c.heads.size();
        const std::size_t b = rng() % c.heads.size();
        std::swap(c.heads[a], c.heads[b]);
    }
}

// Build one minimal valid native AllegroInput once for Extracta supplement fuzzing.
const AllegroInput& cached_base_allegro() {
    static const AllegroInput kBase = [] {
        AllegroContainer c;
        c.design_name_str = add_string(c, "fuzz_base");
        c.banner_str = add_string(c, "Cadence Allegro PCB Designer 17.4");
        // One copper ply "TOP"
        std::string p;
        put_u32(p, 0u, false);
        put_u32(p, add_string(c, "TOP"), false);
        put_u8(p, static_cast<std::uint8_t>(AllegroPlyKind::Conductor));
        put_u8(p, 0);
        put_u8(p, 0);
        put_u8(p, 0);
        put_i64(p, 350, false);
        put_u32(p, 0, false);
        put_u32(p, 58000, false);
        put_u32(p, add_string(c, "COPPER"), false);
        c.records.push_back({1u, static_cast<std::uint16_t>(AllegroRecordType::LayerPly), 0, std::move(p)});
        c.heads[0] = 1u;
        // One net "SIG_A"
        std::string np;
        put_u32(np, 0u, false);
        put_u32(np, add_string(c, "SIG_A"), false);
        put_u32(np, add_string(c, "DEFAULT"), false);
        put_u32(np, 0u, false);
        put_u32(np, 0u, false);
        put_u32(np, 0u, false);
        c.records.push_back({2u, static_cast<std::uint16_t>(AllegroRecordType::Net), 0, std::move(np)});
        c.heads[4] = 2u;
        const std::string blob = pack_allegro(c);
        return read_allegro_input(blob, "base.brd");
    }();
    return kBase;
}

}  // namespace

extern "C" size_t LLVMFuzzerCustomMutator(uint8_t* data, size_t size, size_t max_size,
                                          unsigned int seed) {
    if (max_size == 0) return 0;
    std::mt19937 rng(seed);
    if (size == 0 || (rng() % 100) < 15) {
        return LLVMFuzzerMutate(data, size, max_size);
    }

    AllegroContainer c;
    if (unpack_allegro(data, size, c)) {
        const unsigned rounds = 1 + (rng() % 3);
        for (unsigned r = 0; r < rounds; ++r) mutate_container(c, rng);
        const std::string packed = pack_allegro(c, (rng() % 15) == 0);
        if (!packed.empty() && packed.size() <= max_size) {
            std::memcpy(data, packed.data(), packed.size());
            return packed.size();
        }
        return LLVMFuzzerMutate(data, size, max_size);
    }

    // Structured Extracta text mutation if text starts with J!/A!/S!.
    const std::string_view sv(reinterpret_cast<const char*>(data), size);
    if (sv.starts_with("J!") || sv.starts_with("A!") || sv.starts_with("S!")) {
        static constexpr std::array<const char*, 6> kExtLines = {
            "\nA!LAYER_SUBCLASS!LAYER_TYPE!LAYER_THICKNESS!LAYER_MATERIAL!\nS!TOP!CONDUCTOR!0.035!COPPER!\n",
            "\nA!NET_NAME!MIN_LINE_WIDTH!MIN_CLEARANCE!\nS!SIG_A!0.25!0.20!\n",
            "\nA!REFDES!PACKAGE!VALUE!FITTED!\nS!U1!QFN!10k!YES!\n",
            "\nA!REFDES!PIN_NUMBER!NET_NAME!\nS!U1!1!SIG_A!\n",
            "\nA!PADSTACK_NAME!DRILL_DIAMETER!START_LAYER!END_LAYER!\nS!VIA1!0.3!TOP!BOTTOM!\n",
            "\nJ!fuzz.brd!2026-12-25!mm!4!\n",
        };
        std::string s(sv);
        s += kExtLines[rng() % kExtLines.size()];
        if (s.size() <= max_size) {
            std::memcpy(data, s.data(), s.size());
            return s.size();
        }
    }
    return LLVMFuzzerMutate(data, size, max_size);
}

extern "C" size_t LLVMFuzzerCustomCrossOver(const uint8_t* data1, size_t size1,
                                            const uint8_t* data2, size_t size2, uint8_t* out,
                                            size_t max_out_size, unsigned int seed) {
    if (max_out_size == 0 || size1 == 0) return 0;
    std::mt19937 rng(seed);
    AllegroContainer c1, c2;
    if (unpack_allegro(data1, size1, c1) && unpack_allegro(data2, size2, c2) &&
        c1.big_endian == c2.big_endian && !c2.records.empty()) {
        // Splice a string and a record payload from c2 into c1.
        const auto& src = c2.records[rng() % c2.records.size()];
        if (!c1.records.empty()) {
            auto& dst = c1.records[rng() % c1.records.size()];
            if (dst.type == src.type && dst.payload.size() >= 4 && src.payload.size() >= 4) {
                dst.payload.replace(4, std::string::npos, src.payload, 4, std::string::npos);
            }
        }
        const std::string packed = pack_allegro(c1);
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

    const BrdDialect dialect = detect_brd_dialect(sv);
    InputBudget budget;
    budget.bytes = 16u << 20;
    budget.members = 4096;
    budget.primitives = 100000;

    // read_allegro_input must NEVER throw an uncaught exception; every refusal goes via board.input.
    AllegroInput res;
    try {
        res = read_allegro_input(sv, "fuzz.brd", budget);
    } catch (const std::exception& e) {
        std::cerr << "Allegro reader threw uncaught exception: " << e.what() << '\n';
        std::abort();
    }

    if (!res.board.input) {
        std::cerr << "Allegro reader returned without board.input\n";
        std::abort();
    }
    for (InputOperation op : {InputOperation::Inspect, InputOperation::Connectivity,
                              InputOperation::Thermal, InputOperation::Route}) {
        const auto el = eligibility(*res.board.input, op);
        for (const auto& reason : el.reasons) {
            const char* code = refusal_code(reason.fact);
            if (!code || !has_refusal_code(code)) std::abort();
        }
    }
    if (res.board.layers.empty()) {
        const auto el = eligibility(*res.board.input, InputOperation::Route);
        if (el.allowed()) {
            std::cerr << "Allegro reader allowed routing with zero copper layers\n";
            std::abort();
        }
    }
    (void)res.reference_pads();

    if (dialect == BrdDialect::ExtractaText || dialect == BrdDialect::Unknown) {
        try {
            AllegroExtractaReport rep = parse_allegro_extracta(sv, "fuzz.extracta.txt");
            AllegroInput copy = cached_base_allegro();
            const auto srep = apply_allegro_extracta_supplement(copy, rep, "rules");
            for (const auto& conflict : srep.conflicts) {
                const char* code = refusal_code(conflict.fact);
                if (!code || !has_refusal_code(code)) std::abort();
            }
        } catch (const std::exception& e) {
            if (!has_refusal_code(e.what())) {
                std::cerr << "Allegro Extracta parser threw without refusal code: " << e.what() << '\n';
                std::abort();
            }
        }
    }
    return 0;
}
