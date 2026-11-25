# Per-pad clearance qualification on the 29 benchmark boards

KiCad 10.0.8 found **40 positive per-pad overrides on five KRT boards**. The other 16 KRT boards and all eight demos have none. The inventory records every positive pad’s UUID, position, net, number and floor. It also records the input board and project hashes, Windows routing counts, A* expansions, native DRC counts and saved DSN and SES fingerprints for every board. [Machine-readable inventory](inventory.json)

The Windows control is HyperRoute `95574227d20cfbbda0810b9f8bbf12538c22bdce`, Clang 23.1.6 with `-ffp-contract=off`, on the Ryzen 9 9950X3D2 with 32 logical CPUs. It requested 32 threads and large pages and stripped pours. All 29 boards finished. The raw results are `D:\hr-krt-9557422-2026-11-23\demo-complete.json` and `run.json`; the completed demo file includes the four boards retried after a Windows process startup stall. The saved sessions and native reports are in `demos\` and `boards\` beside them. The 21 KRT rows agree with the filed Windows record, and the eight demo rows agree with PC record 0006 on routed counts, expansions and new violations. [KRT Windows record](https://github.com/lfarrand/hyperroute/blob/9045b26ad5e60a448d626f3a8becc5dd782389c6/bench/history/krt-boards/0001_2026-11-23_first-krt-baseline-on-windows_9557422.json) · [PC demo record 0006](../../history/pc/0006_2026-11-23_pr-79-plan-item-36-pads-off-the-board-not-counted_8873c92.json)

## The five positive-override boards

Both routed columns give connections joined over total connections, first as KiCad counts them, then as the router reports them. The native DRC columns give violations on the stripped board, on the routed board, and new after subtracting stripped violations by item identity with multiplicity. All measurements in the tables are from the Windows control.

| Board | Positive floors (count × µm) | KiCad | Router | Expansions | Stripped DRC | Routed DRC | New DRC |
|---|---|---:|---:|---:|---:|---:|---:|
| esp_prog | 13 × 50.8, 2 × 1016 | 46/46 | 52/52 | 1,011,145 | 1 | 7 | 6 |
| glasgow_revC | 1 × 250, 6 × 375 | 44/811 | 163/946 | 1,348,095 | 74 | 74 | 0 |
| orangecrab_ext_pll | 6 × 375 | 494/735 | 518/760 | 256,191,093 | 205 | 205 | 0 |
| ulx3s | 2 × 400, 2 × 700 | 609/827 | 645/867 | 517,951,907 | 283 | 303 | 20 |
| watchy | 8 × 100 | 159/192 | 167/200 | 12,496,711 | 219 | 225 | 6 |

## The 24 boards expected to match the saved session

| Suite | Board | KiCad | Router | Expansions | Stripped DRC | Routed DRC | New DRC |
|---|---|---:|---:|---:|---:|---:|---:|
| demos | ecc83-pp | 20/20 | 20/20 | 51,968 | 0 | 0 | 0 |
| demos | interf_u | 198/200 | 198/200 | 57,178,706 | 0 | 0 | 0 |
| demos | pic_programmer | 125/125 | 125/125 | 5,311,093 | 0 | 0 | 0 |
| demos | StickHub | 224/226 | 231/233 | 6,632,984 | 0 | 0 | 0 |
| demos | multichannel_mixer-unrouted | 160/160 | 160/160 | 4,414,300 | 0 | 0 | 0 |
| demos | complex_hierarchy | 112/112 | 112/112 | 1,020,459 | 1 | 1 | 0 |
| demos | kit-dev-coldfire-xilinx_5213 | 517/534 | 526/543 | 192,475,837 | 0 | 0 | 0 |
| demos | video | 1347/1458 | 1360/1471 | 715,031,871 | 0 | 0 | 0 |
| krt-boards | cap_chain | 4/4 | 4/4 | 3,252 | 0 | 0 | 0 |
| krt-boards | fb_t2q_fresh | 111/139 | 111/139 | 122,138,940 | 0 | 0 | 0 |
| krt-boards | fb_t2q_human | 115/139 | 115/139 | 121,745,950 | 0 | 0 | 0 |
| krt-boards | fb_t2q_pairs | 111/139 | 111/139 | 122,138,940 | 0 | 0 | 0 |
| krt-boards | fb_t2q_pairs2 | 111/139 | 111/139 | 148,724,984 | 0 | 0 | 0 |
| krt-boards | flat_hierarchy | 127/127 | 127/127 | 5,959,492 | 2 | 2 | 0 |
| krt-boards | haasoscope_pro_max_test | 256/544 | 256/544 | 242,664,496 | 0 | 0 | 0 |
| krt-boards | lvds_converter_dualclk | 54/54 | 54/54 | 1,853,340 | 0 | 0 | 0 |
| krt-boards | qfn_csi_underpad_diff | 4/4 | 4/4 | 1,534,125 | 0 | 0 | 0 |
| krt-boards | qfn_diffpair_escape | 1/1 | 1/1 | 4 | 0 | 0 | 0 |
| krt-boards | qfn_interior_pads | 3/3 | 3/3 | 38 | 0 | 0 | 0 |
| krt-boards | qfn_underpad_coupling | 0/0 | 0/0 | 0 | 0 | 0 | 0 |
| krt-boards | rp2350_fpga_eensy_prePlane | 139/227 | 180/271 | 65,746,803 | 104 | 104 | 0 |
| krt-boards | sonde_u | 66/66 | 66/66 | 1,036,537 | 35 | 35 | 0 |
| krt-boards | splitflap_driver | 201/201 | 201/201 | 18,998,709 | 5 | 5 | 0 |
| krt-boards | tigard | 261/290 | 303/332 | 45,609,269 | 48 | 48 | 0 |

## Matched qualification

1. At the coordinator’s PC slot, run **all eight demos and all 21 KRT boards**, sequentially, using the pinned candidate’s own KiCad bridge and executable. Save the commit and tree, executable SHA-256, KiCad and compiler versions, command line, source and project hashes, raw results, DSNs, sessions, stripped and routed KiCad boards and their matching native DRC reports. The Windows baseline used `--large-pages --threads 32`, stripped pours and a 1200-second external cap. A capped or incomplete result cannot establish equivalence. If main has changed routing since `9557422`, measure it with the same inputs/options before attributing a difference to #100. Publish the two required PC benchmark records after integration in the project’s normal order.
2. On **esp_prog** the two 1.016 mm front fiducials share `Ref*`, `Fid1` and an empty net. The control had two new clearances on UUID `a66154ca-f352-4c46-85cc-f8f40e022877`, zero on `2d155a1a-f657-42da-b8d5-213c35dcb349`. Require zero on both and preserve 46/46 KiCad connections. On **ulx3s**, require the four copper and two hole violations on BAT1 `21cf6b4c-e743-45c8-845d-22fe3575b9e2` to disappear; inspect the other BAT1 pad and both AUDIO1 NPTH holes too. Compare connectivity to 609/827 KiCad and 645/867 router. Inspect residual DRC against the footprint-graphic witnesses. A reduction obtained by dropping connections needs investigation.
3. On **glasgow_revC** and **orangecrab_ext_pll**, require zero new native violations and compare both routed floors and expansions with their rows above. The stripped controls have 74 and 205 pre-existing native violations. On **watchy**, check all eight 100 µm pad floors and compare the six existing new violations by location and net, allowing for KiCad’s regenerated track/via UUIDs. Report any newly introduced violation even if the total falls. For **all five** report absolute before/after counts and their deltas, expansions, DRC types and pad UUIDs. A changed expansion count alone is not a timing result.
4. For **each of the other 24** compare the candidate SES byte for byte by SHA-256 with the saved Windows session. Require unchanged KiCad and router counts, expansion count and native DRC. Preserve the output basenames because they occur in the SES header. Inspect every discrepancy, including a metrics match with a changed session. When evaluating #100 together with #98, keep the original Windows comparison and use #98 alone as the additional control for any difference attributed to pad floors.
5. Run `compare.py` on the two **raw** completed candidate result files on the PC where their report paths resolve. It rejects missing/duplicate boards, subtracts the native DRC reports, identifies new violations touching positive-pad UUIDs, and records the candidate SES hashes and per-board deltas. It checks the exported DSN body against this inventory. Keep the result with the build receipt. Native DRC identity/location review and normal release gates still apply.

```powershell
& "C:/Program Files/KiCad/10.0/bin/python.exe" bench/sweeps/2026-11-23_per-pad-clearance-qualification/compare.py --demos D:/hr-pr100-candidate/demo-complete.json --krt D:/hr-pr100-candidate/krt.json --output D:/hr-pr100-candidate/compared.json
```

## Conditional through-hole land

A 3 mm plated land can be absent from an unused inner layer until its own net connects there. In the clean-room pair, a 0.2 mm foreign In1.Cu track alone has no pad-clearance report. Adding the same-net In1.Cu stub flashes the land and KiCad reports 0.4000 mm against a 0.7000 mm requirement. In2.Cu stays unflashed in both boards. The bridge now reserves the actual pad shape wherever KiCad permits it to flash. The routing and verifier constraints exempt its own net, preserve the source padstack and leave the native decision to flash a land to KiCad. No benchmark board has an unflashed eligible layer on its positive-clearance pads. All 29 stripped candidate DSN bodies still match the inventory after the fix. [Original stripped board, native control, failure and reports](conditional-land/)

The native regression also derives a custom padstack from the retained foreign-track and connected boards. In1.Cu has a 3.0 × 1.2 mm rectangle with 0.3 mm chamfers. The exporter must preserve its eight contour edges even before it flashes. F.Cu, In2.Cu and B.Cu retain their own 2.2, 1.6 and 2.4 mm circles, and a B.Cu-only SMD pad exports just its B.Cu floor. KiCad reports the original pair at 0.4000 mm only after connection. A second track clears a chamfer and gives a 0.6778 mm violation when the same corner is squared. In2.Cu stays unflashed through export. [Native paired regression](../../../tests/python/test_ulx3s_drc_repros.py)

The repaired matched workflow at `af2cb6c` scores esp_prog and ulx3s on main `5e8046b`, main plus #98 `5d0fa82`, #100 `bd89113` alone, and #100 `bd89113` plus #98 `5d0fa82`. The four respective tested trees are `ce862b7`, `b459039`, `4c6d77d` and `be4fb6d`. [Four-arm native comparison](https://github.com/lfarrand/hyperroute/actions/runs/45246251063)

The scorer was also run on saved `9557422` Windows sessions without launching the router. The esp_prog control passed at 46/46 native and 52/52 router connections. The original ulx3s import and two fresh imports of that SES each passed at 609/827 native and 645/867 router with 20 added and zero lost. The four archived Windows profiles in the next section are also covered by unit tests, including both 24/1 samples.

Run 45246251063 pins the original scorer to `bd89113`. Independent review reproduced two false passes in that scorer. Restoring one stripped-only RP3 mask witness changed the first re-import from 24 added/1 lost to 24 added/0 lost. Removing both fiducial clearances and repeating a U2 via short on esp_prog lowered its new total from six to five. Both the Windows qualification comparator and hosted scorer now reject these substitutions and accept their respective controls. The esp_prog four-report passing probe simulates removing the target reports and provides scorer evidence only. [Paired native report probes](adjudication-probes.json) · [Captured esp_prog Windows control](esp_prog-controls.json)

The shared adjudicator compares signed routed-minus-stripped physical witness counts and mask aperture/net counts to each complete native control. One control must account for the whole candidate profile. For identical copper it allows a different segment witness at the same mask aperture/net, and a measured graphic overlap reported as zero clearance in place of one previously reported short on the exact pair. Replacing a short consumes that occurrence. Changed copper receives full physical comparison. The U2 front-copper polygon is also intersected with native esp_prog tracks/vias, independently of DRC labels. Raw counts in both directions and the reference profiles that cover each sample are preserved.

Workflow `5c6b9dc` pins scorer `35ef937` and re-adjudicates the original four artifacts from run 45246251063. It verifies each available artifact ZIP against the SHA-256 returned by GitHub, then verifies each consumed file and the presence or absence of its project/rule sidecars. Its route job is skipped. The job summary and `adjudicated-pr100-run-45246251063` artifact contain the verdict even if the download or native setup fails. The earlier `233fff22` workflow used scorer `d86d4b3`, which lacked the stripped-input checks and partial verdict. [Pinned hosted replay](https://github.com/lfarrand/hyperroute/actions/runs/45253869728) · [Earlier replay](https://github.com/lfarrand/hyperroute/actions/runs/45249114134)

The artifact replay checks the pinned source run, both source SHAs and the tree receipt of each arm, original SES/DSN and report/board hashes, and the native connectivity of every saved import. It computes #100 against main and against repaired #98 alone, then compares the #98 effect with and without #100. Each contrast retains per-sample physical differences, routed counts and expansion deltas. Unexpected witnesses or lost connections are reported for attribution. [Artifact replay](replay_hosted.py)

The workflow records both connection counts, expansions, executable and session hashes. On ulx3s, every import must preserve at least 609/827 native and 645/867 router connections with those same totals. The workflow imports each ulx3s SES three times in total, saves each paired board and native DRC report, and compares all physical witnesses and mask aperture/net multiplicities with the frozen Windows controls and the other imports. A new short or B.Cu graphic overlap is flagged regardless of aggregate count. Changed-copper witnesses outside the controls require physical review. The historical runs below retain their original pins and count-based checks. [Matched scorer](matched_native.py)

### Replay input integrity and partial evidence

Each arm must use the pinned corpus PCB and the exact project/rule sidecars for its stripped board and every scored import. Both esp_prog and ulx3s have no source `.kicad_pro` or `.kicad_dru`. An unexpected sidecar fails validation. The stripped-board control retains every KiCad node and its multiplicity, with top-level ordering normalized and only the bridge-generated temporary keepout UUIDs removed. A fresh native reconstruction matches the Windows control on each board. The check also compares UUID, local floor, pad definition and footprint placement/layer for all 15 esp_prog and four ulx3s positive pads on the stripped board and each scored import. [Native input controls](native-input-controls.json)

The original producer omitted raw stripped-board and stripped-report hashes. The hosted replay authenticates the original GitHub run, workflow commit and SHA-256 of each source artifact ZIP, then checks the extracted input file hashes. New receipts also record stripped-file hashes at production. All 283 ulx3s stripped violation witnesses agree across the Windows and hosted main controls. KiCad's 499-entry truncated airwire list selects different equally near pads across platforms. The cross-platform check covers all violation witnesses, report settings and airwire count. The originating arm supplies the exact report bytes and per-net airwire counts.

An unverified arm or board is excluded from its contrasts. The verdict retains the valid board results, identifies unavailable sides, and exits nonzero with `incomplete_evidence`. Each evidence error names its stage, arm, board and file where applicable. Retrieval and native-stage failures are also published in `result.json` and the job summary. In local four-arm fixtures built from saved Windows controls, changing only the stripped Fid1 pad from 1.016 to 0.100 mm rejected main/esp_prog and preserved seven board results. Combining that mutation with a missing arm, wrong tested tree and withheld re-import report produced four distinct errors and preserved the other two board results. These are replay fixtures, not candidate routing measurements.

To reproduce from the original hosted archives, run these commands from the repository root with KiCad 10.0.8 Python, `kicad-cli` on PATH and GitHub CLI access to Actions. The first command downloads archives and checks their digests. The second writes the numerical and physical verdict. Its exit status is nonzero for incomplete evidence or a review finding.

```powershell
$qualification = "bench/sweeps/2026-11-23_per-pad-clearance-qualification"
& "C:/Program Files/KiCad/10.0/bin/python.exe" "$qualification/retrieve_hosted.py" D:/hr-pr100-artifacts
& "C:/Program Files/KiCad/10.0/bin/python.exe" "$qualification/replay_hosted.py" D:/hr-pr100-artifacts D:/hr-pr100-verdict/result.json --verified-archives
```

## Four-arm native results

All four GitHub archive digests verified. Scorer `35ef937` processed eight arm/board pairs and sixteen saved native imports with zero input-evidence errors. The verdict is **review required**. Each ulx3s SES was imported three times. All three imports agreed on the table counts within each arm. DRC added/lost counts compare each routed board with its stripped board, counting repeated witnesses. The target is Fid1 on esp_prog and BAT1 on ulx3s. The SES column gives the first 12 hex digits of the byte-level SHA-256. [Full replay result, including archive IDs, digests and signed comparisons](hosted-45246251063.json.gz) · [Native copper comparisons around the reported graphics](hosted-45246251063-local-copper.json)

The per-arm manifest repair in `42fc5c1` was also run locally with KiCad 10.0.8 on the four digest-verified archives. Its verdict, evidence errors, arm results, physical comparisons and review findings all match `35ef937` exactly. The sole JSON field that changed was `scorer_commit`. The SHA-256 of the uncompressed Windows result is `d0514a116666b507581fc7cf8ba9dbfa3c74e6f0f774c6118409f7c7b55ed2ff` (`f2244b38fcc9de4e836e89bc2b3d8096b2f557ae06586621f064ed9161ad8075` on the prior scorer). A single replay-only dispatch at workflow `ac89b75` pins the repaired scorer and reads the same original four artifacts. [42fc5c1 replay](https://github.com/lfarrand/hyperroute/actions/runs/45256272226) · [35ef937 replay](https://github.com/lfarrand/hyperroute/actions/runs/45253869728)

| Board | Arm | KiCad routed/total | Router routed/total | A* expansions | DRC added/lost | Target reports | SES SHA-256 |
|---|---|---:|---:|---:|---:|---:|---|
| esp_prog | main | 46/46 | 52/52 | 1,011,145 | 6/0 | 2 | `a5fae0c20300` |
| esp_prog | #98 | 46/46 | 46/46 | 1,011,145 | 6/0 | 2 | `a5fae0c20300` |
| esp_prog | #100 | 46/46 | 52/52 | 1,124,719 | 4/0 | 0 | `bc2b0a77f2ec` |
| esp_prog | #98 + #100 | 46/46 | 46/46 | 1,124,719 | 4/0 | 0 | `bc2b0a77f2ec` |
| ulx3s | main | 609/827 | 645/867 | 517,951,907 | 20/0 | 6 | `712fbc3dc452` |
| ulx3s | #98 | 605/827 | 609/831 | 502,798,015 | 17/0 | 3 | `aad609809d06` |
| ulx3s | #100 | 609/827 | 645/867 | 517,405,036 | 14/0 | 0 | `cb3ffb102a25` |
| ulx3s | #98 + #100 | 605/827 | 609/831 | 502,279,285 | 14/0 | 0 | `ef3c3a7db00e` |

**esp_prog.** Adding #100 to either base removes both 1.016 mm fiducial clearance reports, preserves the two connection counts and adds 113,574 expansions. Adding #98 to either base changes the router population from 52/52 to 46/46, with byte-identical SES and unchanged native connectivity. The four F.Cu contacts at U2 polygon `977551d5-4fec-461a-bbe5-47b5f15f9e0c` have the same geometry, nets and multiplicities in all arms. Hosted main calls the 0.2 mm Net-(C1-Pad1) track from (135.0, 97.6) to (138.0, 97.6) mm a short. The Windows control calls that exact pair zero clearance. Standalone #100 reports zero clearance there and calls the existing via at (134.8, 97.8) mm a short. #98 alone labels the long track and the existing via at (133.4, 97.0) mm as shorts. The combined arm labels the via at (134.8, 97.8) mm a short. The strict scorer retains the label differences. Native shape intersections show no additional U2 contact in either #100 comparison.

**ulx3s.** Adding #100 to main removes four BAT1 copper and two hole reports and saves 546,871 expansions. Adding it to #98 removes the remaining two copper and one hole report and saves 518,730 expansions. Both comparisons preserve native and router counts. The two #98 arms already have four fewer native connections and 36 fewer router connections than their corresponding arms without #98. The combined arm fails both original connectivity floors. All four SES files differ.

The exact geometry, nets and multiplicities of the routed copper within the six RP1/RP2/RP3 rear graphic windows match in each incremental #100 comparison. Across imports, KiCad changes short/zero-clearance labels on existing contacts and can select different tracks at the same mask aperture and net. The strict scorer retains these label and mask-witness differences. A genuine geometric difference occurs on #98 alone and persists in the combined arm. At RP1 polygon `8cfecd9d-9572-4079-bdf0-46d8d38c332d`, the intersecting +1V1 B.Cu track changes from the diagonal (147.9797, 94.1)–(151.6797, 97.8) mm to the horizontal (150.7797, 97.8)–(151.6797, 97.8) mm. Both are 0.2 mm wide. On each #98 arm the original import reports 0.0000 mm actual clearance against 0.2000 mm required on that exact 0.9000 mm horizontal track and polygon. Both #98-only re-imports label the same pair `shorting_items`. Both combined re-imports label it `clearance`. The pair occurs once in each of the six reports. Adding #100 changes neither member of this contact. The filed Windows 20/0 and the three equal-SES controls remain the reference. The verified results support the pad-floor repair on these two boards. The integrated connectivity loss and the 29-board PC qualification remain open.

### Glasgow with the #103 keepout repair

On Glasgow, the #103 control at `23b06be` routed 657/811 native connections and introduced two DRC reports involving the same unnetted FID8 pad and 0.20 mm F.Cu track on /IO_Banks/Z11_N. The track from (76.4, 87.4) to (80.4, 91.4) mm cleared the pad by 0.2157 mm against 0.250 mm required. Adding #100 at `3cc3823` produced combined commit `815c83b852a21fbbaa755bfc38fd2cd0f7c1cbfb`. It retained 657/811 native connections, connected U30-K1 to J5-3, and increased the nearest FID8 copper gap to 0.286396 mm. The stripped and routed native reports each contained the same 74 pre-existing violations, with zero new violations. The combined archive has SHA-256 `438a1221f400461d9ed7f6cd2147c7a5a2366fbd5ad3e9f9db30123a5fc72569`. [#103 control](https://github.com/lfarrand/hyperroute/actions/runs/45247482682) · [Combined Glasgow archive](https://github.com/lfarrand/hyperroute/actions/runs/45265397139/artifacts/14867246023)

The coordinator's shared queue entry `D:/hr-pc-qualification/pr-103.json` records the completed joint PC run of the eight demos and 21 KRT boards at `815c83b` against Windows control `9557422`. All eight demos passed the full gate, 25 of 29 SES files matched byte for byte, and all 89 protected control files matched before and after. Glasgow retained 657/811 native connections and zero new violations. Its two 2-thread runs and one 1-thread run produced identical sessions. The PC qualification remains **held**. [All 29 rows and archived results](https://github.com/lfarrand/hyperroute/tree/145908d35ec34dca755f03841abaa4dbbd34be4e/bench/sweeps/2026-11-23_glasgow-fid8)

**OrangeCrab lost ten native connections under the default router settings.** Native connectivity fell from 494/735 to 484/735, router connections from 518 to 508, and expansions from 256,191,093 to 202,475,449. Both routes had zero new DRC violations. Of the native connections, 30 opened and 20 closed. The hosted comparison reproduced the control SES on #103 alone and on the #100 executable given the control DSN. Adding the six 0.375 mm fiducial floor records to that executable's input reproduced the combined candidate SES. This isolates the effect to the six records collectively. Recovering the lost connectivity while respecting the physical floors remains open. [Four-arm OrangeCrab comparison](https://github.com/lfarrand/hyperroute/actions/runs/45345672034) · [Authenticated receipt](https://github.com/lfarrand/hyperroute/blob/faa108a71bf04b3a20705233086caf9d702f17ad/receipts/hosted-45345672034-receipt.json)

A hosted diagnostic kept all six floors and extended the candidate from its default 14 negotiation passes to 19. Its first 14 passes matched the default candidate. Native connectivity fell from 484/735 to 478/735, against 494/735 on the control. The extra passes cost 51,324,056 expansions (202,475,449 to 253,799,505) and produced zero new DRC violations. `ECP5_VREF` partially recovered. Seven of its sixteen pads formed a connected group, reducing opens from 15 to 9. The control had four opens. The default horizon and all six physical floors are retained.

The first observed difference in per-net route geometry between the control and six-floor candidate occurred on pass 3 at `Net-(D1-Pad4)`. Its routing bounds extended 0.200 mm farther south near FID1. The first geometry difference on `ECP5_VREF` appeared on pass 6. These bounds describe the route envelope. They do not measure a copper segment’s clearance to FID1. The comparison changed six records together, so it does not establish which individual floor caused the divergence. [Hosted diagnostic](https://github.com/lfarrand/hyperroute/actions/runs/45352864385) · [Pinned run receipt](https://github.com/lfarrand/hyperroute/blob/78c85ab3c032ca1e18f0d6e1f53a948a1bc419d5/receipts/hosted-45352864385-receipt.json) · [Per-pass results](https://github.com/lfarrand/hyperroute/blob/78c85ab3c032ca1e18f0d6e1f53a948a1bc419d5/receipts/horizon-summary.json)

The offline physical DRC review cleared **esp_prog and ulx3s for the combined Windows run at `815c83b`** against control `9557422`. On esp_prog the two Fid1 violations disappeared. The nearest foreign copper was 1.1678 mm from the pad against a 1.016 mm floor. The four remaining U2 overlaps matched the control by polygon, copper geometry, net and multiplicity. On ulx3s all four BAT1 copper and two hole violations disappeared. The three imports of the same candidate SES had 14 added/0 lost, 18 added/1 lost, and 14 added/0 lost relative to the stripped board. Review matched the RP1/RP2/RP3 witnesses against the archived controls using local copper geometry, aperture, net and signed multiplicity. The RP3 mask counts were 5 added/0 lost, 9 added/1 lost, and 5 added/0 lost, including the stripped-only pad witness in the second profile. [Board-specific physical DRC reconciliation](https://github.com/lfarrand/hyperroute/tree/e9c8d2c5aa687620838b4ea82c979f77d3b0dcc4/bench/sweeps/2026-11-23_glasgow-fid8/physical-adjudication)

The filed automated audit retains its original holds and exit status. Watchy matched the control SES, native copper, item pairs and multiplicities across all six reports, with one short relabelled as clearance. The combined qualification remains held on OrangeCrab connectivity. Standalone #100 still requires both PC suites against its own matched base, including all five positive-override boards and the 24 expected unchanged sessions.

### Orangecrab planner interaction

At `9557422`, #91's Windows planner-on route joined 478/735 native connections, versus 494/735 with the planner off. Off had zero new reports. On had two B.Cu P3.3V tracks at FID1, UUID `448985f5-8c7f-449c-8c42-b3fbafd36487`, at (137.427, 97.425) mm. The copper gaps were 0.3492 and 0.2689 mm against 0.375 mm required. Each track also caused one rear mask bridge with that same pad. The candidate bridge exports the 0.375 mm floor on B.Cu. A matched native candidate planner-on result must check both exact tracks by geometry/net, all four reports and both connection counts before attributing an improvement. [Planner-on reports, track geometry and input hashes](orangecrab-planner-control.json)

## How to compare ulx3s native reports

Each import of the same SES assigns fresh UUIDs to tracks and vias. The three KiCad 10.0.8 re-imports in #96 and the original Windows board contain exactly 1,614 copper items. Their multiset of shapes, layers, dimensions and nets has SHA-256 `a9ce0f8daafffeb6c3d33060ad6018428a17b3225a578893ce5a83f735b878d3`. The stripped board has 283 violations in every comparison. [Native controls](ulx3s-controls.json) · [Source reports and input hashes at #96](https://github.com/lfarrand/hyperroute/blob/8790e797c58830a3f58e402c562bc03096c77e0a/bench/sweeps/2026-11-23_ulx3s-drc-reduction/ulx3s_drc_identities.json)

| Import | Routed reports | Added / lost vs stripped, by UUID signature | Physical witnesses only in Windows / only in import | With mask reports grouped by aperture and net, Windows / import |
|---|---:|---:|---:|---:|
| Filed Windows | 303 | 20 / 0 | 0 / 0 | 0 / 0 |
| Re-import 1 | 306 | 24 / 1 | 6 / 9 | 6 / 9 |
| Re-import 2 | 303 | 20 / 0 | 2 / 2 | 2 / 2 |
| Re-import 3 | 306 | 24 / 1 | 7 / 10 | 6 / 9 |

The last two columns compare the change from the stripped board for each import, with repeated reports counted. Re-import 2 reproduces both Windows totals, yet the short and zero-clearance labels trade places between RP1 and RP3. The Windows RP1 short involves the B.Cu +1V1 track from (147.9797, 94.1) to (151.6797, 97.8) mm, width 0.2 mm, and polygon `8cfecd9d-9572-4079-bdf0-46d8d38c332d`. KiCad’s effective-shape intersection at zero clearance finds that RP1 contact on all four boards. It also finds the same RP3 overlap on all four, between the B.Cu +3V3 track from (148.3797, 78.1) to (148.9797, 78.7) mm and polygon `6e004b07-eea2-4540-96a3-af1dd8c97c78`. These are the only routed items intersecting those two B.Cu graphics. The comparator tests both polygons against every candidate track, arc and via on B.Cu, independently of the label in the report. Across the imports, RP3 mask aperture `8e50c73c-3a09-42e0-b53a-c02f4723abaf` is reported against different copper on /power/P3V3 and +3V3.

For the candidate, keep each native report with the exact board that produced it. The comparator resolves track/arc endpoints, widths, layers and nets and via positions, layer spans, diameters and drills from that board. It retains stable pad and graphic UUIDs and groups mask reports separately by physical aperture UUID, copper kind and net. In a snapshot, `only_left` lists stripped-only reports and `only_right` lists routed-only reports. In a comparison they give the excess on the named control and the candidate respectively. Each value is a multiplicity.

Keep **20 added, zero lost** as the Windows baseline. A previously unseen physical short or an increase in its contact multiplicity requires investigation even when the total falls. Review each gained and lost witness on the actual copper. Where labels or mask witnesses move, repeat imports of the candidate’s identical SES and inspect the affected layers and nets before attributing a change to routing. The control range supplies no allowance for a new short.

Rebuild the controls from the archived Windows inputs without running a router:

```powershell
& "C:/Program Files/KiCad/10.0/bin/python.exe" bench/sweeps/2026-11-23_per-pad-clearance-qualification/native_contacts.py D:/hr-krt-9557422-2026-11-23/boards D:/hr-krt-review-2026-11-23/ulx3s-reimports bench/sweeps/2026-11-23_per-pad-clearance-qualification/ulx3s-controls.json
```

## Evidence available before the PC slot

A read-only native export at `8eb85e77bea8d00c4eeea798486ce972e0159a0c` reproduced the Windows DSN body on **24/24** no-override boards. On the other five, removing only the 40 UUID-specific parser constants restored the control body exactly. DSN body comparisons omit the design path on the first line and normalize line endings. SES hashes cover every original byte. All 29 saved baseline SES hashes matched the earlier recorded fingerprints. The eight independent demo SES files at `8873c92` also matched `9557422` byte for byte. The comparator was exercised on the archived controls. It found all 24 expected sessions and reproduced the two esp_prog and six BAT1 native hits. In scratch copies it detected a one-byte SES change with identical metrics and a one-expansion change with an identical SES. It rejected capped runs and missing or duplicate rows. The 24 candidate-session comparisons await new routed sessions.

The earlier `18a7769` ulx3s dispatch was cancelled in the queue. `fb38548` changed one test and `99b306c` changed CI selection. The later `65a7d82` altered the reader’s native clearance range. `8eb85e7` added the esp_prog witnesses and retained the same production sources as `65a7d82`. The two-board workflow pins main `5e8046b`, #100 `8eb85e7` and the initial #98 integration `c8a5a89`. The separate integration workflow pins #98’s repaired alias implementation `5d0fa82`. Their boards are **esp_prog and ulx3s**. The pinned workflow checks a baseline count of 20 and a candidate maximum of 20 on ulx3s. It archives the SES and DRC JSON but omits the paired routed boards. Its count check alone can fail on identical copper or pass a new short. For a physical verdict, retain the original report/board pairs or create new matched pairs by re-importing each archived SES and running native DRC again. The five-board and 24-board comparisons above remain PC qualification work. [Revision ledger](https://github.com/lfarrand/hyperroute/blob/b3b8946e38a8d5e604a5113538326a3d34a1d05f/bench/sweeps/2026-11-23_pr100-matched-pad-clearance/README.md) · [Two-board comparison](https://github.com/lfarrand/hyperroute/actions/runs/45241374105) · [Repaired integration](https://github.com/lfarrand/hyperroute/actions/runs/45242083096)
