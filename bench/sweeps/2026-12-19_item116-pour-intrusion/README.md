# Item 116. Foreign copper in the saved boards

19 December 2026. The check used native Windows, Clang 24, KiCad 10.0.9 and
the item 116 audit on base `345e8540`. The KiCad CLI and Python module both reported 10.0.9.
The eight demos came from that installation. The 21 KRT boards came from the base commit.

The eight demos have 6,204 intrusions on 16 zone layers. Only two KRT boards have
a power zone that the audit can check. Those two layers have no intrusions.
A zero in the **Layers** column means there was no qualifying zone layer.
A zero in the **Cuts** column means no single centre line crossed from boundary
to boundary. The check does not join a chain of tracks to detect a cut.
One via can count on more than one layer. These counts do not measure DRC violations.

| Suite | Saved board | Layers | Intrusions | Cuts |
|---|---|---:|---:|---:|
| Demo | ecc83-pp | 1 | 59 | 0 |
| Demo | interf_u | 1 | 365 | 0 |
| Demo | pic_programmer | 1 | 311 | 0 |
| Demo | StickHub | 5 | 1072 | 0 |
| Demo | multichannel_mixer-unrouted | 2 | 152 | 0 |
| Demo | complex_hierarchy | 1 | 328 | 0 |
| Demo | kit-dev-coldfire-xilinx_5213 | 3 | 1977 | 0 |
| Demo | video | 2 | 1940 | 0 |
| KRT | cap_chain | 0 | 0 | 0 |
| KRT | esp_prog | 0 | 0 | 0 |
| KRT | fb_t2q_fresh | 0 | 0 | 0 |
| KRT | fb_t2q_human | 0 | 0 | 0 |
| KRT | fb_t2q_pairs | 0 | 0 | 0 |
| KRT | fb_t2q_pairs2 | 0 | 0 | 0 |
| KRT | flat_hierarchy | 1 | 0 | 0 |
| KRT | glasgow_revC | 0 | 0 | 0 |
| KRT | haasoscope_pro_max_test | 0 | 0 | 0 |
| KRT | lvds_converter_dualclk | 0 | 0 | 0 |
| KRT | orangecrab_ext_pll | 0 | 0 | 0 |
| KRT | qfn_csi_underpad_diff | 0 | 0 | 0 |
| KRT | qfn_diffpair_escape | 0 | 0 | 0 |
| KRT | qfn_interior_pads | 0 | 0 | 0 |
| KRT | qfn_underpad_coupling | 0 | 0 | 0 |
| KRT | rp2350_fpga_eensy_prePlane | 0 | 0 | 0 |
| KRT | sonde_u | 1 | 0 | 0 |
| KRT | splitflap_driver | 0 | 0 | 0 |
| KRT | tigard | 0 | 0 | 0 |
| KRT | ulx3s | 0 | 0 | 0 |
| KRT | watchy | 0 | 0 | 0 |

## Checks

The Windows build used Clang 24.0.0, C++20, `-O0 -DNDEBUG` and `-ffp-contract=off`.
All 58 Catch2 cases passed with the filter
`[board_audit],[audit_report]~[cli],[thermal_dc],[kicad_pcb]`.
The seven cases with `[pour_intrusion]` passed 63 assertions.
The final executable for the saved board check reproduced all 29 rows byte for byte.

On a synthetic disconnected board, both `--net-current` and `--currents-file`
gave 0.14 mm² without the foreign track and zero with it. The CLI wrote JSON and HTML
and returned 2 for the one open connection. The DC result is a simulation.
There is no physical measurement for comparison.

## Repeat the check

Build [counts.cpp](counts.cpp) as C++20 with the project include folder and the
generated headers. Link it to the same `kr_core` library as the command line program.
Pass the paths from `tools/bench.py` (DEMOS), then the KRT board paths in file name
order. The program writes one JSON object per board in argument order.
[counts.json](counts.json) adds the suite, relative file name and Git blob ID
(`git hash-object --no-filters`) to each object. Compare the rows by file name.
For one board, use `--pcb-in` and `--audit-json`. Read `hygiene.pours`.

No board was stripped, routed, imported or refilled. No currents were supplied
for the saved boards. The synthetic Catch2 cases check the DC comparison.
This record gives no evidence about routing speed, DRC, default session equality
or thread determinism.
