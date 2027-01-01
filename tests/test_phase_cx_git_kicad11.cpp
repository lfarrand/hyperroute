// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/kicad11_schema_preserve.hpp"
#include "kr/project_git_sidebar.hpp"
#include "kr/gui_document.hpp"

#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>

namespace {
namespace fs = std::filesystem;
using namespace kr;

struct Workspace {
    fs::path root = fs::temp_directory_path() / ("cx-" + std::to_string(std::random_device{}()));
    Workspace() { REQUIRE(fs::create_directory(root)); }
    ~Workspace() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    void put(const fs::path& path, const std::string& text = "content") {
        fs::create_directories((root / path).parent_path());
        std::ofstream(root / path, std::ios::binary) << text;
    }
    std::string get(const fs::path& path) const {
        std::ifstream in(root / path, std::ios::binary);
        return {std::istreambuf_iterator<char>(in), {}};
    }
#ifdef __linux__
    void init() {
        REQUIRE(setenv("CX_TEST_ROOT", root.c_str(), 1) == 0);
        REQUIRE(std::system(R"(cd "$CX_TEST_ROOT" && git init -q -b main &&
            git config user.name Test && git config user.email test@example.invalid)") == 0);
    }
#endif
};

TEST_CASE("Refresh indexes the working tree in path order", "[project_git]") {
    Workspace w;
    using K = ProjectFileKind;
    const std::vector<ProjectEntry> expected{
        {"A.kicad_sch", K::Schematic}, {"B.KICAD_PCB", K::Board}, {"C.kicad_dru", K::Rules},
        {"D.kicad_pro", K::Rules},     {"E.hrjob", K::Jobset},    {"fab", K::Directory},
        {"fab/BOM.csv", K::Bom},       {"fab/CPL.csv", K::Cpl},   {"fab/a.drl", K::Drill},
        {"fab/a.gbr", K::Gerber},      {"fab/a.gtl", K::Gerber},  {"notes", K::Other}};
    for (auto it = expected.rbegin(); it != expected.rend(); ++it)
        if (it->kind != K::Directory) w.put(it->relative_path);
    for (auto name : {".git/config", "build/a", "cmake-build-test/b", "a.tmp", "~lock"}) w.put(name);
    auto actual = project_tree(w.root);
    REQUIRE(actual.size() == expected.size());
    for (std::size_t i = 0; i < expected.size(); ++i) {
        CHECK(actual[i].kind == expected[i].kind);
        CHECK(actual[i].relative_path == expected[i].relative_path);
    }
    w.put("fab/z.pos");
    CHECK(project_tree(w.root).size() == expected.size() + 1);
}

#ifdef __linux__
TEST_CASE("Local commands use literal arguments and refuse dirty branch changes", "[project_git]") {
    Workspace w;
    ProjectGitSidebar panel(w.root);
    CHECK_FALSE(panel.run("status").ok());
    CHECK_FALSE(panel.set_merge_driver(true).ok());
    w.init();
    for (auto command : {"push", "fetch", "pull", "clone", "remote", "ls-remote", "switch", "-c", "add -A"})
        CHECK(panel.run(command).output.starts_with("Offline"));
    const std::string file = "-board; echo surprise *";
    w.put(file);
    w.put("other");
    CHECK(panel.run("status").output.find("# branch.head main") != std::string::npos);
    CHECK_FALSE(panel.run("stage", std::string("x\0y", 3)).ok());
    REQUIRE(panel.run("stage", file).ok());
    CHECK(panel.run("staged-diff").output.find("surprise") != std::string::npos);
    w.put(".git/hooks/pre-commit", "#!/bin/sh\nexit 1\n");
    fs::permissions(w.root / ".git/hooks/pre-commit", fs::perms::owner_all);
    auto first = panel.run("commit", "first $(false)");
    INFO(first.output);
    REQUIRE(first.ok());
    CHECK(panel.run("status").output.find("? other") != std::string::npos);
    REQUIRE(std::system(R"(git -C "$CX_TEST_ROOT" branch design)") == 0);
    CHECK(panel.run("branch").output == "design\nmain\n");
    GuiDocument document;
    CHECK(panel.switch_branch("design", document, true).output.find("unsaved") != std::string::npos);
    CHECK_FALSE(panel.run("checkout", "design").ok());
    CHECK_FALSE(panel.switch_branch("origin/main", document, false).ok());
    CHECK_FALSE(panel.switch_branch("--force", document, false).ok());
    CHECK(panel.run("status").output.find("head main") != std::string::npos);
    REQUIRE(panel.switch_branch("design", document, false).ok());
    w.put(file, "new");
    CHECK(panel.run("diff").output.find("surprise") != std::string::npos);
    REQUIRE(panel.run("add", file).ok());
    REQUIRE(panel.run("commit", "second").ok());
    REQUIRE(panel.switch_branch("main", document, false).ok());
    CHECK(w.get(file) == "content");

    // An external clean filter inherits the socket restriction. No connection
    // is attempted, even if isolation regresses.
    w.put(".gitattributes", "*.check filter=localtest\n");
    w.put("probe.check");
    w.put("probe.py", R"(import socket, sys
try:
    socket.socket()
except PermissionError:
    sys.stdout.buffer.write(sys.stdin.buffer.read())
else:
    sys.exit(1)
)");
    std::ofstream(w.root / ".git/config", std::ios::app)
        << "[filter \"localtest\"]\n clean = python3 probe.py\n required = true\n";
    REQUIRE(panel.run("add", "probe.check").ok());
}

TEST_CASE("The merge driver owns only its managed entries", "[project_git]") {
    Workspace w;
    w.init();
    ProjectGitSidebar panel(w.root);
    const auto file = ".gitattributes";
    CHECK_FALSE(panel.set_merge_driver(true, "cmd; false").ok());
    REQUIRE(panel.set_merge_driver(true).ok());
    CHECK(w.get(".git/config").find("hyperroute-merge %O %A %B") != std::string::npos);
    auto installed = w.get(file);
    CHECK(installed.find("*.kicad_pcb merge=hyperroute") != std::string::npos);
    REQUIRE(panel.set_merge_driver(true).ok());
    CHECK(w.get(file) == installed);
    CHECK_FALSE(panel.set_merge_driver(true, "other").ok());
    w.put(file, installed + installed);
    CHECK_FALSE(panel.set_merge_driver(false).ok());
    w.put(file, installed);
    REQUIRE(panel.set_merge_driver(false).ok());
    CHECK_FALSE(fs::exists(w.root / file));
    CHECK(w.get(".git/config").find("hyperroute") == std::string::npos);
    REQUIRE(panel.set_merge_driver(false).ok());
    const std::string prior = "*.csv text\r\n*.txt text";
    w.put(file, prior);
    w.put(".gitattributes.lock");
    CHECK_FALSE(panel.set_merge_driver(true).ok());
    CHECK(w.get(".git/config").find("hyperroute") == std::string::npos);
    fs::remove(w.root / ".gitattributes.lock");
    REQUIRE(panel.set_merge_driver(true).ok());
    REQUIRE(panel.set_merge_driver(false).ok());
    CHECK(w.get(file) == prior);
    fs::remove(w.root / file);
    fs::create_directory(w.root / file);
    CHECK_FALSE(panel.set_merge_driver(true).ok());
    fs::remove(w.root / file);
    fs::create_symlink("notes", w.root / file);
    CHECK_FALSE(panel.set_merge_driver(true).ok());
}
#endif

TEST_CASE("Preview data retains byte spans and denies unsupported edits", "[kicad11]") {
    const std::string source = R"pcb((kicad_pcb (version 20270101)
      # (constraint (locked yes))
      (gr_ellipse (center 1 2) (radius 3 4) (stroke (end_cap round)))
      (zone (thieving (spacing 0.2) (array 4 6)))
      (footprint "a" (uuid f) (property "Reference" "J1")
        (fp_ellipse (center 0 0) (radius 2 1) (stroke (end_cap flat)))
        (pin_to_pad_map (entry "A" "1") (entry "B" "2"))
        (scale 2 0.5) (pad "1" smd rect (uuid P)))
      (gr_line (stroke (end_cap square)))
      (constraint (uuid c) (locked yes) (targets "track" (object (uuid v))))
      (locked_constraint "hole" (distance 3))
      (constraint (locked no) (target free))
      (future "escaped \"(scale 99)\"")
    ))pcb";
    KiCad11Schema schema(source);
    CHECK(KiCad11Schema(schema.save()).save() == source);
    CHECK(schema.version() == "20270101");
    const auto& p = schema.primitives();
    REQUIRE(p.size() == 11);
    CHECK(p[0].kind == PreviewKind::Ellipse);
    CHECK(p[0].fields.find("center")->number_at(2) == 2);
    CHECK(p[1].cap == "round");
    CHECK(p[2].kind == PreviewKind::Thieving);
    CHECK(p[2].fields.find("array")->number_at(2) == 6);
    CHECK(p[3].fields.head() == "fp_ellipse");
    CHECK(p[4].cap == "flat");
    CHECK(p[5].fields.find_all("entry").at(1)->atom_at(2) == "2");
    CHECK(p[6].scale == std::vector<double>{2, 0.5});
    CHECK(p[7].cap == "square");
    for (auto& primitive : p) {
        CHECK(source.at(primitive.diagnostic.offset) == '(');
        CHECK_FALSE(primitive.diagnostic.message.empty());
    }
    for (auto target : {"f", "P", "J1", ""})
        REQUIRE(schema.check_mutation(target).value().code == PreviewSupport::ScaledFootprint);
    for (auto target : {"c", "track", "v", "hole"})
        REQUIRE(schema.check_mutation(target).value().code == PreviewSupport::LockedConstraint);
    CHECK_FALSE(schema.check_mutation("free"));
    CHECK(schema.save() == source);
}

TEST_CASE("A refused preview save leaves the file intact", "[kicad11][item916]") {
    Workspace w;
    const auto path = (w.root / "board.kicad_pcb").string();
    const std::string text = R"((kicad_pcb (version 20270101)
      (gr_ellipse (center 0 0) (radius 1 2) (stroke (cap flat)))
      (zone (thieving (array 2 3)))
      (footprint "F" (uuid f) (pin_to_pad A 1) (scale 2))
      (constraint (locked yes) (target f))
    ))";
    constexpr auto policy = UnknownBoardToken::Preview;
    const auto pcb = read_kicad_pcb(text, policy);
    write_kicad_pcb_file(path, pcb);
    CHECK(w.get("board.kicad_pcb") == text);
    KiCadEditSet edits;
    edits.append_raw_elements.push_back(
        R"((segment (start 4 4) (end 5 5) (layer "F.Cu") (width 0.2) (net "free")))");
    write_kicad_pcb_file(path, pcb, edits);
    const auto saved = w.get("board.kicad_pcb");
    const auto after = read_kicad_pcb(saved, policy);
    REQUIRE(after.segments.size() == 1);
    REQUIRE(after.preview->primitives.size() == 6);
    edits = {};
    edits.remove_top_level_indices.push_back(after.footprints.at(0).top_level_index);
    CHECK_THROWS_AS(write_kicad_pcb_file(path, after, edits), std::invalid_argument);
    CHECK(w.get("board.kicad_pcb") == saved);
}

TEST_CASE("KiCad 10 model scale is unrelated to instance scaling", "[kicad11]") {
    Workspace w;
    const std::string text =
        "(kicad_pcb (version 20260206)\r\n (generator \"pcbnew\") "
        "(layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal)) "
        "(footprint \"R\" (layer \"F.Cu\") (at 1 2) (model \"R.step\" (scale (xyz 2 2 2)))))\r\n";
    w.put("board.kicad_pcb", KiCad11Schema(text).save());
    KiCad11Schema board(w.get("board.kicad_pcb"));
    CHECK(board.primitives().empty());
    CHECK_FALSE(board.check_mutation());
    CHECK(board.version() == "20260206");
    CHECK(board.save() == text);
    if (const char* fixture = std::getenv("KR_CX_KICAD10_BOARD")) {
        std::ifstream input(fixture, std::ios::binary);
        REQUIRE(input.good());
        const std::string bytes{std::istreambuf_iterator<char>(input), {}};
        KiCad11Schema live(bytes);
        REQUIRE(live.version() == board.version());
        CHECK(live.primitives().empty());
        CHECK(KiCad11Schema(live.save()).save() == bytes);
        const auto native = read_kicad_pcb(bytes);
        CHECK_FALSE(native.preview);
        CHECK(native.write_with_edits({}) == bytes);
    }
    CHECK_THROWS_AS(KiCad11Schema("(symbol)"), ParseError);
    CHECK_THROWS_AS(KiCad11Schema("(kicad_pcb"), ParseError);
    KiCad11Schema future("(kicad_pcb (stroke (end_cap bevel)) (footprint X (scale (xyz 1 1 1))))");
    CHECK(future.primitives().front().diagnostic.code == PreviewSupport::UnknownStyle);
    CHECK_FALSE(future.check_mutation());
    CHECK(KiCad11Schema("(kicad_pcb (footprint X (scale bad)))").check_mutation("x").value().code ==
          PreviewSupport::InvalidScale);
    CHECK(KiCad11Schema("(kicad_pcb (locked_constraint))").check_mutation("x").has_value());
}
}  // namespace
