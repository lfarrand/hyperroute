# Coupled differential-pair and paired-via routing (Step D2 / plan item 57)

13 December 2026. Head-to-head verification of HyperRoute's native `.kicad_pcb` differential-pair router (`src/diff_pair_router.cpp`) using KiCad 10.0.8 native DRC (`kicad-cli pcb drc`) and `pcbnew` connectivity checks. Every routed output below has zero new KiCad 10.0.8 DRC violations, byte-identical determinism across repeated runs, and preserves the atomic pair invariant (both legs routed together or rolled back together).

Machine-readable figures: [comparison.json](comparison.json).

## Verified pair definitions on the corpus boards

All three corpus boards below lack `.kicad_pro`, `.kicad_dru` and stackup definitions, so KiCad 10.0.8 built-in floors apply (`min_track_width = 0.20 mm`, `min_clearance = 0.20 mm`, `min_via_diameter = 0.50 mm`, `min_via_drill = 0.30 mm`, `min_hole_to_hole = 0.25 mm`, `min_copper_edge_clearance = 0.50 mm`).

| Board | Layers | Pair | P net (pads) | N net (pads) | Topology and routing status |
|---|---:|---|---|---|---|
| `bench/corpus/krt/qfn_csi_underpad_diff.kicad_pcb` | 4 | `CSI_CLK` | `CSI_CLK_P` (`U1:29`, `J1:4`) | `CSI_CLK_N` (`U1:30`, `J1:3`) | 2-pad point-to-point; auto-discovered and routed |
| `bench/corpus/krt/qfn_csi_underpad_diff.kicad_pcb` | 4 | `CSI_D0` | `CSI_D0_P` (`U1:31`, `J1:2`) | `CSI_D0_N` (`U1:32`, `J1:1`) | 2-pad point-to-point; auto-discovered and routed |
| `bench/corpus/krt/lvds_converter_dualclk.kicad_pcb` | 2 | `/CLK` | `/CLK+` (`J1:2`, `R3:1`, `IC4:2`, `IC4:7`) | `/CLK-` (`J1:1`, `R3:2`, `IC4:1`, `IC4:6`) | Multi-pad (termination + dual inputs); requires explicit endpoints |
| `bench/corpus/krt/lvds_converter_dualclk.kicad_pcb` | 2 | `/DATA` | `/DATA+` (`J1:5`, `R4:1`, `IC4:10`) | `/DATA-` (`J1:4`, `R4:2`, `IC4:9`) | Multi-pad (termination + receiver); `/DATA` branch verified with explicit `J1:5/4 -> IC4:10/9` |
| `bench/corpus/krt/qfn_diffpair_escape.kicad_pcb` | 2 | `DP1` | `DP1_P` (`U1:23`) | `DP1_N` (`U1:24`) | 1-pad QFN escape stub (no load footprint); cleanly refused |
| `bench/corpus/krt/qfn_diffpair_escape.kicad_pcb` | 2 | `DP2` | `DP2_P` (`U1:21`) | `DP2_N` (`U1:22`) | 1-pad QFN escape stub (no load footprint); cleanly refused |

Notes on the corpus definitions:

- On `qfn_csi_underpad_diff.kicad_pcb`, `U1` has a 0.50 mm QFN pad pitch and a netless 3.5 x 3.5 mm `F.Cu` thermal pad (`U1:49`), while `J1` is a 2.54 mm-pitch 4-pin through-hole header (`1.70 mm` pads). The natural pad-to-pad distance difference between the 0.50 mm QFN and 2.54 mm header accounts for ~2.0 mm of planar skew prior to Step D3 length/phase tuning.
- On `lvds_converter_dualclk.kicad_pcb`, `/CLK` (3 pads) and `/CLK_N` (4 pads) are single-ended outputs of `IC4`, not a differential pair. Because `/CLK+/-` and `/DATA+/-` are multi-pad nets with parallel termination resistors (`R3`, `R4`), `discover_diff_pairs_by_name` leaves endpoints unset and `route_diff_pair` refuses to guess unless explicit endpoints are supplied.
- On `qfn_diffpair_escape.kicad_pcb`, `U1` is the sole footprint on the board and only `FOREIGN` has two pads (`U1:31`, `U1:32`), so `DP1` and `DP2` have no load pads; `route_diff_pairs` refuses both cleanly and leaves the board byte-identical.

## Four-layer CSI head-to-head (`0.20 mm` width, `0.20 mm` gap)

Comparison on `bench/corpus/krt/qfn_csi_underpad_diff.kicad_pcb` at `0.20 mm` width and `0.20 mm` target edge gap (0.05 mm gap tolerance, 5 deg angle tolerance, 0.05 mm sample step). Both the D1 `RoutedPairView` metric (`measure_coupled_pair_metrics`, stopping at pad copper boundary) and an independent `pcbnew` all-segments check (summing all raw `PCB_TRACK` segments, matching the Waffle protocol) are shown. The earlier Waffle v2 published figures on the same board and rule setting are included for reference ([Waffle quality sweep](../2026-11-27_waffle-routing-quality/README.md)); Waffle was not re-run here.

| Variant | New KiCad DRC | Unconnected | Expansions | Vias (paired / unpaired) | `CSI_CLK` parallel % (D1 / `pcbnew`) | `CSI_CLK` max uncoupled (mm) | `CSI_CLK` skew P-N (mm, D1 / `pcbnew`) | `CSI_D0` parallel % (D1 / `pcbnew`) | `CSI_D0` max uncoupled (mm) | `CSI_D0` skew P-N (mm, D1 / `pcbnew`) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| HyperRoute ordinary nets (DSN/SES) | 0 | 0 | — | 0 / 3 | 0.0% / 0.0% | 21.91 | +1.72 / +1.72 | 0.0% / 0.0% | 17.11 | +2.13 / +2.13 |
| HyperRoute D2 `Joint` | 0 | 0 | 39,884 | 1 / 0 | **88.5%** / **86.9%** | 2.56 | +2.25 / +1.39 | **81.2%** / **81.2%** | 2.76 | +1.52 / +1.52 |
| HyperRoute D2 `LeadAndFollow` | 0 | 0 | 136,955 | 1 / 1 | **86.2%** / **84.7%** | 1.91 | -1.16 / -1.50 | **79.8%** / **78.2%** | 2.80 | -0.37 / -0.61 |
| Waffle v2 declared pairs (published ref) | 0 | 0 | — | — | — / 69.9% | — | — / ±1.05 | — / 71.1% | — | — / ±0.50 |

Key takeaways from the CSI comparison:

- **Coupling quality**: Both D2 strategies raise coupled length within `0.20 ± 0.05 mm` from `0.0%` (ordinary nets) to `86.9%` / `81.2%` (`Joint`) and `84.7%` / `78.2%` (`LeadAndFollow`) on the independent `pcbnew` all-segments check — beating the published Waffle v2 reference (`69.9%` / `71.1%`) on both pairs with `202.0 um` minimum edge gap (`200 um` floor + `1 um` routed margin + `1 um` diagonal rounding cushion).
- **`Joint` vs `LeadAndFollow`**: `Joint` uses 3.4x fewer expansions (`39,884` vs `136,955`), maintains a tighter mean coupled edge gap (`202.0 um` vs `208.5–211.6 um`), and places only symmetric paired vias (`CSI_CLK` planar on `F.Cu`, `CSI_D0` dropping a symmetric paired via at `0.710 mm` pitch just outside `U1:49` to escape under the thermal pad on `In1.Cu`), whereas `LeadAndFollow` inserted one unpaired via on `CSI_CLK_N`. `LeadAndFollow` achieved smaller raw planar skew prior to Step D3 tuning (`-1.16 / -0.37 mm` vs `+2.25 / +1.52 mm`), because the follower naturally absorbed part of the 2.54 mm header asymmetry on the outer bend.
- **D1 view vs raw `pcbnew` length difference**: `CSI_CLK_N` enters the 1.70 mm circular THT pad `J1:3` on its perimeter 0.858 mm before the pad centre; D1's `extract_routed_pair_view` stops at the pad boundary (as needed for electrical delay), whereas raw `PCB_TRACK` summation includes the in-pad stub. Both checks are reported above.
- **Pad groups and connectivity**: KiCad 10.0.8 `pcbnew` and `kicad-cli pcb drc` confirm `0` unconnected items and exact P/N pad connectivity (`CSI_CLK_P`: `U1:29-J1:4`, `CSI_CLK_N`: `U1:30-J1:3`, `CSI_D0_P`: `U1:31-J1:2`, `CSI_D0_N`: `U1:32-J1:1`) on all three HyperRoute variants.

## Paired-via escape, impossible gap, and LVDS branch checks

Every fixture below was written losslessly as `.kicad_pcb` and checked natively with KiCad 10.0.8 `kicad-cli pcb drc` and `pcbnew`.

| Fixture and mode | Routed | New KiCad DRC | Unconnected (base -> out) | Paired / unpaired vias | Parallel % | Max uncoupled (mm) | Skew P-N (um) | Notes |
|---|---:|---:|---:|---:|---:|---:|---:|---|
| 4-layer paired-via escape (`Joint`) | yes | 0 | 2 -> 0 | 1 / 0 | 89.9% | 0.74 | +81.2 | `0.50 / 0.30 mm` vias at `0.710 mm` pitch; polarity preserved; `GND` return check passed |
| 4-layer paired-via escape (`LeadAndFollow`) | yes | 0 | 2 -> 0 | 1 / 0 | 87.6% | 1.50 | -232.7 | `0.50 / 0.30 mm` vias at `0.710 mm` pitch; polarity preserved; `GND` return check passed |
| Impossible gap (`80 um` strict vs `200 um` floor) | no (refused) | 0 | 2 -> 2 | 0 / 0 | — | — | — | Refused before proposing copper; output byte-identical to input; both endpoints preserved |
| `lvds_converter_dualclk` `/DATA` branch (`Joint`) | yes | 0 | 54 -> 52 | 0 / 0 | 78.3% (73.4% `pcbnew`) | 1.22 | +225.2 | Explicit endpoints `J1:5/4 -> IC4:10/9` connected cleanly; parallel termination `R4` left unrouted as requested |

## Methodology and environment

- **Compiler and build**: AMD clang 24.0.0git (`x86_64-pc-windows-msvc`), Release (`-O3 -ffp-contract=off`), Ninja, built out of tree.
- **KiCad verification**: KiCad 10.0.8 `kicad-cli pcb drc` (delta against unrouted baseline via `tools/kicad_roundtrip.py`) and KiCad 10.0.8 `pcbnew` (`BuildConnectivity()`, `GetUnconnectedCount(False)`, pad-group verification, and independent Waffle-protocol parallelism/gap sampling).
- **Determinism and atomicity**: Repeated runs of `route_diff_pairs` on `qfn_csi_underpad_diff.kicad_pcb` produced byte-identical `.kicad_pcb` output and identical expansion counts for both `Joint` and `LeadAndFollow`. `check_pair_atomicity_invariant` passed on every output.
- **Scope note**: No wall-clock timing claims are made here; this sweep measures geometry, DRC legality, coupling quality, and deterministic expansion counts only. Ordinary DSN/SES routing is untouched (`[golden]` hashes unchanged).
