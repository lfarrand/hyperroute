// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/cli_tui.hpp"
#include "kr/live_stall_replay.hpp"
#include "kr/ses_writer.hpp"
#include "kr/srj_io.hpp"
#include "route_checks.hpp"
#include "strict_json.hpp"
#include <catch2/catch_test_macros.hpp>
#include <sstream>
#include <thread>

using namespace kr;

namespace {
const std::string sample = R"srj({
  "bounds":{"minX":-8.375,"minY":2.125,"maxX":15.875,"maxY":17.0625},
  "layerCount":4,"minTraceWidth":0.15,"nominalTraceWidth":0.18,
  "minViaDiameter":0.6,"minViaHoleDiameter":0.3,
  "defaultObstacleMargin":0.125,"minBoardEdgeClearance":0.3,
  "metadata":{"text":"preserve ] and {","large":9007199254740993},
  "connections":[{"name":"N\"1","id":"bus:A","nominalTraceWidth":0.2,"clearance":0.16,
    "pointsToConnect":[{"x":-5.175,"y":4.5,"layer":"top","pointId":"a"},
      {"x":3.25,"y":8.375,"layer":"inner2","pointId":"b"},
      {"x":12.25,"y":14.125,"layer":"bottom","pointId":"c"}]}],
  "obstacles":[{"type":"rect","id":"o1","layers":["top","inner1"],"center":{"x":-5.175,"y":4.5},
    "width":0.6,"height":0.5,"connectedTo":["bus:A"]},
    {"type":"rect","layers":["bottom"],"center":{"x":1,"y":10},"width":1,"height":1,"connectedTo":[]}]
})srj";

std::string replace_one(std::string s, std::string_view before, std::string_view after) {
    return s.replace(s.find(before), before.size(), after);
}

RouteEvent verdict(int seq, AttemptOutcome outcome = AttemptOutcome::Failed) {
    RouteEvent e;
    e.kind = RouteEventKind::Verdict;
    e.outcome = outcome;
    e.seq = seq;
    return e;
}

std::vector<PassageCell> window() {
    return {{{0, 1, 0}, 500, 500, {1, 2}}, {{1, 2, 0}, 300, 80, {0, 3}},
            {{1, 0, 0}, 190, 200, {0, 3}}, {{2, 1, 0}, 500, 500, {1, 2}}};
}
}  // namespace

TEST_CASE("Independent widest paths can take different passages") {
    auto cells = window();
    auto p = probe_passage(cells, 0, 3, 200, 10);
    CHECK(p.status == ProbeStatus::Measured);
    CHECK(p.widest_gap_fixed_only_nm == 300);
    CHECK(p.widest_gap_all_copper_nm == 190);
    CHECK(p.fixed_site == cells[1].site);
    CHECK(p.all_site == cells[2].site);
    CHECK(p.cause == BlockerCause::ContestedCopper);
    CHECK(probe_passage(cells, 0, 3, 301, 10).cause == BlockerCause::FixedGap);
    CHECK(probe_passage(cells, 0, 3, 190, 10).cause == BlockerCause::FitsLocally);
    CHECK(probe_passage(cells, 0, 3, 200, 5) == PassageProbe{});
    CHECK(probe_passage(cells, 0, 3, 200, 10, true) == PassageProbe{});
    cells[0].neighbours.clear();
    CHECK(probe_passage(cells, 0, 3, 200, 10).status == ProbeStatus::Unknown);
    cells[0].neighbours = {100};
    CHECK(probe_passage(cells, 0, 3, 200, 10).status == ProbeStatus::Unknown);
    cells[0].fixed_nm = -1;
    CHECK(probe_passage(cells, 0, 3, 200, 10).status == ProbeStatus::Unknown);
}

TEST_CASE("Stall counts only consecutive failed verdicts and freezes the viewer alone") {
    REQUIRE_THROWS_AS(StallFreeze(0, 1), std::invalid_argument);
    StallFreeze view(2, 4);
    view.receive(verdict(1));
    view.receive(verdict(2, AttemptOutcome::BudgetExhausted));
    view.receive(verdict(3));
    CHECK_FALSE(view.frozen());
    view.receive(verdict(4, AttemptOutcome::Improved));
    view.receive(verdict(5));
    auto rejected = verdict(6);
    rejected.kind = RouteEventKind::RejectedPath;
    view.receive(rejected);
    CHECK_FALSE(view.frozen());
    view.receive(verdict(7));
    REQUIRE(view.frozen());
    REQUIRE(view.rejected_path());
    CHECK(*view.rejected_path() == rejected);
    view.receive(verdict(8, AttemptOutcome::Success));
    CHECK(view.display().seq == 7);
    CHECK(view.single_step());
    CHECK_FALSE(view.single_step());
    CHECK(view.seek(6));
    CHECK(view.display() == rejected);
    CHECK_FALSE(view.seek(1));
    CHECK_FALSE(view.dismiss_and_catch_up());
    CHECK(view.display().seq == 8);
    view.receive(verdict(9));
    CHECK_FALSE(view.frozen());
    CHECK(view.display().seq == 9);
    CHECK_THROWS_AS(view.receive(verdict(9)), std::invalid_argument);
}

TEST_CASE("Ring overflow and reconnect expose the exact last missing sequence") {
    StallFreeze view(1, 2);
    for (int i = 1; i <= 6; ++i) view.receive(verdict(i));
    CHECK(view.display().seq == 1);
    REQUIRE(view.last_gap());
    CHECK(view.last_gap()->seq == 4);
    CHECK(view.single_step());
    CHECK(view.display().kind == RouteEventKind::OverflowResync);
    CHECK(view.single_step());
    CHECK(view.display().seq == 5);
    REQUIRE(view.dismiss_and_catch_up()->seq == 4);
    CHECK(view.display().seq == 6);
    view.receive(verdict(10));
    REQUIRE(view.last_gap());
    CHECK(view.last_gap()->seq == 9);
    view.receive(verdict(11));
    CHECK(view.dismiss_and_catch_up()->seq == 9);
    CHECK(view.display().seq == 11);
}

TEST_CASE("Full producer queue never waits and exposes interior and terminal drops") {
    CHECK_THROWS_AS(RouteEventQueue(0), std::invalid_argument);
    RouteEventQueue queue(1);
    CHECK_FALSE(queue.poll());
    CHECK(queue.publish({}));
    CHECK_FALSE(queue.publish({}));
    CHECK(queue.poll()->seq == 1);
    CHECK(queue.publish({}));
    auto gap = queue.poll();
    REQUIRE(gap);
    CHECK(gap->seq == 2);
    CHECK(gap->kind == RouteEventKind::OverflowResync);
    CHECK_FALSE(queue.publish({}));
    CHECK(queue.poll()->seq == 3);
    CHECK(queue.poll()->seq == 4);
    CHECK_FALSE(queue.poll());
}

TEST_CASE("Concurrent consumer sees every sequence or an explicit overflow") {
    RouteEventQueue queue(7);
    std::jthread producer([&] {
        for (int i = 1; i <= 10000; ++i) queue.publish(verdict(i));
    });
    std::int64_t last = 0;
    bool valid = true;
    while (last < 10000) {
        auto e = queue.poll();
        if (!e) continue;
        valid &= e->seq > last && (e->seq == last + 1 || e->kind == RouteEventKind::OverflowResync);
        last = e->seq;
    }
    CHECK(valid);
    CHECK(last == 10000);
}

TEST_CASE("Heat is bounded and normalized independently by work, never time") {
    REQUIRE_THROWS_AS(HeatGrid(129, 1), std::invalid_argument);
    REQUIRE_THROWS_AS(HeatGrid(1, 0), std::invalid_argument);
    HeatGrid heat(2, 2);
    CHECK(heat.normalized(true) == std::vector<int>{0, 0, 0, 0});
    heat.add_cell(400, 0, 401, 501, 4, 2);
    CHECK_THROWS_AS(heat.add_cell(0, 0, 0, 0, 1, 1), std::invalid_argument);
    heat.add(0, 1, 1, 6);
    heat.add(0, 1, 0, 2);
    CHECK(heat.normalized(false) == std::vector<int>{0, 255, 128, 0});
    CHECK(heat.normalized(true) == std::vector<int>{0, 128, 255, 0});
    CHECK_THROWS_AS(heat.add(2, 0, 1, 1), std::invalid_argument);
    CHECK_THROWS_AS(heat.add(0, 0, -1, 1), std::invalid_argument);
    heat.add(1, 0, INT64_MAX, 0);
    CHECK(heat.counts(false)[1] == INT64_MAX);
}

TEST_CASE("Offline playback equals live, including heat, paths, gaps and frame seeks") {
    CHECK(read_replay("").events.empty());
    CHECK_FALSE(read_replay("").truncated);
    for (bool compress : {false, true}) {
        std::vector<RouteEvent> events;
        std::string bytes;
        StallFreeze live(4, 10), offline(4, 10);
        for (int i = 0; i < 6; ++i) {
            RouteEvent e;
            e.seq = i == 5 ? 9 : i + 1;
            e.kind = static_cast<RouteEventKind>(i);
            e.net = 2;
            e.pass = 5;
            e.attempt = 12;
            e.expansions = 9007199254740993LL;
            if (i == 1 || i == 2) {
                e.probe = probe_passage(window(), 0, 3, 200, 10);
                e.path = {{-400, 1, 3}, {40, 20, 3}};
            }
            if (i == 3) {
                e.heat.emplace(128, 128);
                e.heat->add(127, 3, INT64_MAX, 26);
            }
            if (i == 4) e.outcome = AttemptOutcome::Failed;
            live.receive(e);
            events.push_back(e);
            bytes += replay_frame(e, compress);
        }
#ifdef KR_HAS_ZSTD
        CHECK(bytes.front() == (compress ? '\x28' : '{'));
#else
        CHECK(bytes.front() == '{');
#endif
        auto log = read_replay(bytes);
        REQUIRE_FALSE(log.invalid);
        CHECK_FALSE(log.truncated);
        REQUIRE(log.events == events);
        for (const auto& e : log.events) offline.receive(e);
        CHECK(offline.display() == live.display());
        CHECK(offline.last_gap() == live.last_gap());
        for (std::size_t i = 0; i < events.size(); ++i) {
            auto frame = read_replay(bytes.substr(log.offsets.at(i)));
            REQUIRE_FALSE(frame.events.empty());
            CHECK(frame.events.front() == events[i]);
            CHECK(offline.seek(events[i].seq));
            CHECK(offline.display() == events[i]);
        }
#ifdef KR_HAS_ZSTD
        if (compress) {
            auto corrupt = bytes;
            corrupt.back() ^= 1;
            auto damaged = read_replay(corrupt);
            CHECK(damaged.invalid);
            CHECK(damaged.events.size() == 5);
            for (std::size_t n = 1; n < log.offsets.at(1); ++n) {
                auto cut = read_replay(bytes.substr(0, n));
                REQUIRE(cut.truncated);
                REQUIRE(cut.events.empty());
            }
        }
#endif
        bytes.pop_back();
        auto short_log = read_replay(bytes);
        CHECK(short_log.truncated);
        CHECK(short_log.events.size() == 5);
    }
}

TEST_CASE("Replay refuses malformed or regressing records without inventing a frame") {
    auto line = replay_frame(verdict(1), false);
    CHECK(read_replay(line + line).invalid);
    CHECK(read_replay(line + replay_frame(verdict(3), false)).invalid);
    CHECK(read_replay("null\n").invalid);
    CHECK(read_replay("{bad}\n").invalid);
    CHECK(read_replay("{}\n").invalid);
    CHECK(read_replay(replace_one(line, "\"net\":-1", "\"net\":1.1")).invalid);
    CHECK(read_replay(replace_one(line, "\"net\":-1", "\"net\":2147483648")).invalid);
    CHECK(read_replay(replace_one(line, "\"cause\":0", "\"cause\":1")).invalid);
    CHECK(read_replay(replace_one(line, "\"outcome\":1", "\"outcome\":9")).invalid);
    auto incomplete = verdict(1);
    incomplete.probe.widest_gap_all_copper_nm = 10;
    CHECK_THROWS_AS(replay_frame(incomplete), std::invalid_argument);
    CHECK_THROWS_AS(replay_frame({}), std::invalid_argument);
}

TEST_CASE("TUI keyboard navigation, validation, scoped inheritance and explicit defaults") {
    CliTui ui;
    auto initial = ui.selected();
    CHECK_FALSE(initial.empty());
    ui.key(TuiKey::Down);
    CHECK(ui.selected() != initial);
    ui.key(TuiKey::Up);
    CHECK(ui.selected() == initial);
    ui.key(TuiKey::Slash);
    ui.key(TuiKey::Text, "--threads\xc3\xa9");
    ui.key(TuiKey::Backspace);
    CHECK(ui.render().find("/--threads") != std::string::npos);
    ui.key(TuiKey::Enter);
    REQUIRE(ui.selected() == "threads");
    CHECK_FALSE(ui.provenance("threads"));
    ui.key(TuiKey::Enter);
    ui.key(TuiKey::Text, "1025");
    ui.key(TuiKey::Enter);
    CHECK_FALSE(ui.error().empty());
    CHECK(ui.render().find("! Invalid") != std::string::npos);
    ui.key(TuiKey::Esc);
    ui.key(TuiKey::Enter);
    ui.key(TuiKey::Text, "002");
    ui.key(TuiKey::Enter);
    CHECK(ui.provenance("threads") == TuiScope::Global);
    ui.key(TuiKey::Tab);
    ui.key(TuiKey::Enter);
    ui.key(TuiKey::Text, "4");
    ui.key(TuiKey::Enter);
    CHECK(ui.provenance("threads") == TuiScope::Project);
    ui.key(TuiKey::Tab);
    ui.key(TuiKey::Enter);
    ui.key(TuiKey::Text, "0");
    ui.key(TuiKey::Enter);
    CHECK(ui.provenance("threads") == TuiScope::File);
    CHECK(ui.render().find("--threads = 0 [File]") != std::string::npos);
    CHECK(ui.effective().value("threads").int_val == 0);
    CHECK(ui.serialize() == "{\"Global\":{\"threads\":\"2\"},\"Project\":{\"threads\":\"4\"},\"File\":{\"threads\":\"0\"}}\n");
    CHECK_FALSE(ui.set(TuiScope::File, "threads", "1x"));
    CHECK_FALSE(ui.set(TuiScope::File, "threads", "-1"));
    CHECK(ui.effective().value("threads").int_val == 0);
    ui.reset(TuiScope::File, "threads");
    CHECK(ui.effective().value("threads").int_val == 4);
    ui.reset(TuiScope::Project, "threads");
    CHECK(ui.effective().value("threads").int_val == 2);
    ui.search("zxyzzy-missing");
    CHECK(ui.selected().empty());
    ui.key(TuiKey::Esc);
    CHECK(ui.selected() == initial);
}

TEST_CASE("TUI uses the catalog types, escaping and CLI argument generation") {
    CliTui ui;
    auto scope = TuiScope::Project;
    CHECK_FALSE(ui.set(scope, "imaginary", "1"));
    CHECK_FALSE(ui.set(scope, "live", "yes"));
    CHECK(ui.set(scope, "live", "true"));
    CHECK(ui.set(scope, "incremental", "auto"));
    CHECK(ui.set(scope, "incremental", "false"));
    CHECK_FALSE(ui.set(scope, "max_scratch_mb", "nan"));
    CHECK(ui.set(scope, "max_scratch_mb", "12.50"));
    CHECK_FALSE(ui.set(scope, "doctor", "unknown"));
    CHECK(ui.set(scope, "doctor", gui_find_option("doctor")->choices.back()));
    CHECK(ui.set(scope, "only_nets", "A \"B C\""));
    CHECK_FALSE(ui.set(scope, "only_nets", "   "));
    CHECK_FALSE(ui.set(scope, "input", "a\nb"));
    ui.search("--input");
    ui.key(TuiKey::Enter);
    ui.key(TuiKey::Slash);
    ui.key(TuiKey::Text, "a\"b\\c");
    ui.key(TuiKey::Enter);
    REQUIRE(ui.error().empty());
    CHECK(ui.serialize().find("a\\\"b\\\\c") != std::string::npos);
    auto state = ui.effective();
    CHECK(state.value("max_scratch_mb").double_val == 12.5);
    CHECK(state.value("only_nets").list_val == std::vector<std::string>{"A", "B C"});
    CHECK_FALSE(gui_build_cli_args(state).empty());
    CHECK(ui.set(scope, "ai_npus", "true"));
    CHECK(gui_has_validation_errors(ui.validate()));
    for (const auto& id : {"threads", "incremental", "max_scratch_mb", "live", "input"}) {
        CliTui defaults;
        defaults.search(gui_find_option(id)->flag);
        CHECK(defaults.render().find("[Default]") != std::string::npos);
    }
}

TEST_CASE("Plain and ANSI job views update in pid order without terminal injection") {
    CliTui ui;
    ui.update({9, "B", "done", 4, 4, 300});
    ui.update({2, "A\x1b", "route", 2, 4, 100});
    ui.update({2, "A\x1b", "route", 3, 4, 105});
    std::string plain = ui.render(false, 0);
    CHECK(plain.ends_with("2 A? route 3/4 105\n9 B done 4/4 300\n"));
    CHECK(plain.find('\x1b') == std::string::npos);
    CHECK(ui.render(true, 0) == "\x1b[H\x1b[2J" + plain);
    ui.remove(2);
    CHECK(ui.render().find("A? route") == std::string::npos);
}

TEST_CASE("SRJ preserves the physical frame, layer stack, rules, terminals and ownership") {
    auto p = parse_srj(sample);
    const auto& b = p.board;
    CHECK(b.layers.size() == 4);
    CHECK(b.layer_index("inner2") == 2);
    CHECK(b.boundaries[0][0].x == -8375);
    CHECK(b.boundaries[0][0].y == 2125);
    CHECK(b.boundaries[0][2].y == 17062.5);
    CHECK(b.nets.at(0).name == "N\"1");
    CHECK(b.nets[0].width == 200);
    CHECK(b.nets[0].min_width == 150);
    CHECK(b.nets[0].clearance == 160);
    CHECK(p.options.edge_clearance_um == 300);
    CHECK(b.default_clearance == 125);
    CHECK(b.pads.size() == 3);
    CHECK(b.pads[0].pos.x == -5175);
    CHECK(b.pads[1].on_layer(2));
    CHECK(b.pads[2].on_layer(3));
    CHECK(b.vias.at(0).drill == 300);
    CHECK(b.keepouts.size() == 3);
    CHECK(b.keepouts[0].allowed_net == 0);
    CHECK(b.keepouts[1].allowed_net == 0);
    CHECK(b.keepouts[2].allowed_net == -1);
    auto aliases = replace_one(replace_one(sample, "minViaDiameter", "minViaPadDiameter"),
                               "defaultObstacleMargin", "clearance");
    CHECK(parse_srj(aliases).board.vias[0].diameter == 600);
}

TEST_CASE("SRJ rejects unsupported or ambiguous inputs with counted exclusions") {
    auto bad = replace_one(replace_one(sample, "\"rect\"", "\"circle\""), "\"rect\"", "\"oval\"");
    try {
        parse_srj(bad);
        FAIL("unsupported obstacles accepted");
    } catch (const SrjError& e) {
        CHECK(e.unsupported_exclusions == 2);
    }
    auto duplicates = replace_one(sample, "\"connections\":[", R"json("connections":[
        {"name":"B","id":"bus:A","pointsToConnect":[{"x":1,"y":4,"layer":"top"},{"x":2,"y":5,"layer":"top"}]},)json");
    CHECK_THROWS_AS(parse_srj(duplicates), SrjError);
    CHECK_THROWS_AS(parse_srj("{\"a\":1,\"a\":2}"), SrjError);
    for (auto [before, after] : std::vector<std::pair<std::string, std::string>>{
            {"\"defaultObstacleMargin\":0.125,", ""}, {"\"minTraceWidth\":0.15,", ""},
            {"\"layerCount\":4,", ""}, {"\"layer\":\"top\",", ""}, {"\"pointId\":\"b\"", "\"pointId\":\"a\""},
            {"\"inner2\"", "\"inner4\""}, {"\"minViaHoleDiameter\":0.3", "\"minViaHoleDiameter\":0.7"},
            {"\"connectedTo\":[]", "\"connectedTo\":[\"no-net\"]"}, {"\"connectedTo\":[]", "\"connectedTo\":[\"bus:A\",\"B\"]"},
            {"\"width\":1", "\"rotation\":45,\"width\":1"}, {"\"width\":1", "\"width\":0"},
            {"\"minX\":-8.375", "\"minX\":0"}, {"\"layers\":[\"bottom\"]", "\"layers\":[]"},
            {"\"layerCount\":4", "\"layerCount\":4.5"}, {"\"name\":\"N\\\"1\"", "\"name\":\"\""},
            {"\"obstacles\":[", "\"obstacles\":[null,"}, {"\"minTraceWidth\":0.15", "\"minTraceWidth\":0.25"}}) {
        CAPTURE(before, after);
        CHECK_THROWS_AS(parse_srj(replace_one(sample, before, after)), SrjError);
    }
}

TEST_CASE("Routed SRJ round trip retains wire geometry and via spans and connects all terminals") {
    auto p = parse_srj(sample);
    p.options.threads = 1;
    auto result = route_board(p.board, p.options);
    REQUIRE(result.connections_routed == 2);
    REQUIRE(verify_routes(p.board, result, p.options).empty());
    REQUIRE(krtest::copper_connected(p.board, result, 0));
    auto text = export_srj_traces(p, result);
    CHECK(text.starts_with(sample.substr(0, sample.size() - 1)));
    CHECK(text.find("\"connection_id\":\"bus:A\"") != std::string::npos);
    auto imported = parse_srj(text);
    const auto& board = imported.board;
    RouteResult kept;
    kept.nets.resize(1);
    REQUIRE(krtest::copper_connected(board, kept, 0, true));
    const auto& net = result.nets.front();
    REQUIRE(board.fixed_wires.size() == net.wires.size());
    REQUIRE_FALSE(net.vias.empty());
    REQUIRE(board.fixed_vias.size() == net.vias.size());
    for (std::size_t i = 0; i < net.wires.size(); ++i) {
        auto& w = board.fixed_wires[i];
        CHECK(w.layer == net.wires[i].layer);
        CHECK(w.width == net.wires[i].width);
        REQUIRE(w.pts.size() == net.wires[i].pts.size());
        for (std::size_t j = 0; j < w.pts.size(); ++j)
            CHECK(norm(w.pts[j] - net.wires[i].pts[j]) < 0.001);
    }
    for (std::size_t i = 0; i < net.vias.size(); ++i)
        CHECK(norm(board.fixed_vias[i].pos - net.vias[i].pos) < 0.001);
    CHECK(srj_clear(imported, kept));
    CHECK_FALSE(srj_clear(imported, result));
    CHECK(export_srj_traces(imported, kept) == text);
    auto more = parse_srj(export_srj_traces(imported, result));
    CHECK(more.board.fixed_wires.size() == net.wires.size() * 2);
    CHECK(more.trace_ids.size() == 2 * (net.wires.size() + net.vias.size()));
    kept.fixed_wire_removed = {1};
    CHECK_THROWS_AS(export_srj_traces(imported, kept), SrjError);
    auto& first = result.nets.front().wires.front().pts;
    auto saved = first[0];
    first[0] = first[1];
    CHECK_THROWS_AS(export_srj_traces(p, result), SrjError);
    first[0] = {-99999, 0};
    CHECK_THROWS_AS(export_srj_traces(p, result), SrjError);
    first[0] = saved;
    result.nets.front().arcs.emplace_back();
    CHECK_THROWS_AS(export_srj_traces(p, result), SrjError);
    CHECK_THROWS_AS(export_srj_traces(p, {}), SrjError);
}

TEST_CASE("Existing traces require explicit wire widths, exact ids and supported geometry") {
    auto src = replace_one(sample, "\"layerCount\":4", R"json("layerCount":4,"traces":[
      {"type":"pcb_trace","pcb_trace_id":"t","connection_name":"bus:A","route":[
       {"x":1,"y":4,"route_type":"wire","layer":"top","width":0.2},
       {"x":2,"y":4,"route_type":"wire","layer":"top","width":0.2},
       {"x":2,"y":4,"route_type":"via","from_layer":"top","to_layer":"bottom"},
       {"x":2,"y":4,"route_type":"wire","layer":"bottom","width":0.2},
       {"x":2,"y":5,"route_type":"wire","layer":"bottom","width":0.2}]}])json");
    auto p = parse_srj(src);
    CHECK(p.board.fixed_wires.size() == 2);
    CHECK(p.board.fixed_vias.size() == 1);
    CHECK_THROWS_AS(parse_srj(replace_one(src, ",\"width\":0.2", "")), SrjError);
    CHECK_THROWS_AS(parse_srj(replace_one(src, "\"wire\"", "\"arc\"")), SrjError);
    CHECK_THROWS_AS(parse_srj(replace_one(src, "\"to_layer\":\"bottom\"", "\"to_layer\":\"inner1\"")), SrjError);
    CHECK_THROWS_AS(parse_srj(replace_one(src, "\"bus:A\"", "\"bus:A2\"")), SrjError);
    CHECK_THROWS_AS(parse_srj(replace_one(src, "\"x\":2,\"y\":4", "\"x\":3,\"y\":4")), SrjError);
}

TEST_CASE("Pass recording leaves route bytes and expansion counts unchanged across worker counts") {
    // Four independent nets keep the pool from being capped at one worker.
    auto p = parse_srj(replace_one(sample, "\"connections\":[", R"json("connections":[
        {"name":"B","pointsToConnect":[{"x":-5,"y":11,"layer":"top"},{"x":2,"y":11,"layer":"top"}]},
        {"name":"C","pointsToConnect":[{"x":-5,"y":12,"layer":"top"},{"x":2,"y":12,"layer":"top"}]},
        {"name":"D","pointsToConnect":[{"x":-5,"y":13,"layer":"top"},{"x":2,"y":13,"layer":"top"}]},)json"));
    std::string baseline;
    long long work = 0;
    for (int threads : {1, 4}) {
        for (bool recording : {false, true}) {
            RouteEventQueue queue(64);
            auto opt = p.options;
            opt.threads = threads;
            if (recording) opt.progress = [&](const Progress& progress) {
                RouteEvent e;
                e.kind = RouteEventKind::PassSnapshot;
                e.pass = progress.pass;
                e.expansions = progress.expansions;
                queue.publish(std::move(e));
            };
            const auto result = route_board(p.board, opt);
            CHECK(verify_routes(p.board, result, opt).empty());
            CHECK(result.workers == threads);
            for (int i = 0; i < 4; ++i) CHECK(krtest::copper_connected(p.board, result, i));
            std::string bytes;
            while (auto e = queue.poll()) bytes += replay_frame(*e);
            auto log = read_replay(bytes);
            CHECK_FALSE(log.invalid);
            CHECK(log.events.empty() == !recording);
            const auto traces = export_srj_traces(p, result);
            if (baseline.empty()) {
                baseline = traces;
                work = result.expansions;
            }
            CHECK(traces == baseline);
            CHECK(result.expansions == work);
        }
    }
}

TEST_CASE("SRJ checks the problem identity and rectangular outline", "[srj]") {
    auto source = replace_one(sample, "{", R"json({"id":"demo","problemId":"demo",
        "outline":[{"x":-8.375,"y":2.125},{"x":-8.375,"y":17.0625},
                   {"x":15.875,"y":17.0625},{"x":15.875,"y":2.125},{"x":-8.375,"y":2.125}],)json");
    CHECK(parse_srj(source).problem_id == "demo");
    CHECK_THROWS_AS(parse_srj(replace_one(source, "demo", "other")), SrjError);
    CHECK_THROWS_AS(parse_srj(replace_one(source, "demo", "")), SrjError);
    CHECK_THROWS_AS(parse_srj(replace_one(source, "-8.375", "-8.374")), SrjError);
    CHECK_THROWS_AS(parse_srj(replace_one(source, "2.125", "17.0625")), SrjError);
    CHECK_THROWS_AS(parse_srj(replace_one(sample, "{", R"({"outline":[],)")), SrjError);
    CHECK_THROWS_AS(parse_srj(replace_one(sample, "{", R"({"traces":null,)")), SrjError);
    CHECK_THROWS_AS(parse_srj(replace_one(sample, "connections", "unknown")), SrjError);
}

TEST_CASE("SRJ counts exclusions across every input list", "[srj]") {
    auto bad = replace_one(sample, "\"connections\":[", R"("traces":[null],"connections":[null,)");
    bad = replace_one(bad, "\"rect\"", "\"round\"");
    try {
        parse_srj(bad);
        FAIL("a partial board escaped");
    } catch (const SrjError& e) {
        CHECK(e.unsupported_exclusions == 3);
        CHECK(e.reason.find("connections[0]") != std::string::npos);
        CHECK(e.reason.find("obstacles[0]") != std::string::npos);
        CHECK(e.reason.find("traces[0]") != std::string::npos);
    }
}

TEST_CASE("SRJ requires terminal centres within one micrometre even on wide copper", "[srj]") {
    auto problem = parse_srj(sample);
    auto& b = problem.board;
    b.nets.front().pads.resize(1);
    b.nets.front().pads.push_back(1);
    b.pads[1].copper.front().layer = 0;
    RouteResult route;
    CHECK_FALSE(srj_connected(b, route));
    route.nets.resize(1);
    CHECK_FALSE(srj_connected(b, route));
    auto& wire = route.nets[0].wires.emplace_back();
    wire.width = 200;
    wire.pts = {b.pads[0].pos, b.pads[1].pos};
    wire.pts.back().x -= 0.9;
    CHECK(srj_connected(b, route));
    wire.pts.back().x -= 1;
    CHECK(krtest::copper_connected(b, route, 0));
    CHECK_FALSE(srj_connected(b, route));
    CHECK_THROWS_AS(export_srj_traces(problem, route), SrjError);
}

TEST_CASE("SRJ accepts a through via at coincident terminals on two layers", "[srj]") {
    auto source = replace_one(sample, R"("x":3.25,"y":8.375)", R"("x":-5.175,"y":4.5)");
    source = replace_one(source, R"(,"pointId":"b"},
      {"x":12.25,"y":14.125,"layer":"bottom","pointId":"c"})", R"(,"pointId":"b"})");
    const auto problem = parse_srj(source);
    RouteResult route;
    route.nets.resize(1);
    route.nets[0].vias.push_back({0, problem.board.pads[0].pos});
    CHECK(srj_connected(problem.board, route));
    const auto imported = parse_srj(export_srj_traces(problem, route));
    route.nets[0].vias.clear();
    CHECK(srj_connected(imported.board, route));
}
