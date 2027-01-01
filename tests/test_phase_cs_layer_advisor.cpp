// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include "kr/cli.hpp"
#include "kr/native_board_model.hpp"
#include "route_checks.hpp"
#include "kr/layer_stack_advisor.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <random>
#include <stdexcept>

namespace {
using namespace kr;
namespace fs = std::filesystem;
template <class F> void rejects(F body) {
    CHECK_THROWS_AS(body(), std::invalid_argument);
}

struct Folder {
    fs::path old = fs::current_path();
    fs::path path = fs::temp_directory_path() / ("kr-layer-tests-" + std::to_string(std::random_device{}()));
    Folder() {
        CHECK(fs::create_directory(path));
        fs::current_path(path);
    }
    ~Folder() {
        fs::current_path(old);
        fs::remove_all(path);
    }
};

void put(const std::string &path, const std::string &bytes) {
    std::ofstream f(path, std::ios::binary);
    f << bytes;
    f.close();
    CHECK(f.good());
}

std::string board(int pins = 2, const std::string &extra = {}) {
    std::string s = R"((kicad_pcb (version 20260206) (generator "hyperroute")
(general (thickness 1.6)) (paper "A4")
(layers (0 "F.Cu" signal "top") (2 "B.Cu" signal) (25 "Edge.Cuts" user) (1 "F.Mask" user) (3 "B.Mask" user))
(setup (pad_to_mask_clearance 0))
(gr_rect (start 0 0) (end 10 10) (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts"))
)";
    const std::string places[] = {"2 5", "8 5", "5 2", "5 8", "2 2", "8 8"};
    for (int i = 0; i < pins; ++i) {
        s += "(footprint \"Land\" (layer \"F.Cu\") (at " + places[i] + ") (property \"Reference\" \"J" +
             std::to_string(i + 1) +
             "\" (at 0 0) (layer \"F.SilkS\") (hide yes))\n"
             "(pad \"1\" thru_hole circle (at 0 0) (size 1.5 1.5) (drill 0.7) (layers \"*.Cu\" \"*.Mask\") (net "
             "\"" +
             std::string(1, "AABBCC"[i]) + "\")))\n";
    }
    return s + extra + ")";
}

ApprovedStack approved(int n) {
    ApprovedStack stack;
    stack.copper_layers = n;
    stack.cost = n * 100;
    stack.stackup = "(stackup";
    for (int i = 0; i < n; ++i) {
        const std::string name = i == 0 ? "F.Cu" : i == n - 1 ? "B.Cu" : "In" + std::to_string(i) + ".Cu";
        if (i)
            stack.stackup += " (layer \"dielectric " + std::to_string(i) + "\" (type \"core\") (thickness " +
                             std::to_string((1.6 - .035 * n) / (n - 1)) +
                             ") (material \"FR4\") (epsilon_r 4.4) (loss_tangent 0.02))";
        stack.stackup += " (layer \"" + name + "\" (type \"copper\") (thickness 0.035))";
    }
    stack.stackup += ")";
    return stack;
}

std::string translated(const std::string &text, int n) {
    auto edit = edit_copper_layers(read_kicad_pcb(text), approved(n));
    CHECK(edit.error == EditError::None);
    const auto pcb = read_kicad_pcb(edit.bytes);
    CHECK(pcb.copper_layer_names().size() == static_cast<std::size_t>(n));
    CHECK(pcb.stackup.dielectrics.size() == static_cast<std::size_t>(n - 1));
    CHECK(pcb.stackup.copper_layers.size() == static_cast<std::size_t>(n));
    CHECK(edit.bytes.substr(edit.bytes.find("(gr_rect")) == text.substr(text.find("(gr_rect")));
    CHECK(edit.bytes.find("(0 \"F.Cu\" signal \"top\")") != std::string::npos);
    return edit.bytes;
}

TEST_CASE("Preserve the native board and reject unsafe stack changes", "[layer_advisor]") {
    Folder folder;
    const auto base = read_kicad_pcb(board());
    for (int n = 2; n <= 32; n += 2) translated(board(), n);
    for (int n : {0, 1, 3, 33, 34}) CHECK(edit_copper_layers(base, approved(n)).error == EditError::InvalidCount);
    const auto four = translated(board(), 4);
    auto annotated = four;
    annotated.insert(annotated.find("(layer \"F.Cu\" (type"), "# preserve this comment\n");
    CHECK(translated(annotated, 6).find("# preserve this comment") != std::string::npos);
    auto bad = approved(4);
    for (const auto &s : {"", "(stackup)", "(stackup", "(other)"}) {
        bad.stackup = s;
        CHECK(edit_copper_layers(base, bad).error == EditError::InvalidStackup);
    }
    for (const std::string token : {"FR4", "0.035", "In2.Cu", "core"}) {
        bad = approved(4);
        bad.stackup.replace(bad.stackup.find(token), token.size(), token == "0.035" ? "0" : "");
        CHECK(edit_copper_layers(base, bad).error == EditError::InvalidStackup);
    }
    CHECK(edit_copper_layers(read_kicad_pcb("(kicad_pcb)"), approved(2)).error == EditError::InvalidStackup);
    bad = approved(4);
    bad.stackup.replace(bad.stackup.find("0.035"), 5, "0.060");
    CHECK(edit_copper_layers(base, bad).error == EditError::InvalidStackup);
    auto pcb = read_kicad_pcb(four);
    CHECK(edit_copper_layers(pcb, approved(2), {{"In1.Cu"}, ""}).error == EditError::ReferencePlane);
    CHECK(edit_copper_layers(pcb, approved(6), {{}, "Z50"}).error == EditError::Impedance);
    const auto occupied_board = [&](const std::string &obj) {
        return read_kicad_pcb(four.substr(0, four.size() - 1) + obj + ")");
    };
    for (const auto &obj : {R"((segment (start 1 1) (end 2 2) (width 0.2) (layer "In2.Cu") (net "A")))",
                            R"((arc (start 1 1) (mid 2 3) (end 3 1) (width 0.2) (layer "In1.Cu") (net "A")))",
                            R"((gr_line (start 1 1) (end 3 3) (layer "In2.Cu") (width 0.2)))",
                            R"((zone (net "A") (layers "In2.Cu" "B.Cu")))", R"((zone (net "A") (layers "*.Cu")))",
                            R"((footprint "Test" (layer "F.Cu") (pad "1" smd rect (size 1 1) (layers "In1.Cu"))))",
                            R"((via blind (at 1 1) (size 1) (drill 0.4) (layers "In1.Cu" "In2.Cu")))",
                            R"((via (at 1 1) (size 1) (drill 0.4) (locked yes) (layers "F.Cu" "B.Cu")))"}) {
        auto refusal = edit_copper_layers(occupied_board(obj), approved(2));
        CHECK(refusal.error == EditError::LayerOccupied);
        CHECK(refusal.bytes.empty());
        CHECK_FALSE(refusal.reason.empty());
    }
    auto latent = occupied_board(R"((gr_line (start 1 1) (end 2 2) (layer "In3.Cu") (width 0.1)))");
    CHECK(edit_copper_layers(latent, approved(6)).error == EditError::LayerOccupied);
    auto custom = occupied_board(R"((via (at 2 2) (size 1) (drill 0.4) (layers "F.Cu" "B.Cu") (padstack)))");
    CHECK(edit_copper_layers(custom, approved(6)).error == EditError::ViaSpan);
    for (const std::string change : {"(4 \"Other\" user)", "(25 \"Other\" user)", "(29 \"Other\" user \"In1.Cu\")"}) {
        auto collision = board();
        collision.insert(collision.find("(25 "), change);
        CHECK(edit_copper_layers(read_kicad_pcb(collision), approved(4)).error == EditError::InvalidStackup);
    }
    auto alias = four;
    alias.insert(alias.find("signal)", alias.find("In2.Cu")) + 6, " \"GNDPlane\"");
    alias.insert(alias.rfind(')'), "(zone (net \"A\") (layer \"GNDPlane\"))");
    CHECK(edit_copper_layers(read_kicad_pcb(alias), approved(2)).error == EditError::LayerOccupied);
    auto blind = occupied_board(R"((via blind (at 2 2) (size 1) (drill 0.4) (layers "F.Cu" "In1.Cu")))");
    auto six = approved(6);
    CHECK(edit_copper_layers(blind, six).error == EditError::ViaSpan);
    six.allowed_blind_spans.emplace("F.Cu", "In1.Cu");
    CHECK(edit_copper_layers(blind, six).error == EditError::None);
    auto through = occupied_board(R"((via (at 2 2) (size 1) (drill 0.4) (layers "F.Cu" "B.Cu")))");
    CHECK(edit_copper_layers(through, approved(2)).error == EditError::None);
    CHECK(airwire_density(read_kicad_pcb(board(0))).airwire_crossings_per_connection == 0);
    CHECK(airwire_density(base).connections == 1);
    auto density = airwire_density(read_kicad_pcb(board(6)));
    CHECK(density.connections == 3);
    CHECK(density.crossings == 3);
    CHECK(density.airwire_crossings_per_connection == 1);
    auto far = base;
    far.footprints.front().pads.front().position_um.x = 3e6;
    rejects([&] { airwire_density(far); });
    put("input.kicad_pcb", board());
    put("4.stackup", approved(4).stackup);
    auto power = four;
    power.replace(power.find("signal", power.find("In2.Cu")), 6, "power");
    CHECK(edit_copper_layers(read_kicad_pcb(power), approved(2)).error == EditError::ReferencePlane);
    auto controlled = four;
    controlled.insert(controlled.find("(stackup") + 8, " (dielectric_constraints yes)");
    CHECK(edit_copper_layers(read_kicad_pcb(controlled), approved(6)).error == EditError::Impedance);
    auto locked = four;
    locked.replace(locked.find("0.035"), 5, "0.035 locked");
    CHECK(edit_copper_layers(read_kicad_pcb(locked), approved(6)).error == EditError::InvalidStackup);
    for (const auto &field : {"(type core)", "(material FR4)", "(epsilon_r -1)", "(unknown 1)"}) {
        bad = approved(4);
        bad.stackup.insert(bad.stackup.find("(thickness"), field);
        CHECK(edit_copper_layers(base, bad).error == EditError::InvalidStackup);
    }
    auto invalid = approved(4);
    invalid.stackup.erase(invalid.stackup.find("(material"), 16);
    auto denied = advise_layer_stack("input.kicad_pcb", {invalid});
    CHECK_FALSE(denied.selected);
    CHECK(denied.trials.front().expansions == 0);
    CHECK(denied.trials.front().drc_violations == -1);
    auto unpriced = approved(2);
    unpriced.cost.reset();
    rejects([&] { advise_layer_stack("input.kicad_pcb", {unpriced, approved(4)}); });
    for (const auto &list : {"", "1", "5", "34", "2,2", "2,", "2x", "2,,4"})
        rejects([&] { run_layer_command({"--pcb-in", "input.kicad_pcb", "--try-layers", list}); });
    for (const auto &args : std::vector<std::vector<std::string>>{
             {"--try-layers", "4", "--pcb-out", "input.kicad_pcb"},
             {"--copper-layers", "4", "--pcb-out", "input.kicad_pcb"},
             {"--try-layers", "4", "--threads", "0"},
             {"--try-layers", "4", "--try-layers", "2"},
             {"--try-layers", "4", "--copper-layers", "4"},
             {"--copper-layers", "2,4", "--pcb-out", "new.kicad_pcb"}}) {
        std::ostringstream out, err;
        auto cmd = args;
        cmd.insert(cmd.end(), {"--pcb-in", "input.kicad_pcb"});
        CHECK(run_cli(cmd, out, err) == kExitUsage);
        CHECK_FALSE(err.str().empty());
    }
    std::ostringstream out, err;
    CHECK(run_cli({"--pcb-in", "input.kicad_pcb", "--try-layers", "8"}, out, err) == kExitError);
    CHECK_FALSE(fs::exists("new.kicad_pcb"));
    CHECK(read_file("input.kicad_pcb") == board());
    rejects([] { layer_stack_command({}); });
    rejects([] { layer_stack_command({"input.kicad_pcb", "--try-layers", "4x", "4.stackup"}); });
    rejects([] { layer_stack_command({"input.kicad_pcb", "--try-layers", "4,", "4.stackup"}); });
    rejects([] { layer_stack_command({"input.kicad_pcb", "--copper-layers", "5", "4.stackup"}); });
    rejects([] { advise_layer_stack("input.kicad_pcb", {}); });
    auto rejected = advise_layer_stack("input.kicad_pcb", {approved(3), approved(4)}, {{}, "controlled"});
    CHECK_FALSE(rejected.selected);
    REQUIRE(rejected.trials.size() == 2);
    CHECK_FALSE(rejected.trials[1].reason.empty());
    auto missing = advise_layer_stack("input.kicad_pcb", {approved(4)}, {}, {2, 1, "unavailable-kicad-cli"});
    CHECK_FALSE(missing.selected);
    CHECK(missing.trials[0].opens == -1);
    INFO(missing.trials[0].reason);
    CHECK(missing.trials[0].routed == 1);
    put("input.kicad_pcb", four);
    put("input.kicad_dru", "(version 1)\n(rule \"In1.Cu\" (constraint clearance (min 0.2mm)))");
    for (const auto &extra : {"(version 1)", "(rule test)", "(rule lower (constraint clearance (min 0.1mm)))"}) {
        auto change = approved(6);
        change.additional_rules = extra;
        auto denial = advise_layer_stack("input.kicad_pcb", {change});
        CHECK_FALSE(denial.selected);
        CHECK(denial.trials[0].expansions == 0);
    }
    rejects([] { layer_stack_command({"input.kicad_pcb", "--copper-layers", "4", "2.stackup", "4.stackup"}); });
    put("4.rules", "(version 1)");
    rejects([] { layer_stack_command({"input.kicad_pcb", "--copper-layers", "4", "4.stackup"}); });
    auto lost = advise_layer_stack("input.kicad_pcb", {approved(2)});
    CHECK_FALSE(lost.selected);
    CHECK(lost.trials.front().reason.find("removed layer") != std::string::npos);
    rejects([] { layer_stack_command({"input.kicad_pcb", "--try-layers", "2,4", "4.stackup"}); });
}

void verify(const LayerAdvice &advice) {
    REQUIRE(advice.selected.has_value());
    CHECK(advice.verdict == "first_passing_trial");
    const auto &trial = advice.trials.at(*advice.selected);
    CHECK(trial.opens == 0);
    CHECK(trial.drc_violations == 0);
    CHECK(trial.internal_violations == 0);
    CHECK(trial.kicad_version == "10.0.9");
    CHECK(trial.routed == trial.connections);
    auto model = make_native_board_for_routing(read_kicad_input(advice.routed_bytes, "copy.kicad_pcb"));
    RouteResult kept;
    kept.nets.resize(model.board.nets.size());
    CHECK(verify_routes(model.board, kept, model.options()).empty());
    for (int i = 0; i < static_cast<int>(model.board.nets.size()); ++i)
        CHECK(krtest::copper_connected(model.board, kept, i, true));
}

TEST_CASE("Check the approved layer copies with KiCad 10.0.9", "[layer_advisor][.live]") {
    Folder folder;
    for (int n : {2, 4, 6}) put(std::to_string(n) + ".stackup", approved(n).stackup);
    auto routed = board(2, R"((segment (start 2 5) (end 8 5) (width 0.3) (layer "F.Cu") (net "A")))");
    for (int n : {4, 6, 4, 2}) {
        put("input.kicad_pcb", routed);
        fs::remove("edited.kicad_pcb");
        std::ostringstream out, err;
        const int code = run_cli({"--pcb-in", "input.kicad_pcb", "--copper-layers", std::to_string(n),
                                  "--pcb-out", "edited.kicad_pcb"}, out, err);
        INFO(err.str());
        REQUIRE(code == kExitOk);
        CHECK(read_file("input.kicad_pcb") == routed);
        routed = translated(routed, n);
        CHECK(read_file("edited.kicad_pcb") == routed);
        CHECK(std::system("kicad-cli pcb drc --refill-zones --severity-all --format json --output drc.json "
                          "edited.kicad_pcb >log 2>err") == 0);
        CHECK(read_file("err").empty());
        detail::JsonValue data;
        std::string error;
        CHECK(detail::StrictJsonParser(read_file("drc.json")).parse(data, error));
        CHECK(data.obj_val.at("kicad_version").str_val == "10.0.9");
        CHECK(data.obj_val.at("violations").arr_val.empty());
        CHECK(data.obj_val.at("unconnected_items").arr_val.empty());
    }
    put("open.kicad_pcb", board());
    CHECK(layer_stack_command({"open.kicad_pcb", "--copper-layers", "4", "4.stackup"}) == translated(board(), 4));
    put("short.kicad_pcb", board(4, R"((segment (start 2 5) (end 5 2) (width 0.3) (layer "F.Cu") (net "A")))"));
    CHECK_THROWS_AS(layer_stack_command({"short.kicad_pcb", "--copper-layers", "4", "4.stackup"}), std::runtime_error);
    const std::string file = "sweep.kicad_pcb";
    const std::string project = R"({"board":{"design_settings":{"rules":{"min_track_width":0.25}}}})";
    put("sweep.kicad_pro", project);
    put("sweep.kicad_dru", "(version 1)\n");
    auto stacks = std::vector{approved(2), approved(4), approved(6)};
    stacks[1].additional_rules = R"((rule "extra" (constraint clearance (min 0.2mm))))";
    put(file, board());
    CHECK(layer_stack_command({file, "--try-layers", "4", "4.stackup"}).starts_with("first_passing_trial"));
    auto simple = advise_layer_stack(file, stacks);
    INFO(simple.trials.front().reason);
    verify(simple);
    CHECK(simple.selected == 0);
    CHECK(simple.trials.size() == 1);
    CHECK(read_kicad_pcb(simple.routed_bytes).segments.front().width_um >= 250);
    auto sweep = [&](int threads, int status) {
        const auto before = input_sha256(read_file(file));
        std::ostringstream out, err;
        const int code = run_cli({"--pcb-in", file, "--try-layers", "6,4,2", "--threads",
                                  std::to_string(threads), "--layer-profiles", "."}, out, err);
        INFO(err.str());
        INFO(out.str());
        CHECK(code == status);
        CHECK(input_sha256(read_file(file)) == before);
        CHECK(out.str().find(before) != std::string::npos);
        return out.str();
    };
    const auto first = sweep(1, kExitOk);
    CHECK(first.find("selected layers=2 ") != std::string::npos);
    CHECK(first.find("cost_delta=unassessed") != std::string::npos);
    put("2.cents", "500");
    put("4.cents", "400");
    put("6.cents", "600");
    CHECK(sweep(4, kExitOk).find("selected layers=4 ") != std::string::npos);
    put("2.cents", "200\n");
    put("4.rules", stacks[1].additional_rules);
    for (int pins : {6, 4, 2}) {
        CAPTURE(pins);
        const bool blocked = pins == 2;
        const std::string layers = blocked ? R"("*.Cu")" : R"("F.Cu" "B.Cu")";
        const auto text = board(pins, "(zone (net \"\") (layers " + layers + R"() (hatch edge 0.5)
(connect_pads (clearance 0.25)) (min_thickness 0.25)
(keepout (tracks not_allowed) (vias not_allowed) (pads allowed) (copperpour not_allowed) (footprints allowed))
(polygon (pts (xy 4 0) (xy 6 0) (xy 6 10) (xy 4 10)))) )");
        put(file, text);
        const int status = blocked ? kExitPartial : kExitOk;
        const auto report = sweep(1, status);
        INFO(report);
        CHECK(sweep(4, status) == report);
        auto one = advise_layer_stack(file, stacks, {}, {5, 1});
        if (pins == 4) {
            auto four = advise_layer_stack(file, stacks, {}, {5, 4});
            CHECK(one.verdict == four.verdict);
            CHECK(one.selected == four.selected);
            CHECK(one.routed_bytes == four.routed_bytes);
        }
        CHECK(one.input_sha256 == input_sha256(text));
        CHECK(input_sha256(read_file(file)) == one.input_sha256);
        CHECK(read_file("sweep.kicad_pro") == project);
        CHECK(read_file("sweep.kicad_dru") == "(version 1)\n");
        CHECK(one.trials.front().opens > 0);
        if (blocked) {
            CHECK_FALSE(one.selected);
            CHECK(one.routed_bytes.empty());
            CHECK(one.verdict == "no_verified_trial");
            CHECK(one.trials.size() == 3);
            CHECK(report.starts_with("no_verified_trial"));
        } else {
            verify(one);
            CHECK(one.trials.size() == 2);
            CHECK(one.trials.back().copper_layers == 4);
            CHECK(one.trials.back().routed == pins / 2);
            CHECK(report.find("selected layers=4 ") != std::string::npos);
            CHECK(report.find("cost_delta=200") != std::string::npos);
            if (pins == 6) CHECK(report.find("airwire_crossings_per_connection=1") != std::string::npos);
        }
    }
}
} // namespace
