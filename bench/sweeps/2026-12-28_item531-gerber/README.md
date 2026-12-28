# Item 531. Gerber inspection on 28 December 2026

The full JSON reports matched byte for byte on all 8 KiCad demos and all
21 boards in `bench/corpus/krt`. The reference was Merge Train 24 at
`ec8eef28b48055fbd795a6c3ec07cb67cabd82e4`. The candidate was the item 531
change on that commit. Each candidate run used the same plots as the reference.

[parity.csv](parity.csv) gives the board SHA-256, counts and report size.
For each demo and KRT board, the report SHA-256 applies to the reference and
both candidate runs. Existing findings are part of the comparison. For the
two large boards, the digest applies only to the two candidate runs.

## Large boards and drill input

The process limit was 1,500 seconds per large board. This is the 25-minute
limit in item 531. It covers inspection and report output. It excludes plotting.

- `jetson-agx-thor-baseboard` finished within the limit with 23,667 islands and
  3,377 drills. The diagnostic run counted 85,619 boundary edges on island
  4672. The audit now restricts drill contact tests to nearby cutouts and
  reuses the physical groups for the report.
- `vme-wren` finished within the limit with 15,096 islands and 4,904 drills.
  In stack order, only 610,478 primitives remained for the last layer with
  9,653 operations. Its temporary edges exceeded that allowance. The reader
  now processes dense layers first and assigns island IDs in stack order.
  The package limit stays at 4,000,000 primitives.
- `RoyalBlue54L-Feather` produced `T1C0.000` in
  `RoyalBlue54L-Feather-PTH.drl`. The source has 0.00001 mm drills.
  They round to zero at the export precision. Inspection returned exit code 1
  and `input.geometry`, identified the file and tool and listed no completed
  outputs. There is no audit result for this input.

## How to repeat the check

Use KiCad 10.0.9 and the original boards. Jetson is in `bench/corpus/large`.
VME and RoyalBlue are installed KiCad demos. Use `plot_board_fab_outputs`
and `prepare_gerber_manifest` from `tools/fab_output_check.py` once per board.
Run each executable on the staged manifest with the default profile.

```text
hyperroute --inspect-gerber gerber_stage/manifest.json --report report.json
```

Keep each report in a separate file. Compare the complete files before you
parse the counts. Run one inspection at a time.

Lee's PC was in use. It ran Windows 11 Pro on an AMD Ryzen 9 9950X3D2 with
AC power, the High performance plan and sleep disabled. The builds used
MSVC 19.52 Release (`/O2`) and ordinary pages. The candidate executable
SHA-256 was `f1d6006b30f86a601257470d3148fa102fed846c7f09be48eefe84d931947f64`.
The timeout checks completion only. This run makes no comparative speed claim.
