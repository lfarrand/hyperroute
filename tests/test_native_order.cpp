// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "allegro_fixture_builder.hpp"
#include "kr/allegro_reader.hpp"
#include "kr/altium_reader.hpp"
#include "kr/cross_format.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"

using namespace kr;

namespace {

namespace fs = std::filesystem;

fs::path native_order_dir() { return fs::path(KR_SOURCE_DIR) / "tests" / "fixtures" / "native_order"; }

std::string slurp(const fs::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    REQUIRE(ifs.good());
    std::ostringstream ss;
    ss << ifs.rdbuf();
    return ss.str();
}

void write_bytes(const fs::path& p, std::string_view data) {
    fs::create_directories(p.parent_path());
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    REQUIRE(ofs.good());
    ofs.write(data.data(), static_cast<std::streamsize>(data.size()));
    REQUIRE(ofs.good());
}

struct ScopedTempDir {
    fs::path dir;
    explicit ScopedTempDir(const std::string& tag) {
        dir = fs::temp_directory_path() / ("kr_native_order_" + tag);
        std::error_code ec;
        fs::remove_all(dir, ec);
        fs::create_directories(dir);
    }
    ~ScopedTempDir() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

// Three deterministic permutations of size n: identity (0), reversed (1), and odd-then-even interleaved (2).
std::vector<std::size_t> make_order(std::size_t n, int variant) {
    std::vector<std::size_t> out(n);
    for (std::size_t i = 0; i < n; ++i) out[i] = i;
    if (variant == 1) {
        std::reverse(out.begin(), out.end());
    } else if (variant == 2 && n > 1) {
        out.clear();
        for (std::size_t i = 1; i < n; i += 2) out.push_back(i);
        for (std::size_t i = 0; i < n; i += 2) out.push_back(i);
    }
    return out;
}

// ---------------------------------------------------------------------------
// KiCad .kicad_pcb declaration-order permuter (nets, footprints, pads, segments, vias)
// ---------------------------------------------------------------------------

struct Span {
    std::size_t start = 0;
    std::size_t end = 0;
    std::string head;
};

std::vector<Span> top_level_children(std::string_view text, std::size_t open_pos) {
    std::vector<Span> out;
    const std::size_t n = text.size();
    int depth = 0;
    bool in_str = false;
    bool esc = false;
    std::size_t child_start = 0;
    for (std::size_t i = open_pos; i < n; ++i) {
        const char c = text[i];
        if (in_str) {
            if (esc) {
                esc = false;
            } else if (c == '\\') {
                esc = true;
            } else if (c == '"') {
                in_str = false;
            }
            continue;
        }
        if (c == '"') {
            in_str = true;
            continue;
        }
        if (c == '(') {
            ++depth;
            if (depth == 2) child_start = i;
        } else if (c == ')') {
            if (depth == 2) {
                std::size_t h = child_start + 1;
                while (h < i && (text[h] == ' ' || text[h] == '\t' || text[h] == '\r' || text[h] == '\n')) ++h;
                std::size_t he = h;
                while (he < i && text[he] != ' ' && text[he] != '\t' && text[he] != '\r' && text[he] != '\n' &&
                       text[he] != '(' && text[he] != ')') {
                    ++he;
                }
                out.push_back({child_start, i + 1, std::string(text.substr(h, he - h))});
            }
            --depth;
            if (depth == 0) break;
        }
    }
    return out;
}

std::string replace_spans_in_order(std::string_view text, const std::vector<Span>& spans, int variant) {
    if (spans.size() <= 1) return std::string(text);
    const auto order = make_order(spans.size(), variant);
    std::vector<std::string> pieces;
    pieces.reserve(spans.size());
    for (const auto& sp : spans) pieces.emplace_back(text.substr(sp.start, sp.end - sp.start));

    std::string out;
    out.reserve(text.size());
    std::size_t cursor = 0;
    for (std::size_t i = 0; i < spans.size(); ++i) {
        out.append(text.substr(cursor, spans[i].start - cursor));
        out.append(pieces[order[i]]);
        cursor = spans[i].end;
    }
    out.append(text.substr(cursor));
    return out;
}

std::string permute_kicad_text(std::string_view raw, int variant) {
    if (variant == 0) return std::string(raw);
    const std::size_t root = raw.find('(');
    REQUIRE(root != std::string_view::npos);
    const auto children = top_level_children(raw, root);

    // First permute pads inside each footprint.
    std::string text(raw);
    std::vector<Span> fps;
    for (const auto& ch : children) {
        if (ch.head == "footprint") fps.push_back(ch);
    }
    for (std::size_t k = fps.size(); k-- > 0;) {
        const auto& fp = fps[k];
        std::string fp_text = text.substr(fp.start, fp.end - fp.start);
        const auto fp_kids = top_level_children(fp_text, 0);
        std::vector<Span> pads;
        for (const auto& pk : fp_kids) {
            if (pk.head == "pad") pads.push_back(pk);
        }
        fp_text = replace_spans_in_order(fp_text, pads, variant);
        text.replace(fp.start, fp.end - fp.start, fp_text);
    }

    // Then permute top-level non-zero nets, footprints, segments, and vias.
    for (const char* kind : {"net", "footprint", "segment", "via"}) {
        const std::size_t r = text.find('(');
        const auto kids = top_level_children(text, r);
        std::vector<Span> group;
        for (const auto& ch : kids) {
            if (ch.head != kind) continue;
            if (std::string_view(kind) == "net") {
                // Keep (net 0 "") fixed as KiCad's unconnected net.
                const std::string_view snippet = std::string_view(text).substr(ch.start, ch.end - ch.start);
                if (snippet.find("(net 0 ") != std::string_view::npos) continue;
            }
            group.push_back(ch);
        }
        text = replace_spans_in_order(text, group, variant);
    }
    return text;
}

// ---------------------------------------------------------------------------
// Altium .PcbDoc MS-CFB stream permuter (Nets6, Components6, Pads6, Tracks6, Vias6)
// ---------------------------------------------------------------------------

std::uint32_t rd_u32(std::string_view s, std::size_t off) {
    return static_cast<std::uint32_t>(static_cast<unsigned char>(s[off])) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(s[off + 1])) << 8u) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(s[off + 2])) << 16u) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(s[off + 3])) << 24u);
}

std::int16_t rd_i16(std::string_view s, std::size_t off) {
    const std::uint16_t u = static_cast<std::uint16_t>(static_cast<unsigned char>(s[off])) |
                            static_cast<std::uint16_t>(static_cast<unsigned char>(s[off + 1]) << 8u);
    return static_cast<std::int16_t>(u);
}

void wr_u16(std::string& dst, std::size_t off, std::uint16_t v) {
    dst[off] = static_cast<char>(v & 0xFFu);
    dst[off + 1] = static_cast<char>((v >> 8u) & 0xFFu);
}

void wr_i16(std::string& dst, std::size_t off, std::int16_t v) {
    wr_u16(dst, off, static_cast<std::uint16_t>(v));
}

void wr_u32(std::string& dst, std::size_t off, std::uint32_t v) {
    dst[off] = static_cast<char>(v & 0xFFu);
    dst[off + 1] = static_cast<char>((v >> 8u) & 0xFFu);
    dst[off + 2] = static_cast<char>((v >> 16u) & 0xFFu);
    dst[off + 3] = static_cast<char>((v >> 24u) & 0xFFu);
}

void push_u32(std::string& dst, std::uint32_t v) {
    const std::size_t off = dst.size();
    dst.resize(off + 4u);
    wr_u32(dst, off, v);
}

std::vector<std::string> split_pipe_records(std::string_view raw) {
    std::vector<std::string> recs;
    std::size_t off = 0;
    while (off < raw.size()) {
        REQUIRE(off + 4u <= raw.size());
        const std::uint32_t len = rd_u32(raw, off);
        off += 4u;
        REQUIRE(off + len <= raw.size());
        recs.emplace_back(raw.substr(off, len));
        off += len;
    }
    return recs;
}

std::string join_pipe_records(const std::vector<std::string>& recs) {
    std::string out;
    for (const auto& r : recs) {
        push_u32(out, static_cast<std::uint32_t>(r.size()));
        out.append(r);
    }
    return out;
}

std::string build_simple_cfb(const std::map<std::string, std::string>& streams) {
    constexpr std::size_t kSec = 512u;
    constexpr std::uint32_t kNoStream = 0xFFFFFFFFu;
    constexpr std::uint32_t kEnd = 0xFFFFFFFEu;
    constexpr std::uint32_t kFat = 0xFFFFFFFDu;
    constexpr std::uint32_t kFree = 0xFFFFFFFFu;

    struct DirNode {
        std::string name;
        std::uint8_t obj_type = 0;
        std::uint32_t child = kNoStream;
        std::uint32_t right = kNoStream;
        std::uint32_t start = kEnd;
        std::uint32_t size = 0;
    };

    std::vector<std::string> sectors;
    std::vector<std::uint32_t> fat;
    auto alloc_chain = [&](std::string_view data) -> std::uint32_t {
        if (data.empty()) return kEnd;
        const std::uint32_t first = static_cast<std::uint32_t>(sectors.size());
        const std::size_t count = (data.size() + kSec - 1u) / kSec;
        for (std::size_t i = 0; i < count; ++i) {
            std::string sec(kSec, '\0');
            const std::size_t chunk = std::min(kSec, data.size() - i * kSec);
            std::memcpy(sec.data(), data.data() + i * kSec, chunk);
            sectors.push_back(std::move(sec));
            fat.push_back((i + 1u < count) ? (first + static_cast<std::uint32_t>(i) + 1u) : kEnd);
        }
        return first;
    };

    std::vector<DirNode> nodes;
    nodes.push_back({"Root Entry", 5u, kNoStream, kNoStream, kEnd, 0u});
    std::map<std::string, std::vector<std::pair<std::string, std::string>>> storages;
    std::vector<std::pair<std::string, std::string>> root_streams;
    for (const auto& [path, data] : streams) {
        const std::size_t slash = path.find('/');
        if (slash == std::string::npos) {
            root_streams.push_back({path, data});
        } else {
            storages[path.substr(0, slash)].push_back({path.substr(slash + 1), data});
        }
    }

    auto link_children = [&](std::uint32_t parent_idx, const std::vector<std::uint32_t>& kids) {
        if (kids.empty()) return;
        nodes[parent_idx].child = kids[0];
        for (std::size_t i = 0; i + 1u < kids.size(); ++i) nodes[kids[i]].right = kids[i + 1u];
    };

    std::vector<std::uint32_t> top_kids;
    for (const auto& [name, data] : root_streams) {
        const std::uint32_t idx = static_cast<std::uint32_t>(nodes.size());
        nodes.push_back({name, 2u, kNoStream, kNoStream, alloc_chain(data), static_cast<std::uint32_t>(data.size())});
        top_kids.push_back(idx);
    }
    for (const auto& [sname, members] : storages) {
        const std::uint32_t sidx = static_cast<std::uint32_t>(nodes.size());
        nodes.push_back({sname, 1u, kNoStream, kNoStream, kEnd, 0u});
        top_kids.push_back(sidx);
        std::vector<std::uint32_t> skids;
        for (const auto& [mname, mdata] : members) {
            const std::uint32_t midx = static_cast<std::uint32_t>(nodes.size());
            nodes.push_back(
                {mname, 2u, kNoStream, kNoStream, alloc_chain(mdata), static_cast<std::uint32_t>(mdata.size())});
            skids.push_back(midx);
        }
        link_children(sidx, skids);
    }
    link_children(0u, top_kids);

    std::string dir_bytes;
    dir_bytes.reserve(nodes.size() * 128u);
    for (const auto& nd : nodes) {
        std::string ent(128u, '\0');
        for (std::size_t i = 0; i < nd.name.size() && i < 31u; ++i) {
            ent[i * 2u] = nd.name[i];
            ent[i * 2u + 1u] = '\0';
        }
        wr_u16(ent, 64u, static_cast<std::uint16_t>((nd.name.size() + 1u) * 2u));
        ent[66u] = static_cast<char>(nd.obj_type);
        ent[67u] = 1;  // black
        wr_u32(ent, 68u, kNoStream);
        wr_u32(ent, 72u, nd.right);
        wr_u32(ent, 76u, nd.child);
        wr_u32(ent, 116u, nd.start);
        wr_u32(ent, 120u, nd.size);
        dir_bytes.append(ent);
    }
    const std::uint32_t first_dir = alloc_chain(dir_bytes);

    constexpr std::size_t kPerFat = kSec / 4u;
    std::size_t num_fat = 1u;
    while (fat.size() + num_fat > num_fat * kPerFat) ++num_fat;
    REQUIRE(num_fat <= 109u);
    std::vector<std::uint32_t> fat_secs;
    for (std::size_t i = 0; i < num_fat; ++i) {
        fat_secs.push_back(static_cast<std::uint32_t>(sectors.size()));
        sectors.emplace_back(kSec, '\0');
        fat.push_back(kFat);
    }
    while (fat.size() < num_fat * kPerFat) fat.push_back(kFree);
    for (std::size_t k = 0; k < num_fat; ++k) {
        for (std::size_t j = 0; j < kPerFat; ++j) {
            wr_u32(sectors[fat_secs[k]], j * 4u, fat[k * kPerFat + j]);
        }
    }

    std::string hdr(kSec, '\0');
    const unsigned char magic[8] = {0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1};
    std::memcpy(hdr.data(), magic, 8u);
    wr_u16(hdr, 24u, 0x003Eu);
    wr_u16(hdr, 26u, 3u);
    wr_u16(hdr, 28u, 0xFFFEu);
    wr_u16(hdr, 30u, 9u);
    wr_u16(hdr, 32u, 6u);
    wr_u32(hdr, 44u, static_cast<std::uint32_t>(num_fat));
    wr_u32(hdr, 48u, first_dir);
    wr_u32(hdr, 56u, 0u);  // threshold 0 -> all streams in regular FAT
    wr_u32(hdr, 60u, kEnd);
    wr_u32(hdr, 68u, kEnd);
    for (std::size_t i = 0; i < 109u; ++i) {
        wr_u32(hdr, 76u + i * 4u, i < fat_secs.size() ? fat_secs[i] : kFree);
    }

    std::string out = hdr;
    for (const auto& s : sectors) out.append(s);
    return out;
}

std::string permute_altium_bytes(std::string_view raw, int variant) {
    if (variant == 0) return std::string(raw);
    AltiumCfbArchive arch = read_altium_cfb(raw);
    auto streams = arch.streams;

    std::map<std::int16_t, std::int16_t> net_remap;
    if (auto it = streams.find("Nets6/Data"); it != streams.end()) {
        const auto recs = split_pipe_records(it->second);
        const auto ord = make_order(recs.size(), variant);
        std::vector<std::string> out;
        for (std::size_t ni = 0; ni < ord.size(); ++ni) {
            out.push_back(recs[ord[ni]]);
            net_remap[static_cast<std::int16_t>(ord[ni])] = static_cast<std::int16_t>(ni);
        }
        it->second = join_pipe_records(out);
    }

    std::map<std::int16_t, std::int16_t> comp_remap;
    if (auto it = streams.find("Components6/Data"); it != streams.end()) {
        const auto recs = split_pipe_records(it->second);
        const auto ord = make_order(recs.size(), variant);
        std::vector<std::string> out;
        for (std::size_t ni = 0; ni < ord.size(); ++ni) {
            out.push_back(recs[ord[ni]]);
            comp_remap[static_cast<std::int16_t>(ord[ni])] = static_cast<std::int16_t>(ni);
        }
        it->second = join_pipe_records(out);
    }

    if (auto it = streams.find("Pads6/Data"); it != streams.end()) {
        std::string_view s = it->second;
        std::vector<std::string> recs;
        std::size_t off = 0;
        while (off < s.size()) {
            REQUIRE(static_cast<unsigned char>(s[off]) == 2u);
            ++off;
            std::vector<std::string> subs(6);
            for (std::size_t k = 0; k < 6u; ++k) {
                const std::uint32_t sl = rd_u32(s, off);
                off += 4u;
                subs[k] = std::string(s.substr(off, sl));
                off += sl;
            }
            const std::int16_t old_net = rd_i16(subs[4], 3u);
            const std::int16_t old_comp = rd_i16(subs[4], 7u);
            if (auto nit = net_remap.find(old_net); nit != net_remap.end()) wr_i16(subs[4], 3u, nit->second);
            if (auto cit = comp_remap.find(old_comp); cit != comp_remap.end()) wr_i16(subs[4], 7u, cit->second);
            std::string rec;
            rec.push_back(2);
            for (const auto& sub : subs) {
                push_u32(rec, static_cast<std::uint32_t>(sub.size()));
                rec.append(sub);
            }
            recs.push_back(std::move(rec));
        }
        const auto ord = make_order(recs.size(), variant);
        std::string out;
        for (std::size_t i : ord) out.append(recs[i]);
        it->second = std::move(out);
    }

    auto permute_bin = [&](const std::string& key, unsigned char obj_id) {
        auto it = streams.find(key);
        if (it == streams.end()) return;
        std::string_view s = it->second;
        std::vector<std::string> recs;
        std::size_t off = 0;
        while (off < s.size()) {
            REQUIRE(static_cast<unsigned char>(s[off]) == obj_id);
            const std::uint32_t rlen = rd_u32(s, off + 1u);
            std::string body(s.substr(off + 5u, rlen));
            off += 5u + rlen;
            const std::int16_t old_net = rd_i16(body, 3u);
            if (auto nit = net_remap.find(old_net); nit != net_remap.end()) wr_i16(body, 3u, nit->second);
            std::string rec;
            rec.push_back(static_cast<char>(obj_id));
            push_u32(rec, static_cast<std::uint32_t>(body.size()));
            rec.append(body);
            recs.push_back(std::move(rec));
        }
        const auto ord = make_order(recs.size(), variant);
        std::string out;
        for (std::size_t i : ord) out.append(recs[i]);
        it->second = std::move(out);
    };

    permute_bin("Tracks6/Data", 4u);
    permute_bin("Vias6/Data", 3u);

    return build_simple_cfb(streams);
}

// ---------------------------------------------------------------------------
// Allegro .brd declaration-order permuter (padstacks, nets, parts, pins, clines, vias)
// ---------------------------------------------------------------------------

template <typename T>
std::vector<T> apply_order(const std::vector<T>& v, int variant) {
    const auto ord = make_order(v.size(), variant);
    std::vector<T> out;
    out.reserve(v.size());
    for (std::size_t i : ord) out.push_back(v[i]);
    return out;
}

std::string permute_allegro_bytes(std::string_view raw, int variant) {
    if (variant == 0) return std::string(raw);
    AllegroInput parsed = read_allegro_input(raw, "native_order_cross.brd");
    AllegroBoard ab = parsed.records;
    ab.padstacks = apply_order(ab.padstacks, variant);
    ab.nets = apply_order(ab.nets, variant);
    ab.components = apply_order(ab.components, variant);
    ab.pins = apply_order(ab.pins, variant);
    ab.segments = apply_order(ab.segments, variant);
    ab.vias = apply_order(ab.vias, variant);
    return krtest::encode_allegro_brd(ab);
}

struct OrderRunOutcome {
    int connections_routed = 0;
    int vias = 0;
    double track_mm = 0.0;
    long long expansions = 0;
    long long searches = 0;
    std::string route_sha256;
    std::string ses_bytes;
    std::vector<std::string> via_names;
};

OrderRunOutcome route_and_verify_variant(const fs::path& input_path, int threads) {
    const LoadedCrossFormatBoard loaded = load_cross_format_file(input_path);
    REQUIRE(loaded.board.input.has_value());
    REQUIRE(eligibility(*loaded.board.input, InputOperation::Route).allowed());

    RouterOptions ropt;
    ropt.threads = threads;
    const CrossFormatRunReport rep = run_cross_format_pipeline(input_path, {}, ropt);
    REQUIRE(rep.routed);
    CHECK(rep.verify_violations == 0);
    CHECK(rep.preserved_copper_ok);
    CHECK(rep.all_nets_connected);
    CHECK(rep.ses_roundtrip.passed);

    // Direct router + exact verifier + copper_connected() check (AGENTS.md gate).
    const RouteResult rr = route_board(loaded.board, ropt);
    CHECK(verify_routes(loaded.board, rr, ropt).empty());
    for (std::size_t ni = 0; ni < loaded.board.nets.size(); ++ni) {
        if (loaded.board.nets[ni].pads.size() >= 2u) {
            CAPTURE(loaded.board.nets[ni].name);
            CHECK(krtest::copper_connected(loaded.board, rr, static_cast<int>(ni), /*existing=*/true));
        }
    }

    std::ostringstream ses_os;
    write_ses(ses_os, loaded.board, rr, "native_order_cross", "native_order_cross");

    OrderRunOutcome out;
    out.connections_routed = rep.connections_routed;
    out.vias = rep.vias;
    out.track_mm = rep.track_mm;
    out.expansions = rep.expansions;
    out.searches = rep.searches;
    out.route_sha256 = rep.route_sha256;
    out.ses_bytes = rep.ses_text;
    CHECK_FALSE(out.ses_bytes.empty());
    CHECK_FALSE(ses_os.str().empty());
    for (const auto& vp : loaded.board.vias) out.via_names.push_back(vp.name);
    return out;
}

void assert_identical_across_orders(const std::vector<OrderRunOutcome>& outcomes) {
    REQUIRE(outcomes.size() == 3u);
    for (std::size_t i = 1; i < outcomes.size(); ++i) {
        CAPTURE(i);
        CHECK(outcomes[i].connections_routed == outcomes[0].connections_routed);
        CHECK(outcomes[i].vias == outcomes[0].vias);
        CHECK(outcomes[i].track_mm == Catch::Approx(outcomes[0].track_mm).margin(1e-9));
        CHECK(outcomes[i].expansions == outcomes[0].expansions);
        CHECK(outcomes[i].searches == outcomes[0].searches);
        CHECK(outcomes[i].route_sha256 == outcomes[0].route_sha256);
        CHECK(outcomes[i].via_names == outcomes[0].via_names);
        CHECK(outcomes[i].ses_bytes == outcomes[0].ses_bytes);
    }
}

}  // namespace

TEST_CASE("native_order: KiCad three declaration orders produce identical routed sessions",
          "[native-order][cross-format]") {
    ScopedTempDir tmp("kicad");
    const fs::path src = native_order_dir() / "kicad" / "native_order_cross.kicad_pcb";
    const fs::path src_pro = native_order_dir() / "kicad" / "native_order_cross.kicad_pro";
    const std::string base_text = slurp(src);
    const std::string pro_text = slurp(src_pro);

    std::vector<std::string> variants;
    std::vector<OrderRunOutcome> outcomes_4t;
    for (int v = 0; v < 3; ++v) {
        const std::string permuted = permute_kicad_text(base_text, v);
        variants.push_back(permuted);
        const fs::path dir = tmp.dir / ("v" + std::to_string(v));
        const fs::path pcb = dir / "native_order_cross.kicad_pcb";
        write_bytes(pcb, permuted);
        write_bytes(dir / "native_order_cross.kicad_pro", pro_text);

        const OrderRunOutcome r1 = route_and_verify_variant(pcb, 1);
        const OrderRunOutcome r4 = route_and_verify_variant(pcb, 4);
        CHECK(r1.ses_bytes == r4.ses_bytes);
        CHECK(r1.expansions == r4.expansions);
        outcomes_4t.push_back(r4);
    }

    CHECK(variants[0] != variants[1]);
    CHECK(variants[1] != variants[2]);
    CHECK(variants[0] != variants[2]);
    CHECK(outcomes_4t[0].connections_routed == 9);
    assert_identical_across_orders(outcomes_4t);
}

TEST_CASE("native_order: Altium three declaration orders produce identical routed sessions",
          "[native-order][cross-format]") {
    ScopedTempDir tmp("altium");
    const fs::path src = native_order_dir() / "altium" / "native_order_cross.PcbDoc";
    const std::string base_bytes = slurp(src);

    std::vector<std::string> variants;
    std::vector<OrderRunOutcome> outcomes_4t;
    for (int v = 0; v < 3; ++v) {
        const std::string permuted = permute_altium_bytes(base_bytes, v);
        variants.push_back(permuted);
        const fs::path pcb = tmp.dir / ("v" + std::to_string(v)) / "native_order_cross.PcbDoc";
        write_bytes(pcb, permuted);

        const OrderRunOutcome r1 = route_and_verify_variant(pcb, 1);
        const OrderRunOutcome r4 = route_and_verify_variant(pcb, 4);
        CHECK(r1.ses_bytes == r4.ses_bytes);
        CHECK(r1.expansions == r4.expansions);
        for (const auto& vn : r4.via_names) {
            CHECK(vn.find("FixedVia_") == std::string::npos);
        }
        outcomes_4t.push_back(r4);
    }

    CHECK(variants[0] != variants[1]);
    CHECK(variants[1] != variants[2]);
    CHECK(variants[0] != variants[2]);
    CHECK(outcomes_4t[0].connections_routed == 9);
    assert_identical_across_orders(outcomes_4t);
}

TEST_CASE("native_order: Allegro three declaration orders produce identical routed sessions",
          "[native-order][cross-format]") {
    ScopedTempDir tmp("allegro");
    const fs::path src = native_order_dir() / "allegro" / "native_order_cross.brd";
    const std::string base_bytes = slurp(src);

    std::vector<std::string> variants;
    std::vector<OrderRunOutcome> outcomes_4t;
    for (int v = 0; v < 3; ++v) {
        const std::string permuted = permute_allegro_bytes(base_bytes, v);
        variants.push_back(permuted);
        const fs::path brd = tmp.dir / ("v" + std::to_string(v)) / "native_order_cross.brd";
        write_bytes(brd, permuted);

        // Verify the two through-via padstacks stay canonically sorted regardless of head_padstack order.
        const AllegroInput ai = read_allegro_input(permuted, "native_order_cross.brd");
        REQUIRE(ai.board.vias.size() >= 2u);
        CHECK(ai.board.vias[0].name == "VIA_THRU_600");
        CHECK(ai.board.vias[1].name == "VIA_THRU_700");

        const OrderRunOutcome r1 = route_and_verify_variant(brd, 1);
        const OrderRunOutcome r4 = route_and_verify_variant(brd, 4);
        CHECK(r1.ses_bytes == r4.ses_bytes);
        CHECK(r1.expansions == r4.expansions);
        outcomes_4t.push_back(r4);
    }

    CHECK(variants[0] != variants[1]);
    CHECK(variants[1] != variants[2]);
    CHECK(variants[0] != variants[2]);
    CHECK(outcomes_4t[0].connections_routed == 9);
    assert_identical_across_orders(outcomes_4t);
}
