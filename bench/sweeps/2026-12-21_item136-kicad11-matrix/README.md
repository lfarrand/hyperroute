# Item 136. KiCad 11.0.0-rc1 readiness, 21 December 2026

All 29 boards completed the four checks. The candidate wrote version `20261031` on each board.
Both readers refused that version and gave the downgrade command.
The candidate cannot replace KiCad 10.0.9 in the present workflow. Decision 42 keeps item 162 on hold.

[Board records](results.json) give the input hashes, referee results, IPC checks, tool results, router arguments and DRC counts.
[DRC differences](identity-diff.json) list the error identities that changed between the two versions.
The [Windows reference](../2026-12-19_item136-kicad-reference/results.json) contains error counts and identity hashes.

## Environment and source

The test used `cf6d4a43` with `main` at `f2ce6a21` on Ubuntu 24.04 in WSL.
The PC was in use. This record gives no speed comparison.
The system CLI reported `10.0.9`. The Python module reported `10.0.9-10.0.9~ubuntu24.04.1`.
The Windows installation, workflows and baselines did not change.

The [official announcement](https://www.kicad.org/blog/2026/12/KiCad-Version-11.0.0-Release-Candidate-1-Available/) lists two Linux AppImages.
[Docker Hub](https://hub.docker.com/v2/repositories/kicad/kicad/tags/11.0.0-rc1) listed an amd64 image. The Docker engine was offline.
The [Noble package index](https://ppa.launchpadcontent.net/kicad/kicad-11.0-releases/ubuntu/dists/noble/main/binary-amd64/Packages.gz) supplied the [candidate package](https://ppa.launchpadcontent.net/kicad/kicad-11.0-releases/ubuntu/pool/main/k/kicad/kicad_11.0.0~rc1~ubuntu24.04.1_amd64.deb).
Its SHA-256 was `4f5e7b866b3c8de1ba2aa673795a8a1a5ced2c8cefa2b099ee3509d77e600a92`.

The test used `dpkg-deb -x` for KiCad and its libraries in a private directory.
The candidate used a separate home directory and library path.

The short version was `11.0.0`. The full report from `version --format about` gave `11.0.0-rc1-11.0.0~rc1~ubuntu24.04.1`.

## Board matrix

Each row includes the same native check. The reader accepted the input and the downgrade and refused the candidate file.
The two readers agreed on copper order. The two KiCad versions found zero new errors after SES import against their own stripped copies.

- **Win** gives the original Windows 10.0.9 input error count. **Input** and **SES** give WSL error counts for 10.0.9 / 11.0.0-rc1.
- Each **Delta** gives removed / added error identities for the column on its left. The comparison preserves duplicate identities.
- **Ref** gives the number of referee violations on both the unchanged input and the downgrade.
- **Route** gives completed / requested connections in the bounded run. A zero denominator means no connection request.
- **IPC** gives the number of footprints that the plugin read. **Pads** gives the number of pads in the tool snapshot.

| Board | Win | Input | Delta | Ref | Route | SES | Delta | IPC | Pads |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `ecc83-pp` | 0 | 0/0 | 0/0 | 0 | 20/20 | 0/0 | 0/0 | 15 | 33 |
| `interf_u` | 3 | 3/3 | 1/1 | 0 | 3/3 | 0/0 | 0/0 | 25 | 379 |
| `pic_programmer` | 0 | 0/0 | 0/0 | 0 | 3/3 | 0/0 | 0/0 | 63 | 247 |
| `StickHub` | 0 | 0/0 | 0/0 | 46 | 3/3 | 0/0 | 0/0 | 94 | 274 |
| `multichannel_mixer-unrouted` | 0 | 0/0 | 0/0 | 0 | 3/3 | 0/0 | 0/0 | 114 | 327 |
| `complex_hierarchy` | 1 | 1/1 | 0/0 | 0 | 3/3 | 1/1 | 0/0 | 68 | 165 |
| `kit-dev-coldfire-xilinx_5213` | 0 | 0/0 | 0/0 | 0 | 3/3 | 0/0 | 0/0 | 160 | 821 |
| `video` | 0 | 0/0 | 0/0 | 0 | 3/3 | 0/0 | 0/0 | 189 | 2118 |
| `cap_chain` | 0 | 0/0 | 0/0 | 0 | 3/3 | 0/0 | 0/0 | 4 | 8 |
| `esp_prog` | 1 | 1/1 | 0/0 | 4 | 3/3 | 1/1 | 0/0 | 21 | 77 |
| `fb_t2q_fresh` | 0 | 0/0 | 0/0 | 0 | 3/3 | 0/0 | 0/0 | 20 | 479 |
| `fb_t2q_human` | 0 | 0/0 | 0/0 | 0 | 3/3 | 0/0 | 0/0 | 20 | 479 |
| `fb_t2q_pairs` | 0 | 0/0 | 0/0 | 0 | 3/3 | 0/0 | 0/0 | 20 | 479 |
| `fb_t2q_pairs2` | 0 | 0/0 | 0/0 | 0 | 3/3 | 0/0 | 0/0 | 20 | 479 |
| `flat_hierarchy` | 5 | 5/5 | 0/0 | 0 | 3/3 | 2/2 | 0/0 | 64 | 247 |
| `glasgow_revC` | 74 | 74/74 | 0/0 | 70 | 0/3 | 74/74 | 0/0 | 272 | 1141 |
| `haasoscope_pro_max_test` | 0 | 0/0 | 0/0 | 0 | 0/3 | 0/0 | 0/0 | 8 | 1070 |
| `lvds_converter_dualclk` | 0 | 0/0 | 0/0 | 0 | 3/3 | 0/0 | 0/0 | 13 | 76 |
| `orangecrab_ext_pll` | 1213 | 1213/1170 | 666/623 | 25 | 2/3 | 205/205 | 0/0 | 167 | 924 |
| `qfn_csi_underpad_diff` | 0 | 0/0 | 0/0 | 0 | 3/3 | 0/0 | 0/0 | 2 | 53 |
| `qfn_diffpair_escape` | 3 | 3/3 | 0/0 | 0 | 1/1 | 0/0 | 0/0 | 1 | 33 |
| `qfn_interior_pads` | 3 | 3/3 | 0/0 | 0 | 3/3 | 0/0 | 0/0 | 1 | 37 |
| `qfn_underpad_coupling` | 1 | 1/1 | 0/0 | 0 | 0/0 | 0/0 | 0/0 | 1 | 33 |
| `rp2350_fpga_eensy_prePlane` | 1053 | 1012/992 | 224/204 | 12 | 2/3 | 104/104 | 1/1 | 61 | 381 |
| `sonde_u` | 39 | 39/39 | 1/1 | 0 | 3/3 | 35/35 | 0/0 | 25 | 108 |
| `splitflap_driver` | 5 | 5/5 | 1/1 | 0 | 3/3 | 5/5 | 1/1 | 65 | 297 |
| `tigard` | 48 | 48/48 | 0/0 | 2 | 3/3 | 48/48 | 0/0 | 92 | 434 |
| `ulx3s` | 283 | 283/283 | 6/6 | 67 | 3/3 | 283/283 | 6/6 | 235 | 1173 |
| `watchy` | 219 | 219/222 | 26/29 | 5 | 0/3 | 219/222 | 26/29 | 86 | 296 |

## 1. Native reader and conversion

The test copied the eight demos and the 21 KRT boards with their project and rule files where available.
The demo copies used CRLF to match the Windows files. All 29 input hashes matched.

The candidate used `pcb upgrade --force` on copies and `pcb downgrade --target 10.0 -o` on the result.
No downgrade required `--force`. Each downgrade wrote version `20260206`.

The Catch2 helper `[.kicad_pcb_dump]` checked the input, the candidate copy and the downgrade.
For each supported file, zero edits and a segment addition and removal preserved the original bytes.
The negative tests cover unknown records, future versions and the inner-layer swap from PR #368.
The native and Python readers use layer IDs for inner copper. Display names do not set the order.

The command `hyperroute --pcb-in COPY --verify-against-input ORIGINAL --report REPORT` checked each downgrade.

A second run used the original as both files. Twenty-one boards passed both checks.
Eight failed both checks with the same codes, objects and counts. Seven had courtyard overlaps and five had duplicate references.

These sets overlap. No new referee violation appeared. The check does not certify every feature of an unsupported format.

## 2. File harness and DRC

The harness used `KR_NO_SWIG=1` and `sys.modules["pcbnew"] = None` on the supported inputs.
It ran `prepare`, HyperRoute with the project rules, `import_ses`, `finish_routed_board` and `pcb drc --format json --severity-error`.
The two CLIs checked identical copies before and after import.

The router used one thread and at most two negotiation iterations.
For more than three eligible two-pin nets, the test selected the first three in lexical order with `--only-nets`.

Names with a comma or an initial `@` were ineligible for this selection.
For three or fewer eligible nets, the router requested all nets. This functional check does not measure whole-board completion.
The final build reproduced all 29 session hashes.

Five runs returned exit code 2. Glasgow, Haasoscope and Watchy routed none of the three selected connections.
OrangeCrab and RP2350 each routed two. The harness imported these partial sessions.

The board `qfn_underpad_coupling` had no requested connection.

The exporter now gives repeated references distinct DSN names. It reserves all actual names before it assigns suffixes.

The DRC identity uses `kicad_roundtrip.violation_signature`. It combines the type and sorted item UUIDs or descriptions.
The digest covers the sorted list in compact JSON. Open connections have a separate count.

KiCad limits some report categories. The comparison describes the reports with these limits.
The two versions returned different input identities on seven boards and different counts on three.

Four boards retained identity differences after import. Neither version added errors against its own stripped baseline.

The WSL reference matched the Windows input error digest on 28 boards.
For `rp2350_fpga_eensy_prePlane`, Windows reported 1,053 errors and WSL reported 1,012.

The Windows record contains no individual identities. The version comparison therefore uses WSL for both sides.

A repeat with 10.0.9 also changed an identity on this input. The test cannot attribute every difference to the version.

## 3. IPC plugin

The candidate ran `api-server --socket PATH BOARD` on separate copies.
The plugin used `kicad-python 0.9.3` after the server accepted document requests.
It read footprints, layers, zones and board paths. It saved each copy and checked the board fingerprint.

It added a temporary track and via in one commit and removed them in a second commit.
All 29 fingerprints returned to their original values.

Before the fix, ten reads of the same RP2350 board gave four fingerprints.
Deterministic serialization of footprint messages removed the difference. A unit test also checks an actual ID change.

The headless server refused `GetSelection` and `ClearSelection` on all boards.
The editor must supply those calls. Preview still requires `pcbnew` to refill copies.

Direct export of a candidate save refused version `20261031`. The bridge exported the downgrades without SWIG.
The test did not exercise the graphical editor or Undo.

## 4. Tool checks and release work

The five tools ran with the module blocked. The table gives the functions for each check.

| Tool | Check |
|---|---|
| `compare_routes.py` | `read_board` read the copper graph. |
| `connectivity_score.py` | `extract_kicad_board_snapshot` read the physical pads. |
| `kicad_roundtrip.py` | The harness exported a DSN, imported the SES, checked widths and read pad and copper data. The legacy editor path refused before import. |
| `paired_bench.py` | `detect_kicad_build` returned the short CLI version without a module probe. |
| `rule_corpus.py` | `make_variant` and `stand_in` wrote synthetic cases with a 0.5 mm width and a 0.3 mm clearance for the stand-in. |


The graph and snapshot checks used stripped copies except for the original `ecc83-pp`.
The synthetic cases provide no evidence about real boards.
[Item 89](../../../docs/PLAN.md#89-harness-and-timing-protocol-hardening) records the DRC and conversion checks to repeat.
[Item 92](../../../docs/PLAN.md#92-kicad-ipc-plugin-live-editor-orchestration-native-zone-commit-and-non-blocking-export) records the editor and preview work.

The [earlier proposal](../2026-12-19_item136-kicad-reference/README.md) specifies a manual CI job.
Use a separate candidate job with the exact package hash. Check the full version and block SWIG.
Repeat the four stages and retain the raw DRC reports and identity differences as artifacts.
Keep all required checks on KiCad 10.0.9.
