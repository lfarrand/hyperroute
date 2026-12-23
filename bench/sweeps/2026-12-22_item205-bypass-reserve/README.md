# Item 205. Reserve both paths of a bypass capacitor first

These runs check the optional trial of [plan item 205](../../../docs/PLAN.md#205-reserve-both-paths-of-a-local-bypass-capacitor-before-signal-routing).
[results.json](results.json) holds the data. PC in use (functional verification only, zero wall-clock speed claims).

## Test conditions

- WSL2 Ubuntu 24.04, GCC 13 Release builds and KiCad 10.0.9.
- `main` at `78c4c314` is the base. The branch adds item 205.
- The three test boards are in `tests/fixtures/bypass`. Each has the same pad separation and a loop limit of 12.5 mm.
- The 29 boards are the eight KiCad demos and the 21 KRT boards of the benchmark. `kicad_roundtrip.prepare` made each DSN file.
  Each program routed each board one time with four threads and the default options.

## Three test boards after a zone refill

`tools/bypass_refill.py` refilled the zones, ran DRC and measured the loops.

| board | control (mm) | trial (mm) | output |
|---|---|---|---|
| `alternate`: the signal has a second route | 15.00 | 10.50 | trial |
| `blocked`: the short return is closed | 16.68 | 16.68 | control |
| `slot`: the return plane has a slot | 13.53 | 10.50 | trial |

- KiCad found no violations and no open connections on each control and each trial.
- One and four threads gave the same session bytes on each board.
- On `blocked`, the router released both paths, and the session is the same as the control session.
- Each board has four connections, and the router completed all of them.

## 29 boards

None of the 29 boards declares a decoupling loop. No trial can thus run on them, and this check covers the default route only.
29 of 29 sessions are the same as the sessions of `main`, byte for byte.
Both programs routed the same number of connections (6,853 of 7,635; `main` 6,853).
We did not run KiCad DRC on these boards. The same session gives the same copper, so it adds no violation and loses no connection.

| board | set | connections | routed | verifier violations | same session |
|---|---|---|---|---|---|
| cap_chain | KRT | 4 | 4 | 0 | yes |
| qfn_interior_pads | KRT | 3 | 3 | 0 | yes |
| qfn_underpad_coupling | KRT | 0 | 0 | 0 | yes |
| qfn_diffpair_escape | KRT | 1 | 1 | 0 | yes |
| qfn_csi_underpad_diff | KRT | 4 | 4 | 0 | yes |
| lvds_converter_dualclk | KRT | 54 | 54 | 0 | yes |
| esp_prog | KRT | 46 | 45 | 0 | yes |
| ecc83-pp | KiCad demo | 20 | 20 | 0 | yes |
| fb_t2q_pairs2 | KRT | 139 | 117 | 0 | yes |
| fb_t2q_fresh | KRT | 139 | 118 | 0 | yes |
| fb_t2q_pairs | KRT | 139 | 118 | 0 | yes |
| sonde_u | KRT | 66 | 66 | 0 | yes |
| splitflap_driver | KRT | 201 | 201 | 0 | yes |
| haasoscope_pro_max_test | KRT | 544 | 336 | 0 | yes |
| watchy | KRT | 192 | 178 | 0 | yes |
| fb_t2q_human | KRT | 139 | 117 | 0 | yes |
| rp2350_fpga_eensy_prePlane | KRT | 241 | 195 | 0 | yes |
| tigard | KRT | 311 | 311 | 0 | yes |
| interf_u | KiCad demo | 200 | 198 | 0 | yes |
| pic_programmer | KiCad demo | 125 | 125 | 0 | yes |
| flat_hierarchy | KRT | 127 | 127 | 0 | yes |
| complex_hierarchy | KiCad demo | 112 | 112 | 0 | yes |
| orangecrab_ext_pll | KRT | 740 | 553 | 0 | yes |
| StickHub | KiCad demo | 226 | 223 | 0 | yes |
| ulx3s | KRT | 831 | 695 | 0 | yes |
| glasgow_revC | KRT | 879 | 813 | 0 | yes |
| multichannel_mixer-unrouted | KiCad demo | 160 | 160 | 0 | yes |
| kit-dev-coldfire-xilinx_5213 | KiCad demo | 534 | 533 | 0 | yes |
| video | KiCad demo | 1,458 | 1,426 | 0 | yes |

## Limits

- The test boards are synthetic. They do not show how often the trial helps on a real board.
- A loop length does not give the impedance or the stability of a supply.
