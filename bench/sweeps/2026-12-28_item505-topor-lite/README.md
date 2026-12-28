# Item 505. TopoR Lite on Windows

## Access check on 28 December 2026

**Unavailable on StudyPC.** The Windows application lists, standard program folders,
Start menus and PATH showed no TopoR Lite installation.
The [Eremex TopoR page](https://www.eremex.ru/products/delta-design/topor/) links to
a [demo download](https://www.eremex.ru/downloads/16/832/).
That page requires a login and directs new users to register. We stopped there.

The [English downloads page](https://www.eremex.com/downloads/) returned HTTP 404.
The [current product list](https://www.eremex.ru/produkty/) lists Delta Design and SimPCB Lite.
Neither product establishes the terms for standalone TopoR Lite.

The public pages did not confirm a current Lite license, permission to publish comparisons, or pin, net and layer limits.
The [earlier investigation](../../../docs/TOPOR_COMPARISON.md) found no vendor confirmation for the claim of 125 nets.
The adapter assumes no numerical limit. Lee must supply an authorized installation and confirm the applicable terms and limits.
No registration, purchase or TopoR run occurred. No speed claim applies.

## Board status

We ran the access check on all 29 boards. Each board and its rule files kept their original SHA-256 hashes.
All boards below have status `unavailable` for the same access reason. There are zero results and zero license or size exclusions.
We cannot classify a board as too large without a confirmed limit.

| Suite | Boards with no authorized Lite installation |
|---|---|
| KiCad demos (8) | ecc83-pp, interf_u, pic_programmer, StickHub, multichannel_mixer-unrouted, complex_hierarchy, kit-dev-coldfire-xilinx_5213, video |
| KRT (21) | cap_chain, esp_prog, fb_t2q_fresh, fb_t2q_human, fb_t2q_pairs, fb_t2q_pairs2, flat_hierarchy, glasgow_revC, haasoscope_pro_max_test, lvds_converter_dualclk, orangecrab_ext_pll, qfn_csi_underpad_diff, qfn_diffpair_escape, qfn_interior_pads, qfn_underpad_coupling, rp2350_fpga_eensy_prePlane, sonde_u, splitflap_driver, tigard, ulx3s, watchy |

## Procedure for one public board

Use the Python interpreter of KiCad 10.0.9 and put its `kicad-cli` on PATH.
Use a new work directory outside the repository. Replace the uppercase arguments with actual values.

1. Check the license and the project rules. If the license prohibits the comparison or the rules cannot match, record the reason and stop.
   Use `prepare BOARD.kicad_pcb WORK --exclude "REASON"` for this case. Without license confirmation, `prepare` records `unavailable`.
2. Set each confirmed limit with `--max-pins`, `--max-nets` or `--max-layers`.
   The adapter counts pin references and nets in the DSN network and layers in the DSN structure.
   If the license uses different measures, check those limits separately before the run.
3. Record the version, license reference, options, stop rule and selection rule.
   Supply no license key or account information.

```text
python tools/topor_lite_adapter.py prepare BOARD.kicad_pcb WORK --hyperroute EXE --version VERSION --license "TERMS" --rules-match --options "OPTIONS" --stop-rule "STOP" --selection-rule "SELECT"
```

4. Continue only for `prepared`. Keep the printed `receipt_sha256` separately.
   The adapter writes `plan.json` before HyperRoute starts. It records the HyperRoute version, binary hash and project options.
   The adapter saves the plan and the control session hash in `ready.json`.

5. Import `WORK/topor_lite/BOARD.dsn` into Lite. Apply the same project and custom rules as the control.
   The operator must verify the effective settings in Lite. File hashes alone cannot verify the settings in the application.
   If the settings differ, stop and record the exclusion.

6. Apply the recorded stop and selection rules. Export the selected variant to `WORK/topor_lite/BOARD.ses` with `BOARD.dsn` as its base design.
7. Save the JSON output of this command. Repeat the command with the same arguments to check the record again.

```text
python tools/topor_lite_adapter.py score BOARD.kicad_pcb WORK --receipt SHA256 --variant "VARIANT" > result.json
```

The adapter records the variant and both session hashes in `exports.json` before import.
It checks each session twice against one stripped board. The result gives the item 238 connection score,
independent pad connections, new DRC errors by identity, via count and track length in millimeters.

A new error or a different repeat score gives `failed`. An incomplete clean route gives `partial`.
Only a complete clean route gives `ok`. Keep the results for each router separate.
Never include an unavailable or excluded board in a score.

## Referee check

The live test uses the synthetic two-pad board from `tests/fixtures/via_protection/not_stated.kicad_pcb`.
The operator input is a test session with two tracks and one via.
It supplies no evidence about the quality of TopoR Lite.

On StudyPC, `pcbnew` and `kicad-cli` both reported 10.0.9.
The control used HyperRoute 0.1.0 at `12afb1457aece60a726524971fccec763861af4f`.
Both sessions connected the two pads with zero new DRC errors.
The test session gave 10.0 mm of track and one via on each check.
Removal of the second track gave `partial`. A track across the board edge gave `failed` with both pads connected.
