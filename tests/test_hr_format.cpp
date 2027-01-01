// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/hr_format.hpp"
#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/gui_pcb.hpp"
#include "kr/gui_options.hpp"
#include "kr/gui_quick_view.hpp"
#include "kr/native_board_model.hpp"
#include "route_checks.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace {
using namespace kr;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

const std::string source = "# exact layout\r\n" R"((kicad_pcb (version 20260206)
  (layers (0 F.Cu signal) (2 B.Cu signal)) (net 1 SIG)
  (gr_rect (start 0 0) (end 24 16) (layer Edge.Cuts))
  (footprint R (layer F.Cu) (at 4 8) (property Reference R1)
    (pad 1 smd roundrect (at 0 0) (size 2 1) (roundrect_rratio 0.25) (layers F.Cu) (net 1))
    (pad 2 connect rect (at 16 0) (size 1 1) (layers F.Cu) (net 1)))
  (property "title" "µm \"exact\"")
  (gr_line (start -0 2.000000001) (end -1.000001 1e-7) (layer F.SilkS))
))" "\r\n";

struct Files {
    fs::path dir = fs::temp_directory_path() /
        ("kr-hr-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::path board = dir / "sample.kicad_pcb";
    fs::path binary = dir / "sample.hr";
    Files() {
        REQUIRE(fs::create_directory(dir));
        std::ofstream out(board, std::ios::binary);
        out << source;
        REQUIRE(out.good());
    }
    ~Files() {
        std::error_code ec;
        fs::remove_all(dir, ec);
        CHECK_FALSE(ec);
    }
};

std::size_t field(const std::string& s, std::size_t pos, unsigned width = 8) {
    std::size_t n = 0;
    while (width) n = n * 256 + static_cast<unsigned char>(s.at(pos + --width));
    return n;
}

void patch(std::string& s, std::size_t pos, std::uint64_t n, unsigned width = 8) {
    for (unsigned i = 0; i < width; ++i, n >>= 8) s.at(pos + i) = static_cast<char>(n & 255);
}

// Independent bitwise CRC for tests that need to pass the outer checks.
std::uint32_t checksum(std::string_view bytes) {
    std::uint32_t v = 0xffffffffu;
    for (unsigned char b : bytes) {
        v ^= b;
        for (int bit = 0; bit < 8; ++bit) v = (v >> 1) ^ ((v & 1) ? 0x82f63b78u : 0u);
    }
    return ~v;
}

void seal(std::string& bytes, std::size_t entry = 0) {
    if (entry) {
        const auto section = std::string_view(bytes).substr(field(bytes, entry + 8), field(bytes, entry + 16));
        patch(bytes, entry + 32, checksum(section), 4);
    }
    patch(bytes, 28, checksum(std::string_view(bytes).substr(0, 28)), 4);
    const auto end = bytes.size() - 40;
    const auto hash = input_sha256(std::string_view(bytes).substr(0, end));
    for (std::size_t i = 0; i < 32; ++i)
        bytes[end + i] = static_cast<char>(std::stoul(hash.substr(i * 2, 2), nullptr, 16));
}

TEST_CASE("HR preserves syntax, coordinates, unknown fields and native board facts", "[hr]") {
    const auto pcb = read_kicad_pcb(source);
    for (const bool compress : {false, true}) {
        const auto bytes = write_hr_bytes(pcb, {compress});
        CHECK(bytes == write_hr_bytes(pcb, {compress}));
        CHECK(bytes.starts_with(hr_magic));
        CHECK(inspect_hr_bytes(bytes).footprints == 1);
        CHECK(inspect_hr_bytes(bytes).board_bytes == source.size());
        CHECK(detect_board_format("sample.bin", bytes) == BoardFormatKind::HyperRouteHr);
        CHECK(detect_board_format("sample.HR") == BoardFormatKind::HyperRouteHr);
        CHECK(std::string(board_format_name(BoardFormatKind::HyperRouteHr)) == "hr");
        const auto copy = read_hr_bytes(bytes);
        CHECK(copy.serialize() == source);
        CHECK(board_facts(copy) == board_facts(pcb));
        CHECK(write_hr_bytes(copy, {compress}) == bytes);
        CHECK(read_hr_input(bytes, "a.hr").reference_pads() == read_kicad_input(source, "a").reference_pads());
        CHECK_THROWS_AS(read_hr_input(source, "a.hr"), HrError);
    }
    const auto opaque = read_kicad_pcb("(kicad_pcb (opaque_future 1.20))", UnknownBoardToken::Preserve);
    const auto bytes = write_hr_bytes(opaque);
    CHECK_THROWS(read_hr_bytes(bytes));
    CHECK(read_hr_bytes(bytes, {}, UnknownBoardToken::Preserve).raw_text == opaque.raw_text);
    const auto nested = read_kicad_pcb("(kicad_pcb #comment\n (property \"n\" \"a\nb\")\n (net 2 \"ñ\"))#eof");
    const auto restored = read_hr_bytes(write_hr_bytes(nested));
    REQUIRE(restored.raw_text == nested.raw_text);
    CHECK(restored.root.items.back().line == nested.root.items.back().line);
    CHECK_THROWS_AS(write_hr_bytes(read_kicad_pcb("(kicad_pcb (segment (net 42)))")), HrError);
    CHECK_THROWS_AS(write_hr_bytes(read_kicad_pcb("(kicad_pcb (segment (layer Bad.Cu)))")), HrError);
}

TEST_CASE("HR rejects single bit changes, truncation, extra bytes and invalid directories", "[hr]") {
    const auto good = write_hr_bytes(read_kicad_pcb(source));
    for (std::size_t i = 0; i < good.size(); ++i) {
        CAPTURE(i);
        auto copy = good;
        copy[i] ^= 1;
        CHECK_THROWS(read_hr_bytes(copy));
        CHECK_THROWS(read_hr_bytes(std::string_view(good).substr(0, i)));
    }
    CHECK_THROWS(read_hr_bytes(good + "x"));
    auto bad = good;
    bad[8] = 2;
    seal(bad);
    CHECK_THROWS_WITH(read_hr_bytes(bad), ContainsSubstring("version"));
    bad = good;
    bad[15] = 1;
    seal(bad);
    CHECK_THROWS_WITH(read_hr_bytes(bad), ContainsSubstring("flags"));
    bad = good;
    bad[12] = 1;
    seal(bad);
    CHECK(read_hr_bytes(bad).raw_text == source);
    bad = good;
    patch(bad, 24, 65535, 4);
    CHECK_THROWS_WITH(read_hr_bytes(bad), ContainsSubstring("count"));
    bad = good;
    std::swap_ranges(bad.begin() + 32, bad.begin() + 68, bad.begin() + 68);
    CHECK_THROWS_WITH(read_hr_bytes(bad), ContainsSubstring("section"));
    bad = good;
    patch(bad, 76, field(good, 40));
    CHECK_THROWS_WITH(read_hr_bytes(bad), ContainsSubstring("extent"));
    bad = good;
    patch(bad, 72, 1, 4);
    patch(bad, 92, UINT64_MAX);
    CHECK_THROWS_WITH(read_hr_bytes(bad), ContainsSubstring("limit"));
    bad = good;
    bad[bad.size() - 41] ^= 1;
    seal(bad);
    CHECK_THROWS_WITH(read_hr_bytes(bad), ContainsSubstring("CRC32C"));
    CHECK(inspect_hr_bytes(bad).board_bytes == source.size());
    for (int i = 0; i < 6; ++i) {
        HrReadLimits limits;
        std::size_t* caps[]{&limits.file_bytes, &limits.section_bytes, &limits.total_bytes,
                            &limits.board_bytes, &limits.strings, &limits.entities};
        *caps[i] = 1;
        CHECK_THROWS_AS(read_hr_bytes(good, limits), HrError);
    }
}

TEST_CASE("HR validates inner fields even with recalculated checksums", "[hr]") {
    const auto good = write_hr_bytes(read_kicad_pcb(source), {false});
    constexpr std::size_t table = 68, order = 104;
    auto bad = good;
    bad.replace(field(good, table + 8), 10, 10, static_cast<char>(255));
    seal(bad, table);
    CHECK_THROWS_WITH(read_hr_bytes(bad), ContainsSubstring("overflow"));
    bad = good;
    bad[field(good, order + 8)] = 127;
    seal(bad, order);
    CHECK_THROWS_WITH(read_hr_bytes(bad), ContainsSubstring("index"));
    bad = good;
    bad[field(good, order + 8) + field(good, order + 16) - 1] = static_cast<char>(128);
    seal(bad, order);
    CHECK_THROWS_WITH(read_hr_bytes(bad), ContainsSubstring("truncated"));
    for (const char c : {'\0', static_cast<char>(0xc0), static_cast<char>(0xff)}) {
        bad = good;
        bad.at(good.find("title")) = c;
        seal(bad, table);
        CHECK_THROWS_WITH(read_hr_bytes(bad), ContainsSubstring("utf8"));
    }
    bad = good;
    bad.at(good.find("# exact")) = '(';
    seal(bad, table);
    CHECK_THROWS_WITH(read_hr_bytes(bad), ContainsSubstring("gap"));
    bad = good;
    bad.at(good.find("kicad_pcb") + 2) = ')';
    seal(bad, table);
    CHECK_THROWS_WITH(read_hr_bytes(bad), ContainsSubstring("atom"));
    bad = write_hr_bytes(read_kicad_pcb(source));
    std::size_t entry = table;
    while (entry < 428 && !field(bad, entry + 4, 4)) entry += 36;
    REQUIRE(entry < 428);
    patch(bad, field(bad, entry + 8), 128, 3);
    seal(bad);
    CHECK_THROWS_WITH(read_hr_bytes(bad), ContainsSubstring("distance"));
}

TEST_CASE_METHOD(Files, "HR replaces atomically and preserves a destination on refusal", "[hr]") {
    const auto pcb = read_kicad_pcb(source);
    write_hr_file(binary, pcb, {false});
    CHECK(inspect_hr_file(binary).footprints == 1);
    HrReadLimits tiny;
    tiny.file_bytes = 8;
    CHECK_THROWS_AS(inspect_hr_file(binary, tiny), HrError);
    CHECK_THROWS_AS(read_hr_file(binary, tiny), HrError);
    CHECK_THROWS(write_hr_file(binary, KiCadPcb{}));
    CHECK(read_file(binary.string()) == write_hr_bytes(pcb, {false}));
    write_hr_file(binary, pcb);
    CHECK(read_file(binary.string()) == write_hr_bytes(pcb));
    CHECK_THROWS(write_hr_file(dir, pcb));
    CHECK_THROWS(read_hr_file(dir / "missing.hr"));
    CHECK(read_hr_file(binary).raw_text == source);
    CHECK(std::distance(fs::directory_iterator(dir), fs::directory_iterator{}) == 2);
}

TEST_CASE_METHOD(Files, "HR desktop save, reload, edit and conflict detection", "[hr][gui_document]") {
    std::ofstream(dir / "sample.kicad_pro") << "{}";
    GuiOptionState state;
    state.set_string("pcb_in", board.string());
    state.set_string("save_hr", binary.string());
    CHECK(gui_validate_state(state).empty());
    CHECK(gui_build_cli_args(state) == std::vector<std::string>{"--pcb-in", board.string(), "--save-hr", binary.string()});
    state.set_string("inspect_hr", binary.string());
    CHECK_FALSE(gui_validate_state(state).empty());
    GuiOptionState hyp_state;
    hyp_state.set_string("pcb_in", board.string());
    hyp_state.set_string("export_hyp", (dir / "sample.hyp").string());
    CHECK(gui_validate_state(hyp_state).empty());
    CHECK(gui_build_cli_args(hyp_state) ==
          std::vector<std::string>{"--pcb-in", board.string(), "--export-hyp", (dir / "sample.hyp").string()});
    GuiOptionState cuts_state;
    cuts_state.set_double("cut_max_gap_mm", 1.25);
    CHECK_FALSE(gui_validate_state(cuts_state).empty());
    cuts_state.set_bool("audit_cuts", true);
    cuts_state.set_string("pcb_in", board.string());
    CHECK(gui_validate_state(cuts_state).empty());
    cuts_state.set_bool("estimate", true);
    CHECK_FALSE(gui_validate_state(cuts_state).empty());
    GuiOptionState aging_state;
    aging_state.set_int("aging_years", 10);
    aging_state.set_string("pcb_in", board.string());
    CHECK(gui_validate_state(aging_state).empty());
    CHECK(gui_build_cli_args(aging_state) ==
          std::vector<std::string>{"--pcb-in", board.string(), "--aging-years", "10"});
    GuiOptionState spoke_state;
    spoke_state.set_bool("protect_thermal_spokes", true);
    CHECK(gui_has_validation_errors(gui_validate_state(spoke_state)));
    spoke_state.set_string("pcb_in", board.string());
    spoke_state.set_string("pcb_out", (dir / "spokes.kicad_pcb").string());
    CHECK(gui_validate_state(spoke_state).empty());
    CHECK(gui_build_cli_args(spoke_state) ==
          std::vector<std::string>{"--pcb-in", board.string(), "--pcb-out", (dir / "spokes.kicad_pcb").string(),
                                   "--protect-thermal-spokes"});
    GuiDocument doc;
    doc.open(board);
    doc.save_as(binary);
    CHECK(doc.path() == binary);
    CHECK(read_hr_file(binary).raw_text == source);
    write_hr_file(binary, read_kicad_pcb(source), {false});
    doc.open(binary);
    GuiPcb view;
    view.load(doc.snapshot(), true);
    CHECK(view.board().footprints.size() == 1);
    GuiCommand command;
    command.base_revision = doc.revision();
    command.edits.upsert_properties.push_back({"Revision", "B"});
    doc.stage(command);
    doc.accept();
    doc.save();
    doc.open(binary);
    CHECK(doc.snapshot().design->board.find("Revision") != std::string::npos);
    CHECK(doc.snapshot().design->project == "{}");
    GuiQuickBoardScene scene;
    std::string message;
    CHECK_FALSE(gui_load_quick_board_file((dir / "missing.hr").string(), scene, message));
    CHECK_FALSE(message.empty());
    CHECK(gui_load_quick_board_file(binary.string(), scene, message));
    CHECK(gui_default_routed_pcb_path(binary.string()).ends_with(".routed.hr"));
    doc.save_as(dir / "export.kicad_pcb");
    CHECK(read_file((dir / "export.kicad_pcb").string()) == read_hr_file(binary).raw_text);
    doc.open(binary);
    write_hr_file(binary, read_kicad_pcb(source));
    CHECK_THROWS(doc.save());
}

TEST_CASE_METHOD(Files, "HR CLI conversion, inspection, native route and export", "[hr][native_board]") {
    std::ostringstream out, err;
    auto run = [&](const std::vector<std::string>& args) {
        out.str("");
        err.str("");
        const int rc = run_cli(args, out, err);
        INFO(err.str());
        REQUIRE(rc == kExitOk);
    };
    run({"--pcb-in", board.string(), "--save-hr", binary.string()});
    run({"--inspect-hr", binary.string()});
    REQUIRE(out.str().find("\"verified\":true") != std::string::npos);
    const auto copy = (dir / "copy.kicad_pcb").string();
    run({"--export-kicad", copy, "--pcb-in", binary.string()});
    CHECK(read_file(copy) == source);
    const auto model = load_native_board_for_routing(binary.string());
    const auto opt = model.options();
    const auto result = route_board(model.board, opt);
    CHECK(verify_routes(model.board, result, opt).empty());
    CHECK(krtest::copper_connected(model.board, result, model.board.net_index("SIG"), true));
    const auto baseline = (dir / "base.kicad_pcb").string();
    run({"--pcb-in", board.string(), "--pcb-out", baseline, "--threads", "1"});
    for (const bool complete : {false, true}) {
        const auto path = (dir / (complete ? "complete.hr" : "routed.hr")).string();
        std::vector<std::string> args{"--pcb-in", binary.string(), "--pcb-out", path, "--threads", "1"};
        if (complete) args.push_back("--require-complete");
        run(args);
        const auto routed = read_hr_file(path);
        REQUIRE_FALSE(routed.segments.empty());
        CHECK(routed.raw_text == read_file(baseline));
    }
    run({"--pcb-in", binary.string(), "--pcb-out", (dir / "auto.hr").string(), "--autoroute", "--threads", "1"});
    CHECK_FALSE(read_hr_file(dir / "auto.hr").segments.empty());
    CHECK(run_cli({"--inspect-hr", board.string()}, out, err) != kExitOk);
    CHECK(run_cli({"--pcb-in", binary.string(), "--save-hr", binary.string()}, out, err) == kExitUsage);
    CHECK(run_cli({"--inspect-hr", binary.string(), "--help"}, out, err) == kExitUsage);
}

TEST_CASE("HR preserves installed demonstration boards byte for byte", "[hr][hr_demos]") {
#ifdef _MSC_VER
    char* value = nullptr;
    std::size_t length = 0;
    REQUIRE(_dupenv_s(&value, &length, "KR_HR_DEMOS") == 0);
    const std::string directory = value ? value : "";
    std::free(value);
    const auto* root = directory.empty() ? nullptr : directory.c_str();
#else
    const auto* root = std::getenv("KR_HR_DEMOS");
#endif
    if (!root) SKIP("Set KR_HR_DEMOS to the installed demos directory");
    for (const std::string name : {"pic_programmer", "video", "interf_u", "complex_hierarchy",
                                   "kit-dev-coldfire-xilinx_5213"}) {
        CAPTURE(name);
        const auto path = fs::path(root) / name / (name + ".kicad_pcb");
        if (name.starts_with("kit-dev") && !fs::exists(path)) continue;
        const auto raw = read_file(path.string());
        const auto pcb = read_kicad_pcb(raw, UnknownBoardToken::Preserve);
        const auto bytes = write_hr_bytes(pcb);
        const auto copy = read_hr_bytes(bytes, {}, UnknownBoardToken::Preserve);
        CHECK(copy.serialize() == raw);
        CHECK(board_facts(copy) == board_facts(pcb));
        CHECK(write_hr_bytes(copy) == bytes);
        CHECK(bytes.size() < raw.size());
    }
}
}  // namespace
