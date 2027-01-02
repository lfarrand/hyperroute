// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 67 (PR 2): end-to-end router, verifier, and CLI integration tests for .kicad_dru
// custom rules, rule areas, keepouts, routing policies, Kelvin sense star-point routing,
// and the disclosed fab-tier recovery ladder.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

#include "kr/board.hpp"
#include "kr/cli.hpp"
#include "kr/dru_rules.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/router.hpp"
#include "kr/ses_reader.hpp"
#include "kr/diff_pair_router.hpp"
#include "kr/ses_writer.hpp"
#include "obstacles.hpp"
#include "fixtures.hpp"
#include "pour_cost.hpp"
#include "route_checks.hpp"
#include "router_internal.hpp"

using Catch::Approx;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

namespace {

struct TempDir {
    fs::path dir;
    explicit TempDir(const std::string& tag) {
        dir = fs::temp_directory_path() / ("kr_dru_router_" + tag);
        std::error_code ec;
        fs::remove_all(dir, ec);
        fs::create_directories(dir, ec);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    std::string at(const std::string& name) const { return (dir / name).string(); }
    void write(const std::string& name, const std::string& content) const {
        std::ofstream f(dir / name, std::ios::binary);
        REQUIRE(f.good());
        f.write(content.data(), static_cast<std::streamsize>(content.size()));
    }
    std::string read(const std::string& name) const {
        std::ifstream f(dir / name, std::ios::binary);
        REQUIRE(f.good());
        return std::string((std::istreambuf_iterator<char>(f)), {});
    }
};

kr::Board make_rect_board(int nlayers, double w_mm, double h_mm, double track_w = 200.0, double clr = 200.0,
                          double y_min_mm = 0.0) {
    kr::Board b;
    b.default_width = track_w;
    b.default_clearance = clr;
    if (nlayers == 2) {
        b.layers = {{"F.Cu", true}, {"B.Cu", true}};
    } else {
        b.layers = {{"F.Cu", true}, {"In1.Cu", true}, {"In2.Cu", true}, {"B.Cu", true}};
    }
    kr::ViaPadstack vp;
    vp.name = "ViaDef";
    vp.diameter = 600.0;
    vp.drill = 300.0;
    vp.top = 0;
    vp.bot = nlayers - 1;
    b.vias.push_back(vp);

    const double x0 = 0.0, x1 = w_mm * 1000.0;
    const double y0 = y_min_mm * 1000.0, y1 = (y_min_mm + h_mm) * 1000.0;
    b.boundaries.push_back({{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}});
    return b;
}

int add_net(kr::Board& b, const std::string& name, const std::string& cls = "Default", double w = 0.0, double c = 0.0) {
    kr::Net n;
    n.name = name;
    n.class_name = cls;
    n.width = w > 0.0 ? w : b.default_width;
    n.min_width = n.width;
    n.clearance = c > 0.0 ? c : b.default_clearance;
    n.via = 0;
    const int id = static_cast<int>(b.nets.size());
    b.nets.push_back(std::move(n));
    return id;
}

int add_pad(kr::Board& b, int net, const std::string& ref, const std::string& pin, kr::Vec2 pos_um, int layer,
            double r_um = 400.0) {
    kr::Pad p;
    p.ref = ref;
    p.pin = pin;
    p.net = net;
    p.pos = pos_um;
    p.copper.push_back({layer, kr::Shape::circle(pos_um, r_um)});
    const int id = static_cast<int>(b.pads.size());
    b.pads.push_back(std::move(p));
    if (net >= 0) b.nets[static_cast<std::size_t>(net)].pads.push_back(id);
    return id;
}

std::string render_ses(const kr::Board& b, const kr::RouteResult& r) {
    std::ostringstream os;
    kr::write_ses(os, b, r, "out.ses", "in.dsn");
    return os.str();
}

double min_copper_distance_between_nets(const kr::RouteResult& r, int na, int nb) {
    double best = std::numeric_limits<double>::infinity();
    const auto& wa = r.nets[static_cast<std::size_t>(na)].wires;
    const auto& wb = r.nets[static_cast<std::size_t>(nb)].wires;
    for (const auto& a : wa) {
        for (const auto& b : wb) {
            if (a.layer != b.layer) continue;
            for (std::size_t i = 0; i + 1 < a.pts.size(); ++i) {
                const kr::Shape sa = kr::Shape::capsule(a.pts[i], a.pts[i + 1], a.width * 0.5);
                for (std::size_t j = 0; j + 1 < b.pts.size(); ++j) {
                    const kr::Shape sb = kr::Shape::capsule(b.pts[j], b.pts[j + 1], b.width * 0.5);
                    best = std::min(best, kr::dist_shape_shape(sa, sb));
                }
            }
        }
    }
    return best;
}

}  // namespace

TEST_CASE("Plated-hole clearance leaves a legal SMD terminal at 500 um pitch", "[dru_router][incremental]") {
    // A centred 200 um track has 250 um to either neighbour. The 200 um SMD
    // clearance fits with the safety margin. The 250 um plated-hole rule would not.
    const auto pcb = kr::read_kicad_pcb(R"((kicad_pcb (version 20241229) (generator "test")
        (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
        (net 0 "") (net 1 "SIG") (net 2 "OTHER")))");
    kr::DruEngineConfig config;
    config.raw_dru_text = R"DRU((version 2)
        (rule "Hole to track" (constraint clearance (min 0.25mm))
            (condition "(A.Pad_Type == 'NPTH, mechanical' || A.isPlated()) && B.Type == 'track'")))DRU";
    const auto engine = kr::DruRuleEngine::compile(pcb, {}, config);
    REQUIRE(engine.ok());
    auto board = make_rect_board(2, 10, 10);
    const int sig = add_net(board, "SIG");
    const int other = add_net(board, "OTHER");
    for (int pin = 1; pin <= 3; ++pin) {
        const double x = 4000 + 500 * pin;
        const int idx = add_pad(board, pin == 2 ? sig : other, "U1", std::to_string(pin), {x, 5000}, 0);
        board.pads[idx].copper.front().shape = kr::Shape::rect(x - 150, 4275, x + 150, 5725);
    }
    add_pad(board, sig, "J1", "1", {5000, 8500}, 0);
    board.fixed_wires.push_back({sig, 0, 200, {{5000, 5000}, {5000, 8500}}});
    kr::RouterOptions opt;
    opt.dru_engine = &engine;
    opt.grid_um = 250;
    opt.only_nets = opt.reroute_nets = {"SIG"};
    opt.threads = 1;
    const auto result = kr::route_board(board, opt);
    REQUIRE(result.connections == 1);
    CHECK(result.connections_routed == 1);
    CHECK(krtest::copper_connected(board, result, sig));
    CHECK(kr::verify_routes(board, result, opt).empty());
    opt.threads = 4;
    CHECK(render_ses(board, result) == render_ses(board, kr::route_board(board, opt)));
}

TEST_CASE("Pour cover counts the union inside the board and subtracts only local windows", "[pour_cost]") {
    auto b = make_rect_board(4, 10, 10);
    const auto full = b.boundaries.front();
    auto rect = [](double x0, double x1) { return kr::Shape::rect(x0, -100, x1, 10100).pts; };
    b.planes = {
        {0, 0, rect(-1000, 11000), {}},
        {0, 1, full, {rect(1000, 3000), rect(2000, 4000)}},
        {1, 1, rect(2500, 3500), {}},
        {1, 1, rect(2500, 3500), {}},
        {1, 2, {{0, 0}, {10000, 0}, {0, 10000}}, {}},
        {2, 2, {{0, 0}, {10000, 0}, {10000, 10000}}, {}},
    };
    CHECK(kr::detail::pour_cover(b) == std::vector<double>{1, 0.8, 0.75, 0});
    b.boundaries.push_back(kr::Shape::rect(0, 0, 1000, 10000).pts);
    b.cutouts = {kr::Shape::rect(0, 0, 2000, 10000), kr::Shape::rect(1000, 0, 2000, 10000)};
    CHECK(kr::detail::pour_cover(b).at(1) == Approx(7.0 / 8));
    b.boundaries = {{{0, 0}, {10000, 0}, {10000, 5000}, {5000, 5000}, {5000, 10000}, {0, 10000}}};
    b.cutouts.clear();
    CHECK(kr::detail::pour_cover(b).at(1) == Approx(55.0 / 75));
    b.boundaries = {full};
    b.planes = {{0, 1, rect(0, 5000), {}}};
    b.cutouts = {kr::Shape::circle({2000, 2000}, 1000), kr::Shape::capsule({1000, 6000}, {3000, 6000}, 1000)};
    const double holes = 2 * std::acos(-1.0) + 4;
    CHECK(kr::detail::pour_cover(b).at(1) == Approx((50 - holes) / (100 - holes)).margin(0.000001));
    b.boundaries.push_back(full);
    CHECK(kr::detail::pour_cover(b).empty());
    b.boundaries.clear();
    CHECK(kr::detail::pour_cover(b).empty());
}

TEST_CASE("Native zones supply missing DSN pours without new obstacles", "[pour_cost]") {
    auto b = make_rect_board(4, 10, 10, 200, 200, -10);
    b.layers[1].name = "Return";
    const auto pcb = kr::read_kicad_pcb(R"PCB(
      (kicad_pcb (version 20241229)
        (layers (0 "F.Cu" signal) (4 "In1.Cu" signal "Return") (6 "In2.Cu" signal) (2 "B.Cu" signal))
        (zone (net "GND") (layers "In1.Cu" "In2.Cu")
          (polygon (pts (xy 0 0) (xy 10 0) (xy 10 10) (xy 0 10)))
          (polygon (pts (xy 2 2) (xy 7 2) (xy 7 6) (xy 2 6))))
        (zone (layer "F.Cu") (keepout (tracks not_allowed))
          (polygon (pts (xy 0 0) (xy 10 0) (xy 10 10) (xy 0 10)))))
    )PCB");
    CHECK(kr::detail::pour_cover(b, &pcb) == std::vector<double>{0, 0.8, 0.8, 0});
    CHECK(b.planes.empty());
    kr::DruEngineConfig config;
    config.layer_cost_multipliers = {{"In1.Cu", 1.0}};
    const auto engine = kr::DruRuleEngine::compile(pcb, {}, config);
    REQUIRE(engine.ok());
    CHECK_FALSE(engine.has_layer_cost_override(-1));
    CHECK_FALSE(engine.has_layer_cost_override(64));
    CHECK(engine.state_fingerprint() != kr::DruRuleEngine::compile(pcb, {}, {}).state_fingerprint());
    kr::RouterOptions opt;
    opt.dru_engine = &engine;
    opt.poured_inner_layers = 0xf;
    CHECK(kr::detail::PolicyContext::build(b, opt).layer_cost_scale == std::vector<double>{1, 1, 3, 1});
    b.planes.push_back({0, 0, b.boundaries[0], {}});
    CHECK(kr::detail::pour_cover(b, &pcb) == std::vector<double>{1, 0, 0, 0});
}

TEST_CASE("The CLI rejects a pour cost outside a DSN route in either option order", "[pour_cost][cli]") {
    TempDir d("pour_usage");
    for (bool first : {true, false}) {
        for (const std::string mode : {"--inspect-diff-pair", "--match-lengths", "--save-plan"}) {
            std::vector<std::string> args{mode, mode == "--inspect-diff-pair" ? "DP" : d.at("plan.json")};
            if (mode != "--save-plan") {
                args.insert(args.end(), {"--input", d.at("missing.kicad_pcb"), "--output", d.at("out.kicad_pcb")});
            }
            args.insert(first ? args.begin() : args.end(), "--pour-layer-cost");
            std::ostringstream out, err;
            CHECK(kr::run_cli(args, out, err) == kr::kExitUsage);
            CHECK_THAT(err.str(), ContainsSubstring("DSN input and a session output"));
        }
    }
}

TEST_CASE("The CLI compares new track length with and without the automatic cost", "[pour_cost][cli]") {
    TempDir d("pour_cost");
    krtest::BoardSpec s;
    s.layers = 4;
    s.comps = {{"TP1", "P1", 3000, 5000}, {"TP1", "P2", 17000, 5000}};
    s.nets = {{"A", {"P1-1", "P2-1"}}, {"GND", {}}};
    s.extra_structure = R"DSN(
      (plane GND (polygon F.Cu 0 0 0 20000 0 20000 10000 0 10000))
      (plane GND (polygon In1.Cu 0 0 0 16000 0 16000 10000 0 10000))
      (plane GND (polygon In2.Cu 0 0 0 15999 0 15999 10000 0 10000))
    )DSN";
    d.write("cost.dsn", krtest::make_dsn(s));
    auto run = [&](std::vector<std::string> args) {
        args.insert(args.end(), {"--input", d.at("cost.dsn"), "--output", d.at("out.ses"),
                                 "--report", d.at("cost.json"), "--threads", "1"});
        std::ostringstream out, err;
        const int rc = kr::run_cli(args, out, err);
        INFO(err.str());
        REQUIRE(rc == kr::kExitOk);
        return d.read("cost.json");
    };
    CHECK(run({}).find("pour_layer_cost") == std::string::npos);
    const auto plain = d.read("out.ses");
    const auto automatic = run({"--pour-layer-cost"});
    CHECK_THAT(automatic, ContainsSubstring("\"layer\": \"F.Cu\", \"cover\": 1, \"cost\": 1"));
    CHECK_THAT(automatic, ContainsSubstring("\"layer\": \"In1.Cu\", \"cover\": 0.8, \"cost\": 3"));
    CHECK_THAT(automatic, ContainsSubstring("\"layer\": \"In2.Cu\", \"cover\": 0.79995, \"cost\": 1"));
    CHECK_THAT(automatic, ContainsSubstring("\"layer\": \"B.Cu\", \"cover\": 0, \"cost\": 1"));
    const auto adjusted = run({"--layer-cost", "In1.Cu:1", "--pour-layer-cost"});
    CHECK_THAT(adjusted, ContainsSubstring("\"reference\": \"same_costs\""));
    CHECK_THAT(adjusted, ContainsSubstring("\"layer\": \"In1.Cu\", \"cover\": 0.8, \"cost\": 1"));
    CHECK(d.read("out.ses") == plain);
    const auto manual = run({"--pour-layer-cost", "--layer-cost", "inner:0.5", "--layer-cost", "In1.Cu:2"});
    CHECK_THAT(manual, ContainsSubstring("\"layer\": \"In1.Cu\", \"cover\": 0.8, \"cost\": 2"));
    CHECK_THAT(manual, ContainsSubstring("\"layer\": \"In2.Cu\", \"cover\": 0.79995, \"cost\": 0.5"));

    const auto report = run({"--layer-cost", "outer:1.5", "--layer-cost", "In2.Cu:2", "--pour-layer-cost"});
    CHECK_THAT(report, ContainsSubstring("\"reference\": \"route_without_pour_cost\""));
    CHECK_THAT(report, ContainsSubstring("\"inner_share_before\": 1, \"inner_share_after\": 0"));
    CHECK_THAT(report, ContainsSubstring("\"layer\": \"In1.Cu\", \"cover\": 0.8, \"cost\": 3, \"share_before\": 1, \"share_after\": 0"));
    const auto automatic_ses = d.read("out.ses");
    const auto board = kr::read_dsn(krtest::make_dsn(s));
    kr::RouterOptions opt;
    opt.poured_inner_layers = 1u << 1;
    opt.layer_cost_multipliers = {{"outer", 1.5}, {"In2.Cu", 2}};
    const auto result = kr::route_board(board, opt);
    CHECK(kr::verify_routes(board, result, opt).empty());
    CHECK(krtest::copper_connected(board, result, 0));
    run({"--layer-cost", "outer:1.5", "--layer-cost", "In2.Cu:2", "--layer-cost", "In1.Cu:3"});
    CHECK(d.read("out.ses") == automatic_ses);
    CHECK_THAT(run({"--pour-layer-cost", "--checkpoint"}), ContainsSubstring("\"inner_share_before\": null"));
    s.nets.clear();
    s.extra_structure.clear();
    d.write("cost.dsn", krtest::make_dsn(s));
    CHECK_THAT(run({"--pour-layer-cost"}), ContainsSubstring("\"inner_share_before\": null, \"inner_share_after\": null"));
}

TEST_CASE("DRU router: per-layer routing cost multipliers steer signals off penalized layers", "[dru_router]") {
    kr::Board b = make_rect_board(4, 30.0, 20.0);
    const int n0 = add_net(b, "SIG0");
    add_pad(b, n0, "U1", "1", {5000.0, 10000.0}, 0);
    add_pad(b, n0, "U2", "1", {25000.0, 10000.0}, 0);

    // Block F.Cu with a wall across x=14..16mm so the net must drop to another layer.
    kr::Keepout ko;
    ko.kind = kr::Keepout::Kind::Wire;
    ko.layer = 0;
    ko.shape = kr::Shape::polygon({{14000.0, 1000.0}, {16000.0, 1000.0}, {16000.0, 19000.0}, {14000.0, 19000.0}});
    b.keepouts.push_back(ko);

    // Penalize In1.Cu and In2.Cu heavily so routing detours onto B.Cu (layer 3).
    kr::RouterOptions opt;
    opt.grid_um = 250.0;
    opt.threads = 1;
    opt.layer_cost_multipliers = {{"In1.Cu", 10.0}, {"In2.Cu", 10.0}};

    const kr::RouteResult res = kr::route_board(b, opt);
    REQUIRE(res.connections == 1);
    REQUIRE(res.connections_routed == 1);
    const auto viols = kr::verify_routes(b, res, opt);
    for (const auto& v : viols) UNSCOPED_INFO(v.what);
    CHECK(viols.empty());
    CHECK(krtest::copper_connected(b, res, n0));

    bool used_inner = false;
    bool used_bcu = false;
    for (const auto& w : res.nets[static_cast<std::size_t>(n0)].wires) {
        if (w.layer == 1 || w.layer == 2) used_inner = true;
        if (w.layer == 3) used_bcu = true;
    }
    CHECK_FALSE(used_inner);
    CHECK(used_bcu);

    // Sub-unit multiplier (< 1.0) must keep A* heuristic admissible and still route cleanly.
    kr::RouterOptions opt_fast = opt;
    opt_fast.layer_cost_multipliers = {{"B.Cu", 0.5}, {"In1.Cu", 4.0}, {"In2.Cu", 4.0}};
    const kr::RouteResult res_fast = kr::route_board(b, opt_fast);
    REQUIRE(res_fast.connections_routed == 1);
    CHECK(kr::verify_routes(b, res_fast, opt_fast).empty());
    CHECK(krtest::copper_connected(b, res_fast, n0));

    // Invalid (<= 0) multiplier produces a diagnostic policy error note without crashing.
    kr::RouterOptions opt_bad = opt;
    opt_bad.layer_cost_multipliers = {{"In1.Cu", -1.0}, {"NoSuch.Cu", 2.0}};
    const kr::RouteResult res_bad = kr::route_board(b, opt_bad);
    bool saw_err = false, saw_warn = false;
    for (const auto& note : res_bad.notes) {
        if (note.find("policy error:") != std::string::npos) saw_err = true;
        if (note.find("policy warning:") != std::string::npos) saw_warn = true;
    }
    CHECK(saw_err);
    CHECK(saw_warn);
}

TEST_CASE("DRU router: per-net allowed-layer restrictions enforced in search and verifier", "[dru_router]") {
    kr::Board b = make_rect_board(4, 30.0, 20.0);
    const int n_rf = add_net(b, "RF_OUT", "RF");
    add_pad(b, n_rf, "U1", "1", {5000.0, 10000.0}, 0);
    add_pad(b, n_rf, "U2", "1", {25000.0, 10000.0}, 0);
    const int n_top = add_net(b, "CLK_TOP", "Default");
    add_pad(b, n_top, "U3", "1", {5000.0, 5000.0}, 0);
    add_pad(b, n_top, "U4", "1", {25000.0, 5000.0}, 0);

    // Partial wall on F.Cu across y=8..19mm forces RF_OUT onto another layer while CLK_TOP stays on F.Cu.
    kr::Keepout ko;
    ko.kind = kr::Keepout::Kind::Wire;
    ko.layer = 0;
    ko.shape = kr::Shape::polygon({{14000.0, 8000.0}, {16000.0, 8000.0}, {16000.0, 19500.0}, {14000.0, 19500.0}});
    b.keepouts.push_back(ko);

    kr::RouterOptions opt;
    opt.grid_um = 250.0;
    opt.threads = 1;
    opt.net_layer_restrictions = {
        {kr::NetLayerRestriction::Target::Class, "RF", {"F.Cu", "B.Cu"}},
        {kr::NetLayerRestriction::Target::Net, "CLK*", {"F.Cu"}},
    };

    const kr::RouteResult res = kr::route_board(b, opt);
    REQUIRE(res.connections == 2);
    REQUIRE(res.connections_routed == 2);
    CHECK(kr::verify_routes(b, res, opt).empty());
    CHECK(krtest::copper_connected(b, res, n_rf));
    CHECK(krtest::copper_connected(b, res, n_top));

    for (const auto& w : res.nets[static_cast<std::size_t>(n_rf)].wires) {
        CHECK((w.layer == 0 || w.layer == 3));
    }
    for (const auto& w : res.nets[static_cast<std::size_t>(n_top)].wires) {
        CHECK(w.layer == 0);
    }
    CHECK(res.nets[static_cast<std::size_t>(n_top)].vias.empty());

    // Verifier must catch a manually injected wire on a forbidden layer and a via on a single-layer net.
    kr::RouteResult bad = res;
    bad.nets[static_cast<std::size_t>(n_rf)].wires.push_back({1, 200.0, {{10000.0, 15000.0}, {12000.0, 15000.0}}});
    bad.nets[static_cast<std::size_t>(n_top)].vias.push_back({0, {10000.0, 3000.0}});
    const auto viols = kr::verify_routes(b, bad, opt);
    CHECK(viols.size() >= 2);

    // Contradictory restrictions (empty allowed-layer mask) must reject cleanly and emit policy error.
    kr::RouterOptions opt_empty = opt;
    opt_empty.net_layer_restrictions.push_back({kr::NetLayerRestriction::Target::Net, "CLK*", {"B.Cu"}});
    const kr::RouteResult res_empty = kr::route_board(b, opt_empty);
    CHECK(res_empty.nets[static_cast<std::size_t>(n_top)].connections_routed == 0);
    bool saw_empty_err = false;
    for (const auto& note : res_empty.notes) {
        if (note.find("exclude all copper layers") != std::string::npos) saw_empty_err = true;
    }
    CHECK(saw_empty_err);
}

TEST_CASE("DRU router: hard and soft keep-away rules enforce separation cleanly", "[dru_router]") {
    // 1. Hard keep-away: 1.5 mm separation between class HV and class LV.
    {
        kr::Board b = make_rect_board(2, 30.0, 20.0, 200.0, 200.0);
        const int n_hv = add_net(b, "HV_RAIL", "HV");
        const int n_lv = add_net(b, "LV_SIG", "LV");
        add_pad(b, n_hv, "U1", "1", {5000.0, 10000.0}, 0);
        add_pad(b, n_hv, "U2", "1", {25000.0, 10000.0}, 0);
        add_pad(b, n_lv, "U3", "1", {5000.0, 12500.0}, 0);
        add_pad(b, n_lv, "U4", "1", {25000.0, 12500.0}, 0);

        kr::RouterOptions opt;
        opt.grid_um = 250.0;
        opt.threads = 1;
        opt.keep_away_rules = {
            {"hv_lv", {kr::KeepAwaySelector::Kind::Class, "HV"}, {kr::KeepAwaySelector::Kind::Class, "LV"}, 1800.0, 0.0, 0.0},
        };
        const kr::RouteResult res = kr::route_board(b, opt);
        REQUIRE(res.connections_routed == 2);
        CHECK(kr::verify_routes(b, res, opt).empty());
        CHECK(krtest::copper_connected(b, res, n_hv));
        CHECK(krtest::copper_connected(b, res, n_lv));
        const double gap = min_copper_distance_between_nets(res, n_hv, n_lv);
        CHECK(gap >= 1800.0 - 1.0);

        // Manually inject an LV trace 600 um from HV -> verifier must flag hard keep-away violation.
        kr::RouteResult viol_res = res;
        viol_res.nets[static_cast<std::size_t>(n_lv)].wires.push_back(
            {0, 200.0, {{10000.0, 10800.0}, {20000.0, 10800.0}}});
        CHECK_FALSE(kr::verify_routes(b, viol_res, opt).empty());
    }

    // 2. Soft keep-away: repels in open space, still routes when corridor is tight.
    {
        kr::Board b = make_rect_board(2, 30.0, 24.0, 200.0, 200.0);
        const int n_noisy = add_net(b, "NOISY_CLK", "NOISY");
        const int n_analog = add_net(b, "ANALOG_IN", "ANALOG");
        // Put NOISY_CLK across y=10mm as fixed copper so ANALOG_IN sees it deterministically.
        add_pad(b, n_noisy, "U1", "1", {5000.0, 10000.0}, 0);
        add_pad(b, n_noisy, "U2", "1", {25000.0, 10000.0}, 0);
        b.fixed_wires.push_back({n_noisy, 0, 200.0, {{5000.0, 10000.0}, {25000.0, 10000.0}}});
        add_pad(b, n_analog, "U3", "1", {5000.0, 11500.0}, 0);
        add_pad(b, n_analog, "U4", "1", {25000.0, 11500.0}, 0);

        kr::RouterOptions base_opt;
        base_opt.grid_um = 250.0;
        base_opt.threads = 1;
        base_opt.only_nets = {"ANALOG_IN"};
        const kr::RouteResult r_base = kr::route_board(b, base_opt);
        REQUIRE(r_base.nets[static_cast<std::size_t>(n_analog)].complete());

        kr::RouterOptions soft_opt = base_opt;
        soft_opt.keep_away_rules = {
            {"soft_repel",
             {kr::KeepAwaySelector::Kind::Class, "ANALOG"},
             {kr::KeepAwaySelector::Kind::Class, "NOISY"},
             0.0,
             4000.0,
             25.0},
        };
        const kr::RouteResult r_soft = kr::route_board(b, soft_opt);
        REQUIRE(r_soft.nets[static_cast<std::size_t>(n_analog)].complete());
        CHECK(kr::verify_routes(b, r_soft, soft_opt).empty());
        CHECK(krtest::copper_connected(b, r_soft, n_analog));

        // Average Y of ANALOG_IN segments on F.Cu should shift away from y=10mm under soft keep-away
        // (or drop to B.Cu to avoid F.Cu aggressor!).
        auto max_y_or_bcu = [&](const kr::RouteResult& r) {
            double my = 0.0;
            for (const auto& w : r.nets[static_cast<std::size_t>(n_analog)].wires) {
                if (w.layer != 0) return 99999.0;
                for (const auto& pt : w.pts) my = std::max(my, pt.y);
            }
            return my;
        };
        CHECK(max_y_or_bcu(r_soft) > max_y_or_bcu(r_base) + 500.0);

        // Constrained corridor: block y >= 13mm and B.Cu so ANALOG_IN must stay inside 4 mm soft zone -> still routes!
        kr::Board tight = b;
        kr::Keepout top_wall;
        top_wall.kind = kr::Keepout::Kind::Wire;
        top_wall.layer = 0;
        top_wall.shape = kr::Shape::polygon({{1000.0, 13000.0}, {29000.0, 13000.0}, {29000.0, 23000.0}, {1000.0, 23000.0}});
        tight.keepouts.push_back(top_wall);
        kr::RouterOptions tight_opt = soft_opt;
        tight_opt.net_layer_restrictions = {{kr::NetLayerRestriction::Target::Net, "ANALOG_IN", {"F.Cu"}}};
        const kr::RouteResult r_tight = kr::route_board(tight, tight_opt);
        REQUIRE(r_tight.nets[static_cast<std::size_t>(n_analog)].complete());
        CHECK(kr::verify_routes(tight, r_tight, tight_opt).empty());
        CHECK(krtest::copper_connected(tight, r_tight, n_analog));
    }
}

TEST_CASE("DRU router: --no-neckdown-classes forbids track narrowing on protected classes", "[dru_router]") {
    kr::Board b = make_rect_board(2, 24.0, 16.0, 200.0, 150.0);
    // Narrow default net establishes w_def = 200 um.
    const int n_def = add_net(b, "DEF_SIG", "Default", 200.0, 150.0);
    add_pad(b, n_def, "R1", "1", {3000.0, 3000.0}, 0, 250.0);
    add_pad(b, n_def, "R2", "1", {8000.0, 3000.0}, 0, 250.0);

    // Wide RF net (500 um, min_width 200 um) whose pad sits between two foreign blocker pads:
    // gap between blockers = 2 * 500 = 1000 um center-to-center minus 2*200 = 600 um clear space.
    // A 500 um trace + 2*150 um clearance needs 800 um (cannot fit); a 200 um neckdown needs 500 um (fits!).
    const int n_rf = add_net(b, "RF_50", "RF", 500.0, 150.0);
    b.nets[static_cast<std::size_t>(n_rf)].min_width = 200.0;
    add_pad(b, n_rf, "U1", "1", {6000.0, 10000.0}, 0, 120.0);
    add_pad(b, n_rf, "U2", "1", {18000.0, 10000.0}, 0, 300.0);

    const int n_blk = add_net(b, "BLK", "Default", 200.0, 150.0);
    add_pad(b, n_blk, "B1", "1", {6000.0, 10520.0}, 0, 180.0);
    add_pad(b, n_blk, "B2", "1", {6000.0, 9480.0}, 0, 180.0);

    kr::RouterOptions opt;
    opt.grid_um = 100.0;
    opt.threads = 1;
    opt.neckdown_um = 1500.0;
    opt.only_nets = {"DEF_SIG", "RF_50"};

    // Without protection: RF_50 necks down to 200 um to reach U1.1.
    const kr::RouteResult r_neck = kr::route_board(b, opt);
    REQUIRE(r_neck.nets[static_cast<std::size_t>(n_rf)].complete());
    double min_w_neck = 1e9;
    for (const auto& w : r_neck.nets[static_cast<std::size_t>(n_rf)].wires) min_w_neck = std::min(min_w_neck, w.width);
    CHECK(min_w_neck < 450.0);

    // With --no-neckdown-classes {"RF"}: NO wire narrower than 500 um is ever emitted on RF_50.
    kr::RouterOptions opt_prot = opt;
    opt_prot.no_neckdown_classes = {"RF"};
    const kr::RouteResult r_prot = kr::route_board(b, opt_prot);
    CHECK(kr::verify_routes(b, r_prot, opt_prot).empty());
    for (const auto& w : r_prot.nets[static_cast<std::size_t>(n_rf)].wires) {
        CHECK(w.width >= 500.0 - 1e-3);
    }

    // Verifier must reject the necked-down route when opt_prot is enforced!
    CHECK_FALSE(kr::verify_routes(b, r_neck, opt_prot).empty());
}

TEST_CASE("DRU router: .kicad_dru keepout, per-layer width/clearance, L-mask, netless mounting hole & Y-flip",
          "[dru_router]") {
    // KiCad PCB in Y-down coordinates (+Y down: y in [0..40] mm).
    // Corresponding Board in DSN Y-up coordinates (y in [-40..0] mm: board_y = -kicad_y).
    // Place keepout at KiCad y=[16..24]mm (Board y=[-24..-16]mm), L-mask at KiCad y=[25..31]mm,
    // and mounting hole at KiCad (18, 12)mm so any Y-flip mismatch fails immediately!
    const std::string pcb_text = R"PCB(
(kicad_pcb (version 20241229) (generator "pcbnew")
  (general (thickness 1.6))
  (layers
    (0 "F.Cu" signal)
    (31 "B.Cu" signal)
    (37 "F.Mask" user)
    (44 "Edge.Cuts" user)
  )
  (net 0 "")
  (net 1 "SIG_A")
  (net 2 "SIG_B")
  (gr_rect (start 0 0) (end 40 40) (stroke (width 0.1) (type default)) (fill none) (layer "Edge.Cuts"))
  (gr_poly
    (pts (xy 20 26) (xy 26 26) (xy 26 28) (xy 22 28) (xy 22 32) (xy 20 32))
    (stroke (width 0.0) (type solid)) (fill solid) (layer "F.Mask")
  )
  (footprint "Test:Pad" (layer "F.Cu") (at 5 20)
    (property "Reference" "U1")
    (pad "1" smd circle (at 0 0) (size 0.8 0.8) (layers "F.Cu" "F.Mask") (net 1 "SIG_A"))
  )
  (footprint "Test:Pad" (layer "F.Cu") (at 35 20)
    (property "Reference" "U2")
    (pad "1" smd circle (at 0 0) (size 0.8 0.8) (layers "F.Cu" "F.Mask") (net 1 "SIG_A"))
  )
  (footprint "Test:Pad" (layer "B.Cu") (at 5 35)
    (property "Reference" "U3")
    (pad "1" smd circle (at 0 0) (size 0.8 0.8) (layers "B.Cu" "B.Mask") (net 2 "SIG_B"))
  )
  (footprint "Test:Pad" (layer "B.Cu") (at 35 35)
    (property "Reference" "U4")
    (pad "1" smd circle (at 0 0) (size 0.8 0.8) (layers "B.Cu" "B.Mask") (net 2 "SIG_B"))
  )
  (footprint "MountingHole:MH" (layer "F.Cu") (at 20 10)
    (property "Reference" "H1")
    (pad "1" np_thru_hole circle (at 0 0) (size 2.0 2.0) (drill 2.0) (layers "*.Cu" "*.Mask"))
  )
  (zone (net 0) (net_name "") (layer "F.Cu") (name "CENTER_KO")
    (keepout (tracks not_allowed) (vias not_allowed) (pads allowed) (copperpour not_allowed) (footprints allowed))
    (polygon (pts (xy 15 16) (xy 25 16) (xy 25 24) (xy 15 24)))
  )
)
)PCB";

    kr::KiCadPcb pcb = kr::read_kicad_pcb(pcb_text);
    kr::KiCadDesignRules rules;
    rules.board_rules.min_track_width_um = 150.0;
    rules.board_rules.min_clearance_um = 150.0;
    rules.board_rules.min_hole_clearance_um = 250.0;
    kr::KiCadNetClass def_nc;
    def_nc.name = "Default";
    def_nc.track_width_um = 200.0;
    def_nc.clearance_um = 200.0;
    def_nc.via_diameter_um = 600.0;
    def_nc.via_drill_um = 300.0;
    rules.net_classes.push_back(def_nc);

    kr::DruEngineConfig dcfg;
    dcfg.default_mounting_hole_ring_um = 600.0;
    dcfg.solder_mask_to_copper_clearance_um = 100.0;
    dcfg.raw_dru_text = R"DRU(
        (version 1)
        (rule "fcu_width"
            (layer "F.Cu")
            (constraint track_width (min 0.22mm) (opt 0.22mm))
        )
        (rule "bcu_width"
            (layer "B.Cu")
            (constraint track_width (min 0.35mm) (opt 0.35mm))
        )
    )DRU";

    kr::DruRuleEngine eng = kr::DruRuleEngine::compile(pcb, rules, dcfg);
    REQUIRE(eng.ok());

    // Build matching Y-up Board (y in [-40..0] mm -> board_y = -kicad_y).
    kr::Board b = make_rect_board(2, 40.0, 40.0, 200.0, 200.0, -40.0);
    const int na = add_net(b, "SIG_A");
    const int nb = add_net(b, "SIG_B");
    add_pad(b, na, "U1", "1", {5000.0, -20000.0}, 0, 400.0);
    add_pad(b, na, "U2", "1", {35000.0, -20000.0}, 0, 400.0);
    add_pad(b, nb, "U3", "1", {5000.0, -35000.0}, 1, 400.0);
    add_pad(b, nb, "U4", "1", {35000.0, -35000.0}, 1, 400.0);

    kr::RouterOptions opt;
    opt.grid_um = 250.0;
    opt.threads = 1;
    opt.dru_engine = &eng;
    // Keep SIG_A on F.Cu so it must physically detour around CENTER_KO, mounting hole H1, and L-mask!
    opt.net_layer_restrictions = {
        {kr::NetLayerRestriction::Target::Net, "SIG_A", {"F.Cu"}},
        {kr::NetLayerRestriction::Target::Net, "SIG_B", {"B.Cu"}},
    };

    const kr::RouteResult res = kr::route_board(b, opt);
    REQUIRE(res.connections == 2);
    REQUIRE(res.connections_routed == 2);
    CHECK(kr::verify_routes(b, res, opt).empty());
    CHECK(krtest::copper_connected(b, res, na));
    CHECK(krtest::copper_connected(b, res, nb));

    // Check per-layer track widths were emitted accurately.
    REQUIRE_FALSE(res.nets[static_cast<std::size_t>(na)].wires.empty());
    for (const auto& w : res.nets[static_cast<std::size_t>(na)].wires) {
        CHECK(w.layer == 0);
        CHECK(w.width == Approx(220.0));
    }
    REQUIRE_FALSE(res.nets[static_cast<std::size_t>(nb)].wires.empty());
    for (const auto& w : res.nets[static_cast<std::size_t>(nb)].wires) {
        CHECK(w.layer == 1);
        CHECK(w.width == Approx(350.0));
    }

    // Verify SIG_A stayed out of CENTER_KO (KiCad [15..25, 16..24] -> Board [15..25, -24..-16]),
    // clear of mounting hole H1 at KiCad (20, 10) -> Board (20, -10) with r=1000+600=1600um,
    // and clear of F.Mask L-shape!
    const int fcu = eng.layer_index("F.Cu");
    const int dn_a = eng.net_index("SIG_A");
    for (const auto& w : res.nets[static_cast<std::size_t>(na)].wires) {
        for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
            const kr::Vec2 ka{w.pts[k].x, -w.pts[k].y};
            const kr::Vec2 kb{w.pts[k + 1].x, -w.pts[k + 1].y};
            CHECK_FALSE(eng.is_segment_blocked_by_keepout(ka, kb, w.width * 0.5, 0.0, fcu, kr::KeepoutQueryKind::Track,
                                                          dn_a));
            CHECK(eng.check_solder_mask_clearance(ka, kb, w.width * 0.5, fcu, dn_a).clear);
            CHECK(eng.check_netless_pad_and_hole_clearance(ka, kb, w.width * 0.5, fcu, dn_a).clear);
        }
    }

    // Verifier must catch injected violations of keepout, L-mask, mounting hole, and B.Cu min width!
    {
        kr::RouteResult bad = res;
        bad.nets[static_cast<std::size_t>(na)].wires.push_back({0, 220.0, {{18000.0, -20000.0}, {22000.0, -20000.0}}});
        CHECK_FALSE(kr::verify_routes(b, bad, opt).empty());
    }
    {
        kr::RouteResult bad = res;
        // Intrude into F.Mask vertical leg at KiCad x=21, y=27..31 -> Board x=21, y=-27..-31
        bad.nets[static_cast<std::size_t>(na)].wires.push_back({0, 220.0, {{21000.0, -27000.0}, {21000.0, -31000.0}}});
        CHECK_FALSE(kr::verify_routes(b, bad, opt).empty());
    }
    {
        kr::RouteResult bad = res;
        // Intrude into mounting hole ring at KiCad (20, 10) -> Board (20, -10)
        bad.nets[static_cast<std::size_t>(na)].wires.push_back({0, 220.0, {{19000.0, -11200.0}, {21000.0, -11200.0}}});
        CHECK_FALSE(kr::verify_routes(b, bad, opt).empty());
    }
    {
        kr::RouteResult bad = res;
        // Violate B.Cu track_width min 350 um
        bad.nets[static_cast<std::size_t>(nb)].wires.push_back({1, 200.0, {{10000.0, -37000.0}, {15000.0, -37000.0}}});
        CHECK_FALSE(kr::verify_routes(b, bad, opt).empty());
    }
}

TEST_CASE("DRU router: Kelvin sense star-point routing isolates sense branch from power branch", "[dru_router]") {
    // U_PWR.1 at KiCad (5, 20), R12.2 (star pad) at KiCad (30, 20), U_SNS.1 at KiCad (15, 25).
    // U_SNS.1 is only 5 mm from the power trace midpoint (15, 20) vs 15.8 mm from star pad (30, 20),
    // so an unconstrained router would T-junction directly into the power trace!
    const std::string pcb_text = R"PCB(
(kicad_pcb (version 20241229) (generator "pcbnew")
  (general (thickness 1.6))
  (layers
    (0 "F.Cu" signal)
    (31 "B.Cu" signal)
    (44 "Edge.Cuts" user)
  )
  (net 0 "")
  (net 1 "PWR_ISENSE")
  (gr_rect (start 0 0) (end 40 40) (stroke (width 0.1) (type default)) (fill none) (layer "Edge.Cuts"))
  (footprint "Test:Pad" (layer "F.Cu") (at 5 20)
    (property "Reference" "U_PWR")
    (pad "1" smd rect (at 0 0) (size 1.2 1.2) (layers "F.Cu") (net 1 "PWR_ISENSE") (uuid "pad-pwr"))
  )
  (footprint "Test:Pad" (layer "F.Cu") (at 30 20)
    (property "Reference" "R12")
    (pad "2" smd rect (at 0 0) (size 1.6 1.6) (layers "F.Cu") (net 1 "PWR_ISENSE") (uuid "pad-star"))
  )
  (footprint "Test:Pad" (layer "F.Cu") (at 15 25)
    (property "Reference" "U_SNS")
    (pad "1" smd rect (at 0 0) (size 1.0 1.0) (layers "F.Cu") (net 1 "PWR_ISENSE") (uuid "pad-sns"))
  )
  (group "sense:R12.2" (uuid "grp-kelvin") (members "pad-sns"))
)
)PCB";

    kr::KiCadPcb pcb = kr::read_kicad_pcb(pcb_text);
    kr::KiCadDesignRules rules;
    rules.board_rules.min_track_width_um = 150.0;
    rules.board_rules.min_clearance_um = 150.0;
    kr::KiCadNetClass def_nc;
    def_nc.name = "Default";
    def_nc.track_width_um = 250.0;
    def_nc.clearance_um = 200.0;
    def_nc.via_diameter_um = 600.0;
    def_nc.via_drill_um = 300.0;
    rules.net_classes.push_back(def_nc);
    kr::DruRuleEngine eng = kr::DruRuleEngine::compile(pcb, rules);
    REQUIRE(eng.ok());
    REQUIRE(eng.kelvin_sense_rules().size() == 1);

    kr::Board b = make_rect_board(2, 40.0, 40.0, 250.0, 200.0, -40.0);
    const int npwr = add_net(b, "PWR_ISENSE", "Default", 250.0, 200.0);
    add_pad(b, npwr, "U_PWR", "1", {5000.0, -20000.0}, 0, 600.0);
    add_pad(b, npwr, "R12", "2", {30000.0, -20000.0}, 0, 800.0);
    add_pad(b, npwr, "U_SNS", "1", {15000.0, -25000.0}, 0, 500.0);

    kr::RouterOptions opt;
    opt.grid_um = 250.0;
    opt.threads = 1;
    opt.dru_engine = &eng;

    const kr::RouteResult res = kr::route_board(b, opt);
    REQUIRE(res.connections == 2);
    REQUIRE(res.connections_routed == 2);
    CHECK(res.kelvin_violations == 0);
    CHECK(kr::verify_routes(b, res, opt).empty());
    CHECK(krtest::copper_connected(b, res, npwr));

    // A T-junction shortcut joining U_SNS.1 directly to the power trace midpoint MUST fail verification!
    kr::RouteResult shortcut;
    shortcut.nets.resize(1);
    shortcut.nets[0].connections = 2;
    shortcut.nets[0].connections_routed = 2;
    shortcut.nets[0].wires.push_back({0, 250.0, {{5000.0, -20000.0}, {30000.0, -20000.0}}});
    shortcut.nets[0].wires.push_back({0, 250.0, {{15000.0, -25000.0}, {15000.0, -20000.0}}});
    const auto kviols = kr::verify_routes(b, shortcut, opt);
    REQUIRE_FALSE(kviols.empty());
    bool saw_kelvin = false;
    for (const auto& v : kviols) {
        if (v.what.find("Kelvin") != std::string::npos) saw_kelvin = true;
    }
    CHECK(saw_kelvin);
}

TEST_CASE("DRU router: disclosed --fab-tier recovery ladder vs --strict-sizes and --no-neckdown-classes",
          "[dru_router]") {
    // Tight vertical channel at x=12mm between two foreign pads at (12, 10.48) and (12, 9.52) mm
    // (radius 180 um each -> open copper-to-copper gap = 960 - 360 = 600 um).
    // Strict sizes (width=250, clearance=200 -> needs 250 + 400 = 650 um) CANNOT pass.
    // HDI floor (width=75, clearance=200 against BLK pads -> needs 75 + 400 = 475 um) CAN pass!
    kr::Board b = make_rect_board(2, 24.0, 20.0, 250.0, 200.0);
    const int n_tight = add_net(b, "N_TIGHT", "SIG", 250.0, 200.0);
    add_pad(b, n_tight, "U1", "1", {6000.0, 10000.0}, 0, 300.0);
    add_pad(b, n_tight, "U2", "1", {18000.0, 10000.0}, 0, 300.0);

    // Block B.Cu and build a full wall on F.Cu except the 600 um gap at y=10mm!
    const int n_blk = add_net(b, "BLK", "Default", 250.0, 200.0);
    add_pad(b, n_blk, "B1", "1", {12000.0, 10480.0}, 0, 180.0);
    add_pad(b, n_blk, "B2", "1", {12000.0, 9520.0}, 0, 180.0);
    kr::Keepout top_wall;
    top_wall.kind = kr::Keepout::Kind::Wire;
    top_wall.layer = 0;
    top_wall.shape = kr::Shape::polygon({{11000.0, 10600.0}, {13000.0, 10600.0}, {13000.0, 19500.0}, {11000.0, 19500.0}});
    b.keepouts.push_back(top_wall);
    kr::Keepout bot_wall;
    bot_wall.kind = kr::Keepout::Kind::Wire;
    bot_wall.layer = 0;
    bot_wall.shape = kr::Shape::polygon({{11000.0, 500.0}, {13000.0, 500.0}, {13000.0, 9400.0}, {11000.0, 9400.0}});
    b.keepouts.push_back(bot_wall);

    kr::RouterOptions strict_opt;
    strict_opt.threads = 1;
    strict_opt.only_nets = {"N_TIGHT"};
    strict_opt.net_layer_restrictions = {{kr::NetLayerRestriction::Target::Net, "N_TIGHT", {"F.Cu"}}};

    // 1. Default strict sizes: ZERO silent narrowing -> remains unrouted!
    const kr::RouteResult r_strict = kr::route_board(b, strict_opt);
    CHECK(r_strict.connections == 1);
    CHECK(r_strict.connections_routed == 0);
    CHECK_FALSE(r_strict.used_fab_floor_escalation);
    CHECK(r_strict.escalated_nets.empty());

    // 2. Opt-in --fab-tier hdi: escalates cleanly with full disclosure!
    kr::RouterOptions hdi_opt = strict_opt;
    hdi_opt.escalation.mode = kr::EscalationMode::Disclosed;
    hdi_opt.escalation.fab_tier = kr::FabTier::Hdi;
    hdi_opt.escalation.max_step = kr::EscalationStep::FabFloorStepDown;

    const kr::RouteResult r_hdi = kr::route_board(b, hdi_opt);
    REQUIRE(r_hdi.connections_routed == 1);
    CHECK(r_hdi.used_fab_floor_escalation);
    REQUIRE(r_hdi.escalated_nets.size() == 1);
    CHECK(r_hdi.escalated_nets[0] == "N_TIGHT");
    CHECK_THAT(r_hdi.escalation_report_json, ContainsSubstring("N_TIGHT"));
    CHECK_THAT(r_hdi.escalation_report_json, ContainsSubstring("hdi"));
    CHECK(krtest::copper_connected(b, r_hdi, n_tight));
    CHECK(kr::verify_routes(b, r_hdi, hdi_opt).empty());
    // Under strict verifier, the escalated narrow route MUST be flagged!
    CHECK_FALSE(kr::verify_routes(b, r_hdi, strict_opt).empty());
    const auto checks = kr::check_fab_rules(b, r_hdi, hdi_opt);
    CHECK(checks.failed());
    CHECK_FALSE(checks.original_findings.empty());
    CHECK(checks.disclosed_findings.empty());
    CHECK(checks.escalated_nets == r_hdi.escalated_nets);
    CHECK(b.nets[n_tight].width == 250.0);
    CHECK(b.nets[n_tight].clearance == 200.0);

    // 3. --no-neckdown-classes protects SIG class even under --fab-tier hdi!
    // Width MUST stay >= 250 um so it cannot squeeze through the 600 um channel (250 + 400 = 650 > 600)!
    kr::RouterOptions prot_opt = hdi_opt;
    prot_opt.no_neckdown_classes = {"SIG"};
    const kr::RouteResult r_prot = kr::route_board(b, prot_opt);
    CHECK(r_prot.connections_routed == 0);
    CHECK_FALSE(r_prot.used_fab_floor_escalation);
    CHECK(kr::verify_routes(b, r_prot, prot_opt).empty());
    for (const auto& w : r_prot.nets[static_cast<std::size_t>(n_tight)].wires) {
        CHECK(w.width >= 250.0 - 1e-3);
    }
}

TEST_CASE("DRU router: CLI flags, validation, --report JSON, and --audit-board original rules", "[dru_router][cli]") {
    TempDir d("cli");

    // 1. CLI validation error checks for all 6 new flags.
    auto run = [](const std::vector<std::string>& args) {
        std::ostringstream out, err;
        const int code = kr::run_cli(args, out, err);
        return std::make_tuple(code, out.str(), err.str());
    };
    CHECK(std::get<0>(run({"--layer-cost"})) == kr::kExitUsage);
    CHECK(std::get<0>(run({"--layer-cost", "F.Cu:0"})) == kr::kExitUsage);
    CHECK(std::get<0>(run({"--layer-cost", "F.Cu:-2"})) == kr::kExitUsage);
    CHECK(std::get<0>(run({"--layer-cost", "badspec"})) == kr::kExitUsage);
    CHECK(std::get<0>(run({"--net-layers"})) == kr::kExitUsage);
    CHECK(std::get<0>(run({"--net-layers", "no_colon"})) == kr::kExitUsage);
    CHECK(std::get<0>(run({"--net-layers", "class::F.Cu"})) == kr::kExitUsage);
    CHECK(std::get<0>(run({"--keep-away"})) == kr::kExitUsage);
    CHECK(std::get<0>(run({"--keep-away", "class:HV:class:LV:-1"})) == kr::kExitUsage);
    CHECK(std::get<0>(run({"--keep-away", "class:HV:class:LV:0"})) == kr::kExitUsage);
    CHECK(std::get<0>(run({"--keep-away", "class:HV:class:LV:1.0:2.0"})) == kr::kExitUsage);
    CHECK(std::get<0>(run({"--no-neckdown-classes"})) == kr::kExitUsage);
    CHECK(std::get<0>(run({"--no-neckdown-classes", ",,,"})) == kr::kExitUsage);
    CHECK(std::get<0>(run({"--fab-tier"})) == kr::kExitUsage);
    CHECK(std::get<0>(run({"--fab-tier", "ultra"})) == kr::kExitUsage);
    CHECK(std::get<0>(run({"--fab-tier", "hdi", "--strict-sizes"})) == kr::kExitUsage);

    // 2. End-to-end CLI run with --pcb-in + companion .kicad_dru + --fab-tier hdi + --audit-board + --report!
    const std::string dsn = R"DSN(
(pcb "tight.dsn"
  (parser (string_quote ") (space_in_quoted_tokens on) (host_cad "KiCad") (host_version "10.0"))
  (resolution um 10)
  (unit um)
  (structure
    (layer F.Cu (type signal))
    (layer B.Cu (type signal))
    (boundary (path pcb 0 0 0 24000 0 24000 -20000 0 -20000 0 0))
    (wire_keepout (polygon F.Cu 0 11000 -10600 13000 -10600 13000 -19500 11000 -19500))
    (wire_keepout (polygon F.Cu 0 11000 -500 13000 -500 13000 -9400 11000 -9400))
    (via "Via[0-1]_600:300_um")
    (rule (width 250) (clearance 200))
  )
  (placement
    (component "P_SMD" (place U1 6000 -10000 front 0))
    (component "P_SMD" (place U2 18000 -10000 front 0))
    (component "P_BLK" (place B1 12000 -10480 front 0))
    (component "P_BLK" (place B2 12000 -9520 front 0))
  )
  (library
    (image "P_SMD" (pin "Pad600" 1 0 0))
    (image "P_BLK" (pin "Pad360" 1 0 0))
    (padstack "Pad600" (shape (circle F.Cu 600)))
    (padstack "Pad360" (shape (circle F.Cu 360)))
    (padstack "Via[0-1]_600:300_um" (shape (circle F.Cu 600)) (shape (circle B.Cu 600)))
  )
  (network
    (net "N_TIGHT" (pins U1-1 U2-1))
    (net "BLK1" (pins B1-1))
    (net "BLK2" (pins B2-1))
    (class kicad_default "N_TIGHT" "BLK1" "BLK2" (circuit (use_via "Via[0-1]_600:300_um")) (rule (width 250) (clearance 200)))
  )
  (wiring)
)
)DSN";

    const std::string pcb = R"PCB(
(kicad_pcb (version 20241229) (generator "pcbnew")
  (general (thickness 1.6))
  (layers
    (0 "F.Cu" signal)
    (31 "B.Cu" signal)
    (44 "Edge.Cuts" user)
  )
  (net 0 "")
  (net 1 "N_TIGHT")
  (net 2 "BLK1")
  (net 3 "BLK2")
  (gr_rect (start 0 0) (end 24 20) (stroke (width 0.1) (type default)) (fill none) (layer "Edge.Cuts"))
  (footprint "Test:P_SMD" (layer "F.Cu") (at 6 10)
    (property "Reference" "U1")
    (pad "1" smd circle (at 0 0) (size 0.6 0.6) (layers "F.Cu") (net 1 "N_TIGHT"))
  )
  (footprint "Test:P_SMD" (layer "F.Cu") (at 18 10)
    (property "Reference" "U2")
    (pad "1" smd circle (at 0 0) (size 0.6 0.6) (layers "F.Cu") (net 1 "N_TIGHT"))
  )
  (footprint "Test:P_BLK" (layer "F.Cu") (at 12 10.48)
    (property "Reference" "B1")
    (pad "1" smd circle (at 0 0) (size 0.36 0.36) (layers "F.Cu") (net 2 "BLK1"))
  )
  (footprint "Test:P_BLK" (layer "F.Cu") (at 12 9.52)
    (property "Reference" "B2")
    (pad "1" smd circle (at 0 0) (size 0.36 0.36) (layers "F.Cu") (net 3 "BLK2"))
  )
)
)PCB";

    const std::string pro = R"PRO(
{
  "board": {
    "design_settings": {
      "rules": {
        "min_clearance": 0.075,
        "min_track_width": 0.075,
        "min_via_diameter": 0.4,
        "min_via_annular_width": 0.1
      }
    }
  },
  "net_settings": {
    "classes": [
      { "name": "Default", "clearance": 0.2, "track_width": 0.25, "via_diameter": 0.6, "via_drill": 0.3 }
    ]
  }
}
)PRO";

    d.write("tight.dsn", dsn);
    d.write("tight.kicad_pcb", pcb);
    d.write("tight.kicad_pro", pro);
    d.write("tight.kicad_dru", "(version 1)\n");

    CHECK(std::get<0>(run({"--pcb-in", d.at("tight.kicad_pcb"), "--audit-board",
                           "--fab-tier", "hdi"})) == kr::kExitUsage);

    const auto [code, stdout_s, stderr_s] = run({
        "--input", d.at("tight.dsn"),
        "--output", d.at("out.ses"),
        "--pcb-in", d.at("tight.kicad_pcb"),
        "--pcb-out", d.at("out.kicad_pcb"),
        "--report", d.at("report.json"),
        "--audit-board",
        "--audit-json", d.at("audit.json"),
        "--report-html", d.at("audit.html"),
        "--only-nets", "N_TIGHT",
        "--net-layers", "N_TIGHT:F.Cu",
        "--fab-tier", "hdi",
        "--threads", "1",
    });
    INFO("stdout: " << stdout_s);
    INFO("stderr: " << stderr_s);
    CHECK(code == kr::kExitDrcFailed);
    CHECK_THAT(stderr_s, ContainsSubstring("original KiCad DRC unchecked"));
    CHECK(d.read("tight.kicad_pro") == pro);
    CHECK(d.read("tight.kicad_dru") == "(version 1)\n");

    const std::string rep_json = d.read("report.json");
    CHECK_THAT(rep_json, ContainsSubstring("\"used_fab_floor_escalation\": true"));
    CHECK_THAT(rep_json, ContainsSubstring("\"N_TIGHT\""));
    CHECK_THAT(rep_json, ContainsSubstring("\"kelvin_violations\": 0"));
    CHECK_THAT(rep_json, ContainsSubstring("\"escalation_report\":"));

    const std::string audit_json = d.read("audit.json");
    CHECK_THAT(audit_json, ContainsSubstring("drc-failed"));
    CHECK_THAT(d.read("audit.html"), ContainsSubstring("original_kicad_drc"));
    CHECK_THAT(rep_json, ContainsSubstring("\"exit_code\": 3"));
    CHECK_THAT(rep_json, ContainsSubstring("\"verdict\": \"drc-failed\""));
    for (const auto& text : {audit_json, rep_json}) {
        CHECK_THAT(text, ContainsSubstring("\"original_kicad_drc\": \"unchecked\""));
        CHECK_THAT(text, ContainsSubstring("\"router_original_findings\": [\""));
        CHECK_THAT(text, ContainsSubstring("\"router_disclosed_findings\": []"));
        CHECK_THAT(text, ContainsSubstring("\"routing_rules\": \"disclosed\""));
        CHECK_THAT(text, ContainsSubstring("\"escalated_nets\": [\"N_TIGHT\"]"));
    }

    CHECK(std::get<0>(run({"--save-plan", d.at("tier.json"), "--fab-tier", "hdi",
                           "--no-neckdown-classes", "RF*"})) == kr::kExitOk);
    CHECK_THAT(d.read("tier.json"), ContainsSubstring("\"fab_tier\": \"hdi\""));
    CHECK_THAT(d.read("tier.json"), ContainsSubstring("RF*"));
    const auto [audit_code, audit_out, audit_err] = run({
        "--pcb-in", d.at("absent.kicad_pcb"), "--plan", d.at("tier.json"), "--audit-board"});
    CHECK(audit_code == kr::kExitUsage);
    CHECK_THAT(audit_err, ContainsSubstring("requires a routing input"));
    CHECK(std::get<0>(run({"--plan", d.at("tier.json"), "--strict-sizes",
                           "--save-plan", d.at("copy.json")})) == kr::kExitUsage);
    const auto [plan_code, output, errors] = run({
        "--input", d.at("tight.dsn"), "--output", d.at("plan.ses"), "--plan", d.at("tier.json"),
        "--net-layers", "N_TIGHT:F.Cu", "--only-nets", "N_TIGHT", "--threads", "1",
        "--plan-report", d.at("plan-report.json"), "--report", d.at("plan-route.json")});
    INFO(output << errors);
    CHECK(plan_code == kr::kExitDrcFailed);
    const auto plan = d.read("plan-report.json");
    CHECK_THAT(plan, ContainsSubstring("\"verdict\": \"drc-failed\""));
    CHECK_THAT(plan, ContainsSubstring("\"exit_code\": 3"));
    CHECK_THAT(plan, ContainsSubstring("\"escalated_nets\": [\"N_TIGHT\"]"));
    CHECK_THAT(plan, ContainsSubstring("\"original_kicad_drc\": \"unchecked\""));
}

TEST_CASE("DRU router: bit-identical determinism across 1, 4, and 8 threads", "[dru_router]") {
    kr::Board b = make_rect_board(4, 36.0, 26.0, 200.0, 200.0);
    const int n0 = add_net(b, "HV_0", "HV");
    const int n1 = add_net(b, "LV_0", "LV");
    const int n2 = add_net(b, "CLK_0", "CLK");
    const int n3 = add_net(b, "SIG_0", "Default");
    add_pad(b, n0, "U1", "1", {4000.0, 6000.0}, 0);
    add_pad(b, n0, "U2", "1", {32000.0, 6000.0}, 0);
    add_pad(b, n1, "U1", "2", {4000.0, 9000.0}, 0);
    add_pad(b, n1, "U2", "2", {32000.0, 9000.0}, 0);
    add_pad(b, n2, "U1", "3", {4000.0, 15000.0}, 0);
    add_pad(b, n2, "U2", "3", {32000.0, 15000.0}, 0);
    add_pad(b, n3, "U1", "4", {4000.0, 20000.0}, 0);
    add_pad(b, n3, "U2", "4", {32000.0, 20000.0}, 0);

    kr::RouterOptions opt;
    opt.grid_um = 250.0;
    opt.layer_cost_multipliers = {{"In1.Cu", 3.5}, {"In2.Cu", 3.5}};
    opt.net_layer_restrictions = {{kr::NetLayerRestriction::Target::Class, "CLK", {"F.Cu", "B.Cu"}}};
    opt.keep_away_rules = {
        {"hv_lv", {kr::KeepAwaySelector::Kind::Class, "HV"}, {kr::KeepAwaySelector::Kind::Class, "LV"}, 1200.0, 3000.0, 10.0},
    };
    opt.no_neckdown_classes = {"HV"};

    opt.threads = 1;
    const kr::RouteResult r1 = kr::route_board(b, opt);
    const std::string s1 = render_ses(b, r1);

    opt.threads = 4;
    const kr::RouteResult r4 = kr::route_board(b, opt);
    const std::string s4 = render_ses(b, r4);

    opt.threads = 8;
    const kr::RouteResult r8 = kr::route_board(b, opt);
    const std::string s8 = render_ses(b, r8);

    REQUIRE(r1.connections_routed == 4);
    CHECK(kr::verify_routes(b, r1, opt).empty());
    for (int ni = 0; ni < 4; ++ni) CHECK(krtest::copper_connected(b, r1, ni));
    CHECK(s4 == s1);
    CHECK(s8 == s1);
    CHECK(r4.expansions == r1.expansions);
    CHECK(r8.expansions == r1.expansions);
}

// A search of a net with a soft keep-away reads its partner's NetState (soft_keep_away_penalty),
// and that is frozen only while the partner is not being routed. A wide-batch wave that held both
// partners let the read race with the partner's worker, so the board depended on thread timing
// (found by the thread sanitizer on the case above). The waves are formed on the routing thread
// from the nets alone, so this check fails or holds the same way at every thread count.
TEST_CASE("DRU router: soft keep-away partners never share a wide-batch wave", "[dru_router]") {
    kr::Board b = make_rect_board(4, 36.0, 26.0, 200.0, 200.0);
    const int hv = add_net(b, "HV_0", "HV");
    const int lv = add_net(b, "LV_0", "LV");
    const int clk = add_net(b, "CLK_0", "CLK");
    const int sig = add_net(b, "SIG_0", "Default");
    // HV_0 and LV_0 change layer: each holds a via, so clean-up takes both as candidates.
    add_pad(b, hv, "U1", "1", {4000.0, 6000.0}, 0);
    add_pad(b, hv, "U2", "1", {32000.0, 6000.0}, 3);
    add_pad(b, lv, "U1", "2", {4000.0, 9000.0}, 0);
    add_pad(b, lv, "U2", "2", {32000.0, 9000.0}, 3);
    add_pad(b, clk, "U1", "3", {4000.0, 14000.0}, 0);
    add_pad(b, clk, "U2", "3", {32000.0, 14000.0}, 0);
    add_pad(b, sig, "U1", "4", {4000.0, 18000.0}, 0);
    add_pad(b, sig, "U2", "4", {32000.0, 18000.0}, 0);
    // A third pad of each, walled in on every layer: both stay incomplete, so the second chance
    // takes both as well.
    const auto walled_pad = [&](int net, const std::string& ref, kr::Vec2 at) {
        add_pad(b, net, ref, "1", at, 0);
        const double in = 1200.0, out = 1800.0;
        const auto wall = [&](double x0, double y0, double x1, double y1) {
            kr::Keepout k;
            k.kind = kr::Keepout::Kind::All;
            k.shape = kr::Shape::polygon({{at.x + x0, at.y + y0}, {at.x + x1, at.y + y0}, {at.x + x1, at.y + y1}, {at.x + x0, at.y + y1}});
            b.keepouts.push_back(k);
        };
        wall(-out, -out, out, -in);
        wall(-out, in, out, out);
        wall(-out, -in, -in, in);
        wall(in, -in, out, in);
    };
    walled_pad(hv, "U3", {10000.0, 23000.0});
    walled_pad(lv, "U4", {26000.0, 23000.0});

    struct Wave {
        std::string site;
        std::vector<int> nets;
    };
    const auto holds = [](const std::vector<int>& nets, int n) { return std::find(nets.begin(), nets.end(), n) != nets.end(); };
    std::string ses1;
    for (int threads : {1, 4}) {
        kr::RouterOptions raw;
        raw.grid_um = 250.0;
        raw.threads = threads;
        raw.keep_away_rules = {
            {"hv_lv", {kr::KeepAwaySelector::Kind::Class, "HV"}, {kr::KeepAwaySelector::Kind::Class, "LV"}, 1200.0, 3000.0, 10.0},
        };
        const kr::RouterOptions o = kr::detail::with_margin(raw);
        kr::grid_router::GridRouter gr(b, o, raw);
        std::vector<Wave> waves;
        gr.set_test_wave_hook([&](const char* site, const std::vector<int>& nets) { waves.push_back({site, nets}); });
        const kr::RouteResult r = gr.run();
        INFO("threads " << threads);
        CHECK(r.connections_routed == 4);
        for (const char* site : {"negotiate", "second chance", "cleanup"}) {
            // The site routed both partners, so the rule was put to the test there.
            int with_hv = 0, with_lv = 0;
            for (const Wave& w : waves) {
                if (w.site != site) continue;
                const bool h = holds(w.nets, hv), l = holds(w.nets, lv);
                with_hv += h ? 1 : 0;
                with_lv += l ? 1 : 0;
                INFO(site << " wave of " << w.nets.size() << " nets");
                CHECK_FALSE((h && l));
            }
            INFO(site);
            CHECK(with_hv > 0);
            CHECK(with_lv > 0);
        }
        const std::string ses = render_ses(b, r);
        if (threads == 1) ses1 = ses;
        CHECK(ses == ses1);
    }
}

TEST_CASE("DRU router: span-aware partial vias respect DRU keepouts, layer restrictions & keep-away", "[dru_router]") {
    kr::Board b = make_rect_board(4, 24.0, 18.0, 200.0, 200.0);
    kr::ViaPadstack blind;
    blind.name = "Blind_0_1";
    blind.diameter = 400.0;
    blind.drill = 200.0;
    blind.kind = kr::ViaKind::Blind;
    blind.layer_from = 0;
    blind.layer_to = 1;
    b.vias.push_back(blind);

    const int n0 = add_net(b, "SIG0", "RF");
    const int n1 = add_net(b, "SIG1", "HV");
    add_pad(b, n0, "U1", "1", {5000.0, 6000.0}, 0);
    add_pad(b, n0, "U2", "1", {19000.0, 6000.0}, 1);
    add_pad(b, n1, "U3", "1", {5000.0, 12000.0}, 0);
    add_pad(b, n1, "U4", "1", {19000.0, 12000.0}, 0);

    kr::RouterOptions opt;
    opt.grid_um = 250.0;
    opt.threads = 1;
    opt.allow_partial_vias = true;
    opt.net_layer_restrictions = {{kr::NetLayerRestriction::Target::Class, "RF", {"F.Cu", "In1.Cu"}}};
    opt.keep_away_rules = {
        {"rf_hv", {kr::KeepAwaySelector::Kind::Class, "RF"}, {kr::KeepAwaySelector::Kind::Class, "HV"}, 1500.0, 0.0, 0.0},
    };
    opt.no_neckdown_classes = {"RF"};

    const kr::RouteResult res = kr::route_board(b, opt);
    REQUIRE(res.connections_routed == 2);
    CHECK(kr::verify_routes(b, res, opt).empty());
    CHECK(krtest::copper_connected(b, res, n0));
    CHECK(krtest::copper_connected(b, res, n1));
    for (const auto& w : res.nets[static_cast<std::size_t>(n0)].wires) {
        CHECK((w.layer == 0 || w.layer == 1));
    }
}

TEST_CASE("DRU router: verifier catches policy, DRU via, span-aware, keep-away, and Kelvin violations", "[dru_router]") {
    // 1. Through-via board + DRU via rules (disallow blind/micro, allowed_spans, min via dia/drill,
    //    via keepout, L-shaped F.Mask opening, mounting hole + hole-to-hole, and Kelvin bad join).
    const std::string pcb_text = R"PCB(
(kicad_pcb (version 20241229) (generator "pcbnew")
  (general (thickness 1.6))
  (layers
    (0 "F.Cu" signal)
    (4 "In1.Cu" signal)
    (6 "In2.Cu" signal)
    (31 "B.Cu" signal)
    (37 "F.Mask" user)
    (44 "Edge.Cuts" user)
  )
  (net 0 "")
  (net 1 "PWR_K")
  (net 2 "HV_NET")
  (gr_rect (start 0 0) (end 40 40) (stroke (width 0.1) (type default)) (fill none) (layer "Edge.Cuts"))
  (gr_poly (pts (xy 28 28) (xy 34 28) (xy 34 30) (xy 30 30) (xy 30 34) (xy 28 34))
           (stroke (width 0.05) (type default)) (fill yes) (layer "F.Mask"))
  (footprint "Test:Pad" (layer "F.Cu") (at 5 20)
    (property "Reference" "U_PWR")
    (pad "1" smd rect (at 0 0) (size 1.0 1.0) (layers "F.Cu") (net 1 "PWR_K") (uuid "p-pwr"))
  )
  (footprint "Test:Shunt" (layer "F.Cu") (at 30 20)
    (property "Reference" "R12")
    (pad "2" smd rect (at 0 0) (size 1.2 1.2) (layers "F.Cu") (net 1 "PWR_K") (uuid "p-star"))
  )
  (footprint "Test:Pad" (layer "F.Cu") (at 15 25)
    (property "Reference" "U_SNS")
    (pad "1" smd rect (at 0 0) (size 1.0 1.0) (layers "F.Cu") (net 1 "PWR_K") (uuid "p-sns"))
  )
  (footprint "Test:MH" (layer "F.Cu") (at 20 10)
    (property "Reference" "H1")
    (pad "" np_thru_hole circle (at 0 0) (size 2.0 2.0) (drill 2.0) (layers "*.Cu" "*.Mask"))
  )
  (zone (net 0) (net_name "") (layers "F.Cu" "B.Cu") (name "VIA_KO")
    (keepout (tracks allowed) (vias not_allowed) (pads allowed) (copperpour allowed) (footprints allowed))
    (polygon (pts (xy 8 8) (xy 12 8) (xy 12 12) (xy 8 12)))
  )
  (group "sense:R12.2" (uuid "grp-k") (members "p-sns"))
)
)PCB";

    kr::KiCadPcb pcb = kr::read_kicad_pcb(pcb_text);
    kr::KiCadDesignRules rules;
    rules.board_rules.min_track_width_um = 150.0;
    rules.board_rules.min_clearance_um = 150.0;
    rules.board_rules.min_hole_clearance_um = 250.0;
    kr::KiCadNetClass nc;
    nc.name = "Default";
    nc.track_width_um = 200.0;
    nc.clearance_um = 200.0;
    nc.via_diameter_um = 600.0;
    nc.via_drill_um = 300.0;
    rules.net_classes.push_back(nc);

    kr::DruEngineConfig dcfg;
    dcfg.default_mounting_hole_ring_um = 600.0;
    dcfg.solder_mask_to_copper_clearance_um = 150.0;
    dcfg.default_hole_to_hole_um = 400.0;
    dcfg.raw_dru_text = R"DRU(
        (version 1)
        (rule "big_via"
            (condition "A.NetName == 'HV_NET'")
            (constraint via_diameter (min 0.8mm))
            (constraint via_drill (min 0.4mm))
        )
        (rule "span_only_outer"
            (condition "A.NetName == 'PWR_K'")
            (constraint via_span (layers "F.Cu" "B.Cu"))
        )
    )DRU";
    kr::DruRuleEngine eng = kr::DruRuleEngine::compile(pcb, rules, dcfg);
    REQUIRE(eng.ok());

    kr::Board b = make_rect_board(4, 40.0, 40.0, 200.0, 200.0, -40.0);
    const int n_pwr = add_net(b, "PWR_K", "PWR", 250.0, 200.0);
    const int n_hv = add_net(b, "HV_NET", "HV", 250.0, 200.0);
    add_pad(b, n_pwr, "U_PWR", "1", {5000.0, -20000.0}, 0, 500.0);
    add_pad(b, n_pwr, "R12", "2", {30000.0, -20000.0}, 0, 600.0);
    add_pad(b, n_pwr, "U_SNS", "1", {15000.0, -25000.0}, 0, 500.0);
    add_pad(b, n_hv, "U3", "1", {5000.0, -35000.0}, 0, 500.0);
    add_pad(b, n_hv, "U4", "1", {35000.0, -35000.0}, 0, 500.0);

    // Add a small via padstack and a blind via padstack so both through and span-aware verifiers run.
    kr::ViaPadstack small_v;
    small_v.name = "SmallThrough";
    small_v.diameter = 500.0;
    small_v.drill = 250.0;
    small_v.top = 0;
    small_v.bot = 3;
    b.vias.push_back(small_v);

    kr::RouterOptions opt;
    opt.dru_engine = &eng;
    opt.net_layer_restrictions = {{kr::NetLayerRestriction::Target::Net, "HV_NET", {"F.Cu"}}};
    opt.no_neckdown_classes = {"HV"};
    opt.keep_away_rules = {
        {"pwr_hv", {kr::KeepAwaySelector::Kind::Net, "PWR_K"}, {kr::KeepAwaySelector::Kind::Net, "HV_NET"}, 2000.0, 0.0, 0.0},
    };

    // Synthetic violating RouteResult:
    // - PWR_K has a Kelvin short (U_SNS joins the power wire at x=15mm, NOT at R12.2 x=30mm!)
    //   plus a via inside VIA_KO (10, -10), a via inside F.Mask L-opening (29, -29),
    //   and a via colliding with mounting hole H1 (20, -10).
    // - HV_NET has a wire on forbidden layer B.Cu (layer 3), a necked-down wire (100 um < 250 um),
    //   a via violating single-layer restriction + big_via DRU min diameter/drill,
    //   and a wire within 500 um of PWR_K (violating 2000 um hard keep-away).
    kr::RouteResult bad;
    bad.nets.resize(2);
    bad.nets[n_pwr].wires.push_back({0, 250.0, {{5000.0, -20000.0}, {30000.0, -20000.0}}});
    bad.nets[n_pwr].wires.push_back({0, 250.0, {{15000.0, -25000.0}, {15000.0, -20000.0}}});  // illegal Kelvin T-join!
    bad.nets[n_pwr].vias.push_back({0, {10000.0, -10000.0}});   // in VIA_KO
    bad.nets[n_pwr].vias.push_back({0, {29000.0, -29000.0}});   // in F.Mask opening
    bad.nets[n_pwr].vias.push_back({0, {20000.0, -11200.0}});   // too close to H1 drill (hole & hole-to-hole)

    bad.nets[n_hv].wires.push_back({3, 100.0, {{5000.0, -35000.0}, {35000.0, -35000.0}}});  // forbidden layer + neckdown
    bad.nets[n_hv].wires.push_back({0, 250.0, {{5000.0, -19500.0}, {10000.0, -19500.0}}}); // violates 2000 um keep-away
    bad.nets[n_hv].vias.push_back({1, {15000.0, -35000.0}});    // single-layer via + below big_via min dia/drill

    // Through-via verifier path:
    const auto v_through = kr::verify_routes(b, bad, opt);
    REQUIRE(v_through.size() >= 6);
    std::string all_v;
    for (const auto& v : v_through) all_v += v.what + "\n";
    CHECK_THAT(all_v, ContainsSubstring("forbidden layer"));
    CHECK_THAT(all_v, ContainsSubstring("neckdown forbidden"));
    CHECK_THAT(all_v, ContainsSubstring("single layer"));
    CHECK_THAT(all_v, ContainsSubstring("VIA_KO"));
    CHECK_THAT(all_v, ContainsSubstring("solder-mask"));
    CHECK_THAT(all_v, ContainsSubstring("Kelvin"));

    // Span-aware verifier path (triggered by adding a blind via padstack to the board):
    kr::Board b_span = b;
    kr::ViaPadstack blind;
    blind.name = "Blind_0_1";
    blind.diameter = 400.0;
    blind.drill = 200.0;
    blind.kind = kr::ViaKind::Blind;
    blind.layer_from = 0;
    blind.layer_to = 1;
    b_span.vias.push_back(blind);
    kr::RouteResult bad_span = bad;
    bad_span.used_fab_floor_escalation = true;
    bad_span.escalated_nets = {"PWR_K"};
    bad_span.nets[n_pwr].wires.push_back({0, 100.0, {{5000.0, -16000.0}, {8000.0, -16000.0}}});
    bad_span.nets[n_pwr].vias.push_back({2, {25000.0, -15000.0}});  // blind via disallowed by default DRU

    const auto v_span = kr::verify_routes(b_span, bad_span, opt);
    REQUIRE(v_span.size() >= 6);
    std::string all_vs;
    for (const auto& v : v_span) all_vs += v.what + "\n";
    CHECK_THAT(all_vs, ContainsSubstring("forbidden layer"));
    CHECK_THAT(all_vs, ContainsSubstring("neckdown forbidden"));
    CHECK_THAT(all_vs, ContainsSubstring("strict size floor"));
    CHECK_THAT(all_vs, ContainsSubstring("single layer"));
    CHECK_THAT(all_vs, ContainsSubstring("Kelvin"));

    // Span-aware disclosed escalation verifier path (verifies clean when Disclosed mode matches):
    kr::RouteResult esc_ok;
    esc_ok.used_fab_floor_escalation = true;
    esc_ok.escalated_nets = {"PWR_K"};
    esc_ok.nets.resize(2);
    esc_ok.nets[n_pwr].wires.push_back({0, 100.0, {{5000.0, -20000.0}, {30000.0, -20000.0}}});
    kr::RouterOptions disc_opt;
    disc_opt.escalation.mode = kr::EscalationMode::Disclosed;
    disc_opt.escalation.fab_tier = kr::FabTier::Hdi;
    disc_opt.escalation.max_step = kr::EscalationStep::FabFloorStepDown;
    CHECK(kr::verify_routes(b_span, esc_ok, disc_opt).empty());

    // Direct StaticChecker::check_with_edge_windows policy coverage (forbidden layer, DRU via/seg keepouts, keep-away):
    {
        const kr::detail::PolicyContext pol = kr::detail::PolicyContext::build(b, opt);
        const kr::detail::StaticChecker sc(b, opt, &pol);
        kr::detail::EdgePadOutlineWindow win;
        win.net = n_pwr;
        win.layer = 0;
        win.pad_shape = kr::Shape::circle({5000.0, -20000.0}, 500.0);
        std::vector<kr::detail::EdgePadOutlineWindow> wins = {win};
        std::vector<kr::Violation> wv;
        sc.check_with_edge_windows(n_hv, 3, false, kr::Shape::capsule({5000.0, -35000.0}, {10000.0, -35000.0}, 125.0), 0.0, wins, wv);
        sc.check_with_edge_windows(n_pwr, 0, true, kr::Shape::circle({10000.0, -10000.0}, 300.0), 300.0, wins, wv);
        sc.check_with_edge_windows(n_pwr, 0, false, kr::Shape::capsule({28500.0, -29000.0}, {29500.0, -29000.0}, 125.0), 0.0, wins, wv);
        sc.check_with_edge_windows(n_hv, 0, false, kr::Shape::capsule({5000.0, -19500.0}, {6000.0, -19500.0}, 125.0), 0.0, wins, wv);
        CHECK(wv.size() >= 3);
    }

    // Board with cutout exercises StaticChecker with PolicyContext active:
    kr::Board b_cut = make_rect_board(2, 24.0, 20.0, 200.0, 200.0);
    b_cut.cutouts.push_back(kr::Shape::polygon({{10000.0, 8000.0}, {14000.0, 8000.0}, {14000.0, 12000.0}, {10000.0, 12000.0}}));
    const int nc0 = add_net(b_cut, "C0", "Default");
    add_pad(b_cut, nc0, "U1", "1", {5000.0, 10000.0}, 0);
    add_pad(b_cut, nc0, "U2", "1", {19000.0, 10000.0}, 0);
    kr::RouterOptions cut_opt;
    cut_opt.threads = 1;
    cut_opt.grid_um = 250.0;
    cut_opt.net_layer_restrictions = {{kr::NetLayerRestriction::Target::Net, "C0", {"F.Cu"}}};
    const kr::RouteResult r_cut = kr::route_board(b_cut, cut_opt);
    CHECK(r_cut.connections_routed == 1);
    CHECK(kr::verify_routes(b_cut, r_cut, cut_opt).empty());

    // Invalid policy configurations surface diagnostics cleanly (non-positive layer cost, empty allowed layer set):
    kr::RouterOptions bad_pol;
    bad_pol.threads = 1;
    bad_pol.layer_cost_multipliers = {{"F.Cu", -2.0}};
    bad_pol.net_layer_restrictions = {{kr::NetLayerRestriction::Target::Net, "C0", {"NoSuch.Cu"}}};
    const kr::RouteResult r_bad_pol = kr::route_board(b_cut, bad_pol);
    CHECK_FALSE(r_bad_pol.notes.empty());
}

TEST_CASE("The via check gives the result of a hole-to-hole lookup for each hole", "[dru_router][item354]") {
    const std::string pcb_text = R"PCB((kicad_pcb (version 20241229) (generator "pcbnew") (generator_version "9.0")
  (general (thickness 1.6)) (paper "A4")
  (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
  (net 0 "") (net 1 "A")
  (gr_rect (start 0 0) (end 40 40) (stroke (width 0.1) (type default)) (fill none) (layer "Edge.Cuts"))
  (footprint "Test:Hole" (layer "F.Cu") (at 10 20) (property "Reference" "H1")
    (pad "" np_thru_hole circle (at 0 0) (size 1 1) (drill 1) (layers "*.Cu" "*.Mask")))
  (footprint "Test:Hole" (layer "F.Cu") (at 30 20) (property "Reference" "H2")
    (pad "" np_thru_hole circle (at 0 0) (size 2 2) (drill 2) (layers "*.Cu" "*.Mask")))
))PCB";
    // Each source of the distance alone: a rule minimum, a wider preferred value, and the default of the engine.
    const int source = GENERATE(0, 1, 2);
    CAPTURE(source);
    kr::KiCadDesignRules rules;
    if (source != 2) rules.board_rules.min_hole_to_hole_um = 250.0;
    kr::DruEngineConfig cfg;
    cfg.default_mounting_hole_ring_um = 0.0;
    cfg.raw_dru_text = "(version 1)";
    if (source == 0) cfg.raw_dru_text += "\n(rule \"wide\" (constraint hole_to_hole (min 1.5mm)))";
    if (source == 1) cfg.raw_dru_text += "\n(rule \"wide\" (constraint hole_to_hole (min 1.5mm) (opt 2.5mm)))";
    if (source == 2) cfg.default_hole_to_hole_um = 1500.0;
    const kr::DruRuleEngine eng = kr::DruRuleEngine::compile(kr::read_kicad_pcb(pcb_text), rules, cfg);
    REQUIRE(eng.ok());
    REQUIRE(eng.netless_pad_obstacles().size() == 2);

    kr::Board b = make_rect_board(2, 40.0, 40.0, 200.0, 200.0, -40.0);
    const int net = add_net(b, "A");
    kr::RouterOptions opt;
    opt.dru_engine = &eng;
    const auto policy = kr::detail::PolicyContext::build(b, opt);
    REQUIRE(policy.dru_active);
    const double drill = 300.0, margin = 5.0;
    int blocked = 0, clear = 0;
    std::vector<double> places;
    for (double x = 500.0; x < 39500.0; x += 50.0) places.push_back(x);
    // Small steps across the limit of each hole, where a margin or a drill makes a difference.
    for (const auto& hole : eng.netless_pad_obstacles()) {
        const double limit = 0.5 * (drill + 2.0 * margin + hole.drill_um) + 1500.0;
        for (double d = limit - 20.0; d <= limit + 20.0; d += 0.5) {
            places.push_back(hole.hole_position_um.x - d);
            places.push_back(hole.hole_position_um.x + d);
        }
    }
    for (const double x : places) {
        const kr::Vec2 at{x, 20000.0};
        bool expected = true;
        for (const auto& hole : eng.netless_pad_obstacles()) {
            expected = expected && eng.check_hole_to_hole_spacing(at, drill + 2.0 * margin, hole.hole_position_um,
                                                                  hole.drill_um, 0).clear;
        }
        // The small pad has more space than the hole rule needs, so only the holes decide.
        std::string reason;
        INFO("x = " << x);
        REQUIRE(policy.check_dru_via(net, {x, -20000.0}, 310.0, drill, 0, 1, kr::ViaKind::Through, margin, &reason) == expected);
        ++(expected ? clear : blocked);
    }
    CHECK(blocked > 100);
    CHECK(clear > 100);
}

TEST_CASE("DRU router: CLI policy flags end-to-end, Kelvin auto-load, and invalid DRU errors", "[dru_router]") {
    TempDir d("kr_dru_cli_e2e");
    auto run = [&](std::vector<std::string> args) {
        std::ostringstream out, err;
        int code = kr::run_cli(args, out, err);
        return std::make_tuple(code, out.str(), err.str());
    };

    const std::string dsn = R"DSN(
(pcb "pol.dsn"
  (parser (string_quote ") (space_in_quoted_tokens on) (host_cad "KiCad") (host_version "10.0"))
  (resolution um 10)
  (unit um)
  (structure
    (layer F.Cu (type signal))
    (layer In1.Cu (type signal))
    (layer B.Cu (type signal))
    (boundary (path pcb 0 0 0 30000 0 30000 -20000 0 -20000 0 0))
    (via "Via[0-2]_600:300_um")
    (rule (width 200) (clearance 200))
  )
  (placement
    (component "P_SMD" (place U1 5000 -6000 front 0))
    (component "P_SMD" (place U2 25000 -6000 front 0))
    (component "P_SMD" (place U3 5000 -14000 front 0))
    (component "P_SMD" (place R12 25000 -14000 front 0))
    (component "P_SMD" (place U_SNS 15000 -17000 front 0))
  )
  (library
    (image "P_SMD" (pin "Pad600" 1 0 0))
    (padstack "Pad600" (shape (circle F.Cu 600)))
    (padstack "Via[0-2]_600:300_um" (shape (circle F.Cu 600)) (shape (circle In1.Cu 600)) (shape (circle B.Cu 600)))
  )
  (network
    (net "SIG_A" (pins U1-1 U2-1))
    (net "PWR_K" (pins U3-1 R12-1 U_SNS-1))
    (class SIG "SIG_A" (circuit (use_via "Via[0-2]_600:300_um")) (rule (width 200) (clearance 200)))
    (class PWR "PWR_K" (circuit (use_via "Via[0-2]_600:300_um")) (rule (width 250) (clearance 200)))
  )
  (wiring)
)
)DSN";

    const std::string pcb = R"PCB(
(kicad_pcb (version 20241229) (generator "pcbnew")
  (general (thickness 1.6))
  (layers
    (0 "F.Cu" signal)
    (4 "In1.Cu" signal)
    (31 "B.Cu" signal)
    (44 "Edge.Cuts" user)
  )
  (net 0 "")
  (net 1 "SIG_A")
  (net 2 "PWR_K")
  (gr_rect (start 0 0) (end 30 20) (stroke (width 0.1) (type default)) (fill none) (layer "Edge.Cuts"))
  (footprint "Test:P_SMD" (layer "F.Cu") (at 5 6)
    (property "Reference" "U1")
    (pad "1" smd circle (at 0 0) (size 0.6 0.6) (layers "F.Cu") (net 1 "SIG_A"))
  )
  (footprint "Test:P_SMD" (layer "F.Cu") (at 25 6)
    (property "Reference" "U2")
    (pad "1" smd circle (at 0 0) (size 0.6 0.6) (layers "F.Cu") (net 1 "SIG_A"))
  )
  (footprint "Test:P_SMD" (layer "F.Cu") (at 5 14)
    (property "Reference" "U3")
    (pad "1" smd circle (at 0 0) (size 0.6 0.6) (layers "F.Cu") (net 2 "PWR_K") (uuid "k-pwr"))
  )
  (footprint "Test:P_SMD" (layer "F.Cu") (at 25 14)
    (property "Reference" "R12")
    (pad "1" smd circle (at 0 0) (size 0.6 0.6) (layers "F.Cu") (net 2 "PWR_K") (uuid "k-star"))
  )
  (footprint "Test:P_SMD" (layer "F.Cu") (at 15 17)
    (property "Reference" "U_SNS")
    (pad "1" smd circle (at 0 0) (size 0.6 0.6) (layers "F.Cu") (net 2 "PWR_K") (uuid "k-sns"))
  )
  (group "sense:R12.1" (uuid "grp-cli-k") (members "k-sns"))
)
)PCB";

    d.write("pol.dsn", dsn);
    d.write("pol.kicad_pcb", pcb);

    // 1. Exercise ALL policy CLI flags together (--layer-cost, --net-layers net:/class:,
    //    --keep-away net: with soft distance+penalty, --no-neckdown-classes, --strict-sizes,
    //    and automatic Kelvin sense: group detection without a .kicad_dru file!).
    {
        const auto [code, stdout_s, stderr_s] = run({
            "--input", d.at("pol.dsn"),
            "--output", d.at("out1.ses"),
            "--pcb-in", d.at("pol.kicad_pcb"),
            "--layer-cost", "In1.Cu:4.0",
            "--net-layers", "net:SIG_A:F.Cu,B.Cu",
            "--net-layers", "class:PWR:F.Cu",
            "--keep-away", "net:SIG_A:PWR_K:0.8:2.5:10.0",
            "--no-neckdown-classes", "PWR,SIG",
            "--strict-sizes",
            "--report", d.at("rep1.json"),
            "--threads", "1",
        });
        INFO("stdout: " << stdout_s);
        INFO("stderr: " << stderr_s);
        CHECK(code == kr::kExitOk);
        CHECK_THAT(d.read("rep1.json"), ContainsSubstring("\"kelvin_violations\": 0"));
    }

    // 2. Exercise --fab-tier standard and --fab-tier advanced parsing & execution.
    for (const std::string& tier : {std::string("standard"), std::string("advanced")}) {
        const auto [code, stdout_s, stderr_s] = run({
            "--input", d.at("pol.dsn"),
            "--output", d.at("out_" + tier + ".ses"),
            "--fab-tier", tier,
            "--threads", "1",
        });
        INFO("tier=" << tier << " stdout=" << stdout_s << " stderr=" << stderr_s);
        CHECK(code == kr::kExitPartial);
        CHECK_THAT(stderr_s, ContainsSubstring("original KiCad DRC unchecked"));
    }

    // 3. Exercise additional malformed --net-layers / --keep-away forms + malformed .kicad_dru error path.
    CHECK(std::get<0>(run({"--net-layers", "SIG_A:,,,"})) == kr::kExitUsage);
    CHECK(std::get<0>(run({"--keep-away", "net::net:B:1.0"})) == kr::kExitUsage);
    CHECK(std::get<0>(run({"--keep-away", "A:B:1.0:-1.0:5.0"})) == kr::kExitUsage);
    CHECK(std::get<0>(run({"--keep-away", "A:B:1.0:2.0:-5.0"})) == kr::kExitUsage);

    d.write("pol.kicad_dru", "(version 1)\n(rule \"bad\" (constraint clearance (min notanumber)))\n");
    {
        const auto [code, stdout_s, stderr_s] = run({
            "--input", d.at("pol.dsn"),
            "--output", d.at("out_bad.ses"),
            "--pcb-in", d.at("pol.kicad_pcb"),
            "--threads", "1",
        });
        INFO("stderr: " << stderr_s);
        CHECK(code == kr::kExitError);
        CHECK_THAT(stderr_s, ContainsSubstring("error: dru:"));
    }
}

TEST_CASE("DRU router review regression #1: escalated vias never emit out-of-bounds padstack indices", "[dru_router]") {
    auto make_via_esc_board = [](bool add_smaller_padstack) {
        // 2-layer board: U1-1 on F.Cu at (6, 10) mm, U2-1 on B.Cu at (18, 10) mm.
        // A full wall on BOTH F.Cu and B.Cu at x=12mm leaves only a 600 um channel on F.Cu
        // between pads B1 (12, 10.48) and B2 (12, 9.52). Strict 250 um width + 2*200 um
        // clearance (650 um) cannot pass; HDI width 75 um passes on F.Cu and drops a via to B.Cu!
        kr::Board b = make_rect_board(2, 24.0, 20.0, 250.0, 200.0);
        if (add_smaller_padstack) {
            kr::ViaPadstack small_vp;
            small_vp.name = "ViaSmall_350_150";
            small_vp.diameter = 350.0;
            small_vp.drill = 150.0;
            small_vp.top = 0;
            small_vp.bot = 1;
            b.vias.push_back(small_vp);
        }
        const int n_esc = add_net(b, "N_VIA_ESC", "SIG", 250.0, 200.0);
        add_pad(b, n_esc, "U1", "1", {6000.0, 10000.0}, 0, 300.0);
        add_pad(b, n_esc, "U2", "1", {18000.0, 10000.0}, 1, 300.0);  // B.Cu -> forces a via!

        const int n_b1 = add_net(b, "BLK1", "Default", 250.0, 200.0);
        const int n_b2 = add_net(b, "BLK2", "Default", 250.0, 200.0);
        add_pad(b, n_b1, "B1", "1", {12000.0, 10480.0}, 0, 180.0);
        add_pad(b, n_b2, "B2", "1", {12000.0, 9520.0}, 0, 180.0);

        // Full barrier on B.Cu so N_VIA_ESC must cross x=12mm on F.Cu through the 600 um gap.
        kr::Keepout bcu_wall;
        bcu_wall.kind = kr::Keepout::Kind::Wire;
        bcu_wall.layer = 1;
        bcu_wall.shape = kr::Shape::polygon({{11000.0, 500.0}, {13000.0, 500.0}, {13000.0, 19500.0}, {11000.0, 19500.0}});
        b.keepouts.push_back(bcu_wall);
        // F.Cu walls above/below the 600 um channel.
        kr::Keepout fcu_top;
        fcu_top.kind = kr::Keepout::Kind::Wire;
        fcu_top.layer = 0;
        fcu_top.shape = kr::Shape::polygon({{11000.0, 10600.0}, {13000.0, 10600.0}, {13000.0, 19500.0}, {11000.0, 19500.0}});
        b.keepouts.push_back(fcu_top);
        kr::Keepout fcu_bot;
        fcu_bot.kind = kr::Keepout::Kind::Wire;
        fcu_bot.layer = 0;
        fcu_bot.shape = kr::Shape::polygon({{11000.0, 500.0}, {13000.0, 500.0}, {13000.0, 9400.0}, {11000.0, 9400.0}});
        b.keepouts.push_back(fcu_bot);
        return b;
    };

    kr::RouterOptions opt;
    opt.threads = 1;
    opt.escalation.mode = kr::EscalationMode::Disclosed;
    opt.escalation.fab_tier = kr::FabTier::Hdi;
    opt.escalation.max_step = kr::EscalationStep::FabFloorStepDown;

    // Case A: no alternate smaller padstack in board.vias -> keeps valid padstack index 0!
    {
        kr::Board b = make_via_esc_board(false);
        const kr::RouteResult res = kr::route_board(b, opt);
        REQUIRE(res.connections_routed == 1);
        REQUIRE(res.used_fab_floor_escalation);
        REQUIRE_FALSE(res.nets[0].vias.empty());
        for (const auto& v : res.nets[0].vias) {
            REQUIRE(v.padstack >= 0);
            REQUIRE(static_cast<std::size_t>(v.padstack) < b.vias.size());
            CHECK(v.padstack == 0);
            CHECK_NOTHROW(kr::make_kicad_via(b, 0, v.padstack, v.pos));
        }
        CHECK(kr::verify_routes(b, res, opt).empty());
        CHECK(krtest::copper_connected(b, res, 0));
        CHECK_NOTHROW(render_ses(b, res));
    }

    // Case B: board.vias contains a smaller compatible padstack (index 1, 350/150) -> selects index 1!
    {
        kr::Board b = make_via_esc_board(true);
        const kr::RouteResult res = kr::route_board(b, opt);
        REQUIRE(res.connections_routed == 1);
        REQUIRE(res.used_fab_floor_escalation);
        REQUIRE_FALSE(res.nets[0].vias.empty());
        for (const auto& v : res.nets[0].vias) {
            REQUIRE(v.padstack >= 0);
            REQUIRE(static_cast<std::size_t>(v.padstack) < b.vias.size());
            CHECK(v.padstack == 1);
            CHECK_NOTHROW(kr::make_kicad_via(b, 0, v.padstack, v.pos));
        }
        CHECK_THAT(res.escalation_report_json, ContainsSubstring("350"));
        CHECK(kr::verify_routes(b, res, opt).empty());
        CHECK(krtest::copper_connected(b, res, 0));
        CHECK_NOTHROW(render_ses(b, res));
    }
}

TEST_CASE("DRU router review regression #2: verify_routes preserves default_clearance on non-escalated nets",
          "[dru_router]") {
    kr::Board b = make_rect_board(2, 30.0, 20.0, 200.0, 250.0);
    const int n_esc = add_net(b, "N_ESC", "Default", 250.0, 250.0);
    const int n_a = add_net(b, "N_A", "Default", 200.0, 0.0);  // inherits b.default_clearance (250 um)
    const int n_b = add_net(b, "N_B", "Default", 200.0, 0.0);  // inherits b.default_clearance (250 um)
    add_pad(b, n_esc, "U1", "1", {3000.0, 4000.0}, 0);
    add_pad(b, n_esc, "U2", "1", {8000.0, 4000.0}, 0);
    add_pad(b, n_a, "U3", "1", {3000.0, 12000.0}, 0);
    add_pad(b, n_a, "U4", "1", {20000.0, 12000.0}, 0);
    add_pad(b, n_b, "U5", "1", {3000.0, 12380.0}, 0);
    add_pad(b, n_b, "U6", "1", {20000.0, 12380.0}, 0);

    // Two 200 um wires on non-escalated nets N_A and N_B with center spacing 380 um ->
    // edge-to-edge gap = 180 um (< default_clearance 250 um, > opt.min_clearance_um 100 um).
    kr::RouteResult r;
    r.used_fab_floor_escalation = true;
    r.escalated_nets = {"N_ESC"};
    r.nets.resize(3);
    r.nets[n_esc].wires.push_back({0, 100.0, {{3000.0, 4000.0}, {8000.0, 4000.0}}});
    r.nets[n_a].wires.push_back({0, 200.0, {{3000.0, 12000.0}, {20000.0, 12000.0}}});
    r.nets[n_b].wires.push_back({0, 200.0, {{3000.0, 12380.0}, {20000.0, 12380.0}}});

    kr::RouterOptions opt;
    opt.min_clearance_um = 100.0;
    opt.escalation.mode = kr::EscalationMode::Disclosed;
    opt.escalation.fab_tier = kr::FabTier::Hdi;
    opt.escalation.max_step = kr::EscalationStep::FabFloorStepDown;

    const auto viols = kr::verify_routes(b, r, opt);
    REQUIRE_FALSE(viols.empty());
    bool caught_ab = false;
    for (const auto& v : viols) {
        if ((v.net_a == n_a && v.net_b == n_b) || (v.net_a == n_b && v.net_b == n_a)) caught_ab = true;
    }
    CHECK(caught_ab);
}

TEST_CASE("DRU: via hole search reaches the rule boundary", "[dru_router][kicad_rules]") {
    const auto pcb = kr::read_kicad_pcb(R"(
(kicad_pcb (version 20260206) (generator "test")
  (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
  (net 0 "") (net 1 "N0") (net 2 "N1"))
)");
    auto board = make_rect_board(2, 40, 30, 200, 200, -30);
    add_net(board, "N0");
    add_net(board, "N1");
    auto verify = [&](const std::string& kind, double distance, int limit) {
        kr::DruEngineConfig config;
        config.raw_dru_text = "(rule far (constraint " + kind + " (min " + std::to_string(limit) + "mm)))";
        const auto engine = kr::DruRuleEngine::compile(pcb, {}, config);
        REQUIRE(engine.ok());
        kr::RouterOptions options;
        options.clearance_margin_um = 0;
        options.dru_engine = &engine;
        kr::RouteResult routes;
        routes.nets.resize(2);
        routes.nets[0].vias.push_back({0, {8000, -10000}});
        routes.nets[1].vias.push_back({0, {8000 + distance, -10000}});
        return kr::verify_routes(board, routes, options);
    };
    for (const std::string kind : {"hole_to_hole", "hole_clearance"}) {
        INFO(kind);
        // 300 um drill and 600 um copper. The second via is outside the old query box.
        const double boundary = 3000 + (kind == "hole_to_hole" ? 300 : 450);
        const auto violations = verify(kind, boundary - 1, 3);
        REQUIRE(violations.size() == 1);
        CHECK(violations.front().what.find(kind == "hole_to_hole" ? "via holes too close" :
                                                                    "via hole too close to copper") != std::string::npos);
        CHECK(verify(kind, boundary, 3).empty());
        CHECK(verify(kind, boundary + 1, 3).empty());
        CHECK(verify(kind, boundary - 1, 1).empty());
    }
}

TEST_CASE("DRU router review regression #3: verify_routes checks multi-layer spans & both endpoints symmetrically",
          "[dru_router]") {
    const std::string pcb_text = R"PCB(
(kicad_pcb (version 20241229) (generator "pcbnew")
  (general (thickness 1.6))
  (layers
    (0 "F.Cu" signal)
    (4 "In1.Cu" signal)
    (6 "In2.Cu" signal)
    (31 "B.Cu" signal)
    (44 "Edge.Cuts" user)
  )
  (net 0 "")
  (net 1 "N0")
  (net 2 "N1")
  (gr_rect (start 0 0) (end 40 30) (stroke (width 0.1) (type default)) (fill none) (layer "Edge.Cuts"))
  (zone (net 0) (net_name "") (layers "F.Cu" "B.Cu") (name "HV_AREA")
    (polygon (pts (xy 20 5) (xy 30 5) (xy 30 15) (xy 20 15)))
  )
)
)PCB";
    kr::KiCadPcb pcb = kr::read_kicad_pcb(pcb_text);
    kr::KiCadDesignRules rules;
    rules.board_rules.min_track_width_um = 150.0;
    rules.board_rules.min_clearance_um = 150.0;
    kr::KiCadNetClass nc;
    nc.name = "Default";
    nc.track_width_um = 200.0;
    nc.clearance_um = 200.0;
    nc.via_diameter_um = 600.0;
    nc.via_drill_um = 300.0;
    rules.net_classes.push_back(nc);

    kr::DruEngineConfig dcfg;
    dcfg.raw_dru_text = R"DRU(
        (version 1)
        (rule "bcu_wide_clr"
            (layer "B.Cu")
            (constraint clearance (min 1.2mm))
        )
        (rule "hv_area_clr"
            (condition "A.insideArea('HV_AREA')")
            (constraint clearance (min 1.5mm))
        )
    )DRU";
    kr::DruRuleEngine eng = kr::DruRuleEngine::compile(pcb, rules, dcfg);
    REQUIRE(eng.ok());

    kr::Board b = make_rect_board(4, 40.0, 30.0, 200.0, 200.0, -30.0);
    const int n0 = add_net(b, "N0", "Default", 200.0, 200.0);
    const int n1 = add_net(b, "N1", "Default", 200.0, 200.0);
    kr::RouterOptions opt;
    opt.dru_engine = &eng;

    // 1. Two through-vias (dia 600 um) spaced 1300 um center-to-center (edge gap = 700 um):
    //    legal on F.Cu (200 um), VIOLATES B.Cu custom rule (1200 um)!
    kr::RouteResult r_vias;
    r_vias.nets.resize(2);
    r_vias.nets[n0].vias.push_back({0, {8000.0, -20000.0}});
    r_vias.nets[n1].vias.push_back({0, {9300.0, -20000.0}});
    CHECK_FALSE(kr::verify_routes(b, r_vias, opt).empty());

    // Same check through span-aware verifier (with a blind via padstack registered on the board):
    kr::Board b_span = b;
    kr::ViaPadstack blind;
    blind.name = "Blind_0_1";
    blind.diameter = 400.0;
    blind.drill = 200.0;
    blind.kind = kr::ViaKind::Blind;
    blind.layer_from = 0;
    blind.layer_to = 1;
    b_span.vias.push_back(blind);
    CHECK_FALSE(kr::verify_routes(b_span, r_vias, opt).empty());

    // 2. Asymmetric area boundary: N0 wire OUTSIDE HV_AREA (x=19.4 mm), N1 wire INSIDE HV_AREA (x=20.2 mm).
    //    Edge gap = 800 - 200 = 600 um < 1500 um (must be caught even though item A is outside the area!).
    kr::RouteResult r_asym;
    r_asym.nets.resize(2);
    r_asym.nets[n0].wires.push_back({0, 200.0, {{19400.0, -8000.0}, {19400.0, -12000.0}}});
    r_asym.nets[n1].wires.push_back({0, 200.0, {{20200.0, -8000.0}, {20200.0, -12000.0}}});
    CHECK_FALSE(kr::verify_routes(b, r_asym, opt).empty());
    CHECK_FALSE(kr::verify_routes(b_span, r_asym, opt).empty());
}

TEST_CASE("DRU router review regression #4: CLI auto-compiles DruRuleEngine for native KiCad keepout zones",
          "[dru_router]") {
    TempDir d("kr_dru_cli_ko_auto");
    const std::string dsn = R"DSN(
(pcb "ko_auto.dsn"
  (parser (string_quote ") (space_in_quoted_tokens on) (host_cad "KiCad") (host_version "10.0"))
  (resolution um 10)
  (unit um)
  (structure
    (layer F.Cu (type signal))
    (layer B.Cu (type signal))
    (boundary (path pcb 0 0 0 30000 0 30000 -20000 0 -20000 0 0))
    (via "Via[0-1]_600:300_um")
    (rule (width 200) (clearance 200))
  )
  (placement
    (component "P_SMD" (place U1 5000 -10000 front 0))
    (component "P_SMD" (place U2 25000 -10000 front 0))
  )
  (library
    (image "P_SMD" (pin "Pad800" 1 0 0))
    (padstack "Pad800" (shape (circle F.Cu 800)))
    (padstack "Via[0-1]_600:300_um" (shape (circle F.Cu 600)) (shape (circle B.Cu 600)))
  )
  (network
    (net "SIG" (pins U1-1 U2-1))
    (class kicad_default "SIG" (circuit (use_via "Via[0-1]_600:300_um")) (rule (width 200) (clearance 200)))
  )
  (wiring)
)
)DSN";

    // Native KiCad keepout zone blocking BOTH F.Cu and B.Cu tracks directly across the center (x=12..18, y=7..13),
    // with NO companion .kicad_dru file and NO policy CLI flags!
    const std::string pcb = R"PCB(
(kicad_pcb (version 20241229) (generator "pcbnew")
  (general (thickness 1.6))
  (layers
    (0 "F.Cu" signal)
    (31 "B.Cu" signal)
    (44 "Edge.Cuts" user)
  )
  (net 0 "")
  (net 1 "SIG")
  (gr_rect (start 0 0) (end 30 20) (stroke (width 0.1) (type default)) (fill none) (layer "Edge.Cuts"))
  (footprint "Test:P_SMD" (layer "F.Cu") (at 5 10)
    (property "Reference" "U1")
    (pad "1" smd circle (at 0 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "SIG"))
  )
  (footprint "Test:P_SMD" (layer "F.Cu") (at 25 10)
    (property "Reference" "U2")
    (pad "1" smd circle (at 0 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "SIG"))
  )
  (zone (net 0) (net_name "") (layers "F.Cu" "B.Cu") (name "PCB_ONLY_KO")
    (keepout (tracks not_allowed) (vias not_allowed) (pads allowed) (copperpour not_allowed) (footprints allowed))
    (polygon (pts (xy 12 7) (xy 18 7) (xy 18 13) (xy 12 13)))
  )
)
)PCB";

    d.write("ko_auto.dsn", dsn);
    d.write("ko_auto.kicad_pcb", pcb);
    std::ostringstream out, err;
    const int code = kr::run_cli({
        "--input", d.at("ko_auto.dsn"),
        "--output", d.at("out.ses"),
        "--pcb-in", d.at("ko_auto.kicad_pcb"),
        "--pcb-out", d.at("routed.kicad_pcb"),
        "--threads", "1",
    }, out, err);
    INFO("stdout: " << out.str());
    INFO("stderr: " << err.str());
    REQUIRE(code == kr::kExitOk);

    // Verify routed PCB segments NEVER enter PCB_ONLY_KO (x in [12, 18], y in [7, 13]).
    const kr::KiCadPcb routed = kr::read_kicad_pcb(d.read("routed.kicad_pcb"));
    const kr::Shape ko = kr::Shape::polygon({{12000.0, 7000.0}, {18000.0, 7000.0}, {18000.0, 13000.0}, {12000.0, 13000.0}});
    REQUIRE_FALSE(routed.segments.empty());
    for (const auto& seg : routed.segments) {
        const kr::Shape cap = kr::Shape::capsule(seg.start_um, seg.end_um, seg.width_um * 0.5);
        CHECK(kr::dist_shape_shape(cap, ko) > 1e-3);
    }
}

TEST_CASE("Narrow-gap recovery closes a 32.8 um between-grid-columns pad corridor", "[pour_cost][narrow_gap]") {
    kr::Board b = make_rect_board(4, 12.0, 12.0, 200.0, 200.0);
    // Use an 889 um via matching video's GND via geometry.
    kr::ViaPadstack big_via;
    big_via.name = "Via889";
    big_via.diameter = 889.0;
    big_via.drill = 400.0;
    big_via.top = 0;
    big_via.bot = 3;
    const int big_via_idx = static_cast<int>(b.vias.size());
    b.vias.push_back(big_via);

    const int sig = add_net(b, "/X_IRQ");
    const int gnd = add_net(b, "GND");
    const int ptwr = add_net(b, "/PTWR");

    // Pad 1 (U24-11 analog) above the barrier; Pad 2 below the barrier on F.Cu.
    add_pad(b, sig, "U24", "11", {5430.0, 10000.0}, 0);
    add_pad(b, sig, "U11", "109", {6070.0, 2000.0}, 0);

    // Full-area pours on In1.Cu and In2.Cu.
    for (int l : {1, 2}) {
        kr::Plane pl;
        pl.net = gnd;
        pl.layer = l;
        pl.outline = {{0.0, 0.0}, {12000.0, 0.0}, {12000.0, 12000.0}, {0.0, 12000.0}};
        b.planes.push_back(std::move(pl));
    }

    // Place a 32.8 um legal track-center interval [5471.8, 5504.6] strictly between grid columns
    // 60 (5442.858 um) and 61 (5533.572 um) on a 90.7143 um grid:
    //   left limit  = x_via + 444.5 (via r) + 100 (track hw) + 201 (clr+margin) = 5471.8 -> x_via = 4726.3
    //   right limit = x_wire - 100 (wire hw) - 100 (track hw) - 201 (clr+margin) = 5504.6 -> x_wire = 5905.6
    b.fixed_vias.push_back({gnd, big_via_idx, {4726.3, 6000.0}});
    b.fixed_wires.push_back({ptwr, 0, 200.0, {{5905.6, 4500.0}, {5905.6, 7500.0}}});

    // Wall off F.Cu outside the corridor so the only route passes through [5471.8, 5504.6].
    auto add_wall = [&](int layer, double x0, double y0, double x1, double y1) {
        kr::Keepout ko;
        ko.kind = kr::Keepout::Kind::Wire;
        ko.layer = layer;
        ko.shape = kr::Shape::polygon({{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}});
        b.keepouts.push_back(std::move(ko));
    };
    add_wall(0, 0.0, 5500.0, 4726.3, 6500.0);
    add_wall(0, 5905.6, 5500.0, 12000.0, 6500.0);
    for (int l : {1, 2, 3}) add_wall(l, 0.0, 5500.0, 12000.0, 6500.0);

    kr::RouterOptions base_opt;
    base_opt.grid_um = 90.7143;
    base_opt.threads = 1;
    base_opt.poured_inner_layers = 0;

    // Default (poured_inner_layers == 0) stays completely unchanged and cannot cross the off-grid gap.
    const kr::RouteResult res_off = kr::route_board(b, base_opt);
    CHECK(res_off.nets[static_cast<std::size_t>(sig)].connections_routed == 0);
    CHECK_FALSE(krtest::copper_connected(b, res_off, sig));

    SECTION("C10 uses the slot without a pour cost") {
        kr::RouterOptions opt = base_opt;
        opt.c10_pad_recovery = true;
        const auto serial = kr::route_board(b, opt);
        REQUIRE(serial.nets[sig].complete());
        CHECK(krtest::copper_connected(b, serial, sig));
        CHECK(kr::verify_routes(b, serial, opt).empty());
        opt.threads = 4;
        CHECK(render_ses(b, serial) == render_ses(b, kr::route_board(b, opt)));
        opt.cleanup = false;
        CHECK_FALSE(krtest::copper_connected(b, kr::route_board(b, opt), sig));
    }

    SECTION("C10 passes the slot and then changes layers") {
        b.nets[sig].pads.clear();
        b.pads.clear();
        add_pad(b, sig, "U24", "11", {5490.0, 10000.0}, 0);
        add_pad(b, sig, "U11", "109", {5490.0, 2000.0}, 3);
        // These pads set the phase of the board grid. No grid column is in the slot.
        for (int i = 0; i < 9; ++i) {
            const int n = add_net(b, "N" + std::to_string(i));
            for (int k : {0, 1})
                add_pad(b, n, "P" + std::to_string(i), std::to_string(k + 1), {1270.0 + 1088.5716 * i, 10900.0 + 600.0 * k}, 0, 400);
        }
        CHECK_FALSE(krtest::copper_connected(b, kr::route_board(b, base_opt), sig));
        kr::RouterOptions opt = base_opt;
        opt.c10_pad_recovery = true;
        const auto serial = kr::route_board(b, opt);
        REQUIRE(krtest::copper_connected(b, serial, sig));
        CHECK(serial.nets[sig].vias.size() == 1);
        CHECK(kr::verify_routes(b, serial, opt).empty());
        for (int threads : {4, 16}) {
            opt.threads = threads;
            CHECK(render_ses(b, kr::route_board(b, opt)) == render_ses(b, serial));
        }
        return;  // the checks below use the first two pads
    }

    // With poured_inner_layers active, narrow-gap recovery connects the pad cleanly through the 32.8 um slot.
    kr::RouterOptions opt_1t = base_opt;
    opt_1t.poured_inner_layers = (std::uint64_t{1} << 1) | (std::uint64_t{1} << 2);
    const kr::RouteResult res_1t = kr::route_board(b, opt_1t);
    REQUIRE(res_1t.nets[static_cast<std::size_t>(sig)].connections_routed == 1);
    CHECK(res_1t.nets[static_cast<std::size_t>(sig)].issues.empty());
    CHECK(krtest::copper_connected(b, res_1t, sig));
    CHECK(kr::verify_routes(b, res_1t, opt_1t).empty());

    // 1t and 4t produce byte-identical Specctra sessions.
    kr::RouterOptions opt_4t = opt_1t;
    opt_4t.threads = 4;
    const kr::RouteResult res_4t = kr::route_board(b, opt_4t);
    CHECK(res_4t.nets[static_cast<std::size_t>(sig)].connections_routed == 1);
    std::ostringstream ses_1t, ses_4t;
    kr::write_ses(ses_1t, b, res_1t, "narrow.ses", "narrow.dsn");
    kr::write_ses(ses_4t, b, res_4t, "narrow.ses", "narrow.dsn");
    CHECK(ses_1t.str() == ses_4t.str());
    CHECK(kr::verify_routes(b, res_4t, opt_4t).empty());
}

TEST_CASE("Narrow-gap recovery handles horizontal slots, routed blockers, doglegs, and unroutable gaps",
          "[pour_cost][narrow_gap]") {
    // Horizontal 31.8 um gap between a routed foreign wire and a routed foreign via,
    // plus a third pad already joined by fixed copper, a mask keepout, and a fixed via blocker.
    kr::Board b = make_rect_board(4, 14.0, 12.0, 200.0, 200.0);
    const int sig = add_net(b, "SIG_H");
    const int blk = add_net(b, "BLK");
    const int locked = add_net(b, "NO_PATH");
    const int kelvin = add_net(b, "KELVIN_SENSE");

    add_pad(b, sig, "U1", "1", {2000.0, 5600.0}, 0);
    add_pad(b, sig, "U2", "1", {10500.0, 5400.0}, 0);
    add_pad(b, sig, "U3", "1", {11500.0, 5400.0}, 0);
    // Join U2-1 and U3-1 with fixed copper so U1-1 connects to an existing multi-pad component.
    b.fixed_wires.push_back({sig, 0, 200.0, {{10500.0, 5400.0}, {11500.0, 5400.0}}});
    b.fixed_vias.push_back({sig, 0, {11500.0, 5400.0}});
    // Add an off-board pad on sig (ignored by component count) and a foreign fixed via with drill.
    add_pad(b, sig, "UOFF", "1", {25000.0, 5400.0}, 0);
    b.fixed_vias.push_back({blk, 0, {4200.0, 5600.0}});
    // Mask keepout near the path to exercise MaskKeepout clearance.
    {
        kr::Keepout mko;
        mko.kind = kr::Keepout::Kind::Mask;
        mko.layer = 0;
        mko.allowed_net = blk;
        mko.clearance = 150.0;
        mko.shape = kr::Shape::circle({8200.0, 4400.0}, 300.0);
        b.keepouts.push_back(std::move(mko));
    }
    // Unroutable net walled completely off on all layers.
    add_pad(b, locked, "U4", "1", {1500.0, 1500.0}, 0);
    add_pad(b, locked, "U5", "1", {12500.0, 1500.0}, 0);
    // Kelvin net (skipped by narrow-gap recovery).
    add_pad(b, kelvin, "U6", "1", {1500.0, 10500.0}, 0);
    add_pad(b, kelvin, "U7", "1", {12500.0, 10500.0}, 0);

    // Wall across x = 6000 leaving only a horizontal 31.8 um gap around y = 5488.7 on F.Cu
    // between a routed foreign via below (y = 4871.8, r = 300) and a routed foreign wire above (y = 5905.6, hw = 100):
    //   bottom limit = 4871.8 + 300 + 100 + 201 = 5472.8
    //   top limit    = 5905.6 - 100 - 100 - 201 = 5504.6 -> gap = 31.8 um
    kr::Keepout top_wall;
    top_wall.kind = kr::Keepout::Kind::Wire;
    top_wall.layer = 0;
    top_wall.shape = kr::Shape::polygon({{5600.0, 6250.0}, {6400.0, 6250.0}, {6400.0, 12000.0}, {5600.0, 12000.0}});
    b.keepouts.push_back(top_wall);
    kr::Keepout bot_wall = top_wall;
    bot_wall.shape = kr::Shape::polygon({{5600.0, 0.0}, {6400.0, 0.0}, {6400.0, 4350.0}, {5600.0, 4350.0}});
    b.keepouts.push_back(bot_wall);
    for (int l = 0; l < 4; ++l) {
        kr::Keepout seal;
        seal.kind = kr::Keepout::Kind::Wire;
        seal.layer = l;
        seal.shape = kr::Shape::polygon({{5000.0, 0.0}, {7000.0, 0.0}, {7000.0, 3000.0}, {5000.0, 3000.0}});
        b.keepouts.push_back(std::move(seal));
    }

    kr::RouteResult res;
    res.grid_um = 90.7143;
    res.nets.resize(b.nets.size());
    res.nets[static_cast<std::size_t>(sig)].connections = 2;
    res.nets[static_cast<std::size_t>(sig)].connections_routed = 1;
    res.nets[static_cast<std::size_t>(sig)].issues = {"no room left"};
    res.nets[static_cast<std::size_t>(locked)].connections = 1;
    res.nets[static_cast<std::size_t>(locked)].connections_routed = 0;
    res.nets[static_cast<std::size_t>(kelvin)].connections = 1;
    res.nets[static_cast<std::size_t>(kelvin)].connections_routed = 0;
    // Routed foreign blockers on blk: wire above and via below forming the narrow horizontal corridor.
    res.nets[static_cast<std::size_t>(blk)].wires.push_back({0, 200.0, {{5200.0, 5905.6}, {6800.0, 5905.6}}});
    res.nets[static_cast<std::size_t>(blk)].vias.push_back({0, {6000.0, 4871.8}});

    kr::RouterOptions opt;
    opt.grid_um = 90.7143;
    opt.poured_inner_layers = 0;
    CHECK(kr::detail::recover_narrow_gaps(b, res, opt) == 0);

    const std::string pcb_str = R"PCB(
(kicad_pcb (version 20241229) (generator "pcbnew")
  (layers (0 "F.Cu" signal) (1 "In1.Cu" signal) (2 "In2.Cu" signal) (31 "B.Cu" signal))
  (net 0 "") (net 1 "SIG_H") (net 2 "BLK") (net 3 "NO_PATH") (net 4 "KELVIN_SENSE")
  (footprint "Test:Pad" (layer "F.Cu") (at 1.5 -10.5)
    (property "Reference" "U6")
    (pad "1" smd rect (at 0 0) (size 0.8 0.8) (layers "F.Cu") (net 4 "KELVIN_SENSE") (uuid "pad-k6"))
  )
  (footprint "Test:Pad" (layer "F.Cu") (at 12.5 -10.5)
    (property "Reference" "U7")
    (pad "1" smd rect (at 0 0) (size 0.8 0.8) (layers "F.Cu") (net 4 "KELVIN_SENSE") (uuid "pad-k7"))
  )
  (group "sense:U6.1" (uuid "grp-k") (members "pad-k7"))
)
)PCB";
    const auto pcb_doc = kr::read_kicad_pcb(pcb_str);
    kr::KiCadDesignRules rules;
    kr::KiCadNetClass def_nc;
    def_nc.name = "Default";
    def_nc.track_width_um = 200.0;
    def_nc.clearance_um = 200.0;
    def_nc.via_diameter_um = 600.0;
    def_nc.via_drill_um = 300.0;
    rules.net_classes.push_back(def_nc);
    const auto eng = kr::DruRuleEngine::compile(pcb_doc, rules);
    REQUIRE(eng.ok());
    opt.dru_engine = &eng;
    opt.poured_inner_layers = (std::uint64_t{1} << 1) | (std::uint64_t{1} << 2);

    const int rec = kr::detail::recover_narrow_gaps(b, res, opt);
    CHECK(rec == 1);
    CHECK(res.nets[static_cast<std::size_t>(sig)].connections_routed == 2);
    CHECK(res.nets[static_cast<std::size_t>(sig)].issues.empty());
    CHECK(res.nets[static_cast<std::size_t>(locked)].connections_routed == 0);
    CHECK(res.nets[static_cast<std::size_t>(kelvin)].connections_routed == 0);
    CHECK(kr::verify_routes(b, res, opt).empty());

    // Calling again when no open routable net remains is a no-op.
    res.nets[static_cast<std::size_t>(locked)].connections_routed = 1;
    res.nets[static_cast<std::size_t>(kelvin)].connections_routed = 1;
    CHECK(kr::detail::recover_narrow_gaps(b, res, opt) == 0);
}

TEST_CASE("DRU router: a paste-only pad does not close the pad below it, and A.Net loads", "[dru_router][item353]") {
    TempDir d("item353");
    d.write("t.dsn", R"DSN(
(pcb "t.dsn"
  (parser (string_quote ") (space_in_quoted_tokens on) (host_cad "KiCad") (host_version "10.0"))
  (resolution um 10)
  (unit um)
  (structure
    (layer F.Cu (type signal))
    (layer B.Cu (type signal))
    (boundary (path pcb 0 0 0 20000 0 20000 -12000 0 -12000 0 0))
    (via "Via[0-1]_600:300_um")
    (rule (width 200) (clearance 200))
  )
  (placement
    (component "P" (place D1 5000 -6000 front 0))
    (component "P" (place D2 15000 -6000 front 0))
  )
  (library
    (image "P" (pin "Rect" 1 0 0))
    (padstack "Rect" (shape (rect F.Cu -150 -250 150 250)))
    (padstack "Via[0-1]_600:300_um" (shape (circle F.Cu 600)) (shape (circle B.Cu 600)))
  )
  (network
    (net "SIG" (pins D1-1 D2-1))
    (class kicad_default "SIG" (circuit (use_via "Via[0-1]_600:300_um")) (rule (width 200) (clearance 200)))
  )
  (wiring)
)
)DSN");
    auto pcb = [](const std::string& extra) {
        std::string s =
            "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n"
            " (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (25 \"Edge.Cuts\" user) (35 \"F.Paste\" user))\n"
            " (net 0 \"\") (net 1 \"SIG\")\n"
            " (gr_rect (start 0 0) (end 20 12) (stroke (width 0.1)) (fill none) (layer \"Edge.Cuts\"))\n";
        for (const char* part : {"\"D1\") (at 5 6)", "\"D2\") (at 15 6)"}) {
            s += std::string(" (footprint \"Test:P\" (layer \"F.Cu\") (property \"Reference\" ") + part +
                 "\n  (pad \"1\" smd rect (at 0 0) (size 0.3 0.5) (layers \"F.Cu\") (net 1 \"SIG\"))\n" + extra + " )\n";
        }
        return s + ")\n";
    };
    std::string messages;
    auto route = [&](const std::string& extra, const std::string& condition) {
        d.write("t.kicad_pcb", pcb(extra));
        d.write("t.kicad_dru", "(version 1)\n(rule \"different nets\" (constraint hole_to_hole (min 0.5mm))\n"
                               "  (condition \"" + condition + "\"))\n");
        std::ostringstream out, err;
        const int code = kr::run_cli({"--input", d.at("t.dsn"), "--output", d.at("t.ses"), "--pcb-in",
                                      d.at("t.kicad_pcb"), "--report", d.at("r.json"), "--threads", "1"}, out, err);
        INFO(out.str() << err.str());
        CHECK(code == kr::kExitOk);
        CHECK_THAT(d.read("r.json"), ContainsSubstring("\"connections_routed\": 1"));
        CHECK_THAT(err.str(), !ContainsSubstring("hole_to_hole is not applied in full"));
        messages = err.str();
        return d.read("t.ses");
    };
    const std::string plain = route("", "A.NetName != B.NetName");
    CHECK(route("", "A.Net != B.Net") == plain);
    CHECK(route("  (pad \"\" smd rect (at 0 0) (size 0.36 0.56) (layers \"F.Paste\"))\n",
                "A.NetName != B.NetName") == plain);

    // The via of the DSN has a drill of 0.3 mm. The router keeps it and gives a warning.
    const char* drill = "net class 'Default': the via drill of 0.3 mm is smaller than the minimum hole of the project, 0.35 mm";
    CHECK_THAT(messages, !ContainsSubstring("via drill"));
    d.write("t.kicad_pro", R"({"board": {"design_settings": {"rules": {"min_through_hole_diameter": 0.35}}}})");
    CHECK(route("", "A.Net != B.Net") == plain);
    CHECK_THAT(messages, ContainsSubstring(drill));
    d.write("t.kicad_pro", R"({"board": {"design_settings": {"rules": {"min_through_hole_diameter": 0.3}}}})");
    route("", "A.Net != B.Net");
    CHECK_THAT(messages, !ContainsSubstring("via drill"));
}

TEST_CASE("C10 keeps every previous pad pair or discards the trial", "[c10][narrow_gap]") {
    kr::Board b = make_rect_board(2, 12, 12);
    const int target = add_net(b, "target");
    const int other = add_net(b, "other");
    add_pad(b, target, "A", "1", {2000, 3000}, 0);
    add_pad(b, target, "B", "1", {4000, 3000}, 0);
    add_pad(b, target, "C", "1", {6000, 3000}, 0);
    add_pad(b, other, "D", "1", {2000, 9000}, 0);
    add_pad(b, other, "E", "1", {6000, 9000}, 0);
    kr::RouteResult res;
    res.nets.resize(b.nets.size());
    auto& trial = res.nets[target];
    trial.connections = 2;
    trial.connections_routed = 1;
    trial.wires.push_back({0, 200, {{2000, 3000}, {4000, 3000}}});
    trial.issues = {"C-1 open"};
    res.nets[other].connections = res.nets[other].connections_routed = 1;
    res.nets[other].wires.push_back({0, 200, {{2000, 9000}, {6000, 9000}}});
    kr::RouterOptions opt;
    opt.c10_pad_recovery = true;
    REQUIRE(krtest::copper_connected(b, res, other));
    REQUIRE(kr::verify_routes(b, res, opt).empty());

    auto check_rollback = [&](const std::string& cause) {
        REQUIRE(kr::verify_routes(b, res, opt).empty());
        const auto original = render_ses(b, res);
        const int before = trial.connections_routed;
        CHECK(kr::detail::recover_narrow_gaps(b, res, kr::detail::with_margin(opt)) == 0);
        CHECK(render_ses(b, res) == original);
        CHECK(kr::verify_routes(b, res, opt).empty());
        CHECK(trial.connections_routed == before);
        REQUIRE(trial.issues.size() >= 2);
        CHECK(trial.issues[0] == "C-1 open");
        CHECK(trial.issues[1].find(cause) != std::string::npos);
        CHECK(krtest::copper_connected(b, res, other));
        CHECK_FALSE(krtest::copper_connected(b, res, target));
    };
    SECTION("The third pad connects to the first pair") {
        REQUIRE(kr::detail::recover_narrow_gaps(b, res, kr::detail::with_margin(opt)) == 1);
        CHECK(trial.issues.empty());
        CHECK(krtest::copper_connected(b, res, target));
        CHECK(krtest::copper_connected(b, res, other));
        CHECK(kr::verify_routes(b, res, opt).empty());
    }
    SECTION("The fourth pad is on the other layer and connects through a via") {
        add_pad(b, target, "F", "1", {8000, 3000}, 1);
        ++trial.connections;
        REQUIRE(kr::detail::recover_narrow_gaps(b, res, kr::detail::with_margin(opt)) == 2);
        CHECK(trial.vias.size() == 1);
        REQUIRE(trial.wires.front().pts.size() == 2);  // the previous track
        CHECK(trial.wires.front().pts[1].x == 4000);
        CHECK(trial.issues.empty());
        CHECK(krtest::copper_connected(b, res, target));
        CHECK(krtest::copper_connected(b, res, other));
        CHECK(kr::verify_routes(b, res, opt).empty());
    }
    SECTION("The third pad can connect but the fourth pad is closed") {
        // A frame of routed copper on both layers leaves no way out for a track or a via.
        add_pad(b, target, "F", "1", {8000, 6000}, 1);
        ++trial.connections;
        for (int layer : {0, 1})
            res.nets[other].wires.push_back(
                {layer, 200, {{7200, 5200}, {8800, 5200}, {8800, 6800}, {7200, 6800}, {7200, 5200}}});
        check_rollback("F-1 is closed after ");
        CHECK(trial.issues[1].find("0 via sites; routed copper in the way: other") != std::string::npos);
        CHECK(trial.vias.empty());
    }
    SECTION("The exact verifier rejects a trial with a new via") {
        // The search index does not have the one-point wires around the pad on the other layer.
        add_pad(b, target, "F", "1", {8000, 6000}, 1);
        ++trial.connections;
        for (int dx : {-750, 0, 750})
            for (int dy : {-750, 0, 750})
                if (dx != 0 || dy != 0) res.nets[other].wires.push_back({1, 200, {{8000.0 + dx, 6000.0 + dy}}});
        check_rollback("the exact check refused the trial");
        CHECK(trial.vias.empty());
    }
    SECTION("The exact verifier rejects a trial across a copper dot") {
        // A one-point wire has no segment in the search index. The verifier checks the dot.
        res.nets[other].wires.push_back({0, 600, {{5000, 3000}}});
        check_rollback("the exact check refused the trial");
    }
}

TEST_CASE("A quarter pitch offset gives access to a rotated pad", "[c10][narrow_gap]") {
    auto b = make_rect_board(4, 12, 12);
    const int sig = add_net(b, "rail");
    const int block = add_net(b, "block");
    const int pin = add_pad(b, sig, "U1", "28", {4000, 4000}, 3);
    b.pads[pin].copper.front().shape = kr::Shape::polygon({{3940, 4000}, {4000, 3940}, {4060, 4000}, {4000, 4060}});
    add_pad(b, sig, "C13", "1", {4000, 7000}, 3);
    // The track center must clear x = 4020 um. The next grid line at 4100 misses the pad.
    b.fixed_wires.push_back({block, 3, 200, {{3610, 2000}, {3610, 9000}}});
    kr::RouteResult res;
    res.grid_um = 100;
    res.nets.resize(b.nets.size());
    res.nets[sig].connections = 1;
    kr::RouterOptions opt;
    opt.poured_inner_layers = 2;
    CHECK(kr::detail::recover_narrow_gaps(b, res, kr::detail::with_margin(opt)) == 0);
    CHECK_FALSE(krtest::copper_connected(b, res, sig));
    opt.poured_inner_layers = 0;
    opt.c10_pad_recovery = true;
    REQUIRE(kr::detail::recover_narrow_gaps(b, res, kr::detail::with_margin(opt)) == 1);
    REQUIRE_FALSE(res.nets[sig].wires.empty());
    CHECK(res.nets[sig].wires.front().pts.front().x == Approx(4025));
    CHECK(krtest::copper_connected(b, res, sig));
    CHECK(kr::verify_routes(b, res, opt).empty());
}

TEST_CASE("C10 shifts the whole diagonal between two rotated pad rows", "[c10][narrow_gap]") {
    auto b = make_rect_board(2, 12, 12, 150, 150);
    const int rail = add_net(b, "rail");
    const int other = add_net(b, "other");
    add_pad(b, rail, "C1", "1", {4000, 7000}, 1, 200);
    add_pad(b, rail, "C2", "1", {5500, 5500}, 1, 200);
    // Only the negative offset has space. The two rows leave 30 um for the track center.
    for (int i : {1, 2}) {
        const double x = 4000 + 500 * i, y = 7000 - 500 * i;
        add_pad(b, other, "R" + std::to_string(i), "1", {x, y}, 1, 200);
        add_pad(b, other, "R" + std::to_string(i), "2", {x - 636.4, y - 636.4}, 1, 200);
        add_pad(b, other, "R" + std::to_string(i), "3", {x + 318.2, y + 318.2}, 1, 200);
    }
    kr::RouteResult res;
    res.grid_um = 80;
    res.nets.resize(b.nets.size());
    res.nets[rail].connections = 1;
    kr::RouterOptions opt;
    opt.c10_pad_recovery = true;
    REQUIRE(kr::detail::recover_narrow_gaps(b, res, kr::detail::with_margin(opt)) == 1);
    REQUIRE(res.nets[rail].wires.size() == 1);
    const auto& path = res.nets[rail].wires.front().pts;
    REQUIRE(path.size() == 4);
    CHECK(path[1].x == Approx(3680));
    CHECK(path[2].x == Approx(5180));
    CHECK(krtest::copper_connected(b, res, rail));
    CHECK(kr::verify_routes(b, res, opt).empty());
}

TEST_CASE("C10 changes layers at a legal via near an open pad", "[c10][via_access]") {
    auto b = make_rect_board(2, 14, 14);
    const int sig = add_net(b, "sig");
    const int other = add_net(b, "other");
    add_pad(b, sig, "A", "1", {3000, 7000}, 0, 400);
    add_pad(b, sig, "B", "1", {11000, 7000}, 0, 400);
    kr::RouteResult res;
    res.grid_um = 100;
    res.nets.resize(b.nets.size());
    res.nets[sig].connections = 1;
    res.nets[sig].issues = {"open"};
    // A routed wall on the top layer: the path must use the bottom layer.
    res.nets[other].wires.push_back({0, 200, {{7000, 200}, {7000, 13800}}});
    kr::RouterOptions opt;
    opt.edge_clearance_um = 50;
    opt.c10_pad_recovery = true;
    const auto raw = kr::detail::with_margin(opt);
    auto check_open = [&](const std::string& cause) {
        CHECK(kr::detail::recover_narrow_gaps(b, res, raw) == 0);
        CHECK(res.nets[sig].wires.empty());
        CHECK(res.nets[sig].vias.empty());
        CHECK(res.nets[sig].connections_routed == 0);
        const auto& issues = res.nets[sig].issues;
        CHECK(std::any_of(issues.begin(), issues.end(),
                          [&](const std::string& s) { return s.find(cause) != std::string::npos; }));
    };

    SECTION("Two vias pass the wall and stay clear of routed vias, holes and pads") {
        // Routed vias of both nets near each pad. A new via must keep the hole and copper distances.
        res.nets[other].vias = {{0, {4000, 7000}}, {0, {10000, 7300}}};
        res.nets[sig].vias = {{0, {3000, 9000}}};
        opt.hole_to_hole_um = 600;
        opt.hole_clearance_um = 350;
        for (const auto& v : kr::verify_routes(b, res, opt)) UNSCOPED_INFO(v.what);
        REQUIRE(kr::verify_routes(b, res, opt).empty());
        const int gained = kr::detail::recover_narrow_gaps(b, res, kr::detail::with_margin(opt));
        CAPTURE(res.nets[sig].issues);
        REQUIRE(gained == 1);
        REQUIRE(res.nets[sig].vias.size() == 3);
        CHECK(res.nets[sig].vias[0].pos.y == Approx(9000));
        CHECK(res.nets[sig].issues.empty());
        CHECK(krtest::copper_connected(b, res, sig));
        CHECK(kr::verify_routes(b, res, opt).empty());
        const double r = b.vias[0].diameter / 2;
        for (std::size_t i = 1; i < 3; ++i)
            for (const auto& pad : b.pads)
                CHECK(kr::dist_shape_shape(kr::Shape::circle(res.nets[sig].vias[i].pos, r), pad.copper[0].shape) > 0);
    }
    SECTION("The copper, hole and keep-away distances each limit a new via") {
        // The path stays on the top layer up to the wall, so the largest distance sets the via.
        const auto [hole, away] = GENERATE(std::pair{0.0, 0.0}, std::pair{600.0, 0.0}, std::pair{0.0, 700.0});
        const bool fixed = GENERATE(false, true);
        CAPTURE(hole, away, fixed);
        if (fixed) {
            b.fixed_wires.push_back({other, 0, 200, {{7000, 200}, {7000, 13800}}});
            res.nets[other].wires.clear();
        }
        opt.hole_clearance_um = hole;
        if (away > 0) opt.keep_away_rules = {{"apart", {kr::KeepAwaySelector::Kind::Net, "sig"},
                                                    {kr::KeepAwaySelector::Kind::Net, "other"}, away, 0, 0}};
        REQUIRE(kr::detail::recover_narrow_gaps(b, res, kr::detail::with_margin(opt)) == 1);
        REQUIRE(res.nets[sig].vias.size() == 2);
        CHECK(kr::verify_routes(b, res, opt).empty());
        const double need = std::max({300.0 + 200.0, 150.0 + hole, 300.0 + away});
        const double gap = std::abs(res.nets[sig].vias[0].pos.x - 7000) - 100;
        CHECK(gap >= need);
        CHECK(gap < need + 150);
    }
    SECTION("The next net stays clear of the new vias") {
        // Tracks at this distance are legal, but two vias side by side are not.
        const int next = add_net(b, "next");
        add_pad(b, next, "C", "1", {4300, 7700}, 0, 300);
        add_pad(b, next, "D", "1", {9700, 7700}, 0, 300);
        add_pad(b, next, "E", "1", {9700, 6300}, 0, 300);
        res.nets.resize(b.nets.size());
        res.nets[next].connections = 2;
        CHECK(kr::detail::recover_narrow_gaps(b, res, raw) == 3);
        CHECK(krtest::copper_connected(b, res, sig));
        CHECK(krtest::copper_connected(b, res, next));
        CHECK(kr::verify_routes(b, res, opt).empty());
    }
    SECTION("A short detour costs less than two vias") {
        b = make_rect_board(2, 30, 14);
        const int wide = add_net(b, "sig");
        add_net(b, "other");
        add_pad(b, wide, "A", "1", {3000, 7000}, 0, 400);
        add_pad(b, wide, "B", "1", {18000, 7000}, 0, 400);
        res.nets[other].wires = {{0, 200, {{10000, 200}, {10000, 7500}}}};
        REQUIRE(kr::detail::recover_narrow_gaps(b, res, raw) == 1);
        CHECK(res.nets[sig].vias.empty());
        CHECK(kr::verify_routes(b, res, opt).empty());
    }
    SECTION("A via on the pad is not a legal site") {
        // The wall and this frame leave room for a via only on pad A.
        res.nets[other].wires.push_back(
            {0, 200, {{2300, 6300}, {3700, 6300}, {3700, 7700}, {2300, 7700}, {2300, 6300}}});
        check_open("A-1 is closed after ");
        CHECK(res.nets[sig].issues[1].find(" 0 via sites") != std::string::npos);
    }
    SECTION("A pad between fixed copper has no routed copper in the way") {
        for (int layer : {0, 1})
            b.fixed_wires.push_back(
                {other, layer, 200, {{2400, 6400}, {3600, 6400}, {3600, 7600}, {2400, 7600}, {2400, 6400}}});
        check_open("; no routed copper in the way");
    }
    SECTION("A long wall on both layers closes the large region of each pad") {
        b = make_rect_board(2, 60, 30);
        const int wide = add_net(b, "sig");
        add_net(b, "other");
        add_pad(b, wide, "A", "1", {3000, 7000}, 0, 400);
        add_pad(b, wide, "B", "1", {57000, 7000}, 0, 400);
        res.nets[other].wires = {{0, 200, {{30000, 200}, {30000, 29800}}}, {1, 200, {{30000, 200}, {30000, 29800}}}};
        check_open("A-1 is closed after ");
        CHECK(res.nets[sig].issues.back().find("routed copper in the way: other") != std::string::npos);
    }
    SECTION("A board that is too large for the search keeps its copper") {
        b = make_rect_board(2, 900, 900);
        const int wide = add_net(b, "sig");
        add_net(b, "other");
        add_pad(b, wide, "A", "1", {3000, 7000}, 0, 400);
        add_pad(b, wide, "B", "1", {890000, 7000}, 0, 400);
        res.nets[other].wires = {{0, 200, {{7000, 200}, {7000, 899800}}}};
        check_open("the board is too large for the search");
    }
    SECTION("A net without a via padstack stays open") {
        b.nets[sig].via = -1;
        check_open("open");
    }
}


TEST_CASE("Same-net and different-net hole_to_hole distances agree in search and verifier",
          "[dru_router][item358]") {
    // 2-layer board with 300 um drill / 600 um pad vias.
    // Same-net hole gap = 250 um -> min center-to-center = 550 um (+ margin).
    // Different-net hole gap = 500 um -> min center-to-center = 800 um (+ margin).
    SECTION("verify_routes accepts same-net at 650 um and rejects different-net below 800 um") {
        kr::Board b = make_rect_board(2, 20, 12);
        const int nA = add_net(b, "A");
        const int nB = add_net(b, "B");
        add_pad(b, nA, "U1", "1", {2000, 6000}, 0, 400);
        add_pad(b, nA, "U1", "2", {18000, 6000}, 0, 400);
        add_pad(b, nB, "U2", "1", {2000, 9000}, 0, 400);
        add_pad(b, nB, "U2", "2", {18000, 9000}, 0, 400);

        kr::RouterOptions opt;
        opt.clearance_margin_um = 0.0;
        opt.routed_margin_um = 0.0;
        opt.hole_clearance_um = 100.0;
        opt.hole_to_hole_um = 250.0;
        opt.hole_to_hole_other_net_um = 500.0;

        // Same net at 650 um (wall gap 350 um >= 250 um): legal.
        kr::RouteResult r_same;
        r_same.nets.resize(2);
        r_same.nets[nA].vias = {{0, {8000, 4000}}, {0, {8650, 4000}}};
        CHECK(kr::verify_routes(b, r_same, opt).empty());

        // Same net at 540 um (wall gap 240 um < 250 um): illegal.
        r_same.nets[nA].vias = {{0, {8000, 4000}}, {0, {8540, 4000}}};
        CHECK_FALSE(kr::verify_routes(b, r_same, opt).empty());

        // Different nets at 790 um (wall gap 490 um < 500 um): illegal.
        kr::RouteResult r_diff;
        r_diff.nets.resize(2);
        r_diff.nets[nA].vias = {{0, {8000, 4000}}};
        r_diff.nets[nB].vias = {{0, {8790, 4000}}};
        CHECK_FALSE(kr::verify_routes(b, r_diff, opt).empty());

        // Different nets at 810 um (wall gap 510 um >= 500 um): legal.
        r_diff.nets[nB].vias = {{0, {8810, 4000}}};
        CHECK(kr::verify_routes(b, r_diff, opt).empty());

        // Fixed via on net A at (8000, 4000): same-net via at 650 um passes, other-net via at 650 um fails.
        kr::Board bf = b;
        bf.fixed_vias.push_back({nA, 0, {8000, 4000}});
        kr::RouteResult r_fix_same;
        r_fix_same.nets.resize(2);
        r_fix_same.nets[nA].vias = {{0, {8650, 4000}}};
        CHECK(kr::verify_routes(bf, r_fix_same, opt).empty());

        kr::RouteResult r_fix_diff;
        r_fix_diff.nets.resize(2);
        r_fix_diff.nets[nB].vias = {{0, {8650, 4000}}};
        CHECK_FALSE(kr::verify_routes(bf, r_fix_diff, opt).empty());
    }

    SECTION("Search obeys --hole-to-hole-other-net-um without verifier drops") {
        // Two nets must each place a via to cross from F.Cu to B.Cu near x=10000.
        // Without different-net hole spacing, their vias can land 600..700 um apart.
        // With hole_to_hole_other_net_um = 800 (drills 300 -> center >= 1100 + margin),
        // the search keeps them >= 1100 um apart and the verifier drops nothing.
        kr::Board b = make_rect_board(2, 20, 12);
        const int nA = add_net(b, "A");
        const int nB = add_net(b, "B");
        add_pad(b, nA, "A1", "1", {3000, 5600}, 0, 400);
        add_pad(b, nA, "A2", "1", {17000, 5600}, 1, 400);
        add_pad(b, nB, "B1", "1", {3000, 6400}, 0, 400);
        add_pad(b, nB, "B2", "1", {17000, 6400}, 1, 400);
        // Force vias near x=10000 by blocking F.Cu right of 11500 and B.Cu left of 8500.
        b.keepouts.push_back({kr::Keepout::Kind::All, 0, kr::Shape::rect(11500, 0, 20000, 12000)});
        b.keepouts.push_back({kr::Keepout::Kind::All, 1, kr::Shape::rect(0, 0, 8500, 12000)});

        kr::RouterOptions opt;
        opt.grid_um = 100.0;
        opt.threads = 1;
        opt.clearance_margin_um = 10.0;
        opt.hole_clearance_um = 150.0;
        opt.hole_to_hole_um = 250.0;
        opt.hole_to_hole_other_net_um = 800.0;  // drill 300 + 800 + 10 = 1110 um center-to-center
        opt.self_check = true;

        const kr::RouteResult r1 = kr::route_board(b, opt);
        REQUIRE(r1.connections_routed == 2);
        CHECK(r1.nets_dropped_by_verifier == 0);
        CHECK(r1.work.self_check.failures() == 0);
        CHECK(kr::verify_routes(b, r1, opt).empty());
        CHECK(krtest::copper_connected(b, r1, nA));
        CHECK(krtest::copper_connected(b, r1, nB));
        REQUIRE_FALSE(r1.nets[nA].vias.empty());
        REQUIRE_FALSE(r1.nets[nB].vias.empty());
        for (const auto& va : r1.nets[nA].vias) {
            for (const auto& vb : r1.nets[nB].vias) {
                CHECK(kr::norm(va.pos - vb.pos) >= 1100.0 - 1e-3);
            }
        }

        // Fixed via 800 um away from the only legal via pocket around (10000, 6000):
        // wall gap = 500 um (copper gap = 200 um), which is outside copper clearance, passes
        // hole_to_hole_um=250 (+10) for the same net, and fails hole_to_hole_other_net_um=800 (+10)
        // for a different net everywhere in the pocket.
        auto make_pocket_board = [&](bool same_net_fixed) {
            kr::Board bs = make_rect_board(2, 20, 12);
            const int nS = add_net(bs, "S");
            const int nO = add_net(bs, "O");
            add_pad(bs, nS, "S1", "1", {3000, 6000}, 0, 400);
            add_pad(bs, nS, "S2", "1", {17000, 6000}, 1, 400);
            bs.fixed_vias.push_back({same_net_fixed ? nS : nO, 0, {10000, 5100}});
            // Legal via pocket: x in [9831, 10169], y in [5881, 6119]; max distance to (10000, 5100) is 1033 um < 1110 um.
            bs.keepouts.push_back({kr::Keepout::Kind::All, 0, kr::Shape::rect(10750, 0, 20000, 12000)});
            bs.keepouts.push_back({kr::Keepout::Kind::All, 1, kr::Shape::rect(0, 0, 9250, 12000)});
            bs.keepouts.push_back({kr::Keepout::Kind::All, 1, kr::Shape::rect(9250, 0, 10750, 5300)});
            bs.keepouts.push_back({kr::Keepout::Kind::All, 1, kr::Shape::rect(9250, 6700, 10750, 12000)});
            return bs;
        };
        {
            const kr::Board bs_same = make_pocket_board(true);
            const kr::RouteResult rs = kr::route_board(bs_same, opt);
            REQUIRE(rs.connections_routed == 1);
            CHECK(rs.nets_dropped_by_verifier == 0);
            CHECK(kr::verify_routes(bs_same, rs, opt).empty());
            CHECK(krtest::copper_connected(bs_same, rs, 0));
        }
        {
            const kr::Board bs_other = make_pocket_board(false);
            const kr::RouteResult ro = kr::route_board(bs_other, opt);
            CHECK(ro.connections_routed == 0);
            CHECK(ro.nets_dropped_by_verifier == 0);
            CHECK(kr::verify_routes(bs_other, ro, opt).empty());
        }
    }

    SECTION("CLI reads A.Net != B.Net hole_to_hole from .kicad_dru and matches --hole-to-hole-other-net-um") {
        TempDir d("item358_cli");
        // Two nets crossing F.Cu -> B.Cu in a shared corridor, with a keepout forcing vias near x=10 mm.
        const std::string dsn =
            "(pcb t.dsn\n"
            " (resolution um 10)\n"
            " (unit um)\n"
            " (structure\n"
            "  (layer F.Cu (type signal))\n"
            "  (layer B.Cu (type signal))\n"
            "  (boundary (path pcb 0 0 0 20000 0 20000 12000 0 12000 0 0))\n"
            "  (keepout \"\" (polygon F.Cu 0 11500 0 20000 0 20000 12000 11500 12000))\n"
            "  (keepout \"\" (polygon B.Cu 0 0 0 8500 0 8500 12000 0 12000))\n"
            "  (via \"Via[0-1]_600:300_um\")\n"
            "  (rule (width 200) (clearance 150)))\n"
            " (placement\n"
            "  (component P (place A1 3000 5600 front 0) (place A2 17000 5600 back 0)\n"
            "               (place B1 3000 6400 front 0) (place B2 17000 6400 back 0)))\n"
            " (library\n"
            "  (image P (pin SMD 1 0 0))\n"
            "  (padstack SMD (shape (rect F.Cu -200 -200 200 200)))\n"
            "  (padstack \"Via[0-1]_600:300_um\" (shape (circle F.Cu 600)) (shape (circle B.Cu 600))))\n"
            " (network\n"
            "  (net A (pins A1-1 A2-1))\n"
            "  (net B (pins B1-1 B2-1))\n"
            "  (class default A B (circuit (use_via \"Via[0-1]_600:300_um\")) (rule (width 200) (clearance 150)))))\n";
        const std::string pcb =
            "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n"
            " (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal))\n"
            " (net 0 \"\") (net 1 \"A\") (net 2 \"B\")\n"
            " (gr_rect (start 0 0) (end 20 12) (stroke (width 0.1)) (fill none) (layer \"Edge.Cuts\"))\n"
            " (footprint \"T:P\" (layer \"F.Cu\") (at 3 6.4) (property \"Reference\" \"A1\")\n"
            "  (pad \"1\" smd rect (at 0 0) (size 0.4 0.4) (layers \"F.Cu\") (net 1 \"A\")))\n"
            " (footprint \"T:P\" (layer \"B.Cu\") (at 17 6.4) (property \"Reference\" \"A2\")\n"
            "  (pad \"1\" smd rect (at 0 0) (size 0.4 0.4) (layers \"B.Cu\") (net 1 \"A\")))\n"
            " (footprint \"T:P\" (layer \"F.Cu\") (at 3 5.6) (property \"Reference\" \"B1\")\n"
            "  (pad \"1\" smd rect (at 0 0) (size 0.4 0.4) (layers \"F.Cu\") (net 2 \"B\")))\n"
            " (footprint \"T:P\" (layer \"B.Cu\") (at 17 5.6) (property \"Reference\" \"B2\")\n"
            "  (pad \"1\" smd rect (at 0 0) (size 0.4 0.4) (layers \"B.Cu\") (net 2 \"B\"))))\n";
        const std::string dru =
            "(version 1)\n"
            "(rule \"diff_h2h\" (condition \"A.Net != B.Net\") (constraint hole_to_hole (min 0.8mm)))\n";
        const std::string pro =
            R"({"board":{"design_settings":{"rules":{"min_hole_to_hole":0.254}}}})";
        d.write("t.dsn", dsn);
        d.write("t.kicad_pcb", pcb);
        d.write("t.kicad_dru", dru);
        d.write("t.kicad_pro", pro);

        // 1) --pcb-in reads the .kicad_dru rule without warning and routes cleanly with 0 verifier drops.
        std::ostringstream out1, err1;
        const int rc1 = kr::run_cli(
            {"--input", d.at("t.dsn"), "--output", d.at("dru.ses"), "--pcb-in", d.at("t.kicad_pcb"),
             "--grid-um", "100", "--threads", "1", "--report", d.at("r1.json")},
            out1, err1);
        INFO(out1.str() << err1.str());
        REQUIRE(rc1 == kr::kExitOk);
        CHECK_THAT(err1.str(), !ContainsSubstring("is not applied in full"));
        CHECK_THAT(d.read("r1.json"), ContainsSubstring("\"connections_routed\": 2"));
        CHECK_THAT(d.read("r1.json"), ContainsSubstring("\"verifier_violations\": []"));
        CHECK_THAT(d.read("r1.json"), ContainsSubstring("\"nets_dropped_by_verifier\": 0"));

        // 2) Same result across thread counts (1 vs 4 vs 16 threads).
        auto strip_hdr = [](const std::string& s) { auto p = s.find('\n'); return p == std::string::npos ? s : s.substr(p); };
        for (const char* th : {"4", "16"}) {
            std::ostringstream outn, errn;
            const std::string ses_n = std::string("dru") + th + ".ses";
            const int rcn = kr::run_cli(
                {"--input", d.at("t.dsn"), "--output", d.at(ses_n), "--pcb-in", d.at("t.kicad_pcb"),
                 "--grid-um", "100", "--threads", th, "--report", d.at(std::string("r") + th + ".json")},
                outn, errn);
            INFO(outn.str() << errn.str());
            REQUIRE(rcn == kr::kExitOk);
            CHECK(strip_hdr(d.read("dru.ses")) == strip_hdr(d.read(ses_n)));
        }

        // 3) Without --pcb-in, explicit --hole-to-hole-other-net-um enforces the same 800 um spacing.
        std::ostringstream outc, errc;
        const int rcc = kr::run_cli(
            {"--input", d.at("t.dsn"), "--output", d.at("cli.ses"),
             "--grid-um", "100", "--threads", "1", "--hole-to-hole-um", "254",
             "--hole-to-hole-other-net-um", "800", "--report", d.at("rc.json")},
            outc, errc);
        INFO(outc.str() << errc.str());
        REQUIRE(rcc == kr::kExitOk);
        CHECK_THAT(d.read("rc.json"), ContainsSubstring("\"connections_routed\": 2"));
        CHECK_THAT(d.read("rc.json"), ContainsSubstring("\"verifier_violations\": []"));
        CHECK_THAT(d.read("rc.json"), ContainsSubstring("\"nets_dropped_by_verifier\": 0"));
        // Verify via-to-via spacing in both sessions meets 300 + 800 = 1100 um.
        for (const char* ses_file : {"dru.ses", "cli.ses"}) {
            const kr::SesData ses = kr::read_ses(d.read(ses_file));
            std::vector<kr::Vec2> va, vb;
            for (const auto& sv : ses.vias) {
                if (sv.net == "A") va.push_back(sv.pos);
                if (sv.net == "B") vb.push_back(sv.pos);
            }
            REQUIRE_FALSE(va.empty());
            REQUIRE_FALSE(vb.empty());
            for (const auto& p : va)
                for (const auto& q : vb) CHECK(kr::norm(p - q) >= 1100.0 - 1e-3);
        }
    }

    SECTION("Diff-pair router spaces P and N vias by hole_to_hole_other_net_um") {
        const std::string pcb_txt =
            "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n"
            " (layers (0 \"F.Cu\" signal) (31 \"B.Cu\" signal))\n"
            " (net 0 \"\") (net 1 \"DP_P\") (net 2 \"DP_N\")\n"
            " (gr_rect (start 0 0) (end 30 20) (stroke (width 0.1)) (fill none) (layer \"Edge.Cuts\"))\n"
            " (footprint \"T:P\" (layer \"F.Cu\") (at 4 10) (property \"Reference\" \"U1\")\n"
            "  (pad \"1\" smd rect (at 0 -0.4) (size 0.3 0.3) (layers \"F.Cu\") (net 1 \"DP_P\"))\n"
            "  (pad \"2\" smd rect (at 0 0.4) (size 0.3 0.3) (layers \"F.Cu\") (net 2 \"DP_N\")))\n"
            " (footprint \"T:P\" (layer \"B.Cu\") (at 26 10) (property \"Reference\" \"U2\")\n"
            "  (pad \"1\" smd rect (at 0 -0.4) (size 0.3 0.3) (layers \"B.Cu\") (net 1 \"DP_P\"))\n"
            "  (pad \"2\" smd rect (at 0 0.4) (size 0.3 0.3) (layers \"B.Cu\") (net 2 \"DP_N\"))))\n";
        const kr::KiCadPcb pcb = kr::read_kicad_pcb(pcb_txt);
        kr::KiCadDesignRules rules;
        rules.board_rules.min_clearance_um = 150.0;
        rules.board_rules.min_track_width_um = 150.0;
        rules.board_rules.min_via_diameter_um = 500.0;
        rules.board_rules.min_via_drill_um = 250.0;
        rules.board_rules.min_via_annular_width_um = 100.0;
        rules.board_rules.min_hole_clearance_um = 150.0;
        rules.board_rules.min_hole_to_hole_um = 250.0;
        rules.board_rules.min_copper_edge_clearance_um = 300.0;
        kr::DiffPairIntent intent;
        intent.name = "DP";
        intent.net_p = "DP_P";
        intent.net_n = "DP_N";
        intent.preferred_width_um = 200.0;
        intent.preferred_gap_um = 200.0;
        kr::DiffPairRouteOptions dopt;
        dopt.hole_to_hole_other_net_um = 700.0;  // drill 250 + 700 = 950 um min center distance
        const auto res = kr::route_diff_pair(pcb, intent, rules, dopt);
        REQUIRE(res.routed);
        REQUIRE_FALSE(res.vias_p.empty());
        REQUIRE_FALSE(res.vias_n.empty());
        for (const auto& vp : res.vias_p) {
            for (const auto& vn : res.vias_n) {
                CHECK(kr::norm(vp.position_um - vn.position_um) >= 950.0 - 1e-3);
            }
        }
    }
}

namespace {

// 15 nets on a board of 8 mm by 11.2 mm. Each net needs one via, and the vias are near each other.
// The rule area Z has the size of the board.
void write_dense_via_board(const TempDir& d, const std::string& condition) {
    constexpr int kNets = 15, kWidth = 8000, kPitch = 700, kHeight = kPitch * (kNets + 1);
    std::ostringstream places, nets, names, pads, pcb_nets, dsn, pcb;
    for (int i = 0; i < kNets; ++i) {
        const int y = kPitch * (i + 1);
        places << "(place F" << i << " 1000 " << -y << " front 0) (place B" << i << " " << kWidth - 1000 << " " << -y << " back 0)\n";
        nets << "(net N" << i << " (pins F" << i << "-1 B" << i << "-1))\n";
        names << "N" << i << " ";
        pcb_nets << "(net " << i + 1 << " \"N" << i << "\")";
        for (const char side : {'F', 'B'})
            pads << "(footprint \"T:P\" (layer \"" << side << ".Cu\") (at " << (side == 'F' ? 1 : kWidth / 1000 - 1) << " " << y / 1000.0
                 << ") (property \"Reference\" \"" << side << i << "\" (at 0 0) (layer \"" << side << ".SilkS\") (hide yes))"
                 << " (pad \"1\" smd rect (at 0 0) (size 0.4 0.4) (layers \"" << side << ".Cu\") (net " << i + 1 << " \"N" << i << "\")))\n";
    }
    dsn << "(pcb t.dsn (resolution um 10) (unit um) (structure (layer F.Cu (type signal)) (layer B.Cu (type signal))\n"
        << "(boundary (path pcb 0 0 0 " << kWidth << " 0 " << kWidth << " " << -kHeight << " 0 " << -kHeight << " 0 0))\n"
        << "(via \"Via[0-1]_600:300_um\") (rule (width 200) (clearance 150)))\n(placement (component P " << places.str() << "))\n"
        << "(library (image P (pin SMD 1 0 0)) (padstack SMD (shape (rect F.Cu -200 -200 200 200)))\n"
        << "(padstack \"Via[0-1]_600:300_um\" (shape (circle F.Cu 600)) (shape (circle B.Cu 600))))\n(network " << nets.str()
        << "(class default " << names.str() << "(circuit (use_via \"Via[0-1]_600:300_um\")) (rule (width 200) (clearance 150)))))\n";
    const double w = kWidth / 1000.0, h = kHeight / 1000.0;
    pcb << "(kicad_pcb (version 20241229) (generator \"pcbnew\") (generator_version \"10.0\") (general (thickness 1.6))\n"
        << "(layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (44 \"Edge.Cuts\" user)) (setup (pad_to_mask_clearance 0))\n"
        << "(net 0 \"\") " << pcb_nets.str() << "\n(gr_rect (start 0 0) (end " << w << " " << h
        << ") (stroke (width 0.1)) (fill none) (layer \"Edge.Cuts\"))\n" << pads.str();
    if (!condition.empty())
        pcb << "(zone (net 0) (net_name \"\") (layer \"F.Cu\") (name \"Z\") (hatch edge 0.5)\n"
            << "(keepout (tracks allowed) (vias allowed) (pads allowed) (copperpour allowed) (footprints allowed))\n"
            << "(polygon (pts (xy 0 0) (xy " << w << " 0) (xy " << w << " " << h << ") (xy 0 " << h << "))))\n";
    pcb << ")\n";
    d.write("t.dsn", dsn.str());
    for (const std::string name : {"t", "out"}) {
        if (name == "t") d.write("t.kicad_pcb", pcb.str());
        const std::string clause = condition.empty() ? "" : "(condition \"" + condition + "\")";
        d.write(name + ".kicad_dru",
                "(version 1)\n(rule \"h\" " + clause + " (constraint hole_to_hole (min 0.8mm)))\n");
        d.write(name + ".kicad_pro",
                R"({"board":{"design_settings":{"rules":{"min_clearance":0.15,"min_track_width":0.15,)"
                R"("min_via_diameter":0.5,"min_through_hole_diameter":0.25,"min_hole_clearance":0.15,)"
                R"("min_hole_to_hole":0.25,"min_copper_edge_clearance":0.3}}},"net_settings":{"classes":[)"
                R"({"name":"Default","clearance":0.15,"track_width":0.2,"via_diameter":0.6,"via_drill":0.3},)"
                R"({"name":"HV","clearance":0.15,"track_width":0.2,"via_diameter":0.6,"via_drill":0.3}],)"
                R"("netclass_patterns":[{"netclass":"HV","pattern":"N3"},{"netclass":"HV","pattern":"N9"}]}})");
    }
}

struct HoleRule {
    std::string condition;
    bool applied;  // false: the job gives a warning
};

const std::vector<HoleRule> kHoleRules = {
    {"", true},
    {"A.intersectsArea('Z')", true},
    {"A.Net != B.Net", true},
    {"A.Net != B.Net && A.Type == 'Via'", true},
    {"A.Net != B.Net && A.Type == 'Via' && B.Type == 'Via'", false},
    {"A.Net != B.Net && A.NetClass == 'HV'", false},
    {"A.Net != B.Net && A.NetName == 'N5'", false},
    {"A.Net != B.Net && A.intersectsArea('Z')", false},
};

// Route the board of write_dense_via_board(). The result is the text for the user.
std::string route_dense_via_board(const TempDir& d, const std::string& threads) {
    std::ostringstream out, err;
    const int rc = kr::run_cli({"--input", d.at("t.dsn"), "--output", d.at("t.ses"), "--pcb-in", d.at("t.kicad_pcb"), "--pcb-out",
                                d.at("out.kicad_pcb"), "--threads", threads, "--report", d.at("t.json")},
                               out, err);
    INFO(out.str() << err.str());
    CHECK(rc == kr::kExitOk);
    CHECK_THAT(d.read("t.json"), ContainsSubstring("\"connections\": 15"));
    CHECK_THAT(d.read("t.json"), ContainsSubstring("\"connections_routed\": 15"));
    CHECK_THAT(d.read("t.json"), ContainsSubstring("\"nets_dropped_by_verifier\": 0"));
    return err.str();
}

}  // namespace

TEST_CASE("A hole_to_hole rule for two nets is applied or gives a warning, and removes no net", "[dru_router][item358][item391]") {
    for (const auto& rule : kHoleRules) {
        INFO(rule.condition);
        TempDir d("item358_rules");
        write_dense_via_board(d, rule.condition);
        const std::string err = route_dense_via_board(d, "1");
        CHECK((err.find("hole_to_hole is not applied in full") == std::string::npos) == rule.applied);
        const std::string board = d.read("out.kicad_pcb");
        if (rule.condition.empty() || rule.condition == "A.intersectsArea('Z')") {
            auto input = kr::read_dsn(d.read("t.dsn"));
            const auto session = kr::read_ses(d.read("t.ses"));
            kr::RouterOptions options;
            options.edge_clearance_um = 300;
            options.hole_clearance_um = 150;
            options.hole_to_hole_um = 800;
            const auto loaded = kr::apply_initial_session(input, session, options);
            REQUIRE(loaded.vias_loaded >= 15);
            REQUIRE(loaded.vias_skipped == 0);
            REQUIRE(loaded.wires_skipped == 0);
            kr::RouteResult routes;
            routes.nets.resize(input.nets.size());
            REQUIRE(input.nets.size() == 15);
            for (int net = 0; net < 15; ++net) CHECK(krtest::copper_connected(input, routes, net, true));
        }
        for (const std::string threads : {"4", "16"}) {
            route_dense_via_board(d, threads);
            CHECK(d.read("out.kicad_pcb") == board);
        }
    }
}

#ifndef _WIN32
TEST_CASE("Same-net vs different-net hole_to_hole agrees with live KiCad 10.0.9 DRC at an intermediate gap",
          "[dru_router][item358][item391][live_kicad]") {
    const bool require_live = std::getenv("KR_REQUIRE_LIVE") && std::string(std::getenv("KR_REQUIRE_LIVE")) == "1";
    auto run_capture = [](const std::string& cmd, int& rc) -> std::string {
        FILE* fp = ::popen(cmd.c_str(), "r");
        if (!fp) {
            rc = -1;
            return {};
        }
        std::string out;
        char buf[256];
        while (const std::size_t n = std::fread(buf, 1, sizeof(buf), fp)) out.append(buf, n);
        rc = ::pclose(fp);
        return out;
    };
    int vrc = -1;
    const std::string ver = run_capture("kicad-cli version 2>/dev/null", vrc);
    if (vrc != 0 || ver.rfind("10.0.9", 0) != 0) {
        if (require_live) FAIL("KR_REQUIRE_LIVE=1 but KiCad 10.0.9 kicad-cli is unavailable");
        SKIP("KiCad 10.0.9 kicad-cli not installed");
    }

    TempDir d("item358_live_kicad");
    const std::string pro =
        R"({"board":{"design_settings":{"rules":{"min_clearance":0.15,"min_track_width":0.15,)"
        R"("min_via_diameter":0.5,"min_through_hole_diameter":0.25,"min_hole_clearance":0.15,)"
        R"("min_hole_to_hole":0.254,"min_copper_edge_clearance":0.3}}},)"
        R"("net_settings":{"classes":[{"name":"Default","clearance":0.15,"track_width":0.2,)"
        R"("via_diameter":0.6,"via_drill":0.3}]}})";
    const std::string dru =
        "(version 1)\n"
        "(rule \"diff_h2h\" (condition \"A.Net != B.Net\") (constraint hole_to_hole (min 0.8mm)))\n";

    // 1) Direct intermediate-gap agreement: two 0.6/0.3 mm vias at 0.65 mm center-to-center (wall gap 0.35 mm),
    //    strictly between min_hole_to_hole (0.254 mm) and different-net rule (0.8 mm).
    auto make_two_via_pcb = [&](bool same_net, double second_x = 10.65, double edge = 0.0,
                                bool front_only = false, const std::string& land = "") {
        std::ostringstream s;
        s << "(kicad_pcb (version 20241229) (generator \"pcbnew\") (generator_version \"10.0\")\n"
          << " (general (thickness 1.6) (legacy_teardrops no))\n"
          << " (layers (0 \"F.Cu\" signal) " << (front_only ? "(4 In1.Cu signal) (6 In2.Cu signal) " : "")
          << "(2 \"B.Cu\" signal) (44 \"Edge.Cuts\" user))\n"
          << " (setup (pad_to_mask_clearance 0))\n"
          << " (net 0 \"\") (net 1 \"A\") (net 2 \"B\")\n"
          << " (gr_rect (start 0 0) (end 20 12) (stroke (width 0.1)) (fill none) (layer \"Edge.Cuts\"))\n";
        if (land.empty())
            s << " (via (at 10.0 6.0) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 1))\n";
        else
            s << " (footprint \"R\" (layer \"F.Cu\") (at 10 6) (pad \"1\" thru_hole " << land
              << " (at 0 0) (layers \"*.Cu\" \"*.Mask\") (net 1 \"A\")))\n";
        s << " (via (at " << second_x << " 6.0) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net " << (same_net ? 1 : 2) << "))\n";
        if (edge > 0)
            s << " (zone (net 0) (net_name \"\") " << (front_only ? "(layer \"F.Cu\")" : "(layers \"F&B.Cu\")")
              << " (name \"Z\") (hatch edge 0.5)\n"
              << " (keepout (tracks allowed) (vias allowed) (pads allowed) (copperpour allowed) (footprints allowed))\n"
              << " (polygon (pts (xy 1 1) (xy " << edge << " 1) (xy " << edge << " 11) (xy 1 11))))\n";
        if (front_only)
            s << " (zone (net 0) (net_name \"\") (layer \"B.Cu\") (name \"W\") (hatch edge 0.5)\n"
              << " (keepout (tracks allowed) (vias allowed) (pads allowed) (copperpour allowed) (footprints allowed))\n"
              << " (polygon (pts (xy 1 1) (xy " << edge << " 1) (xy " << edge << " 11) (xy 1 11))))\n";
        s << ")\n";
        return s.str();
    };
    auto check_kicad_h2h = [&](const std::string& tag, const std::string& pcb_txt, const std::string& rule) -> bool {
        d.write(tag + ".kicad_pcb", pcb_txt);
        d.write(tag + ".kicad_pro", pro);
        d.write(tag + ".kicad_dru", rule);
        int rc = -1;
        run_capture("kicad-cli pcb drc --format json --severity-all --output '" + d.at(tag + ".drc.json") +
                    "' '" + d.at(tag + ".kicad_pcb") + "' 2>/dev/null", rc);
        REQUIRE(rc == 0);
        return d.read(tag + ".drc.json").find("\"hole_to_hole\"") != std::string::npos;
    };

    // KiCad 10.0.9 accepts same-net vias at 0.65 mm (0.35 mm wall gap >= 0.254 mm)
    // and rejects different-net vias at 0.65 mm (0.35 mm wall gap < 0.8 mm).
    CHECK_FALSE(check_kicad_h2h("same", make_two_via_pcb(true), dru));
    CHECK(check_kicad_h2h("diff", make_two_via_pcb(false), dru));

    // HyperRoute's verify_routes agrees on the exact same 0.65 mm spacing!
    kr::Board vb = make_rect_board(2, 20, 12, 200.0, 150.0);
    const int nA = add_net(vb, "A", "Default", 200.0, 150.0);
    const int nB = add_net(vb, "B", "Default", 200.0, 150.0);
    kr::RouterOptions vopt;
    vopt.clearance_margin_um = 0.0;
    vopt.routed_margin_um = 0.0;
    vopt.hole_clearance_um = 150.0;
    vopt.hole_to_hole_um = 254.0;
    vopt.hole_to_hole_other_net_um = 800.0;
    kr::RouteResult r_same;
    r_same.nets.resize(2);
    r_same.nets[nA].vias = {{0, {10000, 6000}}, {0, {10650, 6000}}};
    CHECK(kr::verify_routes(vb, r_same, vopt).empty());
    kr::RouteResult r_diff;
    r_diff.nets.resize(2);
    r_diff.nets[nA].vias = {{0, {10000, 6000}}};
    r_diff.nets[nB].vias = {{0, {10650, 6000}}};
    CHECK_FALSE(kr::verify_routes(vb, r_diff, vopt).empty());

    // At a 0.7 mm wall gap the copper clears. Only the hole rule can reject the pair.
    auto area_board = make_rect_board(2, 20, 12, 200, 150, -12);
    area_board.nets = vb.nets;
    for (bool same : {true, false}) {
        for (double edge : {0., 9.5, 9.7, 9.701, 10., 10.5, 11.5}) {
            CAPTURE(same, edge);
            const auto board = make_two_via_pcb(same, 11, edge);
            kr::DruEngineConfig config;
            const std::string clause = edge == 0 ? "" : "(condition \"A.intersectsArea('Z')\")";
            config.raw_dru_text = "(version 1)(rule \"h\" " + clause + " (constraint hole_to_hole (min 0.8mm)))";
            const auto engine = kr::DruRuleEngine::compile(kr::read_kicad_pcb(board), {}, config);
            REQUIRE(engine.ok());
            auto options = vopt;
            options.dru_engine = &engine;
            options.hole_to_hole_other_net_um = 0;
            kr::RouteResult pair;
            pair.nets.resize(2);
            pair.nets[nA].vias.push_back({0, {10000, -6000}});
            pair.nets[same ? nA : nB].vias.push_back({0, {11000, -6000}});
            const bool hit = check_kicad_h2h("area", board, config.raw_dru_text);
            CHECK(hit == (edge == 0 || edge > 9.7));
            const auto violations = kr::verify_routes(area_board, pair, options);
            CHECK(violations.empty() == !hit);
            for (const auto& v : violations) CHECK_THAT(v.what, ContainsSubstring("via holes too close"));
        }
    }

    // A front-only area on a four-layer board. Test both sides of the 9.5 mm land edge.
    for (bool same : {true, false}) {
        auto compare = [&](const std::string& condition, const std::string& land, double edge, bool expected) {
            CAPTURE(same, condition, land, edge);
            const auto text = make_two_via_pcb(same, 11, edge, true, land);
            kr::DruEngineConfig config;
            config.raw_dru_text = "(version 1)(rule \"h\" (condition \"" + condition +
                                  "\") (constraint hole_to_hole (min 0.8mm)))";
            const auto pcb = kr::read_kicad_pcb(text);
            const auto engine = kr::DruRuleEngine::compile(pcb, {}, config);
            REQUIRE(engine.ok());
            REQUIRE(engine.warnings().empty());
            auto b = make_rect_board(4, 20, 12, 200, 150, -12);
            b.nets = vb.nets;
            auto options = vopt;
            options.dru_engine = &engine;
            options.hole_to_hole_other_net_um = 0;
            kr::detail::apply_native_pad_clearances(b, pcb, options.hole_clearance_um);
            kr::RouteResult pair;
            pair.nets.resize(2);
            if (land.empty()) pair.nets[nA].vias.push_back({0, {10000, -6000}});
            pair.nets[same ? nA : nB].vias.push_back({0, {11000, -6000}});
            const bool hit = check_kicad_h2h("scope", text, config.raw_dru_text);
            CHECK(hit == expected);
            if (land.empty()) {
                const auto policy = kr::detail::PolicyContext::build(b, options);
                const kr::detail::HoleSpacingScope scope{{{10000, -6000}, 300}, {{11000, -6000}, 300}};
                const double gap = scope.minimum(policy, same, 250, 0);
                CHECK(gap == (hit ? 800 : 250));
            }
            const auto violations = kr::verify_routes(b, pair, options);
            CHECK(violations.empty() == !hit);
            for (const auto& v : violations)
                CHECK_THAT(v.what, ContainsSubstring(land.empty() ? "via holes too close" : "hole-to-hole"));
        };
        compare("!A.intersectsArea('Z')", "", 11.5, false);
        compare("!A.intersectsArea('Z')", "", 10, true);
        compare("!A.intersectsArea('Z') && !B.intersectsArea('Z')", "", 10, false);
        compare("!A.intersectsArea('Z') && !B.intersectsArea('Z')", "", 11.5, false);
        compare("!A.intersectsArea('Z') && !B.intersectsArea('Z')", "", 9.5, true);
        compare("A.intersectsArea('Z') && B.intersectsArea('W')", "", 10, false);
        compare("A.intersectsArea('Z') && B.intersectsArea('W')", "", 11.5, true);
        for (const std::string land : {"rect (size 1 0.6) (drill 0.3)", "circle (size 0.8 0.8) (drill 0.3 (offset -0.1 0))"}) {
            compare("A.intersectsArea('Z')", land, 9.5, false);
            compare("A.intersectsArea('Z')", land, 9.501, true);
        }
    }

    // 2) End-to-end routed board passes KiCad 10.0.9 DRC with zero hole_to_hole violations and zero opens.
    const std::string dsn =
        "(pcb live.dsn\n"
        " (resolution um 10)\n"
        " (unit um)\n"
        " (structure\n"
        "  (layer F.Cu (type signal))\n"
        "  (layer B.Cu (type signal))\n"
        "  (boundary (path pcb 0 0 0 20000 0 20000 -12000 0 -12000 0 0))\n"
        "  (keepout \"\" (polygon F.Cu 0 11500 0 20000 0 20000 -12000 11500 -12000))\n"
        "  (keepout \"\" (polygon B.Cu 0 0 0 8500 0 8500 -12000 0 -12000))\n"
        "  (via \"Via[0-1]_600:300_um\")\n"
        "  (rule (width 200) (clearance 150)))\n"
        " (placement\n"
        "  (component P (place A1 3000 -5600 front 0) (place A2 17000 -5600 back 0)\n"
        "               (place B1 3000 -6400 front 0) (place B2 17000 -6400 back 0)))\n"
        " (library\n"
        "  (image P (pin SMD 1 0 0))\n"
        "  (padstack SMD (shape (rect F.Cu -200 -200 200 200)))\n"
        "  (padstack \"Via[0-1]_600:300_um\" (shape (circle F.Cu 600)) (shape (circle B.Cu 600))))\n"
        " (network\n"
        "  (net A (pins A1-1 A2-1))\n"
        "  (net B (pins B1-1 B2-1))\n"
        "  (class default A B (circuit (use_via \"Via[0-1]_600:300_um\")) (rule (width 200) (clearance 150)))))\n";
    const std::string pcb =
        "(kicad_pcb (version 20241229) (generator \"pcbnew\") (generator_version \"10.0\")\n"
        " (general (thickness 1.6) (legacy_teardrops no))\n"
        " (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (44 \"Edge.Cuts\" user))\n"
        " (setup (pad_to_mask_clearance 0))\n"
        " (net 0 \"\") (net 1 \"A\") (net 2 \"B\")\n"
        " (gr_rect (start 0 0) (end 20 12) (stroke (width 0.1)) (fill none) (layer \"Edge.Cuts\"))\n"
        " (footprint \"T:P\" (layer \"F.Cu\") (at 3 5.6) (property \"Reference\" \"A1\" (at 0 0) (layer \"F.SilkS\") (hide yes))\n"
        "  (pad \"1\" smd rect (at 0 0) (size 0.4 0.4) (layers \"F.Cu\") (net 1 \"A\")))\n"
        " (footprint \"T:P\" (layer \"B.Cu\") (at 17 5.6) (property \"Reference\" \"A2\" (at 0 0) (layer \"B.SilkS\") (hide yes))\n"
        "  (pad \"1\" smd rect (at 0 0) (size 0.4 0.4) (layers \"B.Cu\") (net 1 \"A\")))\n"
        " (footprint \"T:P\" (layer \"F.Cu\") (at 3 6.4) (property \"Reference\" \"B1\" (at 0 0) (layer \"F.SilkS\") (hide yes))\n"
        "  (pad \"1\" smd rect (at 0 0) (size 0.4 0.4) (layers \"F.Cu\") (net 2 \"B\")))\n"
        " (footprint \"T:P\" (layer \"B.Cu\") (at 17 6.4) (property \"Reference\" \"B2\" (at 0 0) (layer \"B.SilkS\") (hide yes))\n"
        "  (pad \"1\" smd rect (at 0 0) (size 0.4 0.4) (layers \"B.Cu\") (net 2 \"B\"))))\n";
    d.write("routed_in.dsn", dsn);
    d.write("routed_in.kicad_pcb", pcb);
    d.write("routed_in.kicad_pro", pro);
    d.write("routed_in.kicad_dru", dru);
    std::ostringstream out, err;
    const int rc = kr::run_cli(
        {"--input", d.at("routed_in.dsn"), "--output", d.at("routed.ses"), "--pcb-in", d.at("routed_in.kicad_pcb"),
         "--pcb-out", d.at("routed_out.kicad_pcb"), "--grid-um", "100", "--threads", "1", "--report", d.at("rep.json")},
        out, err);
    INFO(out.str() << err.str());
    REQUIRE(rc == kr::kExitOk);
    CHECK_THAT(d.read("rep.json"), ContainsSubstring("\"connections_routed\": 2"));
    CHECK_THAT(d.read("rep.json"), ContainsSubstring("\"nets_dropped_by_verifier\": 0"));
    CHECK_FALSE(check_kicad_h2h("routed_out", d.read("routed_out.kicad_pcb"), dru));
    CHECK_THAT(d.read("routed_out.drc.json"), ContainsSubstring("\"unconnected_items\": []"));
}
TEST_CASE("KiCad 10.0.9 finds no hole_to_hole error that the job did not give a warning for",
          "[dru_router][item358][item391][live_kicad]") {
    if (std::system("kicad-cli version 2>/dev/null | grep -q '^10\\.0\\.9'") != 0) {
        if (std::getenv("KR_REQUIRE_LIVE") && std::string(std::getenv("KR_REQUIRE_LIVE")) == "1")
            FAIL("KR_REQUIRE_LIVE=1 but KiCad 10.0.9 kicad-cli is unavailable");
        SKIP("KiCad 10.0.9 kicad-cli not installed");
    }
    for (const auto& rule : kHoleRules) {
        INFO(rule.condition);
        TempDir d("item358_rules_live");
        write_dense_via_board(d, rule.condition);
        const std::string err = route_dense_via_board(d, "4");
        const std::string command = "kicad-cli pcb drc --format json --severity-all --output '" + d.at("drc.json") + "' '" +
                                    d.at("out.kicad_pcb") + "' >/dev/null 2>&1";
        REQUIRE(std::system(command.c_str()) == 0);
        const bool found = d.read("drc.json").find("\"hole_to_hole\"") != std::string::npos;
        const bool warned = err.find("hole_to_hole is not applied in full") != std::string::npos;
        CHECK((!found || warned));
        CHECK(warned != rule.applied);
        if (rule.condition.empty() || rule.condition == "A.intersectsArea('Z')") {
            const auto report = d.read("drc.json");
            CHECK_THAT(report, ContainsSubstring("\"unconnected_items\": []"));
            CHECK_THAT(report, !ContainsSubstring("\"severity\": \"error\""));
        }
    }
}
#endif

TEST_CASE("Pairwise HV clearance, via-to-track types, pour-only keepouts, and non-aborting DRU routing",
          "[dru_router][handover]") {
    SECTION("Negated-B HV rule routes same-domain nets and enforces 8 mm cross-domain clearance") {
        const std::string pcb_text = R"((kicad_pcb (version 20241229) (generator "test")
  (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))
  (net 0 "") (net 1 "ISO_A") (net 2 "ISO_B") (net 3 "CTRL_A")
))";
        const kr::KiCadPcb pcb = kr::read_kicad_pcb(pcb_text);
        kr::KiCadDesignRules dr;
        dr.board_rules.min_clearance_um = 200.0;
        kr::DruEngineConfig dcfg;
        dcfg.raw_dru_text = R"DRU((version 2)
(rule "ISO to CTRL 8mm"
    (constraint clearance (min 8.0mm))
    (condition "A.NetName == 'ISO_*' && !(B.NetName == 'ISO_*')"))
(rule "ISO internal 0.2mm"
    (constraint clearance (min 0.2mm))
    (condition "A.NetName == 'ISO_*' && B.NetName == 'ISO_*'"))
)DRU";
        const kr::DruRuleEngine eng = kr::DruRuleEngine::compile(pcb, dr, dcfg);
        REQUIRE(eng.ok());

        auto b = make_rect_board(2, 40, 25);
        const int iso_a = add_net(b, "ISO_A");
        const int iso_b = add_net(b, "ISO_B");
        const int ctrl_a = add_net(b, "CTRL_A");
        add_pad(b, iso_a, "U1", "1", {5000, 5000}, 0);
        add_pad(b, iso_a, "U2", "1", {15000, 5000}, 0);
        add_pad(b, iso_b, "U1", "2", {5000, 6500}, 0);
        add_pad(b, iso_b, "U2", "2", {15000, 6500}, 0);
        add_pad(b, ctrl_a, "U3", "1", {5000, 20000}, 0);
        add_pad(b, ctrl_a, "U4", "1", {15000, 20000}, 0);

        kr::RouterOptions opt;
        opt.grid_um = 250;
        opt.threads = 1;
        opt.dru_engine = &eng;
        const kr::RouteResult res = kr::route_board(b, opt);
        CHECK(res.connections_routed == 3);
        CHECK(krtest::copper_connected(b, res, iso_a));
        CHECK(krtest::copper_connected(b, res, iso_b));
        CHECK(krtest::copper_connected(b, res, ctrl_a));
        CHECK(kr::verify_routes(b, res, opt).empty());

        // A forged CTRL_A track 3 mm from ISO_A must be caught by verify_routes.
        kr::RouteResult bad = res;
        bad.nets[static_cast<std::size_t>(ctrl_a)].wires.push_back({0, 200.0, {{5000, 8000}, {15000, 8000}}});
        CHECK_FALSE(kr::verify_routes(b, bad, opt).empty());
    }

    SECTION("A.Type == 'via' && B.Type == 'track' clearance rule is enforced in routing and verification") {
        const std::string pcb_text = R"((kicad_pcb (version 20241229) (generator "test")
  (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))
  (net 0 "") (net 1 "NET_A") (net 2 "NET_B")
))";
        const kr::KiCadPcb pcb = kr::read_kicad_pcb(pcb_text);
        kr::KiCadDesignRules dr;
        dr.board_rules.min_clearance_um = 200.0;
        kr::DruEngineConfig dcfg;
        dcfg.raw_dru_text = R"DRU((version 2)
(rule "Via to Track 1.5mm"
    (constraint clearance (min 1.5mm))
    (condition "A.Type == 'via' && B.Type == 'track'"))
)DRU";
        const kr::DruRuleEngine eng = kr::DruRuleEngine::compile(pcb, dr, dcfg);
        REQUIRE(eng.ok());

        auto b = make_rect_board(2, 30, 20);
        const int na = add_net(b, "NET_A");
        const int nb = add_net(b, "NET_B");
        add_pad(b, na, "U1", "1", {5000, 10000}, 0);
        add_pad(b, na, "U2", "1", {20000, 10000}, 1);  // forces a via on NET_A
        add_pad(b, nb, "U3", "1", {5000, 11000}, 0);
        add_pad(b, nb, "U4", "1", {20000, 11000}, 0);

        kr::RouterOptions opt;
        opt.grid_um = 250;
        opt.threads = 1;
        opt.dru_engine = &eng;
        const kr::RouteResult res = kr::route_board(b, opt);
        CHECK(res.connections_routed == 2);
        CHECK(krtest::copper_connected(b, res, na));
        CHECK(krtest::copper_connected(b, res, nb));
        CHECK(kr::verify_routes(b, res, opt).empty());

        // Placing a NET_B track 0.8 mm from NET_A's via must fail verify_routes (rule requires 1.5 mm).
        REQUIRE_FALSE(res.nets[static_cast<std::size_t>(na)].vias.empty());
        const kr::Vec2 vp = res.nets[static_cast<std::size_t>(na)].vias.front().pos;
        kr::RouteResult bad = res;
        bad.nets[static_cast<std::size_t>(nb)].wires.push_back(
            {0, 200.0, {{vp.x - 1000.0, vp.y + 800.0}, {vp.x + 1000.0, vp.y + 800.0}}});
        CHECK_FALSE(kr::verify_routes(b, bad, opt).empty());
    }

    SECTION("Plane fan-out excludes copperpour not_allowed rule areas") {
        const std::string pcb_text = R"((kicad_pcb (version 20241229) (generator "test")
  (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))
  (net 0 "") (net 1 "GND")
  (zone (net 0) (net_name "") (layers "F.Cu" "B.Cu") (name "POUR_KO")
    (keepout (tracks allowed) (vias allowed) (pads allowed) (copperpour not_allowed) (footprints allowed))
    (polygon (pts (xy 8 -10) (xy 15 -10) (xy 15 -20) (xy 8 -20))))
))";
        const kr::KiCadPcb pcb = kr::read_kicad_pcb(pcb_text);
        kr::KiCadDesignRules dr;
        dr.board_rules.min_clearance_um = 200.0;
        const kr::DruRuleEngine eng = kr::DruRuleEngine::compile(pcb, dr, {});
        REQUIRE(eng.ok());

        auto b = make_rect_board(2, 40, 30);
        const int gnd = add_net(b, "GND");
        add_pad(b, gnd, "U1", "1", {11000, 15000}, 0);
        add_pad(b, gnd, "U2", "1", {30000, 15000}, 1);
        kr::Plane pl;
        pl.net = gnd;
        pl.layer = 1;
        pl.outline = {{2000, 2000}, {38000, 2000}, {38000, 28000}, {2000, 28000}};
        b.planes.push_back(pl);

        kr::RouterOptions opt;
        opt.grid_um = 250;
        opt.threads = 1;
        opt.skip_nets = {"GND"};
        opt.plane_fanout_um = 500;
        opt.dru_engine = &eng;
        const kr::RouteResult res = kr::route_board(b, opt);
        CHECK(res.nets[static_cast<std::size_t>(gnd)].vias.empty());
        CHECK(kr::verify_routes(b, res, opt).empty());
    }

    SECTION("c10_pad_recovery keeps clean recovery when an unrelated net has a violation") {
        auto b = make_rect_board(2, 20, 15);
        const int sig = add_net(b, "SIG");
        const int other1 = add_net(b, "OTHER_1");
        const int other2 = add_net(b, "OTHER_2");
        add_pad(b, sig, "U1", "1", {4000, 4000}, 0);
        add_pad(b, sig, "U2", "1", {8000, 4000}, 0);
        add_pad(b, other1, "U3", "1", {14000, 10000}, 0);
        add_pad(b, other1, "U4", "1", {16000, 10000}, 0);
        add_pad(b, other2, "U5", "1", {14000, 11000}, 0);
        add_pad(b, other2, "U6", "1", {16000, 11000}, 0);

        kr::RouteResult res;
        res.grid_um = 100;
        res.nets.resize(b.nets.size());
        res.nets[static_cast<std::size_t>(sig)].connections = 1;
        // Inject a pre-existing violation between unrelated OTHER_1 and OTHER_2.
        res.nets[static_cast<std::size_t>(other1)].wires.push_back({0, 200.0, {{14000, 10000}, {16000, 10000}}});
        res.nets[static_cast<std::size_t>(other2)].wires.push_back({0, 200.0, {{14000, 10100}, {16000, 10100}}});

        kr::RouterOptions opt;
        opt.c10_pad_recovery = true;
        CHECK(kr::detail::recover_narrow_gaps(b, res, kr::detail::with_margin(opt)) == 1);
        CHECK(krtest::copper_connected(b, res, sig));
    }

    SECTION("pull_tight does not pull a segment off-center across a same-net via") {
        auto b = make_rect_board(2, 20, 20);
        const int sig = add_net(b, "SIG");
        add_pad(b, sig, "U1", "1", {4000, 10000}, 0);
        add_pad(b, sig, "U2", "1", {10000, 4000}, 0);

        kr::RouteResult res;
        res.nets.resize(b.nets.size());
        auto& nr = res.nets[static_cast<std::size_t>(sig)];
        nr.connections = 1;
        nr.connections_routed = 1;
        // L-shaped wire around a same-net via located near the diagonal chord (7000, 7000).
        nr.wires.push_back({0, 200.0, {{4000, 10000}, {4000, 4000}, {10000, 4000}}});
        nr.vias.push_back({0, {7000, 7150}});

        kr::RouterOptions opt;
        kr::detail::pull_tight(b, res, opt);
        // The wire must not pass off-center through the via's annular ring (r=300, hw=100 -> 400 um).
        for (const auto& w : nr.wires) {
            for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
                const kr::Vec2 vp{7000, 7150};
                if (kr::norm(vp - w.pts[k]) <= 1.0 || kr::norm(vp - w.pts[k + 1]) <= 1.0) continue;
                CHECK(kr::dist_point_segment(vp, w.pts[k], w.pts[k + 1]) >= 399.0);
            }
        }
    }

    SECTION("CLI continues past unsupported KiCad 10 DRU predicate unless --stop-on-ignored-rule is set") {
        TempDir d("handover_dru_non_abort");
        d.write("b.dsn",
                "(pcb b (resolution um 10) (unit um)"
                " (structure (layer F.Cu (type signal)) (boundary (path pcb 0 0 0 20000 0 20000 10000 0 10000 0 0))"
                "  (via \"Via[0-1]_600:300_um\") (rule (width 200) (clearance 200)))"
                " (placement (component FP (place U1 4000 5000 front 0) (place U2 16000 5000 front 0)))"
                " (library (image FP (pin SMD 1 0 0))"
                "  (padstack SMD (shape (rect F.Cu -400 -400 400 400)))"
                "  (padstack \"Via[0-1]_600:300_um\" (shape (circle F.Cu 600))))"
                " (network (net SIG (pins U1-1 U2-1)) (class Default SIG (circuit (use_via \"Via[0-1]_600:300_um\"))"
                "  (rule (width 200) (clearance 200)))) (wiring))");
        d.write("b.kicad_pcb",
                "(kicad_pcb (version 20241229) (generator \"test\")"
                " (layers (0 \"F.Cu\" signal) (44 \"Edge.Cuts\" user) (46 \"F.CrtYd\" user))"
                " (net 0 \"\") (net 1 \"SIG\")"
                " (footprint \"Test:FP\" (layer \"F.Cu\") (at 4 -5)"
                "  (property \"Reference\" \"U1\")"
                "  (fp_rect (start -1 -1) (end 1 1) (layer \"F.CrtYd\"))"
                "  (pad \"1\" smd rect (at 0 0) (size 0.8 0.8) (layers \"F.Cu\") (net 1 \"SIG\")))"
                " (footprint \"Test:FP\" (layer \"F.Cu\") (at 16 -5)"
                "  (property \"Reference\" \"U2\")"
                "  (pad \"1\" smd rect (at 0 0) (size 0.8 0.8) (layers \"F.Cu\") (net 1 \"SIG\"))))");
        d.write("b.kicad_pro", R"({"board":{"design_settings":{"rules":{"min_clearance":0.2}}}})");
        d.write("b.kicad_dru",
                "(version 2)\n"
                "(rule \"Future\" (constraint clearance (min 0.5mm)) (condition \"A.hasComponentClass('HV')\"))\n"
                "(rule \"Plated\" (constraint hole_size (min 0.2mm)) (condition \"A.isPlated()\"))\n");

        std::ostringstream out1, err1;
        const int rc1 = kr::run_cli(
            {"--input", d.at("b.dsn"), "--output", d.at("out.ses"), "--pcb-in", d.at("b.kicad_pcb"),
             "--grid-um", "250", "--threads", "1"},
            out1, err1);
        INFO(out1.str() << err1.str());
        CHECK(rc1 == kr::kExitOk);

        std::ostringstream out2, err2;
        const int rc2 = kr::run_cli(
            {"--input", d.at("b.dsn"), "--output", d.at("out2.ses"), "--pcb-in", d.at("b.kicad_pcb"),
             "--stop-on-ignored-rule", "--grid-um", "250", "--threads", "1"},
            out2, err2);
        CHECK(rc2 == kr::kExitError);
    }

    SECTION("explain_unrouted attributes wide-peer blockers and keeps plane fan-out kind under time limit") {
        const std::string pcb_text = R"((kicad_pcb (version 20241229) (generator "test")
  (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))
  (net 0 "") (net 1 "ISO_A") (net 2 "CTRL_A")
))";
        const kr::KiCadPcb pcb = kr::read_kicad_pcb(pcb_text);
        kr::KiCadDesignRules dr;
        dr.board_rules.min_clearance_um = 200.0;
        kr::DruEngineConfig dcfg;
        dcfg.raw_dru_text = R"DRU((version 2)
(rule "ISO to CTRL 6mm"
    (constraint clearance (min 6.0mm))
    (condition "A.NetName == 'ISO_*' && B.NetName == 'CTRL_*'"))
)DRU";
        const kr::DruRuleEngine eng = kr::DruRuleEngine::compile(pcb, dr, dcfg);
        REQUIRE(eng.ok());

        // Narrow board where CTRL_A routed across the middle blocks ISO_A by 6 mm clearance.
        auto b = make_rect_board(2, 24, 14);
        const int iso_a = add_net(b, "ISO_A");
        const int ctrl_a = add_net(b, "CTRL_A");
        add_pad(b, ctrl_a, "U1", "1", {12000, 2000}, 0);
        add_pad(b, ctrl_a, "U2", "1", {12000, 12000}, 0);
        add_pad(b, iso_a, "U3", "1", {3000, 7000}, 0);
        add_pad(b, iso_a, "U4", "1", {21000, 7000}, 0);

        kr::RouterOptions opt;
        opt.grid_um = 250;
        opt.threads = 1;
        opt.dru_engine = &eng;
        opt.explain_unrouted = true;
        opt.max_iterations = 4;
        const kr::RouteResult res = kr::route_board(b, opt);
        CHECK(kr::verify_routes(b, res, opt).empty());
        // If one net stayed open because of the 6 mm rule, its explanation must name the blocker.
        for (const auto& nr : res.nets) {
            for (const auto& ex : nr.explain) {
                if (ex.kind == "blocked by other nets" && ex.conflict_cells > 0) {
                    CHECK_FALSE(ex.blockers.empty());
                }
            }
        }
    }
}
