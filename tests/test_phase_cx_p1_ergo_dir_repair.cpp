// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/daily_edit_ergonomics.hpp"
#include "kr/input_sha256.hpp"
#include "kr/layer_direction_profile.hpp"
#include "kr/undo_toast_lib_repair.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <bit>
#include <fstream>
#include <limits>
#include <numbers>
#include <thread>

namespace {
using namespace kr;
using Catch::Approx;
using D = EditDimension;
constexpr auto inf = std::numeric_limits<double>::infinity();

TEST_CASE("Measurements consume the full token in the requested dimension") {
    CHECK(edit_measurement("10nm", D::length).value() == Approx(.01));
    CHECK(edit_measurement("+1.5mm", D::length) == 1500);
    CHECK(edit_measurement("-3um", D::length) == -3);
    CHECK(edit_measurement("2mil", D::length) == 50.8);
    CHECK(edit_measurement(".1in", D::length) == 2540);
    CHECK(edit_measurement("1rad", D::angle).value() == Approx(180 / std::numbers::pi));
    CHECK(edit_measurement("-42deg", D::angle) == -42);
    CHECK(edit_measurement("1e3ps", D::time) == 1000);
    CHECK(edit_measurement("1ns", D::time) == 1000);
    CHECK(edit_measurement("1us", D::time) == 1000000);
    CHECK(edit_measurement("1kohm", D::resistance) == 1000);
    CHECK(edit_measurement("10pF", D::capacitance).value() == Approx(1e-11));
    CHECK(edit_measurement("1H", D::inductance) == 1);
    CHECK(edit_measurement("5V", D::voltage) == 5);
    CHECK(edit_measurement("2mA", D::current) == .002);
    for (auto bad : {"", "4x#", "12mm extra", "35ps", "NaN", "Inf", "NaNmm", "-infmm", "1e999mm",
                     "1e308in", "mm", "5", "1mmm", "1.mm#", "+-2mm", "1 mm", "+", "0x2mm"})
        CHECK_FALSE(edit_measurement(bad, D::length));
    CHECK_FALSE(edit_measurement("1 F", D::capacitance));
    CHECK_FALSE(edit_measurement("1V", D::current));
    CHECK_FALSE(edit_measurement("1mm", D::angle));
    CHECK_FALSE(edit_measurement("3deg", D::time));
}

TEST_CASE("Quick placement retains package zeroes, SI case and typed attributes") {
    const auto r = quick_place("10k 0603").value();
    CHECK(r.unit == "ohm");
    CHECK(r.value == "10k");
    CHECK(r.magnitude == 10000);
    CHECK(r.package == "0603");
    CHECK(quick_place("100nF 0402 50V")->volts == 50);
    const auto l = quick_place("4.7uH 4020").value();
    CHECK(l.magnitude == Approx(4.7e-6));
    CHECK(l.unit == "H");
    CHECK(quick_place("1M 0805 1%")->tolerance_percent == 1);
    CHECK(quick_place("1M 0805 1%")->magnitude == 1e6);
    CHECK(quick_place("22pF 0402 C0G")->dielectric == "C0G");
    CHECK(quick_place(" 1ohm\t0805 ")->magnitude == 1);
    for (auto bad : {"", "NaN 0603", "-3 0402", "2x 0402", "1mF 04ab", "1k 0000", "1 0402 X7R",
                     "1F 0603 2V 3V", "1F 0603 0V", "3F 0603 2x%", "2 0201 101%", "2 0201 2% ?",
                     "1k", "1k 0402 garbage", "2F 0603 C0G X7R", "1kk 0603", "1e308G 0603"})
        CHECK_FALSE(quick_place(bad));
}

TEST_CASE("Inline value tabs stage one revision-bound command without changing input") {
    auto design = std::make_shared<GuiDesign>();
    const std::vector<std::string> refs{"R10", "R02", "R9", "R1", "R2", "R1A", "C3", "R123456789012345678901234"};
    design->board = "(kicad_pcb (setup)";
    for (const auto& ref : refs)
        design->board += "(footprint Lib:R (property Reference " + ref + ")(property Value old))";
    design->board += ")";
    const GuiSnapshot snapshot{19, design};
    ValueTabs tabs(snapshot, refs);
    CHECK_THROWS(tabs.finish());
    CHECK_THROWS(tabs.tab(""));
    for (auto ref : {"C3", "R1", "R1A", "R2", "R02", "R9", "R10", "R123456789012345678901234"}) {
        CHECK(tabs.current() == ref);
        tabs.tab(std::string(ref) + "\"");
    }
    CHECK(tabs.current().empty());
    CHECK_THROWS(tabs.tab("extra"));
    const auto command = tabs.finish();
    CHECK(command.base_revision == 19);
    REQUIRE(command.edits.replace_top_level_raw.size() == refs.size());
    for (const auto& [i, text] : command.edits.replace_top_level_raw) {
        const auto item = parse_kicad_sexpr(text);
        CHECK(item.find_all("property").at(1)->atom_at(2) == refs.at(i - 2) + "\"");
    }
    CHECK(design->board.find("Value old") != std::string::npos);
    CHECK_THROWS(ValueTabs(snapshot, {}));
    CHECK_THROWS(ValueTabs(snapshot, {"R1", "R1"}));
    CHECK_THROWS(ValueTabs(snapshot, {"R4"}));
    design->board = "(kicad_pcb (footprint X (property Reference R1)))";
    CHECK_THROWS(ValueTabs(snapshot, {"R1"}));
}

KiCadPcb sample_board() {
    KiCadPcb pcb;
    pcb.raw_text = R"((kicad_pcb (footprint R (at 1 1) (pad "1" smd circle (at 1 0)))
        (segment (start 2 1) (end 6 1)) (segment (end 2 1) (start 1 1))))";
    pcb.root = parse_kicad_sexpr(pcb.raw_text);
    auto& fp = pcb.footprints.emplace_back();
    fp.top_level_index = 1;
    fp.reference = "R1";
    fp.position_um = {1000, 1000};
    auto& pad = fp.pads.emplace_back();
    pad.position_um = {2000, 1000};
    pad.local_position_um = {1000, 0};
    pad.net_name = "N";
    pad.pad_shape = "circle";
    pad.size_um = {300, 300};
    pad.copper_layers = {"F.Cu"};
    auto& track = pcb.segments.emplace_back();
    track.top_level_index = 2;
    track.net_name = "N";
    track.width_um = 100;
    track.start_um = pad.position_um;
    track.end_um = {6000, 1000};
    track.layer = "F.Cu";
    auto other = track;
    other.start_um = {1000, 1000};
    other.end_um = pad.position_um;
    other.top_level_index = 3;
    pcb.segments.push_back(other);
    other.layer = "B.Cu";
    pcb.segments.push_back(other);
    return pcb;
}

TEST_CASE("Rotation and arrow nudges preview attached tracks at board precision") {
    auto pcb = sample_board();
    const auto clear = [](const KiCadFootprint& fp, const std::vector<KiCadSegment>& changed) {
        REQUIRE(changed.size() == 2);
        CHECK(norm(changed[0].start_um - fp.pads[0].position_um) < .001);
        CHECK(norm(changed[1].end_um - fp.pads[0].position_um) < .001);
        CHECK(changed[0].end_um.x == 6000);
        const auto obstacle = Shape::circle({4000, 1000}, 100);
        return dist_segment_shape(changed[0].start_um, changed[0].end_um, obstacle) >= 150;
    };
    auto command = preview_pose(pcb, 7, "R1", 37.5, {200, -200}, clear);
    CHECK(command.base_revision == 7);
    const auto& changes = command.edits.replace_top_level_raw;
    REQUIRE(changes.size() == 3);
    const auto fp = parse_kicad_sexpr(changes.front().second);
    CHECK(fp.find("at")->number_at(1) == 1.2);
    CHECK(fp.find("pad")->find("at")->number_at(3) == 37.5);
    CHECK(parse_kicad_sexpr(changes[1].second).find("start")->number_at(2) == Approx(.191239));
    CHECK(pcb.segments[0].start_um.y == 1000);
    CHECK(pcb.footprints[0].rotation_deg == 0);
    CHECK_NOTHROW(preview_pose(pcb, 7, "R1", 0, {0, 1000}, clear));
    CHECK_THROWS(preview_pose(pcb, 7, "R1", 0, {100, 0}, clear));
    CHECK_THROWS(preview_pose(pcb, 7, "R1", inf, {}, clear));
    CHECK_THROWS(preview_pose(pcb, 7, "R1", 0, {}, {}));
    CHECK_THROWS(preview_pose(pcb, 7, "R1", 0, {4000, 0}, clear));
    pcb.segments[0].locked = true;
    CHECK_THROWS(preview_pose(pcb, 7, "R1", 20, {}, clear));
    pcb.footprints[0].pads[0].locked = true;
    CHECK_THROWS(preview_pose(pcb, 7, "R1", 20, {}, clear));
    pcb.footprints[0].locked = true;
    CHECK_THROWS(preview_pose(pcb, 7, "R1", 20, {}, clear));
}

TEST_CASE("Foreign copper blocks a pose before the host rule check") {
    auto pcb = sample_board();
    bool checked = false;
    const auto host = [&](const auto&, const auto&) { checked = true; return true; };
    auto& via = pcb.vias.emplace_back();
    via.net_name = "GND";
    via.position_um = {4000, 1200};
    via.size_um = 200;
    CHECK_THROWS(preview_pose(pcb, 1, "R1", 0, {}, host, 51));
    CHECK_FALSE(checked);
    CHECK_NOTHROW(preview_pose(pcb, 1, "R1", 0, {}, host, 50));
    CHECK(checked);
    via.span_layers = {"B.Cu"};
    CHECK_NOTHROW(preview_pose(pcb, 1, "R1", 0, {}, host, 250));
    auto blocker = pcb.footprints[0];
    blocker.reference = "R2";
    blocker.pads[0].net_name = "GND";
    blocker.pads[0].position_um = {2000, 1300};
    pcb.footprints.push_back(blocker);
    CHECK_THROWS(preview_pose(pcb, 1, "R1", 0, {0, 300}, host));
    pcb.footprints.pop_back();
    auto cross = pcb.segments.front();
    cross.top_level_index = 5;
    cross.net_name = "GND";
    cross.start_um = {3000, 500};
    cross.end_um = {3000, 1500};
    pcb.segments.push_back(cross);
    CHECK_THROWS(preview_pose(pcb, 1, "R1", 0, {}, host));
    CHECK_THROWS(preview_pose(pcb, 1, "R1", 0, {}, host, -1));
}

const std::vector<std::string> copper{"F.Cu", "In1.Cu", "In2.Cu", "B.Cu"};

TEST_CASE("Untouched step and via costs preserve legacy bits") {
    const LayerDirectionProfile profile(copper);
    CHECK(profile.via_cost(19.125) == 19.125);
    CHECK(LayerDirectionProfile({"F.Cu"}).steps(0, 10).cost[2] == 1);
    for (double k : {0., .125, .33}) {
        for (std::size_t i = 0; i < copper.size(); ++i) {
            const auto row = profile.steps(i, k, 2, 1.25f);
            CHECK(row.axis == (i % 2 ? LayerAxis::vertical : LayerAxis::horizontal));
            for (std::size_t d = 0; d < 8; ++d) {
                const bool against = i % 2 ? d % 4 == 0 : d % 4 == 2;
                const float penalty = d % 2 ? static_cast<float>(k) / 2 : (against ? static_cast<float>(k) : 0);
                const float reference = (d % 2 ? static_cast<float>(std::sqrt(2.)) : 1.f) *
                                        (1.f + penalty + 2.f) * 1.25f;
                CHECK(std::bit_cast<unsigned>(reference) == std::bit_cast<unsigned>(row.cost[d]));
            }
        }
    }
}

TEST_CASE("Project weights and layer overrides persist by physical name and reject partial input") {
    LayerDirectionProfile p(copper, R"({"via_weight":1.25,"off_axis_penalty":2,"avoidance":{"In1.Cu":3,"B.Cu":2},
        "directions":{"F.Cu":"V","In1.Cu":"H"}})");
    CHECK(p.via_cost(8) == 10);
    CHECK(p.steps(1).cost[2] == 9);
    p.set_direction("F.Cu=ANY");
    const auto saved = p.json();
    LayerDirectionProfile reloaded({"F.Cu", "In1.Cu", "B.Cu"}, saved);
    CHECK(reloaded.json() == saved);
    CHECK(reloaded.steps(2).cost[0] == 2);
    CHECK(reloaded.steps(0).axis == LayerAxis::any);
    for (auto bad : {"F.Cu", "F.Cu=h", "F.Cu=H ", "In3.Cu=H", "B.Cu=90", "F.Cu=V=H", "=ANY"})
        CHECK_THROWS_AS(p.set_direction(bad), std::invalid_argument);
    CHECK(p.json() == saved);
    for (auto bad : {"[]", "null", "{}x", R"({"via_weight":NaN})", R"({"via_weight":-1})",
                     R"({"via_weight":2,"via_weight":1})", R"({"off_axis_penalty":"2"})",
                     R"({"avoidance":{"B.Cu":-1}})", R"({"avoidance":{"In3.Cu":1}})", R"({"speed":1})",
                     R"({"directions":{"F.Cu":45}})", R"({"directions":{"F.Cu":"D"}})", R"({"avoidance":[]})"})
        CHECK_THROWS_AS(LayerDirectionProfile(copper, bad), std::invalid_argument);
    CHECK_THROWS(LayerDirectionProfile(std::vector<std::string>{}));
    CHECK_THROWS(LayerDirectionProfile({"F.Cu", "F.Cu"}));
    CHECK_THROWS(LayerDirectionProfile({"In01.Cu"}));
    CHECK_THROWS(LayerDirectionProfile({"In31.Cu"}));
    CHECK_THROWS(p.steps(1, 0, -1));
    CHECK_THROWS(p.steps(1, 0, 0, std::numeric_limits<float>::max()));
    CHECK_THROWS(p.via_cost(inf));
}

// Four fixed terminal pairs have plated holes on every layer. Choose the least
// expensive straight route per pair, breaking equal costs by stack order.
std::string route_fixture(std::size_t workers) {
    LayerDirectionProfile p(copper);
    p.set_direction("F.Cu=135");
    p.set_direction("In1.Cu=45");
    p.set_direction("In2.Cu=V");
    p.set_direction("B.Cu=H");
    std::array<std::string, 4> tracks;
    std::vector<std::jthread> pool;
    for (std::size_t worker = 0; worker < workers; ++worker) {
        pool.emplace_back([&, worker] {
            for (std::size_t d = worker; d < tracks.size(); d += workers) {
                std::size_t best = 0;
                for (std::size_t layer = 1; layer < copper.size(); ++layer)
                    if (p.steps(layer).cost[d] < p.steps(best).cost[d]) best = layer;
                const int x = 10 + static_cast<int>(d) * 20;
                const std::string a = std::to_string(x) + " 10";
                const std::string b = std::to_string(x + std::array{8, 8, 0, -8}[d]) + (d ? " 18" : " 10");
                const std::string net = "(net " + std::to_string(d + 1) + " \"N" + std::to_string(d) + "\")";
                auto terminal = [&](std::string position, std::string ref) {
                    return "(footprint \"Terminal\" (layer \"F.Cu\") (at " + position +
                           ") (property \"Reference\" \"J" + ref + "\" (at 0 -2) (layer \"F.SilkS\") (hide yes))"
                           " (pad \"1\" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8)"
                           " (layers \"*.Cu\" \"*.Mask\") " + net + "))\n";
                };
                tracks[d] = net + "\n" + terminal(a, std::to_string(2*d+1)) + terminal(b, std::to_string(2*d+2)) +
                    "(segment (start " + a + ") (end " + b + ") (width 0.3) (layer \"" + copper[best] + "\") (net " + std::to_string(d + 1) + "))\n";
            }
        });
    }
    pool.clear();
    std::string board = "(kicad_pcb (version " + std::to_string(kMaxSupportedKiCadPcbVersion) +
        R"() (generator "test")
        (layers (0 "F.Cu" signal) (4 "In1.Cu" signal) (6 "In2.Cu" signal) (2 "B.Cu" signal)
                (5 "F.SilkS" user "F.Silkscreen") (25 "Edge.Cuts" user))
        (gr_rect (start 2 2) (end 80 26) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
)";
    for (const auto& track : tracks) board += track;
    return board + ")\n";
}

TEST_CASE("Directional dominance is symmetric and one and four workers route identical native bytes") {
    LayerDirectionProfile profile(copper);
    for (const auto* label : {"H", "45", "V", "135", "ANY"}) {
        profile.set_direction(std::string("F.Cu=") + label);
        const auto row = profile.steps(0);
        for (std::size_t d = 0; d < 4; ++d) {
            CHECK(row.cost[d] == row.cost[d + 4]);
            const float normalized = row.cost[d] / (d % 2 ? std::numbers::sqrt2_v<float> : 1.f);
            if (row.axis == LayerAxis::any || static_cast<std::size_t>(row.axis) == d) CHECK(normalized == 1);
            else CHECK(normalized > 1);
        }
    }
    const auto board = route_fixture(1);
    CHECK(route_fixture(4) == board);
    const auto root = parse_kicad_sexpr(board);
    const auto traces = root.find_all("segment");
    REQUIRE(traces.size() == 4);
    const std::array expected{"B.Cu", "In1.Cu", "In2.Cu", "F.Cu"};
    for (std::size_t i = 0; i < 4; ++i) CHECK(traces[i]->find("layer")->atom_at(1) == expected[i]);
#ifdef KR_WRITE_DIRECTION_FIXTURE
    std::ofstream out("directional.kicad_pcb", std::ios::binary);
    out << board;
    out.close();
    REQUIRE(out.good());
#endif
}

TEST_CASE("Undo redo labels, padded Show target and history forks") {
    ToastHistory history;
    const Box view{0, 0, 200, 100};
    CHECK_THROWS(history.undo(view, 0));
    CHECK_THROWS(history.accepted("", view));
    history.accepted("Moved U3 2.5 mm right", {10, 20, 30, 40});
    history.accepted("Routed 4 tracks on F.Cu", {300, 10, 320, 30});
    CHECK_THROWS(history.undo({}, 10));
    const auto toast = history.undo(view, 5);
    CHECK(toast.text == "Undo: Routed 4 tracks on F.Cu");
    CHECK(toast.affected.x0 == 300);
    REQUIRE(toast.show);
    CHECK(toast.show->x0 == 280);
    CHECK(toast.show->x1 == 340);
    CHECK(toast.show->y0 == 5);
    CHECK(toast.show->y1 == 35);
    CHECK_FALSE(history.undo(view, 5).show);
    CHECK(history.redo(view, 0).text == "Redo: Moved U3 2.5 mm right");
    history.accepted("Placed J1", {-1, 0, -1, 0});
    CHECK_THROWS(history.redo(view, 1));
    CHECK(history.undo(view, 0).show->x0 == -101);
}

TEST_CASE("Batch repair validates all twenty footprints, symbols and models before byte restore") {
    using K = LibraryKind;
    const LibraryKey part{K::footprint, "Lost", "D"}, symbol{K::symbol, "Lost", "D"};
    const LibraryKey model{K::model, "old", "D.step"};
    const LibraryKey new_part{K::footprint, "Local", "Dual"}, new_symbol{K::symbol, "Local", "Diode"};
    const LibraryKey new_model{K::model, "models", "dual.step"};
    RepairFiles files{{"board", "(kicad_pcb\r\n"}, {"sheet", R"((kicad_sch
        (symbol (lib_id "Lost:D") (pin "K") (pin "A"))))"}};
    for (int i = 0; i < 20; ++i)
        files["board"] += "(footprint \"Lost:D\" (property Reference D" + std::to_string(i + 1) +
            ") (pad \"1\") (pad \"2\") (model \"old/D.step\"))\r\n";
    files["board"] += ")\r\n";
    const auto before = files;
    const auto hash = input_sha256(before.at("board"));
    LibraryCatalog catalog{{new_part, {"2", "1"}}, {new_symbol, {"A", "K"}}, {new_model, {}}};
    const auto missing = missing_libraries(files, catalog);
    REQUIRE(missing.size() == 3);
    CHECK(missing.at(part) == 20);
    CHECK(missing.at(symbol) == 1);
    CHECK(missing.at(model) == 20);
    const LibraryReplacements all{{part, new_part}, {symbol, new_symbol}, {model, new_model}};
    CHECK_THROWS(repair_libraries(files, catalog, {}));
    CHECK_THROWS(repair_libraries(files, catalog, {{part, new_symbol}}));
    catalog[new_part] = {"1", "3"};
    CHECK_THROWS(repair_libraries(files, catalog, all));
    catalog[new_part] = {"1"};
    CHECK_THROWS(repair_libraries(files, catalog, all));
    catalog[new_part] = {"1", "2"};
    catalog[new_symbol] = {"A", "B"};
    CHECK_THROWS(repair_libraries(files, catalog, all));
    CHECK(files == before);
    catalog[new_symbol] = {"A", "K"};
    const auto restore = repair_libraries(files, catalog, all);
    CHECK(restore.sha256().size() == 64);
    CHECK(missing_libraries(files, catalog).empty());
    CHECK(files.at("board").find("Local:Dual") != std::string::npos);
    CHECK(files.at("board").find("models/dual.step") != std::string::npos);
    CHECK(files.at("sheet").find("Local:Diode") != std::string::npos);
    files["board"] += " ";
    CHECK_THROWS(restore.restore(files));
    files["board"].pop_back();
    restore.restore(files);
    CHECK(input_sha256(files.at("board")) == hash);
    CHECK(files == before);
    CHECK_THROWS(missing_libraries({{"wrong", "(other)"}}, catalog));
    CHECK_THROWS(missing_libraries({{"broken", "(kicad_sch (symbol))"}}, catalog));
    CHECK_THROWS(missing_libraries({{"broken", "(kicad_pcb (footprint Bad:))"}}, catalog));
    CHECK(missing_libraries({{"board", "(kicad_pcb (footprint Part))"}}, catalog).size() == 1);
}
TEST_CASE("Schematic footprint assignments use every pin identifier and keep unrelated fields") {
    const LibraryKey src{LibraryKind::footprint, "Missing", "Conn"};
    const LibraryKey dst{LibraryKind::footprint, "Local", "Conn"};
    const LibraryCatalog catalog{{dst, {"A", "B"}}, {{LibraryKind::symbol, "Local", "Conn"}, {"A", "B"}}};
    RepairFiles files{{"sheet", R"((kicad_sch
        (symbol (lib_id "Local:Conn") (property "Footprint" "Missing:Conn")
        (property "Value" "Missing:Conn") (pin "A") (pin "B"))
        (symbol (lib_id "Local:Conn") (property "Footprint" "") (pin "A") (pin "B"))))"}};
    REQUIRE(missing_libraries(files, catalog).at(src) == 1);
    const auto saved = repair_libraries(files, catalog, {{src, dst}});
    CHECK(missing_libraries(files, catalog).empty());
    CHECK(files.at("sheet").find(R"("Value" "Missing:Conn")") != std::string::npos);
    saved.restore(files);
    files["sheet"].insert(files["sheet"].size() - 1, R"((symbol (lib_id "Local:Conn")
        (property "Footprint" "Missing:Conn") (pin "A") (pin "A")))");
    const auto mixed = files;
    CHECK_THROWS(repair_libraries(files, catalog, {{src, dst}}));
    CHECK(files == mixed);
}
}  // namespace
