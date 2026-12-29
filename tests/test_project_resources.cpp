// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/project_resources.hpp"
#include "kr/board_input.hpp"
#include "kr/kicad_pcb.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;
using namespace kr;
using Kind = ResourceKind;
using Status = ResourceStatus;

const ResourceUse model{"demo.kicad_pcb#U1", Kind::model, "kicad-embed://case.step"};
const ResourceUse font_a{"a/drawing.kicad_sch", Kind::font, "Body"};
const ResourceUse font_b{"b/drawing.kicad_sch", Kind::font, "Body"};
const ResourceUse symbol{"demo.kicad_sch#U1", Kind::symbol, "Local:Amplifier"};
const ResourceUse footprint{"demo.kicad_pcb#U1", Kind::footprint, "Local:Case"};
const ResourceUse plot{"assembly", Kind::worksheet, "print/assembly.wks"};

void put(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out << text;
    out.close();
}

struct Project {
    fs::path dir = fs::temp_directory_path() /
                   ("kr-resources-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::path root = dir / "source";
    fs::path copy = dir / "moved";
    ProjectResourceRequest request;

    Project() {
        if (!fs::create_directory(dir)) throw std::runtime_error("Cannot create a test directory.");
        request.board = "demo.kicad_pcb";
        request.outputs = {plot, {"release", Kind::output, "notice.txt"}};
        request.fonts[{font_a.owner, "Body"}] = "kicad-embed://body.ttf";
        request.fonts[{font_b.owner, "Body"}] = "kicad-embed://body.ttf";
        put(root / request.board, R"((kicad_pcb
            (footprint "Local:Case" (uuid U1)
                (embedded_files (file (name "case.step") (type model) (checksum abc)))
                (model "kicad-embed://case.step"))
            (embedded_files (file (name "case.step") (type model) (data |YWJj
                ZA==|) (checksum abc)))))");
        put(root / "demo.kicad_pro", R"({"pcbnew":{"page_layout_descr_file":"print/board.wks"},
            "schematic":{"simulator":{"workbook_filename":"sim/demo.wbk"}}})");
        put(root / "demo.kicad_dru", "(version 1)\n(rule clearance)");
        put(root / "demo.kicad_sch", R"((kicad_sch
            (sheet (uuid A) (property "Sheetfile" "a/drawing.kicad_sch"))
            (sheet (uuid B) (property "Sheet file" "b/drawing.kicad_sch"))
            (symbol (uuid U1) (lib_id "Local:Amplifier") (property "Footprint" "Local:Case")
                (property "Sim.Library" "sim/part.lib"))))");
        put(root / "a/drawing.kicad_sch", R"((kicad_sch
            (text "Part A" (effects (font (face "Body"))))
            (embedded_files (file (name "body.ttf") (type font) (data |QQ==|)))))");
        put(root / "b/drawing.kicad_sch", R"((kicad_sch
            (text "Part B" (effects (font (face "Body"))))
            (embedded_files (file (name "body.ttf") (type font) (data |Qg==|)))))");
        put(root / "sym-lib-table", R"((sym_lib_table
            (lib (name "Local") (type "KiCad") (uri "${KIPRJMOD}/lib/parts.kicad_sym"))))");
        put(root / "fp-lib-table", R"((fp_lib_table
            (lib (name "Local") (type "KiCad") (uri "lib/parts.pretty"))))");
        put(root / "lib/parts.kicad_sym", R"((kicad_symbol_lib
            (symbol "Amplifier" (extends "Base"))
            (symbol "Base" (property "Spice_Lib_File" "../sim/part.lib"))
            (symbol "Unused" (property "Sim.Library" "absent.lib"))))");
        put(root / "lib/parts.pretty/Case.kicad_mod", R"((footprint "Case"
            (model "${KIPRJMOD}/models/case.step")))");
        put(root / "models/case.step", std::string("AB\0CD", 5));
        put(root / "sim/demo.wbk", "{}");
        put(root / "sim/part.lib", "* Device\n.INCLUDE \"./base model.lib\"\n.lib 'local.lib' high\n");
        put(root / "sim/base model.lib", ".model A D\n");
        put(root / "sim/local.lib", ".lib high\n.model B D\n.endl\n");
        put(root / "print/board.wks", "(worksheet)");
        put(root / plot.reference, "(worksheet)");
        put(root / "notice.txt", "Selected for release.");
        put(root / "private.txt", "Do not copy.");
    }
    ~Project() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }

    ProjectResourceAudit audit() const { return audit_project_resources(root, request); }

    ProjectResourceAudit approve() {
        auto before = audit();
        for (const auto& [use, row] : before.resources) {
            CAPTURE(use.owner, use.reference, row.source.file, row.source.member, row.status);
            REQUIRE(row.status == Status::verified);
            request.redistribution[row.source] = row.sha256;
        }
        return audit();
    }
};
}  // namespace

TEST_CASE("An approved project reopens offline with only its own assets", "[item603][golden]") {
    Project p;
    const auto before = p.approve();
    REQUIRE(before.may_redistribute());
    REQUIRE(before.resources.at(model).sha256 == input_sha256("abcd"));
    CHECK(before.resources.at(model).source.file == "demo.kicad_pcb");
    CHECK(before.resources.at(model).source.member == "case.step");
    CHECK(before.resources.at(font_a).sha256 == input_sha256("A"));
    CHECK(before.resources.at(font_b).sha256 == input_sha256("B"));
    CHECK(before.resources.at(font_a).source.member == before.resources.at(font_b).source.member);
    CHECK(before.resources.at(font_a).source.file == font_a.owner);
    CHECK(before.resources.at(font_b).source.file == font_b.owner);
    CHECK(before.resources.at(symbol).source.file == "lib/parts.kicad_sym");
    CHECK(before.resources.at(footprint).source.file == "lib/parts.pretty/Case.kicad_mod");
    REQUIRE(transfer_project_resources(p.root, p.copy, p.request) == before);
    CHECK_FALSE(fs::exists(p.copy / "private.txt"));
    CHECK(fs::exists(p.copy / "sim/base model.lib"));
    CHECK(fs::exists(p.copy / "sim/local.lib"));
    CHECK(fs::exists(p.copy / "sim/demo.wbk"));
    CHECK(fs::exists(p.copy / "print/board.wks"));
    CHECK(fs::exists(p.copy / plot.reference));
    CHECK(fs::exists(p.copy / "demo.kicad_dru"));
    CHECK(fs::file_size(p.copy / "models/case.step") == 5);
    fs::remove_all(p.root);
    std::reverse(p.request.outputs.begin(), p.request.outputs.end());
    CHECK(verify_project_transfer(p.copy, p.request, before) == before);
    CHECK(audit_project_resources(p.copy, p.request) == before);
}

TEST_CASE("A permission follows the exact resource and digest", "[item603]") {
    Project p;
    CHECK(p.audit().complete());
    CHECK_FALSE(transfer_project_resources(p.root, p.copy, p.request).may_redistribute());
    CHECK_FALSE(fs::exists(p.copy));
    p.approve();
    SECTION("A grant for the enclosing board does not approve the embedded model") {
        p.request.redistribution.erase({"demo.kicad_pcb", "case.step"});
    }
    SECTION("New content at an approved path has no permission") {
        put(p.root / plot.reference, "replacement");
    }
    SECTION("A pre-existing destination is never reused") {
        put(p.copy / "old", "old");
        CHECK_THROWS_AS(transfer_project_resources(p.root, p.copy, p.request), std::invalid_argument);
        CHECK_FALSE(fs::exists(p.copy / p.request.board));
        return;
    }
    const auto result = transfer_project_resources(p.root, p.copy, p.request);
    CHECK(result.complete());
    CHECK_FALSE(result.may_redistribute());
    CHECK_FALSE(fs::exists(p.copy));
}

TEST_CASE("A missing asset cannot borrow bytes from another owner", "[item603][golden]") {
    Project p;
    auto expected = p.approve();
    REQUIRE(transfer_project_resources(p.root, p.copy, p.request).complete());
    SECTION("A board loses its embedded model but retains the footprint and a local file") {
        put(p.copy / p.request.board, R"((kicad_pcb (footprint "Local:Case" (uuid U1)
            (model "kicad-embed://case.step"))))");
        put(p.copy / "case.step", "abcd");
        const auto after = verify_project_transfer(p.copy, p.request, expected);
        const auto& broken = after.resources.at(model);
        CHECK(broken.status == Status::missing);
        CHECK(broken.source.file == p.request.board);
        CHECK(broken.source.member == "case.step");
        CHECK(after.resources.at(footprint).status == Status::verified);
    }
    SECTION("One sheet loses a font that another sheet still has") {
        put(p.copy / font_a.owner, R"((kicad_sch (text "A" (effects (font (face "Body"))))))");
        const auto after = verify_project_transfer(p.copy, p.request, expected);
        CHECK(after.resources.at(font_a).status == Status::missing);
        CHECK(after.resources.at(font_a).source.file == font_a.owner);
        CHECK(after.resources.at(font_b).status == Status::verified);
        CHECK(after.resources.at(font_b).source.file == font_b.owner);
    }
    SECTION("A model declaration and its owner disagree") {
        put(p.copy / p.request.board, R"((kicad_pcb (footprint "Local:Case" (uuid U1)
            (embedded_files (file (name "case.step") (checksum old))) (model "kicad-embed://case.step"))
            (embedded_files (file (name "case.step") (checksum new) (data |YWJjZA==|)))))");
        CHECK(verify_project_transfer(p.copy, p.request, expected).resources.at(model).status == Status::changed);
    }
    CHECK_FALSE(verify_project_transfer(p.copy, p.request, expected).complete());
}

TEST_CASE("Every transferred dependency must remain present and byte identical", "[item603]") {
    Project p;
    const auto expected = p.approve();
    REQUIRE(transfer_project_resources(p.root, p.copy, p.request).may_redistribute());
    std::map<std::string, ResourceUse> files;
    for (const auto& [use, row] : expected.resources)
        if (row.source.member.empty()) files.emplace(row.source.file, use);
    REQUIRE(files.size() == 18);
    for (const auto& [file, use] : files) {
        CAPTURE(file);
        // The intact original and a sibling copy are both available as decoys.
        fs::rename(p.copy / file, p.dir / "decoy");
        auto missing = verify_project_transfer(p.copy, p.request, expected);
        CHECK_FALSE(missing.complete());
        CHECK(missing.resources.at(use).status == Status::missing);
        fs::rename(p.dir / "decoy", p.copy / file);
        const auto size = fs::file_size(p.copy / file);
        std::ofstream(p.copy / file, std::ios::app) << '\n';
        const auto altered = verify_project_transfer(p.copy, p.request, expected);
        CHECK_FALSE(altered.complete());
        CHECK(altered.resources.at(use).status == Status::changed);
        fs::resize_file(p.copy / file, size);
    }
    auto stale = expected;
    stale.resources.at(plot).sha256 = std::string(64, '0');
    CHECK(verify_project_transfer(p.copy, p.request, stale).resources.at(plot).status == Status::changed);
    p.request.outputs.push_back({"other", Kind::output, "notice.txt"});
    CHECK_FALSE(verify_project_transfer(p.copy, p.request, expected).complete());
}

TEST_CASE("External paths are distinct from missing project files", "[item603][golden]") {
    Project p;
    put(p.dir / "external.step", "must not read");
    const std::vector<std::string> external{
        (p.dir / "external.step").generic_string(), "../external.step", "../source/notice.txt",
        "C:/models/case.step", "C:relative.step", R"(\\host\share\case.step)", "//host/share",
        "https://example.invalid/case.step", "file:///case.step", "${KICAD10_3DMODEL_DIR}/case.step",
        "%TEMP%/case.step", "${KIPRJMOD}/../external.step", "nul.txt", "LPT3", "~/case.step",
        "missing/../../outside", "subdir./file", "models//case.step", std::string("bad\0name", 8)};
    for (const auto& path : external) p.request.outputs.push_back({"aux", Kind::model, path});
    p.request.outputs.push_back({"aux", Kind::model, "not-here.step"});
    put(p.root / "sim/part.lib", ".include ../../external.step\n");
    put(p.root / "lib/parts.pretty/Case.kicad_mod", R"((footprint "Case" (model "${KICAD10_3DMODEL_DIR}/case.step")))");
    const auto result = p.audit();
    CHECK_FALSE(result.complete());
    for (const auto& path : external) {
        CAPTURE(path);
        const auto& row = result.resources.at({"aux", Kind::model, path});
        CHECK(row.status == Status::external);
        CHECK(row.sha256.empty());
    }
    CHECK(result.resources.at({"aux", Kind::model, "not-here.step"}).status == Status::missing);
    CHECK(result.resources.at({"sim/part.lib", Kind::simulation, "../../external.step"}).status == Status::external);
    CHECK(result.resources.at({"lib/parts.pretty/Case.kicad_mod", Kind::model,
                               "${KICAD10_3DMODEL_DIR}/case.step"}).status == Status::external);
    CHECK(result == p.audit());
}

#ifndef _WIN32
TEST_CASE("A linked table or model cannot reach the original project", "[item603]") {
    Project p;
    auto expected = p.approve();
    REQUIRE(transfer_project_resources(p.root, p.copy, p.request).complete());
    fs::remove(p.copy / "sym-lib-table");
    fs::create_symlink(p.root / "sym-lib-table", p.copy / "sym-lib-table");
    fs::remove_all(p.copy / "models");
    fs::create_directory_symlink(p.root / "models", p.copy / "models");
    fs::remove(p.copy / plot.reference);
    fs::create_hard_link(p.root / plot.reference, p.copy / plot.reference);
    p.request.outputs.push_back({"extra", Kind::output, "models/../notice.txt"});
    const auto result = verify_project_transfer(p.copy, p.request, expected);
    CHECK(result.resources.at(symbol).status == Status::external);
    CHECK(result.resources.at(plot).status == Status::external);
    CHECK(result.resources.at(p.request.outputs.back()).status == Status::external);
    CHECK(result.resources.at({"lib/parts.pretty/Case.kicad_mod", Kind::model,
                               "${KIPRJMOD}/models/case.step"}).status == Status::external);
}
#endif

TEST_CASE("Bad declarations and cycles stop a transfer", "[item603]") {
    Project p;
    SECTION("A missing nickname is not a global library lookup") {
        put(p.root / "sym-lib-table", "(sym_lib_table)");
        CHECK(p.audit().resources.at(symbol).status == Status::unresolved);
    }
    SECTION("A table with ambiguous entries or unsupported options fails") {
        put(p.root / "sym-lib-table", R"((sym_lib_table (lib (name Local) (type KiCad) (uri "parts"))
                                      (lib (name Local) (type KiCad) (uri "other"))))");
        put(p.root / "fp-lib-table", R"((fp_lib_table (lib (name Local) (type KiCad) (options "fetch"))))");
        const auto audit = p.audit();
        CHECK(audit.resources.at(symbol).status == Status::unresolved);
        CHECK(audit.resources.at(footprint).status == Status::unresolved);
    }
    SECTION("Two file names on a table entry cannot hide an external path") {
        put(p.root / "sym-lib-table", R"((sym_lib_table (lib (name Local) (type KiCad)
            (uri lib/parts.kicad_sym) (uri ../parts.kicad_sym))))");
        CHECK(p.audit().resources.at(symbol).status == Status::unresolved);
    }
    SECTION("The library part must exist under its declared name") {
        put(p.root / "lib/parts.pretty/Case.kicad_mod", "(footprint Other)");
        put(p.root / "lib/parts.kicad_sym", "(kicad_symbol_lib (symbol Other))");
        const auto audit = p.audit();
        CHECK(audit.resources.at(symbol).status == Status::unresolved);
        CHECK(audit.resources.at(footprint).status == Status::unresolved);
    }
    SECTION("Symbol aliases cannot loop") {
        put(p.root / "lib/parts.kicad_sym", "(kicad_symbol_lib (symbol Amplifier (extends Amplifier)))");
    }
    SECTION("A child cannot include its parent") {
        put(p.root / font_a.owner, R"((kicad_sch (sheet (uuid R) (property Sheetfile "../demo.kicad_sch"))))");
    }
    SECTION("A deck cannot include itself") {
        put(p.root / "sim/part.lib", ".inc part.lib\n");
    }
    SECTION("A file name needs a closing quote") {
        put(p.root / "sim/part.lib", ".include \"other.lib\n");
    }
    SECTION("A sheet must parse") { put(p.root / font_a.owner, "(kicad_sch"); }
    SECTION("A font needs an explicit local binding") {
        p.request.fonts.clear();
        CHECK(p.audit().resources.at(font_a).status == Status::unresolved);
    }
    SECTION("A worksheet needs a string path") { put(p.root / "demo.kicad_pro", R"({"page_layout_descr_file":7})"); }
    SECTION("Duplicate project keys are invalid") { put(p.root / "demo.kicad_pro", R"({"x":1,"x":2})"); }
    SECTION("An empty template is missing") { put(p.root / plot.reference, ""); }
    SECTION("A selected simulation deck cannot exceed the read limit") {
        fs::resize_file(p.root / "sim/part.lib", 128 * 1024 * 1024 + 1);
        CHECK(p.audit().resources.at({"demo.kicad_sch#U1", Kind::simulation, "sim/part.lib"}).status == Status::limit);
    }
    SECTION("An oversized reference fails before a file lookup") {
        p.request.outputs.push_back({"long", Kind::output, std::string(1025, 'x')});
    }
    CHECK_FALSE(transfer_project_resources(p.root, p.copy, p.request).complete());
    CHECK_FALSE(fs::exists(p.copy));
}

TEST_CASE("An embedded file needs one valid payload from its own document", "[item603]") {
    Project p;
    for (const auto* data : {"", "(data ||)", "(data |QQ=|)", "(data |$A==|)", "(data |QR==|)",
                             "(data |QQ==|) (data |Qg==|)"}) {
        CAPTURE(data);
        put(p.root / font_a.owner, std::string("(kicad_sch (font (face Body)) (embedded_files (file (name body.ttf) ") +
                                   data + ")))");
        CHECK_FALSE(p.audit().complete());
    }
    put(p.root / font_a.owner, R"((kicad_sch (font (face "kicad-embed://body.ttf"))
        (embedded_files (file (name body.ttf) (data |QQ==|)) (file (name body.ttf) (data |Qg==|)))))");
    CHECK_FALSE(p.audit().complete());
}

TEST_CASE("Embedded worksheets and symbol data stay with the declaring document", "[item603]") {
    Project p;
    put(p.root / p.request.board, R"((kicad_pcb
        (embedded_files (file (name page.wks) (type worksheet) (data |QQ==|)))))");
    put(p.root / "demo.kicad_sch", R"((kicad_sch
        (lib_symbols (symbol "Local:Amplifier"
            (embedded_files (file (name part.lib) (data |Qw==|)))
            (property "Sim.Library" "kicad-embed://part.lib")))
        (symbol (uuid U1) (lib_id "Local:Amplifier"))
        (embedded_files (file (name page.wks) (type worksheet) (data |Qg==|)))))");
    put(p.root / "demo.kicad_pro", R"({"pcbnew":{"page_layout_descr_file":"kicad-embed://page.wks"},
        "schematic":{"page_layout_descr_file":"kicad-embed://page.wks"}})");
    const ResourceUse board{p.request.board, Kind::worksheet, "kicad-embed://page.wks"};
    const ResourceUse sheet{"demo.kicad_sch", Kind::worksheet, "kicad-embed://page.wks"};
    const ResourceUse cached{"demo.kicad_sch#Local:Amplifier", Kind::simulation, "kicad-embed://part.lib"};
    p.request.outputs.push_back(board);
    auto report = p.approve();
    REQUIRE(report.resources.at(board).sha256 == input_sha256("A"));
    REQUIRE(report.resources.at(sheet).sha256 == input_sha256("B"));
    REQUIRE(report.resources.at(cached).source.object == cached.owner);
    REQUIRE(report.resources.at(cached).sha256 == input_sha256("C"));
    CHECK(transfer_project_resources(p.root, p.copy, p.request) == report);
    put(p.copy / p.request.board, "(kicad_pcb)");
    CHECK(verify_project_transfer(p.copy, p.request, report).resources.at(board).status == Status::missing);
}

TEST_CASE("A minimal project can supply explicit fonts and a separate root sheet", "[item603]") {
    Project p;
    ProjectResourceRequest request;
    request.board = "new.kicad_pcb";
    request.root_sheet = "sub/root.kicad_sch";
    put(p.root / request.board, "(kicad_pcb)");
    put(p.root / request.root_sheet, R"((kicad_sch (font (face "type.ttf")) (text ".include child.cir")))");
    put(p.root / "sub/type.ttf", "type");
    put(p.root / "sub/child.cir", ".model A D");
    const auto report = audit_project_resources(p.root, request);
    REQUIRE(report.complete());
    CHECK(report.resources.size() == 4);
    CHECK(report.resources.at({request.root_sheet, Kind::font, "type.ttf"}).source.file == "sub/type.ttf");
    put(p.root / request.root_sheet, R"((kicad_sch (sheet (property Sheetfile "first") (property Sheetfile "second"))))");
    CHECK_FALSE(audit_project_resources(p.root, request).complete());
}

TEST_CASE("An invalid member type or library identifier cannot bind a resource", "[item603]") {
    Project p;
    put(p.root / p.request.board, R"((kicad_pcb (footprint "Case" (uuid U1)
        (model "kicad-embed://case.step"))
        (embedded_files (file (name case.step) (type font) (data |QQ==|)))))");
    const auto report = p.audit();
    CHECK(report.resources.at(model).status == Status::unresolved);
    CHECK(report.resources.at({"demo.kicad_pcb#U1", Kind::footprint, "Case"}).status == Status::unresolved);
}

TEST_CASE("A private payload in an unused symbol still needs permission", "[item603]") {
    Project p;
    put(p.root / "lib/parts.kicad_sym", R"((kicad_symbol_lib (symbol "Amplifier")
        (symbol "Other" (embedded_files (file (name "extra.dat") (data |QQ==|))))))");
    const auto expected = p.approve();
    const ResourceUse member{"lib/parts.kicad_sym#Other", Kind::embedded, "kicad-embed://extra.dat"};
    const auto& asset = expected.resources.at(member);
    CHECK(asset.source.object == member.owner);
    p.request.redistribution.erase(asset.source);
    CHECK_FALSE(transfer_project_resources(p.root, p.copy, p.request).may_redistribute());
    CHECK_FALSE(fs::exists(p.copy));
}

TEST_CASE("An explicit rule deck is required even when the automatic sidecar is optional", "[item603]") {
    Project p;
    fs::remove(p.root / "demo.kicad_dru");
    CHECK(p.audit().complete());
    p.request.outputs.push_back({"project", Kind::rules, "demo.kicad_dru"});
    CHECK(p.audit().resources.at(p.request.outputs.back()).status == Status::missing);
}

TEST_CASE("A selected worksheet resolves fonts from its own directory", "[item603]") {
    Project p;
    const ResourceUse worksheet{"drawing", Kind::worksheet, "print/title.kicad_wks"};
    const ResourceUse face{worksheet.reference, Kind::font, "Title"};
    p.request.outputs.push_back(worksheet);
    p.request.fonts[{face.owner, face.reference}] = "title.ttf";
    put(p.root / worksheet.reference, "(kicad_wks (tbtext Title (font (face Title))))");
    put(p.root / "title.ttf", "Decoy");
    CHECK(p.audit().resources.at(face).status == Status::missing);
    put(p.root / "print/title.ttf", "Right");
    CHECK(p.audit().resources.at(face).sha256 == input_sha256("Right"));
    put(p.root / worksheet.reference, "(page_layout)");
    CHECK(p.audit().complete());
    put(p.root / worksheet.reference, "(wrong)");
    CHECK(p.audit().resources.at(worksheet).status == Status::unresolved);
}
