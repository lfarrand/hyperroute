// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "kr/cross_format.hpp"
#include "kr/easyeda_pro_reader.hpp"
#include "../fuzz/project_archive.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>

namespace {
using namespace kr;
using Catch::Matchers::ContainsSubstring;
using krtest::project_archive;

const auto root = std::filesystem::path(KR_SOURCE_DIR) / "tests" / "fixtures" / "easyeda_pro";
const std::string head = R"({"type":"DOCHEAD"}||{"docType":"PCB","uuid":"p","client":"a"}|)"
                         "\n";
const std::string v2 = "[\"DOCTYPE\",\"PCB\",\"1.6\"]\n";

std::string fixture(const std::string& file) {
    std::ifstream in(root / file, std::ios::binary);
    REQUIRE(in.good());
    return {std::istreambuf_iterator<char>(in), {}};
}

void refuse(const std::string& data, const std::string& code, InputBudget budget = {}) {
    CHECK_THROWS_WITH(read_easyeda_pro_input(data, "review.epro", budget), ContainsSubstring(code));
}

void inspect_only(const BoardInput& input) {
    REQUIRE(input.board.input);
    CHECK(eligibility(*input.board.input, InputOperation::Inspect).allowed());
    for (auto op : {InputOperation::Route, InputOperation::Connectivity, InputOperation::Thermal})
        CHECK_FALSE(eligibility(*input.board.input, op).allowed());
    CHECK_THROWS_AS(require_routing_input(input.board), std::invalid_argument);
}

void point(Vec2 p, double x, double y) {
    CHECK(std::abs(p.x - x) < 1e-6);
    CHECK(std::abs(p.y - y) < 1e-6);
}
}  // namespace

TEST_CASE("Pro V2 archive and V3 log match one physical manifest", "[easyeda][easyeda_pro][easyeda_reader]") {
    const std::vector<InputPad> expected{{"", "S", "SIG", "slot", 5080, 5080, {"F.Cu", "B.Cu"}},
                                         {"U1", "1", "SIG", "c1/p", 2286, 3048, {"F.Cu"}},
                                         {"U2", "1", "SIG", "c2/p", 7112, 2794, {"B.Cu"}}};
    for (const std::string file : {"review.epro", "review.epro2", "review.eprj3"}) {
        CAPTURE(file);
        const auto bytes = fixture(file);
        const auto input = read_easyeda_pro_input(bytes, "unknown.bin");
        const auto& board = input.board;
        const auto& records = std::get<EasyEdaProBoard>(input.records);
        const bool legacy = file == "review.epro";
        CHECK(records.generation == (legacy ? ProGeneration::ArchiveV2 : ProGeneration::LogV3));
        CHECK(records.pcb_id == "review");
        inspect_only(input);
        CHECK(board.input->source.sha256 == input_sha256(bytes));
        CHECK(board.input->states.at(InputFact::Rules) == InputState::Absent);
        CHECK(board.input->states.at(InputFact::Outline) == InputState::Supplied);
        REQUIRE(records.components.size() == 2);
        CHECK(records.components[0].locked);
        CHECK_FALSE(records.components[0].placement.mirror_x);
        CHECK(records.components[1].placement.mirror_x);
        point(records.components[1].placement.offset, 7620, 2540);
        CHECK(input.reference_pads() == expected);
        REQUIRE(board.nets.size() == 1);
        CHECK(board.nets.front().pads == std::vector<int>{0, 1, 2});
        REQUIRE(board.pad_clearances.size() == 1);
        const auto& hole = board.pad_clearances.front().holes.at(0);
        CHECK(hole.kind == Shape::Kind::Capsule);
        point(hole.a, 5080, 4826);
        point(hole.b, 5080, 5334);
        CHECK(hole.r == 254);
        CHECK(records.pads.at(2).plated);
        CHECK(records.pads.at(2).drill_um == 508);
        REQUIRE(board.fixed_wires.size() == 2);
        CHECK(board.fixed_wires[0].pts.size() == 2);
        const auto& bend = board.fixed_wires[1];
        REQUIRE(bend.pts.size() > 10);
        CHECK(bend.width == 127);
        CHECK(bend.locked);
        point(bend.pts.front(), 2540, 3048);
        point(bend.pts.back(), 3556, 3048);
        for (auto p : bend.pts) {
            CHECK(std::abs(norm(p - Vec2{3048, 3048}) - 508) < 1e-6);
            CHECK(p.y <= 3048);
        }
        REQUIRE(records.pours.size() == 1);
        CHECK(records.pours[0].net == "SIG");
        CHECK(records.pours[0].layer == 1);
        point(records.pours[0].rings_um.at(0).at(2), 9906, 7366);
        CHECK(board.planes.empty());
        point(board.boundaries.at(0).at(2), 10160, 7620);
        std::map<ProFidelity, std::vector<std::string>> audit;
        for (const auto& entry : records.audit) {
            audit[entry.fidelity].push_back(entry.id);
            if (entry.id == "unknown") CHECK_THAT(entry.raw, ContainsSubstring("a||b"));
        }
        CHECK(audit[ProFidelity::Exact].size() == (legacy ? 17 : 13));
        CHECK(audit[ProFidelity::Approximated] == std::vector<std::string>{"bend"});
        CHECK(audit[ProFidelity::PreservedUneditable] == std::vector<std::string>{"pour"});
        CHECK(audit[ProFidelity::Unsupported] == std::vector<std::string>{"unknown"});

        const auto report = run_cross_format_pipeline(root / file);
        CHECK(report.facts.format == BoardFormatKind::EasyEdaPro);
        CHECK(report.facts.format_key == "easyeda_pro");
        CHECK(report.facts.revision == (legacy ? "easyeda_pro_v2" : "easyeda_pro_v3"));
        CHECK(report.facts.components.size() == 2);
        CHECK(report.facts.pads.size() == 3);
        CHECK(report.facts.expected_losses.size() == 4);
        CHECK(report.facts.operation_allowed.at("inspect"));
        CHECK_FALSE(report.facts.operation_allowed.at("route"));
        CHECK_FALSE(report.routed);
    }
}

TEST_CASE("Pro signatures select the parser before conversion", "[easyeda][easyeda_pro]") {
    for (const auto* path : {"x.EPRO", "x.epro2", "x.eprj2", "x.EPRJ3"})
        CHECK(detect_board_format(path) == BoardFormatKind::EasyEdaPro);
    CHECK(detect_board_format("x.bin", fixture("review.epro")) == BoardFormatKind::EasyEdaPro);
    CHECK(detect_board_format("x.json", head) == BoardFormatKind::EasyEdaPro);
    CHECK(detect_board_format("x.json", R"({"head":{"docType":"3"}})") == BoardFormatKind::EasyEdaStandard);
    inspect_only(read_easyeda_pro_input("\xef\xbb\xbf" + head, "x.eprj2"));
    refuse("SQLite format 3", "input.unsupported");
    refuse("{}", "input.format");
    refuse(project_archive("project.json", "{}"), "input.unsupported");
    refuse(project_archive("PCB/p", R"(["DOCTYPE","PCB","9.0"])"), "input.version");
    refuse(R"({"type":"DOCHEAD"}||{"docType":"PCB","uuid":"p","version":4}|)", "input.version");
    refuse(std::string((16u << 20) + 1, ' '), "input.limit");
}

TEST_CASE("Pro archives reject unsafe members before conversion", "[easyeda][easyeda_pro]") {
    for (auto path : {"../board", "PCB/../p", "/etc", "C:/p", "PCB\\p", "PCB//p"})
        refuse(project_archive(path, v2), "input.path");
    auto zip = project_archive("PCB/p", v2);
    inspect_only(read_easyeda_pro_input(zip, "x.epro"));
    const auto dir = zip.find("PK\001\002");
    REQUIRE(dir != zip.npos);
    auto damaged = zip;
    damaged[6] = 1;
    refuse(damaged, "input.encrypted");
    damaged = zip;
    damaged[dir + 8] = 1;
    refuse(damaged, "input.encrypted");
    damaged = zip;
    damaged[dir + 10] = damaged[8] = 99;
    refuse(damaged, "input.unsupported");
    damaged = zip;
    damaged[dir + 27] = 1;
    refuse(damaged, "input.limit");
    damaged = zip;
    damaged[35] ^= 1;
    refuse(damaged, "input.corrupt");
    damaged = zip;
    damaged[30] = 'x';
    refuse(damaged, "input.corrupt");
    refuse(zip.substr(0, zip.size() - 1), "input.corrupt");
    refuse(zip, "input.limit", {zip.size() + v2.size() - 1, 2, 100});
    refuse(zip, "input.limit", {zip.size() + v2.size(), 1, 100});
    refuse(zip, "input.limit", {zip.size() + v2.size(), 2, 0});
}

TEST_CASE("Pro incremental tickets, document scope and deletion are deterministic", "[easyeda][easyeda_pro]") {
    const std::string a = head + R"({"type":"NET","ticket":4,"id":"N"}||{}|)"
                                 "\n";
    const std::string b = R"({"type":"DOCHEAD"}||{"docType":"PCB","uuid":"p","client":"b"}|
{"type":"NET","ticket":4,"id":"N"}||""
)";
    for (const auto& log : {a + b, b + a}) {
        const auto input = read_easyeda_pro_input(log, "x.eprj3");
        REQUIRE(input.board.nets.size() == 1);
        CHECK(input.board.nets.front().name == "N");
    }
    const auto deletion = a + R"({"type":"DELETE_DOC","ticket":2}||{"isDelete":true}|)"
                              "\n";
    refuse(deletion, "input.unsupported");
    const auto restored = deletion + R"({"type":"DELETE_DOC","ticket":3}||{"isDelete":false}|)"
                                     "\n";
    inspect_only(read_easyeda_pro_input(restored, "x"));
    refuse(a + R"({"type":"NET","ticket":4,"id":"N"}||{"different":1}|)", "input.record");
    refuse(a + R"({"type":"DOCHEAD"}||{"docType":"PCB","uuid":"b","client":"a"}|)", "input.unsupported");
    refuse(a + R"({"type":"DOCHEAD"}||{"docType":"SCH","uuid":"p","client":"a"}|)", "input.record");
    const auto local =
        read_easyeda_pro_input(a + R"({"type":"RULE","ticket":1,"id":"rule"}||{"ruleContext":{"verified":true}}|
{"type":"COMPONENT","ticket":1,"id":"remote"}||{"positionX":1,"positionY":2,"attrs":{"Footprint":"https://example.invalid/part"}}|
)",
                               "x");
    inspect_only(local);
    CHECK(local.board.input->states.at(InputFact::Rules) == InputState::Unknown);
    CHECK_FALSE(std::get<EasyEdaProBoard>(local.records).components.at(0).resolved);
}

TEST_CASE("Pro malformed and excessive records fail closed", "[easyeda][easyeda_pro]") {
    for (auto line : {"bad", "{}||{}|", "[]||{}|", R"({"type":"X"}||{})", R"({"type":"X"}||{}|)",
                      R"({"type":"X","ticket":-1}||{}|)", R"({"type":"X","ticket":1}||[]|)",
                      R"({"type":"X","ticket":1}||{"x":0,"x":1}|)"})
        refuse(head + line, "input.record");
    for (auto line : {"{}", "[", R"(["DOCTYPE","PCB","1.6"])", R"(["NET","a"]
["NET","a"])",
                      R"(["LAYER",1,"TOP"]
["LINE","x",0,"",1,1,2,3,4,0])",
                      R"(["LAYER",1,"TOP"]
["ARC","a",0,"",1,1,2,2,3,360,1])",
                      R"(["COMPONENT","c",0,1,1e16,0,0,{},1])"})
        refuse(project_archive("PCB/p", v2 + line), "input.record");
    refuse(head + std::string(262145, 'x'), "input.limit");
    std::string many = v2;
    for (int i = 0; i < 100000; ++i) many += "[\"X\"]\n";
    refuse(project_archive("PCB/p", many), "input.limit");
    refuse(fixture("review.eprj3"), "input.limit", {8192, 1, 23});
    auto shapes = read_easyeda_pro_input(project_archive("PCB/p", v2 + R"(["LAYER",1,"TOP"]
["PAD","p",0,"",1,"1",0,0,0,["ROUND",1,1],["ROUND",2,2]]
["PAD","q",0,"",1,"2",0,0,0,null,["NGON",1,6]]
["POUR","a",0,"",1,1,"",1,[["CIRCLE",1,1,2]]]
["VIA","v",0,"","blind",1,2,1,2]
)"),
                                         "x");
    CHECK(shapes.board.pads.size() == 1);
    inspect_only(shapes);
}

TEST_CASE("Pro maps active layers and preserves source identities", "[easyeda][easyeda_pro]") {
    const auto input = read_easyeda_pro_input(head + R"({"type":"LAYER","id":9,"ticket":1}||{"layerType":"BOTTOM"}|
{"type":"LAYER","id":5,"ticket":1}||{"layerType":"PLANE","status":3}|
{"type":"LAYER","id":6,"ticket":1}||{"layerType":"SIGNAL","status":2}|
{"type":"LAYER","id":7,"ticket":1}||{"layerType":"TOP_SILK"}|
{"type":"LAYER","id":8,"ticket":1}||{"layerType":"TOP"}|
{"type":"LINE","id":"a\"||b","ticket":2}||{"netName":"undeclared","layerId":5,"startX":0,"startY":-1,"endX":2,"endY":0,"width":1,"locked":true}|
)",
                                              "x");
    REQUIRE(input.board.layers.size() == 3);
    CHECK(input.board.layers[0].name == "F.Cu");
    CHECK(input.board.layers[1].name == "In1.Cu");
    CHECK(input.board.layers[1].power);
    CHECK(input.board.layers[2].name == "B.Cu");
    REQUIRE(input.board.fixed_wires.size() == 1);
    CHECK(input.board.fixed_wires[0].layer == 1);
    CHECK(input.board.fixed_wires[0].locked);
    CHECK(std::get<EasyEdaProBoard>(input.records).audit.back().id == "a\"||b");
    CHECK(input.board.input->issues.front().fact == InputFact::Nets);
    refuse(project_archive("PCB/p", v2 + "[\"LAYER\",1,\"TOP\"]\n[\"LAYER\",2,\"TOP\"]"), "input.record");
    refuse(project_archive("PCB/p", v2 + "[\"PAD\",\"p\"]\n[\"PAD\",\"p\"]"), "input.record");
    std::string layers = v2;
    for (int i = 0; i < 65; ++i) layers += "[\"LAYER\"," + std::to_string(i) + ",\"SIGNAL\"]\n";
    refuse(project_archive("PCB/p", layers), "input.limit");
}

TEST_CASE("Pro pad mapping deletion clears earlier revisions only", "[easyeda][easyeda_pro]") {
    const auto log = fixture("review.eprj3") + R"({"type":"PAD_NET","id":"c1","ticket":2}||""
{"type":"PAD_NET","id":"c2","ticket":2}||""
{"type":"PAD_NET","id":"c2","ticket":3}||{"padNum":"1","padNet":"SIG"}|
)";
    const auto input = read_easyeda_pro_input(log, "x.eprj2");
    const auto pads = input.reference_pads();
    REQUIRE(pads.size() == 3);
    CHECK(pads[1].net.empty());
    CHECK(pads[2].net == "SIG");
    CHECK(detect_board_format("other.bin", fixture("review.epro2")) == BoardFormatKind::EasyEdaPro);
}
