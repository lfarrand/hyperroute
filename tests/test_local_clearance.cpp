// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/local_clearance.hpp"

#include "kr/gui_document.hpp"
#include "kr/router.hpp"
#include "kr/zone_refill_preview.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <set>
#include <stdexcept>

namespace {
using namespace kr;
using Cause = ClearanceFallback;

const std::string layers = R"((layers (0 "F.Cu" signal) (4 "In1.Cu" signal)
 (6 "In2.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user)))";

std::string board(const std::string& objects, const std::string& stack = layers) {
    return R"((kicad_pcb (version 20260206) (generator "pcbnew") )" + stack + objects + ")";
}

std::string track(const std::string& id, const std::string& net, const std::string& y,
                  const std::string& width = "0.2", const std::string& layer = "F.Cu") {
    return "(segment (start 2 " + y + ") (end 8 " + y + ") (width " + width + ") (layer \"" +
           layer + "\") (net \"" + net + "\") (uuid \"" + id + "\"))";
}

std::string via(const std::string& y, const std::string& end = "B.Cu", const std::string& size = "0.4") {
    return "(via (at 5 " + y + ") (size " + size + ") (drill 0.2) (layers \"F.Cu\" \"" +
           end + "\") (net \"B\") (uuid \"v\"))";
}

GuiSnapshot snapshot(std::uint64_t revision, const std::string& bytes, const std::string& rules = {},
                     const std::string& project = {}) {
    auto design = std::make_shared<GuiDesign>();
    design->board = bytes;
    if (!rules.empty()) design->rules = rules;
    if (!project.empty()) design->project = project;
    const auto index = [&](const KiCadSExpr& node) {
        if (const auto* uuid = node.find("uuid"))
            design->object_keys.emplace(node.byte_start, "uuid:" + uuid->atom_at(1));
    };
    for (const auto& node : parse_kicad_sexpr(bytes).items) {
        index(node);
        for (const auto* pad : node.find_all("pad")) index(*pad);
    }
    return {revision, design};
}

struct Sequence {
    LocalClearance local;
    std::uint64_t revision = 0;

    ClearanceReport step(const std::string& copper, Cause cause, std::size_t count,
                         const std::string& rules = {}, const std::string& project = {}) {
        const auto input = snapshot(++revision, board(copper), rules, project);
        CAPTURE(revision, cause, count);
        const auto actual = local.check(input);
        const auto full = complete_clearance(input);
        REQUIRE(actual.revision == revision);
        REQUIRE(actual.fallback == cause);
        REQUIRE(full.fallback == Cause::requested);
        REQUIRE(actual.problems.empty());
        REQUIRE(actual.agrees_with(full));
        REQUIRE(actual.findings.size() == count);
        REQUIRE(std::ranges::is_sorted(actual.findings));
        return actual;
    }
};

TEST_CASE("A long track move expires old contacts and finds a clean neighbor", "[local-clearance][golden]") {
    Sequence seq;
    const auto obstacles = track("a", "A", "1") + track("z", "A", "301") +
                           track("r", "C", "50") + track("s", "A", "50.3");
    seq.step(obstacles, Cause::first_revision, 1);
    const auto first = seq.step(obstacles + track("m", "B", "1.3"), Cause::none, 2);
    CHECK(first.candidate_pairs == 1);
    CHECK(first.findings[0] == ClearanceFinding{{ClearanceSide{"uuid:a", "A", 2000, 1000},
                                               ClearanceSide{"uuid:m", "B", 2000, 1300}},
                                              "F.Cu", "default", "default_clearance", 100, 200});
    const auto far = seq.step(obstacles + track("m", "B", "301.3"), Cause::none, 2);
    CHECK(far.candidate_pairs == 1);
    CHECK(far.findings[0].sides[1].object == "uuid:z");
    CHECK(far.findings[0].sides[0].y_um == 301300);
    CHECK(far.findings[1] == first.findings[1]);
    seq.step(obstacles + track("m", "B", "301.3", "0.1"), Cause::none, 2);
    seq.step(obstacles + track("m", "A", "301.3"), Cause::none, 1);
    seq.step(obstacles + track("m", "B", "301.4"), Cause::none, 1);
    seq.step(obstacles + track("m", "B", "301.4", "0.4"), Cause::none, 2);
    CHECK(seq.step(obstacles, Cause::none, 1).candidate_pairs == 0);
    const auto reordered = track("m", "B", "1.3") + obstacles;
    CHECK(seq.step(reordered, Cause::none, 2).findings == first.findings);
    CHECK(seq.step(obstacles + track("m", "B", "1.3"), Cause::none, 2).candidate_pairs == 0);
}

TEST_CASE("Via spans and simultaneous edits preserve each common layer exactly once", "[local-clearance]") {
    Sequence seq;
    const auto base = track("a", "A", "5") + track("b", "A", "5", "0.2", "B.Cu") +
                      track("c", "A", "5", "0.2", "In1.Cu");
    seq.step(base, Cause::first_revision, 0);
    seq.step(base + via("5.4"), Cause::none, 3);
    const auto blind = seq.step(base + via("5.4", "In1.Cu"), Cause::none, 2);
    CHECK(blind.findings.back().layer == "In1.Cu");
    seq.step(base + via("5.6"), Cause::none, 0);
    seq.step(base + via("5.6", "B.Cu", "0.8"), Cause::none, 3);
    const auto both = seq.step(track("a", "A", "12") + via("12.25"), Cause::none, 1);
    CHECK(both.candidate_pairs == 1);
    CHECK(both.findings.front().actual_um == 0);
    seq.step(track("a", "A", "12"), Cause::none, 0);
}

TEST_CASE("Editor undo and redo use new revisions and reject obsolete work", "[local-clearance]") {
    namespace fs = std::filesystem;
    const auto path = fs::temp_directory_path() /
        ("kr-clearance-" + std::to_string(std::random_device{}()) + ".kicad_pcb");
    struct Cleanup {
        fs::path file;
        ~Cleanup() { std::error_code ec; fs::remove(file, ec); }
    } cleanup{path};
    std::ofstream(path) << board(track("a", "A", "1"));
    GuiDocument doc;
    doc.open(path);
    LocalClearance local;
    const auto check = [&] {
        const auto input = doc.snapshot();
        auto report = local.check(input, ClearanceMode::compare_with_full);
        REQUIRE(report.agrees_with(complete_clearance(input)));
        REQUIRE(report.revision == doc.revision());
        REQUIRE(report.fallback != Cause::parity_mismatch);
        return report;
    };
    REQUIRE(check().findings.empty());
    GuiCommand add;
    add.base_revision = doc.revision();
    add.edits.append_raw_elements.push_back(track("b", "B", "1.3"));
    doc.stage(add);
    doc.accept();
    const auto saved = doc.snapshot();
    const auto with_fault = check();
    REQUIRE(with_fault.fallback == Cause::none);
    REQUIRE(with_fault.findings.size() == 1);
    doc.undo();
    CHECK(check().findings.empty());
    CHECK_THROWS_AS(local.check(saved), std::invalid_argument);
    doc.redo();
    const auto restored = check();
    CHECK(restored.findings == with_fault.findings);
    CHECK_FALSE(restored.agrees_with(with_fault));
}

TEST_CASE("A circular arc is measured at the bow and after edits", "[local-clearance]") {
    Sequence seq;
    const auto arc = [](std::string id, std::string net, int y, std::string width) {
        return "(arc (start 4 " + std::to_string(y) + ") (mid 5 " + std::to_string(y + 1) +
               ") (end 6 " + std::to_string(y) + ") (width " + width +
               ") (layer \"F.Cu\") (net \"" + net + "\") (uuid \"" + id + "\"))";
    };
    const auto line = track("t", "A", "4.3");
    seq.step(line, Cause::first_revision, 0);
    const auto bow = arc("a", "B", 3, "0.2");
    const auto hit = seq.step(line + bow, Cause::none, 1);
    CHECK(std::abs(hit.findings.front().actual_um - 100) < 1e-6);
    seq.step(line + arc("a", "B", 2, "0.2"), Cause::none, 0);
    seq.step(line + arc("a", "B", 2, "2.2"), Cause::none, 1);
    seq.step(arc("z", "A", 3, "0.1") + bow, Cause::none, 1);
    seq.step(bow, Cause::none, 0);
    seq.step("", Cause::none, 0);
}

TEST_CASE("Pad overrides and zone refills change the search distance and expire old rows", "[local-clearance]") {
    Sequence seq;
    const auto pad = [](std::string y, std::string size) {
        return "(footprint \"Test:Pad\" (layer \"F.Cu\") (at 5 " + y + ") (property \"Reference\" \"R1\")"
               "(pad \"1\" smd rect (at 0 0) (size 1 " + size + ") (layers \"F.Cu\") (net \"A\")"
               "(clearance 1.5) (uuid \"pad\")))";
    };
    const auto trace = track("t", "B", "5");
    seq.step(trace, Cause::first_revision, 0);
    seq.step(pad("8", "1") + trace, Cause::footprint_changed, 0);
    seq.step(pad("7", "1") + trace, Cause::footprint_changed, 1);
    seq.step(pad("7", "0.2") + trace, Cause::footprint_changed, 0);
    const auto close = seq.step(pad("7", "0.2") + track("t", "B", "5.5"), Cause::none, 1);
    CHECK(close.findings.front().limit_um == 1500);
    CHECK(close.findings.front().rule_kind == "pad_override");
    seq.step(trace, Cause::footprint_changed, 0);

    const auto zone = [](std::string y, int copies) {
        std::string z = "(zone (net \"A\") (layer \"F.Cu\") (uuid \"pour\") (connect_pads (clearance 1.2))"
                        "(polygon (pts (xy 2 5) (xy 8 5) (xy 8 10) (xy 2 10)))";
        for (int i = 0; i < copies; ++i)
            z += "(filled_polygon (layer \"F.Cu\") (pts (xy 2 " + y + ") (xy 8 " + y + ") (xy 5 10)))";
        return z + ")";
    };
    seq.step(trace + zone("7", 1), Cause::zone_refill, 0);
    const auto duplicate = seq.step(trace + zone("6", 2), Cause::zone_refill, 2);
    CHECK(duplicate.findings.front() == duplicate.findings.back());
    CHECK(duplicate.findings.front().rule == "zone.clearance");
    const std::vector<std::size_t> rows = {0, 1};
    CHECK(duplicate.by_object.at("uuid:pour") == rows);
    CHECK(duplicate.by_object.at("uuid:t") == rows);
    CHECK(duplicate.by_rule.at({"zone", "zone.clearance"}) == rows);
    seq.step(track("t", "B", "4") + zone("6", 2), Cause::none, 0);
    seq.step(trace + zone("6", 2), Cause::none, 2);
    seq.step(trace + zone("6", 1), Cause::zone_refill, 1);
    seq.step(trace, Cause::zone_refill, 0);
}

TEST_CASE("Rule files, layers, unknown edits and missing keys force a complete check", "[local-clearance]") {
    Sequence seq;
    const auto a = track("a", "A", "1");
    const auto pair = a + track("b", "B", "2");
    const std::string project = R"({"board":{"design_settings":{"rules":{"min_clearance":1}}}})";
    const std::string rules = R"((version 1) (rule "wide" (constraint clearance (min 2mm))))";
    seq.step(pair, Cause::first_revision, 0);
    seq.step(pair, Cause::rules_changed, 1, {}, project);
    seq.step(pair, Cause::rules_changed, 1, rules);
    const auto wide = seq.step(a + track("b", "B", "3"), Cause::none, 1, rules);
    CHECK(wide.findings.front().rule == "wide");
    CHECK(wide.findings.front().limit_um == 2000);
    seq.step(pair, Cause::rules_changed, 0);
    const auto two = board(pair, R"((layers (0 "F.Cu" signal) (2 "B.Cu" signal)))");
    const auto check = [&](const GuiSnapshot& input, Cause cause) {
        const auto result = seq.local.check(input);
        CHECK(result.fallback == cause);
        CHECK(result.agrees_with(complete_clearance(input)));
        return result;
    };
    check(snapshot(++seq.revision, two), Cause::layers_changed);
    check(snapshot(++seq.revision, board(pair)), Cause::layers_changed);
    check(snapshot(++seq.revision, board(pair + "(property \"rev\" \"B\")")), Cause::unknown_dependency);
    const auto absent = snapshot(++seq.revision, board(pair + track("c", "C", "1.3")));
    auto partial = std::make_shared<GuiDesign>(*absent.design);
    partial->object_keys.clear();
    CHECK(check({absent.revision, partial}, Cause::incomplete_index).findings.size() == 1);
    seq.step(pair, Cause::incomplete_index, 0);
    seq.step(pair, Cause::none, 0);
}

TEST_CASE("A new distant pair leg can change a clearance between untouched tracks", "[local-clearance]") {
    const std::string rules = R"rule((version 1) (rule "pair" (condition "A.inDiffPair('USB*')")
                                    (constraint clearance (min 1mm))))rule";
    const auto fixed = track("a", "USB_P", "5") + track("b", "B", "5.8");
    Sequence seq;
    seq.step(fixed, Cause::first_revision, 0, rules);
    const auto away = fixed + track("c", "USB_N", "105");
    const auto affected = seq.step(away, Cause::unknown_dependency, 1, rules);
    CHECK(affected.findings.front().rule == "pair");
    seq.step(fixed, Cause::unknown_dependency, 0, rules);
}

TEST_CASE("Checking a damaged report replaces the entire list before display", "[local-clearance]") {
    const auto input = snapshot(1, board(track("a", "A", "1") + track("b", "B", "1.3") +
                                         track("c", "C", "1.6")));
    const auto reference = complete_clearance(input);
    REQUIRE(reference.findings.size() == 2);
    auto result = reference;
    SECTION("missing") { result.findings.pop_back(); }
    SECTION("extra") { result.findings.push_back(reference.findings.front()); }
    SECTION("stale") { ++result.revision; }
    SECTION("wrong order") { std::reverse(result.findings.begin(), result.findings.end()); }
    SECTION("wrong object") { result.findings.front().sides[0].object = "old"; }
    SECTION("wrong coordinate") { result.findings.front().sides[0].x_um += 0.001; }
    SECTION("wrong layer") { result.findings.front().layer = "B.Cu"; }
    SECTION("missing index") { result.by_object.clear(); }
    SECTION("wrong rule") { result.findings.front().rule = "old"; }
    SECTION("wrong distance") { result.findings.front().actual_um += 0.001; }
    SECTION("wrong limit") { result.findings.front().limit_um += 0.001; }
    REQUIRE_FALSE(result.agrees_with(reference));
    result.verify(input);
    CHECK(result.fallback == Cause::parity_mismatch);
    CHECK(result.agrees_with(reference));
}

TEST_CASE("Incomplete inputs cannot turn into a clean cached result", "[local-clearance]") {
    LocalClearance checker;
    CHECK_THROWS_AS(checker.check({1, nullptr}), std::invalid_argument);
    const auto fixed = track("a", "A", "1");
    const auto base = snapshot(1, board(fixed + track("b", "B", "1.3")));
    const auto reference = complete_clearance(base);
    auto stale = std::make_shared<GuiDesign>(*base.design);
    stale->object_keys.begin()->second = "uuid:old";
    const auto recovered = checker.check({1, stale});
    CHECK(recovered.fallback == Cause::incomplete_index);
    CHECK(recovered.agrees_with(reference));
    const auto broken = snapshot(2, board(fixed + track("b", "B", "1.3", "0.2", "Missing.Cu")));
    const auto result = checker.check(broken);
    CHECK(result.fallback == Cause::incomplete_index);
    CHECK_FALSE(result.problems.empty());
    const auto zone = R"((zone (net "B") (layer "F.Cu") (uuid "z")
        (filled_polygon (layer "F.Cu") (pts (xy 1 1) (xy 2 2)))))";
    const auto bad_fill = checker.check(snapshot(3, board(fixed + zone)));
    CHECK(bad_fill.fallback == Cause::incomplete_index);
    CHECK_FALSE(bad_fill.problems.empty());
    const auto fresh = checker.check({4, base.design});
    CHECK(fresh.fallback == Cause::incomplete_index);
    CHECK(fresh.problems.empty());
    CHECK(fresh.findings == reference.findings);
    const auto duplicate = snapshot(5, board(fixed + track("a", "B", "1.3")));
    CHECK(checker.check(duplicate).fallback == Cause::incomplete_index);
    const auto missing = snapshot(6, board(fixed + R"((via (at 5 1) (size 0.5) (net "B") (uuid "v")))"));
    const auto no_span = checker.check(missing);
    CHECK(no_span.fallback == Cause::incomplete_index);
    CHECK_FALSE(no_span.problems.empty());
}

TEST_CASE("An isolated edit keeps more than 500 faults without scanning every pair", "[local-clearance][golden]") {
    std::string many;
    for (int i = 0; i < 512; ++i) {
        const auto y = std::to_string(3 * i);
        many += track("a" + y, "A", y) + track("b" + y, "B", y + ".3");
    }
    Sequence seq;
    const auto initial = seq.step(many, Cause::first_revision, 512);
    CHECK(initial.candidate_pairs == 512 * 512);
    const auto extra = seq.step(many + track("extra", "C", "999.6"), Cause::none, 513);
    CHECK(extra.candidate_pairs == 1);
    CHECK(extra.by_object.at("uuid:extra").front() == 512);
    CHECK(extra.findings.back().sides.back().object == "uuid:extra");
    const auto removed = seq.step(many, Cause::none, 512);
    CHECK(removed.candidate_pairs == 0);
    CHECK(removed.findings == initial.findings);
    auto stale = extra;
    stale.findings.pop_back();
    stale.verify(snapshot(extra.revision, board(many + track("extra", "C", "999.6"))));
    CHECK(stale.fallback == Cause::parity_mismatch);
    CHECK(stale.agrees_with(extra));
}

TEST_CASE("Mixed track and via edits agree with a fresh check at every revision", "[local-clearance]") {
    LocalClearance checker;
    std::array<std::string, 20> slots;
    std::mt19937 random(597);
    for (std::uint64_t revision = 1; revision <= 160; ++revision) {
        const auto i = random() % slots.size();
        const auto whole = std::to_string(1 + random() % 6);
        const auto y = whole + "." + std::to_string(random() % 10);
        if (i == 0) slots[i] = via(y, random() % 2 ? "In1.Cu" : "B.Cu");
        else if (random() % 4 == 0) slots[i].clear();
        else {
            const auto net = random() % 2 ? "A" : "B";
            const auto width = random() % 2 ? "0.2" : "0.5";
            const auto layer = random() % 2 ? "F.Cu" : "B.Cu";
            slots[i] = track(std::to_string(i), net, y, width, layer);
        }
        std::string copper;
        for (const auto& slot : slots) copper += slot;
        const auto input = snapshot(revision, board(copper));
        CAPTURE(revision);
        const auto actual = checker.check(input);
        REQUIRE(actual.fallback == (revision == 1 ? Cause::first_revision : Cause::none));
        REQUIRE(actual.problems.empty());
        REQUIRE(actual.agrees_with(complete_clearance(input)));
    }
}

TEST_CASE("Track pairs agree with the route verifier through the clearance boundary", "[local-clearance]") {
    Board b;
    b.layers = {{"F.Cu"}, {"B.Cu"}};
    b.nets.resize(2);
    b.nets[0].name = "A";
    b.nets[1].name = "B";
    for (auto& net : b.nets) net.clearance = b.default_clearance;
    RouterOptions options;
    options.clearance_margin_um = 0;
    options.routed_margin_um = 0;
    RouteResult result;
    result.nets.resize(2);
    result.nets[0].wires.push_back({0, 200, {{2000, 2000}, {8000, 2000}}});
    Sequence seq;
    const auto fixed = track("a", "A", "2");
    seq.step(fixed, Cause::first_revision, 0);
    for (const int offset : {500, 400, 399, 300, 200, 201, 410}) {
        const double y = 2000 + offset;
        result.nets[1].wires = {{0, 200, {{2000, y}, {8000, y}}}};
        const auto verified = verify_routes(b, result, options);
        const auto local = seq.step(fixed + track("b", "B", std::to_string(y / 1000)), Cause::none,
                                    verified.size());
        if (!verified.empty()) {
            REQUIRE(verified.front().clearance);
            CHECK(std::abs(verified.front().clearance->actual_um - local.findings.front().actual_um) < 1e-6);
        }
    }
}

TEST_CASE("Live board DRC identifies the same track pair before and after the edit", "[local-clearance][live]") {
    if (!std::getenv("KR_TEST_LOCAL_CLEARANCE")) SKIP("Set KR_TEST_LOCAL_CLEARANCE to run KiCad 10.0.9.");
    const auto run = kicad_zone_runner();
    const std::string first = "00000000-0000-4000-8000-000000000001";
    const std::string second = "00000000-0000-4000-8000-000000000002";
    const std::string outline = R"((gr_rect (start 0 0) (end 12 8) (stroke (width 0.1) (type default))
                                   (fill no) (layer "Edge.Cuts")))";
    LocalClearance checker;
    std::uint64_t revision = 0;
    for (const std::string y : {"3", "2.3", "3"}) {
        const auto bytes = board(outline + track(first, "A", "2") + track(second, "B", y));
        const auto input = snapshot(++revision, bytes);
        const auto local = checker.check(input);
        REQUIRE(local.agrees_with(complete_clearance(input)));
        REQUIRE(local.findings.size() == (y == "2.3" ? 1 : 0));
        const auto drc = run({bytes, {}, {}}, ZoneCheck::Saved, {});
        detail::JsonValue root;
        std::string error;
        REQUIRE(detail::StrictJsonParser(drc.drc_json).parse(root, error));
        REQUIRE(root.obj_val.at("kicad_version").str_val.starts_with("10.0.9"));
        CHECK(root.obj_val.at("unconnected_items").arr_val.empty());
        std::size_t count = 0;
        for (const auto& fault : root.obj_val.at("violations").arr_val) {
            if (fault.obj_val.at("type").str_val != "clearance") continue;
            REQUIRE(count < local.findings.size());
            std::set<std::string> ids;
            for (const auto& item : fault.obj_val.at("items").arr_val)
                ids.insert("uuid:" + item.obj_val.at("uuid").str_val);
            const auto& row = local.findings.at(count++);
            CHECK(ids == std::set<std::string>{row.sides[0].object, row.sides[1].object});
        }
        CHECK(count == local.findings.size());
    }
}

}  // namespace
