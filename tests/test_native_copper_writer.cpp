// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "kr/board_input.hpp"
#include "kr/allegro_reader.hpp"
#include "kr/altium_reader.hpp"
#include "kr/native_copper_writer.hpp"
#include "kr/router.hpp"
#include "allegro_fixture_builder.hpp"
#include "route_checks.hpp"

using namespace kr;
using Catch::Matchers::ContainsSubstring;

namespace {

namespace fs = std::filesystem;

fs::path cross_dir() { return fs::path(KR_SOURCE_DIR) / "tests" / "fixtures" / "cross_format"; }

std::string slurp(const fs::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    REQUIRE(ifs.good());
    std::ostringstream ss;
    ss << ifs.rdbuf();
    return ss.str();
}

struct NativeCase {
    std::string bytes;
    Board board;
    RouteResult route;
    int power = -1;
    bool altium;

    explicit NativeCase(bool pcbdoc) : altium(pcbdoc) {
        bytes = slurp(cross_dir() / (altium ? "altium/hr_crossfmt_4l.PcbDoc" : "allegro/hr_crossfmt_4l.brd"));
        board = load(bytes);
        route.nets.resize(board.nets.size());
        for (std::size_t i = 0; i < board.nets.size(); ++i)
            if (board.nets[i].name == "PWR_3V3") power = static_cast<int>(i);
        REQUIRE(power >= 0);
        int blind = -1;
        for (std::size_t i = 0; i < board.vias.size(); ++i)
            if (board.vias[i].top == 0 && board.vias[i].bot == 1) blind = static_cast<int>(i);
        REQUIRE(blind >= 0);
        // R1.2 to both plated pins. The circular corner and the blind via
        // are essential links. All coordinates lie on both native grids.
        auto& net = route.nets[power];
        net.wires = {
            {0, 381, {{17018, 3937}, {17526, 3937}}},
            {0, 381, {{18034, 4445}, {18034, 5080}}},
            {1, 381, {{18034, 5080}, {19050, 6096}, {19050, 13081}, {19050, 14224}, {5080, 14224}, {5080, 13081}}}};
        net.arcs = {{0, 381, {17526, 3937}, {17830.8, 4038.6}, {18034, 4445}}};
        net.vias = {{blind, {18034, 5080}}};
    }

    Board load(const std::string& image) const {
        return altium ? read_altium_input(image, "test.PcbDoc").board : read_allegro_input(image, "test.brd").board;
    }
    std::string write() const { return write_native_copper(bytes, board, route); }
};

std::size_t native_u32(const std::string& data, std::size_t at) {
    std::size_t value = 0;
    for (int i = 3; i >= 0; --i) value = value * 256 + static_cast<unsigned char>(data.at(at + i));
    return value;
}

}  // namespace

TEST_CASE("native copper: append tracks, arc and via without changing unrelated records", "[native-write][native_copper_writer]") {
    for (bool altium : {true, false}) {
        CAPTURE(altium);
        NativeCase f(altium);
        RouteResult empty;
        empty.nets.resize(f.board.nets.size());
        CHECK(write_native_copper(f.bytes, f.board, empty) == f.bytes);
        REQUIRE_FALSE(krtest::copper_connected(f.board, empty, f.power, true));
        const auto image = f.write();
        CHECK(image == f.write());
        const auto after = f.load(image);
        REQUIRE(after.fixed_wires.size() == f.board.fixed_wires.size() + 8);
        REQUIRE(after.fixed_vias.size() == f.board.fixed_vias.size() + 1);
        CHECK(krtest::copper_connected(after, empty, f.power, true));
        // Feed the independent verifier the geometry the readers projected,
        // including every arc chord, against the original obstacles.
        RouteResult decoded = empty;
        for (const auto& w : after.fixed_wires)
            if (w.net == f.power) decoded.nets[f.power].wires.push_back({w.layer, w.width, w.pts});
        for (const auto& v : after.fixed_vias)
            if (v.net == f.power)
                decoded.nets[f.power].vias.push_back({f.route.nets[f.power].vias.front().padstack, v.pos});
        CHECK(verify_routes(f.board, decoded, RouterOptions{}).empty());
        CHECK(krtest::copper_connected(f.board, decoded, f.power, true));
        if (altium) {
            const auto before = read_altium_cfb(f.bytes);
            const auto cfb = read_altium_cfb(image);
            for (const auto& [path, original] : before.streams) {
                CAPTURE(path);
                if (path == "Tracks6/Header" || path == "Vias6/Header") continue;
                if (path == "Tracks6/Data" || path == "Vias6/Data")
                    CHECK(cfb.streams.at(path).starts_with(original));
                else
                    CHECK(cfb.streams.at(path) == original);
            }
            const auto records = read_altium_pcbdoc(image);
            REQUIRE(records.arcs.size() == 1);
            const auto& arc = records.arcs.front();
            CHECK(norm(arc.center_um - Vec2{17526, 4445}) < 1e-8);
            CHECK(std::abs(arc.radius_um - 508) < 1e-8);
            CHECK(norm(records.tracks.back().end_um - Vec2{5080, 13081}) < 1e-8);
            CHECK(norm(records.vias.back().pos_um - Vec2{18034, 5080}) < 1e-8);
        } else {
            // The original string table, entire object directory and every
            // payload (including all original routing) must survive verbatim.
            const auto data = native_u32(f.bytes, 56);
            CHECK(image.substr(112, data - 112) == f.bytes.substr(112, data - 112));
            CHECK(image.substr(native_u32(image, 56), f.bytes.size() - data) == f.bytes.substr(data));
            const auto records = read_allegro_input(image, "after.brd").records;
            REQUIRE(records.segments.front().is_arc);
            CHECK_FALSE(records.segments.front().clockwise);
            CHECK(norm(records.segments.front().center_um - Vec2{17526, 4445}) < 1e-8);
            CHECK(norm(records.segments.at(1).end_um - Vec2{5080, 13081}) < 1e-8);
            CHECK(norm(records.vias.front().pos_um - Vec2{18034, 5080}) < 1e-8);
        }
        auto& arc = f.route.nets[f.power].arcs.front();
        std::swap(arc.start, arc.end);
        CHECK(krtest::copper_connected(f.load(f.write()), empty, f.power, true));
    }
}

TEST_CASE("native copper: refuse an unsafe change before returning bytes", "[native-write][native_copper_writer]") {
    for (bool altium : {true, false}) {
        DYNAMIC_SECTION("Altium = " << altium) {
            NativeCase f(altium);
            auto& net = f.route.nets[f.power];
            SECTION("stale source") {
                f.bytes.back() ^= 1;
                CHECK_THROWS_WITH(f.write(), ContainsSubstring("native.source_mismatch"));
            }
            SECTION("unknown section or record") {
                if (altium) {
                    // Rename the auxiliary storage in its UTF-16 directory entry.
                    const auto dir = (native_u32(f.bytes, 48) + 1) * 512;
                    f.bytes.at(f.bytes.find(std::string("U\0n\0i\0q", 7), dir)) = 'Z';
                } else {
                    const auto dir = native_u32(f.bytes, 48);
                    f.bytes.at(dir + 7) = 1; // unrecognised object flag
                }
                f.board = f.load(f.bytes);
                CHECK_THROWS_WITH(
                    f.write(), ContainsSubstring(altium ? "native.unsupported_section" : "native.unsupported_record"));
            }
            SECTION("removal would resurrect deleted copper") {
                f.route.fixed_via_removed = {1};
                CHECK_THROWS_WITH(f.write(), ContainsSubstring("native.unsupported_edit"));
            }
            SECTION("off-grid encoding") {
                net.wires[0].pts[0].x += 0.00001;
                CHECK_THROWS_WITH(f.write(), ContainsSubstring("native.precision_loss"));
            }
            SECTION("invalid primitive") {
                net.vias.front().padstack = -1;
                CHECK_THROWS_WITH(f.write(), ContainsSubstring("native.invalid_via"));
                net.vias.clear();
                net.arcs.front().mid = net.arcs.front().end;
                CHECK_THROWS_WITH(f.write(), ContainsSubstring("native.invalid_arc"));
                net.wires.front().pts.clear();
                CHECK_THROWS_WITH(f.write(), ContainsSubstring("native.invalid_track"));
            }
            SECTION("missing arc breaks connectivity") {
                net.arcs.clear();
                CHECK_THROWS_WITH(f.write(), ContainsSubstring("native.disconnected"));
            }
            SECTION("track crosses a foreign pad") {
                net.wires.push_back({0, 381, {{4445, 3937}, {5588, 3937}}});
                CHECK_THROWS_WITH(f.write(), ContainsSubstring("native.clearance_broken"));
            }
        }
    }
}

TEST_CASE("native copper: translated origins and the Allegro Y axis survive write-back", "[native-write][native_copper_writer]") {
    for (bool altium : {true, false}) {
        CAPTURE(altium);
        NativeCase f(altium);
        if (altium) {
            f.bytes.replace(f.bytes.find("ORIGINX=0mm"), 11, "ORIGINX=1mm");
        } else {
            f.bytes[12] = 1;
            f.bytes[16] = 0x10; // +10000 DBU at 0.1 um per unit
            f.bytes[17] = 0x27;
        }
        f.board = f.load(f.bytes);
        auto transform = [altium](Vec2& p) {
            p.x += altium ? -1000 : 1000;
            if (!altium) p.y = -p.y;
        };
        auto& net = f.route.nets[f.power];
        for (auto& w : net.wires)
            for (auto& p : w.pts) transform(p);
        transform(net.arcs.front().start);
        transform(net.arcs.front().mid);
        transform(net.arcs.front().end);
        transform(net.vias.front().pos);
        const auto after = f.load(f.write());
        RouteResult empty;
        empty.nets.resize(after.nets.size());
        CHECK(krtest::copper_connected(after, empty, f.power, true));
        const auto via = std::find_if(after.fixed_vias.begin(), after.fixed_vias.end(),
                                      [&](const auto& v) { return v.net == f.power; });
        REQUIRE(via != after.fixed_vias.end());
        CHECK(norm(via->pos - net.vias.front().pos) < 1e-8);
    }
}

TEST_CASE("native copper: reject unknown layouts and exhausted storage", "[native-write][native_copper_writer]") {
    NativeCase f(true);
    SECTION("single FAT capacity exceeded") {
        auto& wires = f.route.nets[f.power].wires;
        const auto wire = wires.front();
        wires.insert(wires.end(), 1800, wire);
        CHECK_THROWS_WITH(f.write(), ContainsSubstring("native.capacity"));
    }
    SECTION("stale primitive IDs must not bind to a new via") {
        const auto offset = f.bytes.find("PRIMITIVEOBJECTID=Pad|PRIMITIVEINDEX=2");
        REQUIRE(offset != std::string::npos);
        f.bytes.replace(offset, 21, "PRIMITIVEOBJECTID=Via");
        f.board = f.load(f.bytes);
        CHECK_THROWS_WITH(f.write(), ContainsSubstring("native.ambiguous_id"));
    }
    SECTION("unexpected track flags") {
        const auto data = *read_altium_cfb(f.bytes).find_stream("Tracks6/Data");
        f.bytes.at(f.bytes.find(data) + 7) = 1;
        f.board = f.load(f.bytes);
        CHECK_THROWS_WITH(f.write(), ContainsSubstring("native.unsupported_record"));
    }
    SECTION("a read-only revision") {
        f.bytes.replace(f.bytes.find("MINORVERSION=21"), 15, "MINORVERSION=22");
        f.board = f.load(f.bytes);
        CHECK_THROWS_WITH(f.write(), ContainsSubstring("native.unsupported_section"));
    }
    SECTION("ambiguous source") {
        f.board.input->source.scope = "unknown";
        CHECK_THROWS_WITH(f.write(), ContainsSubstring("native.unsupported_format"));
    }
    SECTION("malformed container") {
        f.bytes.resize(400);
        f.board.input->source.sha256 = input_sha256(f.bytes);
        CHECK_THROWS_WITH(f.write(), ContainsSubstring("native.unsupported_input"));
    }
}

TEST_CASE("native copper: publish a complete copy without overwriting a file", "[native_copper_writer]") {
    const auto root = fs::temp_directory_path();
    fs::path folder;
    for (int i = 0; i < 128; ++i) {
        folder = root / ("kr-native-copy-" + std::to_string(i));
        if (fs::create_directory(folder)) break;
        folder.clear();
    }
    REQUIRE_FALSE(folder.empty());
    for (bool altium : {true, false}) {
        CAPTURE(altium);
        NativeCase f(altium);
        const auto output = folder / (altium ? "routed.PcbDoc" : "routed.brd");
        const auto save = [&] { write_native_copper_file(output, f.bytes, f.board, f.route); };
        const auto expected = f.write();
        save();
        CHECK(slurp(output) == expected);
        CHECK_THROWS_WITH(save(), "native.output_exists");
        CHECK_THROWS_WITH(write_native_copper_file(folder / "missing" / "copy", f.bytes, f.board, f.route),
                          "native.output_io");
        if (altium) {
            const auto data = *read_altium_cfb(f.bytes).find_stream("Tracks6/Data");
            f.bytes.at(f.bytes.find(data) + 7) = 1;
        } else {
            f.bytes.at(native_u32(f.bytes, 48) + 7) = 1;
        }
        f.board = f.load(f.bytes);
        CHECK_THROWS_WITH(save(), "native.unsupported_record");
        CHECK(slurp(output) == expected);
        REQUIRE(fs::remove(output));
        CHECK_THROWS_WITH(save(), "native.unsupported_record");
        CHECK(fs::is_empty(folder));
    }
    CHECK(fs::remove(folder));
}

TEST_CASE("native copper: write both ALGR byte orders for each reader revision", "[native_copper_writer]") {
    NativeCase f(false);
    auto spec = read_allegro_input(f.bytes, "fixture.brd").records;
    for (const auto& rev : supported_allegro_revisions()) {
        for (bool big : {false, true}) {
            CAPTURE(rev.release, big);
            spec.revision_magic = rev.magic;
            spec.big_endian = big;
            f.bytes = krtest::encode_allegro_brd(spec);
            f.board = f.load(f.bytes);
            const auto image = f.write();
            const auto after = read_allegro_input(image, "routed.brd");
            CHECK(after.records.big_endian == big);
            CHECK(after.records.revision_magic == rev.magic);
            REQUIRE(after.records.segments.front().is_arc);
            CHECK(norm(after.records.segments.front().center_um - Vec2{17526, 4445}) < 1e-8);
            CHECK(norm(after.records.vias.front().pos_um - Vec2{18034, 5080}) < 1e-8);
        }
    }
}

TEST_CASE("native copper: re-open regular streams and multiple MiniFAT sectors", "[native_copper_writer]") {
    NativeCase f(true);
    auto& wires = f.route.nets[f.power].wires;
    const auto wire = wires.front();
    wires.insert(wires.end(), 80, wire);
    const auto first = f.write();
    CHECK(native_u32(first, 64) > 1);
    f.bytes = first;
    f.board = f.load(first);
    f.route.nets[f.power].arcs.clear();
    f.route.nets[f.power].vias.clear();
    const auto second = f.write();
    const auto streams = read_altium_cfb(second).streams;
    REQUIRE(streams.at("Tracks6/Data").size() >= 4096);
    CHECK(streams.at("Tracks6/Data").starts_with(read_altium_cfb(first).streams.at("Tracks6/Data")));
    f.bytes = second;
    f.board = f.load(second);
    CHECK(read_altium_cfb(f.write()).streams.at("Tracks6/Data").starts_with(streams.at("Tracks6/Data")));
}

TEST_CASE("native copper: text supplements cannot replace native board data", "[native_copper_writer]") {
    for (bool altium : {true, false}) {
        NativeCase f(altium);
        f.bytes = altium ? "|RECORD=Board|VERSION=6.21|" : slurp(cross_dir() / "allegro/hr_crossfmt_4l.extracta.txt");
        f.board.input->source.sha256 = input_sha256(f.bytes);
        CHECK_THROWS_WITH(f.write(), ContainsSubstring("native.unsupported_input"));
    }
}

TEST_CASE("native copper: preserve Altium v4 directory and stream data", "[native_copper_writer]") {
    NativeCase f(true);
    // Reframe the public fixture in 4096-byte sectors. Its root mini-stream
    // needs two sectors, then one each for MiniFAT, directory and FAT.
    const auto mini = (native_u32(f.bytes, 60) + 1) * 512;
    const auto dir = (native_u32(f.bytes, 48) + 1) * 512;
    const auto fat = (native_u32(f.bytes, 76) + 1) * 512;
    REQUIRE(mini - 512 > 4096);
    REQUIRE(mini - 512 <= 8192);
    REQUIRE(fat - dir <= 4096);
    std::string v4(6 * 4096, '\0');
    v4.replace(0, 512, f.bytes, 0, 512);
    v4[26] = 4;
    v4[30] = 12;
    v4[40] = 1;
    v4[48] = 3;
    v4[60] = 2;
    v4[76] = 4;
    v4.replace(4096, mini - 512, f.bytes, 512, mini - 512);
    v4.replace(3 * 4096, 4096, 4096, '\xff');
    v4.replace(3 * 4096, 512, f.bytes, mini, 512);
    v4.replace(4 * 4096, fat - dir, f.bytes, dir, fat - dir);
    v4.replace(5 * 4096, 4096, 4096, '\xff');
    v4.replace(5 * 4096, 4, "\x01\x00\x00\x00", 4);
    for (int i = 1; i <= 3; ++i) v4[5 * 4096 + 4 * i] = static_cast<char>(0xfe);
    v4[5 * 4096 + 16] = static_cast<char>(0xfd);
    REQUIRE(read_altium_cfb(v4).streams == read_altium_cfb(f.bytes).streams);
    f.bytes = v4;
    f.board = f.load(v4);
    const auto image = f.write();
    const auto after = read_altium_cfb(image);
    CHECK(after.major_version == 4);
    CHECK(after.streams.at("Rules6/Data") == read_altium_cfb(v4).streams.at("Rules6/Data"));
    CHECK(f.load(image).fixed_wires.size() == f.board.fixed_wires.size() + 8);
}

TEST_CASE("PcbDoc keeps a marked copper fillet once when it appends routing", "[862][native_copper_writer]") {
    NativeCase f(true);
    // Reuse the compact fixture's region allocation. Set TopLayer, locked, net 0 and copper kind.
    const auto pos = f.bytes.find("|UNIQUEID=ALT-CUTOUT-1|");
    REQUIRE(pos != std::string::npos);
    const std::string flag = "|ISTEARDROP=TRUE|ID=01|";
    REQUIRE(flag.size() == 23);
    f.bytes.replace(pos, flag.size(), flag);
    f.bytes[pos - 21] = 1;
    f.bytes[pos - 20] = 0;
    f.bytes[pos - 18] = f.bytes[pos - 17] = 0;
    f.bytes[pos - 8] = 0;
    f.board = f.load(f.bytes);
    const auto image = f.write();
    const auto before = read_altium_cfb(f.bytes);
    const auto after = read_altium_cfb(image);
    CHECK(after.streams.at("Regions6/Data") == before.streams.at("Regions6/Data"));
    const auto records = read_altium_pcbdoc(image);
    REQUIRE(records.regions.size() == 1);
    CHECK(records.regions.front().is_teardrop);
    CHECK(records.regions.front().locked);
    CHECK(records.regions.front().kind == AltiumRegionKind::Copper);
    CHECK(std::count_if(f.board.keepouts.begin(), f.board.keepouts.end(),
                        [](const auto& ko) { return ko.name == "Altium teardrop"; }) == 1);
}
