// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/electrical_drc_pack.hpp"
#include "kr/input_sha256.hpp"
#include "kr/ip_export_redactor.hpp"
#include "kr/ipc4761_dfsc_altfit.hpp"

#include <catch2/catch_test_macros.hpp>
#include <bit>
#include <cstdint>
#include <limits>

namespace {

using namespace kr;
using namespace kr::dfsc;

TEST_CASE("IPC protection, mask overlap and paste follow all seven types") {
    constexpr auto yes = ViaFeature::Yes;
    std::array<ViaProtection, 7> features{};
    features[0].tent_front = yes;
    features[1].tent_front = features[1].cover_front = yes;
    features[2].plug_back = yes;
    features[3].plug_back = features[3].cover_back = yes;
    features[4].filled = yes;
    features[5].filled = features[5].cover_front = yes;
    features[6].filled = features[6].capped = yes;
    const ViaLimits limits{10, 5, 8};
    for (size_t i = 0; i < features.size(); ++i) {
        CAPTURE(i);
        ViaSite v{"V", Protection(i), features[i], 10, 5, -8, false, false};
        auto pass = [&] { return assess_via(v, limits).status == AssessmentStatus::Pass; };
        CHECK(pass());
        v.mask_overlap_um = 9;
        CHECK(pass() == (i == 2 || i == 4 || i == 6));
        v.mask_overlap_um = 10;
        v.surface_deviation_um = -9;
        CHECK(pass() == (i < 2));
        v.surface_deviation_um = 0;
        v.paste_over_hole = true;
        CHECK_FALSE(pass());
        v.in_pad = true;
        CHECK(pass() == (i == 6));
        v.in_pad = v.paste_over_hole = false;
        v.pad_encroachment_um = 6;
        CHECK_FALSE(pass());
        v.pad_encroachment_um = 0;
        v.resolved = features[(i + 1) % features.size()];
        CHECK_FALSE(pass());
    }
}

TEST_CASE("Each DFSC row has seven independent floors and a pinned source") {
    std::set<std::pair<int, char>> rows;
    for (auto p : profiles()) {
        CHECK(rows.emplace(p.ipc_class, p.level).second);
        CHECK(assess_dimensions(p, "land", p.minimum).status == AssessmentStatus::Pass);
        CHECK(assess_dimensions(p, "land", {}).reasons.size() == 7);
        auto changed = p;
        ++changed.revision;
        CHECK_THROWS(assess_dimensions(changed, "land", p.minimum));
        changed = p;
        changed.provenance.clear();
        CHECK_THROWS(assess_dimensions(changed, "land", p.minimum));
        --p.minimum.ring;
        CHECK_THROWS(assess_dimensions(p, "land", p.minimum));
    }
    for (int i : {1, 2, 3})
        for (char c : {'A', 'B', 'C'}) CHECK(rows.contains({i, c}));
}

TEST_CASE("Negative plane webs and insertion limits use finished geometry") {
    const std::vector<PlaneVoid> voids{{"L2", "A", Shape::circle({}, 50)},
                                       {"L2", "B", Shape::rect(70, -10, 110, 10)},
                                       {"L3", "C", Shape::circle({60, 0}, 8)}};
    const auto webs = slivers(voids, 21);
    REQUIRE(webs.size() == 1);
    CHECK(webs.front().web_um == 20);
    CHECK(slivers(voids, 20).empty());
    CHECK_THROWS(slivers(voids, -1));
    Insertion lead{1600, 100, 1800, 600, 800};
    const InsertionLimits limits{100, 500, 0.6, 0.8};
    CHECK(assess_insertion("J", lead, limits).status == AssessmentStatus::Pass);
    lead.lead_um--;
    CHECK(assess_insertion("J", lead, limits).reasons.front() == "insufficient insertion");
    lead.lead_um = 2201;
    lead.diameter_um = 650;
    CHECK(assess_insertion("J", lead, limits).reasons.size() == 2);
    lead.lead_um = 2200;
    lead.diameter_um = 400;
    CHECK(assess_insertion("J", lead, limits).reasons.front() == "lead to hole ratio");
}

TEST_CASE("Each approved terminal is judged at tolerance extremes, no assumed dimensions") {
    const Lands lands{1000, 1800, 4000, Bore{600, 1600, 100, {100, 500, 0.6, 0.9}}};
    Alternate good{"ok", Range{400, 500}, Range{3950, 4050}, Range{1800, 2200}, Range{400, 500}};
    Alternate bad{"bad", Range{500, 900}, Range{4000, 5300}, Range{1700, 2300}, Range{400, 600}};
    const Alternate absent{"missing", {}, {}, {}, {}};
    auto unknown = good;
    unknown.pin_diameter.reset();
    auto reversed = good;
    reversed.length = Range{900, 700};
    const auto& p = profiles()[0];
    const auto all = assess_alternates(p, lands, {absent, bad, good, unknown, reversed});
    REQUIRE(all.size() == 5);
    CHECK(all[0].status == AssessmentStatus::Unassessed);
    CHECK(all[1].status == AssessmentStatus::Fail);
    CHECK(all[1].reasons.size() == 4);
    CHECK(all[2].status == AssessmentStatus::Pass);
    CHECK(all[3].status == AssessmentStatus::Unassessed);
    CHECK(all[4].status == AssessmentStatus::Unassessed);
    good.span = Range{3900, 4050};
    CHECK(assess_alternates(p, lands, {good})[0].status == AssessmentStatus::Fail);
    const Lands smd{1000, 1800, 4000, {}};
    unknown.span = Range{4600, 4800};
    unknown.length = Range{500, 700};
    const auto surface = assess_alternates(p, smd, {unknown, bad});
    CHECK(surface[0].status == AssessmentStatus::Pass);
    CHECK(surface[1].reasons.size() == 3);
}

namespace e = kr::edrc;

e::BoardView example() {
    e::BoardView b;
    const auto body = Shape::rect(0, 0, 100, 100);
    const auto slot = Shape::rect(45, -100, 55, 200);
    b.ics = {{"U1", "L2", body}, {"U2", "L3", body}};
    b.splits = {{"L2", slot}};
    b.vias = {{"V1", "GND", "PWR", {10, 10}}, {"V2", "GND", "GND", {}},
              {"V3", "GND", "PWR", {}, false}};
    b.capacitors = {{"C1", "GND", "VCC", {10, 10}}, {"C2", "PWR", "GND", {2011, 10}}};
    b.nets = {{"DQ", {}, 10001, 100, 600}, {"D2", {}, 10000, 100, 600},
              {"D3", {}, 11000, 100, 600, true}, {"D4", {}, 11000, 100, 600, false, true}};
    b.clocks = {{"clk", "F.Cu", body, 1001, true}, {"osc", "B.Cu", body, 0, false},
                {"int", "L2", body, 2000, false}};
    // 7494.81 um limit. Only the wraparound gap is too wide.
    b.edges = {{15000, 1000, 4, {{"v1", {10, 0}, 7100}, {"v0", {}, 100}}}};
    b.paths = {{"J1.1", "D1", e::Device::Esd, {{0, 0}, {1600, 0}, {10, 10}}, body, {slot}},
               {"J1.2", "FL1", e::Device::Filter, {{0, 0}, {3000, 0}}, body, {}},
               {"J1.3", "L1", e::Device::CommonModeChoke, {{0, 0}, {3001, 0}}, body, {}}};
    b.scene.stackup = {{"F.Cu", {0, 35}}, {"L2", {135, 170}}, {"core", {35, 135}}};
    b.scene.solids = {{"A", "F.Cu", e::Material::Copper, body}, {"B", "L2", e::Material::Plane, slot},
                      {"C", "core", e::Material::Dielectric, body}};
    return b;
}

e::Deck scoped() {
    e::Deck d;
    d.areas["RF"] = {{0, 0}, {50, 0}, {50, 10}, {5, 10}, {5, 50}, {0, 50}};
    d.scopes["split"] = {"RF"};
    d.scopes["flight"] = {"RF"};
    d.scopes["stitch"] = {"RF", true};
    d.custom["clearance"] = {e::Material::Copper, e::Material::Plane, 101, "F.Cu", "L2"};
    d.waivers.insert({"split", "U1", "L2", "reviewed \"slot\""});
    return d;
}

TEST_CASE("All six electrical rules include boundary checks and cyclic perimeter gaps") {
    auto b = example();
    auto hits = e::audit(b, {}, 1);
    CHECK(hits == e::audit(b, {}, 4));
    std::map<std::string, int> counts;
    for (const auto& h : hits) {
        ++counts[h.rule];
        if (h.rule == "pitch") CHECK(h.measured == 8000);
    }
    CHECK(counts == std::map<std::string, int>{{"split", 1}, {"stitch", 1}, {"flight", 1},
                                               {"clock", 2}, {"pitch", 1}, {"protection", 3}});
    b.splits.clear();
    b.capacitors[1].position.x = 2010;
    b.nets[0].length_um = 10000;
    b.clocks[0].unshielded_um = 1000;
    b.clocks[1].adjacent_ground_guard = true;
    b.edges[0].length_um = 14000;
    b.paths = {b.paths[1]};
    CHECK(e::audit(b, {}, 4).empty());
    b.edges[0].ground.clear();
    b.capacitors.clear();
    CHECK(e::audit(b, {}).size() == 2);
    b.edges[0].effective_er = 0;
    CHECK_THROWS(e::audit(b, {}, 4));
}

TEST_CASE("Scoped, waived and custom 3D checks preserve their output across workers") {
    auto b = example();
    auto d = scoped();
    auto hits = e::audit(b, d, 1);
    REQUIRE(hits.size() == 9);
    const auto parallel = e::audit(b, d, 4);
    REQUIRE(hits == parallel);
    for (size_t i = 0; i < hits.size(); ++i) {
        CHECK(std::bit_cast<std::uint64_t>(hits[i].measured) == std::bit_cast<std::uint64_t>(parallel[i].measured));
        CHECK(std::bit_cast<std::uint64_t>(hits[i].limit) == std::bit_cast<std::uint64_t>(parallel[i].limit));
    }
    CHECK(hits.front().rule == "clearance");
    CHECK(hits.front().measured == 100);
    CHECK(hits.back().rule == "split");
    CHECK(hits.back().waived);
    d.custom.at("clearance").minimum_um = 100;
    b.nets.front().origin = {20, 20};  // In the notch.
    b.vias.front().position = {20, 20};
    b.capacitors.clear();
    CHECK(e::audit(b, d).size() == 8);
    d.custom["core"] = {e::Material::Plane, e::Material::Dielectric, 1, {}, {}};
    CHECK(e::audit(b, d, 4).size() == 9);
    d.custom["core"].first_layer = "absent";
    CHECK_THROWS(e::audit(b, d, 4));
    CHECK_THROWS(e::audit(b, {}, 0));
}

TEST_CASE("Solid pairs are unique and nonfinite geometry cannot pass silently") {
    auto b = example();
    e::Deck d;
    d.custom["gap"] = {e::Material::Copper, e::Material::Copper, 101, {}, {}};
    b.scene.solids[1].material = e::Material::Copper;
    auto hits = e::audit(b, d, 4);
    CHECK(std::count_if(hits.begin(), hits.end(), [](const auto& h) { return h.rule == "gap"; }) == 1);
    b.scene.solids[0].footprint = Shape::circle({}, std::numeric_limits<double>::quiet_NaN());
    CHECK_THROWS(e::audit(b, d));
    b = example();
    b.vias[0].from_net = b.vias[0].to_net = "";
    CHECK_THROWS(e::audit(b, d, 4));
}

TEST_CASE("Canonical ShareLists bind scopes, waivers, limits and custom queries") {
    auto d = scoped();
    auto list = e::export_sharelist(d);
    auto restored = e::import_sharelist(list);
    CHECK(e::export_sharelist(restored).json == list.json);
    CHECK(e::audit(example(), d) == e::audit(example(), restored, 4));
    list.json += " ";
    CHECK_THROWS(e::import_sharelist(list));
    list.sha256 = input_sha256(list.json);
    CHECK_THROWS(e::import_sharelist(list));
    CHECK_THROWS(e::import_sharelist({"[", input_sha256("[")}));
    d.areas.at("RF") = {{0, 0}, {50, 50}, {0, 50}, {50, 0}};
    CHECK_THROWS(e::export_sharelist(d));
    d = scoped();
    d.scopes.at("flight").area = "unknown";
    CHECK_THROWS(e::export_sharelist(d));
    d = scoped();
    d.custom["split"] = d.custom.at("clearance");
    CHECK_THROWS(e::export_sharelist(d));
}

namespace ip = kr::disclosure;

ip::Design design() {
    return {{{"Edge.Cuts", "", "", false, {{0, 0}, {1000, 0}, {1000, 800}, {0, 800}}},
             {"F.Cu", "SECRET_BUS", "", true, {{0, 1}, {99, 10}, {82, 11}}},
             {"B.Cu", "CLOCK_LINE", "", true, {{0, 1}, {88, 11}, {82, 11}}},
             {"B.Cu", "SECRET_BUS", "", true, {{10, 1}, {77, 11}, {81, 11}}},
             {"F.Cu", "BURIED_NET", "sensitive", true, {{40, 17}, {63, 58}, {42, 13}}},
             {"Internal.Private", "", "sensitive", true, {{21, 34}, {54, 89}, {23, 51}}}},
            {{"U1", "sensitive", "MASKED_PART", "8.28", "VendorOne", "hidden memo"},
             {"R1", "", "PUBLIC_PART", "8.29", "VendorTwo", "supplier memo"},
             {"D1", "", "PRIVATE_PART", "8.30", "VendorThree", "internal memo", true}}};
}

ip::Profile custom() {
    auto p = ip::profile(ip::Recipient::Custom);
    p.mechanical = {"Edge.Cuts"};
    p.copper = {"F.Cu", "B.Cu", "Internal.Private"};
    p.black_box_groups = {"sensitive"};
    p.allow_public_mpn = true;
    using F = ip::Format;
    p.formats = {F::Step, F::Idx, F::Ecxml, F::Ipc2581, F::Bom, F::Json};
    return p;
}

TEST_CASE("Only explicitly allowed layers and details reach recipient packages") {
    auto board = design();
    ip::Manifest manifest{{"Confidential"}, {"SECRET_BUS"}, {"Internal.Private"}, {"PRIVATE_PART"}, {}};
    const auto p = custom();
    ip::PrivateLedger local;
    auto files = ip::release(board, p, manifest, &local);
    REQUIRE(files.size() == 6);
    CHECK(local.aliases == std::map<std::string, std::string>{{"CLOCK_LINE", "NET_0001"},
                                                             {"SECRET_BUS", "NET_0002"}});
    CHECK(files.at("bom.csv") == "reference,mpn\nD1,\nR1,PUBLIC_PART\n");
    CHECK(files.at("board.xml").find("NET_0002") != std::string::npos);
    CHECK(files.at("board.xml").find("Keepout") != std::string::npos);
    CHECK(files.at("outline.idx").find("x=\"20\" y=\"12\"") != std::string::npos);
    CHECK(files.at("outline.idx").find("NET_") == std::string::npos);
    CHECK(files.at("outline.step").find("63.,58.") == std::string::npos);
    CHECK(ip::verify(files, board, p, manifest));
    std::reverse(board.features.begin(), board.features.end());
    std::reverse(board.parts.begin(), board.parts.end());
    CHECK(ip::release(board, p, manifest) == files);
    for (auto recipient : {ip::Recipient::FabHouse, ip::Recipient::EnclosureMCAD,
                           ip::Recipient::ThermalCFD, ip::Recipient::ExternalPartner}) {
        auto policy = ip::profile(recipient);
        policy.black_box_groups.insert("sensitive");
        auto package = ip::release(board, policy, manifest);
        CHECK(ip::verify(package, board, policy, manifest));
        CHECK_FALSE(ip::verify(files, board, policy, manifest));
    }
}

TEST_CASE("Every artifact, metadata field, added file and polygon is fail closed") {
    auto board = design();
    auto p = custom();
    ip::Manifest m{{"Confidential"}, {"SECRET_BUS"}, {"Internal.Private"}, {"PRIVATE_PART"}, {}};
    auto files = ip::release(board, p, m);
    for (const auto& [name, bytes] : files) {
        CAPTURE(name);
        for (const auto* leak : {"<!--SECRET_BUS-->", "Internal.Private", "PRIVATE_PART", "internal memo",
                                 "CONFIDENTIAL", "8.28", "VendorTwo", "&#83;ECRET_BUS", "63.,58."}) {
            auto corrupt = files;
            corrupt.at(name) = bytes + leak;
            CHECK_FALSE(ip::verify(corrupt, board, p, m));
        }
    }
    files["ledger.json"] = "{}";
    CHECK_FALSE(ip::verify(files, board, p, m));
    files.erase("ledger.json");
    files.erase("bom.csv");
    CHECK_FALSE(ip::verify(files, board, p, m));
    m.secret_polygons.push_back({{82, 11}, {99, 10}, {0, 1}});
    CHECK_THROWS(ip::release(board, p, m));
    CHECK_FALSE(ip::verify(files, board, p, m));
    m.secret_polygons = {{{1000, 800}, {1000, 0}, {500, 0}, {0, 0}, {0, 800}, {1000, 800}}};
    CHECK_THROWS(ip::release(board, p, m));
    m.secret_polygons.clear();
    board.features[1].outline = board.features[4].outline;
    CHECK_THROWS(ip::release(board, p, m));
    board = design();
    p.anonymize = false;
    auto clear = ip::release(board, p, m);
    CHECK(clear.at("board.xml").find("CLOCK_LINE") != std::string::npos);
    CHECK(clear.at("board.xml").find("SECRET_BUS") == std::string::npos);
    board.parts[1].mpn = "Confidential";
    ip::PrivateLedger local;
    CHECK_THROWS(ip::release(board, p, m, &local));
    CHECK(local.aliases.empty());
    board.parts[1].mpn = board.parts[0].unit_cost;
    CHECK_THROWS(ip::release(board, p, m));
    board.parts[1].mpn = "=formula";
    CHECK_THROWS(ip::release(board, p, m));
    CHECK_THROWS(ip::release(board, {}, {}));
    CHECK_THROWS(ip::profile(ip::Recipient(-1)));
    p.formats.insert(ip::Format(-1));
    CHECK_THROWS(ip::release(design(), p, m));
}

}  // namespace
