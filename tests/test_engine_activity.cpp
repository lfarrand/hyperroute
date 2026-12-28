// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <limits>
#include <set>
#include <sstream>
#include <thread>

#include "fixtures.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"

#include "kr/copper_density.hpp"
#include "kr/engine_activity.hpp"

using namespace kr::activity;

namespace {
constexpr Job job{12, 34};
constexpr Region box{-1, 0, 2, 3};
const std::string manifest(64, 'a');
const Selection net{34, manifest, Subject::net, "GND", Field::vias};
const Selection part{34, manifest, Subject::footprint, "U1", Field::pads};
const Profile remote{"https://example.org/chat", "review", false};

std::string evidence(std::string fields, std::string mode = "net") {
    return R"({"schema":"hyperroute-design-query","schema_version":1,"operation":"read_pcb",)"
           R"("status":"ok","input_manifest_sha256":")" + manifest + R"(","mode":")" + mode + "\"," + fields + "}";
}

const auto counts = evidence(R"("resolved_from":"GND","net":"GND","via_count":0,"track_count":4,"arc_count":1,"pad_count":7,
                               "board":"private","input_files":[{"name":"secret"}])");

struct Guard : ServiceGuard {
    unsigned calls = 0;
    bool approve = false;
    std::optional<Profile> received;
    std::string fields;
    bool request(const Profile& destination, const std::string& message) override {
        ++calls;
        if (approve) {
            received = destination;
            fields = message;
        }
        return approve;
    }
};
}  // namespace

TEST_CASE("A paused display gets only the last frame for its job", "[activity]") {
    Channel channel(job);
    REQUIRE(channel.display(job).count == 0);
    Activity a{box, Phase::routing, 1};
    for (unsigned i = 1; i <= 100000; ++i) {
        a.region.right = i;
        if (!channel.try_publish({&a, 1})) FAIL("The engine could not replace a pending frame.");
    }
    CHECK(channel.display({13, 34}).count == 0);
    CHECK(channel.display({12, 35}).count == 0);
    const auto frame = channel.display(job);
    REQUIRE(frame.count == 1);
    CHECK(frame.job == job);
    CHECK(frame.regions[0].region.right == 100000);
    CHECK(channel.display(job).count == 1);
    CHECK(channel.try_publish({}));
    CHECK(channel.display(job).count == 0);
    REQUIRE(channel.try_publish({&a, 1}));
    CHECK(channel.display(job).count == 1);
    REQUIRE(channel.try_publish({&a, 1}));
    SECTION("Finish") { channel.finish(); }
    SECTION("Cancel") { channel.cancel(); }
    SECTION("The engine returns") { Channel::Lifetime lifetime(channel); }
    CHECK(channel.display(job).count == 0);
    CHECK_FALSE(channel.try_publish({&a, 1}));
}

TEST_CASE("A refresh cannot mix regions from different frames", "[activity]") {
    Channel channel(job);
    std::atomic<bool> done{false};
    std::thread writer([&] {
        for (unsigned i = 1; i <= 30000; ++i) {
            Activity pair[] = {{box, Phase::parallel_workers, i}, {box, Phase::routing, i}};
            channel.try_publish(pair);
        }
        done.store(true);
    });
    bool consistent = true;
    unsigned last = 0;
    do {
        const auto frame = channel.display(job);
        if (frame.count == 0) continue;
        consistent &= frame.count == 2 && frame.regions[0].workers >= last &&
                      frame.regions[0].workers == frame.regions[1].workers;
        last = frame.regions[0].workers;
    } while (!done.load());
    writer.join();
    CHECK(consistent);
    CHECK(channel.display(job).regions[0].workers == 30000);
}

TEST_CASE("The chips identify all phases and show the worker count", "[activity]") {
    Channel channel(job);
    std::array<Activity, 33> items{};
    std::set<unsigned> colors;
    for (auto phase : {Phase::routing, Phase::placement, Phase::negotiation, Phase::parallel_workers}) {
        auto& item = items[colors.size()];
        item = {box, phase, 6};
        const auto chip = status_chip(item);
        REQUIRE_FALSE(chip.label.empty());
        CHECK(chip.workers == 6);
        colors.insert(chip.rgb);
    }
    CHECK(colors.size() == 4);
    REQUIRE(channel.try_publish(std::span(items).first(32)));
    CHECK_FALSE(channel.try_publish(items));
    items[0].region.bottom = -1;
    CHECK_FALSE(channel.try_publish(std::span(items).first(1)));
    items[0].region.left = std::numeric_limits<double>::quiet_NaN();
    CHECK_FALSE(channel.try_publish(std::span(items).first(1)));
    items[0] = {box, static_cast<Phase>(99), 1};
    CHECK_FALSE(channel.try_publish(std::span(items).first(1)));
    CHECK(channel.display(job).count == 32);
}

TEST_CASE("Ask about selection reads only the selected count and needs no network", "[activity]") {
    Inspector ui;
    Guard guard;
    CHECK_FALSE(ui.assistant_enabled());
    const std::vector<std::string> args{"-B", "tools/design_query_mcp.py", "--project=project A", "read_pcb",
                                        "--net=GND", "--limit", "16"};
    CHECK(ui.query(net, 34, "project A") == args);
    REQUIRE(ui.accept(net, counts));
    CHECK(ui.answer(net) == "net=GND\nvia_count=0");
    CHECK_FALSE(ui.answer(part));
    CHECK_FALSE(ui.preview(net, remote));
    const ServicePreview expected{34, remote, "net=GND\nvia_count=0"};
    CHECK_FALSE(ui.submit(net, remote, expected, guard));
    CHECK(guard.calls == 0);
    ui.set_assistant(true);
    REQUIRE(ui.preview(net, remote) == expected);
    CHECK_FALSE(ui.submit(part, remote, expected, guard));
    CHECK_FALSE(ui.submit(net, remote, {34, remote, "other"}, guard));
    auto changed = remote;
    changed.url += "/new";
    CHECK_FALSE(ui.submit(net, changed, expected, guard));
    CHECK(guard.calls == 0);
    CHECK_FALSE(ui.submit(net, remote, expected, guard));
    CHECK_FALSE(guard.received);
    guard.approve = true;
    CHECK(ui.submit(net, remote, expected, guard));
    CHECK(guard.received == remote);
    CHECK(guard.fields == expected.message);
    CHECK(guard.calls == 2);
    const Profile local{"http://127.0.0.1:9000", "local", true};
    REQUIRE(ui.preview(net, local));
    CHECK(ui.preview(net, local)->destination == local);
    CHECK_FALSE(ui.preview(net, {"http://example.org", "bad", false}));
    CHECK_FALSE(ui.preview(net, {"http://127.0.0.1.example.org", "bad", true}));
    CHECK_FALSE(ui.preview(net, {"https://user@example.org", "bad", false}));
    auto next = net;
    ++next.revision;
    REQUIRE_FALSE(ui.query(next, 35, ".").empty());
    REQUIRE(ui.accept(next, counts));
    CHECK_FALSE(ui.submit(next, remote, expected, guard));
    ui.set_assistant(false);
    CHECK_FALSE(ui.submit(net, remote, expected, guard));
    CHECK(guard.calls == 2);
}

TEST_CASE("The inspector rejects a stale selection and invalid evidence", "[activity]") {
    Inspector ui;
    CHECK(ui.query(net, 35, ".").empty());
    auto stale = net;
    stale.revision++;
    REQUIRE_FALSE(ui.query(net, 34, ".").empty());
    CHECK_FALSE(ui.accept(stale, counts));
    REQUIRE(ui.accept(net, counts));
    CHECK_FALSE(ui.answer(stale));
    CHECK_FALSE(ui.accept(net, counts));
    for (const auto& invalid : {std::string("["), std::string(65537, ' '), evidence(R"("net":"N","via_count":2)"),
                                evidence(R"("resolved_from":"GND","net":"GND","via_count":-1)"), evidence(R"("resolved_from":"GND","net":"GND","via_count":1.1)"),
                                evidence(R"("resolved_from":"GND","net":"GND")"), evidence(R"("resolved_from":"GND","net":"GND","via_count":0)", "ref")}) {
        REQUIRE_FALSE(ui.query(net, 34, ".").empty());
        CHECK_FALSE(ui.accept(net, invalid));
        CHECK_FALSE(ui.answer(net));
    }
    stale.manifest.assign(64, 'b');
    REQUIRE_FALSE(ui.query(stale, 35, ".").empty());
    CHECK_FALSE(ui.accept(stale, counts));
    stale.manifest = "missing";
    CHECK(ui.query(stale, 35, ".").empty());
    auto bad = net;
    bad.name = "A\nB";
    CHECK(ui.query(bad, 34, ".").empty());
    bad.name.assign(129, 'a');
    CHECK(ui.query(bad, 34, ".").empty());
    bad = net;
    bad.field = static_cast<Field>(99);
    CHECK(ui.query(bad, 34, ".").empty());
    for (auto field : {Field::arcs, Field::tracks, Field::pads}) {
        auto selected = net;
        selected.field = field;
        REQUIRE_FALSE(ui.query(selected, 34, ".").empty());
        REQUIRE(ui.accept(selected, counts));
        CHECK_FALSE(ui.answer(net));
    }
}

TEST_CASE("One footprint must match the reference", "[activity]") {
    Inspector ui;
    for (const auto& rows : {R"([])", R"([{},{}])", R"([{"ref":"U2","pad_count":9}])"}) {
        REQUIRE_FALSE(ui.query(part, 34, ".").empty());
        CHECK_FALSE(ui.accept(part, evidence(std::string("\"footprints\":") + rows, "ref")));
    }
    const auto args = ui.query(part, 34, ".");
    REQUIRE(args.size() == 7);
    CHECK(args[4] == "--ref=U1");
    REQUIRE(ui.accept(part, evidence(R"("footprints":[{"ref":"U1","pad_count":42}])", "ref")));
    CHECK(ui.answer(part) == "ref=U1\npad_count=42");
}

TEST_CASE("Density retains the audit values and identifies both zoom targets", "[activity]") {
    kr::CopperDensity audit;
    audit.x_um = -2000;
    audit.y_um = 100;
    audit.columns = audit.rows = 2;
    audit.board_mm2 = {0, 25, 25, 7};
    kr::DensityLayer layer;
    layer.name = "B.Cu";
    layer.cells.resize(4);
    layer.cells[3] = {0.32123456789, true, false};
    audit.layers.push_back(layer);
    auto lookup = [&] { return density_cell(audit, 34, 34, "B.Cu", 1, 1); };
    auto cell = lookup();
    REQUIRE(cell.result);
    const auto& value = *cell.result;
    CHECK(value.layer == "B.Cu");
    CHECK(value.row == 1);
    CHECK(value.column == 1);
    CHECK(value.fraction == layer.cells[3].fraction);
    CHECK(value.board_mm2 == 7);
    CHECK(value.outside);
    CHECK_FALSE(value.pair_outside);
    Location pcb{}, other{};
    CHECK_FALSE(value.zoom(35, pcb, other));
    CHECK(pcb.revision == 0);
    REQUIRE(value.zoom(34, pcb, other));
    CHECK(pcb == other);
    CHECK(pcb == Location{34, {3000, 5100, 8000, 10100}});
    CHECK_FALSE(density_cell(audit, 34, 35, "B.Cu", 1, 1).result);
    CHECK_FALSE(density_cell(audit, 34, 34, "B.Cu", 0, 0).result);
    CHECK_FALSE(density_cell(audit, 34, 34, "F.Cu", 1, 1).result);
    CHECK_FALSE(density_cell(audit, 34, 34, "B.Cu", -1, 1).result);
    CHECK_FALSE(density_cell(audit, 34, 34, "B.Cu", 1, 2).result);
    audit.layers.front().cells[3].fraction = 1.1;
    CHECK_FALSE(lookup().result);
    audit.board_mm2.pop_back();
    CHECK_FALSE(lookup().result);
    audit.issue = "Refill the zones.";
    CHECK(lookup().issue == audit.issue);
}

TEST_CASE("A real audit gives the exact fraction for each copper layer", "[activity]") {
    const auto board = kr::read_kicad_pcb(R"((kicad_pcb (version 20241229)
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
      (gr_rect (start -2 1) (end 5 6) (layer "Edge.Cuts"))
      (zone (net "G") (layer "F.Cu") (fill yes)
        (polygon (pts (xy -2 1) (xy 5 1) (xy 5 6) (xy -2 6)))
        (filled_polygon (pts (xy -2 1) (xy 0.5 1) (xy 0.5 6) (xy -2 6))))))");
    const auto audit = kr::audit_copper_density(board);
    REQUIRE(audit.issue.empty());
    REQUIRE(audit.layers.size() == 2);
    for (const auto& layer : audit.layers) {
        const auto cell = density_cell(audit, 34, 34, layer.name, 0, 0);
        REQUIRE(cell.result);
        CHECK(cell.result->fraction == layer.cells.at(0).fraction);
        CHECK(cell.result->fraction == (layer.name == "F.Cu" ? 0.5 : 0.0));
    }
}

TEST_CASE("A paused display does not change route bytes or expansions", "[activity]") {
    auto board = kr::read_dsn(krtest::make_dsn(krtest::reverse_conflict_board(4000)));
    kr::RouterOptions options;
    options.grid_um = 50;
    options.edge_clearance_um = 300;
    options.max_iterations = 2;
    options.repair_rounds = 0;
    const auto baseline = kr::route_board(board, options);
    Channel channel(job);
    options.progress = [&](const kr::Progress& progress) {
        const Activity a{{0, 0, 40000, 14000},
                         progress.phase == "negotiate" ? Phase::negotiation : Phase::routing, 1};
        channel.try_publish({&a, 1});
    };
    const auto observed = [&] {
        Channel::Lifetime lifetime(channel);
        auto result = kr::route_board(board, options);
        CHECK(channel.display(job).count == 1);
        return result;
    }();
    CHECK(channel.display(job).count == 0);
    CHECK(observed.expansions == baseline.expansions);
    CHECK(kr::verify_routes(board, observed, options).empty());
    for (std::size_t i = 0; i < observed.nets.size(); ++i)
        if (observed.nets[i].complete())
            CHECK(krtest::copper_connected(board, observed, static_cast<int>(i)));
    std::ostringstream before, after;
    kr::write_ses(before, board, baseline, "activity", "demo.dsn");
    kr::write_ses(after, board, observed, "activity", "demo.dsn");
    CHECK(before.str() == after.str());
}
