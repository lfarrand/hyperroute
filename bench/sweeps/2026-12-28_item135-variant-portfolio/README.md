# Item 135. Verified variant portfolio on the public boards

On 29 December 2026, the portfolio completed **one more connection** on `ulx3s`. No board lost a connection. Both settings had zero verifier violations and zero new KiCad DRC violations.

The selector kept attempt 0 on 16 boards. It selected a variant on 13 boards. In total, the selected routes used 53 fewer vias and 205.965 mm more track. The option stays off by default.

All 29 default sessions matched the base byte for byte. For each setting, all 29 sessions matched at one and four threads. The attempt metrics, rejections and selected indices also matched.

## Results

Each pair gives the default value first and the portfolio value second. KiCad counts completed connections from the change in open connections after session import. The router uses its own connection count. Both measures show the same gain. Open counts agree on each board.

Length is in millimetres. Expansions apply to the returned route and exclude discarded attempts. The index identifies the selected attempt in the board report. Attempt 0 is the default.

| Board | Router routed | KiCad routed | Open | Vias | Length (mm) | Expansions | Index | Verifier violations | New DRC |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `ecc83-pp` | 20 / 20 | 20 / 20 | 0 / 0 | 0 / 0 | 206.036 / 206.036 | 51955 / 51955 | 0 | 0 / 0 | 0 / 0 |
| `interf_u` | 198 / 198 | 198 / 198 | 2 / 2 | 86 / 86 | 4698.266 / 4698.266 | 32889047 / 32889047 | 0 | 0 / 0 | 0 / 0 |
| `pic_programmer` | 125 / 125 | 125 / 125 | 0 / 0 | 4 / 1 | 1781.501 / 1833.687 | 3247439 / 3103714 | 3 | 0 / 0 | 0 / 0 |
| `StickHub` | 222 / 222 | 222 / 222 | 4 / 4 | 50 / 50 | 520.746 / 520.746 | 8840897 / 8840897 | 0 | 0 / 0 | 0 / 0 |
| `multichannel_mixer-unrouted` | 160 / 160 | 160 / 160 | 0 / 0 | 38 / 34 | 1644.392 / 1637.833 | 4342918 / 4993270 | 3 | 0 / 0 | 0 / 0 |
| `complex_hierarchy` | 112 / 112 | 112 / 112 | 0 / 0 | 1 / 0 | 1172.677 / 1189.497 | 1029658 / 970946 | 3 | 0 / 0 | 0 / 0 |
| `kit-dev-coldfire-xilinx_5213` | 534 / 534 | 534 / 534 | 0 / 0 | 359 / 359 | 8702.805 / 8702.805 | 251654514 / 251654514 | 0 | 0 / 0 | 0 / 0 |
| `video` | 1434 / 1434 | 1434 / 1434 | 24 / 24 | 927 / 923 | 33488.624 / 33543.942 | 1003230893 / 995970072 | 5 | 0 / 0 | 0 / 0 |
| `cap_chain` | 4 / 4 | 4 / 4 | 0 / 0 | 0 / 0 | 26.911 / 26.911 | 3252 / 3252 | 0 | 0 / 0 | 0 / 0 |
| `esp_prog` | 45 / 45 | 45 / 45 | 1 / 1 | 14 / 14 | 274.502 / 243.665 | 882569 / 862412 | 3 | 0 / 0 | 0 / 0 |
| `fb_t2q_fresh` | 115 / 115 | 115 / 115 | 24 / 24 | 124 / 124 | 1038.252 / 1038.252 | 155665937 / 155665937 | 0 | 0 / 0 | 0 / 0 |
| `fb_t2q_human` | 118 / 118 | 118 / 118 | 21 / 21 | 115 / 115 | 1033.195 / 1033.195 | 127439869 / 127439869 | 0 | 0 / 0 | 0 / 0 |
| `fb_t2q_pairs` | 115 / 115 | 115 / 115 | 24 / 24 | 124 / 124 | 1038.252 / 1038.252 | 155665937 / 155665937 | 0 | 0 / 0 | 0 / 0 |
| `fb_t2q_pairs2` | 118 / 118 | 118 / 118 | 21 / 21 | 103 / 103 | 981.249 / 981.249 | 117590150 / 117590150 | 0 | 0 / 0 | 0 / 0 |
| `flat_hierarchy` | 127 / 127 | 127 / 127 | 0 / 0 | 2 / 1 | 1813.623 / 1717.386 | 5283367 / 5596203 | 3 | 0 / 0 | 0 / 0 |
| `glasgow_revC` | 807 / 807 | 739 / 739 | 72 / 72 | 266 / 266 | 3471.486 / 3471.486 | 233218779 / 233218779 | 0 | 0 / 0 | 0 / 0 |
| `haasoscope_pro_max_test` | 336 / 336 | 336 / 336 | 208 / 208 | 173 / 173 | 2985.391 / 2985.391 | 2046280318 / 2046280318 | 0 | 0 / 0 | 0 / 0 |
| `lvds_converter_dualclk` | 54 / 54 | 54 / 54 | 0 / 0 | 17 / 12 | 431.850 / 472.013 | 1547820 / 1533800 | 2 | 0 / 0 | 0 / 0 |
| `orangecrab_ext_pll` | 547 / 547 | 542 / 542 | 193 / 193 | 124 / 124 | 1444.178 / 1444.178 | 220780953 / 220780953 | 0 | 0 / 0 | 0 / 0 |
| `qfn_csi_underpad_diff` | 4 / 4 | 4 / 4 | 0 / 0 | 3 / 3 | 74.174 / 74.057 | 1511886 / 1507965 | 1 | 0 / 0 | 0 / 0 |
| `qfn_diffpair_escape` | 1 / 1 | 1 / 1 | 0 / 0 | 0 / 0 | 0.300 / 0.300 | 4 / 4 | 0 | 0 / 0 | 0 / 0 |
| `qfn_interior_pads` | 3 / 3 | 3 / 3 | 0 / 0 | 0 / 0 | 1.431 / 1.431 | 38 / 38 | 0 | 0 / 0 | 0 / 0 |
| `qfn_underpad_coupling` | 0 / 0 | 0 / 0 | 0 / 0 | 0 / 0 | 0.000 / 0.000 | 0 / 0 | 0 | 0 / 0 | 0 / 0 |
| `rp2350_fpga_eensy_prePlane` | 193 / 193 | 179 / 179 | 48 / 48 | 79 / 79 | 756.823 / 756.823 | 98788999 / 98788999 | 0 | 0 / 0 | 0 / 0 |
| `sonde_u` | 66 / 66 | 66 / 66 | 0 / 0 | 3 / 1 | 527.658 / 525.249 | 1221785 / 1211390 | 3 | 0 / 0 | 0 / 0 |
| `splitflap_driver` | 201 / 201 | 201 / 201 | 0 / 0 | 96 / 77 | 2530.359 / 2526.043 | 9764432 / 10778499 | 3 | 0 / 0 | 0 / 0 |
| `tigard` | 311 / 311 | 290 / 290 | 0 / 0 | 108 / 95 | 1614.741 / 1797.503 | 16395620 / 28143231 | 3 | 0 / 0 | 0 / 0 |
| `ulx3s` | 693 / 694 | 689 / 690 | 138 / 137 | 256 / 257 | 4229.524 / 4235.333 | 502891487 / 502874923 | 1 | 0 / 0 | 0 / 0 |
| `watchy` | 178 / 178 | 178 / 178 | 14 / 14 | 73 / 71 | 688.060 / 681.442 | 7190299 / 5925670 | 3 | 0 / 0 | 0 / 0 |
| **Total** | 6841 / 6842 | 6729 / 6730 | 794 / 793 | 3145 / 3092 | 77177.006 / 77382.971 | 5007410822 / 5012342744 |  | 0 / 0 | 0 / 0 |

The first eight rows are KiCad demos. The next 21 are the KRT boards. [results.json](results.json) includes the project flags, DSN and session hashes, KiCad counts, attempt order, rejection reasons and gap to the best verified attempt.

## Why the selector rejected higher counts

The selector rejected 25 of 174 attempts because they lost existing pad connections. Across 11 boards, the best attempts under the internal verifier alone would have completed 65 more connections than the selected routes. The comparison excludes these gains. Only the default and selected sessions went through KiCad DRC.

On `ulx3s`, attempt 3 routed 707 connections but lost 22 pad connections. Attempts 1 and 5 each routed 694 connections with 257 vias and 4235333 micrometres of track. The lower index won. KiCad confirmed the increase from 689 to 690 completed connections.

## Method

- The run used `ub-1` (in use), ordinary pages, GCC 15.2.0 and KiCad 10.0.9. The base was `0f631677adbfebdc20fe8ff72b2fc108ed96bef1`. We recompiled the selector from `b4f485739a69e5c55c8f6ab7fd2050d46f93ee57` and relinked the executable with the other base objects. Both binaries report the base build ID. The JSON gives their SHA-256 hashes.
- The fix makes a failed internal self-check disqualify attempt 0. The same check already applied to the other attempts.
- Use the eight entries in `tools/bench.py` and the 21 boards in `bench/corpus/krt`. Strip and export each board once with KiCad Python and `tools/kicad_roundtrip.py`. Apply its project rules to every run.
- Run the base at one thread. Run the test binary at one and four threads with the option off, then on. Compare the session bytes. Import the one-thread session for each setting and compare KiCad DRC violations with the stripped board by signature and multiplicity. Use the same board rules for both checks.
- The CLI routes attempt 0 with the full default budget. Reject incomplete checks, self-check failures, verifier violations, lost pad connections, fewer routed connections and more open connections. Rank eligible attempts by fewer opens, more routed connections, fewer vias, shorter tracks rounded to micrometres, then lower index.
- The nested `--portfolio 8` search returns one candidate. The outer selector checks it against attempt 0 like each other candidate. The measured `--pass-rollback` attempt repeats a setting that is now on by default.

## Still open

This shared-host run supports no speed claim. Exclusive PC timing and the final one-time evaluation on the 17 sealed boards remain open. The option stays off by default.
