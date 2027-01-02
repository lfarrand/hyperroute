// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/project_view_only.hpp"
#include "kr/studio_post_stage.hpp"
#include "kr/gui_xray_view.hpp"
#include "kr/placement_io.hpp"
#include "kr/placement_compare.hpp"
#include "kr/cli.hpp"
#include "kr/semantic_merge_driver.hpp"
#include "ci_card.hpp"
#include "kr/capacitor_aging_audit.hpp"
#include "cli_route.hpp"
#include "kr/estimate.hpp"
#include "kr/job_spec.hpp"
#include "kr/native_board_model.hpp"
#include "kr/layer_stack_advisor.hpp"
#include "kr/cut_capacity.hpp"
#include "kr/land_pattern_audit.hpp"
#include "kr/worker_protocol.hpp"
#include "kr/ai_route_trace.hpp"
#include "kr/ai_routing_guidance.hpp"
#include "kr/conflict_path_preview.hpp"
#include "kr/conflict_replay.hpp"
#include "kr/approved_floorplan.hpp"

#include <algorithm>
#include <cctype>
#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <set>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <initializer_list>
#include <iostream>
#include <locale>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <unordered_map>

#include "kr/audit_report.hpp"
#include "kr/finding_order.hpp"
#include "kr/bypass_reserve.hpp"
#include "kr/ai_npu.hpp"
#include "kr/gpu_capability.hpp"
#include "kr/bus_guidance.hpp"
#include "kr/bus_router.hpp"
#include "kr/checkpoint.hpp"
#include "kr/cross_format.hpp"
#include "kr/hyp_export.hpp"
#include "kr/current_infer.hpp"
#include "kr/current_sizing.hpp"
#include "kr/dru_rules.hpp"
#include "kr/diff_channel_audit.hpp"
#include "kr/diff_pair_inspector.hpp"
#include "kr/cascaded_tdr_correlator.hpp"
#include "kr/diff_pair_tuner.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/em3d_contract.hpp"
#include "kr/em3d_regime.hpp"
#include "kr/fab_price_tier.hpp"
#include "kr/footprint_gen.hpp"
#include "kr/fdtd_discontinuity_extract.hpp"
#include "kr/package_3d.hpp"
#include "kr/gerber_netlist_cert.hpp"
#include "kr/gerber_reader.hpp"
#include "aperture_check.hpp"
#include "kr/floorplan_check.hpp"
#include "kr/input_referee.hpp"
#include "kr/interval_verify.hpp"
#include "kr/gui_thermal_figure.hpp"
#include "kr/thermal_dc.hpp"
#include "dc_cases.hpp"
#include "kr/vmin_signoff.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/circuit_json_io.hpp"
#include "kr/hr_format.hpp"
#include "kr/schematic_writer.hpp"
#include "kr/schematic_lint.hpp"
#include "kr/text_collision_audit.hpp"
#include "kr/kicad_rule_support.hpp"
#include "kr/length_match.hpp"
#include "kr/live_view.hpp"
#include "kr/cli_tui.hpp"
#include "scene_export.hpp"
#include "kr/part_data.hpp"
#include "kr/pex_extract.hpp"
#include "kr/spice_sim.hpp"
#include "kr/part_heights.hpp"
#include "kr/pin_assignment.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/placement_reuse.hpp"
#include "kr/operating_power.hpp"
#include "kr/power_planes.hpp"
#include "kr/zone_refiller.hpp"
#include "kr/dual_limit_drc.hpp"
#include "kr/layout_checks.hpp"
#include "kr/router.hpp"
#include "kr/router_session_daemon.hpp"
#include "router_surface.hpp"
#include "kr/portfolio_pareto.hpp"
#include "kr/variant_portfolio.hpp"
#include "kr/routing_plan.hpp"
#include "kr/ses_reader.hpp"
#include "kr/ses_writer.hpp"
#include "kr/ses_import_compat.hpp"
#include "kr/sexpr.hpp"
#include "kr/swap_contract.hpp"
#include "kr/swap_change_record.hpp"
#include "kr/diagnose_opens.hpp"
#include "kr/unrouted_explain.hpp"
#include "kr/version.hpp"
#include "kr/via_spans.hpp"
#include "kr/wave_replay.hpp"
#include "kr/widen_kept.hpp"
#include "board_shapes.hpp"
#include "complete_route.hpp"
#include "doctor.hpp"
#include "existing.hpp"
#include "file_set.hpp"
#include "gui_runner.hpp"
#include "name_hint.hpp"
#include "native_checkpoint.hpp"
#include "native_plan.hpp"
#include "obstacles.hpp"
#include "page_alloc.hpp"
#include "pour_cost.hpp"
#include "preflight.hpp"
#include "route_quality.hpp"
#include "strict_json.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace fs = std::filesystem;

namespace kr {

namespace detail {
std::string em_cutout_html(std::string_view json);
}

namespace {

const char* kUsage = "hyperroute " KR_VERSION R"( - HyperRoute: hyper-accelerated heterogeneous routing for KiCad
(CPU backend; reads a Specctra DSN, writes a Specctra session)

Quick start:
  hyperroute --doctor
  hyperroute --input board.dsn --output board.ses
  hyperroute --pcb-in board.kicad_pcb --audit-board

Usage:
  hyperroute session [idle_timeout_ms]
  hyperroute merge-driver --base A --ours B --theirs C --out FILE [--report JSON] [--threads N]
    [--companion-base A2 --companion-ours B2 --companion-theirs C2 --companion-out FILE2]
    [--merge-project FILE.kicad_pro]
    Check the merge with KiCad 10.0.9. Exit 1 for a conflict or 2 for an incomplete check.
)" R"(  hyperroute ci-card --card-base A --card-head B --card-out DIR [--card-repo REPO] [--threads N]
    Compare local directories A and B. With --card-repo, use local Git revisions.
    Read ci-card.json in each root. Write a private review to a new directory.
    Exit 0 for clean, 1 for regressed or 2 for incomplete.
  hyperroute --prompt TEXT [--prompt-out DIR] [--prompt-edit DIR]
  hyperroute --doctor[=json]
  hyperroute --sim-triage BOARD.kicad_pcb [text|json|html] < request.json
  hyperroute --pcb-in BOARD.kicad_pcb --sim-triage REQUEST.json [text|json|html]
  hyperroute tui [PID=PROGRESS_FILE ...]
  hyperroute --live-replay FILE
  hyperroute --live-board FILE.kicad_pcb [--live-port N]
  hyperroute --input board.dsn --output board.ses [options]
  hyperroute --srj-in problem.json --srj-out routed.json [--threads N]
  hyperroute --board-facts [--] FILE
  hyperroute --list-diff-pairs [--] FILE
  hyperroute --input board.dsn --query-point NET@X,Y,LAYER
  hyperroute --input board.dsn --query-via-sites NET@X,Y,R [--grid-um N]
             Read only. Use DSN coordinates in micrometres. JSON goes to standard output.
             The via grid starts at X,Y. The default pitch is 100 um. R can be up to 500 steps.
  hyperroute --input board.dsn [--without-parts REFS] [--without-dnp --pcb-in board.kicad_pcb]
             [--report out.json]
  hyperroute --input board.kicad_pcb --inspect-diff-pair NAME [--report out.json]
  hyperroute --input board.kicad_pcb --inspect-channel SPEC [--plan plan.json] [--report out.json]
  hyperroute --certify-gerber-netlist MANIFEST
  hyperroute --inspect-gerber PATH [--report out.json]
  hyperroute --inspect-gerber DIR --check-apertures BOARD.kicad_pcb
  hyperroute --gen-footprint SPEC [--package-3d] [--ipc-density least|nominal|most] --output out.kicad_mod [--report out.json]
  hyperroute --inspect-gerber PATH --inspect-gerber-html FILE.html [--gerber-audit FILE.json]
  hyperroute --input board.kicad_pcb (--tune-diff-pair NAME | --pin-swap REF:PAD,PAD)
             [--output new.kicad_pcb] [--report out.json]
  hyperroute --input board.kicad_pcb --swap-contract contract.json --swap-permutation moves.json
             [--swap-change-record change.json [--output swapped.kicad_pcb]] [--report out.json]
  hyperroute --input board.kicad_pcb --swap-contract contract.json --swap-channels
             [--swap-permutation moves.json] [--output new.kicad_pcb] [--report out.json]
  hyperroute --input board.kicad_pcb --swap-contract contract.json --swap-bus-pins GROUP
             [--threads N] [--swap-change-record change.json] [--output new.kicad_pcb] [--report out.json]
  hyperroute --input board.kicad_pcb --swap-contract contract.json --swap-pairs GROUP
             [--swap-permutation moves.json] [--swap-change-record change.json]
             [--output new.kicad_pcb] [--report out.json]
  hyperroute --input board.kicad_pcb (--apply-swap-record change.json | --revert-swap-record change.json)
             --output new.kicad_pcb [--report out.json]
  hyperroute --input board.kicad_pcb --compare-schematic-netlist netlist.net [--report out.json]
  hyperroute --input board.kicad_pcb (--preflight | --infer-currents | --part-data CACHE) [--report out.json]
  hyperroute --match-lengths board.kicad_pcb [--output tuned.kicad_pcb] [--time-matching]
             [--length-group SPEC]... [--length-report out.json]
  hyperroute --pcb-in board.kicad_pcb --audit-board [--pcb-out out.kicad_pcb] [--add-teardrops]
             [--repair-hygiene] [--assembler-profile NAME] [--max-drill-mm N] [--return-via-mm N]
             [--return-cap-mhz N] [--return-cap-max-ohm N] [--solder-heat-near-mm N]
             [--hole-head-clear-mm N] [--converter-input-cap-mm N] [--max-parallel SPEC]...
             [--audit-json out.json] [--report-html out.html] [--finding-page N=page.svg]...
  hyperroute --pcb-in after.kicad_pcb --verify-against-input before.kicad_pcb [--eco-in eco.json]
             [--report out.json]
  hyperroute --pcb-in board.kicad_pcb --floorplan-svg out.svg [--floorplan fp.json] [--report regions.json]
  hyperroute --pcb-in board.kicad_pcb --floorplan-out out.json [--floorplan fp.json] [--floorplan-svg out.svg]
             [--report regions.json]
  hyperroute --pcb-in board.kicad_pcb --check-floorplan fp.json [--report out.json]
  hyperroute --explain-rule board.kicad_pcb clearance|track_width LAYER kind:ID [kind:ID]
  hyperroute --pcb-in board.kicad_pcb --dft-coverage plan.json [--audit-json audit.json] [--report-html audit.html]
  hyperroute --pcb-in board.kicad_pcb --test-access fixture.json [--audit-json audit.json] [--report-html audit.html]
  hyperroute --pcb-in board.kicad_pcb --check-heights heights.json
  hyperroute --pcb-in board.kicad_pcb --place missing|all [--place-only] [--place-heights heights.json]
             [--place-weights MODE] [--place-decoupling on|off] [--place-seed N]
             [--place-gap-um N] [--place-grid-um N] [--placer-fast-legalize]
             [--layout-templates templates.json]
             [--floorplan fp.json] [--place-rounds N] [--bypass-loops loops.json]
             [--pcb-out out.kicad_pcb] [--place-report out.json]
  hyperroute --pcb-in new.kicad_pcb --reuse-layout old.kicad_pcb [--reuse-variant keep|pull|ignore]
             [--floorplan fp.json] [--pcb-out out.kicad_pcb] [--place-report delta.json]
  hyperroute --spice test.cir [--spice-schematic root.kicad_sch] [--spice-pex board.spice]
             [--spice-engine native|ngspice|xyce] [--report out.json] [--report-html out.html]
  hyperroute --pcb-in board.kicad_pcb --fdtd-extract spec.json --output out.s2p
  hyperroute --pcb-in board.kicad_pcb --em-cutout request.json [--report cutout.json]
             [--report-html cutout.html]
  hyperroute --pcb-in board.kicad_pcb --extract-pex out.spice [--pex-fmax-mhz N]
             [--pex-nets LIST]... [--pex-reduce-r-ohm N] [--pex-reduce-tau-ps N]
             [--pex-no-coupling] [--report manifest.json]
  hyperroute --save-plan plan.json [options]
  hyperroute --input board.dsn --output board.ses [--autoroute | --plan plan.json] [--plan-report out.json]
  hyperroute --pcb-in board.kicad_pcb --pcb-out routed.kicad_pcb [--output board.ses] [--autoroute]
  hyperroute --input board.{kicad_pcb,dsn,PcbDoc,PrjPcb,brd,gbrjob} --cross-format-report out.json
             [--input-supplement file] [--truth-manifest expected_truth.json] [--output board.ses]
  hyperroute --input board.ses --check-ses-target altium|allegro [--report out.json]
  hyperroute --lint-schematic FILE.kicad_sch
  hyperroute --preflight-schematic-plan FILE.json [--sch-out FILE.kicad_sch]
  hyperroute --text-collisions FILE [--report out.json]
  hyperroute --sch-create spec.json --sch-out out_dir [--report out.json]
  hyperroute --sch-in root.kicad_sch --sch-edit edit.json [--sch-out out_path] [--report out.json]
  hyperroute --sch-in root.kicad_sch --pcb-in board.kicad_pcb --sch-sync forward|backward
             [--pcb-out synced.kicad_pcb] [--sch-out out_dir] [--report sync.json]

Options:
  --placement-trial N    limit trial searches to N expansions and print counts only
  --grid-um N            routing grid pitch in micrometres (default: automatic)
  --edge-clearance-um N  copper to board-edge clearance (default 500)
  --min-clearance-um N   board-wide minimum clearance floor (default 0)
  --clamp-net-class-min  raise low net class values to the board minimums (default off)
  --hole-clearance-um N  via drill to other-net copper (default 250)
  --hole-to-hole-um N    via drill to drill (default 250)
  --hole-to-hole-other-net-um N
                         via drill to drill of different nets, if larger (default: no difference)
  --clearance-margin-um N  safety margin added to clearance rules against pads, keepouts, pours,
                         existing copper, the edge and holes (default 10)
  --routed-margin-um N   margin between routed tracks and vias of different nets, instead of
                         --clearance-margin-um (default 1; capped at it)
  --neckdown-um N        let wide nets narrow to the thinnest class width within N of pads
                         they can't otherwise reach (default 1000, 0 = off)
  --max-iterations N     negotiation passes (default 20; 40 with --no-wide-batch)
  --self-check           Compare the cached routing data with a new calculation. Report failures.
  --yield-stop-exp N     With --no-wide-batch, limit expansions per conflict removed.
                         The default is 40000000. Use 0 to disable this stop.
  --via-span SPEC        Add FROM:TO:KIND[:DIAMETER_UM:DRILL_UM]. Repeat for each layer pair.
                         Use through, blind, buried or micro. This enables --allow-partial-vias.
  --protect-nets LIST    Keep the copper on these nets. Use comma-separated patterns or @FILE.
  --normalize-existing   With --pcb-in, align wire ends and split T-junctions before routing.
  --edge-pad-windows     Permit local track access to edge pads on the same net and layer.
  --stall-iterations N   stop after N passes without progress (default 6, 0 = never)
  --via-cost N           via cost in grid steps (default: automatic)
  --time-limit-s N       Limit the job to N seconds across all phases (default: unlimited).
  --skip-net NAME        don't route this net (repeatable), e.g. one a copper pour connects
  --class-width-um C=N   every net of net class C is at least N wide (repeatable; * ? wildcards);
                         a rule the DSN can't carry, e.g. a KiCad custom track_width rule
  --class-clearance-um C=N  every net of class C keeps at least N clearance (repeatable), e.g.
                         a KiCad custom high-voltage clearance rule
  --net-width-um NET=N, --net-clearance-um NET=N  the same for single nets (repeatable)
  --widen-kept NET=UM    widen kept and routed segments on NET up to UM micrometres without
                         rerouting or moving endpoints (repeatable)
  --plane-fanout-um N    for a skipped net with a pour (DSN plane), give each pad not on a pour
                         layer a stub and via into the pour within N (default 3000, 0 = off)
  --protect-outer-power-layers
                         protect outer power layers as well as inner power layers
  --auto-planes          auto-detect power/GND rails (4+ layer inner whole/split/local planes,
                         and safe island-verified 2-layer B.Cu GND pours; default off)
  --power-stage-pours    Synthesize priority-nested switching power-stage polygon bridges
                         (SW, VIN, VOUT, GND) and linked parallel output zones (default off).
  --plane SPEC           explicit plane assignment NET:LAYER (repeatable or comma-separated,
                         e.g. GND:In1.Cu,+3V3:In2.Cu,+5V:In2.Cu); overrides --auto-planes
  --plane-share UM       hierarchical 3-level leader/follower plane-via sharing radius in
                         micrometres (default 0 = dedicated via per pad)
  --relax-thermal-gap    try a smaller gap at full spoke width on outer pads first
  --current-plane LAYER  assume a continuous plane next to a trace for current sizing (repeatable)
  --plane-solid-nets NAMES  comma-separated (or @FILE, repeatable) net names emitted with solid
                         pad connections (connect_pads yes) instead of thermal relief spokes
  --net-current SPEC     declare continuous current for a net (repeatable, e.g. +5V:3.0A or
                         +12V:5.0A@20C; uses IPC-2152 per-layer copper thickness sizing)
  --currents-file FILE   JSON file mapping nets/connections to currents and optional temperature
                         rise or ambient overrides
  --temp-rise-c N        default allowed IPC-2152 copper temperature rise in C (default 10)
  --stitch-spacing-mm N  deterministic plane stitching via grid spacing in mm bridging same-net
                         plane layers plus ground return vias beside signal vias (default 0 = off,
                         or 0.5..1000)
  --auto-stitch          automatic ground stitching pitch (2-5 mm from board size) avoiding
                         foreign copper pours (default off)
  --power-width-fallback retry incomplete wide power nets at netclass width, keep the better
                         result, and report nets left narrow (default off)
  --obstacle-zones       treat pre-existing foreign copper pour zones as explicit hard copper
                         obstacles so signal tracks never slice through kept zones (default off)
  --save-hr FILE         convert --pcb-in to FILE.hr without routing
  --circuit-json-in FILE   Import offline Circuit JSON to --pcb-out FILE.kicad_pcb. See --report or stdout.
  --circuit-json-out FILE  Export --pcb-in FILE.kicad_pcb to Circuit JSON. See --report or stdout.
  --export-hyp FILE      Export a checked .hyp file from a routed --pcb-in board. Review losses on stderr.
  --export-kicad FILE    export --pcb-in FILE.hr as a .kicad_pcb without routing
  --studio-render FILE   render a KiCad board to --output FILE.png or FILE.exr
  --camera NAME          Studio (default), Iso, Top, Bottom or HeroMacro
  --width N              image width in pixels (1..4096, default 1024)
  --height N             image height (1..4096, default 700, maximum 8388608 pixels)
  --tone-map NAME        Tone Map (agx, aces, default agx)
  --stage NAME           Tabletop (mat, bench, walnut, sweep, default mat)
  --denoise NAME         Denoise (off, local, oidn, default local)
  --png-bits NAME        PNG Bits (8, 16, default 8)
  --mask-color NAME      Solder Mask (green, black, white, blue, red, purple, default green)
  --finish NAME          Surface Finish (ENIG, HASL, silver, OSP, default ENIG)
  --lighting NAME        Lighting (softbox, rim, overcast, default softbox)
  --emblem NAME          Mat Emblem (off, on, default off)
  --studio-device NAME   Render Device (auto, cpu, default auto)
  --focal-mm N           Focal Length in mm (35..105, default 65)
  --f-stop N             F-Stop (1.8..16, default 8)
  --orbit-yaw N          Orbit Yaw in degrees (-360..360, default 0)
  --orbit-pitch N        Orbit Pitch in degrees (-180..180, default 0)
  --studio-zoom N        Zoom after camera fit (0.25..12, default 1)
  --pan-x N              Horizontal Pan in frame widths (-2..2, default 0)
  --pan-y N              Vertical Pan in frame heights (-2..2, default 0)
  --focus-x N            Focus X from the left with --focus-y (0..1, default off)
  --focus-y N            Focus Y from the top with --focus-x (0..1, default off)
  --focus-mm N           Focus Distance in mm (0..1000000, default 0)
  --spp N                samples per pixel (1..256, default 32)
  --view-only            permit only read-only inspection on standard output
  --inspect-hr FILE      verify an entire .hr file and print JSON counts
  --copper-layers N      Edit a copy of --pcb-in. Give an even count from 2 to 32 and a new --pcb-out.
  --try-layers LIST      Test approved counts such as 2,4,6 on copies of --pcb-in. Print the first pass.
  --layer-profiles DIR   Read approved N.stackup files here. Default is the input board directory.
  --pcb-in FILE          optional native .hr or .kicad_pcb input for stackup copper-thickness reporting
                         and lossless zone/track/via write-back with --pcb-out
  --pcb-out FILE         write a lossless native .hr or .kicad_pcb (or import --circuit-json-in to KiCad) containing all
                         generated power-plane zones plus routed tracks and vias
  --verify-against-input FILE  Compare a native board against reference input FILE. Use with
                         --pcb-in (read-only) or before --pcb-out write-back.
  --eco-in FILE          Read authorized pin or equal-part swaps from ECO JSON FILE for
                         --verify-against-input.
  --no-verify-against-input  Skip the automatic input board check before --pcb-out write-back
                         in --autoroute and --plan.
)" R"(  --audit-board          run read-only whole-board stackup impedance, SI, hygiene, fab-drill, and
                         decoupling audit on --pcb-in (standalone or post-route) and print verdict
  --audit-json FILE      write deterministic schema_version=1 unified audit JSON (implies --audit-board)
  --position-csv FILE    check a KiCad position CSV against the selected assembly
  --position-profile SPEC  units,side,origin,bottom-x,smd,through-hole,dnp (see README)
  --explain-rule BOARD ...  read-only clearance or track_width precedence trace (put first; see README)
  --dft-coverage FILE    report probe access, boundary scan and assembly fault evidence for a JSON plan
  --test-access FILE     report physical probe access per net with a JSON fixture ({} selects the default)
  --tool-access FILE     check vertical tool access for one side of the assembly
  --regulator-feedback FILE  check fitted sense links, dividers and voltage limits
  --assembly-list        list the base assembly on the input board
  --assembly-variant NAME  select a named assembly instead of the base
  --assembly-bom FILE    compare the assembly with a KiCad schematic BOM CSV
  --bom-variant NAME     check the variant name of the BOM export
  --bom-revision REV     check the BOM revision against the board title block
  --bom-exclude-dnp      omit DNP parts from the two export sets
  --commutation-loops FILE  audit declared switching commutation loops from JSON (implies --audit-board)
  --emc-profile NAME     select EMC pre-compliance regulatory profile: fcc_part15_b (default),
                         fcc_part15_a, cispr32_b, cispr32_a, or cispr25 (implies --audit-board)
  --emc-config FILE      read EMC pre-compliance clock/switching frequencies, rise times, and I/O
                         connector inputs from JSON (implies --audit-board)
  --emc-json FILE        write standalone deterministic EMC pre-compliance JSON report (implies --audit-board)
  --emc-html FILE        write standalone offline HTML EMC pre-compliance report (implies --audit-board)
  --density-profile FILE  compare saved copper with JSON density limits (implies --audit-board)
  --net-bounds FILE      check the final copper against JSON net limits (implies --audit-board)
  --route-surface        check each front track against the other net (requires --insulation-domains and --pcb-in)
  --insulation-domains FILE  check JSON insulation records between voltage domains (implies --audit-board)
  --copper-overlap FILE  estimate parallel-plate capacitance between overlapping nets on different
                         layers from JSON roles and pair limits (implies --audit-board)
  --tdr-net FILE         inspect one routed xSignal with a TDR request. Use --pcb-in and
                         optional --xsignals. Write the profile to standard output as JSON.
  --xsignals FILE        load named xSignals, groups, and discovery specs from JSON for
                         --match-lengths or --audit-board (implies --audit-board with --pcb-in)
  --report-html FILE     write HTML for --spice, --dc-cases, --supply-order or an audit (otherwise implies --audit-board)
  --finding-page N=FILE  write one SVG page about finding N of the --pcb-in audit; N.M selects
                         joined finding M; repeat for more pages (implies --audit-board)
  --verify-intervals FILE  check tolerance ranges and copper currents in a JSON file and write JSON to stdout
  --dc-cases FILE        simulate loads and check optional current limits on --pcb-in (JSON to --report or stdout)
                         (exit 0 on success or 4 for a bad input or failed simulation)
  --supply-order FILE    check supply events on --pcb-in with optional protection checks from --plan
  --thermal-figure-out FILE  export a deterministic two-panel cool/hot thermal publication figure (.svg, .png, or .pdf) from --pcb-in
  --add-teardrops        apply clearance-verified native KiCad 8/9/10 teardrops gated by
                         ImprovementGate when writing --pcb-out (requires --pcb-in and --pcb-out)
)" R"(  --teardrop-operation VALUE  add, update or remove
  --teardrop-style VALUE  zone, arc or track
  --teardrop-sizing VALUE  ratio_clamped, percentage_of_diameter or absolute_dimension
  --teardrop-layer-scope VALUE  all_copper, outer_only, inner_only or explicit
  --teardrop-best-length-ratio VALUE  number
  --teardrop-max-length-mm VALUE  mm or a value with the mil suffix
  --teardrop-best-width-ratio VALUE  number
  --teardrop-max-width-mm VALUE  mm or a value with the mil suffix
  --teardrop-filter-ratio VALUE  number
  --teardrop-length-percent VALUE  number
  --teardrop-width-percent VALUE  number
  --teardrop-length-mm VALUE  mm or a value with the mil suffix
  --teardrop-width-mm VALUE  mm or a value with the mil suffix
  --teardrop-min-length-mm VALUE  mm or a value with the mil suffix
  --teardrop-min-width-mm VALUE  mm or a value with the mil suffix
  --teardrop-width-change-min-ratio VALUE  number
  --teardrop-min-clearance-um VALUE  clearance floor in um
  --teardrop-min-edge-clearance-um VALUE  clearance floor in um
  --teardrop-min-hole-clearance-um VALUE  clearance floor in um
  --teardrop-clearance-margin-um VALUE  clearance floor in um
  --teardrop-curved-edges VALUE  yes or no
  --teardrop-allow-two-segments VALUE  yes or no
  --teardrop-prefer-zone-connections VALUE  yes or no
  --teardrop-only-when-needed VALUE  yes or no
  --teardrop-td-onpadinzone VALUE  yes or no
  --teardrop-board-setup VALUE  yes or no
  --teardrop-adjust-to-fit VALUE  yes or no
  --teardrop-allow-asymmetric-fit VALUE  yes or no
  --teardrop-force-teardrops VALUE  yes or no
  --teardrop-enable-vias VALUE  yes or no
  --teardrop-enable-through-vias VALUE  yes or no
  --teardrop-enable-blind-buried-vias VALUE  yes or no
  --teardrop-enable-microvias VALUE  yes or no
  --teardrop-enable-pads VALUE  yes or no
  --teardrop-enable-pth-pads VALUE  yes or no
  --teardrop-enable-smd-pads VALUE  yes or no
  --teardrop-enable-round-oval-pads VALUE  yes or no
  --teardrop-enable-rect-custom-pads VALUE  yes or no
  --teardrop-enable-npth-testpoints VALUE  yes or no
  --teardrop-enable-t-junctions VALUE  yes or no
  --teardrop-enable-width-changes VALUE  yes or no
  --teardrop-skip-protected-high-speed VALUE  yes or no
  --teardrop-allow-on-high-speed VALUE  yes or no
  --teardrop-allowed-layers VALUE  names separated by semicolons
  --teardrop-net-allowlist VALUE  names separated by semicolons
  --teardrop-net-denylist VALUE  names separated by semicolons
  --teardrop-net-class-allowlist VALUE  names separated by semicolons
  --teardrop-footprint-allowlist VALUE  names separated by semicolons
  --teardrop-selected-uuids VALUE  UUIDs separated by semicolons
  --teardrop-differential-nets VALUE  names separated by semicolons
  --teardrop-length-matched-nets VALUE  names separated by semicolons
  --teardrop-delay-matched-nets VALUE  names separated by semicolons
  --teardrop-impedance-classes VALUE  names separated by semicolons
  --teardrop-region-bbox-um VALUE  x0:y0:x1:y1 in um
  --teardrop-curved-edge-steps VALUE  1 to 1024
)" R"(  --teardrop-options LIST  set comma-separated key=value pairs for --add-teardrops
  --repair-hygiene       apply safe deterministic hygiene repairs gated by ImprovementGate when
                         writing --pcb-out (requires --pcb-in and --pcb-out)
  --return-via-mm N      set the advisory return distance in mm (default 2.5, implies --audit-board)
  --return-cap-mhz N     set the frequency in MHz for stitching capacitor reactance (default 10, implies --audit-board)
  --return-cap-max-ohm N set the maximum stitching capacitor reactance in ohm (default 10, implies --audit-board)
  --plane-edge-h N       limit in height multiples H above the reference plane for fast signals near
                         a reference plane edge (default 3, 0 = no check, implies --audit-board)
  --board-edge-h N       limit in height multiples H above the reference plane for fast signals near
                         the board edge (default 3, 0 = no check, implies --audit-board)
  --assembler-profile NAME
                         check same-side package gaps (jlcpcb-smd, implies --audit-board)
  --solder-heat-near-mm N
                         minimum edge clearance in mm from small SMT parts to heavy thermal pads
                         (default 2.7, implies --audit-board)
  --hole-head-clear-mm N screw-head clearance radius in mm around mounting holes
                         (default auto-scaled by metric drill with M3=3.3, implies --audit-board)
  --cap-stress-mm N      maximum edge distance in mm from a two-pad chip capacitor to a break
                         line, screw hole or connector (default 5, 0 = off, implies --audit-board)
  --cap-stress-angle-deg N
                         minimum angle in degrees from parallel for capacitor stress findings
                         (default 45, 0..90; 0 = all angles; ignored for a cutting disc;
                         implies --audit-board)
  --cap-stress-min-size-mm N
                         smallest chip capacitor body length in mm to check (default 0 = all sizes;
                         implies --audit-board)
  --converter-input-cap-mm N
                         maximum copper path in mm from the input pin of a step-down converter to a
                         ceramic input capacitor (default 5, 0 = no check, implies --audit-board)
)" R"(  --via-stub-net-um NET=N    maximum via stub for this net in um (repeatable)
  --via-stub-class-um CLASS=N maximum via stub for this net class in um (repeatable)
  --backdrill-tolerance-um N  symmetric depth tolerance for back drills in um
  --passive-ratings      check passive part voltage, power and current ratings against stated margins
                         (implies --audit-board; use --part-data CACHE for qualified ratings)
  --passive-cap-margin N rated-to-working voltage margin factor for capacitors (assumed 2.0, >= 1.0;
                         implies --passive-ratings)
  --passive-res-margin N rated-to-operating power margin factor for resistors (assumed 2.0, >= 1.0;
                         implies --passive-ratings)
  --passive-ind-margin N rated-to-operating current margin factor for inductors (assumed 2.0, >= 1.0;
                         implies --passive-ratings)
  --aging-years N        Check nominal, Day-1 and Year-N rail limits. Use a positive integer.
                         Supply a hyperroute.aging.NET board property and a PDN target.
  --pdn-cavity SPEC      analyse NET=LOAD:VRM[:FMAX_MHZ[:RISE_NS:HOLD_NS:VMIN:VMAX]]
                         with Ref.Pin ports and --plan pdn_rails (implies --pdn-impedance)
  --pdn-impedance        report lumped-element supply rail impedance from 1 kHz to plane quarter-wave limit
                         (implies --audit-board; relative comparison only, no pass/fail verdict)
  --pdn-target SPEC      set explicit target impedance input NET=V:RIPPLE:STEP (Z = V * RIPPLE / STEP;
                         repeatable, implies --pdn-impedance)
  --max-parallel SPEC    net-class parallel-run limits CLASS:GAP1=LEN1[,GAP2=LEN2...] in mm,
                         up to 4 (gap, length) pairs per class (repeatable, implies --audit-board)
  --max-drill-aspect N   maximum drill depth divided by diameter (assumed 8)
  --min-inside-radius-mm N  minimum inside radius in mm (assumed 0.25)
  --max-drill-mm N       maximum allowed drill diameter in mm for fab-drill audit (default 6.3)
  --fab-recommended      route with the preferred via ring and outer component hole clearance.
                         Retry only open connections at the minimum (direct route with --pcb-in).
  --copper-weight OZ     board audit only: read foil and mask from the stackup (auto), or give
                         positive ounces for missing foil. Unknown rows make the audit incomplete.
  --fab-price-class NAME with --pcb-in alone, list published class limits and crossings as JSON
                         (precision_standard or eurocircuits_pool, no prices)
  --fab-profile NAME     dated capability or layer-matched fabrication profile for hole-class
                         clearances, track width, copper spacing, via ring, copper-to-edge distance,
                         surcharges, width-eroded Gerber connectivity, critical/advisory
                         DRC splits, and report provenance (2026-standard-multilayer,
                         2026-standard-2layer, jlcpcb_2l_standard, jlcpcb_2l_2oz, etc.).
                         Default for a board: the standard profile for its copper layer count.
                         A routing run then puts no via in a pad unless the profile offers filled
                         and capped vias (IPC-4761 type VII) and new vias of the board have that type.
                         Conflicts with --fab-limits-file
  --fab-limits-file FILE user-supplied fabrication limits JSON file with explicit units ("mm" or
                         "um") and strict validation; reports label source as "user-supplied" and
                         list every omitted or unconfirmed limit in unchecked_limits.
                         Conflicts with --fab-profile
  --layer-cost SPEC      per-layer routing cost multiplier LAYER:MULT (repeatable, finite > 0,
                         e.g. In1.Cu:4.0)
  --pour-layer-cost      set the track cost to 3 on inner layers with at least 80% pour cover
                         (manual costs take priority). A report can require a second route.
  --net-layers SPEC      per-net/class allowed copper layers PATTERN:L1,L2,... (repeatable,
                         e.g. CLK*:F.Cu,B.Cu or class:RF:F.Cu)
  --protect-thermal-spokes  Reserve clear thermal spokes before routing. Requires --pcb-in.
  --protect-area ZONE=NET  protect a named keepout or KiCad zone on its layer(s) so only NET
                         may enter it (tracks, vias and generated pours; repeatable)
  --keep-away SPEC       symmetric pairwise keep-away GROUPA:GROUPB:MM[:SOFT_MM:PENALTY]
                         (repeatable, e.g. class:HV:class:LV:1.5 or net:SW:net:FB:0.8)
  --no-neckdown-classes LIST  comma-separated net-class globs forbidden from track neckdown/narrowing
                         (repeatable, e.g. RF*,HV)
  --fab-tier TIER        try standard, advanced, or hdi sizes on incomplete nets
                         (default off, conflicts with --strict-sizes). Exit 3 on rule failure.
                         Exit 2 if the session requires native KiCad DRC.
  --strict-sizes         explicitly enforce strict board/DRU sizes with zero fab-floor escalation
                         (default; conflicts with --fab-tier)
  --threads N            worker threads (default: all cores; output is the same for any N)
  --layer-dir LAYER=DIR  prefer H, V, 45, 135 or ANY on a physical copper layer (repeatable)
  --router-profile FILE  load project routing weights and directions from strict JSON
  --layer-direction-cost N  extra cost against a layer's preferred direction (even layers
                         horizontal, odd vertical; default 0 = none)
  --batch-size N         nets routed together per batch (default 32; 1 = strictly sequential)
  --crowded-source       start strict searches at the more crowded end (default off).
  --reachability-abort   check both ends after 100000 strict expansions (default off).
  --search-mem-mb N      limit A* window state to N MiB (0 disables the limit).
  --max-scratch-mb N     memory the worker threads' search state may take, in MiB (default 2048).
                         Each worker needs 16 bytes per grid cell of every layer and more, so on a
                         large board this, not --threads, is what limits the workers (the
                         report's "workers"). The same routes for any value
  --snapshot-batch N     experiment (plan item 12): in negotiation take the nets N at a time in
                         order, whatever their windows, and route each group side by side against
                         the maps as they stand (default 0 = off; changes the routes)
  --snapshot-halve-every P  with --snapshot-batch: halve the group every P passes (default 0 = never)
  --snapshot-apart M     with --snapshot-batch: keep nets whose present routes' boxes, grown by M
                         cells, overlap in different groups (default -1 = off)
  --first-pass-at-once   route all the nets of the first negotiation pass in one run of the worker
                         threads instead of batch after batch (plan item 12; default off). The same
                         routes and the same work either way: sharing is free in that pass, so no
                         net's search can see another's route
  --wide-batch           plan item 64: true Jacobi wide-batch CPU routing across negotiation,
                         second chance and clean-up (default on; deterministic independent of
                         thread count; defaults --max-iterations to 20 unless set);
                         --no-wide-batch turns it off (40 passes + marginal-yield stop)
  --parallel-astar       plan item 77: opt-in single-CCD sharded-ownership deterministic parallel
                         A* for slow solo default-class searches (> 100,000 expansions; default
                         off; byte-identical across any --threads count)
  --learned-potential    use the verified local potential with --search-contract index or straight
  --search-contract RULE for tests only (plan item 207): it does about two times the search work,
                         and some boards lose connections. On the 29 benchmark boards, KiCad counts
                         6750 (index) or 6788 (straight) of 7523 connections, against 6745 without
                         it. The path of a search is the path of least integer cost, for each
                         order of expansion. RULE decides between equal costs: index (smaller cell
                         index), straight (no bend, then index) or off (default). Limits on
                         expansions become limits on cost.
                         --parallel-astar and --astar-weight then do nothing
  --rnd-decompose        use Region-Based Net Decomposition for up to 16 fixed regions.
                         A split needs at least 500 routable nets and 16 connections across
                         a region boundary. On all boards, the endgame and second chance
                         use --parallel-endgame waves. Each wave tries one net per region first.
                         For open connections, workers route fragments to portals. The router
                         checks each join. Global corridors stay unchanged. The "rnd_endgame"
                         report gives the region, portal and wave counts. Default off.
  --parallel-endgame     try up to 32 nets per wave in the endgame and second chance.
                         The router commits results in a fixed order. It checks the budget
                         before each reverse clearance retry round. The "rnd_endgame" report
                         gives the wave counts. The thread count does not change the routes.
                         Default off.
  --gpu-mis              use MIS for wide batches of at least 2,048 candidates (default off).
                         The CPU checks the advice from an optional gfx1201 GPU.
                         The "gpu_mis" report gives the device and wave counts.
  --large-pages          ask the system for large pages for the grid's arrays (default off). Windows:
                         the account needs the "Lock pages in memory" right. Linux: transparent huge
                         pages, as advice. The same routes either way; the report's "large_pages"
                         says what was obtained
  --speculate N          second chance and repair: while one attempt runs, try the N-1 that follow it
                         on copies of the router, and keep what they found if nothing changed
                         meanwhile (default 1 = off; 0 = --threads, at most 8, within 8 GB of
                         copies). The same routes for any N; each copy takes about a one-thread
                         run's memory
)" R"(  --portfolio N          opt-in deterministic parallel portfolio (plan item 78, 1..16, default 1 = off):
                         run N independent deterministic routing strategies concurrently across CPU
                         cores (attempt 0 is always the unmodified baseline) and keep the single
                         best legal result (fewest verifier violations, most routed, fewest vias,
                         shortest track, lowest attempt index); identical for any --threads
  --portfolio-pareto     include verified sessions in --report for review before Apply, ordered
                         by open connections, vias and length in nm (requires --portfolio 2..16).
                         The automatic winner still goes to --output.
  --variant-portfolio    run the normal route first, then compare five variants (off by default).
                         Keep only verified routes that preserve the original pad connections.
                         All attempts share one time limit. Only the first writes checkpoints.
  --pres-growth N        negotiation tuning: present-congestion factor growth per pass (default 1.7)
  --hist-increment N     negotiation tuning: history cost added per conflict per pass (default 0.5)
  --astar-weight N       A* heuristic weight (default 1; above 1 is faster and less optimal)
  --partial-negotiation  each pass reroutes only the conflicting connections of a net in
                         conflict (default: whole nets; see docs/ARCHITECTURE.md)
  --converge LIST        experiments (plan item 28): change how negotiation converges; a list,
                         comma-separated, of: order (after pass 1, the nets in conflict longest
                         go first), handoff=N (stop negotiating once at most N nets are in
                         conflict; the endgame settles them), tail-partial=N (a pass of at most N
                         nets reroutes only their conflicting connections), big-partial=N (so does
                         a net of at least N connections, in every pass after the first),
                         two-phase (once
                         conflicts stop falling, the present cost grows slower and history
                         faster), spread (after a pass without progress, history also over the
                         footprint round each conflict), decay (a history step that shrinks with
                         the pass and the conflict left), soft-margin (sharing priced on the
                         wider margin map). Default: none; each changes the routes
  --progress             JSON progress lines on stderr: {"progress": phase, "pass": N,
                         "nets_in_conflict": N, "seconds": S}
  --live                 start an embedded local browser viewer on 127.0.0.1 (ephemeral port by
                         default, or --live=PORT / --live-port N; routes identically unless Stop is pressed)
  --live-record FILE     record negotiation attempts and heat for one untimed route
  --live-replay FILE     validate a recording and print its events as JSONL
  --live-board FILE      open a KiCad board or a package GLB in the local viewer. Stop or Ctrl+C closes the server.
  --live-hold            keep --live open after routing. Use --pcb-in and --pcb-out for the finished 3D scene.
  --live-port N          start the live viewer on 127.0.0.1:N (0..65535, default 0 = ephemeral port; implies --live)
  --cancel-file PATH     stop early (keeping what is routed) once PATH exists
  --require-complete     save the session and board only if all required pads connect and checks pass
                         (DSN routing only, incompatible with --checkpoint)
  --estimate             print grid size, peak memory and reference PC time range without routing
                         (writes JSON to --report FILE if given)
  --checkpoint           atomically write the best routed session so far to --output after escape
                         and whenever a negotiation/endgame/cleanup pass improves the score;
                         with --plan or --autoroute and --pcb-in/--pcb-out, atomically write the
                         board and checkpoint JSON after each completed stage
  --resume FILE          resume a native plan from a checkpoint JSON file after verifying all
                         inputs and options
  --initial-session FILE load wires and vias from an existing .ses file as initial wiring to resume
  --watchdog-s N         emit progress to stderr when a stage runs longer than N s (default 30, 0 = off)
  --repair-rounds N      after the endgame, passes in which incomplete nets push the nets in
                         their way aside (default 3, 0 = off)
  --repair-bar-locked    in repair, the next net moved goes round the nets already moved instead
                         of crossing them (off by default)
  --local-blocker-repair PAD=NET
                         move NET near PAD and connect both nets (repeat for each blocker, default off)
  --conflict-repair      try joint repair of 5 to 20 nets after cleanup (default off)
  --post-smooth-recovery try to connect open pads after pull-tight (default off)
  --gnd-conegotiate      move bottom-layer GND copper to connect open pads (default off)
  --relax-rescue         try open connections at 60% and 80% clearance, then enforce all rules (default off)
  --legalize-subdivide-um N
                         set the span length for rescue bends in whole micrometres (0 disables bends)
  --core-grow            double the window of each bounded UNSAT core until a verified route exists,
                         the window limit is reached, or the bare board has no path (default off)
  --preview-conflicts NET  show one open connection and its conflicts in --report FILE.json
                         (display only, never added to the session or board)
  --ai-guide             blend short-net order with local fanout demand and report ai_guidance
  --ai-guide-alpha N     blend weight in 0..1 (default 0.35 with --ai-guide, otherwise off)
  --diagnose-opens       test copper removal on copies and report verified repair depth upper bounds
  --explain-unrouted     for each pad left unrouted, report blockers, congestion, the bounded
                         window minimal UNSAT core or stated reason, and the stage that lost it
                         (stderr and --report; changes no routes)
  --gpu-escape-macros    guide the escape planner with CPU-checked BGA and layer scores (default off)
  --escape-planner       give every pin of a fine-pitch part a reserved stub and via before
                         routing (kept only where used; default on; --no-escape-planner turns it off)
  --escape-lanes         plan directional escape lanes and ordered bus fan-outs for regular
                         BGA arrays and multi-row connectors (plan item 55, default off);
                         --no-escape-lanes turns it off
  --allow-partial-vias   allow span-aware blind, buried, micro-via and via-in-pad routing
                         when board padstacks permit them (plan item 66, default off)
  --bus-corridors        plan endpoint-clustered parallel bus corridors with middle-out ordering
                         and pre-route stub layer swapping (plan item 70, default off)
  --bus-lane-orders      try deterministic bus lane-order alternatives (default, middle-out,
                         reversed, outside-in, pad-row-position) within the expansion limit and
                         keep the best verified result (plan item 131, default off).
                         Do not use this option with --portfolio values above 1.
  --guide-layer LAYER    parse User.* guide polylines from --pcb-in on LAYER (repeatable, e.g.
                         User.Drawings, User.1; requires --pcb-in)
  --guide-mode MODE      corridor adherence mode for User.* guide polylines: soft (default) or hard
  --qfn-escape           enable QFN under-pad and paired-channel escape parity (plan item 70,
                         default off)
  --autoroute            run the deterministic multi-stage RoutingPlan orchestrator (plan item 72)
                         with stage improvement gate and rollback on regression
  --seed-routing-plan    print a pending draft for --pcb-in. Use --output FILE to save it.
                         Supply --input board.dsn to bind the export for a routing run.
  --require-approved-plan FILE
                         check all decisions against --pcb-in and --input before routing.
  --plan FILE            load and strictly validate a schema_version=1 JSON routing plan and
                         execute it via the multi-stage orchestrator (rejects unknown keys)
  --save-plan FILE       write the active schema_version=1 JSON routing plan atomically to FILE
                         (works standalone without --input to export a template plan, or alongside routing)
  --plan-report FILE     write deterministic multi-stage plan execution JSON report (requires
                         --autoroute or --plan)
  --place MODE           closed-loop place-route-solve-verify over real copper on --pcb-in
                         (plan item 49): off (default), missing, or all
  --reuse-layout FILE    place unlocked parts of --pcb-in from a reference board without routing
  --reuse-variant MODE   keep legal poses (default), pull toward them, or ignore the reference
  --floorplan-svg FILE   draw input poses and regions. Without --place, stop before placement.
  --no-floorplan-signals hide pin groups and buses in --floorplan-svg
  --floorplan-out FILE   write inferred blocks and rules as an editable JSON floorplan.
                         Without --place, stop before placement.
  --floorplan FILE       JSON floorplan for --reuse-layout or --place (default mode missing).
                         Exit code 3 also shows that the new board breaks a hard rule of the file.
  --check-floorplan FILE measure each rule of a JSON floorplan on --pcb-in and write no board.
                         Exit code 3: a hard rule is not met. 2: a hard rule has no result.
  --rule-areas MODE      use KiCad placement rule areas as block regions: off, soft (default), or hard.
                         A floorplan block has priority. Reports duplicate sources, empty areas, and
                         undersized areas.
  --place-rounds N       max closed-loop place-route-verify correction rounds (1..20, default 4)
  --place-report FILE    write the placement report or the layout reuse delta as JSON
  --check-heights FILE   Check the part heights against a JSON plan. Write JSON to standard output.
  --place-heights FILE   With --place missing|all, keep tall parts and parts of unknown height out of restricted areas.
  --roles-from FILE      compare --pcb-in with a reference placement and run KiCad DRC on both
  --place-closure        try up to 64 placement changes with one routing round and KiCad 10.0.9
  --closure-prior FILE   read initial trial and success counts for --place-closure from JSON
  --decap-hold-mm N      penalize decoupling pin spans above N mm during placement
  --decap-standoff-mm N  require a minimum pin span in mm (0 to --decap-hold-mm)
  --place-only           run placement and legality checks without routing or thermal solve
  --placer-gpu           route eight grid starts for one round and keep the best legal route
  --stop-on-ignored-rule  with --pcb-in and placement, routing or an audit: stop before the job when a
                         copper or placement rule of the .kicad_dru file is not applied in full
  --place-weights MODE   net weights for --place: inferred (default) or uniform
                         with --place-only, equal, half:ROLE or double:ROLE keep the region rules
  --place-crystals V     Place each crystal and its load capacitors near the oscillator pins. Use on or off (default).
  --place-protection V   Place each protection part near the connector pin. Use on or off (default).
  --place-series V       Place each series termination resistor near the driver pin. Use on or off (default).
  --place-parallel V     Place each parallel termination resistor near the receiver pin. Use on or off (default).
  --place-feedback V     Place each feedback divider near the feedback pin. Use on or off (default).
  --place-decoupling V   place each decoupling capacitor at one supply pin: off (default) or on
  --layout-templates FILE  with --place or --floorplan, find the ICs of a layout template file on the board and
                         place their supporting parts as the datasheet suggests. The report gives the source,
                         the deviations and the reasons. tools/part_data_fetch.py makes the file from the PDFs.
  --place-designators V  place reference designators of moved parts on free silkscreen: on (default) or off
  --place-seed N         deterministic integer seed for --place (1..1000000000, default 1)
  --place-gap-um N       minimum gap between two courtyards for --place (0..10000, default 250).
                         A larger courtyard_clearance or physical_clearance rule of the board applies.
  --placer-fast-legalize  skip blocked sites and stage trial moves during placement (default off)
  --place-grid-um N      grid for the part positions for --place (1..10000, default 250)
  --region-switching-analog-mm N  switching power to analog/RF (default 8 mm)
  --region-linear-analog-mm N     linear power to analog/RF (default 5 mm)
  --region-switching-clock-mm N   switching power to clock/high-speed (default 5 mm)
  --region-digital-analog-mm N    digital/high-speed to analog/RF (default 5 mm)
                         These soft gaps require inferred placement. Use 0..1000 mm, 0 to disable.
                         An explicit floorplan distance has priority.
  --bypass-loops FILE    with --place or --floorplan, read decoupling_loops from a JSON file or a routing plan,
                         and try the loops with reserve_before_routing before the other nets
  --global-route         plan congestion-aware coarse corridors before detailed negotiation
                         (plan item 11, opt-in); --no-global-route turns it off
  --c10-pad-recovery     try off-grid pad access and local vias after cleanup and keep all prior copper
  --detour-retry         retry flagged routes after verification (default off)
  --detour-ratio N       flag a routed length / airline length above N (default 3)
  --detour-vias N        flag a path with more than N vias (default 2)
  --no-cleanup           skip the clean-up pass that removes vias the routing doesn't need
  --route-tidy           straighten pad entries after routing and check clearance and connectivity
                         with a protected-intent guard (default off)
  --taut-corridor        shorten single-ended routes with a taut path in a rule-aware corridor
                         and check clearance and connectivity (plan item 242, default off)
  --tangent-paths        try complete paths around round pads after taut shortening and fillets (default off)
  --topological-cdt      try planar CDT routing with curved tracks on two-pad nets (default off)
  --arc-fillets          replace eligible corners with checked tangent arcs after routing; write
                         native arcs to --pcb-out and chords to --output .ses (default off)
  --prune-unroutable     plan item 87: probe failing nets on a static-only board after 2 passes,
                         cap whole-net rip-up cascades, and skip pruned nets in recovery/repair
                         once all reachable connections are routed (default off)
  --pass-rollback        plan item 87 & decision 52: track the best negotiation pass snapshot,
                         roll back exploding passes while retaining history, and settle the best
                         snapshot at endgame (default on; --no-pass-rollback turns it off)
)" R"(  --incremental          existing copper (the DSN's wiring) joins the pads it touches: those
                         connections count as routed, and new ones may end on that copper; the
                         default when the DSN has wiring. --no-incremental routes every
                         connection again, with existing copper only as an obstacle
  --only-nets LIST       route only these nets (comma-separated, repeatable; @FILE reads one name
                         per line); the others keep their copper and are not touched
  --without-parts REFS   compare routes with and without these parts (comma-separated or @FILE)
  --without-dnp          also omit DNP parts from --pcb-in. Both options write only JSON
                         to stdout or --report FILE.json. Do not specify an output board or session.
  --only-parts REFS      route only the nets with a pad on these parts (comma-separated,
                         repeatable, or @FILE); combines with --only-nets
  --preroute FILE        check and lock the paths and vias in a version 1 JSON file
  --reroute-box NET@X0,Y0,X1,Y1
                         reroute one net. Remove only unlocked segments with both ends strictly
                         inside the box and unlocked vias with centres inside it (DSN micrometres)
  --reroute-nets LIST    remove these nets' existing copper and route them afresh (comma-separated,
                         repeatable, or @FILE)
  --drop-dangling        remove existing copper of the nets being routed that no longer reaches a
                         pad, back to the first junction (listed in --report)
  --conflict-replay FILE save negotiation conflicts as separate JSON for one untimed DSN route
  --record-wave FILE     write the frozen state of one negotiation wave, its searches and their
                         results to FILE. The routes do not change
  --wave-index N         which wave to record, from 1 (default 1)
  --replay-wave FILE     run the searches of a recorded wave again and compare the results. Repeat
                         the other options of the recorded run. Writes no session or report
  --profile-searches N   list the N searches that expanded the most nodes (stderr and --report;
                         default 0 = off); -v also prints the per-phase profile
  --stage-hashes         record copper and live airline hashes at each stage in --report
  --profile-budget       record the shared expansion pool and per-net admissions in --report
  --profile-residual     record endgame, clean-up decisions and existing replica costs in --report
  --profile-endgame      record the serial seeded and whole-net endgame attempts in --report
  --profile-nets         record every net routed in every negotiation pass in --report (its
                         window, batch and expansions), for tools/ready_set.py; routes the same
  --profile-corridors    record each negotiation pass's padded search corridors and 8-worker
                         disjoint-corridor expansion and speed-up bounds in --report (plan item 12);
                         routes nothing differently
  --count-cost-first     count the legality tests of the A* loop that a cost test placed before
                         them would skip (-v and --report, under work.legality); routes nothing
                         differently
  --wave-occupancy-bound precompute frozen class tables during negotiation (CPU diagnostic)
  --static-distance-bound solve static distances before negotiation A* (can change routes)
  --count-target-failures on each failed search, flood from the target inside the same window to
                         count how many failures end within 1k, 10k and 100k cells (-v and
                         --report, under work.target_failures); routes nothing differently
  --pin-order ORDER      measurement option (plan item 33): pad chaining order within each net:
                         prim (nearest first, default), farthest, or dsn (order in the DSN)
  --diff-staggered-crossover  Allow a joint diff_pairs plan stage to cross a mirrored pair with two vias.
                         Keep the direction and the pin assignments (default off).
  --tune-diff-pair NAME  Adjust the skew of a differential pair. Use --output to save the board.
  --pin-swap REF:PADS    Permit pin swaps within one group, for example U1:1,2. Repeat for each group.
                         Use --output to save the board. The JSON report gives the pin changes.
  --swap-contract FILE   Read the permitted swaps of pins, channels and pairs from a JSON contract.
                         Use it with --swap-permutation, --swap-channels, --swap-bus-pins or --swap-pairs.
  --swap-permutation FILE  Check the moves in this JSON file against --swap-contract. The JSON
                         report gives the moves, the inverse and the net changes, or each refusal.
  --swap-channels        Select or apply complete-channel swaps from --swap-contract on a native board.
                         Use --output to write the board after verification and --report for JSON.
  --swap-bus-pins GROUP  Match and try two-pin exchanges in one contract group on an unrouted board.
                         Keep only a strict gain without a lost connection. --threads runs trials in parallel.
  --swap-pairs GROUP     Route the original and proposed assignments of a pair group in --swap-contract.
                         Use --swap-permutation for specific moves. By default, exchange two pairs.
                         The board output includes the selected pad changes only.
  --swap-change-record FILE  Write the KiCad 10.0.9 forward and inverse change record JSON to FILE.
                         Use with --swap-contract and one of --swap-permutation, --swap-bus-pins or --swap-pairs.
  --apply-swap-record FILE  Apply the forward swap in change record FILE to --input and write --output.
  --revert-swap-record FILE  Apply the inverse swap in change record FILE to --input and write --output.
  --compare-schematic-netlist FILE  Compare a KiCad schematic netlist (.net) against --input board.kicad_pcb.
  --swap-was-is FILE     Emit Specctra (was_is (pins ...)) in the routed .ses from change record or moves FILE.
  --preflight            Check the native board and its rules. Write JSON to stdout or --report.
  --infer-currents       Calculate currents and power from the board. Write a JSON report.
  --part-data CACHE      Read the local JSON cache. Report matches and missing parts.
  --list-diff-pairs [--] FILE  Print the nets, explicit pairs and name matches as JSON. Use this option alone.
  --board-facts [--] FILE  Print a stable summary of a KiCad board for Git. Use this option alone.
  --inspect-diff-pair NAME  read-only inspection of one declared differential pair on a
                         .kicad_pcb (--input): writes versioned JSON with lengths, signed
                         skew, peak mismatch, uncoupled runs, delay, impedance, reference gaps
                         and return vias to stdout or --report (plan item 58)
  --inspect-channel SPEC read-only inspection of multi-span differential channels on a
                         .kicad_pcb (--input): pass a channel name or 'all' with --plan FILE,
                         or a standalone channel JSON file; writes versioned JSON to stdout
                         or --report (plan item 189)
  --certify-gerber-netlist MANIFEST  Check the plot against the schematic pins. Write JSON.
  --inspect-gerber PATH  Read a Gerber and drill folder or job/manifest file (plan item 147).
                         Write physical islands, plated drill contacts, connected groups and
                         attribute conflicts as JSON to stdout or --report.
  --gen-footprint SPEC   Generate an IPC-7351 KiCad 10 .kicad_mod footprint from a JSON spec file
                         or built-in preset name (plan item 401). Write the footprint to --output
                         and optional JSON metrics to --report or stdout.
  --package-3d           Write STEP and GLB files beside the footprint. Use with --gen-footprint.
  --ipc-density LEVEL    Select the IPC-7351 density level for --gen-footprint: least, nominal or
                         most (default: nominal or the spec file value).
  --check-apertures BOARD.kicad_pcb  Compare the mask and paste plots in --inspect-gerber DIR.
                         Write the result as JSON to stdout.
  --inspect-gerber-html FILE.html  Write a local view of a plot folder, release package or ZIP.
  --gerber-audit FILE.json  Show fab_output_check.py results in the Gerber HTML view.
  --match-lengths FILE   single-ended length matching and bus/group delay matching on a native
                         .kicad_pcb (plan item 69): writes tuned copper with locked meanders to
                         --output (optional) and structured JSON to --length-report or stdout
  --time-matching        with --match-lengths: match propagation delay in picoseconds (outer
                         microstrip vs inner stripline, via barrel, and pad die_length/die_delay)
  --length-group SPEC    with --match-lengths: matching group (repeatable): auto, profiles,
                         NAME:PAT1,PAT2[;tol=Nmm|Nps][;target=Nmm|Nps][;pair=P], or @FILE.json
  --length-report FILE   with --match-lengths: write structured versioned JSON matching report
  --cross-format-report FILE  Run headless cross-format inspection, routing, verification, and
                         lossless SES round-trip checks on --input (write JSON to FILE or -).
  --input-supplement FILE  With --cross-format-report: attach a declared Gerber JSON supplement
                         or Allegro Extracta report with SHA-256 verification.
  --truth-manifest FILE  With --cross-format-report: compare extracted canonical facts against
                         an independent expected-truth JSON manifest.
  --check-ses-target TARGET  Check a Specctra .ses file against the documented import list for
                         altium or allegro (write JSON to --report or stdout).
  --text-collisions FILE Check visible text on each schematic sheet or PCB fabrication face.
                         Write JSON with SVG crops to --report or stdout.
  --sch-create FILE      Create deterministic KiCad 10 .kicad_sch files from a JSON specification.
                         Write the files to --sch-out DIR and the summary to --report FILE or stdout.
  --sch-edit FILE        Apply repeatable edits from a JSON file to --sch-in without changing
                         untouched UUIDs, coordinates or formatting.
  --sch-in FILE          Root .kicad_sch file for --sch-edit or --sch-sync.
  --sch-out PATH         Output directory for --sch-create or multi-sheet operations, or output
                         .kicad_sch file for single-sheet --sch-edit.
  --sch-sync DIR         Synchronize --sch-in and --pcb-in: forward (schematic to board, writes
                         --pcb-out) or backward (board to schematic, writes --sch-out or in place).
                         Write every added, removed or modified net and footprint as JSON.
  --fdtd-extract FILE    Compare board launches with a straight control. Write Touchstone and JSON.
  --em-cutout FILE       Read a cutout request in integer nm. Export 3D EM geometry from --pcb-in
                         to --report or stdout. Use --report-html for the offline 2D and 3D viewer.
  --extract-pex FILE     Extract post-layout parasitic R, L and C networks from --pcb-in or
                         --input (.kicad_pcb) to a SPICE .subckt file (plan item 403).
                         Write the JSON manifest to --report or stdout.
  --pex-fmax-mhz N       With --extract-pex: set maximum frequency in MHz for lambda/20 mesh
                         partitioning and skin-effect resistance (default 1000).
  --pex-nets LIST        With --extract-pex: restrict extraction to matching net names or globs
                         (comma-separated, repeatable, or @FILE).
  --pex-reduce-r-ohm N   With --extract-pex: opt-in passive RC reduction that shorts internal
                         series resistors below N ohm while conserving total C (default 0 = off).
  --pex-reduce-tau-ps N  With --extract-pex: opt-in passive RC reduction that collapses internal
                         RC nodes with time constant below N ps while conserving total C (0 = off).
  --pex-no-coupling      With --extract-pex: omit mutual inductance (K) and coupling capacitance (CC).
)" R"(  --spice FILE           Run one .op, .dc, .ac, .tran or .noise analysis. Write JSON to --report or stdout.
  --spice-max-points N   Retain waveform extrema in at most N rows (default 200000).
  --spice-tune SPEC      Search ref,series,min,max,metric,node,target with E12, E24 or E96.
  --prompt TEXT          Generate, place, route and check a KiCad 10 project from a description.
  --prompt-out DIR       Write the project here (default prompt-project, or the edit directory).
  --prompt-edit DIR      Refine a previous project, saving the previous revision under history.
  --sim-triage FILE      Select a simulation method and estimate serial sweep costs. With --pcb-in,
                         FILE is the JSON request. Otherwise FILE is the board and stdin supplies JSON.
  --lint-spice-model FILE Check a local model and record its source in FILE.source.json.
  --spice-engine NAME    Select native (default), ngspice or xyce. Use xyce for .op, .dc, .ac and .tran.
                         Only ngspice supports .sp, .pz and .disto.
  --spice-schematic FILE Read the circuit from a KiCad schematic.
  --spice-pex FILE       Connect the .subckt ports to the schematic pins.
  --spice-ibis FILE      Read local input and output buffers for native .tran with PEX.
  --audit-land-patterns DIR
                         check --pcb-in pads against reviewed drawings. Add --pcb-out to route.
  --trusted-brands FILE  read approved manufacturer names for --audit-land-patterns
  --strict-land-patterns stop before routing if any footprint lacks a verified match
  --audit-cuts           check input copper without routing, or check the final route after --output
                         or --pcb-out. Write cut_audit to --report or stdout. Samples are advisory.
  --cut-max-gap-mm N     set the maximum gap for --audit-cuts in mm (default 2.0)
  --report FILE          write a JSON summary
  -v, --verbose          progress messages on stderr
  -h, --help             this text
  --job-file FILE        run one kr.job.v1 JSON request (use this option alone)
  --ai-npus              list local neural accelerators as JSON without loading a model
  --version              print version and build commit
  --doctor[=json]        check the local environment and exit (use alone)

In KiCad: File > Export > Specctra DSN, run this tool, then File > Import > Specctra Session.

Exit codes: 0 all routed (or audit clean), 2 prompt refused for safety,
  or outputs written but some connections unrouted,
            a pin the DSN names was not found, or audit incomplete, 3 outputs written but
            audit/DRC check failed, 1 input or run-time error, 64 bad command line.
With --require-complete, only exit code 0 permits new route files.
On error 1, only --report is written. It lists any outputs already completed before the error.
Layout reuse writes a delta on a placement error and leaves the output board unchanged.
A pad that is not wholly inside the board outline is off the board: nothing is routed to it
and its connections are not counted, so a board with every pad on the board joined exits 0.
The summary line and the report (connections_off_board, off_board_pads) say what was left out.
The input file is never modified; --output must be a .ses file and differ from the input.
)";

std::string option_hint(std::string_view option) {
    detail::NameHint hint(option);
    const auto names = detail::option_names(kUsage);
    for (const auto name : names) hint.consider(name);
    if (option.starts_with("--") && option.size() >= 5 && hint.text() == ". See --help.") {
        const auto it = names.lower_bound(std::string(option) + "-");
        if (it != names.end() && it->starts_with(std::string(option) + "-"))
            return ". Did you mean '" + std::string(*it) + "'? See --help.";
    }
    return hint.text();
}

bool to_double(const std::string& s, double& v) {
    std::size_t pos = 0;
    try {
        v = std::stod(s, &pos);
    } catch (...) {
        return false;
    }
    return pos == s.size() && std::isfinite(v);
}

bool parse_reroute_box(const std::string& spec, std::string& net, Box& box) {
    const auto at = spec.rfind('@');
    if (at == std::string::npos || at == 0) return false;
    const char* next = spec.data() + at + 1;
    const char* end = spec.data() + spec.size();
    for (double* value : {&box.x0, &box.y0, &box.x1, &box.y1}) {
        const auto [ptr, ec] = kr::from_chars_double(next, end, *value);
        if (ec != std::errc{} || !valid_length_um(std::abs(*value))) return false;
        if (value == &box.y1) {
            if (ptr != end) return false;
        } else {
            if (ptr == end || *ptr != ',') return false;
            next = ptr + 1;
        }
    }
    if (box.x0 >= box.x1 || box.y0 >= box.y1) return false;
    net = spec.substr(0, at);
    return true;
}

// True if two paths name the same file: by identity when both exist, otherwise by
// normalised absolute spelling (symlinked directories are resolved where possible).
bool same_file(const fs::path& a, const fs::path& b) {
    std::error_code ec;
    if (fs::exists(a, ec) && fs::exists(b, ec)) {
        bool eq = fs::equivalent(a, b, ec);
        if (!ec) return eq;
    }
    auto norm_path = [](const fs::path& p) {
        std::error_code e;
        fs::path c = fs::weakly_canonical(p, e);
        return e ? fs::absolute(p, e).lexically_normal() : c;
    };
#ifdef _WIN32
    return _wcsicmp(norm_path(a).c_str(), norm_path(b).c_str()) == 0;
#else
    return norm_path(a) == norm_path(b);
#endif
}

// Fresh outputs have no file identity. Compare their directories and leaf names
// before writing the report can create an alias of the output board.
bool same_output_name(const fs::path& a, const fs::path& b) {
#ifdef _WIN32
    if (CompareStringOrdinal(a.filename().c_str(), -1, b.filename().c_str(), -1, TRUE) != CSTR_EQUAL) return false;
#else
    if (a.filename() != b.filename()) return false;
#endif
    auto directory = [](const fs::path& path) {
        return path.has_parent_path() ? path.parent_path() : fs::path(".");
    };
    return same_file(directory(a), directory(b));
}

// Create a new file for writing; fails if the name already exists (C11 "x" mode).
std::FILE* open_exclusive(const fs::path& p) {
#ifdef _WIN32
    return _wfopen(p.c_str(), L"wbx");  // wide API: non-ASCII paths stay intact
#else
    return std::fopen(p.c_str(), "wbx");
#endif
}

std::string lower_extension(const fs::path& p) {
    std::string ext = p.extension().string();
    for (auto& ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return ext;
}

bool native_extension(const fs::path& path) {
    const auto ext = lower_extension(path);
    return ext == ".hr" || ext == ".kicad_pcb";
}

std::string to_lower_ascii(std::string s) {
    for (auto& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

bool check_no_path_alias(const std::string& candidate,
                         const char* flag,
                         const std::vector<fs::path>& forbidden,
                         std::ostream& err) {
    if (candidate.empty()) return true;
    const fs::path cp(candidate);
    for (const auto& fp : forbidden) {
        if (!fp.empty() && same_file(cp, fp)) {
            err << "error: " << flag << " must not alias another input, companion, or output file\n";
            return false;
        }
    }
    return true;
}

bool load_currents_json_into_options(const std::string& currents_file,
                                     bool temp_rise_set,
                                     RouterOptions& opt,
                                     std::ostream& err,
                                     int& exit_code) {
    if (currents_file.empty()) return true;
    std::string raw;
    try {
        raw = read_file(currents_file);
    } catch (const std::exception& e) {
        err << "error: --currents-file '" << currents_file << "': " << e.what() << "\n";
        exit_code = kExitError;
        return false;
    }
    const CurrentsFileResult parsed = parse_currents_json(raw);
    if (!parsed.ok) {
        err << "error: --currents-file '" << currents_file << "': " << parsed.error << "\n";
        exit_code = kExitUsage;
        return false;
    }
    if (parsed.default_temp_rise_c && !temp_rise_set) {
        opt.temp_rise_c = *parsed.default_temp_rise_c;
    }
    std::vector<NetCurrentSpec> merged = parsed.specs;
    merged.insert(merged.end(), opt.net_currents.begin(), opt.net_currents.end());
    opt.net_currents = std::move(merged);
    return true;
}

RoutingPlan build_cli_autoroute_plan(const RouterOptions& opt) {
    RoutingPlan plan;
    plan.schema_version = kRoutingPlanSchemaVersion;
    const bool has_planes = opt.auto_planes || !opt.plane_specs.empty() || opt.power_stage_pours || !opt.zone_families.empty();
    plan.router_profile = opt.router_profile;
    plan.protect_outer_power_layers = opt.protect_outer_power_layers;
    plan.name = has_planes ? "power-plane-autoroute" : "default-autoroute";
    plan.fab_tier = opt.escalation.fab_tier;
    plan.no_neckdown_classes = opt.no_neckdown_classes;
    plan.protected_areas = opt.protected_areas;
    plan.description = "Whole-board deterministic routing pipeline";

    if (has_planes) {
        AutoPlanesStageParams ap;
        ap.plane_specs = opt.plane_specs;
        ap.plane_share_um = opt.plane_share_um;
        ap.solid_nets = opt.plane_solid_nets;
        ap.allow_split_planes = opt.allow_split_planes;
        ap.auto_detect = opt.auto_planes || (opt.plane_specs.empty() && !opt.power_stage_pours && opt.zone_families.empty());
        ap.power_stage_pours = opt.power_stage_pours;
        PlanStage st;
        st.id = "auto_planes";
        st.kind = PlanStageKind::AutoPlanes;
        st.enabled = true;
        st.rollback_on_regression = true;
        st.params = std::move(ap);
        plan.stages.push_back(std::move(st));
    }

    {
        EscapeStageParams ep;
        ep.escape_planner = opt.escape_planner;
        ep.escape_lanes = false;
        PlanStage st;
        st.id = "escape";
        st.kind = PlanStageKind::Escape;
        st.enabled = opt.escape_planner;
        st.rollback_on_regression = true;
        st.params = std::move(ep);
        plan.stages.push_back(std::move(st));
    }

    {
        PlanStage st;
        st.id = "diff_pairs";
        st.kind = PlanStageKind::DiffPairs;
        st.enabled = false;
        st.rollback_on_regression = true;
        st.params = DiffPairsStageParams{};
        plan.stages.push_back(std::move(st));
    }

    {
        RouteStageParams rp;
        rp.wide_batch = opt.wide_batch;
        rp.parallel_astar = opt.parallel_astar;
        rp.global_route = opt.global_route;
        rp.portfolio = std::clamp(opt.portfolio, 1, 16);
        rp.threads = std::clamp(opt.threads, 0, 256);
        rp.max_iterations = std::clamp(opt.max_iterations, 1, 10000);
        rp.net_patterns = opt.only_nets;
        rp.protect_nets = opt.protected_nets;
        rp.incremental = (opt.incremental == 0) ? IncrementalMode::Off
                       : (opt.incremental == 1) ? IncrementalMode::On
                                                : IncrementalMode::Auto;
        PlanStage st;
        st.id = "route";
        st.kind = PlanStageKind::Route;
        st.enabled = true;
        st.rollback_on_regression = true;
        st.params = std::move(rp);
        plan.stages.push_back(std::move(st));
    }

    {
        PlanStage st;
        st.id = "length_match";
        st.kind = PlanStageKind::LengthMatch;
        st.enabled = false;
        st.rollback_on_regression = true;
        st.params = LengthMatchStageParams{};
        plan.stages.push_back(std::move(st));
    }

    {
        CleanupHygieneStageParams cp;
        cp.cleanup = opt.cleanup;
        cp.drop_dangling = opt.drop_dangling;
        PlanStage st;
        st.id = "cleanup_hygiene";
        st.kind = PlanStageKind::CleanupHygiene;
        st.enabled = opt.cleanup || opt.drop_dangling;
        st.rollback_on_regression = true;
        st.strict_objective = true;
        st.params = std::move(cp);
        plan.stages.push_back(std::move(st));
    }

    {
        VerifyStageParams vp;
        vp.require_zero_drc = true;
        vp.min_routed_ratio = 1.0;
        vp.refill_zones = false;
        PlanStage st;
        st.id = "verify";
        st.kind = PlanStageKind::Verify;
        st.enabled = true;
        st.rollback_on_regression = false;
        st.params = std::move(vp);
        plan.stages.push_back(std::move(st));
    }

    return plan;
}

// Names for --only-nets and the like: comma-separated, or "@FILE" with one name per line (a
// name may then contain commas). Blank entries are skipped; an empty result is an error.
bool name_list(const std::string& arg, std::vector<std::string>& out, std::string& why) {
    out.clear();
    auto trim = [](std::string s) {
        const auto b = s.find_first_not_of(" \t\r\n");
        const auto e = s.find_last_not_of(" \t\r\n");
        return b == std::string::npos ? std::string() : s.substr(b, e - b + 1);
    };
    if (!arg.empty() && arg[0] == '@') {
        std::ifstream f(fs::path(arg.substr(1)));
        if (!f) {
            why = "a readable file (cannot read '" + arg.substr(1) + "')";
            return false;
        }
        for (std::string line; std::getline(f, line);)
            if (!trim(line).empty()) out.push_back(trim(line));
    } else {
        std::size_t start = 0;
        while (start <= arg.size()) {
            const std::size_t comma = std::min(arg.find(',', start), arg.size());
            const std::string name = trim(arg.substr(start, comma - start));
            if (!name.empty()) out.push_back(name);
            start = comma + 1;
        }
    }
    if (out.empty()) why = "at least one name";
    return !out.empty();
}

// Random suffix for temporary files.
std::string random_tag() {
    std::random_device rd;
    std::mt19937_64 gen((static_cast<uint64_t>(rd()) << 32) ^ rd() ^
                        static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::ostringstream o;
    o << std::hex << gen();
    return o.str();
}

bool write_atomic_bytes(const fs::path& dst,
                        const std::string& content,
                        const std::vector<fs::path>& protected_paths,
                        const char* label,
                        std::ostream& err) {
    if (lower_extension(dst) == ".hr") {
        try {
            write_hr_file(dst, read_kicad_pcb(content, UnknownBoardToken::Preserve));
            return true;
        } catch (const std::exception& e) {
            err << "error: cannot save '" << dst.string() << "': " << e.what() << "\n";
            return false;
        }
    }
    if (lower_extension(dst) == ".kicad_pcb" && detail::kicad_editor_lock_exists(dst)) {
        err << "preflight.editor-lock: " << detail::kicad_editor_lock_path(dst).string()
            << ": Close KiCad before writing this board.\n";
        return false;
    }
    std::error_code ec;
    fs::path tmp;
    std::FILE* f = nullptr;
    for (int attempt = 0; attempt < 16 && !f; ++attempt) {
        tmp = dst;
        tmp += ".kr-tmp-" + random_tag();
        bool aliases = false;
        for (const auto& pp : protected_paths) {
            if (!pp.empty() && same_file(tmp, pp)) {
                aliases = true;
                break;
            }
        }
        if (aliases) continue;
        f = open_exclusive(tmp);
    }
    if (!f) {
        err << "error: cannot create a temporary file next to '" << dst.string() << "'\n";
        return false;
    }
    bool ok = std::fwrite(content.data(), 1, content.size(), f) == content.size();
    ok = (std::fclose(f) == 0) && ok;
    if (!ok) {
        err << "error: write failed for '" << tmp.string() << "'\n";
        fs::remove(tmp, ec);
        return false;
    }
    fs::rename(tmp, dst, ec);
    if (ec) {
        err << "error: cannot move '" << tmp.string() << "' to '" << dst.string() << "': " << ec.message()
            << " (existing " << label << " left unchanged)\n";
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

void print_audit_summary(std::ostream& out,
                         const UnifiedAuditResult& ures,
                         const std::string& pcb_out,
                         const std::string& audit_json_path,
                         const std::string& report_html_path) {
    const std::size_t si_total = ures.board_audit.si.impedance_deviations.size() +
                                 ures.board_audit.si.reference_splits.size() +
                                 ures.board_audit.si.return_via_findings.size();
    const std::string& vname = ures.verdict.verdict_name.empty()
                                   ? std::string(board_verdict_name(ures.verdict.verdict))
                                   : ures.verdict.verdict_name;
    out << "audit " << (ures.board_name.empty() ? "board" : ures.board_name)
        << ": verdict=" << vname
        << ", si=" << si_total
        << ", hygiene=" << ures.board_audit.hygiene.counts.total()
        << ", fab_drills=" << ures.fab_drills.violations.size()
        << ", drill_aspect=" << ures.fab_drills.aspect_findings.size()
        << " (" << ures.fab_drills.aspect_status() << ")"
        << ", inside_corners=" << ures.board_audit.inside_corners.findings.size()
        << " (" << ures.board_audit.inside_corners.status() << ")"
        << ", open_inputs=" << ures.board_audit.open_pins.findings.size()
        << " (" << ures.board_audit.open_pins.status();
    if (const int n = ures.board_audit.open_pins.pins_without_type) out << ", " << n << " pins without a type";
    if (const auto n = ures.board_audit.open_pins.unnumbered.size()) out << ", " << n << " typed pads without a number";
    out << ")"
        << ", decoupling=" << ures.decoupling.findings.size();
    const auto& stubs = ures.board_audit.via_stubs;
    out << ", via_stubs=" << stubs.stub_count << " (" << stubs.status << ", " << stubs.exceeded.size()
        << " over limit)";
    const auto& fab = ures.board_audit.fab_profile;
    out << ", fab_profile=" << fab.profile.id << "@" << fab.profile.version;
    out << ", fab_limits=" << fab.board_limit_failures() << " (" << fab.unchecked_limits() << " not checked)";
    if (ures.board_audit.fab_weight_mask)
        out << ", fab_warnings=" << ures.board_audit.fab_weight_mask->warnings.size();
    for (const auto& limit : fab.unverified_board_limits) out << ", fab_unverified_limit=" << limit;
    out << ", " << detail::single_line(density_summary(ures.board_audit.copper_density));
    if (!ures.board_audit.net_bounds.empty()) {
        const auto& rows = ures.board_audit.net_bounds;
        const auto passed = std::count_if(rows.begin(), rows.end(), [](const auto& row) { return row.passed; });
        out << ", net_bounds_passed=" << passed << "/" << rows.size();
    }
    if (const auto& insulation = ures.board_audit.insulation; !insulation.empty()) {
        out << ", insulation_passed=" << insulation.count(InsulationResult::Pass)
            << ", insulation_failed=" << insulation.count(InsulationResult::Fail)
            << ", insulation_unknown=" << insulation.count(InsulationResult::Unknown);
        if (const int n = insulation.count_reduced_applied(); n > 0) out << ", insulation_reduced=" << n;
        if (const int n = insulation.count_unqualified_coating(); n > 0)
            out << ", insulation_unqualified_coating=" << n;
    }
    if (const auto& overlap = ures.board_audit.copper_overlap; !overlap.empty()) {
        out << ", copper_overlap_passed=" << overlap.count(CopperOverlapStatus::Pass)
            << ", copper_overlap_failed=" << overlap.count(CopperOverlapStatus::Fail)
            << ", copper_overlap_unknown=" << overlap.count(CopperOverlapStatus::Unknown);
    }
    if (const auto& gaps = ures.board_audit.placement_rules; !gaps.empty()) {
        out << ", gap_rule_failures=" << gaps.failed() << ", gap_rules_without_result=" << gaps.not_evaluated();
    }
    if (!ures.unread_custom_rules.empty()) {
        out << ", drc_violations=" << ures.drc_violations
            << ", unread_custom_rules=" << ures.unread_custom_rules.size();
    }
    if (ures.board_audit.pick_and_place) {
        const auto& pos = *ures.board_audit.pick_and_place;
        out << ", positions=" << pos.status << ", position_findings=" << pos.findings.size();
    }
    if (const auto& dft = ures.board_audit.dft_coverage)
        out << ", dft_coverage=" << dft->covered << "/" << dft->faults.size()
            << ", unknown_bsdl=" << dft->unknown_bsdl.size();
    if (const auto& access = ures.board_audit.test_access)
        out << ", test_access=" << detail::single_line(access->profile.name) << " (" << access->metric
            << "), nets_with_access=" << access->nets_with_access()
            << ", nets_without_access=" << access->no_access.size();
    if (ures.board_audit.tool_access)
        out << ", tool_access=" << ures.board_audit.tool_access->status;
    if (ures.board_audit.regulator_feedback)
        for (const auto& r : *ures.board_audit.regulator_feedback)
            out << ", feedback " << r.ref << "=" << r.status << " (pad nets only)";
    if (ures.board_audit.assembly_variant) {
        const auto& list = *ures.board_audit.assembly_variant;
        out << ", assembly_parts=" << list.parts.size() << ", assembly_findings=" << list.findings.size();
    }
    if (!ures.board_audit.commutation_loops.loops.empty()) {
        out << ", commutation_loops=" << ures.board_audit.commutation_loops.loops.size()
            << ", commutation_slot_crossings=" << ures.board_audit.commutation_loops.loops_with_slot_crossings;
        if (const int n = ures.board_audit.commutation_loops.input_capacitor_findings; n > 0)
            out << ", converter_input_capacitor_findings=" << n;
    }
    if (ures.board_audit.passive_ratings) {
        const auto& pr = *ures.board_audit.passive_ratings;
        out << ", passive_ratings_pass=" << pr.passed_count
            << ", passive_ratings_fail=" << pr.margin_failed_count
            << ", passive_ratings_exceeded=" << pr.rating_exceeded_count
            << ", passive_ratings_unknown=" << pr.unknown_count;
    }
    if (ures.board_audit.pdn_impedance) {
        out << ", pdn_rails=" << ures.board_audit.pdn_impedance->rails.size();
    }
    if (ures.hygiene_repair) {
        out << ", hygiene_removed="
            << (ures.hygiene_repair->removed_stub_segments + ures.hygiene_repair->removed_dangling_vias);
    }
    if (ures.teardrops) {
        out << ", teardrops=" << ures.teardrops->teardrops_generated
            << " (skipped=" << ures.teardrops->skipped.size() << ")";
    }
    if (!pcb_out.empty()) out << ", pcb_out=" << pcb_out;
    if (!audit_json_path.empty()) out << ", audit_json=" << audit_json_path;
    if (!report_html_path.empty()) out << ", report_html=" << report_html_path;
    out << "\n";
    for (const auto& u : ures.unread_custom_rules) {
        out << "unread custom rule: " << detail::single_line(format_unread_custom_rule_text(u)) << "\n";
    }
    if (!ures.board_audit.hygiene.board_id.summary.empty()) {
        out << "silkscreen board id: " << ures.board_audit.hygiene.board_id.summary << "\n";
    }
}

std::string json_str(const std::string& s) {
    std::ostringstream o;
    o << '"';
    for (unsigned char c : s) {
        if (c == '"' || c == '\\')
            o << '\\' << c;
        else if (c < 0x20)
            o << "\\u" << std::hex << std::setw(4) << std::setfill('0') << int(c) << std::dec;
        else
            o << c;
    }
    o << '"';
    return o.str();
}

std::string placement_ab_json(const PlacementAB& ab, const std::string& mode, std::size_t added) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    const auto& r = ab.reference.fixed;
    o << R"({"kicad_version":"10.0.9","new_violations":)" << added
      << R"(,"role_revision":"decoupling-328-v1","denominator":)" << ab.roles.denominator
      << R"(,"fixed_role_delta_nm":)" << ab.roles.fixed_role_delta
      << R"(,"free_role_delta_nm":)" << ab.roles.free_role_delta
      << R"(,"weight_mode":)" << json_str(mode) << R"(,"weight_scale":)" << PlacementAB::weight_scale
      << R"(,"weights":{)";
    bool first = true;
    for (const auto& [name, w] : r.weights_used) {
        if (!first) o << ',';
        first = false;
        o << json_str(name) << ':' << w;
    }
    auto names = [&](const auto& list) {
        for (std::size_t i = 0; i < list.size(); ++i) o << (i ? "," : "") << json_str(list[i]);
    };
    o << R"(},"zero_weight":[)";
    names(r.zero_weight);
    o << R"(],"omitted":[)";
    names(r.omitted);
    auto bound = [&](const PlacementBound& b) {
        o << R"({"dual":)" << b.lower_bound << R"(,"gap":)";
        if (b.gap)
            o << R"({"numerator":)" << b.gap->numerator << R"(,"denominator":)" << b.gap->denominator << '}';
        else o << "null";
        o << '}';
    };
    auto arm = [&](const PlacementScores& scores) {
        o << R"({"primal":)" << scores.fixed.achieved_hpwl << R"(,"fixed":)";
        bound(scores.fixed);
        o << R"(,"any":)";
        bound(scores.any);
        o << '}';
    };
    o << R"(],"reference":)";
    arm(ab.reference);
    o << R"(,"candidate":)";
    arm(ab.candidate);
    o << R"(,"hpwl_delta":)" << ab.candidate.fixed.achieved_hpwl - r.achieved_hpwl << "}\n";
    return o.str();
}

// Build the overlay only while formatting the report, after the copper writers.
// A diagnostic failure must neither replace the legal result nor publish an unchecked path.
std::string conflict_preview_json(const Board& board, const RouteResult& result, const RouterOptions& opt,
                                  const std::string& name) {
    std::ostringstream json;
    json.imbue(std::locale::classic());
    json << std::setprecision(17) << "{\"apply_allowed\":false,\"net\":" << json_str(name);
    auto unavailable = [&](const std::string& reason) {
        return json.str() + ",\"reason\":" + json_str(reason) + "}";
    };
    const int net = board.net_index(name);
    if (net < 0) return unavailable("Unknown net");
    if (result.nets.at(net).complete()) return unavailable("No open connection");

    const auto groups = detail::joined_pad_groups(board, result);
    ConflictPathGrid grid{-1, -1, {}, {}};
    for (int pad : board.nets[net].pads) {
        if (groups.at(pad) < 0) continue;
        if (grid.source_pad < 0) grid.source_pad = pad;
        else if (groups[pad] != groups[grid.source_pad]) {
            grid.target_pad = pad;
            break;
        }
    }
    if (grid.target_pad < 0) return unavailable("No disconnected pad groups");
    const auto& from = board.pads[grid.source_pad];
    const auto& to = board.pads[grid.target_pad];
    // Bound the full-run search independently of board size. The engine adds
    // both terminals to the axes and sorts and deduplicates the coordinates.
    auto axis = [&](double a, double b) {
        std::vector<double> points{(a + b) / 2};
        for (double centre : {a, b})
            for (int offset : {-16, -4, -1, 1, 4, 16})
                points.push_back(centre + offset * result.grid_um);
        return points;
    };
    grid.x_um = axis(from.pos.x, to.pos.x);
    grid.y_um = axis(from.pos.y, to.pos.y);
    ConflictPathPreview draft;
    try {
        draft = preview_conflict_path(board, result, grid, opt);
    } catch (const std::logic_error& e) {
        return unavailable(e.what());
    }
    if (draft.path.empty()) return unavailable("No path on the preview grid");

    auto location = [&](Vec2 point, int layer) {
        json << "\"x_um\":" << point.x << ",\"y_um\":" << point.y
             << ",\"layer\":" << json_str(board.layers.at(layer).name);
    };
    json << ",\"source\":" << json_str(from.ref + "-" + from.pin)
         << ",\"target\":" << json_str(to.ref + "-" + to.pin) << ",\"path\":[";
    const char* sep = "";
    for (const auto& v : draft.path) {
        json << sep << "{";
        location(v.position, v.layer);
        json << "}";
        sep = ",";
    }
    json << "],\"conflict_count\":" << draft.markers.size() << ",\"markers\":[";
    constexpr const char* kinds[] = {"clearance", "short", "keepout", "hole", "edge"};
    sep = "";
    for (const auto& m : draft.markers) {
        json << sep << "{";
        location(m.position, m.layer);
        json << ",\"kind\":" << json_str(kinds[static_cast<int>(m.kind)])
             << ",\"object\":" << json_str(m.object) << ",\"id\":" << json_str(m.id)
             << ",\"net\":" << (m.net < 0 ? "null" : json_str(board.nets.at(m.net).name)) << "}";
        sep = ",";
    }
    return json.str() + "]}";
}

int check_heights(const KiCadPcb& pcb, const HeightPlan& plan, std::ostream& out) {
    const auto placement = extract_placement_board(pcb);
    const auto heights = resolve_part_heights(pcb, placement, plan);
    const auto board = build_placer_board_from_placement(placement, pcb);
    std::ostringstream json;
    json.imbue(std::locale::classic());
    json << std::setprecision(17) << "{\"parts\":[";
    std::size_t known = 0, above = 0;
    bool incomplete = false;
    for (std::size_t i = 0; i < board.parts.size(); ++i) {
        const auto& part = board.parts[i];
        const auto& h = heights.at(part);
        json << (i ? "," : "") << "{\"ref\":" << json_str(part.ref) << ",\"uuid\":" << json_str(part.uuid)
             << ",\"side\":\"" << (part.side == PlacerSide::Front ? "Front" : "Back")
             << "\",\"source\":" << json_str(h.source) << ",\"height_mm\":";
        if (h.mm) {
            ++known;
            json << *h.mm;
        } else {
            json << "null";
        }
        json << ",\"checks\":[";
        bool first = true;
        for (std::size_t j = 0; j < heights.areas.size(); ++j) {
            const auto& area = heights.areas[j];
            if (!height_area_applies(part, area)) continue;
            const bool over = h.mm && *h.mm > area.max_mm;
            if (over) ++above;
            if (!h.mm) incomplete = true;
            json << (first ? "" : ",") << "{\"area\":" << j << ",\"max_mm\":" << area.max_mm
                 << ",\"result\":\"" << (!h.mm ? "unknown" : over ? "above" : "within") << "\"}";
            first = false;
        }
        json << "]}";
    }
    json << "],\"known\":" << known << ",\"total\":" << board.parts.size() << ",\"above\":" << above << "}\n";
    out << json.str();
    return above ? kExitDrcFailed : incomplete ? kExitPartial : kExitOk;
}

int run_coordinate_query(const std::string& input, const std::string& spec, bool via, const RouterOptions& opt,
                         const std::vector<RuleFloor>& floors, std::ostream& out, std::ostream& err) {
    const auto at = spec.rfind('@');
    const auto comma = spec.find(',', at);
    const auto last = spec.find(',', comma == std::string::npos ? comma : comma + 1);
    Vec2 p;
    double radius = 0;
    const double pitch = opt.grid_um > 0 ? opt.grid_um : 100;
    if (at == 0 || at == std::string::npos || last == std::string::npos || last + 1 == spec.size() ||
        !to_double(spec.substr(at + 1, comma - at - 1), p.x) || !valid_length_um(std::abs(p.x)) ||
        !to_double(spec.substr(comma + 1, last - comma - 1), p.y) || !valid_length_um(std::abs(p.y)) ||
        (via && (!to_double(spec.substr(last + 1), radius) || !valid_length_um(radius)))) {
        err << "error: Use " << (via ? "NET@X,Y,R" : "NET@X,Y,LAYER") << " with distances in micrometres.\n";
        return kExitUsage;
    }
    if (via && (pitch < 0.001 || radius / pitch > 500)) {
        err << "error: Use a pitch of at least 0.001 um and a radius of at most 500 grid steps.\n";
        return kExitUsage;
    }

    Board board;
    try {
        board = read_dsn(read_file(input));
    } catch (const std::exception& e) {
        err << "error: " << e.what() << "\n";
        return kExitError;
    }
    for (const auto& w : board.warnings) err << "warning: " << w << "\n";
    for (const auto& w : apply_rule_floors(board, floors)) err << "warning: " << w << "\n";
    const int net = board.net_index(spec.substr(0, at));
    const int layer = via ? -1 : board.layer_index(spec.substr(last + 1));
    if (net < 0 || (!via && layer < 0)) {
        err << "error: Unknown " << (net < 0 ? "net" : "layer") << " in the coordinate query.\n";
        return kExitUsage;
    }
    const auto& n = board.nets[net];
    if (via && (n.via < 0 || board.layers.size() < 2)) {
        err << "error: The net needs a through via and at least two copper layers.\n";
        return kExitUsage;
    }

    const auto rules = detail::with_margin(opt);
    // Each candidate is the only new piece of copper. Only fixed copper can own an aperture first.
    for (const auto& claim : detail::contested_mask_claims(board, {}, rules, true)) {
        auto& mask = board.keepouts[claim.keepout];
        mask.claimable = false;
        mask.allowed_net = claim.keep;
    }
    const detail::StaticChecker checker(board, rules);
    const double diameter = via ? board.vias[n.via].diameter : n.width;
    const double drill = via ? board.vias[n.via].drill : 0;
    std::vector<Violation> violations;
    std::vector<detail::ClearanceHit> hits;
    checker.check(net, layer, via, Shape::circle(p, diameter / 2), drill, violations, &hits);

    std::ostringstream json;
    json.imbue(std::locale::classic());
    json << std::setprecision(17) << "{\"query\":" << (via ? "\"via_sites\"" : "\"point\"")
         << ",\"net\":" << json_str(n.name) << ",\"x_um\":" << p.x << ",\"y_um\":" << p.y;
    if (via) {
        const auto& padstack = board.vias[n.via];
        const auto sites = detail::query_via_sites(checker, net, padstack, p, radius, pitch);
        json << ",\"via\":" << json_str(padstack.name) << ",\"diameter_um\":" << diameter
             << ",\"drill_um\":" << drill << ",\"radius_um\":" << radius << ",\"grid_um\":" << pitch
             << ",\"sites\":[";
        for (std::size_t i = 0; i < sites.size(); ++i)
            json << (i ? "," : "") << "{\"x_um\":" << sites[i].x << ",\"y_um\":" << sites[i].y << "}";
        json << "]";
    } else {
        json << ",\"layer\":" << json_str(board.layers[layer].name) << ",\"width_um\":" << diameter;
    }
    json << ",\"status\":" << (violations.empty() ? "\"legal\"" : "\"blocked\"") << ",\"blockers\":[";
    for (std::size_t i = 0; i < hits.size(); ++i) {
        const auto& hit = hits[i];
        const auto* item = hit.item;
        const Pad* pad = item && item->pad_index >= 0 ? &board.pads[item->pad_index] : nullptr;
        json << (i ? "," : "") << "{\"kind\":" << json_str(item ? detail::obstacle_kind(*item) : "outline")
             << ",\"reason\":" << json_str(hit.reason)
             << ",\"net\":" << (item && item->net >= 0 ? json_str(board.nets[item->net].name) : "null")
             << ",\"pad\":" << (pad ? json_str(pad->ref + "-" + pad->pin) : "null")
             << ",\"name\":" << (item && !item->name.empty() ? json_str(item->name) : "null")
             << ",\"layer\":" << (item && item->layer >= 0 ? json_str(board.layers[item->layer].name) : "null")
             << ",\"distance_um\":" << hit.distance << ",\"required_um\":" << hit.required
             << ",\"shortfall_um\":" << std::max(0.0, hit.required - hit.distance) << "}";
    }
    out << json.str() << "]}\n";
    return out ? kExitOk : kExitError;
}

bool add_via_spans(Board& board, const std::vector<std::string>& specs, std::ostream& err) {
    auto& rules = board.via_span_rules;
    const int nl = static_cast<int>(board.layers.size());
    const auto original = board.vias.size();
    for (const auto& spec : specs) {
        const auto parsed = parse_via_span_spec(board, spec);
        if (!parsed.ok) {
            err << "error: --via-span " << spec << ": " << parsed.error << "\n";
            return false;
        }
        const auto& rule = parsed.rule;
        if (match_drill_pair(rules, rule.kind, rule.resolved_span(nl), "", nl)) {
            err << "error: Duplicate via span " << spec << "\n";
            return false;
        }
        rules.drill_pairs.push_back(rule);
        if (rule.kind == ViaKind::Through) {
            for (const auto& via : board.vias) {
                if (via.kind != ViaKind::Through) continue;
                if (via.diameter < rule.min_diameter_um || via.drill < rule.min_drill_um) {
                    err << "error: The dimensions of " << via.name << " are less than the --via-span limits.\n";
                    return false;
                }
            }
            continue;
        }

        ViaPadstack via;
        via.kind = rule.kind;
        via.top = via.layer_from = rule.layer_from;
        via.bot = via.layer_to = rule.layer_to;
        via.diameter = rule.min_diameter_um;
        via.drill = rule.min_drill_um;
        if (via.diameter == 0 && via.drill == 0 && original == 1) {
            via.diameter = board.vias.front().diameter;
            via.drill = board.vias.front().drill;
        }
        if (!(via.drill > 0 && via.diameter > via.drill)) {
            err << "error: Specify a diameter and a smaller drill size for --via-span " << spec << "\n";
            return false;
        }
        std::ostringstream name;
        name.imbue(std::locale::classic());
        name << "Via[" << via.top << "-" << via.bot << "]_" << std::setprecision(15)
             << via.diameter << ":" << via.drill << "_um";
        via.name = name.str();
        if (std::any_of(board.vias.begin(), board.vias.end(), [&](const auto& v) { return v.name == via.name; })) {
            err << "error: The via name already exists: " << via.name << "\n";
            return false;
        }
        board.vias.push_back(std::move(via));
    }
    for (const auto& issue : validate_via_span_rules(board)) {
        err << "error: --via-span " << issue.message << "\n";
        return false;
    }
    return true;
}

// A content ID for the bytes that the reader used. This is not a security check.
std::string input_revision(std::string_view bytes) {
    std::uint64_t hash = 14695981039346656037ULL;
    for (unsigned char byte : bytes) hash = (hash ^ byte) * 1099511628211ULL;
    std::ostringstream id;
    id.imbue(std::locale::classic());
    id << "fnv1a64:" << std::hex << std::setfill('0') << std::setw(16) << hash;
    return id.str();
}

std::string help_url(std::string_view code) {
    return "https://github.com/lfarrand/hyperroute/blob/main/docs/troubleshooting/" +
           std::string(finding_symptom(code)) + ".md";
}

void print_help_link(std::ostream& err, std::string_view code) {
    err << code << ": " << help_url(code) << "\n";
}

struct InputReport {
    std::string input, revision;
    std::vector<std::string> completed;

    std::string json(const std::vector<detail::InputFault>& faults,
                     const RuleCoverageReport* rule_coverage = nullptr) const {
        std::ostringstream s;
        auto fields = [&](const detail::InputFault& fault) {
            s << "\"code\": " << json_str(fault.code) << ", \"object\": " << json_str(fault.object)
              << ", \"message\": " << json_str(fault.message);
        };
        s << "{\"ok\": " << (faults.empty() ? "true" : "false")
          << ", \"version\": " << json_str(KR_VERSION)
          << ", \"commit\": " << json_str(KR_BUILD_COMMIT)
          << ", \"input\": " << json_str(input)
          << ", \"input_revision\": " << (revision.empty() ? "null" : json_str(revision));
        if (!faults.empty()) {
            s << ", ";
            fields(faults.front());
        }
        s << ", \"completed_outputs\": [";
        for (std::size_t i = 0; i < completed.size(); ++i)
            s << (i ? ", " : "") << json_str(completed[i]);
        s << "], \"faults\": [";
        for (std::size_t i = 0; i < faults.size(); ++i) {
            s << (i ? ", {" : "{");
            fields(faults[i]);
            s << "}";
        }
        s << "]";
        if (rule_coverage) s << ", \"rule_coverage\": " << format_rule_coverage_json(*rule_coverage);
        s << "}\n";
        return s.str();
    }

    int fail(const std::string& report, std::ostream& err, const std::string& code,
             const std::string& object, const std::string& message) const {
        if (!report.empty())
            write_atomic_bytes(report, json({{code, object, message}}), {input, object}, "report", err);
        return kExitError;
    }
};

// Parsing stops at the first unknown option. A report can follow it, so
// protect all other arguments, including paths we have not parsed yet.
void report_unknown_option(const std::vector<std::string>& args, std::size_t index, const std::string& report,
                           const std::string& message, std::ostream& err) {
    const auto flag = std::find(args.begin(), args.end(), "--report");
    if (flag == args.end() || flag + 1 == args.end()) return;
    // An earlier flag can be the literal value of another option such as --skip-net.
    if (flag < args.begin() + index && report.empty()) return;
    const auto& path = *(flag + 1);
    if (path.empty() || path.starts_with('-') || std::find(flag + 1, args.end(), "--report") != args.end()) return;
#ifdef _WIN32
    if (path.ends_with('.') || path.ends_with(' ')) return;
#endif
    std::vector<fs::path> protected_paths;
    for (const auto& arg : args) {
        if (&arg == &path || arg.empty()) continue;
        protected_paths.emplace_back(arg);
        if (arg.starts_with('@')) protected_paths.emplace_back(arg.substr(1));
        if (native_extension(arg)) {
            protected_paths.push_back(fs::path(arg).replace_extension(".kicad_pro"));
            protected_paths.push_back(fs::path(arg).replace_extension(".kicad_dru"));
        }
    }
    if (check_no_path_alias(path, "--report", protected_paths, err))
        InputReport{}.fail(path, err, "input.invalid", args[index], message);
}

struct NativeAction {
    std::string pair, cache, swap_contract, swap_permutation, swap_change_record, swap_pairs, swap_bus_pins;
    int trial_threads = 1;
    std::string apply_swap_record, revert_swap_record, compare_schematic_netlist;
    std::vector<SwappablePinGroup> groups;
    bool infer = false;
    bool preflight = false;
    bool swap_channels = false;

    bool checks_swap() const {
        return !swap_contract.empty() || !swap_permutation.empty() || swap_channels ||
               !swap_pairs.empty() || !swap_bus_pins.empty() || !swap_change_record.empty();
    }
    bool applies_swap_record() const { return !apply_swap_record.empty() || !revert_swap_record.empty(); }
    bool compares_netlist() const { return !compare_schematic_netlist.empty(); }
    bool active() const {
        return preflight || infer || !cache.empty() || !pair.empty() || !groups.empty() || checks_swap() ||
               applies_swap_record() || compares_netlist();
    }

    bool add_group(const std::string& spec) {
        const auto colon = spec.find(':');
        if (colon == 0 || colon == std::string::npos) return false;
        SwappablePinGroup group;
        group.name = spec;
        group.ref = spec.substr(0, colon);
        std::size_t start = colon + 1;
        while (true) {
            const auto comma = spec.find(',', start);
            const auto pad = spec.substr(start, comma - start);
            if (pad.empty() || pad.find_first_of(" \t\r\n:") != std::string::npos ||
                std::find(group.pads.begin(), group.pads.end(), pad) != group.pads.end()) return false;
            group.pads.push_back(pad);
            if (comma == std::string::npos) break;
            start = comma + 1;
        }
        if (group.pads.size() < 2 || group.ref.find_first_of(" \t\r\n,") != std::string::npos) return false;
        for (const auto& other : groups) {
            if (other.ref != group.ref) continue;
            for (const auto& pad : group.pads)
                if (std::find(other.pads.begin(), other.pads.end(), pad) != other.pads.end()) return false;
        }
        groups.push_back(std::move(group));
        return true;
    }
};

// Each command that uses the board edge says which shapes it cannot read (plan item 377).
void print_outline_warnings(const KiCadPcb& pcb, std::ostream& err, bool placement = false) {
    for (const auto& w : detail::outline_warnings(pcb, placement)) err << "warning: " << w << "\n";
}

std::string lookup_board_parts(const KiCadPcb& pcb, const std::string& path) {
    PartDataCache cache, matches;
    std::string error;
    if (!cache.load_from_file(path, &error)) throw std::runtime_error(error);
    std::ostringstream json;
    json << "{\"schema_version\": 1, \"queries\": [";
    const char* sep = "";
    for (const auto& key : extract_board_part_queries(pcb)) {
        const auto* record = cache.peek(key);
        if (record && !matches.put(*record, false, &error)) throw std::runtime_error(error);
        const char* status = !record ? "missing" : record->not_found ? "not_found" : "found";
        json << sep << "{\"key\": " << json_str(canonical_part_key(key)) << ", \"status\": " << json_str(status)
             << ", \"references\": [";
        for (std::size_t i = 0; i < key.references.size(); ++i)
            json << (i ? ", " : "") << json_str(key.references[i]);
        json << "]}";
        sep = ", ";
    }
    json << "], \"cache\": " << matches.serialize_canonical_json() << "}\n";
    return json.str();
}

std::string pair_swap_report(const std::string& group, const PairSwapSelection& result,
                             const std::string& change_json) {
    const auto score = [](const PairSwapScore& trial) {
        return "{\"opens\": " + std::to_string(trial.opens) + ", \"total_abs_skew_nm\": " +
               std::to_string(trial.total_abs_skew_nm) + "}";
    };
    return "{\n  \"schema_version\": 1,\n  \"group\": " + json_str(group) +
           ",\n  \"original\": " + score(result.original) + ",\n  \"proposed\": " + score(result.proposed) +
           ",\n  \"selected\": " + (result.selected.moves.empty() ? "\"original\"" : "\"proposed\"") +
           ",\n  \"change_record\": " + change_json + "}\n";
}

int run_native_action(const NativeAction& action, const std::string& input, const std::string& output,
                      const std::string& report, std::ostream& out, std::ostream& err) {
    const bool allows_output = !action.pair.empty() || !action.groups.empty() || action.swap_channels ||
                               !action.swap_pairs.empty() || !action.swap_bus_pins.empty() ||
                               !action.swap_change_record.empty() || action.applies_swap_record();
    if (!native_extension(input) ||
        (!output.empty() && (!native_extension(output) || !allows_output))) {
        err << "error: Use --input FILE.kicad_pcb. Only a pair, pin or channel change permits --output FILE.kicad_pcb.\n";
        return kExitUsage;
    }
    if (action.applies_swap_record() && output.empty()) {
        err << "error: --apply-swap-record and --revert-swap-record require --output FILE.kicad_pcb.\n";
        return kExitUsage;
    }
    if (!action.swap_bus_pins.empty()) {
        if (action.swap_contract.empty() || action.swap_channels || !action.swap_pairs.empty() ||
            !action.swap_permutation.empty()) {
            err << "error: Use --swap-bus-pins with --swap-contract and no other swap operation.\n";
            return kExitUsage;
        }
    } else if (!action.swap_pairs.empty()) {
        if (action.swap_contract.empty() || action.swap_channels) {
            err << "error: Use --swap-pairs with --swap-contract and without --swap-channels.\n";
            return kExitUsage;
        }
    } else if (action.swap_channels) {
        if (action.swap_contract.empty()) {
            err << "error: Use --swap-channels with --swap-contract.\n";
            return kExitUsage;
        }
    } else if (action.checks_swap() && (action.swap_contract.empty() || action.swap_permutation.empty())) {
        err << "error: Use --swap-contract and --swap-permutation together.\n";
        return kExitUsage;
    }
    std::vector<fs::path> paths = {input, fs::path(input).replace_extension(".kicad_pro"),
                                  fs::path(input).replace_extension(".kicad_dru"), action.cache,
                                  action.swap_contract, action.swap_permutation, action.apply_swap_record,
                                  action.revert_swap_record, action.compare_schematic_netlist};
#ifdef _WIN32
    if (report.ends_with('.') || report.ends_with(' ')) {
        err << "error: --report must not end with a period or space on Windows\n";
        return kExitUsage;
    }
    if (action.swap_change_record.ends_with('.') || action.swap_change_record.ends_with(' ')) {
        err << "error: --swap-change-record must not end with a period or space on Windows\n";
        return kExitUsage;
    }
#endif
    if (!output.empty() && !report.empty() && same_output_name(output, report)) {
        err << "error: --report must not alias --output\n";
        return kExitUsage;
    }
    if (!action.swap_change_record.empty()) {
        if (!output.empty() && same_output_name(action.swap_change_record, output)) {
            err << "error: --swap-change-record must not alias --output\n";
            return kExitUsage;
        }
        if (!report.empty() && same_output_name(action.swap_change_record, report)) {
            err << "error: --swap-change-record must not alias --report\n";
            return kExitUsage;
        }
        if (!check_no_path_alias(action.swap_change_record, "--swap-change-record", paths, err)) return kExitUsage;
        paths.emplace_back(action.swap_change_record);
    }
    if (!check_no_path_alias(output, "--output", paths, err)) return kExitUsage;
    if (!output.empty()) paths.emplace_back(output);
    if (!check_no_path_alias(report, "--report", paths, err)) return kExitUsage;

    InputReport status{input, {}, {}};
    std::string json, board_text, selection_change_json;
    bool ok = true;
    bool parsed = false;
    try {
        const auto bytes = read_file(input);
        if (action.preflight || !report.empty()) status.revision = input_revision(bytes);
        const auto pcb = read_kicad_pcb(bytes);
        parsed = true;
        if (action.preflight) {
            RuleCoverageReport coverage;
            const auto faults = detail::preflight(pcb, input, &coverage);
            json = status.json(faults, &coverage);
            ok = faults.empty();
            for (const auto& fault : faults)
                err << fault.code << ": " << fault.object << ": " << fault.message << " " << help_url(fault.code) << "\n";
            for (const auto& diag : coverage.diagnostics)
                if (diag.severity == "warning" && diag.code == "preflight.dsn-clearance-override")
                    err << "warning: " << diag.code << ": " << diag.object << ": " << diag.message << "\n";
        } else if (action.infer) {
            json = infer_circuit_currents(build_infer_circuit_from_kicad_pcb(pcb)).to_json();
        } else if (!action.cache.empty()) {
            json = lookup_board_parts(pcb, action.cache);
        } else if (!action.pair.empty()) {
            const auto rules = load_kicad_design_rules(input);
            const auto result = tune_diff_pair_skew_by_name(pcb, action.pair, &rules);
            json = format_diff_pair_tune_report_json(result);
            ok = result.ok;
            board_text = result.tuned_pcb_text;
        } else if (!action.swap_bus_pins.empty()) {
            const auto contract = parse_swap_contract_json(read_file(action.swap_contract));
            DruEngineConfig config;
            config.raw_dru_text = load_companion_dru_text(input);
            pin_permutation::SearchOptions options;
            options.threads = action.trial_threads;
            const auto result = pin_permutation::select(pcb, contract, action.swap_bus_pins,
                                                        load_kicad_design_rules(input), config, options);
            const auto change = build_swap_change_record(pcb, result.selected, &board_text, false);
            selection_change_json = format_swap_change_record_json(change);
            ok = change.accepted;
            json = "{\n  \"schema_version\": 1,\n  \"group\": " + json_str(action.swap_bus_pins) +
                   ",\n  \"original_opens\": " + std::to_string(result.original.opens) +
                   ",\n  \"selected_opens\": " + std::to_string(result.best.opens) +
                   ",\n  \"trials\": " + std::to_string(result.trials) +
                   ",\n  \"connections_tried\": " + std::to_string(result.connections_tried) +
                   ",\n  \"change_record\": " + selection_change_json + "}\n";
        } else if (!action.swap_pairs.empty()) {
            const auto contract = parse_swap_contract_json(read_file(action.swap_contract));
            std::optional<std::vector<SwapMove>> moves;
            if (!action.swap_permutation.empty()) moves = parse_swap_permutation_json(read_file(action.swap_permutation));
            const auto result = select_pair_swap(pcb, contract, action.swap_pairs, moves, load_kicad_design_rules(input));
            const auto change = build_swap_change_record(pcb, result.selected, &board_text, false);
            selection_change_json = format_swap_change_record_json(change);
            ok = change.accepted;
            json = ok ? pair_swap_report(action.swap_pairs, result, selection_change_json) : selection_change_json;
        } else if (action.swap_channels) {
            const auto contract = parse_swap_contract_json(read_file(action.swap_contract));
            SwapRecord record;
            if (!action.swap_permutation.empty()) {
                const auto moves = parse_swap_permutation_json(read_file(action.swap_permutation));
                record = verify_swap_permutation(pcb, contract, moves);
            } else {
                record = optimize_channel_swaps(pcb, contract);
            }
            json = format_swap_record_json(record);
            ok = record.accepted;
            if (ok && !output.empty()) {
                const auto applied = apply_verified_swap_to_pcb(pcb, contract, record.moves);
                if (!applied.referee_report.passed) {
                    throw std::runtime_error("The swapped board did not pass the input integrity check.");
                }
                board_text = applied.swapped_pcb_text;
            }
        } else if (action.checks_swap()) {
            const auto contract = parse_swap_contract_json(read_file(action.swap_contract));
            const auto moves = parse_swap_permutation_json(read_file(action.swap_permutation));
            const auto record = verify_swap_permutation(pcb, contract, moves);
            if (!action.swap_change_record.empty()) {
                const auto change = build_swap_change_record(pcb, record, &board_text);
                json = format_swap_change_record_json(change);
                ok = change.accepted;
            } else {
                json = format_swap_record_json(record);
                ok = record.accepted;
            }
        } else if (action.applies_swap_record()) {
            const bool is_revert = !action.revert_swap_record.empty();
            const std::string& rec_path = is_revert ? action.revert_swap_record : action.apply_swap_record;
            const auto rec = parse_swap_change_record_json(read_file(rec_path));
            if (!rec.accepted) {
                throw std::invalid_argument("cannot apply a refused swap change record");
            }
            const auto& dir = is_revert ? rec.inverse : rec.forward;
            const std::string sha_before = input_sha256(pcb.raw_text);
            board_text = apply_swap_direction_to_pcb_text(pcb.raw_text, dir, true);
            const std::string sha_after = input_sha256(board_text);
            const std::string& expected_sha = is_revert ? rec.board_sha256_before : rec.board_sha256_after;
            const bool matches_expected = !expected_sha.empty() && sha_after == expected_sha;
            std::ostringstream os;
            os.imbue(std::locale::classic());
            os << "{\n"
               << "  \"schema_version\": 1,\n"
               << "  \"action\": \"" << (is_revert ? "revert" : "apply") << "\",\n"
               << "  \"applied\": true,\n"
               << "  \"assignments_applied\": " << dir.final_assignments.size() << ",\n"
               << "  \"board_sha256_before\": " << json_str(sha_before) << ",\n"
               << "  \"board_sha256_after\": " << json_str(sha_after) << ",\n"
               << "  \"expected_sha256\": " << json_str(expected_sha) << ",\n"
               << "  \"matches_expected_sha256\": " << (matches_expected ? "true" : "false") << "\n"
               << "}\n";
            json = os.str();
            ok = true;
        } else if (action.compares_netlist()) {
            const auto netlist = parse_kicad_schematic_netlist(read_file(action.compare_schematic_netlist));
            const auto cmp = compare_schematic_netlist_with_board(netlist, pcb);
            json = format_schematic_board_comparison_json(cmp);
            ok = cmp.matched;
        } else {
            const auto plan = optimize_pin_swaps(pcb, action.groups);
            json = format_pin_swap_eco_json(plan);
            ok = plan.refusals.empty();
            if (ok && !output.empty()) board_text = apply_pin_swaps_to_pcb_text(pcb.raw_text, plan);
        }
    } catch (const std::exception& e) {
        err << "error: " << e.what() << "\n";
        const std::string code = parsed ? "operation.failed" : status.revision.empty() ? "input.read" : "input.invalid";
        if (action.preflight && report.empty()) out << status.json({{code, input, e.what()}});
        print_help_link(err, code);
        return status.fail(report, err, code, parsed && !action.cache.empty() ? action.cache : input, e.what());
    }
    if (!action.swap_change_record.empty() &&
        !write_atomic_bytes(action.swap_change_record, selection_change_json.empty() ? json : selection_change_json,
                            paths, "swap change record", err)) {
        return kExitError;
    }
    if (report.empty()) {
        out << json;
    } else if (!write_atomic_bytes(report, json, paths, "report", err)) {
        return kExitError;
    }
    if (action.preflight) return ok ? kExitOk : kExitError;
    if (!ok) {
        err << "error: The operation failed. See the JSON report. The output board did not change.\n";
        return kExitPartial;
    }
    if (!output.empty() && !write_atomic_bytes(output, board_text, paths, "board", err)) {
        print_help_link(err, "output.write");
        return status.fail(report, err, "output.write", output, "Cannot write the board.");
    }
    return kExitOk;
}

struct WhatIf {
    std::set<std::string> refs;
    bool dnp = false;
    std::string_view conflict;
};

// The same options apply to both runs. Discard each route after verification.
// Excluded pads have net -1, so the verifier checks even their former net.
struct WhatIfCounts {
    int connections, routed, off_board, vias;
    double length_mm, seconds;
};

WhatIfCounts what_if_counts(const Board& board, const RouterOptions& opt) {
    const auto result = route_board(board, opt);
    if (result.stopped_early) throw std::runtime_error("The what-if route stopped early.");
    if (!verify_routes(board, result, opt).empty())
        throw std::runtime_error("New copper failed the what-if clearance check.");
    return {result.connections, result.connections_routed, result.connections_off_board,
            result.audit.vias, result.audit.track_mm, result.seconds};
}

void write_what_if_counts(std::ostream& out, const WhatIfCounts& a, const WhatIfCounts& b = {}) {
    const int connections = a.connections - b.connections;
    const int routed = a.routed - b.routed;
    out << "{\"connections\": " << connections << ", \"connections_routed\": " << routed
        << ", \"opens\": " << connections - routed << ", \"connections_off_board\": " << a.off_board - b.off_board
        << ", \"vias\": " << a.vias - b.vias << ", \"length_mm\": " << a.length_mm - b.length_mm
        << ", \"seconds\": " << a.seconds - b.seconds << "}";
}

int run_what_if(WhatIf& request, const std::string& input, const std::string& pcb_in,
                const std::string& report, std::vector<fs::path>& paths, const RouterOptions& opt,
                std::ostream& out, std::ostream& err) {
    if (!request.conflict.empty()) {
        err << "error: The what-if report does not permit " << request.conflict << ".\n";
        return kExitUsage;
    }
    if (lower_extension(input) != ".dsn" || (!report.empty() && lower_extension(report) != ".json")) {
        err << "error: Use --input FILE.dsn and optionally --report FILE.json for a what-if report.\n";
        return kExitUsage;
    }
    if (!request.dnp && !pcb_in.empty()) {
        err << "error: Use --pcb-in only with --without-dnp for a what-if report.\n";
        return kExitUsage;
    }
    if (request.dnp && !native_extension(pcb_in)) {
        err << "error: --without-dnp needs --pcb-in FILE.kicad_pcb.\n";
        return kExitUsage;
    }
    paths.emplace_back(input);
    if (!pcb_in.empty()) {
        paths.emplace_back(pcb_in);
        paths.push_back(fs::path(pcb_in).replace_extension(".kicad_pro"));
        paths.push_back(fs::path(pcb_in).replace_extension(".kicad_dru"));
    }
    if (!check_no_path_alias(report, "--report", paths, err)) return kExitUsage;

    InputReport status{input, {}, {}};
    const auto fail = [&](const std::string& code, const std::string& object, const std::string& message) {
        err << "error: " << object << ": " << message << "\n";
        print_help_link(err, code);
        return status.fail(report, err, code, object, message);
    };
    const char* board_error = "input.read";
    const std::string* source = &input;
    try {
        const auto bytes = read_file(input);
        if (!report.empty()) status.revision = input_revision(bytes);
        board_error = "input.invalid";
        Board board = read_dsn(bytes);
        if (!board.pins_not_found.empty())
            return fail("input.nets", input, "The DSN has missing pins. Correct the pins before the comparison.");
        if (board.input) {
            const auto check = eligibility(*board.input, InputOperation::Route);
            if (!check.allowed()) {
                const auto& issue = check.reasons.front();
                return fail(refusal_code(issue.fact), issue.object.empty() ? input : issue.object, issue.message);
            }
        }
        if (request.dnp) {
            source = &pcb_in;
            board_error = "input.read";
            const auto companion = read_file(pcb_in);
            board_error = "input.invalid";
            const auto pcb = read_kicad_pcb(companion);
            for (const auto& fp : pcb.footprints) {
                if (!read_footprint_power(pcb, fp).dnp) continue;
                if (fp.reference.empty()) return fail("input.invalid", pcb_in, "A DNP footprint has no reference.");
                request.refs.insert(fp.reference);
            }
        }
        auto missing = request.refs;
        for (const auto& pad : board.pads) missing.erase(pad.ref);
        if (!missing.empty())
            return fail("input.invalid", *missing.begin(), "No DSN pad has this reference.");

        source = &input;
        board_error = "operation.failed";
        const auto before = what_if_counts(board, opt);
        const int skipped = exclude_part_terminals(board, request.refs);
        const auto after = what_if_counts(board, opt);
        std::ostringstream json;
        json << std::setprecision(17) << "{\n  \"mode\": \"what-if\",\n  \"excluded_parts\": [";
        const char* sep = "";
        for (const auto& ref : request.refs) {
            json << sep << json_str(ref);
            sep = ", ";
        }
        json << "],\n  \"nets_skipped_single_pad\": " << skipped << ",\n  \"before\": ";
        write_what_if_counts(json, before);
        json << ",\n  \"after\": ";
        write_what_if_counts(json, after);
        json << ",\n  \"delta\": ";
        write_what_if_counts(json, after, before);
        json << "\n}\n";
        if (report.empty()) out << json.str();
        else if (!write_atomic_bytes(report, json.str(), paths, "report", err)) return kExitError;
        return kExitOk;
    } catch (const std::exception& e) {
        return fail(board_error, *source, e.what());
    }
}

struct TrackLengths {
    std::vector<double> layer;
    double inner = 0, total = 0;

    TrackLengths(const RouteResult& result, std::size_t n) : layer(n) {
        for (const auto& net : result.nets)
            for (const auto& wire : net.wires)
                for (std::size_t i = 1; i < wire.pts.size(); ++i)
                    layer.at(wire.layer) += norm(wire.pts[i] - wire.pts[i - 1]);
        for (std::size_t l = 0; l < n; ++l) {
            total += layer[l];
            if (l > 0 && l + 1 < n) inner += layer[l];
        }
    }
};

std::string pour_cost_json(const Board& board, const std::vector<double>& cover, const RouterOptions& opt,
                           const RouteResult& result, const RoutingPlan* plan) {
    const auto n = board.layers.size();
    auto costs = [&](const RouterOptions& options) {
        auto values = detail::PolicyContext::build(board, options).layer_cost_scale;
        values.resize(n, 1.0);
        return values;
    };
    const auto effective = costs(opt);
    const TrackLengths after(result, n);
    RouterOptions reference = opt;
    reference.poured_inner_layers = 0;
    std::optional<TrackLengths> before;
    std::string source;
    if (result.stopped_early) {
        source = "stopped";
    } else if (!opt.poured_inner_layers || effective == costs(reference)) {
        source = "same_costs";
        before = after;
    } else if (opt.time_limit_s > 0 || opt.checkpoint) {
        source = "time_limit_or_checkpoint";
    } else {
        // Measure the same job without the automatic cost. Only the requested
        // route can update the live view, progress stream or session.
        reference.live_view = nullptr;
        reference.progress = {};
        reference.log = {};
        reference.watchdog_log = {};
        RouteResult base;
        if (plan) {
            RoutingPlanRunnerOptions runner;
            runner.base_options = reference;
            if (reference.threads > 0) runner.threads_override = reference.threads;
            auto run = RoutingPlanRunner(std::move(runner)).run(board, *plan);
            if (!run.validation_errors.empty()) throw std::runtime_error(run.validation_errors.front().format());
            base = std::move(run.result);
        } else {
            base = route_board(board, reference);
        }
        source = base.stopped_early ? "stopped" : "route_without_pour_cost";
        if (!base.stopped_early) before.emplace(base, n);
    }
    std::ostringstream o;
    o << std::setprecision(15);
    auto share = [&](double length, double total) {
        if (total > 0) o << length / total;
        else o << "null";
    };
    o << "{\"reference\": " << json_str(source) << ", \"inner_share_before\": ";
    share(before ? before->inner : 0, before ? before->total : 0);
    o << ", \"inner_share_after\": ";
    share(after.inner, after.total);
    o << ", \"layers\": [";
    for (std::size_t l = 0; l < n; ++l) {
        o << (l ? ", " : "") << "{\"layer\": " << json_str(board.layers[l].name) << ", \"cover\": ";
        if (cover.empty()) o << "null";
        else o << cover[l];
        o << ", \"cost\": " << effective[l] << ", \"share_before\": ";
        share(before ? before->layer[l] : 0, before ? before->total : 0);
        o << ", \"share_after\": ";
        share(after.layer[l], after.total);
        o << "}";
    }
    o << "]}";
    return o.str();
}

// Board coordinates are micrometres; reports give millimetres, Y as in the DSN.
std::string mm(double um) {
    std::ostringstream o;
    o << std::fixed << std::setprecision(3) << um / 1000.0;
    return o.str();
}

// Plan item 23's counts of one phase, as a JSON object.
std::string repeats_json(const SearchRepeats& r) {
    std::ostringstream o;
    o << "{\"failed\": " << r.failed << ", \"failed_expansions\": " << r.failed_expansions
      << ", \"repeat_failed\": " << r.repeat_failed << ", \"repeat_failed_expansions\": " << r.repeat_failed_expansions
      << ", \"repeat_found\": " << r.repeat_found << ", \"repeat_found_expansions\": " << r.repeat_found_expansions
      << ", \"content_repeat_failed\": " << r.content_repeat_failed
      << ", \"content_repeat_failed_expansions\": " << r.content_repeat_failed_expansions
      << ", \"content_repeat_found\": " << r.content_repeat_found
      << ", \"content_repeat_found_expansions\": " << r.content_repeat_found_expansions
      << ", \"corridor_failed\": " << r.corridor_failed << ", \"corridor_failed_expansions\": " << r.corridor_failed_expansions
      << ", \"window_failed\": " << r.window_failed << ", \"window_failed_expansions\": " << r.window_failed_expansions
      << ", \"fallback_failed\": " << r.fallback_failed << ", \"fallback_failed_expansions\": " << r.fallback_failed_expansions
      << ", \"interior_failed\": " << r.interior_failed << ", \"interior_fallback_found\": " << r.interior_fallback_found
      << ", \"interior_fallback_expansions\": " << r.interior_fallback_expansions
      << ", \"skipped_same\": " << r.skipped_same << ", \"skipped_interior\": " << r.skipped_interior
      << ", \"skipped_backward\": " << r.skipped_backward << "}";
    return o.str();
}

std::string page_memory_json(const detail::SystemMemorySnapshot& m) {
    if (!m.valid) return "null";
    std::ostringstream o;
    o << "{\"total_phys_bytes\": " << m.total_phys_bytes << ", \"avail_phys_bytes\": " << m.avail_phys_bytes
      << ", \"avail_pagefile_bytes\": " << m.avail_pagefile_bytes
      << ", \"commit_total_bytes\": " << m.commit_total_bytes
      << ", \"commit_limit_bytes\": " << m.commit_limit_bytes
      << ", \"physical_available_bytes\": " << m.physical_available_bytes
      << ", \"process_private_bytes\": " << m.process_private_bytes << "}";
    return o.str();
}

std::string page_event_json(const detail::PageAllocEvent& e) {
    std::ostringstream o;
    o << "{\"seq\": " << e.seq << ", \"completion_seq\": " << e.completion_seq << ", \"in_flight\": " << e.in_flight
      << ", \"name\": " << json_str(e.name) << ", \"bytes\": " << e.bytes << ", \"mapped_bytes\": " << e.mapped_bytes
      << ", \"large_granted\": " << (e.large_granted ? "true" : "false")
      << ", \"injected\": " << (e.injected ? "true" : "false") << ", \"os_error\": " << e.os_error
      << ", \"duration_us\": " << e.duration_us
      << ", \"cumulative_large_bytes_before\": " << e.cumulative_large_bytes_before
      << ", \"cumulative_large_bytes\": " << e.cumulative_large_bytes
      << ", \"memory\": " << page_memory_json(e.memory) << "}";
    return o.str();
}

// What --large-pages obtained (RouteResult::large_pages; plan item 34), with additive
// allocation-attempt and refusal diagnostics when --large-pages was requested.
std::string large_pages_json(const LargePagesReport& lp, const detail::PageStats* diag) {
    std::ostringstream o;
    o << "{\"requested\": " << (lp.requested ? "true" : "false") << ", \"status\": " << json_str(lp.status)
      << ", \"page_bytes\": " << lp.page_bytes << ", \"bytes\": " << lp.bytes
      << ", \"large_bytes\": " << lp.large_bytes << ", \"arrays\": [";
    for (std::size_t i = 0; i < lp.arrays.size(); ++i) {
        const PageArrayReport& a = lp.arrays[i];
        o << (i ? ", " : "") << "{\"name\": " << json_str(a.name) << ", \"blocks\": " << a.blocks
          << ", \"bytes\": " << a.bytes << ", \"large_blocks\": " << a.large_blocks
          << ", \"large_bytes\": " << a.large_bytes << ", \"refused\": " << a.refused << "}";
    }
    o << "]";
    if (lp.requested && diag) {
        o << ", \"setup_error\": ";
        if (diag->setup_error)
            o << "{\"call\": " << json_str(diag->setup_error->call) << ", \"os_error\": " << diag->setup_error->os_error << "}";
        else
            o << "null";
        o << ", \"first_refusal\": ";
        if (diag->first_refusal) o << page_event_json(*diag->first_refusal);
        else o << "null";
        o << ", \"events\": [";
        for (std::size_t i = 0; i < diag->events.size(); ++i)
            o << (i ? ", " : "") << page_event_json(diag->events[i]);
        o << "]";
    }
    o << "}";
    return o.str();
}

// --converge LIST into ConvergenceOptions. Returns what is wrong with the list, or nothing.
std::string parse_converge(const std::string& list, ConvergenceOptions& cv) {
    std::size_t at = 0;
    while (at <= list.size()) {
        const std::size_t comma = std::min(list.find(',', at), list.size());
        const std::string item = list.substr(at, comma - at);
        at = comma + 1;
        const std::size_t eq = item.find('=');
        const std::string name = item.substr(0, eq);
        const bool counted = name == "handoff" || name == "tail-partial" || name == "big-partial";
        if (counted) {
            const std::string digits = eq == std::string::npos ? std::string() : item.substr(eq + 1);
            if (digits.empty() || digits.size() > 6 || digits.find_first_not_of("0123456789") != std::string::npos)
                return "'" + name + "' needs a count, as in " + name + "=4";
            const int count = std::stoi(digits);
            if (count < 1) return "'" + name + "' needs a count of at least 1";
            (name == "handoff" ? cv.endgame_handoff : name == "tail-partial" ? cv.tail_partial : cv.big_partial) = count;
        } else if (name != "order" && name != "two-phase" && name != "spread" && name != "decay" && name != "soft-margin") {
            return "unknown experiment '" + item +
                   "' (order, handoff=N, tail-partial=N, big-partial=N, two-phase, spread, decay, soft-margin)";
        } else if (eq != std::string::npos) {
            return "'" + name + "' takes no value";
        } else if (name == "order") {
            cv.conflict_order = true;
        } else if (name == "two-phase") {
            cv.two_phase = true;
        } else if (name == "spread") {
            cv.history_spread = true;
        } else if (name == "decay") {
            cv.history_decay = true;
        } else {
            cv.soft_margin = true;
        }
    }
    return std::string();
}

}  // namespace

std::string detail::gpu_json(const gpu::Report& report) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    const auto text_or_null = [](const std::string& s) { return s.empty() ? std::string("null") : json_str(s); };
    const auto flag = [](gpu::Flag f) { return f == gpu::Flag::Unknown ? "null" : f == gpu::Flag::Yes ? "true" : "false"; };
    o << "{\"schema_version\": 1, \"status\": " << json_str(report.status)
      << ", \"reason\": " << text_or_null(report.reason) << ", \"engine\": " << json_str(report.engine)
      << ", \"device\": ";
    if (report.device) {
        const auto& f = report.device->flags;
        const auto known = [](std::uint64_t n) { return n ? std::to_string(n) : std::string("null"); };
        o << "{\"name\": " << json_str(report.device->name) << ", \"driver\": " << text_or_null(report.device->driver)
          << ", \"flags\": {\"unified_memory\": " << flag(f.unified_memory)
          << ", \"max_buffer_bytes\": " << known(f.max_buffer_bytes) << ", \"ray_traversal\": " << flag(f.ray_traversal)
          << ", \"int64\": " << flag(f.int64) << ", \"atomics64\": " << flag(f.atomics64)
          << ", \"float64\": " << flag(f.float64) << ", \"conservative_raster\": " << flag(f.conservative_raster)
          << ", \"watchdog\": " << flag(f.watchdog) << ", \"watchdog_limit_ms\": " << known(f.watchdog_ms) << "}}";
    } else {
        o << "null";
    }
    o << ", \"workloads\": [";
    for (std::size_t i = 0; i < report.workloads.size(); ++i) {
        const auto& w = report.workloads[i];
        o << (i ? ", " : "") << "{\"name\": " << json_str(w.name) << ", \"class\": \"" << static_cast<char>(w.result_class)
          << "\", \"variant\": " << json_str(w.variant) << ", \"selection\": " << json_str(w.selection)
          << ", \"batches\": " << w.batches << ", \"results_used\": " << w.results_used << ", \"variants\": [";
        for (std::size_t k = 0; k < w.variants.size(); ++k) {
            const auto& v = w.variants[k];
            o << (k ? ", " : "") << "{\"name\": " << json_str(v.name) << ", \"permitted\": " << (v.permitted ? "true" : "false")
              << ", \"reason\": " << text_or_null(v.reason) << ", \"class_test\": "
              << (!v.class_test ? "null" : *v.class_test ? "\"passed\"" : "\"failed\"") << ", \"calibration_us\": ";
            if (v.calibration_us) o << *v.calibration_us;
            else o << "null";
            o << "}";
        }
        o << "]}";
    }
    o << "]}";
    return o.str();
}

std::string detail::quality_json(const detail::RouteQuality& quality) {
    std::ostringstream out;
    out << std::setprecision(12);
    auto ratio = [&](double numerator, double denominator) {
        if (denominator > 0) out << numerator / denominator;
        else out << "null";
    };
    auto counts = [&](const detail::QualityCounts& q) {
        out << "{\"connections\": " << q.connections << ", \"segments\": " << q.segments
            << ", \"bends\": " << q.bends << ", \"right_angle_corners\": " << q.right
            << ", \"acute_corners\": " << q.acute << ", \"jogs\": " << q.jogs
            << ", \"bends_per_connection\": ";
        ratio(q.bends, q.connections);
        out << ", \"segments_per_connection\": ";
        ratio(q.segments, q.connections);
        out << ", \"wrong_way_share\": ";
        ratio(q.wrong, q.length);
        out << ", \"vias_per_connection\": [" << q.via_bins[0] << ", " << q.via_bins[1]
            << ", " << q.via_bins[2] << ", " << q.via_bins[3] << "], \"two_pad_vias\": {";
        const char* sep = "";
        for (auto [vias, count] : q.two_pad_vias) {
            out << sep << '"' << vias << "\": " << count;
            sep = ", ";
        }
        out << "}, \"bus_coherence\": ";
        ratio(q.bus_ordered, q.bus_length);
        out << ", \"pair_uncoupled_mm\": ";
        ratio(q.pair_uncoupled, q.pair_length > 0 ? 1000 : 0);
        out << "}";
    };
    out << "{\"board\": ";
    counts(quality.board);
    out << ", \"classes\": {";
    const char* sep = "";
    for (const auto& [name, q] : quality.classes) {
        out << sep << json_str(name) << ": ";
        counts(q);
        sep = ", ";
    }
    out << "}}";
    return out.str();
}

namespace {

std::string copper_audit_json(const CopperAudit& a) {
    std::ostringstream o;
    o << std::fixed << std::setprecision(3)
      << "{\"vias\": " << a.vias
      << ", \"segments\": " << a.segments
      << ", \"track_mm\": " << a.track_mm
      << ", \"right_angle_corners\": " << a.right_angle_corners
      << ", \"acute_corners\": " << a.acute_corners
      << ", \"stubs\": " << a.stubs
      << ", \"vias_in_smd_pads\": " << a.vias_in_smd_pads
      << ", \"width_changes_neckdown\": " << a.width_changes_neckdown
      << ", \"width_changes_other\": " << a.width_changes_other
      << ", \"close_run_mm\": " << a.close_run_mm << "}";
    return o.str();
}

std::string portfolio_json(const PortfolioReport& p) {
    std::ostringstream o;
    o << std::fixed << std::setprecision(3)
      << "{\"size\": " << p.size
      << ", \"winner_index\": " << p.winner_index
      << ", \"winner_label\": " << json_str(p.winner_label)
      << ", \"attempts\": [";
    for (std::size_t i = 0; i < p.attempts.size(); ++i) {
        const auto& a = p.attempts[i];
        o << (i ? ",\n    " : "\n    ")
          << "{\"index\": " << a.index
          << ", \"label\": " << json_str(a.label)
          << ", \"routed\": " << a.routed
          << ", \"connections\": " << a.connections
          << ", \"violations\": " << a.violations
          << ", \"vias\": " << a.vias
          << ", \"track_mm\": " << a.track_mm
          << ", \"expansions\": " << a.expansions
          << ", \"seconds\": " << a.seconds
          << ", \"stopped_early\": " << (a.stopped_early ? "true" : "false") << "}";
    }
    o << (p.attempts.empty() ? "]}" : "\n  ]}");
    return o.str();
}

std::string bus_lane_orders_json(const BusLaneOrderReport& b) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::fixed << std::setprecision(3)
      << "{\"enabled\": " << (b.enabled ? "true" : "false")
      << ", \"clusters\": " << b.clusters
      << ", \"winner_index\": " << b.winner_index
      << ", \"winner_label\": " << json_str(b.winner_label)
      << ", \"budget_per_order\": " << b.budget_per_order
      << ", \"attempts\": [";
    for (std::size_t i = 0; i < b.attempts.size(); ++i) {
        const auto& a = b.attempts[i];
        o << (i ? ",\n    " : "\n    ")
          << "{\"index\": " << a.index
          << ", \"label\": " << json_str(a.label)
          << ", \"routed\": " << a.routed
          << ", \"connections\": " << a.connections
          << ", \"violations\": " << a.violations
          << ", \"vias\": " << a.vias
          << ", \"track_mm\": " << a.track_mm
          << ", \"expansions\": " << a.expansions
          << ", \"budget_stopped\": " << (a.budget_stopped ? "true" : "false") << "}";
    }
    o << (b.attempts.empty() ? "]}" : "\n  ]}");
    return o.str();
}

std::string power_planes_json(const PowerPlanePlanReport& pp) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o << std::fixed << std::setprecision(3)
      << "{\"enabled\": " << (pp.enabled ? "true" : "false")
      << ", \"stitching_vias_placed\": " << pp.stitching_vias_placed
      << ", \"return_vias_placed\": " << pp.return_vias_placed
      << ", \"islands_detected\": " << pp.islands_detected
      << ", \"islands_stitched\": " << pp.islands_stitched
      << ", \"islands_remaining\": " << pp.islands_remaining
      << ", \"bridge_vias_placed\": " << pp.bridge_vias_placed
      << ", \"bridge_wires_placed\": " << pp.bridge_wires_placed
      << ", \"starved_thermals_detected\": " << pp.starved_thermals_detected
      << ", \"starved_thermals_relaxed\": " << pp.starved_thermals_relaxed
      << ", \"starved_thermals_upgraded\": " << pp.starved_thermals_upgraded
      << ", \"bridge_channels_detected\": " << pp.bridge_channels_detected
      << ", \"auto_outer_rollback\": " << (pp.auto_outer_rollback ? "true" : "false")
      << ", \"solid_pad_overrides\": [";
    for (std::size_t i = 0; i < pp.solid_pad_overrides.size(); ++i) {
        const auto& sp = pp.solid_pad_overrides[i];
        o << (i ? ", " : "")
          << "{\"ref\": " << json_str(sp.ref)
          << ", \"pin\": " << json_str(sp.pin)
          << ", \"net\": " << json_str(sp.net_name)
          << ", \"layer\": " << json_str(sp.layer_name)
          << ", \"valid_spokes\": " << sp.valid_spokes << "}";
    }
    o << "], \"thermal_pad_overrides\": [";
    for (std::size_t i = 0; i < pp.thermal_pad_overrides.size(); ++i) {
        const auto& tp = pp.thermal_pad_overrides[i];
        o << (i ? ", " : "")
          << "{\"ref\": " << json_str(tp.ref)
          << ", \"pin\": " << json_str(tp.pin)
          << ", \"net\": " << json_str(tp.net_name)
          << ", \"layer\": " << json_str(tp.layer_name)
          << ", \"thermal_gap_um\": " << tp.thermal_gap_um
          << ", \"thermal_bridge_width_um\": " << tp.thermal_bridge_width_um
          << ", \"valid_spokes_before\": " << tp.valid_spokes_before
          << ", \"valid_spokes_after\": " << tp.valid_spokes_after << "}";
    }
    o << "], \"split_bridge_channels\": [";
    for (std::size_t i = 0; i < pp.split_bridge_channels.size(); ++i) {
        const auto& ch = pp.split_bridge_channels[i];
        o << (i ? ", " : "")
          << "{\"net\": " << json_str(ch.net_name)
          << ", \"layer\": " << json_str(ch.layer_name)
          << ", \"distance_um\": " << ch.distance_um << "}";
    }
    o << "], \"zones\": [";
    for (std::size_t i = 0; i < pp.zones.size(); ++i) {
        const auto& z = pp.zones[i];
        o << (i ? ",\n    " : "\n    ")
          << "{\"net\": " << json_str(z.net_name)
          << ", \"layer\": " << json_str(z.layer_name)
          << ", \"topology\": " << json_str(plane_topology_name(z.topology))
          << ", \"priority\": " << z.priority
          << ", \"connect_pads\": " << json_str(z.connect_pads_mode)
          << ", \"clearance_um\": " << z.clearance_um
          << ", \"min_thickness_um\": " << z.min_thickness_um
          << ", \"thermal_gap_um\": " << z.thermal_gap_um
          << ", \"thermal_bridge_width_um\": " << z.thermal_bridge_width_um
          << ", \"copper_thickness_um\": " << z.copper_thickness_um
          << ", \"copper_thickness_source\": " << json_str(z.copper_thickness_source)
          << ", \"area_mm2\": " << z.area_mm2
          << ", \"surviving_coverage\": " << z.surviving_coverage
          << ", \"total_pads\": " << z.total_pads
          << ", \"direct_pads\": " << z.direct_pads
          << ", \"served_pads\": " << z.served_pads
          << ", \"via_tap_count\": " << z.via_tap_count
          << ", \"shared_via_count\": " << z.shared_via_count
          << ", \"outside_pads\": " << z.outside_pads
          << ", \"declared_current_a\": " << z.declared_current_a
          << ", \"required_vias\": " << z.required_vias
          << ", \"parallel_vias_added\": " << z.parallel_vias_added
          << ", \"islands_detected\": " << z.islands_detected
          << ", \"islands_stitched\": " << z.islands_stitched
          << ", \"islands_remaining\": " << z.islands_remaining
          << ", \"starved_thermals_detected\": " << z.starved_thermals_detected
          << ", \"starved_thermals_relaxed\": " << z.starved_thermals_relaxed
          << ", \"starved_thermals_upgraded\": " << z.starved_thermals_upgraded << "}";
    }
    o << (pp.zones.empty() ? "]" : "\n  ]") << ", \"notes\": [";
    for (std::size_t i = 0; i < pp.notes.size(); ++i) {
        o << (i ? ", " : "") << json_str(pp.notes[i]);
    }
    o << "]}";
    return o.str();
}

std::string current_sizing_json(const CurrentSizingReport& cs) {
    std::ostringstream o;
    o << std::fixed << std::setprecision(3)
      << "{\"enabled\": " << (cs.enabled ? "true" : "false")
      << ", \"default_temp_rise_c\": " << cs.default_temp_rise_c
      << ", \"stitching_vias_placed\": " << cs.stitching_vias_placed
      << ", \"return_vias_placed\": " << cs.return_vias_placed
      << ", \"entries\": [";
    for (std::size_t i = 0; i < cs.entries.size(); ++i) {
        const auto& e = cs.entries[i];
        o << (i ? ",\n    " : "\n    ")
          << "{\"net\": " << json_str(e.net);
        if (!e.from_pin.empty()) o << ", \"from\": " << json_str(e.from_pin);
        if (!e.to_pin.empty()) o << ", \"to\": " << json_str(e.to_pin);
        o << ", \"status\": " << json_str(e.status)
          << ", \"has_declared_current\": " << (e.has_declared_current ? "true" : "false")
          << ", \"declared_current_a\": " << e.declared_current_a
          << ", \"temp_rise_c\": " << e.temp_rise_c
          << ", \"ambient_temp_c\": " << e.ambient_temp_c
          << ", \"governing_layer\": " << json_str(e.governing_layer)
          << ", \"copper_thickness_um\": " << e.copper_thickness_um
          << ", \"thickness_source\": " << json_str(e.thickness_source)
          << ", \"required_width_um\": " << e.required_width_um
          << ", \"effective_width_um\": " << e.effective_width_um
          << ", \"required_vias\": " << e.required_vias
          << ", \"placed_vias\": " << e.placed_vias
          << ", \"parallel_vias_added\": " << e.parallel_vias_added
          << ", \"effective_ampacity_a\": " << e.effective_ampacity_a
          << ", \"ampacity_margin\": " << e.ampacity_margin
          << ", \"routing_choice\": " << json_str(e.routing_choice)
          << ", \"prefer_plane\": " << (e.prefer_plane ? "true" : "false")
          << ", \"plane_recommendation\": " << json_str(e.plane_recommendation);
        if (!e.unresolved_reason.empty()) o << ", \"unresolved_reason\": " << json_str(e.unresolved_reason);
        o << "}";
    }
    o << (cs.entries.empty() ? "]" : "\n  ]") << ", \"notes\": [";
    for (std::size_t i = 0; i < cs.notes.size(); ++i) {
        o << (i ? ", " : "") << json_str(cs.notes[i]);
    }
    o << "]}";
    return o.str();
}

// Per-phase profile (RouteResult::phases), one object per phase.
std::string corridor_domain_json(const CorridorDomainProfile& d) {
    std::ostringstream o;
    o << "{\"confined_searches\": " << d.confined_searches << ", \"confined_expansions\": " << d.confined_expansions
      << ", \"max_cell_expansions\": " << d.max_cell_expansions
      << ", \"oracle_search_span_8\": " << d.oracle_search_span_8
      << ", \"oracle_net_span_8\": " << d.oracle_net_span_8
      << ", \"unordered_span_8\": " << d.unordered_span_8
      << ", \"unordered_concurrent_expansions\": " << d.unordered_concurrent_expansions
      << ", \"net_ordered_span_8\": " << d.net_ordered_span_8
      << ", \"net_ordered_concurrent_expansions\": " << d.net_ordered_concurrent_expansions
      << ", \"fixed_order_dag_span_8\": " << d.fixed_order_dag_span_8
      << ", \"fixed_order_dag_concurrent_expansions\": " << d.fixed_order_dag_concurrent_expansions
      << ", \"fixed_order_batch_span_8\": " << d.fixed_order_batch_span_8
      << ", \"fixed_order_batch_concurrent_expansions\": " << d.fixed_order_batch_concurrent_expansions << "}";
    return o.str();
}

std::string corridors_json(const CorridorPassProfile& c) {
    std::ostringstream o;
    o << "{\"searches\": " << c.searches << ", \"expansions\": " << c.expansions
      << ", \"corridor_searches\": " << c.corridor_searches << ", \"corridor_expansions\": " << c.corridor_expansions
      << ", \"window_searches\": " << c.window_searches << ", \"window_expansions\": " << c.window_expansions
      << ", \"full_board_searches\": " << c.full_board_searches
      << ", \"full_board_expansions\": " << c.full_board_expansions
      << ", \"max_search_expansions\": " << c.max_search_expansions
      << ", \"max_net_expansions\": " << c.max_net_expansions
      << ", \"strict_corridor\": " << corridor_domain_json(c.strict_corridor)
      << ", \"confined_domain\": " << corridor_domain_json(c.confined_domain)
      << ", \"expanded_footprint\": " << corridor_domain_json(c.expanded_footprint)
      << ", \"path_footprint\": " << corridor_domain_json(c.path_footprint) << "}";
    return o.str();
}

std::string phases_json(const Board& board, const RouteResult& res) {
    std::ostringstream o;
    o << "[";
    for (std::size_t i = 0; i < res.phases.size(); ++i) {
        const PhaseProfile& p = res.phases[i];
        o << (i ? ",\n    " : "\n    ") << "{\"phase\": " << json_str(p.name) << ", \"seconds\": " << p.seconds
          << ", \"expansions\": " << p.expansions << ", \"searches\": " << p.searches
          << ", \"coarse_expansions\": " << p.coarse_expansions << ", \"batches\": " << p.batches
          << ", \"batched_nets\": " << p.batched_nets << ", \"solo_reroutes\": " << p.solo_reroutes
          << ", \"parallel_expansions\": " << p.parallel_expansions << ", \"repeats\": " << repeats_json(p.repeats)
          << ", \"conflict_nets\": " << p.conflict_nets << ", \"at_once_nets\": " << p.at_once_nets
          << ", \"pool_tasks\": " << p.pool_tasks << ", \"pool_stolen\": " << p.pool_stolen
          << ", \"worker_busy_seconds\": [";
        for (std::size_t t = 0; t < p.worker_busy_seconds.size(); ++t)
            o << (t ? ", " : "") << p.worker_busy_seconds[t];
        o << "]";
        const auto& b = p.bounds;
        if (b.wave_build_seconds || b.wave_tables || b.distance_tables) {
            o << ", \"table_bounds\": {\"wave_peak_bytes\": " << b.wave_peak_bytes
              << ", \"wave_tables\": " << b.wave_tables << ", \"wave_lookups\": " << b.wave_lookups
              << ", \"own_corrections\": " << b.own_corrections << ", \"wave_build_seconds\": " << b.wave_build_seconds
              << ", \"seconds_excluding_wave_build\": " << p.seconds - b.wave_build_seconds
              << ", \"distance_tables\": " << b.distance_tables << ", \"distance_bytes\": " << b.distance_bytes
              << ", \"distance_table_bytes\": " << (b.distance_tables ? b.distance_bytes / b.distance_tables : 0)
              << ", \"distance_worker_seconds\": " << b.distance_worker_seconds << "}";
        }
        // Plan item 13: units of the second chance and of repair tried ahead (PhaseProfile).
        o << ", \"speculation\": {\"units\": " << p.spec_units << ", \"used\": " << p.spec_used
          << ", \"used_expansions\": " << p.spec_used_expansions << ", \"wasted_expansions\": "
          << p.spec_wasted_expansions << ", \"mismatches\": " << p.spec_mismatches << "}";
        if (p.budget_limit >= 0) {
            o << ", \"budget\": {\"limit\": " << p.budget_limit << ", \"used_before\": " << p.budget_used_before
              << ", \"used_after\": " << p.budget_used_after << ", \"units\": [";
            for (std::size_t k = 0; k < p.budget_units.size(); ++k) {
                const auto& u = p.budget_units[k];
                const char* state = "admitted";
                if (u.state == PhaseProfile::BudgetUnit::denied) state = "denied";
                if (u.state == PhaseProfile::BudgetUnit::unvisited) state = "unvisited";
                o << (k ? ", " : "") << "{\"net\": " << json_str(board.nets[u.net].name) << ", \"pass\": " << u.pass
                  << ", \"state\": " << json_str(state) << ", \"used_before\": " << u.used_before
                  << ", \"spent\": " << u.spent << ", \"inner_denials\": " << u.inner_denials << "}";
            }
            o << "]}";
        }
        if (!p.nets.empty()) {
            // One array per net, in the columns "net_columns" names (RouterOptions::profile_nets).
            o << ", \"net_columns\": [\"order\", \"net\", \"batch\", \"x0\", \"y0\", \"x1\", \"y1\", "
                 "\"expansions\", \"solo_expansions\", \"solo\", \"inside\", \"complete\", \"read\", \"route_old\", "
                 "\"route_new\"], \"nets\": [";
            for (std::size_t n = 0; n < p.nets.size(); ++n) {
                const NetTask& t = p.nets[n];
                // The windows in full: tools/ready_set.py repeats the router's own overlap test on them.
                o << (n ? ", " : "") << "[" << t.order << ", " << t.net << ", " << t.batch << ", " << std::setprecision(17)
                  << t.window[0] << ", " << t.window[1] << ", " << t.window[2] << ", " << t.window[3]
                  << std::setprecision(6) << ", " << t.expansions << ", "
                  << t.solo_expansions << ", " << (t.solo ? 1 : 0) << ", " << (t.inside ? 1 : 0) << ", "
                  << (t.complete ? 1 : 0);
                for (const int* bx : {t.read, t.route_old, t.route_new})
                    o << ", [" << bx[0] << ", " << bx[1] << ", " << bx[2] << ", " << bx[3] << "]";
                o << "]";
            }
            o << "]";
        }
        if (!p.conflicts.empty()) {
            // The nets still in conflict when the pass ended (RouterOptions::profile_nets; plan
            // item 28), for tools/convergence.py. The hash is a string: it does not fit a double.
            o << ", \"conflict_columns\": [\"net\", \"name\", \"vertices\", \"x0\", \"y0\", \"x1\", \"y1\", "
                 "\"cells_hash\"], \"conflicts\": [";
            for (std::size_t n = 0; n < p.conflicts.size(); ++n) {
                const NetConflict& c = p.conflicts[n];
                const std::size_t ni = static_cast<std::size_t>(c.net);
                o << (n ? ", " : "") << "[" << c.net << ", " << json_str(ni < board.nets.size() ? board.nets[ni].name : std::string())
                  << ", " << c.vertices << ", " << c.box[0] << ", " << c.box[1] << ", " << c.box[2] << ", " << c.box[3]
                  << ", \"" << c.cells_hash << "\"]";
            }
            o << "]";
        }
        if (p.corridors.active) {
            o << ", \"corridors\": " << corridors_json(p.corridors);
        }
        if (p.cleanup_choices) {
            auto box = [&](const std::array<int, 4>& b) { o << "[" << b[0] << "," << b[1] << "," << b[2] << "," << b[3] << "]"; };
            o << ", \"cleanup_choices\": [";
            for (std::size_t k = 0; k < p.cleanup_choices->size(); ++k) {
                const auto& c = (*p.cleanup_choices)[k];
                o << (k ? ", " : "") << "{\"net\": " << c.net << ", \"revision\": " << c.revision
                  << ", \"outcome\": " << json_str(c.outcome) << ", \"old_vias\": " << c.old_vias
                  << ", \"old_routed\": " << c.old_routed << ", \"old_length_cells\": " << c.old_length;
                if (c.outcome != "empty" && c.outcome != "no_vias" && c.outcome != "conflicted") {
                    o << ", \"proposed_vias\": " << c.proposed_vias << ", \"proposed_routed\": " << c.proposed_routed
                      << ", \"proposed_length_cells\": " << c.proposed_length << ", \"route_ns\": " << c.route_ns
                      << ", \"expansions\": " << c.expansions << ", \"rollback_ns\": " << c.rollback_ns
                      << ", \"refreshed_conflicts\": " << c.refreshed_conflicts << ", \"old_box\": ";
                    box(c.old_box);
                    o << ", \"proposed_box\": ";
                    box(c.proposed_box);
                    o << ", \"search_window\": ";
                    box(c.search_window);
                }
                o << "}";
            }
            o << "]";
        }
        if (p.endgame_attempts) {
            auto write_work = [&](const std::optional<EndgameWork>& work) {
                if (work)
                    o << "{\"route_ns\": " << work->route_ns << ", \"expansions\": " << work->expansions << "}";
                else
                    o << "null";
            };
            o << ", \"endgame_attempts\": [";
            for (std::size_t k = 0; k < p.endgame_attempts->size(); ++k) {
                const auto& choice = (*p.endgame_attempts)[k];
                o << (k ? ", " : "") << "{\"net\": " << choice.net << ", \"has_seed\": "
                  << (choice.has_seed ? "true" : "false") << ", \"seeded\": ";
                write_work(choice.seeded);
                o << ", \"whole\": ";
                write_work(choice.whole);
                o << ", \"kept\": " << json_str(choice.kept) << ", \"seed_to_fallback_ns\": ";
                if (choice.seed_to_fallback_ns) o << *choice.seed_to_fallback_ns;
                else o << "null";
                o << "}";
            }
            o << "]";
        }
        if (!p.via_attempts.empty()) {
            o << ", \"via_attempts\": [";
            for (std::size_t k = 0; k < p.via_attempts.size(); ++k) {
                const auto& a = p.via_attempts[k];
                o << (k ? ", " : "") << "{\"net\": " << json_str(a.net) << ", \"mode\": " << json_str(a.mode)
                  << ", \"outcome\": " << json_str(a.outcome) << ", \"old_vias\": " << a.old_vias
                  << ", \"new_vias\": " << a.new_vias << ", \"expansions\": " << a.expansions
                  << ", \"coarse_expansions\": " << a.coarse_expansions << ", \"searches\": " << a.searches << "}";
            }
            o << "]";
        }
        const auto& m = p.memory;
        o << ", \"memory\": {\"peak_working_set_bytes\": ";
        if (m.peak_working_set_bytes) o << *m.peak_working_set_bytes;
        else o << "null";
        o << ", \"grid_bytes\": " << m.grid_bytes << ", \"heuristic_bytes\": " << m.heuristic_bytes
          << ", \"scratch_bytes\": " << m.scratch_bytes << ", \"overlay_bytes\": " << m.overlay_bytes << "}";
        o << ", \"connection_attempts\": ";
        if (p.connection_attempts) {
            const char* sep = "{";
            for (const auto& [attempts, connections] : *p.connection_attempts) {
                o << sep << "\"" << attempts << "\": " << connections;
                sep = ", ";
            }
            o << (p.connection_attempts->empty() ? "{}" : "}");
        } else {
            o << "null";
        }
        if (!p.waves.empty()) {
            // Item 206: one array per negotiation pool dispatch (RouterOptions::profile_nets).
            o << ", \"wave_columns\": [\"net\", \"searches\", \"expansions\", \"solo_searches\", \"solo_expansions\"]"
                 ", \"waves\": [";
            for (std::size_t w = 0; w < p.waves.size(); ++w) {
                o << (w ? ", [" : "[");
                for (std::size_t k = 0; k < p.waves[w].size(); ++k) {
                    const auto& t = p.waves[w][k];
                    o << (k ? ", " : "") << "[" << t.net << ", " << t.searches << ", " << t.expansions
                      << ", " << t.solo_searches << ", " << t.solo_expansions << "]";
                }
                o << "]";
            }
            o << "]";
        }
        if (p.relax_rescue) o << ", \"relax_rescue\": " << p.relax_rescue->json();
        const auto& e = p.search_efficiency;
        o << ", \"crowded_source_reversals\": " << e.crowded_source_reversals;
        o << ", \"reachability_checks\": " << e.reachability_checks;
        o << ", \"reachability_aborts\": " << e.reachability_aborts;
        o << ", \"failed_strict_expansions\": " << e.failed_strict_expansions;
        o << ", \"search_mem_caps\": " << e.search_mem_caps;
        o << ", \"search_mem_windows\": " << e.search_mem_windows;
        o << ", \"search_mem_refusals\": " << e.search_mem_refusals;
        o << ", \"search_peak_bytes\": " << e.search_peak_bytes;
        o << "}";
    }
    o << (res.phases.empty() ? "]" : "\n  ]");
    return o.str();
}

// Plan item 81 (Step MC9): what --rnd-decompose and --parallel-endgame did. Written only when one
// of them is on, so a report without them is unchanged. A phase is listed when it has a count
// that is not zero. The regions and portals are one decomposition, so the total is the most any
// phase saw; waves, nets and deferred conflicts are summed over the phases.
std::string rnd_endgame_json(const RouterOptions& opt, const RouteResult& res) {
    int regions = 0, portals = 0;
    long long waves = 0, nets = 0, deferred = 0;
    std::ostringstream ph;
    bool first = true;
    for (const PhaseProfile& p : res.phases) {
        if (p.rnd_regions == 0 && p.rnd_portals_placed == 0 && p.parallel_endgame_waves == 0 &&
            p.parallel_endgame_nets == 0 && p.parallel_endgame_conflicts_deferred == 0)
            continue;
        regions = std::max(regions, p.rnd_regions);
        portals = std::max(portals, p.rnd_portals_placed);
        waves += p.parallel_endgame_waves;
        nets += p.parallel_endgame_nets;
        deferred += p.parallel_endgame_conflicts_deferred;
        ph << (first ? "" : ", ") << "{\"phase\": " << json_str(p.name) << ", \"rnd_regions\": " << p.rnd_regions
           << ", \"rnd_portals_placed\": " << p.rnd_portals_placed << ", \"waves\": " << p.parallel_endgame_waves
           << ", \"nets\": " << p.parallel_endgame_nets << ", \"conflicts_deferred\": "
           << p.parallel_endgame_conflicts_deferred << "}";
        first = false;
    }
    std::ostringstream o;
    o << "{\"rnd_decompose\": " << (opt.rnd_decompose ? "true" : "false") << ", \"parallel_endgame\": "
      << (opt.parallel_endgame ? "true" : "false") << ", \"rnd_regions\": " << regions
      << ", \"rnd_portals_placed\": " << portals << ", \"waves\": " << waves << ", \"nets\": " << nets
      << ", \"conflicts_deferred\": " << deferred << ", \"phases\": [" << ph.str() << "]}";
    return o.str();
}

std::string gpu_mis_json(const GpuMisNegotiateStats& g) {
    const auto& dev = g.selected_device;
    std::ostringstream o;
    o << "{\"enabled\": " << (g.enabled ? "true" : "false")
      << ", \"hip_compiled\": " << (g.hip_compiled ? "true" : "false")
      << ", \"hip_dispatched\": " << (g.hip_dispatched ? "true" : "false")
      << ", \"hip_chunks_dispatched\": " << g.hip_chunks_dispatched
      << ", \"min_candidates_threshold\": " << g.min_candidates_threshold
      << ", \"waves_evaluated\": " << g.waves_evaluated
      << ", \"waves_below_threshold\": " << g.waves_below_threshold
      << ", \"candidates_evaluated\": " << g.candidates_evaluated
      << ", \"edges_evaluated\": " << g.edges_evaluated
      << ", \"chunks_planned\": " << g.chunks_planned
      << ", \"max_chunk_candidates_observed\": " << g.max_chunk_candidates_observed
      << ", \"max_chunk_edges_observed\": " << g.max_chunk_edges_observed
      << ", \"max_chunk_estimated_ms\": " << g.max_chunk_estimated_ms
      << ", \"tdr_guard_satisfied\": " << (g.tdr_guard_satisfied ? "true" : "false")
      << ", \"selected_candidates\": " << g.selected_candidates
      << ", \"kept_previous_routes\": " << g.kept_previous_routes
      << ", \"sanitized_non_finite_scores\": " << g.sanitized_non_finite_scores
      << ", \"advisory_conflicts_rejected\": " << g.advisory_conflicts_rejected
      << ", \"advisory_invalid_indices_rejected\": " << g.advisory_invalid_indices_rejected
      << ", \"advisory_fallbacks\": " << g.advisory_fallbacks
      << ", \"selected_device\": {\"gpu_selected\": " << (dev.gpu_selected ? "true" : "false")
      << ", \"cpu_fallback\": " << (dev.cpu_fallback ? "true" : "false")
      << ", \"ordinal\": " << dev.ordinal
      << ", \"name\": " << json_str(dev.name)
      << ", \"arch\": " << json_str(dev.arch)
      << ", \"compute_units\": " << dev.compute_units
      << ", \"vram_bytes\": " << dev.vram_bytes
      << ", \"integrated\": " << (dev.integrated ? "true" : "false")
      << ", \"selection_reason\": " << json_str(dev.selection_reason)
      << ", \"adapters_probed\": " << dev.adapters_probed << "}}";
    return o.str();
}

std::string work_json(const WorkProfile& w) {
    std::ostringstream o;
    o << "{\"stamps\": " << w.stamps << ", \"stamp_seconds\": " << w.stamp_seconds
      << ", \"conflict_checks\": " << w.conflict_checks << ", \"conflict_seconds\": " << w.conflict_seconds
      << ", \"exact_edge_checks\": " << w.exact_edge_checks << ", \"edge_cache_lookups\": " << w.edge_cache_lookups
      << ", \"edge_cache_misses\": " << w.edge_cache_misses << ", \"class_edge_misses\": " << w.class_edge_misses
      << ", \"class_disk_lookups\": " << w.class_disk_lookups << ", \"class_disk_misses\": " << w.class_disk_misses
      << ", \"class_occupancy_lookups\": " << w.class_occupancy_lookups << ", \"class_occupancy_misses\": "
      << w.class_occupancy_misses << ", \"class_zone_skips\": " << w.class_zone_skips << ", \"class_free_skips\": "
      << w.class_free_skips
      << ", \"via_checks\": " << w.via_checks
      << ", \"spec_replicas\": " << w.spec_replicas << ", \"spec_replica_seconds\": " << w.spec_replica_seconds
      << ", \"search_table_capacity\": " << w.search_table_capacity << ", \"search_table_inserts\": " << w.search_table_inserts
      << ", \"search_table_drops\": " << w.search_table_drops
      << ", \"search_table_content_drops\": " << w.search_table_content_drops;
    const LegalityCounts& g = w.legality;
    o << ", \"legality\": {\"cell\": " << g.cell << ", \"cell_skippable\": " << g.cell_skippable
      << ", \"disk\": " << g.disk << ", \"disk_skippable\": " << g.disk_skippable
      << ", \"exact\": " << g.exact << ", \"exact_skippable\": " << g.exact_skippable
      << ", \"edge\": " << g.edge << ", \"edge_skippable\": " << g.edge_skippable
      << ", \"skippable_relaxed\": " << g.skippable_relaxed << "}";
    const auto& pc = w.potential;
    if (pc.verified || pc.overflow || pc.negative || pc.endpoints || pc.unproved) {
        o << ", \"learned_potential\": {\"verified\": " << pc.verified << ", \"evaluations\": " << pc.evaluations
          << ", \"stronger\": " << pc.stronger << ", \"fallback_overflow\": " << pc.overflow
          << ", \"fallback_negative\": " << pc.negative << ", \"fallback_endpoints\": " << pc.endpoints
          << ", \"fallback_unproved\": " << pc.unproved << "}";
    }
    const TargetFailureCounts& tf = w.target_failures;
    o << ", \"target_failures\": {\"failed_searches\": " << tf.failed_searches
      << ", \"failed_expansions\": " << tf.failed_expansions
      << ", \"under_1k\": " << tf.under_1k << ", \"under_1k_expansions\": " << tf.under_1k_expansions
      << ", \"under_10k\": " << tf.under_10k << ", \"under_10k_expansions\": " << tf.under_10k_expansions
      << ", \"under_100k\": " << tf.under_100k << ", \"under_100k_expansions\": " << tf.under_100k_expansions
      << ", \"over_100k\": " << tf.over_100k << ", \"over_100k_expansions\": " << tf.over_100k_expansions << "}"
      << (w.contract_nodes > 0 ? ", \"contract_nodes\": " + std::to_string(w.contract_nodes) : std::string())
      << ", \"global_nodes\": " << w.global_nodes << ", \"global_expansions\": " << w.global_expansions
      << ", \"global_seconds\": " << w.global_seconds;
    if (w.crew_profile) {
        const auto& c = *w.crew_profile;
        o << ", \"crew_profile\": {\"final_wait_ns\": " << c.final_wait_ns
          << ", \"phase_drain_sum_ns\": " << c.phase_drain_ns << ", \"preparing_at_final_wait\": " << c.preparing_at_final_wait
          << ", \"cancelled_queued\": " << c.cancelled_queued << ", \"cancelled_active\": " << c.cancelled_active
          << ", \"discarded_done\": " << c.discarded_done << ", \"cancel_to_done_sum_ns\": " << c.cancel_to_done_ns
          << ", \"pages_tracked\": " << (c.pages_tracked ? "true" : "false") << ", \"process_peak_private_bytes\": ";
        if (c.process_peak_private_bytes) o << *c.process_peak_private_bytes;
        else o << "null";
        o << ", \"replicas\": [";
        for (std::size_t i = 0; i < c.replicas.size(); ++i) {
            const auto& r = c.replicas[i];
            o << (i ? ", " : "") << "{\"prepared\": " << (r.prepared ? "true" : "false")
              << ", \"prepare_ns\": " << r.prepare_ns << ", \"sync_ns\": " << r.sync_ns << ", \"sync_calls\": " << r.sync_calls;
            if (c.pages_tracked) {
                o << ", \"peak_page_bytes\": " << r.peak_page_bytes << ", \"peak_by_array\": {";
                for (std::size_t a = 0; a < r.peak_by_array.size(); ++a)
                    o << (a ? ", " : "") << json_str(r.peak_by_array[a].first) << ": " << r.peak_by_array[a].second;
                o << "}";
            }
            o << "}";
        }
        o << "]}";
    }
    o << "}";
    return o.str();
}

std::string scratch_tiles_json(const ScratchTilesReport& st) {
    std::ostringstream o;
    o << "{\"scratch_mode\": \"" << st.scratch_mode
      << "\", \"contexts_ready\": " << st.contexts_ready
      << ", \"tiles_3d_total\": " << st.tiles_3d_total
      << ", \"tiles_2d_total\": " << st.tiles_2d_total
      << ", \"node_tiles_peak_sum\": " << st.node_tiles_peak_sum
      << ", \"node_tiles_peak_max\": " << st.node_tiles_peak_max
      << ", \"site_tiles_peak_sum\": " << st.site_tiles_peak_sum
      << ", \"occ_tiles_peak_sum\": " << st.occ_tiles_peak_sum
      << ", \"slab_bytes_total\": " << st.slab_bytes_total
      << ", \"dir_bytes_total\": " << st.dir_bytes_total
      << ", \"recycles\": " << st.recycles
      << ", \"slab_frees\": " << st.slab_frees
      << ", \"warm_reuses\": " << st.warm_reuses << "}";
    return o.str();
}

std::string escape_lanes_json(const Board& board, const EscapeLaneReport& rep) {
    auto layer_list = [&](const std::vector<int>& ls) {
        std::ostringstream lo;
        lo << "[";
        for (std::size_t i = 0; i < ls.size(); ++i) {
            const int l = ls[i];
            const std::string lname =
                (l >= 0 && static_cast<std::size_t>(l) < board.layers.size()) ? board.layers[static_cast<std::size_t>(l)].name
                                                                               : std::to_string(l);
            lo << (i ? ", " : "") << json_str(lname);
        }
        lo << "]";
        return lo.str();
    };
    std::ostringstream o;
    o << "{\"enabled\": " << (rep.enabled ? "true" : "false")
      << ", \"topology_first\": " << (rep.topology_first ? "true" : "false")
      << ", \"regions_bga\": " << rep.regions_bga
      << ", \"regions_connector\": " << rep.regions_connector
      << ", \"regions_irregular_skipped\": " << rep.regions_irregular_skipped
      << ", \"pads_escaped\": " << rep.pads_escaped
      << ", \"pads_used\": " << rep.pads_used
      << ", \"escape_vias\": " << rep.escape_vias
      << ", \"escape_vias_used\": " << rep.escape_vias_used
      << ", \"bus_inversions_before\": " << rep.bus_inversions_before
      << ", \"bus_inversions_after\": " << rep.bus_inversions_after
      << ", \"layers_used\": " << layer_list(rep.layers_used)
      << ", \"regions\": [";
    for (std::size_t i = 0; i < rep.regions.size(); ++i) {
        const EscapeLaneRegionReport& r = rep.regions[i];
        o << (i ? ",\n    " : "\n    ") << "{\"ref\": " << json_str(r.ref)
          << ", \"kind\": " << json_str(escape_region_kind_name(r.kind))
          << ", \"negotiable\": " << (r.negotiable ? "true" : "false")
          << ", \"skip_reason\": " << json_str(r.skip_reason)
          << ", \"rows\": " << r.rows << ", \"cols\": " << r.cols
          << ", \"pitch_x_um\": " << r.pitch_x_um << ", \"pitch_y_um\": " << r.pitch_y_um
          << ", \"channel_pitch_um\": " << r.channel_pitch_um
          << ", \"pads_total\": " << r.pads_total << ", \"pads_routable\": " << r.pads_routable
          << ", \"pads_escaped\": " << r.pads_escaped << ", \"pads_used\": " << r.pads_used
          << ", \"escape_vias\": " << r.escape_vias << ", \"escape_vias_used\": " << r.escape_vias_used
          << ", \"bus_inversions_before\": " << r.bus_inversions_before
          << ", \"bus_inversions_after\": " << r.bus_inversions_after
          << ", \"layers_used\": " << layer_list(r.layers_used) << "}";
    }
    o << (rep.regions.empty() ? "]}" : "\n  ]}");
    return o.str();
}

std::string searches_json(const RouteResult& res) {
    std::ostringstream o;
    o << "[";
    for (std::size_t i = 0; i < res.top_searches.size(); ++i) {
        const SearchProfile& s = res.top_searches[i];
        o << (i ? ",\n    " : "\n    ") << "{\"net\": " << json_str(s.net) << ", \"phase\": " << json_str(s.phase)
          << ", \"expansions\": " << s.expansions << ", \"window_cells\": " << s.window_cells
          << ", \"path_cells\": " << s.path_cells << ", \"found\": " << (s.found ? "true" : "false")
          << ", \"corridor\": " << (s.corridor ? "true" : "false") << "}";
    }
    o << (res.top_searches.empty() ? "]" : "\n  ]");
    return o.str();
}

// The per-phase profile as a table (-v). `counted_cost_first` is RouterOptions::count_cost_first:
// when it was asked for, its line is printed even if every count is zero, so that a run that
// tested nothing cannot be mistaken for one that did not count.
std::string profile_text(const RouteResult& res, bool counted_cost_first, bool counted_target_failures) {
    std::ostringstream o;
    o << "profile:\n";
    o << std::fixed << std::setprecision(3);
    for (const auto& p : res.phases) {
        o << "  " << std::left << std::setw(24) << p.name << std::right << std::setw(10) << p.seconds << " s"
          << std::setw(14) << p.expansions << " exp" << std::setw(9) << p.searches << " searches";
        if (p.batches > 0)
            o << ", " << p.batches << " batches of " << std::setprecision(1)
              << static_cast<double>(p.batched_nets) / p.batches << std::setprecision(3) << ", " << p.solo_reroutes
              << " solo, "
              << std::setprecision(1)
              << (p.expansions > 0 ? 100.0 * static_cast<double>(p.parallel_expansions) / p.expansions : 0.0)
              << std::setprecision(3) << "% in parallel batches";
        o << "\n";
    }
    SearchRepeats rep;
    long long exp = 0;
    for (const auto& p : res.phases) {
        rep += p.repeats;
        exp += p.expansions - p.coarse_expansions;
    }
    auto pct = [exp](long long e) { return exp > 0 ? 100.0 * static_cast<double>(e) / static_cast<double>(exp) : 0.0; };
    o << std::setprecision(1) << "  searches: " << rep.failed << " failed (" << pct(rep.failed_expansions)
      << "% of fine expansions); seen before, exactly: " << rep.repeat_failed << " failed (" << pct(rep.repeat_failed_expansions)
      << "%), " << rep.repeat_found << " found (" << pct(rep.repeat_found_expansions) << "%); by content: "
      << rep.content_repeat_failed << " failed (" << pct(rep.content_repeat_failed_expansions) << "%), "
      << rep.content_repeat_found << " found (" << pct(rep.content_repeat_found_expansions) << "%); fallbacks after an interior failure: "
      << rep.interior_failed << " (" << rep.interior_fallback_found << " found a path, " << pct(rep.interior_fallback_expansions)
      << "%); skipped as known to fail: " << rep.skipped_same << " repeated, " << rep.skipped_interior << " after an interior failure ("
      << rep.skipped_backward << " searching from the tree)\n"
      << std::setprecision(3);
    const WorkProfile& w = res.work;
    o << "  outside A*: " << w.stamps << " stamps (" << w.stamp_seconds << " s), " << w.conflict_checks
      << " conflict checks (" << w.conflict_seconds << " s); " << w.exact_edge_checks << " exact edge checks, "
      << w.edge_cache_lookups << " cached edge lookups (" << w.edge_cache_misses << " missed), " << w.via_checks << " via checks\n";
    const LegalityCounts& g = w.legality;
    if (counted_cost_first)
        o << "  legality tests a cost test first would skip (--count-cost-first): cell " << g.cell_skippable << " of "
          << g.cell << ", disk " << g.disk_skippable << " of " << g.disk << ", exact " << g.exact_skippable << " of "
          << g.exact << ", edge " << g.edge_skippable << " of " << g.edge << "; wrongly skippable "
          << g.skippable_relaxed << "\n";
    if (counted_target_failures) {
        const TargetFailureCounts& tf = w.target_failures;
        auto tpct = [tot = res.expansions](long long e) {
            return tot > 0 ? 100.0 * static_cast<double>(e) / static_cast<double>(tot) : 0.0;
        };
        o << std::setprecision(1) << "  failed searches from the target's end (--count-target-failures): "
          << tf.failed_searches << " failed (" << tpct(tf.failed_expansions) << "% of all expansions); <=1k: "
          << tf.under_1k << " (" << tpct(tf.under_1k_expansions) << "%), <=10k: " << tf.under_10k << " ("
          << tpct(tf.under_10k_expansions) << "%), <=100k: " << tf.under_100k << " (" << tpct(tf.under_100k_expansions)
          << "%), >100k: " << tf.over_100k << " (" << tpct(tf.over_100k_expansions) << "%)\n"
          << std::setprecision(3);
    }
    if (w.global_nodes > 0)
        o << "  global route: " << w.global_nodes << " coarse nodes, " << w.global_expansions << " coarse exp ("
          << w.global_seconds << " s)\n";
    return o.str();
}

// RouterOptions::profile_searches, as text.
std::string searches_text(const RouteResult& res) {
    std::ostringstream o;
    o << "most expensive searches:\n";
    for (const auto& s : res.top_searches)
        o << "  " << s.expansions << " expansions: net " << s.net << " (" << s.phase << "), window " << s.window_cells
          << " cells, " << (s.found ? "path " + std::to_string(s.path_cells) + " cells" : std::string("no path"))
          << (s.corridor ? ", corridor" : "") << "\n";
    return o.str();
}

std::string explain_json(const std::vector<UnroutedExplain>& ex) {
    std::ostringstream o;
    o << "[";
    for (std::size_t i = 0; i < ex.size(); ++i) {
        const auto& e = ex[i];
        o << (i ? ", " : "") << "{\"pad\": " << json_str(e.pad) << ", \"kind\": " << json_str(e.kind)
          << ", \"stage\": " << json_str(e.stage) << ", \"x_mm\": " << mm(e.where.x) << ", \"y_mm\": " << mm(e.where.y)
          << ", \"conflict_cells\": " << e.conflict_cells << ", \"reverse_cells\": " << e.reverse_cells << ", \"path_mm\": " << mm(e.path_mm * 1000.0)
          << ", \"path_vias\": " << e.path_vias << ", \"max_history\": " << e.max_history << ", \"blockers\": [";
        for (std::size_t k = 0; k < e.blockers.size(); ++k)
            o << (k ? ", " : "") << "{\"net\": " << json_str(e.blockers[k].net) << ", \"cells\": " << e.blockers[k].cells
              << ", \"reverse_cells\": " << e.blockers[k].reverse_cells << "}";
        o << "]";
        if (e.scoped_core.present) o << ", \"scoped_core\": " << scoped_core_to_json(e.scoped_core);
        o << "}";
    }
    o << "]";
    return o.str();
}

std::string removed_json(const Board& board, const RouteResult& res) {
    std::ostringstream o;
    o << "[";
    for (std::size_t i = 0; i < res.removed_copper.size(); ++i) {
        const RemovedCopper& r = res.removed_copper[i];
        o << (i ? ",\n    " : "\n    ") << "{\"net\": " << json_str(r.net >= 0 ? board.nets[r.net].name : std::string())
          << ", \"why\": " << json_str(r.why) << ", \"segments\": " << r.segments << ", \"vias\": " << r.vias
          << ", \"length_mm\": " << mm(r.length_um) << "}";
    }
    o << (res.removed_copper.empty() ? "]" : "\n  ]");
    return o.str();
}

// Plan item 36: the pads on a net that are off the board (x_mm, y_mm in the DSN frame, y up,
// as in "explain").
std::string detour_json(const Board& board, const RouteResult& res, const RouterOptions& opt) {
    std::ostringstream o;
    o << std::setprecision(17) << "{\"ratio_limit\": " << opt.detour_ratio
      << ", \"via_limit\": " << opt.detour_vias << ", \"connections\": [";
    const auto value = [&](const auto& v) {
        if (v) o << *v;
        else o << "null";
    };
    bool first = true;
    for (std::size_t ni = 0; ni < board.nets.size() && ni < res.nets.size(); ++ni) {
        const auto& net = board.nets[ni];
        const auto name = [&](int i) {
            const auto& pad = board.pads[net.pads[i]];
            return json_str(pad.ref + "-" + pad.pin);
        };
        for (const auto& row : connection_detours(board, res, static_cast<int>(ni), opt)) {
            o << (first ? "" : ",") << "\n    {\"net\": " << json_str(net.name)
              << ", \"from\": " << name(row.from) << ", \"to\": " << name(row.to)
              << ", \"from_index\": " << row.from << ", \"to_index\": " << row.to
              << ", \"airline_mm\": " << row.airline_mm << ", \"routed_mm\": ";
            value(row.routed_mm);
            o << ", \"ratio\": ";
            value(row.ratio);
            o << ", \"vias\": ";
            value(row.vias);
            o << ", \"flagged\": " << (row.flagged ? "true" : "false") << "}";
            first = false;
        }
    }
    o << "]}";
    return o.str();
}

std::string off_board_json(const Board& board, const RouteResult& res) {
    std::ostringstream o;
    o << "[";
    for (std::size_t i = 0; i < res.off_board_pads.size(); ++i) {
        const OffBoardPad& ob = res.off_board_pads[i];
        const Pad& pad = board.pads[static_cast<std::size_t>(ob.pad)];
        o << (i ? ",\n    " : "\n    ") << "{\"pad\": " << json_str(pad.ref + "-" + pad.pin) << ", \"net\": "
          << json_str(board.nets[static_cast<std::size_t>(ob.net)].name) << ", \"why\": "
          << json_str(pad_place_text(ob.place)) << ", \"x_mm\": " << mm(pad.pos.x) << ", \"y_mm\": " << mm(pad.pos.y)
          << "}";
    }
    o << (res.off_board_pads.empty() ? "]" : "\n  ]");
    return o.str();
}

// A custom rule for the pair gap has an effect only on a channel that gives no gap (item 351).
bool uses_channel_gap_rule(const RoutingPlan& plan) {
    return std::any_of(plan.channels.begin(), plan.channels.end(),
                       [](const DiffChannelSpec& c) { return !c.coupled_gap_um; });
}

}  // namespace

std::string detail::violations_json(const Board& board, const std::vector<Violation>& v) {
    auto name = [&](int n) { return json_str(n >= 0 ? board.nets[n].name : std::string()); };
    std::ostringstream o;
    o << std::setprecision(15) << "[";
    for (std::size_t i = 0; i < v.size(); ++i) {
        o << (i ? ",\n    " : "\n    ") << "{\"what\": " << json_str(v[i].what) << ", \"net\": " << name(v[i].net_a)
          << ", \"other\": " << name(v[i].net_b) << ", \"x_mm\": " << v[i].where.x / 1000.0
          << ", \"y_mm\": " << v[i].where.y / 1000.0;
        if (v[i].clearance) {
            const auto& c = *v[i].clearance;
            o << ", \"clearance\": {\"actual_um\": " << c.actual_um;
            if (c.other_where)
                o << ", \"other_x_mm\": " << c.other_where->x / 1000.0 << ", \"other_y_mm\": " << c.other_where->y / 1000.0;
            o << ", \"layer\": " << (c.layer >= 0 ? json_str(board.layers.at(c.layer).name) : "null") << "}";
        }
        o << "}";
    }
    o << (v.empty() ? "]" : "\n  ]");
    return o.str();
}

namespace {

std::string explain_text(const Board& board, const RouteResult& res) {
    std::ostringstream o;
    o << "unrouted connections, explained:\n";
    for (std::size_t i = 0; i < board.nets.size(); ++i)
        for (const auto& e : res.nets[i].explain) {
            o << "  " << board.nets[i].name << " " << e.pad << " at (" << mm(e.where.x) << ", " << mm(e.where.y)
              << ") mm: " << e.kind;
            if (e.kind == "blocked by other nets") {
                o << " (" << e.conflict_cells << " conflicting vertices on a " << mm(e.path_mm * 1000.0) << " mm path, "
                  << e.path_vias << " vias, history up to " << e.max_history;
                if (e.reverse_cells > 0) o << "; it would put " << e.reverse_cells << " vertices of other nets in conflict";
                o << ")";
            }
            if (!e.blockers.empty()) {
                o << "; blockers:";
                for (const auto& b : e.blockers) {
                    o << " " << b.net << " (" << b.cells;
                    if (b.reverse_cells > 0) o << "; " << b.reverse_cells << " of its own";
                    o << ")";
                }
            }
            o << "; lost: " << e.stage;
            if (e.scoped_core.present) {
                o << "; scope: " << scoped_core_to_text(e.scoped_core);
            }
            o << "\n";
        }
    return o.str();
}

// Accept the package's request object verbatim. Keep dimensions integral until the
// conversion to the native board units. Never ignore a misspelled optional field.
Em3dCutout em_request(std::string_view text) {
    using Json = detail::JsonValue;
    Json root;
    std::string error;
    if (!detail::StrictJsonParser(text).parse(root, error))
        throw std::invalid_argument("em.request_invalid: " + error);
    auto fields = [](const Json& value, std::initializer_list<std::string_view> names) {
        if (value.kind != Json::Kind::Object) throw std::invalid_argument("em.request_invalid");
        for (const auto& [key, field] : value.obj_val)
            if (std::find(names.begin(), names.end(), key) == names.end())
                throw std::invalid_argument("em.request_invalid: unknown field " + key);
    };
    auto get = [](const Json& value, const char* key) -> const Json& {
        static const Json missing;
        const auto it = value.obj_val.find(key);
        return it == value.obj_val.end() ? missing : it->second;
    };
    auto um = [](const Json& value) {
        if (!value.is_int || std::abs(value.num_val) > 9007199254740991.0)
            throw std::invalid_argument("em.dimension_invalid");
        const double result = static_cast<double>(value.int_val) / 1000;
        if (std::llround(result * 1000) != value.int_val) throw std::invalid_argument("em.dimension_invalid");
        return result;
    };
    auto pad = [&](const Json& value) {
        fields(value, {"ref", "number"});
        const auto& number = get(value, "number");
        if (value.obj_val.contains("number") && number.kind != Json::Kind::String)
            throw std::invalid_argument("em.request_invalid: pad number must be a string");
        return Em3dPadRef{get(value, "ref").str_val, number.str_val};
    };
    auto terminal = [&](const Json& value, const char* code) {
        if (get(value, "pad").kind != Json::Kind::Object) throw std::invalid_argument(code);
        fields(value, {"pad", "layer", "net"});
        return Em3dTerminal{pad(get(value, "pad")), get(value, "layer").str_val, get(value, "net").str_val};
    };
    fields(root, {"box_nm", "pads", "margin_nm", "boundary_padding_nm", "plating_nm", "ports"});
    Em3dCutout request;
    const auto& box = get(root, "box_nm");
    if (box.kind != Json::Kind::Null) {
        const auto& b = box.arr_val;
        if (b.size() != 4) throw std::invalid_argument("em.region_invalid");
        request.box_um = Box{um(b[0]), um(b[1]), um(b[2]), um(b[3])};
    }
    if (root.obj_val.contains("pads")) {
        const auto& pads = get(root, "pads");
        if (pads.kind != Json::Kind::Array) throw std::invalid_argument("em.region_invalid");
        for (const auto& item : pads.arr_val) request.pads.push_back(pad(item));
    }
    if (root.obj_val.contains("margin_nm")) request.margin_um = um(get(root, "margin_nm"));
    if (root.obj_val.contains("boundary_padding_nm")) request.boundary_padding_um = um(get(root, "boundary_padding_nm"));
    const auto& plating = get(root, "plating_nm");
    if (plating.kind != Json::Kind::Null) request.plating_um = um(plating);
    for (const auto& port : get(root, "ports").arr_val) {
        fields(port, {"name", "signal", "return"});
        request.ports.push_back({get(port, "name").str_val,
                                 terminal(get(port, "signal"), "em.port_signal_missing"),
                                 terminal(get(port, "return"), "em.port_return_missing")});
    }
    return request;
}

int run_em_cutout(const std::vector<std::string>& args, std::ostream& out, std::ostream& err) {
    std::map<std::string, std::string> files;
    for (std::size_t i = 0; i < args.size(); i += 2) {
        const auto& key = args[i];
        if ((key != "--pcb-in" && key != "--em-cutout" && key != "--report" && key != "--report-html") ||
            i + 1 == args.size() || args[i + 1].empty() || args[i + 1].starts_with('-') ||
            !files.emplace(key, args[i + 1]).second) {
            err << "error: invalid or repeated option for --em-cutout: " << key << '\n';
            return kExitUsage;
        }
    }
    const auto& pcb = files["--pcb-in"];
    const auto& spec = files["--em-cutout"];
    const auto& report = files["--report"];
    const auto& html = files["--report-html"];
    if (!native_extension(pcb) || spec.empty()) {
        err << "error: use --pcb-in BOARD.kicad_pcb --em-cutout REQUEST.json\n";
        return kExitUsage;
    }
    std::vector<fs::path> paths{pcb, spec, fs::path(pcb).replace_extension(".kicad_pro"),
                                fs::path(pcb).replace_extension(".kicad_dru")};
#ifdef _WIN32
    if (report.ends_with('.') || report.ends_with(' ') || html.ends_with('.') || html.ends_with(' ')) {
        err << "error: report paths must not end with a period or space on Windows\n";
        return kExitUsage;
    }
#endif
    if (!report.empty() && !html.empty() && same_output_name(report, html)) {
        err << "error: --report and --report-html must use different paths\n";
        return kExitUsage;
    }
    if (!check_no_path_alias(report, "--report", paths, err)) return kExitUsage;
    paths.emplace_back(report);
    if (!check_no_path_alias(html, "--report-html", paths, err)) return kExitUsage;
    paths.emplace_back(html);
    try {
        const auto request = em_request(read_file(spec));
        const auto json = export_em3d_cutout(read_file(pcb), request);
        if (!html.empty() && !write_atomic_bytes(html, detail::em_cutout_html(json), paths, "EM viewer", err))
            return kExitError;
        if (report.empty()) out << json;
        else if (!write_atomic_bytes(report, json, paths, "EM cutout", err)) return kExitError;
        return kExitOk;
    } catch (const std::exception& e) {
        err << "error: --em-cutout: " << e.what() << '\n';
        return kExitError;
    }
}

int run_thermal_figure_out(const std::vector<std::string>& args, const std::string& pcb,
                           const std::string& out_path, const std::string& report,
                           std::ostream& out, std::ostream& err) {
    // Read-only publication figure export; never modifies the board or starts a route.
    std::set<std::string> allowed{"--pcb-in", "--thermal-figure-out", "--threads", "--report"};
    for (std::size_t i = 0; i < args.size(); i += 2) {
        if (!allowed.erase(args[i]) || i + 1 == args.size() || args[i + 1].empty() ||
            args[i + 1].starts_with('-')) {
            err << "error: invalid or repeated option for --thermal-figure-out: " << args[i] << '\n';
            return kExitUsage;
        }
    }
    if (!native_extension(pcb)) {
        err << "error: --thermal-figure-out needs --pcb-in FILE.kicad_pcb\n";
        return kExitUsage;
    }
    const std::string ext = lower_extension(out_path);
    if (ext != ".svg" && ext != ".png" && ext != ".pdf") {
        err << "error: --thermal-figure-out requires a .svg, .png, or .pdf file path\n";
        return kExitUsage;
    }
#ifdef _WIN32
    if (out_path.ends_with('.') || out_path.ends_with(' ') ||
        report.ends_with('.') || report.ends_with(' ')) {
        err << "error: output paths must not end with a period or space on Windows\n";
        return kExitUsage;
    }
#endif
    std::vector<fs::path> paths{pcb, fs::path(pcb).replace_extension(".kicad_pro"),
                                fs::path(pcb).replace_extension(".kicad_dru")};
    if (!check_no_path_alias(out_path, "--thermal-figure-out", paths, err)) return kExitUsage;
    paths.emplace_back(out_path);
    if (!report.empty() && same_output_name(out_path, report)) {
        err << "error: --thermal-figure-out and --report must use different paths\n";
        return kExitUsage;
    }
    if (!check_no_path_alias(report, "--report", paths, err)) return kExitUsage;
    paths.emplace_back(report);

    try {
        const auto parsed_pcb = read_kicad_pcb_file(pcb);
        auto geom = ThermalFigureBoardGeometry::from_kicad_pcb(parsed_pcb);
        ThermalDcBoard model = ThermalDcBoard::from_kicad_pcb(parsed_pcb);
        if (!geom.bounds_um.empty()) model.domain_um.add(geom.bounds_um);
        if (model.heat_sources.empty() && model.pad_currents.empty()) {
            err << "error: --thermal-figure-out: board has no part power or DC current heat sources\n";
            return kExitSimulationFailed;
        }
        ThermalDcOptions opt;
        opt.cell_size_um = 500.0;
        opt.auto_coarsen = true;
        opt.max_cells_per_layer = 16384;
        opt.compute_bottlenecks = false;

        const std::string title = fs::path(pcb).stem().string();
        auto bracket = solve_thermal_boundary_bracket(model, opt, 0.0, title);
        if (!bracket.ok) {
            err << "error: --thermal-figure-out: " << bracket.error << '\n';
            return kExitSimulationFailed;
        }
        const std::string bracket_json = bracket.to_json();

        ThermalFigureComposer composer;
        if (!composer.load(std::move(geom), std::move(bracket), title)) {
            err << "error: --thermal-figure-out: " << composer.error() << '\n';
            return kExitSimulationFailed;
        }
        std::string exp_err;
        if (!composer.export_by_extension(out_path, exp_err)) {
            err << "error: --thermal-figure-out: " << exp_err << '\n';
            return kExitError;
        }
        if (report.empty()) out << bracket_json;
        else if (!write_atomic_bytes(report, bracket_json, paths, "thermal bracket report", err))
            return kExitError;
        return kExitOk;
    } catch (const std::exception& e) {
        err << "error: --thermal-figure-out: " << e.what() << '\n';
        return kExitSimulationFailed;
    }
}

int run_dc_cases(const std::vector<std::string>& args, const std::string& pcb, const std::string& cases,
                 bool order, const std::string& plan, const std::string& part_data_path,
                 const std::string& report, const std::string& html,
                 std::ostream& out, std::ostream& err) {
    // This standalone mode must never start a route or change a board.
    const char* mode = order ? "--supply-order" : "--dc-cases";
    std::set<std::string> allowed{
        "--pcb-in", mode, "--threads", "--report", "--report-html", order ? "--plan" : "--part-data"};
    for (std::size_t i = 0; i < args.size(); i += 2) {
        if (!allowed.erase(args[i]) || i + 1 == args.size() || args[i + 1].empty() ||
            args[i + 1].starts_with('-')) {
            err << "error: invalid or repeated option for " << mode << ": " << args[i] << '\n';
            return kExitUsage;
        }
    }
    if (!native_extension(pcb)) {
        err << "error: " << mode << " needs --pcb-in FILE.kicad_pcb\n";
        return kExitUsage;
    }
    const auto project = fs::path(pcb).replace_extension(".kicad_pro");
    std::vector<fs::path> paths{pcb, cases, project, fs::path(pcb).replace_extension(".kicad_dru")};
    if (!part_data_path.empty()) paths.emplace_back(part_data_path);
    if (!plan.empty()) paths.emplace_back(plan);
#ifdef _WIN32
    if (report.ends_with('.') || report.ends_with(' ') || html.ends_with('.') || html.ends_with(' ')) {
        err << "error: report paths must not end with a period or space on Windows\n";
        return kExitUsage;
    }
#endif
    if (!report.empty() && !html.empty() && same_output_name(report, html)) {
        err << "error: --report and --report-html must use different paths\n";
        return kExitUsage;
    }
    if (!check_no_path_alias(report, "--report", paths, err)) return kExitUsage;
    paths.emplace_back(report);
    if (!check_no_path_alias(html, "--report-html", paths, err)) return kExitUsage;
    paths.emplace_back(html);
    try {
        const auto parsed_pcb = read_kicad_pcb_file(pcb);
        std::map<std::string, double> part_vmin;
        if (!part_data_path.empty()) {
            PartDataCache cache;
            std::string cache_err;
            if (!cache.load_from_file(part_data_path, &cache_err)) {
                throw std::runtime_error("cannot load --part-data: " + cache_err);
            }
            part_vmin = resolve_part_vmin_map(parsed_pcb, cache);
        }
        std::vector<ProtectionCheckSpec> protection;
        if (!plan.empty()) {
            auto parsed = parse_routing_plan_json(read_file(plan));
            if (!parsed.ok) throw std::invalid_argument(parsed.errors.front().format());
            protection = std::move(parsed.plan.protection_checks);
            if (protection.empty()) throw std::invalid_argument("The plan has no protection checks.");
        }
        const auto result = order
            ? check_supply_order(parsed_pcb, read_file(cases), !html.empty(), protection, project.string())
            : simulate_dc_cases(ThermalDcBoard::from_kicad_pcb(parsed_pcb), read_file(cases), !html.empty(),
                                part_data_path.empty() ? nullptr : &part_vmin, &parsed_pcb);
        for (const auto& warning : result.warnings) {
            err << "warning: " << mode << ": " << warning << '\n';
        }
        if (!html.empty() && !write_atomic_bytes(html, result.html, paths, "DC maps", err)) return kExitError;
        if (report.empty()) out << result.json;
        else if (!write_atomic_bytes(report, result.json, paths, "DC report", err)) return kExitError;
        if (result.strict_current_failed) {
            err << "error: A barrel current exceeds its limit or has no assessment.\n";
            return kExitSimulationFailed;
        }
    } catch (const UnsupportedSupplyMemory& e) {
        const char* code = "supply.unsupported_memory";
        err << "error: " << mode << ": " << code << ": " << e.what() << '\n';
        InputReport{cases, {}, {}}.fail(report, err, code, cases, e.what());
        return kExitSimulationFailed;
    } catch (const UnknownDcField& e) {
        err << "error: " << mode << ": " << e.what() << '\n';
        InputReport{cases, {}, {}}.fail(report, err, "input.invalid", cases, e.what());
        return kExitSimulationFailed;
    } catch (const std::exception& e) {
        err << "error: " << mode << ": " << e.what() << '\n';
        return kExitSimulationFailed;
    }
    return kExitOk;
}

// Report any net class track width, clearance, via size or via drill below the board minimum of the project.
// Keeps the router's value in use unchanged (plan item 385).
void warn_net_class_below_minimums(const Board& board, const KiCadDesignRules& rules, const RouterOptions& opt,
                                   std::ostream& err) {
    for (const NetClassMinimumConflict& c : find_net_class_below_minimum(board, rules, opt)) {
        err << "warning: " << c.message << "\n";
    }
}

// Shared non-native .kicad_pcb edit builder used for both stage-boundary checkpoints and final
// writeback so checkpoint_pcb_sha256 always matches the written board byte for byte.
KiCadEditSet build_non_native_pcb_edits(const KiCadPcb& pcb_doc,
                                        const Board& board,
                                        const RouteResult& res,
                                        const RouterOptions& opt,
                                        RouteResult* mutable_res = nullptr) {
    // Resolve DSN layer names (which may carry KiCad user aliases like "Top_layer") back to
    // canonical KiCad copper layer names ("F.Cu", "In1.Cu", ..., "B.Cu") required in .kicad_pcb.
    auto canonical_layer = [&](int index, const std::string& name) {
        return pcb_doc.canonical_copper_layer(index, name);
    };
    auto kicad_via_type = [](ViaKind k) -> std::string {
        switch (k) {
            case ViaKind::Blind:
            case ViaKind::Buried:
                return "blind";
            case ViaKind::Micro:
                return "micro";
            case ViaKind::Through:
            default:
                return "through";
        }
    };

    KiCadEditSet edits;
    const bool resume = !opt.initial_session.empty();
    if (resume || !res.fixed_wire_removed.empty() || !res.fixed_via_removed.empty()) {
        // A session replaces all net-owned copper. A direct edit starts with the original
        // PCB intact: match only removed DSN objects, then restore any surviving wire runs.
        // Unrelated native items need not even have a DSN representation.
        constexpr double kPcbMatchTolUm = 0.5;
        constexpr double kPcbCellUm = 2.0;  // strictly > 2 * kPcbMatchTolUm so 3x3 neighbor probe is exact
        auto pt_close = [](Vec2 a, Vec2 b) {
            return std::abs(a.x - b.x) <= kPcbMatchTolUm && std::abs(a.y - b.y) <= kPcbMatchTolUm;
        };
        auto qcell = [](double v) -> int64_t { return static_cast<int64_t>(std::floor(v / kPcbCellUm)); };
        auto hash_mix = [](uint64_t h, uint64_t v) -> uint64_t {
            h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
            return h;
        };
        auto hash_str = [&](uint64_t h, const std::string& s) -> uint64_t {
            for (unsigned char c : s) h = hash_mix(h, c);
            return hash_mix(h, s.size());
        };
        auto seg_bucket_key = [&](const std::string& net, const std::string& layer, int64_t mx, int64_t my) {
            uint64_t h = 0xcbf29ce484222325ULL;
            h = hash_str(h, net);
            h = hash_str(h, layer);
            h = hash_mix(h, static_cast<uint64_t>(mx));
            h = hash_mix(h, static_cast<uint64_t>(my));
            return h;
        };
        auto via_bucket_key = [&](const std::string& net, int64_t px, int64_t py) {
            uint64_t h = 0xcbf29ce484222325ULL;
            h = hash_str(h, net);
            h = hash_mix(h, static_cast<uint64_t>(px));
            h = hash_mix(h, static_cast<uint64_t>(py));
            return h;
        };

        // Index PCB segments by (net, canonical layer, midpoint cell) for O(N) 1-to-1 matching.
        std::unordered_map<uint64_t, std::vector<std::size_t>> seg_buckets;
        seg_buckets.reserve(pcb_doc.segments.size());
        std::vector<std::string> pcb_seg_layers(pcb_doc.segments.size());
        for (std::size_t si = 0; si < pcb_doc.segments.size(); ++si) {
            const KiCadSegment& ks = pcb_doc.segments[si];
            if (ks.net_name.empty()) continue;
            pcb_seg_layers[si] = canonical_layer(-1, ks.layer);
            const Vec2 mid = (ks.start_um + ks.end_um) * 0.5;
            seg_buckets[seg_bucket_key(ks.net_name, pcb_seg_layers[si], qcell(mid.x), qcell(mid.y))].push_back(si);
        }

        std::vector<uint8_t> seg_kept(pcb_doc.segments.size(), !resume);
        auto match_wire = [&](const FixedWire& fw, bool keep) {
            if (fw.net < 0 || static_cast<std::size_t>(fw.net) >= board.nets.size()) return;
            if (fw.layer < 0 || static_cast<std::size_t>(fw.layer) >= board.layers.size()) return;
            const std::string& net_name = board.nets[static_cast<std::size_t>(fw.net)].name;
            const std::string layer_name =
                canonical_layer(fw.layer, board.layers[static_cast<std::size_t>(fw.layer)].name);
            for (std::size_t k = 0; k + 1 < fw.pts.size(); ++k) {
                const Vec2 a{fw.pts[k].x, -fw.pts[k].y};
                const Vec2 b{fw.pts[k + 1].x, -fw.pts[k + 1].y};
                if (norm(b - a) < 1e-6) continue;
                const Vec2 mid = (a + b) * 0.5;
                const int64_t mx = qcell(mid.x), my = qcell(mid.y);
                bool matched = false;
                for (int dx = -1; dx <= 1 && !matched; ++dx) {
                    for (int dy = -1; dy <= 1 && !matched; ++dy) {
                        auto it = seg_buckets.find(seg_bucket_key(net_name, layer_name, mx + dx, my + dy));
                        if (it == seg_buckets.end()) continue;
                        for (std::size_t si : it->second) {
                            if ((seg_kept[si] != 0) == keep) continue;
                            const KiCadSegment& ks = pcb_doc.segments[si];
                            if (ks.net_name != net_name || pcb_seg_layers[si] != layer_name) continue;
                            if (std::abs(ks.width_um - fw.width) > kPcbMatchTolUm) continue;
                            if ((pt_close(ks.start_um, a) && pt_close(ks.end_um, b)) ||
                                (pt_close(ks.start_um, b) && pt_close(ks.end_um, a))) {
                                if (!keep && ks.locked)
                                    throw std::invalid_argument("Cannot remove locked PCB segment on " + net_name);
                                seg_kept[si] = keep;
                                matched = true;
                                break;
                            }
                        }
                    }
                }
                if (!matched && !keep)
                    throw std::invalid_argument("Cannot match removed DSN segment to PCB on " + net_name);
                if (!matched) {
                    KiCadSegment seg;
                    seg.start_um = a;
                    seg.end_um = b;
                    seg.width_um = fw.width;
                    seg.layer = layer_name;
                    seg.net_name = net_name;
                    edits.add_segments.push_back(std::move(seg));
                }
            }
        };
        const Board written_board = resume ? detail::board_as_written(board, res) : Board{};
        if (resume) {
            for (const FixedWire& fw : written_board.fixed_wires) match_wire(fw, true);
        } else {
            for (std::size_t i = 0; i < res.fixed_wire_removed.size(); ++i)
                if (res.fixed_wire_removed[i]) match_wire(board.fixed_wires.at(i), false);
            for (const auto& part : res.fixed_wire_kept_parts) match_wire(part.second, true);
        }
        for (std::size_t si = 0; si < pcb_doc.segments.size(); ++si) {
            if (!seg_kept[si] && !pcb_doc.segments[si].net_name.empty()) {
                edits.remove_top_level_indices.push_back(pcb_doc.segments[si].top_level_index);
            }
        }

        // Specctra .ses represents all routed copper as straight polylines, never circular (arc ...)
        // primitives. Remove net-owned top-level copper (arc ...) items so omitted arcs never remain
        // dangling in --pcb-out (any surviving chorded paths from --initial-session are emitted above).
        for (std::size_t idx = 1; !opt.initial_session.empty() && idx < pcb_doc.root.size(); ++idx) {
            const auto& item = pcb_doc.root.items[idx];
            if (!item.is_list || item.head() != "arc") continue;
            const auto* ln = item.find("layer");
            if (!ln || ln->size() < 2 || ln->items[1].is_list) continue;
            const std::string& lname = ln->items[1].atom;
            bool is_cu = false;
            if (const auto* l = pcb_doc.find_layer(lname); l && l->is_copper) is_cu = true;
            for (const auto& l : pcb_doc.layers) {
                if (l.is_copper && !l.user_name.empty() && l.user_name == lname) is_cu = true;
            }
            if (!is_cu) continue;
            const auto* nn = item.find("net");
            if (!nn || nn->size() < 2 || nn->items[1].is_list) continue;
            const std::string& natom = nn->items[1].atom;
            bool net_owned = false;
            if (pcb_doc.uses_named_nets) {
                net_owned = !natom.empty();
            } else {
                double nid = 0.0;
                if (parse_number(natom, nid)) net_owned = (std::llround(nid) != 0);
                else net_owned = !natom.empty();
            }
            if (net_owned) edits.remove_top_level_indices.push_back(idx);
        }

        // Index PCB vias by (net, position cell) for O(N) 1-to-1 matching including drill & via_type.
        std::unordered_map<uint64_t, std::vector<std::size_t>> via_buckets;
        via_buckets.reserve(pcb_doc.vias.size());
        std::vector<std::pair<std::string, std::string>> pcb_via_layers(pcb_doc.vias.size());
        for (std::size_t vi = 0; vi < pcb_doc.vias.size(); ++vi) {
            const KiCadVia& kv = pcb_doc.vias[vi];
            if (kv.net_name.empty()) continue;
            pcb_via_layers[vi] = {canonical_layer(-1, kv.start_layer), canonical_layer(-1, kv.end_layer)};
            via_buckets[via_bucket_key(kv.net_name, qcell(kv.position_um.x), qcell(kv.position_um.y))].push_back(vi);
        }

        std::vector<uint8_t> via_kept(pcb_doc.vias.size(), !resume);
        const auto& vias = resume ? written_board.fixed_vias : board.fixed_vias;
        for (std::size_t i = 0; i < vias.size(); ++i) {
            if (!resume && (i >= res.fixed_via_removed.size() || !res.fixed_via_removed[i])) continue;
            const FixedVia& fv = vias[i];
            if (fv.net < 0 || static_cast<std::size_t>(fv.net) >= board.nets.size()) continue;
            if (fv.padstack < 0 || static_cast<std::size_t>(fv.padstack) >= board.vias.size()) continue;
            const ViaPadstack& ps = board.vias[static_cast<std::size_t>(fv.padstack)];
            const int nl_pcb = static_cast<int>(board.layers.size());
            const LayerSpan sp = resolve_via_span(board, fv);
            ViaKind ps_kind = resolve_via_kind(board, fv);
            if (ps_kind == ViaKind::Through && sp.valid(nl_pcb) && !sp.is_full_through(nl_pcb))
                ps_kind = sp.touches_outer(nl_pcb) ? ViaKind::Blind : ViaKind::Buried;
            if (sp.from < 0 || sp.to < 0 || static_cast<std::size_t>(sp.from) >= board.layers.size() ||
                static_cast<std::size_t>(sp.to) >= board.layers.size())
                continue;
            const std::string& net_name = board.nets[static_cast<std::size_t>(fv.net)].name;
            const Vec2 pos{fv.pos.x, -fv.pos.y};
            const double expected_drill = ps.drill > 0.0 ? ps.drill : std::max(150.0, ps.diameter * 0.5);
            const std::string expected_type = kicad_via_type(ps_kind);
            const std::string sl = canonical_layer(sp.from, board.layers[static_cast<std::size_t>(sp.from)].name);
            const std::string el = canonical_layer(sp.to, board.layers[static_cast<std::size_t>(sp.to)].name);
            const int64_t px = qcell(pos.x), py = qcell(pos.y);
            bool matched = false;
            for (int dx = -1; dx <= 1 && !matched; ++dx) {
                for (int dy = -1; dy <= 1 && !matched; ++dy) {
                    auto it = via_buckets.find(via_bucket_key(net_name, px + dx, py + dy));
                    if (it == via_buckets.end()) continue;
                    for (std::size_t vi : it->second) {
                        if ((via_kept[vi] != 0) == resume) continue;
                        const KiCadVia& kv = pcb_doc.vias[vi];
                        if (kv.net_name != net_name) continue;
                        if (!pt_close(kv.position_um, pos)) continue;
                        if (std::abs(kv.size_um - ps.diameter) > kPcbMatchTolUm) continue;
                        if (std::abs(kv.drill_um - expected_drill) > kPcbMatchTolUm) continue;
                        if (kv.via_type != expected_type) continue;
                        const std::string& ksl = pcb_via_layers[vi].first;
                        const std::string& kel = pcb_via_layers[vi].second;
                        if ((ksl == sl && kel == el) || (ksl == el && kel == sl)) {
                            if (!resume && kv.locked)
                                throw std::invalid_argument("Cannot remove locked PCB via on " + net_name);
                            via_kept[vi] = resume;
                            matched = true;
                            break;
                        }
                    }
                }
            }
            if (!matched && !resume)
                throw std::invalid_argument("Cannot match removed DSN via to PCB on " + net_name);
            if (!matched) {
                KiCadVia kv;
                kv.position_um = pos;
                kv.size_um = ps.diameter;
                kv.drill_um = expected_drill;
                kv.via_type = expected_type;
                kv.start_layer = sl;
                kv.end_layer = el;
                kv.net_name = net_name;
                edits.add_vias.push_back(std::move(kv));
            }
        }
        for (std::size_t vi = 0; vi < pcb_doc.vias.size(); ++vi) {
            if (!via_kept[vi] && !pcb_doc.vias[vi].net_name.empty()) {
                edits.remove_top_level_indices.push_back(pcb_doc.vias[vi].top_level_index);
            }
        }
    }
    for (std::size_t ni = 0; ni < board.nets.size() && ni < res.nets.size(); ++ni) {
        const std::string& net_name = board.nets[ni].name;
        const NetRoute& nr = res.nets[ni];
        for (const RoutedWire& w : nr.wires) {
            if (w.layer < 0 || static_cast<std::size_t>(w.layer) >= board.layers.size()) continue;
            const std::string layer_name =
                canonical_layer(w.layer, board.layers[static_cast<std::size_t>(w.layer)].name);
            for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
                const Vec2 a{w.pts[k].x, -w.pts[k].y};
                const Vec2 b{w.pts[k + 1].x, -w.pts[k + 1].y};
                if (norm(b - a) < 1e-6) continue;
                KiCadSegment seg;
                seg.start_um = a;
                seg.end_um = b;
                seg.width_um = w.width;
                seg.layer = layer_name;
                seg.net_name = net_name;
                edits.add_segments.push_back(std::move(seg));
            }
        }
        for (const RoutedArc& a : nr.arcs) {
            if (a.layer < 0 || static_cast<std::size_t>(a.layer) >= board.layers.size()) continue;
            const std::string layer_name =
                canonical_layer(a.layer, board.layers[static_cast<std::size_t>(a.layer)].name);
            KiCadArc arc;
            arc.start_um = {a.start.x, -a.start.y};
            arc.mid_um = {a.mid.x, -a.mid.y};
            arc.end_um = {a.end.x, -a.end.y};
            arc.width_um = a.width;
            arc.layer = layer_name;
            arc.net_name = net_name;
            edits.add_arcs.push_back(std::move(arc));
        }
        for (const RoutedVia& v : nr.vias) {
            if (v.padstack < 0 || static_cast<std::size_t>(v.padstack) >= board.vias.size()) continue;
            const ViaPadstack& ps = board.vias[static_cast<std::size_t>(v.padstack)];
            const int nl_pcb = static_cast<int>(board.layers.size());
            const LayerSpan sp = resolve_via_span(board, ps);
            ViaKind ps_kind = ps.kind;
            if (ps_kind == ViaKind::Through && sp.valid(nl_pcb) && !sp.is_full_through(nl_pcb))
                ps_kind = sp.touches_outer(nl_pcb) ? ViaKind::Blind : ViaKind::Buried;
            if (sp.from < 0 || sp.to < 0 || static_cast<std::size_t>(sp.from) >= board.layers.size() ||
                static_cast<std::size_t>(sp.to) >= board.layers.size())
                continue;
            KiCadVia kv;
            kv.position_um = {v.pos.x, -v.pos.y};
            kv.size_um = ps.diameter;
            kv.drill_um = ps.drill > 0.0 ? ps.drill : std::max(150.0, ps.diameter * 0.5);
            kv.via_type = kicad_via_type(ps_kind);
            kv.start_layer = canonical_layer(sp.from, board.layers[static_cast<std::size_t>(sp.from)].name);
            kv.end_layer = canonical_layer(sp.to, board.layers[static_cast<std::size_t>(sp.to)].name);
            kv.net_name = net_name;
            edits.add_vias.push_back(std::move(kv));
        }
    }
    for (std::size_t zi = 0; zi < res.power_planes.zones.size(); ++zi) {
        KiCadZone kz = planned_zone_to_kicad(res.power_planes.zones[zi], zi);
        const auto& pz = res.power_planes.zones[zi];
        if (pz.layer_names.size() > 1 && pz.layers.size() == pz.layer_names.size()) {
            kz.layers.clear();
            for (std::size_t li = 0; li < pz.layers.size(); ++li) {
                kz.layers.push_back(canonical_layer(pz.layers[li], pz.layer_names[li]));
            }
        } else {
            kz.layers = {canonical_layer(pz.layer, pz.layer_name)};
        }
        edits.add_zones.push_back(std::move(kz));
    }
    auto strip_dsn_alias = [](std::string_view s) -> std::string_view {
        const std::size_t at = s.rfind('@');
        if (at == std::string_view::npos || at == 0 || at + 1 >= s.size()) return s;
        for (std::size_t i = at + 1; i < s.size(); ++i) {
            if (s[i] < '0' || s[i] > '9') return s;
        }
        return s.substr(0, at);
    };
    std::vector<SolidConnectPadOverride> matched_overrides;
    for (const auto& sp : res.power_planes.solid_pad_overrides) {
        const std::string_view base_num = strip_dsn_alias(sp.pin);
        const Vec2 kicad_pos{sp.pos_dsn.x, -sp.pos_dsn.y};
        const KiCadPad* best = nullptr;
        double best_d = 150.0;
        for (const auto& fp : pcb_doc.footprints) {
            if (fp.reference != sp.ref) continue;
            for (const auto& pad : fp.pads) {
                if (pad.pad_number != sp.pin && pad.pad_number != base_num) continue;
                const double d = norm(pad.position_um - kicad_pos);
                if (d <= best_d) {
                    best_d = d;
                    best = &pad;
                }
            }
        }
        if (best) {
            edits.set_pad_zone_connect.push_back({sp.ref, best->pad_number, 2, best->position_um});
            if (mutable_res) matched_overrides.push_back(sp);
        } else if (mutable_res) {
            const std::string msg = "power planes: unmatched starved-thermal solid override for pad " + sp.ref +
                                    "-" + sp.pin + " (net '" + sp.net_name + "' on " + sp.layer_name +
                                    ") in native .kicad_pcb";
            mutable_res->power_planes.notes.push_back(msg);
            mutable_res->notes.push_back(msg);
            if (mutable_res->power_planes.starved_thermals_upgraded > 0)
                --mutable_res->power_planes.starved_thermals_upgraded;
            for (auto& pz : mutable_res->power_planes.zones) {
                if (pz.net_name == sp.net_name && pz.layer_name == sp.layer_name &&
                    pz.starved_thermals_upgraded > 0) {
                    --pz.starved_thermals_upgraded;
                    break;
                }
            }
        }
    }
    if (mutable_res) mutable_res->power_planes.solid_pad_overrides = std::move(matched_overrides);

    std::vector<ThermalReliefPadOverride> matched_thermal_overrides;
    for (const auto& tp : res.power_planes.thermal_pad_overrides) {
        const std::string_view base_num = strip_dsn_alias(tp.pin);
        const Vec2 kicad_pos{tp.pos_dsn.x, -tp.pos_dsn.y};
        const KiCadPad* best = nullptr;
        double best_d = 150.0;
        for (const auto& fp : pcb_doc.footprints) {
            if (fp.reference != tp.ref) continue;
            for (const auto& pad : fp.pads) {
                if (pad.pad_number != tp.pin && pad.pad_number != base_num) continue;
                const double d = norm(pad.position_um - kicad_pos);
                if (d <= best_d) {
                    best_d = d;
                    best = &pad;
                }
            }
        }
        if (best) {
            KiCadPadThermalEdit te;
            te.footprint_ref = tp.ref;
            te.pad_number = best->pad_number;
            te.thermal_gap_um = tp.thermal_gap_um;
            te.thermal_bridge_width_um = tp.thermal_bridge_width_um;
            te.position_um = best->position_um;
            edits.set_pad_thermal_relief.push_back(std::move(te));
            if (mutable_res) matched_thermal_overrides.push_back(tp);
        } else if (mutable_res) {
            const std::string msg = "power planes: unmatched starved-thermal relaxation override for pad " +
                                    tp.ref + "-" + tp.pin + " (net '" + tp.net_name + "' on " + tp.layer_name +
                                    ") in native .kicad_pcb";
            mutable_res->power_planes.notes.push_back(msg);
            mutable_res->notes.push_back(msg);
            if (mutable_res->power_planes.starved_thermals_relaxed > 0)
                --mutable_res->power_planes.starved_thermals_relaxed;
            for (auto& pz : mutable_res->power_planes.zones) {
                if (pz.net_name == tp.net_name && pz.layer_name == tp.layer_name &&
                    pz.starved_thermals_relaxed > 0) {
                    --pz.starved_thermals_relaxed;
                    break;
                }
            }
        }
    }
    if (mutable_res) mutable_res->power_planes.thermal_pad_overrides = std::move(matched_thermal_overrides);
    if (!edits.add_arcs.empty() && board.default_clearance > 0.0) {
        edits.enforce_min_clearance_um = board.default_clearance;
    }
    return edits;
}

}  // namespace

static int run_prompt(const std::vector<std::string>& args, std::ostream& out, std::ostream& err) {
    std::map<std::string, std::string> values;
    for (std::size_t i = 0; i < args.size(); i += 2) {
        const auto& a = args[i];
        if (a == "--prompt" && (i + 1 == args.size() || args[i + 1].starts_with("--") ||
                                args[i + 1].find_first_not_of(" \t\r\n") == std::string::npos)) {
            err << "error: --prompt needs a non-empty board description\n";
            return kExitUsage;
        }
        if (!(a == "--prompt" || a == "--prompt-out" || a == "--prompt-edit") ||
            i + 1 == args.size() || args[i + 1].empty() || args[i + 1].starts_with("--") ||
            !values.emplace(a, args[i + 1]).second) {
            err << "error: use --prompt TEXT [--prompt-out DIR] [--prompt-edit DIR] alone\n";
            return kExitUsage;
        }
    }
    if (!values.contains("--prompt")) {
        err << "error: --prompt is required\n";
        return kExitUsage;
    }
    const auto router = gui_find_hyperroute_binary();
    const auto relative = fs::path("tools") / "prompt_to_pcb.py";
    auto script = gui_path(router).parent_path() / relative;
    std::error_code ec;
    if (!script.is_absolute() || !fs::is_regular_file(script, ec))
        script = fs::path(__FILE__).parent_path().parent_path() / relative;
    if (!script.is_absolute() || !fs::is_regular_file(script, ec)) {
        err << "error: install tools/prompt_to_pcb.py and its tools directory beside hyperroute\n";
        return kExitError;
    }
    const auto& edit = values["--prompt-edit"];
    const auto& dest = values["--prompt-out"];
    if (dest.empty() && edit.empty() && inspect::locked("prompt-project")) {
        err << "error: " << inspect::refusal << '\n';
        return kExitUsage;
    }
    std::vector<std::string> command{"-I", gui_path_text(script), "--prompt=" + values.at("--prompt"),
                                     "--router=" + router, "--out-dir=" +
                                     (dest.empty() ? (edit.empty() ? "prompt-project" : edit) : dest)};
    if (!edit.empty()) command.push_back("--edit-from=" + edit);
    GuiProcessRunner child;
#ifdef _WIN32
    const char* preferred = "python";
    const char* alternate = "python3";
#else
    const char* preferred = "python3";
    const char* alternate = "python";
#endif
    if (!child.start(preferred, command) && !child.start(alternate, command)) {
        err << "error: --prompt needs Python 3. " << child.snapshot().status_detail << '\n';
        return kExitError;
    }
    while (child.is_running()) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    const auto result = child.snapshot();
    for (const auto& line : result.lines) out << line << '\n';
    return result.exit_code;
}

// Match the router's shortest-first rank. Extra sinks are a local demand
// estimate when no prediction is supplied. Keep IDs in board index space.
static AiRoutingGuidance::NetOrder guided_order(const Board& board, double alpha) {
    std::vector<AiRoutingGuidance::Net> nets;
    std::vector<double> spans(board.nets.size());
    for (std::size_t i = 0; i < board.nets.size(); ++i) {
        const auto& pads = board.nets[i].pads;
        if (pads.size() < 2) continue;
        Box box;
        for (int pad : pads) box.add(board.pads[pad].pos);
        spans[i] = (box.x1 - box.x0) + (box.y1 - box.y0);
        nets.push_back({static_cast<int>(i), {std::nullopt, pads.size() - 2}});
    }
    std::stable_sort(nets.begin(), nets.end(), [&](const auto& a, const auto& b) {
        return spans[a.net_id] < spans[b.net_id];
    });
    return AiRoutingGuidance::compute_guided_net_order(nets, alpha);
}

static int run_studio(const std::vector<std::string>& args, std::ostream& out, std::ostream& err) {
    StudioShot s;
    Vec2 focus{-1, -1};
    s.width = 1024;
    s.height = 700;
    std::string input, output;
    std::set<std::string> seen;
    const auto number = [](const std::string& text, unsigned limit, auto& dest) {
        unsigned value = 0;
        const auto end = text.data() + text.size();
        const auto parsed = std::from_chars(text.data(), end, value);
        if (parsed.ec != std::errc{} || parsed.ptr != end || !value || value > limit)
            throw std::invalid_argument("Invalid studio size or sample count");
        dest = value;
    };
    try {
        for (std::size_t i = 0; i < args.size(); i += 2) {
            const auto& a = args[i];
            if (i + 1 == args.size() || !seen.insert(a).second || args[i + 1].starts_with("--"))
                throw std::invalid_argument("Missing value or repeated option " + a);
            const auto& value = args[i + 1];
            auto choose = [&](std::initializer_list<std::string_view> values) {
                auto it = std::find(values.begin(), values.end(), value);
                if (it == values.end()) throw std::invalid_argument("Invalid value for " + a);
                return unsigned(it - values.begin());
            };
            auto scalar = [&](double low, double high) {
                double v = 0;
                auto end = value.data() + value.size();
                auto parsed = from_chars_double(value.data(), end, v);
                if (parsed.ec != std::errc{} || parsed.ptr != end || !(v >= low && v <= high))
                    throw std::invalid_argument("Invalid value for " + a);
                return v;
            };
            if (a == "--studio-render") input = value;
            else if (a == "--output") output = value;
            else if (a == "--width") number(value, 4096, s.width);
            else if (a == "--height") number(value, 4096, s.height);
            else if (a == "--spp") number(value, 256, s.spp);
            else if (a == "--threads") {
                if (value != "0") number(value, 1024, s.threads);
            } else if (a == "--camera") s.preset = StudioPreset(choose({"HeroMacro", "Studio", "Iso", "Top", "Bottom"}));
            else if (a == "--tone-map") s.tone = StudioTone(choose({"agx", "aces"}));
            else if (a == "--stage") s.stage = StudioStage(choose({"mat", "bench", "walnut", "sweep"}));
            else if (a == "--denoise") s.filter = StudioFilter(choose({"off", "local", "oidn"}));
            else if (a == "--png-bits") s.bits = choose({"8", "16"}) ? 16u : 8u;
            else if (a == "--mask-color") s.colour = studio::Mask(choose({"green", "black", "white", "blue", "red", "purple"}));
            else if (a == "--finish") s.finish = studio::Finish(choose({"ENIG", "HASL", "silver", "OSP"}));
            else if (a == "--lighting") s.rig = StudioRig(choose({"softbox", "rim", "overcast"}));
            else if (a == "--emblem") s.emblem = choose({"off", "on"}) != 0;
            else if (a == "--studio-device") s.accelerate = choose({"auto", "cpu"}) == 0;
            else if (a == "--focal-mm") s.focal_mm = scalar(35, 105);
            else if (a == "--f-stop") s.f_stop = scalar(1.8, 16);
            else if (a == "--orbit-yaw") s.yaw_deg = scalar(-360, 360);
            else if (a == "--orbit-pitch") s.pitch_deg = scalar(-180, 180);
            else if (a == "--studio-zoom") s.zoom = scalar(0.25, 12);
            else if (a == "--pan-x") s.pan_x = scalar(-2, 2);
            else if (a == "--pan-y") s.pan_y = scalar(-2, 2);
            else if (a == "--focus-x") focus.x = scalar(0, 1);
            else if (a == "--focus-y") focus.y = scalar(0, 1);
            else if (a == "--focus-mm") s.focus_um = scalar(0, 1000000) * 1000;
            else throw std::invalid_argument("Unexpected studio option " + a);
        }
        if ((focus.x < 0) != (focus.y < 0) || (focus.x >= 0 && seen.contains("--focus-mm")))
            throw std::invalid_argument("Use --focus-x and --focus-y together without --focus-mm");
        auto ext = lower_extension(output);
        if (lower_extension(input) != ".kicad_pcb" || (ext != ".png" && ext != ".exr") ||
            same_file(input, output) || s.width * s.height > 8388608)
            throw std::invalid_argument("Use --studio-render BOARD.kicad_pcb --output FILE.png or FILE.exr (up to 8388608 pixels)");
    } catch (const std::invalid_argument& e) {
        err << "error: " << e.what() << '\n';
        return kExitUsage;
    }
    try {
        StudioModelRoots roots;
        roots.project = std::filesystem::absolute(input).parent_path();
        auto scene = studio_scene(read_kicad_pcb(read_file(input), UnknownBoardToken::Preserve), roots, s);
        if (focus.x >= 0) {
            StudioDock dock;
            dock.configure(s);
            Vec2 pixel{std::clamp(focus.x * s.width - .5, 0., s.width - 1.),
                       std::clamp(focus.y * s.height - .5, 0., s.height - 1.)};
            if (dock.focus(scene.bounds, scene.parts, pixel, scene.board.triangles))
                s.focus_um = dock.request().shot.focus_um;
        }
        bool gpu = false;
        auto image = studio_trace(scene, {s, 0, 1, {}}, gpu);
        auto filter = studio_filter(image, s.filter);
        studio_save(image, s, output);
        // Keep the PNG record for clients of the original still command.
        if (lower_extension(output) == ".png") {
            constexpr std::array cameras{"HeroMacro", "Studio", "Iso", "Top", "Bottom"};
            constexpr std::array filters{"none", "local", "oidn"};
            std::ostringstream record;
            record.imbue(std::locale::classic());
            record << "{\n  \"revision\": 1,\n  \"camera\": \"" << cameras.at(unsigned(s.preset))
                   << "\",\n  \"seed\": 1,\n  \"backend\": \"" << (gpu ? "gpu" : "cpu")
                   << "\",\n  \"filter\": \"" << filters.at(unsigned(filter))
                   << "\",\n  \"width\": " << s.width << ",\n  \"height\": " << s.height
                   << ",\n  \"sample_count\": " << s.spp << "\n}\n";
            std::string error;
            if (!write_file_atomic(fs::path(output).replace_extension(".json"), record.str(), &error))
                throw std::runtime_error(error);
        }
        out << "loaded_models=" << scene.parts.loaded << " solder_joints=" << scene.parts.joints
            << " fallback_body_count=" << scene.parts.fallback << '\n'
            << "device=" << (gpu ? "metal" : "cpu") << " denoise="
            << (filter == StudioFilter::Oidn ? "oidn" : filter == StudioFilter::Local ? "local" : "off") << '\n';
        return 0;
    } catch (const std::exception& e) {
        err << "error: studio render failed: " << e.what() << '\n';
        return 1;
    }
}

namespace {
fs::path job_path(const std::string& path) {
    return std::u8string(path.begin(), path.end());
}

struct MemoryRoute {
    const detail::RouteInput& input;
    detail::RouteOutput& output;
};

int run_srj(const std::vector<std::string>& args, std::ostream& out, std::ostream& err,
            JobResult* job, MemoryRoute* memory) {
    std::string input, output;
    int threads = 0;
    std::set<std::string> seen;
    auto usage = [&] {
        err << "error: use --srj-in FILE --srj-out FILE.json [--threads 1..1024]\n";
        return kExitUsage;
    };
    for (std::size_t i = 0; i < args.size(); i += 2) {
        const auto& a = args[i];
        if (i + 1 == args.size() || !seen.insert(a).second) return usage();
        const auto& value = args[i + 1];
        if (value.empty() || value.starts_with("--")) return usage();
        if (a == "--srj-in") input = value;
        else if (a == "--srj-out") output = value;
        else if (a == "--threads") {
            const auto end = value.data() + value.size();
            const auto parsed = std::from_chars(value.data(), end, threads);
            if (parsed.ec != std::errc{} || parsed.ptr != end || threads < 1 || threads > 1024) return usage();
        } else return usage();
    }
    if (input.empty() || (!memory && lower_extension(output) != ".json" && lower_extension(output) != ".srj"))
        return usage();
    if (!check_no_path_alias(output, "--srj-out", {input}, err)) return kExitUsage;
    try {
        std::optional<SrjProblem> file;
        if (!memory) file.emplace(parse_srj(read_file(input)));
        const auto& problem = memory ? memory->input.problem : *file;
        auto opt = problem.options;
        opt.threads = threads;
        const auto& board = problem.board;
        auto result = route_board(board, opt);
        const bool clear = srj_clear(problem, result);
        if (memory) {
            memory->output = {board, std::move(result), clear};
            return kExitOk;
        }
        out << "SRJ problem_id=" << json_str(problem.problem_id) << " expansions=" << result.expansions
            << " routed=" << result.connections_routed << "/" << result.connections << '\n';
        if (!clear) {
            err << "error: SRJ clearance check failed\n";
            return kExitDrcFailed;
        }
        if (result.connections_off_board || result.connections_routed != result.connections ||
            !srj_connected(board, result)) {
            err << "error: incomplete SRJ route. No output written.\n";
            return kExitPartial;
        }
        if (!write_atomic_bytes(output, export_srj_traces(problem, result), {input}, "SRJ", err)) return kExitError;
        if (job) job->artifacts["srj_out"] = output;
        out << "unsupported_exclusions=0\n";
        return kExitOk;
    } catch (const std::exception& e) {
        err << "error: " << e.what() << '\n';
        return kExitError;
    }
}
}  // namespace
static int run_cli_args(std::vector<std::string> args, std::ostream& out, std::ostream& err,
                        JobResult* job, MemoryRoute* memory = nullptr) {
    std::erase(args, "--view-only");
    if (!args.empty() && args.front() == "merge-driver") {
        merge::Paths files, other;
        std::string project, report;
        unsigned threads = 1;
        std::set<std::string> seen;
        for (std::size_t i = 1; i < args.size(); ++i) {
            const auto& a = args[i];
            if (++i == args.size() || args[i].empty() || args[i].starts_with('-') || !seen.insert(a).second) {
                err << "Supply one value per merge option.\n";
                return 2;
            }
            const auto& value = args[i];
            if (a == "--base") files.base = value;
            else if (a == "--ours") files.ours = value;
            else if (a == "--theirs") files.theirs = value;
            else if (a == "--out") files.out = value;
            else if (a == "--companion-base") other.base = value;
            else if (a == "--companion-ours") other.ours = value;
            else if (a == "--companion-theirs") other.theirs = value;
            else if (a == "--companion-out") other.out = value;
            else if (a == "--merge-project") project = value;
            else if (a == "--report") report = value;
            else if (a == "--threads") {
                const auto end = value.data() + value.size();
                const auto parsed = std::from_chars(value.data(), end, threads);
                if (parsed.ec != std::errc{} || parsed.ptr != end || !threads || threads > 1024) {
                    err << "Use a thread count from 1 to 1024.\n";
                    return 2;
                }
            } else {
                err << "Unknown merge option " << a << '\n';
                return 2;
            }
        }
        return merge::run(files, other, project, report, threads, out, err);
    }
    if (!args.empty() && args.front() == "ci-card") {
        card::Options request;
        std::set<std::string> seen;
        for (std::size_t i = 1; i < args.size(); ++i) {
            const auto& a = args[i];
            if (++i == args.size() || args[i].empty() || args[i].starts_with('-') || !seen.insert(a).second)
                return card::run({}, out);
            const auto& value = args[i];
            if (a == "--card-base") request.base = value;
            else if (a == "--card-head") request.head = value;
            else if (a == "--card-out") request.out = value;
            else if (a == "--card-repo") request.repo = value;
            else if (a == "--threads") {
                int count = 0;
                const auto end = value.data() + value.size();
                const auto parsed = std::from_chars(value.data(), end, count);
                if (parsed.ec != std::errc{} || parsed.ptr != end || count < 1 || count > 1024)
                    return card::run({}, out);
            } else return card::run({}, out);
        }
        return card::run(request, out);
    }
    if (std::any_of(args.begin(), args.end(), [](const auto& a) { return a == "--srj-in" || a == "--srj-out"; }))
        return run_srj(args, out, err, job, memory);
    if (std::any_of(args.begin(), args.end(), [](const auto& a) {
            return a == "--copper-layers" || a == "--try-layers" || a == "--layer-profiles";
        })) {
        try {
            const auto result = run_layer_command(args);
            if (result.output.empty()) {
                out << result.bytes;
                return result.complete ? kExitOk : kExitPartial;
            }
            if (!write_atomic_bytes(result.output, result.bytes, {result.input}, "board", err)) return kExitError;
            if (job) job->artifacts["pcb"] = result.output;
            return kExitOk;
        } catch (const std::invalid_argument& e) {
            err << "error: " << e.what() << "\n";
            return kExitUsage;
        } catch (const std::exception& e) {
            err << "error: " << e.what() << "\n";
            return kExitError;
        }
    }
    if (std::find(args.begin(), args.end(), "--studio-render") != args.end()) return run_studio(args, out, err);
    if (!args.empty() && args.front() == "session") return run_editor_session(args, out, err);
    if (!args.empty() && (args.front() == "--prompt" || args.front() == "--prompt-out" ||
                          args.front() == "--prompt-edit"))
        return run_prompt(args, out, err);
    auto cli_job_start = std::chrono::steady_clock::now();
    // Check all arguments first. Even an earlier help or file option must not start work.
    for (const auto& a : args) {
        if (a == "--circuit-json-in" || a == "--circuit-json-out") {
            const bool importing = a == "--circuit-json-in";
            const auto pcb_flag = importing ? "--pcb-out" : "--pcb-in";
            std::map<std::string, std::string> files;
            for (std::size_t i = 0; i + 1 < args.size(); i += 2)
                files.emplace(args[i], args[i + 1]);
            const auto& circuit = files[a];
            const auto& pcb = files[pcb_flag];
            const auto& report = files["--report"];
            if (args.size() != (report.empty() ? 4u : 6u) || lower_extension(circuit) != ".json" ||
                lower_extension(pcb) != ".kicad_pcb" || same_file(circuit, pcb) ||
                (!report.empty() && (lower_extension(report) != ".json" || same_file(report, circuit) ||
                                     same_output_name(report, circuit) || same_file(report, pcb)))) {
                err << "error: use " << a << " FILE.json " << pcb_flag
                    << " BOARD.kicad_pcb [--report LOSS.json] with distinct files\n";
                return kExitUsage;
            }
            try {
                const auto& dst = importing ? pcb : circuit;
                auto result = importing ? circuit_json_to_kicad(read_file(circuit))
                                        : kicad_to_circuit_json(read_file(pcb));
                if (report.empty()) out << result.report;
                else if (!write_atomic_bytes(report, result.report, {circuit, pcb}, "report", err)) return kExitError;
                if (!out || !write_atomic_bytes(dst, result.data, {importing ? circuit : pcb, report}, "board", err))
                    return kExitError;
                if (job) job->artifacts[importing ? "pcb" : "circuit_json"] = dst;
                return kExitOk;
            } catch (const std::exception& ex) {
                err << "error: " << a << ": " << ex.what() << '\n';
                return kExitError;
            }
        }
        if (a == "--export-hyp") {
            const auto src = args.front() == a ? 2u : 0u;
            const auto dst = 2u - src;
            if (args.size() != 4 || args[src] != "--pcb-in" || args[dst] != a ||
                !native_extension(args[src + 1]) || lower_extension(args[dst + 1]) != ".hyp" ||
                same_file(args[src + 1], args[dst + 1])) {
                err << "error: use --pcb-in BOARD --export-hyp FILE.hyp with distinct files\n";
                return kExitUsage;
            }
            try {
                const auto& path = args[src + 1];
                const auto report = write_hyp_checked(read_kicad_pcb_file(path), args[dst + 1]);
                for (const auto& loss : report.losses) {
                    const auto kind = loss.disposition == HypDisposition::Refused ? "refused" :
                                      loss.disposition == HypDisposition::Omitted ? "omitted" : "approximated";
                    err << "hyp: " << kind << ' ' << loss.object_id << ": " << loss.reason << '\n';
                }
                if (!report.ok()) return kExitError;
                if (job) job->artifacts["hyp"] = args[dst + 1];
                return kExitOk;
            } catch (const std::exception& e) {
                err << "error: --export-hyp: " << e.what() << '\n';
                return kExitError;
            }
        }
        if (a == "--inspect-hr" || a == "--save-hr" || a == "--export-kicad") {
            try {
                if (a == "--inspect-hr") {
                    if (args.size() != 2 || args.front() != a) {
                        err << "error: use --inspect-hr FILE alone\n";
                        return kExitUsage;
                    }
                    const auto bytes = read_file(args.back());
                    const auto info = inspect_hr_bytes(bytes);
                    read_hr_bytes(bytes, {}, UnknownBoardToken::Preserve);
                    out << "{\"format\":\"hr\",\"verified\":true,\"bytes\":" << info.file_bytes
                        << ",\"board_bytes\":" << info.board_bytes << ",\"layers\":" << info.layers
                        << ",\"nets\":" << info.nets << ",\"footprints\":" << info.footprints
                        << ",\"segments\":" << info.segments << ",\"arcs\":" << info.arcs
                        << ",\"vias\":" << info.vias << ",\"zones\":" << info.zones << "}\n";
                    return kExitOk;
                }
                const auto src = args.front() == a ? 2u : 0u;
                const auto dst = 2u - src;
                const bool save = a == "--save-hr";
                if (args.size() != 4 || args[src] != "--pcb-in" || args[dst] != a ||
                    !native_extension(args[src + 1]) || (!save && lower_extension(args[src + 1]) != ".hr") ||
                    lower_extension(args[dst + 1]) != (save ? ".hr" : ".kicad_pcb") ||
                    same_file(args[src + 1], args[dst + 1])) {
                    err << "error: use --pcb-in BOARD with " << a << " and a distinct "
                        << (save ? ".hr" : ".kicad_pcb") << " destination\n";
                    return kExitUsage;
                }
                const auto& path = args[src + 1];
                const auto pcb = lower_extension(path) == ".hr"
                    ? read_hr_file(path, {}, UnknownBoardToken::Preserve)
                    : read_kicad_pcb(read_file(path), UnknownBoardToken::Preserve);
                if (save) write_hr_file(args[dst + 1], pcb);
                else if (!write_atomic_bytes(args[dst + 1], pcb.raw_text, {path}, "board", err)) return kExitError;
                if (job) job->artifacts["pcb_out"] = args[dst + 1];
                return kExitOk;
            } catch (const std::exception& e) {
                err << "error: " << a << ": " << e.what() << "\n";
                return kExitError;
            }
        }
        if (a == "--live-replay") {
            if (args.size() != 2 || args.front() != a || args.back().empty() || args.back().starts_with('-')) {
                err << "error: use --live-replay FILE alone\n";
                return kExitUsage;
            }
            std::ifstream in(job_path(args.back()), std::ios::binary);
            return replay_stream(in, out, err) ? kExitOk : kExitError;
        }
        if (a == "--sim-triage") return run_sim_triage(args, std::cin, out, err);
        if (a == "--tdr-net") {
            std::map<std::string, std::string> files;
            std::set<std::string> allowed{"--pcb-in", "--tdr-net", "--xsignals", "--threads"};
            for (std::size_t i = 0; i < args.size(); i += 2) {
                if (!allowed.erase(args[i]) || i + 1 == args.size() || args[i + 1].empty() ||
                    args[i + 1].starts_with('-')) {
                    err << "error: invalid or repeated TDR option " << args[i] << '\n';
                    return kExitUsage;
                }
                files.emplace(args[i], args[i + 1]);
            }
            double threads = 1;
            if (!files.contains("--pcb-in") || (files.contains("--threads") &&
                (!to_double(files.at("--threads"), threads) || threads < 1 || threads > 1024 ||
                 std::floor(threads) != threads))) {
                err << "error: use --tdr-net with --pcb-in and an optional thread count from 1 to 1024\n";
                return kExitUsage;
            }
            try {
                const auto board = read_kicad_pcb_file(files.at("--pcb-in"));
                out << tdr_json(inspect_tdr(board, files.at(a), files["--xsignals"]));
                return kExitOk;
            } catch (const std::exception& e) {
                err << "error: --tdr-net: " << e.what() << '\n';
                return kExitError;
            }
        }
        if (a == "--fab-price-class") {
            const std::size_t profile = args.front() == a ? 1 : 3;
            const std::size_t board = profile == 1 ? 3 : 1;
            if (args.size() != 4 || args[board - 1] != "--pcb-in" || args[profile - 1] != a ||
                args[board].empty() || args[board].starts_with('-') ||
                (args[profile] != "precision_standard" && args[profile] != "eurocircuits_pool")) {
                err << "error: use --pcb-in BOARD --fab-price-class precision_standard|eurocircuits_pool alone\n";
                return kExitUsage;
            }
            try {
                const auto pcb = read_kicad_pcb_file(args[board]);
                out << fab_price_tier_json(audit_fab_price_tier(pcb, args[profile]));
                return kExitOk;
            } catch (const std::exception& e) {
                err << "error: --fab-price-class: " << e.what() << '\n';
                return kExitError;
            }
        }
        if (a == "--certify-gerber-netlist") {
            if (args.size() != 2 || args.front() != a || args.back().empty() || args.back().starts_with("-")) {
                err << "error: use --certify-gerber-netlist with one manifest\n";
                return kExitUsage;
            }
            auto cert = certify_gerber_netlist_file(args.back());
            out << cert.json;
            using Verdict = GerberNetlistCertificate::Verdict;
            if (cert.verdict == Verdict::Certified) return kExitOk;
            return cert.verdict == Verdict::Failed ? kExitDrcFailed : kExitPartial;
        }
        if (a == "--lint-schematic" || a == "--preflight-schematic-plan") {
            const bool plan = a == "--preflight-schematic-plan";
            const bool write = plan && args.size() == 4 && args[2] == "--sch-out" &&
                               !args[3].empty() && !args[3].starts_with("-");
            if (&a != &args.front() || (args.size() != 2 && !write) ||
                args[1].empty() || args[1].starts_with("-")) {
                err << "error: " << a << " needs one input file. Only a plan accepts --sch-out FILE.kicad_sch.\n";
                return kExitUsage;
            }
            try {
                if (write && !check_no_path_alias(args[3], "--sch-out", {args[1]}, err)) return kExitUsage;
                const auto bytes = read_file(args[1]);
                const auto result = plan ? preflight_schematic_plan(bytes, write ? args[3] : "")
                                         : lint_schematic(bytes);
                out << result.json() << '\n';
                return result.passed() ? kExitOk : kExitDrcFailed;
            } catch (const std::exception& e) {
                err << "error: " << a << ": " << e.what() << '\n';
                return kExitError;
            }
        }
        if (a == "--verify-intervals") {
            if (args.size() != 2 || args.front() != a || args.back().empty() || args.back().starts_with("-")) {
                err << "error: use --verify-intervals FILE alone\n";
                return kExitUsage;
            }
            try {
                const auto report = verify_intervals(read_file(args.back()));
                out << report.json;
                return report.passed ? kExitOk : kExitDrcFailed;
            } catch (const std::exception& e) {
                err << "error: " << e.what() << '\n';
                return kExitError;
            }
        }
        if (a == "--em-cutout") return run_em_cutout(args, out, err);
        if (a == "--fdtd-extract") {
            std::map<std::string, std::string> files;
            for (std::size_t i = 0; i + 1 < args.size(); i += 2) files.emplace(args[i], args[i + 1]);
            if (args.size() != 6 || !files.contains("--pcb-in") || !files.contains(a) || !files.contains("--output")) {
                err << "error: use --pcb-in BOARD --fdtd-extract SPEC --output FILE.sNp\n";
                return kExitUsage;
            }
            try {
                fdtd_extract_files(files.at("--pcb-in"), files.at(a), files.at("--output"));
                return kExitOk;
            } catch (const std::exception& e) {
                err << "error: " << e.what() << '\n';
                return kExitSimulationFailed;
            }
        }
        if (a == "--doctor" || a == "--doctor=json") {
            if (args.size() != 1) {
                err << "error: use --doctor alone\n";
                return kExitUsage;
            }
            return detail::report_doctor(detail::check_host(), out, a == "--doctor=json");
        }
    }
    if (!args.empty()) {
        const std::string& a = args.front();
        if (a == "--explain-rule") return explain_rule_cli(args, out, err);
    }
    std::string live_board, finished_board, live_record;
    bool recording_failed = false;
    bool live_hold = false;
    std::size_t viewer_args = 0;
    std::string input, output, report, cancel_file, inspect_diff_pair_name, inspect_gerber_path, pcb_in, pcb_out, currents_file;
    std::string gen_footprint_spec;
    bool package_3d = false;
    std::optional<IpcDensity> ipc_density_override;
    std::string gerber_html, gerber_audit, aperture_board;
    std::string inspect_channel_spec, channel_conflict;
    std::string match_lengths_file, length_report;
    NativeAction native;
    WhatIf what_if;
    std::string native_path_error;
    bool other_options = false;
    bool yield_set = false;
    bool normalize = false;
    std::vector<std::string> via_spans;
    detail::NetScopeFilter protection;
    std::string audit_json_path, report_html_path;
    std::string emc_config_path, emc_json_path, emc_html_path;
    std::optional<EmcProfile> emc_profile_override;
    std::vector<std::pair<FindingNumber, std::string>> finding_pages;
    std::string density_path;
    std::string bounds_path;
    std::string insulation_path;
    bool route_surface = false;
    std::string surface_conflict;
    std::string copper_overlap_path;
    std::string xsignals_path;
    std::string test_access_file, access_option;
    std::optional<DftPlan> dft_plan;
    std::optional<TestAccessOptions> test_access;
    bool test_access_conflict = false;
    std::string tool_access_path;
    std::string feedback_path;
    AssemblyVariantOptions assembly;
    std::string bom_path;
    std::string position_path, position_profile;
    bool assembly_list = false;
    std::string commutation_loops_path;
    std::string verify_against_input, eco_in_file, swap_was_is_file;
    bool no_verify_against_input = false;
    std::string roles_from;
    std::string floorplan_file, place_report_path, floorplan_svg, floorplan_out, bypass_loops_file, layout_templates_file;
    bool draw_floorplan_signals = true;
    std::string_view preview_conflict;
    std::string check_floorplan_file;
    std::string height_file;
    bool height_check = false;
    std::string_view check_floorplan_conflict;
    std::string reuse_file;
    std::string_view reuse_conflict, reuse_duplicate, reuse_missing_path;
    std::optional<ReuseVariant> reuse_variant;
    std::string preroute_file, box_spec;
    std::string record_wave_file, replay_wave_file;
    bool diagnose = false;
    std::string preview_net;
    std::string conflict_replay_file;
    std::optional<grid_router::AiRouteTrace> route_trace;
    WaveCapture wave_capture;
    bool wave_index_set = false;
    std::string plan_file, save_plan_file, plan_report_path, resume_file;
    PlacementMode place_mode = PlacementMode::Off;
    bool place_set = false;
    RuleAreasMode rule_areas_mode = RuleAreasMode::Soft;
    bool rule_areas_set = false;
    bool place_only = false, place_closure = false;
    std::string closure_prior;
    std::optional<double> decap_hold, decap_standoff;
    bool fast_legalize = false;
    bool placer_gpu = false;
    bool stop_on_ignored_rule = false;
    bool place_weights_inferred = true;
    std::string place_weights_mode = "inferred";
    std::optional<NetWeightTrial> net_weight_trial;
    bool place_weights_set = false;
    std::set<std::string> pin_classes;
    bool place_pins_set = false;
    bool place_decoupling = false;
    bool place_decoupling_set = false;
    bool place_designators = true;
    bool place_designators_set = false;
    std::uint64_t place_seed = 1;
    bool place_seed_set = false;
    std::optional<double> place_gap_um, place_grid_um;
    RegionInferOptions region_options;
    int place_rounds = 4;
    bool place_rounds_set = false;
    bool autoroute = false;
    bool require_complete = false;
    bool estimate_only = false;
    std::string land_dir, land_brands, land_report, land_input_sha;
    bool land_strict = false, land_conflict = false;
    bool audit_cuts = false, cut_gap_set = false;
    cuts::Options cut_options;
    bool portfolio_pareto = false;
    bool variant_portfolio = false;
    std::vector<std::string> guide_layers;
    bool time_matching = false;
    bool audit_board_flag = false;
    bool add_teardrops = false;
    TeardropParityOptions drop_options;
    bool drop_settings = false;
    bool repair_hygiene = false;
    double max_drill_mm = 6.3;
    ViaStubOptions via_stubs;
    double max_drill_aspect = FabDrillAuditOptions{}.max_aspect_ratio;
    double min_inside_radius_um = kDefaultMinInsideRadiusUm;
    std::optional<FabCapabilityProfile> fab_profile;  // empty: the layer count of the board selects it
    bool fab_profile_set = false;
    std::optional<FabWeightMaskOptions> fab_weight_mask;
    bool fab_recommended = false;
    std::string fab_limits_file;
    std::optional<double> transition_limit_um;
    std::optional<double> return_cap_frequency_hz;
    std::optional<double> return_cap_max_impedance_ohm;
    std::optional<double> plane_edge_h;
    std::optional<double> board_edge_h;
    std::optional<AssemblerProfile> assembler_profile;
    std::optional<double> solder_heat_near_mm;
    std::optional<double> hole_head_clear_mm;
    std::optional<double> cap_stress_mm;
    std::optional<double> cap_stress_angle_deg;
    std::optional<double> cap_stress_min_size_mm;
    std::optional<double> converter_input_cap_mm;
    bool passive_ratings_flag = false;
    std::optional<double> passive_cap_margin;
    std::optional<double> passive_res_margin;
    std::optional<double> passive_ind_margin;
    std::optional<PdnCavityRequest> pdn_cavity;
    unsigned aging_years = 0;
    bool pdn_impedance_flag = false;
    std::vector<PdnRailTargetSpec> cli_pdn_targets;
    std::string audit_part_data_path;
    std::vector<NetClassParallelRule> cli_max_parallel_rules;
    std::vector<std::string> length_group_args;
    bool progress = false;
    RouterOptions opt;
    bool diff_staggered_crossover = false;
    bool protect_thermal_spokes = false;
    bool rescue = false;
    RelaxRescueOptions rescue_options;
    bool ai_guide = false, guide_alpha_explicit = false;
    double guide_alpha = 0.35;
    std::vector<RuleFloor> floors;
    std::vector<fs::path> list_file_inputs;
    bool max_iterations_set = false;
    bool pass_rollback_set = false;
    bool temp_rise_set = false;
    bool edge_clearance_set = false;
    bool min_clearance_set = false;
    bool clamp_net_class_min = false;
    bool hole_clearance_set = false;
    bool hole_to_hole_set = false;
    bool clearance_margin_set = false;
    bool strict_sizes_set = false;
    bool fab_tier_set = false;
    bool policy_flag_set = false;
    std::string dc_cases_file;
    std::string thermal_figure_out_file;
    std::map<std::string, std::string> spice;
    bool supply_order = false;
    std::string extract_pex_file;
    PexOptions pex_opt;
    bool pex_flag_set = false;
    std::string cross_format_report;
    std::string input_supplement;
    std::string truth_manifest;
    std::string check_ses_target;
    std::string text_collisions;
    std::string sch_create;
    std::string sch_edit;
    std::string sch_in;
    std::string sch_out;
    std::string sch_sync;
    std::vector<std::string> layer_directions;
    std::string router_profile_file;
    bool pour_layer_cost = false;
    std::string query_spec;
    bool seed_plan = false, seed_conflict = false, approval_conflict = false;
    std::string approval_file;
    bool query_via = false, query_conflict = false;
    long long trial_budget = 0;
    bool trial_conflict = false;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string& a = args[i];
        if (a != "--audit-land-patterns" && a != "--trusted-brands" && a != "--strict-land-patterns" &&
            a != "--pcb-in" && a != "--pcb-out" && a != "--report" && a != "--report-html" &&
            a != "--threads" && a != "--output" && a != "--require-complete")
            land_conflict = true;
        if (a == "--test-access" || a == "--dft-coverage") {
            if (!test_access_file.empty() || ++i >= args.size() || args[i].empty() || args[i].starts_with('-')) {
                err << "error: Give one file for " << a << ".\n";
                return kExitUsage;
            }
            access_option = a;
            test_access_file = args[i];
            list_file_inputs.emplace_back(test_access_file);
            continue;
        }
        if (a != "--pcb-in" && a != "--audit-board" && a != "--audit-json" && a != "--report-html")
            test_access_conflict = true;
        if (a == "--seed-routing-plan") {
            if (seed_plan) seed_conflict = true;
            seed_plan = true;
            continue;
        }
        if (a == "--require-approved-plan") {
            if (!approval_file.empty() || i + 1 == args.size() || args[i + 1].empty() || args[i + 1].starts_with('-')) {
                err << "error: --require-approved-plan needs one file.\n";
                return kExitUsage;
            }
            approval_file = args[++i];
            continue;
        }
        // Other operations can start a route before the DSN reader runs.
        if (a != "--input" && a != "--output" && a != "--pcb-in") {
            seed_conflict = true;
            if (a != "--pcb-out" && a != "--report" && a != "--threads" && a != "--grid-um" &&
                a != "--max-iterations" && a != "--plan" && a != "--autoroute" && a != "--verbose" &&
                a != "--edge-clearance-um" && a != "--hole-clearance-um" && a != "--hole-to-hole-um" &&
                a != "--min-clearance-um")
                approval_conflict = true;
        }
        if (a != "--placement-trial" && a != "--input" && a != "--grid-um" && a != "--max-iterations" &&
            a != "--edge-clearance-um" && a != "--min-clearance-um" && a != "--hole-clearance-um" &&
            a != "--hole-to-hole-um")
            trial_conflict = true;
        if (a == "--route-surface") {
            route_surface = true;
            other_options = true;
            continue;
        }
        // Limit the experiment to direct routes. A plan, checkpoint or repair of the
        // output board could publish copper outside the two final checks.
        if (a != "--input" && a != "--output" && a != "--pcb-in" && a != "--pcb-out" &&
            a != "--insulation-domains" && a != "--audit-json" && a != "--report" && a != "--threads" &&
            a != "--grid-um" && a != "--edge-clearance-um" && a != "--min-clearance-um" &&
            a != "--hole-clearance-um" && a != "--hole-to-hole-um" && a != "--hole-to-hole-other-net-um" &&
            a != "--class-width-um" && a != "--class-clearance-um" && a != "--net-width-um" &&
            a != "--net-clearance-um" && a != "--stop-on-ignored-rule")
            surface_conflict = a;
        if (a != "--query-point" && a != "--query-via-sites" && a != "--input" && a != "--grid-um" &&
            a != "--edge-clearance-um" && a != "--min-clearance-um" && a != "--hole-clearance-um" &&
            a != "--hole-to-hole-um" && a != "--hole-to-hole-other-net-um" && a != "--clearance-margin-um" && a != "--class-width-um" &&
            a != "--class-clearance-um" && a != "--net-width-um" && a != "--net-clearance-um")
            query_conflict = true;
        if (a == "--without-dnp") {
            what_if.dnp = true;
            continue;
        }
        if (a == "--without-parts") {
            std::vector<std::string> names;
            std::string why;
            if (i + 1 >= args.size() || args[i + 1].starts_with("-") || !name_list(args[i + 1], names, why)) {
                err << "error: --without-parts needs " << (why.empty() ? "a list of references" : why) << "\n";
                return kExitUsage;
            }
            const auto& value = args[++i];
            if (value.starts_with('@')) list_file_inputs.emplace_back(value.substr(1));
            what_if.refs.insert(names.begin(), names.end());
            continue;
        }
        // Reject all other actions before any of them can write a file.
        if (a != "--input" && a != "--report" && a != "--pcb-in" && a != "--threads" &&
            a != "--grid-um" && a != "--max-iterations")
            what_if.conflict = a;
        // Record option names here so a path or a channel name cannot act as a switch.
        if (a != "--input" && a != "--plan" && a != "--report" && a != "--inspect-channel")
            channel_conflict = a;
        if (a != "--check-floorplan" && a != "--pcb-in" && a != "--report" && a != "--rule-areas")
            check_floorplan_conflict = a;
        if (a != "--no-floorplan-signals" && a != "--floorplan-svg" && a != "--floorplan-out" && a != "--pcb-in" && a != "--floorplan" && a != "--report" &&
            a != "--currents-file" && a != "--net-current" && a != "--temp-rise-c" &&
            a != "--threads" && a != "--place" && a != "--place-only" && a != "--placer-gpu" && a != "--rule-areas" &&
            a != "--place-crystals" && a != "--place-protection" && a != "--place-series" &&
            a != "--place-parallel" && a != "--place-feedback" &&
            a != "--place-weights" && a != "--place-decoupling" && a != "--place-designators" && a != "--place-seed" &&
            a != "--place-gap-um" && a != "--place-grid-um" && a != "--placer-fast-legalize" && a != "--place-heights" &&
            a != "--region-switching-analog-mm" && a != "--region-linear-analog-mm" &&
            a != "--region-switching-clock-mm" && a != "--region-digital-analog-mm" &&
            a != "--place-rounds" && a != "--place-report" && a != "--pcb-out") preview_conflict = a;
        if ((a == "--currents-file" && (!currents_file.empty() || i + 1 >= args.size() ||
                                       args[i + 1].empty() || args[i + 1].starts_with('-'))) ||
            (a == "--place" && place_set)) preview_conflict = a;
        // The reuse option can follow the paths. Defer these checks until the mode is known.
        if (a == "--pcb-in" || a == "--pcb-out" || a == "--place-report" || a == "--floorplan" ||
            a == "--reuse-layout") {
            if ((a == "--pcb-in" && !pcb_in.empty()) || (a == "--floorplan" && !floorplan_file.empty()) ||
                (a == "--pcb-out" && !pcb_out.empty()) || (a == "--place-report" && !place_report_path.empty())) {
                reuse_duplicate = a;
            }
            if (i + 1 < args.size() && (args[i + 1].empty() || args[i + 1].starts_with('-'))) {
                reuse_missing_path = a;
            }
        } else if (a != "--reuse-variant" && a != "--threads" &&
                   a != "--verify-against-input" && a != "--eco-in" && a != "--no-verify-against-input") {
            reuse_conflict = a;
        }
        if (a == "--query-point" || a == "--query-via-sites") {
            if (!query_spec.empty() || i + 1 == args.size() || args[i + 1].empty() || args[i + 1].starts_with("--")) {
                err << "error: Specify one coordinate query and its value.\n";
                return kExitUsage;
            }
            query_via = a == "--query-via-sites";
            query_spec = args[++i];
            continue;
        }
        if (a == "--spice" || a == "--spice-engine" || a == "--spice-schematic" || a == "--spice-pex" ||
            a == "--spice-ibis" || a == "--spice-max-points" || a == "--spice-tune" || a == "--lint-spice-model") {
            if (i+1 == args.size() || args[i+1].empty() || args[i+1].starts_with('-') || spice.contains(a)) {
                err << "error: Specify " << a << " once with a value.\n";
                return kExitUsage;
            }
            spice.emplace(a, args[++i]);
            continue;
        }
        if (a == "--dc-cases" || a == "--supply-order") {
            if (i + 1 >= args.size() || args[i + 1].empty() || args[i + 1].starts_with('-')) {
                err << "error: " << a << " needs a path\n";
                return kExitUsage;
            }
            supply_order = a == "--supply-order";
            dc_cases_file = args[++i];
            continue;
        }
        if (a == "--thermal-figure-out") {
            if (i + 1 >= args.size() || args[i + 1].empty() || args[i + 1].starts_with('-')) {
                err << "error: --thermal-figure-out needs an output .svg, .png, or .pdf path\n";
                return kExitUsage;
            }
            thermal_figure_out_file = args[++i];
            continue;
        }
        if (a == "--extract-pex") {
            if (i + 1 >= args.size() || args[i + 1].empty() || args[i + 1].starts_with('-')) {
                err << "error: --extract-pex needs an output .spice or .cir path\n";
                return kExitUsage;
            }
            extract_pex_file = args[++i];
            continue;
        }
        if (a == "--pex-fmax-mhz") {
            double fmax_mhz = 0.0;
            if (i + 1 >= args.size() || !to_double(args[i + 1], fmax_mhz) || !(fmax_mhz > 0.0) || fmax_mhz > 1e6) {
                err << "error: --pex-fmax-mhz must be a finite number in (0, 1000000]\n";
                return kExitUsage;
            }
            ++i;
            pex_opt.f_max_hz = fmax_mhz * 1e6;
            pex_flag_set = true;
            continue;
        }
        if (a == "--pex-nets") {
            std::vector<std::string> names;
            std::string why;
            if (i + 1 >= args.size() || args[i + 1].starts_with('-') || !name_list(args[i + 1], names, why)) {
                err << "error: --pex-nets needs " << (why.empty() ? "a list of net names or globs" : why) << "\n";
                return kExitUsage;
            }
            const auto& value = args[++i];
            if (value.starts_with('@')) list_file_inputs.emplace_back(value.substr(1));
            for (auto& nm : names) pex_opt.include_nets.push_back(std::move(nm));
            pex_flag_set = true;
            continue;
        }
        if (a == "--pex-reduce-r-ohm") {
            double r_thr = 0.0;
            if (i + 1 >= args.size() || !to_double(args[i + 1], r_thr) || r_thr < 0.0 || r_thr > 1e6) {
                err << "error: --pex-reduce-r-ohm must be a finite number in [0, 1000000]\n";
                return kExitUsage;
            }
            ++i;
            pex_opt.reduce_r_ohm = r_thr;
            pex_flag_set = true;
            continue;
        }
        if (a == "--pex-reduce-tau-ps") {
            double tau_thr = 0.0;
            if (i + 1 >= args.size() || !to_double(args[i + 1], tau_thr) || tau_thr < 0.0 || tau_thr > 1e9) {
                err << "error: --pex-reduce-tau-ps must be a finite number in [0, 1000000000]\n";
                return kExitUsage;
            }
            ++i;
            pex_opt.reduce_tau_ps = tau_thr;
            pex_flag_set = true;
            continue;
        }
        if (a == "--pex-no-coupling") {
            pex_opt.extract_coupling = false;
            pex_flag_set = true;
            continue;
        }
        // Numeric option: finite, within [lo, hi]; anything else is a usage error.
        auto need = [&](double& dst, double lo, double hi) -> bool {
            if (i + 1 >= args.size() || !to_double(args[i + 1], dst)) {
                err << "error: " << a << " needs a numeric value\n";
                return false;
            }
            if (dst < lo || dst > hi) {
                err << "error: " << a << " must be between " << lo << " and " << hi << "\n";
                return false;
            }
            ++i;
            return true;
        };
        constexpr double kMaxLength = 1e6;   // um (1 m)
        constexpr double kMaxCount = 1e6;    // iterations
        constexpr double kMaxSeconds = 1e7;  // ~116 days
        if (a == "--xsignals") {
            if (!xsignals_path.empty() || i + 1 >= args.size() || args[i + 1].empty() ||
                args[i + 1].starts_with("--")) {
                err << "error: specify one path for --xsignals\n";
                return kExitUsage;
            }
            other_options = true;
            xsignals_path = args[++i];
            list_file_inputs.emplace_back(xsignals_path);
            continue;
        }
        if (a == "--net-bounds" || a == "--insulation-domains" || a == "--density-profile" || a == "--copper-overlap") {
            auto& path = a == "--density-profile"     ? density_path
                         : a == "--net-bounds"        ? bounds_path
                         : a == "--insulation-domains" ? insulation_path
                                                      : copper_overlap_path;
            if (!path.empty() || i + 1 >= args.size() || args[i + 1].empty() ||
                args[i + 1].starts_with("--")) {
                err << "error: specify one path for " << a << "\n";
                return kExitUsage;
            }
            other_options = true;
            path = args[++i];
            list_file_inputs.emplace_back(path);
            audit_board_flag = true;
            continue;
        }
        if (a == "--position-csv" || a == "--position-profile") {
            auto& value = a == "--position-csv" ? position_path : position_profile;
            if (!value.empty() || i + 1 >= args.size() || args[i + 1].empty() || args[i + 1].starts_with("--")) {
                err << "error: specify one value for " << a << "\n";
                return kExitUsage;
            }
            value = args[++i];
            if (a == "--position-csv") list_file_inputs.emplace_back(value);
            assembly_list = audit_board_flag = true;
            continue;
        }
        if (a == "--tool-access" || a == "--regulator-feedback") {
            auto& path = a == "--tool-access" ? tool_access_path : feedback_path;
            if (!path.empty() || i + 1 >= args.size() || args[i + 1].empty() ||
                args[i + 1].starts_with('-')) {
                err << "error: specify " << a << " once with a file path\n";
                return kExitUsage;
            }
            path = args[++i];
            list_file_inputs.emplace_back(path);
            assembly_list = audit_board_flag = true;
            continue;
        }
        if (a == "--assembly-list" || a == "--bom-exclude-dnp") {
            if (a == "--bom-exclude-dnp") assembly.exclude_dnp = true;
            assembly_list = audit_board_flag = true;
            continue;
        }
        if (a == "--assembly-variant" || a == "--assembly-bom" ||
            a == "--bom-variant" || a == "--bom-revision") {
            const bool identity = a == "--bom-variant" || a == "--bom-revision";
            if (i + 1 >= args.size() || (!identity && args[i + 1].empty()) || args[i + 1].starts_with("--") ||
                (a == "--assembly-variant" && !assembly.variant.empty()) ||
                (a == "--assembly-bom" && !bom_path.empty()) ||
                (a == "--bom-variant" && assembly.bom_variant) ||
                (a == "--bom-revision" && assembly.bom_revision)) {
                err << "error: specify one value for " << a << "\n";
                return kExitUsage;
            }
            const auto& value = args[++i];
            if (a == "--assembly-variant") assembly.variant = value;
            if (a == "--bom-variant") assembly.bom_variant = value;
            if (a == "--bom-revision") assembly.bom_revision = value;
            if (a == "--assembly-bom") {
                bom_path = value;
                list_file_inputs.emplace_back(value);
            }
            assembly_list = audit_board_flag = true;
            continue;
        }
        if (a == "--commutation-loops") {
            if (!commutation_loops_path.empty() || i + 1 >= args.size() || args[i + 1].empty() ||
                args[i + 1].starts_with("--")) {
                err << "error: specify one path for --commutation-loops\n";
                return kExitUsage;
            }
            other_options = true;
            commutation_loops_path = args[++i];
            list_file_inputs.emplace_back(commutation_loops_path);
            audit_board_flag = true;
            continue;
        }
        if (a == "--emc-profile") {
            if (i + 1 >= args.size() || args[i + 1].empty() || args[i + 1].starts_with("--")) {
                err << "error: specify a profile for --emc-profile (fcc_part15_b, fcc_part15_a, cispr32_b, cispr32_a, cispr25)\n";
                return kExitUsage;
            }
            const auto parsed_profile = parse_emc_profile(args[++i]);
            if (!parsed_profile) {
                err << "error: unknown --emc-profile '" << args[i]
                    << "' (expected fcc_part15_b, fcc_part15_a, cispr32_b, cispr32_a, or cispr25)\n";
                return kExitUsage;
            }
            other_options = true;
            emc_profile_override = *parsed_profile;
            audit_board_flag = true;
            continue;
        }
        if (a == "--emc-config") {
            if (!emc_config_path.empty() || i + 1 >= args.size() || args[i + 1].empty() ||
                args[i + 1].starts_with("--")) {
                err << "error: specify one path for --emc-config\n";
                return kExitUsage;
            }
            other_options = true;
            emc_config_path = args[++i];
            list_file_inputs.emplace_back(emc_config_path);
            audit_board_flag = true;
            continue;
        }
        if (a == "--emc-json") {
            if (i + 1 >= args.size() || args[i + 1].empty() || args[i + 1].starts_with("--")) {
                err << "error: --emc-json needs a path\n";
                return kExitUsage;
            }
            other_options = true;
            emc_json_path = args[++i];
            audit_board_flag = true;
            continue;
        }
        if (a == "--emc-html") {
            if (i + 1 >= args.size() || args[i + 1].empty() || args[i + 1].starts_with("--")) {
                err << "error: --emc-html needs a path\n";
                return kExitUsage;
            }
            other_options = true;
            emc_html_path = args[++i];
            audit_board_flag = true;
            continue;
        }
        if (a == "--verify-against-input") {
            if (!verify_against_input.empty() || i + 1 >= args.size() || args[i + 1].empty() ||
                args[i + 1].starts_with("--")) {
                err << "error: specify one .kicad_pcb path for --verify-against-input\n";
                return kExitUsage;
            }
            other_options = true;
            verify_against_input = args[++i];
            list_file_inputs.emplace_back(verify_against_input);
            continue;
        }
        if (a == "--eco-in") {
            if (!eco_in_file.empty() || i + 1 >= args.size() || args[i + 1].empty() ||
                args[i + 1].starts_with("--")) {
                err << "error: specify one JSON path for --eco-in\n";
                return kExitUsage;
            }
            other_options = true;
            eco_in_file = args[++i];
            list_file_inputs.emplace_back(eco_in_file);
            continue;
        }
        if (a == "--no-verify-against-input") {
            other_options = true;
            no_verify_against_input = true;
            continue;
        }
        if (a == "--swap-was-is") {
            other_options = true;
            if (!swap_was_is_file.empty() || i + 1 >= args.size() || args[i + 1].empty() ||
                args[i + 1].starts_with("--")) {
                err << "error: specify --swap-was-is once with a change record or permutation JSON path\n";
                return kExitUsage;
            }
            swap_was_is_file = args[++i];
            list_file_inputs.emplace_back(swap_was_is_file);
            continue;
        }
        double v = 0;
        const bool native_value = a == "--tune-diff-pair" || a == "--pin-swap" || a == "--part-data" ||
                                  a == "--swap-contract" || a == "--swap-permutation" || a == "--swap-pairs" ||
                                  a == "--swap-bus-pins" ||
                                  a == "--swap-change-record" || a == "--apply-swap-record" ||
                                  a == "--revert-swap-record" || a == "--compare-schematic-netlist";
        if (!native_value && a != "--infer-currents" && a != "--preflight" && a != "--swap-channels" &&
            a != "--input" && a != "--output" && a != "--report" && a != "--threads")
            other_options = true;
        // Early exits keep the option chain below the MSVC nesting limit (C1061).
        if (a == "--preroute" || a == "--reroute-box") {
            auto& value = a == "--preroute" ? preroute_file : box_spec;
            if (!value.empty() || i + 1 >= args.size() || args[i + 1].empty() || args[i + 1].starts_with("--")) {
                err << "error: Specify one value for " << a << ".\n";
                return kExitUsage;
            }
            value = args[++i];
            if (a == "--preroute") list_file_inputs.emplace_back(value);
            continue;
        }
        if (a == "--record-wave" || a == "--replay-wave" || a == "--conflict-replay") {
            auto& value = a == "--conflict-replay" ? conflict_replay_file :
                          a == "--record-wave" ? record_wave_file : replay_wave_file;
            if (!value.empty() || i + 1 >= args.size() || args[i + 1].empty() || args[i + 1].starts_with("--")) {
                err << "error: Specify one file for " << a << ".\n";
                return kExitUsage;
            }
            value = args[++i];
            if (a == "--replay-wave") list_file_inputs.emplace_back(value);
            continue;
        }
        if (a == "-h" || a == "--help") {
            out << kUsage;
            return kExitOk;
        }
        if (a == "--board-facts" || a == "--list-diff-pairs") {
            // Git can pass a temporary file or a working file whose name starts with '-'.
            const bool plain_path = args.size() == 2 && !args[1].starts_with('-');
            const bool literal_path = args.size() == 3 && args[1] == "--";
            if (i != 0 || (!plain_path && !literal_path) || args.back().empty()) {
                err << "error: Use " << a << " [--] FILE alone.\n";
                return kExitUsage;
            }
            try {
                const auto pcb = read_kicad_pcb_file(args.back());
                out << (a == "--board-facts" ? board_facts(pcb) : diff_pair_inventory_json(pcb));
                return kExitOk;
            } catch (const std::exception& e) {
                err << "error: " << e.what() << "\n";
                return kExitError;
            }
        }
        if (a == "--ai-npus") {
            if (args.size() != 1) {
                err << "error: Use --ai-npus alone.\n";
                return kExitUsage;
            }
            out << ai::npu_inventory_json(ai::discover_npus()) << '\n';
            return kExitOk;
        }
        if (a == "--version") {
            out << "hyperroute " KR_VERSION "\ncommit: " KR_BUILD_COMMIT "\n";
            return kExitOk;
        }
        if (a == "--inspect-channel") {
            if (!inspect_channel_spec.empty() || i + 1 >= args.size() || args[i + 1].empty() ||
                args[i + 1].starts_with("--")) {
                err << "error: Specify --inspect-channel once with a channel name or a JSON path.\n";
                return kExitUsage;
            }
            inspect_channel_spec = args[++i];
            continue;
        }
        if (a == "--check-heights" || a == "--place-heights") {
            if (!height_file.empty() || ++i >= args.size() || args[i].empty() || args[i].starts_with('-')) {
                err << "error: Give one height plan file.\n";
                return kExitUsage;
            }
            height_check = a == "--check-heights";
            height_file = args[i];
            list_file_inputs.emplace_back(height_file);
            continue;
        }
        if (a == "--check-floorplan") {
            if (!check_floorplan_file.empty() || ++i >= args.size() || args[i].empty() ||
                args[i].starts_with('-')) {
                err << "error: specify --check-floorplan once with a file path\n";
                return kExitUsage;
            }
            check_floorplan_file = args[i];
            continue;
        }
        if (a == "--no-floorplan-signals") {
            draw_floorplan_signals = false;
            continue;
        }
        if (a == "--floorplan-svg") {
            if (!floorplan_svg.empty() || ++i >= args.size() || args[i].empty() || args[i].starts_with('-')) {
                err << "error: specify --floorplan-svg once with a file path\n";
                return kExitUsage;
            }
            floorplan_svg = args[i];
            continue;
        }
        if (a == "--floorplan-out") {
            if (!floorplan_out.empty() || ++i >= args.size() || args[i].empty() || args[i].starts_with('-')) {
                err << "error: specify --floorplan-out once with a file path\n";
                return kExitUsage;
            }
            floorplan_out = args[i];
            continue;
        }
        if (a == "--input" || a == "--output" || a == "--report") {
            if (i + 1 >= args.size() || args[i + 1].empty() ||
                args[i + 1].starts_with("--") || args[i + 1] == "-h") {
                err << "error: " << a << " needs a path\n";
                return kExitUsage;
            }
            // The native command can come last. Do not let a second path hide an input
            // from the alias checks, or a missing filename consume another switch.
            auto& path = a == "--input" ? input : a == "--output" ? output : report;
            const auto& value = args[++i];
            if (!path.empty()) native_path_error = "specify " + a + " only once";
            path = value;
            continue;
        }
        if (native_value || a == "--infer-currents" || a == "--preflight" || a == "--swap-channels") {
            // Two operations use more than one option: a repeated --pin-swap, and a contract with its moves or channels.
            const bool same_operation =
                (a == "--pin-swap" && !native.groups.empty()) ||
                (a == "--swap-contract" && native.swap_contract.empty() && native.checks_swap()) ||
                (a == "--swap-permutation" && native.swap_permutation.empty() && native.checks_swap()) ||
                (a == "--swap-bus-pins" && native.swap_bus_pins.empty() && native.checks_swap()) ||
                (a == "--swap-pairs" && native.swap_pairs.empty() && native.checks_swap()) ||
                (a == "--swap-channels" && !native.swap_channels && native.checks_swap()) ||
                (a == "--swap-change-record" && native.swap_change_record.empty() && native.checks_swap());
            if (native.active() && !same_operation) {
                err << "error: Specify one native board operation.\n";
                return kExitUsage;
            }
            if (a == "--preflight") {
                native.preflight = true;
            } else if (a == "--infer-currents") {
                native.infer = true;
            } else if (a == "--swap-channels") {
                native.swap_channels = true;
            } else if (++i >= args.size() || args[i].empty() || args[i].starts_with("--")) {
                err << "error: " << a << " needs a value.\n";
                return kExitUsage;
            } else if (a == "--tune-diff-pair") {
                native.pair = args[i];
            } else if (a == "--part-data") {
                native.cache = args[i];
            } else if (a == "--swap-contract") {
                native.swap_contract = args[i];
            } else if (a == "--swap-permutation") {
                native.swap_permutation = args[i];
            } else if (a == "--swap-bus-pins") {
                native.swap_bus_pins = args[i];
            } else if (a == "--swap-pairs") {
                native.swap_pairs = args[i];
            } else if (a == "--swap-change-record") {
                native.swap_change_record = args[i];
            } else if (a == "--apply-swap-record") {
                native.apply_swap_record = args[i];
            } else if (a == "--revert-swap-record") {
                native.revert_swap_record = args[i];
            } else if (a == "--compare-schematic-netlist") {
                native.compare_schematic_netlist = args[i];
            } else if (!native.add_group(args[i])) {
                err << "error: Use --pin-swap REF:PAD,PAD with distinct pads.\n";
                return kExitUsage;
            }
            continue;
        }
        if (a == "--skip-net") {
            if (i + 1 >= args.size()) {
                err << "error: --skip-net needs a net name\n";
                return kExitUsage;
            }
            opt.skip_nets.push_back(args[++i]);
            continue;
        }
        if (a == "--class-width-um" || a == "--class-clearance-um" || a == "--net-width-um" ||
                   a == "--net-clearance-um") {
            // NAME=N: the name may itself contain '=', so split at the last one.
            const std::string arg = i + 1 < args.size() ? args[i + 1] : std::string();
            const std::size_t eq = arg.rfind('=');
            if (eq == std::string::npos || eq == 0 || !to_double(arg.substr(eq + 1), v) || v <= 0 || v > kMaxLength) {
                err << "error: " << a << " needs NAME=N with N in micrometres (0 < N <= " << kMaxLength << ")\n";
                return kExitUsage;
            }
            ++i;
            RuleFloor f;
            f.target = a.rfind("--class", 0) == 0 ? RuleFloor::Target::Class : RuleFloor::Target::Net;
            f.pattern = arg.substr(0, eq);
            (a.find("width") != std::string::npos ? f.width : f.clearance) = v;
            floors.push_back(f);
            continue;
        }
        if (a == "--widen-kept") {
            if (i + 1 >= args.size()) {
                err << "error: --widen-kept needs NET=UM with a positive width in micrometres.\n";
                return kExitUsage;
            }
            WidenKeptTarget target;
            std::string why;
            if (!parse_widen_kept_spec(args[++i], target, why)) {
                err << "error: --widen-kept: " << why << "\n";
                return kExitUsage;
            }
            opt.widen_kept.push_back(std::move(target));
            continue;
        }
        if (a == "--grid-um") {
            if (!need(v, 0, kMaxLength)) return kExitUsage;
            opt.grid_um = v;
            continue;
        }
        if (a == "--edge-clearance-um") {
            if (!need(v, 0, kMaxLength)) return kExitUsage;
            opt.edge_clearance_um = v;
            edge_clearance_set = true;
            continue;
        }
        if (a == "--clamp-net-class-min") {
            clamp_net_class_min = true;
            continue;
        }
        if (a == "--min-clearance-um") {
            if (!need(v, 0, kMaxLength)) return kExitUsage;
            opt.min_clearance_um = v;
            min_clearance_set = true;
            continue;
        }
        if (a == "--hole-clearance-um") {
            if (!need(v, 0, kMaxLength)) return kExitUsage;
            opt.hole_clearance_um = v;
            hole_clearance_set = true;
            continue;
        }
        if (a == "--hole-to-hole-um") {
            if (!need(v, 0, kMaxLength)) return kExitUsage;
            opt.hole_to_hole_um = v;
            hole_to_hole_set = true;
            continue;
        }
        if (a == "--hole-to-hole-other-net-um") {
            if (!need(v, 0, kMaxLength)) return kExitUsage;
            opt.hole_to_hole_other_net_um = v;
            continue;
        }
        if (a == "--clearance-margin-um") {
            if (!need(v, 0, kMaxLength)) return kExitUsage;
            opt.clearance_margin_um = v;
            clearance_margin_set = true;
            continue;
        }
        if (a == "--neckdown-um") {
            if (!need(v, 0, kMaxLength)) return kExitUsage;
            opt.neckdown_um = v;
            continue;
        }
        if (a == "--placement-trial") {
            const std::string_view value = ++i < args.size() ? std::string_view(args[i]) : std::string_view("");
            const auto end = value.data() + value.size();
            const auto parsed = std::from_chars(value.data(), end, trial_budget);
            if (parsed.ec != std::errc{} || parsed.ptr != end || trial_budget <= 0) {
                err << "error: --placement-trial needs a positive integer.\n";
                return kExitUsage;
            }
            continue;
        }
        if (a == "--max-iterations") {
            if (!need(v, 1, kMaxCount)) return kExitUsage;
            opt.max_iterations = static_cast<int>(v);
            max_iterations_set = true;
            continue;
        }
        if (a == "--self-check") {
            opt.self_check = true;
            continue;
        }
        if (a == "--yield-stop-exp") {
            const std::string_view value = ++i < args.size() ? std::string_view(args[i]) : std::string_view("");
            const auto end = value.data() + value.size();
            const auto parsed = std::from_chars(value.data(), end, opt.yield_stop_exp_per_cleared);
            if (parsed.ec != std::errc{} || parsed.ptr != end || opt.yield_stop_exp_per_cleared < 0) {
                err << "error: --yield-stop-exp needs a nonnegative integer.\n";
                return kExitUsage;
            }
            yield_set = true;
            continue;
        }
        if (a == "--normalize-existing") {
            normalize = true;
            continue;
        }
        if (a == "--edge-pad-windows") {
            opt.edge_pad_windows = true;
            continue;
        }
        if (a == "--via-span") {
            if (++i >= args.size() || args[i].empty() || args[i].starts_with("--")) {
                err << "error: --via-span needs a layer span and a via type.\n";
                return kExitUsage;
            }
            via_spans.push_back(args[i]);
            opt.allow_partial_vias = true;
            continue;
        }
        if (a == "--c10-pad-recovery") {
            opt.c10_pad_recovery = true;
            continue;
        }
        if (a == "--stall-iterations") {
            if (!need(v, 0, kMaxCount)) return kExitUsage;
            opt.stall_iterations = static_cast<int>(v);
            continue;
        }
        if (a == "--via-cost") {
            if (!need(v, 0, kMaxLength)) return kExitUsage;
            opt.via_cost = v;
            continue;
        }
        if (a == "--threads") {
            if (!need(v, 1, 1024)) return kExitUsage;
            opt.threads = static_cast<int>(v);
            continue;
        }
        if (a == "--time-limit-s") {
            if (!need(v, 0, kMaxSeconds)) return kExitUsage;
            opt.time_limit_s = v;
            continue;
        }
        if (a == "--plane-fanout-um") {
            if (!need(v, 0, kMaxLength)) return kExitUsage;
            opt.plane_fanout_um = v;
            continue;
        }
        if (a == "--protect-outer-power-layers") {
            opt.protect_outer_power_layers = true;
            continue;
        }
        if (a == "--auto-planes") {
            opt.auto_planes = true;
            continue;
        }
        if (a == "--power-stage-pours") {
            opt.power_stage_pours = true;
            continue;
        }
        if (a == "--plane") {
            if (i + 1 >= args.size()) {
                err << "error: --plane needs NET:LAYER (e.g. GND:In1.Cu,+3V3:In2.Cu)\n";
                return kExitUsage;
            }
            std::vector<PlaneSpec> parsed;
            std::string why;
            if (!parse_plane_specs_list(args[++i], parsed, why)) {
                err << "error: --plane: " << why << "\n";
                return kExitUsage;
            }
            for (const auto& ps : parsed) opt.plane_specs.push_back(ps.net_name + ":" + ps.layer_name);
            continue;
        }
        if (a == "--plane-share") {
            if (!need(v, 0, kMaxLength)) return kExitUsage;
            opt.plane_share_um = v;
            continue;
        }
        if (a == "--relax-thermal-gap") {
            opt.relax_thermal_gap = true;
            continue;
        }
        if (a == "--current-plane") {
            if (i + 1 == args.size() || args[i + 1].empty() || args[i + 1].starts_with('-')) {
                err << "error: --current-plane needs a copper layer name.\n";
                return kExitUsage;
            }
            opt.current_planes.push_back(args[++i]);
            continue;
        }
        if (a == "--plane-solid-nets") {
            std::vector<std::string> names;
            std::string why;
            if (i + 1 >= args.size() || !name_list(args[i + 1], names, why)) {
                err << "error: --plane-solid-nets needs " << (i + 1 >= args.size() ? "a list of net names" : why) << "\n";
                return kExitUsage;
            }
            const std::string& raw_list = args[++i];
            if (!raw_list.empty() && raw_list[0] == '@') list_file_inputs.emplace_back(raw_list.substr(1));
            opt.plane_solid_nets.insert(opt.plane_solid_nets.end(), names.begin(), names.end());
            continue;
        }
        if (a == "--net-current") {
            if (i + 1 >= args.size()) {
                err << "error: --net-current needs NET:CURRENT[A][@DELTAT[C]] (e.g. +5V:3.0A)\n";
                return kExitUsage;
            }
            NetCurrentSpec spec;
            std::string why;
            if (!parse_net_current_spec(args[++i], spec, why)) {
                err << "error: --net-current: " << why << "\n";
                return kExitUsage;
            }
            opt.net_currents.push_back(std::move(spec));
            continue;
        }
        if (a == "--currents-file") {
            if (i + 1 >= args.size()) {
                err << "error: --currents-file needs a JSON path\n";
                return kExitUsage;
            }
            currents_file = args[++i];
            continue;
        }
        if (a == "--temp-rise-c") {
            if (!need(v, 1.0, 100.0)) return kExitUsage;
            opt.temp_rise_c = v;
            temp_rise_set = true;
            continue;
        }
        if (a == "--stitch-spacing-mm") {
            if (!need(v, 0.0, 1000.0)) return kExitUsage;
            if (v > 0.0 && v < 0.5) {
                err << "error: --stitch-spacing-mm must be 0 (off) or in [0.5, 1000]\n";
                return kExitUsage;
            }
            opt.stitch_spacing_mm = v;
            continue;
        }
        if (a == "--auto-stitch") {
            opt.auto_stitch_pitch = true;
            continue;
        }
        if (a == "--power-width-fallback") {
            opt.power_width_fallback = true;
            continue;
        }
        if (a == "--obstacle-zones") {
            opt.obstacle_zones = true;
            continue;
        }
        if (a == "--pcb-in") {
            if (i + 1 >= args.size() || args[i + 1].empty() ||
                args[i + 1].starts_with("--") || args[i + 1] == "-h") {
                err << "error: --pcb-in needs a .kicad_pcb or .hr path\n";
                return kExitUsage;
            }
            pcb_in = args[++i];
            continue;
        }
        if (a == "--pcb-out") {
            if (i + 1 >= args.size() || args[i + 1].empty() ||
                args[i + 1].starts_with("--") || args[i + 1] == "-h") {
                err << "error: --pcb-out needs a .kicad_pcb path\n";
                return kExitUsage;
            }
            pcb_out = args[++i];
            continue;
        }
        if (a == "--audit-board") {
            audit_board_flag = true;
            continue;
        }
        if (a == "--max-parallel") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --max-parallel needs CLASS:GAP1=LEN1[,GAP2=LEN2...] in mm\n";
                return kExitUsage;
            }
            NetClassParallelRule rule;
            std::string parse_err;
            if (!parse_max_parallel_spec(args[++i], rule, parse_err)) {
                err << "error: invalid --max-parallel: " << parse_err << "\n";
                return kExitUsage;
            }
            cli_max_parallel_rules.push_back(std::move(rule));
            audit_board_flag = true;
            continue;
        }
        if (a == "--audit-json") {
            if (i + 1 >= args.size() || args[i + 1].empty() ||
                args[i + 1].starts_with("--") || args[i + 1] == "-h") {
                err << "error: --audit-json needs a path\n";
                return kExitUsage;
            }
            audit_json_path = args[++i];
            audit_board_flag = true;
            continue;
        }
        if (a == "--report-html") {
            if (i + 1 >= args.size() || args[i + 1].empty() ||
                args[i + 1].starts_with("--") || args[i + 1] == "-h") {
                err << "error: --report-html needs a path\n";
                return kExitUsage;
            }
            report_html_path = args[++i];
            audit_board_flag = true;
            continue;
        }
        if (a == "--finding-page") {
            const std::string value = i + 1 < args.size() ? args[++i] : std::string();
            const auto equals = value.find('=');
            const auto number = parse_finding_number(std::string_view(value).substr(0, equals));
            if (!number || equals == std::string::npos || lower_extension(fs::path(value.substr(equals + 1))) != ".svg") {
                err << "error: --finding-page needs N=FILE.svg or N.M=FILE.svg, such as 1=page.svg\n";
                return kExitUsage;
            }
            finding_pages.emplace_back(*number, value.substr(equals + 1));
            audit_board_flag = true;
            continue;
        }
        if (a == "--teardrop-options" ||
            a == "--teardrop-operation" || a == "--teardrop-style" ||
            a == "--teardrop-sizing" || a == "--teardrop-layer-scope" ||
            a == "--teardrop-best-length-ratio" || a == "--teardrop-max-length-mm" ||
            a == "--teardrop-best-width-ratio" || a == "--teardrop-max-width-mm" ||
            a == "--teardrop-filter-ratio" || a == "--teardrop-length-percent" ||
            a == "--teardrop-width-percent" || a == "--teardrop-length-mm" ||
            a == "--teardrop-width-mm" || a == "--teardrop-min-length-mm" ||
            a == "--teardrop-min-width-mm" || a == "--teardrop-width-change-min-ratio" ||
            a == "--teardrop-min-clearance-um" || a == "--teardrop-min-edge-clearance-um" ||
            a == "--teardrop-min-hole-clearance-um" || a == "--teardrop-clearance-margin-um" ||
            a == "--teardrop-curved-edges" || a == "--teardrop-allow-two-segments" ||
            a == "--teardrop-prefer-zone-connections" || a == "--teardrop-only-when-needed" ||
            a == "--teardrop-td-onpadinzone" || a == "--teardrop-board-setup" ||
            a == "--teardrop-adjust-to-fit" || a == "--teardrop-allow-asymmetric-fit" ||
            a == "--teardrop-force-teardrops" || a == "--teardrop-enable-vias" ||
            a == "--teardrop-enable-through-vias" || a == "--teardrop-enable-blind-buried-vias" ||
            a == "--teardrop-enable-microvias" || a == "--teardrop-enable-pads" ||
            a == "--teardrop-enable-pth-pads" || a == "--teardrop-enable-smd-pads" ||
            a == "--teardrop-enable-round-oval-pads" || a == "--teardrop-enable-rect-custom-pads" ||
            a == "--teardrop-enable-npth-testpoints" || a == "--teardrop-enable-t-junctions" ||
            a == "--teardrop-enable-width-changes" || a == "--teardrop-skip-protected-high-speed" ||
            a == "--teardrop-allow-on-high-speed" || a == "--teardrop-allowed-layers" ||
            a == "--teardrop-net-allowlist" || a == "--teardrop-net-denylist" ||
            a == "--teardrop-net-class-allowlist" || a == "--teardrop-footprint-allowlist" ||
            a == "--teardrop-selected-uuids" || a == "--teardrop-differential-nets" ||
            a == "--teardrop-length-matched-nets" || a == "--teardrop-delay-matched-nets" ||
            a == "--teardrop-impedance-classes" || a == "--teardrop-region-bbox-um" ||
            a == "--teardrop-curved-edge-steps") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --teardrop-options needs key=value pairs\n";
                return kExitUsage;
            }
            try {
                std::string settings = args[++i];
                if (a != "--teardrop-options") {
                    auto key = a.substr(std::string("--teardrop-").size());
                    std::replace(key.begin(), key.end(), '-', '_');
                    if (settings.find(',') != std::string::npos)
                        throw std::invalid_argument("Use one value for " + a);
                    settings = key + "=" + settings;
                }
                drop_options = parse_teardrop_options(settings, drop_options);
                drop_settings = true;
            } catch (const std::invalid_argument& e) {
                err << "error: " << e.what() << "\n";
                return kExitUsage;
            }
            continue;
        }
        if (a == "--add-teardrops") {
            add_teardrops = true;
            continue;
        }
        if (a == "--repair-hygiene") {
            repair_hygiene = true;
            continue;
        }
        if (a == "--backdrill-tolerance-um") {
            if (!need(v, 0.0, kMaxLength)) return kExitUsage;
            via_stubs.depth_tolerance_um = v;
            audit_board_flag = true;
            continue;
        }
        if (a == "--via-stub-net-um" || a == "--via-stub-class-um") {
            const std::string spec = i + 1 < args.size() ? args[++i] : "";
            const auto eq = spec.rfind('=');
            auto& limits = a == "--via-stub-net-um" ? via_stubs.net_limits_um : via_stubs.class_limits_um;
            if (eq == std::string::npos || eq == 0 || !to_double(spec.substr(eq + 1), v) ||
                v < 0 || v > kMaxLength || !limits.emplace(spec.substr(0, eq), v).second) {
                err << "error: " << a << " needs a unique NAME=N with N in [0, 1000000] um\n";
                return kExitUsage;
            }
            audit_board_flag = true;
            continue;
        }
        if (a == "--return-via-mm") {
            if (!need(v, 0.0, 1000.0)) return kExitUsage;
            if (v <= 0.0) {
                err << "error: --return-via-mm must be > 0\n";
                return kExitUsage;
            }
            transition_limit_um = v * 1000.0;
            audit_board_flag = true;
            continue;
        }
        if (a == "--return-cap-mhz") {
            if (!need(v, 0.0, 1e6)) return kExitUsage;
            if (v <= 0.0) {
                err << "error: --return-cap-mhz must be > 0\n";
                return kExitUsage;
            }
            return_cap_frequency_hz = v * 1.0e6;
            audit_board_flag = true;
            continue;
        }
        if (a == "--return-cap-max-ohm") {
            if (!need(v, 0.0, 1e6)) return kExitUsage;
            if (v <= 0.0) {
                err << "error: --return-cap-max-ohm must be > 0\n";
                return kExitUsage;
            }
            return_cap_max_impedance_ohm = v;
            audit_board_flag = true;
            continue;
        }
        if (a == "--plane-edge-h") {
            if (!need(v, 0.0, 1000.0)) return kExitUsage;
            plane_edge_h = v;
            audit_board_flag = true;
            continue;
        }
        if (a == "--board-edge-h") {
            if (!need(v, 0.0, 1000.0)) return kExitUsage;
            board_edge_h = v;
            audit_board_flag = true;
            continue;
        }
        if (a == "--assembler-profile") {
            if (i + 1 >= args.size() || !(assembler_profile = lookup_assembler_profile(args[++i]))) {
                err << "error: --assembler-profile needs jlcpcb-smd\n";
                return kExitUsage;
            }
            audit_board_flag = true;
            continue;
        }
        if (a == "--solder-heat-near-mm") {
            if (!need(v, 0.0, 1000.0)) return kExitUsage;
            solder_heat_near_mm = v;
            audit_board_flag = true;
            continue;
        }
        if (a == "--hole-head-clear-mm") {
            if (!need(v, 0.0, 1000.0)) return kExitUsage;
            hole_head_clear_mm = v;
            audit_board_flag = true;
            continue;
        }
        if (a == "--cap-stress-mm") {
            if (!need(v, 0.0, 1000.0)) return kExitUsage;
            cap_stress_mm = v;
            audit_board_flag = true;
            continue;
        }
        if (a == "--cap-stress-angle-deg") {
            if (!need(v, 0.0, 90.0)) return kExitUsage;
            cap_stress_angle_deg = v;
            audit_board_flag = true;
            continue;
        }
        if (a == "--cap-stress-min-size-mm") {
            if (!need(v, 0.0, 1000.0)) return kExitUsage;
            cap_stress_min_size_mm = v;
            audit_board_flag = true;
            continue;
        }
        if (a == "--converter-input-cap-mm") {
            if (!need(v, 0.0, 1000.0)) return kExitUsage;
            converter_input_cap_mm = v;
            audit_board_flag = true;
            continue;
        }
        if (a == "--passive-ratings") {
            passive_ratings_flag = true;
            audit_board_flag = true;
            continue;
        }
        if (a == "--aging-years") {
            if (aging_years || ++i == args.size()) {
                err << "error: specify one --aging-years N\n";
                return kExitUsage;
            }
            const auto& value = args[i];
            const auto end = value.data() + value.size();
            const auto parsed = std::from_chars(value.data(), end, aging_years);
            if (parsed.ec != std::errc{} || parsed.ptr != end || !aging_years) {
                err << "error: --aging-years needs a positive integer.\n";
                return kExitUsage;
            }
            pdn_impedance_flag = audit_board_flag = true;
            continue;
        }
        if (a == "--pdn-cavity") {
            if (pdn_cavity || i + 1 >= args.size()) {
                err << "error: specify one --pdn-cavity SPEC\n";
                return kExitUsage;
            }
            try {
                pdn_cavity = parse_pdn_cavity(args[++i]);
            } catch (const std::invalid_argument& e) {
                err << "error: " << e.what() << "\n";
                return kExitUsage;
            }
            pdn_impedance_flag = true;
            audit_board_flag = true;
            continue;
        }
        if (a == "--pdn-impedance") {
            pdn_impedance_flag = true;
            audit_board_flag = true;
            continue;
        }
        if (a == "--pdn-target") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --pdn-target requires NET=VOLTAGE:RIPPLE:STEP\n";
                return kExitUsage;
            }
            try {
                cli_pdn_targets.push_back(parse_pdn_target_spec(args[++i]));
            } catch (const std::invalid_argument& e) {
                err << "error: " << e.what() << "\n";
                return kExitUsage;
            }
            pdn_impedance_flag = true;
            audit_board_flag = true;
            continue;
        }
        if (a == "--passive-cap-margin" || a == "--passive-res-margin" || a == "--passive-ind-margin") {
            if (!need(v, 1.0, 1000.0)) return kExitUsage;
            if (a == "--passive-cap-margin") passive_cap_margin = v;
            else if (a == "--passive-res-margin") passive_res_margin = v;
            else passive_ind_margin = v;
            passive_ratings_flag = true;
            audit_board_flag = true;
            continue;
        }
        if (a == "--pdn-impedance") {
            pdn_impedance_flag = true;
            audit_board_flag = true;
            continue;
        }
        if (a == "--pdn-target") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --pdn-target requires NET=VOLTAGE:RIPPLE:STEP\n";
                return kExitUsage;
            }
            try {
                cli_pdn_targets.push_back(parse_pdn_target_spec(args[++i]));
            } catch (const std::invalid_argument& e) {
                err << "error: " << e.what() << "\n";
                return kExitUsage;
            }
            pdn_impedance_flag = true;
            audit_board_flag = true;
            continue;
        }
        if (a == "--max-drill-aspect" || a == "--min-inside-radius-mm") {
            if (!need(v, 0.0, 1000.0)) return kExitUsage;
            if (v <= 0.0) {
                err << "error: " << a << " must be > 0\n";
                return kExitUsage;
            }
            if (a == "--max-drill-aspect") max_drill_aspect = v;
            else min_inside_radius_um = v * 1000;
            continue;
        }
        if (a == "--max-drill-mm") {
            if (!need(v, 0.0, 1000.0)) return kExitUsage;
            if (v <= 0.0) {
                err << "error: --max-drill-mm must be > 0\n";
                return kExitUsage;
            }
            max_drill_mm = v;
            continue;
        }
        if (a == "--fab-recommended") {
            fab_recommended = true;
            continue;
        }
        if (a == "--copper-weight") {
            double oz = 0;
            if (fab_weight_mask || i + 1 >= args.size() ||
                (args[i + 1] != "auto" && (!to_double(args[i + 1], oz) || oz <= 0))) {
                err << "error: --copper-weight needs one positive weight in ounces or auto\n";
                return kExitUsage;
            }
            fab_weight_mask.emplace();
            if (args[++i] != "auto") fab_weight_mask->copper_weight_oz = oz;
            audit_board_flag = true;
            continue;
        }
        if (a == "--fab-profile") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --fab-profile needs a profile name\n";
                return kExitUsage;
            }
            if (!fab_limits_file.empty()) {
                err << "error: --fab-profile cannot be combined with --fab-limits-file\n";
                return kExitUsage;
            }
            const std::string pname = args[++i];
            fab_profile = lookup_fab_capability_profile(pname);
            if (!fab_profile) {
                err << "error: unknown --fab-profile '" << pname
                    << "' (expected 2026-standard-multilayer, 2026-standard-2layer, or a built-in layer profile such as jlcpcb_2l_standard)\n";
                return kExitUsage;
            }
            fab_profile_set = true;
            continue;
        }
        if (a == "--fab-limits-file") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --fab-limits-file needs a JSON file path\n";
                return kExitUsage;
            }
            if (fab_profile_set) {
                err << "error: --fab-limits-file cannot be combined with --fab-profile\n";
                return kExitUsage;
            }
            fab_limits_file = args[++i];
            const FabLimitsFileResult loaded = load_fab_limits_file(fab_limits_file);
            if (!loaded.ok) {
                err << "error: --fab-limits-file '" << fab_limits_file << "': " << loaded.error << "\n";
                return kExitUsage;
            }
            fab_profile = loaded.profile;
            continue;
        }
        if (a == "--layer-dir") {
            if (++i >= args.size() || args[i].empty() || args[i].starts_with('-')) {
                err << "error: --layer-dir needs LAYER=H|V|45|135|ANY\n";
                return kExitUsage;
            }
            layer_directions.push_back(args[i]);
            continue;
        }
        if (a == "--router-profile") {
            if (!router_profile_file.empty() || ++i >= args.size() || args[i].empty() || args[i].starts_with('-')) {
                err << "error: specify --router-profile once with a JSON file path\n";
                return kExitUsage;
            }
            router_profile_file = args[i];
            list_file_inputs.emplace_back(router_profile_file);
            continue;
        }
        if (a == "--layer-direction-cost") {
            if (!need(v, 0, 10)) return kExitUsage;
            opt.layer_direction_cost = v;
            continue;
        }
        if (a == "--pres-growth") {
            if (!need(v, 1, 100)) return kExitUsage;
            opt.pres_growth = v;
            continue;
        }
        if (a == "--hist-increment") {
            if (!need(v, 0, 100)) return kExitUsage;
            opt.hist_increment = v;
            continue;
        }
        if (a == "--astar-weight") {
            if (!need(v, 0.5, 10)) return kExitUsage;
            opt.astar_weight = v;
            continue;
        }
        if (a == "--batch-size") {
            if (!need(v, 1, 4096)) return kExitUsage;
            opt.batch_size = static_cast<int>(v);
            continue;
        }
        if (a == "--crowded-source") {
            opt.crowded_source = true;
            continue;
        }
        if (a == "--reachability-abort") {
            opt.reachability_abort = true;
            continue;
        }
        if (a == "--search-mem-mb") {
            if (!need(v, 0, 1e7)) return kExitUsage;
            if (std::floor(v) != v) {
                err << "error: --search-mem-mb needs an integer\n";
                return kExitUsage;
            }
            opt.search_mem_mb = static_cast<int>(v);
            continue;
        }
        if (a == "--max-scratch-mb") {
            if (!need(v, 1, 1e7)) return kExitUsage;
            opt.max_scratch_mb = v;
            continue;
        }
        if (a == "--partial-negotiation") {
            opt.partial_negotiation = true;
            continue;
        }
        if (a == "--converge") {
            if (i + 1 >= args.size()) {
                err << "error: --converge needs a list of experiments\n";
                return kExitUsage;
            }
            const std::string why = parse_converge(args[++i], opt.convergence);
            if (!why.empty()) {
                err << "error: --converge: " << why << "\n";
                return kExitUsage;
            }
            continue;
        }
        if (a == "--progress") {
            progress = true;
            continue;
        }
        if (a == "--live-record") {
            if (!live_record.empty() || i + 1 == args.size() || args[i + 1].empty() || args[i + 1].starts_with('-')) {
                err << "error: --live-record needs one file\n";
                return kExitUsage;
            }
            live_record = args[++i];
            continue;
        }
        if (a == "--live-board") {
            if (i + 1 == args.size() || !live_board.empty() || args[i + 1].empty() || args[i + 1].starts_with('-')) {
                err << "error: --live-board needs one board file.\n";
                return kExitUsage;
            }
            live_board = args[++i];
            viewer_args += 2;
            continue;
        }
        if (a == "--live-hold") {
            live_hold = true;
            continue;
        }
        if (a == "--live") {
            opt.live = true;
            continue;
        }
        if (a.rfind("--live=", 0) == 0) {
            const std::string port_str = a.substr(7);
            if (!to_double(port_str, v) || v < 0 || v > 65535 || std::floor(v) != v) {
                err << "error: --live=PORT must be an integer between 0 and 65535\n";
                return kExitUsage;
            }
            opt.live = true;
            opt.live_port = static_cast<int>(v);
            continue;
        }
        if (a == "--live-port") {
            viewer_args += 2;
            if (!need(v, 0, 65535)) return kExitUsage;
            if (std::floor(v) != v) {
                err << "error: --live-port must be an integer between 0 and 65535\n";
                return kExitUsage;
            }
            opt.live = true;
            opt.live_port = static_cast<int>(v);
            continue;
        }
        if (a == "--cancel-file") {
            if (i + 1 >= args.size()) {
                err << "error: --cancel-file needs a path\n";
                return kExitUsage;
            }
            cancel_file = args[++i];
            continue;
        }
        if (a == "--require-complete") {
            require_complete = true;
            continue;
        }
        if (a == "--estimate") {
            estimate_only = true;
            continue;
        }
        if (a == "--checkpoint") {
            opt.checkpoint = true;
            continue;
        }
        if (a == "--resume") {
            if (!resume_file.empty() || i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --resume needs one checkpoint JSON file path\n";
                return kExitUsage;
            }
            resume_file = args[++i];
            continue;
        }
        if (a == "--initial-session") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --initial-session needs a path\n";
                return kExitUsage;
            }
            opt.initial_session = args[++i];
            continue;
        }
        if (a == "--watchdog-s") {
            if (!need(v, 0, kMaxSeconds)) return kExitUsage;
            opt.watchdog_s = v;
            continue;
        }
        if (a == "--routed-margin-um") {
            if (!need(v, 0, kMaxLength)) return kExitUsage;
            opt.routed_margin_um = v;
            continue;
        }
        if (a == "--repair-rounds") {
            if (!need(v, 0, kMaxCount)) return kExitUsage;
            opt.repair_rounds = static_cast<int>(v);
            continue;
        }
        if (a == "--repair-bar-locked") {
            opt.repair_bar_locked = true;
            continue;
        }
        if (a == "--local-blocker-repair") {
            const std::string spec = i + 1 < args.size() ? args[++i] : "";
            const auto eq = spec.find('=');
            if (eq == std::string::npos || eq == 0 || eq + 1 == spec.size()) {
                err << "error: --local-blocker-repair needs PAD=NET.\n";
                return kExitUsage;
            }
            opt.local_blockers.emplace_back(spec.substr(0, eq), spec.substr(eq + 1));
            continue;
        }
        if (a == "--conflict-repair") {
            opt.conflict_repair = true;
            continue;
        }
        if (a == "--post-smooth-recovery") {
            opt.post_smooth_recovery = true;
            continue;
        }
        if (a == "--gnd-conegotiate") {
            opt.gnd_conegotiate = true;
            continue;
        }
        if (a == "--relax-rescue") {
            rescue = true;
            continue;
        }
        if (a == "--legalize-subdivide-um") {
            if (!need(v, 0, kMaxLength)) return kExitUsage;
            if (v != std::floor(v)) {
                err << "error: --legalize-subdivide-um requires a whole number.\n";
                return kExitUsage;
            }
            rescue_options.subdivide_um = static_cast<cuts::Nm>(v);
            continue;
        }
        if (a == "--core-grow") {
            opt.core_grow = true;
            continue;
        }
        if (a == "--preview-conflicts") {
            if (!preview_net.empty() || i + 1 >= args.size() || args[i + 1].empty() || args[i + 1].starts_with("--")) {
                err << "error: --preview-conflicts needs one net name\n";
                return kExitUsage;
            }
            preview_net = args[++i];
            continue;
        }
        if (a == "--ai-guide") {
            ai_guide = true;
            continue;
        }
        if (a == "--ai-guide-alpha") {
            if (i + 1 >= args.size() || !to_double(args[++i], guide_alpha)) {
                err << "error: --ai-guide-alpha needs a finite number\n";
                return kExitUsage;
            }
            guide_alpha_explicit = true;
            if (guide_alpha < 0 || guide_alpha > 1) {
                err << "error: --ai-guide-alpha must be between 0 and 1\n";
                return kExitUsage;
            }
            continue;
        }
        if (a == "--diagnose-opens") {
            diagnose = true;
            continue;
        }
        if (a == "--explain-unrouted") {
            opt.explain_unrouted = true;
            continue;
        }
        if (a == "--gpu-escape-macros") {
            opt.gpu_escape_macros = true;
            continue;
        }
        if (a == "--escape-planner") {
            opt.escape_planner = true;
            continue;
        }
        if (a == "--no-escape-planner") {
            opt.escape_planner = false;
            continue;
        }
        if (a == "--escape-lanes") {
            opt.escape_lanes = true;
            continue;
        }
        if (a == "--no-escape-lanes") {
            opt.escape_lanes = false;
            continue;
        }
        if (a == "--allow-partial-vias") {
            opt.allow_partial_vias = true;
            continue;
        }
        if (a == "--bus-corridors") {
            opt.bus_corridors = true;
            continue;
        }
        if (a == "--bus-lane-orders") {
            opt.bus_lane_orders = true;
            continue;
        }
        if (a == "--guide-layer") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --guide-layer needs a KiCad User.* layer name\n";
                return kExitUsage;
            }
            const std::string canon = canonical_user_layer_name(args[++i]);
            if (canon.empty()) {
                err << "error: --guide-layer must be a KiCad User.* layer (e.g. User.Drawings, User.1)\n";
                return kExitUsage;
            }
            guide_layers.push_back(canon);
            continue;
        }
        if (a == "--guide-mode") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --guide-mode needs soft or hard\n";
                return kExitUsage;
            }
            const std::string gm = to_lower_ascii(args[++i]);
            if (gm == "soft") {
                opt.guide_options.mode = GuideCorridorMode::Soft;
            } else if (gm == "hard") {
                opt.guide_options.mode = GuideCorridorMode::Hard;
            } else {
                err << "error: --guide-mode must be soft or hard (got '" << gm << "')\n";
                return kExitUsage;
            }
            continue;
        }
        if (a == "--qfn-escape") {
            opt.qfn_underpad_escape = true;
            continue;
        }
        if (a == "--autoroute") {
            autoroute = true;
            continue;
        }
        if (a == "--plan") {
            if (!plan_file.empty() || i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --plan needs one JSON file path\n";
                return kExitUsage;
            }
            plan_file = args[++i];
            continue;
        }
        if (a == "--save-plan") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --save-plan needs a JSON file path\n";
                return kExitUsage;
            }
            save_plan_file = args[++i];
            continue;
        }
        if (a == "--plan-report") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --plan-report needs a JSON file path\n";
                return kExitUsage;
            }
            plan_report_path = args[++i];
            continue;
        }
        if (a == "--reuse-layout") {
            if (!reuse_file.empty() || i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --reuse-layout needs one reference board\n";
                return kExitUsage;
            }
            reuse_file = args[++i];
            continue;
        }
        if (a == "--reuse-variant") {
            const auto value = i + 1 < args.size() ? args[++i] : std::string{};
            if (value == "keep") reuse_variant = ReuseVariant::Keep;
            else if (value == "pull") reuse_variant = ReuseVariant::Pull;
            else if (value == "ignore") reuse_variant = ReuseVariant::Ignore;
            else {
                err << "error: --reuse-variant needs keep, pull or ignore\n";
                return kExitUsage;
            }
            continue;
        }
        if (a == "--place") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --place needs off, missing, or all\n";
                return kExitUsage;
            }
            const std::string pm = to_lower_ascii(args[++i]);
            if (pm == "off") {
                place_mode = PlacementMode::Off;
            } else if (pm == "missing") {
                place_mode = PlacementMode::Missing;
            } else if (pm == "all") {
                place_mode = PlacementMode::All;
            } else {
                err << "error: --place must be off, missing, or all (got '" << pm << "')\n";
                return kExitUsage;
            }
            place_set = true;
            continue;
        }
        if (a == "--floorplan") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --floorplan needs a JSON file path\n";
                return kExitUsage;
            }
            floorplan_file = args[++i];
            continue;
        }
        if (a == "--rule-areas") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --rule-areas needs off, soft, or hard\n";
                return kExitUsage;
            }
            const std::string ra = to_lower_ascii(args[++i]);
            const auto parsed = parse_rule_areas_mode(ra);
            if (!parsed) {
                err << "error: --rule-areas must be off, soft, or hard (got '"
                    << detail::single_line(ra) << "')\n";
                return kExitUsage;
            }
            rule_areas_mode = *parsed;
            rule_areas_set = true;
            continue;
        }
        if (a == "--place-rounds") {
            if (!need(v, 1, 20)) return kExitUsage;
            if (std::floor(v) != v) {
                err << "error: --place-rounds must be an integer between 1 and 20\n";
                return kExitUsage;
            }
            place_rounds = static_cast<int>(v);
            place_rounds_set = true;
            continue;
        }
        if (a == "--place-report") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --place-report needs a JSON file path\n";
                return kExitUsage;
            }
            place_report_path = args[++i];
            continue;
        }
        if (a == "--bypass-loops") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --bypass-loops needs a JSON file path\n";
                return kExitUsage;
            }
            bypass_loops_file = args[++i];
            continue;
        }
        if (a == "--layout-templates") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --layout-templates needs a JSON file path\n";
                return kExitUsage;
            }
            layout_templates_file = args[++i];
            continue;
        }
        if (a == "--placer-gpu") {
            placer_gpu = true;
            continue;
        }
        if (a == "--roles-from") {
            if (i + 1 >= args.size() || args[i + 1].empty() || args[i + 1].starts_with('-')) {
                err << "error: --roles-from needs a reference board.\n";
                return kExitUsage;
            }
            roles_from = args[++i];
            continue;
        }
        if (a == "--place-closure") {
            place_closure = true;
            continue;
        }
        if (a == "--closure-prior") {
            if (!closure_prior.empty() || i + 1 == args.size() || args[i + 1].empty() || args[i + 1].starts_with("--")) {
                err << "error: specify one path for --closure-prior\n";
                return kExitUsage;
            }
            closure_prior = args[++i];
            continue;
        }
        if (a == "--decap-hold-mm" || a == "--decap-standoff-mm") {
            if (!need(v, 0, kMaxLength / 1000)) return kExitUsage;
            (a == "--decap-hold-mm" ? decap_hold : decap_standoff) = v;
            continue;
        }
        if (a == "--place-only") {
            place_only = true;
            continue;
        }
        if (a == "--stop-on-ignored-rule") {
            stop_on_ignored_rule = true;
            continue;
        }
        if (a == "--place-weights") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --place-weights needs a mode\n";
                return kExitUsage;
            }
            const std::string pw = to_lower_ascii(args[++i]);
            net_weight_trial.reset();
            if (pw == "equal") {
                net_weight_trial = NetWeightTrial{};
            } else if (pw.starts_with("half:") || pw.starts_with("double:")) {
                const auto role_name = pw.substr(pw.find(':') + 1);
                for (auto role : {RegionNetRole::PowerRail, RegionNetRole::GroundRail, RegionNetRole::SwitchingNode,
                                  RegionNetRole::ClockOrHighSpeed, RegionNetRole::AnalogOrRf,
                                  RegionNetRole::ControlOrEnable, RegionNetRole::DigitalSignal}) {
                    if (role_name == region_net_role_name(role)) {
                        const auto mode = pw.starts_with("half:") ? NetWeightTrial::Mode::Half : NetWeightTrial::Mode::Double;
                        net_weight_trial = NetWeightTrial{mode, role};
                    }
                }
            }
            if (!net_weight_trial && pw != "inferred" && pw != "uniform") {
                err << "error: invalid --place-weights mode '" << pw << "'\n";
                return kExitUsage;
            }
            place_weights_mode = pw;
            place_weights_inferred = pw != "uniform";
            place_weights_set = true;
            continue;
        }
        if (a == "--region-switching-analog-mm" || a == "--region-linear-analog-mm" ||
            a == "--region-switching-clock-mm" || a == "--region-digital-analog-mm") {
            if (!need(v, 0, kMaxLength / 1000.0)) return kExitUsage;
            if (a == "--region-switching-analog-mm") {
                region_options.switching_to_analog_keep_away_mm = v;
                region_options.explicit_gaps.insert(RegionGap::SwitchingAnalog);
            } else if (a == "--region-linear-analog-mm") {
                region_options.linear_power_to_analog_keep_away_mm = v;
                region_options.explicit_gaps.insert(RegionGap::LinearAnalog);
            } else if (a == "--region-switching-clock-mm") {
                region_options.switching_to_clock_keep_away_mm = v;
                region_options.explicit_gaps.insert(RegionGap::SwitchingClock);
            } else {
                region_options.high_speed_digital_to_analog_keep_away_mm = v;
                region_options.explicit_gaps.insert(RegionGap::DigitalAnalog);
            }
            continue;
        }
        if (a == "--placer-fast-legalize") {
            fast_legalize = true;
            continue;
        }
        if (a == "--place-gap-um" || a == "--place-grid-um") {
            const bool gap = a == "--place-gap-um";
            if (!need(v, gap ? 0 : 1, 10000)) return kExitUsage;
            (gap ? place_gap_um : place_grid_um) = v;
            continue;
        }
        if (a == "--place-crystals" || a == "--place-protection" || a == "--place-series" ||
            a == "--place-parallel" || a == "--place-feedback") {
            const std::string value = i + 1 < args.size() ? to_lower_ascii(args[++i]) : std::string();
            if (value != "on" && value != "off") {
                err << "error: " << a << " must be on or off\n";
                return kExitUsage;
            }
            const std::string kind(a.substr(8));
            if (value == "on") pin_classes.insert(kind);
            else pin_classes.erase(kind);
            place_pins_set = true;
            continue;
        }
        if (a == "--place-decoupling") {
            const std::string value = i + 1 < args.size() ? to_lower_ascii(args[++i]) : std::string();
            if (value != "on" && value != "off") {
                err << "error: --place-decoupling must be on or off (got '" << detail::single_line(value) << "')\n";
                return kExitUsage;
            }
            place_decoupling = value == "on";
            place_decoupling_set = true;
            continue;
        }
        if (a == "--place-designators") {
            const std::string value = i + 1 < args.size() ? to_lower_ascii(args[++i]) : std::string();
            if (value != "on" && value != "off") {
                err << "error: --place-designators must be on or off (got '" << detail::single_line(value) << "')\n";
                return kExitUsage;
            }
            place_designators = value == "on";
            place_designators_set = true;
            continue;
        }
        if (a == "--place-seed") {
            if (!need(v, 1, 1000000000.0)) return kExitUsage;
            if (std::floor(v) != v) {
                err << "error: --place-seed must be an integer between 1 and 1000000000\n";
                return kExitUsage;
            }
            place_seed = static_cast<std::uint64_t>(v);
            place_seed_set = true;
            continue;
        }
        if (a == "--global-route") {
            opt.global_route = true;
            continue;
        }
        if (a == "--no-global-route") {
            opt.global_route = false;
            continue;
        }
        if (a == "--detour-retry") {
            opt.detour_retry = true;
            continue;
        }
        if (a == "--detour-ratio") {
            if (!need(opt.detour_ratio, 0, kMaxCount)) return kExitUsage;
            continue;
        }
        if (a == "--detour-vias") {
            if (!need(v, 0, kMaxCount)) return kExitUsage;
            if (std::floor(v) != v) {
                err << "error: --detour-vias must be an integer\n";
                return kExitUsage;
            }
            opt.detour_vias = static_cast<int>(v);
            continue;
        }
        if (a == "--no-cleanup") {
            opt.cleanup = false;
            continue;
        }
        if (a == "--route-tidy") {
            opt.route_tidy = true;
            continue;
        }
        if (a == "--taut-corridor") {
            opt.taut_corridor = true;
            continue;
        }
        if (a == "--tangent-paths") {
            opt.tangent_paths = true;
            continue;
        }
        if (a == "--topological-cdt") {
            opt.topological_cdt = true;
            continue;
        }
        if (a == "--arc-fillets") {
            opt.arc_fillets = true;
            continue;
        }
        if (a == "--prune-unroutable") {
            opt.prune_unroutable = true;
            continue;
        }
        if (a == "--pass-rollback") {
            opt.pass_rollback = true;
            pass_rollback_set = true;
            continue;
        }
        if (a == "--no-pass-rollback") {
            opt.pass_rollback = false;
            pass_rollback_set = true;
            continue;
        }
        if (a == "--incremental") {
            opt.incremental = 1;
            continue;
        }
        if (a == "--no-incremental") {
            opt.incremental = 0;
            continue;
        }
        if (a == "--only-nets" || a == "--only-parts" || a == "--reroute-nets" || a == "--protect-nets") {
            std::vector<std::string> names;
            std::string why;
            if (i + 1 >= args.size() || !name_list(args[i + 1], names, why)) {
                err << "error: " << a << " needs " << (i + 1 >= args.size() ? "a list of names" : why) << "\n";
                return kExitUsage;
            }
            const std::string& raw_list = args[++i];
            if (!raw_list.empty() && raw_list[0] == '@') list_file_inputs.emplace_back(raw_list.substr(1));
            auto& dst = a == "--protect-nets" ? protection.protected_nets :
                        a == "--only-nets" ? opt.only_nets : a == "--only-parts" ? opt.only_parts : opt.reroute_nets;
            dst.insert(dst.end(), names.begin(), names.end());
            continue;
        }
        if (a == "--drop-dangling") {
            opt.drop_dangling = true;
            continue;
        }
        if (a == "--count-cost-first") {
            opt.count_cost_first = true;
            continue;
        }
        if (a == "--wave-occupancy-bound") {
            opt.wave_occupancy_bound = true;
            continue;
        }
        if (a == "--static-distance-bound") {
            opt.static_distance_bound = true;
            continue;
        }
        if (a == "--count-target-failures") {
            opt.count_target_failures = true;
            continue;
        }
        if (a == "--pin-order") {
            if (i + 1 >= args.size()) {
                err << "error: --pin-order needs prim, farthest, or dsn\n";
                return kExitUsage;
            }
            const std::string& v_ord = args[++i];
            if (v_ord == "prim") opt.pin_order = PinOrder::Prim;
            else if (v_ord == "farthest") opt.pin_order = PinOrder::Farthest;
            else if (v_ord == "dsn") opt.pin_order = PinOrder::Dsn;
            else {
                err << "error: --pin-order must be prim, farthest, or dsn (got '" << v_ord << "')\n";
                return kExitUsage;
            }
            continue;
        }
        if (a == "--snapshot-batch") {
            if (!need(v, 0, 100000)) return kExitUsage;
            opt.snapshot_batch = static_cast<int>(v);
            continue;
        }
        if (a == "--snapshot-apart") {
            if (!need(v, -1, 100000)) return kExitUsage;
            opt.snapshot_apart = static_cast<int>(v);
            continue;
        }
        if (a == "--snapshot-halve-every") {
            if (!need(v, 0, 100000)) return kExitUsage;
            opt.snapshot_halve_every = static_cast<int>(v);
            continue;
        }
        if (a == "--first-pass-at-once") {
            opt.first_pass_at_once = true;
            continue;
        }
        if (a == "--wide-batch") {
            opt.wide_batch = true;
            continue;
        }
        if (a == "--no-wide-batch") {
            opt.wide_batch = false;
            continue;
        }
        if (a == "--parallel-astar") {
            opt.parallel_astar = true;
            continue;
        }
        if (a == "--learned-potential") {
            opt.learned_potential = true;
            continue;
        }
        if (a == "--search-contract") {
            const std::string rule = i + 1 < args.size() ? args[++i] : "";
            if (rule == "off") opt.search_contract = SearchContract::Off;
            else if (rule == "index") opt.search_contract = SearchContract::Index;
            else if (rule == "straight") opt.search_contract = SearchContract::Straight;
            else {
                err << "error: --search-contract must be off, index or straight (got '" << rule << "')\n";
                return kExitUsage;
            }
            continue;
        }
        if (a == "--rnd-decompose") {
            opt.rnd_decompose = true;
            continue;
        }
        if (a == "--parallel-endgame") {
            opt.parallel_endgame = true;
            continue;
        }
        if (a == "--gpu-mis") {
            opt.gpu_mis_advisory = true;
            continue;
        }
        if (a == "--large-pages") {
            opt.large_pages = true;
            continue;
        }
        if (a == "--speculate") {
            if (!need(v, 0, 256)) return kExitUsage;
            opt.speculate = static_cast<int>(v);
            continue;
        }
        if (a == "--portfolio-pareto") {
            portfolio_pareto = true;
            continue;
        }
        if (a == "--variant-portfolio") {
            variant_portfolio = true;
            continue;
        }
        if (a == "--portfolio") {
            if (!need(v, 1, 16)) return kExitUsage;
            if (std::floor(v) != v) {
                err << "error: --portfolio must be an integer between 1 and 16\n";
                return kExitUsage;
            }
            opt.portfolio = static_cast<int>(v);
            continue;
        }
        if (a == "--stage-hashes") {
            opt.stage_hashes = true;
            continue;
        }
        if (a == "--profile-budget") {
            opt.profile_budget = true;
            continue;
        }
        if (a == "--profile-residual") {
            opt.profile_residual = true;
            continue;
        }
        if (a == "--profile-endgame") {
            opt.profile_endgame = true;
            continue;
        }
        if (a == "--audit-land-patterns" || a == "--trusted-brands") {
            auto& path = a == "--audit-land-patterns" ? land_dir : land_brands;
            if (!path.empty() || ++i == args.size() || args[i].empty() || args[i].starts_with('-')) {
                err << "error: Give one path for " << a << ".\n";
                return kExitUsage;
            }
            path = args[i];
            continue;
        }
        if (a == "--strict-land-patterns") {
            land_strict = true;
            continue;
        }
        if (a == "--audit-cuts") {
            audit_cuts = true;
            continue;
        }
        if (a == "--cut-max-gap-mm") {
            if (!need(v, 0, kMaxLength / 1000)) return kExitUsage;
            cut_options.max_gap_nm = std::llround(v * 1'000'000);
            cut_gap_set = true;
            continue;
        }
        if (a == "--profile-nets") {
            opt.profile_nets = true;
            continue;
        }
        if (a == "--profile-corridors") {
            opt.profile_corridors = true;
            continue;
        }
        if (a == "--wave-index") {
            if (!need(v, 1, 1000000)) return kExitUsage;
            wave_capture.wave = static_cast<int>(v);
            wave_index_set = true;
            continue;
        }
        if (a == "--profile-searches") {
            if (!need(v, 0, 10000)) return kExitUsage;
            opt.profile_searches = static_cast<int>(v);
            continue;
        }
        if (a == "--diff-staggered-crossover") {
            diff_staggered_crossover = true;
            continue;
        }
        if (a == "--inspect-diff-pair") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --inspect-diff-pair needs a pair name\n";
                return kExitUsage;
            }
            inspect_diff_pair_name = args[++i];
            continue;
        }
        if (a == "--inspect-gerber-html" || a == "--gerber-audit" || a == "--check-apertures") {
            if (i + 1 >= args.size() || args[i + 1].empty() || args[i + 1].starts_with("--")) {
                err << "error: " << a << " needs a file path\n";
                return kExitUsage;
            }
            if (a == "--check-apertures") aperture_board = args[++i];
            else (a == "--inspect-gerber-html" ? gerber_html : gerber_audit) = args[++i];
            continue;
        }
        if (a == "--inspect-gerber") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --inspect-gerber needs a Gerber folder or job/manifest path\n";
                return kExitUsage;
            }
            inspect_gerber_path = args[++i];
            continue;
        }
        if (a == "--package-3d") {
            package_3d = true;
            continue;
        }
        if (a == "--gen-footprint") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --gen-footprint needs a JSON spec file or preset name\n";
                return kExitUsage;
            }
            gen_footprint_spec = args[++i];
            continue;
        }
        if (a == "--ipc-density") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --ipc-density needs least, nominal or most\n";
                return kExitUsage;
            }
            IpcDensity parsed_density = IpcDensity::Nominal;
            if (!parse_ipc_density(args[++i], parsed_density)) {
                err << "error: invalid --ipc-density value '" << args[i]
                    << "' (expected least, nominal or most)\n";
                return kExitUsage;
            }
            ipc_density_override = parsed_density;
            continue;
        }
        if (a == "--match-lengths") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --match-lengths needs a .kicad_pcb path\n";
                return kExitUsage;
            }
            match_lengths_file = args[++i];
            continue;
        }
        if (a == "--time-matching") {
            time_matching = true;
            continue;
        }
        if (a == "--length-group") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --length-group needs a group specification\n";
                return kExitUsage;
            }
            length_group_args.push_back(args[++i]);
            continue;
        }
        if (a == "--length-report") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --length-report needs a path\n";
                return kExitUsage;
            }
            length_report = args[++i];
            continue;
        }
        if (a == "--cross-format-report") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --cross-format-report needs a path or -\n";
                return kExitUsage;
            }
            cross_format_report = args[++i];
            continue;
        }
        if (a == "--input-supplement") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --input-supplement needs a path\n";
                return kExitUsage;
            }
            input_supplement = args[++i];
            continue;
        }
        if (a == "--truth-manifest") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --truth-manifest needs a path\n";
                return kExitUsage;
            }
            truth_manifest = args[++i];
            continue;
        }
        if (a == "--check-ses-target") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --check-ses-target needs altium or allegro\n";
                return kExitUsage;
            }
            check_ses_target = args[++i];
            continue;
        }
        if (a == "--text-collisions") {
            if (i + 1 >= args.size() || args[i + 1].empty() || args[i + 1].starts_with("-") ||
                !text_collisions.empty()) {
                err << "error: --text-collisions needs one drawing file\n";
                return kExitUsage;
            }
            text_collisions = args[++i];
            continue;
        }
        if (a == "--sch-create") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --sch-create needs a JSON specification file\n";
                return kExitUsage;
            }
            sch_create = args[++i];
            continue;
        }
        if (a == "--sch-edit") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --sch-edit needs a JSON edit file\n";
                return kExitUsage;
            }
            sch_edit = args[++i];
            continue;
        }
        if (a == "--sch-in") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --sch-in needs a .kicad_sch file\n";
                return kExitUsage;
            }
            sch_in = args[++i];
            continue;
        }
        if (a == "--sch-out") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --sch-out needs an output file or directory path\n";
                return kExitUsage;
            }
            sch_out = args[++i];
            continue;
        }
        if (a == "--sch-sync") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --sch-sync needs 'forward' or 'backward'\n";
                return kExitUsage;
            }
            sch_sync = args[++i];
            if (sch_sync != "forward" && sch_sync != "backward") {
                err << "error: --sch-sync must be 'forward' or 'backward'\n";
                return kExitUsage;
            }
            continue;
        }
        if (a == "--layer-cost" || a == "--pour-layer-cost") {
            if (a == "--pour-layer-cost") {
                pour_layer_cost = true;
                continue;
            }
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --layer-cost needs LAYER:MULT\n";
                return kExitUsage;
            }
            const std::string spec = args[++i];
            const std::size_t col = spec.rfind(':');
            double mult = 0.0;
            if (col == std::string::npos || col == 0 || col + 1 >= spec.size() ||
                !to_double(spec.substr(col + 1), mult) || !(mult > 0.0) || !std::isfinite(mult)) {
                err << "error: --layer-cost needs LAYER:MULT with finite MULT > 0\n";
                return kExitUsage;
            }
            opt.layer_cost_multipliers.push_back({spec.substr(0, col), mult});
            policy_flag_set = true;
            continue;
        }
        if (a == "--net-layers") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --net-layers needs PATTERN:L1,L2,...\n";
                return kExitUsage;
            }
            const std::string spec = args[++i];
            const std::size_t col = spec.rfind(':');
            if (col == std::string::npos || col == 0 || col + 1 >= spec.size()) {
                err << "error: --net-layers needs PATTERN:L1,L2,... (e.g. CLK*:F.Cu,B.Cu or class:RF:F.Cu)\n";
                return kExitUsage;
            }
            std::string lhs = spec.substr(0, col);
            const std::string rhs = spec.substr(col + 1);
            NetLayerRestriction nlr;
            auto starts_ci = [](const std::string& s, const char* pref) {
                const std::size_t n = std::strlen(pref);
                if (s.size() < n) return false;
                for (std::size_t k = 0; k < n; ++k) {
                    if (std::tolower(static_cast<unsigned char>(s[k])) !=
                        std::tolower(static_cast<unsigned char>(pref[k])))
                        return false;
                }
                return true;
            };
            if (starts_ci(lhs, "class:")) {
                nlr.target = NetLayerRestriction::Target::Class;
                nlr.pattern = lhs.substr(6);
            } else if (starts_ci(lhs, "net:")) {
                nlr.target = NetLayerRestriction::Target::Net;
                nlr.pattern = lhs.substr(4);
            } else {
                nlr.target = NetLayerRestriction::Target::Net;
                nlr.pattern = lhs;
            }
            if (nlr.pattern.empty()) {
                err << "error: --net-layers pattern must not be empty\n";
                return kExitUsage;
            }
            std::size_t pos = 0;
            while (pos < rhs.size()) {
                std::size_t comma = rhs.find(',', pos);
                if (comma == std::string::npos) comma = rhs.size();
                std::string tok = rhs.substr(pos, comma - pos);
                if (!tok.empty()) nlr.allowed_layers.push_back(std::move(tok));
                pos = comma + 1;
            }
            if (nlr.allowed_layers.empty()) {
                err << "error: --net-layers needs at least one layer name\n";
                return kExitUsage;
            }
            opt.net_layer_restrictions.push_back(std::move(nlr));
            policy_flag_set = true;
            continue;
        }
        if (a == "--protect-thermal-spokes") {
            protect_thermal_spokes = true;
            continue;
        }
        if (a == "--protect-area") {
            const std::string spec = i + 1 < args.size() ? args[i + 1] : std::string();
            const std::size_t eq = spec.find('=');
            if (eq == std::string::npos || eq == 0 || eq + 1 >= spec.size()) {
                err << "error: --protect-area needs ZONE=NET\n";
                return kExitUsage;
            }
            ++i;
            opt.protected_areas.push_back({spec.substr(0, eq), spec.substr(eq + 1)});
            continue;
        }
        if (a == "--keep-away") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --keep-away needs GROUPA:GROUPB:MM[:SOFT_MM:PENALTY]\n";
                return kExitUsage;
            }
            const std::string spec = args[++i];
            std::vector<std::string> parts;
            {
                std::size_t pos = 0;
                while (pos <= spec.size()) {
                    std::size_t col = spec.find(':', pos);
                    if (col == std::string::npos) col = spec.size();
                    parts.push_back(spec.substr(pos, col - pos));
                    if (col == spec.size()) break;
                    pos = col + 1;
                }
            }
            auto is_ci = [](const std::string& s, const char* lit) {
                const std::size_t n = std::strlen(lit);
                if (s.size() != n) return false;
                for (std::size_t k = 0; k < n; ++k) {
                    if (std::tolower(static_cast<unsigned char>(s[k])) !=
                        std::tolower(static_cast<unsigned char>(lit[k])))
                        return false;
                }
                return true;
            };
            std::size_t idx = 0;
            auto parse_sel = [&](KeepAwaySelector& sel) -> bool {
                if (idx >= parts.size()) return false;
                if (is_ci(parts[idx], "class")) {
                    if (idx + 1 >= parts.size() || parts[idx + 1].empty()) return false;
                    sel.kind = KeepAwaySelector::Kind::Class;
                    sel.pattern = parts[idx + 1];
                    idx += 2;
                    return true;
                }
                if (is_ci(parts[idx], "net")) {
                    if (idx + 1 >= parts.size() || parts[idx + 1].empty()) return false;
                    sel.kind = KeepAwaySelector::Kind::Net;
                    sel.pattern = parts[idx + 1];
                    idx += 2;
                    return true;
                }
                if (parts[idx].empty()) return false;
                sel.kind = KeepAwaySelector::Kind::Net;
                sel.pattern = parts[idx];
                idx += 1;
                return true;
            };
            KeepAwayRule rule;
            rule.name = "cli:" + spec;
            if (!parse_sel(rule.group_a) || !parse_sel(rule.group_b)) {
                err << "error: --keep-away needs GROUPA:GROUPB:MM[:SOFT_MM:PENALTY]\n";
                return kExitUsage;
            }
            const std::size_t rem = parts.size() - idx;
            double hard_mm = 0.0, soft_mm = 0.0, pen = 0.0;
            if (rem != 1 && rem != 3) {
                err << "error: --keep-away needs MM or MM:SOFT_MM:PENALTY after groups\n";
                return kExitUsage;
            }
            if (!to_double(parts[idx], hard_mm) || hard_mm < 0.0 || !std::isfinite(hard_mm)) {
                err << "error: --keep-away MM must be finite >= 0\n";
                return kExitUsage;
            }
            if (rem == 3) {
                if (!to_double(parts[idx + 1], soft_mm) || soft_mm < 0.0 || !std::isfinite(soft_mm) ||
                    !to_double(parts[idx + 2], pen) || pen < 0.0 || !std::isfinite(pen)) {
                    err << "error: --keep-away SOFT_MM and PENALTY must be finite >= 0\n";
                    return kExitUsage;
                }
            }
            if (hard_mm <= 0.0 && (soft_mm <= 0.0 || pen <= 0.0)) {
                err << "error: --keep-away needs positive MM or positive SOFT_MM and PENALTY\n";
                return kExitUsage;
            }
            rule.min_clearance_um = hard_mm * 1000.0;
            rule.soft_distance_um = soft_mm * 1000.0;
            rule.soft_cost_penalty = pen;
            opt.keep_away_rules.push_back(std::move(rule));
            policy_flag_set = true;
            continue;
        }
        if (a == "--no-neckdown-classes") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --no-neckdown-classes needs a comma-separated list of net classes\n";
                return kExitUsage;
            }
            const std::string spec = args[++i];
            std::size_t added = 0;
            std::size_t pos = 0;
            while (pos < spec.size()) {
                std::size_t comma = spec.find(',', pos);
                if (comma == std::string::npos) comma = spec.size();
                std::string tok = spec.substr(pos, comma - pos);
                if (!tok.empty()) {
                    opt.no_neckdown_classes.push_back(std::move(tok));
                    ++added;
                }
                pos = comma + 1;
            }
            if (added == 0) {
                err << "error: --no-neckdown-classes needs at least one class name\n";
                return kExitUsage;
            }
            policy_flag_set = true;
            continue;
        }
        if (a == "--fab-tier") {
            if (i + 1 >= args.size() || args[i + 1].empty()) {
                err << "error: --fab-tier needs standard, advanced, or hdi\n";
                return kExitUsage;
            }
            std::string tier = args[++i];
            for (auto& ch : tier) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (tier == "standard") {
                opt.escalation.fab_tier = FabTier::Standard;
            } else if (tier == "advanced") {
                opt.escalation.fab_tier = FabTier::Advanced;
            } else if (tier == "hdi") {
                opt.escalation.fab_tier = FabTier::Hdi;
            } else {
                err << "error: --fab-tier must be standard, advanced, or hdi (got '" << tier << "')\n";
                return kExitUsage;
            }
            opt.escalation.mode = EscalationMode::Disclosed;
            opt.escalation.max_step = EscalationStep::FabFloorStepDown;
            fab_tier_set = true;
            policy_flag_set = true;
            continue;
        }
        if (a == "--strict-sizes") {
            opt.escalation.mode = EscalationMode::StrictSizes;
            opt.escalation.fab_tier = FabTier::None;
            opt.escalation.max_step = EscalationStep::None;
            strict_sizes_set = true;
            policy_flag_set = true;
            continue;
        }
        if (a == "-v" || a == "--verbose") {
            opt.verbose = true;
            continue;
        }
        const auto message = "unknown option '" + detail::single_line(a) + "'" + option_hint(a);
        err << "error: " << message << "\n";
        report_unknown_option(args, i, report, message, err);
        return kExitUsage;
    }
    if (!roles_from.empty()) {
        std::set<std::string> seen;
        for (std::size_t i = 0; i < args.size(); i += 2) {
            const auto& flag = args[i];
            if (i + 1 == args.size() || !seen.insert(flag).second ||
                (flag != "--pcb-in" && flag != "--roles-from" && flag != "--place-weights" && flag != "--threads")) {
                err << "error: Use --roles-from with --pcb-in and optional --place-weights and --threads only.\n";
                return kExitUsage;
            }
        }
        if (lower_extension(roles_from) != ".kicad_pcb" || lower_extension(pcb_in) != ".kicad_pcb") {
            err << "error: --roles-from requires two .kicad_pcb files.\n";
            return kExitUsage;
        }
        try {
            const auto reference = read_kicad_pcb_file(roles_from);
            const auto candidate = read_kicad_pcb_file(pcb_in);
            const NativePlanInputs inputs{reference, load_kicad_design_rules(roles_from), {},
                                          load_companion_project(roles_from).value_or(""),
                                          load_companion_dru_text(roles_from)};
            const auto project = load_companion_project(pcb_in);
            const auto dru = load_companion_dru_text(pcb_in);
            if ((project && *project != inputs.project) || (!dru.empty() && dru != inputs.dru_text))
                throw std::invalid_argument("project or rule revision changed");
            const auto scores = compare_placements(reference, candidate, inputs.rules, place_weights_inferred,
                                                    net_weight_trial, opt.threads);
            const auto added = new_placement_violations(inputs, candidate.raw_text);
            out << placement_ab_json(scores, place_weights_mode, added);
            return added ? kExitDrcFailed : kExitOk;
        } catch (const std::exception& e) {
            err << "error: --roles-from: " << detail::single_line(e.what()) << "\n";
            return kExitError;
        }
    }
    if (!land_dir.empty() || !land_brands.empty() || land_strict) {
        if (land_conflict || land_dir.empty() || land_brands.empty() || lower_extension(pcb_in) != ".kicad_pcb" ||
            (!output.empty() && pcb_out.empty())) {
            err << "error: Use --audit-land-patterns DIR --trusted-brands FILE with --pcb-in board.kicad_pcb."
                   " Add --pcb-out to route.\n";
            return kExitUsage;
        }
        try {
            const auto registry = read_land_pattern_directory(land_dir, land_brands, list_file_inputs);
            auto paths = list_file_inputs;
            paths.insert(paths.end(), {pcb_in, fs::path(pcb_in).replace_extension(".kicad_pro"),
                                       fs::path(pcb_in).replace_extension(".kicad_dru"), pcb_out, output});
            if (!check_no_path_alias(report, "--report", paths, err)) return kExitUsage;
            paths.emplace_back(report);
            if (!check_no_path_alias(report_html_path, "--report-html", paths, err)) return kExitUsage;
            const auto pcb = read_kicad_pcb_file(pcb_in);
            const auto results = audit_land_patterns(pcb, registry, land_strict);
            const bool stop = land_strict && std::any_of(results.begin(), results.end(),
                                                         [](const auto& a) { return a.blocking; });
            land_report = land_pattern_json(results, land_strict);
            if (!report_html_path.empty() &&
                !write_atomic_bytes(report_html_path, land_pattern_html(land_report), paths, "viewer", err))
                return kExitError;
            const auto json = "{\"land_pattern_audit\":" + land_report + "}\n";
            if (report.empty()) out << json;
            if (stop || pcb_out.empty()) {
                if (!report.empty() && !write_atomic_bytes(report, json, paths, "report", err)) return kExitError;
                return stop ? kExitDrcFailed : kExitOk;
            }
            // The native loader also reads project rules. Require the same board snapshot.
            land_input_sha = input_sha256(pcb.raw_text);
            report_html_path.clear();
            audit_board_flag = false;
        } catch (const std::exception& ex) {
            err << "error: --audit-land-patterns: " << ex.what() << "\n";
            return kExitError;
        }
    }
    if (cut_gap_set && !audit_cuts) {
        err << "error: --cut-max-gap-mm requires --audit-cuts\n";
        return kExitUsage;
    }
    const bool cuts_only = audit_cuts && output.empty() && pcb_out.empty();
    if (audit_cuts && (estimate_only || audit_board_flag || !preview_net.empty() ||
                       (cuts_only && (autoroute || !plan_file.empty() || !opt.initial_session.empty())))) {
        err << "error: Use --audit-cuts alone or with a route output.\n";
        return kExitUsage;
    }
    if (!router_profile_file.empty() || !layer_directions.empty()) {
        try {
            auto profile = LayerDirectionProfile::project(router_profile_file.empty() ? "{}" : read_file(router_profile_file));
            for (const auto& spec : layer_directions) profile.set_direction(spec);
            opt.router_profile = std::move(profile);
        } catch (const std::exception& e) {
            err << "error: --router-profile or --layer-dir: " << e.what() << "\n";
            return kExitUsage;
        }
    }
    if (placer_gpu) {
        if (place_only || !reuse_file.empty() || !layout_templates_file.empty() || opt.time_limit_s > 0 ||
            (place_rounds_set && place_rounds != 1) ||
            (place_mode == PlacementMode::Off && (place_set || floorplan_file.empty()))) {
            err << "error: --placer-gpu requires --place missing|all or --floorplan and one routing round"
                   " without a time limit, --place-only, --reuse-layout or --layout-templates.\n";
            return kExitUsage;
        }
        place_rounds = 1;
    }
    if (portfolio_pareto) {
        if (opt.portfolio < 2 || input.empty() || output.empty() || report.empty()) {
            err << "error: --portfolio-pareto requires --portfolio 2..16, --input, --output and --report\n";
            return kExitUsage;
        }
        // A plan or retry can run multiple portfolios, and a checkpoint can replace the winner.
        if (autoroute || !plan_file.empty() || !save_plan_file.empty() || !resume_file.empty() ||
            !replay_wave_file.empty() || estimate_only || opt.checkpoint || opt.power_width_fallback ||
            require_complete || !swap_was_is_file.empty() || place_mode != PlacementMode::Off) {
            err << "error: --portfolio-pareto needs a direct session route without a plan, placement, "
                   "estimate, replay, checkpoint, power width fallback, --require-complete or --swap-was-is\n";
            return kExitUsage;
        }
    }
    if (protect_thermal_spokes && pcb_in.empty()) {
        err << "error: --protect-thermal-spokes requires --pcb-in.\n";
        return kExitUsage;
    }
    // The observer belongs to one GridRouter. The outer driver can run several,
    // or publish a final live snapshot after it selects the winning route.
    if ((!conflict_replay_file.empty() || !live_record.empty()) &&
        (input.empty() || output.empty() || !inspect_diff_pair_name.empty() || !match_lengths_file.empty() ||
         !floorplan_file.empty() || place_mode != PlacementMode::Off || autoroute || !plan_file.empty() ||
         !replay_wave_file.empty() || variant_portfolio || opt.portfolio > 1 || opt.bus_lane_orders ||
         opt.auto_planes || opt.power_width_fallback || !opt.gate_loops.empty() || fab_tier_set ||
         (!conflict_replay_file.empty() && opt.live) || opt.stage_hashes || opt.time_limit_s > 0 ||
         (!live_record.empty() && (estimate_only || opt.parallel_astar || !conflict_replay_file.empty())))) {
        if (!live_record.empty()) err << "error: --live-record needs one untimed DSN route without retries, "
                                         "parallel A*, estimates, conflict replay or stage hashes.\n";
        else err << "error: --conflict-replay needs one DSN route without a time limit, retries, live view or stage hashes.\n";
        return kExitUsage;
    }
    if (!test_access_file.empty()) {
        if (pcb_in.empty() || test_access_conflict) {
            err << "error: Use " << access_option << " with --pcb-in and optional --audit-board, --audit-json or --report-html.\n";
            return kExitUsage;
        }
        try {
            const auto text = read_file(test_access_file);
            if (access_option == "--dft-coverage") {
                dft_plan = parse_dft_plan(text, fs::path(test_access_file).parent_path());
                for (const auto& file : dft_plan->bsdl) list_file_inputs.push_back(file.second);
                if (!audit_board_flag) {
                    out << format_dft_coverage_json(audit_dft_coverage(read_kicad_pcb_file(pcb_in), *dft_plan)) << '\n';
                    return kExitOk;
                }
            } else {
                test_access = parse_test_access_options(text);
                if (!audit_board_flag) {
                    const auto access_report = audit_test_access(read_kicad_pcb_file(pcb_in), test_access->profile,
                                                                 test_access->do_not_probe, test_access->heights);
                    out << format_test_access_json(access_report) << '\n';
                    return kExitOk;
                }
            }
        } catch (const std::exception& e) {
            err << "error: " << access_option << ": " << e.what() << "\n";
            return kExitError;
        }
    }
    if (!height_file.empty()) {
        if (pcb_in.empty() || (height_check ? args.size() != 4 :
            (place_mode == PlacementMode::Off || !preview_conflict.empty() || !reuse_duplicate.empty()))) {
            err << "error: Use --pcb-in with --check-heights alone or --place-heights with --place missing|all.\n";
            return kExitUsage;
        }
        if (height_check) {
            try {
                return check_heights(read_kicad_pcb_file(pcb_in), parse_height_plan(read_file(height_file)), out);
            } catch (const std::exception& e) {
                err << "error: --check-heights: " << e.what() << "\n";
                return kExitError;
            }
        }
    }
    if (fab_recommended && (pcb_in.empty() || (pcb_out.empty() && output.empty()) || autoroute ||
        !plan_file.empty() || !save_plan_file.empty() || !fab_limits_file.empty() || fab_tier_set ||
        !conflict_replay_file.empty() || !replay_wave_file.empty() || !record_wave_file.empty() ||
        opt.live || opt.stage_hashes || add_teardrops || repair_hygiene ||
        opt.topological_cdt || opt.allow_partial_vias || opt.arc_fillets || opt.tangent_paths || opt.checkpoint || opt.auto_planes ||
        !opt.plane_specs.empty() || opt.power_width_fallback || variant_portfolio || place_set || estimate_only ||
        !opt.widen_kept.empty() || route_surface ||
        (input.empty() && (audit_board_flag || !audit_json_path.empty() || !report_html_path.empty())))) {
        err << "error: --fab-recommended needs a direct --pcb-in route with a built-in profile, "
               "through vias and straight tracks. Use it without plans, other retries or checkpoints.\n";
        return kExitUsage;
    }
    if (fab_weight_mask && (pcb_in.empty() || !pcb_out.empty() || !input.empty() || !output.empty() || !fab_limits_file.empty() ||
                            !inspect_gerber_path.empty() || autoroute || place_set || add_teardrops || repair_hygiene)) {
        err << "error: --copper-weight requires a read-only --pcb-in audit with a built-in profile\n";
        return kExitUsage;
    }
    if (!text_collisions.empty()) {
        if (!native_path_error.empty() || args.size() != (report.empty() ? 2u : 4u)) {
            err << "error: use --text-collisions with only an optional --report path\n";
            return kExitUsage;
        }
        try {
            const auto audit = audit_text_collisions(text_collisions);
            if (!check_no_path_alias(report, "--report", audit.inputs, err)) return kExitUsage;
            if (report.empty()) out << audit.json();
            else if (!write_atomic_bytes(report, audit.json(), audit.inputs, "text collision report", err))
                return kExitError;
            return audit.passed() ? kExitOk : kExitDrcFailed;
        } catch (const std::exception& e) {
            err << "error: --text-collisions: " << e.what() << "\n";
            return kExitError;
        }
    }
    if (std::count(args.begin(), args.end(), "--require-approved-plan") != (approval_file.empty() ? 0 : 1) ||
        std::count(args.begin(), args.end(), "--seed-routing-plan") != (seed_plan ? 1 : 0)) {
        err << "error: Use each floorplan switch once. Supply all option values.\n";
        return kExitUsage;
    }
    if (seed_plan || !approval_file.empty()) {
        if (seed_plan && pcb_in.empty()) pcb_in.swap(input);
        if (!native_path_error.empty() || !reuse_duplicate.empty() || !reuse_missing_path.empty() ||
            !native_extension(pcb_in) || (!input.empty() && lower_extension(input) != ".dsn") ||
            (seed_plan && (seed_conflict || !approval_file.empty())) ||
            (!seed_plan && (approval_conflict || input.empty() || output.empty()))) {
            err << "error: Use --seed-routing-plan with a PCB and optional DSN and JSON output.\n"
                   "For --require-approved-plan, supply --pcb-in, --input DSN and --output SES for a route.\n";
            return kExitUsage;
        }
        if (seed_plan) {
            const std::vector<fs::path> inputs{pcb_in, input};
            if (!output.empty() && (lower_extension(output) != ".json" ||
                                    !check_no_path_alias(output, "--output", inputs, err))) {
                err << "error: Select a separate JSON output file.\n";
                return kExitUsage;
            }
            try {
                const auto pcb = read_kicad_pcb(read_file(pcb_in));
                const auto json = format_routing_floorplan(seed_routing_plan(pcb, input.empty() ? "" : read_file(input)));
                if (output.empty()) out << json;
                else if (!write_atomic_bytes(output, json, inputs, "routing floorplan", err)) return kExitError;
                return kExitOk;
            } catch (const std::exception& e) {
                err << "error: --seed-routing-plan: " << e.what() << "\n";
                return kExitError;
            }
        }
        for (const auto& path : {output, pcb_out, report}) {
            if (!path.empty() && same_file(path, approval_file)) {
                err << "error: Protect the routing floorplan from output writes.\n";
                return kExitUsage;
            }
        }
        list_file_inputs.emplace_back(approval_file);
    }
    if (trial_budget) {
        if (trial_conflict || input.empty() || !native_path_error.empty() || !max_iterations_set || opt.grid_um <= 0) {
            err << "error: --placement-trial needs --input, --grid-um and --max-iterations."
                   " Only clearance options are also permitted.\n";
            return kExitUsage;
        }
        try {
            const auto trial = run_placement_trial(read_dsn(read_file(input)), opt, trial_budget);
            out << "{\"passes\":" << trial.passes << ",\"failed_connections\":" << trial.failed_connections
                << ",\"contested_cells\":" << trial.contested_cells << ",\"expansions\":" << trial.expansions
                << ",\"budget_reached\":" << (trial.budget_reached ? "true" : "false") << "}\n";
            return 0;
        } catch (const std::exception& e) {
            err << "error: " << e.what() << "\n";
            return kExitError;
        }
    }
    if (require_complete) {
        const bool native_route_paths = input.empty() && !pcb_in.empty() && !pcb_out.empty();
        if ((!native_route_paths && (input.empty() || output.empty())) || estimate_only || opt.checkpoint || !resume_file.empty() ||
            !swap_was_is_file.empty() || no_verify_against_input || !eco_in_file.empty() ||
            !native_path_error.empty() || !reuse_duplicate.empty() || !reuse_missing_path.empty() ||
            !gen_footprint_spec.empty() || !cross_format_report.empty() || !extract_pex_file.empty() ||
            !replay_wave_file.empty() || !sch_create.empty() || !sch_edit.empty() || !sch_sync.empty() ||
            !inspect_gerber_path.empty() || !inspect_diff_pair_name.empty() || !match_lengths_file.empty() ||
            !reuse_file.empty() || !floorplan_file.empty() || place_set || !dc_cases_file.empty() ||
            !live_board.empty() || live_hold || !check_ses_target.empty()) {
            err << "error: --require-complete needs DSN or native --pcb-in/--pcb-out routing with separate paths, "
                   "no checkpoint, resume, swap or disabled input check.\n";
            return kExitUsage;
        }
        // Check even the reports that can be written on an input error, before
        // any mode-specific reader or writer starts.
        auto paths = list_file_inputs;
        for (const auto& path : {input, pcb_in, plan_file, currents_file, opt.initial_session, cancel_file,
                                 preroute_file, verify_against_input, native.cache, fab_limits_file, density_path,
                                 bounds_path, insulation_path, copper_overlap_path, commutation_loops_path, emc_config_path})
            if (!path.empty()) paths.emplace_back(path);
        const auto& project = pcb_in.empty() ? input : pcb_in;
        paths.push_back(fs::path(project).replace_extension(".kicad_pro"));
        paths.push_back(fs::path(project).replace_extension(".kicad_dru"));
        for (const auto& path : {output, pcb_out, report, audit_json_path, report_html_path, emc_json_path,
                                 emc_html_path, plan_report_path, save_plan_file, record_wave_file}) {
            if (path.empty()) continue;
#ifdef _WIN32
            if (path.ends_with('.') || path.ends_with(' ') || fs::path(path).relative_path().wstring().find(L':') != std::wstring::npos) {
                err << "error: Invalid output name for --require-complete.\n";
                return kExitUsage;
            }
#endif
            if (std::any_of(paths.begin(), paths.end(), [&](const auto& other) {
                    return same_file(path, other) || same_output_name(path, other);
                })) {
                err << "error: --require-complete needs distinct input, output and diagnostic paths.\n";
                return kExitUsage;
            }
            paths.emplace_back(path);
        }
        if (!pcb_in.empty()) stop_on_ignored_rule = true;
    }
    if (route_surface && (!surface_conflict.empty() || insulation_path.empty() || pcb_in.empty() ||
                          input.empty() || output.empty())) {
        err << "error: --route-surface needs direct DSN input, session output, --pcb-in and --insulation-domains. ";
        if (!surface_conflict.empty()) err << "Unsupported option " << surface_conflict << ".";
        err << "\n";
        return kExitUsage;
    }
    if (package_3d && gen_footprint_spec.empty()) {
        err << "error: --package-3d requires --gen-footprint\n";
        return kExitUsage;
    }
    if (!spice.empty()) {
        std::set<std::string> allowed{"--spice", "--spice-engine", "--spice-schematic", "--spice-pex",
                                      "--spice-ibis", "--spice-max-points", "--spice-tune", "--lint-spice-model",
                                      "--threads", "--report", "--report-html"};
        for (std::size_t i = 0; i < args.size(); i += 2) {
            if (!allowed.erase(args[i]) || i+1 == args.size() || args[i+1].empty() || args[i+1].starts_with('-')) {
                err << "error: Invalid or repeated option for --spice: " << args[i] << '\n';
                return kExitUsage;
            }
        }
        if (spice.contains("--lint-spice-model")) {
            if (args.size() != 2) {
                err << "error: Use --lint-spice-model alone.\n";
                return kExitUsage;
            }
            const auto& file = spice.at("--lint-spice-model");
            const auto sidecar = file + ".source.json";
            try {
                if (!check_no_path_alias(sidecar, "--lint-spice-model", {file}, err)) return kExitUsage;
                const auto existing = fs::exists(sidecar);
                const auto source = existing ? read_file(sidecar) : std::string{};
                if (existing && source.empty()) throw std::runtime_error("Empty source record");
                const auto record = lint_spice_model(read_file(file), source);
                if (source != record && !write_atomic_bytes(sidecar, record, {file}, "SPICE model source", err))
                    return kExitError;
                out << record;
                return 0;
            } catch (const std::exception& e) {
                err << "error: --lint-spice-model: " << e.what() << '\n';
                return kExitSimulationFailed;
            }
        }
        if (!spice.contains("--spice")) {
            err << "error: Specify --spice FILE.\n";
            return kExitUsage;
        }
        try {
            SpiceOptions settings;
            if (spice.contains("--spice-tune")) settings.tune = spice.at("--spice-tune");
            if (spice.contains("--spice-max-points")) {
                const auto& value = spice.at("--spice-max-points");
                const auto end = value.data()+value.size();
                const auto parsed = std::from_chars(value.data(), end, settings.max_points);
                if (parsed.ec != std::errc{} || parsed.ptr != end || settings.max_points < 2) {
                    err << "error: --spice-max-points needs an integer of at least 2.\n";
                    return kExitUsage;
                }
            }
            if (spice.contains("--spice-engine")) settings.engine = spice.at("--spice-engine");
            std::vector<fs::path> paths{spice.at("--spice")};
            ExtractedSchematicNetlist schematic;
            if (spice.contains("--spice-schematic")) {
                const auto& root = spice.at("--spice-schematic");
                schematic = extract_schematic_netlist_file(root);
                settings.schematic = &schematic;
                for (const auto& sheet : schematic.loaded_sheets) {
                    paths.push_back(fs::path(root).parent_path()/sheet);
                    settings.sheet_hashes.push_back(input_sha256(read_file(paths.back().string())));
                }
            }
            if (spice.contains("--spice-pex")) {
                paths.emplace_back(spice.at("--spice-pex"));
                settings.pex = read_file(paths.back().string());
                if (settings.pex.empty()) throw std::runtime_error("Empty PEX file");
            }
            if (spice.contains("--spice-ibis")) {
                paths.emplace_back(spice.at("--spice-ibis"));
                settings.ibis = read_file(paths.back().string());
                if (settings.ibis.empty()) throw std::runtime_error("Empty IBIS file");
            }
            if (!check_no_path_alias(report, "--report", paths, err)) return kExitUsage;
            paths.emplace_back(report);
            if (!check_no_path_alias(report_html_path, "--report-html", paths, err)) return kExitUsage;
            paths.emplace_back(report_html_path);
            const auto result = simulate_spice(read_file(spice.at("--spice")), settings);
            if (!report_html_path.empty() &&
                !write_atomic_bytes(report_html_path, result.html, paths, "SPICE waveforms", err)) return kExitError;
            if (report.empty()) out << result.json;
            else if (!write_atomic_bytes(report, result.json, paths, "SPICE report", err)) return kExitError;
            if (result.passed) return 0;
            if (result.diagnostic.empty()) err << "error: SPICE probe assertion failed.\n";
            else err << "error: --spice: " << result.diagnostic << '\n';
        } catch (const std::exception& e) {
            err << "error: --spice: " << e.what() << '\n';
        }
        return kExitSimulationFailed;
    }
    if (!live_board.empty()) {
        const fs::path path(std::u8string(live_board.begin(), live_board.end()));
        if (viewer_args != args.size() || (!native_extension(path) && lower_extension(path) != ".glb")) {
            err << "error: Use --live-board FILE.kicad_pcb or FILE.glb with an optional --live-port N only.\n";
            return kExitUsage;
        }
        return detail::view_board(path, opt.live_port, err);
    }
    if (live_hold && (!opt.live || input.empty() || output.empty())) {
        err << "error: --live-hold needs --live and a routing job.\n";
        return kExitUsage;
    }
    if (!query_spec.empty()) {
        if (input.empty() || !native_path_error.empty() || query_conflict) {
            err << "error: A read-only query accepts one DSN input and grid or clearance and width rules only.\n";
            return kExitUsage;
        }
        return run_coordinate_query(input, query_spec, query_via, opt, floors, out, err);
    }
    if (what_if.dnp || !what_if.refs.empty()) {
        if (!native_path_error.empty() || !reuse_duplicate.empty() || !reuse_missing_path.empty()) {
            err << "error: Specify each what-if file path once. Supply a file name for each path.\n";
            return kExitUsage;
        }
        return run_what_if(what_if, input, pcb_in, report, list_file_inputs, opt, out, err);
    }
    if (!inspect_channel_spec.empty()) {
        if (!channel_conflict.empty()) {
            err << "error: Do not use " << channel_conflict << " with --inspect-channel.\n";
            return kExitUsage;
        }
        if (!native_path_error.empty()) {
            err << "error: --inspect-channel: " << native_path_error << "\n";
            return kExitUsage;
        }
    }
    if (!check_floorplan_file.empty()) {
        if (!check_floorplan_conflict.empty()) {
            err << "error: Do not use " << check_floorplan_conflict << " with --check-floorplan.\n";
            return kExitUsage;
        }
        if (!native_path_error.empty() || !reuse_duplicate.empty() || !reuse_missing_path.empty()) {
            err << "error: --check-floorplan: specify each path once\n";
            return kExitUsage;
        }
    }
    if (!draw_floorplan_signals && floorplan_svg.empty()) {
        err << "error: --no-floorplan-signals requires --floorplan-svg\n";
        return kExitUsage;
    }
    const bool preview_only = (!floorplan_svg.empty() || !floorplan_out.empty()) && !place_set;
    if (!region_options.explicit_gaps.empty() &&
        (!place_weights_inferred || !reuse_file.empty() || preview_only ||
         (place_mode == PlacementMode::Off && (place_set || floorplan_file.empty())))) {
        err << "error: region distances require --place missing|all or --floorplan with inferred weights\n";
        return kExitUsage;
    }
    if (!floorplan_svg.empty() || !floorplan_out.empty()) {
        if (!preview_conflict.empty() || !reuse_duplicate.empty() || !reuse_missing_path.empty() ||
            !native_path_error.empty() || (place_set && place_mode == PlacementMode::Off) ||
            (preview_only && (!pcb_out.empty() || !place_report_path.empty() || place_rounds_set))) {
            err << "error: " << (!floorplan_out.empty() ? "--floorplan-out" : "--floorplan-svg")
                << " needs unique paths and a board preview or active placement\n";
            return kExitUsage;
        }
        if (!floorplan_svg.empty() && lower_extension(floorplan_svg) != ".svg") {
            err << "error: --floorplan-svg needs a .svg file\n";
            return kExitUsage;
        }
    }
    if (variant_portfolio) {
        const char* conflict = nullptr;
        if (opt.portfolio > 1) conflict = "--portfolio";
        else if (pass_rollback_set) conflict = opt.pass_rollback ? "--pass-rollback" : "--no-pass-rollback";
        else if (opt.prune_unroutable) conflict = "--prune-unroutable";
        else if (opt.parallel_astar) conflict = "--parallel-astar";
        else if (opt.global_route) conflict = "--global-route";
        else if (opt.bus_lane_orders) conflict = "--bus-lane-orders";
        else if (!plan_file.empty()) conflict = "--plan";
        else if (autoroute) conflict = "--autoroute";
        else if (!resume_file.empty()) conflict = "--resume";
        else if (!save_plan_file.empty()) conflict = "--save-plan";
        else if (!replay_wave_file.empty()) conflict = "--replay-wave";
        if (conflict) {
            err << "error: --variant-portfolio conflicts with " << conflict << "\n";
            return kExitUsage;
        }
    }
    if (opt.bus_lane_orders && opt.portfolio > 1) {
        err << "error: Do not use --bus-lane-orders with --portfolio values above 1.\n";
        return kExitUsage;
    }
    const bool reuse = !reuse_file.empty();
    if (reuse_variant && !reuse) {
        err << "error: --reuse-variant requires --reuse-layout\n";
        return kExitUsage;
    }
    if (reuse && !reuse_duplicate.empty()) {
        err << "error: specify " << reuse_duplicate << " only once with --reuse-layout\n";
        return kExitUsage;
    }
    if (reuse && !reuse_missing_path.empty()) {
        err << "error: " << reuse_missing_path << " needs a file path\n";
        return kExitUsage;
    }
    if (reuse && !native_extension(reuse_file)) {
        err << "error: --reuse-layout needs a .kicad_pcb file\n";
        return kExitUsage;
    }
    if (reuse && !reuse_conflict.empty()) {
        err << "error: --reuse-layout conflicts with " << reuse_conflict << "\n";
        return kExitUsage;
    }
    if ((!position_profile.empty() && position_path.empty()) ||
        (!position_path.empty() && (!pcb_out.empty() || !output.empty() || !save_plan_file.empty() ||
                                    !plan_report_path.empty() || place_only || !verify_against_input.empty() ||
                                    !cross_format_report.empty() || !reuse_file.empty()))) {
        err << "error: use --position-csv for a read-only board audit\n";
        return kExitUsage;
    }
    if ((!tool_access_path.empty() || !feedback_path.empty()) &&
        (!pcb_out.empty() || !output.empty() || !save_plan_file.empty() ||
         !plan_report_path.empty() || !cross_format_report.empty() ||
         !opt.initial_session.empty() || !verify_against_input.empty() || place_set || place_only)) {
        err << "error: " << (feedback_path.empty() ? "--tool-access" : "--regulator-feedback")
            << " requires a read-only assembly audit\n";
        return kExitUsage;
    }
    if (!xsignals_path.empty() && match_lengths_file.empty()) audit_board_flag = true;
    const bool audit_uses_part_data =
        !native.cache.empty() && native.pair.empty() && !native.infer && !native.preflight &&
        native.groups.empty() && !native.checks_swap() && dc_cases_file.empty() && !pcb_in.empty() &&
        (audit_board_flag || !audit_json_path.empty() || !report_html_path.empty() || passive_ratings_flag ||
         pdn_impedance_flag || assembly_list || !plan_file.empty());
    if (audit_uses_part_data) {
        audit_part_data_path = std::move(native.cache);
        native.cache.clear();
        list_file_inputs.emplace_back(audit_part_data_path);
        passive_ratings_flag = true;
        audit_board_flag = true;
    }
    if (assembly_list && (pcb_in.empty() || !input.empty() || !inspect_diff_pair_name.empty() ||
                          !match_lengths_file.empty() || !inspect_gerber_path.empty() || autoroute ||
                          !plan_file.empty() || place_mode != PlacementMode::Off || !floorplan_file.empty() ||
                          add_teardrops || repair_hygiene || native.active() || !dc_cases_file.empty() ||
                          (bom_path.empty() && (assembly.bom_revision || assembly.bom_variant)))) {
        err << "error: use a standalone assembly audit with --pcb-in. BOM identities require --assembly-bom.\n";
        return kExitUsage;
    }
    const bool local_copper = !preroute_file.empty() || !box_spec.empty();
    if (local_copper) {
        if (input.empty() || output.empty() || !dc_cases_file.empty() || !cross_format_report.empty() ||
            !inspect_gerber_path.empty() || !inspect_diff_pair_name.empty() || !match_lengths_file.empty() ||
            !floorplan_file.empty() || place_mode != PlacementMode::Off || reuse || !pcb_out.empty() ||
            normalize || add_teardrops || repair_hygiene || autoroute || !plan_file.empty() || !save_plan_file.empty() ||
            !opt.initial_session.empty() || opt.incremental == 0 || !opt.reroute_nets.empty() || opt.drop_dangling) {
            err << "error: Use --preroute and --reroute-box with direct incremental DSN to SES routing. "
                   "Do not replace, normalize or prune existing copper.\n";
            return kExitUsage;
        }
        if (!box_spec.empty()) {
            Box box;
            std::string net;
            if (!parse_reroute_box(box_spec, net, box)) {
                err << "error: --reroute-box needs NET@X0,Y0,X1,Y1 with X0 < X1 and Y0 < Y1 in micrometres.\n";
                return kExitUsage;
            }
            if (!opt.only_nets.empty() || !opt.only_parts.empty() || !opt.skip_nets.empty() ||
                opt.auto_planes || opt.power_stage_pours || !opt.plane_specs.empty() || !opt.plane_solid_nets.empty() ||
                opt.plane_share_um > 0 || opt.auto_stitch_pitch || opt.stitch_spacing_mm > 0 || protection.net_protected(net)) {
                err << "error: --reroute-box needs one unprotected net and no other net selection or plane options.\n";
                return kExitUsage;
            }
            opt.only_nets = {net};
            opt.reroute_nets = {net};
            opt.reroute_box = box;
        }
    }
    if (!dc_cases_file.empty())
        return run_dc_cases(args, pcb_in, dc_cases_file, supply_order, plan_file, native.cache,
                            report, report_html_path, out, err);
    if (!thermal_figure_out_file.empty())
        return run_thermal_figure_out(args, pcb_in, thermal_figure_out_file, report, out, err);
    if (pex_flag_set && extract_pex_file.empty()) {
        err << "error: --pex-* options require --extract-pex <file.spice>\n";
        return kExitUsage;
    }
    if (!extract_pex_file.empty()) {
        const std::string pex_board_path = !pcb_in.empty() ? pcb_in : input;
        if (pex_board_path.empty()) {
            err << "error: --extract-pex requires --pcb-in <board.kicad_pcb> (or --input <board.kicad_pcb>)\n";
            return kExitUsage;
        }
        if (!pcb_in.empty() && !input.empty()) {
            err << "error: specify either --pcb-in or --input with --extract-pex, not both\n";
            return kExitUsage;
        }
        if (!output.empty() || !pcb_out.empty()) {
            err << "error: --extract-pex is read-only and cannot be combined with --output or --pcb-out\n";
            return kExitUsage;
        }
        if (!native_extension(pex_board_path)) {
            err << "error: --extract-pex requires a .kicad_pcb input file\n";
            return kExitUsage;
        }
        const fs::path in_path(pex_board_path);
        const fs::path spice_path(extract_pex_file);
        if (same_file(spice_path, in_path)) {
            err << "error: --extract-pex output must not be the input board\n";
            return kExitUsage;
        }
        if (!report.empty() && (same_file(report, in_path) || same_file(report, spice_path))) {
            err << "error: --report must differ from the input board and --extract-pex output\n";
            return kExitUsage;
        }
        if (pex_opt.subckt_name.empty()) {
            pex_opt.subckt_name = in_path.stem().string();
        }
        PexResult pex_res;
        try {
            const auto pcb = read_kicad_pcb_file(pex_board_path);
            pex_res = extract_pex(pcb, pex_opt);
        } catch (const std::exception& e) {
            err << "error: " << e.what() << "\n";
            return kExitError;
        }
        if (!pex_res.ok) {
            err << "error: " << pex_res.error << "\n";
            return kExitError;
        }
        const std::string spice_text = format_pex_spice_subckt(pex_res);
        const std::string manifest_json = format_pex_manifest_json(pex_res);
        auto write_atomic_text = [&](const fs::path& dst, const std::string& content) -> bool {
            std::error_code ec;
            fs::path tmp;
            std::FILE* f = nullptr;
            for (int attempt = 0; attempt < 16 && !f; ++attempt) {
                tmp = dst;
                tmp += ".kr-tmp-" + random_tag();
                if (same_file(tmp, in_path)) continue;
                f = open_exclusive(tmp);
            }
            if (!f) {
                err << "error: cannot create a temporary file next to '" << dst.string() << "'\n";
                return false;
            }
            bool ok_w = std::fwrite(content.data(), 1, content.size(), f) == content.size();
            ok_w = (std::fclose(f) == 0) && ok_w;
            if (!ok_w) {
                err << "error: write failed for '" << tmp.string() << "'\n";
                fs::remove(tmp, ec);
                return false;
            }
            fs::rename(tmp, dst, ec);
            if (ec) {
                err << "error: cannot move '" << tmp.string() << "' to '" << dst.string() << "': " << ec.message()
                    << "\n";
                fs::remove(tmp, ec);
                return false;
            }
            return true;
        };
        if (!write_atomic_text(spice_path, spice_text)) return kExitError;
        if (!report.empty()) {
            if (!write_atomic_text(fs::path(report), manifest_json)) return kExitError;
            out << "extracted pex " << pex_res.subckt_name << ": nets=" << pex_res.nets.size()
                << " ports=" << pex_res.ports.size() << " R=" << pex_res.resistors.size()
                << " L=" << pex_res.inductors.size() << " C=" << pex_res.capacitors.size()
                << " K=" << pex_res.mutual_inductances.size() << " (subckt written to " << extract_pex_file
                << ", manifest written to " << report << ")\n";
        } else {
            out << manifest_json;
        }
        return kExitOk;
    }
    if (native.active()) {
        if (!native_path_error.empty()) {
            err << "error: " << native_path_error << "\n";
            return kExitUsage;
        }
        if (other_options || (opt.threads && native.swap_bus_pins.empty())) {
            err << "error: Use only --input, --output or --report with this native operation.\n";
            return kExitUsage;
        }
        native.trial_threads = std::max(1, opt.threads);
        return run_native_action(native, input, output, report, out, err);
    }
    if (!plan_file.empty() && (!inspect_diff_pair_name.empty() || !match_lengths_file.empty() ||
                               place_mode != PlacementMode::Off || !floorplan_file.empty())) {
        err << "error: Do not combine --plan with pair inspection, standalone length matching or placement.\n";
        return kExitUsage;
    }
    if (!protection.protected_nets.empty() && (add_teardrops || repair_hygiene || !opt.initial_session.empty())) {
        err << "error: --protect-nets cannot protect copper during session replacement or board repair.\n";
        return kExitUsage;
    }
    if (normalize && pcb_in.empty()) {
        err << "error: --normalize-existing needs --pcb-in.\n";
        return kExitUsage;
    }
    if ((normalize || yield_set || opt.self_check || opt.edge_pad_windows || !via_spans.empty() ||
         !protection.protected_nets.empty() || !opt.protected_areas.empty()) &&
        (input.empty() || output.empty() || !inspect_diff_pair_name.empty() || !match_lengths_file.empty() ||
         !floorplan_file.empty() || place_mode != PlacementMode::Off)) {
        err << "error: The routing options need a DSN input and a session output.\n";
        return kExitUsage;
    }
    auto apply_plan_rules = [&](RoutingPlan& plan) {
        if (plan.router_profile) {
            if (!router_profile_file.empty()) {
                err << "error: use either --router-profile or the plan's router_profile\n";
                return false;
            }
            for (const auto& spec : layer_directions) plan.router_profile->set_direction(spec);
            opt.router_profile = plan.router_profile;
        } else {
            plan.router_profile = opt.router_profile;
        }
        opt.protect_outer_power_layers = opt.protect_outer_power_layers || plan.protect_outer_power_layers;
        plan.protect_outer_power_layers = opt.protect_outer_power_layers;
        opt.power_layer_allowlist = plan.power_layer_allowlist;
        if (plan.fab_tier && (strict_sizes_set || fab_tier_set) && *plan.fab_tier != opt.escalation.fab_tier) {
            err << "error: the plan and the command line specify different fab tiers\n";
            return false;
        }
        if (plan.fab_tier && *plan.fab_tier != FabTier::None) {
            opt.escalation.mode = EscalationMode::Disclosed;
            opt.escalation.fab_tier = *plan.fab_tier;
            opt.escalation.max_step = EscalationStep::FabFloorStepDown;
            policy_flag_set = true;
        }
        plan.fab_tier = opt.escalation.fab_tier;
        for (const auto& pattern : plan.no_neckdown_classes) {
            auto& classes = opt.no_neckdown_classes;
            if (std::find(classes.begin(), classes.end(), pattern) == classes.end()) classes.push_back(pattern);
            policy_flag_set = true;
        }
        plan.no_neckdown_classes = opt.no_neckdown_classes;
        for (const auto& area : plan.protected_areas) {
            auto& areas = opt.protected_areas;
            for (const auto& existing : areas) {
                if (existing.zone == area.zone && existing.net != area.net) {
                    err << "error: protected area '" << area.zone << "' permits conflicting nets '" << existing.net
                        << "' and '" << area.net << "'\n";
                    return false;
                }
            }
            if (std::find(areas.begin(), areas.end(), area) == areas.end()) areas.push_back(area);
        }
        plan.protected_areas = opt.protected_areas;
        return true;
    };
    if (strict_sizes_set && fab_tier_set) {
        err << "error: --strict-sizes cannot be combined with --fab-tier\n";
        return kExitUsage;
    }
    if (opt.learned_potential && opt.search_contract == SearchContract::Off) {
        err << "error: --learned-potential requires --search-contract index or straight\n";
        return kExitUsage;
    }
    if (opt.static_distance_bound && opt.search_contract != SearchContract::Off) {
        err << "error: --static-distance-bound requires the ordinary floating-point search\n";
        return kExitUsage;
    }
    if (wave_index_set && record_wave_file.empty()) {
        err << "error: --wave-index needs --record-wave.\n";
        return kExitUsage;
    }
    if (!record_wave_file.empty() || !replay_wave_file.empty()) {
        if (!record_wave_file.empty() && !replay_wave_file.empty()) {
            err << "error: Use --record-wave or --replay-wave, not both.\n";
            return kExitUsage;
        }
        if (input.empty() || output.empty() || !inspect_diff_pair_name.empty() || !match_lengths_file.empty() ||
            !floorplan_file.empty() || place_mode != PlacementMode::Off || autoroute || !plan_file.empty()) {
            err << "error: --record-wave and --replay-wave need a DSN input and a session output, and no routing plan.\n";
            return kExitUsage;
        }
    }
    if (pour_layer_cost && (input.empty() || output.empty() || !inspect_diff_pair_name.empty() ||
                            !match_lengths_file.empty() || !floorplan_file.empty() || place_mode != PlacementMode::Off)) {
        err << "error: --pour-layer-cost needs a DSN input and a session output.\n";
        return kExitUsage;
    }
    if (stop_on_ignored_rule &&
        (pcb_in.empty() || reuse || preview_only || !inspect_diff_pair_name.empty() || !match_lengths_file.empty() ||
         !cross_format_report.empty() ||
         (input.empty() && pcb_out.empty() && place_mode == PlacementMode::Off && floorplan_file.empty() &&
          !audit_board_flag && audit_json_path.empty() && report_html_path.empty() && !add_teardrops &&
          !repair_hygiene))) {
        err << "error: --stop-on-ignored-rule needs --pcb-in and placement, routing or a board audit.\n";
        return kExitUsage;
    }
    // Some readers run before the mode-specific path checks. An error report
    // must never replace a primary input, a companion, or an earlier output.
    InputReport status{!match_lengths_file.empty() ? match_lengths_file :
                       !input.empty() ? input : !pcb_in.empty() ? pcb_in : plan_file, {}, {}};
    auto report_paths = [&] {
        std::vector<fs::path> paths = list_file_inputs;
        for (const auto& p : {input, pcb_in, match_lengths_file, plan_file, currents_file, floorplan_file,
                              opt.initial_session, cancel_file, output, pcb_out, audit_json_path, report_html_path,
                              save_plan_file, plan_report_path, place_report_path, reuse_file, floorplan_svg,
                              floorplan_out})
            if (!p.empty()) paths.emplace_back(p);
        for (const auto& p : {input, pcb_in, match_lengths_file}) {
            if (p.empty() || !native_extension(p)) continue;
            paths.push_back(fs::path(p).replace_extension(".kicad_pro"));
            paths.push_back(fs::path(p).replace_extension(".kicad_dru"));
        }
        for (const auto& arg : length_group_args)
            if (arg.starts_with('@')) paths.emplace_back(arg.substr(1));
        return paths;
    };
    // A usage error already has a one-line hint. Only record the code in its JSON report.
    auto report_failure = [&](const std::string& code, const std::string& object, const std::string& message) {
        if (report.empty()) return kExitError;
#ifdef _WIN32
        if (report.ends_with('.') || report.ends_with(' ')) {
            err << "error: --report must not end with a period or space on Windows\n";
            return kExitUsage;
        }
#endif
        if (!check_no_path_alias(report, "--report", report_paths(), err)) return kExitUsage;
        return status.fail(report, err, code, object, message);
    };
    auto fail = [&](const std::string& code, const std::string& object, const std::string& message) {
        print_help_link(err, code);
        return report_failure(code, object, message);
    };
    // Item 351: name the custom rules that this job does not apply. Returns false when the job must stop.
    std::optional<KiCadRuleReport> kicad_rules;
    auto check_custom_rules = [&](const std::string& path, const KiCadPcb& pcb, const RuleJob& job) {
        KiCadRuleReport rule_report =
            analyze_kicad_rules(load_companion_dru_text(path), pcb, load_kicad_design_rules(path), job);
        if (rule_report.empty()) return true;
        for (const auto& line : rule_report.ignored) err << "warning: " << detail::single_line(line) << "\n";
        for (const auto& line : rule_report.notes) err << "note: " << detail::single_line(line) << "\n";
        kicad_rules = std::move(rule_report);
        if (!stop_on_ignored_rule || kicad_rules->ignored.empty()) return true;
        err << "error: --stop-on-ignored-rule: this job does not apply " << kicad_rules->ignored.size()
            << (kicad_rules->ignored.size() == 1 ? " custom rule" : " custom rules") << " in full\n";
        return false;
    };
    // The exit code if the job must stop: a rule that is not applied with the option, or a file that cannot be read.
    auto stop_for_custom_rules = [&](const KiCadPcb& pcb, const RuleJob& job) -> std::optional<int> {
        try {
            if (check_custom_rules(pcb_in, pcb, job)) return std::nullopt;
            return fail("preflight.rules", pcb_in, kicad_rules->ignored.front());
        } catch (const std::exception& e) {
            err << "error: cannot read the rules of '" << pcb_in << "': " << e.what() << "\n";
            return fail("preflight.rules", pcb_in, e.what());
        }
    };
    // A misspelled required key can also cause a missing-field error.
    // Show the first unknown key and retain all parser errors for other callers.
    auto print_plan_errors = [&](const std::vector<PlanValidationError>& errors) {
        const auto prefix = "error: --plan '" + detail::single_line(plan_file) + "': ";
        for (const auto& error : errors) {
            if (!error.unknown_key) continue;
            const auto message = error.format();
            err << prefix << message << '\n';
            report_failure("input.invalid", plan_file, message);
            return;
        }
        for (const auto& error : errors) err << prefix << error.format() << '\n';
    };
    auto read_primary = [&](const std::string& path) {
        auto bytes = read_file(path);
        if (!report.empty() && status.input == path) status.revision = input_revision(bytes);
        return bytes;
    };
    // Only classify a board as invalid after reading its bytes successfully.
    const char* board_error = "input.read";
    auto read_board = [&](const std::string& path) {
        board_error = "input.read";
        const auto bytes = read_primary(path);
        board_error = "input.invalid";
        return read_kicad_pcb(bytes);
    };
    auto write_output = [&](const std::string& path, const std::string& bytes,
                            const std::vector<fs::path>& protected_paths, const char* label) {
        if (!write_atomic_bytes(path, bytes, protected_paths, label, err)) return false;
        if (job) {
            if (path == pcb_out) job->artifacts["pcb_out"] = path;
            if (path == report) job->artifacts["report"] = path;
            if (path == plan_report_path) job->artifacts["plan_report"] = path;
            if (path == audit_json_path) job->artifacts["audit_json"] = path;
            if (path == report_html_path) job->artifacts["report_html"] = path;
        }
        if (!report.empty()) status.completed.push_back(path);
        return true;
    };
    DensityProfile density_profile;
    if (!density_path.empty()) {
        if (pcb_in.empty() || !input.empty() || repair_hygiene || add_teardrops ||
            !inspect_diff_pair_name.empty() || !match_lengths_file.empty() ||
            place_mode != PlacementMode::Off || !floorplan_file.empty()) {
            err << "error: --density-profile requires a read-only audit with --pcb-in\n";
            return kExitUsage;
        }
        if (!check_no_path_alias(density_path, "--density-profile",
                                 {pcb_out, output, report, audit_json_path, report_html_path,
                                  save_plan_file, plan_report_path}, err)) return kExitUsage;
        try {
            density_profile = parse_density_profile(read_file(density_path));
        } catch (const std::invalid_argument& e) {
            err << "error: --density-profile '" << density_path << "': " << e.what() << "\n";
            return kExitUsage;
        } catch (const std::exception& e) {
            err << "error: --density-profile '" << density_path << "': " << e.what() << "\n";
            return fail("input.read", density_path, e.what());
        }
    }
    NetBoundsMap net_bounds;
    if (!bounds_path.empty()) {
        if (pcb_in.empty() || !inspect_diff_pair_name.empty() || !match_lengths_file.empty() ||
            place_mode != PlacementMode::Off || !floorplan_file.empty()) {
            err << "error: --net-bounds requires a standalone or post-route audit with --pcb-in\n";
            return kExitUsage;
        }
        if (!check_no_path_alias(bounds_path, "--net-bounds",
                                 {pcb_out, output, report, audit_json_path, report_html_path,
                                  save_plan_file, plan_report_path}, err)) return kExitUsage;
        try {
            net_bounds = parse_net_bounds_json(read_file(bounds_path));
        } catch (const std::invalid_argument& e) {
            err << "error: --net-bounds '" << bounds_path << "': " << e.what() << "\n";
            return kExitUsage;
        } catch (const std::exception& e) {
            err << "error: --net-bounds '" << bounds_path << "': " << e.what() << "\n";
            return fail("input.read", bounds_path, e.what());
        }
    }
    InsulationSpec insulation;
    if (!insulation_path.empty()) {
        if (pcb_in.empty() || !inspect_diff_pair_name.empty() || !match_lengths_file.empty() ||
            place_mode != PlacementMode::Off || !floorplan_file.empty()) {
            err << "error: --insulation-domains requires a standalone or post-route audit with --pcb-in\n";
            return kExitUsage;
        }
        if (!check_no_path_alias(insulation_path, "--insulation-domains",
                                 {pcb_out, output, report, audit_json_path, report_html_path,
                                  save_plan_file, plan_report_path}, err)) return kExitUsage;
        try {
            insulation = parse_insulation_json(read_file(insulation_path));
        } catch (const std::invalid_argument& e) {
            err << "error: --insulation-domains '" << insulation_path << "': " << e.what() << "\n";
            return kExitUsage;
        } catch (const std::exception& e) {
            err << "error: --insulation-domains '" << insulation_path << "': " << e.what() << "\n";
            return fail("input.read", insulation_path, e.what());
        }
    }
    CopperOverlapSpec copper_overlap;
    if (!copper_overlap_path.empty()) {
        if (pcb_in.empty() || !inspect_diff_pair_name.empty() || !match_lengths_file.empty() ||
            place_mode != PlacementMode::Off || !floorplan_file.empty()) {
            err << "error: --copper-overlap requires a standalone or post-route audit with --pcb-in\n";
            return kExitUsage;
        }
        if (!check_no_path_alias(copper_overlap_path, "--copper-overlap",
                                 {pcb_out, output, report, audit_json_path, report_html_path,
                                  save_plan_file, plan_report_path}, err)) return kExitUsage;
        try {
            copper_overlap = parse_copper_overlap_json(read_file(copper_overlap_path));
        } catch (const std::invalid_argument& e) {
            err << "error: --copper-overlap '" << copper_overlap_path << "': " << e.what() << "\n";
            return kExitUsage;
        } catch (const std::exception& e) {
            err << "error: --copper-overlap '" << copper_overlap_path << "': " << e.what() << "\n";
            return fail("input.read", copper_overlap_path, e.what());
        }
    }
    std::vector<CommutationLoopSpec> declared_commutation_loops;
    if (!commutation_loops_path.empty()) {
        if (pcb_in.empty() || !inspect_diff_pair_name.empty() || !match_lengths_file.empty() ||
            place_mode != PlacementMode::Off || !floorplan_file.empty()) {
            err << "error: --commutation-loops requires a standalone or post-route audit with --pcb-in\n";
            return kExitUsage;
        }
        if (!check_no_path_alias(commutation_loops_path, "--commutation-loops",
                                 {pcb_out, output, report, audit_json_path, report_html_path,
                                  save_plan_file, plan_report_path}, err)) return kExitUsage;
        try {
            declared_commutation_loops = parse_commutation_loops_json(read_file(commutation_loops_path));
        } catch (const std::invalid_argument& e) {
            err << "error: --commutation-loops '" << commutation_loops_path << "': " << e.what() << "\n";
            return kExitUsage;
        } catch (const std::exception& e) {
            err << "error: --commutation-loops '" << commutation_loops_path << "': " << e.what() << "\n";
            return fail("input.read", commutation_loops_path, e.what());
        }
    }
    EmcAuditOptions cli_emc_options;
    if (!emc_config_path.empty()) {
        if (pcb_in.empty() || !inspect_diff_pair_name.empty() || !match_lengths_file.empty() ||
            place_mode != PlacementMode::Off || !floorplan_file.empty()) {
            err << "error: --emc-config requires a standalone or post-route audit with --pcb-in\n";
            return kExitUsage;
        }
        if (!check_no_path_alias(emc_config_path, "--emc-config",
                                 {pcb_out, output, report, audit_json_path, report_html_path,
                                  emc_json_path, emc_html_path, save_plan_file, plan_report_path},
                                 err)) {
            return kExitUsage;
        }
        try {
            cli_emc_options = parse_emc_config_json(read_file(emc_config_path));
        } catch (const std::invalid_argument& e) {
            err << "error: --emc-config '" << emc_config_path << "': " << e.what() << "\n";
            return kExitUsage;
        } catch (const std::exception& e) {
            err << "error: --emc-config '" << emc_config_path << "': " << e.what() << "\n";
            return fail("input.read", emc_config_path, e.what());
        }
    }
    if (emc_profile_override) {
        cli_emc_options.profile = *emc_profile_override;
    }

    XSignalConfig xsignals_cfg;
    if (!xsignals_path.empty()) {
        if (match_lengths_file.empty() && pcb_in.empty()) {
            err << "error: --xsignals requires --pcb-in or --match-lengths\n";
            return kExitUsage;
        }
        if (!length_group_args.empty()) {
            err << "error: specify --xsignals or --length-group for a single tuning pass\n";
            return kExitUsage;
        }
        if (!check_no_path_alias(xsignals_path, "--xsignals",
                                 {pcb_out, output, report, audit_json_path, report_html_path,
                                  emc_json_path, emc_html_path, save_plan_file, plan_report_path,
                                  length_report}, err)) return kExitUsage;
        try {
            std::vector<std::string> xerrs;
            if (!parse_xsignal_config_json(read_file(xsignals_path), xsignals_cfg, xerrs)) {
                err << "error: --xsignals '" << xsignals_path << "': "
                    << (xerrs.empty() ? "invalid xSignal JSON" : xerrs.front()) << "\n";
                return kExitUsage;
            }
            if (xsignals_cfg.empty()) {
                err << "error: --xsignals requires at least one path, group or discovery\n";
                return kExitUsage;
            }
        } catch (const std::exception& e) {
            err << "error: --xsignals '" << xsignals_path << "': " << e.what() << "\n";
            return fail("input.read", xsignals_path, e.what());
        }
    }
    if (!max_iterations_set) opt.max_iterations = opt.wide_batch ? 20 : 40;
    if (ipc_density_override && gen_footprint_spec.empty()) {
        err << "error: --ipc-density requires --gen-footprint\n";
        return kExitUsage;
    }
    if (!gen_footprint_spec.empty()) {
        if (!input.empty() || !pcb_in.empty() || !pcb_out.empty() || !inspect_gerber_path.empty() ||
            !inspect_diff_pair_name.empty() || !match_lengths_file.empty() || native.active() ||
            audit_board_flag || place_mode != PlacementMode::Off || !reuse_file.empty() ||
            !dc_cases_file.empty() || !cross_format_report.empty() || autoroute || !plan_file.empty()) {
            err << "error: --gen-footprint cannot be combined with board routing or audit modes\n";
            return kExitUsage;
        }
        if (output.empty()) {
            err << "error: --gen-footprint requires --output FILE.kicad_mod\n";
            return kExitUsage;
        }
        FootprintSpec fp_spec;
        bool loaded = false;
        const bool is_spec_file = fs::exists(fs::path(gen_footprint_spec)) &&
                                  fs::is_regular_file(fs::path(gen_footprint_spec));
        if (is_spec_file) {
            std::ifstream in_spec(fs::path(gen_footprint_spec), std::ios::binary);
            if (!in_spec) {
                err << "error: cannot read footprint spec '" << gen_footprint_spec << "'\n";
                return kExitError;
            }
            const std::string spec_text((std::istreambuf_iterator<char>(in_spec)),
                                        std::istreambuf_iterator<char>());
            in_spec.close();
            std::string parse_err;
            if (!parse_footprint_spec_json(spec_text, fp_spec, parse_err)) {
                err << "error: invalid footprint spec '" << gen_footprint_spec << "': " << parse_err << "\n";
                return kExitUsage;
            }
            if (ipc_density_override) {
                fp_spec.density = *ipc_density_override;
            }
            loaded = true;
        } else {
            const IpcDensity dens = ipc_density_override.value_or(IpcDensity::Nominal);
            loaded = lookup_footprint_preset(gen_footprint_spec, fp_spec, dens);
        }
        if (!loaded) {
            err << "error: unknown footprint preset or missing spec file '" << gen_footprint_spec << "'\n";
            return kExitUsage;
        }
        if (is_spec_file && same_file(output, gen_footprint_spec)) {
            err << "error: --output must not overwrite the footprint spec file\n";
            return kExitUsage;
        }
        if (!report.empty() && same_file(output, report)) {
            err << "error: --output and --report must not name the same file\n";
            return kExitUsage;
        }
        if (is_spec_file && !report.empty() && same_file(report, gen_footprint_spec)) {
            err << "error: --report must not overwrite the footprint spec file\n";
            return kExitUsage;
        }

        GeneratedFootprint generated;
        Package3D package;
        fs::path step_path, glb_path;
        try {
            std::string model;
            if (package_3d) {
                step_path = fs::path(output).replace_extension(".step");
                glb_path = fs::path(output).replace_extension(".glb");
                const auto name = step_path.filename().string();
                if (lower_extension(output) != ".kicad_mod" || name.find_first_of("$%\\\r\n\t") != std::string::npos) {
                    err << "error: --package-3d needs a .kicad_mod output with a literal file name\n";
                    return kExitUsage;
                }
                for (const auto& dst : {step_path, glb_path}) {
                    if ((is_spec_file && same_file(dst, gen_footprint_spec)) ||
                        (!report.empty() && same_file(dst, report)) || same_file(dst, output) ||
                        same_file(step_path, glb_path)) {
                        err << "error: the package files must have separate paths\n";
                        return kExitUsage;
                    }
                }
                model = "${KIPRJMOD}/" + name;
            }
            generated = generate_footprint(fp_spec, model);
            if (package_3d) package = generate_package_3d(generated);
        } catch (const std::exception& e) {
            err << "error: " << e.what() << "\n";
            return kExitUsage;
        }

        auto write_atomic_text = [&](const std::string& dst_path_str, const std::string& text) -> bool {
            std::error_code ec;
            fs::path dst_path(dst_path_str);
            if (dst_path.has_parent_path() && !fs::exists(dst_path.parent_path(), ec)) {
                fs::create_directories(dst_path.parent_path(), ec);
            }
            fs::path tmp;
            std::FILE* f = nullptr;
            for (int attempt = 0; attempt < 16 && !f; ++attempt) {
                tmp = dst_path;
                tmp += ".kr-tmp-" + random_tag();
                f = open_exclusive(tmp);
            }
            if (!f) {
                err << "error: cannot create a temporary file next to '" << dst_path_str << "'\n";
                return false;
            }
            bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
            ok = (std::fclose(f) == 0) && ok;
            if (!ok) {
                err << "error: write failed for '" << tmp.string() << "'\n";
                fs::remove(tmp, ec);
                return false;
            }
            fs::rename(tmp, dst_path, ec);
            if (ec) {
                err << "error: cannot move '" << tmp.string() << "' to '" << dst_path_str
                    << "': " << ec.message() << "\n";
                fs::remove(tmp, ec);
                return false;
            }
            return true;
        };

        if (package_3d && (!write_atomic_text(step_path.string(), package.step) ||
                           !write_atomic_text(glb_path.string(), package.glb))) {
            return kExitError;
        }
        if (!write_atomic_text(output, generated.kicad_mod)) {
            return kExitError;
        }
        const std::string metrics_json = footprint_metrics_json(generated);
        if (!report.empty()) {
            if (!write_atomic_text(report, metrics_json)) {
                return kExitError;
            }
            out << "generated footprint " << generated.name << " (" << generated.pads.size()
                << " pads, wrote " << output << ", report " << report << ")\n";
        } else {
            out << metrics_json;
        }
        return kExitOk;
    }
    if (!aperture_board.empty() && (inspect_gerber_path.empty() || !gerber_html.empty() ||
                                    !report.empty() || fab_profile)) {
        err << "error: use --inspect-gerber DIR --check-apertures BOARD.kicad_pcb alone\n";
        return kExitUsage;
    }
    if ((!gerber_audit.empty() && gerber_html.empty()) ||
        (!gerber_html.empty() && (inspect_gerber_path.empty() || !report.empty() || fab_profile ||
                                  fs::path(gerber_html).extension() != ".html"))) {
        err << "error: use --inspect-gerber PATH --inspect-gerber-html FILE.html [--gerber-audit FILE.json] alone\n";
        return kExitUsage;
    }
    if (!inspect_gerber_path.empty()) {
        if (!output.empty()) {
            err << "error: --inspect-gerber is read-only and cannot be used with --output "
                   "(use --report FILE or omit it for stdout)\n";
            return kExitUsage;
        }
        if (!input.empty() || !pcb_in.empty() || !inspect_diff_pair_name.empty() || !match_lengths_file.empty() ||
            native.active() || audit_board_flag || place_mode != PlacementMode::Off || !reuse_file.empty() ||
            !dc_cases_file.empty() || !cross_format_report.empty()) {
            err << "error: --inspect-gerber cannot be combined with other board modes\n";
            return kExitUsage;
        }
        fs::path gp(inspect_gerber_path);
        if (!report.empty() && same_file(report, gp)) {
            err << "error: --report must not be the input path\n";
            return kExitUsage;
        }
        GerberReadResult gres;
        try {
            if (!aperture_board.empty()) {
                const auto check = detail::check_apertures(aperture_board, gp);
                out << check.json << '\n';
                if (!out) return kExitError;
                if (check.different) return kExitDrcFailed;
                return check.unknown ? kExitPartial : kExitOk;
            }
            if (!gerber_html.empty()) {
                const auto view = inspect_gerber_html(gp, gerber_audit);
                if (!check_no_path_alias(gerber_html, "--inspect-gerber-html", view.inputs, err)) return kExitUsage;
                if (!write_output(gerber_html, view.html, view.inputs, "Gerber HTML"))
                    return fail("output.write", gerber_html, "Cannot write the Gerber view.");
                out << (view.partial ? "Partial Gerber view: " : "Gerber view: ") << gerber_html << '\n';
                return view.partial ? kExitError : kExitOk;
            }
            if (fs::is_directory(gp)) {
                gres = read_gerber_directory(gp.string());
            } else if (fs::is_regular_file(gp)) {
                const fs::path parent = gp.parent_path().empty() ? fs::path(".") : gp.parent_path();
                gres = read_gerber_directory(parent.string(), gp.filename().string());
            } else {
                throw std::invalid_argument("input.geometry: Gerber path not found: " + inspect_gerber_path);
            }
        } catch (const std::exception& e) {
            err << "error: " << e.what() << "\n";
            return fail("input.geometry", inspect_gerber_path, e.what());
        }
        if (fab_profile) {
            const auto mismatch = detail::gerber_profile_layer_mismatch(gres, *fab_profile);
            if (!mismatch.empty()) {
                err << "error: " << mismatch << "\n";
                return fail("dru.fab_profile_layer_mismatch", inspect_gerber_path, mismatch);
            }
        }
        const std::string json = fab_profile ? gerber_inspect_json(gres, *fab_profile) : gerber_inspect_json(gres);
        if (!report.empty()) {
            std::error_code ec;
            fs::path rep_path(report);
            fs::path tmp;
            std::FILE* f = nullptr;
            for (int attempt = 0; attempt < 16 && !f; ++attempt) {
                tmp = rep_path;
                tmp += ".kr-tmp-" + random_tag();
                if (same_file(tmp, gp)) continue;
                f = open_exclusive(tmp);
            }
            if (!f) {
                err << "error: cannot create a temporary file next to '" << report << "'\n";
                return kExitError;
            }
            bool ok = std::fwrite(json.data(), 1, json.size(), f) == json.size();
            ok = (std::fclose(f) == 0) && ok;
            if (!ok) {
                err << "error: write failed for '" << tmp.string() << "'\n";
                fs::remove(tmp, ec);
                return kExitError;
            }
            fs::rename(tmp, rep_path, ec);
            if (ec) {
                err << "error: cannot move '" << tmp.string() << "' to '" << report << "': " << ec.message()
                    << " (existing report left unchanged)\n";
                fs::remove(tmp, ec);
                return kExitError;
            }
            out << "inspected gerber " << gres.job.source_name << ": islands=" << gres.islands.size()
                << " holes=" << gres.holes.size() << " (report written to " << report << ")\n";
        } else {
            out << json << "\n";
        }
        return kExitOk;
    }
    if (!inspect_diff_pair_name.empty()) {
        if (input.empty()) {
            err << "error: --inspect-diff-pair requires --input <board.kicad_pcb>. See --help.\n";
            return kExitUsage;
        }
        if (!output.empty()) {
            err << "error: --inspect-diff-pair is read-only and cannot be used with --output "
                   "(use --report FILE or omit it for stdout)\n";
            return kExitUsage;
        }
        fs::path in_path(input);
        std::string in_ext = in_path.extension().string();
        for (auto& ch : in_ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (in_ext != ".kicad_pcb" && in_ext != ".hr") {
            err << "error: --inspect-diff-pair requires a .kicad_pcb input file\n";
            return kExitUsage;
        }
        if (!report.empty() && same_file(report, in_path)) {
            err << "error: --report must not be the input file\n";
            return kExitUsage;
        }
        DiffPairInspectReport rep;
        try {
            const auto pcb = read_board(input);
            const auto rules = load_kicad_design_rules(input);
            rep = inspect_diff_pair_by_name(pcb, inspect_diff_pair_name, &rules);
        } catch (const std::exception& e) {
            err << "error: " << e.what() << "\n";
            return fail(board_error, input, e.what());
        }
        const std::string json = format_diff_pair_report_json(rep);
        if (!report.empty()) {
            std::error_code ec;
            fs::path rep_path(report);
            fs::path tmp;
            std::FILE* f = nullptr;
            for (int attempt = 0; attempt < 16 && !f; ++attempt) {
                tmp = rep_path;
                tmp += ".kr-tmp-" + random_tag();
                if (same_file(tmp, in_path)) continue;
                f = open_exclusive(tmp);
            }
            if (!f) {
                err << "error: cannot create a temporary file next to '" << report << "'\n";
                return kExitError;
            }
            bool ok = std::fwrite(json.data(), 1, json.size(), f) == json.size();
            ok = (std::fclose(f) == 0) && ok;
            if (!ok) {
                err << "error: write failed for '" << tmp.string() << "'\n";
                fs::remove(tmp, ec);
                return kExitError;
            }
            fs::rename(tmp, rep_path, ec);
            if (ec) {
                err << "error: cannot move '" << tmp.string() << "' to '" << report << "': " << ec.message()
                    << " (existing report left unchanged)\n";
                fs::remove(tmp, ec);
                return kExitError;
            }
            out << "inspected pair " << rep.intent.name << ": overall=" << check_status_name(rep.overall_status)
                << " (report written to " << report << ")\n";
        } else {
            out << json;
        }
        return kExitOk;
    }
    if (!inspect_channel_spec.empty()) {
        if (input.empty()) {
            err << "error: --inspect-channel requires --input <board.kicad_pcb>\n\n" << kUsage;
            return kExitUsage;
        }
        const fs::path in_path(input);
        if (!native_extension(in_path)) {
            err << "error: --inspect-channel requires a .kicad_pcb input file\n";
            return kExitUsage;
        }
        std::vector<fs::path> protected_inputs = {in_path};
        if (!plan_file.empty()) protected_inputs.emplace_back(plan_file);
        else protected_inputs.emplace_back(inspect_channel_spec);
        if (!report.empty() && !check_no_path_alias(report, "--report", protected_inputs, err)) {
            return kExitUsage;
        }

        std::vector<DiffChannelSpec> selected;
        bool single_named = false;
        if (!plan_file.empty()) {
            std::string plan_text;
            try {
                plan_text = read_file(plan_file);
            } catch (const std::exception& e) {
                err << "error: cannot read --plan '" << plan_file << "': " << e.what() << "\n";
                return fail("input.read", plan_file, e.what());
            }
            const PlanParseResult pr = parse_routing_plan_json(plan_text);
            if (!pr.ok) {
                for (const auto& pe : pr.errors) {
                    err << "error: --plan '" << plan_file << "': " << pe.format() << "\n";
                }
                return kExitUsage;
            }
            if (inspect_channel_spec == "all" || inspect_channel_spec == "*") {
                selected = pr.plan.channels;
                if (selected.empty()) {
                    err << "error: --plan '" << plan_file << "' defines no channels\n";
                    return kExitUsage;
                }
            } else {
                single_named = true;
                for (const auto& ch : pr.plan.channels) {
                    if (ch.name == inspect_channel_spec) {
                        selected.push_back(ch);
                        break;
                    }
                }
                if (selected.empty()) {
                    err << "error: channel '" << inspect_channel_spec << "' not found in --plan '" << plan_file << "'\n";
                    return kExitUsage;
                }
            }
        } else {
            std::string ch_text;
            try {
                ch_text = read_file(inspect_channel_spec);
            } catch (const std::exception& e) {
                err << "error: cannot read channel file '" << inspect_channel_spec << "': " << e.what() << "\n";
                return fail("input.read", inspect_channel_spec, e.what());
            }
            std::vector<std::string> ch_errors;
            if (!parse_diff_channel_specs_json(ch_text, selected, ch_errors)) {
                for (const auto& ce : ch_errors) {
                    err << "error: --inspect-channel '" << inspect_channel_spec << "': " << ce << "\n";
                }
                return kExitUsage;
            }
            if (selected.empty()) {
                err << "error: --inspect-channel '" << inspect_channel_spec << "' defines no channels\n";
                return kExitUsage;
            }
            single_named = (selected.size() == 1);
        }

        std::vector<DiffChannelAuditReport> reps;
        try {
            const auto pcb = read_board(input);
            const auto rules = load_kicad_design_rules(input);
            reps = audit_diff_channels(pcb, selected, &rules);
        } catch (const std::exception& e) {
            err << "error: " << e.what() << "\n";
            return fail(board_error, input, e.what());
        }

        const std::string json = single_named ? format_diff_channel_report_json(reps.front())
                                              : format_diff_channels_json(reps);
        if (!report.empty()) {
            if (!write_output(report, json, protected_inputs, "channel report")) {
                return fail("output.write", report, "Cannot write the channel report.");
            }
            if (single_named) {
                out << "inspected channel " << reps.front().channel_name << ": overall="
                    << check_status_name(reps.front().overall_status) << " (report written to " << report << ")\n";
            } else {
                out << "inspected " << reps.size() << " channel(s) (report written to " << report << ")\n";
            }
        } else {
            out << json;
        }
        return kExitOk;
    }
    if (!check_ses_target.empty()) {
        const auto target_opt = parse_ses_import_target(check_ses_target);
        if (!target_opt) {
            err << "error: --check-ses-target must be 'altium' or 'allegro' (got '" << check_ses_target << "')\n";
            return kExitUsage;
        }
        if (input.empty()) {
            err << "error: --check-ses-target requires --input <session.ses>\n";
            return kExitUsage;
        }
        if (!output.empty() || !pcb_in.empty() || !pcb_out.empty() || !cross_format_report.empty() ||
            !input_supplement.empty() || !truth_manifest.empty() || !inspect_gerber_path.empty() ||
            !inspect_diff_pair_name.empty() || !match_lengths_file.empty() || native.active() ||
            audit_board_flag || place_mode != PlacementMode::Off || !reuse_file.empty() ||
            !dc_cases_file.empty() || autoroute || !plan_file.empty()) {
            err << "error: --check-ses-target is read-only; use it with --input <session.ses> and optional --report <file>\n";
            return kExitUsage;
        }
        const std::vector<fs::path> ses_protected = {fs::path(input)};
        if (!report.empty() && report != "-") {
            if (!check_no_path_alias(report, "--report", ses_protected, err)) return kExitUsage;
        }
        SesImportCompatReport compat_rep;
        try {
            compat_rep = check_ses_import_compat_file(input, *target_opt);
        } catch (const std::exception& e) {
            err << "error: " << e.what() << "\n";
            return fail("input.read", input, e.what());
        }
        const std::string compat_json = format_ses_import_compat_json(compat_rep);
        if (report.empty() || report == "-") {
            out << compat_json;
        } else if (!write_atomic_bytes(fs::path(report), compat_json, ses_protected, "session compatibility report",
                                       err)) {
            return kExitError;
        }
        if (!compat_rep.compatible) {
            for (const auto& iss : compat_rep.issues) {
                err << ses_import_code_name(iss.code) << " [" << ses_import_disposition_label(iss.disposition)
                    << "] (" << iss.feature << ", " << iss.location << "): " << iss.message << "\n";
            }
            return kExitDrcFailed;
        }
        return kExitOk;
    }
    if (cross_format_report.empty() && (!input_supplement.empty() || !truth_manifest.empty())) {
        err << "error: --input-supplement and --truth-manifest require --cross-format-report\n";
        return kExitUsage;
    }
    if (!cross_format_report.empty()) {
        if (input.empty()) {
            err << "error: --cross-format-report requires --input <board>\n";
            return kExitUsage;
        }
        std::vector<fs::path> cf_protected = {fs::path(input)};
        if (!input_supplement.empty()) cf_protected.emplace_back(input_supplement);
        if (!truth_manifest.empty()) cf_protected.emplace_back(truth_manifest);
        if (!output.empty()) {
            if (lower_extension(fs::path(output)) != ".ses") {
                err << "error: --output must end in .ses (refusing to write '" << output << "')\n";
                return kExitUsage;
            }
            if (!check_no_path_alias(output, "--output", cf_protected, err)) return kExitUsage;
        }
        if (cross_format_report != "-") {
            if (!check_no_path_alias(cross_format_report, "--cross-format-report", cf_protected, err))
                return kExitUsage;
            if (!output.empty() && same_file(fs::path(cross_format_report), fs::path(output))) {
                err << "error: --cross-format-report must not alias --output\n";
                return kExitUsage;
            }
        }
        CrossFormatLoadOptions cf_opts;
        cf_opts.supplement_path = input_supplement;
        cf_opts.expected_truth_path = truth_manifest;
        CrossFormatRunReport cf_rep;
        try {
            if (native_extension(fs::path(input)) && !load_companion_dru_text(input).empty()) {
                RuleJob rule_job;
                rule_job.stages = {RuleStage::Routing};
                check_custom_rules(input, read_kicad_pcb_file(input), rule_job);
            }
            cf_rep = run_cross_format_pipeline(fs::path(input), cf_opts, opt);
        } catch (const std::exception& e) {
            err << "error: " << e.what() << "\n";
            return fail("input.invalid", input, e.what());
        }
        const std::string cf_json = format_cross_format_report_json(cf_rep);
        if (cross_format_report == "-") {
            out << cf_json;
        } else if (!write_atomic_bytes(fs::path(cross_format_report), cf_json, cf_protected, "cross-format report",
                                       err)) {
            return kExitError;
        }
        if (!output.empty()) {
            if (!cf_rep.routed || !cf_rep.facts.ses_eligibility.allowed) {
                const auto& refusal = cf_rep.facts.ses_eligibility;
                err << "error: " << refusal.refusal_code << ": " << refusal.reason;
                if (!refusal.refusal_code.empty()) err << " " << help_url(refusal.refusal_code);
                err << "\n";
                return kExitError;
            }
            if (!cf_rep.ses_roundtrip.passed) {
                err << "error: SES round-trip verification failed for '" << input << "'\n";
                if (!cf_rep.ses_roundtrip.refusal_code.empty()) print_help_link(err, cf_rep.ses_roundtrip.refusal_code);
                return kExitDrcFailed;
            }
            if (!write_atomic_bytes(fs::path(output), cf_rep.ses_text, cf_protected, "session output", err)) {
                return kExitError;
            }
        }
        if (cf_rep.truth_comparison && !cf_rep.truth_comparison->passed) return kExitDrcFailed;
        if (cf_rep.routed) {
            if (cf_rep.verify_violations > 0 || !cf_rep.preserved_copper_ok || !cf_rep.all_nets_connected)
                return kExitDrcFailed;
            if (cf_rep.ses_roundtrip.attempted && !cf_rep.ses_roundtrip.passed) return kExitDrcFailed;
            if (cf_rep.connections_routed < cf_rep.connections) return kExitPartial;
        }
        return kExitOk;
    }

    const int sch_modes = (!sch_create.empty() ? 1 : 0) + (!sch_edit.empty() ? 1 : 0) +
                          (!sch_sync.empty() ? 1 : 0);
    if (sch_modes > 1) {
        err << "error: specify only one of --sch-create, --sch-edit, or --sch-sync\n";
        return kExitUsage;
    }
    if (sch_modes == 0 && (!sch_in.empty() || !sch_out.empty())) {
        err << "error: --sch-in and --sch-out require --sch-create, --sch-edit, or --sch-sync\n";
        return kExitUsage;
    }
    const auto check_symbol_report = [&](const fs::path& root) {
        if (report.empty()) return;
        for (const auto& file : {root, fs::path(root).replace_extension(".kicad_pro"),
                                 root.parent_path() / "sym-lib-table", root.parent_path() / "HyperRoute.kicad_sym"}) {
            if (same_file(file, report) || same_output_name(file, report))
                throw std::invalid_argument("Choose a report file outside the schematic outputs.");
        }
    };
    if (!sch_create.empty()) {
        if (sch_out.empty()) {
            err << "error: --sch-create requires --sch-out <dir>\n";
            return kExitUsage;
        }
        try {
            std::ifstream is(sch_create, std::ios::binary);
            if (!is) {
                err << "error: cannot open schematic specification: " << sch_create << "\n";
                return kExitError;
            }
            std::ostringstream ss;
            ss << is.rdbuf();
            is.close();
            const SchematicProjectSpec spec = parse_schematic_spec_json(ss.str());
            const auto files = generate_schematic_project(spec);
            if (spec.register_symbol_library) check_symbol_report(fs::path(sch_out) / files.front().relative_path);
            write_schematic_project_files(sch_out, files, spec.register_symbol_library);
            const std::string json = schematic_create_report_json(spec.project_name, files);
            if (!report.empty()) {
                if (!write_atomic_bytes(fs::path(report), json, {fs::path(sch_create)},
                                        "schematic create report", err)) {
                    return kExitError;
                }
            } else {
                out << json;
            }
            return kExitOk;
        } catch (const std::exception& e) {
            err << "error: --sch-create: " << e.what() << "\n";
            return kExitError;
        }
    }
    if (!sch_edit.empty()) {
        if (sch_in.empty()) {
            err << "error: --sch-edit requires --sch-in <root.kicad_sch>\n";
            return kExitUsage;
        }
        try {
            std::ifstream is(sch_edit, std::ios::binary);
            if (!is) {
                err << "error: cannot open schematic edit file: " << sch_edit << "\n";
                return kExitError;
            }
            std::ostringstream ss;
            ss << is.rdbuf();
            is.close();
            const SchematicEditBatch batch = parse_schematic_edit_json(ss.str());
            if (batch.register_symbol_library) {
                const fs::path out_path(sch_out);
                check_symbol_report(sch_out.empty() ? fs::path(sch_in) :
                    (out_path.extension() == ".kicad_sch" ? out_path : out_path / fs::path(sch_in).filename()));
            }
            const auto results = apply_schematic_project_edits(sch_in, batch, sch_out);
            const std::string json = schematic_edit_report_json(results);
            if (!report.empty()) {
                if (!write_atomic_bytes(fs::path(report), json,
                                        {fs::path(sch_in), fs::path(sch_edit)},
                                        "schematic edit report", err)) {
                    return kExitError;
                }
            } else {
                out << json;
            }
            return kExitOk;
        } catch (const std::exception& e) {
            err << "error: --sch-edit: " << e.what() << "\n";
            return kExitError;
        }
    }
    if (!sch_sync.empty()) {
        if (sch_in.empty() || pcb_in.empty()) {
            err << "error: --sch-sync requires --sch-in <root.kicad_sch> and --pcb-in <board.kicad_pcb>\n";
            return kExitUsage;
        }
        if (sch_sync == "forward" && pcb_out.empty()) {
            err << "error: --sch-sync forward requires --pcb-out <synced.kicad_pcb>\n";
            return kExitUsage;
        }
        try {
            const KiCadPcb pcb = read_kicad_pcb_file(pcb_in);
            BoardSyncReport sync_rep;
            if (sch_sync == "forward") {
                const ExtractedSchematicNetlist nl = extract_schematic_netlist_file(sch_in);
                sync_rep = sync_schematic_to_pcb(nl, pcb);
                if (!write_atomic_bytes(fs::path(pcb_out), sync_rep.updated_pcb_text,
                                        {fs::path(sch_in)}, "synced board", err)) {
                    return kExitError;
                }
            } else {
                sync_rep = sync_pcb_to_schematic(pcb, sch_in, sch_out);
            }
            const std::string json = board_sync_report_json(sync_rep);
            if (!report.empty()) {
                if (!write_atomic_bytes(fs::path(report), json,
                                        {fs::path(sch_in), fs::path(pcb_in)},
                                        "board sync report", err)) {
                    return kExitError;
                }
            } else {
                out << json;
            }
            return kExitOk;
        } catch (const std::exception& e) {
            err << "error: --sch-sync: " << e.what() << "\n";
            return kExitError;
        }
    }

    if (match_lengths_file.empty() && (time_matching || !length_group_args.empty() || !length_report.empty())) {
        err << "error: --time-matching, --length-group, and --length-report require --match-lengths <file.kicad_pcb>\n";
        return kExitUsage;
    }
    if (!match_lengths_file.empty()) {
        fs::path in_path(match_lengths_file);
        std::string in_ext = in_path.extension().string();
        for (auto& ch : in_ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (in_ext != ".kicad_pcb" && in_ext != ".hr") {
            err << "error: --match-lengths requires a .kicad_pcb input file\n";
            return kExitUsage;
        }
        const std::string effective_report = !length_report.empty() ? length_report : report;
        if (!output.empty()) {
            fs::path out_path(output);
            std::string out_ext = out_path.extension().string();
            for (auto& ch : out_ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (out_ext != ".kicad_pcb" && out_ext != ".hr") {
                err << "error: with --match-lengths, --output must end in .kicad_pcb\n";
                return kExitUsage;
            }
            if (same_file(in_path, out_path)) {
                err << "error: output would overwrite the input file\n";
                return kExitUsage;
            }
            if (!effective_report.empty() && same_file(effective_report, out_path)) {
                err << "error: --length-report must not be the output file\n";
                return kExitUsage;
            }
        }
        if (!effective_report.empty() && !check_no_path_alias(effective_report, "--length-report", report_paths(), err))
            return kExitUsage;

        LengthMatchOptions lm_opts;
        lm_opts.mode = time_matching ? LengthMatchMode::Time : LengthMatchMode::Length;
        if (!xsignals_cfg.empty()) lm_opts.xsignal_config = xsignals_cfg;
        for (const auto& spec_arg : length_group_args) {
            if (!spec_arg.empty() && spec_arg[0] == '@') {
                std::ifstream jf(fs::path(spec_arg.substr(1)), std::ios::binary);
                if (!jf) {
                    err << "error: --length-group: cannot read '" << spec_arg.substr(1) << "'\n";
                    return kExitUsage;
                }
                const std::string jtext((std::istreambuf_iterator<char>(jf)), {});
                std::vector<LengthMatchGroupSpec> parsed;
                std::string perr;
                if (!parse_length_groups_json(jtext, parsed, &perr)) {
                    err << "error: --length-group: " << perr << "\n";
                    return kExitUsage;
                }
                for (auto& g : parsed) lm_opts.groups.push_back(std::move(g));
            } else {
                LengthMatchGroupSpec g;
                std::string perr;
                if (!parse_length_group_spec(spec_arg, g, &perr)) {
                    err << "error: --length-group: " << perr << "\n";
                    return kExitUsage;
                }
                lm_opts.groups.push_back(std::move(g));
            }
        }

        LengthMatchResult lm_res;
        try {
            const auto lm_board = read_board(match_lengths_file);
            print_outline_warnings(lm_board, err);
            lm_res = match_board_lengths_with_project(lm_board, match_lengths_file, lm_opts);
        } catch (const std::exception& e) {
            err << "error: " << e.what() << "\n";
            return fail(board_error, match_lengths_file, e.what());
        }

        auto write_atomic = [&](const fs::path& dst, const std::string& content, const char* label) -> bool {
            std::error_code wec;
            fs::path tmp;
            std::FILE* f = nullptr;
            for (int attempt = 0; attempt < 16 && !f; ++attempt) {
                tmp = dst;
                tmp += ".kr-tmp-" + random_tag();
                if (same_file(tmp, in_path)) continue;
                f = open_exclusive(tmp);
            }
            if (!f) {
                err << "error: cannot create a temporary file next to '" << dst.string() << "'\n";
                return false;
            }
            bool ok = std::fwrite(content.data(), 1, content.size(), f) == content.size();
            ok = (std::fclose(f) == 0) && ok;
            if (!ok) {
                err << "error: write failed for '" << tmp.string() << "'\n";
                fs::remove(tmp, wec);
                return false;
            }
            fs::rename(tmp, dst, wec);
            if (wec) {
                err << "error: cannot move '" << tmp.string() << "' to '" << dst.string() << "': " << wec.message()
                    << " (existing " << label << " left unchanged)\n";
                fs::remove(tmp, wec);
                return false;
            }
            return true;
        };

        if (!output.empty() && lm_res.ok) {
            if (!write_atomic_bytes(output, lm_res.tuned_pcb_text, {in_path}, "output", err))
                return fail("output.write", output, "Cannot write the board.");
            if (!report.empty()) status.completed.push_back(output);
        }
        const std::string json = format_length_match_report_json(lm_res);
        if (!effective_report.empty()) {
            if (!write_atomic(fs::path(effective_report), json, "report")) {
                if (effective_report == report) return kExitError;
                return fail("output.write", effective_report, "Cannot write the length report.");
            }
            if (effective_report != report) status.completed.push_back(effective_report);
            out << "matched " << lm_res.groups.size() << " group(s): all_matched="
                << (lm_res.all_matched ? "true" : "false") << ", modified="
                << (lm_res.modified ? "true" : "false") << " (report written to " << effective_report << ")\n";
        } else {
            out << json;
        }
        if (!lm_res.ok) return fail("operation.failed", match_lengths_file, "Length matching failed.");
        return kExitOk;
    }

    auto aliases_any_list_input = [&](const fs::path& p) -> bool {
        for (const auto& lf : list_file_inputs) {
            if (!lf.empty() && same_file(p, lf)) return true;
        }
        return false;
    };

    // Item 186: validate --verify-against-input, --eco-in, and --no-verify-against-input.
    if (no_verify_against_input && (!verify_against_input.empty() || !eco_in_file.empty())) {
        err << "error: --no-verify-against-input cannot be combined with --verify-against-input or --eco-in\n";
        return kExitUsage;
    }
    if (!verify_against_input.empty() && !native_extension(fs::path(verify_against_input))) {
        err << "error: --verify-against-input requires a .kicad_pcb file\n";
        return kExitUsage;
    }
    auto load_referee_options = [&](InputRefereeOptions& ref_opt, int& out_rc) -> bool {
        ref_opt = InputRefereeOptions{};
        if (eco_in_file.empty()) return true;
        std::string eco_text;
        try {
            eco_text = read_file(eco_in_file);
        } catch (const std::exception& e) {
            err << "error: --eco-in '" << eco_in_file << "': " << e.what() << "\n";
            out_rc = fail("input.read", eco_in_file, e.what());
            return false;
        }
        try {
            ref_opt.eco = parse_eco_swap_json(eco_text);
        } catch (const std::exception& e) {
            err << "error: --eco-in '" << eco_in_file << "': " << e.what() << "\n";
            out_rc = kExitUsage;
            return false;
        }
        return true;
    };
    auto check_writeback_referee = [&](const std::string& ref_path, std::string_view cand_bytes,
                                       int& out_rc, bool allow_extra_zones = false) -> bool {
        InputRefereeOptions ref_opt;
        if (!load_referee_options(ref_opt, out_rc)) return false;
        ref_opt.zone_options.allow_extra_zones = allow_extra_zones;
        std::string ref_bytes;
        try {
            ref_bytes = read_file(ref_path);
            if (ref_bytes.starts_with(hr_magic)) ref_bytes = read_hr_bytes(ref_bytes).raw_text;
        } catch (const std::exception& e) {
            err << "error: reference board '" << ref_path << "': " << e.what() << "\n";
            out_rc = fail("input.read", ref_path, e.what());
            return false;
        }
        InputRefereeReport rep;
        try {
            rep = verify_board_text_against_input_text(ref_bytes, cand_bytes, ref_opt);
        } catch (const std::exception& e) {
            err << "error: input board referee failed: " << e.what() << "\n";
            out_rc = fail("input.invalid", ref_path, e.what());
            return false;
        }
        if (!rep.passed) {
            for (const auto& v : rep.violations) {
                err << v.code << ": " << v.object << ": " << v.detail << " " << help_url(v.code) << "\n";
            }
            err << "error: input board referee refused write-back to '" << pcb_out << "' ("
                << rep.violations.size() << " violation(s))\n";
            out_rc = fail("verify.input", pcb_out, "Candidate board failed input integrity check.");
            return false;
        }
        return true;
    };

    if (!check_floorplan_file.empty()) {
        if (!native_extension(fs::path(pcb_in))) {
            err << "error: --check-floorplan requires --pcb-in <board.kicad_pcb>\n";
            return kExitUsage;
        }
        const std::vector<fs::path> protected_inputs = {
            fs::path(pcb_in), fs::path(pcb_in).replace_extension(".kicad_pro"),
            fs::path(pcb_in).replace_extension(".kicad_dru"), fs::path(check_floorplan_file)};
#ifdef _WIN32
        if (report.ends_with('.') || report.ends_with(' ')) {
            err << "error: --report must not end with a period or space on Windows\n";
            return kExitUsage;
        }
#endif
        if (!check_no_path_alias(report, "--report", protected_inputs, err)) return kExitUsage;
        FloorplanSpec floorplan;
        std::string text, problem;
        try {
            text = read_file(check_floorplan_file);
        } catch (const std::exception& e) {
            err << "error: --check-floorplan '" << detail::single_line(check_floorplan_file) << "': " << e.what() << "\n";
            return fail("input.read", check_floorplan_file, e.what());
        }
        if (!parse_floorplan_json(text, floorplan, &problem)) {
            err << "error: --check-floorplan '" << detail::single_line(check_floorplan_file) << "': " << problem << "\n";
            report_failure("input.invalid", check_floorplan_file, problem);
            return kExitUsage;
        }
        FloorplanRuleReport result;
        std::optional<PlacementRuleAreaReport> ra_report;
        try {
            const KiCadPcb board = read_board(pcb_in);
            const KiCadDesignRules rules = load_kicad_design_rules(pcb_in);
            result = check_floorplan_rules(board, floorplan, &rules);
            if (rule_areas_mode != RuleAreasMode::Off) {
                auto evaluated = evaluate_placement_rule_areas(
                    extract_placement_board(board), &floorplan, rule_areas_mode);
                if (!evaluated.empty()) ra_report = std::move(evaluated);
            }
        } catch (const std::exception& e) {
            err << "error: --pcb-in '" << detail::single_line(pcb_in) << "': " << e.what() << "\n";
            return fail(board_error, pcb_in, e.what());
        }
        std::string json = "{\"schema_version\": 1, \"floorplan_rules\": " + result.to_json();
        if (ra_report) json += ", \"rule_areas\": " + ra_report->to_json();
        json += "}\n";
        if (report.empty()) out << json;
        else if (!write_atomic_bytes(report, json, protected_inputs, "report", err)) return kExitError;
        err << floorplan_rule_messages(result);
        if (ra_report) err << placement_rule_area_messages(*ra_report);
        if (result.hard_rule_broken()) return kExitDrcFailed;
        return result.ok() ? kExitOk : kExitPartial;
    }

    const bool pre_audit_or_mutate = audit_board_flag || !audit_json_path.empty() ||
                                     !report_html_path.empty() || add_teardrops || repair_hygiene;
    const bool pre_place_active = reuse || place_mode != PlacementMode::Off || !floorplan_file.empty();
    if (!verify_against_input.empty() && input.empty() && output.empty() && pcb_out.empty() &&
        !pre_audit_or_mutate && !pre_place_active && save_plan_file.empty()) {
        if (pcb_in.empty() || !native_extension(fs::path(pcb_in))) {
            err << "error: standalone --verify-against-input requires --pcb-in <board.kicad_pcb>\n";
            return kExitUsage;
        }
        if (!plan_file.empty() || autoroute) {
            err << "error: standalone --verify-against-input cannot be combined with --autoroute or --plan\n";
            return kExitUsage;
        }
        std::vector<fs::path> ref_protected = {
            fs::path(pcb_in),
            fs::path(pcb_in).replace_extension(".kicad_pro"),
            fs::path(pcb_in).replace_extension(".kicad_dru"),
            fs::path(verify_against_input),
            fs::path(verify_against_input).replace_extension(".kicad_pro"),
            fs::path(verify_against_input).replace_extension(".kicad_dru"),
        };
        if (!eco_in_file.empty()) ref_protected.emplace_back(eco_in_file);
        if (!report.empty()) {
#ifdef _WIN32
            if (report.ends_with('.') || report.ends_with(' ')) {
                err << "error: --report must not end with a period or space on Windows\n";
                return kExitUsage;
            }
#endif
            if (!check_no_path_alias(report, "--report", ref_protected, err)) return kExitUsage;
        }
        InputRefereeOptions ref_opt;
        int opt_rc = kExitOk;
        if (!load_referee_options(ref_opt, opt_rc)) return opt_rc;
        std::string ref_bytes, cand_bytes;
        try {
            ref_bytes = read_file(verify_against_input);
            if (ref_bytes.starts_with(hr_magic)) ref_bytes = read_hr_bytes(ref_bytes).raw_text;
        } catch (const std::exception& e) {
            err << "error: --verify-against-input '" << verify_against_input << "': " << e.what() << "\n";
            return fail("input.read", verify_against_input, e.what());
        }
        try {
            cand_bytes = read_primary(pcb_in);
            if (cand_bytes.starts_with(hr_magic)) cand_bytes = read_hr_bytes(cand_bytes).raw_text;
        } catch (const std::exception& e) {
            err << "error: --pcb-in '" << pcb_in << "': " << e.what() << "\n";
            return fail("input.read", pcb_in, e.what());
        }
        InputRefereeReport rep;
        try {
            rep = verify_board_text_against_input_text(ref_bytes, cand_bytes, ref_opt);
        } catch (const std::exception& e) {
            err << "error: input board referee failed: " << e.what() << "\n";
            return fail("input.invalid", pcb_in, e.what());
        }
        const std::string json_bytes = rep.to_json();
        if (report.empty()) {
            out << json_bytes;
        } else if (!write_atomic_bytes(report, json_bytes, ref_protected, "report", err)) {
            return kExitError;
        }
        if (!rep.passed) {
            for (const auto& v : rep.violations) {
                err << v.code << ": " << v.object << ": " << v.detail << " " << help_url(v.code) << "\n";
            }
            return kExitDrcFailed;
        }
        return kExitOk;
    }

    // Item 49: closed-loop place-route-solve-verify mode (--place, --floorplan, --place-rounds, --place-report).
    if (!reuse && !preview_only && !floorplan_file.empty()) {
        if (place_set && place_mode == PlacementMode::Off) {
            err << "error: --floorplan cannot be combined with --place off\n";
            return kExitUsage;
        }
        if (!place_set) {
            place_mode = PlacementMode::Missing;
        }
    }
    const bool place_active = reuse || place_mode != PlacementMode::Off;
    if ((place_closure || decap_hold || decap_standoff) &&
        (!place_active || reuse || placer_gpu || !layout_templates_file.empty())) {
        err << "error: closure and pin distances need CPU placement without reuse or layout templates\n";
        return kExitUsage;
    }
    if ((!closure_prior.empty() && !place_closure) ||
        (place_closure && (place_only || (place_rounds_set && place_rounds != 1) || opt.time_limit_s > 0))) {
        err << "error: --closure-prior needs --place-closure with one routing round and no time limit\n";
        return kExitUsage;
    }
    if (decap_standoff && (!decap_hold || *decap_standoff > *decap_hold)) {
        err << "error: --decap-standoff-mm needs an equal or larger --decap-hold-mm\n";
        return kExitUsage;
    }
    if (net_weight_trial && !place_only) {
        err << "error: weight trials require --place-only\n";
        return kExitUsage;
    }
    if (place_pins_set && (!place_active || reuse)) {
        err << "error: Pin placement options require --place missing|all or --floorplan without --reuse-layout.\n";
        return kExitUsage;
    }
    if (!place_active &&
        (!place_report_path.empty() || place_rounds_set || place_only || place_weights_set || place_seed_set ||
         place_decoupling_set || place_designators_set || place_gap_um || place_grid_um ||
         fast_legalize || (rule_areas_set && !preview_only))) {
        err << "error: --place-rounds, --place-report, --place-only, --place-weights, --place-decoupling, "
               "--place-designators, --place-seed, --place-gap-um, --place-grid-um, --placer-fast-legalize, and --rule-areas "
               "require --place missing|all or --floorplan\n";
        return kExitUsage;
    }
    if (!bypass_loops_file.empty() && (!place_active || place_only)) {
        err << "error: --bypass-loops requires --place missing|all or --floorplan, without --place-only\n";
        return kExitUsage;
    }
    if (!layout_templates_file.empty() && (!place_active || reuse)) {
        err << "error: --layout-templates requires --place missing|all or --floorplan, without --reuse-layout\n";
        return kExitUsage;
    }
    const auto print_bypass_trials = [&](const std::vector<BypassTrial>& trials) {
        for (const auto& t : trials)
            err << "bypass loop " << detail::single_line(t.loop) << ": " << bypass_outcome_name(t.outcome)
                << (t.reason.empty() ? "" : ". ") << t.reason << "\n";
    };
    const auto print_floorplan_rules = [&](const FloorplanRuleReport& rules) {
        if (!rules.rules.empty()) err << floorplan_rule_messages(rules);
    };
    if (place_active || preview_only) {
        if (pcb_in.empty()) {
            const char* mode_flag = reuse ? "--reuse-layout"
                                          : (!place_active && !floorplan_out.empty()) ? "--floorplan-out"
                                          : (!place_active && !floorplan_svg.empty()) ? "--floorplan-svg"
                                                                                      : "--place";
            err << "error: " << mode_flag << " requires --pcb-in <board.kicad_pcb>\n";
            return kExitUsage;
        }
        if (!output.empty()) {
            err << "error: --place mode uses --pcb-out (not --output)\n";
            return kExitUsage;
        }
        const fs::path pcb_in_path(pcb_in);
        if (!native_extension(pcb_in_path)) {
            err << "error: --pcb-in must end in .kicad_pcb for " << (reuse ? "--reuse-layout" : "--place") << "\n";
            return kExitUsage;
        }
        if (!pcb_out.empty() && !native_extension(fs::path(pcb_out))) {
            err << "error: --pcb-out must end in .kicad_pcb (refusing to write '" << pcb_out << "')\n";
            return kExitUsage;
        }
        fs::path cpro = pcb_in_path;
        cpro.replace_extension(".kicad_pro");
        fs::path cdru = pcb_in_path;
        cdru.replace_extension(".kicad_dru");
        std::vector<fs::path> protected_inputs = {pcb_in_path, cpro, cdru};
        if (reuse) {
#ifdef _WIN32
            if (place_report_path.ends_with('.') || place_report_path.ends_with(' ')) {
                err << "error: --place-report must not end with a period or space on Windows\n";
                return kExitUsage;
            }
#endif
            protected_inputs.emplace_back(reuse_file);
            protected_inputs.push_back(fs::path(reuse_file).replace_extension(".kicad_pro"));
            protected_inputs.push_back(fs::path(reuse_file).replace_extension(".kicad_dru"));
        }
        if (!closure_prior.empty()) protected_inputs.emplace_back(closure_prior);
        if (!floorplan_file.empty()) protected_inputs.emplace_back(floorplan_file);
        if (!bypass_loops_file.empty()) protected_inputs.emplace_back(bypass_loops_file);
        if (!layout_templates_file.empty()) protected_inputs.emplace_back(layout_templates_file);
        if (!currents_file.empty()) protected_inputs.emplace_back(currents_file);
        if (!plan_file.empty()) protected_inputs.emplace_back(plan_file);
        if (!opt.initial_session.empty()) protected_inputs.emplace_back(opt.initial_session);
        if (!input.empty()) protected_inputs.emplace_back(input);
        for (const auto& lf : list_file_inputs) protected_inputs.push_back(lf);

        if (!floorplan_svg.empty()) {
            if (!check_no_path_alias(floorplan_svg, "--floorplan-svg", protected_inputs, err)) return kExitUsage;
            for (const auto* path : {&pcb_out, &place_report_path, &report, &floorplan_out}) {
#ifdef _WIN32
                if (path->ends_with('.') || path->ends_with(' ')) {
                    err << "error: output paths must not end with a period or space on Windows\n";
                    return kExitUsage;
                }
#endif
                if (!path->empty() && (same_file(floorplan_svg, *path) || same_output_name(floorplan_svg, *path))) {
                    err << "error: --floorplan-svg must not alias another output\n";
                    return kExitUsage;
                }
            }
        }
        if (!floorplan_out.empty()) {
#ifdef _WIN32
            if (floorplan_out.ends_with('.') || floorplan_out.ends_with(' ')) {
                err << "error: --floorplan-out must not end with a period or space on Windows\n";
                return kExitUsage;
            }
#endif
            if (!check_no_path_alias(floorplan_out, "--floorplan-out", protected_inputs, err)) return kExitUsage;
            for (const auto* path : {&pcb_out, &place_report_path, &report, &floorplan_svg}) {
#ifdef _WIN32
                if (path->ends_with('.') || path->ends_with(' ')) {
                    err << "error: output paths must not end with a period or space on Windows\n";
                    return kExitUsage;
                }
#endif
                if (!path->empty() && (same_file(floorplan_out, *path) || same_output_name(floorplan_out, *path))) {
                    err << "error: --floorplan-out must not alias another output\n";
                    return kExitUsage;
                }
            }
        }
        if (!check_no_path_alias(pcb_out, "--pcb-out", protected_inputs, err) ||
            !check_no_path_alias(place_report_path, "--place-report", protected_inputs, err) ||
            !check_no_path_alias(report, "--report", protected_inputs, err)) {
            return kExitUsage;
        }
        if (!pcb_out.empty() && !place_report_path.empty() &&
            (same_file(pcb_out, place_report_path) || (reuse && same_output_name(pcb_out, place_report_path)))) {
            err << "error: --place-report must not alias --pcb-out\n";
            return kExitUsage;
        }
        if (!pcb_out.empty() && !report.empty() && same_file(fs::path(pcb_out), fs::path(report))) {
            err << "error: --report must not alias --pcb-out\n";
            return kExitUsage;
        }
        if (!place_report_path.empty() && !report.empty() &&
            same_file(fs::path(place_report_path), fs::path(report))) {
            err << "error: --place-report and --report must not name the same file\n";
            return kExitUsage;
        }

        int cur_rc = kExitOk;
        if (!load_currents_json_into_options(currents_file, temp_rise_set, opt, err, cur_rc)) {
            return cur_rc;
        }

        FloorplanSpec fp_spec;
        if (!floorplan_file.empty()) {
            std::string fp_text;
            try {
                fp_text = read_file(floorplan_file);
            } catch (const std::exception& e) {
                err << "error: --floorplan '" << floorplan_file << "': " << e.what() << "\n";
                return fail("input.read", floorplan_file, e.what());
            }
            std::string fp_err;
            if (!parse_floorplan_json(fp_text, fp_spec, &fp_err)) {
                err << "error: --floorplan '" << detail::single_line(floorplan_file) << "': " << fp_err << "\n";
                report_failure("input.invalid", floorplan_file, fp_err);
                return kExitUsage;
            }
        }

        std::vector<DecouplingLoopSpec> bypass_loops;
        if (!bypass_loops_file.empty()) {
            std::string text;
            try {
                text = read_file(bypass_loops_file);
            } catch (const std::exception& e) {
                err << "error: --bypass-loops '" << bypass_loops_file << "': " << e.what() << "\n";
                return fail("input.read", bypass_loops_file, e.what());
            }
            std::vector<std::string> errors;
            if (!parse_decoupling_loops_json(text, bypass_loops, errors)) {
                for (const auto& e : errors)
                    err << "error: --bypass-loops '" << detail::single_line(bypass_loops_file) << "': " << e << "\n";
                report_failure("input.invalid", bypass_loops_file, errors.front());
                return kExitUsage;
            }
        }

        std::optional<std::vector<LayoutTemplate>> layout_templates;
        if (!layout_templates_file.empty()) {
            std::string text;
            try {
                text = read_file(layout_templates_file);
            } catch (const std::exception& e) {
                err << "error: --layout-templates '" << layout_templates_file << "': " << e.what() << "\n";
                return fail("input.read", layout_templates_file, e.what());
            }
            std::string message;
            if (!parse_layout_templates_json(text, layout_templates.emplace(), &message)) {
                err << "error: --layout-templates '" << detail::single_line(layout_templates_file) << "': " << message << "\n";
                fail("input.invalid", layout_templates_file, message);
                return kExitUsage;
            }
        }

        KiCadPcb pcb_doc;
        KiCadDesignRules design_rules;
        std::string placement_dru;
        try {
            pcb_doc = read_board(pcb_in);
            placement_dru = load_companion_dru_text(pcb_in);
            design_rules = load_kicad_design_rules(pcb_in);
        } catch (const std::exception& e) {
            err << "error: --pcb-in '" << pcb_in << "': " << e.what() << "\n";
            return fail(board_error, pcb_in, e.what());
        }
        print_outline_warnings(pcb_doc, err, true);

        if (reuse) {
            LayoutReuseResult result;
            try {
                result = reuse_layout(read_kicad_pcb_file(reuse_file), pcb_doc,
                                      reuse_variant.value_or(ReuseVariant::Keep), fp_spec, &design_rules);
            } catch (const std::exception& e) {
                err << "error: --reuse-layout '" << reuse_file << "': " << e.what() << "\n";
                return kExitError;
            }
            const auto delta = result.to_json();
            if (place_report_path.empty()) out << delta;
            else if (!write_atomic_bytes(place_report_path, delta, protected_inputs, "delta", err)) return kExitError;
            if (!result.ok()) {
                err << "error: " << result.error;
                for (const auto& ref : result.unplaced) err << " " << ref;
                err << "\n";
                return kExitError;
            }
            if (!pcb_out.empty() && !verify_against_input.empty()) {
                int ref_rc = kExitOk;
                if (!check_writeback_referee(verify_against_input, result.pcb_text, ref_rc)) return ref_rc;
            }
            if (!pcb_out.empty() && !write_atomic_bytes(pcb_out, result.pcb_text, protected_inputs, "output", err)) {
                return kExitError;
            }
            print_floorplan_rules(result.floorplan_rules);
            return result.floorplan_rules.hard_rule_broken() ? kExitDrcFailed : kExitOk;
        }

        PlaceRouteLoopOptions lopt;
        lopt.placement_mode = place_mode;
        lopt.rule_areas_mode = rule_areas_mode;
        lopt.max_rounds = place_rounds;
        lopt.gpu_placer = placer_gpu;
        lopt.threads = opt.threads;
        lopt.enable_region_inference = place_weights_inferred;
        lopt.net_weight_trial = net_weight_trial;
        lopt.region_infer_options = region_options;
        lopt.pin_classes = pin_classes;
        lopt.place_decoupling = place_decoupling;
        lopt.place_designators = place_designators;
        lopt.placer_options.seed = place_seed;
        if (!height_file.empty()) {
            try {
                const auto plan = parse_height_plan(read_file(height_file));
                lopt.placer_options.height_limits = std::make_shared<PartHeights>(
                    resolve_part_heights(pcb_doc, extract_placement_board(pcb_doc), plan));
            } catch (const std::exception& e) {
                err << "error: --place-heights: " << e.what() << "\n";
                return kExitUsage;
            }
        }
        lopt.placer_options.fast_legalize = fast_legalize;
        if (place_gap_um) {
            lopt.placer_options.courtyard_margin_um = *place_gap_um;
            lopt.placer_options.courtyard_margin_source = "option";
        }
        if (place_grid_um) {
            lopt.placer_options.placement_grid_um = *place_grid_um;
            lopt.placer_options.placement_grid_source = "option";
        }
        lopt.floorplan = std::move(fp_spec);
        lopt.design_rules = std::move(design_rules);
        lopt.raw_dru_text = std::move(placement_dru);
        lopt.net_currents = opt.net_currents;
        lopt.current_sizing_config.delta_t_c = opt.temp_rise_c;
        lopt.enable_auto_planes = opt.auto_planes;
        lopt.router_options = opt;
        lopt.write_back_pcb = !pcb_out.empty() || place_closure;
        if (place_closure) {
            lopt.max_rounds = 1;
            auto& search = lopt.closure.emplace();
            try {
                if (!closure_prior.empty()) search.prior = parse_closure_prior(read_file(closure_prior));
                lopt.closure_project = load_companion_project(pcb_in).value_or("");
            } catch (const std::exception& e) {
                err << "error: --place-closure: " << e.what() << "\n";
                return kExitUsage;
            }
        }
        if (decap_hold) {
            lopt.decap_limits = DecapLimits{std::llround(*decap_hold * 1e6),
                                           std::llround(decap_standoff.value_or(0) * 1e6)};
        }
        lopt.decoupling_loops = std::move(bypass_loops);
        lopt.layout_templates = std::move(layout_templates);

        lopt.draw_floorplan_signals = draw_floorplan_signals;
        lopt.capture_floorplan_svg = !floorplan_svg.empty();
        lopt.capture_floorplan_export = !floorplan_out.empty();
        auto write_svg = [&](const std::string& svg) {
            return write_atomic_bytes(floorplan_svg, svg, protected_inputs, "floorplan SVG", err);
        };
        auto write_floorplan = [&](const std::string& fp_json) {
            return write_atomic_bytes(floorplan_out, fp_json, protected_inputs, "floorplan JSON", err);
        };
        if (!floorplan_svg.empty() && !place_weights_inferred) {
            err << "error: --floorplan-svg requires --place-weights inferred\n";
            return kExitUsage;
        }
        if (!floorplan_out.empty() && !place_weights_inferred) {
            err << "error: --floorplan-out requires --place-weights inferred\n";
            return kExitUsage;
        }
        if (!preview_only) {
            RuleJob rule_job;
            rule_job.stages = {RuleStage::Placement};
            if (!place_only) rule_job.stages.push_back(RuleStage::Routing);
            if (const auto code = stop_for_custom_rules(pcb_doc, rule_job)) return *code;
        }
        if (place_only) {
            PlaceOnlyResult pres;
            try {
                pres = run_place_only(pcb_doc, lopt);
            } catch (const std::exception& e) {
                err << "error: placement failed: " << e.what() << "\n";
                return fail("operation.failed", pcb_in, e.what());
            }
            if (pres.invalid_input) {
                err << "error: placement: " << pres.error << "\n";
                return fail("input.invalid", pcb_in, pres.error);
            }
            if (lopt.capture_floorplan_svg && !pres.floorplan_svg.empty() && !write_svg(pres.floorplan_svg)) {
                return kExitError;
            }
            if (lopt.capture_floorplan_export && pres.floorplan_export && pres.floorplan_export->ok &&
                !write_floorplan(pres.floorplan_export->json)) {
                return kExitError;
            }
            if (!pcb_out.empty()) {
                if (!verify_against_input.empty()) {
                    int ref_rc = kExitOk;
                    if (!check_writeback_referee(verify_against_input, pres.placed_pcb_text, ref_rc)) return ref_rc;
                }
                if (!write_output(pcb_out, pres.placed_pcb_text, protected_inputs, "output")) {
                    return fail("output.write", pcb_out, "Cannot write the board.");
                }
            }
            pres.placer.report.kicad_rules = kicad_rules;
            const std::string pjson =
                (!place_report_path.empty() || !report.empty()) ? pres.placer.report.to_json() : std::string();
            if (!place_report_path.empty()) {
                if (!write_output(place_report_path, pjson, protected_inputs, "place report")) {
                    return fail("output.write", place_report_path, "Cannot write the placement report.");
                }
            }
            if (!report.empty()) {
                if (!write_atomic_bytes(fs::path(report), pjson, protected_inputs, "report", err)) {
                    return kExitError;
                }
            }
            auto single_line_reason = [](std::string_view text) {
                std::string clean;
                clean.reserve(text.size());
                for (char c : text) {
                    if (c == '\r' || c == '\n') {
                        if (!clean.empty() && clean.back() != ' ') clean.push_back(' ');
                    } else {
                        clean.push_back(c);
                    }
                }
                while (!clean.empty() && clean.back() == ' ') clean.pop_back();
                return clean;
            };
            std::string stop_reason;
            if (!pres.ok) {
                if (!pres.error.empty()) {
                    stop_reason = pres.error;
                } else if (!pres.placer.report.error.empty()) {
                    stop_reason = pres.placer.report.error;
                } else if (!pres.placer.report.legality.violations.empty()) {
                    stop_reason = pres.placer.report.legality.violations.front().detail;
                } else if (const auto* found = pres.kicad_legality.first_error()) {
                    stop_reason = found->detail;
                } else {
                    stop_reason = "placement failed";
                }
            }
            out << "place-only " << pcb_in_path.stem().string()
                << ": ok=" << (pres.ok ? "true" : "false")
                << ", placed=" << pres.placer.report.placed_parts
                << "/" << pres.placer.report.movable_parts
                << ", unplaced=" << pres.placer.report.unplaced_parts.size()
                << ", weights=" << place_weights_mode
                << ", seed=" << place_seed;
            if (!stop_reason.empty()) {
                out << ", reason=" << single_line_reason(stop_reason);
            }
            out << "\n";
            for (const auto& note : pres.placer.report.identity_notes) {
                err << "place-only: note: " << note << "\n";
            }
            for (const auto& amb : pres.placer.report.ambiguous_rules) {
                err << "place-only: ambiguous: " << amb << "\n";
            }
            for (const auto& part : pres.placer.report.no_legal_position) {
                err << "place-only: " << part.ref << ": " << part.reason << "\n";
            }
            for (const auto& finding : pres.placer.report.spacing.board_rule_findings) {
                err << "place-only: " << finding << "\n";
            }
            if (pres.placer.report.designators) {
                const auto& dr = *pres.placer.report.designators;
                for (const auto& u : dr.unplaced) {
                    err << "place-only: designator " << u.ref << " (" << u.layer << "): " << u.reason << "\n";
                }
                for (const auto& g : dr.dense_groups) {
                    err << "place-only: dense designator group (" << g.layer << "): ";
                    for (std::size_t gi = 0; gi < g.refs.size(); ++gi) {
                        if (gi > 0) err << ", ";
                        err << g.refs[gi];
                    }
                    err << ". " << g.suggestion << "\n";
                }
            }
            // An overlap that no rule and no message above explains, for example on the side
            // opposite to the footprint.
            if (const auto* found = pres.kicad_legality.first_error();
                found && found->rule.empty() && pres.placer.report.no_legal_position.empty()) {
                err << "place-only: " << found->detail << "\n";
            }
            if (pres.placer.report.layout) err << layout_placement_messages(*pres.placer.report.layout);
            if (pres.placer.report.rule_areas) err << placement_rule_area_messages(*pres.placer.report.rule_areas);
            print_floorplan_rules(pres.placer.report.floorplan_rules);
            return pres.ok ? kExitOk : kExitDrcFailed;
        }
        PlaceRouteLoopResult lres;
        try {
            if (preview_only) {
                const RegionInferReport* regions_for_report = nullptr;
                std::optional<FloorplanPreview> preview;
                std::optional<FloorplanExportResult> exp;
                if (!floorplan_out.empty()) {
                    exp = export_floorplan(pcb_doc, lopt);
                    if (!exp->ok) {
                        err << "error: --floorplan-out: " << exp->error << "\n";
                        return fail("input.invalid", pcb_in, exp->error);
                    }
                    regions_for_report = &exp->regions;
                }
                if (!floorplan_svg.empty()) {
                    preview = preview_floorplan(pcb_doc, lopt);
                    if (!write_svg(preview->svg)) return kExitError;
                    regions_for_report = &preview->regions;
                }
                if (exp && !write_floorplan(exp->json)) return kExitError;
                if (!report.empty() && regions_for_report != nullptr &&
                    !write_atomic_bytes(report, regions_for_report->to_json(),
                                        protected_inputs, "region report", err)) return kExitError;
                return kExitOk;
            }
            lres = run_place_route_verify_loop(pcb_doc, lopt);
        } catch (const std::exception& e) {
            err << "error: placement loop failed: " << e.what() << "\n";
            return fail("operation.failed", pcb_in, e.what());
        }

        if (lres.gpu_placement && !lres.gpu_placement->fallback_reason.empty())
            err << "note: " << lres.gpu_placement->fallback_reason << " Used the CPU grid placer.\n";
        if (lres.verdict == LoopVerdict::InvalidInput) {
            err << "error: placement loop: " << lres.error << "\n";
            return fail("input.invalid", pcb_in, lres.error);
        }

        if (lopt.capture_floorplan_svg && !write_svg(lres.floorplan_svg)) return kExitError;
        if (lopt.capture_floorplan_export && lres.floorplan_export && lres.floorplan_export->ok &&
            !write_floorplan(lres.floorplan_export->json)) return kExitError;
        if (!pcb_out.empty()) {
            if (!verify_against_input.empty()) {
                int ref_rc = kExitOk;
                if (!check_writeback_referee(verify_against_input, lres.final_pcb_text, ref_rc)) return ref_rc;
            }
            if (!write_output(pcb_out, lres.final_pcb_text, protected_inputs, "output")) {
                return fail("output.write", pcb_out, "Cannot write the board.");
            }
        }
        lres.kicad_rules = kicad_rules;
        const std::string json_report =
            (!place_report_path.empty() || !report.empty()) ? format_place_route_loop_json(lres) : std::string();
        if (!place_report_path.empty()) {
            if (!write_output(place_report_path, json_report, protected_inputs, "place report")) {
                return fail("output.write", place_report_path, "Cannot write the placement report.");
            }
        }
        if (!report.empty()) {
            if (!write_atomic_bytes(fs::path(report), json_report, protected_inputs, "report", err)) {
                return kExitError;
            }
        }

        for (const auto& round : lres.rounds) print_bypass_trials(round.bypass_trials);
        if (!lres.rounds.empty() && lres.rounds.back().layout) {
            err << layout_placement_messages(*lres.rounds.back().layout);
        }
        if (!lres.rounds.empty() && lres.rounds.back().layout_copper) {
            err << layout_copper_messages(*lres.rounds.back().layout_copper);
        }
        std::string loop_stop_reason;
        if (lres.verdict != LoopVerdict::Converged) {
            if (!lres.error.empty()) {
                loop_stop_reason = lres.error;
            } else if (!lres.unmet_requirements.empty()) {
                loop_stop_reason = lres.unmet_requirements.front().detail;
            } else if (!lres.rounds.empty() && !lres.rounds.back().correction_reason.empty()) {
                loop_stop_reason = lres.rounds.back().correction_reason;
            } else {
                loop_stop_reason = loop_verdict_name(lres.verdict);
            }
            for (char& c : loop_stop_reason) {
                if (c == '\r' || c == '\n') c = ' ';
            }
        }
        out << "place-route " << pcb_in_path.stem().string()
            << ": verdict=" << loop_verdict_name(lres.verdict)
            << ", rounds=" << lres.rounds_run << "/" << lres.max_rounds
            << ", routed=" << lres.final_route_result.connections_routed
            << "/" << lres.final_route_result.connections
            << ", unmet=" << lres.unmet_requirements.size();
        if (!loop_stop_reason.empty()) out << ", reason=" << loop_stop_reason;
        if (!pcb_out.empty()) out << ", pcb_out=" << pcb_out;
        if (!place_report_path.empty()) out << ", place_report=" << place_report_path;
        out << "\nnote: " << kPlaceRouteLoopSimulationNote << "\n";
        for (const auto& n : lres.notes) err << "note: " << n << "\n";
        if (lres.designators) {
            const auto& dr = *lres.designators;
            for (const auto& u : dr.unplaced) {
                err << "place-route: designator " << u.ref << " (" << u.layer << "): " << u.reason << "\n";
            }
            for (const auto& g : dr.dense_groups) {
                err << "place-route: dense designator group (" << g.layer << "): ";
                for (std::size_t gi = 0; gi < g.refs.size(); ++gi) {
                    if (gi > 0) err << ", ";
                    err << g.refs[gi];
                }
                err << ". " << g.suggestion << "\n";
            }
        }
        for (const auto& n : lres.assumptions.identity_notes) err << "place-route: note: " << n << "\n";
        for (const auto& a : lres.assumptions.ambiguous_rules) err << "place-route: ambiguous: " << a << "\n";
        if (lres.rule_areas) err << placement_rule_area_messages(*lres.rule_areas);
        print_floorplan_rules(lres.floorplan_rules);
        return lres.verdict == LoopVerdict::Converged ? kExitOk : kExitDrcFailed;
    }

    // Item 72: standalone --save-plan FILE (template export or validated plan re-serialization without --input).
    if (!save_plan_file.empty() && input.empty() && output.empty() &&
        !(audit_board_flag || !audit_json_path.empty() || !report_html_path.empty() || add_teardrops ||
          repair_hygiene)) {
        if (!plan_report_path.empty()) {
            err << "error: --plan-report requires --input and --output to execute a plan\n";
            return kExitUsage;
        }
        std::vector<fs::path> protected_inputs;
        if (!plan_file.empty()) protected_inputs.emplace_back(plan_file);
        if (!pcb_in.empty()) {
            const fs::path p(pcb_in);
            fs::path cpro = p;
            cpro.replace_extension(".kicad_pro");
            fs::path cdru = p;
            cdru.replace_extension(".kicad_dru");
            protected_inputs.push_back(p);
            protected_inputs.push_back(cpro);
            protected_inputs.push_back(cdru);
        }
        if (!currents_file.empty()) protected_inputs.emplace_back(currents_file);
        if (!opt.initial_session.empty()) protected_inputs.emplace_back(opt.initial_session);
        for (const auto& lf : list_file_inputs) protected_inputs.push_back(lf);
        if (!check_no_path_alias(save_plan_file, "--save-plan", protected_inputs, err)) {
            return kExitUsage;
        }

        RoutingPlan active_plan;
        if (!plan_file.empty()) {
            std::string raw;
            try {
                raw = read_primary(plan_file);
            } catch (const std::exception& e) {
                err << "error: --plan '" << plan_file << "': " << e.what() << "\n";
                return fail("input.read", plan_file, e.what());
            }
            const PlanParseResult parsed = parse_routing_plan_json(raw);
            if (!parsed.ok) {
                print_plan_errors(parsed.errors);
                return kExitUsage;
            }
            active_plan = parsed.plan;
            if (!apply_plan_rules(active_plan)) return kExitUsage;
        } else {
            active_plan = build_cli_autoroute_plan(opt);
        }

        const std::string plan_json = serialize_routing_plan_json(active_plan);
        if (!write_output(save_plan_file, plan_json, protected_inputs, "routing plan")) {
            return fail("output.write", save_plan_file, "Cannot write the plan.");
        }
        out << "saved routing plan '" << active_plan.name << "' (" << active_plan.stages.size()
            << " stages) to " << save_plan_file << "\n";
        return kExitOk;
    }
    auto apply_cli_rule_floors_to_audit = [&](bool include_router_defaults,
                                              KiCadDesignRules& dr,
                                              UnifiedAuditOptions& uopt) {
        uopt.teardrops = drop_options;
        if (add_teardrops) uopt.teardrops.project_json = load_companion_project(pcb_in).value_or("");
        auto raise_opt = [](std::optional<double>& dst, double val) {
            if (val > 0.0) dst = dst ? std::max(*dst, val) : val;
        };
        if (include_router_defaults || min_clearance_set) {
            raise_opt(dr.board_rules.min_clearance_um, opt.min_clearance_um);
            if (opt.min_clearance_um > 0.0) {
                uopt.teardrops.min_clearance_um = std::max(uopt.teardrops.min_clearance_um, opt.min_clearance_um);
            }
        }
        if (include_router_defaults || edge_clearance_set) {
            raise_opt(dr.board_rules.min_copper_edge_clearance_um, opt.edge_clearance_um);
            if (opt.edge_clearance_um > 0.0) {
                uopt.teardrops.min_edge_clearance_um =
                    std::max(uopt.teardrops.min_edge_clearance_um, opt.edge_clearance_um);
            }
        }
        if (include_router_defaults || hole_clearance_set) {
            raise_opt(dr.board_rules.min_hole_clearance_um, opt.hole_clearance_um);
            if (opt.hole_clearance_um > 0.0) {
                uopt.teardrops.min_hole_clearance_um =
                    std::max(uopt.teardrops.min_hole_clearance_um, opt.hole_clearance_um);
            }
        }
        if (include_router_defaults || hole_to_hole_set) {
            raise_opt(dr.board_rules.min_hole_to_hole_um, opt.hole_to_hole_um);
        }
        if (clearance_margin_set || include_router_defaults) {
            uopt.teardrops.clearance_margin_um =
                std::max(uopt.teardrops.clearance_margin_um, opt.clearance_margin_um);
        }
        for (const auto& f : floors) {
            KiCadLayerConstraint lc;
            lc.name = "cli_floor:" + f.pattern;
            lc.layer_pattern = "*";
            if (f.target == RuleFloor::Target::Class) {
                lc.net_class_pattern = f.pattern;
                for (auto& nc : dr.net_classes) {
                    if (nc.name == f.pattern) {
                        if (f.clearance > 0.0) raise_opt(nc.clearance_um, f.clearance);
                        if (f.width > 0.0) raise_opt(nc.track_width_um, f.width);
                    }
                }
            } else {
                lc.net_pattern = f.pattern;
            }
            if (f.clearance > 0.0) lc.min_clearance_um = f.clearance;
            if (f.width > 0.0) lc.min_width_um = f.width;
            dr.layer_constraints.push_back(std::move(lc));
        }
    };

    std::string raw_plan_bytes;
    std::optional<RoutingPlan> parsed_plan;
    if (!plan_file.empty()) {
        try {
            raw_plan_bytes = read_primary(plan_file);
        } catch (const std::exception& e) {
            err << "error: --plan '" << plan_file << "': " << e.what() << "\n";
            return fail("input.read", plan_file, e.what());
        }
        const PlanParseResult pr = parse_routing_plan_json(raw_plan_bytes);
        if (!pr.ok) {
            print_plan_errors(pr.errors);
            return kExitUsage;
        }
        parsed_plan = pr.plan;
        if (!apply_plan_rules(*parsed_plan)) return kExitUsage;
    }

    if (diff_staggered_crossover &&
        (!parsed_plan || std::none_of(parsed_plan->stages.begin(), parsed_plan->stages.end(), [](const PlanStage& s) {
            return s.enabled && s.kind == PlanStageKind::DiffPairs &&
                   std::get<DiffPairsStageParams>(s.params).mode == DiffPairStageMode::Joint;
        }))) {
        err << "error: --diff-staggered-crossover requires a joint diff_pairs stage in --plan.\n";
        return kExitUsage;
    }
    const bool needs_native = parsed_plan && needs_native_board(*parsed_plan);
    const bool native_plan = needs_native || (parsed_plan && needs_zone_refill(*parsed_plan) && !pcb_in.empty());
    if (!resume_file.empty()) {
        if (!autoroute && !parsed_plan.has_value()) {
            err << "error: --resume requires --plan or --autoroute with --pcb-in and --pcb-out.\n";
            return kExitUsage;
        }
        if (input.empty() || output.empty() || pcb_in.empty() || pcb_out.empty()) {
            err << "error: --resume requires --input, --output, --pcb-in and --pcb-out.\n";
            return kExitUsage;
        }
        if (!opt.initial_session.empty()) {
            err << "error: --resume cannot be used with --initial-session.\n";
            return kExitUsage;
        }
    }
    if (native_plan && (input.empty() || output.empty() || pcb_in.empty() || (needs_native && pcb_out.empty()))) {
        err << "error: Native plan stages require --input, --output, --pcb-in and --pcb-out.\n";
        return kExitUsage;
    }
    if (native_plan && (!opt.initial_session.empty() || opt.auto_planes ||
                        !opt.plane_specs.empty() || add_teardrops || repair_hygiene || normalize ||
                        opt.escalation.mode == EscalationMode::Disclosed)) {
        err << "error: Native stages cannot use a starting session, generated planes, "
               "separate board edits, normalization or fab escalation.\n";
        return kExitUsage;
    }
    std::map<std::string, double> decoupling_limits;
    // These edits precede the first route stage. Preserve all protected copper here
    // without changing the order in which the route stages select their nets.
    std::vector<std::string> plan_protection, plan_selection;
    bool unrestricted_stage = false;
    if (parsed_plan) {
        for (const auto& stage : parsed_plan->stages) {
            if (!stage.enabled) continue;
            if (stage.kind == PlanStageKind::Route) {
                const auto& route = std::get<RouteStageParams>(stage.params);
                plan_protection.insert(plan_protection.end(), route.protect_nets.begin(), route.protect_nets.end());
                unrestricted_stage |= route.net_patterns.empty();
                plan_selection.insert(plan_selection.end(), route.net_patterns.begin(), route.net_patterns.end());
            }
            if (stage.kind != PlanStageKind::Verify) continue;
            for (const auto& [cls, mm] : std::get<VerifyStageParams>(stage.params).decoupling_mm_by_class) {
                auto [it, added] = decoupling_limits.emplace(cls, mm);
                if (!added) it->second = std::min(it->second, mm);
            }
        }
        if (!plan_protection.empty() && (add_teardrops || repair_hygiene || !opt.initial_session.empty())) {
            err << "error: A plan with protected nets cannot replace the session or repair the board.\n";
            return kExitUsage;
        }
        if (!decoupling_limits.empty()) audit_board_flag = true;
    }

    const bool audit_or_mutate = audit_board_flag || !audit_json_path.empty() ||
                                 !report_html_path.empty() || add_teardrops || repair_hygiene;
    if (!add_teardrops && drop_settings) {
        err << "error: --teardrop-options requires --add-teardrops\n";
        return kExitUsage;
    }
    if ((add_teardrops || repair_hygiene) && (pcb_in.empty() || pcb_out.empty())) {
        err << "error: --add-teardrops and --repair-hygiene require both --pcb-in and --pcb-out\n";
        return kExitUsage;
    }
    if (audit_or_mutate && pcb_in.empty()) {
        err << "error: --audit-board, --audit-json, and --report-html require --pcb-in <board.kicad_pcb>\n";
        return kExitUsage;
    }
    if (audit_or_mutate) {
        if (!plan_file.empty() || !fab_limits_file.empty()) {
            std::vector<fs::path> inputs;
            if (!plan_file.empty()) inputs.push_back(plan_file);
            if (!fab_limits_file.empty()) inputs.push_back(fab_limits_file);
            if (!check_no_path_alias(pcb_out, "--pcb-out", inputs, err) ||
                !check_no_path_alias(audit_json_path, "--audit-json", inputs, err) ||
                !check_no_path_alias(report_html_path, "--report-html", inputs, err)) return kExitUsage;
        }
        const fs::path pcb_in_path(pcb_in);
        if (!finding_pages.empty() && !input.empty()) {
            err << "error: --finding-page requires a standalone audit with --pcb-in, not a route\n";
            return kExitUsage;
        }
        if (!native_extension(pcb_in_path)) {
            err << "error: --pcb-in must end in .kicad_pcb for audit/teardrop operations\n";
            return kExitUsage;
        }
        fs::path companion_pro = pcb_in_path;
        companion_pro.replace_extension(".kicad_pro");
        fs::path companion_dru = pcb_in_path;
        companion_dru.replace_extension(".kicad_dru");

        if (!pcb_out.empty()) {
            const fs::path pcb_out_path(pcb_out);
            if (!native_extension(pcb_out_path)) {
                err << "error: --pcb-out must end in .kicad_pcb (refusing to write '" << pcb_out << "')\n";
                return kExitUsage;
            }
            if (same_file(pcb_out_path, pcb_in_path) || same_file(pcb_out_path, companion_pro) ||
                same_file(pcb_out_path, companion_dru) ||
                (!currents_file.empty() && same_file(pcb_out_path, fs::path(currents_file))) ||
                (!opt.initial_session.empty() && same_file(pcb_out_path, fs::path(opt.initial_session))) ||
                aliases_any_list_input(pcb_out_path)) {
                err << "error: --pcb-out must not overwrite an input or companion project file\n";
                return kExitUsage;
            }
        }
        auto check_report_alias = [&](const std::string& p, const char* flag) -> bool {
            if (p.empty()) return true;
            const fs::path rp(p);
            if (same_file(rp, pcb_in_path) || same_file(rp, companion_pro) || same_file(rp, companion_dru) ||
                (!currents_file.empty() && same_file(rp, fs::path(currents_file))) ||
                (!opt.initial_session.empty() && same_file(rp, fs::path(opt.initial_session))) ||
                aliases_any_list_input(rp) ||
                (!pcb_out.empty() && same_file(rp, fs::path(pcb_out))) ||
                (!input.empty() && same_file(rp, fs::path(input))) ||
                (!output.empty() && same_file(rp, fs::path(output))) ||
                (!report.empty() && same_file(rp, fs::path(report)))) {
                err << "error: " << flag << " must not alias another input or output file\n";
                return false;
            }
            return true;
        };
        if (!check_report_alias(audit_json_path, "--audit-json") ||
            !check_report_alias(report_html_path, "--report-html")) {
            return kExitUsage;
        }
        if (!audit_json_path.empty() && !report_html_path.empty() &&
            same_file(fs::path(audit_json_path), fs::path(report_html_path))) {
            err << "error: --audit-json and --report-html must not name the same file\n";
            return kExitUsage;
        }
        for (std::size_t i = 0; i < finding_pages.size(); ++i) {
            std::vector<fs::path> others = {plan_file, audit_json_path, report_html_path};
            for (std::size_t j = 0; j < i; ++j) others.emplace_back(finding_pages[j].second);
            if (!check_report_alias(finding_pages[i].second, "--finding-page") ||
                !check_no_path_alias(finding_pages[i].second, "--finding-page", others, err)) return kExitUsage;
        }
    }

    // Standalone native .kicad_pcb audit / gated teardrop / gated hygiene repair mode.
    if (audit_or_mutate && input.empty()) {
        if (opt.escalation.mode == EscalationMode::Disclosed) {
            err << "error: --fab-tier requires a routing input for the original rule check\n";
            return kExitUsage;
        }
        if (!output.empty()) {
            err << "error: standalone --pcb-in audit mode uses --pcb-out (not --output)\n";
            return kExitUsage;
        }
        KiCadPcb pcb_doc;
        KiCadDesignRules design_rules;
        std::string raw_dru_text;
        try {
            pcb_doc = read_board(pcb_in);
            design_rules = load_kicad_design_rules(pcb_in);
            raw_dru_text = load_companion_dru_text(pcb_in);
        } catch (const std::exception& e) {
            err << "error: --pcb-in '" << pcb_in << "': " << e.what() << "\n";
            return fail(board_error, pcb_in, e.what());
        }

        if (fab_profile) {
            int copper_layers = 0;
            for (const auto& ly : pcb_doc.layers) {
                if (ly.is_copper) ++copper_layers;
            }
            if (fab_profile->is_user_supplied()) {
                if (fab_profile->expected_copper_layers > 0 && copper_layers > 0 &&
                    copper_layers != fab_profile->expected_copper_layers) {
                    const std::string reason =
                        "user-supplied limits file requires " + std::to_string(fab_profile->expected_copper_layers) +
                        " copper layers, but the board has " + std::to_string(copper_layers);
                    err << "error: " << reason << "\n";
                    return fail("dru.fab_profile_layer_mismatch", pcb_in, reason);
                }
            } else {
                const FabProfileSelectionResult fpsel =
                    select_fab_profile_for_layers(copper_layers, fab_profile->id);
                if (!fpsel.ok) {
                    err << "error: " << fpsel.reason << "\n";
                    return fail(fpsel.code, pcb_in, fpsel.reason);
                }
            }
        }

        RuleJob rule_job;
        rule_job.stages = {RuleStage::Audit};
        if (add_teardrops) rule_job.features.push_back(RuleFeature::Teardrops);
        if (parsed_plan && uses_channel_gap_rule(*parsed_plan)) rule_job.features.push_back(RuleFeature::Channels);
        if (const auto code = stop_for_custom_rules(pcb_doc, rule_job)) return *code;

        int cur_rc = kExitOk;
        if (!load_currents_json_into_options(currents_file, temp_rise_set, opt, err, cur_rc)) return cur_rc;
        UnifiedAuditOptions uopt;
        uopt.board_audit.hygiene.net_currents = opt.net_currents;
        uopt.decoupling.max_distance_mm_by_class = decoupling_limits;
        uopt.board_name = fs::path(pcb_in).stem().string();
        uopt.fab_drills.max_drill_um = max_drill_mm * 1000.0;
        uopt.board_audit.via_stubs = via_stubs;
        uopt.fab_drills.max_aspect_ratio = max_drill_aspect;
        uopt.board_audit.min_inside_radius_um = min_inside_radius_um;
        uopt.board_audit.fab_profile = fab_profile;
        uopt.board_audit.fab_weight_mask = fab_weight_mask;
        if (parsed_plan && !parsed_plan->zone_families.empty()) {
            uopt.board_audit.zone_families = parsed_plan->zone_families;
        }
        uopt.apply_hygiene_repairs = repair_hygiene;
        uopt.apply_teardrops = add_teardrops;
        uopt.raw_dru_text = std::move(raw_dru_text);
        uopt.board_audit.impedance_request.target_z0_ohm = 50.0;
        uopt.board_audit.impedance_request.target_zdiff_ohm = 100.0;
        uopt.board_audit.si.audit_all_signal_nets_for_ref_and_return = true;
        uopt.board_audit.si.reference_transition_max_distance_um = transition_limit_um;
        if (return_cap_frequency_hz) uopt.board_audit.si.return_cap_frequency_hz = *return_cap_frequency_hz;
        if (return_cap_max_impedance_ohm)
            uopt.board_audit.si.return_cap_max_impedance_ohm = *return_cap_max_impedance_ohm;
        if (plane_edge_h) {
            uopt.board_audit.signal_boundaries.plane_edge_limit_h = *plane_edge_h;
            uopt.board_audit.signal_boundaries.plane_edge_limit_user_set = true;
        }
        if (board_edge_h) {
            uopt.board_audit.signal_boundaries.board_edge_limit_h = *board_edge_h;
            uopt.board_audit.signal_boundaries.board_edge_limit_user_set = true;
        }
        uopt.board_audit.assembly_placement.assembler_profile = assembler_profile;
        if (solder_heat_near_mm) uopt.board_audit.assembly_placement.solder_heat_near_mm = *solder_heat_near_mm;
        if (hole_head_clear_mm) uopt.board_audit.assembly_placement.hole_head_clear_mm = *hole_head_clear_mm;
        if (cap_stress_mm) uopt.board_audit.assembly_placement.cap_stress_mm = *cap_stress_mm;
        if (cap_stress_angle_deg) uopt.board_audit.assembly_placement.cap_stress_angle_deg = *cap_stress_angle_deg;
        if (cap_stress_min_size_mm) uopt.board_audit.assembly_placement.cap_stress_min_size_mm = *cap_stress_min_size_mm;
        apply_cli_rule_floors_to_audit(false, design_rules, uopt);
        uopt.board_audit.density_profile = density_profile;
        uopt.board_audit.net_bounds = std::move(net_bounds);
        uopt.board_audit.insulation = std::move(insulation);
        if (!copper_overlap.empty()) {
            uopt.board_audit.copper_overlap = std::move(copper_overlap);
        } else if (parsed_plan && !parsed_plan->copper_overlap.empty()) {
            uopt.board_audit.copper_overlap = parsed_plan->copper_overlap;
        }
        if (!xsignals_cfg.empty()) {
            uopt.board_audit.xsignals = xsignals_cfg.xsignals;
            uopt.board_audit.xsignal_groups = xsignals_cfg.groups;
            uopt.board_audit.xsignal_options.discoveries = xsignals_cfg.discoveries;
        } else if (parsed_plan) {
            uopt.board_audit.xsignals = parsed_plan->xsignals;
            uopt.board_audit.xsignal_groups = parsed_plan->xsignal_groups;
            uopt.board_audit.xsignal_options.discoveries = parsed_plan->xsignal_discoveries;
        }
        if (parsed_plan) {
            uopt.board_audit.si.gate_loops = parsed_plan->gate_loops;
            uopt.board_audit.sense_taps = parsed_plan->sense_taps;
            uopt.board_audit.channels = parsed_plan->channels;
            uopt.board_audit.decoupling_loops = parsed_plan->decoupling_loops;
            uopt.board_audit.protection_checks = parsed_plan->protection_checks;
            uopt.board_audit.ground_joins = parsed_plan->ground_joins;
            uopt.board_audit.parallel_runs.spec = parsed_plan->parallel_runs;
            for (const auto& st : parsed_plan->stages) {
                if (st.kind == PlanStageKind::LengthMatch) {
                    const auto& lp = std::get<LengthMatchStageParams>(st.params);
                    for (const auto& g : lp.groups) {
                        uopt.board_audit.parallel_runs.length_groups.push_back({g.name, g.net_patterns});
                    }
                }
            }
            for (const auto& ch : parsed_plan->channels) {
                for (const auto& leg : ch.legs) {
                    if (!leg.net_p.empty() && !leg.net_n.empty()) {
                        uopt.board_audit.parallel_runs.explicit_diff_pairs.emplace_back(leg.net_p, leg.net_n);
                    }
                }
            }
        }
        for (const auto& cr : cli_max_parallel_rules) {
            uopt.board_audit.parallel_runs.spec.class_rules.push_back(cr);
        }
        uopt.board_audit.commutation_loops.declared_loops = std::move(declared_commutation_loops);
        uopt.board_audit.commutation_loops.input_cap_max_mm = converter_input_cap_mm;
        uopt.board_audit.emc = cli_emc_options;

        std::optional<PartDataCache> audit_part_cache;
        if (!audit_part_data_path.empty()) {
            PartDataCache loaded;
            std::string cache_err;
            if (!loaded.load_from_file(audit_part_data_path, &cache_err)) {
                err << "error: --part-data '" << audit_part_data_path << "': " << cache_err << "\n";
                return fail("input.invalid", audit_part_data_path, cache_err);
            }
            audit_part_cache = std::move(loaded);
            uopt.board_audit.vmin_part_cache = &(*audit_part_cache);
        }
        const bool run_passive_audit =
            passive_ratings_flag || audit_part_cache.has_value() ||
            (parsed_plan && (!parsed_plan->rail_voltages.empty() || parsed_plan->passive_margins.has_value()));
        if (run_passive_audit) {
            PassiveRatingOptions pr_opt;
            if (audit_part_cache) pr_opt.part_cache = &(*audit_part_cache);
            if (parsed_plan) {
                pr_opt.rail_voltages = parsed_plan->rail_voltages;
                if (parsed_plan->passive_margins) {
                    const auto& pm = *parsed_plan->passive_margins;
                    if (pm.capacitor_voltage_margin) {
                        pr_opt.margins.capacitor_voltage_margin = *pm.capacitor_voltage_margin;
                        pr_opt.margins.capacitor_margin_is_default = false;
                    }
                    if (pm.resistor_power_margin) {
                        pr_opt.margins.resistor_power_margin = *pm.resistor_power_margin;
                        pr_opt.margins.resistor_margin_is_default = false;
                    }
                    if (pm.inductor_current_margin) {
                        pr_opt.margins.inductor_current_margin = *pm.inductor_current_margin;
                        pr_opt.margins.inductor_margin_is_default = false;
                    }
                }
            }
            if (passive_cap_margin) {
                pr_opt.margins.capacitor_voltage_margin = *passive_cap_margin;
                pr_opt.margins.capacitor_margin_is_default = false;
            }
            if (passive_res_margin) {
                pr_opt.margins.resistor_power_margin = *passive_res_margin;
                pr_opt.margins.resistor_margin_is_default = false;
            }
            if (passive_ind_margin) {
                pr_opt.margins.inductor_current_margin = *passive_ind_margin;
                pr_opt.margins.inductor_margin_is_default = false;
            }
            pr_opt.net_currents = opt.net_currents;
            uopt.board_audit.passive_ratings = std::move(pr_opt);
        }
        const bool run_pdn_audit =
            pdn_impedance_flag || !cli_pdn_targets.empty() ||
            (parsed_plan && !parsed_plan->pdn_rails.empty());
        if (run_pdn_audit) {
            PdnImpedanceOptions pdn_opt;
            if (audit_part_cache) pdn_opt.part_cache = &(*audit_part_cache);
            if (parsed_plan) {
                pdn_opt.rail_voltages = parsed_plan->rail_voltages;
                pdn_opt.rail_targets = parsed_plan->pdn_rails;
            }
            for (const auto& t : cli_pdn_targets) pdn_opt.rail_targets.push_back(t);
            uopt.board_audit.pdn_impedance = std::move(pdn_opt);
            uopt.board_audit.pdn_cavity = pdn_cavity;
        }

        UnifiedAuditResult ures;
        try {
            uopt.board_audit.dft_coverage = std::move(dft_plan);
            uopt.board_audit.test_access = std::move(test_access);
            if (assembly_list) {
                assembly.project_json = read_file(fs::path(pcb_in).replace_extension(".kicad_pro").string());
                if (!bom_path.empty()) assembly.bom_csv = read_file(bom_path);
                if (!position_path.empty())
                    uopt.board_audit.pick_and_place = PickAndPlaceOptions{read_file(position_path), position_profile};
                if (!tool_access_path.empty()) uopt.board_audit.tool_access_json = read_file(tool_access_path);
                if (!feedback_path.empty()) uopt.board_audit.regulator_feedback_json = read_file(feedback_path);
                uopt.board_audit.assembly_variant = std::move(assembly);
            }
            if (add_teardrops) print_outline_warnings(pcb_doc, err);
            ures = run_unified_board_audit(pcb_doc, &design_rules, uopt);
            if (aging_years) out << audit_capacitor_aging(pcb_doc, ures.board_audit.pdn_impedance.value(), aging_years);
            ures.kicad_rules = kicad_rules;
        } catch (const std::exception& e) {
            err << "error: audit failed: " << e.what() << "\n";
            return fail("operation.failed", pcb_in, e.what());
        }
        // Check each number before the program writes a file.
        for (const auto& [number, path] : finding_pages) {
            if (find_finding(ures.finding_order, number)) continue;
            err << "error: --finding-page " << number.number << "." << number.member << ": the report has "
                << ures.finding_order.rows.size() << " rows and no finding with this number\n";
            return kExitUsage;
        }

        fs::path cpro(pcb_in);
        cpro.replace_extension(".kicad_pro");
        fs::path cdru(pcb_in);
        cdru.replace_extension(".kicad_dru");
        std::vector<fs::path> protected_inputs = {fs::path(pcb_in), cpro, cdru};
        if (!currents_file.empty()) protected_inputs.emplace_back(currents_file);
        if (!opt.initial_session.empty()) protected_inputs.emplace_back(opt.initial_session);
        for (const auto& lf : list_file_inputs) protected_inputs.push_back(lf);
        if (!pcb_out.empty()) {
            const std::string& out_bytes = ures.pcb_modified ? ures.updated_pcb_text : pcb_doc.serialize();
            if (!verify_against_input.empty()) {
                int ref_rc = kExitOk;
                if (!check_writeback_referee(verify_against_input, out_bytes, ref_rc)) return ref_rc;
            }
            if (!write_output(pcb_out, out_bytes, protected_inputs, "output")) {
                return fail("output.write", pcb_out, "Cannot write the board.");
            }
        }
        if (!audit_json_path.empty()) {
            const std::string json_bytes = format_unified_audit_json(ures);
            if (!write_output(audit_json_path, json_bytes, protected_inputs, "audit JSON")) {
                return fail("output.write", audit_json_path, "Cannot write the audit report.");
            }
        }
        if (!report_html_path.empty()) {
            const std::string html_bytes = render_unified_audit_html(ures);
            if (!write_output(report_html_path, html_bytes, protected_inputs, "HTML report")) {
                return fail("output.write", report_html_path, "Cannot write the HTML report.");
            }
        }
        if (!emc_json_path.empty()) {
            const std::string emc_json_bytes = format_emc_audit_json(ures.board_audit.emc, 0) + "\n";
            if (!write_output(emc_json_path, emc_json_bytes, protected_inputs, "EMC JSON report")) {
                return fail("output.write", emc_json_path, "Cannot write the EMC JSON report.");
            }
        }
        if (!emc_html_path.empty()) {
            const std::string emc_html_bytes = render_emc_report_html(ures.board_audit.emc, ures.board_name);
            if (!write_output(emc_html_path, emc_html_bytes, protected_inputs, "EMC HTML report")) {
                return fail("output.write", emc_html_path, "Cannot write the EMC HTML report.");
            }
        }
        if (!finding_pages.empty()) {
            const KiCadPcb audited = ures.pcb_modified ? read_kicad_pcb(ures.updated_pcb_text) : std::move(pcb_doc);
            for (const auto& [number, path] : finding_pages) {
                const std::string svg = render_finding_page_svg(audited, ures.finding_order, number, ures.board_name);
                if (!write_output(path, svg, protected_inputs, "finding page"))
                    return fail("output.write", path, "Cannot write the finding page.");
            }
        }
        print_audit_summary(out, ures, pcb_out, audit_json_path, report_html_path);
        return ures.verdict.exit_code;
    }

    if (!plan_report_path.empty() && !autoroute && plan_file.empty()) {
        err << "error: --plan-report requires --autoroute or --plan <file.json>\n";
        return kExitUsage;
    }
    if (!verify_against_input.empty() && pcb_out.empty()) {
        err << "error: --verify-against-input requires --pcb-in (standalone) or --pcb-out (write-back)\n";
        return kExitUsage;
    }
    if (!eco_in_file.empty() && verify_against_input.empty() &&
        !((autoroute || !plan_file.empty()) && !pcb_out.empty() && !no_verify_against_input)) {
        err << "error: --eco-in requires --verify-against-input or automatic verification on --pcb-out\n";
        return kExitUsage;
    }
    if (!guide_layers.empty() && pcb_in.empty()) {
        err << "error: --guide-layer requires --pcb-in <board.kicad_pcb>\n";
        return kExitUsage;
    }

    if (!preview_net.empty() && (estimate_only || to_lower_ascii(fs::path(report).extension().string()) != ".json")) {
        err << "error: --preview-conflicts requires routing with --report FILE.json\n";
        return kExitUsage;
    }
    const bool native_pcb_only = input.empty() && !pcb_in.empty() && (!pcb_out.empty() || estimate_only || cuts_only || memory);
    if (!memory && !native_pcb_only && (input.empty() || (!estimate_only && !cuts_only && preview_net.empty() && output.empty()))) {
        err << "error: --input and --output are required. See --help.\nTry hyperroute --input board.dsn --output board.ses or hyperroute --doctor.\n";
        return kExitUsage;
    }
    const std::string& primary_input = native_pcb_only ? pcb_in : input;
    std::error_code ec;
    fs::path in_path(primary_input), out_path(output);
    if (!output.empty()) {
        std::string ext = fs::path(output).extension().string();
        for (auto& ch : ext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (ext != ".ses") {
            err << "error: --output must end in .ses (refusing to write '" << output << "')\n";
            return kExitUsage;
        }
        if (same_file(in_path, out_path) || aliases_any_list_input(out_path)) {
            err << "error: output would overwrite the input file\n";
            return kExitUsage;
        }
    }
    if (!report.empty()) {
        const fs::path report_path(report);
        bool report_aliases = same_file(report_path, in_path) ||
                              (!output.empty() && same_file(report_path, out_path)) ||
                              aliases_any_list_input(report_path) ||
                              (!currents_file.empty() && same_file(report_path, fs::path(currents_file)));
        if (!pcb_in.empty()) {
            const fs::path pcb_in_path(pcb_in);
            fs::path cpro = pcb_in_path;
            cpro.replace_extension(".kicad_pro");
            fs::path cdru = pcb_in_path;
            cdru.replace_extension(".kicad_dru");
            if (same_file(report_path, pcb_in_path) || same_file(report_path, cpro) || same_file(report_path, cdru)) {
                report_aliases = true;
            }
        }
        if (report_aliases) {
            err << "error: --report must not be an input, companion project, or output file\n";
            return kExitUsage;
        }
    }
    if (!native_pcb_only && in_path.extension() == ".kicad_pcb") {
        err << "error: give the Specctra DSN exported from KiCad (File > Export > Specctra DSN), not the .kicad_pcb\n";
        return kExitUsage;
    }
    if (!pcb_out.empty() && pcb_in.empty()) {
        err << "error: --pcb-out requires --pcb-in <board.kicad_pcb>\n";
        return kExitUsage;
    }
    if (!pcb_out.empty()) {
        std::string pext = fs::path(pcb_out).extension().string();
        for (auto& ch : pext) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (pext != ".kicad_pcb" && pext != ".hr") {
            err << "error: --pcb-out must end in .kicad_pcb (refusing to write '" << pcb_out << "')\n";
            return kExitUsage;
        }
        const fs::path pcb_out_path(pcb_out);
        const fs::path pcb_in_path(pcb_in);
        fs::path cpro = pcb_in_path;
        cpro.replace_extension(".kicad_pro");
        fs::path cdru = pcb_in_path;
        cdru.replace_extension(".kicad_dru");
        if (same_file(pcb_out_path, in_path) || (!output.empty() && same_file(pcb_out_path, out_path)) ||
            same_file(pcb_out_path, pcb_in_path) || same_file(pcb_out_path, cpro) ||
            same_file(pcb_out_path, cdru) || aliases_any_list_input(pcb_out_path) ||
            (!currents_file.empty() && same_file(pcb_out_path, fs::path(currents_file))) ||
            (!report.empty() && same_file(pcb_out_path, fs::path(report)))) {
            err << "error: --pcb-out must not overwrite --input, --output, --report, --pcb-in, or a companion input file\n";
            return kExitUsage;
        }
    }
    if (!opt.initial_session.empty()) {
        fs::path init_path(opt.initial_session);
        if (same_file(init_path, in_path) || (!report.empty() && same_file(init_path, fs::path(report))) ||
            (!pcb_out.empty() && same_file(init_path, fs::path(pcb_out))) ||
            (!audit_json_path.empty() && same_file(init_path, fs::path(audit_json_path))) ||
            (!report_html_path.empty() && same_file(init_path, fs::path(report_html_path))) ||
            (!emc_json_path.empty() && same_file(init_path, fs::path(emc_json_path))) ||
            (!emc_html_path.empty() && same_file(init_path, fs::path(emc_html_path)))) {
            err << "error: --initial-session must not alias --input, --report, --pcb-out, --audit-json, or --report-html\n";
            return kExitUsage;
        }
    }

    // Item 72: guard all output paths against aliasing --plan and guard --save-plan / --plan-report.
    std::vector<fs::path> route_protected_inputs = {in_path};
    if (!pcb_in.empty()) {
        const fs::path pcb_in_path(pcb_in);
        fs::path cpro = pcb_in_path;
        cpro.replace_extension(".kicad_pro");
        fs::path cdru = pcb_in_path;
        cdru.replace_extension(".kicad_dru");
        route_protected_inputs.push_back(pcb_in_path);
        route_protected_inputs.push_back(cpro);
        route_protected_inputs.push_back(cdru);
    }
    if (!plan_file.empty()) route_protected_inputs.emplace_back(plan_file);
    if (!currents_file.empty()) route_protected_inputs.emplace_back(currents_file);
    if (!opt.initial_session.empty()) route_protected_inputs.emplace_back(opt.initial_session);
    for (const auto& lf : list_file_inputs) route_protected_inputs.push_back(lf);

    if (!output.empty()) {
        std::vector<fs::path> out_forbid = {in_path};
        if (!pcb_in.empty()) {
            const fs::path pcb_in_path(pcb_in);
            fs::path cpro = pcb_in_path;
            cpro.replace_extension(".kicad_pro");
            fs::path cdru = pcb_in_path;
            cdru.replace_extension(".kicad_dru");
            out_forbid.push_back(pcb_in_path);
            out_forbid.push_back(cpro);
            out_forbid.push_back(cdru);
        }
        if (!currents_file.empty()) out_forbid.emplace_back(currents_file);
        if (!plan_file.empty()) out_forbid.emplace_back(plan_file);
        if (!check_no_path_alias(output, "--output", out_forbid, err)) {
            return kExitUsage;
        }
    }
    if (!plan_file.empty()) {
        const fs::path pf(plan_file);
        if ((!pcb_out.empty() && same_file(fs::path(pcb_out), pf)) ||
            (!report.empty() && same_file(fs::path(report), pf)) ||
            (!audit_json_path.empty() && same_file(fs::path(audit_json_path), pf)) ||
            (!report_html_path.empty() && same_file(fs::path(report_html_path), pf)) ||
            (!emc_json_path.empty() && same_file(fs::path(emc_json_path), pf)) ||
            (!emc_html_path.empty() && same_file(fs::path(emc_html_path), pf))) {
            err << "error: outputs must not overwrite --plan input file\n";
            return kExitUsage;
        }
    }
    const bool plan_native_ckpt_write =
        (autoroute || parsed_plan.has_value()) && !pcb_in.empty() && !pcb_out.empty() && opt.checkpoint;
    const bool plan_native_ckpt_active =
        (autoroute || parsed_plan.has_value()) && !pcb_in.empty() && !pcb_out.empty() &&
        (opt.checkpoint || !resume_file.empty());
    std::optional<fs::path> conflict_path;
    {
        std::vector<fs::path> other_outputs;
        if (!output.empty()) other_outputs.push_back(out_path);
        if (!pcb_out.empty()) other_outputs.emplace_back(pcb_out);
        if (!report.empty()) other_outputs.emplace_back(report);
        if (!audit_json_path.empty()) other_outputs.emplace_back(audit_json_path);
        if (!report_html_path.empty()) other_outputs.emplace_back(report_html_path);
        if (!emc_json_path.empty()) other_outputs.emplace_back(emc_json_path);
        if (!emc_html_path.empty()) other_outputs.emplace_back(emc_html_path);
        std::vector<fs::path> forbid_plan_outs = route_protected_inputs;
        forbid_plan_outs.insert(forbid_plan_outs.end(), other_outputs.begin(), other_outputs.end());
        if (!live_record.empty() || !conflict_replay_file.empty()) {
            const bool record = !live_record.empty();
            const auto& name = record ? live_record : conflict_replay_file;
            const auto flag = record ? "--live-record" : "--conflict-replay";
            const auto path = job_path(name);
            if (record && !check_no_path_alias(name, flag, report_paths(), err)) return kExitUsage;
            std::error_code path_ec;
            if (record && fs::exists(path, path_ec) && !fs::is_regular_file(path, path_ec)) {
                err << "error: --live-record needs a regular file.\n";
                return kExitUsage;
            }
            if (!record) conflict_path = path;
            const auto suffix = lower_extension(path);
            if (suffix == ".ses" || suffix == ".dsn" || suffix == ".kicad_pcb" || suffix == ".hr" || name == "-") {
                err << "error: " << flag << " needs a separate diagnostic file.\n";
                return kExitUsage;
            }
            for (const auto& other : forbid_plan_outs) {
                if (same_file(path, other) || same_output_name(path, other)) {
                    err << "error: " << flag << " must not alias an input or output.\n";
                    return kExitUsage;
                }
            }
            forbid_plan_outs.push_back(path);
        }
        if (!check_no_path_alias(save_plan_file, "--save-plan", forbid_plan_outs, err) ||
            !check_no_path_alias(plan_report_path, "--plan-report", forbid_plan_outs, err) ||
            !check_no_path_alias(record_wave_file, "--record-wave", forbid_plan_outs, err)) {
            return kExitUsage;
        }
        if (plan_native_ckpt_write) {
            const fs::path ckpt_json_out = default_native_checkpoint_path(fs::path(pcb_out));
            std::vector<fs::path> ckpt_forbid = forbid_plan_outs;
            if (!save_plan_file.empty()) ckpt_forbid.emplace_back(save_plan_file);
            if (!plan_report_path.empty()) ckpt_forbid.emplace_back(plan_report_path);
            if (!record_wave_file.empty()) ckpt_forbid.emplace_back(record_wave_file);
            if (!check_no_path_alias(ckpt_json_out.string(), "--checkpoint", ckpt_forbid, err)) {
                return kExitUsage;
            }
        }
        if (!resume_file.empty()) {
            std::vector<fs::path> resume_forbid = other_outputs;
            if (!save_plan_file.empty()) resume_forbid.emplace_back(save_plan_file);
            if (!plan_report_path.empty()) resume_forbid.emplace_back(plan_report_path);
            if (!record_wave_file.empty()) resume_forbid.emplace_back(record_wave_file);
            if (!check_no_path_alias(resume_file, "--resume", resume_forbid, err)) {
                return kExitUsage;
            }
            const fs::path ckpt_json_out = default_native_checkpoint_path(fs::path(pcb_out));
            if (!plan_native_ckpt_write || !same_file(fs::path(resume_file), ckpt_json_out)) {
                route_protected_inputs.emplace_back(resume_file);
            }
        }
        if (!save_plan_file.empty() && !plan_report_path.empty() &&
            same_file(fs::path(save_plan_file), fs::path(plan_report_path))) {
            err << "error: --save-plan and --plan-report must not name the same file\n";
            return kExitUsage;
        }
        for (const std::string& other : {save_plan_file, plan_report_path}) {
            if (record_wave_file.empty() || other.empty() || !same_file(fs::path(record_wave_file), fs::path(other))) continue;
            err << "error: --record-wave must not name the same file as --save-plan or --plan-report\n";
            return kExitUsage;
        }
    }

    {
        int cur_rc = kExitOk;
        if (!load_currents_json_into_options(currents_file, temp_rise_set, opt, err, cur_rc)) {
            if (cur_rc == kExitError) return fail("input.read", currents_file, "Cannot read the currents file.");
            return cur_rc;
        }
    }

    if (!opt.current_planes.empty() && (pcb_in.empty() || opt.net_currents.empty())) {
        err << "error: --current-plane needs --pcb-in and a current demand.\n";
        return kExitUsage;
    }
    std::optional<KiCadPcb> pcb_in_doc;
    std::optional<detail::SurfaceRouting> surface;
    std::string raw_dsn_bytes;
    Board board;
    KiCadDesignRules native_design_rules;
    std::unique_ptr<DruRuleEngine> native_model_engine;
    if (native_pcb_only) {
        try {
            auto native_model = load_native_board_for_routing(pcb_in);
            if (!land_input_sha.empty() && input_sha256(native_model.pcb.raw_text) != land_input_sha)
                throw std::invalid_argument("board changed after the land pattern audit");
            const RouterOptions native_opt = native_model.options();
            if (!edge_clearance_set) opt.edge_clearance_um = native_opt.edge_clearance_um;
            if (!hole_clearance_set) opt.hole_clearance_um = native_opt.hole_clearance_um;
            if (!min_clearance_set) opt.min_clearance_um = native_opt.min_clearance_um;
            if (!hole_to_hole_set) opt.hole_to_hole_um = native_opt.hole_to_hole_um;
            opt.hole_to_hole_other_net_um = native_opt.hole_to_hole_other_net_um;
            board = std::move(native_model.board);
            pcb_in_doc = std::move(native_model.pcb);
            native_design_rules = std::move(native_model.rules);
            if (native_model.engine) {
                native_model_engine = std::make_unique<DruRuleEngine>(std::move(*native_model.engine));
                opt.dru_engine = native_model_engine.get();
            }
            raw_dsn_bytes = pcb_in_doc->raw_text;
            if (memory && raw_dsn_bytes != memory->input.native_text)
                throw std::invalid_argument("Native board changed since read_board");
        } catch (const std::invalid_argument& e) {
            err << "error: --pcb-in '" << pcb_in << "': " << e.what() << "\n";
            return fail("input.invalid", pcb_in, e.what());
        } catch (const std::exception& e) {
            err << "error: --pcb-in '" << pcb_in << "': " << e.what() << "\n";
            return fail(board_error, pcb_in, e.what());
        }
        if (!approval_file.empty()) {
            try {
                require_approved_plan(pcb_in_doc.value(), read_file(approval_file), raw_dsn_bytes);
            } catch (const std::exception& e) {
                err << "error: --require-approved-plan: " << e.what() << "\n";
                return kExitError;
            }
        }
    } else if (!pcb_in.empty()) {
        try {
            pcb_in_doc = read_board(pcb_in);
        } catch (const std::exception& e) {
            err << "error: --pcb-in '" << pcb_in << "': " << e.what() << "\n";
            return fail(board_error, pcb_in, e.what());
        }
    }
    if (pcb_in_doc) {
        opt.stackup = pcb_in_doc->stackup;
        for (const auto& layer : opt.current_planes) {
            if (!opt.stackup->find_copper(layer)) {
                err << "error: The stackup has no copper layer " << layer << ".\n";
                return kExitUsage;
            }
        }
        opt.layer_copper_thickness_um = extract_stackup_copper_thickness_um(pcb_in_doc->stackup);
        // Also register user layer aliases (e.g. "Top_layer" -> F.Cu thickness) so DSNs
        // exported with user-renamed layers still resolve stackup copper thickness.
        for (const KiCadLayer& kl : pcb_in_doc->layers) {
            if (!kl.is_copper || kl.user_name.empty() || kl.user_name == kl.canonical_name) continue;
            if (const auto* scl = pcb_in_doc->stackup.find_copper(kl.canonical_name);
                scl && scl->thickness_um && *scl->thickness_um > 0.0) {
                opt.layer_copper_thickness_um.emplace_back(kl.user_name, *scl->thickness_um);
            }
        }
        if (!guide_layers.empty()) {
            GuideParseOptions gopt;
            gopt.layers = guide_layers;
            std::vector<std::string> guide_warnings;
            std::vector<GuidePolyline> parsed_guides =
                parse_user_guide_polylines(pcb_in_doc->raw_text, gopt, &guide_warnings);
            for (const auto& gw : guide_warnings) err << "warning: guide: " << gw << "\n";
            match_guides_to_pcb(parsed_guides, *pcb_in_doc);
            opt.guide_polylines = transform_guides_kicad_to_board(parsed_guides, /*flip_y=*/true);
        }
    }

    if (!native_pcb_only) {
        try {
            if (!memory) raw_dsn_bytes = read_primary(input);
            if (!approval_file.empty()) {
                try {
                    require_approved_plan(pcb_in_doc.value(), read_file(approval_file), raw_dsn_bytes);
                } catch (const std::exception& e) {
                    err << "error: --require-approved-plan: " << e.what() << "\n";
                    return kExitError;
                }
            }
            board = memory ? memory->input.problem.board : read_dsn(raw_dsn_bytes);
        } catch (const ParseError& e) {
            err << "error: " << input << ": " << e.what() << "\n";
            return fail("input.invalid", input, e.what());
        } catch (const std::exception& e) {
            err << "error: " << e.what() << "\n";
            return fail("input.read", input, e.what());
        }
        if (pcb_in_doc)
            for (const auto& note : restore_track_arcs(board, *pcb_in_doc)) err << "note: " << note << "\n";
    }
    if (opt.router_profile) {
        try {
            opt.router_profile->bind(board);
        } catch (const std::invalid_argument& e) {
            err << "error: router profile: " << e.what() << "\n";
            return kExitUsage;
        }
    }
    // Keep the reader refusal and its object before either routing path starts.
    if (board.input) {
        const auto check = eligibility(*board.input, InputOperation::Route);
        if (!check.allowed()) {
            const auto& issue = check.reasons.front();
            const auto code = refusal_code(issue.fact);
            const auto& object = issue.object.empty() ? primary_input : issue.object;
            err << "error: " << code << ": " << object << ": " << issue.message << "\n";
            return fail(code, object, issue.message);
        }
    }
    if (pcb_in_doc && !native_pcb_only) {
        try {
            match_rule_areas(board, *pcb_in_doc);
        } catch (const std::invalid_argument& e) {
            err << "error: " << e.what() << "\n";
            return fail("input.invalid", pcb_in, e.what());
        }
    }
    if (opt.reroute_box && board.net_index(opt.reroute_nets.front()) < 0) {
        const auto& name = opt.reroute_nets.front();
        err << "error: --reroute-box names an unknown net '" << name << "'.\n";
        return fail("input.invalid", name, "--reroute-box names an unknown net.");
    }
    for (const auto& w : apply_rule_floors(board, floors)) err << "warning: " << w << "\n";
    if (!opt.protected_areas.empty()) {
        try {
            if (pcb_in_doc) {
                apply_protected_areas(board, opt.protected_areas, *pcb_in_doc);
            } else {
                apply_protected_areas(board, opt.protected_areas);
            }
        } catch (const std::exception& e) {
            err << "error: --protect-area: " << e.what() << "\n";
            if (!report.empty()) return fail("input.invalid", input, e.what());
            return kExitUsage;
        }
    }
    if (!via_spans.empty() && !add_via_spans(board, via_spans, err)) return kExitUsage;
    if (!protection.protected_nets.empty()) {
        for (const auto& error : protection.validate()) {
            err << "error: --protect-nets " << error << "\n";
            return kExitUsage;
        }
        for (const auto& net : board.nets)
            if (protection.net_protected(net.name)) opt.protected_nets.push_back(net.name);
        if (opt.protected_nets.empty()) {
            err << "error: No net matches --protect-nets.\n";
            return kExitUsage;
        }
        const auto locked = [&](const std::string& name) { return protection.net_protected(name); };
        std::erase_if(opt.reroute_nets, locked);
        if (std::any_of(opt.net_currents.begin(), opt.net_currents.end(), [&](const auto& spec) { return locked(spec.net); })) {
            err << "error: A current specification applies to a protected net. Remove the conflict.\n";
            return kExitUsage;
        }
    }
    std::vector<double> cover;
    if (pour_layer_cost) {
        try {
            cover = detail::pour_cover(board, pcb_in_doc ? &*pcb_in_doc : nullptr);
        } catch (const std::exception& e) {
            err << "error: cannot measure pour cover: " << e.what() << "\n";
            return fail("operation.failed", pcb_in, e.what());
        }
        if (cover.empty()) err << "warning: the board has no measurable area for --pour-layer-cost\n";
        for (std::size_t l = 1; l + 1 < cover.size() && l < 64; ++l)
            if (cover[l] >= 0.8) opt.poured_inner_layers |= uint64_t{1} << l;
    }
    if (opt.obstacle_zones && pcb_in_doc && board.planes.empty()) {
        for (const KiCadZone& kz : pcb_in_doc->zones) {
            if (kz.is_keepout || kz.outline_um.size() < 3) continue;
            const int ni = board.net_index(kz.net_name);
            for (const std::string& lname : kz.layers) {
                const int li = board.layer_index(lname);
                if (li < 0) continue;
                Plane pl;
                pl.net = ni;
                pl.layer = li;
                pl.generated = native_zone_is_teardrop(*pcb_in_doc, kz);
                pl.outline.reserve(kz.outline_um.size());
                for (const Vec2& p : kz.outline_um) pl.outline.push_back({p.x, -p.y});
                pl.windows = kz.cutouts_um;
                for (auto& ring : pl.windows)
                    for (Vec2& p : ring) p.y = -p.y;
                board.planes.push_back(std::move(pl));
            }
        }
    }
    if (!opt.initial_session.empty()) {
        try {
            const SesData ses = read_ses_file(opt.initial_session);
            const InitialSessionStats stats = apply_initial_session(board, ses, opt);
            for (const auto& w : stats.warnings) err << "warning: initial session: " << w << "\n";
            if (opt.verbose)
                err << "initial session: loaded " << stats.wires_loaded << " wires, " << stats.vias_loaded
                    << " vias from " << opt.initial_session << "\n";
        } catch (const ParseError& e) {
            err << "error: " << opt.initial_session << ": " << e.what() << "\n";
            return fail("input.invalid", opt.initial_session, e.what());
        } catch (const std::exception& e) {
            err << "error: " << e.what() << "\n";
            return fail("input.read", opt.initial_session, e.what());
        }
    }
    std::mutex err_mu;
    if (progress)
        opt.progress = [&err, &err_mu](const Progress& p) {
            std::lock_guard<std::mutex> lk(err_mu);
            err << "{\"progress\": " << json_str(p.phase) << ", \"pass\": " << p.pass << ", \"nets_in_conflict\": "
                << p.nets_in_conflict << ", \"routed\": " << p.routed << ", \"total\": " << p.total
                << ", \"expansions\": " << p.expansions << ", \"seconds\": " << p.seconds << "}\n";
        };
    std::optional<ScopedSignalStop> signal_guard;
    if (!memory) signal_guard.emplace();
    opt.cancel = [cancel_file, embedded = memory != nullptr]() {
        if (!embedded && stop_requested()) return true;
        if (!cancel_file.empty()) {
            std::error_code cancel_ec;
            return fs::exists(fs::path(cancel_file), cancel_ec);
        }
        return false;
    };
    if (opt.watchdog_s > 0.0) {
        opt.watchdog_log = [&err, &err_mu](const std::string& line) {
            std::lock_guard<std::mutex> lk(err_mu);
            err << line << "\n";
            err.flush();
        };
    }
    if (opt.verbose) {
        opt.log = [&err, &err_mu](const std::string& s) {
            std::lock_guard<std::mutex> lk(err_mu);
            err << s << "\n";
        };
        for (const auto& w : board.warnings) err << "warning: " << w << "\n";
        err << "board: " << board.layers.size() << " layers, " << board.nets.size() << " nets, " << board.pads.size()
            << " pads\n";
    }

    std::vector<std::string> dsn_rule_notes;
    if (clamp_net_class_min) {
        const auto& rules_path = pcb_in_doc ? pcb_in : input;
        try {
            if (!native_pcb_only) native_design_rules = load_kicad_design_rules(rules_path);
            dsn_rule_notes = clamp_net_class_minimums(board, native_design_rules);
        } catch (const std::exception& e) {
            err << "error: --clamp-net-class-min: " << e.what() << "\n";
            return fail("preflight.rules", rules_path, e.what());
        }
    }

    LiveViewServer live_server;
    struct LiveFlushGuard {
        LiveViewServer* s = nullptr;
        ~LiveFlushGuard() {
            if (s && s->running()) s->wait_for_final_delivery(600);
        }
    } live_flush{&live_server};
    if (opt.live) {
        std::string live_err;
        const auto before_live = std::chrono::steady_clock::now();
        if (!live_server.start(board, opt.live_port, &live_err, pcb_in_doc ? &*pcb_in_doc : nullptr)) {
            err << "error: live viewer failed to start on 127.0.0.1:" << opt.live_port << ": " << live_err << "\n";
            return fail("operation.failed", "live viewer", live_err);
        }
        cli_job_start += std::chrono::steady_clock::now() - before_live;
        if (live_hold) live_server.prepare_scene();
        err << "Live viewer: " << live_server.url() << "\n";
        opt.live = false;
        opt.live_view = &live_server;
    }

    std::unique_ptr<DruRuleEngine> compiled_dru;
    if (pcb_in_doc) {
        RuleJob rule_job;
        rule_job.stages = {RuleStage::Routing};
        if (audit_or_mutate) rule_job.stages.push_back(RuleStage::Audit);
        if (route_surface) rule_job.features.push_back(RuleFeature::SurfaceRouting);
        if (add_teardrops) rule_job.features.push_back(RuleFeature::Teardrops);
        if (parsed_plan && uses_channel_gap_rule(*parsed_plan)) rule_job.features.push_back(RuleFeature::Channels);
        if (parsed_plan && std::any_of(parsed_plan->stages.begin(), parsed_plan->stages.end(), [](const PlanStage& s) {
                return s.enabled && s.kind == PlanStageKind::DiffPairs;
            }))
            rule_job.features.push_back(RuleFeature::DiffPairStage);
        if (const auto code = stop_for_custom_rules(*pcb_in_doc, rule_job)) return *code;
        try {
            if (!clamp_net_class_min) {
                if (!native_pcb_only) native_design_rules = load_kicad_design_rules(pcb_in);
                warn_net_class_below_minimums(board, native_design_rules, opt, err);
            }
            if (protect_thermal_spokes) {
                const auto project = parse_dual_limit_project(load_companion_project(pcb_in).value_or("{}"));
                const auto trial = zone::trial_board(*pcb_in_doc, native_design_rules, project.min_resolved_spokes);
                const auto count = zone::protect_spokes(board, trial);
                err << "Reserved " << count << " thermal spokes. Check the final refill with KiCad.\n";
            }
        } catch (const std::exception& e) {
            err << "error: cannot read the rules of '" << pcb_in << "': " << e.what() << "\n";
            return fail("preflight.rules", pcb_in, e.what());
        }
        double native_hole_clr = opt.hole_clearance_um;
        if (!hole_clearance_set && native_design_rules.board_rules.min_hole_clearance_um &&
            *native_design_rules.board_rules.min_hole_clearance_um > 0.0) {
            native_hole_clr = std::max(native_hole_clr, *native_design_rules.board_rules.min_hole_clearance_um);
        }
        detail::apply_native_pad_clearances(board, *pcb_in_doc, native_hole_clr, opt.min_clearance_um);
        if (normalize || (!opt.protected_nets.empty() && !local_copper)) {
            detail::ExistingNormalizeOptions settings;
            settings.editable_wires = protection.editable_wires(board, opt);
            for (std::size_t i = 0; i < settings.editable_wires.size(); ++i) {
                if (!settings.editable_wires[i]) continue;
                const auto& name = board.nets[board.fixed_wires[i].net].name;
                const auto matches = [&](const auto& pattern) { return glob_match(pattern, name); };
                const bool excluded = !unrestricted_stage && !plan_selection.empty() &&
                    std::none_of(plan_selection.begin(), plan_selection.end(), matches) &&
                    std::find(opt.reroute_nets.begin(), opt.reroute_nets.end(), name) == opt.reroute_nets.end();
                if (excluded || std::any_of(plan_protection.begin(), plan_protection.end(), matches))
                    settings.editable_wires[i] = 0;
            }
            settings.edge_clearance_um = opt.edge_clearance_um;
            settings.hole_clearance_um = native_hole_clr;
            settings.min_clearance_um = opt.min_clearance_um;
            detail::normalize_existing_copper(board, settings);
        }
        const std::string raw_dru = load_companion_dru_text(pcb_in);
        if (route_surface) {
            try {
                const auto dsn_dru = load_companion_dru_text(input);
                if (!dsn_dru.empty() && dsn_dru != raw_dru)
                    throw std::invalid_argument("--route-surface: The DSN and board custom rules differ.");
                const auto dsn_project = fs::path(input).replace_extension(".kicad_pro");
                const auto pcb_project = fs::path(pcb_in).replace_extension(".kicad_pro");
                const auto project = read_file(pcb_project.string());
                if (read_file(dsn_project.string()) != project)
                    throw std::invalid_argument("--route-surface: The DSN and board project files differ.");
                surface.emplace(board, *pcb_in_doc, insulation, native_design_rules, raw_dru, opt);
                surface->check_project(project);
            } catch (const std::exception& e) {
                err << "error: " << e.what() << "\n";
                return fail("preflight.rules", pcb_in, e.what());
            }
        }
        bool has_kelvin_group = false;
        bool has_keepout_zone = false;
        for (const auto& ch : pcb_in_doc->root.items) {
            if (!ch.is_list) continue;
            if (ch.head() == "group" && ch.items.size() >= 2 && !ch.items[1].is_list) {
                std::string kref, kpad;
                if (parse_kelvin_group_name(ch.items[1].atom, kref, kpad)) {
                    has_kelvin_group = true;
                }
            } else if (ch.head() == "zone" && ch.find("keepout") != nullptr) {
                has_keepout_zone = true;
            }
        }
        const bool track_targets = parsed_plan && std::any_of(parsed_plan->stages.begin(), parsed_plan->stages.end(),
            [](const PlanStage& s) {
                const auto* route = std::get_if<RouteStageParams>(&s.params);
                return s.enabled && route && !route->track_targets.empty();
            });
        if ((!native_pcb_only && (!raw_dru.empty() || has_keepout_zone)) ||
            has_kelvin_group || policy_flag_set || track_targets) {
            DruEngineConfig dcfg;
            dcfg.raw_dru_text = raw_dru;
            dcfg.layer_cost_multipliers = opt.layer_cost_multipliers;
            dcfg.net_layer_restrictions = opt.net_layer_restrictions;
            dcfg.keep_away_rules = opt.keep_away_rules;
            dcfg.no_neckdown_classes = opt.no_neckdown_classes;
            for (const auto& pa : opt.protected_areas) {
                if (kicad_pcb_has_zone_named(*pcb_in_doc, pa.zone)) dcfg.protected_areas.push_back(pa);
            }
            dcfg.escalation = opt.escalation;
            try {
                compiled_dru =
                    std::make_unique<DruRuleEngine>(DruRuleEngine::compile(*pcb_in_doc, native_design_rules, dcfg));
                for (const auto& w : compiled_dru->warnings()) err << "warning: dru: " << w << "\n";
                if (!compiled_dru->ok()) {
                    if (route_surface || stop_on_ignored_rule || compiled_dru->has_fatal_errors()) {
                        for (const auto& e : compiled_dru->errors()) err << "error: dru: " << e << "\n";
                        return fail("preflight.rules", pcb_in, compiled_dru->errors().front());
                    }
                    for (const auto& e : compiled_dru->errors()) err << "warning: dru: " << e << "\n";
                }
                opt.dru_engine = compiled_dru.get();
                // Give the search the values that the check uses.
                if (const auto holes = compiled_dru->net_hole_distances()) {
                    opt.hole_to_hole_um = std::max(opt.hole_to_hole_um, holes->same_um);
                    opt.hole_to_hole_other_net_um = std::max(opt.hole_to_hole_other_net_um, holes->other_um);
                }
            } catch (const std::exception& e) {
                err << "error: failed to compile DRU rules for '" << pcb_in << "': " << e.what() << "\n";
                return fail("preflight.rules", pcb_in, e.what());
            }
        }
    } else {
        // DSN path without --pcb-in: check companion .kicad_pro minimums and report any
        // companion .kicad_dru custom rules that did not reach the router (plan item 385).
        if (!clamp_net_class_min) {
            std::optional<std::string> project;
            try {
                project = load_companion_project(input);
            } catch (const std::exception& e) {
                err << "error: " << e.what() << "\n";
                return fail("preflight.rules", input, e.what());
            }
            if (project) {
                try {
                    warn_net_class_below_minimums(board, parse_kicad_project_rules(*project), opt, err);
                } catch (const std::exception& e) {
                    err << "warning: cannot check the net class minimums of '" << input << "': " << e.what() << "\n";
                }
            }
        }
        const std::string dsn_dru = load_companion_dru_text(input);
        if (!dsn_dru.empty()) {
            const DsnCustomRuleReport dsn_rep = analyze_dsn_custom_rules(dsn_dru, board, opt, floors);
            for (const std::string& msg : dsn_rep.messages) {
                const std::string line = detail::single_line(msg);
                err << "warning: " << line << "\n";
                dsn_rule_notes.push_back(line);
            }
            if (require_complete && (!dsn_rep.unreached_rule_names.empty() || !dsn_rep.file_error.empty())) {
                err << "error: Cannot verify all DSN rules.\n";
                return fail("preflight.rules", input, "Cannot verify all DSN rules.");
            }
        }
    }

    if (!preroute_file.empty()) {
        const char* code = "input.read";
        try {
            const auto bytes = read_file(preroute_file);
            code = "input.invalid";
            detail::apply_preroute_json(board, bytes, opt);
        } catch (const std::exception& e) {
            err << "error: --preroute '" << preroute_file << "': " << e.what() << "\n";
            return fail(code, preroute_file, e.what());
        }
    }
    std::string via_in_pad_note;
    if (fab_profile && (!fab_profile->is_user_supplied() || !fab_profile->via_protection_types.empty())) {
        // A new via states nothing, so it takes the type of the board.
        const ViaProtection new_via = pcb_in_doc ? pcb_in_doc->via_defaults : KiCadPcb{}.via_defaults;
        if (!fab_profile->permits_via_in_pad(new_via)) {
            board.forbid_via_in_pad = true;
            via_in_pad_note = "no new via goes in a pad: a via in a pad must be IPC-4761 type VII. New vias have type " +
                              via_protection_label(new_via) + ", and profile " + fab_profile->id +
                              (fab_profile->offers(ViaProtectionType::VII) ? " offers" : " does not offer") + " type VII" +
                              (fab_profile->via_protection_confirmed ? "" : " (no dated source confirms this)");
        }
    }
    if (cuts_only) {
        const std::string json = "{\"cut_audit\":" + cuts::audit_json(board, {}, opt, cut_options) + "}\n";
        if (report.empty()) out << json;
        else if (!write_atomic_bytes(report, json, route_protected_inputs, "report", err)) return kExitError;
        return kExitOk;
    }
    if (estimate_only) {
        try {
            const RouteResourceEstimate est = estimate_route_resources(board, opt);
            const std::string json = estimate_json(est);
            if (!report.empty()) {
                if (!check_no_path_alias(report, "--report", route_protected_inputs, err)) return kExitUsage;
                std::string werr;
                if (!write_file_atomic(fs::path(report), json + "\n", &werr)) {
                    err << "error: " << werr << "\n";
                    return fail("output.write", report, werr);
                }
                if (job) job->artifacts["report"] = report;
            }
            out << estimate_text(est);
            return kExitOk;
        } catch (const std::exception& e) {
            err << "error: --estimate: " << e.what() << "\n";
            return fail("input.invalid", primary_input, e.what());
        }
    }
    std::unique_ptr<detail::CompleteRoute> complete;
    std::vector<detail::FileUpdate> route_files;
    if (require_complete) {
        try {
            if (!output.empty()) route_files.emplace_back(out_path);
            complete = std::make_unique<detail::CompleteRoute>(board, opt, pcb_out.empty() ? nullptr : &*pcb_in_doc);
            if (!pcb_out.empty()) {
                route_files.emplace_back(pcb_out);
                complete->rules = native_design_rules;
                apply_cli_rule_floors_to_audit(true, complete->rules, complete->audit);
                complete->audit.raw_dru_text = load_companion_dru_text(pcb_in);
            }
        } catch (const std::exception& e) {
            err << "error: --require-complete: " << e.what() << "\n";
            return fail("input.read", primary_input, e.what());
        }
    }
    std::unique_ptr<CheckpointWriter> ckpt;
    RouterOptions route_opt = opt;
    std::optional<AiRoutingGuidance::NetOrder> guidance;
    constexpr auto unused_alpha = "--ai-guide-alpha has no effect without --ai-guide";
    if (guide_alpha_explicit && !ai_guide) {
        dsn_rule_notes.emplace_back(unused_alpha);
        err << "warning: " << dsn_rule_notes.back() << "\n";
    }
    if (ai_guide && guide_alpha > 0) {
        guidance = guided_order(board, guide_alpha);
        if (guidance->reordered_nets)
            for (const auto& net : guidance->order) route_opt.bus_net_order_override.push_back(net.net_id);
    }
    // A resumed plan or conflict trace must identify the same priority
    // policy. Preserve the original options bytes when guidance is bypassed.
    const auto route_options_json = [&](const NativeCheckpointOptionContext& ctx) {
        auto json = build_native_checkpoint_options_json(route_opt, ctx);
        if (guidance) {
            std::ostringstream extra;
            extra.imbue(std::locale::classic());
            extra << ", \"ai_guide_alpha\": " << std::setprecision(17) << guide_alpha;
            json.insert(json.rfind('}'), extra.str());
        }
        return json;
    };
    std::vector<std::string> pareto_rows;
    if (portfolio_pareto) {
        route_opt.on_portfolio_choice = [&](const PortfolioChoice& choice, const RouteResult& result) {
            std::ostringstream ses;
            write_ses(ses, board, result, out_path.filename().string(), in_path.filename().string());
            const std::string bytes = ses.str();
            std::ostringstream row;
            row.imbue(std::locale::classic());
            row << R"({"attempt_index":)" << choice.attempt_index
                << R"(,"open_connections":)" << choice.open_connections
                << R"(,"via_count":)" << choice.via_count
                << R"(,"total_length_nm":)" << choice.wirelength_nm
                << R"(,"is_default_selection":)" << std::boolalpha << choice.is_default_selection
                << R"(,"connections":)" << result.connections
                << R"(,"nets_complete":)" << result.nets_complete
                << R"(,"nets_to_route":)" << result.nets_to_route
                << R"(,"ses_sha256":)" << json_str(input_sha256(bytes))
                << R"(,"ses":)" << json_str(bytes) << '}';
            pareto_rows.push_back(row.str());
        };
    }
    route_opt.initial_session.clear();
    route_opt.protected_areas.clear();
    detail::configure_live_clock(route_opt);
    if (route_opt.time_limit_s > 0.0 && !route_opt.time_limit_start) {
        route_opt.time_limit_start = cli_job_start;
    }
    if (!replay_wave_file.empty()) {
        try {
            const WaveRecord wave = decode_wave(read_file(replay_wave_file));
            const WaveReplay replay = replay_wave(board, route_opt, wave);
            for (const auto& line : replay.differences) out << line << "\n";
            if (!replay.grids_match) out << "a map in the file is not the one of the live run\n";
            out << "wave " << wave.wave << " (pass " << wave.pass + 1 << "): " << replay.searches << " searches, "
                << replay.expansions << " expansions, " << replay.mismatched << " searches differ\n";
            return replay.ok() ? kExitOk : kExitError;
        } catch (const std::exception& e) {
            err << "error: --replay-wave " << json_str(replay_wave_file) << ": " << e.what() << "\n";
            return fail("operation.failed", replay_wave_file, e.what());
        }
    }
    if (!record_wave_file.empty()) {
        wave_capture.sink = [&](const WaveRecord& wave) {
            if (!write_output(record_wave_file, encode_wave(wave), route_protected_inputs, "wave"))
                throw std::runtime_error("cannot write the wave file");
            std::lock_guard<std::mutex> lk(err_mu);
            err << "wave " << wave.wave << " (pass " << wave.pass + 1 << "): " << wave.searches.size()
                << " searches recorded\n";
        };
        route_opt.wave_capture = &wave_capture;
    }
    if (plan_native_ckpt_active) {
        // Stage-boundary native plan checkpoints replace pass-level .ses checkpoints so each
        // completed stage writes a consistent board and state pair without changing route results.
        route_opt.checkpoint = false;
    } else if (opt.checkpoint && !output.empty()) {
        std::function<void(const std::string&)> ckpt_info_log;
        if (opt.verbose) {
            ckpt_info_log = [&err, &err_mu](const std::string& s) {
                std::lock_guard<std::mutex> lk(err_mu);
                err << s << "\n";
            };
        }
        std::function<void(const std::string&)> ckpt_err_log = [&err, &err_mu](const std::string& s) {
            std::lock_guard<std::mutex> lk(err_mu);
            err << "warning: " << s << "\n";
        };
        ckpt = std::make_unique<CheckpointWriter>(board, out_path, out_path.filename().string(),
                                                  in_path.filename().string(), std::move(ckpt_info_log),
                                                  std::move(ckpt_err_log), /*write_to_disk=*/true);
        route_opt.on_checkpoint = [&board, &opt, &ckpt](const RouteResult& snap, const std::string& stage, int pass) {
            if (stage == "invalidate") {
                ckpt->invalidate();
                return;
            }
            const bool finalized =
                (stage == "final") ||
                (stage.rfind("portfolio:", 0) == 0 && stage.find('/') == std::string::npos);
            if (!finalized) {
                RouteResult clean = snap;
                const int viols = strip_conflicting_nets_for_checkpoint(board, clean, opt);
                ckpt->consider(clean, score_route_result(clean, viols, /*finalized=*/false), stage, pass);
            } else {
                const int viols = static_cast<int>(verify_routes(board, snap, opt).size());
                ckpt->consider(snap, score_route_result(snap, viols, /*finalized=*/true), stage, pass);
            }
        };
    }

    const auto select_session_checkpoint = [&](RouteResult& res) {
        const int final_viols = static_cast<int>(verify_routes(board, res, opt).size());
        const CheckpointScore final_score = score_route_result(res, final_viols, /*finalized=*/!res.stopped_early);
        const bool needs_finalized_extras = res.power_planes.enabled || res.current_sizing.enabled || opt.auto_planes ||
                                            opt.power_stage_pours || !opt.zone_families.empty() ||
                                            !opt.plane_specs.empty() || !opt.net_currents.empty() ||
                                            !opt.widen_kept.empty();
        // A session with planes or current limits needs the data from a complete pass.
        const auto score = needs_finalized_extras ? ckpt->best_finalized_score() : ckpt->best_score();
        if (!checkpoint_better(score, final_score)) return false;
        auto best = needs_finalized_extras ? ckpt->best_finalized_result() : ckpt->best_result();
        if (!best) return false;
        const auto stage = needs_finalized_extras ? ckpt->best_finalized_stage() : ckpt->best_stage();
        res.nets = std::move(best->nets);
        res.used_fab_floor_escalation = best->used_fab_floor_escalation;
        res.escalated_nets = std::move(best->escalated_nets);
        res.escalation_report_json = std::move(best->escalation_report_json);
        res.connections = best->connections;
        res.nets_to_route = best->nets_to_route;
        res.connections_routed = best->connections_routed;
        res.connections_existing = best->connections_existing;
        res.nets_complete = best->nets_complete;
        res.fixed_wire_removed = std::move(best->fixed_wire_removed);
        res.fixed_via_removed = std::move(best->fixed_via_removed);
        res.fixed_wire_kept_parts = std::move(best->fixed_wire_kept_parts);
        res.power_planes = std::move(best->power_planes);
        res.current_sizing = std::move(best->current_sizing);
        res.widen_kept = std::move(best->widen_kept);
        res.notes.push_back("checkpoint: kept better earlier checkpoint from " + stage);
        return true;
    };

    NativePlanCheckpointConfig native_ckpt_cfg;
    NativeCheckpointRunnerState resumed_ckpt_state;
    RouteResult res;
    std::optional<PlanExecutionReport> plan_exec_report;
    const bool use_plan_runner = autoroute || parsed_plan.has_value();
    if (rescue && (use_plan_runner || conflict_path || fab_recommended || opt.max_expansions)) {
        err << "error: --relax-rescue requires a standard route without an expansion limit.\n";
        return kExitUsage;
    }
    const std::optional<RoutingPlan> active_plan_to_run =
        (use_plan_runner || !save_plan_file.empty())
            ? std::optional<RoutingPlan>(parsed_plan ? *parsed_plan : build_cli_autoroute_plan(opt))
            : std::nullopt;
    detail::clear_last_page_stats();
    try {
        if (use_plan_runner) {
            RoutingPlanRunnerOptions runner_opt;
            runner_opt.base_options = route_opt;
            if (ckpt) runner_opt.select_session_checkpoint = select_session_checkpoint;
            if (pcb_in_doc) runner_opt.guide_board = &*pcb_in_doc;
            runner_opt.use_route_via_reduction = parsed_plan.has_value();
            if (fab_profile) runner_opt.fab_profile = fab_profile->id;
            std::optional<NativePlanInputs> native_inputs;
            std::string companion_pro_bytes;
            bool companion_pro_exists = false;
            if (!pcb_in.empty()) {
                if (auto project = load_companion_project(pcb_in)) {
                    companion_pro_exists = true;
                    companion_pro_bytes = std::move(*project);
                }
            }
            if (native_plan || (pcb_in_doc && !opt.skip_nets.empty())) {
                if (native_plan) print_outline_warnings(*pcb_in_doc, err);
                auto rules = std::move(native_design_rules);
                UnifiedAuditOptions audit;
                apply_cli_rule_floors_to_audit(true, rules, audit);
                native_inputs.emplace(
                    NativePlanInputs{*pcb_in_doc, std::move(rules), audit.teardrops, companion_pro_bytes,
                                     load_companion_dru_text(pcb_in)});
                native_inputs->diff_staggered_crossover = diff_staggered_crossover;
                runner_opt.native = &*native_inputs;
                if (!native_plan || ckpt) {
                    runner_opt.render_for_pour_check = [&](const RouteResult& result) {
                        return pcb_in_doc->write_with_edits(build_non_native_pcb_edits(*pcb_in_doc, board, result, opt));
                    };
                }
            }
            if (plan_native_ckpt_active) {
                NativeCheckpointInputs ckpt_inputs;
                ckpt_inputs.dsn_sha256 = input_sha256(raw_dsn_bytes);
                ckpt_inputs.pcb_in_sha256 = input_sha256(pcb_in_doc->raw_text);
                ckpt_inputs.kicad_pro_present = companion_pro_exists;
                if (companion_pro_exists) ckpt_inputs.kicad_pro_sha256 = input_sha256(companion_pro_bytes);
                const fs::path dru_path = fs::path(pcb_in).replace_extension(".kicad_dru");
                if (fs::exists(dru_path)) {
                    ckpt_inputs.kicad_dru_present = true;
                    ckpt_inputs.kicad_dru_sha256 = input_sha256(read_file(dru_path.string()));
                }
                const std::string canonical_plan_json = canonical_checkpoint_plan_json(*active_plan_to_run);
                ckpt_inputs.plan_file_present = !plan_file.empty();
                ckpt_inputs.plan_json_sha256 =
                    input_sha256(plan_file.empty() ? canonical_plan_json : raw_plan_bytes);
                ckpt_inputs.plan_canonical_sha256 = input_sha256(canonical_plan_json);
                if (!currents_file.empty()) {
                    ckpt_inputs.companion_files["currents"] = input_sha256(read_file(currents_file));
                }
                if (!preroute_file.empty()) {
                    ckpt_inputs.companion_files["preroute"] = input_sha256(read_file(preroute_file));
                }
                if (!eco_in_file.empty()) {
                    ckpt_inputs.companion_files["eco_in"] = input_sha256(read_file(eco_in_file));
                }
                if (!opt.initial_session.empty()) {
                    ckpt_inputs.companion_files["initial_session"] = input_sha256(read_file(opt.initial_session));
                }
                if (!fab_limits_file.empty()) {
                    ckpt_inputs.companion_files["fab_limits_file"] = input_sha256(read_file(fab_limits_file));
                }

                NativeCheckpointOptionContext opt_ctx;
                opt_ctx.native_plan = native_plan;
                opt_ctx.autoroute = autoroute;
                opt_ctx.use_route_via_reduction = runner_opt.use_route_via_reduction;
                opt_ctx.pour_layer_cost = pour_layer_cost;
                opt_ctx.normalize_existing = normalize;
                opt_ctx.stop_on_ignored_rule = stop_on_ignored_rule;
                opt_ctx.clamp_net_class_min = clamp_net_class_min;
                opt_ctx.add_teardrops = add_teardrops;
                opt_ctx.diff_staggered_crossover = diff_staggered_crossover;
                opt_ctx.repair_hygiene = repair_hygiene;
                if (fab_profile) opt_ctx.fab_profile = fab_profile->id;
                opt_ctx.rule_floors = floors;
                opt_ctx.via_spans = via_spans;
                opt_ctx.guide_layers = guide_layers;

                const std::string canonical_opts = route_options_json(opt_ctx);
                const std::string opts_sha = input_sha256(canonical_opts);

                if (!resume_file.empty() && !wants_bypass_reserve(active_plan_to_run->decoupling_loops)) {
                    std::string ckpt_err;
                    if (!load_and_verify_native_checkpoint(fs::path(resume_file), board, *active_plan_to_run,
                                                           ckpt_inputs, canonical_opts, resumed_ckpt_state,
                                                           ckpt_err)) {
                        err << "error: --resume '" << resume_file << "': " << ckpt_err << "\n";
                        return fail("input.invalid", resume_file, ckpt_err);
                    }
                    native_ckpt_cfg.resume_state = &resumed_ckpt_state;
                }
                native_ckpt_cfg.write_checkpoints = plan_native_ckpt_write;
                native_ckpt_cfg.pcb_out_path = fs::path(pcb_out);
                native_ckpt_cfg.state_json_path = default_native_checkpoint_path(fs::path(pcb_out));
                native_ckpt_cfg.inputs = std::move(ckpt_inputs);
                native_ckpt_cfg.canonical_options_json = canonical_opts;
                native_ckpt_cfg.options_sha256 = opts_sha;
                if (!native_plan) {
                    native_ckpt_cfg.render_pcb = [&](const Board& b, const RouteResult& r, const std::string&) {
                        return pcb_in_doc->write_with_edits(build_non_native_pcb_edits(*pcb_in_doc, b, r, opt));
                    };
                }
                runner_opt.checkpoint = &native_ckpt_cfg;
            }
            if (opt.threads > 0) runner_opt.threads_override = opt.threads;
            RoutingPlanRunner runner(std::move(runner_opt));
            PlanExecutionReport prep = runner.run(board, *active_plan_to_run);
            if (!prep.validation_errors.empty()) {
                for (const auto& ve : prep.validation_errors) {
                    err << "error: plan validation: " << ve.format() << "\n";
                }
                return kExitUsage;
            }
            if (native_plan) {
                for (const auto& stage : prep.stages) {
                    if (stage.rolled_back) err << "plan stage " << stage.id << ": " << stage.rollback_reason << "\n";
                    if (stage.partial) err << "plan stage " << stage.id << ": partial success: " << stage.error << "\n";
                }
            }
            // Later stages and checkpoint selection can both replace the copper from the first route.
            prep.result.audit = detail::audit_copper(board, prep.result, route_opt);
            print_bypass_trials(prep.bypass_trials);
            res = prep.result;
            plan_exec_report = std::move(prep);
        } else if (!live_record.empty()) {
            std::ofstream stream(job_path(live_record), std::ios::binary);
            if (!stream) {
                err << "error: cannot open the live recording.\n";
                return fail("output.write", live_record, "Cannot open the live recording.");
            }
            LiveRecording recording(stream, opt.live_view);
            route_opt.live_events = &recording.queue;
            res = route_board(board, route_opt);
            route_opt.live_events = nullptr;
            const auto problem = recording.finish();
            stream.close();
            if (!problem.empty() || !stream) {
                err << "error: incomplete live recording: " << problem << "\n";
                // Keep the routed session even if the observer lost events.
                recording_failed = true;
            } else if (!report.empty()) status.completed.push_back(live_record);
        } else if (conflict_path) {
            NativeCheckpointOptionContext ctx;
            ctx.rule_floors = floors;
            ctx.via_spans = via_spans;
            ctx.guide_layers = guide_layers;
            ctx.clamp_net_class_min = clamp_net_class_min;
            ctx.normalize_existing = normalize;
            ctx.pour_layer_cost = pour_layer_cost;
            if (fab_profile) ctx.fab_profile = fab_profile->id;
            grid_router::ConflictReplay replay(input_sha256(raw_dsn_bytes),
                input_sha256(route_options_json(ctx)));
            if (route_opt.profile_nets && !report.empty()) route_trace.emplace();
            res = replay.route(board, route_opt, route_trace ? &*route_trace : nullptr);
            std::ostringstream json;
            replay.write_json(json);
            if (!write_atomic_bytes(*conflict_path, json.str(), route_protected_inputs, "conflict replay", err))
                return fail("output.write", conflict_replay_file, "Cannot write the conflict record.");
            if (!report.empty()) status.completed.push_back(conflict_replay_file);
            err << "conflict replay storage: " << replay.storage_bytes() << " bytes\n";
        } else if (fab_recommended) {
            const auto profile = fab_profile.value_or(default_fab_capability_profile(static_cast<int>(board.layers.size())));
            res = route_with_fab_margins(board, *pcb_in_doc, route_opt, profile);
        } else {
            res = route_board(board, route_opt);
        }
    } catch (const std::exception& e) {
        err << "error: routing failed: " << e.what() << "\n";
        return fail("operation.failed", input, e.what());
    }
    if (opt.self_check) {
        const auto& check = res.work.self_check;
        err << "self-check: " << check.runs << " comparisons, " << check.failures() << " failures\n";
        if (check.failures() != 0) return fail("operation.failed", input, "The routing self-check failed.");
    }
    if (!save_plan_file.empty()) {
        const std::string plan_json = serialize_routing_plan_json(*active_plan_to_run);
        if (!write_output(save_plan_file, plan_json, route_protected_inputs, "routing plan")) {
            return fail("output.write", save_plan_file, "Cannot write the plan.");
        }
    }
    const auto append_route_notes = [&] {
        for (const std::string& note : dsn_rule_notes) res.notes.push_back(note);
        if (stop_requested()) res.notes.push_back(require_complete ? "Interrupted. No route files saved."
                                                                   : "interrupted by signal; flushed best routed session");
    };
    const bool post_route = variant_portfolio || rescue;
    if (!post_route) append_route_notes();
    if (ckpt && !plan_exec_report && select_session_checkpoint(res)) res.audit = detail::audit_copper(board, res, opt);
    // Compare each variant with the same session that a normal run writes after checkpoint recovery.
    std::optional<VariantPortfolioReport> variant_portfolio_report;
    if (post_route) {
        try {
            if (variant_portfolio) {
                auto run = select_route_variants(board, route_opt, std::move(res));
                res = std::move(run.result);
                variant_portfolio_report = std::move(run.report);
            }
            if (rescue) relax_rescue(board, res, route_opt, rescue_options);
            append_route_notes();
        } catch (const std::exception& e) {
            err << "error: routing failed: " << e.what() << "\n";
            return fail("operation.failed", input, e.what());
        }
    }
    // A plan already has these counts. The report, the audit and the exit code use them.
    detail::PourCheck pour_check;
    const auto check_final_pours = [&](const std::string* edited) {
        pour_check = {};
        if (pcb_in_doc && detail::has_skipped_pour(board, opt, res)) {
            try {
                const NativePlanInputs inputs{*pcb_in_doc, {}, {}, load_companion_project(pcb_in).value_or(""),
                                              load_companion_dru_text(pcb_in)};
                const auto text = edited ? *edited : pcb_in_doc->write_with_edits(build_non_native_pcb_edits(*pcb_in_doc, board, res, opt));
                pour_check = check_pour_connections(board, inputs, "kicad-cli", text, opt.cancel);
            } catch (const std::exception& e) {
                res.notes.push_back(std::string("Cannot verify the pour connections. ") + e.what());
            }
        }
        detail::count_skipped_nets(board, opt, res, &pour_check);
    };
    if (plan_exec_report) {
        pour_check.pcb_text = std::move(plan_exec_report->checked_pcb_text);
    } else {
        check_final_pours(nullptr);
    }
    const auto rule_checks = plan_exec_report ? plan_exec_report->rule_checks : check_fab_rules(board, res, opt);
    if (rule_checks.requested != FabTier::None) {
        err << "fab tier " << fab_tier_name(rule_checks.requested)
            << ": original router findings=" << rule_checks.original_findings.size()
            << ", disclosed router findings=" << rule_checks.disclosed_findings.size()
            << ", original KiCad DRC unchecked\n";
        if (plan_exec_report) {
            plan_exec_report->rule_checks = rule_checks;
            plan_exec_report->ok = false;
            if (rule_checks.failed()) plan_exec_report->verdict = PlanVerdict::DrcFailed;
        }
    }
    const detail::PageStats* page_diag = nullptr;
    if (res.large_pages.requested) {
        const auto& last = detail::last_page_stats();
        if (last && last->requested == res.large_pages.requested && last->status == res.large_pages.status &&
            static_cast<long long>(last->page_bytes) == res.large_pages.page_bytes &&
            static_cast<long long>(last->bytes) == res.large_pages.bytes &&
            static_cast<long long>(last->large_bytes) == res.large_pages.large_bytes &&
            last->arrays.size() == res.large_pages.arrays.size())
            page_diag = &(*last);
    }

    if (memory) {
        // The native rule engine and CLI callbacks are valid only inside this job.
        const bool clear = verify_routes(board, res, opt).empty();
        memory->output = {std::move(board), std::move(res), clear};
        return kExitOk;
    }

    // Render the session in memory first so a write/format error never truncates an existing file.
    // Always write via sibling temp file + atomic rename; perform durable fsync/_commit + POSIX
    // parent-dir sync only when --checkpoint is active or flushing after a stop signal so ordinary
    // non-checkpointed runs preserve their unchanged I/O overhead.
    std::vector<SwapMove> swap_was_is_moves;
    if (!swap_was_is_file.empty()) {
        std::string was_is_text;
        try {
            was_is_text = read_file(swap_was_is_file);
        } catch (const std::exception& e) {
            err << "error: --swap-was-is '" << swap_was_is_file << "': " << e.what() << "\n";
            return fail("input.read", swap_was_is_file, e.what());
        }
        try {
            swap_was_is_moves = parse_swap_was_is_json(was_is_text);
        } catch (const std::exception& e) {
            err << "error: --swap-was-is '" << swap_was_is_file << "': " << e.what() << "\n";
            return fail("input.invalid", swap_was_is_file, e.what());
        }
    }
    std::string text;
    if (!output.empty() || require_complete || surface) {
        std::ostringstream ses;
        try {
            write_ses(ses, board, res, output.empty() ? "native.ses" : out_path.filename().string(),
                      in_path.filename().string(), swap_was_is_moves);
        } catch (const std::exception& e) {
            err << "error: " << e.what() << "\n";
            return fail("output.write", output.empty() ? pcb_out : output, e.what());
        }
        text = ses.str();
    }
    std::string checked_pcb;
    if (surface) {
        try {
            checked_pcb = pcb_in_doc->write_with_edits(build_non_native_pcb_edits(*pcb_in_doc, board, res, opt));
            surface->check_output(board, opt, res, text, read_kicad_pcb(checked_pcb));
        } catch (const std::exception& e) {
            err << "error: " << e.what() << "\n";
            return fail("operation.failed", pcb_in, e.what());
        }
        err << "surface queries=" << surface->queries << ", rejections=" << surface->rejections << "\n";
    }
    const bool durable_sync = opt.checkpoint || stop_requested();
    std::string write_err;
    bool target_replaced = false;
    if (!output.empty() && preview_net.empty()) {
        if (require_complete) {
            route_files.front().candidate = &text;
        } else if (!write_file_atomic(out_path, text, &write_err, &target_replaced, durable_sync)) {
            err << "error: " << write_err << (target_replaced ? "\n" : " (existing output left unchanged)\n");
            return fail("output.write", output, write_err);
        }
        if (job && !require_complete) job->artifacts["session"] = output;
        if (!require_complete && !report.empty()) status.completed.push_back(output);
    }

    std::vector<ViaProtectionFinding> via_protection_findings;
    if (pcb_in_doc && pcb_out.empty()) via_protection_findings = uncarried_via_protection(*pcb_in_doc, "the session file");
    std::optional<UnifiedAuditResult> post_route_audit;
    std::string pcb_bytes, hr_bytes;
    if ((!pcb_out.empty() || audit_or_mutate) && pcb_in_doc) {
        try {
            if (surface) pcb_bytes = std::move(checked_pcb);
            else pcb_bytes = native_plan
                            ? std::move(plan_exec_report->native_pcb_text)
                            : pcb_in_doc->write_with_edits(build_non_native_pcb_edits(*pcb_in_doc, board, res, opt, &res));
        } catch (const std::exception& e) {
            err << "error: cannot format native .kicad_pcb '" << pcb_out << "': " << e.what() << "\n";
            return fail("output.write", pcb_out, e.what());
        }
        fs::path cpro(pcb_in);
        cpro.replace_extension(".kicad_pro");
        fs::path cdru(pcb_in);
        cdru.replace_extension(".kicad_dru");
        std::vector<fs::path> protected_inputs = {in_path, fs::path(pcb_in), cpro, cdru};
        if (!currents_file.empty()) protected_inputs.emplace_back(currents_file);
        if (!opt.initial_session.empty()) protected_inputs.emplace_back(opt.initial_session);
        for (const auto& lf : list_file_inputs) protected_inputs.push_back(lf);
        bool post_route_pcb_mutated = false;
        if (audit_or_mutate) {
            try {
                KiCadPcb routed_pcb = read_kicad_pcb(pcb_bytes);
                KiCadDesignRules design_rules = load_kicad_design_rules(pcb_in);
                UnifiedAuditOptions uopt;
                uopt.board_audit.hygiene.net_currents = opt.net_currents;
                uopt.decoupling.max_distance_mm_by_class = decoupling_limits;
                uopt.board_name = fs::path(pcb_in).stem().string();
                uopt.fab_drills.max_drill_um = max_drill_mm * 1000.0;
                uopt.board_audit.via_stubs = via_stubs;
                uopt.fab_drills.max_aspect_ratio = max_drill_aspect;
                uopt.board_audit.min_inside_radius_um = min_inside_radius_um;
                uopt.board_audit.fab_profile = fab_profile;
                uopt.board_audit.post_route = true;
                uopt.apply_hygiene_repairs = repair_hygiene;
                uopt.apply_teardrops = add_teardrops;
                uopt.raw_dru_text = load_companion_dru_text(pcb_in);
                uopt.board_audit.impedance_request.target_z0_ohm = 50.0;
                uopt.board_audit.impedance_request.target_zdiff_ohm = 100.0;
                uopt.board_audit.si.audit_all_signal_nets_for_ref_and_return = true;
                uopt.board_audit.si.reference_transition_max_distance_um = transition_limit_um;
                if (return_cap_frequency_hz)
                    uopt.board_audit.si.return_cap_frequency_hz = *return_cap_frequency_hz;
                if (return_cap_max_impedance_ohm)
                    uopt.board_audit.si.return_cap_max_impedance_ohm = *return_cap_max_impedance_ohm;
                if (plane_edge_h) {
                    uopt.board_audit.signal_boundaries.plane_edge_limit_h = *plane_edge_h;
                    uopt.board_audit.signal_boundaries.plane_edge_limit_user_set = true;
                }
                if (board_edge_h) {
                    uopt.board_audit.signal_boundaries.board_edge_limit_h = *board_edge_h;
                    uopt.board_audit.signal_boundaries.board_edge_limit_user_set = true;
                }
                uopt.board_audit.assembly_placement.assembler_profile = assembler_profile;
                if (solder_heat_near_mm) uopt.board_audit.assembly_placement.solder_heat_near_mm = *solder_heat_near_mm;
                if (hole_head_clear_mm) uopt.board_audit.assembly_placement.hole_head_clear_mm = *hole_head_clear_mm;
                if (cap_stress_mm) uopt.board_audit.assembly_placement.cap_stress_mm = *cap_stress_mm;
                if (cap_stress_angle_deg) uopt.board_audit.assembly_placement.cap_stress_angle_deg = *cap_stress_angle_deg;
                if (cap_stress_min_size_mm) uopt.board_audit.assembly_placement.cap_stress_min_size_mm = *cap_stress_min_size_mm;
                apply_cli_rule_floors_to_audit(true, design_rules, uopt);
                uopt.board_audit.density_fills_stale = true;
                uopt.board_audit.net_bounds = std::move(net_bounds);
                uopt.board_audit.insulation = std::move(insulation);
                if (!copper_overlap.empty()) {
                    uopt.board_audit.copper_overlap = std::move(copper_overlap);
                } else if (parsed_plan && !parsed_plan->copper_overlap.empty()) {
                    uopt.board_audit.copper_overlap = parsed_plan->copper_overlap;
                }
                if (!xsignals_cfg.empty()) {
                    uopt.board_audit.xsignals = xsignals_cfg.xsignals;
                    uopt.board_audit.xsignal_groups = xsignals_cfg.groups;
                    uopt.board_audit.xsignal_options.discoveries = xsignals_cfg.discoveries;
                } else if (parsed_plan) {
                    uopt.board_audit.xsignals = parsed_plan->xsignals;
                    uopt.board_audit.xsignal_groups = parsed_plan->xsignal_groups;
                    uopt.board_audit.xsignal_options.discoveries = parsed_plan->xsignal_discoveries;
                }
                if (parsed_plan) uopt.board_audit.channels = parsed_plan->channels;
                if (parsed_plan) uopt.board_audit.protection_checks = parsed_plan->protection_checks;
                if (parsed_plan) uopt.board_audit.ground_joins = parsed_plan->ground_joins;
                if (parsed_plan) {
                    uopt.board_audit.si.gate_loops = parsed_plan->gate_loops;
                    uopt.board_audit.sense_taps = parsed_plan->sense_taps;
                    uopt.board_audit.parallel_runs.spec = parsed_plan->parallel_runs;
                    for (const auto& st : parsed_plan->stages) {
                        if (st.kind == PlanStageKind::LengthMatch) {
                            const auto& lp = std::get<LengthMatchStageParams>(st.params);
                            for (const auto& g : lp.groups) {
                                uopt.board_audit.parallel_runs.length_groups.push_back({g.name, g.net_patterns});
                            }
                        }
                    }
                    for (const auto& ch : parsed_plan->channels) {
                        for (const auto& leg : ch.legs) {
                            if (!leg.net_p.empty() && !leg.net_n.empty()) {
                                uopt.board_audit.parallel_runs.explicit_diff_pairs.emplace_back(leg.net_p, leg.net_n);
                            }
                        }
                    }
                }
                for (const auto& cr : cli_max_parallel_rules) {
                    uopt.board_audit.parallel_runs.spec.class_rules.push_back(cr);
                }
                uopt.board_audit.commutation_loops.declared_loops = std::move(declared_commutation_loops);
                uopt.board_audit.commutation_loops.input_cap_max_mm = converter_input_cap_mm;
                uopt.board_audit.emc = cli_emc_options;
                std::optional<PartDataCache> post_part_cache;
                if (!audit_part_data_path.empty()) {
                    PartDataCache loaded;
                    std::string cache_err;
                    if (!loaded.load_from_file(audit_part_data_path, &cache_err)) {
                        throw std::runtime_error("cannot load --part-data: " + cache_err);
                    }
                    post_part_cache = std::move(loaded);
                    uopt.board_audit.vmin_part_cache = &(*post_part_cache);
                }
                const bool run_post_passive =
                    passive_ratings_flag || post_part_cache.has_value() ||
                    (parsed_plan && (!parsed_plan->rail_voltages.empty() || parsed_plan->passive_margins.has_value()));
                if (run_post_passive) {
                    PassiveRatingOptions pr_opt;
                    if (post_part_cache) pr_opt.part_cache = &(*post_part_cache);
                    if (parsed_plan) {
                        pr_opt.rail_voltages = parsed_plan->rail_voltages;
                        if (parsed_plan->passive_margins) {
                            const auto& pm = *parsed_plan->passive_margins;
                            if (pm.capacitor_voltage_margin) {
                                pr_opt.margins.capacitor_voltage_margin = *pm.capacitor_voltage_margin;
                                pr_opt.margins.capacitor_margin_is_default = false;
                            }
                            if (pm.resistor_power_margin) {
                                pr_opt.margins.resistor_power_margin = *pm.resistor_power_margin;
                                pr_opt.margins.resistor_margin_is_default = false;
                            }
                            if (pm.inductor_current_margin) {
                                pr_opt.margins.inductor_current_margin = *pm.inductor_current_margin;
                                pr_opt.margins.inductor_margin_is_default = false;
                            }
                        }
                    }
                    if (passive_cap_margin) {
                        pr_opt.margins.capacitor_voltage_margin = *passive_cap_margin;
                        pr_opt.margins.capacitor_margin_is_default = false;
                    }
                    if (passive_res_margin) {
                        pr_opt.margins.resistor_power_margin = *passive_res_margin;
                        pr_opt.margins.resistor_margin_is_default = false;
                    }
                    if (passive_ind_margin) {
                        pr_opt.margins.inductor_current_margin = *passive_ind_margin;
                        pr_opt.margins.inductor_margin_is_default = false;
                    }
                    pr_opt.net_currents = opt.net_currents;
                    uopt.board_audit.passive_ratings = std::move(pr_opt);
                }
                const bool run_post_pdn =
                    pdn_impedance_flag || !cli_pdn_targets.empty() ||
                    (parsed_plan && !parsed_plan->pdn_rails.empty());
                if (run_post_pdn) {
                    PdnImpedanceOptions pdn_opt;
                    if (post_part_cache) pdn_opt.part_cache = &(*post_part_cache);
                    if (parsed_plan) {
                        pdn_opt.rail_voltages = parsed_plan->rail_voltages;
                        pdn_opt.rail_targets = parsed_plan->pdn_rails;
                    }
                    for (const auto& t : cli_pdn_targets) pdn_opt.rail_targets.push_back(t);
                    uopt.board_audit.pdn_impedance = std::move(pdn_opt);
                    uopt.board_audit.pdn_cavity = pdn_cavity;
                }
                if (!res.power_planes.resolved_zone_families.empty()) {
                    uopt.board_audit.zone_families = res.power_planes.resolved_zone_families;
                } else if (parsed_plan && !parsed_plan->zone_families.empty()) {
                    uopt.board_audit.zone_families = parsed_plan->zone_families;
                }
                BoardVerdictInput vi;
                vi.total_connections = res.connections;
                vi.routed_connections = res.connections_routed;
                vi.unrouted_connections = std::max(0, res.connections - res.connections_routed);
                vi.connections_not_attempted =
                    std::max(board.connections_not_attempted, static_cast<int>(board.pins_not_found.size()));
                vi.drc_violations = static_cast<int>(res.existing_violations.size());
                vi.used_fab_floor_escalation = res.used_fab_floor_escalation;
                vi.escalated_nets = res.escalated_nets;
                vi.rule_checks = rule_checks;
                uopt.board_audit.verdict_input = vi;
                if (!res.pour_connections.empty()) {
                    uopt.check_pours = [&](const std::string* edited, BoardVerdictInput& verdict) {
                        if (edited) {
                            check_final_pours(edited);
                            verdict.routed_connections = res.connections_routed;
                            verdict.unrouted_connections = res.connections - res.connections_routed;
                            if (plan_exec_report) {
                                auto& plan = *plan_exec_report;
                                plan.result = res;
                                plan.final_metrics.connections_routed = verdict.routed_connections;
                                plan.final_metrics.unrouted_connections = verdict.unrouted_connections;
                                if (plan.ok && verdict.unrouted_connections > 0) {
                                    plan.ok = false;
                                    plan.verdict = PlanVerdict::Incomplete;
                                }
                            }
                        }
                        return std::move(pour_check.pcb_text);
                    };
                }

                if (add_teardrops) print_outline_warnings(routed_pcb, err);
                UnifiedAuditResult ures = run_unified_board_audit(routed_pcb, &design_rules, uopt);
                if (aging_years) out << audit_capacitor_aging(routed_pcb, ures.board_audit.pdn_impedance.value(), aging_years);
                ures.kicad_rules = kicad_rules;
                ures.pour_connections = res.pour_connections;
                if (!board.pins_not_found.empty()) {
                    const std::string pnf_reason = "pins_not_found=" + std::to_string(board.pins_not_found.size());
                    if (std::find(ures.verdict.reasons.begin(), ures.verdict.reasons.end(), pnf_reason) ==
                        ures.verdict.reasons.end()) {
                        ures.verdict.reasons.push_back(pnf_reason);
                    }
                    if (ures.board_audit.verdict &&
                        std::find(ures.board_audit.verdict->reasons.begin(), ures.board_audit.verdict->reasons.end(),
                                  pnf_reason) == ures.board_audit.verdict->reasons.end()) {
                        ures.board_audit.verdict->reasons.push_back(pnf_reason);
                    }
                }
                if (ures.pcb_modified &&
                    !(plan_exec_report && plan_exec_report->stopped_early && plan_native_ckpt_write &&
                      native_ckpt_cfg.checkpoints_written > 0)) {
                    pcb_bytes = ures.updated_pcb_text;
                    post_route_pcb_mutated = true;
                }
                if (!audit_json_path.empty()) {
                    const std::string json_bytes = format_unified_audit_json(ures);
                    if (!write_output(audit_json_path, json_bytes, protected_inputs, "audit JSON")) {
                        return fail("output.write", audit_json_path, "Cannot write the audit report.");
                    }
                }
                if (!report_html_path.empty()) {
                    const std::string html_bytes = render_unified_audit_html(ures);
                    if (!write_output(report_html_path, html_bytes, protected_inputs, "HTML report")) {
                        return fail("output.write", report_html_path, "Cannot write the HTML report.");
                    }
                }
                if (!emc_json_path.empty()) {
                    const std::string emc_json_bytes = format_emc_audit_json(ures.board_audit.emc, 0) + "\n";
                    if (!write_output(emc_json_path, emc_json_bytes, protected_inputs, "EMC JSON report")) {
                        return fail("output.write", emc_json_path, "Cannot write the EMC JSON report.");
                    }
                }
                if (!emc_html_path.empty()) {
                    const std::string emc_html_bytes = render_emc_report_html(ures.board_audit.emc, ures.board_name);
                    if (!write_output(emc_html_path, emc_html_bytes, protected_inputs, "EMC HTML report")) {
                        return fail("output.write", emc_html_path, "Cannot write the EMC HTML report.");
                    }
                }
                post_route_audit = std::move(ures);
            } catch (const std::exception& e) {
                err << "error: post-route audit failed: " << e.what() << "\n";
                return fail("operation.failed", pcb_in, e.what());
            }
        }
        if (!pcb_out.empty() && preview_net.empty()) {
            const bool auto_verify_input = (use_plan_runner || require_complete) && !no_verify_against_input;
            if (!verify_against_input.empty() || auto_verify_input) {
                const std::string& ref_path = !verify_against_input.empty() ? verify_against_input : pcb_in;
                const bool allow_added_pours = verify_against_input.empty() && auto_verify_input;
                int ref_rc = kExitOk;
                if (!check_writeback_referee(ref_path, pcb_bytes, ref_rc, allow_added_pours)) return ref_rc;
            }
            via_protection_findings = lost_via_protection(*pcb_in_doc, pcb_bytes);
            if (require_complete) {
                if (lower_extension(pcb_out) == ".hr") {
                    try {
                        hr_bytes = write_hr_bytes(read_kicad_pcb(pcb_bytes));
                    } catch (const std::exception& e) {
                        err << "error: " << e.what() << "\n";
                        return fail("output.write", pcb_out, e.what());
                    }
                    route_files.back().candidate = &hr_bytes;
                } else {
                    route_files.back().candidate = &pcb_bytes;
                }
            } else if (!write_output(pcb_out, pcb_bytes, protected_inputs, "output")) {
                return fail("output.write", pcb_out, "Cannot write the board.");
            }
            if (post_route_pcb_mutated && plan_native_ckpt_write && native_ckpt_cfg.checkpoints_written > 0) {
                std::string ckpt_err;
                if (!update_native_checkpoint_pcb_sha256(native_ckpt_cfg.state_json_path, pcb_bytes, ckpt_err)) {
                    err << "error: cannot update checkpoint state '" << native_ckpt_cfg.state_json_path.string()
                        << "': " << ckpt_err << "\n";
                    return fail("output.write", native_ckpt_cfg.state_json_path.string(), ckpt_err);
                }
            }
            if (live_hold) finished_board = std::move(pcb_bytes);
        }
    }

    if (!via_in_pad_note.empty()) res.notes.push_back(via_in_pad_note);

    int unrouted = res.connections - res.connections_routed;  // pads off the board are in neither
    int complete_code = kExitOk;
    if (complete) {
        try {
            complete_code = complete->check(res, opt, text, pcb_out.empty() ? nullptr : &*pcb_in_doc, pcb_bytes);
        } catch (const std::exception& e) {
            complete->notes.push_back(std::string("Cannot verify the route. ") + e.what());
            complete_code = kExitError;
        }
        if (rule_checks.failed() || (plan_exec_report && plan_exec_report->verdict == PlanVerdict::DrcFailed) ||
            (post_route_audit && post_route_audit->verdict.exit_code == kExitDrcFailed)) {
            complete_code = kExitDrcFailed;
        } else if (complete_code == kExitOk && (unrouted != 0 || rule_checks.pending() ||
                   (plan_exec_report && (!plan_exec_report->ok || plan_exec_report->stopped_early)) ||
                   (post_route_audit && post_route_audit->verdict.exit_code != kExitOk))) {
            complete_code = kExitPartial;
        }
        for (const auto& note : complete->notes) res.notes.push_back(detail::single_line(note));
        if (complete_code != kExitOk) res.notes.emplace_back("Complete route check failed. No route files saved.");
    }
    out << "routed " << res.connections_routed << "/" << res.connections << " connections";
    // Plan item 36: a count that left something out always says so.
    if (res.connections_off_board > 0 || !res.off_board_pads.empty())
        out << " (" << res.connections_off_board << " off the board, not counted: " << res.off_board_pads.size()
            << (res.off_board_pads.size() == 1 ? " pad" : " pads") << " not wholly inside the outline)";
    out << ", " << res.nets_complete << "/"
        << res.nets_to_route << " nets complete, grid " << res.grid_um << " um, " << res.iterations << " iterations, "
        << std::fixed << std::setprecision(2) << res.seconds << " s";
    if (res.connections_existing > 0) out << " (" << res.connections_existing << " connections were already made by existing copper)";
    out << "\n";
    // Pins the DSN names and no component has: said on every run, verbose or not, and counted
    // beside the router's own figures, which cannot include a connection to a pad it never saw.
    const int not_attempted = board.connections_not_attempted;
    if (!board.pins_not_found.empty()) {
        out << not_attempted << " more connection" << (not_attempted == 1 ? "" : "s") << " not attempted: "
            << board.pins_not_found.size() << " pin" << (board.pins_not_found.size() == 1 ? "" : "s")
            << " in the DSN not found\n";
        for (const auto& p : board.pins_not_found)
            err << "pin not found: net " << board.nets[static_cast<std::size_t>(p.net)].name << ": pin " << p.pin << "\n";
    }
    for (const auto& row : res.pour_connections) {
        out << "pour " << row.net << ", copper without the pour " << row.copper
            << ", estimated pour connections " << row.estimated << ", verified pour connections " << row.verified
            << (row.refill_checked ? " (KiCad refill)" : " (no verified fill)") << "\n";
    }
    for (const auto& n : res.notes) if (n != unused_alpha) err << "note: " << n << "\n";
    for (const auto& f : via_protection_findings) {
        res.notes.push_back(f.code + ": " + f.message);
        err << "note: " << res.notes.back() << " " << help_url(f.code) << "\n";
    }
    if (res.large_pages.requested) {
        // Said on every run that asked: a run that got none must not pass for one that did.
        const LargePagesReport& lp = res.large_pages;
        err << "note: large pages: " << lp.large_bytes / 1048576 << " of " << lp.bytes / 1048576
            << " MiB of the grid's arrays (" << lp.status << ")\n";
        if (page_diag && page_diag->first_refusal) {
            const auto& refusal = *page_diag->first_refusal;
            err << "note: large pages: first refusal #" << refusal.seq << " (" << refusal.name << ", "
                << refusal.bytes << " B -> " << refusal.mapped_bytes << " B, os_error " << refusal.os_error << ")\n";
        }
    }
    if (unrouted > 0) {
        err << "unrouted nets:";
        for (std::size_t i = 0; i < board.nets.size(); ++i)
            if (res.nets[i].connections > 0 && !res.nets[i].complete()) err << " " << board.nets[i].name;
        err << "\n";
        if (opt.verbose)
            for (std::size_t i = 0; i < board.nets.size(); ++i)
                for (const auto& why : res.nets[i].issues) err << "  " << board.nets[i].name << ": " << why << "\n";
        if (opt.explain_unrouted) err << explain_text(board, res);
    }
    std::string open_reports;
    if (diagnose) {
        open_reports = open_reports_json(board, diagnose_opens(board, res, opt), json_str);
        if (report.empty()) err << "diagnose_opens: " << open_reports << "\n";
    }
    if (opt.verbose) err << profile_text(res, opt.count_cost_first, opt.count_target_failures);
    if (opt.profile_searches > 0) err << searches_text(res);
    const bool tier_failed = rule_checks.failed() ||
                             (plan_exec_report && plan_exec_report->verdict == PlanVerdict::DrcFailed) ||
                             (post_route_audit && post_route_audit->verdict.verdict == BoardVerdict::DrcFailed);
    if (rule_checks.pending() && plan_exec_report && tier_failed)
        plan_exec_report->verdict = PlanVerdict::DrcFailed;
    if (plan_exec_report && !plan_report_path.empty()) {
        const std::string plan_rep_json = format_plan_report_json(*plan_exec_report, /*include_timing=*/true);
        if (!write_output(plan_report_path, plan_rep_json, route_protected_inputs, "plan report")) {
            return fail("output.write", plan_report_path, "Cannot write the plan report.");
        }
    }
    if (plan_exec_report) {
        out << "plan " << (plan_exec_report->plan_name.empty() ? "autoroute" : plan_exec_report->plan_name)
            << ": verdict=" << plan_verdict_name(plan_exec_report->verdict)
            << ", stages=" << plan_exec_report->stages_executed << "/" << plan_exec_report->stages.size()
            << ", rolled_back=" << plan_exec_report->stages_rolled_back << "\n";
    }
    if (post_route_audit) {
        print_audit_summary(out, *post_route_audit, pcb_out, audit_json_path, report_html_path);
    }

    std::vector<GuideCorridorReport> guide_reports;
    if (!opt.guide_polylines.empty()) {
        guide_reports = analyze_guide_corridors(
            board, res, opt.guide_polylines, opt.guide_options, opt.edge_clearance_um, /*flip_y_to_kicad=*/true);
        for (const auto& gr : guide_reports) {
            if (!gr.stayed_in_corridor) {
                for (const auto& ev : gr.departures) {
                    out << "guide corridor (" << gr.net_name << ", " << gr.guide_layer << "): " << ev.detail << "\n";
                }
            }
        }
    }

    std::string cut_report;
    if (audit_cuts) {
        cut_report = cuts::audit_json(board, res, route_opt, cut_options);
        if (report.empty()) out << "{\"cut_audit\":" << cut_report << "}\n";
    }
    if (!report.empty()) {
        // The reference route can replace the last allocation statistics.
        const auto pages = large_pages_json(res.large_pages, page_diag);
        std::string pour_json;
        if (pour_layer_cost) {
            try {
                pour_json = pour_cost_json(board, cover, route_opt, res, use_plan_runner ? &*active_plan_to_run : nullptr);
            } catch (const std::exception& e) {
                err << "error: cannot compare pour costs: " << e.what() << "\n";
                return fail("operation.failed", input, e.what());
            }
        }
        std::ostringstream r;
        r << "{\n  \"input\": " << json_str(input) << ",\n  \"output\": " << json_str(output);
        if (surface)
            r << ",\n  \"surface_queries\": " << surface->queries
              << ",\n  \"surface_rejections\": " << surface->rejections;
        r << ",\n  \"connections\": " << res.connections << ",\n  \"connections_routed\": " << res.connections_routed
          << ",\n  \"nets_to_route\": " << res.nets_to_route << ",\n  \"nets_complete\": " << res.nets_complete
          << ",\n  \"grid_um\": " << res.grid_um << ",\n  \"grid_nx\": " << res.grid_nx
          << ",\n  \"grid_ny\": " << res.grid_ny << ",\n  \"iterations\": " << res.iterations
          << ",\n  \"nets_dropped_by_verifier\": " << res.nets_dropped_by_verifier
          << ",\n  \"nets_skipped\": " << res.nets_skipped
          << ",\n  \"connections_existing\": " << res.connections_existing
          << ",\n  \"nets_not_selected\": " << res.nets_not_selected
          << ",\n  \"connections_off_board\": " << res.connections_off_board
          << ",\n  \"off_board_pads\": " << off_board_json(board, res)
          << ",\n  \"detours\": " << detour_json(board, res, route_opt)
          << ",\n  \"removed_copper\": " << removed_json(board, res)
          << ",\n  \"existing_violations\": " << detail::violations_json(board, res.existing_violations)
          << ",\n  \"verifier_violations\": " << detail::violations_json(board, verify_routes(board, res, opt))
          << ",\n  \"expansions\": " << res.expansions
          << ",\n  \"searches\": " << res.searches
          << ",\n  \"stopped_early\": " << (res.stopped_early ? "true" : "false")
          << ",\n  \"time_limit_phase\": "
          << (res.time_limit_phase.empty() ? std::string("null") : json_str(res.time_limit_phase))
          << ",\n  \"seconds\": " << res.seconds
          << ",\n  \"workers\": " << res.workers
          << ",\n  \"phases\": " << phases_json(board, res) << ",\n  \"work\": " << work_json(res.work)
          << ",\n  \"large_pages\": " << pages
          << ",\n  \"scratch_tiles\": " << scratch_tiles_json(res.scratch_tiles)
          << ",\n  \"gpu\": " << detail::gpu_json(res.gpu)
          << ",\n  \"copper_audit\": " << copper_audit_json(res.audit)
          << ",\n  \"quality\": " << quality_json(detail::route_quality(board, res));
        if (guidance) {
            const auto precision = r.precision(15);
            r << ",\n  \"ai_guidance\": {\"alpha\":" << guide_alpha
              << ",\"fallback_used\":" << (guidance->fallback_used ? "true" : "false")
              << ",\"reordered_nets\":" << guidance->reordered_nets << ",\"net_order\":[";
            for (std::size_t i = 0; i < guidance->order.size(); ++i)
                r << (i ? "," : "") << guidance->order[i].net_id;
            r << "]}";
            r.precision(precision);
        }
        if (route_trace) r << ",\n  \"route_trace\": " << route_trace->json(text);
        if (opt.stage_hashes) {
#ifdef KR_TEST_HASH_SALT
            r << ",\n  \"test_hash_salt\": " << KR_TEST_HASH_SALT;
#endif
            r << ",\n  \"stage_hashes\": [";
            bool first_stage = true;
            for (const auto& h : res.stage_hashes) {
                r << (first_stage ? "" : ", ") << "{\"stage\": " << json_str(h.stage)
                  << ", \"pass\": " << h.pass << ", \"copper\": \"" << h.copper
                  << "\", \"airlines\": \"" << h.airlines << "\"}";
                first_stage = false;
            }
            r << "]";
        }
        if (!res.pour_connections.empty()) r << ",\n  \"pour_connections\": " << pour_connections_json(res.pour_connections);
        if (pour_layer_cost) r << ",\n  \"pour_layer_cost\": " << pour_json;
        if (res.portfolio.size > 0)
            r << ",\n  \"portfolio\": " << portfolio_json(res.portfolio);
        if (portfolio_pareto) {
            r << ",\n  \"portfolio_pareto\": {\"pareto_size\":" << pareto_rows.size() << ",\"frontier\":[";
            for (std::size_t i = 0; i < pareto_rows.size(); ++i) r << (i ? "," : "") << pareto_rows[i];
            r << "]}";
        }
        if (complete) r << ",\n  \"complete_route_verified\": " << (complete_code == kExitOk ? "true" : "false");
        if (variant_portfolio_report)
            r << ",\n  \"variant_portfolio\": " << variant_portfolio_report_json(*variant_portfolio_report);
        if (res.bus_lane_orders.enabled)
            r << ",\n  \"bus_lane_orders\": " << bus_lane_orders_json(res.bus_lane_orders);
        if (res.power_planes.enabled)
            r << ",\n  \"power_planes\": " << power_planes_json(res.power_planes);
        const auto clearance = detail::clearance_metrics(board, res, opt);
        const auto old_precision = r.precision(17);
        r << ",\n  \"clearance_min_ratio\": ";
        if (clearance.clearance_min_ratio) r << *clearance.clearance_min_ratio;
        else r << "null";
        r << ",\n  \"tight_segment_share\": ";
        if (clearance.tight_segment_share) r << *clearance.tight_segment_share;
        else r << "null";
        r.precision(old_precision);
        if (res.current_sizing.enabled)
            r << ",\n  \"current_sizing\": " << current_sizing_json(res.current_sizing);
        if (kicad_rules) r << ",\n  \"kicad_rules\": " << kicad_rules->to_json();
        if (res.widen_kept.enabled)
            r << ",\n  \"widen_kept\": " << format_widen_kept_json(res.widen_kept);
        if (res.gpu_escape_macros.enabled) {
            const auto& m = res.gpu_escape_macros;
            r << ",\n  \"gpu_escape_macros\": {\"adapters_probed\": " << m.adapters_probed
              << ", \"selected_device\": ";
            if (m.selected_device) {
                const auto& dev = *m.selected_device;
                r << "{\"ordinal\": " << dev.ordinal << ", \"name\": " << json_str(dev.name)
                  << ", \"arch\": " << json_str(dev.arch) << ", \"compute_units\": " << dev.compute_units
                  << ", \"vram_bytes\": " << dev.vram_bytes << ", \"pci_bus\": " << dev.pci_bus
                  << ", \"pci_device\": " << dev.pci_device << "}";
            } else {
                r << "null";
            }
            r << ", \"fallback\": " << json_str(m.fallback) << ", \"error\": " << json_str(m.error)
              << ", \"arrays\": " << m.arrays << ", \"escapes\": " << m.escapes
              << ", \"assigned_nets\": " << m.assigned_nets << ", \"escape_chunks\": " << m.escape_chunks
              << ", \"layer_chunks\": " << m.layer_chunks << ", \"rejected_scores\": " << m.rejected_scores << "}";
        }
        if (res.escape_lanes.enabled)
            r << ",\n  \"escape_lanes\": " << escape_lanes_json(board, res.escape_lanes);
        if (!res.route_tidy_report_json.empty())
            r << ",\n  \"route_tidy\": " << res.route_tidy_report_json;
        if (!res.taut_corridor_report_json.empty())
            r << ",\n  \"taut_corridor\": " << res.taut_corridor_report_json;
        if (!res.arc_fillets_report_json.empty())
            r << ",\n  \"arc_fillets\": " << res.arc_fillets_report_json;
        if (opt.rnd_decompose || opt.parallel_endgame)
            r << ",\n  \"rnd_endgame\": " << rnd_endgame_json(opt, res);
        if (opt.gpu_mis_advisory)
            r << ",\n  \"gpu_mis\": " << gpu_mis_json(res.gpu_mis);
        if (!opt.local_blockers.empty()) {
            const auto& s = res.local_blocker_repair;
            r << ",\n  \"local_blocker_repair\": {\"attempts\": " << s.attempts
              << ", \"verified_recoveries\": " << s.verified_recoveries
              << ", \"rollbacks\": " << s.rollbacks
              << ", \"expansions\": " << s.expansions
              << ", \"pads\": [";
            for (std::size_t i = 0; i < s.pads.size(); ++i) {
                const auto& p = s.pads[i];
                r << (i ? ", " : "") << "{\"net\": " << json_str(p.net)
                  << ", \"pad\": " << json_str(p.pad)
                  << ", \"status\": " << json_str(p.status)
                  << ", \"expansions\": " << p.expansions
                  << ", \"blockers\": [";
                for (std::size_t k = 0; k < p.blockers.size(); ++k)
                    r << (k ? ", " : "") << json_str(p.blockers[k]);
                r << "]}";
            }
            r << "]}";
        }
        if (opt.conflict_repair) {
            const auto& s = res.conflict_repair;
            r << ",\n  \"conflict_repair\": {\"probes\": " << s.probes << ", \"zones\": " << s.zones
              << ", \"candidates\": " << s.candidates << ", \"cores\": " << s.cores
              << ", \"decisions\": " << s.decisions << ", \"expansions\": " << s.expansions
              << ", \"rejected\": " << s.rejected << ", \"commits\": " << s.commits
              << ", \"gained\": " << s.gained << "}";
        }
        if (opt.post_smooth_recovery) {
            const auto& s = res.clear_path_recovery;
            r << ",\n  \"clear_path_recovery\": {\"nets_checked\": " << s.nets_checked
              << ", \"attempts\": " << s.attempts << ", \"direct_hits\": " << s.direct_hits
              << ", \"search_hits\": " << s.search_hits << ", \"vias_added\": " << s.vias_added
              << ", \"connections_gained\": " << s.connections_gained
              << ", \"gate_accepted\": " << s.gate_accepted << ", \"gate_rejected\": " << s.gate_rejected
              << ", \"expansions\": " << s.expansions << "}";
        }
        if (opt.gnd_conegotiate) {
            const auto& s = res.gnd_conegotiate;
            r << ",\n  \"gnd_conegotiate\": {\"nets_checked\": " << s.nets_checked
              << ", \"gnd_segments_tested\": " << s.gnd_segments_tested
              << ", \"signal_routes_found\": " << s.signal_routes_found
              << ", \"gnd_reroutes_found\": " << s.gnd_reroutes_found
              << ", \"vias_added\": " << s.vias_added
              << ", \"connections_gained\": " << s.connections_gained
              << ", \"gate_accepted\": " << s.gate_accepted << ", \"gate_rejected\": " << s.gate_rejected
              << ", \"expansions\": " << s.expansions << "}";
        }
        if (rescue && !res.phases.empty() && res.phases.back().relax_rescue)
            r << ",\n  \"relax_rescue\": " << res.phases.back().relax_rescue->json();
        if (opt.core_grow) {
            const auto& cg = res.core_grow;
            auto fmt_cg_um = [](double v) {
                if (!std::isfinite(v)) return std::string("0");
                const double q = std::round(v * 1000.0) / 1000.0;
                const double clean = (std::abs(q) < 1e-9) ? 0.0 : q;
                std::ostringstream o;
                o.imbue(std::locale::classic());
                o << std::fixed << std::setprecision(3) << clean;
                std::string s = o.str();
                const std::size_t dot = s.find('.');
                if (dot != std::string::npos) {
                    while (!s.empty() && s.back() == '0') s.pop_back();
                    if (!s.empty() && s.back() == '.') s.pop_back();
                }
                if (s.empty() || s == "-0") s = "0";
                return s;
            };
            r << ",\n  \"core_grow\": {\"open_checked\": " << cg.open_checked
              << ", \"initial_cores\": " << cg.initial_cores
              << ", \"sat\": " << cg.sat
              << ", \"limit\": " << cg.limit
              << ", \"bare_board_no_path\": " << cg.bare_board_no_path
              << ", \"commits\": " << cg.commits
              << ", \"rollbacks\": " << cg.rollbacks
              << ", \"gained\": " << cg.gained
              << ", \"solver_conflicts\": " << cg.solver_conflicts
              << ", \"solver_decisions\": " << cg.solver_decisions
              << ", \"expansions\": " << cg.expansions
              << ", \"entries\": [";
            for (std::size_t ci = 0; ci < cg.entries.size(); ++ci) {
                const auto& e = cg.entries[ci];
                r << (ci ? ",\n    " : "\n    ")
                  << "{\"net\": " << json_str(e.net)
                  << ", \"pad\": " << json_str(e.pad)
                  << ", \"initial_core\": " << (e.initial_core ? "true" : "false")
                  << ", \"outcome\": " << json_str(e.outcome)
                  << ", \"initial_window_um\": " << fmt_cg_um(e.initial_window_um)
                  << ", \"final_window_um\": " << fmt_cg_um(e.final_window_um)
                  << ", \"sat_window_um\": " << fmt_cg_um(e.sat_window_um)
                  << ", \"doublings\": " << e.doublings
                  << ", \"window\": ";
                if (e.window.valid) {
                    r << "{\"x0_um\": " << fmt_cg_um(e.window.x0_um)
                      << ", \"y0_um\": " << fmt_cg_um(e.window.y0_um)
                      << ", \"x1_um\": " << fmt_cg_um(e.window.x1_um)
                      << ", \"y1_um\": " << fmt_cg_um(e.window.y1_um) << "}";
                } else {
                    r << "null";
                }
                r << ", \"initial_core_nets\": [";
                for (std::size_t k = 0; k < e.initial_core_nets.size(); ++k) {
                    r << (k ? ", " : "") << json_str(e.initial_core_nets[k]);
                }
                r << "], \"moved_nets\": [";
                for (std::size_t k = 0; k < e.moved_nets.size(); ++k) {
                    r << (k ? ", " : "") << json_str(e.moved_nets[k]);
                }
                r << "], \"committed\": " << (e.committed ? "true" : "false")
                  << ", \"connections_gained\": " << e.connections_gained
                  << ", \"reject_reason\": " << (e.reject_reason.empty() ? "null" : json_str(e.reject_reason))
                  << ", \"solver_conflicts\": " << e.solver_conflicts
                  << ", \"solver_decisions\": " << e.solver_decisions
                  << ", \"expansions\": " << e.expansions << "}";
            }
            r << (cg.entries.empty() ? "" : "\n  ") << "]}";
        }
        if (diagnose) r << ",\n  \"diagnose_opens\": " << open_reports;
        if (!preview_net.empty())
            r << ",\n  \"conflict_preview\": " << conflict_preview_json(board, res, opt, preview_net);
        r << ",\n  \"top_searches\": " << searches_json(res) << ",\n  \"unrouted_nets\": [";
        bool first = true;
        for (std::size_t i = 0; i < board.nets.size(); ++i)
            if (res.nets[i].connections > 0 && !res.nets[i].complete()) {
                r << (first ? "" : ", ") << json_str(board.nets[i].name);
                first = false;
            }
        r << "],\n  \"unrouted_details\": [";
        first = true;
        for (std::size_t i = 0; i < board.nets.size(); ++i) {
            const NetRoute& n = res.nets[i];
            if (n.connections == 0 || n.complete()) continue;
            r << (first ? "\n    " : ",\n    ") << "{\"net\": " << json_str(board.nets[i].name)
              << ", \"missing\": " << n.connections - n.connections_routed << ", \"reasons\": [";
            for (std::size_t k = 0; k < n.issues.size(); ++k) r << (k ? ", " : "") << json_str(n.issues[k]);
            r << "]";
            if (opt.explain_unrouted || !n.explain.empty()) r << ", \"explain\": " << explain_json(n.explain);
            r << "}";
            first = false;
        }
        r << (first ? "" : "\n  ") << "],\n  \"connections_not_attempted\": " << not_attempted
          << ",\n  \"pins_not_found\": [";
        for (std::size_t i = 0; i < board.pins_not_found.size(); ++i)
            r << (i ? ", " : "") << "{\"net\": " << json_str(board.nets[static_cast<std::size_t>(board.pins_not_found[i].net)].name)
              << ", \"pin\": " << json_str(board.pins_not_found[i].pin) << "}";
        r << "],\n  \"notes\": [";
        for (std::size_t i = 0; i < res.notes.size(); ++i) r << (i ? ", " : "") << json_str(res.notes[i]);
        r << "],\n  \"pruned_unroutable_nets\": " << res.pruned_unroutable_nets
          << ",\n  \"pass_rollbacks\": " << res.pass_rollbacks
          << ",\n  \"rule_checks\": " << rule_checks.to_json()
          << ",\n  \"used_fab_floor_escalation\": " << (res.used_fab_floor_escalation ? "true" : "false")
          << ",\n  \"escalated_nets\": [";
        for (std::size_t i = 0; i < res.escalated_nets.size(); ++i)
            r << (i ? ", " : "") << json_str(res.escalated_nets[i]);
        r << "],\n  \"kelvin_violations\": " << res.kelvin_violations
          << ",\n  \"bus_clusters_planned\": " << res.bus_clusters_planned
          << ",\n  \"bus_nets_guided\": " << res.bus_nets_guided
          << ",\n  \"guide_polylines_applied\": " << res.guide_polylines_applied
          << ",\n  \"bus_stub_layer_swaps\": " << res.bus_stub_layer_swaps
          << ",\n  \"partial_vias_placed\": " << res.partial_vias_placed
          << ",\n  \"microvias_placed\": " << res.microvias_placed
          << ",\n  \"via_in_pad_placed\": " << res.via_in_pad_placed;
        if (!guide_reports.empty()) {
            auto mm_val = [](double um) {
                const double v = std::round(um) / 1000.0;
                return std::abs(v) < 1e-9 ? 0.0 : v;
            };
            r << ",\n  \"guide_corridor_reports\": [";
            for (std::size_t gi = 0; gi < guide_reports.size(); ++gi) {
                const auto& gr = guide_reports[gi];
                r << (gi ? ", " : "") << "{\"net\": " << json_str(gr.net_name)
                  << ", \"guide_id\": " << gr.guide_id
                  << ", \"guide_layer\": " << json_str(gr.guide_layer)
                  << ", \"mode\": " << json_str(gr.mode)
                  << ", \"coord_frame\": \"kicad_mm_y_down\""
                  << ", \"half_width_mm\": " << mm_val(gr.half_width_um)
                  << ", \"hard_limit_mm\": " << mm_val(gr.hard_limit_um)
                  << ", \"max_deviation_mm\": " << mm_val(gr.max_deviation_um)
                  << ", \"mean_deviation_mm\": " << mm_val(gr.mean_deviation_um)
                  << ", \"wire_samples_checked\": " << gr.wire_samples_checked
                  << ", \"stayed_in_corridor\": " << (gr.stayed_in_corridor ? "true" : "false")
                  << ", \"within_hard_limit\": " << (gr.within_hard_limit ? "true" : "false")
                  << ", \"departures\": [";
                for (std::size_t di = 0; di < gr.departures.size(); ++di) {
                    const auto& ev = gr.departures[di];
                    r << (di ? ", " : "") << "{\"layer\": " << json_str(ev.copper_layer)
                      << ", \"start_mm\": [" << mm_val(ev.start_um.x) << ", " << mm_val(ev.start_um.y) << "]"
                      << ", \"peak_mm\": [" << mm_val(ev.peak_um.x) << ", " << mm_val(ev.peak_um.y) << "]"
                      << ", \"end_mm\": [" << mm_val(ev.end_um.x) << ", " << mm_val(ev.end_um.y) << "]"
                      << ", \"guide_nearest_mm\": [" << mm_val(ev.guide_nearest_um.x) << ", "
                      << mm_val(ev.guide_nearest_um.y) << "]"
                      << ", \"max_deviation_mm\": " << mm_val(ev.max_deviation_um)
                      << ", \"corridor_half_width_mm\": " << mm_val(ev.corridor_half_width_um)
                      << ", \"excess_mm\": " << mm_val(ev.excess_um)
                      << ", \"cause\": " << json_str(ev.cause) << ", \"blockers\": [";
                    for (std::size_t bi = 0; bi < ev.blockers.size(); ++bi) {
                        r << (bi ? ", " : "") << json_str(ev.blockers[bi]);
                    }
                    r << "], \"detail\": " << json_str(ev.detail) << "}";
                }
                r << "]}";
            }
            r << "]";
        }
        if (!via_protection_findings.empty()) {
            const auto report_precision = r.precision(12);
            r << ",\n  \"via_protection_findings\": [";
            for (std::size_t i = 0; i < via_protection_findings.size(); ++i) {
                const auto& f = via_protection_findings[i];
                r << (i ? ", " : "") << "{\"code\": " << json_str(f.code) << ", \"net\": " << json_str(f.net_name)
                  << ", \"x_um\": " << f.position_um.x << ", \"y_um\": " << f.position_um.y
                  << ", \"type\": " << json_str(f.type) << ", \"message\": " << json_str(f.message) << "}";
            }
            r << "]";
            r.precision(report_precision);
        }
        if (rule_checks.pending()) {
            r << ",\n  \"verdict\": " << json_str(tier_failed ? "drc-failed" : "incomplete")
              << ",\n  \"exit_code\": " << (tier_failed ? kExitDrcFailed : kExitPartial);
        }
        if (!res.escalation_report_json.empty()) r << ",\n  \"escalation_report\": " << res.escalation_report_json;
        if (opt.self_check) {
            const auto& check = res.work.self_check;
            r << ",\n  \"self_check\": {\"runs\": " << check.runs << ", \"failures\": " << check.failures() << "}";
        }
        if (yield_set) r << ",\n  \"yield_stop_exp\": " << opt.yield_stop_exp_per_cleared;
        if (!via_spans.empty()) r << ",\n  \"via_spans\": " << board.via_span_rules.drill_pairs.size();
        r << ",\n  \"version\": " << json_str(KR_VERSION)
          << ",\n  \"commit\": " << json_str(KR_BUILD_COMMIT);
        if (!land_report.empty()) r << ",\n  \"land_pattern_audit\": " << land_report;
        if (audit_cuts) r << ",\n  \"cut_audit\": " << cut_report;
        r << "\n}\n";
        if (!write_atomic_bytes(report, r.str(), route_protected_inputs, "report", err)) return kExitError;
        if (job) job->artifacts["report"] = report;
    }
    if (preview_net.empty() && complete && complete_code == kExitOk && (record_wave_file.empty() || wave_capture.recorded)) {
        try {
            detail::publish_files(route_files, opt.cancel);
            if (job) {
                if (!output.empty()) job->artifacts["session"] = output;
                if (!pcb_out.empty()) job->artifacts["pcb_out"] = pcb_out;
            }
        } catch (const std::exception& e) {
            err << "error: --require-complete: " << e.what() << "\n";
            complete_code = opt.cancel() ? kExitPartial : kExitError;
        }
    }
    // Wake any waiting Windows CTRL_CLOSE_EVENT / CTRL_SHUTDOWN_EVENT handler now that
    // all outputs and reports have been flushed to disk.
    notify_stop_flushed();
    if (job && (res.stopped_early || complete_code == kExitPartial) && opt.cancel())
        job->status = JobStatus::Cancelled;
    if (recording_failed) return fail("output.write", live_record, "Cannot complete the live recording.");
    if (complete_code != kExitOk) return complete_code;
    if (!record_wave_file.empty() && !wave_capture.recorded) {
        err << "error: --record-wave: "
            << (!wave_capture.error.empty() ? wave_capture.error
                                            : "the run had " + std::to_string(wave_capture.waves_seen) + " waves, not " +
                                                  std::to_string(wave_capture.wave))
            << "\n";
        return kExitError;
    }
    if (live_hold) {
        out.flush();
        detail::hold_viewer(live_server, finished_board, pcb_in.empty() ? fs::path{} : fs::absolute(pcb_in).parent_path(), err, opt.cancel);
    }
    if (rule_checks.pending()) return tier_failed ? kExitDrcFailed : kExitPartial;
    // When an audit flag was active in post-route mode, return the unified verdict exit code
    // so CLI exit status matches the emitted JSON/HTML verdict. Legacy runs without audit flags
    // preserve kExitPartial (2) / kExitOk (0).
    if (native_plan && !plan_exec_report->ok && post_route_audit && post_route_audit->verdict.exit_code == kExitOk)
        return plan_exec_report->verdict == PlanVerdict::DrcFailed ? kExitDrcFailed : kExitPartial;
    if (post_route_audit && (audit_board_flag || !audit_json_path.empty() || !report_html_path.empty())) {
        return post_route_audit->verdict.exit_code;
    }
    if (plan_exec_report) {
        switch (plan_exec_report->verdict) {
            case PlanVerdict::CompleteClean:
            case PlanVerdict::CompleteEscalated:
                return kExitOk;
            case PlanVerdict::Incomplete:
                return kExitPartial;
            case PlanVerdict::DrcFailed:
                return kExitDrcFailed;
        }
    }
    // A pin that was not found leaves the board short of a connection however the routing went.
    return unrouted > 0 || !board.pins_not_found.empty() ? kExitPartial : kExitOk;
}

namespace {

bool refuse_write(const std::vector<std::string>& args, std::ostream& err, const fs::path& result = {}) {
    const bool requested = std::any_of(args.begin(), args.end(), [](const auto& a) { return a == "--view-only"; });
    if (!requested && !inspect::locked(result) && !inspect::locked_arguments(args)) return false;
    if (result.empty() && inspect::inspection_command(args)) return false;
    err << "error: " << inspect::refusal << '\n';
    return true;
}

int execute_job(const JobRequest& request, std::ostream& out, std::ostream& err, JobResult& result,
                MemoryRoute* memory = nullptr) {
    const auto path = request.result_path ? job_path(*request.result_path) : fs::path{};
    if (refuse_write(request.args, err, path)) return kExitUsage;
    // A fresh destination cannot replace a board, a prior result, or the
    // request itself. Check again after the CLI publishes its own outputs.
    if (request.result_path && fs::exists(path)) {
        err << "error: result_path must name a new file\n";
        return kExitUsage;
    }
    result.request_id = request.request_id;
    result.revision = request.revision;
    using namespace std::chrono;
    const auto start = steady_clock::now();
    result.exit_code = run_cli_args(request.args, out, err, &result, memory);
    result.elapsed_ms = duration<double, std::milli>(steady_clock::now() - start).count();
    if (result.exit_code != kExitPartial || result.status != JobStatus::Cancelled)
        result.status = job_status(result.exit_code);
    if (!request.result_path) return result.exit_code;
    if (fs::exists(path)) {
        err << "error: result_path conflicts with a job output\n";
        return kExitUsage;
    }
    if (!write_atomic_bytes(path, serialize_job_result(result), {}, "job result", err)) return kExitError;
    return result.exit_code;
}

}  // namespace

detail::RouteOutput detail::execute_route_job(const RouteInput& input, int threads) {
    if (threads < 0 || threads > 1024) throw std::invalid_argument("threads outside 0..1024");
    JobRequest request;
    request.args = {input.native_text ? "--pcb-in" : input.problem.source.empty() ? "--input" : "--srj-in", input.path};
    if (threads) request.args.insert(request.args.end(), {"--threads", std::to_string(threads)});
    JobResult status;
    RouteOutput result;
    MemoryRoute memory{input, result};
    std::ostringstream out, err;
    if (execute_job(request, out, err, status, &memory) != kExitOk) throw std::runtime_error(err.str());
    return result;
}

int run_cli(const std::vector<std::string>& args, std::ostream& out, std::ostream& err) {
    if (refuse_write(args, err)) return kExitUsage;
    if (!args.empty() && args.front() == "tui") return run_tui(args, std::cin, out, err);
    if (!args.empty() && args.front() == "worker") return worker::serve(args, out, err);
    const auto it = std::find_if(args.begin(), args.end(), [](const auto& a) { return a == "--job-file"; });
    if (it == args.end()) return run_cli_args(args, out, err, nullptr);
    if (it != args.begin() || args.size() != 2 || args.back().empty() || args.back().starts_with('-')) {
        err << "error: use --job-file FILE alone\n";
        return kExitUsage;
    }
    JobRequest request;
    try {
        request = parse_job_request(read_job_file(job_path(args.back())));
    } catch (const std::exception& e) {
        err << "error: --job-file " << args.back() << ": " << e.what() << '\n';
        return kExitUsage;
    }

    JobResult result;
    return worker::execute(request, out, err, result);
}

int worker::execute(const JobRequest& request, std::ostream& out, std::ostream& err, JobResult& result) {
    // Only the CLI process changes directory. Restore it for the next job.
    std::optional<fs::path> original;
    int code = kExitError;
    try {
        if (request.working_dir) {
            original = fs::current_path();
            fs::current_path(job_path(*request.working_dir));
        }
        code = execute_job(request, out, err, result);
    } catch (const std::exception& e) {
        err << "error: --job-file: " << e.what() << '\n';
    }
    if (original) {
        std::error_code ec;
        fs::current_path(*original, ec);
        if (ec) {
            err << "error: cannot restore working directory: " << ec.message() << '\n';
            return kExitError;
        }
    }
    return code;
}

}  // namespace kr
