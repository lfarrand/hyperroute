# Item 280 · Verified portfolio sessions on 29 public boards

**17 boards offered more than one session. 12 had a single session.**
The kill criterion was not met. It calls for removing the list if at least 25 of 29
boards have a single member. Lee decides whether to ship the list.

All 56 retained sessions imported into KiCad 10.0.9 with zero new DRC violations.
These are deterministic counts and hashes from Linux. No timing comparison was made.

## Method

The base was `2aabd609fec1310cdcc5c96ef9829025c93110ea` with the Item 280 changes.
The GCC 13 release build used the four attempts from `--portfolio 4`, the size of
the IPC high-completeness preset. Other routing options used the CLI defaults
and each project's rules. A different portfolio size can give a different set.

Use `tools/bench.py` with `--demos` and separately with `--boards bench/corpus/krt`.
Pass `--portfolio 4 --portfolio-pareto --threads 4` after `--`. Keep the default
stripping of tracks and pours and use the board stem for both DSN and SES names.
This run used the same board lists, `kicad_roundtrip.prepare` and `project_rules`.
No time or expansion cap was set. The four `fb_t2q` entries count separately.

For each completed attempt the router checked clearance and copper connectivity
of completed pad-to-pad nets. An open connection counts against the first
objective. Equal triples keep the lowest attempt index. A result survives if no
other verified result equals or improves every figure and improves at least one.
These are the router's figures before import. The automatic ranking still uses
micrometre ties and is independent of the frontier.

For each member in `portfolio_pareto.frontier`, the sweep checked the SHA-256
of the UTF-8 session bytes, imported them with `kicad_roundtrip.import_ses` and
compared `drc` with the stripped board using `new_violations`. The JSON records
the DSN digest and each member's attempt, metrics, automatic selection flag,
session digest and new violation count. It omits session contents and local paths.

As a determinism check, `pic_programmer` ran again at 1 and 8 threads. Both
runs matched the 4-thread run byte for byte on the automatic session and all
three frontier sessions, with the same order, measures and SHA-256 digests.

## Frontiers

Each triple gives open connections, via count and total track length in nanometres.

| Suite | Board | Members | Frontier |
|---|---|---:|---|
| KiCad | `ecc83-pp` | 1 | `(0, 0, 206036135)` |
| KiCad | `interf_u` | 3 | `(2, 86, 4698266308)` · `(3, 66, 4826752674)` · `(3, 68, 4802645108)` |
| KiCad | `pic_programmer` | 3 | `(0, 1, 1833686636)` · `(0, 2, 1801808994)` · `(0, 4, 1781501078)` |
| KiCad | `StickHub` | 2 | `(3, 44, 532394128)` · `(4, 50, 520746327)` |
| KiCad | `multichannel_mixer-unrouted` | 1 | `(0, 36, 1633744473)` |
| KiCad | `complex_hierarchy` | 2 | `(0, 0, 1191136109)` · `(0, 1, 1172676783)` |
| KiCad | `kit-dev-coldfire-xilinx_5213` | 4 | `(0, 359, 8702804786)` · `(0, 368, 8606828689)` · `(2, 348, 8456881907)` · `(3, 237, 8066335641)` |
| KiCad | `video` | 3 | `(24, 927, 33488623703)` · `(32, 900, 33117580678)` · `(38, 914, 32001277122)` |
| KRT | `cap_chain` | 1 | `(0, 0, 26911270)` |
| KRT | `esp_prog` | 1 | `(1, 14, 251233427)` |
| KRT | `fb_t2q_fresh` | 2 | `(18, 124, 1038892442)` · `(22, 123, 1002442709)` |
| KRT | `fb_t2q_human` | 1 | `(21, 100, 893902146)` |
| KRT | `fb_t2q_pairs` | 2 | `(18, 124, 1038892442)` · `(22, 123, 1002442709)` |
| KRT | `fb_t2q_pairs2` | 1 | `(20, 97, 978184780)` |
| KRT | `flat_hierarchy` | 1 | `(0, 1, 1717386081)` |
| KRT | `glasgow_revC` | 2 | `(70, 263, 3545322936)` · `(72, 266, 3471486374)` |
| KRT | `haasoscope_pro_max_test` | 3 | `(198, 187, 2943068449)` · `(207, 177, 2813281963)` · `(208, 173, 2985390692)` |
| KRT | `lvds_converter_dualclk` | 2 | `(0, 12, 472012630)` · `(0, 17, 431850393)` |
| KRT | `orangecrab_ext_pll` | 3 | `(188, 143, 1464913580)` · `(193, 124, 1444177530)` · `(201, 123, 1360602887)` |
| KRT | `qfn_csi_underpad_diff` | 1 | `(0, 3, 74174221)` |
| KRT | `qfn_diffpair_escape` | 1 | `(0, 0, 300000)` |
| KRT | `qfn_interior_pads` | 1 | `(0, 0, 1431371)` |
| KRT | `qfn_underpad_coupling` | 1 | `(0, 0, 0)` |
| KRT | `rp2350_fpga_eensy_prePlane` | 2 | `(44, 80, 795308728)` · `(45, 72, 747691216)` |
| KRT | `sonde_u` | 2 | `(0, 2, 529062419)` · `(0, 3, 516892044)` |
| KRT | `splitflap_driver` | 3 | `(0, 87, 2613296348)` · `(0, 96, 2530359426)` · `(0, 107, 2479544324)` |
| KRT | `tigard` | 3 | `(0, 95, 1797503119)` · `(0, 96, 1741402849)` · `(0, 108, 1614741370)` |
| KRT | `ulx3s` | 3 | `(124, 264, 4584451807)` · `(137, 249, 4343816342)` · `(138, 256, 4229524237)` |
| KRT | `watchy` | 1 | `(14, 71, 681441752)` |
