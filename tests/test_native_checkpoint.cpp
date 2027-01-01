// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Unit and CLI tests for plan item 369: stage-boundary checkpoints and verified resume for native plans.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "kr/board_input.hpp"
#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/router.hpp"
#include "kr/routing_plan.hpp"
#include "kr/ses_reader.hpp"
#include "native_checkpoint.hpp"
#include "kr/hr_format.hpp"
#include "native_plan.hpp"
#include "route_checks.hpp"
#include "strict_json.hpp"

using namespace kr;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

namespace {

struct TempDir {
    fs::path path;
    TempDir() {
        static std::atomic<uint64_t> seq{0};
        static const uint64_t nonce = [] {
            std::random_device rd;
            return (static_cast<uint64_t>(rd()) << 32) ^ static_cast<uint64_t>(rd());
        }();
        path = fs::temp_directory_path() /
               ("kr_nckpt_" + std::to_string(nonce) + "_" +
                std::to_string(seq.fetch_add(1, std::memory_order_relaxed)));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    std::string file(const std::string& name, const std::string& content) const {
        const fs::path p = path / name;
        if (p.has_parent_path()) fs::create_directories(p.parent_path());
        std::ofstream(p, std::ios::binary) << content;
        return p.string();
    }
    std::string at(const std::string& name) const {
        const fs::path p = path / name;
        if (p.has_parent_path()) fs::create_directories(p.parent_path());
        return p.string();
    }
};

struct CliRun {
    int code = 0;
    std::string out;
    std::string err;
};

CliRun run_cli_capture(const std::vector<std::string>& args) {
    std::ostringstream o, e;
    const int code = run_cli(args, o, e);
    return {code, o.str(), e.str()};
}

struct NativeFixture {
    std::string pcb_text;
    std::string pro_text;
    std::string dru_text;
    std::string dsn_text;
    std::string plan_text;
};

NativeFixture make_native_fixture() {
    NativeFixture fx;
    fx.pcb_text = R"pcb((kicad_pcb
	(version 20260206)
	(generator "pcbnew")
	(generator_version "10.0")
	(general (thickness 1.6) (legacy_teardrops no))
	(paper "A4")
	(layers
		(0 "F.Cu" signal)
		(4 "In1.Cu" power "GND")
		(6 "In2.Cu" power "GND2")
		(2 "B.Cu" signal)
		(25 "Edge.Cuts" user)
		(11 "F.SilkS" user "F.Silkscreen")
		(9 "F.Mask" user)
		(10 "B.Mask" user)
	)
	(setup
		(stackup
			(layer "F.Cu" (type "copper") (thickness 0.035))
			(layer "dielectric 1" (type "prepreg") (material "FR4") (thickness 0.2) (epsilon_r 4.3))
			(layer "In1.Cu" (type "copper") (thickness 0.035))
			(layer "dielectric 2" (type "core") (material "FR4") (thickness 1.06) (epsilon_r 4.3))
			(layer "In2.Cu" (type "copper") (thickness 0.035))
			(layer "dielectric 3" (type "prepreg") (material "FR4") (thickness 0.2) (epsilon_r 4.3))
			(layer "B.Cu" (type "copper") (thickness 0.035))
		)
		(pad_to_mask_clearance 0)
	)
	(net 0 "")
	(net 1 "USB_P")
	(net 2 "USB_N")
	(net 3 "BUS0")
	(net 4 "BUS1")
	(net 5 "SIG")
	(net 6 "GND")
	(gr_rect (start 0 0) (end 44 30) (stroke (width 0.1) (type solid)) (fill none) (layer "Edge.Cuts") (uuid "00000000-0000-4000-8000-000000000001"))
	(zone (net 6) (net_name "GND") (layer "In1.Cu") (uuid "00000000-0000-4000-8000-000000000901")
		(hatch edge 0.5)
		(connect_pads (clearance 0.2))
		(min_thickness 0.2)
		(fill yes (thermal_gap 0.2) (thermal_bridge_width 0.2))
		(polygon (pts (xy 0.5 0.5) (xy 43.5 0.5) (xy 43.5 21.0) (xy 0.5 21.0)))
		(filled_polygon (layer "In1.Cu") (pts (xy 0.5 0.5) (xy 43.5 0.5) (xy 43.5 21.0) (xy 0.5 21.0)))
	)
	(footprint "Test:USB_SRC"
		(layer "F.Cu") (at 5 0)
		(property "Reference" "U1" (at 0 0 0) (layer "F.SilkS") (uuid "00000000-0000-4000-8000-000000000101"))
		(pad "1" smd rect (at 0 6.0) (size 0.4 0.25) (layers "F.Cu" "F.Mask") (net 1 "USB_P") (uuid "00000000-0000-4000-8000-000000000102"))
		(pad "2" smd rect (at 0.7 6.5) (size 0.4 0.25) (layers "F.Cu" "F.Mask") (net 2 "USB_N") (uuid "00000000-0000-4000-8000-000000000103"))
	)
	(footprint "Test:USB_DST"
		(layer "F.Cu") (at 39 0)
		(property "Reference" "J1" (at 0 0 0) (layer "F.SilkS") (uuid "00000000-0000-4000-8000-000000000201"))
		(pad "1" smd rect (at 0 6.0) (size 0.4 0.25) (layers "F.Cu" "F.Mask") (net 1 "USB_P") (uuid "00000000-0000-4000-8000-000000000202"))
		(pad "2" smd rect (at 0 6.5) (size 0.4 0.25) (layers "F.Cu" "F.Mask") (net 2 "USB_N") (uuid "00000000-0000-4000-8000-000000000203"))
	)
	(footprint "Test:BUS_SRC"
		(layer "F.Cu") (at 5 0)
		(property "Reference" "U2" (at 0 0 0) (layer "F.SilkS") (uuid "00000000-0000-4000-8000-000000000301"))
		(pad "1" smd rect (at 0 14.0) (size 0.6 0.4) (layers "F.Cu" "F.Mask") (net 3 "BUS0") (uuid "00000000-0000-4000-8000-000000000302"))
		(pad "2" smd rect (at 3.0 18.5) (size 0.6 0.4) (layers "F.Cu" "F.Mask") (net 4 "BUS1") (uuid "00000000-0000-4000-8000-000000000303"))
	)
	(footprint "Test:BUS_DST"
		(layer "F.Cu") (at 39 0)
		(property "Reference" "J2" (at 0 0 0) (layer "F.SilkS") (uuid "00000000-0000-4000-8000-000000000401"))
		(pad "1" smd rect (at 0 14.0) (size 0.6 0.4) (layers "F.Cu" "F.Mask") (net 3 "BUS0") (uuid "00000000-0000-4000-8000-000000000402"))
		(pad "2" smd rect (at -3.0 18.5) (size 0.6 0.4) (layers "F.Cu" "F.Mask") (net 4 "BUS1") (uuid "00000000-0000-4000-8000-000000000403"))
	)
	(footprint "Test:SIG_SRC"
		(layer "F.Cu") (at 5 24)
		(property "Reference" "U3" (at 0 0 0) (layer "F.SilkS") (uuid "00000000-0000-4000-8000-000000000501"))
		(pad "1" thru_hole circle (at 0 0) (size 1.4 1.4) (drill 0.8) (layers "*.Cu" "*.Mask") (net 5 "SIG") (uuid "00000000-0000-4000-8000-000000000502"))
	)
	(footprint "Test:SIG_DST"
		(layer "F.Cu") (at 39 24)
		(property "Reference" "J3" (at 0 0 0) (layer "F.SilkS") (uuid "00000000-0000-4000-8000-000000000601"))
		(pad "1" thru_hole circle (at 0 0) (size 1.4 1.4) (drill 0.8) (layers "*.Cu" "*.Mask") (net 5 "SIG") (uuid "00000000-0000-4000-8000-000000000602"))
	)
)
)pcb";

    fx.pro_text = R"json({
  "board": {"design_settings": {"rules": {
    "min_clearance": 0.2, "min_track_width": 0.15, "min_via_diameter": 0.5,
    "min_via_annular_width": 0.1, "min_through_hole_diameter": 0.25,
    "min_copper_edge_clearance": 0.3, "min_hole_clearance": 0.25, "min_hole_to_hole": 0.25
  }}},
  "net_settings": {"classes": [{
    "name": "Default", "clearance": 0.2, "track_width": 0.2,
    "via_diameter": 0.6, "via_drill": 0.3, "diff_pair_width": 0.25, "diff_pair_gap": 0.25
  }]}
})json";

    fx.dru_text = "(version 1)\n(rule \"default_gap\"\n  (constraint clearance (min 0.2mm))\n)\n";

    fx.dsn_text = R"dsn((pcb "board.dsn"
  (parser (string_quote ") (space_in_quoted_tokens on))
  (resolution um 10)
  (unit um)
  (structure
    (layer F.Cu (type signal) (property (index 0)))
    (layer GND (type power) (property (index 1)))
    (layer GND2 (type power) (property (index 2)))
    (layer B.Cu (type signal) (property (index 3)))
    (boundary (path pcb 0 44000 -30000 0 -30000 0 0 44000 0 44000 -30000))
    (plane GND (polygon GND 0 500 -500 43500 -500 43500 -21000 500 -21000 500 -500))
    (via "Via[0-3]_600:300_um")
    (rule (width 200) (clearance 200) (clearance 50 (type smd_smd)))
  )
  (placement
    (component Test:USB_SRC (place U1 5000 0 front 0))
    (component Test:USB_DST (place J1 39000 0 front 0))
    (component Test:BUS_SRC (place U2 5000 0 front 0))
    (component Test:BUS_DST (place J2 39000 0 front 0))
    (component Test:SIG_SRC (place U3 5000 -24000 front 0) (place J3 39000 -24000 front 0))
  )
  (library
    (image Test:USB_SRC
      (pin Rect[T]Pad_400x250_um 1 0 -6000)
      (pin Rect[T]Pad_400x250_um 2 700 -6500))
    (image Test:USB_DST
      (pin Rect[T]Pad_400x250_um 1 0 -6000)
      (pin Rect[T]Pad_400x250_um 2 0 -6500))
    (image Test:BUS_SRC
      (pin Rect[T]Pad_600x400_um 1 0 -14000)
      (pin Rect[T]Pad_600x400_um 2 3000 -18500))
    (image Test:BUS_DST
      (pin Rect[T]Pad_600x400_um 1 0 -14000)
      (pin Rect[T]Pad_600x400_um 2 -3000 -18500))
    (image Test:SIG_SRC (pin Round[A]Pad_1400_um 1 0 0))
    (padstack Round[A]Pad_1400_um
      (shape (circle F.Cu 1400)) (shape (circle GND 1400))
      (shape (circle GND2 1400)) (shape (circle B.Cu 1400)) (attach off))
    (padstack Rect[T]Pad_400x250_um (shape (rect F.Cu -200 -125 200 125)) (attach off))
    (padstack Rect[T]Pad_600x400_um (shape (rect F.Cu -300 -200 300 200)) (attach off))
    (padstack "Via[0-3]_600:300_um"
      (shape (circle F.Cu 600)) (shape (circle GND 600))
      (shape (circle GND2 600)) (shape (circle B.Cu 600)) (attach off))
  )
  (network
    (net USB_P (pins U1-1 J1-1))
    (net USB_N (pins U1-2 J1-2))
    (net BUS0 (pins U2-1 J2-1))
    (net BUS1 (pins U2-2 J2-2))
    (net SIG (pins U3-1 J3-1))
    (net GND)
    (class kicad_default BUS0 BUS1 GND SIG USB_N USB_P
      (circuit (use_via "Via[0-3]_600:300_um"))
      (rule (width 200) (clearance 200)))
  )
  (wiring)
)
)dsn";

    fx.plan_text = R"json({
  "schema_version": 1,
  "name": "native-ckpt-full",
  "fail_fast": true,
  "stages": [
    {"id": "esc", "stage": "escape", "enabled": true, "params": {"escape_lanes": true}},
    {"id": "dp", "stage": "diff_pairs", "enabled": true, "params": {"mode": "joint", "skew_budget_mm": 0.15}},
    {"id": "rt", "stage": "route", "enabled": true},
    {"id": "lm", "stage": "length_match", "enabled": true,
     "params": {"groups": [{"name": "bus", "net_patterns": ["BUS*"], "tolerance_mm": 0.2}]}},
    {"id": "cl", "stage": "cleanup_hygiene", "enabled": true,
     "params": {"cleanup": true, "via_reduce": true, "teardrops": true}},
    {"id": "vf", "stage": "verify", "enabled": true}
  ]
})json";
    return fx;
}

void verify_session_copper(const std::string& dsn_text, const std::string& ses_bytes) {
    Board check_board = read_dsn(dsn_text);
    const InitialSessionStats stats = apply_initial_session(check_board, read_ses(ses_bytes));
    CHECK(stats.wires_invalid == 0);
    CHECK(stats.vias_invalid == 0);
    RouteResult empty_res;
    empty_res.nets.resize(check_board.nets.size());
    for (int ni = 0; ni < static_cast<int>(check_board.nets.size()); ++ni) {
        if (check_board.nets[ni].pads.size() < 2) continue;
        CHECK(krtest::copper_connected(check_board, empty_res, ni, /*existing=*/true));
    }
    CHECK(verify_routes(check_board, empty_res, RouterOptions{}).empty());
}

void assert_no_temp_files(const fs::path& dir) {
    for (const auto& entry : fs::directory_iterator(dir)) {
        const std::string name = entry.path().filename().string();
        CHECK(name.find(".kr-tmp-") == std::string::npos);
    }
}

// Run a native plan through RoutingPlanRunner stopping cleanly right after stage `stop_after_stage`,
// writing the exact same checkpoint files that the CLI produces.
PlanExecutionReport run_native_until_stage(const std::string& dsn_in, const std::string& pcb_in,
                                           const std::string& plan_in, const fs::path& pcb_out,
                                           int stop_after_stage,
                                           const NativeCheckpointRunnerState* resume_from = nullptr,
                                           int* out_writes = nullptr) {
    const std::string raw_dsn = read_file(dsn_in);
    const std::string raw_plan = read_file(plan_in);
    const KiCadPcb pcb_doc = read_kicad_pcb(read_file(pcb_in));
    const fs::path pro_path = fs::path(pcb_in).replace_extension(".kicad_pro");
    const fs::path dru_path = fs::path(pcb_in).replace_extension(".kicad_dru");
    const bool pro_exists = fs::exists(pro_path);
    const bool dru_exists = fs::exists(dru_path);
    const std::string pro_bytes = pro_exists ? read_file(pro_path.string()) : std::string{};
    const std::string dru_bytes = dru_exists ? read_file(dru_path.string()) : std::string{};

    Board board = read_dsn(raw_dsn);
    restore_track_arcs(board, pcb_doc);
    const PlanParseResult parsed = parse_routing_plan_json(raw_plan);
    REQUIRE(parsed.ok);

    KiCadDesignRules rules = load_kicad_design_rules(pcb_in);
    TeardropOptions td_opt;
    td_opt.min_clearance_um = std::max(td_opt.min_clearance_um, 0.0);
    td_opt.min_edge_clearance_um = std::max(td_opt.min_edge_clearance_um, 500.0);
    td_opt.min_hole_clearance_um = std::max(td_opt.min_hole_clearance_um, 250.0);
    td_opt.clearance_margin_um = std::max(td_opt.clearance_margin_um, 10.0);
    rules.board_rules.min_copper_edge_clearance_um =
        rules.board_rules.min_copper_edge_clearance_um
            ? std::max(*rules.board_rules.min_copper_edge_clearance_um, 500.0)
            : 500.0;
    rules.board_rules.min_hole_clearance_um =
        rules.board_rules.min_hole_clearance_um ? std::max(*rules.board_rules.min_hole_clearance_um, 250.0) : 250.0;
    rules.board_rules.min_hole_to_hole_um =
        rules.board_rules.min_hole_to_hole_um ? std::max(*rules.board_rules.min_hole_to_hole_um, 250.0) : 250.0;

    RouterOptions ropt;
    ropt.stackup = pcb_doc.stackup;
    ropt.layer_copper_thickness_um = extract_stackup_copper_thickness_um(pcb_doc.stackup);
    std::unique_ptr<DruRuleEngine> compiled_dru;
    if (!dru_bytes.empty()) {
        DruEngineConfig dcfg;
        dcfg.raw_dru_text = dru_bytes;
        compiled_dru = std::make_unique<DruRuleEngine>(DruRuleEngine::compile(pcb_doc, rules, dcfg));
        REQUIRE(compiled_dru->ok());
        ropt.dru_engine = compiled_dru.get();
    }

    std::atomic<bool> stop_flag{false};
    ropt.cancel = [&stop_flag]() { return stop_flag.load(std::memory_order_relaxed); };

    NativeCheckpointInputs ckpt_inputs;
    ckpt_inputs.dsn_sha256 = input_sha256(raw_dsn);
    ckpt_inputs.pcb_in_sha256 = input_sha256(pcb_doc.raw_text);
    ckpt_inputs.kicad_pro_present = pro_exists;
    if (pro_exists) ckpt_inputs.kicad_pro_sha256 = input_sha256(pro_bytes);
    ckpt_inputs.kicad_dru_present = dru_exists;
    if (dru_exists) ckpt_inputs.kicad_dru_sha256 = input_sha256(dru_bytes);
    const std::string canonical_plan = canonical_checkpoint_plan_json(parsed.plan);
    ckpt_inputs.plan_file_present = true;
    ckpt_inputs.plan_json_sha256 = input_sha256(raw_plan);
    ckpt_inputs.plan_canonical_sha256 = input_sha256(canonical_plan);

    NativeCheckpointOptionContext opt_ctx;
    opt_ctx.native_plan = true;
    opt_ctx.autoroute = false;
    opt_ctx.use_route_via_reduction = true;

    NativePlanCheckpointConfig ckpt_cfg;
    ckpt_cfg.write_checkpoints = true;
    ckpt_cfg.pcb_out_path = pcb_out;
    ckpt_cfg.state_json_path = default_native_checkpoint_path(pcb_out);
    ckpt_cfg.inputs = std::move(ckpt_inputs);
    ckpt_cfg.canonical_options_json = build_native_checkpoint_options_json(ropt, opt_ctx);
    ckpt_cfg.options_sha256 = input_sha256(ckpt_cfg.canonical_options_json);
    ckpt_cfg.resume_state = resume_from;
    ckpt_cfg.on_stage_checkpointed = [&](int completed) {
        if (completed >= stop_after_stage) stop_flag.store(true, std::memory_order_relaxed);
    };

    NativePlanInputs native_in{pcb_doc, std::move(rules), td_opt, pro_bytes};
    RoutingPlanRunnerOptions runner_opt;
    runner_opt.base_options = ropt;
    runner_opt.use_route_via_reduction = true;
    runner_opt.native = &native_in;
    runner_opt.checkpoint = &ckpt_cfg;
    runner_opt.threads_override = 1;

    PlanExecutionReport rep = RoutingPlanRunner(std::move(runner_opt)).run(board, parsed.plan);
    if (out_writes) *out_writes = ckpt_cfg.checkpoints_written;
    return rep;
}

}  // namespace

TEST_CASE("native checkpoints distinguish tangent paths from fillets alone", "[native_checkpoint][tangent_paths]") {
    const NativeCheckpointOptionContext context{};
    RouterOptions opt;
    opt.taut_corridor = opt.arc_fillets = true;
    const auto control = build_native_checkpoint_options_json(opt, context);
    CHECK(control.find("tangent_paths") == std::string::npos);
    opt.topological_cdt = true;
    CHECK_THAT(build_native_checkpoint_options_json(opt, context), ContainsSubstring("\"topological_cdt\": true"));
    opt.topological_cdt = false;
    opt.tangent_paths = true;
    const auto candidate = build_native_checkpoint_options_json(opt, context);
    CHECK_THAT(candidate, ContainsSubstring("\"tangent_paths\": true"));
    CHECK(input_sha256(control) != input_sha256(candidate));
}

TEST_CASE("native checkpoint distinguishes the two optional recovery passes", "[native_checkpoint][clear_path]") {
    const NativeCheckpointOptionContext context{};
    RouterOptions opt;
    const auto baseline = build_native_checkpoint_options_json(opt, context);
    CHECK(baseline.find("post_smooth_recovery") == std::string::npos);
    CHECK(baseline.find("gnd_conegotiate") == std::string::npos);
    opt.post_smooth_recovery = true;
    const auto direct = build_native_checkpoint_options_json(opt, context);
    CHECK_THAT(direct, ContainsSubstring("\"post_smooth_recovery\": true"));
    opt.post_smooth_recovery = false;
    opt.gnd_conegotiate = true;
    const auto gnd = build_native_checkpoint_options_json(opt, context);
    CHECK_THAT(gnd, ContainsSubstring("\"gnd_conegotiate\": true"));
    CHECK(input_sha256(direct) != input_sha256(gnd));
}

TEST_CASE("native_checkpoint: stopping after every stage and resuming gives byte-identical board and session",
          "[native_checkpoint][item369]") {
    TempDir d;
    const NativeFixture fx = make_native_fixture();
    const std::string pcb_in = d.file("board.kicad_pcb", fx.pcb_text);
    d.file("board.kicad_pro", fx.pro_text);
    d.file("board.kicad_dru", fx.dru_text);
    const std::string dsn_in = d.file("board.dsn", fx.dsn_text);
    const std::string plan_in = d.file("full.plan.json", fx.plan_text);

    // 1. Uninterrupted baseline WITHOUT --checkpoint.
    const std::string base_ses = d.at("base/routed.ses");
    const std::string base_pcb = d.at("base/routed.kicad_pcb");
    const std::string base_rep = d.at("base/report.json");
    const CliRun r_base = run_cli_capture({"--input", dsn_in, "--output", base_ses, "--pcb-in", pcb_in, "--pcb-out",
                                           base_pcb, "--plan", plan_in, "--plan-report", base_rep, "--threads", "1"});
    INFO(r_base.out);
    INFO(r_base.err);
    REQUIRE(r_base.code == kExitOk);
    const std::string base_pcb_bytes = read_file(base_pcb);
    const std::string base_ses_bytes = read_file(base_ses);
    CHECK_FALSE(fs::exists(default_native_checkpoint_path(fs::path(base_pcb))));
    verify_session_copper(fx.dsn_text, base_ses_bytes);

    // Also compute canonical uninterrupted PlanExecutionReport (without timing) for exact report comparison.
    const PlanExecutionReport base_runner_rep = run_native_until_stage(dsn_in, pcb_in, plan_in, d.at("base_r/r.kicad_pcb"), 99);
    REQUIRE(base_runner_rep.verdict == PlanVerdict::CompleteClean);
    const std::string base_canonical_report = format_plan_report_json(base_runner_rep, /*include_timing=*/false);

    // 2. Full uninterrupted CLI run WITH --checkpoint writes identical board/session and valid final checkpoint.
    const std::string full_ses = d.at("full_ckpt/routed.ses");
    const std::string full_pcb = d.at("full_ckpt/routed.kicad_pcb");
    const std::string full_rep = d.at("full_ckpt/report.json");
    const CliRun r_full = run_cli_capture({"--input", dsn_in, "--output", full_ses, "--pcb-in", pcb_in, "--pcb-out",
                                           full_pcb, "--plan", plan_in, "--plan-report", full_rep, "--checkpoint",
                                           "--threads", "1"});
    INFO(r_full.err);
    REQUIRE(r_full.code == kExitOk);
    CHECK(read_file(full_pcb) == base_pcb_bytes);
    CHECK(read_file(full_ses) == base_ses_bytes);
    const fs::path full_ckpt_json = default_native_checkpoint_path(fs::path(full_pcb));
    REQUIRE(fs::exists(full_ckpt_json));
    assert_no_temp_files(fs::path(full_pcb).parent_path());

    // 3. Stop cleanly after EACH stage (0..5), validate checkpoint artifacts, and resume via CLI.
    for (int stop_stage = 0; stop_stage < 6; ++stop_stage) {
        CAPTURE(stop_stage);
        const std::string dir_name = "stop_" + std::to_string(stop_stage);
        const fs::path ckpt_pcb = d.path / dir_name / "routed.kicad_pcb";
        fs::create_directories(ckpt_pcb.parent_path());

        int writes = 0;
        const PlanExecutionReport stopped =
            run_native_until_stage(dsn_in, pcb_in, plan_in, ckpt_pcb, stop_stage, nullptr, &writes);
        CHECK(writes == stop_stage + 1);
        CHECK(stopped.stopped_early == (stop_stage < 5));
        const fs::path ckpt_json = default_native_checkpoint_path(ckpt_pcb);
        REQUIRE(fs::exists(ckpt_pcb));
        REQUIRE(fs::exists(ckpt_json));
        assert_no_temp_files(ckpt_pcb.parent_path());

        // Inspect checkpoint JSON structure and progressive stage artifacts.
        detail::JsonValue parsed_ckpt;
        std::string parse_err;
        REQUIRE(detail::StrictJsonParser(read_file(ckpt_json.string())).parse(parsed_ckpt, parse_err));
        CHECK(parsed_ckpt.obj_val.at("schema_version").int_val == kNativePlanCheckpointSchemaVersion);
        CHECK(parsed_ckpt.obj_val.at("kind").str_val == kNativePlanCheckpointKind);
        CHECK(parsed_ckpt.obj_val.at("next_stage_index").int_val == stop_stage + 1);
        CHECK(parsed_ckpt.obj_val.at("total_stages").int_val == 6);
        CHECK(parsed_ckpt.obj_val.at("stages").arr_val.size() == static_cast<std::size_t>(stop_stage + 1));
        const std::string saved_pcb_bytes = read_file(ckpt_pcb.string());
        CHECK(parsed_ckpt.obj_val.at("checkpoint_pcb_sha256").str_val == input_sha256(saved_pcb_bytes));

        if (stop_stage == 1) {
            CHECK_THAT(saved_pcb_bytes, ContainsSubstring("hyperroute.tuned_skew_spans"));
            CHECK(saved_pcb_bytes.find("hyperroute.length_matched_nets") == std::string::npos);
        } else if (stop_stage == 3) {
            CHECK_THAT(saved_pcb_bytes, ContainsSubstring("hyperroute.length_matched_nets"));
            CHECK(saved_pcb_bytes.find("(teardrops ") == std::string::npos);
        } else if (stop_stage == 4) {
            CHECK_THAT(saved_pcb_bytes, ContainsSubstring("(teardrops "));
        }

        // Resume via CLI into a new output path with a different thread count (--threads 4).
        const std::string res_ses = d.at(dir_name + "_res/routed.ses");
        const std::string res_pcb = d.at(dir_name + "_res/routed.kicad_pcb");
        const std::string res_rep = d.at(dir_name + "_res/report.json");
        const CliRun r_res =
            run_cli_capture({"--input", dsn_in, "--output", res_ses, "--pcb-in", pcb_in, "--pcb-out", res_pcb,
                             "--plan", plan_in, "--plan-report", res_rep, "--resume", ckpt_json.string(),
                             "--threads", "4"});
        INFO(r_res.out);
        INFO(r_res.err);
        REQUIRE(r_res.code == kExitOk);
        CHECK(read_file(res_pcb) == base_pcb_bytes);
        CHECK(read_file(res_ses) == base_ses_bytes);
        verify_session_copper(fx.dsn_text, read_file(res_ses));

        // Also verify canonical PlanExecutionReport (include_timing = false) matches byte-for-byte via runner resume.
        Board b = read_dsn(fx.dsn_text);
        restore_track_arcs(b, read_kicad_pcb(fx.pcb_text));
        const PlanParseResult pr = parse_routing_plan_json(fx.plan_text);
        REQUIRE(pr.ok);
        NativeCheckpointRunnerState loaded;
        std::string lerr;
        NativeCheckpointInputs ci;
        ci.dsn_sha256 = input_sha256(fx.dsn_text);
        ci.pcb_in_sha256 = input_sha256(fx.pcb_text);
        ci.kicad_pro_present = true;
        ci.kicad_pro_sha256 = input_sha256(fx.pro_text);
        ci.kicad_dru_present = true;
        ci.kicad_dru_sha256 = input_sha256(fx.dru_text);
        ci.plan_file_present = true;
        ci.plan_json_sha256 = input_sha256(fx.plan_text);
        ci.plan_canonical_sha256 = input_sha256(canonical_checkpoint_plan_json(pr.plan));
        NativeCheckpointOptionContext octx;
        octx.native_plan = true;
        octx.use_route_via_reduction = true;
        const std::string opts_json = build_native_checkpoint_options_json(RouterOptions{}, octx);
        REQUIRE(load_and_verify_native_checkpoint(ckpt_json, b, pr.plan, ci, opts_json, loaded, lerr));
        const PlanExecutionReport resumed_runner_rep =
            run_native_until_stage(dsn_in, pcb_in, plan_in, d.at(dir_name + "_rr/r.kicad_pcb"), 99, &loaded);
        CHECK(resumed_runner_rep.native_pcb_text == base_pcb_bytes);
        CHECK(format_plan_report_json(resumed_runner_rep, /*include_timing=*/false) == base_canonical_report);

        // Also verify in-place CLI resume WITH --checkpoint (overwriting the checkpoint files as stages finish).
        const std::string ip_ses = d.at(dir_name + "/routed.ses");
        const CliRun r_ip =
            run_cli_capture({"--input", dsn_in, "--output", ip_ses, "--pcb-in", pcb_in, "--pcb-out", ckpt_pcb.string(),
                             "--plan", plan_in, "--checkpoint", "--resume", ckpt_json.string(), "--threads", "2"});
        INFO(r_ip.err);
        REQUIRE(r_ip.code == kExitOk);
        CHECK(read_file(ckpt_pcb.string()) == base_pcb_bytes);
        CHECK(read_file(ip_ses) == base_ses_bytes);
    }
}

TEST_CASE("native_checkpoint: multi-hop stop-and-resume across three stops matches uninterrupted run",
          "[native_checkpoint][item369]") {
    TempDir d;
    const NativeFixture fx = make_native_fixture();
    const std::string pcb_in = d.file("board.kicad_pcb", fx.pcb_text);
    d.file("board.kicad_pro", fx.pro_text);
    d.file("board.kicad_dru", fx.dru_text);
    const std::string dsn_in = d.file("board.dsn", fx.dsn_text);
    const std::string plan_in = d.file("full.plan.json", fx.plan_text);

    const std::string base_pcb = d.at("base/routed.kicad_pcb");
    const std::string base_ses = d.at("base/routed.ses");
    REQUIRE(run_cli_capture({"--input", dsn_in, "--output", base_ses, "--pcb-in", pcb_in, "--pcb-out", base_pcb,
                             "--plan", plan_in, "--threads", "1"}).code == kExitOk);

    const fs::path hop_pcb = d.path / "hop" / "routed.kicad_pcb";
    const fs::path hop_json = default_native_checkpoint_path(hop_pcb);
    fs::create_directories(hop_pcb.parent_path());

    // Hop 1: stop after stage 0 (escape).
    run_native_until_stage(dsn_in, pcb_in, plan_in, hop_pcb, 0);

    Board b = read_dsn(fx.dsn_text);
    restore_track_arcs(b, read_kicad_pcb(fx.pcb_text));
    const PlanParseResult pr = parse_routing_plan_json(fx.plan_text);
    REQUIRE(pr.ok);
    NativeCheckpointInputs ci;
    ci.dsn_sha256 = input_sha256(fx.dsn_text);
    ci.pcb_in_sha256 = input_sha256(fx.pcb_text);
    ci.kicad_pro_present = true;
    ci.kicad_pro_sha256 = input_sha256(fx.pro_text);
    ci.kicad_dru_present = true;
    ci.kicad_dru_sha256 = input_sha256(fx.dru_text);
    ci.plan_file_present = true;
    ci.plan_json_sha256 = input_sha256(fx.plan_text);
    ci.plan_canonical_sha256 = input_sha256(canonical_checkpoint_plan_json(pr.plan));
    NativeCheckpointOptionContext octx;
    octx.native_plan = true;
    octx.use_route_via_reduction = true;
    const std::string opts_json = build_native_checkpoint_options_json(RouterOptions{}, octx);

    // Hop 2: resume from stage 1, stop after stage 2 (route).
    NativeCheckpointRunnerState st1;
    std::string err;
    REQUIRE(load_and_verify_native_checkpoint(hop_json, b, pr.plan, ci, opts_json, st1, err));
    CHECK(st1.next_stage_index == 1);
    run_native_until_stage(dsn_in, pcb_in, plan_in, hop_pcb, 2, &st1);

    // Hop 3: resume from stage 3, stop after stage 4 (cleanup_hygiene).
    NativeCheckpointRunnerState st2;
    REQUIRE(load_and_verify_native_checkpoint(hop_json, b, pr.plan, ci, opts_json, st2, err));
    CHECK(st2.next_stage_index == 3);
    run_native_until_stage(dsn_in, pcb_in, plan_in, hop_pcb, 4, &st2);

    // Hop 4: final CLI resume from stage 5 (verify) to completion.
    const std::string hop_ses = d.at("hop/routed.ses");
    const CliRun r_fin = run_cli_capture({"--input", dsn_in, "--output", hop_ses, "--pcb-in", pcb_in, "--pcb-out",
                                          hop_pcb.string(), "--plan", plan_in, "--checkpoint", "--resume",
                                          hop_json.string(), "--threads", "2"});
    INFO(r_fin.err);
    REQUIRE(r_fin.code == kExitOk);
    CHECK(read_file(hop_pcb.string()) == read_file(base_pcb));
    CHECK(read_file(hop_ses) == read_file(base_ses));
}

TEST_CASE("native_checkpoint: mid-stage interruption keeps earlier stage checkpoint intact",
          "[native_checkpoint][item369]") {
    TempDir d;
    const NativeFixture fx = make_native_fixture();
    const std::string pcb_in = d.file("board.kicad_pcb", fx.pcb_text);
    d.file("board.kicad_pro", fx.pro_text);
    d.file("board.kicad_dru", fx.dru_text);
    const std::string dsn_in = d.file("board.dsn", fx.dsn_text);
    const std::string mid_plan_text = R"json({
  "schema_version": 1,
  "name": "native-ckpt-mid",
  "fail_fast": true,
  "stages": [
    {"id": "esc", "stage": "escape", "enabled": true, "params": {"escape_lanes": true}},
    {"id": "dp", "stage": "diff_pairs", "enabled": true, "params": {"mode": "joint", "skew_budget_mm": 0.15}},
    {"id": "rt", "stage": "route", "enabled": true},
    {"id": "lm", "stage": "length_match", "enabled": true,
     "params": {"groups": [{"name": "bus", "net_patterns": ["BUS*"], "tolerance_mm": 0.2}]}},
    {"id": "cl", "stage": "cleanup_hygiene", "enabled": true,
     "params": {"cleanup": true, "via_reduce": false, "teardrops": true}},
    {"id": "vf", "stage": "verify", "enabled": true}
  ]
})json";
    const std::string plan_in = d.file("mid.plan.json", mid_plan_text);

    const std::string base_pcb = d.at("base/routed.kicad_pcb");
    const std::string base_ses = d.at("base/routed.ses");
    REQUIRE(run_cli_capture({"--input", dsn_in, "--output", base_ses, "--pcb-in", pcb_in, "--pcb-out", base_pcb,
                             "--plan", plan_in, "--threads", "1"}).code == kExitOk);

    // Run stages 0 and 1 normally, then interrupt stage 2 (rt) mid-stage via a handler returning stopped_early=true.
    const KiCadPcb pcb_doc = read_kicad_pcb(fx.pcb_text);
    Board board = read_dsn(fx.dsn_text);
    restore_track_arcs(board, pcb_doc);
    const PlanParseResult parsed = parse_routing_plan_json(mid_plan_text);
    REQUIRE(parsed.ok);
    KiCadDesignRules rules = load_kicad_design_rules(pcb_in);
    rules.board_rules.min_copper_edge_clearance_um = 500.0;
    rules.board_rules.min_hole_clearance_um = 250.0;
    rules.board_rules.min_hole_to_hole_um = 250.0;
    TeardropOptions td_opt;
    td_opt.min_edge_clearance_um = 500.0;
    td_opt.min_hole_clearance_um = 250.0;
    td_opt.clearance_margin_um = 10.0;
    NativePlanInputs native_in{pcb_doc, std::move(rules), td_opt, fx.pro_text};

    const fs::path ckpt_pcb = d.path / "mid" / "routed.kicad_pcb";
    fs::create_directories(ckpt_pcb.parent_path());
    NativeCheckpointInputs ci;
    ci.dsn_sha256 = input_sha256(fx.dsn_text);
    ci.pcb_in_sha256 = input_sha256(fx.pcb_text);
    ci.kicad_pro_present = true;
    ci.kicad_pro_sha256 = input_sha256(fx.pro_text);
    ci.kicad_dru_present = true;
    ci.kicad_dru_sha256 = input_sha256(fx.dru_text);
    ci.plan_file_present = true;
    ci.plan_json_sha256 = input_sha256(mid_plan_text);
    ci.plan_canonical_sha256 = input_sha256(canonical_checkpoint_plan_json(parsed.plan));
    NativeCheckpointOptionContext octx;
    octx.native_plan = true;
    octx.use_route_via_reduction = true;
    NativePlanCheckpointConfig ckpt_cfg;
    ckpt_cfg.write_checkpoints = true;
    ckpt_cfg.pcb_out_path = ckpt_pcb;
    ckpt_cfg.state_json_path = default_native_checkpoint_path(ckpt_pcb);
    ckpt_cfg.inputs = ci;
    ckpt_cfg.canonical_options_json = build_native_checkpoint_options_json(RouterOptions{}, octx);
    ckpt_cfg.options_sha256 = input_sha256(ckpt_cfg.canonical_options_json);

    RoutingPlanRunnerOptions runner_opt;
    runner_opt.use_route_via_reduction = true;
    runner_opt.native = &native_in;
    runner_opt.checkpoint = &ckpt_cfg;
    RoutingPlanRunner runner(std::move(runner_opt));
    runner.set_stage_id_handler("rt", [](const PlanStage&, PlanStageContext& ctx) {
        PlanStageOutcome out;
        out.ok = true;
        out.stopped_early = true;
        ctx.result.stopped_early = true;
        return out;
    });
    const PlanExecutionReport rep = runner.run(board, parsed.plan);
    CHECK(rep.stopped_early);
    CHECK(rep.verdict == PlanVerdict::Incomplete);
    CHECK(ckpt_cfg.checkpoints_written == 2);  // esc and dp only; interrupted rt not checkpointed

    // Resuming via CLI from that stage-2 boundary finishes cleanly with byte-identical output.
    const std::string res_pcb = d.at("mid_res/routed.kicad_pcb");
    const std::string res_ses = d.at("mid_res/routed.ses");
    const CliRun r_res =
        run_cli_capture({"--input", dsn_in, "--output", res_ses, "--pcb-in", pcb_in, "--pcb-out", res_pcb, "--plan",
                         plan_in, "--resume", default_native_checkpoint_path(ckpt_pcb).string(), "--threads", "1"});
    INFO(r_res.err);
    REQUIRE(r_res.code == kExitOk);
    CHECK(read_file(res_pcb) == read_file(base_pcb));
    CHECK(read_file(res_ses) == read_file(base_ses));
}

TEST_CASE("native_checkpoint: resume refuses any changed input file, changed option, or corrupt checkpoint",
          "[native_checkpoint][item369]") {
    TempDir d;
    const NativeFixture fx = make_native_fixture();
    const std::string pcb_in = d.file("board.kicad_pcb", fx.pcb_text);
    const std::string pro_in = d.file("board.kicad_pro", fx.pro_text);
    const std::string dru_in = d.file("board.kicad_dru", fx.dru_text);
    const std::string dsn_in = d.file("board.dsn", fx.dsn_text);
    const std::string plan_in = d.file("full.plan.json", fx.plan_text);

    const fs::path ckpt_pcb = d.path / "ckpt" / "routed.kicad_pcb";
    const fs::path ckpt_json = default_native_checkpoint_path(ckpt_pcb);
    fs::create_directories(ckpt_pcb.parent_path());
    run_native_until_stage(dsn_in, pcb_in, plan_in, ckpt_pcb, 2);
    REQUIRE(fs::exists(ckpt_pcb));
    REQUIRE(fs::exists(ckpt_json));
    const std::string orig_ckpt_pcb = read_file(ckpt_pcb.string());
    const std::string orig_ckpt_json = read_file(ckpt_json.string());

    auto expect_refused = [&](const std::vector<std::string>& extra_args, const std::string& expected_msg,
                              const std::string& use_pcb = "", const std::string& use_dsn = "",
                              const std::string& use_plan = "", const std::string& use_ckpt = "") {
        const std::string guard_ses = d.file("guard/out.ses", "KEEP_SES");
        const std::string guard_pcb = d.file("guard/out.kicad_pcb", "KEEP_PCB");
        std::vector<std::string> args = {
            "--input", use_dsn.empty() ? dsn_in : use_dsn,
            "--output", guard_ses,
            "--pcb-in", use_pcb.empty() ? pcb_in : use_pcb,
            "--pcb-out", guard_pcb,
            "--plan", use_plan.empty() ? plan_in : use_plan,
            "--resume", use_ckpt.empty() ? ckpt_json.string() : use_ckpt,
        };
        args.insert(args.end(), extra_args.begin(), extra_args.end());
        const CliRun r = run_cli_capture(args);
        INFO(r.err);
        CHECK(r.code == kExitError);
        CHECK_THAT(r.err, ContainsSubstring(expected_msg));
        CHECK(read_file(guard_ses) == "KEEP_SES");
        CHECK(read_file(guard_pcb) == "KEEP_PCB");
    };

    // 1. 1-byte edit to .kicad_pcb input.
    {
        const std::string mod_pcb = d.file("mod_pcb/board.kicad_pcb", fx.pcb_text + " ");
        d.file("mod_pcb/board.kicad_pro", fx.pro_text);
        d.file("mod_pcb/board.kicad_dru", fx.dru_text);
        expect_refused({}, "Input .kicad_pcb file changed", mod_pcb);
    }

    // 2. 1-byte edit to .kicad_pro companion file, and missing .kicad_pro.
    {
        const std::string mod_pcb = d.file("mod_pro/board.kicad_pcb", fx.pcb_text);
        d.file("mod_pro/board.kicad_pro", fx.pro_text + " ");
        d.file("mod_pro/board.kicad_dru", fx.dru_text);
        expect_refused({}, "Companion .kicad_pro file changed", mod_pcb);

        const std::string no_pro_pcb = d.file("no_pro/board.kicad_pcb", fx.pcb_text);
        d.file("no_pro/board.kicad_dru", fx.dru_text);
        expect_refused({}, "Companion .kicad_pro file changed", no_pro_pcb);
    }

    // 3. 1-byte edit to .kicad_dru companion file, and missing .kicad_dru.
    {
        const std::string mod_pcb = d.file("mod_dru/board.kicad_pcb", fx.pcb_text);
        d.file("mod_dru/board.kicad_pro", fx.pro_text);
        d.file("mod_dru/board.kicad_dru", fx.dru_text + " ");
        expect_refused({}, "Companion .kicad_dru file changed", mod_pcb);

        const std::string no_dru_pcb = d.file("no_dru/board.kicad_pcb", fx.pcb_text);
        d.file("no_dru/board.kicad_pro", fx.pro_text);
        expect_refused({}, "Companion .kicad_dru file changed", no_dru_pcb);
    }

    // 4. 1-byte edit to .dsn input.
    {
        const std::string mod_dsn = d.file("mod.dsn", fx.dsn_text + " ");
        expect_refused({}, "Input DSN file changed", "", mod_dsn);
    }

    // 5. 1-byte edit to plan JSON.
    {
        const std::string mod_plan = d.file("mod.plan.json", fx.plan_text + " ");
        expect_refused({}, "Routing plan JSON changed", "", "", mod_plan);
    }

    // 6. Added companion input (--eco-in).
    {
        const std::string eco = d.file("eco.json", R"({"schema_version": 1, "swaps": []})");
        expect_refused({"--eco-in", eco}, "Companion input 'eco_in'");
    }

    // 7. Changed routing / rule options (each names the changed option key).
    expect_refused({"--clamp-net-class-min"}, "Option 'clamp_net_class_min' changed");
    expect_refused({"--clearance-margin-um", "25"}, "Option 'clearance_margin_um' changed");
    expect_refused({"--edge-clearance-um", "600"}, "Option 'edge_clearance_um' changed");
    expect_refused({"--skip-net", "SIG"}, "Option 'skip_nets' changed");
    expect_refused({"--net-layers", "SIG:F.Cu,B.Cu"}, "Option 'net_layer_restrictions' changed");
    expect_refused({"--fab-profile", "jlcpcb_4l_standard"}, "Option 'fab_profile' changed");
    expect_refused({"--grid-um", "100"}, "Option 'grid_um' changed");
    expect_refused({"--max-iterations", "12"}, "Option 'max_iterations' changed");

    // 8. Missing, corrupt, truncated, or tampered checkpoint files.
    expect_refused({}, "Cannot read checkpoint file", "", "", "", d.at("missing.checkpoint.json"));
    expect_refused({}, "invalid JSON", "", "", "", d.file("trunc.checkpoint.json", orig_ckpt_json.substr(0, 80)));
    expect_refused({}, "must contain a JSON object", "", "", "", d.file("arr.checkpoint.json", "[]"));

    {
        std::string bad_ver = orig_ckpt_json;
        const auto pos = bad_ver.find("\"schema_version\": 1");
        REQUIRE(pos != std::string::npos);
        bad_ver.replace(pos, 19, "\"schema_version\": 2");
        expect_refused({}, "Unsupported checkpoint schema_version 2", "", "", "",
                       d.file("ver2.checkpoint.json", bad_ver));
    }
    {
        std::string bad_kind = orig_ckpt_json;
        const auto pos = bad_kind.find("hyperroute_native_plan_checkpoint");
        REQUIRE(pos != std::string::npos);
        bad_kind.replace(pos, 33, "wrong_kind_for_checkpoint_testing");
        expect_refused({}, "Invalid checkpoint kind", "", "", "", d.file("kind.checkpoint.json", bad_kind));
    }
    {
        std::string bad_opt_sha = orig_ckpt_json;
        const auto pos = bad_opt_sha.find("\"options_sha256\": \"");
        REQUIRE(pos != std::string::npos);
        const std::size_t hex_pos = pos + 19;
        bad_opt_sha[hex_pos] = (bad_opt_sha[hex_pos] == '0') ? '1' : '0';
        expect_refused({}, "Option SHA-256 digest", "", "", "", d.file("optsha.checkpoint.json", bad_opt_sha));
    }
    {
        std::string bad_idx = orig_ckpt_json;
        const auto pos = bad_idx.find("\"next_stage_index\": 3");
        REQUIRE(pos != std::string::npos);
        bad_idx.replace(pos, 21, "\"next_stage_index\": 9");
        expect_refused({}, "out of range", "", "", "", d.file("idx.checkpoint.json", bad_idx));
    }
    {
        // Tampered checkpoint .kicad_pcb file on disk (1-byte edit).
        d.file("tampered/routed.kicad_pcb", orig_ckpt_pcb + " ");
        const std::string t_json = d.file("tampered/routed.kicad_pcb.checkpoint.json", orig_ckpt_json);
        expect_refused({}, "does not match its recorded SHA-256", "", "", "", t_json);
    }
    {
        // Missing checkpoint .kicad_pcb file on disk.
        const std::string m_json = d.file("missing_pcb/routed.kicad_pcb.checkpoint.json", orig_ckpt_json);
        expect_refused({}, "Cannot read checkpoint board", "", "", "", m_json);
    }
}

TEST_CASE("native_checkpoint: autoroute and power-plane plans support checkpoint write and resume",
          "[native_checkpoint][item369]") {
    TempDir d;
    const NativeFixture fx = make_native_fixture();
    const std::string pcb_in = d.file("board.kicad_pcb", fx.pcb_text);
    d.file("board.kicad_pro", fx.pro_text);
    const std::string dsn_in = d.file("board.dsn", fx.dsn_text);

    // 1. Plain --autoroute with --pcb-in + --pcb-out + --checkpoint and --resume.
    const std::string base_ses = d.at("auto_base/out.ses");
    const std::string base_pcb = d.at("auto_base/out.kicad_pcb");
    const CliRun r_base = run_cli_capture({"--input", dsn_in, "--output", base_ses, "--pcb-in", pcb_in, "--pcb-out",
                                           base_pcb, "--autoroute", "--threads", "1"});
    INFO(r_base.err);
    REQUIRE(r_base.code == kExitOk);

    const std::string ck_ses = d.at("auto_ck/out.ses");
    const std::string ck_pcb = d.at("auto_ck/out.kicad_pcb");
    const CliRun r_ck = run_cli_capture({"--input", dsn_in, "--output", ck_ses, "--pcb-in", pcb_in, "--pcb-out",
                                         ck_pcb, "--autoroute", "--checkpoint", "--threads", "1"});
    INFO(r_ck.err);
    REQUIRE(r_ck.code == kExitOk);
    CHECK(read_file(ck_pcb) == read_file(base_pcb));
    CHECK(read_file(ck_ses) == read_file(base_ses));
    const fs::path ck_json = default_native_checkpoint_path(fs::path(ck_pcb));
    REQUIRE(fs::exists(ck_json));

    const std::string res_ses = d.at("auto_res/out.ses");
    const std::string res_pcb = d.at("auto_res/out.kicad_pcb");
    const CliRun r_res = run_cli_capture({"--input", dsn_in, "--output", res_ses, "--pcb-in", pcb_in, "--pcb-out",
                                          res_pcb, "--autoroute", "--resume", ck_json.string(), "--threads", "2"});
    INFO(r_res.err);
    REQUIRE(r_res.code == kExitOk);
    CHECK(read_file(res_pcb) == read_file(base_pcb));
    CHECK(read_file(res_ses) == read_file(base_ses));

    // 2. --autoroute --auto-planes with --checkpoint and --resume exercises power_planes checkpoint round-trip.
    const std::string pp_base_ses = d.at("pp_base/out.ses");
    const std::string pp_base_pcb = d.at("pp_base/out.kicad_pcb");
    const CliRun r_pp_base = run_cli_capture({"--input", dsn_in, "--output", pp_base_ses, "--pcb-in", pcb_in,
                                              "--pcb-out", pp_base_pcb, "--autoroute", "--auto-planes",
                                              "--threads", "1"});
    INFO(r_pp_base.err);
    REQUIRE(r_pp_base.code == kExitOk);

    const std::string pp_ck_ses = d.at("pp_ck/out.ses");
    const std::string pp_ck_pcb = d.at("pp_ck/out.kicad_pcb");
    const CliRun r_pp_ck = run_cli_capture({"--input", dsn_in, "--output", pp_ck_ses, "--pcb-in", pcb_in, "--pcb-out",
                                            pp_ck_pcb, "--autoroute", "--auto-planes", "--checkpoint", "--threads",
                                            "1"});
    INFO(r_pp_ck.err);
    REQUIRE(r_pp_ck.code == kExitOk);
    CHECK(read_file(pp_ck_pcb) == read_file(pp_base_pcb));
    CHECK(read_file(pp_ck_ses) == read_file(pp_base_ses));

    const std::string pp_res_ses = d.at("pp_res/out.ses");
    const std::string pp_res_pcb = d.at("pp_res/out.kicad_pcb");
    const CliRun r_pp_res = run_cli_capture({"--input", dsn_in, "--output", pp_res_ses, "--pcb-in", pcb_in,
                                             "--pcb-out", pp_res_pcb, "--autoroute", "--auto-planes", "--resume",
                                             default_native_checkpoint_path(fs::path(pp_ck_pcb)).string(),
                                             "--threads", "1"});
    INFO(r_pp_res.err);
    REQUIRE(r_pp_res.code == kExitOk);
    CHECK(read_file(pp_res_pcb) == read_file(pp_base_pcb));
    CHECK(read_file(pp_res_ses) == read_file(pp_base_ses));
}

TEST_CASE("native_checkpoint: rolled-back stage and early cancel before stage 0 behave deterministically",
          "[native_checkpoint][item369]") {
    TempDir d;
    const NativeFixture fx = make_native_fixture();
    const std::string pcb_in = d.file("board.kicad_pcb", fx.pcb_text);
    d.file("board.kicad_pro", fx.pro_text);
    const std::string dsn_in = d.file("board.dsn", fx.dsn_text);

    // 1. Cancel file already present before stage 0: exits kExitPartial (2) and writes no checkpoint JSON.
    const std::string cancel_flag = d.file("stop.flag", "1");
    const std::string plan_in = d.file("full.plan.json", fx.plan_text);
    const std::string c_ses = d.at("cancelled/out.ses");
    const std::string c_pcb = d.at("cancelled/out.kicad_pcb");
    const CliRun r_cancel = run_cli_capture({"--input", dsn_in, "--output", c_ses, "--pcb-in", pcb_in, "--pcb-out",
                                             c_pcb, "--plan", plan_in, "--checkpoint", "--cancel-file", cancel_flag,
                                             "--threads", "1"});
    INFO(r_cancel.err);
    CHECK(r_cancel.code == kExitPartial);
    CHECK_FALSE(fs::exists(default_native_checkpoint_path(fs::path(c_pcb))));

    // 2. Plan with deterministic failed middle stage (fail_fast=false): stop after rollback, resume -> identical.
    const std::string rb_plan = d.file("rb.plan.json", R"json({
  "schema_version": 1,
  "fail_fast": false,
  "stages": [
    {"id": "dp", "stage": "diff_pairs", "enabled": true, "params": {"mode": "joint", "skew_budget_mm": 0.15}},
    {"id": "rt", "stage": "route", "enabled": true},
    {"id": "lm_bad", "stage": "length_match", "enabled": true,
     "params": {"groups": [{"name": "missing", "net_patterns": ["NO_SUCH_NET"], "tolerance_mm": 0.2}]}},
    {"id": "cl", "stage": "cleanup_hygiene", "enabled": true, "params": {"cleanup": true, "teardrops": true}},
    {"id": "vf", "stage": "verify", "enabled": true}
  ]
})json");
    const std::string rb_base_ses = d.at("rb_base/out.ses");
    const std::string rb_base_pcb = d.at("rb_base/out.kicad_pcb");
    const CliRun r_rb_base = run_cli_capture({"--input", dsn_in, "--output", rb_base_ses, "--pcb-in", pcb_in,
                                              "--pcb-out", rb_base_pcb, "--plan", rb_plan, "--threads", "1"});
    CHECK(r_rb_base.code == kExitPartial);

    const fs::path rb_ck_pcb = d.path / "rb_ck" / "out.kicad_pcb";
    fs::create_directories(rb_ck_pcb.parent_path());
    run_native_until_stage(dsn_in, pcb_in, rb_plan, rb_ck_pcb, 2);  // stop right after lm_bad rolled back

    const std::string rb_res_ses = d.at("rb_res/out.ses");
    const std::string rb_res_pcb = d.at("rb_res/out.kicad_pcb");
    const CliRun r_rb_res = run_cli_capture({"--input", dsn_in, "--output", rb_res_ses, "--pcb-in", pcb_in, "--pcb-out",
                                             rb_res_pcb, "--plan", rb_plan, "--resume",
                                             default_native_checkpoint_path(rb_ck_pcb).string(), "--threads", "1"});
    INFO(r_rb_res.err);
    CHECK(r_rb_res.code == kExitPartial);
    CHECK(read_file(rb_res_pcb) == read_file(rb_base_pcb));
    CHECK(read_file(rb_res_ses) == read_file(rb_base_ses));
}

TEST_CASE("native_checkpoint: CLI usage and path-aliasing guards for --resume and --checkpoint",
          "[native_checkpoint][item369][cli]") {
    TempDir d;
    const NativeFixture fx = make_native_fixture();
    const std::string pcb_in = d.file("board.kicad_pcb", fx.pcb_text);
    const std::string dsn_in = d.file("board.dsn", fx.dsn_text);
    const std::string plan_in = d.file("full.plan.json", fx.plan_text);
    const std::string ckpt = d.file("state.checkpoint.json", "{}");

    CHECK(run_cli_capture({"--resume"}).code == kExitUsage);
    CHECK(run_cli_capture({"--resume", ckpt, "--resume", ckpt}).code == kExitUsage);
    CHECK(run_cli_capture({"--input", dsn_in, "--output", d.at("a.ses"), "--pcb-in", pcb_in, "--pcb-out",
                           d.at("a.kicad_pcb"), "--resume", ckpt}).code == kExitUsage);
    CHECK(run_cli_capture({"--input", dsn_in, "--output", d.at("a.ses"), "--plan", plan_in, "--resume", ckpt}).code ==
          kExitUsage);
    CHECK(run_cli_capture({"--input", dsn_in, "--output", d.at("a.ses"), "--pcb-in", pcb_in, "--pcb-out",
                           d.at("a.kicad_pcb"), "--autoroute", "--resume", ckpt, "--initial-session",
                           d.file("init.ses", "")}).code == kExitUsage);

    // Path alias: --plan-report naming the checkpoint JSON output path is rejected.
    const std::string out_pcb = d.at("alias/out.kicad_pcb");
    const std::string ckpt_path = default_native_checkpoint_path(fs::path(out_pcb)).string();
    const CliRun r_alias = run_cli_capture({"--input", dsn_in, "--output", d.at("alias/out.ses"), "--pcb-in", pcb_in,
                                            "--pcb-out", out_pcb, "--plan", plan_in, "--checkpoint", "--plan-report",
                                            ckpt_path});
    CHECK(r_alias.code == kExitUsage);
    CHECK_THAT(r_alias.err, ContainsSubstring("--checkpoint"));

    // Path alias: --resume naming --report is rejected.
    const CliRun r_ralias = run_cli_capture({"--input", dsn_in, "--output", d.at("ralias/out.ses"), "--pcb-in", pcb_in,
                                             "--pcb-out", d.at("ralias/out.kicad_pcb"), "--plan", plan_in, "--resume",
                                             ckpt, "--report", ckpt});
    CHECK(r_ralias.code == kExitUsage);
    CHECK_THAT(r_ralias.err, ContainsSubstring("--resume"));
}

TEST_CASE("native_checkpoint: BGA guides change the options only when active", "[native_checkpoint][gpu_macro]") {
    RouterOptions opt;
    const NativeCheckpointOptionContext ctx;
    const auto base = build_native_checkpoint_options_json(opt, ctx);
    CHECK(base.find("gpu_escape_macros") == std::string::npos);
    opt.gpu_escape_macros = true;
    CHECK_THAT(build_native_checkpoint_options_json(opt, ctx), ContainsSubstring(R"("gpu_escape_macros": true)"));
}

TEST_CASE("native_checkpoint: full state round-trip with vias, power planes, violations, escapes, and validators",
          "[native_checkpoint][item369]") {
    TempDir d;
    const NativeFixture fx = make_native_fixture();
    Board board = read_dsn(fx.dsn_text);
    const PlanParseResult parsed = parse_routing_plan_json(fx.plan_text);
    REQUIRE(parsed.ok);

    // Exercise build_native_checkpoint_options_json across all enum and rule-list variants.
    RouterOptions opt;
    opt.search_contract = SearchContract::Index;
    opt.pin_order = PinOrder::Farthest;
    opt.escalation.mode = EscalationMode::Disclosed;
    opt.escalation.fab_tier = FabTier::Standard;
    opt.guide_options.mode = GuideCorridorMode::Hard;
    opt.keep_away_rules.push_back({"ka1", {KeepAwaySelector::Kind::Net, "USB_P"},
                                   {KeepAwaySelector::Kind::Class, "Default"}, 300.0, 500.0, 5.0});
    opt.layer_cost_multipliers.push_back({"In1.Cu", 3.0});
    opt.widen_kept.push_back({"SIG", 350.0});
    opt.net_currents.push_back(NetCurrentSpec{"SIG", 2.0, 0.0, kDefaultAmbientTC, {}, {}});
    opt.net_currents.push_back(NetCurrentSpec{"BUS0", 1.0, 0.0, kDefaultAmbientTC, {}, {}});
    NativeCheckpointOptionContext octx;
    octx.native_plan = false;
    octx.autoroute = true;
    octx.rule_floors.push_back({RuleFloor::Target::Net, "SIG", 250.0, 200.0});
    octx.via_spans.push_back("0:3:through");
    octx.guide_layers.push_back("User.Drawings");

    const std::string opts_json = build_native_checkpoint_options_json(opt, octx);
    CHECK_THAT(opts_json, ContainsSubstring("\"search_contract\": \"index\""));
    CHECK_THAT(opts_json, ContainsSubstring("\"pin_order\": \"farthest\""));
    CHECK_THAT(opts_json, ContainsSubstring("\"escalation_mode\": \"disclosed\""));
    CHECK_THAT(opts_json, ContainsSubstring("\"guide_mode\": \"hard\""));
    opt.search_contract = SearchContract::Straight;
    opt.pin_order = PinOrder::Dsn;
    CHECK_THAT(build_native_checkpoint_options_json(opt, octx), ContainsSubstring("\"search_contract\": \"straight\""));
    CHECK_THAT(build_native_checkpoint_options_json(opt, octx), ContainsSubstring("\"pin_order\": \"dsn\""));

    // Verify apply_checkpoint_options_state filters net_currents cleanly.
    NativeCheckpointOptionsState ost = capture_checkpoint_options_state(opt);
    ost.net_current_nets = {"SIG"};
    RouterOptions opt_copy = opt;
    apply_checkpoint_options_state(ost, opt_copy);
    REQUIRE(opt_copy.net_currents.size() == 1);
    CHECK(opt_copy.net_currents[0].net == "SIG");

    // Populate a rich NativeCheckpointRunnerState covering every serialized structure.
    NativeCheckpointRunnerState st;
    st.next_stage_index = 1;
    st.total_stages = static_cast<int>(parsed.plan.stages.size());
    st.plan_name = "rich-\"quoted\"\\\b\f\n\r\t\x01";
    st.has_routed = true;
    st.via_pass = true;
    st.protected_nets = {"USB_P", "USB_N"};
    st.stages_executed = 1;
    st.total_expansions = 42;
    st.total_searches = 3;
    st.active_options_state = capture_checkpoint_options_state(opt);
    st.native_pcb_text = fx.pcb_text;

    StageExecutionReport sr;
    sr.index = 0;
    sr.id = parsed.plan.stages[0].id;
    sr.kind = parsed.plan.stages[0].kind;
    sr.executed = true;
    sr.ok = true;
    sr.pairs.push_back({"USB", "USB_P", "USB_N", true, ""});
    sr.shortfalls.push_back({"bus", "width", "BUS0", {}, "F.Cu", {10, 20}, {40, 60}, 100, 300, 200});
    sr.violations.push_back({"clearance", "USB_P", "BUS0", "F.Cu", {1000.0, -2000.0}});
    st.stages.push_back(std::move(sr));

    st.result.nets.resize(board.nets.size());
    st.result.nets[0].wires.push_back({0, 200.0, {{5000.0, -6000.0}, {39000.0, -6000.0}}});
    st.result.nets[0].vias.push_back({0, {10000.0, -6000.0}});
    st.result.nets[0].fanout = true;
    st.result.nets[0].fanout_pads = {1, 0};
    st.result.nets[0].issues = {"note"};
    st.result.fixed_wire_kept_parts.push_back({0, {0, 0, 200.0, {{1000.0, -1000.0}, {2000.0, -1000.0}}, true}});
    st.result.removed_copper.push_back({0, "dangling", 1, 0, 1000.0});
    st.result.notes = {"line\nbreak"};
    st.result.clear_path_recovery = {9, 8, 3, 2, 1, 5, 5, 1, 1200};
    st.result.gnd_conegotiate = {7, 6, 5, 4, 1, 3, 3, 1, 2048};
    st.result.power_planes.enabled = true;
    PlannedPlaneZone z;
    z.net = 5;
    z.net_name = "GND";
    z.layer = 1;
    z.layer_name = "In1.Cu";
    z.topology = PlaneTopology::Split;
    z.outline_dsn = {{500.0, -500.0}, {43500.0, -500.0}, {43500.0, -21000.0}, {500.0, -21000.0}};
    z.layers = {1, 2};
    z.layer_names = {"In1.Cu", "In2.Cu"};
    st.result.power_planes.zones.push_back(std::move(z));
    st.result.power_planes.solid_pad_overrides.push_back({"U3", "1", "GND", "In1.Cu", 1, {5000.0, -24000.0}});
    st.result.power_planes.thermal_pad_overrides.push_back(
        {"J3", "1", "GND", "In1.Cu", 150.0, 200.0, 1, 3, {39000.0, -24000.0}});
    st.result.power_planes.notes = {"plane note"};

    NativeCheckpointInputs ci;
    ci.dsn_sha256 = input_sha256(fx.dsn_text);
    ci.pcb_in_sha256 = input_sha256(fx.pcb_text);
    ci.kicad_pro_present = true;
    ci.kicad_pro_sha256 = input_sha256(fx.pro_text);
    ci.plan_file_present = true;
    ci.plan_json_sha256 = input_sha256(fx.plan_text);
    ci.plan_canonical_sha256 = input_sha256(canonical_checkpoint_plan_json(parsed.plan));
    ci.companion_files["currents"] = input_sha256("cur1");
    ci.companion_files["preroute"] = input_sha256("pre1");

    // Test write_native_plan_checkpoint error on empty paths and across different directories.
    std::string err;
    NativePlanCheckpointConfig bad_cfg;
    CHECK_FALSE(write_native_plan_checkpoint(bad_cfg, st, err));
    CHECK_THAT(err, ContainsSubstring("empty"));

    NativePlanCheckpointConfig cfg;
    cfg.write_checkpoints = true;
    cfg.pcb_out_path = d.path / "boards" / "out.kicad_pcb";
    cfg.state_json_path = d.path / "states" / "out.checkpoint.json";
    fs::create_directories(cfg.pcb_out_path.parent_path());
    fs::create_directories(cfg.state_json_path.parent_path());
    cfg.inputs = ci;
    cfg.canonical_options_json = opts_json;
    cfg.options_sha256 = input_sha256(opts_json);
    REQUIRE(write_native_plan_checkpoint(cfg, st, err));

    NativeCheckpointRunnerState loaded;
    REQUIRE(load_and_verify_native_checkpoint(cfg.state_json_path, board, parsed.plan, ci, opts_json, loaded, err));
    CHECK(loaded.plan_name == st.plan_name);
    CHECK(loaded.result.nets[0].vias.size() == 1);
    CHECK(loaded.result.nets[0].fanout_pads == std::vector<uint8_t>{1, 0});
    CHECK(loaded.result.fixed_wire_kept_parts.size() == 1);
    CHECK(loaded.result.removed_copper.size() == 1);
    CHECK(loaded.result.clear_path_recovery == st.result.clear_path_recovery);
    CHECK(loaded.result.gnd_conegotiate == st.result.gnd_conegotiate);
    CHECK(loaded.result.power_planes.zones.size() == 1);
    CHECK(loaded.result.power_planes.zones[0].layers == std::vector<int>{1, 2});
    CHECK(loaded.result.power_planes.solid_pad_overrides.size() == 1);
    CHECK(loaded.result.power_planes.thermal_pad_overrides.size() == 1);
    CHECK(loaded.stages[0].violations.size() == 1);
    CHECK(detail::track_shortfalls_json(loaded.stages[0].shortfalls) == detail::track_shortfalls_json(st.stages[0].shortfalls));

    // A binary checkpoint restores the same editable revision.
    {
        auto binary = cfg;
        binary.pcb_out_path.replace_extension(".hr");
        binary.state_json_path += ".hr.json";
        REQUIRE(write_native_plan_checkpoint(binary, st, err));
        CHECK(read_hr_file(binary.pcb_out_path).raw_text == st.native_pcb_text);
        NativeCheckpointRunnerState restored;
        REQUIRE(load_and_verify_native_checkpoint(binary.state_json_path, board, parsed.plan, ci, opts_json, restored, err));
        CHECK(restored.native_pcb_text == st.native_pcb_text);
    }

    // Exercise companion file mismatch branches (modified and missing).
    {
        NativeCheckpointInputs ci_mod = ci;
        ci_mod.companion_files["currents"] = input_sha256("cur2");
        CHECK_FALSE(load_and_verify_native_checkpoint(cfg.state_json_path, board, parsed.plan, ci_mod, opts_json,
                                                      loaded, err));
        CHECK_THAT(err, ContainsSubstring("Companion input 'currents' changed"));

        NativeCheckpointInputs ci_drop = ci;
        ci_drop.companion_files.erase("preroute");
        CHECK_FALSE(load_and_verify_native_checkpoint(cfg.state_json_path, board, parsed.plan, ci_drop, opts_json,
                                                      loaded, err));
        CHECK_THAT(err, ContainsSubstring("missing now"));
    }

    // Exercise strict JSON validator error branches directly on mutated checkpoint JSON.
    const std::string valid_json = read_file(cfg.state_json_path.string());
    auto check_mutated = [&](const std::string& from, const std::string& to, const std::string& expect_sub) {
        std::string mutated = valid_json;
        const auto pos = mutated.find(from);
        REQUIRE(pos != std::string::npos);
        mutated.replace(pos, from.size(), to);
        const fs::path mp = d.path / "states" / "mut.checkpoint.json";
        std::ofstream(mp, std::ios::binary) << mutated;
        NativeCheckpointRunnerState tmp;
        std::string merr;
        CHECK_FALSE(load_and_verify_native_checkpoint(mp, board, parsed.plan, ci, opts_json, tmp, merr));
        INFO(merr);
        CHECK_THAT(merr, ContainsSubstring(expect_sub));
    };

    check_mutated("\"schema_version\": 1", "\"extra_top\": 1, \"schema_version\": 1", "Unknown key");
    check_mutated("\"plan_name\": \"rich-\\\"quoted\\\"\\\\\\b\\f\\n\\r\\t\\u0001\"", "\"plan_name\": 123",
                  "Expected string");
    check_mutated("\"plan_name\": \"rich-\\\"quoted\\\"\\\\\\b\\f\\n\\r\\t\\u0001\",\n", "",
                  "Missing required field");
    check_mutated("\"checkpoint_pcb_file\": \"../boards/out.kicad_pcb\"", "\"checkpoint_pcb_file\": \"\"", "empty");
    check_mutated("\"checkpoint_pcb_sha256\": \"", "\"checkpoint_pcb_sha256\": \"ZZZZ", "SHA-256");
    check_mutated("\"options_sha256\": \"", "\"options_sha256\": \"ZZZZ", "SHA-256");
    check_mutated("\"total_stages\": 6", "\"total_stages\": 5", "stage count");
    check_mutated("\"length_um\": 50", "\"length_um\": 51", "Invalid length");
    check_mutated("\"actual_um\": 200", "\"actual_um\": 99", "Invalid track shortfall");
    check_mutated("\"actual_um\": 200", "\"actual_um\": 300", "Invalid track shortfall");
    check_mutated("\"kind\": \"width\"", "\"kind\": \"unknown\"", "Invalid track shortfall");
    check_mutated("\"shortfalls\": " + detail::track_shortfalls_json(st.stages[0].shortfalls),
                  "\"shortfalls\": 0", "Expected an array");
    check_mutated("\"stage\": \"escape\"", "\"stage\": \"not_a_stage\"", "Unknown stage kind");
    check_mutated("\"id\": \"esc\"", "\"id\": \"wrong_id\"", "does not match plan stage");
    check_mutated("\"topology\": 1", "\"topology\": 9", "Invalid plane topology");
    check_mutated("\"layer\": 0, \"width\": 200", "\"layer\": 99, \"width\": 200", "layer index out of range");
    check_mutated("\"layer\": 0, \"width\": 200", "\"layer\": 0, \"width\": 0", "must be positive");
    check_mutated("\"padstack\": 0", "\"padstack\": 99", "padstack index out of range");
    check_mutated("\"fanout_pads\": [1, 0]", "\"fanout_pads\": [999]", "out of range");
    check_mutated("\"fixed_wire_removed\": []", "\"fixed_wire_removed\": [1]", "fixed_wire_removed");
    check_mutated("\"fixed_via_removed\": []", "\"fixed_via_removed\": [1]", "fixed_via_removed");
    check_mutated("\"allow_partial_vias\": false, ", "", "missing key 'allow_partial_vias'");
    check_mutated("\"allow_partial_vias\": false", "\"allow_partial_vias\": false, \"bogus_opt\": true",
                  "unknown key 'bogus_opt'");
    check_mutated("\"where\": [1000, -2000]", "\"where\": [1000]", "coordinate pair");
    check_mutated("\"layers\": [1, 2]", "\"layers\": \"bad\"", "array of integers");
    check_mutated("\"has_routed\": true", "\"has_routed\": \"yes\"", "Expected boolean");
    check_mutated("\"total_expansions\": 42", "\"total_expansions\": 42.5", "Expected integer");
    check_mutated("\"required_min_routed_ratio\": 1", "\"required_min_routed_ratio\": \"one\"", "finite number");
    check_mutated("\"protected_nets\": [\"USB_N\", \"USB_P\"]", "\"protected_nets\": \"USB_N\"", "array of strings");
    check_mutated("\"outline_dsn\": [[500, -500], [43500, -500], [43500, -21000], [500, -21000]]",
                  "\"outline_dsn\": \"bad\"", "coordinate array");

    // Also test a board with vias + GND pads under --autoroute --auto-planes --checkpoint to cover
    // via and zone writeback in render_non_native_pcb.
    std::string via_pcb = fx.pcb_text;
    const auto gnd_pad_pos = via_pcb.rfind(")\n)");
    REQUIRE(gnd_pad_pos != std::string::npos);
    via_pcb.insert(gnd_pad_pos + 1,
                   "\n\t(footprint \"Test:GND_PAD\" (layer \"F.Cu\") (at 10 10)\n"
                   "\t\t(property \"Reference\" \"G1\" (at 0 0 0) (layer \"F.SilkS\"))\n"
                   "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net 6 \"GND\")))\n"
                   "\t(footprint \"Test:GND_PAD\" (layer \"F.Cu\") (at 30 10)\n"
                   "\t\t(property \"Reference\" \"G2\" (at 0 0 0) (layer \"F.SilkS\"))\n"
                   "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net 6 \"GND\")))\n");
    std::string via_dsn = fx.dsn_text;
    via_dsn.replace(via_dsn.find("(net GND)"), 9, "(net GND (pins G1-1 G2-1))");
    via_dsn.replace(via_dsn.find("(component Test:SIG_SRC"), 0,
                    "(component Test:GND_PAD (place G1 10000 -10000 front 0) (place G2 30000 -10000 front 0))\n    ");
    via_dsn.replace(via_dsn.find("(image Test:SIG_SRC"), 0,
                    "(image Test:GND_PAD (pin Rect[T]Pad_400x250_um 1 0 0))\n    ");
    const std::string vp_in = d.file("via_pp/board.kicad_pcb", via_pcb);
    d.file("via_pp/board.kicad_pro", fx.pro_text);
    const std::string vd_in = d.file("via_pp/board.dsn", via_dsn);
    const std::string vp_base_pcb = d.at("via_pp_base/out.kicad_pcb");
    const std::string vp_base_ses = d.at("via_pp_base/out.ses");
    const CliRun rv_base = run_cli_capture({"--input", vd_in, "--output", vp_base_ses, "--pcb-in", vp_in, "--pcb-out",
                                            vp_base_pcb, "--autoroute", "--plane", "GND:In1.Cu", "--threads", "1"});
    INFO(rv_base.err);
    REQUIRE(rv_base.code == kExitOk);
    const std::string vp_ck_pcb = d.at("via_pp_ck/out.kicad_pcb");
    const std::string vp_ck_ses = d.at("via_pp_ck/out.ses");
    const CliRun rv_ck = run_cli_capture({"--input", vd_in, "--output", vp_ck_ses, "--pcb-in", vp_in, "--pcb-out",
                                          vp_ck_pcb, "--autoroute", "--plane", "GND:In1.Cu", "--checkpoint",
                                          "--threads", "1"});
    INFO(rv_ck.err);
    REQUIRE(rv_ck.code == kExitOk);
    CHECK(read_file(vp_ck_pcb) == read_file(vp_base_pcb));
    CHECK(read_file(vp_ck_ses) == read_file(vp_base_ses));
    const CliRun rv_res = run_cli_capture({"--input", vd_in, "--output", vp_ck_ses, "--pcb-in", vp_in, "--pcb-out",
                                           vp_ck_pcb, "--autoroute", "--plane", "GND:In1.Cu", "--resume",
                                           default_native_checkpoint_path(vp_ck_pcb).string(), "--threads", "1"});
    INFO(rv_res.err);
    REQUIRE(rv_res.code == kExitOk);
    CHECK(read_file(vp_ck_pcb) == read_file(vp_base_pcb));
}

TEST_CASE("native checkpoint refuses inline net-current and post-route option drift",
          "[native_checkpoint][item369][cli]") {
    TempDir d;
    const NativeFixture fx = make_native_fixture();
    const std::string pcb_in = d.file("in/board.kicad_pcb", fx.pcb_text);
    d.file("in/board.kicad_pro", fx.pro_text);
    const std::string dsn_in = d.file("in/board.dsn", fx.dsn_text);

    // 1. Inline --net-current: value change, temp-rise change, and removal must all be refused.
    const std::string nc_pcb = d.at("nc/out.kicad_pcb");
    const std::string nc_ses = d.at("nc/out.ses");
    const CliRun nc_ck = run_cli_capture({"--input", dsn_in, "--output", nc_ses, "--pcb-in", pcb_in, "--pcb-out",
                                          nc_pcb, "--autoroute", "--checkpoint", "--net-current", "SIG:2.0A",
                                          "--threads", "1"});
    INFO(nc_ck.err);
    REQUIRE(nc_ck.code == kExitOk);
    const std::string nc_ckpt = default_native_checkpoint_path(nc_pcb).string();
    REQUIRE(fs::exists(nc_ckpt));

    const CliRun nc_same = run_cli_capture({"--input", dsn_in, "--output", d.at("nc_ok/out.ses"), "--pcb-in", pcb_in,
                                            "--pcb-out", d.at("nc_ok/out.kicad_pcb"), "--autoroute", "--resume",
                                            nc_ckpt, "--net-current", "SIG:2.0A", "--threads", "1"});
    INFO(nc_same.err);
    REQUIRE(nc_same.code == kExitOk);
    CHECK(read_file(d.at("nc_ok/out.kicad_pcb")) == read_file(nc_pcb));

    const CliRun nc_amp = run_cli_capture({"--input", dsn_in, "--output", d.at("nc_amp/out.ses"), "--pcb-in", pcb_in,
                                           "--pcb-out", d.at("nc_amp/out.kicad_pcb"), "--autoroute", "--resume",
                                           nc_ckpt, "--net-current", "SIG:5.0A", "--threads", "1"});
    CHECK(nc_amp.code != kExitOk);
    CHECK_THAT(nc_amp.err, ContainsSubstring("net_currents"));

    const CliRun nc_tr = run_cli_capture({"--input", dsn_in, "--output", d.at("nc_tr/out.ses"), "--pcb-in", pcb_in,
                                          "--pcb-out", d.at("nc_tr/out.kicad_pcb"), "--autoroute", "--resume",
                                          nc_ckpt, "--net-current", "SIG:2.0A@20C", "--threads", "1"});
    CHECK(nc_tr.code != kExitOk);
    CHECK_THAT(nc_tr.err, ContainsSubstring("net_currents"));

    const CliRun nc_drop = run_cli_capture({"--input", dsn_in, "--output", d.at("nc_drop/out.ses"), "--pcb-in", pcb_in,
                                            "--pcb-out", d.at("nc_drop/out.kicad_pcb"), "--autoroute", "--resume",
                                            nc_ckpt, "--threads", "1"});
    CHECK(nc_drop.code != kExitOk);
    CHECK_THAT(nc_drop.err, ContainsSubstring("net_currents"));

    // Order-insensitive sorting for multiple --net-current entries.
    const std::string nc2_pcb = d.at("nc2/out.kicad_pcb");
    const CliRun nc2_ck = run_cli_capture({"--input", dsn_in, "--output", d.at("nc2/out.ses"), "--pcb-in", pcb_in,
                                           "--pcb-out", nc2_pcb, "--autoroute", "--checkpoint", "--net-current",
                                           "SIG:2.0A", "--net-current", "BUS0:1.5A", "--threads", "1"});
    INFO(nc2_ck.err);
    REQUIRE(nc2_ck.code == kExitOk);
    const CliRun nc2_res = run_cli_capture({"--input", dsn_in, "--output", d.at("nc2_res/out.ses"), "--pcb-in", pcb_in,
                                            "--pcb-out", d.at("nc2_res/out.kicad_pcb"), "--autoroute", "--resume",
                                            default_native_checkpoint_path(nc2_pcb).string(), "--net-current",
                                            "BUS0:1.5A", "--net-current", "SIG:2.0A", "--threads", "1"});
    INFO(nc2_res.err);
    REQUIRE(nc2_res.code == kExitOk);
    CHECK(read_file(d.at("nc2_res/out.kicad_pcb")) == read_file(nc2_pcb));

    // 2. --add-teardrops and --repair-hygiene drift must be refused on --resume.
    const std::string td_pcb = d.at("td/out.kicad_pcb");
    const CliRun td_ck = run_cli_capture({"--input", dsn_in, "--output", d.at("td/out.ses"), "--pcb-in", pcb_in,
                                          "--pcb-out", td_pcb, "--autoroute", "--add-teardrops", "--checkpoint",
                                          "--threads", "1"});
    INFO(td_ck.err);
    REQUIRE(td_ck.code == kExitOk);
    const std::string td_ckpt = default_native_checkpoint_path(td_pcb).string();

    const CliRun td_drop = run_cli_capture({"--input", dsn_in, "--output", d.at("td_drop/out.ses"), "--pcb-in", pcb_in,
                                            "--pcb-out", d.at("td_drop/out.kicad_pcb"), "--autoroute", "--resume",
                                            td_ckpt, "--threads", "1"});
    CHECK(td_drop.code != kExitOk);
    CHECK_THAT(td_drop.err, ContainsSubstring("add_teardrops"));

    const CliRun td_add_hyg = run_cli_capture({"--input", dsn_in, "--output", d.at("td_hyg/out.ses"), "--pcb-in",
                                               pcb_in, "--pcb-out", d.at("td_hyg/out.kicad_pcb"), "--autoroute",
                                               "--add-teardrops", "--repair-hygiene", "--resume", td_ckpt,
                                               "--threads", "1"});
    CHECK(td_add_hyg.code != kExitOk);
    CHECK_THAT(td_add_hyg.err, ContainsSubstring("repair_hygiene"));

    const std::string hyg_pcb = d.at("hyg/out.kicad_pcb");
    const CliRun hyg_ck = run_cli_capture({"--input", dsn_in, "--output", d.at("hyg/out.ses"), "--pcb-in", pcb_in,
                                           "--pcb-out", hyg_pcb, "--autoroute", "--repair-hygiene", "--checkpoint",
                                           "--threads", "1"});
    INFO(hyg_ck.err);
    REQUIRE(hyg_ck.code == kExitOk);
    const CliRun hyg_drop = run_cli_capture({"--input", dsn_in, "--output", d.at("hyg_drop/out.ses"), "--pcb-in",
                                             pcb_in, "--pcb-out", d.at("hyg_drop/out.kicad_pcb"), "--autoroute",
                                             "--resume", default_native_checkpoint_path(hyg_pcb).string(),
                                             "--threads", "1"});
    CHECK(hyg_drop.code != kExitOk);
    CHECK_THAT(hyg_drop.err, ContainsSubstring("repair_hygiene"));
}

TEST_CASE("native checkpoint keeps non-native writeback hash parity with teardrops, hygiene, and widen-kept",
          "[native_checkpoint][item369][cli]") {
    TempDir d;
    const NativeFixture fx = make_native_fixture();
    const std::string pcb_in = d.file("in/board.kicad_pcb", fx.pcb_text);
    d.file("in/board.kicad_pro", fx.pro_text);
    const std::string dsn_in = d.file("in/board.dsn", fx.dsn_text);

    // 1. Live repro: --autoroute --add-teardrops --checkpoint followed immediately by --resume.
    const std::string td_base_pcb = d.at("td_base/out.kicad_pcb");
    const CliRun td_base = run_cli_capture({"--input", dsn_in, "--output", d.at("td_base/out.ses"), "--pcb-in", pcb_in,
                                            "--pcb-out", td_base_pcb, "--autoroute", "--add-teardrops",
                                            "--threads", "1"});
    INFO(td_base.err);
    REQUIRE(td_base.code == kExitOk);
    const std::string td_base_bytes = read_file(td_base_pcb);
    REQUIRE(td_base_bytes.find("(teardrop") != std::string::npos);

    const std::string td_ck_pcb = d.at("td_ck/out.kicad_pcb");
    const std::string td_ck_ses = d.at("td_ck/out.ses");
    const CliRun td_ck = run_cli_capture({"--input", dsn_in, "--output", td_ck_ses, "--pcb-in", pcb_in, "--pcb-out",
                                          td_ck_pcb, "--autoroute", "--add-teardrops", "--checkpoint",
                                          "--threads", "1"});
    INFO(td_ck.err);
    REQUIRE(td_ck.code == kExitOk);
    CHECK(read_file(td_ck_pcb) == td_base_bytes);

    // Immediate in-place resume must verify checkpoint_pcb_sha256 cleanly and produce identical bytes.
    const CliRun td_res = run_cli_capture({"--input", dsn_in, "--output", td_ck_ses, "--pcb-in", pcb_in, "--pcb-out",
                                           td_ck_pcb, "--autoroute", "--add-teardrops", "--resume",
                                           default_native_checkpoint_path(td_ck_pcb).string(), "--threads", "1"});
    INFO(td_res.err);
    REQUIRE(td_res.code == kExitOk);
    CHECK(read_file(td_ck_pcb) == td_base_bytes);

    // 2. --autoroute --repair-hygiene --checkpoint followed immediately by --resume.
    const std::string hy_base_pcb = d.at("hy_base/out.kicad_pcb");
    const CliRun hy_base = run_cli_capture({"--input", dsn_in, "--output", d.at("hy_base/out.ses"), "--pcb-in", pcb_in,
                                            "--pcb-out", hy_base_pcb, "--autoroute", "--repair-hygiene",
                                            "--threads", "1"});
    INFO(hy_base.err);
    REQUIRE(hy_base.code == kExitOk);
    const std::string hy_ck_pcb = d.at("hy_ck/out.kicad_pcb");
    const std::string hy_ck_ses = d.at("hy_ck/out.ses");
    const CliRun hy_ck = run_cli_capture({"--input", dsn_in, "--output", hy_ck_ses, "--pcb-in", pcb_in, "--pcb-out",
                                          hy_ck_pcb, "--autoroute", "--repair-hygiene", "--checkpoint",
                                          "--threads", "1"});
    INFO(hy_ck.err);
    REQUIRE(hy_ck.code == kExitOk);
    CHECK(read_file(hy_ck_pcb) == read_file(hy_base_pcb));
    const CliRun hy_res = run_cli_capture({"--input", dsn_in, "--output", hy_ck_ses, "--pcb-in", pcb_in, "--pcb-out",
                                           hy_ck_pcb, "--autoroute", "--repair-hygiene", "--resume",
                                           default_native_checkpoint_path(hy_ck_pcb).string(), "--threads", "1"});
    INFO(hy_res.err);
    REQUIRE(hy_res.code == kExitOk);
    CHECK(read_file(hy_ck_pcb) == read_file(hy_base_pcb));

    // 3. --widen-kept with existing copper must write identical bytes at checkpoint and final writeback.
    std::string wk_pcb = fx.pcb_text;
    const auto wk_ins = wk_pcb.rfind(")\n)");
    REQUIRE(wk_ins != std::string::npos);
    wk_pcb.insert(wk_ins + 1,
                  "\n\t(segment (start 5 24) (end 39 24) (width 0.2) (layer \"F.Cu\") (net 5))\n");
    std::string wk_dsn = fx.dsn_text;
    const auto wk_wiring = wk_dsn.find("(wiring)");
    REQUIRE(wk_wiring != std::string::npos);
    wk_dsn.replace(wk_wiring, 8,
                   "(wiring\n"
                   "    (wire (path F.Cu 200 5000 -24000 39000 -24000) (net SIG))\n"
                   "  )");
    const std::string wk_pcb_in = d.file("wk/board.kicad_pcb", wk_pcb);
    d.file("wk/board.kicad_pro", fx.pro_text);
    const std::string wk_dsn_in = d.file("wk/board.dsn", wk_dsn);
    const std::string wk_base_pcb = d.at("wk_base/out.kicad_pcb");
    const CliRun wk_base = run_cli_capture({"--input", wk_dsn_in, "--output", d.at("wk_base/out.ses"), "--pcb-in",
                                            wk_pcb_in, "--pcb-out", wk_base_pcb, "--autoroute", "--widen-kept",
                                            "SIG=350", "--threads", "1"});
    INFO(wk_base.err);
    REQUIRE(wk_base.code == kExitOk);
    const std::string wk_ck_pcb = d.at("wk_ck/out.kicad_pcb");
    const std::string wk_ck_ses = d.at("wk_ck/out.ses");
    const CliRun wk_ck = run_cli_capture({"--input", wk_dsn_in, "--output", wk_ck_ses, "--pcb-in", wk_pcb_in,
                                          "--pcb-out", wk_ck_pcb, "--autoroute", "--widen-kept", "SIG=350",
                                          "--checkpoint", "--threads", "1"});
    INFO(wk_ck.err);
    REQUIRE(wk_ck.code == kExitOk);
    CHECK(read_file(wk_ck_pcb) == read_file(wk_base_pcb));
    CHECK(read_file(wk_ck_pcb).find("(width 0.35)") != std::string::npos);
    const CliRun wk_res = run_cli_capture({"--input", wk_dsn_in, "--output", wk_ck_ses, "--pcb-in", wk_pcb_in,
                                           "--pcb-out", wk_ck_pcb, "--autoroute", "--widen-kept", "SIG=350",
                                           "--resume", default_native_checkpoint_path(wk_ck_pcb).string(),
                                           "--threads", "1"});
    INFO(wk_res.err);
    REQUIRE(wk_res.code == kExitOk);
    CHECK(read_file(wk_ck_pcb) == read_file(wk_base_pcb));

    // 4. Starved-thermal pad override ((zone_connect 2)) must match between checkpoint and final writeback.
    const std::string ov_pcb =
        "(kicad_pcb\n"
        "\t(version 20240108)\n"
        "\t(generator \"pcbnew\")\n"
        "\t(general (thickness 1.6))\n"
        "\t(layers\n"
        "\t\t(0 \"F.Cu\" signal)\n"
        "\t\t(4 \"In1.Cu\" signal)\n"
        "\t\t(6 \"In2.Cu\" signal)\n"
        "\t\t(2 \"B.Cu\" signal)\n"
        "\t\t(44 \"Edge.Cuts\" user)\n"
        "\t)\n"
        "\t(net 0 \"\")\n"
        "\t(net 1 \"GND\")\n"
        "\t(net 2 \"+3V3\")\n"
        "\t(net 3 \"SIG1\")\n"
        "\t(net 4 \"SIG2\")\n"
        "\t(net 5 \"SIG3\")\n"
        "\t(gr_rect (start 0 0) (end 30 20) (stroke (width 0.1) (type solid)) (fill none) (layer \"Edge.Cuts\"))\n"
        "\t(footprint \"Test:Header\" (layer \"F.Cu\") (at 15 10)\n"
        "\t\t(property \"Reference\" \"J3\" (at 0 0 0) (layer \"F.SilkS\"))\n"
        "\t\t(pad \"35\" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers \"*.Cu\") (net 2 \"+3V3\"))\n"
        "\t\t(pad \"33\" thru_hole circle (at -1.8 0) (size 1.6 1.6) (drill 0.8) (layers \"*.Cu\") (net 3 \"SIG1\"))\n"
        "\t\t(pad \"37\" thru_hole circle (at 1.8 0) (size 1.6 1.6) (drill 0.8) (layers \"*.Cu\") (net 4 \"SIG2\"))\n"
        "\t\t(pad \"36\" thru_hole circle (at 0 -1.8) (size 1.6 1.6) (drill 0.8) (layers \"*.Cu\") (net 5 \"SIG3\"))\n"
        "\t)\n"
        "\t(footprint \"Test:P\" (layer \"F.Cu\") (at 5 10)\n"
        "\t\t(property \"Reference\" \"P1\" (at 0 0 0) (layer \"F.SilkS\"))\n"
        "\t\t(pad \"1\" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers \"*.Cu\") (net 2 \"+3V3\"))\n"
        "\t)\n"
        "\t(footprint \"Test:G\" (layer \"F.Cu\") (at 5 5)\n"
        "\t\t(property \"Reference\" \"G1\" (at 0 0 0) (layer \"F.SilkS\"))\n"
        "\t\t(pad \"1\" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers \"*.Cu\") (net 1 \"GND\"))\n"
        "\t)\n"
        "\t(footprint \"Test:G\" (layer \"F.Cu\") (at 25 5)\n"
        "\t\t(property \"Reference\" \"G2\" (at 0 0 0) (layer \"F.SilkS\"))\n"
        "\t\t(pad \"1\" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers \"*.Cu\") (net 1 \"GND\"))\n"
        "\t)\n"
        "\t(embedded_fonts no)\n"
        ")\n";
    const std::string ov_dsn =
        "(pcb ov_board.dsn\n"
        "  (parser (string_quote \") (space_in_quoted_tokens on) (host_cad \"KiCad\") (host_version \"10.0.9\"))\n"
        "  (resolution um 10)\n"
        "  (unit um)\n"
        "  (structure\n"
        "    (layer F.Cu (type signal))\n"
        "    (layer In1.Cu (type signal))\n"
        "    (layer In2.Cu (type signal))\n"
        "    (layer B.Cu (type signal))\n"
        "    (boundary (path pcb 0 0 0 30000 0 30000 -20000 0 -20000 0 0))\n"
        "    (via \"Via[0-3]_600:300_um\")\n"
        "    (rule (width 200) (clearance 200))\n"
        "  )\n"
        "  (placement\n"
        "    (component Test:Header (place J3 15000 -10000 front 0))\n"
        "    (component Test:P (place P1 5000 -10000 front 0))\n"
        "    (component Test:G (place G1 5000 -5000 front 0) (place G2 25000 -5000 front 0))\n"
        "  )\n"
        "  (library\n"
        "    (image Test:Header\n"
        "      (pin Round[A]Pad_1600_um 35 0 0)\n"
        "      (pin Round[A]Pad_1600_um 33 -1800 0)\n"
        "      (pin Round[A]Pad_1600_um 37 1800 0)\n"
        "      (pin Round[A]Pad_1600_um 36 0 1800)\n"
        "    )\n"
        "    (image Test:P (pin Round[A]Pad_1600_um 1 0 0))\n"
        "    (image Test:G (pin Round[A]Pad_1600_um 1 0 0))\n"
        "    (padstack Round[A]Pad_1600_um\n"
        "      (shape (circle F.Cu 1600))\n"
        "      (shape (circle In1.Cu 1600))\n"
        "      (shape (circle In2.Cu 1600))\n"
        "      (shape (circle B.Cu 1600))\n"
        "      (attach off)\n"
        "    )\n"
        "    (padstack \"Via[0-3]_600:300_um\"\n"
        "      (shape (circle F.Cu 600))\n"
        "      (shape (circle In1.Cu 600))\n"
        "      (shape (circle In2.Cu 600))\n"
        "      (shape (circle B.Cu 600))\n"
        "      (attach off)\n"
        "    )\n"
        "  )\n"
        "  (network\n"
        "    (net GND (pins G1-1 G2-1))\n"
        "    (net +3V3 (pins J3-35 P1-1))\n"
        "    (net SIG1 (pins J3-33))\n"
        "    (net SIG2 (pins J3-37))\n"
        "    (net SIG3 (pins J3-36))\n"
        "    (class kicad_default \"\" GND +3V3 SIG1 SIG2 SIG3 (circuit (use_via \"Via[0-3]_600:300_um\")) (rule (width 200) (clearance 200)))\n"
        "  )\n"
        ")\n";
    const std::string ov_pcb_in = d.file("ov/board.kicad_pcb", ov_pcb);
    const std::string ov_dsn_in = d.file("ov/board.dsn", ov_dsn);
    const std::string ov_plan = d.file(
        "ov/route.plan.json",
        "{\"schema_version\": 1, \"name\": \"ov-route\", \"stages\": [{\"id\": \"rt\", \"stage\": \"route\"}]}\n");
    const std::string ov_base_pcb = d.at("ov_base/out.kicad_pcb");
    // Planned thermal-relief plane pads remain unverified without a KiCad refill stage (item 578),
    // so the route-only plan exits incomplete while still writing the solid pad override and
    // keeping byte-identical output across checkpoint and resume.
    const CliRun ov_base = run_cli_capture({"--input", ov_dsn_in, "--output", d.at("ov_base/out.ses"), "--pcb-in",
                                            ov_pcb_in, "--pcb-out", ov_base_pcb, "--plan", ov_plan, "--plane",
                                            "GND:In1.Cu", "--plane", "+3V3:In2.Cu", "--threads", "1"});
    INFO(ov_base.err);
    REQUIRE(ov_base.code == kExitPartial);
    const std::string ov_base_bytes = read_file(ov_base_pcb);
    REQUIRE(ov_base_bytes.find("(zone_connect 2)") != std::string::npos);

    const std::string ov_ck_pcb = d.at("ov_ck/out.kicad_pcb");
    const std::string ov_ck_ses = d.at("ov_ck/out.ses");
    const CliRun ov_ck = run_cli_capture({"--input", ov_dsn_in, "--output", ov_ck_ses, "--pcb-in", ov_pcb_in,
                                          "--pcb-out", ov_ck_pcb, "--plan", ov_plan, "--plane", "GND:In1.Cu",
                                          "--plane", "+3V3:In2.Cu", "--checkpoint", "--threads", "1"});
    INFO(ov_ck.err);
    REQUIRE(ov_ck.code == kExitPartial);
    CHECK(read_file(ov_ck_pcb) == ov_base_bytes);
    const CliRun ov_res = run_cli_capture({"--input", ov_dsn_in, "--output", ov_ck_ses, "--pcb-in", ov_pcb_in,
                                           "--pcb-out", ov_ck_pcb, "--plan", ov_plan, "--plane", "GND:In1.Cu",
                                           "--plane", "+3V3:In2.Cu", "--resume",
                                           default_native_checkpoint_path(ov_ck_pcb).string(), "--threads", "1"});
    INFO(ov_res.err);
    REQUIRE(ov_res.code == kExitPartial);
    CHECK(read_file(ov_ck_pcb) == ov_base_bytes);

    // 5. Unit test update_native_checkpoint_pcb_sha256 error and success paths.
    std::string uerr;
    CHECK_FALSE(update_native_checkpoint_pcb_sha256(fs::path{}, "bytes", uerr));
    CHECK_THAT(uerr, ContainsSubstring("empty"));
    CHECK_FALSE(update_native_checkpoint_pcb_sha256(d.path / "missing.checkpoint.json", "bytes", uerr));
    CHECK_THAT(uerr, ContainsSubstring("Cannot read"));
    const std::string no_key = d.file("err/no_key.json", "{\n  \"schema_version\": 1\n}\n");
    CHECK_FALSE(update_native_checkpoint_pcb_sha256(no_key, "bytes", uerr));
    CHECK_THAT(uerr, ContainsSubstring("missing checkpoint_pcb_sha256"));
    const std::string bad_hex = d.file("err/bad_hex.json", "{\n  \"checkpoint_pcb_sha256\": \"not-hex\"\n}\n");
    CHECK_FALSE(update_native_checkpoint_pcb_sha256(bad_hex, "bytes", uerr));
    CHECK_THAT(uerr, ContainsSubstring("invalid checkpoint_pcb_sha256"));
}

TEST_CASE("native checkpoint rejects decoupling_loops reserve_before_routing",
          "[native_checkpoint][item369][cli]") {
    TempDir d;
    const NativeFixture fx = make_native_fixture();
    const std::string pcb_in = d.file("in/board.kicad_pcb", fx.pcb_text);
    d.file("in/board.kicad_pro", fx.pro_text);
    const std::string dsn_in = d.file("in/board.dsn", fx.dsn_text);

    const std::string dl_plan =
        "{\n"
        "  \"schema_version\": 1,\n"
        "  \"name\": \"bypass-reserve-guard\",\n"
        "  \"decoupling_loops\": [\n"
        "    {\"name\": \"u1_j1\", \"ic_supply_pin\": \"U1:1\", \"cap_supply_pad\": \"J1:1\", "
        "\"cap_return_pad\": \"J2:1\", \"ic_return_pin\": \"U2:1\", \"max_loop_mm\": 50.0, "
        "\"reserve_before_routing\": true}\n"
        "  ],\n"
        "  \"stages\": [\n"
        "    {\"id\": \"rt\", \"stage\": \"route\", \"params\": {\"max_iterations\": 4}}\n"
        "  ]\n"
        "}\n";
    const std::string plan_path = d.file("in/dl.plan.json", dl_plan);

    // 1. CLI --checkpoint must be rejected and must not write a checkpoint JSON file.
    const std::string out_pcb = d.at("ck/out.kicad_pcb");
    const CliRun ck_run = run_cli_capture({"--input", dsn_in, "--output", d.at("ck/out.ses"), "--pcb-in", pcb_in,
                                           "--pcb-out", out_pcb, "--plan", plan_path, "--checkpoint", "--threads", "1"});
    CHECK(ck_run.code == kExitUsage);
    CHECK_THAT(ck_run.err, ContainsSubstring("reserve_before_routing cannot run with a checkpoint."));
    CHECK_FALSE(fs::exists(default_native_checkpoint_path(out_pcb)));

    // 2. CLI --resume must also be rejected cleanly.
    const std::string dummy_ckpt = d.file("dummy.checkpoint.json", "{}");
    const CliRun res_run = run_cli_capture({"--input", dsn_in, "--output", d.at("res/out.ses"), "--pcb-in", pcb_in,
                                            "--pcb-out", d.at("res/out.kicad_pcb"), "--plan", plan_path, "--resume",
                                            dummy_ckpt, "--threads", "1"});
    CHECK(res_run.code == kExitUsage);
    CHECK_THAT(res_run.err, ContainsSubstring("reserve_before_routing cannot run with a checkpoint."));

    // 3. Direct RoutingPlanRunner check with NativePlanCheckpointConfig attached.
    const Board board = read_dsn(fx.dsn_text);
    const PlanParseResult parsed = parse_routing_plan_json(dl_plan);
    REQUIRE(parsed.ok);
    NativePlanCheckpointConfig cfg;
    cfg.write_checkpoints = true;
    RoutingPlanRunnerOptions runner_opt;
    runner_opt.base_options.threads = 1;
    runner_opt.checkpoint = &cfg;
    RoutingPlanRunner runner(runner_opt);
    const PlanExecutionReport rep = runner.run(board, parsed.plan);
    CHECK_FALSE(rep.ok);
    REQUIRE_FALSE(rep.validation_errors.empty());
    bool found_err = false;
    for (const auto& ve : rep.validation_errors) {
        if (ve.message.find("reserve_before_routing cannot run with a checkpoint.") != std::string::npos) {
            found_err = true;
        }
    }
    CHECK(found_err);
}

TEST_CASE("Native checkpoints distinguish effective layer directions and costs", "[native_checkpoint][item909]") {
    const NativeCheckpointOptionContext context{};
    RouterOptions opt;
    const auto baseline = build_native_checkpoint_options_json(opt, context);
    CHECK(baseline.find("router_profile") == std::string::npos);
    opt.router_profile = LayerDirectionProfile::project(R"({"via_weight":2,"directions":{"F.Cu":"V"}})");
    const auto vertical = build_native_checkpoint_options_json(opt, context);
    CHECK_THAT(vertical, ContainsSubstring(opt.router_profile->json()));
    opt.router_profile->set_direction("F.Cu=45");
    CHECK(build_native_checkpoint_options_json(opt, context) != vertical);
}
