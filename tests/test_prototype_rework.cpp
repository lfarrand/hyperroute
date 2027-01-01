// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/prototype_rework.hpp"
#include "kr/ai_remediation_loop.hpp"
#include "kr/input_sha256.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/schematic_writer.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <sstream>

namespace {
using namespace kr;
using namespace kr::rework;

std::string id(int n) {
    return "ae58d921-0307-4052-86e0-" + std::to_string(100000000000LL + n);
}

std::string segment(int n, std::string start, std::string end, std::string net, std::string face = "F.Cu") {
    return "(segment(start " + start + ")(end " + end + ")(width 0.2)(layer \"" + face + "\")(net \"" + net +
           "\")(uuid \"" + id(n) + "\"))";
}

std::string via(int n, std::string xy, std::string net) {
    return "(via(at " + xy + ")(size 1.4)(drill 0.3)(layers \"F.Cu\" \"B.Cu\")(net \"" + net + "\")(uuid \"" +
           id(n) + "\"))";
}

std::string pad(int n, int pin, int dy, std::string net) {
    return "(pad \"" + std::to_string(pin) + "\" smd rect(at 0 " + std::to_string(dy) +
           ")(size 1 1)(layers \"F.Cu\" \"F.Mask\")(net \"" + net + "\")(uuid \"" + id(n) + "\"))";
}

const Change eco{{"R1", "1"}, "/A", "/B"};

GhostDesign board() {
    SchematicProjectSpec spec;
    spec.project_name = "board";
    spec.root_sheet.file_name = "board.kicad_sch";
    std::ostringstream s;
    s << R"((kicad_pcb(version 20260206)(generator "pcbnew")(general(thickness 1.6))
(layers (0 "F.Cu" signal)(4 "In1.Cu" signal)(6 "In2.Cu" signal)(2 "B.Cu" signal)
(1 "F.Mask" user)(3 "B.Mask" user)(25 "Edge.Cuts" user))
(setup)
(gr_rect(start 0 0)(end 40 30)(stroke(width 0.05)(type default))(fill no)(layer "Edge.Cuts"))
)";
    for (int i = 1; i <= 5; ++i) {
        const bool a = i <= 3;
        auto& r = spec.root_sheet.symbols.emplace_back();
        r.reference = "R" + std::to_string(i);
        r.lib_id = "Device:R";
        r.uuid = id(i);
        r.value = "10k";
        r.footprint = "Logic";
        r.x_mm = 25.4 * i;
        r.y_mm = 50.8;
        spec.root_sheet.labels.push_back({a ? "A" : "B", r.x_mm, 46.99, 0, 1.27, "left bottom", id(50 + i)});
        spec.root_sheet.labels.push_back({"KEEP", r.x_mm, 54.61, 0, 1.27, "left bottom", id(60 + i)});
        s << "(footprint \"Logic\"(layer \"F.Cu\")(uuid \"" << id(100 + i) << "\")(at " << (a ? i : i - 3) * 10
          << (a ? " 10)" : " 20)") << "(property \"Reference\" \"" << r.reference
          << "\"(layer \"F.SilkS\")(hide yes))"
          << "(property \"Description\" \"Resistor\"(layer \"F.Fab\")(hide yes))"
          << "(property \"Value\" \"10k\"(layer \"F.Fab\")(hide yes))(path \"/" << r.uuid << "\")"
          << pad(10 + i, 1, 0, a ? "/A" : "/B") << pad(20 + i, 2, a ? -5 : 5, "/KEEP") << ")\n";
    }
    s << segment(30, "10 10", "20 10", "/A") << segment(31, "20 10", "30 10", "/A")
      << segment(32, "10 20", "20 20", "/B") << segment(33, "10 5", "35 5", "/KEEP")
      << segment(34, "35 5", "35 25", "/KEEP", "B.Cu") << via(40, "35 5", "/KEEP") << via(41, "35 25", "/KEEP")
      << segment(35, "10 25", "35 25", "/KEEP") << ")";
    return {s.str(), generate_schematic_project(spec).front().content, {}};
}

void edit(std::string& bytes, const std::string& from, const std::string& to) {
    bytes.replace(bytes.find(from), from.size(), to);
}

Inspection inspect(const GhostDesign& d) {
    return {input_sha256(d.pcb),
            true,
            true,
            {id(30)},
            {id(11), id(14)},
            {},
            {400, 500},
            {50, 80},
            {150, 200},
            25,
            10,
            45,
            120,
            100};
}

TEST_CASE("One cut and one insulated wire change exactly one pin", "[rework]") {
    auto d = board();
    const auto survey = inspect(d);
    const auto choices = plan(d, eco, survey);
    REQUIRE(choices.size() == 1);
    const auto& p = choices.front();
    CHECK(p.track == id(30));
    CHECK(p.source == id(11));
    CHECK(p.destination == id(14));
    CHECK(p.overlay.before.size() == 1);
    CHECK(p.overlay.after.size() == 1);
    detail::JsonValue json;
    std::string error;
    REQUIRE(detail::StrictJsonParser(p.drawing_json).parse(json, error));
    if (const auto* dir = std::getenv("KR_REWORK_EXPORT"))
        std::ofstream(std::filesystem::path(dir) / "drawing.json") << p.drawing_json;
    const auto& cut = json.obj_val.at("cut").obj_val;
    CHECK(cut.at("centre").arr_val.at(0).num_val == 15000);
    CHECK(cut.at("depth").arr_val.at(1).num_val == 80);
    CHECK(cut.at("round_kerf").arr_val.at(0).num_val == 400);
    CHECK(json.obj_val.at("insulated_wire").obj_val.at("length").num_val == 10000);
    CHECK(json.obj_val.at("delta").obj_val.at("before").str_val == "/A");
    CHECK(json.obj_val.at("delta").obj_val.at("after").str_val == "/B");
    for (int round = 0; round < 3; ++round) {
        for (int workers : {1, 4}) {
            std::vector<std::future<std::string>> jobs;
            for (int i = 0; i < workers; ++i)
                jobs.push_back(
                    std::async(std::launch::async, [&] { return plan(d, eco, survey).at(0).drawing_json; }));
            for (auto& job : jobs) CHECK(job.get() == p.drawing_json);
        }
    }
}

TEST_CASE("A permitted cut must separate all parallel copper", "[rework]") {
    auto d = board();
    SECTION("Two vias and an inner track bypass the cut") {
        d.pcb.insert(d.pcb.rfind(')'), via(70, "12 10", "/A") + via(71, "18 10", "/A") +
                                           segment(72, "12 10", "18 10", "/A", "In1.Cu"));
        CHECK(plan(d, eco, inspect(d)).empty());
    }
    SECTION("A filled zone can bypass the cut") {
        d.pcb.insert(d.pcb.rfind(')'), R"((zone(net "/A")(layer "F.Cu")
          (polygon(pts(xy 8 8)(xy 22 8)(xy 22 12)(xy 8 12)))
          (filled_polygon(layer "F.Cu")(pts(xy 8 8)(xy 22 8)(xy 22 12)(xy 8 12)))))");
        CHECK_THROWS(plan(d, eco, inspect(d)));
    }
    SECTION("A protected trace enters the maximum tool envelope") {
        d.pcb.insert(d.pcb.rfind(')'), segment(72, "15 5", "15 9.64", "/KEEP"));
        CHECK(plan(d, eco, inspect(d)).empty());
    }
    SECTION("A bystander crosses the wire") {
        d.pcb.insert(d.pcb.rfind(')'), segment(72, "8 5", "8 15", "/KEEP") +
                                           segment(73, "8 15", "11 15", "/KEEP") +
                                           segment(74, "8 5", "10 5", "/KEEP"));
        CHECK(plan(d, eco, inspect(d)).empty());
    }
    SECTION("No permission for a locked track") {
        edit(d.pcb, "(segment", "(segment(locked yes)");
        CHECK(plan(d, eco, inspect(d)).empty());
    }
    SECTION("Another branch cannot be cut in place of the requested branch") {
        auto s = inspect(d);
        s.permitted_tracks = {id(31)};
        CHECK(plan(d, eco, s).empty());
    }
}

TEST_CASE("Both tolerance limits and both solder sites must be safe", "[rework]") {
    auto d = board();
    auto s = inspect(d);
    SECTION("Shallow tool") {
        s.depth.low = 45;
    }
    SECTION("Deep tool") {
        s.depth.high = 120;
    }
    SECTION("Narrow kerf and registration error") {
        s.kerf.low = 270;
    }
    SECTION("Trapped GPIO") {
        s.exclusions.push_back({9000, 9000, 11000, 11000});
    }
    SECTION("Destination under a body") {
        s.accessible_contacts.erase(id(14));
    }
    SECTION("Insulation touches a hazard at the high limit") {
        s.exclusions.push_back({10120, 14000, 13000, 16000});
    }
    SECTION("Mask covers the pad") {
        edit(d.pcb, "(layers \"F.Cu\" \"F.Mask\")", "(layers \"F.Cu\")");
        s = inspect(d);
    }
    SECTION("Tented via") {
        d.pcb.insert(d.pcb.rfind(')'), via(70, "12 10", "/A"));
        s = inspect(d);
        s.accessible_contacts = {id(70), id(14)};
    }
    CHECK(plan(d, eco, s).empty());
}

TEST_CASE("The inspection must apply to the complete unpowered board", "[rework]") {
    auto d = board();
    auto s = inspect(d);
    SECTION("Stale") {
        d.pcb += " ";
    }
    SECTION("Power") {
        s.isolated_low_voltage = false;
    }
    SECTION("Unsurveyed") {
        s.survey_complete = false;
    }
    SECTION("Inverted limits") {
        s.kerf.low = 900;
    }
    SECTION("Invalid body") {
        s.exclusions.emplace_back();
    }
    SECTION("Duplicate UUID") {
        edit(d.pcb, id(14), id(11));
        s = inspect(d);
    }
    SECTION("Broken unrelated net") {
        edit(d.pcb, "(end 35 25)", "(end 35 22)");
        s = inspect(d);
    }
    SECTION("No copper model for this artwork") {
        d.pcb.insert(d.pcb.rfind(')'), R"((gr_line(start 11 10)(end 22 10)(layer "F.Cu")(width 0.1)))");
        s = inspect(d);
    }
    CHECK_THROWS(plan(d, eco, s));
}

std::vector<Addition> extras() {
    return {{Feature::IsolationLink, "(footprint \"Link\"(layer \"F.Cu\")(at 25 10)(uuid \"" + id(200) +
                                         "\")(property \"Reference\" \"R6\")(property \"Value\" \"0\")" +
                                         pad(201, 1, 0, "/A") + pad(202, 2, 2, "/DEBUG") + ")"},
            {Feature::EscapePad, "(footprint \"TestPoint\"(layer \"F.Cu\")(at 25 15)(uuid \"" + id(203) +
                                     "\")(property \"Reference\" \"TP1\")" + pad(204, 1, 0, "/DEBUG") + ")"},
            {Feature::BranchTrack, segment(205, "25 12", "25 15", "/DEBUG")}};
}

TEST_CASE("Rev B removes only the recorded hardware and changes one pin", "[rework]") {
    auto d = board();
    auto a = prepare_a(d, eco, id(51), id(30), id(14), extras());
    REQUIRE(a.manifest.remove.size() == 3);
    auto live = AiRemediationLoop::stage_ghost(d, a.edit);
    REQUIRE(read_kicad_pcb(live.pcb).footprints.size() == 7);
    edit(live.pcb, segment(33, "10 5", "35 5", "/KEEP"), segment(33, "10 5", "35 5", "/KEEP") + "  \n");
    edit(live.pcb, "(end 35 5)(width 0.2)", "(end 35 5)(width 0.32)");
    const auto manual = live;
    const auto saved = a.manifest.json();
    const auto digest = a.manifest.sha256();
    CHECK_THROWS(read_manifest(saved + " ", digest));
    auto altered = saved;
    edit(altered, "escape_pad", "unknown");
    CHECK_THROWS(read_manifest(altered, input_sha256(altered)));
    RevisionB b(live, read_manifest(saved, digest), digest);
    CHECK(live == manual);
    CHECK(b.geometry().before.size() == 4);
    CHECK(b.geometry().after.size() == 1);
    const auto result = read_kicad_pcb(b.preview().pcb);
    CHECK(result.footprints.size() == 5);
    CHECK(result.find_pad("R1", "1")->net_name == "/B");
    CHECK(result.find_pad("R2", "1")->net_name == "/A");
    CHECK(b.preview().pcb.find("(end 35 5)(width 0.32)") != std::string::npos);
    CHECK(b.preview().pcb.find("/DEBUG") == std::string::npos);
    CHECK(b.preview().schematic != live.schematic);
    CHECK_FALSE(b.undo(live));
    live.pcb += " ";
    CHECK_FALSE(b.approve(live, ""));
    live = manual;
    if (const auto* dir = std::getenv("KR_REWORK_EXPORT")) {
        std::ofstream(std::filesystem::path(dir) / "removal.json") << saved;
        std::ofstream(std::filesystem::path(dir) / "board.kicad_pcb") << b.preview().pcb;
        std::ofstream(std::filesystem::path(dir) / "board.kicad_sch") << b.preview().schematic;
    }
    if (const auto* cli = std::getenv("KR_REWORK_KICAD")) {
        REQUIRE(b.approve(live, cli));
        CHECK(live == b.preview());
        CHECK_FALSE(b.approve(live, cli));
        live.pcb += " ";
        CHECK_FALSE(b.undo(live));
        live.pcb.pop_back();
        REQUIRE(b.undo(live));
        CHECK(live == manual);
        CHECK_FALSE(b.undo(live));
    }
}

TEST_CASE("A manual change cannot authorise removal or replacement", "[rework]") {
    auto d = board();
    auto a = prepare_a(d, eco, id(51), id(30), id(14), extras());
    auto live = AiRemediationLoop::stage_ghost(d, a.edit);
    const auto digest = a.manifest.sha256();
    SECTION("Changed pad") {
        edit(live.pcb, "(at 25 15)", "(at 25 16)");
    }
    SECTION("Changed link") {
        edit(live.pcb, "\"R6\"", "\"R7\"");
    }
    SECTION("Missing track") {
        edit(live.pcb, id(205), id(206));
    }
    SECTION("Changed branch") {
        edit(live.pcb, "(end 20 10)(width 0.2)", "(end 20 10)(width 0.21)");
    }
    SECTION("Changed manifest") {
        a.manifest.remove.clear();
    }
    SECTION("Changed label") {
        edit(live.schematic, id(51), id(77));
    }
    SECTION("Unrelated open") {
        edit(live.pcb, "(end 35 25)", "(end 35 22)");
    }
    const auto before = live;
    CHECK_THROWS(RevisionB(live, a.manifest, digest));
    CHECK(live == before);
}

TEST_CASE("A single unconnected pin needs a wire only", "[rework]") {
    auto d = board();
    edit(d.pcb, segment(30, "10 10", "20 10", "/A"), "");
    edit(d.pcb, pad(11, 1, 0, "/A"), pad(11, 1, 0, "/NC"));
    const auto choices = plan(d, {eco.pin, "/NC", "/B"}, inspect(d));
    REQUIRE(choices.size() == 1);
    CHECK(choices[0].track.empty());
    CHECK(choices[0].drawing_json.find("\"cut\":null") != std::string::npos);
}

TEST_CASE("A verified exposed via can give access to a trapped source", "[rework]") {
    auto d = board();
    auto exposed = via(70, "12 10", "/A");
    exposed.insert(exposed.rfind(')'), "(tenting(front no)(back yes))");
    d.pcb.insert(d.pcb.rfind(')'), exposed);
    auto s = inspect(d);
    s.exclusions.push_back({9000, 9000, 11000, 11000});
    s.accessible_contacts = {id(70), id(14)};
    const auto choices = plan(d, eco, s);
    REQUIRE(choices.size() == 1);
    CHECK(choices[0].source == id(70));
    CHECK(choices[0].drawing_json.find("12425") != std::string::npos);
}

TEST_CASE("No tool can cut a buried branch", "[rework]") {
    auto d = board();
    edit(d.pcb, segment(30, "10 10", "20 10", "/A"),
         segment(80, "10 10", "12 10", "/A") + via(70, "12 10", "/A") +
             segment(30, "12 10", "18 10", "/A", "In1.Cu") + via(71, "18 10", "/A") +
             segment(81, "18 10", "20 10", "/A"));
    CHECK(plan(d, eco, inspect(d)).empty());
}

TEST_CASE("Ambiguous geometry cannot prove connectivity", "[rework]") {
    auto d = board();
    SECTION("Repeated track width") {
        edit(d.pcb, "(width 0.2)", "(width 0.2)(width 1.0)");
    }
    SECTION("Missing coordinate") {
        edit(d.pcb, "(start 10 10)", "");
    }
    SECTION("A track is entirely inside the via drill") {
        d.pcb.insert(d.pcb.rfind(')'), segment(87, "35 5", "35.05 5", "/KEEP", "In1.Cu"));
    }
    SECTION("Noncanonical UUID") {
        edit(d.pcb, id(11), "bad");
    }
    SECTION("A partial via cannot prove an outer contact") {
        edit(d.pcb, "(via(at", "(via blind(at");
    }
    CHECK_THROWS(plan(d, eco, inspect(d)));
}

TEST_CASE("A failed approval keeps the exact source bytes", "[rework]") {
    auto d = board();
    const auto a = prepare_a(d, eco, id(51), id(30), id(14), {});
    auto before = d;
    RevisionB preview(d, a.manifest, a.manifest.sha256());
    CHECK_THROWS(preview.approve(d, "missing-kicad-for-rework-test"));
    CHECK(d == before);
    CHECK_FALSE(preview.undo(d));
}

TEST_CASE("A new Rev B short blocks the preview", "[rework]") {
    auto d = board();
    d.pcb.insert(d.pcb.rfind(')'), segment(82, "10 5", "8 5", "/KEEP") + segment(83, "8 5", "8 15", "/KEEP") +
                                       segment(84, "8 15", "11 15", "/KEEP"));
    const auto a = prepare_a(d, eco, id(51), id(30), id(14), {});
    CHECK_THROWS(RevisionB(d, a.manifest, a.manifest.sha256()));
}

TEST_CASE("KiCad blocks a Rev B branch with too little clearance", "[rework]") {
    const auto* cli = std::getenv("KR_REWORK_KICAD");
    if (!cli) SKIP("Set KR_REWORK_KICAD to run the KiCad approval check.");
    auto d = board();
    d.pcb.insert(d.pcb.rfind(')'), segment(82, "10 5", "8 5", "/KEEP") + segment(83, "8 5", "8 15", "/KEEP") +
                                       segment(84, "8 15", "9.77 15", "/KEEP"));
    const auto a = prepare_a(d, eco, id(51), id(30), id(14), {});
    RevisionB preview(d, a.manifest, a.manifest.sha256());
    const auto before = d;
    CHECK_THROWS_WITH(preview.approve(d, cli), "KiCad found violations");
    CHECK(d == before);
}
} // namespace
