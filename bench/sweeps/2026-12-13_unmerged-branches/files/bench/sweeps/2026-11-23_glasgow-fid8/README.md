# Glasgow FID8 native replay

KiCad 10.0.8 reports a clearance violation and a front solder-mask bridge on the same pair. FID8's unnetted F.Cu pad is a 0.5 mm circle at (78.6, 90.4) mm with 0.25 mm local clearance and mask expansion. The other object is a 0.2 mm F.Cu track on `/IO_Banks/Z11_N` from (76.4, 87.4) to (80.4, 91.4) mm. The measured copper gap is 0.2157 mm. Each import assigns a fresh track UUID. The archived and replayed SES SHA-256 agrees, as do the positions, net, layer, score and work counters. [Historical replay](https://github.com/lfarrand/hyperroute/actions/runs/45248493917)

| Glasgow source | KiCad routed | Missing terminal notes | Expansions | New DRC errors |
|---|---:|---:|---:|---:|
| #95 `a63eca9` | 44/811 | 967 | 1,348,095 | 0 |
| #103 `23b06be` | 657/811 | 0 | 251,218,556 | 2 |
| #103 plus #98 `61c9129` | 657/811 | 0 | 251,218,556 | 2 |
| #103 plus #100 `815c83b` | 657/811 | 0 | 251,204,182 | 0 |

All three controls used the same exported DSN. The two repaired builds reproduced the historical session byte for byte, including the two FID8 errors. #98 changes the router's own connection accounting. All three builds reproduced their own session and counters across two two-worker runs and one single-worker run. All eight KiCad demos passed the full gate on #103. [Glasgow controls](https://github.com/lfarrand/hyperroute/actions/runs/45247482682) · [Full gate](https://github.com/lfarrand/hyperroute/actions/runs/45247512761)

#100 emits FID8's 250 µm floor on its 500 µm front pad. #104 handles footprint graphics and fields, while FID8's copper and mask opening come from the pad. A single additional hosted route combines #103 at `23b06be` with #100 at `3cc3823`. It uses the archived #103 result as its control. The comparison checks the native input hashes, DSN after removing only local-floor records, the closest foreign front copper, physical connectivity between U30-K1 and J5-3, and the board-wide native DRC result. [Per-pad comparison](https://github.com/lfarrand/hyperroute/actions/runs/45265397139)

[evidence.json](evidence.json) contains the artifact IDs, verified archive digests, source pins, session digests, native DRC objects and full gate counts. This record contains hosted functional results. The 29-board PC qualification is separate.

## Result with the per-pad clearance floor

The combined source `815c83b852a21fbbaa755bfc38fd2cd0f7c1cbfb` passes the Glasgow board threshold. KiCad 10.0.8 retained 657/811 connections and its connectivity graph joins U30-K1 to J5-3 on `/IO_Banks/Z11_N`. The two FID8 errors disappeared. The stripped and routed native DRC reports each contain 74 existing findings, with identical multisets of violation types and item UUIDs.

The closest front copper is now a 0.20 mm track on the same net, from (77.9, 90.6) to (78.4, 91.1) mm. The gap to FID8 is 0.286396 mm, 0.036396 mm above the required 0.250 mm. Recomputing both point-to-segment distances from the archived endpoints and copper widths gives 0.215685 mm for the historical track and 0.286396 mm for the new one.

The candidate added seven physical-pad floor records. Removing just those records reproduces the control DSN SHA-256. The candidate produced a different SES, routed 791 connections by its own count, used 251,204,182 expansions and 28,397 searches, and reported zero missing-terminal notes. #103 alone still has two new native errors on this board. Its eight required checks and eight-demo gate passed on `23b06be`. The combined candidate was routed once on the hosted runner. Its Windows determinism and 29-board qualification remain open.

[Authenticated ZIP](glasgow-fid8-pad-floor-comparison.zip) · [Receipt and per-board controls](evidence.json) · [Hosted run](https://github.com/lfarrand/hyperroute/actions/runs/45265397139)

The archive is artifact `14867246023`, 50,729 bytes, SHA-256 `438a1221f400461d9ed7f6cd2147c7a5a2366fbd5ad3e9f9db30123a5fc72569`. It includes both native reports, the comparison, tool and source receipts, and the benchmark result. It does not contain the routed board or SES. The KiCad connectivity and SES digest are from the pinned hosted check; both raw DRC reports and the two track gaps were checked again from the downloaded ZIP.

## Windows qualification

The exclusive-slot request in the local qualification queue names the exact combined tree and both parents. [qualify.ps1](qualify.ps1) is the staged launcher; [audit-pc.py](audit-pc.py) compares all 29 boards to the retained PC control and checks native connectivity and clearance at FID8. The launcher defaults to displaying the plan. After the coordinator releases the slot, `-Run` builds out of tree with Clang 23.1.6 and runs the eight demos followed by the 21 KRT boards with 32 workers and large pages. It retains separate DRC reports, SES files, work counters and a 2t/2t/1t Glasgow determinism receipt. The full benchmark and its records belong to the actual integration revision. If that revision changes routing inputs, exporter or router code, requalify those changes before filing release baselines.

## Windows qualification result

The combined source `815c83b852a21fbbaa755bfc38fd2cd0f7c1cbfb` (tree `72ba80a5`, #103 `23b06be` plus #100 `3cc3823`) was captured once on Lee's PC on 2026-11-23 with the launcher at `e7f0621`. The executed `qualify.ps1` and `audit-pc.py` are byte-identical to the filed copies. The control is the first Windows KRT baseline at `9557422`; all 89 protected control files were identical before and after the capture. Environment: AMD Ryzen 9 9950X3D2, 32 workers with large pages, Clang 23.1.6 Release with `-ffp-contract=off`, KiCad 10.0.8, default routing, 1200 s cap. Binary SHA-256 `2c56080e…1b235a`.

All 29 rows completed and the eight-demo full gate passed. The audit exited 1 on four holds. 25 boards produced the same SES as the control: all eight demos and 17 KRT boards. The other four changed: Glasgow, OrangeCrab, esp_prog and ulx3s. This measures #103 together with #100. It is not a standalone #103 result; standalone #103 keeps its two hosted FID8 errors on Glasgow.

**Glasgow passed.** KiCad routed 657/811 against the control's 44/811. U30-K1 and J5-3 are connected on `/IO_Banks/Z11_N`. The nearest front copper is a 0.20 mm track from (77.9, 90.6) to (78.4, 91.1) mm, 0.286396 mm from FID8, above the 0.250 mm floor. The stripped and routed native reports both have 74 violations, so there are zero new ones. The router routed 791 connections with 251,204,182 expansions and 28,397 searches. The 2t/2t/1t determinism check passed with SES SHA-256 `1b434336…9a3575`. It is the same digest as the hosted combined run 45265397139.

**Manual physical adjudication of the combined capture.** The two Fid1 clearance findings on esp_prog and the four BAT1 copper plus two BAT1 hole findings on ulx3s disappeared. Review of the four U2 contacts and each RP1, RP2 and RP3 copper and mask site accounted for every remaining witness on all saved imports. The manual review clears these two boards for this capture. OrangeCrab connectivity still blocks the combined source. Standalone #103 still produces both Glasgow FID8 errors. [Per-site findings, signed counts and offline replay](physical-adjudication/)

**Original automated findings**

- **esp_prog**: new native DRC fell from 6 (4 clearance, 2 shorting items) to 4 (4 clearance). The SES and copper changed. No item pair is new and no multiplicity rose. The matched native review still finds physical or aperture witnesses beyond every complete control profile.
- **watchy**: the SES and native copper are identical to the control (copper SHA-256 `0ace7537…`), despite eight 100 µm pad-floor records in the DSN. It has 6 new violations both times, on the same item pairs. KiCad labelled them 4 clearance and 2 shorting in the control and 5 clearance and 1 shorting here.
- **ulx3s**: new native DRC fell from 20 (9 mask bridges, 8 clearance, 2 hole clearance, 1 short) to 14 (9 mask bridges, 4 clearance, 1 short); KiCad routed 609/827 both times. Two more native imports of the same SES were made for review. All three imports scored 609/827 with copper multiset `4b7f6a55…`. KiCad reported 297, 300 and 297 violations: 171, 174 and 171 mask bridges, with other types equal. The stripped board has 283. The native review flags both reimports.
- **orangecrab_ext_pll**: KiCad routed 484/735 against 494/735; the router routed 508 against 518. There are zero new DRC violations on both sides. The DSN equals the control except for six `HR_PAD_V1` 375 µm fiducial records and the file-path header, and has no keepout windows. [The attribution](orangecrab-attribution/attribution-report.md) traces the loss to those #100 records. They add 11,936 bytes of static edge cache (8,836,352 to 8,848,288), and negotiation stops after 14 passes instead of 19. `ECP5_VREF` falls from 20 wires and 8 vias to none. These figures were rechecked against the raw DSN, route report and SES. #103 does not change windowless DSNs. The four-arm hosted comparison isolated the ten-connection loss to the six #100 fiducial floor records taken together. Standalone #103 and the #100 executable given the control DSN both reproduced the Windows control SES byte for byte (494/735). The same #100 executable given the six-record DSN reproduced the combined Windows SES (484/735). All four arms matched their Windows native pad components, DRC multisets and negotiation passes. On ECP5_VREF a connected group of 12 pads split into singletons, adding 11 opens. Across the board, 30 new opens and 20 closed connections account for the net increase of ten. [Hosted comparison](https://github.com/lfarrand/hyperroute/actions/runs/45345672034) · [Authenticated four-arm receipt](https://github.com/lfarrand/hyperroute/blob/faa108a71bf04b3a20705233086caf9d702f17ad/receipts/hosted-45345672034-receipt.json)

| board | suite | KiCad control | KiCad candidate | router | expansions | new DRC | SES |
|---|---|---:|---:|---|---|---|---|
| ecc83-pp | demos | 20/20 | 20/20 | 20 → 20 | 51,968 → 51,968 | 0 → 0 | same |
| interf_u | demos | 198/200 | 198/200 | 198 → 198 | 57,178,706 → 57,178,706 | 0 → 0 | same |
| pic_programmer | demos | 125/125 | 125/125 | 125 → 125 | 5,311,093 → 5,311,093 | 0 → 0 | same |
| StickHub | demos | 224/226 | 224/226 | 231 → 231 | 6,632,984 → 6,632,984 | 0 → 0 | same |
| multichannel_mixer-unrouted | demos | 160/160 | 160/160 | 160 → 160 | 4,414,300 → 4,414,300 | 0 → 0 | same |
| complex_hierarchy | demos | 112/112 | 112/112 | 112 → 112 | 1,020,459 → 1,020,459 | 0 → 0 | same |
| kit-dev-coldfire-xilinx_5213 | demos | 517/534 | 517/534 | 526 → 526 | 192,475,837 → 192,475,837 | 0 → 0 | same |
| video | demos | 1347/1458 | 1347/1458 | 1360 → 1360 | 715,031,871 → 715,031,871 | 0 → 0 | same |
| cap_chain | krt | 4/4 | 4/4 | 4 → 4 | 3,252 → 3,252 | 0 → 0 | same |
| esp_prog | krt | 46/46 | 46/46 | 52 → 52 | 1,011,145 → 1,124,719 | 6 → 4 | changed |
| fb_t2q_fresh | krt | 111/139 | 111/139 | 111 → 111 | 122,138,940 → 122,138,940 | 0 → 0 | same |
| fb_t2q_human | krt | 115/139 | 115/139 | 115 → 115 | 121,745,950 → 121,745,950 | 0 → 0 | same |
| fb_t2q_pairs | krt | 111/139 | 111/139 | 111 → 111 | 122,138,940 → 122,138,940 | 0 → 0 | same |
| fb_t2q_pairs2 | krt | 111/139 | 111/139 | 111 → 111 | 148,724,984 → 148,724,984 | 0 → 0 | same |
| flat_hierarchy | krt | 127/127 | 127/127 | 127 → 127 | 5,959,492 → 5,959,492 | 0 → 0 | same |
| glasgow_revC | krt | 44/811 | 657/811 | 163 → 791 | 1,348,095 → 251,204,182 | 0 → 0 | changed |
| haasoscope_pro_max_test | krt | 256/544 | 256/544 | 256 → 256 | 242,664,496 → 242,664,496 | 0 → 0 | same |
| lvds_converter_dualclk | krt | 54/54 | 54/54 | 54 → 54 | 1,853,340 → 1,853,340 | 0 → 0 | same |
| orangecrab_ext_pll | krt | 494/735 | 484/735 | 518 → 508 | 256,191,093 → 202,475,449 | 0 → 0 | changed |
| qfn_csi_underpad_diff | krt | 4/4 | 4/4 | 4 → 4 | 1,534,125 → 1,534,125 | 0 → 0 | same |
| qfn_diffpair_escape | krt | 1/1 | 1/1 | 1 → 1 | 4 → 4 | 0 → 0 | same |
| qfn_interior_pads | krt | 3/3 | 3/3 | 3 → 3 | 38 → 38 | 0 → 0 | same |
| qfn_underpad_coupling | krt | 0/0 | 0/0 | 0 → 0 | 0 → 0 | 0 → 0 | same |
| rp2350_fpga_eensy_prePlane | krt | 139/227 | 139/227 | 180 → 180 | 65,746,803 → 65,746,803 | 0 → 0 | same |
| sonde_u | krt | 66/66 | 66/66 | 66 → 66 | 1,036,537 → 1,036,537 | 0 → 0 | same |
| splitflap_driver | krt | 201/201 | 201/201 | 201 → 201 | 18,998,709 → 18,998,709 | 0 → 0 | same |
| tigard | krt | 261/290 | 261/290 | 303 → 303 | 45,609,269 → 45,609,269 | 0 → 0 | same |
| ulx3s | krt | 609/827 | 609/827 | 645 → 645 | 517,951,907 → 517,405,036 | 20 → 14 | changed |
| watchy | krt | 159/192 | 159/192 | 167 → 167 | 12,496,711 → 12,496,711 | 6 → 6 | same |

rp2350's off-board pad mismatch is the same as in the control. The router's own `BASELINES`, `FULL_BASELINES` and floors are unchanged. The staged `pc` and `krt-boards` history records are in the archive. They are not filed in `bench/history`: they belong to the final integration source.

[pc-qualification.json](pc-qualification.json) holds the receipt: source pins, environment, every board row, the four holds, the three ulx3s imports, the Glasgow physical check and the archive digest. [pc-qualification-815c83b.zip](pc-qualification-815c83b.zip) is 495,676 bytes, SHA-256 `7a4b3149f912d816621f5ba3e41a3a5e8a818fe3e8d15988d3ad9484c0634d1c`. Rebuilding it from the capture gives the same bytes. It has 50 members, including an internal `SHA256SUMS`: the staged capture, the four changed SES files and the qualification pointer. Each staged copy that has an original in the capture root was compared with it byte for byte. The routed boards are not included.
