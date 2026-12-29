# Search cost for parallel tracks (item 339)

**28 December 2026. Keep the item 338 report only.** The trial reduced the parallel length on all three boards.
It lost ten connections on `video`. This loss meets the stop condition in
[item 339](../../../docs/PLAN.md#339-add-a-cost-for-long-parallel-runs-to-the-search).
The branch removes the trial cost. The router does not accept the experimental `route_cost` key.

We did not measure speed on Lee's PC. Other builds used the PC.
The loss of connections alone rules out this version of the cost.

## Functional check on 28 December

The control used Merge Train 24, `ec8eef28b48055fbd795a6c3ec07cb67cabd82e4`.
The trial used the code in `9980001985e19a1d96f30487d381df04aed39d38`.
The build used a copy of the changes on the train base.
The source and test files matched the Git objects in the trial commit.

The host was `ub-1` (Linux, in use). The compiler was GCC 13.4.0 with
`-O3 -DNDEBUG -ffp-contract=off -Werror`. Both runs used four threads and ordinary pages.
KiCad CLI 10.0.9 and `pcbnew` 10.0.9 exported and checked the boards without pours.
The two runs used the same DSN bytes, project rules and net names on each board.
Only the trial set `route_cost` to true.

The table gives the item 338 length for each pair at a maximum gap of 1.5 mm.
The first audit used a 2 mm limit. A second audit used a 0.001 mm limit.
The bound means that the second audit found no length above that limit.
The last column gives the wall time for the router process on the shared Linux host.
These times cannot resolve the 10% limit on Lee's PC.

| Board | Run | Parallel mm | Router | KiCad | New DRC | Expansions | Vias | Track mm | Wall s, in use |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| interf_u | Control | 7.9943 | 198/200 | 198/200 | 0 | 32,889,047 | 86 | 4698.3 | 16.843 |
| interf_u | Trial | ≤0.001 | 199/200 | 199/200 | 0 | 28,488,495 | 92 | 4928.3 | 17.493 |
| coldfire | Control | 23.2833 | 534/534 | 534/534 | 0 | 251,654,514 | 359 | 8702.8 | 180.164 |
| coldfire | Trial | ≤0.001 | 534/534 | 534/534 | 0 | 281,192,647 | 383 | 8754.3 | 312.000 |
| video | Control | 82.4593 | 1434/1458 | 1434/1458 | 0 | 1,003,230,893 | 927 | 33488.6 | 489.232 |
| video | Trial | ≤0.001 | 1424/1458 | 1424/1458 | 0 | 1,037,808,012 | 982 | 33973.0 | 1238.521 |

Both named nets connected on `interf_u` and `coldfire` in both runs.
On `interf_u`, the trial connected `/DONE` and `/PC-A5` but left `/PC-A1` open.
Thus, the increase in the total does not mean that all previous connections stayed complete.
On `coldfire`, the trial used 11.7% more expansions and 24 more vias.

On `video`, the control connected one of the two connections on `/X_CLK`.
The trial connected both. Both runs connected all eight connections on `/MXA10`.
The total number of open connections increased from 24 to 34.
The trial added 55 vias and 484.4 mm of track.

The [results](named-results.json) include every open net, the rule options and the SHA-256 hashes of the routers, DSNs and sessions.
KiCad found no new DRC violations or class width errors on any of the six imports.

## What the trial changed

The plan specified an edge gap for two nets. A step near the other track cost up to half an extra step.
The cost applied on the same copper layer or the next copper layer.
It did not apply across a third layer. The audit measured the parallel length after import.

The first replay disabled coarse corridors for all nets on a board with a named pair.
On `interf_u`, no search used a corridor. The control had 1034 successful corridor searches.
The revised code kept the usual search for other nets and had 1039 successful corridor searches.
The table excludes the first replay. We stopped its `video` run before completion.

## Checks of the trial commit

GCC 13 and GCC 15 compiled the router and tests with `-O3 -Werror -ffp-contract=off`.
MSVC 19.52 compiled the library and the changed test file with `/W4 /WX`.
All three builds passed the item 339 tests, the DRU router tests and the golden sessions.
Clang-Tidy 18 with GCC 14 headers found no project warnings in the eight changed C++ files.

On `ub-5`, 3910 of 3914 CTest cases passed on the first run. Four cases did not run.
We enabled the three live KiCad checks and supplied the SatNOGS board after a SHA-256 check.
All four passed on the second run.

On `ub-2`, Clang 21 covered 118 of the 120 changed executable lines in `src` and `include` (98.3%).
The test filters were `[item339],[golden],[dru_router]` and `[routing_plan],[parallel_runs],*corridor*`.
The two lines without coverage were the unknown-key list and the exemption for explicit channel legs.

The default and full checks in `tools/ci_regression.py` passed on `ub-1`.
The trial program used no plan on the eight demos or the three variants with custom rules.
KiCad found no new DRC violations or class width errors.
The [eight demo sessions](default-sessions.json) matched the control bytes, expansion counts and search counts.

`tools/determinism.py --threads 4 --project-rules` ran each of the 11 inputs twice with four threads and once with one thread.
All three runs gave identical session bytes, expansion counts and search counts for each input.
The named tests used four threads. We stopped the named tests after the loss on `video`.

## Synthetic test

Use the trial commit for this test. Run `kr_tests "[item339]" -s`.
Measure the distance between the track centres halfway between the pads.

Two 0.2 mm tracks connect pads 20 mm apart. A layer rule keeps each track on its own layer.
The control uses no cost. The old rule is equivalent to
`--keep-away net:CLK:net:ADC:0:2.5:1`. The trial uses a 2.3 mm edge gap.
The channel width is 12 mm or 2.5 mm.

The first test used the unmodified library at train base `29207c079` (GCC 13).
The ordinary penalty left both adjacent-layer sessions byte-identical to the control.
The table gives the distance between centres in mm and the number of A* expansions.
The MSVC 19.52 build on 28 December gave the same results as the first Clang 18.1.3 build.
The grid was 0.25 mm. The PC was in use.

| Layers | Channel | Control | Existing rule | Plan cost |
|---|---|---:|---:|---:|
| Same | Open | 1.00 / 158 | 2.50 / 1829 | 2.50 / 547 |
| Same | Narrow | 0.75 / 158 | 1.00 / 774 | 1.00 / 453 |
| Adjacent | Open | 0 / 158 | 0 / 158 | 2.50 / 1252 |
| Adjacent | Narrow | 0 / 158 | 0 / 158 | 1.00 / 498 |
| Ground plane between | Open | 0 / 158 | 0 / 158 | 0 / 158 |
| Ground plane between | Narrow | 0 / 158 | 0 / 158 | 0 / 158 |

Both nets connected in every case. The verifier found no violations.
The plan cost kept session bytes and expansion counts equal at one and four threads.
The result was equal to the control with the switch off or with an empty list.
The same applies to a permitted group, a common length group or a plane between layers.

The fixed-track test checks that the final copper keeps the detour without a layer rule.
The tests also check the board width, the KiCad width rules and the keep-away rules.
The test for concurrent work checks that the two nets never share a wave.

## Three boards with clocks

Use the KiCad 10.0.9 demos below. Keep the same net names for all runs.
Use the item 338 audit on the imported copper.

The limit is 2 mm for the total unshielded parallel length at a gap of 1.5 mm or less.
This is the sum for the pair. It can include more than one segment.
The control must exceed the limit for a valid comparison.

| Demo stem | CLOCK | VICTIM | Saved parallel length (mm) |
|---|---|---|---:|
| `interf_u` | `/CLKLCA` | `/PC-A0` | 7.9943 |
| `kit-dev-coldfire-xilinx_5213` | `/TCLK` | `/DSI` | 23.2833 |
| `video` | `/X_CLK` | `/MXA10` | 82.4593 |

## Source of the clock pairs

On 26 December, the item 338 audit at `29207c0798c335591ca9136202fd8aab0cc4009b`
selected the longest non-exempt finding on each board. The aggressor pattern was `*CLK*`
and the victim pattern was `*`. Both names of each selected pair occur in the DSN.
The trial CLI reproduced all three lengths with the exact pairs in the table.

The saved `interf_u` and `video` imports already had open connections (audit exit 2).
The `coldfire` audit returned 0. Check the named findings even when the exit code is 0.

The audit read private copies of the three completed demo runs from item 296
(`7684f177a282f2f922fde1975689eb695a9dfd5d`, KiCad 10.0.9, 16 threads, pours stripped,
PC in use). The recorded router SHA-256 is
`753211ec43b5f4e618d20f6594b8bd5e927a241fb088cc16256c261e4e8fe400`.
The hashes below match the run manifests. These boards serve only to select pairs.
They give no timing result or comparison with a new route.

| Board | SHA-256 of imported PCB |
|---|---|
| `interf_u` | `e5de585f15f0c75462714bd7777ebbbb05dbaeabb3db174ff8e63a469b4437c0` |
| `kit-dev-coldfire-xilinx_5213` | `fdf4b68907b0f1fd344de5f7b79369f1d619238010375a9f24cd54383aa210a8` |
| `video` | `ed13f791a60c6a4376e946aa82b32593cef64b2614df75fed902e9b7e076fd57` |

## Repeat the functional check

Use the control and trial commits above. Use a separate directory for each build.
Use the same relative output path in each directory. KiCad includes this path in the DSN header.
Check that both `kicad-cli version` and `pcbnew.GetBuildVersion()` give 10.0.9.

For each board, replace CLOCK and VICTIM with the names in its row. Save this as `control.json`.

```json
{
  "schema_version": 1,
  "parallel_runs": {
    "aggressors": ["CLOCK"], "victims": ["VICTIM"],
    "max_length_mm": 2, "max_gap_mm": 1.5
  },
  "stages": [{"stage": "route"}, {"stage": "verify"}]
}
```

Copy the control to `trial.json`. Add `"route_cost": true` inside `parallel_runs` in the trial only.
Use one directory per board.

Use the Python interpreter with `pcbnew`. Set `pcb` to the absolute path of the demo.
Set `stem` to its file name without the extension. Set `router` to the absolute executable path.
Set `plan` to `control.json` for the control and `trial.json` for the trial.

```sh
out="control/$stem"
mkdir -p "$out"
python3 tools/kicad_roundtrip.py run "$pcb" "$out" "$router" --threads 4 \
    --plan "$plan" --plan-report "$out/plan.json" > "$out/row.json"
"$router" --pcb-in "$out/$stem.routed.kicad_pcb" --audit-board \
    --plan control.json --audit-json "$out/audit.json"
```

Check the import and every exit code. The router and audit can return 2 for a board with open connections.
Check the score, new violations, net opens and class widths.
Compare the DSN bytes and project rules. Record the router and KiCad counts, vias and `copper.track_mm`.

For the named pair, use `measured_value` from the `plan:max_length_mm` finding.
Repeat both audits with a 0.001 mm limit. Check for missing nets or unavailable data.
Report the bound if no finding remains.
