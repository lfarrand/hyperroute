# Item 138. Saved route quality on 19 December 2026

[Results](results.jsonl) has one line per board. Each line gives the routed and
original (`designer`) values for the board and each class. See the [definitions](../../../docs/BENCHMARKS.md#route-quality).
These are the saved boards from `pc/0034` and `krt-boards/0027` at `80b3995a`.
The original is the copper in the supplied file. Its author and completion can vary.

Both Python paths gave the same values for all 58 files (8 demos and 21 KRT
boards, two copies each). This includes 43 class rows on each side. The
comparison path uses `load_board` and `quality`. The benchmark reads the original
with `designer_quality`. Both use the same copper parser and measures.
The pad lists matched. The segment counts agreed with the saved copper records.
The five earlier original results also matched (`cap_chain`, `esp_prog`, `ecc83-pp`,
`StickHub` and `interf_u`).

## What the counts mean

The saved graph counts all connected pad links without zone fills. The historical
KiCad score counts the gain from the stripped board. Five boards had direct pad
contacts before routing. The difference equals the number of links from those
contacts on each board. The other 24 had no difference.

| Board | Saved links | Direct pad links | KiCad gain | Router report |
|---|---:|---:|---:|---:|
| glasgow_revC | 813 | 68 | 745 | 813 |
| orangecrab_ext_pll | 553 | 5 | 548 | 553 |
| rp2350_fpga_eensy_prePlane | 227 | 46 | 181 | 195 |
| tigard | 311 | 21 | 290 | 311 |
| ulx3s | 695 | 4 | 691 | 695 |

The saved router report for `rp2350_fpga_eensy_prePlane` excludes 32 off-board
connections. Its total is 241 of 273 possible links. It reports 195 routed.
Keep these counts separate. Do not use the saved graph as a new session report.

- Twelve originals have no tracks. On three of them, direct pad contacts give
  a positive denominator and zero segments per link. This gives no evidence of
  better routing.
- Six originals have tracks but no connected pad links. No copper group joins
  two pads on `fb_t2q_fresh`, `fb_t2q_pairs`, `fb_t2q_pairs2`, `qfn_diffpair_escape`,
  `qfn_interior_pads` or `qfn_underpad_coupling`. The last board also has no
  routed spans. A zero denominator gives null rates.
- Eleven boards have tracks and connected links on both sides. For example,
  `interf_u` has 3.61 bends per link and 24 jogs in the saved result, against
  2.37 and 14 in the original (198 and 197 links). The links can differ.
  A jog count does not show that a jog is safe to remove.
- Bus and pair estimates depend on names and geometry. The bus score exists on
  15 routed boards and 8 originals. The pair estimate exists on 11 and 4.
  A null value is unavailable. The four via bins use a mean on each net.
  Only the two-pad histogram gives exact via counts per connected two-pad net.
- Thirteen pairs of boards have matching project net settings. The other 16
  have no project file on either side. They use the default class.

## Board comparison

Each cell gives the routed result first and the original second. The [full results](results.jsonl)
also give corner counts, via distributions and class values. Rates and lengths use two decimal places.
Read `n/a` as unavailable.

| Board | Links | Bends/link | Spans/link | Jogs | Wrong-way share | Bus score | Uncoupled mm |
|---|---:|---:|---:|---:|---:|---:|---:|
| ecc83-pp | 20 / 14 | 0.80 / 2.93 | 1.80 / 4.21 | 0 / 6 | 0.45 / 0.38 | n/a / n/a | n/a / n/a |
| interf_u | 198 / 197 | 3.61 / 2.37 | 5.29 / 3.71 | 24 / 14 | 0.54 / 0.89 | 0.07 / 0.06 | n/a / n/a |
| pic_programmer | 125 / 86 | 1.50 / 3.16 | 2.67 / 4.30 | 2 / 11 | 0.49 / 0.59 | n/a / n/a | n/a / n/a |
| StickHub | 222 / 193 | 1.31 / 3.45 | 2.49 / 6.70 | 10 / 47 | 0.47 / 0.47 | 0.15 / n/a | 88.82 / n/a |
| multichannel_mixer-unrouted | 160 / 36 | 1.41 / 2.89 | 2.65 / 3.89 | 3 / 5 | 0.44 / 0.73 | n/a / n/a | n/a / n/a |
| complex_hierarchy | 112 / 87 | 1.46 / 3.15 | 2.58 / 4.20 | 4 / 2 | 0.40 / 0.60 | n/a / n/a | n/a / n/a |
| kit-dev-coldfire-xilinx_5213 | 534 / 422 | 2.95 / 5.42 | 4.78 / 6.95 | 48 / 114 | 0.48 / 0.46 | 0.01 / 0.23 | n/a / n/a |
| video | 1434 / 1240 | 3.23 / 4.73 | 5.04 / 6.40 | 174 / 468 | 0.54 / 0.75 | 0.04 / 0.28 | n/a / n/a |
| cap_chain | 4 / 0 | 1.00 / n/a | 2.00 / n/a | 0 / 0 | 0.06 / n/a | n/a / n/a | 26.91 / n/a |
| esp_prog | 45 / 0 | 1.78 / n/a | 2.93 / n/a | 0 / 0 | 0.57 / n/a | n/a / n/a | 19.07 / n/a |
| fb_t2q_fresh | 115 / 0 | 4.59 / n/a | 6.83 / n/a | 41 / 385 | 0.50 / 0.55 | 0.00 / 0.00 | n/a / n/a |
| fb_t2q_human | 118 / 95 | 4.22 / 9.57 | 6.36 / 13.89 | 32 / 36 | 0.57 / 0.44 | 0.02 / n/a | n/a / n/a |
| fb_t2q_pairs | 115 / 0 | 4.59 / n/a | 6.83 / n/a | 41 / 385 | 0.50 / 0.55 | 0.00 / 0.00 | n/a / n/a |
| fb_t2q_pairs2 | 118 / 0 | 3.55 / n/a | 5.61 / n/a | 20 / 379 | 0.48 / 0.57 | 0.02 / 0.00 | n/a / n/a |
| flat_hierarchy | 127 / 0 | 1.43 / n/a | 2.60 / n/a | 0 / 0 | 0.48 / n/a | n/a / n/a | n/a / n/a |
| glasgow_revC | 813 / 68 | 1.63 / 0.00 | 2.95 / 0.00 | 66 / 0 | 0.51 / n/a | 0.11 / n/a | 433.19 / n/a |
| haasoscope_pro_max_test | 336 / 0 | 1.56 / n/a | 2.93 / n/a | 13 / 0 | 0.52 / n/a | 0.00 / n/a | 1890.40 / n/a |
| lvds_converter_dualclk | 54 / 0 | 1.43 / n/a | 2.93 / n/a | 0 / 0 | 0.45 / n/a | n/a / n/a | 61.03 / n/a |
| orangecrab_ext_pll | 553 / 23 | 1.33 / 21.87 | 2.62 / 32.26 | 35 / 276 | 0.47 / 0.53 | 0.04 / 0.03 | 102.43 / 21.27 |
| qfn_csi_underpad_diff | 4 / 0 | 2.25 / n/a | 4.00 / n/a | 0 / 0 | 0.51 / n/a | n/a / n/a | 73.57 / n/a |
| qfn_diffpair_escape | 1 / 0 | 0.00 / n/a | 1.00 / n/a | 0 / 0 | 0.00 / 0.02 | n/a / n/a | n/a / 0.16 |
| qfn_interior_pads | 3 / 0 | 0.00 / n/a | 1.00 / n/a | 0 / 0 | 0.40 / 0.02 | n/a / n/a | n/a / 0.16 |
| qfn_underpad_coupling | 0 / 0 | n/a / n/a | n/a / n/a | 0 / 0 | n/a / 1.00 | n/a / n/a | n/a / n/a |
| rp2350_fpga_eensy_prePlane | 227 / 157 | 1.86 / 4.54 | 3.11 / 5.76 | 31 / 112 | 0.48 / 0.52 | 0.00 / 0.00 | 12.40 / 13.44 |
| sonde_u | 66 / 0 | 1.18 / n/a | 2.36 / n/a | 0 / 0 | 0.52 / n/a | n/a / n/a | n/a / n/a |
| splitflap_driver | 201 / 0 | 1.78 / n/a | 3.24 / n/a | 3 / 0 | 0.55 / n/a | n/a / n/a | n/a / n/a |
| tigard | 311 / 21 | 1.57 / 0.00 | 2.86 / 0.00 | 23 / 0 | 0.47 / n/a | 0.05 / n/a | n/a / n/a |
| ulx3s | 695 / 4 | 1.62 / 0.00 | 2.99 / 0.00 | 40 / 0 | 0.48 / n/a | 0.01 / n/a | 205.85 / n/a |
| watchy | 178 / 0 | 1.53 / n/a | 2.78 / n/a | 12 / 0 | 0.52 / n/a | 0.00 / n/a | 27.33 / n/a |

## Repeat the check

Use native Windows, KiCad 10.0.9 Python and the same version of `kicad-cli` on
PATH. Use the saved demo and KRT folders from item 112. Each must contain
`NAME.ses`, `NAME.routed.kicad_pcb` and any matching project file.
Use the original KiCad demos and the KRT corpus. From the repository root,
extract only the two item 112 records to a new folder. Use an unused output path.
Set `$demos` and `$krt` to the two saved folders.

```powershell
$check = New-Item -ItemType Directory -Path "$env:TEMP/item138-check"
git archive -o "$check/inputs.tar" 15f979d90f3f5ca9caf3ec5c80e025b19e1640f2 bench/history/pc/designer-parity bench/history/krt-boards/designer-parity
tar -xf "$check/inputs.tar" -C "$check"
$here = "bench/sweeps/2026-12-19_item138-route-quality"
& "C:/Program Files/KiCad/10.0/bin/python.exe" "$here/replay.py" $demos $krt "$check/bench/history" "$check/results.jsonl"
(Get-FileHash "$check/results.jsonl").Hash -eq (Get-FileHash "$here/results.jsonl").Hash
```

The script checks each original board, routed board and session against the
SHA-256 values from item 112. It records the project hashes separately.
KiCad reads temporary copies for the comparison. No router runs. This check does not verify a fresh session,
new violations, determinism or the next PC records. Item 139 still waits.
