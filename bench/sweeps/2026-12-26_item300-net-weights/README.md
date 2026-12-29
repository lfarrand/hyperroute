# Item 300. Net weights for placement

## Protocol of 26 December 2026

This protocol precedes the first run. It contains no results.
The [manifest](protocol.json) fixes the board and project hashes, split, roles, fixed connectors and seed.

Item 47 supplies the seven net roles. Item 178 compared weights on the eight demos.
Item 299 checked the same inputs after changes to the legalizer.
Use these eight boards for this placement experiment. It does not cover the 21 KRT boards.

Keep the three demo calibration boards of item 175. Add coldfire to give each half one large board.
Reserve ecc83-pp, the mixer, StickHub and video for the check.
Both halves have prior placement data. Only the first half can affect the selection.
Do not start a check placement until the complete calibration record fixes the choice.

1. Use the KiCad 10.0.9 demos and the project for each board. Use the mixer project for its unrouted board.
2. Remove tracks, vias and zone fills. Withhold all unlocked parts as in item 178.
   Keep the nine StickHub connectors J1 to J9 fixed. Item 299 found no position for J8 in full placement.
   Use missing mode on this board to keep these edge positions. Use full placement on the other seven boards.

3. Use seed 1. Repeat each placement with identical input. Require identical board bytes and a legal placement.
4. Keep the region rules in all arms. Use the present weights, then equal weights of 1.
   For each role in manifest order, halve its final net weights, then double them. Keep the other roles unchanged.
5. Route each arm once under the same project rules. Use the item 178 SWIG-free path and KiCad DRC with zone refill.
   Use one binary for the whole experiment. The PC is in use. Make no time comparison.

## Decision rule

Require all 64 calibration rows. A failed or illegal placement, changed input, missing result, timeout or inconsistent connection count stops the experiment.
Do not omit a board or give a failed run a score of zero.
Keep every DRC result. A new violation disqualifies that arm. If equal weights fail DRC, report no decision.

For each arm, take the arithmetic mean of the four KiCad routed fractions.
Use exact fractions so that each board has the same influence and ties are exact.
Select the highest mean among the clean inferred arms. Equal weights are the independent control.
For a tie, prefer the present weights, then the first change in step 4.
If no inferred arm qualifies, report no decision.

Check equal, present and the selected arm on all four other boards.
If the selection is the present arm, use its check result once. This gives 8 or 12 check routes.
Do not reuse results across distinct arms, even for identical placements.

Report each board's routed count, total and new DRC count.
The selection must have zero new DRC violations and a strictly higher check mean than equal weights.
A tie, a loss or a new violation triggers the item 300 recommendation for equal weights.
An incomplete check or an unsafe control gives no decision. Do not select again on check data.
A separate review must precede any default change.

## Run the experiment

Commit `1deeeddba` fixes the protocol and input hashes. The base commit is `29207c079`.
The `equal` arm keeps the inferred region rules. The older `uniform` option also removes those rules.
The runner uses the exact placer checks and checks the fixed parts, board outline and zones.

Item 178 reported fixed connectors outside the outline on `interf_u` and `video`.
As of 28 December, `interf_u` must pass with no findings, both on the first run and on replay.
Only `video` can return exit 3 with the exact fixed findings from the
[item 178 record](../2026-12-20_item178-demo-placement/results.json).
The runner checks all fixed positions. It rejects new findings, a change to a fixed position or a missing part.

Each arm must have the same connection total for a board. A change after zone refill stops the comparison.
For example, item 178 reported totals from 1454 to 1458 on video. The new runs must check this risk.

Use the native WSL file system on the PC. Build the Release program in a separate directory.
Use the same binary and output directory for both phases.
Run this input check from the repository root. It starts no placement or route.

```sh
python3 tools/net_weight_sweep.py inputs
```

Wait for admission to the serial queue. Set the two paths for this build.
Keep both phases in one job. Run one router at a time.

```sh
export ROUTER="$HOME/hr-work/t21-300/build/hyperroute"
export OUT="$HOME/hr-work/t21-300/records"
flock /tmp/hr-functional29.lock flock /tmp/hr-heavy-train.lock "$HOME/hr-work/briefs/heavy.sh" bash -ec '
  python3 -u tools/net_weight_sweep.py calibrate --router "$ROUTER" --out "$OUT"
  python3 -u tools/net_weight_sweep.py check --router "$ROUTER" --out "$OUT"
'
python3 tools/net_weight_sweep.py report --out "$OUT"
```

The runner saves each complete row. After an interruption, repeat the same command to resume.
The first phase writes `calibration.json`. The second phase verifies that file and records its hash in `check.json`.

If the totals differ, the file keeps the rejected row and its new DRC count.
The `rejected` entry gives the board, arm, expected total and actual total.
The runner stops. Resume and report repeat the error without a new route or a decision.

Exit 2 can mean that the router tried all connections and left some open.
Each row must show `stopped_early=false`, `connections_not_attempted=0` and an empty `pins_not_found` list.
The runner keeps the available counts and router evidence if these checks fail.
It rejects the record on restart, even if the session contains copper.

The report command verifies both files without a route. File both records with the build commit and compiler version.
Record any failure and its cause. Do not change the split or repeat the selection after the check.

## Results of 28 December 2026

**No decision.** Calibration selected `half:ground_rail`. The equal-weight control added 373 DRC violations on the mixer.
The selected arm added 365. The decision rule requires a safe control before the kill criterion can apply.
The default stays `inferred`. No arm gained approval from this run.

### Inputs and checks

- Base `ec8eef28b48055fbd795a6c3ec07cb67cabd82e4` plus the Item 300 change to `src/placer.cpp`
  (SHA-256 `be3a4da0bc0509dfae23434b5e17427b1aa011df68f5117cc58bdf3d2c674743`).
- WSL2 native storage, GCC 14.2.0, Release, `-O3 -Werror -ffp-contract=off`, ordinary pages, PC in use. No speed claim.
  The build reused objects from `3ce346df8`. Its source and headers match the base byte for byte.
  The only change between the two commits was in `docs/AUDIT_COVERAGE.md`. The binary retains the earlier build ID.
- One binary for both phases, SHA-256 `616d9348b8be04116a5bbb2077d35ca5e4f3368549aeaf64de8b438a6f231a32`.
  KiCad 10.0.9, SWIG-free export and import, project rules and zone refill. All eight board and project hashes matched.
- The placer now checks the complete copper bounds of any fixed part before it uses the approximate pad disks.
  It still checks the courtyard separately. All 16 placements on `interf_u` passed with 23 movable parts and no fixed findings.
  The regression checks all 62 fingers, a 1 µm overhang, an overhanging courtyard, incomplete bounds and a cutout.

### Calibration

The [64 rows](calibration.json) have identical repeat placements and no off-board connections.
All new violations in this phase occurred on `complex_hierarchy`. Five inferred arms passed DRC on all four boards.
The best of these, `half:ground_rail`, multiplies the final ground weights by 0.5 and keeps all other weights and region rules.
The control scored higher, but the protocol reserves the comparison with the control for the check half.

| Arm | complex_hierarchy | interf_u | pic_programmer | coldfire | Mean | New DRC |
|---|---:|---:|---:|---:|---:|---:|
| `inferred` | 110/112 | 136/200 | 125/125 | 509/534 | 90.383% | 2 |
| `equal` | 112/112 | 146/200 | 125/125 | 497/534 | 91.518% | 0 |
| `half:power_rail` | 112/112 | 144/200 | 125/125 | 516/534 | 92.157% | 5 |
| `double:power_rail` | 112/112 | 129/200 | 125/125 | 514/534 | 90.189% | 0 |
| `half:ground_rail` | 110/112 | 135/200 | 125/125 | 521/534 | 90.820% | 0 |
| `double:ground_rail` | 112/112 | 121/200 | 125/125 | 499/534 | 88.486% | 2 |
| `half:switching_node` | 110/112 | 136/200 | 124/125 | 509/534 | 90.183% | 2 |
| `double:switching_node` | 110/112 | 136/200 | 124/125 | 509/534 | 90.183% | 2 |
| `half:clock_or_high_speed` | 110/112 | 141/200 | 125/125 | 487/534 | 89.978% | 2 |
| `double:clock_or_high_speed` | 110/112 | 145/200 | 125/125 | 518/534 | 91.930% | 2 |
| `half:analog_or_rf` | 111/112 | 136/200 | 125/125 | 488/534 | 89.623% | 0 |
| `double:analog_or_rf` | 112/112 | 136/200 | 125/125 | 515/534 | 91.110% | 2 |
| `half:control_or_enable` | 110/112 | 139/200 | 125/125 | 490/534 | 89.869% | 2 |
| `double:control_or_enable` | 110/112 | 148/200 | 125/125 | 514/534 | 92.117% | 2 |
| `half:digital_signal` | 112/112 | 127/200 | 125/125 | 522/534 | 90.313% | 0 |
| `double:digital_signal` | 112/112 | 133/200 | 125/125 | 511/534 | 90.548% | 0 |

### Holdout

The first check stopped at the initial `StickHub` placement after the helper's 180-second timeout.
The second check started from the first holdout board with the 600-second placement limit of the Item 178 experiment.
It used the same router and [calibration](calibration.json) without a new selection.
The first six rows matched byte for byte (partial file SHA-256 `2c43111f9d8c16e26973a8a895ab51fab18b1e3b11b053651dba44e1c4783d94`).
The [second attempt](holdout.log) also timed out before the first `StickHub` placement finished.
The [check record](check.json) contains 6 of 12 rows. Each placement repeated exactly.
Neither `StickHub` nor `video` has a route in this record. The report command rejects it as incomplete.
The StickHub placement needs investigation before another run. No score replaces a missing result.

| Board | Arm | Routed | New DRC |
|---|---|---:|---:|
| ecc83-pp | `inferred` | 20/20 | 0 |
| ecc83-pp | `equal` | 20/20 | 0 |
| ecc83-pp | `half:ground_rail` | 20/20 | 0 |
| multichannel_mixer-unrouted | `inferred` | 200/200 | 377 |
| multichannel_mixer-unrouted | `equal` | 200/200 | 373 |
| multichannel_mixer-unrouted | `half:ground_rail` | 200/200 | 365 |

### Mixer diagnosis

An independent [replay of the three mixer arms](mixer-drc.json) reproduced each placed board hash, session hash and DRC count.
KiCad found no violations before routing. Each arm routed all 200 connections.
The SWIG-free DSN uses the net class dimensions. The project sets higher board minimums.
The equal-weight arm had 199 track width errors, 87 via diameter errors and 87 annular width errors.

| Dimension | Exported geometry | Project minimum |
|---|---:|---:|
| Track width | 0.200 mm | 0.300 mm |
| Via diameter | 0.600 mm | 1.500 mm |
| Annular width | 0.150 mm with a 0.300 mm drill | 0.300 mm |

`tools/kicad_noswig.py` writes the class widths and via sizes.
`_pro_rules` in `tools/kicad_roundtrip.py` passes clearance limits but omits these three minimums.
A new comparison needs an exporter that honors all three limits. This run keeps the original inputs and every violation.

### Default routing

All [29 session pairs](sessions.csv) matched byte for byte without `--place` on `ub-5`.
Each pair used the same KiCad 10.0.9 DSN and project flags, with default router options.
The 8 demo and 21 KRT inputs came from the Item 377 export. The check verified each source board and DSN hash.
KiCad 10.0.9 imported the changed sessions and found zero new DRC violations on every board.
This comparison used the default benchmark path with `pcbnew` and no zone refill.
The two GCC 13.4.0 Release binaries from `ub-1` had these SHA-256 hashes.

- Base `ec8eef28b` — `0a3f1ec3dca2d962531e393e44a9cf313c7d4a759216b10c568e5409c478f8c8`
- Item 300 — `109d2b2e10f7e0453f59626f114834bda7a53491538dab9f23df1839f3f8e529`

## Calibration attempt of 27 December 2026 (stopped at interf_u)

This run is incomplete and failed at row 17 of 64. It gives no selection, no check run, no Kill-criterion verdict and no default change.
The default `--place-weights` mode stays `inferred`.

### Provenance

- Source commit: `2a3c9b2c038494b3b1689429b808b6306de67a7d` (frozen protocol commit `1deeeddba7b760860a19cc84e145bab18b6ce334`).
- Protocol SHA-256 (`protocol.json`): `0380e5f6d7cfe1c8a6c4da186ee1476932ff1190242936c9cd1ccceab3957da0`.
- Compiler: `c++ (Ubuntu 13.3.0-6ubuntu2~24.04.2) 13.3.0`.
- Router binary SHA-256: `e58d5570d7ae97d505b98a5f63bfca5fcb5893b9a920bda7dab51afd938ea4d4`.
- KiCad: `10.0.9` CLI, SWIG-free path, zone refill enabled.
- Host mode: WSL2 native storage (`~/hr-work/t21-300`), ordinary pages, PC in use, no timing claims.
- Queue locks: `/tmp/hr-functional29.lock`, `/tmp/hr-heavy-train.lock` and `~/hr-work/briefs/heavy.sh`.
- Retained partial record: [calibration-2026-12-27.json](calibration-2026-12-27.json) (`de7c94b70919d84c0b947db75ee9b8b1aecf8a296b400b6c07421384cd0ab440`, 16 of 64 rows, no `result` field).
- Retained run log: [run.log](run.log) (sanitized committed copy SHA-256 `5c0e576c1a5f2ec5c7e972b60f0f3228622811a9be44753b7a6813524ce94b4a`, relative traceback paths and no trailing whitespace; raw untouched WSL log `~/hr-work/t21-300/serial-300/run.log` SHA-256 `9df9d2e20a16eb792b57f251b19e5746071e351133e62dbbfefba448abcb1dff`; admitted `2026-12-27T08:06:12+00:00`, exit 1 at `2026-12-27T08:24:32+00:00`).

### Completed calibration rows (16 of 64)

All 16 arms completed on `complex_hierarchy/complex_hierarchy` (68 movable parts, 112 connections, 0 off-board connections, repeat placement matched on every arm).

| Arm | Routed / Total | New DRC | Router exit | Placed SHA-256 (prefix) | Session SHA-256 (prefix) |
|---|---:|---:|---:|---|---|
| `inferred` | 110/112 | 2 | 2 | `c5922d5750c6` | `6e0bb9dd8658` |
| `equal` | 112/112 | 0 | 0 | `b268a1bc699a` | `1bdb623ced7c` |
| `half:power_rail` | 112/112 | 5 | 0 | `91496307739e` | `4e9d8bf976e1` |
| `double:power_rail` | 112/112 | 0 | 0 | `438c43ef3459` | `ec0a63cc290b` |
| `half:ground_rail` | 110/112 | 0 | 2 | `26a8f34aed73` | `af5ea642ea0e` |
| `double:ground_rail` | 112/112 | 2 | 0 | `c8b5eeb189ce` | `0cb9ed38e9b9` |
| `half:switching_node` | 110/112 | 2 | 2 | `c5922d5750c6` | `6e0bb9dd8658` |
| `double:switching_node` | 110/112 | 2 | 2 | `c5922d5750c6` | `6e0bb9dd8658` |
| `half:clock_or_high_speed` | 110/112 | 2 | 2 | `c5922d5750c6` | `6e0bb9dd8658` |
| `double:clock_or_high_speed` | 110/112 | 2 | 2 | `c5922d5750c6` | `6e0bb9dd8658` |
| `half:analog_or_rf` | 111/112 | 0 | 2 | `7c1883b836d6` | `344648ee6bba` |
| `double:analog_or_rf` | 112/112 | 2 | 0 | `be462447323e` | `4652bfc3bf90` |
| `half:control_or_enable` | 110/112 | 2 | 2 | `c5922d5750c6` | `6e0bb9dd8658` |
| `double:control_or_enable` | 110/112 | 2 | 2 | `c5922d5750c6` | `6e0bb9dd8658` |
| `half:digital_signal` | 112/112 | 0 | 0 | `1db22790a5b8` | `cc91387bd16c` |
| `double:digital_signal` | 112/112 | 0 | 0 | `06ca0a54a084` | `5a57db87ef1e` |

No rows ran on `interf_u/interf_u`, `pic_programmer/pic_programmer`, `kit-dev-coldfire-xilinx_5213/kit-dev-coldfire-xilinx_5213` or the four check boards.

### Stop at interf_u and classification of BUS1 pad 1

Calibration stopped at `interf_u/interf_u` (`inferred`, seed 1) with exit 1 at `tools/net_weight_sweep.py:156`:

```text
ValueError: inferred placement failed. place-only input: ok=false, placed=23/23, unplaced=0, weights=inferred, seed=1, reason=pad '1' of 'BUS1' lies outside board outline
```

Source geometry in `/usr/share/kicad/demos/interf_u/interf_u.kicad_pcb`:

- Board outline (`Edge.Cuts`): main body `X = [79.375, 194.945] mm`, `Y = [34.290, 133.350] mm`; bottom edge-connector tab `X = [90.805, 172.085] mm`, `Y = [133.350, 142.494] mm`.
- `BUS1` (`interf_u:BUS_PC`, value `BUSPC`): locked fixed ISA edge connector at `(131.445, 138.430) mm`, angle `0.0 deg`, layer `F.Cu`, with 62 rectangular `connect` pads of size `1.778 mm x 7.620 mm`.
- `BUS1` pad `1`: layer `B.Cu`, center `(169.545, 138.430) mm`, copper rectangle `X = [168.656, 170.434] mm`, `Y = [134.620, 142.240] mm`.
- Clearance inside the bottom tab: pad `1` right copper edge is `1.651 mm` inside `172.085 mm`, and its bottom copper edge is `0.254 mm` inside `142.494 mm`. All 62 pads (`X = [92.456, 170.434] mm`, `Y = [134.620, 142.240] mm`) and the `BUS1` courtyard (`X = [91.445, 171.445] mm`, `Y = [133.430, 142.430] mm`) lie inside the original outline.
- `P1` (`DSUB-25`, value `DB25FEMELLE`): locked fixed edge connector at `(182.100, 72.400) mm`, angle `90.0 deg`, 27 pads inside `X = [181.300, 185.740] mm`, courtyard extending to `X = 201.910 mm` (`6.965 mm` past the right edge `194.945 mm`).

Classification:

1. **Not a moved part and not an overhanging pad in the source board.** `BUS1` is locked in the source board (`locked=true`), stays fixed during preparation (`check_fixed_parts` drift count 0) and placement (`0` `locked_part_moved` findings; `23/23` movable parts placed), and its actual rectangular pad `1` copper lies completely inside the `Edge.Cuts` tab.
2. **Preexisting placer legality-checker defect (false positive on a locked high-aspect-ratio non-`J`/`P` connector pad).**
   - `src/place_route_loop.cpp:1350` sets circular `pad_radius_um = 0.5 * max(1778, 7620) = 3810 um` (`3.810 mm`). A `3.810 mm` circle at `(169.545, 138.430) mm` reaches `X = 173.355 mm`, which exceeds the tab right edge `172.085 mm` by `1.270 mm`.
   - `src/placer.cpp:1344-1351` adds a locked part to `cp.fixed_connectors` (which enables exact `local_copper_um` outline checks via `fixed_copper_inside` at `src/placer.cpp:5727`) only when the reference matches `J<digit>` or `P<digit>`, or when the footprint or value contains `pinheader`, `pinsocket` or `connector`. `BUS1` (`interf_u:BUS_PC`, `BUSPC`) does not match, so the checker falls back to the circular `pad_radius_um` check at `src/placer.cpp:5734`.
3. **Why the sweep runner rejected the placement.**
   - Item 178 (`bench/sweeps/2026-12-20_item178-demo-placement/results.json`) recorded two fixed findings on `interf_u`: `BUS1` pad `1` (`out_of_bounds`) and `P1` courtyard (`out_of_bounds`).
   - Item 103 (`b5c2d1f0a`, PR #292, Decision 35) classified `P1` as a `fixed_connector` and cleared its courtyard overhang finding, leaving only the single `BUS1` finding.
   - `tools/net_weight_sweep.py:156` checks exact list equality against the two-entry item 178 list (`[BUS1, P1]`). Because `hyperroute` now returns the one-entry list (`[BUS1]`), the runner stops before routing `interf_u`.
   - `video` in the check split has the same item 178 pattern (`BUS1` pad `A1` plus five `J`/`P` fixed connector courtyard findings).
