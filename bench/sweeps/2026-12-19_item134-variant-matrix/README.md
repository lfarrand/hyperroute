# Item 134, development screen, 19 December 2026

The [matrix](matrix.json) uses saved KiCad 10.0.9 counts for all 29 development
boards. It covers the default and two of the five fixed alternatives. No router
ran for this screen. The recorded seconds come from the source files. Do not
use them to compare speed.

| Choice | Clean connections | Gain over the default |
| --- | ---: | ---: |
| Default | 6,735 | 0 |
| Pass rollback | 6,742 | +7 |
| Prune unroutable nets | 6,747 | +12 |
| Per-board oracle | 6,755 | +20 |

The best single option in this screen is pruning. The oracle adds eight more
connections. It keeps the default on `orangecrab_ext_pll`. These are all the
boards with a change. Each of the other 25 has a zero delta for both options.

| Board | Rollback | Pruning | Oracle |
| --- | ---: | ---: | ---: |
| glasgow_revC | 0 | +3 | +3 |
| haasoscope_pro_max_test | +7 | +14 | +14 |
| orangecrab_ext_pll | 0 | -8 | 0 |
| rp2350_fpga_eensy_prePlane | 0 | +3 | +3 |

All 87 saved results have zero new DRC violations. None failed, was skipped
or lacked a score. The three options outside this screen have no entries.
The [C12 study](../2026-12-16_phase-p-c12-m2-qualification/README.md)
used `90aaee99` for the options and the controls from `69c26b7` in
`pc/0026` and `krt-boards/0019`. The tool checks the board, suite, connection
total and the changes in connections, vias and expansions against those controls.
The JSON gives the file paths. It retains the route time in seconds for each
result. Control times have the precision of the history records.

## Repeat the screen

From the repository root, use a new output directory.

```text
python tools/variant_matrix.py --screen --out D:/hr-item134-screen
```

## Remaining checks

Leave item 134 open and item 135 pending. Use the
[sealed evaluation protocol](../../../docs/BENCHMARKS.md#item-134-variant-matrix-and-sealed-evaluation).
The mixed builds and missing options prevent a decision at the 15-connection
threshold. Do not change a default or open the held-out set.

When the PC router slot is available, use KiCad 10.0.9 Python with
`kicad-cli` on the path. Set `ROUTER` to the executable and `COMMIT` to its
full source SHA. Run the following command in PowerShell with a new directory.

```powershell
python tools/variant_matrix.py --router $env:ROUTER --commit $env:COMMIT --out D:/hr-item134-full
```

Save the raw reports and the new matrix. Record the compiler, build flags,
host, power plan and slot state. Check all 174 attempts, including parallel A*
on all 21 KRT boards. Review the per-board losses and the oracle gain over the
default. Run the separate soft keep-away partner checks from #264 before any
promotion. The screen gives no result for those checks or for determinism.
