// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_ai_abstention_quickfill.hpp"
#include "kr/gui_ai_ghost_carousel.hpp"
#include "kr/gui_ai_quiet_canvas.hpp"
#include "kr/input_sha256.hpp"
#include "gui_pdf_fixture.hpp"
#include "test_environment.hpp"
#include "assisted_fixture.hpp"

#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <future>
#include <limits>
#include <stdexcept>

namespace {
using namespace kr::gui_ai;
namespace fs = std::filesystem;
using Kind = EntityKind;
const EntityChip component{Kind::Component, "U4"};
const EntityChip pair_chip{Kind::Pair, "USB_DP", "DM"};
const EntityChip path_chip{Kind::Path, "L2", "C14"};
const EntityChip sheet{Kind::Datasheet, "buck", "8.2", 14};
const kr::ai_copilot::Page page{"buck", 14};

CanvasIndex canvas_index() {
    auto board = std::make_shared<kr::ai_copilot::BoardSnapshot>();
    for (auto id : {"U4", "L2", "C14"}) board->components[id] = {};
    for (auto id : {"USB_DP", "DM"}) board->nets[id] = {};
    board->findings["gap"].focus = kr::ai_copilot::Point{1, 2};
    board->findings["unlocated"] = {};
    board->files.insert("buck");
    CanvasIndex index{board, {{"U4", "7"}}, {page}, {}};
    for (const auto& chip : {component, pair_chip, path_chip}) index.links.emplace(chip, CanvasLink{chip, page});
    index.links.emplace(sheet, CanvasLink{component, page});
    return index;
}

TEST_CASE("Quiet Canvas permits only ambient badges and explicit surfaces", "[phase_da][922]") {
    QuietCanvas shell;
    CHECK_FALSE(shell.command_bar());
    CHECK_FALSE(shell.drawer());
    CHECK_FALSE(shell.popover());
    CHECK(shell.request(CanvasSurface::HazardBadge));
    CHECK(shell.hazard_badges(canvas_index()) == std::vector<EntityChip>{{Kind::DrcMarker, "gap"}});
    CHECK_FALSE(shell.key("Esc"));
    CHECK_FALSE(shell.key("K"));
    for (auto surface : {CanvasSurface::FloatingDock, CanvasSurface::Modal, CanvasSurface::Drawer,
                         CanvasSurface::CommandBar}) CHECK_FALSE(shell.request(surface));
    CHECK_FALSE(shell.request(CanvasSurface::Modal, true));
    REQUIRE(shell.key("Ctrl+K"));
    CHECK(shell.command_bar());
    shell.escape();
    CHECK_FALSE(shell.command_bar());
    REQUIRE(shell.key("Cmd+K"));
    CHECK(shell.command_bar());
    shell.escape();
    CHECK_FALSE(shell.command_bar());
    REQUIRE(shell.request(CanvasSurface::Drawer, true));
    CHECK(shell.drawer() == DrawerTab::Chat);
    unsigned offset = 0;
    for (auto tab : {DrawerTab::Chat, DrawerTab::WatchMode, DrawerTab::ReviewRoom,
                     DrawerTab::Datasheets, DrawerTab::Vault}) {
        shell.select(tab) = {"draft " + std::to_string(offset), "U" + std::to_string(offset), offset};
        CHECK(shell.drawer() == tab);
        ++offset;
    }
    shell.escape();
    CHECK_FALSE(shell.drawer());
    for (auto tab : {DrawerTab::Vault, DrawerTab::Datasheets, DrawerTab::ReviewRoom,
                     DrawerTab::WatchMode, DrawerTab::Chat}) {
        --offset;
        const auto& state = shell.select(tab);
        CHECK(state.draft == "draft " + std::to_string(offset));
        CHECK(state.filter == "U" + std::to_string(offset));
        CHECK(state.scroll == offset);
    }
}

TEST_CASE("Anchors clamp to the viewport and actions require a live target", "[phase_da][922]") {
    auto index = canvas_index();
    QuietCanvas shell;
    const EntityChip pin{Kind::Pin, "U4", "7"};
    CHECK(pin.label() == "[U4.7]");
    const auto show = [&](EntityChip chip, CanvasPoint p, bool verified = true) {
        return shell.open(index, chip, p, {100, 80}, {40, 20}, "Measured gap below clearance", verified);
    };
    shell.click({0, 0});
    CHECK_FALSE(show(pin, {0, 0}, false));
    CHECK_FALSE(show(pin, {100, 0}));
    CHECK_FALSE(show({Kind::Pin, "U4", "8"}, {0, 0}));
    for (const auto& chip : {component, pin, EntityChip{Kind::DrcMarker, "gap"}, EntityChip{Kind::Net, "DM"}}) {
        REQUIRE(show(chip, {99, 79}));
        const auto& pop = *shell.popover();
        CHECK(pop.anchor.x == 99);
        CHECK(pop.anchor.y == 79);
        CHECK(pop.origin.x == 60);
        CHECK(pop.origin.y == 60);
        CHECK(pop.explanation == "Measured gap below clearance");
        shell.click({60, 60});
        for (auto action : {CanvasAction::GhostDiff, CanvasAction::Undo})
            CHECK(shell.activate(index, action, [&](auto a, const auto& id) { return a == action && id == chip; }));
        CHECK_FALSE(shell.activate(canvas_index(), CanvasAction::Undo, [](auto, auto) { return true; }));
        shell.click({59, 60});
        CHECK_FALSE(shell.popover());
    }
    REQUIRE(shell.open(index, pin, {0, 0}, {3, 2}, {400, 200}, "Verified", true));
    CHECK(shell.popover()->size.width == 3);
    CHECK(shell.popover()->size.height == 2);
    CHECK(shell.key("Esc"));
    CHECK_FALSE(shell.popover());
}

TEST_CASE("Entity chips resolve all views together or none", "[phase_da][922]") {
    auto index = canvas_index();
    CHECK(component.label() == "[U4]");
    CHECK(pair_chip.label() == "[USB_DP/DM]");
    CHECK(path_chip.label() == "[L2->C14]");
    CHECK(sheet.label() == "[p.14 §8.2]");
    unsigned calls = 0;
    for (const auto& chip : {component, pair_chip, path_chip, sheet}) {
        REQUIRE(dispatch_chip(index, chip, [&](const CrossProbe& target) {
            CHECK(target.schematic == (chip == sheet ? component : chip));
            CHECK(target.pcb_2d == target.schematic);
            CHECK(target.pcb_3d == target.schematic);
            CHECK(target.datasheet == page);
            ++calls;
        }));
    }
    const auto reject = [&](const EntityChip& chip) {
        CHECK_FALSE(dispatch_chip(index, chip, [&](const auto&) { ++calls; }));
    };
    reject({Kind::Component, "U40"});
    auto invalid = index;
    invalid.links.at(component).entity = sheet;
    CHECK_FALSE(dispatch_chip(invalid, component, [&](const auto&) { ++calls; }));
    reject({Kind::Datasheet, "buck", "8.3", 14});
    index.links.at(component).entity = path_chip;
    reject(component);
    index.links.at(pair_chip).entity.second = "missing";
    reject(pair_chip);
    index.links.at(sheet).page.second = 15;
    index.pages.emplace("buck", 15);
    reject(sheet);
    index.pages.clear();
    reject(path_chip);
    CHECK(calls == 4);
}

struct Workspace {
    fs::path dir = krtest::create_test_directory(fs::temp_directory_path() / "kr-phase-da");
    ~Workspace() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

std::string bytes(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}

struct Board : Workspace {
    kr::GuiDocument doc;
    NativeReview native() const {
        kr::GhostDesign d{doc.snapshot().design->board, kr::assisted_fixture::sheet(false), {}};
        auto p = kr::assisted_fixture::project();
        p.paths.clear();
        p.max_parallel_mm = 10;
        return {d, p, kr::assisted_fixture::turn(d)};
    }
    Board() {
        const auto path = dir / "design.kicad_pcb";
        std::ofstream(dir / "design.kicad_pro") << kr::assisted_fixture::project().project_json;
        std::ofstream(path, std::ios::binary) << R"((kicad_pcb
  (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
  (setup (stackup
    (layer "F.Cu" (type "copper")(thickness 0.035))
    (layer "dielectric 1" (type "core")(thickness 0.15)(epsilon_r 4.2))
    (layer "B.Cu" (type "copper")(thickness 0.035))))
  (net 1 "PWR") (net 2 "SENSE") (net 3 "GND")
  (zone (net 3)(layer "B.Cu")
    (polygon (pts (xy -1 -1)(xy 9 -1)(xy 9 9)(xy -1 9)))
    (filled_polygon (layer "B.Cu")(pts (xy -1 -1)(xy 9 -1)(xy 9 9)(xy -1 9))))
  (gr_rect (start -2 -2)(end 10 10)(stroke(width 0.05)(type default))(fill no)(layer "Edge.Cuts"))
  (footprint "Load"(layer "F.Cu")(at 7 7)(property "Reference" "U3")
    (pad "1" smd rect(at 0 0)(size 1 1)(layers "F.Cu")(net 2)))
  (segment (start 1 2) (end 5 2) (width 0.2) (layer "F.Cu") (net 2))
))";
        doc.open(path);
    }
};

GhostPlan alternative(std::string title, double width, double count) {
    return {std::move(title), {
        {"power", Scalar::TraceWidthMm, width, 0.1, 2, [](const auto&, double mm, kr::GuiCommand& cmd) {
            auto& trace = cmd.edits.add_segments.emplace_back();
            trace.start_um = {1000, 1000};
            trace.end_um = {5000, 1000};
            trace.width_um = mm * 1000;
            trace.layer = "F.Cu";
            trace.net_name = "PWR";
            trace.net_id = 1;
            return true;
        }},
        {"gap", Scalar::ClearanceMm, 0.2, 0.1, 1, [](const auto&, double mm, kr::GuiCommand& cmd) {
            cmd.project = "{\"board\":{\"design_settings\":{\"rules\":{\"min_clearance\":" + std::to_string(mm) + "}}}}";
            return true;
        }},
        {"stitch", Scalar::ViaCount, count, 0, 3, [](const auto&, double n, kr::GuiCommand& cmd) {
            for (int i = 0; i < n; ++i) {
                auto& via = cmd.edits.add_vias.emplace_back();
                via.position_um = {1000. + 1000. * i, 1000};
                via.size_um = 500;
                via.drill_um = 250;
                via.start_layer = "F.Cu";
                via.end_layer = "B.Cu";
                via.net_id = 1;
                via.net_name = "PWR";
            }
            return true;
        }}
    }};
}

std::vector<GhostPlan> plans() {
    return {alternative("Fewest vias", 0.3, 0), alternative("Easiest assembly", 0.4, 1),
            alternative("Tightest EMI loop", 0.5, 2)};
}

// Check the actual copper gap in the two-parallel-trace fixture. The local
// solver's area and temperature deltas are fixture readings keyed by width.
DeltaBadges measure(const kr::GuiDesign& before, const kr::GuiDesign& after) {
    const auto pcb = kr::read_kicad_pcb(after.board);
    if (pcb.segments.size() != 2) return {};
    const auto& a = pcb.segments.front();
    const auto& b = pcb.segments.back();
    const double gap = kr::dist_segment_segment(a.start_um, a.end_um, b.start_um, b.end_um) -
                       (a.width_um + b.width_um) / 2;
    const auto vias = static_cast<int>(pcb.vias.size()) - static_cast<int>(kr::read_kicad_pcb(before.board).vias.size());
    return {gap < 200 ? 1 : 0, -b.width_um / 100., vias, -b.width_um / 200., true};
}

TEST_CASE("Carousel orders verified copies deterministically and cycles without committing", "[phase_da][923]") {
    Board board;
    auto alternatives = plans();
    GhostCarousel carousel(board.doc, alternatives, measure);
    std::reverse(alternatives.begin(), alternatives.end());
    GhostCarousel reversed(board.doc, alternatives, measure);
    const auto original = board.doc.snapshot();
    for (const auto* key : {"1", "2", "3"}) {
        REQUIRE(carousel.key(key));
        REQUIRE(reversed.key(key));
        const auto& c = carousel.current();
        REQUIRE(c.preview);
        CHECK(c.plan.title == reversed.current().plan.title);
        CHECK(c.badges == measure(*original.design, *c.preview));
        CHECK(c.badges.via_delta == '3' - *key);
        CHECK(c.badges.safe());
    }
    CHECK(carousel.key("Right"));
    CHECK(carousel.current().plan.title == "Tightest EMI loop");
    CHECK(carousel.key("Left"));
    CHECK(carousel.current().plan.title == "Fewest vias");
    CHECK_FALSE(carousel.key("4"));
    CHECK_FALSE(board.doc.preview());
    CHECK_FALSE(board.doc.dirty());
    CHECK_FALSE(carousel.apply());
    alternatives.pop_back();
    GhostCarousel two(board.doc, alternatives, measure);
    CHECK_FALSE(two.key("3"));
    alternatives.front().steps.push_back(alternatives.front().steps.back());
    CHECK_THROWS(GhostCarousel(board.doc, alternatives, measure));
    alternatives.front().steps.pop_back();
    alternatives[1].title = alternatives[0].title;
    CHECK_THROWS(GhostCarousel(board.doc, alternatives, measure));
    alternatives.pop_back();
    CHECK_THROWS(GhostCarousel(board.doc, alternatives, measure));
}

TEST_CASE("Unsafe, stale and changed previews fail closed", "[phase_da][923]") {
    Board board;
    auto& doc = board.doc;
    GhostCarousel missing(doc, plans(), {});
    CHECK_FALSE(missing.apply());
    GhostCarousel unchecked(doc, plans(), [](auto&, auto&) { return DeltaBadges{}; });
    CHECK_FALSE(unchecked.apply());
    GhostCarousel error(doc, plans(), [](auto&, auto&) -> DeltaBadges { throw std::runtime_error("Unavailable"); });
    CHECK_FALSE(error.apply());
    CHECK_FALSE(doc.preview());
    GhostCarousel carousel(doc, plans(), measure);
    CHECK_FALSE(carousel.tweak(0, 1.8));
    CHECK(carousel.current().badges.drc_violations == 1);
    CHECK_FALSE(carousel.apply());
    REQUIRE(carousel.tweak(0, 0.4));
    kr::GuiCommand other;
    other.base_revision = doc.revision();
    other.edits.upsert_properties.push_back({"Other", "unchanged"});
    GhostCarousel* active = nullptr;
    GhostCarousel interrupted(doc, plans(), [&](auto& a, auto& b) {
        if (active) {
            CHECK_FALSE(active->key("Left"));
            CHECK_FALSE(active->tweak(0, 0.8));
            CHECK_FALSE(active->toggle(1, false));
            CHECK_FALSE(active->apply());
            doc.stage(other);
        }
        return measure(a, b);
    });
    active = &interrupted;
    CHECK_FALSE(interrupted.apply());
    REQUIRE(doc.preview());
    CHECK(doc.preview()->board.find("unchanged") != std::string::npos);
    CHECK_FALSE(doc.can_undo());
    CHECK_FALSE(carousel.apply());
    REQUIRE(doc.preview());
    doc.cancel();
    double delta = 0;
    GhostCarousel changed(doc, plans(), [&](auto& a, auto& b) {
        auto result = measure(a, b);
        result.thermal_delta_c += delta;
        return result;
    });
    ++delta;
    CHECK_FALSE(changed.apply());
    CHECK_FALSE(doc.dirty());
    doc.stage(other);
    doc.accept();
    CHECK_FALSE(changed.apply());
    CHECK_FALSE(changed.undo());
    CHECK(doc.can_undo());
}

TEST_CASE("Checked steps share one Local AI history entry with byte-identical Undo", "[phase_da][923]") {
    Board board;
    auto& doc = board.doc;
    const auto before = doc.snapshot();
    int checks = 0;
    GhostCarousel carousel(doc, plans(), [&](auto& a, auto& b) {
        ++checks;
        return measure(a, b);
    }, board.native());
    CHECK(checks == 3);
    CHECK_FALSE(carousel.toggle(9, false));
    CHECK_FALSE(carousel.tweak(9, 0));
    CHECK_FALSE(carousel.tweak(0, std::numeric_limits<double>::quiet_NaN()));
    CHECK_FALSE(carousel.apply());
    CHECK_FALSE(carousel.tweak(0, 3));
    CHECK_FALSE(carousel.tweak(1, -1));
    CHECK_FALSE(carousel.tweak(2, 1.5));
    CHECK_FALSE(carousel.apply());
    CHECK(checks == 3);
    CHECK_FALSE(carousel.tweak(0, 0.6));
    CHECK_FALSE(carousel.tweak(1, 0.25));
    CHECK_FALSE(carousel.tweak(2, 3));
    CHECK(checks == 4);
    CHECK(carousel.current().badges.via_delta == 3);
    const bool copper_only = carousel.toggle(1, false);
    REQUIRE(carousel.current().review);
    INFO(carousel.current().review->refusal());
    REQUIRE(copper_only);
    REQUIRE(carousel.toggle(2, false));
    CHECK_FALSE(carousel.toggle(0, false));
    CHECK_FALSE(carousel.apply());
    REQUIRE(carousel.toggle(0, true));
    REQUIRE(carousel.toggle(2, true));
    CHECK_FALSE(doc.preview());
    CHECK_FALSE(doc.can_undo());
    REQUIRE(carousel.current().review);
    INFO(carousel.current().review->refusal());
    REQUIRE(carousel.current().review->can_accept());
    const int previous = checks;
    REQUIRE(carousel.apply());
    CHECK(checks == previous + 1);
    const auto after = doc.snapshot();
    REQUIRE(carousel.transaction());
    const auto& tx = *carousel.transaction();
    CHECK(tx.tag == "Local AI");
    CHECK(tx.accepted_steps == std::vector<std::string>{"power", "stitch"});
    CHECK(tx.revision == before.revision + 1);
    CHECK(tx.before_sha256 == kr::input_sha256(before.design->board));
    CHECK(tx.after_sha256 == kr::input_sha256(after.design->board));
    CHECK(tx.before_sha256 != tx.after_sha256);
    CHECK(after.design->project == before.design->project);
    CHECK(after.design->rules == before.design->rules);
    const auto pcb = kr::read_kicad_pcb(after.design->board);
    REQUIRE(pcb.segments.size() == 2);
    CHECK(pcb.segments.back().width_um == 600);
    CHECK(pcb.vias.size() == 3);
    CHECK_FALSE(carousel.apply());
    REQUIRE(carousel.undo());
    CHECK_FALSE(carousel.undo());
    CHECK_FALSE(doc.can_undo());
    CHECK(kr::input_sha256(doc.snapshot().design->board) == kr::input_sha256(before.design->board));
    CHECK(doc.snapshot().design->board == before.design->board);
    CHECK_FALSE(doc.dirty());
    doc.redo();
    CHECK(doc.snapshot().design->board == after.design->board);
}

Abstention power() {
    return {"Cannot verify: C12 ESR and peak load current missing",
            {{"ESR", "C12", InputUnit::Ohm, 0.001, 0.03, true, PersistTarget::Vault},
             {"peak_current", "VDD", InputUnit::Ampere, 0, 5, false, PersistTarget::Intent}}};
}

bool within_budget(const std::vector<ConfirmedFact>& facts) {
    return facts.at(0).value * facts.at(1).value <= 0.05;
}

TEST_CASE("Missing inputs have no defaults, and invalid edits clear prior answers", "[phase_da][924]") {
    Workspace files;
    QuickFillCard card(power());
    CHECK(card.state() == CheckState::Abstained);
    CHECK(card.request().missing_inputs.size() == 2);
    CHECK_FALSE(card.pending(0));
    CHECK_FALSE(card.enter(2, "1 A"));
    REQUIRE(card.enter(1, "0 A"));
    CHECK(card.pending(1)->value == 0);
    for (auto bad : {"", " \t", "20", "20 m", "20 m ohm", "20 mΩ!", "20 mA", "20mohms", "2..1 Ω",
                     "nan Ω", "inf Ω", "-inf Ω", "0 Ω", "31mΩ", "20 MΩ", "20 µΩ", "0x1 Ω"}) {
        CAPTURE(bad);
        REQUIRE(card.enter(0, "30 mΩ"));
        CHECK_FALSE(card.enter(0, bad));
        CHECK_FALSE(card.pending(0));
        CHECK_FALSE(card.confirm(files.dir, 42, within_budget));
    }
    CHECK(fs::is_empty(files.dir));
    CHECK(card.enter(0, " 1mohm "));
    CHECK(card.pending(0)->value == 0.001);
    CHECK_FALSE(card.enter(1, "5.01 A"));
    CHECK_FALSE(card.enter(1, "1 a"));
    CHECK(card.enter(1, "5A"));
    CHECK_FALSE(card.confirm(files.dir, 0, within_budget));
    CHECK_FALSE(card.confirm(files.dir, 42, {}));
    CHECK(fs::is_empty(files.dir));
    auto invalid = power();
    invalid.missing_inputs.push_back(invalid.missing_inputs.front());
    CHECK_THROWS(QuickFillCard{invalid});
    CHECK_THROWS(QuickFillCard{Abstention{}});
}

TEST_CASE("A local PDF measurement and peak load are published before re-verification", "[phase_da][924]") {
    Workspace files;
    const auto intent = files.dir / ".hrintent.json";
    std::ofstream(intent) << R"({ "other":9007199254740993 })";
    QuickFillCard card(power());
    const auto pdf = file_bytes(tree({"BT /F1 10 Tf 40 700 Td (20 mohm) Tj ET"}));
    auto extracted = kr::pdf_datasheet::extract(pdf);
    REQUIRE(extracted.status == kr::pdf_datasheet::Status::Ok);
    REQUIRE(extracted.spans.size() == 1);
    CHECK_FALSE(card.bind_pdf(2, extracted, 0));
    CHECK_FALSE(card.bind_pdf(1, extracted, 0));
    CHECK_FALSE(card.bind_pdf(0, extracted, 1));
    REQUIRE(card.bind_pdf(0, extracted, 0));
    CHECK(card.pending(0)->value == 0.02);
    CHECK_FALSE(card.confirm(files.dir, 42, within_budget));
    REQUIRE(card.enter(1, "2000 mA"));
    int runs = 0;
    REQUIRE(card.confirm(files.dir, 42, [&](const auto& facts) {
        ++runs;
        CHECK(QuickFillCard::read(files.dir, PersistTarget::Vault).at(0) == facts.at(0));
        CHECK(QuickFillCard::read(files.dir, PersistTarget::Intent).at(0) == facts.at(1));
        return within_budget(facts);
    }));
    CHECK(runs == 1);
    CHECK(card.state() == CheckState::Verified);
    CHECK_FALSE(card.confirm(files.dir, 43, within_budget));
    CHECK(bytes(intent).find("9007199254740993") != std::string::npos);
    const auto esr = QuickFillCard::read(files.dir, PersistTarget::Vault).at(0);
    CHECK(esr.provenance == "pdf:" + kr::input_sha256(pdf) + ":page:1:span:0");
    CHECK(esr.timestamp == 42);
    REQUIRE(card.enter(1, "3A"));
    CHECK(card.state() == CheckState::Abstained);
    REQUIRE(card.confirm(files.dir, 43, within_budget));
    CHECK(card.state() == CheckState::Failed);
    const auto loads = QuickFillCard::read(files.dir, PersistTarget::Intent);
    REQUIRE(loads.size() == 2);
    CHECK(loads[0].value == 3);
    CHECK(loads[0].provenance == "user");
    CHECK(loads[1].value == 2);
    extracted.spans.front().page = 0;
    CHECK_FALSE(card.bind_pdf(0, extracted, 0));
    CHECK_FALSE(card.pending(0));
}

TEST_CASE("Stackup Er is dimensionless and unrelated intent facts survive", "[phase_da][924]") {
    Workspace files;
    QuickFillCard card({"Cannot verify: stackup Er missing",
                        {{"Er", "core \"A\"", InputUnit::Dimensionless, 1, 12, true, PersistTarget::Intent},
                         {"Er", "core B", InputUnit::Dimensionless, 1, 12, true, PersistTarget::Intent}}});
    CHECK_FALSE(card.enter(0, "4.3 F"));
    CHECK_FALSE(card.enter(0, "0.9"));
    REQUIRE(card.enter(0, "4.3"));
    REQUIRE(card.enter(1, "4.1"));
    REQUIRE(card.confirm(files.dir, 42, [](const auto& facts) { return facts[0].value > facts[1].value; }));
    CHECK(card.state() == CheckState::Verified);
    const auto restored = QuickFillCard::read(files.dir, PersistTarget::Intent);
    REQUIRE(restored.size() == 2);
    CHECK(restored.front().target_entity == "core \"A\"");
    CHECK(restored.front().value == 4.3);
    CHECK_FALSE(fs::exists(files.dir / ".hrvault"));
    REQUIRE(card.enter(0, "4.2"));
    REQUIRE(card.confirm(files.dir, 43, [&](const auto&) {
        CHECK_FALSE(card.enter(0, ""));
        return true;
    }));
    CHECK(card.state() == CheckState::Abstained);
}

TEST_CASE("Two-file failure rolls back without running the solver", "[phase_da][924]") {
    Workspace files;
    const auto intent = files.dir / ".hrintent.json";
    const auto vault = files.dir / ".hrvault";
    std::ofstream(intent) << "{}";
    std::ofstream(vault) << "{}";
    QuickFillCard card(power());
    REQUIRE(card.enter(0, "10mΩ"));
    REQUIRE(card.enter(1, "1A"));
    int runs = 0;
    const auto verify = [&](const auto&) { ++runs; return true; };
    fs::permissions(vault, fs::perms::owner_read);
    CHECK_THROWS(card.confirm(files.dir, 42, verify));
    fs::permissions(vault, fs::perms::owner_all);
    CHECK(bytes(intent) == "{}");
    CHECK(bytes(vault) == "{}");
    for (auto bad : {"{", "[]", R"({"quick_fill":{}})", R"({"quick_fill":[{"value":false,"timestamp":42}]})"}) {
        std::ofstream(vault) << bad;
        CHECK_THROWS(card.confirm(files.dir, 42, verify));
        CHECK(bytes(intent) == "{}");
        CHECK(bytes(vault) == bad);
    }
    CHECK(card.state() == CheckState::Abstained);
    CHECK(runs == 0);
}

// Independent desktop documents exercise the same flow on one worker and
// four concurrent workers. Compare the committed bytes, badge order, chip
// dispatch, Undo and both JSON stores, excluding paths and wall clocks.
std::string replay() {
    Board board;
    QuietCanvas canvas;
    const auto index = canvas_index();
    std::string output;
    if (!canvas.request(CanvasSurface::CommandBar, true) ||
        !dispatch_chip(index, sheet, [&](const auto& target) { output += target.pcb_3d.label(); }))
        throw std::runtime_error("No probe");
    GhostCarousel carousel(board.doc, plans(), measure, board.native());
    if (!carousel.toggle(1, false)) throw std::runtime_error(carousel.current().review ? carousel.current().review->refusal() : "No review");
    for (const auto& c : carousel.candidates()) output += c.plan.title + std::to_string(c.badges.via_delta);
    if (!carousel.apply()) throw std::runtime_error("No commit");
    output += board.doc.snapshot().design->board;
    if (!carousel.undo()) throw std::runtime_error("No undo");
    output += board.doc.snapshot().design->board;
    QuickFillCard card(power());
    if (!card.enter(0, "20mΩ") || !card.enter(1, "1A") ||
        !card.confirm(board.dir, 42, within_budget) || card.state() != CheckState::Verified)
        throw std::runtime_error("No verification");
    return kr::input_sha256(output + bytes(board.dir / ".hrintent.json") + bytes(board.dir / ".hrvault"));
}

TEST_CASE("One and four workers reproduce the same offline interaction", "[phase_da][922][923][924]") {
    const auto serial = replay();
    std::vector<std::future<std::string>> workers;
    for (int i = 0; i < 4; ++i) workers.push_back(std::async(std::launch::async, replay));
    for (auto& worker : workers) CHECK(worker.get() == serial);
}
} // namespace
