// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/ipc4761_dfsc_audit.hpp"
#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>
#include <future>
#include <limits>

namespace {
using namespace kr;
using namespace kr::dfsc;
using Status = AssessmentStatus;

AuditJob base() {
    AuditJob job{};
    job.profile = profiles().front();
    job.process_revision = "line 2, rev 3";
    return job;
}

AuditJob board() {
    auto job = base();
    job.wave = Wave{1600, {1750, 1950}, {100, 400, 0.6, 0.8}};
    job.min_foot_width_um = 400;
    auto& part = job.assemblies.emplace_back();
    part.footprint = read_kicad_pcb(R"((kicad_pcb (version 20240108) (generator pcbnew)
      (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
      (footprint "hybrid" (layer "F.Cu") (at 10 5)
        (property "Reference" "J1") (property "MPN" "A")
        (pad "1" smd rect (at 1 0 90) (size 0.8 1.6) (layers "F.Cu"))
        (pad "2" thru_hole circle (at 0 0) (size 1.2 1.2) (drill 0.8) (layers "*.Cu")))))").footprints.at(0);
    auto& drawing = part.drawings["A"];
    drawing.source_revision = "A/1";
    drawing.terminals["1"] = Foot{Centre{{10950, 11050}, {4975, 5025}}, Range{400, 600},
                                  Range{700, 800}, Toe::Right};
    drawing.terminals["2"] = Pin{Centre{{10000, 10000}, {5000, 5000}}, Range{480, 640},
                                 Range{1900, 2050}, Range{100, 150}};
    return job;
}

bool reason(const AuditReport& r, const std::string& s) {
    for (const auto& w : r.witnesses)
        if (std::find(w.reasons.begin(), w.reasons.end(), s) != w.reasons.end()) return true;
    return false;
}

TEST_CASE("891 each protected via needs the stated process and a safe paste window", "[891]") {
    auto job = base();
    constexpr auto yes = ViaFeature::Yes;
    std::array<ViaProtection, 7> v{};
    v[0].tent_front = yes;
    v[1].tent_back = v[1].cover_back = yes;
    v[2].plug_front = yes;
    v[3].plug_front = v[3].cover_front = yes;
    v[4].filled = yes;
    v[5].filled = v[5].cover_back = yes;
    v[6].filled = v[6].capped = yes;
    for (std::size_t i = 0; i < v.size(); ++i) {
        CAPTURE(i);
        job.vias = {{"F.Cu", {301, 17}, {"V1", static_cast<Protection>(i), v[i], 10, 5, -8, false, false},
                     {10, 5, 8}}};
        auto& via = job.vias.front().via;
        auto pass = [&] { return audit_factory(job).status == Status::Pass; };
        CHECK(pass());
        via.resolved = v[(i + 1) % 7];
        CHECK_FALSE(pass());
        via.resolved = v[i];
        via.pad_encroachment_um = 6;
        CHECK_FALSE(pass());
        via.pad_encroachment_um = 5;
        via.mask_overlap_um = 9;
        CHECK(pass() == (i == 2 || i == 4 || i == 6));
        via.mask_overlap_um = 10;
        via.paste_over_hole = true;
        CHECK_FALSE(pass());
        via.in_pad = true;
        CHECK(pass() == (i == 6));
        via.surface_deviation_um = 9;
        CHECK_FALSE(pass());
        CHECK(reason(audit_factory(job), "planarity") == (i >= 2));
    }
    CHECK(reason(audit_factory(job), "paste over defective cap"));
    job.vias.front().via.resolved.capped = ViaFeature::No;
    job.vias.front().via.surface_deviation_um = 0;
    CHECK(reason(audit_factory(job), "paste over defective cap"));
}

TEST_CASE("891 every profile binds all seven limits and their source", "[891]") {
    auto job = base();
    CHECK(audit_factory(job).status == Status::Unassessed);
    // Pin the revision 1 limits independently of the selected row.
    const Dimensions rev1[] = {
        {150, 200, 200, 250, 350, 250, 75}, {125, 150, 150, 200, 300, 200, 50},
        {100, 100, 100, 150, 250, 150, 25}, {175, 225, 225, 275, 375, 275, 100},
        {150, 175, 175, 225, 325, 225, 75}, {125, 125, 125, 175, 275, 175, 50},
        {200, 250, 250, 300, 400, 300, 125}, {175, 200, 200, 250, 350, 250, 100},
        {150, 150, 150, 200, 300, 200, 75}};
    std::set<std::string> ids;
    for (const auto& p : profiles()) {
        REQUIRE(p.ipc_class >= 1);
        REQUIRE(p.ipc_class <= 3);
        REQUIRE(p.level >= 'A');
        REQUIRE(p.level <= 'C');
        CHECK(p.minimum == rev1[(p.ipc_class - 1) * 3 + (p.level - 'A')]);
        job.profile = p;
        job.dimensions = {{"B.Cu", "track", {-50, 150}, p.minimum}};
        auto report = audit_factory(job);
        CHECK(report.status == Status::Pass);
        const auto id = "DFSC-" + std::to_string(p.ipc_class) + p.level + "-r1";
        CHECK(report.json.find(id) != std::string::npos);
        CHECK(report.json.find(p.provenance) != std::string::npos);
        ids.insert(id);
        for (auto field : {&Dimensions::ring, &Dimensions::trace, &Dimensions::space,
                           &Dimensions::hole_to_copper, &Dimensions::toe, &Dimensions::heel, &Dimensions::side}) {
            auto& value = job.dimensions.front().measured.*field;
            --value;
            report = audit_factory(job);
            CHECK(report.status == Status::Fail);
            CHECK(report.witnesses.at(0).reasons.size() == 1);
            ++value;
        }
    }
    CHECK(ids.size() == 9);
    job.wave = Wave{1600, {1700, 1900}, {100, 200, 0.9, 0.6}};
    CHECK_THROWS_AS(audit_factory(job), std::invalid_argument);
    job.wave.reset();
    job.profile.provenance.clear();
    CHECK_THROWS_AS(audit_factory(job), std::invalid_argument);
}

TEST_CASE("891 only positive same-layer webs below the floor have edge witnesses", "[891]") {
    auto job = base();
    job.negative_plane_voids = {{"L2", "a", Shape::circle({0, 0}, 60)},
                                {"L2", "b", Shape::rect(80, -15, 180, 15)},
                                {"L3", "c", Shape::circle({73, 0}, 1)}};
    job.min_web_um = 20;
    CHECK(audit_factory(job).status == Status::Pass);
    job.min_web_um = 21;
    const auto report = audit_factory(job);
    CHECK(report.status == Status::Fail);
    REQUIRE(report.witnesses.size() == 4);
    const auto& web = report.witnesses.back();
    CHECK(web.id == "a");
    CHECK(web.related == "b");
    CHECK(web.layer == "L2");
    CHECK(web.values.at("web") == 20);
    CHECK(web.at.x == 60);
    CHECK(web.at.y == 0);
    REQUIRE(web.other);
    CHECK(web.other->x == 80);
    CHECK(web.other->y == 0);
    auto& b = job.negative_plane_voids[1];
    b.outline = Shape::capsule({70, 0}, {90, 0}, 10);
    CHECK(audit_factory(job).status == Status::Pass);
    b.id = "a";
    CHECK_THROWS(audit_factory(job));
    b.id = "b";
    b.outline = Shape::polygon({{0, 0}, {1, 1}, {0, 1}, {1, 0}});
    CHECK_THROWS(audit_factory(job));
}

TEST_CASE("891 actual pads constrain each approved order code independently", "[891]") {
    auto job = board();
    auto& a = job.assemblies.front();
    REQUIRE(a.footprint.mpn == "A");
    auto candidate = [&](const std::string& mpn) -> Drawing& {
        a.approved.insert(mpn);
        return a.drawings[mpn] = a.drawings.at("A");
    };
    auto foot = [&](const std::string& mpn) -> Foot& {
        return std::get<Foot>(candidate(mpn).terminals.at("1"));
    };
    foot("B").width_um->min = 399;
    foot("C").width_um->max = 601;
    foot("D").centre->x_um.max++;
    foot("E").centre->x_um.min -= 101;
    foot("F").length_um.reset();
    candidate("G").terminals.erase("2");
    a.approved.insert("H");
    candidate("I").source_revision.clear();
    candidate("J").terminals["3"] = Pin{};
    candidate("K").terminals["1"] = std::get<Pin>(a.drawings.at("A").terminals.at("2"));
    foot("L").width_um = Range{600, 400};
    foot("M").width_um->max = std::numeric_limits<double>::quiet_NaN();
    foot("N").width_um->min = 390;
    std::get<Pin>(a.drawings.at("N").terminals.at("2")).diameter_um.reset();
    const auto report = audit_factory(job);
    REQUIRE(report.alternates.size() == 14);
    CHECK(report.status == Status::Fail);
    for (const auto& fit : report.alternates) {
        CAPTURE(fit.mpn);
        if (fit.mpn == "A") CHECK(fit.status == Status::Pass);
        else if (std::string("BCDEJK").find(fit.mpn) != std::string::npos) CHECK(fit.status == Status::Fail);
        else CHECK(fit.status == Status::Unassessed);
    }
    const auto& pad = report.witnesses.at(0);
    CHECK(pad.at.x == 11000);
    CHECK(pad.at.y == 5000);
    CHECK(pad.values.at("toe") == 350);
    CHECK(pad.values.at("heel") == 350);
    CHECK(pad.values.at("side") == 75);
    for (const auto* s : {"narrow foot", "side", "toe", "heel", "no matching pad", "terminal type mismatch"})
        CHECK(reason(report, s));
}

TEST_CASE("891 wave depth and protrusion have independent limits at both extremes", "[891]") {
    auto job = board();
    auto& part = job.assemblies.front();
    auto& pin = std::get<Pin>(part.drawings.at("A").terminals.at("2"));
    const auto clean = audit_factory(job);
    REQUIRE(clean.status == Status::Pass);
    const auto& values = clean.witnesses.at(1).values;
    CHECK(values.at("min_depth") == 1750);
    CHECK(values.at("max_depth") == 1950);
    CHECK(values.at("min_protrusion") == 150);
    CHECK(values.at("max_protrusion") == 350);
    pin.length_um = Range{1899, 2051};
    auto r = audit_factory(job);
    CHECK(reason(r, "insufficient wave depth"));
    CHECK(reason(r, "excess wave depth"));
    CHECK_FALSE(reason(r, "insufficient insertion"));
    CHECK_FALSE(reason(r, "excess protrusion"));
    pin.length_um = Range{1849, 2101};
    r = audit_factory(job);
    CHECK(reason(r, "insufficient insertion"));
    CHECK(reason(r, "excess protrusion"));
    pin.length_um = Range{1900, 2050};
    part.approved = {"narrow", "wide", "offset"};
    for (const auto& mpn : part.approved) {
        auto& copy = part.drawings[mpn] = part.drawings.at("A");
        auto& lead = std::get<Pin>(copy.terminals.at("2"));
        if (mpn == "narrow") lead.diameter_um->min--;
        if (mpn == "wide") lead.diameter_um->max++;
        if (mpn == "offset") lead.centre->x_um.max += 80;
    }
    r = audit_factory(job);
    REQUIRE(r.alternates.size() == 4);
    for (const auto& fit : r.alternates)
        CHECK(fit.status == (fit.mpn == "A" ? Status::Pass : Status::Fail));
    CHECK(reason(r, "lead to hole ratio"));
    CHECK(reason(r, "pin clearance"));
    auto& pad = part.footprint.pads.at(1);
    pad.size_um = {1099, 1099};
    CHECK(reason(audit_factory(job), "annular ring"));
}

TEST_CASE("891 missing drawings and unsupported lands cannot certify the assembly", "[891]") {
    auto job = board();
    auto& a = job.assemblies.front();
    SECTION("holes and windows") {
        a.footprint.pads[0].pad_shape = "roundrect";
        a.footprint.pads[1].drill_is_oval = true;
    }
    SECTION("mask only or no copper on the solder face") {
        a.footprint.pads[0].copper_layers = {"B.Cu"};
        a.footprint.pads[1].copper_layers = {"F.Cu"};
        const auto report = audit_factory(job);
        CHECK(report.witnesses.at(0).status == Status::Unassessed);
        CHECK(report.witnesses.at(1).status == Status::Unassessed);
    }
    SECTION("ambiguous drill size") { a.footprint.pads[1].drill_size_um.y++; }
    SECTION("absent process") {
        job.min_foot_width_um.reset();
        job.wave.reset();
    }
    SECTION("absent envelope") {
        auto& pins = a.drawings.at("A").terminals;
        std::get<Foot>(pins.at("1")).centre.reset();
        std::get<Pin>(pins.at("2")).standoff_um.reset();
    }
    SECTION("a valid primary does not cover a missing alternate") {
        a.approved.insert("ZZ");
    }
    SECTION("absent coordinate") {
        std::get<Foot>(a.drawings.at("A").terminals.at("1")).centre = Centre{{11000, 11000}};
    }
    SECTION("unknown primary") { a.footprint.mpn.clear(); }
    SECTION("missing pads") { a.footprint.pads.clear(); }
    const auto r = audit_factory(job);
    CHECK(r.status == Status::Unassessed);
    CHECK(r.alternates.back().status == Status::Unassessed);
}

TEST_CASE("891 a missing process limit cannot hide a known defect", "[891]") {
    auto job = board();
    job.wave.reset();
    job.min_foot_width_um.reset();
    auto& pads = job.assemblies.front().footprint.pads;
    pads[0].size_um.x = 400;
    pads[1].size_um.x = 800;
    const auto r = audit_factory(job);
    CHECK(r.status == Status::Fail);
    CHECK(reason(r, "side"));
    CHECK(reason(r, "annular ring"));
    CHECK(reason(r, "missing wave process"));
    CHECK(reason(r, "missing process width limit"));
}

TEST_CASE("891 the toe direction follows the registered drawing", "[891]") {
    auto job = board();
    auto& a = job.assemblies.front();
    auto& foot = std::get<Foot>(a.drawings.at("A").terminals.at("1"));
    foot.centre->x_um.min -= 50;
    CHECK(audit_factory(job).status == Status::Pass);
    foot.toe = Toe::Left;
    CHECK(reason(audit_factory(job), "toe"));
    a.footprint.pads[0].rotation_deg = 0;
    foot.centre = Centre{{10975, 11025}, {4900, 5050}};
    foot.toe = Toe::Down;
    CHECK(audit_factory(job).status == Status::Pass);
    foot.toe = Toe::Up;
    CHECK(reason(audit_factory(job), "toe"));
    a.footprint.pads.push_back(a.footprint.pads.front());
    CHECK_THROWS(audit_factory(job));
}

TEST_CASE("891 offline JSON and SHA-256 repeat with one and four callers", "[891]") {
    auto job = board();
    job.assemblies[0].approved.insert("M\"PN\n");
    job.negative_plane_voids = {{"L2", "a", Shape::circle({}, 10)},
                                {"L2", "b", Shape::circle({25, 0}, 10)}};
    job.min_web_um = 6;
    const auto expected = audit_factory(job);
    REQUIRE(expected.sha256 == input_sha256(expected.json));
    CHECK(expected.sha256.size() == 64);
    detail::JsonValue root;
    std::string error;
    REQUIRE(detail::StrictJsonParser(expected.json).parse(root, error));
    const auto& rows = root.obj_val.at("alternates").arr_val;
    REQUIRE(rows.size() == 2);
    CHECK(rows.at(0).obj_val.at("status").str_val == "pass");
    CHECK(rows.at(1).obj_val.at("mpn").str_val == "M\"PN\n");
    CHECK(rows.at(1).obj_val.at("status").str_val == "unassessed");
    for (int run = 0; run < 3; ++run) {
        CHECK(audit_factory(job).json == expected.json);
        std::vector<std::future<AuditReport>> workers;
        for (int n = 0; n < 4; ++n)
            workers.push_back(std::async(std::launch::async, [&job] { return audit_factory(job); }));
        for (auto& f : workers) {
            const auto r = f.get();
            CHECK(r.json == expected.json);
            CHECK(r.sha256 == expected.sha256);
        }
    }
    job.wave->thickness_um++;
    CHECK(audit_factory(job).sha256 != expected.sha256);
}
}  // namespace
