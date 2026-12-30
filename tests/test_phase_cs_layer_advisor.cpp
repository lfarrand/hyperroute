// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Standalone. Pass --live to include KiCad 10.0.9 and actual routing sweeps.
#include "kr/layer_stack_advisor.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>

namespace {
using namespace kr;
namespace fs = std::filesystem;
int checks = 0;
#define CHECK(expr)                                                                                               \
    do {                                                                                                          \
        ++checks;                                                                                                 \
        if (!(expr)) throw std::runtime_error(std::to_string(__LINE__) + ": " #expr);                             \
    } while (false)

template <class F> void rejects(F body) {
    try {
        body();
    } catch (const std::invalid_argument &) {
        ++checks;
        return;
    }
    throw std::runtime_error("expected refusal");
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
(gr_rect (start 0 0) (end 30 30) (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts"))
)";
    const std::string places[] = {"4 15", "26 15", "15 4", "15 26", "8 8", "22 22"};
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

void edit_tests() {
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
        CHECK(refusal.error == EditError::LayerOccupied && refusal.bytes.empty() && !refusal.reason.empty());
    }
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
    CHECK(density.connections == 3 && density.crossings == 3 && density.airwire_crossings_per_connection == 1);
    auto far = base;
    far.footprints.front().pads.front().position_um.x = 3e6;
    rejects([&] { airwire_density(far); });
    put("input.kicad_pcb", board());
    put("4.stackup", approved(4).stackup);
    CHECK(layer_stack_command({"input.kicad_pcb", "--copper-layers", "4", "4.stackup"}) == four);
    rejects([] { layer_stack_command({}); });
    rejects([] { layer_stack_command({"input.kicad_pcb", "--try-layers", "4x", "4.stackup"}); });
    rejects([] { layer_stack_command({"input.kicad_pcb", "--try-layers", "4,", "4.stackup"}); });
    rejects([] { layer_stack_command({"input.kicad_pcb", "--copper-layers", "5", "4.stackup"}); });
    rejects([] { advise_layer_stack("input.kicad_pcb", {}); });
    auto rejected = advise_layer_stack("input.kicad_pcb", {approved(3), approved(4)}, {{}, "controlled"});
    CHECK(!rejected.selected && rejected.trials.size() == 2 && !rejected.trials[1].reason.empty());
    auto missing = advise_layer_stack("input.kicad_pcb", {approved(4)}, {}, {2, 1, "unavailable-kicad-cli"});
    CHECK(!missing.selected && missing.trials[0].opens == -1 && missing.trials[0].routed == 1);
    put("input.kicad_pcb", four);
    put("input.kicad_dru", "(version 1)\n(rule \"In1.Cu\" (constraint clearance (min 0.2mm)))");
    auto lost = advise_layer_stack("input.kicad_pcb", {approved(2)});
    CHECK(!lost.selected && lost.trials.front().reason.find("removed layer") != std::string::npos);
}

void live_tests() {
    auto routed = board(2, R"((segment (start 4 15) (end 26 15) (width 0.3) (layer "F.Cu") (net "A")))");
    for (int n : {4, 6, 4, 2}) {
        routed = translated(routed, n);
        put("edited.kicad_pcb", routed);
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
    const std::string file = "sweep.kicad_pcb";
    const std::string project = R"({"board":{"design_settings":{"rules":{"min_track_width":0.25}}}})";
    put("sweep.kicad_pro", project);
    put("sweep.kicad_dru", "(version 1)\n");
    auto stacks = std::vector{approved(2), approved(4), approved(6)};
    stacks[1].additional_rules = R"((rule "extra" (constraint clearance (min 0.2mm))))";
    put(file, board());
    CHECK(layer_stack_command({file, "--try-layers", "4", "4.stackup"}).starts_with("first_passing_trial"));
    auto simple = advise_layer_stack(file, stacks);
    CHECK(simple.selected == 0 && simple.trials.size() == 1 && simple.trials[0].routed == 1);
    CHECK(read_kicad_pcb(simple.routed_bytes).segments.front().width_um >= 250);
    put(file, board(6));
    auto dense = advise_layer_stack(file, stacks);
    CHECK(dense.density.crossings == 3 && dense.selected && dense.trials[*dense.selected].routed == 3);
    for (bool blocked : {false, true}) {
        const std::string layers = blocked ? R"("*.Cu")" : R"("F.Cu" "B.Cu")";
        const auto text = board(4, "(zone (net \"\") (layers " + layers + R"() (hatch edge 0.5)
(connect_pads (clearance 0.25)) (min_thickness 0.25)
(keepout (tracks not_allowed) (vias not_allowed) (pads allowed) (copperpour not_allowed) (footprints allowed))
(polygon (pts (xy 14 0) (xy 16 0) (xy 16 30) (xy 14 30)))) )");
        put(file, text);
        auto one = advise_layer_stack(file, stacks, {}, {5, 1});
        auto four = advise_layer_stack(file, stacks, {}, {5, 4});
        CHECK(one.verdict == four.verdict && one.selected == four.selected &&
              one.routed_bytes == four.routed_bytes);
        CHECK(one.input_sha256 == input_sha256(text) && input_sha256(read_file(file)) == one.input_sha256);
        CHECK(read_file("sweep.kicad_pro") == project && read_file("sweep.kicad_dru") == "(version 1)\n");
        CHECK(one.selected && !one.routed_bytes.empty() && one.trials.front().opens > 0);
        const auto &best = one.trials.at(*one.selected);
        CHECK(best.new_drc_errors == 0 && best.kicad_version == "10.0.9");
        if (blocked) {
            CHECK(one.verdict == "best_partial_trial" && one.trials.size() == 3 && best.opens > 0);
        } else {
            CHECK(one.verdict == "first_passing_trial" && one.trials.size() == 2 && best.copper_layers == 4);
            CHECK(best.routed == 2 && best.opens == 0 && best.cost == 400);
        }
    }
}
} // namespace

int main(int argc, char **argv) {
    Folder folder;
    try {
        edit_tests();
        if (argc > 1 && std::string(argv[1]) == "--live") live_tests();
        std::cout << checks << " checks passed\n";
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
