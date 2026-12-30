// SPDX-License-Identifier: AGPL-3.0-or-later
#include "kr/hr_asset_format.hpp"
#include "kr/input_sha256.hpp"
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>

#include <chrono>
#include <cstdlib>
#include <limits>

namespace {
using namespace kr::hr_asset;
namespace fs = std::filesystem;
using namespace std::string_literals;

const std::string sheet = "(kicad_sch\r\n (version 20260306) (generator \"test\")\n"
                          " (uuid \"81230123-1567-4321-bcde-0123456789ab\") (paper \"A4\") (lib_symbols)\n"
                          " (wire (pts (xy 1 2) (xy 2 2)) (stroke (width 0) (type default)) "
                          "(uuid \"41230123-1567-4321-bcde-0123456789ab\"))\n"
                          " (label \"café\" (at 1 2 0) (effects (font (size 1 1))) "
                          "(uuid \"11230123-1567-4321-bcde-0123456789ab\"))\n)\r\n";
const std::string sym =
    "(kicad_symbol_lib (version 20231120) (symbol \"X\" (property \"desc\" \"a\\\"b\")))\n";
const std::string mod = "(footprint \"R\" (layer \"F.Cu\") (pad \"1\" smd rect (at -0.00 1.0)))\n";
const std::string json = "{\r\n \"board\":{}, \"rules\":[1.00e-2, true, null,\"\\u0041\"]\n}\n";
const HrDevice part{"00000000-0000-4000-8000-000000000001",
                    "00000000-0000-4000-8000-000000000002",
                    "00000000-0000-4000-8000-000000000003",
                    "00000000-0000-4000-8000-000000000004",
                    "00000000-0000-4000-8000-000000000005",
                    "M",
                    "P",
                    {{"1", "A1"}, {"2", "A2"}}};
struct Temp {
    fs::path dir =
        fs::temp_directory_path() /
        ("hr-asset-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Temp() { REQUIRE(fs::create_directory(dir)); }
    ~Temp() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};
std::uint32_t crc(std::string_view data) {
    std::uint32_t c = 0xffffffffu;
    for (unsigned char ch : data) {
        c ^= ch;
        for (int i = 0; i < 8; ++i)
            c = (c >> 1) ^ ((c & 1) ? 0x82f63b78u : 0u);
    }
    return ~c;
}
void put(std::string& s, std::size_t at, std::uint64_t x, int width = 4) {
    for (int i = 0; i < width; ++i) {
        s.at(at++) = static_cast<char>(x & 255);
        x >>= 8;
    }
}
std::size_t get(const std::string& s, std::size_t at) {
    std::size_t n = 0;
    for (int i = 0; i < 8; ++i)
        n |= std::size_t(static_cast<unsigned char>(s.at(at++))) << (8 * i);
    return n;
}
void seal(std::string& bytes) {
    put(bytes, 28, crc(bytes.substr(0, 28)));
    auto hash = kr::input_sha256(bytes.substr(0, bytes.size() - 40));
    for (std::size_t i = 0; i < 32; ++i)
        bytes.at(bytes.size() - 40 + i) = static_cast<char>(std::stoul(hash.substr(i * 2, 2), nullptr, 16));
}
void reseal_section(std::string& bytes, std::size_t entry) {
    put(bytes, entry + 32, crc(bytes.substr(get(bytes, entry + 8), get(bytes, entry + 16))));
    seal(bytes);
}
TEST_CASE("native assets preserve exact text and deterministic wire bytes") {
    for (auto& [kind, text] : std::map<Kind, std::string>{{Kind::schematic, sheet},
                                                          {Kind::symbol, sym},
                                                          {Kind::footprint, mod},
                                                          {Kind::project, json}}) {
        for (bool compress : {true, false}) {
            auto a = import_text(kind, text);
            auto bytes = encode_hr_asset(a, compress);
            REQUIRE(detect_hr_asset_kind({}, bytes) == kind);
            REQUIRE(detect_hr_asset_kind("a" + std::string(extension(kind))) == kind);
            REQUIRE(inspect_hr_asset_bytes(bytes).source_bytes == text.size());
            REQUIRE(bytes == encode_hr_asset(a, compress));
            auto result = decode_hr_asset(bytes);
            REQUIRE(export_text(result) == text);
            REQUIRE(encode_hr_asset(result, compress) == bytes);
        }
    }
    REQUIRE(encode_hr_asset(SheetText{sheet}).size() < encode_hr_asset(SheetText{sheet}, false).size());
    for (auto& file : fs::directory_iterator(KR_ASSET_CORPUS)) {
        auto bytes = read_bytes(file.path());
        REQUIRE(encode_hr_asset(read_hr_asset_file(file.path())) == bytes);
    }
}

TEST_CASE("schematic editor, viewer and extracted connectivity agree") {
    Temp t;
    auto path = t.dir / "demo.hr_sch";
    kr::SchematicProjectSpec p;
    p.root_sheet.file_name = "demo.kicad_sch";
    kr::SchematicSymbol resistor;
    resistor.lib_id = "Device:R";
    resistor.reference = "R1";
    resistor.value = "1k";
    resistor.x_mm = 20;
    resistor.y_mm = 20;
    p.root_sheet.symbols.push_back(resistor);
    resistor.reference = "R2";
    resistor.x_mm = 30;
    p.root_sheet.symbols.push_back(resistor);
    auto lib = kr::builtin_schematic_lib_symbol("Device:R").value();
    auto& pin = lib.pins.at(0);
    kr::SchematicWire wire;
    wire.x1_mm = 20 + pin.at_x_mm;
    wire.y1_mm = 20 - pin.at_y_mm;
    wire.x2_mm = 30 + pin.at_x_mm;
    wire.y2_mm = wire.y1_mm;
    p.root_sheet.wires.push_back(wire);
    auto text = kr::generate_schematic_project(p).at(0).content;
    write_hr_asset_file(path, SheetText{text});
    auto editor = load_hr_schematic(path);
    auto before = kr::extract_schematic_netlist_memory("demo.kicad_sch", {{"demo.kicad_sch", text}});
    auto after = kr::extract_schematic_netlist_memory("demo.kicad_sch", editor.files());
    REQUIRE(after.root_sha256 == before.root_sha256);
    REQUIRE(after.components.size() == 2);
    REQUIRE_FALSE(before.nets.empty());
    REQUIRE(after.nets.size() == before.nets.size());
    for (std::size_t i = 0; i < before.nets.size(); ++i) {
        REQUIRE(after.nets[i].nodes == before.nets[i].nodes);
        REQUIRE(after.nets[i].name == before.nets[i].name);
    }
    REQUIRE(resolve_hr_schematic(path, "project").pins.size() == 4);
}

TEST_CASE("native records retain geometry metadata tolerances and order codes") {
    auto symbol = kr::builtin_schematic_lib_symbol("Device:R").value();
    symbol.library_metadata["HR.Pin.2"] = "A2";
    symbol.polylines.push_back({{{1, -2.0}, {0, 0}}, 0.305, "none"});
    kr::FootprintSpec fp;
    REQUIRE(kr::lookup_footprint_preset(kr::list_footprint_presets().at(0), fp));
    fp.solder_paste_margin_nm = std::numeric_limits<std::int64_t>::min();
    fp.courtyard_grid_nm = std::numeric_limits<std::int64_t>::max();
    auto s = std::get<kr::SchematicLibSymbol>(decode_hr_asset(encode_hr_asset(symbol)));
    REQUIRE(s.library_metadata == symbol.library_metadata);
    REQUIRE(s.polylines.back().pts_mm == symbol.polylines.back().pts_mm);
    REQUIRE(s.pins.at(0).length_mm == symbol.pins.at(0).length_mm);
    auto f = std::get<kr::FootprintSpec>(decode_hr_asset(encode_hr_asset(fp)));
    REQUIRE(f.solder_paste_margin_nm == fp.solder_paste_margin_nm);
    REQUIRE(f.courtyard_grid_nm == fp.courtyard_grid_nm);
    REQUIRE(f.body_x_nm.nominal_nm == fp.body_x_nm.nominal_nm);
    REQUIRE(f.target_paste_ratio == fp.target_paste_ratio);
    HrLibrary library{
        {"R", symbol}, {"F", fp}, {"part", part}, {"src", SymbolText{sym}}, {"pad", FootprintText{mod}}};
    auto bytes = encode_hr_asset(library);
    REQUIRE(encode_hr_asset(decode_hr_asset(bytes)) == bytes);
    REQUIRE(list_hr_library_members(bytes) == std::vector<std::string>{"F", "R", "pad", "part", "src"});
    REQUIRE(std::get<kr::SchematicLibSymbol>(find_hr_library_symbol(bytes, "R").value()).lib_id ==
            "Device:R");
    REQUIRE(std::get<kr::FootprintSpec>(find_hr_library_footprint(bytes, "F").value()).name == fp.name);
    REQUIRE(find_hr_library_device(bytes, "part").value() == part);
    REQUIRE_FALSE(find_hr_library_device(bytes, "R"));
    REQUIRE_FALSE(find_hr_library_symbol(bytes, "missing"));
    REQUIRE(inspect_hr_asset_bytes(bytes).symbols == 2);
    REQUIRE(inspect_hr_asset_bytes(bytes).footprints == 2);
    REQUIRE(inspect_hr_asset_bytes(bytes).devices == 1);
    // A broken unrelated member with a recomputed outer digest is never unpacked.
    bytes[get(bytes, 32 + 2 * 36 + 8)] ^= 1;
    seal(bytes);
    REQUIRE(find_hr_library_device(bytes, "part").value() == part);
    REQUIRE_THROWS(verify_hr_asset_bytes(bytes));
    auto bad = part;
    bad.component_uuid = bad.device_uuid;
    REQUIRE_THROWS(encode_hr_asset(HrLibrary{{"bad", bad}}));
    auto other = part;
    other.part_uuid.back() = '6';
    other.mpn = "alternate";
    REQUIRE_NOTHROW(decode_hr_asset(encode_hr_asset(HrLibrary{{"first", part}, {"second", other}})));
    other.pin_to_pad["1"] = "B2";
    REQUIRE_THROWS(encode_hr_asset(HrLibrary{{"first", part}, {"second", other}}));
    REQUIRE_THROWS(encode_hr_asset(HrLibrary{{"first", part}, {"second", part}}));
    HrProjectManifest m;
    m.settings["mode"] = "test";
    m.variants["a"] = "v";
    m.rules["min"] = "0.12";
    m.netclasses["sig"] = "fast";
    for (auto suffix : {".hr", ".hr_lib", ".hr_sch", ".hr_sym", ".hr_fp"})
        m.references["dir/a"s + suffix] = kr::input_sha256(suffix);
    m.project_json = json;
    REQUIRE(std::get<HrProjectManifest>(decode_hr_asset(encode_hr_asset(m))) == m);
    m.references["../b.hr"] = kr::input_sha256("x");
    REQUIRE_THROWS(encode_hr_asset(m));
    m.references = {{"a.hr", "bad"}};
    REQUIRE_THROWS(encode_hr_asset(m));
}

TEST_CASE("every seed rejects every single bit flip, every truncation and appended bytes") {
    std::size_t count = 0;
    for (auto& f : fs::directory_iterator(KR_ASSET_CORPUS)) {
        auto bytes = read_bytes(f.path());
        ++count;
        REQUIRE_NOTHROW(verify_hr_asset_bytes(bytes));
        for (std::size_t i = 0; i < bytes.size(); ++i) {
            REQUIRE_THROWS(verify_hr_asset_bytes(std::string_view(bytes).substr(0, i)));
            for (int bit = 0; bit < 8; ++bit) {
                bytes[i] ^= static_cast<char>(1u << bit);
                REQUIRE_THROWS(verify_hr_asset_bytes(bytes));
                bytes[i] ^= static_cast<char>(1u << bit);
            }
        }
        REQUIRE_THROWS(verify_hr_asset_bytes(bytes + "x"));
    }
    REQUIRE(count == 5);
}
TEST_CASE("asset reader enforces structural limits independent of footer") {
    constexpr std::size_t table = 68, tree = 104;
    auto bytes = encode_hr_asset(SheetText{sheet}, false);
    auto malformed = [&](std::size_t pos, std::uint64_t value, int width = 4) {
        auto b = bytes;
        put(b, pos, value, width);
        seal(b);
        return b;
    };
    REQUIRE_THROWS(decode_hr_asset(malformed(8, 2, 2)));
    REQUIRE_THROWS(decode_hr_asset(malformed(12, 65536)));
    REQUIRE_NOTHROW(decode_hr_asset(malformed(12, 1)));
    REQUIRE_NOTHROW(decode_hr_asset(malformed(10, 9, 2)));
    REQUIRE_THROWS(decode_hr_asset(malformed(24, 0xffffffffu)));
    REQUIRE_THROWS(decode_hr_asset(malformed(tree + 8, get(bytes, table + 8), 8)));
    REQUIRE_THROWS(decode_hr_asset(malformed(tree + 24, UINT64_MAX, 8)));
    REQUIRE_THROWS(decode_hr_asset(malformed(tree + 4, 2)));
    REQUIRE_THROWS(decode_hr_asset(malformed(tree + 32, 0)));
    auto damaged = read_bytes(fs::path(KR_ASSET_CORPUS) / "pad.hr_fp");
    damaged.at(234) ^= 16;
    seal(damaged);
    REQUIRE_THROWS_WITH(verify_hr_asset_bytes(damaged), "section CRC mismatch");
    auto pos = get(bytes, table + 8);
    for (auto prefix :
         {"\x80\0"s, "\xff\xff\xff\xff\xff\xff\xff\xff\xff\x02"s, "\x01\xff\x7f"s, "\x01\x02\xc0\x80"s}) {
        auto b = bytes;
        b.replace(pos, prefix.size(), prefix);
        reseal_section(b, table);
        REQUIRE_THROWS(decode_hr_asset(b));
    }
    auto b = bytes;
    b[get(b, tree + 8)] = 0;
    reseal_section(b, tree);
    REQUIRE_THROWS(decode_hr_asset(b));
    b = encode_hr_asset(SheetText{sheet});
    auto compressed = b[tree + 4] ? tree : table;
    REQUIRE(b[compressed + 4] == 1);
    put(b, get(b, compressed + 8), 128, 3);
    seal(b);
    REQUIRE_THROWS(decode_hr_asset(b));
    put(b, compressed + 24, UINT64_MAX, 8);
    seal(b);
    REQUIRE_THROWS(decode_hr_asset(b));
    for (auto field :
         {&HrAssetLimits::max_file_bytes, &HrAssetLimits::max_section_bytes,
          &HrAssetLimits::max_uncompressed_bytes, &HrAssetLimits::max_sections, &HrAssetLimits::max_strings,
          &HrAssetLimits::max_string_bytes, &HrAssetLimits::max_depth, &HrAssetLimits::max_nodes}) {
        HrAssetLimits limits;
        limits.*field = 1;
        REQUIRE_THROWS(decode_hr_asset(bytes, limits));
    }
    REQUIRE_THROWS(detect_hr_asset_kind("a.hr_sym", bytes));
    REQUIRE_THROWS(encode_hr_asset(SheetText{sym}));
    REQUIRE_THROWS(encode_hr_asset(SheetText{"(kicad_sch (x)"}));
    REQUIRE_THROWS(encode_hr_asset(SheetText{"(kicad_sch \"abc)"}));
    REQUIRE_THROWS(encode_hr_asset(SheetText{"(kicad_sch \0)"s}));
    REQUIRE_THROWS(encode_hr_asset(SheetText{"(kicad_sch \xed\xa0\x80)"}));
    REQUIRE_THROWS(encode_hr_asset(import_text(Kind::project, "{\"broken\":}")));
}
TEST_CASE("atomic replacement preserves the previous file on failure") {
    Temp t;
    auto path = t.dir / "test.hr_sch";
    write_atomic(path, "previous");
    REQUIRE_THROWS(write_hr_asset_file(path, SymbolText{sym}));
    REQUIRE(read_bytes(path) == "previous");
    write_hr_asset_file(path, SheetText{sheet});
    REQUIRE(inspect_hr_asset_file(path).source_bytes == sheet.size());
    auto before = read_bytes(path);
    REQUIRE_THROWS(write_hr_asset_file(path, SheetText{"(bad)"}));
    REQUIRE(read_bytes(path) == before);
    // Force replacement failure after the temporary file was flushed.
    auto occupied = t.dir / "existing";
    fs::create_directory(occupied);
    write_atomic(occupied / "kept", "previous");
    REQUIRE_THROWS(write_atomic(occupied, "new"));
    REQUIRE(read_bytes(occupied / "kept") == "previous");
    REQUIRE(std::distance(fs::directory_iterator(t.dir), fs::directory_iterator{}) == 2);
}

TEST_CASE("asset CLI converts, verifies, indexes, extracts and pins files") {
    Temp t;
    auto path = [&](const std::string& name) { return t.dir / name; };
    auto cli = [&](const std::string& command) {
        std::string line = "cd ";
#ifdef _WIN32
        line += "/d ";
#endif
        line += "\"" + t.dir.string() + "\" && \"" KR_ASSET_CLI "\" " + command + " > cli.log 2>&1";
        return std::system(line.c_str());
    };
    write_atomic(path("s.kicad_sch"), sheet);
    write_atomic(path("f.kicad_mod"), mod);
    write_atomic(path("g.kicad_sym"), sym);
    write_atomic(path("p.kicad_pro"), json);
    write_atomic(path("b.hr"), "board bytes");
    for (auto& [src, dest] : std::map<std::string, std::string>{{"s.kicad_sch", "s.hr_sch"},
                                                                {"g.kicad_sym", "g.hr_sym"},
                                                                {"f.kicad_mod", "f.hr_fp"},
                                                                {"p.kicad_pro", "p.hr_pro"}}) {
        REQUIRE(cli("convert " + src + " " + dest) == 0);
        REQUIRE(cli("convert " + dest + " copy-" + src) == 0);
        REQUIRE(read_bytes(path(src)) == read_bytes(path("copy-" + src)));
    }
    REQUIRE(cli("pack-lib bundle.hr_lib g.kicad_sym f.kicad_mod") == 0);
    REQUIRE(cli("pack-lib again.hr_lib f.kicad_mod g.kicad_sym") == 0);
    REQUIRE(read_bytes(path("bundle.hr_lib")) == read_bytes(path("again.hr_lib")));
    REQUIRE(cli("extract-lib bundle.hr_lib out") == 0);
    REQUIRE(read_bytes(path("out/g.kicad_sym")) == sym);
    REQUIRE(read_bytes(path("out/f.kicad_mod")) == mod);
    REQUIRE(cli("pack-project a.hr_pro --board b.hr --schematic s.hr_sch --lib bundle.hr_lib --lib f.hr_fp "
                "--lib g.hr_sym --kicad-pro p.kicad_pro") == 0);
    auto p = std::get<HrProjectManifest>(read_hr_asset_file(path("a.hr_pro")));
    REQUIRE(p.references.size() == 5);
    for (auto& [name, sha] : p.references)
        REQUIRE(sha == kr::input_sha256(read_bytes(path(name))));
    REQUIRE(p.project_json == json);
    REQUIRE(cli("inspect bundle.hr_lib") == 0);
    REQUIRE(read_bytes(path("cli.log")).find("\"symbols\":1") != std::string::npos);
    REQUIRE(cli("verify a.hr_pro") == 0);
    auto damaged = read_bytes(path("a.hr_pro"));
    damaged.back() ^= 1;
    write_atomic(path("a.hr_pro"), damaged);
    REQUIRE(cli("verify a.hr_pro") != 0);
    REQUIRE(cli("convert s.hr_sch wrong.kicad_sym") != 0);
    write_hr_asset_file(path("unsafe.hr_lib"), HrLibrary{{"../escape.kicad_mod", FootprintText{mod}}});
    REQUIRE(cli("extract-lib unsafe.hr_lib out") != 0);
    REQUIRE_FALSE(fs::exists(path("escape.kicad_mod")));
}

TEST_CASE("installed demo sheets and projects retain every byte") {
#ifdef _MSC_VER
    char* value = nullptr;
    REQUIRE(_dupenv_s(&value, nullptr, "KR_ASSET_DEMOS") == 0);
    fs::path root = value ? value : "";
    std::free(value);
#else
    auto value = std::getenv("KR_ASSET_DEMOS");
    fs::path root = value ? value : "";
#endif
    if (root.empty())
        SKIP("set KR_ASSET_DEMOS to the installed demos directory");
    for (auto name : {"pic_programmer", "video", "interf_u", "complex_hierarchy"}) {
        CAPTURE(name);
        for (auto kind : {Kind::project, Kind::schematic}) {
            auto file = fs::path(root) / name /
                        (std::string(name) + (kind == Kind::project ? ".kicad_pro" : ".kicad_sch"));
            auto source = read_bytes(file);
            auto bytes = encode_hr_asset(import_text(kind, source));
            REQUIRE(bytes.size() < source.size());
            auto decoded = decode_hr_asset(bytes);
            REQUIRE(export_text(decoded) == source);
        }
        kr::SchematicEditor::Files originals, restored;
        auto folder = root / name;
        for (const auto& entry : fs::recursive_directory_iterator(folder)) {
            if (entry.path().extension() != ".kicad_sch")
                continue;
            auto key = entry.path().lexically_relative(folder).generic_string();
            originals[key] = read_bytes(entry.path());
            auto a = decode_hr_asset(encode_hr_asset(SheetText{originals[key]}));
            restored[key] = export_text(a);
        }
        auto file = std::string(name) + ".kicad_sch";
        auto before = kr::extract_schematic_netlist_memory(file, originals);
        auto after = kr::extract_schematic_netlist_memory(file, restored);
        REQUIRE(after.loaded_sheets == before.loaded_sheets);
        REQUIRE(after.components.size() == before.components.size());
        REQUIRE_FALSE(before.nets.empty());
        REQUIRE(after.nets.size() == before.nets.size());
        for (std::size_t i = 0; i < before.nets.size(); ++i) {
            REQUIRE(after.nets[i].name == before.nets[i].name);
            REQUIRE(after.nets[i].nodes == before.nets[i].nodes);
        }
    }
}
} // namespace
