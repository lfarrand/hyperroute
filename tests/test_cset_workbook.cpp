// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_constraint_matrix.hpp"
#include "kr/input_sha256.hpp"

#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <future>
#include <iostream>
#include <sstream>

namespace {
using namespace kr;
using F = CSetField;
using K = CSetKind;
using S = CSetScope;
constexpr auto pcb = MatrixView::PCB;
constexpr auto sch = MatrixView::Schematic;
const CSetTarget xnet{S::XNet, "A1", K::PCSet};
const CSetTarget bus{S::Bus, "Data", K::PCSet};
const CSetTarget cls{S::NetClass, "Default", K::PCSet};
const CSetTarget pair{S::DiffPair, "Pair", K::PCSet};

struct Fixture {
    KiCadPcb board;
    CSetDocument doc;
    Fixture() {
        auto pack = [&](std::string ref, PassiveKind kind, std::string in, std::string out, int count) {
            KiCadFootprint fp;
            fp.reference = ref;
            fp.library_id = "Pack";
            fp.value = "model";
            fp.layer = "F.Cu";
            PassiveApproval table{ref, "Pack", "model", kind, {}};
            for (int i = 1; i <= count; ++i) {
                const auto a = std::to_string(i), b = std::to_string(2 * count + 1 - i);
                table.channels.push_back({a, b, 0.25});
                for (const auto& pin : {a, b}) {
                    KiCadPad pad;
                    pad.pad_number = pin;
                    pad.footprint_ref = ref;
                    pad.net_name = (pin == a ? in : out) + a;
                    pad.pin_type = "passive";
                    pad.copper_layers = {"F.Cu"};
                    pad.position_um = {1000. * fp.pads.size(), 1000. * board.footprints.size()};
                    pad.pad_shape = "circle";
                    pad.size_um = {100, 100};
                    fp.pads.push_back(pad);
                }
            }
            board.footprints.push_back(fp);
            doc.approvals.push_back(table);
        };
        pack("RP1", PassiveKind::ResistorPack, "A", "B", 4);
        pack("CA1", PassiveKind::AcCapacitor, "B", "C", 4);
        pack("L1", PassiveKind::CommonModeChoke, "C", "D", 2);
        pack("FB1", PassiveKind::Ferrite, "D", "E", 2);
        for (const auto& net : {"A1", "A2", "A3", "A4"}) {
            KiCadSegment line;
            line.uuid = line.net_name = net;
            line.layer = "F.Cu";
            line.width_um = 200;
            line.start_um = {0, 5000. + 400. * board.segments.size()};
            line.end_um = {5000, line.start_um.y};
            board.segments.push_back(line);
        }
        doc.templates["time"] = {K::ECSet, "", {{F::MinDelayPs, 5.}, {F::MaxDelayPs, 20.}, {F::MaxSkewPs, 2.},
            {F::StaticPhasePs, 1.}, {F::DiffImpedanceOhm, 100.}, {F::MaxViaCount, 2.}, {F::MaxStubUm, 200.},
            {F::Topology, "series"}}};
        doc.templates["base"] = {K::PCSet, "", {{F::MinWidthUm, 150.}, {F::PreferredWidthUm, 200.},
            {F::MaxWidthUm, 350.}, {F::NeckWidthUm, 130.}, {F::MaxNeckUm, 300.}, {F::DiffWidthUm, 175.},
            {F::DiffGapUm, 180.}, {F::ViaList, std::vector<std::string>{"micro", "through"}},
            {F::LayerList, std::vector<std::string>{"F.Cu"}}}};
        doc.templates["lane"] = {K::PCSet, "base", {}};
        doc.templates["space"] = {K::SCSet, "", {{F::LineUm, 250.}, {F::PadUm, 150.}, {F::ViaUm, 180.},
            {F::PadToPadUm, 170.}, {F::CopperToEdgeUm, 300.}, {F::PeerClass, "Default"}, {F::ClassClearanceUm, 140.}}};
        for (auto target : {cls, bus, pair, xnet}) {
            std::set<std::string> members;
            if (target == bus) members = {"A3", "A4"};
            if (target == pair) members = {"A2", "A3"};
            for (auto name : {"time", "lane", "space"}) {
                target.kind = doc.templates.at(name).kind;
                doc.bindings[target] = {name, {}, members};
            }
        }
    }
};

void apply(GuiConstraintMatrix& m, const CSetDocument& doc) {
    auto p = m.preview_sets(doc);
    if (p.error) FAIL(p.error->message);
    REQUIRE(m.commit(pcb, p));
}

TEST_CASE("All set families follow a shared parent and retain explicit local values", "[875][matrix]") {
    Fixture f;
    GuiConstraintMatrix m(f.board, {});
    auto& doc = f.doc;
    doc.bindings.at(xnet).local = {{F::PreferredWidthUm, 200.}, {F::NeckGapUm, 150.}};
    apply(m, doc);
    const auto& initial = m.workbook().sets();
    REQUIRE(initial.document().bindings.size() == 12);
    for (const auto& [target, binding] : doc.bindings) {
        const auto view = initial.resolve(target);
        CHECK_FALSE(view.empty());
        for (const auto& [key, cell] : view) {
            CHECK(cell.blue() == binding.local.contains(key));
            CHECK(cell.bold() == cell.blue());
        }
    }
    CHECK_FALSE(initial.resolve(xnet).at(F::PreferredWidthUm).differs());
    CHECK(initial.diff(xnet).size() == 1);
    CHECK(m.workbook().xnets().paths.size() == 4);
    CHECK(m.explain("max_skew", "A1").value == 2.);
    CHECK(m.explain("diff_pair_gap", "A1").value == 180.);
    CHECK(m.explain("diff_pair_width", "A1").value == 175.);
    CHECK(m.explain("target_zdiff", "A1").value == 100.);
    CHECK(m.explain("clearance", "A1", "A2").value == 250.);
    CHECK(m.flagged("A1"));
    const auto& engine = m.workbook().engine();
    CHECK_FALSE(engine.is_layer_allowed(engine.net_index("A1"), engine.layer_index("B.Cu")));
    const auto before = m.canonical(sch) + m.deck();
    doc.templates.at("base").fields[F::PreferredWidthUm] = 225.;
    doc.templates.at("time").fields[F::MaxDelayPs] = 25.;
    doc.templates.at("space").fields[F::LineUm] = 170.;
    auto preview = m.preview_sets(doc);
    REQUIRE(preview.ok());
    CHECK(preview.affected_nets.contains("E1"));
    CHECK_FALSE(preview.resolved.empty());
    REQUIRE(m.commit(sch, preview));
    CHECK_FALSE(m.commit(pcb, preview));
    CHECK_FALSE(m.flagged("A1"));
    const auto& library = m.workbook().sets();
    for (auto target : {cls, bus, pair, xnet}) {
        auto cell = library.resolve(target).at(F::PreferredWidthUm);
        CHECK(cell.source == "base");
        CHECK(std::get<double>(*cell.baseline) == 225.);
        CHECK(std::get<double>(cell.effective) == (target == xnet ? 200. : 225.));
        target.kind = K::ECSet;
        CHECK(std::get<double>(library.resolve(target).at(F::MaxDelayPs).effective) == 25.);
        target.kind = K::SCSet;
        CHECK(std::get<double>(library.resolve(target).at(F::LineUm).effective) == 170.);
    }
    CHECK(m.explain("width", "A1").value == 200.);
    CHECK(m.explain("width", "A3").value == 225.);
    CHECK_FALSE(m.flagged("A3")); // Nominal width is a target. Both limits still hold.
    const auto after = m.canonical(pcb) + m.deck();
    CHECK(input_sha256(before) != input_sha256(after));
    REQUIRE(m.undo());
    CHECK(input_sha256(m.canonical(pcb) + m.deck()) == input_sha256(before));
    REQUIRE(m.redo());
    CHECK(input_sha256(m.canonical(sch) + m.deck()) == input_sha256(after));
    REQUIRE(m.commit(pcb, m.reset_to_template(xnet, F::PreferredWidthUm)));
    CHECK(m.explain("width", "A1").value == 225.);
    REQUIRE(m.commit(pcb, m.reset_to_template(xnet)));
    CHECK(m.workbook().sets().diff(xnet).empty());
    CHECK_FALSE(m.reset_to_template({S::XNet, "absent", K::PCSet}).ok());
    ConstraintWorkbook book(f.board, {});
    const auto json = m.workbook().to_json();
    REQUIRE(book.commit(book.preview_json(json)));
    CHECK(book.to_json() == json);
    REQUIRE(book.undo());
    CHECK(book.sets().document().empty());
    REQUIRE(book.redo());
    CHECK(input_sha256(book.to_json()) == input_sha256(json));
    REQUIRE(book.commit(book.preview({{{"Default", "via_size"}, "0.7mm"}})));
    CHECK(book.sets().document().to_json() == m.workbook().sets().document().to_json());
    CHECK_FALSE(book.preview_json(R"({"schema_version":1,"cells":[],"sets":[]})").ok());
}

TEST_CASE("Unsafe set edits cannot change the document or bypass a protected floor", "[875]") {
    Fixture f;
    KiCadDesignRules rules;
    rules.board_rules.min_copper_edge_clearance_um = 275;
    rules.board_rules.min_track_width_um = 125;
    DruEngineConfig config;
    config.escalation.fab_tier = FabTier::Standard;
    GuiConstraintMatrix m(f.board, rules, config, {}, {}, {{"clearance", 135}, {"diff_pair_width", 170}});
    apply(m, f.doc);
    const auto before = m.deck();
    for (const auto& [name, field, limit] : std::vector<std::tuple<std::string, F, double>>{
        {"base", F::NeckWidthUm, 126}, {"base", F::DiffWidthUm, 169}, {"base", F::DiffGapUm, 134},
        {"space", F::PadToPadUm, 134}, {"space", F::CopperToEdgeUm, 274}, {"space", F::ClassClearanceUm, 134}}) {
        auto doc = f.doc;
        doc.templates.at(name).fields[field] = limit;
        auto p = m.preview_sets(doc);
        REQUIRE(p.error);
        CHECK(p.error->message.find("floor") != std::string::npos);
        doc = f.doc;
        doc.bindings.at({S::XNet, "A1", doc.templates.at(name).kind}).local[field] = limit;
        p = m.preview_sets(doc);
        REQUIRE(p.error);
        CHECK(p.error->message.find("floor") != std::string::npos);
        CHECK_FALSE(m.commit(sch, p));
        CHECK(m.deck() == before);
    }
    ConstraintWorkbook book(f.board, {}, {}, {{{"Default", "width"}, 140}, {{"Default", "clearance"}, 130},
        {{"Default", "max_skew"}, 1}, {{"Default", "diff_pair_gap"}, 170}});
    config.keep_away_rules.push_back({"isolate", {KeepAwaySelector::Kind::Net, "A1"},
                                      {KeepAwaySelector::Kind::Net, "A2"}, 200.});
    ConstraintWorkbook protected_pair(f.board, {}, config);
    CHECK(protected_pair.preview_sets(f.doc).error.find("floor") != std::string::npos);
    auto unsafe = f.doc;
    unsafe.bindings.at(cls).local[F::NeckWidthUm] = 155.;
    CHECK(book.preview_sets(unsafe).error.find("floor") != std::string::npos);
    auto reject = [&](auto change) {
        auto doc = f.doc;
        change(doc);
        CHECK_FALSE(m.preview_sets(doc).ok());
    };
    reject([](auto& d) { d.approvals.clear(); });
    reject([](auto& d) { d.bindings.at(bus).members = {"ghost"}; });
    reject([](auto& d) { d.bindings.at(pair).members.clear(); });
    reject([](auto& d) { d.bindings.at(cls).members.insert("A1"); });
    reject([](auto& d) { d.bindings.at(xnet).members.insert("A1"); });
    reject([](auto& d) { d.bindings.at(bus).members = {"A1"}; });
    reject([](auto& d) { d.bindings[{S::Bus, "Other", K::PCSet}] = {"lane", {}, {"A4"}}; });
    reject([](auto& d) { d.templates.at("space").fields[F::PeerClass] = "*"; });
    reject([](auto& d) { d.templates.at("space").fields[F::PeerClass] = "absent"; });
    reject([](auto& d) { d.templates.at("space").fields.erase(F::PeerClass); });
    reject([](auto& d) { d.templates.at("base").fields[F::LayerList] = std::vector<std::string>{"wrong"}; });
    reject([](auto& d) { d.templates.at("time").fields[F::MaxViaCount] = 1.5; });
    reject([](auto& d) { d.templates.at("time").fields[F::Topology] = "bad\nline"; });
    reject([](auto& d) { d.bindings.at(bus).name.clear(); });
    reject([](auto& d) { d.templates[""] = {K::ECSet, "", {}}; });
}

TEST_CASE("Set input rejects ambiguous and incomplete records", "[875]") {
    Fixture f;
    auto doc = f.doc;
    auto malformed = [&](std::string old, const std::string& replacement) {
        auto json = doc.to_json();
        auto pos = json.find(old);
        REQUIRE(pos != json.npos);
        json.replace(pos, old.size(), replacement);
        CHECK_THROWS_AS(CSetDocument::from_json(json), std::invalid_argument);
    };
    malformed("MinWidthUm", "UnknownWidth");
    malformed(R"("A3","A4")", R"("A3","A3")");
    malformed(R"("name":"time")", R"("name":"base")");
    malformed(R"("1","8",0.25)", R"("1","8","bad")");
    malformed(R"("kind":"SCSet","template":"space")", R"("kind":"PCSet","template":"space")");
    doc.approvals[0].channels[0].delay_ps.reset();
    REQUIRE(CSetDocument::from_json(doc.to_json()).to_json() == doc.to_json());
    doc.approvals[0].kind = static_cast<PassiveKind>(99);
    CHECK_THROWS_AS(doc.to_json(), std::invalid_argument);
}

TEST_CASE("Approved channel maps have complete and stable evidence", "[875][xsignal]") {
    Fixture f;
    const auto found = discover_passive_xnets(f.board, f.doc.approvals);
    REQUIRE(found.refused.empty());
    REQUIRE(found.paths.size() == 4);
    CHECK(found.paths[0].nets == std::vector<std::string>{"A1", "B1", "C1", "D1", "E1"});
    CHECK(found.paths[3].nets == std::vector<std::string>{"A4", "B4", "C4"});
    for (const auto& path : found.paths) {
        const auto i = path.name().back() - '0';
        for (size_t j = 0; j < path.hops.size(); ++j) {
            const auto& hop = path.hops[j];
            const auto& approval = f.doc.approvals.at(j);
            CHECK(hop.ref == approval.ref);
            CHECK(hop.in_pin == std::to_string(i));
            CHECK(hop.out_pin == std::to_string((j < 2 ? 9 : 5) - i));
            CHECK(hop.propagation_delay_ps == 0.25);
            CHECK(path.mapping_sha256.at(j) == input_sha256(passive_approval_json(approval)));
        }
    }
    auto part = f.board.footprints.front();
    auto table = f.doc.approvals.front();
    auto refuses = [&](const auto& fp, const std::vector<PassiveApproval>& approvals) {
        KiCadPcb board;
        board.footprints.push_back(fp);
        const auto result = discover_passive_xnets(board, approvals);
        CHECK(result.paths.empty());
        CHECK(result.refused.contains(fp.reference));
    };
    refuses(part, {});
    refuses(part, {table, table});
    auto invalid = [&](auto change) {
        auto fp = part;
        auto t = table;
        change(fp, t);
        refuses(fp, {t});
    };
    invalid([](auto&, auto& t) { t.channels.clear(); });
    invalid([](auto&, auto& t) { t.channels.pop_back(); });
    invalid([](auto&, auto& t) { t.channels[0].b = "5"; });
    invalid([](auto&, auto& t) { t.channels[0].a = "99"; });
    invalid([](auto&, auto& t) { t.kind = PassiveKind::Active; });
    invalid([](auto& fp, auto&) { fp.dnp = true; });
    invalid([](auto& fp, auto& t) { fp.value = t.value = "bad\nvalue"; });
    invalid([](auto& fp, auto&) { fp.pads[0].pin_type = "output"; });
    invalid([](auto& fp, auto&) { fp.pads[0].net_name = "GND"; });
    invalid([](auto& fp, auto&) { fp.pads[0] = fp.pads[1]; });
    invalid([](auto& fp, auto&) { fp.pads[0].net_name = fp.pads[2].net_name; });
    invalid([](auto& fp, auto&) { fp.value = "different"; });
    for (const auto* name : {"D1", "Q1", "M1", "U1", "IC1", "ESD1"})
        invalid([&](auto& fp, auto& t) {
            fp.reference = t.ref = name;
            for (auto& pad : fp.pads) pad.footprint_ref = name;
        });
    for (const auto* description : {"Diode", "MOSFET", "BJT", "ESD clamp"})
        invalid([&](auto& fp, auto& t) { fp.value = t.value = description; });
    table.channels.front().delay_ps = 1.;
    CHECK(passive_approval_json(table) != passive_approval_json(f.doc.approvals.front()));
}

std::string replay(bool reverse) {
    Fixture f;
    if (reverse) {
        std::ranges::reverse(f.board.footprints);
        std::ranges::reverse(f.doc.approvals);
        for (auto& part : f.doc.approvals) {
            std::ranges::reverse(part.channels);
            for (auto& channel : part.channels) std::swap(channel.a, channel.b);
        }
    }
    GuiConstraintMatrix m(f.board, {});
    auto p = m.preview_sets(CSetDocument::from_json(f.doc.to_json()));
    if (!m.commit(sch, p)) throw std::runtime_error(p.error->message);
    std::string bytes = m.canonical(pcb) + m.deck();
    for (const auto& path : m.workbook().xnets().paths) {
        for (const auto& n : path.nets) bytes += n + "\n";
        for (const auto& h : path.hops) bytes += h.ref + h.kind + h.in_pin + h.out_pin + "\n";
        for (const auto& sha : path.mapping_sha256) bytes += sha;
    }
    return bytes;
}

TEST_CASE("One and four workers reproduce each set and XNet byte", "[875][replay]") {
    const auto bytes = replay(false);
    for (int pass = 0; pass < 3; ++pass) {
        std::vector<std::future<std::string>> jobs;
        for (int i = 0; i < 4; ++i) jobs.emplace_back(std::async(std::launch::async, replay, (pass + i) % 2 == 0));
        for (auto& job : jobs) CHECK(job.get() == bytes);
    }
    std::cout << "Set replay " << input_sha256(bytes) << "\n";
    if (const auto* file = std::getenv("KR_SET_REPLAY")) std::ofstream(file, std::ios::binary) << bytes;
}

TEST_CASE("Attached physical and spacing rules survive KiCad deck reload", "[875][matrix]") {
    std::ifstream input("rule-lens.kicad_pcb");
    REQUIRE(input.good());
    auto design = std::make_shared<GuiDesign>();
    design->board = std::string(std::istreambuf_iterator<char>(input), {});
    auto m = GuiConstraintMatrix::load({1, design});
    CSetDocument doc;
    doc.templates["physical"] = {K::PCSet, "", {{F::MinWidthUm, 150.}, {F::PreferredWidthUm, 200.}, {F::MaxWidthUm, 350.}}};
    doc.templates["space"] = {K::SCSet, "", {{F::LineUm, 220.}, {F::PadUm, 200.}, {F::ViaUm, 200.},
                                              {F::PadToPadUm, 220.}, {F::CopperToEdgeUm, 250.}}};
    doc.bindings[cls] = {"physical", {}};
    doc.bindings[{S::NetClass, "Default", K::SCSet}] = {"space", {}};
    apply(m, doc);
    design->rules = m.deck();
    REQUIRE(design->rules->find("track_width (min 0.150000mm)") != std::string::npos);
    REQUIRE(design->rules->find("clearance (min 0.220000mm)") != std::string::npos);
    const auto restored = GuiConstraintMatrix::load({2, design});
    CHECK(restored.canonical(sch) == m.canonical(pcb));
    CHECK(restored.deck() == m.deck());
    if (const auto* prefix = std::getenv("KR_SET_DRC")) {
        std::ofstream(std::string(prefix) + ".kicad_pcb") << design->board;
        std::ofstream(std::string(prefix) + ".kicad_dru") << m.deck();
    }
    doc.templates.at("space").fields[F::LineUm] = 220.0001;
    apply(m, doc);
    CHECK_THROWS(m.deck());
}
} // namespace
