# Item 182. Optional routing modes and audit verdicts on all 29 boards

## Provenance

- Commit: `d36b8d23`
- KiCad CLI version: `10.0.9` (zero SWIG, no `pcbnew` import)
- Router binary SHA-256: `467af96a3a4d342e6c47a12521c5b8b32c3bc0d143df0479cae7c229f944f03c`
- Threads: `12`
- Page mode: `ordinary` (no `--large-pages`)
- PC slot: `in use` (this report makes no wall-clock speed claims)
- Boards checked: `29` (8 KiCad demos + 21 KRT boards)

## Strict control and optional mode summary across all 29 boards

| Suite | Board | L | Strict KiCad | Strict Vias | Strict Exp | Strict DRC | Native Rules / Audit | Plan Replay | Bus Corridors | Layer Guides | QFN Escape | Partial Vias (Strict) | Audit Repair | Item 173 |
|---|---|---:|---:|---:|---:|---:|---|---|---|---|---|---|---|---|
| demo | `ecc83-pp` | 2 | 20/20 | 0 | 51955 | 0 | 20/20 (`complete-clean`, 0 DRC) | match | inapplicable_no_bus_clusters | inapplicable_no_user_layer_graphics | inapplicable_no_qfn_package | inapplicable_two_layer_board | no-op (0 DRC) | `strict_clean` |
| demo | `interf_u` | 2 | 198/200 | 86 | 32833900 | 0 | 199/200 (`incomplete`, 0 DRC) | fired | fired (6c, 197/200, 0 DRC) | inapplicable_no_user_layer_graphics | inapplicable_no_qfn_package | inapplicable_two_layer_board | no-op (0 DRC) | `strict_incomplete` |
| demo | `pic_programmer` | 2 | 125/125 | 1 | 3856387 | 0 | 125/125 (`complete-clean`, 0 DRC) | fired | inapplicable_no_bus_clusters | inapplicable_no_user_layer_graphics | inapplicable_no_qfn_package | inapplicable_two_layer_board | no-op (0 DRC) | `strict_clean` |
| demo | `StickHub` | 2 | 222/226 | 51 | 9027869 | 0 | 215/226 (`incomplete`, 0 DRC) | fired | fired (5c, 220/226, 0 DRC) | inapplicable_no_user_layer_graphics | fired (223/226, 0 DRC) | inapplicable_two_layer_board | no-op (0 DRC) | `strict_incomplete` |
| demo | `multichannel_mixer-unrouted` | 2 | 143/160 (+40 off) | 21 | 19202213 | 0 | 143/160 (`drc-failed`, 0 DRC) | fired | inapplicable_no_bus_clusters | inapplicable_no_user_layer_graphics | inapplicable_no_qfn_package | inapplicable_two_layer_board | no-op (0 DRC) | `strict_incomplete` |
| demo | `complex_hierarchy` | 2 | 112/112 | 1 | 1029568 | 0 | 112/112 (`complete-clean`, 0 DRC) | fired | inapplicable_no_bus_clusters | inapplicable_no_user_layer_graphics | inapplicable_no_qfn_package | inapplicable_two_layer_board | no-op (0 DRC) | `strict_clean` |
| demo | `kit-dev-coldfire-xilinx_5213` | 4 | 534/534 | 359 | 233424206 | 0 | 533/534 (`incomplete`, 0 DRC) | match | fired (16c, 519/534, 0 DRC) | inapplicable_no_user_layer_graphics | inapplicable_no_qfn_package | inapplicable_original_rules_forbid_partial_vias | no-op (0 DRC) | `strict_clean` |
| demo | `video` | 4 | 1425/1458 | 967 | 980980254 | 0 | None/None (`None`, 0 DRC) | fired | fired (14c, 1398/1458, 0 DRC) | inapplicable_no_matched_net_guides | inapplicable_no_qfn_package | inapplicable_original_rules_forbid_partial_vias | no-op (0 DRC) | `strict_incomplete` |
| krt | `cap_chain` | 2 | 4/4 | 0 | 2061 | 0 | 4/4 (`complete-clean`, 0 DRC) | match | inapplicable_no_bus_clusters | inapplicable_no_user_layer_graphics | inapplicable_no_qfn_package | inapplicable_two_layer_board | no-op (0 DRC) | `strict_clean` |
| krt | `esp_prog` | 2 | 0/46 | 0 | 0 | 0 | 0/46 (`refused:input.nets`, 0 DRC) | inapplicable_input_refused:input.nets | inapplicable_input_refused:input.nets | inapplicable_input_refused:input.nets | inapplicable_input_refused:input.nets | inapplicable_input_refused:input.nets | no-op (0 DRC) | `strict_input_refused` |
| krt | `fb_t2q_fresh` | 2 | 118/139 | 121 | 145356349 | 0 | None/None (`None`, 0 DRC) | fired | fired (1c, 116/139, 0 DRC) | inapplicable_no_user_layer_graphics | inapplicable_no_qfn_package | inapplicable_two_layer_board | no-op (0 DRC) | `strict_incomplete` |
| krt | `fb_t2q_human` | 2 | 119/139 | 107 | 126324135 | 0 | None/None (`None`, 0 DRC) | fired | fired (1c, 116/139, 0 DRC) | inapplicable_no_user_layer_graphics | inapplicable_no_qfn_package | inapplicable_two_layer_board | no-op (0 DRC) | `strict_incomplete` |
| krt | `fb_t2q_pairs` | 2 | 118/139 | 121 | 145356349 | 0 | None/None (`None`, 0 DRC) | fired | fired (1c, 116/139, 0 DRC) | inapplicable_no_user_layer_graphics | inapplicable_no_qfn_package | inapplicable_two_layer_board | no-op (0 DRC) | `strict_incomplete` |
| krt | `fb_t2q_pairs2` | 2 | 120/139 | 105 | 137739409 | 0 | None/None (`None`, 0 DRC) | fired | fired (1c, 116/139, 0 DRC) | inapplicable_no_user_layer_graphics | inapplicable_no_qfn_package | inapplicable_two_layer_board | no-op (0 DRC) | `strict_incomplete` |
| krt | `flat_hierarchy` | 2 | 127/127 | 2 | 5159942 | 0 | 127/127 (`complete-clean`, 0 DRC) | fired | inapplicable_no_bus_clusters | inapplicable_no_user_layer_graphics | inapplicable_no_qfn_package | inapplicable_two_layer_board | no-op (0 DRC) | `strict_clean` |
| krt | `glasgow_revC` | 4 | 0/811 | 0 | 0 | 0 | 0/811 (`refused:input.nets`, 0 DRC) | inapplicable_input_refused:input.nets | inapplicable_input_refused:input.nets | inapplicable_input_refused:input.nets | inapplicable_input_refused:input.nets | inapplicable_input_refused:input.nets | no-op (0 DRC) | `strict_input_refused` |
| krt | `haasoscope_pro_max_test` | 10 | 246/544 | 74 | 152198181 | 0 | 219/544 (`incomplete`, 0 DRC) | fired | fired (10c, 242/544, 0 DRC) | inapplicable_no_user_layer_graphics | fired (234/544, 0 DRC) | inapplicable_original_rules_forbid_partial_vias | no-op (0 DRC) | `strict_incomplete` |
| krt | `lvds_converter_dualclk` | 2 | 54/54 | 16 | 1657876 | 0 | 54/54 (`complete-clean`, 0 DRC) | fired | inapplicable_no_bus_clusters | fired (1, 0 DRC) | inapplicable_no_qfn_package | inapplicable_two_layer_board | no-op (0 DRC) | `strict_clean` |
| krt | `orangecrab_ext_pll` | 6 | 0/735 | 0 | 0 | 0 | 0/735 (`refused:input.nets`, 0 DRC) | inapplicable_input_refused:input.nets | inapplicable_input_refused:input.nets | inapplicable_input_refused:input.nets | inapplicable_input_refused:input.nets | inapplicable_input_refused:input.nets | no-op (0 DRC) | `strict_input_refused` |
| krt | `qfn_csi_underpad_diff` | 4 | 4/4 | 2 | 495268 | 0 | 4/4 (`complete-clean`, 0 DRC) | fired | fired (1c, 4/4, 0 DRC) | inapplicable_no_user_layer_graphics | inapplicable_no_interior_qfn_candidates | inapplicable_original_rules_forbid_partial_vias | no-op (0 DRC) | `strict_clean` |
| krt | `qfn_diffpair_escape` | 2 | 1/1 | 0 | 4 | 0 | 1/1 (`complete-clean`, 0 DRC) | match | inapplicable_no_bus_clusters | inapplicable_no_user_layer_graphics | inapplicable_no_interior_qfn_candidates | inapplicable_two_layer_board | no-op (0 DRC) | `strict_clean` |
| krt | `qfn_interior_pads` | 2 | 3/3 | 0 | 59 | 0 | 3/3 (`complete-clean`, 0 DRC) | match | inapplicable_no_bus_clusters | inapplicable_no_user_layer_graphics | fired (3/3, 0 DRC) | inapplicable_two_layer_board | no-op (0 DRC) | `strict_clean` |
| krt | `qfn_underpad_coupling` | 2 | 0/0 | 0 | 0 | 0 | 0/0 (`complete-clean`, 0 DRC) | match | inapplicable_no_bus_clusters | inapplicable_no_user_layer_graphics | inapplicable_no_interior_qfn_candidates | inapplicable_two_layer_board | no-op (0 DRC) | `strict_clean` |
| krt | `rp2350_fpga_eensy_prePlane` | 6 | 152/227 | 31 | 39323292 | 9 | 86/227 (`incomplete`, 5 DRC) | match | fired (10c, 154/227, 11 DRC) | inapplicable_no_user_layer_graphics | fired (149/227, 5 DRC) | inapplicable_original_rules_forbid_partial_vias | no-op (9 DRC) | `strict_drc_fail` |
| krt | `sonde_u` | 2 | 66/66 | 1 | 1085926 | 0 | 66/66 (`complete-clean`, 0 DRC) | fired | inapplicable_no_bus_clusters | inapplicable_no_user_layer_graphics | inapplicable_no_qfn_package | inapplicable_two_layer_board | no-op (0 DRC) | `strict_clean` |
| krt | `splitflap_driver` | 2 | 201/201 | 82 | 10125031 | 0 | 201/201 (`complete-clean`, 0 DRC) | match | fired (8c, 201/201, 0 DRC) | inapplicable_no_user_layer_graphics | inapplicable_no_qfn_package | inapplicable_two_layer_board | no-op (0 DRC) | `strict_clean` |
| krt | `tigard` | 4 | 277/290 | 95 | 55219530 | 0 | 274/290 (`incomplete`, 0 DRC) | fired | fired (8c, 272/290, 0 DRC) | inapplicable_no_user_layer_graphics | fired (271/290, 0 DRC) | inapplicable_original_rules_forbid_partial_vias | no-op (0 DRC) | `strict_incomplete` |
| krt | `ulx3s` | 4 | 0/827 | 0 | 0 | 0 | 0/827 (`refused:input.nets`, 0 DRC) | inapplicable_input_refused:input.nets | inapplicable_input_refused:input.nets | inapplicable_input_refused:input.nets | inapplicable_input_refused:input.nets | inapplicable_input_refused:input.nets | no-op (0 DRC) | `strict_input_refused` |
| krt | `watchy` | 4 | 0/192 | 0 | 0 | 0 | 0/192 (`refused:input.nets`, 0 DRC) | inapplicable_input_refused:input.nets | inapplicable_input_refused:input.nets | inapplicable_input_refused:input.nets | inapplicable_input_refused:input.nets | inapplicable_input_refused:input.nets | no-op (0 DRC) | `strict_input_refused` |

## The four `fb_t2q` variants and native project rules

| Board | Net Classes | Patterns | Strict KiCad | Strict DRC | Class Width Issues | Bus Corridors | Plan Replay |
|---|---:|---:|---:|---:|---:|---|---|
| `fb_t2q_fresh` | 3 | 59 | 118/139 | 0 | 0 | fired (116/139, 0 DRC) | fired |
| `fb_t2q_human` | 3 | 59 | 119/139 | 0 | 0 | fired (116/139, 0 DRC) | fired |
| `fb_t2q_pairs` | 3 | 59 | 118/139 | 0 | 0 | fired (116/139, 0 DRC) | fired |
| `fb_t2q_pairs2` | 3 | 59 | 120/139 | 0 | 0 | fired (116/139, 0 DRC) | fired |

## QFN package boards and `--qfn-escape`

| Board | L | QFN Parts | Applicability | Strict KiCad | QFN Escape KiCad | Vias Delta | DRC Delta | Notes |
|---|---:|---|---|---:|---:|---:|---:|---|
| `StickHub` | 2 | U2 | `fired` | 222/226 | 223/226 | +10 | +0 | qfn underpad escape: 14 of 52 pin(s) given an under-pad/paired escape via |
| `glasgow_revC` | 4 | D20, D21, D22, D23 | `inapplicable_input_refused:input.nets` | 0/811 | None/None | +0 | +0 | none |
| `haasoscope_pro_max_test` | 10 | U2 | `fired` | 246/544 | 234/544 | +16 | +0 | qfn underpad escape: 233 of 765 pin(s) given an under-pad/paired escape via |
| `orangecrab_ext_pll` | 6 | U5, U8, U9 | `inapplicable_input_refused:input.nets` | 0/735 | None/None | +0 | +0 | none |
| `qfn_csi_underpad_diff` | 4 | U1 | `inapplicable_no_interior_qfn_candidates` | 4/4 | 4/4 | +0 | +0 | none |
| `qfn_diffpair_escape` | 2 | U1 | `inapplicable_no_interior_qfn_candidates` | 1/1 | 1/1 | +0 | +0 | none |
| `qfn_interior_pads` | 2 | U1 | `fired` | 3/3 | 3/3 | +0 | +0 | qfn underpad escape: 5 of 5 pin(s) given an under-pad/paired escape via |
| `qfn_underpad_coupling` | 2 | U1 | `inapplicable_no_interior_qfn_candidates` | 0/0 | 0/0 | +0 | +0 | none |
| `rp2350_fpga_eensy_prePlane` | 6 | U5, U6 | `fired` | 152/227 | 149/227 | +4 | -4 | qfn underpad escape: 21 of 155 pin(s) given an under-pad/paired escape via |
| `tigard` | 4 | U3 | `fired` | 277/290 | 271/290 | +10 | +0 | qfn underpad escape: 105 of 199 pin(s) given an under-pad/paired escape via |
| `ulx3s` | 4 | U6, U8 | `inapplicable_input_refused:input.nets` | 0/827 | None/None | +0 | +0 | none |
| `watchy` | 4 | U4 | `inapplicable_input_refused:input.nets` | 0/192 | None/None | +0 | +0 | none |

## Escalated trials reported separately (Item 173 separation)

These trials relax original board rules (explicit partial via spans on through-only stackups or `--fab-tier standard`).
No escalated trial that fails original-rule KiCad DRC or class-width checks counts as a clean win.

| Board | Trial | Fired | KiCad Routed | Partial/Micro Vias | New Orig DRC | Class Width | Item 173 Outcome |
|---|---|---|---:|---:|---:|---:|---|
| `interf_u` | `fab_tier_standard` | True | 200/200 | - | 48 | 0 | `escalated_original_rule_fail` |
| `StickHub` | `fab_tier_standard` | True | 224/226 | - | 161 | 0 | `escalated_original_rule_fail` |
| `multichannel_mixer-unrouted` | `fab_tier_standard` | False | 143/160 | - | 0 | 0 | `escalated_incomplete` |
| `kit-dev-coldfire-xilinx_5213` | `explicit_via_spans` | False | None/None | 0/0 | 0 | 0 | `escalated_incomplete` |
| `video` | `explicit_via_spans` | False | None/None | 0/0 | 0 | 0 | `escalated_incomplete` |
| `video` | `fab_tier_standard` | False | 1425/1458 | - | 0 | 0 | `escalated_incomplete` |
| `fb_t2q_fresh` | `fab_tier_standard` | False | 118/139 | - | 0 | 0 | `escalated_incomplete` |
| `fb_t2q_human` | `fab_tier_standard` | True | 131/139 | - | 0 | 1 | `escalated_original_rule_fail` |
| `fb_t2q_pairs` | `fab_tier_standard` | False | 118/139 | - | 0 | 0 | `escalated_incomplete` |
| `fb_t2q_pairs2` | `fab_tier_standard` | False | 120/139 | - | 0 | 0 | `escalated_incomplete` |
| `haasoscope_pro_max_test` | `explicit_via_spans` | False | 216/544 | 0/0 | 0 | 0 | `escalated_incomplete` |
| `haasoscope_pro_max_test` | `fab_tier_standard` | True | 272/544 | - | 389 | 0 | `escalated_original_rule_fail` |
| `qfn_csi_underpad_diff` | `explicit_via_spans` | False | 4/4 | 0/0 | 0 | 0 | `escalated_original_rule_clean` |
| `rp2350_fpga_eensy_prePlane` | `explicit_via_spans` | False | None/None | 0/0 | 0 | 0 | `escalated_incomplete` |
| `tigard` | `explicit_via_spans` | False | None/None | 0/0 | 0 | 0 | `escalated_incomplete` |
| `tigard` | `fab_tier_standard` | True | 288/290 | - | 222 | 0 | `escalated_original_rule_fail` |

## Audit verdict reconciliation and discrepancies

- `multichannel_mixer-unrouted`: strict_control: connectivity_count_delta: router reported 160/160, KiCad refilled counted 143/160 | bus_corridors: connectivity_count_delta: router reported 160/160, KiCad refilled counted 143/160 | native_rules: connectivity_count_delta: router reported 160/160, KiCad refilled counted 143/160 | saved_plan_replay: connectivity_count_delta: router reported 160/160, KiCad refilled counted 143/160 | saved_plan_replay: audit_vs_kicad_connectivity: audit reported complete-clean but KiCad refilled left 17 open connections | fab_tier_standard: connectivity_count_delta: router reported 160/160, KiCad refilled counted 143/160
- `esp_prog`: strict_control: input_eligibility_refusal: input.nets (Ref*): Duplicate component reference
- `glasgow_revC`: strict_control: input_eligibility_refusal: input.nets (REF**): Duplicate component reference
- `orangecrab_ext_pll`: strict_control: input_eligibility_refusal: input.nets (G***): Duplicate component reference
- `rp2350_fpga_eensy_prePlane`: strict_control: connectivity_count_delta: router reported 166/241, KiCad refilled counted 152/227 | bus_corridors: connectivity_count_delta: router reported 168/241, KiCad refilled counted 154/227 | native_rules: connectivity_count_delta: router reported 92/241, KiCad refilled counted 86/227 | qfn_escape: connectivity_count_delta: router reported 163/241, KiCad refilled counted 149/227 | saved_plan_replay: connectivity_count_delta: router reported 166/241, KiCad refilled counted 152/227
- `tigard`: strict_control: connectivity_count_delta: router reported 298/311, KiCad refilled counted 277/290 | bus_corridors: connectivity_count_delta: router reported 293/311, KiCad refilled counted 272/290 | native_rules: connectivity_count_delta: router reported 291/311, KiCad refilled counted 274/290 | qfn_escape: connectivity_count_delta: router reported 292/311, KiCad refilled counted 271/290 | saved_plan_replay: connectivity_count_delta: router reported 298/311, KiCad refilled counted 277/290 | fab_tier_standard: connectivity_count_delta: router reported 309/311, KiCad refilled counted 288/290
- `ulx3s`: strict_control: input_eligibility_refusal: input.nets (EMARD): Duplicate component reference
- `watchy`: strict_control: input_eligibility_refusal: input.nets (TP4): Duplicate component reference

### Root causes of discrepancies

1. **Item 164 input-eligibility refusals (`esp_prog`, `glasgow_revC`, `orangecrab_ext_pll`, `ulx3s`, `watchy`):** Each upstream KRT board contains duplicate component reference designators (`Ref*`, `REF**`, `G***`, `EMARD`, `TP4`). HyperRoute refuses routing cleanly with exit `1` and refusal code `input.nets` before writing copper.
2. **Multi-pad pin count offset (`tigard`, `rp2350_fpga_eensy_prePlane`):** `tigard` shows a constant +21 pin-entry offset (`298/311` router vs `277/290` KiCad; both show 13 open connections) and `rp2350_fpga_eensy_prePlane` shows a constant +14 offset (`166/241` vs `152/227`; both show 75 open connections) because KiCad merges repeated footprint pads while DSN exports individual pin entries. `rp2350_fpga_eensy_prePlane` also shows 9 `hole_clearance` findings under zero-SWIG DSN export (`kicad_noswig.py`) because NPTH slot drill offsets differ from SWIG `pcbnew` export. **Correction (item 223, 22 December 2026):** the holes are round and their positions were correct. The DSN had no hole clearance keepout around them.
3. **`multichannel_mixer-unrouted`:** Router routes 160/160 on-board connections (+40 off-board excluded by Item 36), while zero-SWIG SES import leaves 17 `B.Cu` rotated-footprint connections open (**correction, item 223, 22 December 2026:** the DSN had the drawing layers `User.1` to `User.3` as copper; [#344](https://github.com/lfarrand/hyperroute/pull/344) corrected this). Native `--pcb-in` audit reports `drc-failed` from 39 pre-existing violations on the input board, whereas relative KiCad DRC shows 0 new violations.
4. **Native `.kicad_dru` / `--pcb-in` timing on dense boards (`video`, `fb_t2q_*`, `rp2350`, `tigard`, `haasoscope`):** Passing `--pcb-in` compiles and runs `DruRuleEngine` on every edge query, hitting the bounded timeout on dense boards; `preflight` still succeeded on all 29 boards and DSN-only strict control stayed within budget.
5. **Item 173 escalated trials (`--fab-tier standard`, explicit partial via spans):** Every `--fab-tier standard` run that triggered escalation (`interf_u`, `StickHub`, `fb_t2q_human`, `haasoscope_pro_max_test`, `tigard`) failed original-rule KiCad DRC or class-width checks (`48`, `161`, `1` class-width, `389`, and `222` findings) and is classified `escalated_original_rule_fail`. No escalated trial is counted as a clean win, and zero optional modes are promoted to default.

## Controlled negative, determinism, and ECO checks

- `bga_explicit_span_rules`: passed=`True` ({"invalid_span_exit": 64, "microvias_placed": 1, "partial_vias_placed": 1, "passed": true, "routed": 1, "stderr_tail": "", "total": 1, "valid_span_exit": 0})
- `disabled_mode_byte_identity`: passed=`True` ({"board": "ecc83-pp", "default_eq_strict": true, "default_eq_two_layer_partial_vias": true, "passed": true, "two_layer_partial_vias_placed": 0})
- `permitted_pin_swap_eco`: passed=`True` ({"all_swaps_in_declared_group": true, "cli_exit": 0, "crossings_after": 0, "crossings_before": 1, "kicad_drc_errors": 0, "passed": true, "stderr_tail": "", "swaps_count": 1})
- `thread_equality_1t_vs_4t`: passed=`True` ({"board": "pic_programmer", "bus_expansions_equal": true, "bus_ses_equal": true, "passed": true, "plan_expansions_equal": true, "plan_ses_equal": true})

## Promotion decisions

| Mode | Option | Promoted | Fired Boards | Orig-Rule Failures | Rationale |
|---|---|---|---:|---:|---|
| `partial_vias` | `--allow-partial-vias / --via-span` | `False` | 0 | 0 | Requires explicit stackup drill-pair permission; original rules on all 29 boards forbid partial vias. |
| `native_rules` | `.kicad_pro / .kicad_dru project rules` | `False` | 19 | 1 | Active through project-rule extraction and preflight; keep strict original-rule enforcement. |
| `bus_corridors` | `--bus-corridors` | `False` | 13 | 1 | Opt-in guidance mode; keep opt-in so default routing remains unchanged. |
| `layer_guides` | `--guide-layer / --guide-mode` | `False` | 1 | 0 | Opt-in designer intent; requires User.* guide geometry matched to nets. |
| `qfn_escape` | `--qfn-escape` | `False` | 5 | 1 | Opt-in QFN under-pad escape; keep opt-in until positive multi-board gains justify promotion. |
| `permitted_swaps` | `--pin-swap` | `False` | 0 | 0 | Requires explicit caller-declared swap groups and ECO back-annotation; never auto-promote. |
| `audit_repairs` | `--repair-hygiene` | `False` | 0 | 1 | Opt-in post-route copper edit gated by ImprovementGate; keep explicit. |
| `saved_plan_replay` | `--plan FILE` | `False` | 24 | 1 | Replay matches strict control deterministically; explicit workflow entry point. |
| `fab_tier_standard` | `--fab-tier standard` | `False` | 5 | 5 | Escalated relaxation under Item 173; causes original-rule DRC failures on incomplete boards and must never become default. |
