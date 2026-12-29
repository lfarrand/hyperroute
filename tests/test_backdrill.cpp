// SPDX-License-Identifier: AGPL-3.0-or-later
#include "kr/backdrill.hpp"
#include "kr/kicad_pcb.hpp"

#include <algorithm>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

using namespace kr;
namespace {
const BackdrillProcess process{150, 200, 20, 20, 50};

KiCadPcb fixture() {
    return read_kicad_pcb_file(KR_SOURCE_DIR "/tests/fixtures/backdrill.kicad_pcb");
}

std::string change(std::string text, const std::string& from, const std::string& to) {
    const auto at = text.find(from);
    REQUIRE(at != std::string::npos);
    text.replace(at, from.size(), to);
    return text;
}

void fill(KiCadPcb& pcb, const std::string& net, double x) {
    auto& z = pcb.zones.front();
    z.net_name = net;
    auto& f = z.filled_polygons.front();
    f.net_name = net;
    f.pts_um = {{x, 4000}, {6000, 4000}, {6000, 6000}, {x, 6000}};
}

void refused(const KiCadPcb& pcb, const BackdrillProcess& limits) {
    REQUIRE_THROWS_WITH(plan_backdrills(pcb, limits), Catch::Matchers::ContainsSubstring("backdrill.must_not_cut_risk"));
}
}  // namespace

TEST_CASE("Remove only unused inner rings on through vias and plated pins", "[item609][nfp]") {
    const auto pcb = fixture();
    const auto output = suppress_unused_pads(pcb);
    REQUIRE(output != pcb.raw_text);
    const auto after = read_kicad_pcb(output);
    REQUIRE(after.vias.size() == 4);
    for (const auto& via : after.vias) {
        CHECK(via.remove_unused_layers);
        CHECK(via.keep_end_layers);
        CHECK(via.span_layers.size() == 6);
    }
    const auto pins = after.root.items.at(after.footprints.at(0).top_level_index).find_all("pad");
    REQUIRE(pins.size() == 2);
    for (const auto* pin : pins) {
        REQUIRE(pin->find("remove_unused_layers"));
        CHECK(pin->find("remove_unused_layers")->atom_at(1) == "yes");
        REQUIRE(pin->find("keep_end_layers"));
        CHECK(pin->find("keep_end_layers")->atom_at(1) == "yes");
        const auto* zones = pin->find("zone_layer_connections");
        REQUIRE(zones);
        CHECK(zones->atom_at(1) == "In3.Cu");
    }
    CHECK(suppress_unused_pads(after) == output);
    CHECK(plan_backdrills(after, process).schedule == plan_backdrills(pcb, process).schedule);
    CHECK(suppress_unused_pads(pcb, {{"In2.Cu"}, {}}) == pcb.raw_text);
    CHECK_THROWS(suppress_unused_pads(pcb, {{"In44.Cu"}, {}}));
    CHECK_THROWS(suppress_unused_pads(pcb, {{}, {"missing"}}));
    // The top pair uses a track on L2. The bottom pair uses an arc on L5.
    const auto track = read_kicad_pcb(suppress_unused_pads(pcb, {{"In1.Cu"}, {}}));
    CHECK(track.vias[0].remove_unused_layers);
    CHECK_FALSE(track.vias[2].remove_unused_layers);
    const auto arc = read_kicad_pcb(suppress_unused_pads(pcb, {{"In4.Cu"}, {}}));
    CHECK_FALSE(arc.vias[0].remove_unused_layers);
    CHECK(arc.vias[2].remove_unused_layers);
}

TEST_CASE("Keep test points mechanical pins and specified anchors", "[item609][nfp]") {
    auto text = change(fixture().raw_text, "(via (at 5 5)", "(via (uuid \"retain\") (at 5 5)");
    text = change(text, "(drill 0.5)", "(drill 0.5) (property pad_prop_mechanical)");
    const auto output = suppress_unused_pads(read_kicad_pcb(text), {{}, {"retain"}});
    const auto after = read_kicad_pcb(output);
    CHECK_FALSE(after.vias.at(0).remove_unused_layers);
    CHECK(after.vias.at(1).remove_unused_layers);
    CHECK(output.find("(remove_unused_layers no)") != std::string::npos);
    const auto tp = read_kicad_pcb(change(text, "\"J1\"", "\"TP1\""));
    const auto test = suppress_unused_pads(tp);
    CHECK(test.find("zone_layer_connections \"In3.Cu\"") == std::string::npos);
}

TEST_CASE("Group equal tools separately by face and bound the residual stub", "[item609][backdrill]") {
    auto pcb = fixture();
    const auto plan = plan_backdrills(pcb, process);
    REQUIRE(plan.groups.size() == 2);
    CHECK(plan.groups[0].face == "bottom");
    CHECK(plan.groups[1].face == "top");
    for (const auto& g : plan.groups) {
        CHECK(g.diameter_nm == 500000);
        REQUIRE(g.hits.size() == 2);
        CHECK(g.hits[0].contact_um == Catch::Approx(890));
        CHECK(g.min_um == 810);
        CHECK(g.max_um == 859);
        CHECK(g.depth_um == 834);
        CHECK(g.hits[0].x_nm == 5000000);
        CHECK(g.hits[1].x_nm == 10000000);
    }
    CHECK(plan.schedule.find("In1.Cu,890.000000,810,859,834,126.000000") != std::string::npos);
    CHECK(plan.schedule.find("In4.Cu,890.000000,810,859,834,126.000000") != std::string::npos);
    std::reverse(pcb.vias.begin(), pcb.vias.end());
    const auto reordered = plan_backdrills(pcb, process);
    CHECK(reordered.files == plan.files);
    CHECK(reordered.schedule == plan.schedule);
    CHECK(plan_backdrills(pcb, {890, 200, 20, 20, 50}).groups.empty());
}

TEST_CASE("A connected L4 plane changes the stop layer and splits depth groups", "[item609][backdrill]") {
    auto pcb = fixture();
    fill(pcb, "A", 4000);
    const auto plan = plan_backdrills(pcb, process);
    REQUIRE(plan.groups.size() == 3);
    const auto& g = plan.groups.front();
    REQUIRE(g.hits.size() == 1);
    CHECK(g.face == "bottom");
    CHECK(g.hits[0].contact_layer == "In3.Cu");
    CHECK(g.hits[0].contact_um == Catch::Approx(450));
    CHECK(g.min_um == 370);
    CHECK(g.max_um == 419);
    const auto overlap = plan_backdrills(pcb, {600, 200, 20, 20, 50});
    REQUIRE(overlap.groups.size() == 2);
    CHECK(overlap.groups[0].hits.size() == 1);
    // Two different contacts with a shared safe range.
    pcb.stackup.dielectrics[1].thickness_um = 20;
    pcb.stackup.dielectrics[2].thickness_um = 20;
    const auto shared = plan_backdrills(pcb, {220, 200, 20, 20, 50});
    REQUIRE(shared.groups.size() == 2);
    CHECK(shared.groups[0].min_um == 380);
    CHECK(shared.groups[0].max_um == 419);
    CHECK(shared.groups[0].hits.size() == 2);
}

TEST_CASE("Reject missing stack data and empty or unsafe process windows", "[item609][backdrill]") {
    auto pcb = fixture();
    refused(pcb, {150, 200, 20, 45, 50});
    refused(pcb, {150, 200, 20, 20, 100});
    refused(pcb, {150, 40, 20, 20, 50});
    refused(pcb, {150, 200, -1, 20, 50});
    refused(pcb, {150, 200, 20, -1, 50});
    refused(pcb, {150, 200, 20, 20, -1});
    auto just = plan_backdrills(pcb, {101, 200, 20, 20, 50});
    REQUIRE(just.groups.size() == 2);
    CHECK(just.groups[0].min_um == just.groups[0].max_um);
    pcb.stackup.dielectrics[0].thickness_um.reset();
    refused(pcb, process);
    pcb = fixture();
    pcb.segments.clear();
    refused(pcb, process);
}

TEST_CASE("Both cuts stop short of the same odd thickness inner foil", "[item609][backdrill]") {
    auto pcb = fixture();
    pcb.segments.erase(pcb.segments.begin());  // Only the inner track remains on A.
    pcb.stackup.copper_layers[1].thickness_um = 20.001;
    const auto plan = plan_backdrills(pcb, process);
    REQUIRE(plan.groups.size() == 3);
    const auto& bottom = plan.groups[0];
    const auto& top = plan.groups[1];
    CHECK(bottom.face == "bottom");
    CHECK(top.face == "top");
    REQUIRE(bottom.hits.size() == 2);
    REQUIRE(top.hits.size() == 2);
    CHECK(bottom.hits[0].x_nm == top.hits[0].x_nm);
    CHECK(bottom.hits[0].y_nm == top.hits[0].y_nm);
    CHECK(bottom.min_um == 811);
    CHECK(bottom.max_um == 859);
    CHECK(top.min_um == 151);
    CHECK(top.max_um == 199);
    CHECK_NOTHROW(verify_backdrills(plan, plan.files));
}

TEST_CASE("The swept drill must clear plane antipads and tracks on the cut side", "[item609][backdrill]") {
    auto pcb = fixture();
    fill(pcb, "GND", 5360);
    const BackdrillProcess wider{150, 400, 20, 20, 50};
    CHECK_NOTHROW(plan_backdrills(pcb, process));
    CHECK_NOTHROW(plan_backdrills(pcb, {150, 400, 0, 20, 50}));
    refused(pcb, wider);
    pcb = fixture();
    auto trace = pcb.segments.front();
    trace.net_name = "GND";
    trace.layer = "In2.Cu";
    trace.start_um.y = trace.end_um.y = 5460;
    pcb.segments.push_back(trace);
    refused(pcb, wider);
    pcb.segments.back().layer = "In1.Cu";
    CHECK_NOTHROW(plan_backdrills(pcb, wider));
    pcb.zones[0].filled_polygons.clear();
    refused(pcb, process);
}

TEST_CASE("Verify every returned hit with its face depth and tool", "[item609][backdrill]") {
    auto plan = plan_backdrills(fixture(), process);
    REQUIRE(plan.files.size() == 2);
    CHECK_NOTHROW(verify_backdrills(plan, plan.files));
    auto files = plan.files;
    std::swap(files.begin()->second, files.rbegin()->second);
    CHECK_THROWS(verify_backdrills(plan, files));
    files.erase(files.begin());
    CHECK_THROWS(verify_backdrills(plan, files));
    auto fault = [&](const std::string& old, const std::string& replacement) {
        auto bad = plan.files;
        auto& file = bad.begin()->second;
        file = change(file, old, replacement);
        CHECK_THROWS(verify_backdrills(plan, bad));
    };
    fault("FACE=bottom", "FACE=top");
    fault("POINT_DEPTH_UM=834", "POINT_DEPTH_UM=860");
    fault("T01C0.500000", "T01C0.510000");
    fault("X5.000000Y-5.000000\n", "");
    fault("X10.000000", "X5.000000");
    fault("X10.000000", "X10.000001");
    fault("M30", "M30\nX1Y2");
    fault("M30\n", "");
    fault("G90", "G91");
    fault("T01\nX", "T02\nX");
    files = plan.files;
    auto& file = files.begin()->second;
    file = change(file, "X5.000000Y-5.000000\nX10.000000Y-5.000000",
                        "X10.000000Y-5.000000\nX5.000000Y-5.000000");
    CHECK_NOTHROW(verify_backdrills(plan, files));
    plan.groups.front().hits.front().max_um = 833;
    CHECK_THROWS(verify_backdrills(plan, files));
}
