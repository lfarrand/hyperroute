// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 182: optional routing modes, negative checks, determinism, and rollback.

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "kr/board.hpp"
#include "kr/board_audit.hpp"
#include "kr/bus_guidance.hpp"
#include "kr/cli.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/router.hpp"
#include "kr/routing_plan.hpp"
#include "kr/ses_writer.hpp"
#include "kr/via_spans.hpp"
#include "route_checks.hpp"

namespace {

namespace fs = std::filesystem;

struct TempDir182 {
    fs::path dir;
    explicit TempDir182(const std::string& tag) {
        dir = fs::temp_directory_path() / ("kr_item182_" + tag);
        std::error_code ec;
        fs::remove_all(dir, ec);
        fs::create_directories(dir);
    }
    ~TempDir182() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

std::string read_text_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

std::string render_ses(const kr::Board& b, const kr::RouteResult& r) {
    std::ostringstream os;
    kr::write_ses(os, b, r, "out.ses", b.name);
    return os.str();
}

void write_text_file(const fs::path& p, const std::string& data) {
    std::ofstream f(p, std::ios::binary);
    f << data;
}

kr::DrillPairRule make_drill_pair(kr::ViaKind kind, int from, int to, double min_dia, double min_drill) {
    kr::DrillPairRule r;
    r.kind = kind;
    r.layer_from = from;
    r.layer_to = to;
    r.min_diameter_um = min_dia;
    r.min_drill_um = min_drill;
    return r;
}

kr::Board make_four_layer_board(bool include_through_via, bool include_blind_f_in1, bool include_buried_in1_in2) {
    kr::Board b;
    b.name = "item182_4l.dsn";
    b.boundaries = {{{0.0, 0.0}, {40000.0, 0.0}, {40000.0, 30000.0}, {0.0, 30000.0}}};
    b.layers = {{"F.Cu", false}, {"In1.Cu", false}, {"In2.Cu", false}, {"B.Cu", false}};
    b.default_width = 200.0;
    b.default_clearance = 200.0;

    auto add_via = [&](const std::string& name, kr::ViaKind kind, int from, int to, double dia, double drill) {
        kr::ViaPadstack vp;
        vp.name = name;
        vp.kind = kind;
        vp.top = vp.layer_from = from;
        vp.bot = vp.layer_to = to;
        vp.diameter = dia;
        vp.drill = drill;
        b.vias.push_back(std::move(vp));
    };

    if (include_through_via) add_via("Via[0-3]_600:300_um", kr::ViaKind::Through, 0, 3, 600.0, 300.0);
    if (include_blind_f_in1) add_via("Via[0-1]_350:150_um", kr::ViaKind::Blind, 0, 1, 350.0, 150.0);
    if (include_buried_in1_in2) add_via("Via[1-2]_350:150_um", kr::ViaKind::Buried, 1, 2, 350.0, 150.0);
    return b;
}

void add_smd_pad(kr::Board& b, const std::string& ref, const std::string& pin, int layer, kr::Vec2 pos, int net_idx) {
    kr::Pad p;
    p.ref = ref;
    p.pin = pin;
    p.pos = pos;
    p.net = net_idx;
    p.copper.push_back({layer, kr::Shape::rect(pos.x - 250.0, pos.y - 250.0, pos.x + 250.0, pos.y + 250.0)});
    const int pi = static_cast<int>(b.pads.size());
    b.pads.push_back(std::move(p));
    b.nets[static_cast<std::size_t>(net_idx)].pads.push_back(pi);
}

kr::Board make_bus_board(int num_layers) {
    kr::Board b = (num_layers == 4) ? make_four_layer_board(true, true, false) : kr::Board{};
    if (num_layers == 2) {
        b.name = "item182_2l.dsn";
        b.boundaries = {{{0.0, 0.0}, {40000.0, 0.0}, {40000.0, 30000.0}, {0.0, 30000.0}}};
        b.layers = {{"F.Cu", false}, {"B.Cu", false}};
        b.default_width = 200.0;
        b.default_clearance = 200.0;
        kr::ViaPadstack vp;
        vp.name = "Via[0-1]_600:300_um";
        vp.kind = kr::ViaKind::Through;
        vp.top = vp.layer_from = 0;
        vp.bot = vp.layer_to = 1;
        vp.diameter = 600.0;
        vp.drill = 300.0;
        b.vias.push_back(std::move(vp));
    }

    for (int i = 0; i < 4; ++i) {
        kr::Net n;
        n.name = "BUS_" + std::to_string(i);
        n.width = b.default_width;
        n.clearance = b.default_clearance;
        n.via = 0;
        b.nets.push_back(std::move(n));
        const double y = 8000.0 + static_cast<double>(i) * 1500.0;
        add_smd_pad(b, "U1", std::to_string(i + 1), 0, {6000.0, y}, i);
        add_smd_pad(b, "U2", std::to_string(i + 1), (num_layers == 4 && i == 0) ? 1 : 0, {32000.0, y}, i);
    }
    return b;
}

std::string make_swap_pcb_text() {
    return R"((kicad_pcb
  (version 20241229)
  (generator "pcbnew")
  (generator_version "10.0")
  (general (thickness 1.6))
  (layers
    (0 "F.Cu" signal)
    (31 "B.Cu" signal)
    (44 "Edge.Cuts" user)
  )
  (setup (pad_to_mask_clearance 0))
  (net 0 "")
  (net 1 "SIG_A")
  (net 2 "SIG_B")
  (net 3 "SIG_LOCKED")
  (net 4 "GND")
  (gr_rect (start 0 0) (end 40 30) (layer "Edge.Cuts") (stroke (width 0.1) (type solid)))
  (footprint "Test:Bank4" (layer "F.Cu") (at 8 15)
    (property "Reference" "U1" (at 0 -4 0) (layer "F.SilkS"))
    (pad "1" smd rect (at 0 -3) (size 0.8 0.8) (layers "F.Cu") (net 2 "SIG_B"))
    (pad "2" smd rect (at 0 -1) (size 0.8 0.8) (layers "F.Cu") (net 1 "SIG_A"))
    (pad "3" smd rect (at 0 1) (size 0.8 0.8) (layers "F.Cu") (net 3 "SIG_LOCKED"))
    (pad "4" smd rect (at 0 3) (size 0.8 0.8) (layers "F.Cu") (net 4 "GND"))
  )
  (footprint "Test:Target4" (layer "F.Cu") (at 30 15)
    (property "Reference" "J1" (at 0 -4 0) (layer "F.SilkS"))
    (pad "1" smd rect (at 0 -3) (size 0.8 0.8) (layers "F.Cu") (net 1 "SIG_A"))
    (pad "2" smd rect (at 0 -1) (size 0.8 0.8) (layers "F.Cu") (net 2 "SIG_B"))
    (pad "3" smd rect (at 0 1) (size 0.8 0.8) (layers "F.Cu") (net 3 "SIG_LOCKED"))
    (pad "4" smd rect (at 0 3) (size 0.8 0.8) (layers "F.Cu") (net 4 "GND"))
  )
)
)";
}

std::string make_hygiene_pcb_text() {
    return R"((kicad_pcb
  (version 20241229)
  (generator "pcbnew")
  (generator_version "10.0")
  (general (thickness 1.6))
  (layers
    (0 "F.Cu" signal)
    (31 "B.Cu" signal)
    (44 "Edge.Cuts" user)
  )
  (setup (pad_to_mask_clearance 0))
  (net 0 "")
  (net 1 "SIG1")
  (gr_rect (start 0 0) (end 40 30) (layer "Edge.Cuts") (stroke (width 0.1) (type solid)))
  (footprint "Test:Pad1" (layer "F.Cu") (at 10 15)
    (property "Reference" "R1" (at 0 -2 0) (layer "F.SilkS"))
    (pad "1" smd rect (at 0 0) (size 1.0 1.0) (layers "F.Cu") (net 1 "SIG1"))
  )
  (footprint "Test:Pad2" (layer "F.Cu") (at 26 15)
    (property "Reference" "R2" (at 0 -2 0) (layer "F.SilkS"))
    (pad "1" smd rect (at 0 0) (size 1.0 1.0) (layers "F.Cu") (net 1 "SIG1"))
  )
  (segment (start 10 15) (end 26 15) (width 0.25) (layer "F.Cu") (net 1) (uuid "00000000-0000-0000-0000-000000000001"))
  (segment (start 14 15) (end 14 19) (width 0.25) (layer "F.Cu") (net 1) (uuid "00000000-0000-0000-0000-000000000004"))
  (segment (start 18 15) (end 18 20) (width 0.25) (layer "F.Cu") (net 1) (uuid "00000000-0000-0000-0000-000000000002"))
  (via (at 18 20) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1) (uuid "00000000-0000-0000-0000-000000000003"))
)
)";
}

std::string make_reversed_guide_pcb_text() {
    return R"((kicad_pcb
  (version 20241229)
  (generator "pcbnew")
  (generator_version "10.0")
  (general (thickness 1.6))
  (layers
    (0 "F.Cu" signal)
    (31 "B.Cu" signal)
    (40 "Dwgs.User" user "User.Drawings")
    (44 "Edge.Cuts" user)
  )
  (setup (pad_to_mask_clearance 0))
  (net 0 "")
  (net 1 "SIG1")
  (gr_rect (start 0 0) (end 40 30) (layer "Edge.Cuts") (stroke (width 0.1) (type solid)))
  (footprint "Test:Pad1" (layer "F.Cu") (at 6 15)
    (property "Reference" "U1" (at 0 -2 0) (layer "F.SilkS"))
    (pad "1" smd rect (at 0 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "SIG1"))
  )
  (footprint "Test:Pad2" (layer "F.Cu") (at 30 15)
    (property "Reference" "U2" (at 0 -2 0) (layer "F.SilkS"))
    (pad "1" smd rect (at 0 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "SIG1"))
  )
  (gr_line (start 30 15) (end 18 11) (layer "Dwgs.User") (stroke (width 0.15) (type solid)))
  (gr_line (start 18 11) (end 6 15) (layer "Dwgs.User") (stroke (width 0.15) (type solid)))
  (gr_text "SIG1" (at 18 10 0) (layer "Dwgs.User"))
)
)";
}

std::string make_four_layer_dsn_text() {
    return R"((pcb item182_cli_4l.dsn
  (parser
    (string_quote ")
    (space_in_quoted_tokens on)
    (host_cad "KiCad's Pcbnew")
    (host_version "10.0.9")
  )
  (resolution um 10)
  (unit um)
  (structure
    (layer F.Cu (type signal) (property (index 0)))
    (layer In1.Cu (type signal) (property (index 1)))
    (layer In2.Cu (type signal) (property (index 2)))
    (layer B.Cu (type signal) (property (index 3)))
    (boundary (path pcb 0 0 0 40000 0 40000 30000 0 30000 0 0))
    (via "Via[0-3]_600:300_um")
    (rule (width 200) (clearance 200) (clearance 200 (type default_smd)) (clearance 50 (type smd_smd)))
  )
  (placement
    (component "Test:PadF" (place U1 8000 12000 front 0))
    (component "Test:PadIn1" (place U2 26000 12000 front 0))
  )
  (library
    (image "Test:PadF" (pin "RectF" 1 0 0))
    (image "Test:PadIn1" (pin "RectIn1" 1 0 0))
    (padstack "RectF" (shape (rect F.Cu -250 -250 250 250)) (attach off))
    (padstack "RectIn1" (shape (rect In1.Cu -250 -250 250 250)) (attach off))
    (padstack "Via[0-3]_600:300_um"
      (shape (circle F.Cu 600))
      (shape (circle In1.Cu 600))
      (shape (circle In2.Cu 600))
      (shape (circle B.Cu 600))
      (attach off)
    )
  )
  (network
    (net SIG1 (pins U1-1 U2-1))
    (class kicad_default SIG1
      (circuit (use_via "Via[0-3]_600:300_um"))
      (rule (width 200) (clearance 200))
    )
  )
  (wiring)
)
)";
}

}  // namespace

TEST_CASE("item182: forbidden pin swap is refused and accepted swaps match declared groups and ECO",
          "[item182][pin_swap]") {
    const std::string raw = make_swap_pcb_text();
    const kr::KiCadPcb pcb = kr::read_kicad_pcb(raw);

    kr::SwappablePinGroup allowed_group;
    allowed_group.name = "U1_BANK";
    allowed_group.kind = kr::SwapGroupKind::PinGroup;
    allowed_group.ref = "U1";
    allowed_group.pads = {"1", "2"};

    kr::PinSwapOptions opt;
    opt.requested_candidate_pads = {{"U1", "3"}};  // Not in allow_list: must be refused.

    const kr::PinSwapPlan plan = kr::optimize_pin_swaps(pcb, {allowed_group}, opt);
    REQUIRE(plan.crossings_before >= 1);
    REQUIRE(plan.crossings_after == 0);
    REQUIRE(plan.swaps.size() == 1);
    CHECK(plan.swaps[0].group_name == "U1_BANK");
    CHECK(plan.swaps[0].ref == "U1");
    CHECK(((plan.swaps[0].pad_a == "1" && plan.swaps[0].pad_b == "2") ||
           (plan.swaps[0].pad_a == "2" && plan.swaps[0].pad_b == "1")));

    for (const auto& fa : plan.final_assignments) {
        CHECK(fa.ref == "U1");
        CHECK((fa.pad == "1" || fa.pad == "2"));
    }

    bool saw_forbidden_pad = false;
    for (const auto& ref : plan.refusals) {
        if (ref.ref == "U1" && ref.pad == "3") saw_forbidden_pad = true;
    }
    CHECK(saw_forbidden_pad);

    kr::SwappablePinGroup power_group;
    power_group.name = "U1_POWER_FORBIDDEN";
    power_group.ref = "U1";
    power_group.pads = {"1", "4"};
    const kr::PinSwapPlan power_plan = kr::optimize_pin_swaps(pcb, {power_group});
    CHECK(power_plan.swaps.empty());
    CHECK(!power_plan.refusals.empty());

    const std::string eco_json = kr::format_pin_swap_eco_json(plan);
    CHECK(eco_json.find("\"schema_version\": 1") != std::string::npos);
    CHECK(eco_json.find("\"U1_BANK\"") != std::string::npos);
    CHECK(eco_json.find("\"SIG_A\"") != std::string::npos);
    CHECK(eco_json.find("\"SIG_B\"") != std::string::npos);
    CHECK(eco_json.find("\"3\"") != std::string::npos);

    const std::string rewritten = kr::apply_pin_swaps_to_pcb_text(raw, plan);
    const kr::KiCadPcb after_pcb = kr::read_kicad_pcb(rewritten);
    std::string net_p1, net_p2, net_p3, net_p4;
    for (const auto& fp : after_pcb.footprints) {
        if (fp.reference != "U1") continue;
        for (const auto& pad : fp.pads) {
            if (pad.pad_number == "1") net_p1 = pad.net_name;
            if (pad.pad_number == "2") net_p2 = pad.net_name;
            if (pad.pad_number == "3") net_p3 = pad.net_name;
            if (pad.pad_number == "4") net_p4 = pad.net_name;
        }
    }
    CHECK(net_p1 == "SIG_A");
    CHECK(net_p2 == "SIG_B");
    CHECK(net_p3 == "SIG_LOCKED");
    CHECK(net_p4 == "GND");

    TempDir182 tmp("pinswap_cli");
    const fs::path in_path = tmp.dir / "swap_in.kicad_pcb";
    const fs::path out_path = tmp.dir / "swap_out.kicad_pcb";
    const fs::path rep_path = tmp.dir / "swap_eco.json";
    write_text_file(in_path, raw);
    std::ostringstream out, err;
    const int rc = kr::run_cli(
        {"--input", in_path.string(), "--pin-swap", "U1:1,2", "--output", out_path.string(), "--report",
         rep_path.string()},
        out, err);
    REQUIRE(rc == 0);
    const std::string cli_eco = read_text_file(rep_path);
    CHECK(cli_eco.find("\"U1:1,2\"") != std::string::npos);
    CHECK(cli_eco.find("\"SIG_A\"") != std::string::npos);
    CHECK(fs::exists(out_path));
}

TEST_CASE("item182: blind via missing target layer fails cleanly and valid BGA spans connect legally",
          "[item182][via_spans]") {
    kr::Board miss_board = make_four_layer_board(/*through=*/false, /*blind=*/true, /*buried=*/false);
    miss_board.via_span_rules.enforce_drill_pairs = true;
    miss_board.via_span_rules.drill_pairs.push_back(make_drill_pair(kr::ViaKind::Blind, 0, 1, 300.0, 125.0));

    kr::Net n;
    n.name = "MISS_NET";
    n.width = miss_board.default_width;
    n.clearance = miss_board.default_clearance;
    n.via = -1;
    miss_board.nets.push_back(std::move(n));
    add_smd_pad(miss_board, "U1", "A1", 0, {8000.0, 12000.0}, 0);
    add_smd_pad(miss_board, "U2", "A1", 2, {26000.0, 12000.0}, 0);

    CHECK_FALSE(kr::via_touches_layer(kr::LayerSpan{0, 1}, 2));
    CHECK(kr::match_drill_pair(miss_board.via_span_rules, kr::ViaKind::Blind, kr::LayerSpan{0, 2}, "", 4) == nullptr);

    kr::RouterOptions ro;
    ro.allow_partial_vias = true;
    ro.threads = 1;
    const kr::RouteResult miss_res = kr::route_board(miss_board, ro);
    CHECK(miss_res.connections_routed == 0);
    CHECK_FALSE(krtest::copper_connected(miss_board, miss_res, 0));
    CHECK(kr::verify_routes(miss_board, miss_res, ro).empty());
    CHECK(kr::validate_via_span_rules(miss_board, miss_res).empty());

    kr::RouteResult fake_res;
    fake_res.nets.resize(1);
    fake_res.nets[0].wires.push_back({0, 200.0, {{8000.0, 12000.0}, {16000.0, 12000.0}}});
    fake_res.nets[0].vias.push_back({0, {16000.0, 12000.0}});
    fake_res.nets[0].wires.push_back({2, 200.0, {{16000.0, 12000.0}, {26000.0, 12000.0}}});
    CHECK_FALSE(krtest::copper_connected(miss_board, fake_res, 0));

    kr::Board bga_board = make_four_layer_board(/*through=*/false, /*blind=*/true, /*buried=*/true);
    bga_board.via_span_rules.enforce_drill_pairs = true;
    bga_board.via_span_rules.drill_pairs.push_back(make_drill_pair(kr::ViaKind::Blind, 0, 1, 300.0, 125.0));
    bga_board.via_span_rules.drill_pairs.push_back(make_drill_pair(kr::ViaKind::Buried, 1, 2, 300.0, 125.0));

    kr::Net bn;
    bn.name = "BGA_SIG";
    bn.width = bga_board.default_width;
    bn.clearance = bga_board.default_clearance;
    bn.via = -1;
    bga_board.nets.push_back(std::move(bn));
    add_smd_pad(bga_board, "U1", "A1", 0, {8000.0, 12000.0}, 0);
    add_smd_pad(bga_board, "U2", "A1", 2, {26000.0, 12000.0}, 0);

    const kr::RouteResult bga_res = kr::route_board(bga_board, ro);
    REQUIRE(bga_res.connections_routed == 1);
    CHECK(bga_res.partial_vias_placed >= 2);
    CHECK(krtest::copper_connected(bga_board, bga_res, 0));
    CHECK(kr::verify_routes(bga_board, bga_res, ro).empty());
    CHECK(kr::validate_via_span_rules(bga_board, bga_res).empty());

    TempDir182 tmp("viaspan_cli");
    const fs::path dsn_path = tmp.dir / "b4.dsn";
    const fs::path ses_path = tmp.dir / "b4.ses";
    const fs::path rep_path = tmp.dir / "b4.report.json";
    write_text_file(dsn_path, make_four_layer_dsn_text());
    std::ostringstream out, err;
    const int rc = kr::run_cli(
        {"--input", dsn_path.string(), "--output", ses_path.string(), "--report", rep_path.string(),
         "--via-span", "F.Cu:In1.Cu:micro:250:125", "--threads", "1"},
        out, err);
    REQUIRE(rc == 0);
    const std::string rep = read_text_file(rep_path);
    CHECK(rep.find("\"partial_vias_placed\":") != std::string::npos);
    CHECK(rep.find("\"microvias_placed\":") != std::string::npos);
    CHECK(rep.find("\"via_in_pad_placed\":") != std::string::npos);
}

TEST_CASE("item182: reversed user guide penalizes backtracking and routes legally", "[item182][guides]") {
    const std::string raw = make_reversed_guide_pcb_text();
    const kr::KiCadPcb pcb = kr::read_kicad_pcb(raw);

    kr::GuideParseOptions gopt;
    gopt.layers = {"User.Drawings"};
    std::vector<std::string> warnings;
    std::vector<kr::GuidePolyline> guides = kr::parse_user_guide_polylines(raw, gopt, &warnings);
    REQUIRE(guides.size() == 1);
    if (guides[0].pts_um.front().x < guides[0].pts_um.back().x) std::reverse(guides[0].pts_um.begin(), guides[0].pts_um.end());
    REQUIRE(guides[0].pts_um.front().x > guides[0].pts_um.back().x);

    kr::match_guides_to_pcb(guides, pcb);
    REQUIRE(guides[0].matched_net == "SIG1");
    CHECK(guides[0].pts_um.front().x < guides[0].pts_um.back().x);

    kr::GuideCorridorOptions soft_opt;
    soft_opt.mode = kr::GuideCorridorMode::Soft;
    const kr::GuideCorridorScore fwd =
        kr::evaluate_guide_step_cost({12000.0, 13000.0}, {18000.0, 11000.0}, guides[0], soft_opt);
    const kr::GuideCorridorScore rev =
        kr::evaluate_guide_step_cost({18000.0, 11000.0}, {12000.0, 13000.0}, guides[0], soft_opt);
    CHECK(fwd.allowed);
    CHECK(rev.allowed);
    CHECK(rev.penalty > fwd.penalty);

    kr::GuideCorridorOptions hard_opt;
    hard_opt.mode = kr::GuideCorridorMode::Hard;
    hard_opt.half_width_um = 400.0;
    hard_opt.hard_limit_um = 800.0;
    const kr::GuideCorridorScore far_pt = kr::evaluate_guide_corridor_cost({18000.0, 26000.0}, guides[0], hard_opt);
    CHECK_FALSE(far_pt.allowed);

    kr::Board b;
    b.name = "item182_guide.dsn";
    b.boundaries = {{{0.0, -30000.0}, {40000.0, -30000.0}, {40000.0, 0.0}, {0.0, 0.0}}};
    b.layers = {{"F.Cu", false}, {"B.Cu", false}};
    b.default_width = 200.0;
    b.default_clearance = 200.0;
    kr::ViaPadstack vp;
    vp.name = "Via[0-1]_600:300_um";
    vp.diameter = 600.0;
    vp.drill = 300.0;
    b.vias.push_back(std::move(vp));
    kr::Net n;
    n.name = "SIG1";
    n.width = b.default_width;
    n.clearance = b.default_clearance;
    n.via = 0;
    b.nets.push_back(std::move(n));
    add_smd_pad(b, "U1", "1", 0, {6000.0, -15000.0}, 0);
    add_smd_pad(b, "U2", "1", 0, {30000.0, -15000.0}, 0);

    kr::RouterOptions ro;
    ro.threads = 1;
    ro.guide_polylines = guides;
    for (auto& g : ro.guide_polylines) {
        for (auto& pt : g.pts_um) pt.y = -pt.y;
    }
    ro.guide_options = soft_opt;
    const kr::RouteResult rr = kr::route_board(b, ro);
    REQUIRE(rr.connections_routed == 1);
    CHECK(rr.guide_polylines_applied >= 1);
    CHECK(krtest::copper_connected(b, rr, 0));
    CHECK(kr::verify_routes(b, rr, ro).empty());
}

TEST_CASE("item182: rejected repair rolls back and safe hygiene repair preserves connectivity",
          "[item182][hygiene][rollback]") {
    const std::string raw = make_hygiene_pcb_text();
    const kr::KiCadPcb pcb = kr::read_kicad_pcb(raw);

    const kr::HygieneAuditReport audit = kr::audit_board_hygiene(pcb);
    CHECK(audit.counts.orphan_stubs >= 1);
    CHECK(audit.counts.dangling_vias >= 1);

    struct RepairState {
        std::string pcb_text;
        int drc = 0;
        int unrouted = 0;
        double objective = 10.0;
    };
    RepairState state{raw, 0, 0, 10.0};
    kr::ImprovementGate gate;
    auto grade_fn = [](const RepairState& s) {
        kr::BoardGrade g;
        g.drc_violations = s.drc;
        g.unrouted_connections = s.unrouted;
        g.objective_score = s.objective;
        return g;
    };

    const kr::GateDecisionRecord bad_drc = gate.run_step(
        "unsafe_drc_repair", state,
        [](RepairState& s) {
            s.pcb_text += "\n; mutated\n";
            s.drc = 1;
            s.objective = 1.0;
        },
        grade_fn);
    CHECK_FALSE(bad_drc.accepted);
    CHECK(bad_drc.rolled_back);
    CHECK_FALSE(bad_drc.reason.empty());
    CHECK(state.pcb_text == raw);
    CHECK(state.drc == 0);

    const kr::GateDecisionRecord bad_conn = gate.run_step(
        "unsafe_disconnect_repair", state,
        [](RepairState& s) {
            s.pcb_text += "\n; broken\n";
            s.unrouted = 1;
            s.objective = 0.5;
        },
        grade_fn);
    CHECK_FALSE(bad_conn.accepted);
    CHECK(bad_conn.rolled_back);
    CHECK(state.pcb_text == raw);
    CHECK(state.unrouted == 0);

    const kr::HygieneRepairResult safe = kr::apply_safe_hygiene_repairs(pcb);
    CHECK_FALSE(safe.refused);
    CHECK(safe.connectivity_preserved);
    CHECK(safe.removed_stub_segments >= 1);
    CHECK(safe.removed_dangling_vias >= 1);
    const kr::KiCadPcb after_pcb = kr::read_kicad_pcb(safe.repaired_pcb_text);
    const kr::HygieneAuditReport after_audit = kr::audit_board_hygiene(after_pcb);
    CHECK(after_audit.counts.orphan_stubs == 0);
    CHECK(after_audit.counts.dangling_vias == 0);
}

TEST_CASE("item182: 1t == 4t thread equality, disabled-mode identity, plan rollback, and Item 173 verdicts",
          "[item182][determinism][rollback]") {
    const kr::Board b2 = make_bus_board(2);
    kr::RouterOptions off_opt;
    off_opt.threads = 1;
    kr::RouterOptions partial_inapplicable_opt = off_opt;
    partial_inapplicable_opt.allow_partial_vias = true;

    const kr::RouteResult r_off = kr::route_board(b2, off_opt);
    const kr::RouteResult r_pin = kr::route_board(b2, partial_inapplicable_opt);
    REQUIRE(r_off.connections_routed == 4);
    CHECK(r_off.partial_vias_placed == 0);
    CHECK(r_pin.partial_vias_placed == 0);
    CHECK(r_off.bus_clusters_planned == 0);
    CHECK(r_off.guide_polylines_applied == 0);
    CHECK_FALSE(r_off.used_fab_floor_escalation);
    CHECK(r_off.expansions == r_pin.expansions);
    CHECK(render_ses(b2, r_off) == render_ses(b2, r_pin));
    for (int i = 0; i < 4; ++i) CHECK(krtest::copper_connected(b2, r_off, i));
    CHECK(kr::verify_routes(b2, r_off, off_opt).empty());

    const kr::Board b4 = make_bus_board(4);
    kr::RouterOptions opt_1t;
    opt_1t.threads = 1;
    opt_1t.bus_corridors = true;
    opt_1t.allow_partial_vias = true;
    kr::RouterOptions opt_4t = opt_1t;
    opt_4t.threads = 4;

    const kr::RouteResult r1 = kr::route_board(b4, opt_1t);
    const kr::RouteResult r4 = kr::route_board(b4, opt_4t);
    REQUIRE(r1.connections_routed == 4);
    CHECK(r1.connections_routed == r4.connections_routed);
    CHECK(r1.expansions == r4.expansions);
    CHECK(r1.searches == r4.searches);
    CHECK(r1.partial_vias_placed == r4.partial_vias_placed);
    CHECK(r1.bus_clusters_planned == r4.bus_clusters_planned);
    CHECK(render_ses(b4, r1) == render_ses(b4, r4));
    for (int i = 0; i < 4; ++i) CHECK(krtest::copper_connected(b4, r1, i));
    CHECK(kr::verify_routes(b4, r1, opt_1t).empty());

    kr::RoutingPlan plan;
    plan.name = "item182_replay";
    kr::PlanStage route_stage;
    route_stage.id = "route_main";
    route_stage.kind = kr::PlanStageKind::Route;
    route_stage.params = kr::RouteStageParams{};
    kr::PlanStage verify_stage;
    verify_stage.id = "verify_final";
    verify_stage.kind = kr::PlanStageKind::Verify;
    verify_stage.params = kr::VerifyStageParams{};
    plan.stages = {route_stage, verify_stage};

    const std::string saved_json = kr::serialize_routing_plan_json(plan);
    kr::RoutingPlanRunnerOptions run_1t;
    run_1t.base_options = opt_1t;
    run_1t.threads_override = 1;
    kr::RoutingPlanRunnerOptions run_4t = run_1t;
    run_4t.threads_override = 4;

    const kr::PlanExecutionReport rep1 = kr::RoutingPlanRunner(run_1t).run_json(b4, saved_json);
    const kr::PlanExecutionReport rep4 = kr::RoutingPlanRunner(run_4t).run_json(b4, saved_json);
    REQUIRE(rep1.ok);
    REQUIRE(rep4.ok);
    CHECK(rep1.verdict == kr::PlanVerdict::CompleteClean);
    CHECK(render_ses(b4, rep1.result) == render_ses(b4, rep4.result));
    CHECK(kr::format_plan_report_json(rep1, /*include_timing=*/false) ==
          kr::format_plan_report_json(rep4, /*include_timing=*/false));

    kr::RoutingPlan rb_plan = plan;
    kr::PlanStage bad_cleanup;
    bad_cleanup.id = "regress_stage";
    bad_cleanup.kind = kr::PlanStageKind::CleanupHygiene;
    bad_cleanup.rollback_on_regression = true;
    bad_cleanup.params = kr::CleanupHygieneStageParams{};
    rb_plan.stages = {route_stage, bad_cleanup, verify_stage};

    kr::RoutingPlanRunner rb_runner(run_1t);
    rb_runner.set_stage_id_handler("regress_stage", [](const kr::PlanStage&, kr::PlanStageContext& ctx) {
        if (!ctx.result.nets.empty()) ctx.result.nets[0].wires.clear();
        kr::PlanStageOutcome out;
        out.ok = true;
        out.drc_violations_override = 2;
        out.note = "simulated regression";
        return out;
    });

    const kr::PlanExecutionReport rb_rep = rb_runner.run(b4, rb_plan);
    REQUIRE(rb_rep.ok);
    CHECK(rb_rep.stages_rolled_back == 1);
    REQUIRE(rb_rep.stages.size() == 3);
    CHECK(rb_rep.stages[1].rolled_back);
    CHECK_FALSE(rb_rep.stages[1].rollback_reason.empty());
    CHECK(rb_rep.final_metrics == rb_rep.stages[0].kept);
    CHECK(render_ses(b4, rb_rep.result) == render_ses(b4, rep1.result));
    for (int i = 0; i < 4; ++i) CHECK(krtest::copper_connected(b4, rb_rep.result, i));
    CHECK(kr::verify_routes(b4, rb_rep.result, opt_1t).empty());

    kr::BoardVerdictInput strict_clean;
    strict_clean.total_connections = 4;
    strict_clean.routed_connections = 4;
    strict_clean.unrouted_connections = 0;
    strict_clean.drc_violations = 0;
    CHECK(kr::classify_board_verdict(strict_clean).verdict == kr::BoardVerdict::CompleteClean);

    kr::BoardVerdictInput escalated_drc_fail = strict_clean;
    escalated_drc_fail.used_fab_floor_escalation = true;
    escalated_drc_fail.escalated_nets = {"BUS_0"};
    escalated_drc_fail.drc_violations = 1;
    CHECK(kr::classify_board_verdict(escalated_drc_fail).verdict == kr::BoardVerdict::DrcFailed);

    kr::BoardVerdictInput escalated_pending = strict_clean;
    escalated_pending.used_fab_floor_escalation = true;
    escalated_pending.escalated_nets = {"BUS_0"};
    escalated_pending.rule_checks.requested = kr::FabTier::Standard;
    CHECK(kr::classify_board_verdict(escalated_pending).verdict == kr::BoardVerdict::Incomplete);

    kr::BoardVerdictInput escalated_clean = escalated_pending;
    escalated_clean.rule_checks.original_kicad_violations = 0;
    CHECK(kr::classify_board_verdict(escalated_clean).verdict == kr::BoardVerdict::CompleteEscalated);
}
