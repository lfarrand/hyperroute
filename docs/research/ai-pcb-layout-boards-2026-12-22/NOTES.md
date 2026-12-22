# USB-C hub source checks, 2026-12-22

We compared [upstream main][tree] with the [December 20 review](../ai-pcb-layout-boards-2026-12-20/NOTES.md)
and the [Cathode study](../cathode-2026-12-20/NOTES.md).
We checked items 1 to 202 in [the plan](../../PLAN.md) at HyperRoute `13761bdc`.
Parallel CLI 1.1.0 used `ultra` for run `trun_a9856c0370424028a8f841d694ec5309`.
[PROMPT.txt](PROMPT.txt) contains our request. [REPORT.md](REPORT.md) contains the reply as received.

## Changes on main

The [comparison][delta] gives two commits. Both have a local date of December 21 and a UTC date of December 22.

- [db4ef131][first] adds one KiCad design by Claude Opus 5.6 at high effort.
  The author used the previous USB-C hub prompt. The comparison uses the earlier Astra 6.3 high effort design.
- [68bce44b][second] adds effort labels and two pictures of the earlier Astra max effort design.
  The second commit changes the results page and pictures only.

The only changed paths outside `pd-hub/opus-5.6/` are `README.md` and `results.json`.
No kit, judge, fabrication limit, review brief or earlier board changed.

The [GitHub metadata][metadata] gave `license: null`. The tree has no `LICENSE` or `COPYING` file. The root README gives no license.

We read a separate local clone. We ran no external design or judge code.
We copied no upstream file or prompt into HyperRoute.

## Count the designs once

The [index][index] contains 39 rows in nine groups. The high effort hub has two rows for the same design.
The 38 distinct entries include intermediate layouts. Only the first 23 belong to item 184.

| Group | Additional entries | Source of the result |
|---|---:|---|
| Buck converter | 11 | Fixed kit, 45 × 33 mm, 25 parts |
| I/O expander | 10 | Fixed kit, 68 × 34 mm, 115 parts and four holes |
| NVMe adapter | 2 | Fixed KiCad kit, 110 × 28 mm, 58 parts |
| NVMe, two passes | 4 | Two new starts with a saved layout after each pass |
| NVMe, tscircuit | 1 | Separate kit and export. The agent disabled the autorouter. |
| NVMe from a prompt | 3 | Two tscircuit designs and one KiCad design |
| USB-C hub from a prompt | 2 | Astra with tscircuit and KiCad |
| Hub effort study | 4 | Low, medium, extra high and max. High repeats the KiCad design above. |
| Hub by Opus 5.6 | 1 | New circuit, 100 × 80 mm, four layers |

The [kit data][iox] correct the 65 × 45 mm dimensions in the first review.
The [NVMe table][nvme] has two original runs. The other four KiCad layouts belong to the two-pass study.

The [run list][tree] names Opus 5.5, Fable 5.2, Gemini 4 Carbon and Neon, Astra 6.3 and Cathode Pro before this change.
The tools include KiCad scripts, the mixelpixx MCP server, TraceMaker, gpuroute, Freerouting, Backplane, Sprocket, Cathode and tscircuit.
Opus 5.6 is a new model in this study. No new standalone router entered the comparison.

We checked all 28 judge files against the index. Each gives a referee pass, zero violations and zero opens.
The referee checks circuit identity and placement. The DRC script applies common rules and separates some categories.
Of the three original kits, only [iox32][judge] supplies `score.py`. It measures segments and arcs by layer and counts vias and zones.

The prompt designs have different circuits. Their Gerber checks compare copper with each design's own netlist.
All ten Gerber records give zero opens and shorts. The number of failed geometry checks varies.
The [hub review brief][brief] has 13 checks. They include reverse power, pin functions and mechanical fit.

## What the new files show

We checked the [comparison][results] against the [records][checks] and the two saved KiCad boards.
The author reports one run per design, no hardware builds and no signal simulation.

The [time record][times] assigns 43.5 minutes to the Freerouting attempt.
The author reports that Opus then used its own Python router.
The full 210.4 minutes include design work and other activity on the host. We draw no speed conclusion.

- **Geometry.** We counted 329 footprints, 1,394 vias and 3,796 segments on the Opus board. Four footprints are holes.
  The Astra high board has 305 footprints and 841 vias.
  The saved Opus DRC report lists eight warnings and zero open pads.

- **Fabrication.** All seven SHA-256 prefixes in the [Gerber record][fab] match the four copper files, profile and two drill files.
  The record gives zero opens and shorts. It lists 34 hole gaps below 0.45 mm, with a minimum of 0.2976 mm.
  It also lists one top copper contact between ground and copper without a pad.
  These are two failure categories. The record says `checked_on: 2026-12-16`, before the design date. The check date is uncertain.

- **Signals.** We calculated a median planar difference of 0.001 mm and a maximum of 0.166 mm from [20 paths][pairs].
  Six paths account for all 24 via traversals. The [agent report][agent] claims that all fast tracks stay on top.
  We summed straight segments once per net across the 70 distinct fast nets.
  The front has 769.610 mm (96.93%). The back has 24.408 mm.
  The [earlier records][effort] give Astra high a maximum of 0.561 mm and 48 via traversals.

- **Power.** At 0.683 A per hub, the [Opus estimate][volts] gives 1.189 to 1.192 V.
  The [Astra high estimate][avolts] gives 1.195 to 1.197 V at the same load.
  The earlier effort table uses 0.515 A per hub.
  The width record gives 0.15 mm on the second converter path from R701 to U701.
  A single strip width does not give the total current capacity of parallel copper.

- **Bypass capacitors.** We measured 2.416 mm between pad centers on both U600–C604 and U700–C704.
  We followed connected track endpoints from pin 18 to capacitor pad 1 on each supply feed.
  The first path has 2.826 mm of track and no vias. The second has 31.999 mm and six vias.
  These lengths exclude via barrels, travel inside pads and the return path. They confirm the detour in [review point S1][opus].

- **Review limits.** The same AI reviewer gave Opus three serious findings and Astra high seven.
  The author identifies two inconsistent severity decisions. We use the pin and copper evidence. The counts cannot rank the designs.

## Three gaps in the plan

### 203. Can a fault bypass the series switch?

The [Opus report][agent] claims short-to-VBUS protection on D+ and D−.
We checked [review point S2][opus] against the [pad list][pads] and the [saved board][pcb].

On J600, A6 and B6 share a net with U20.24 and U604.20.
A7 and B7 share a net with U20.25 and U604.19.
J700 connects to U20.17 and U20.18 with the same arrangement at U704.
On both protection devices, pins 1, 2, 14 and 15 have no other terminal on their nets.

[TI TPD6S300A][tpd], SLVSEL8, pages 4 and 5, assigns pins 19 and 20 to USB ESD protection.
Pins 1 and 2 connect to the series switches for pins 15 and 14.
The data nets go directly to the hub. The series switches cannot interrupt these paths.

This observation does not predict damage. Item 189 measures stubs and path geometry, even for an inline device.
It does not check all alternate paths after a switch opens.

### 204. Can an input exceed the local supply limit?

We checked [Astra review point S3][astra] against the [original board][strait].
U12.21, U15.21 and U12.2 connect directly to V33.
R11 and R12 connect SCL and SDA to V33.
U12.18 shares LDO1 only with C108.1. U15.18 shares LDO2 only with C127.1.

[TI TPS55289][tps], SLVSGA9A, section 6.1, gives two upper limits for EXTVCC, MODE, SCL and SDA.
Both 6 V and VCC + 0.3 V apply. At a 3.3 V input, VCC must reach at least 3.0 V.

The board does not establish the voltage sequence or clamp current.
The exposure depends on the power state. The earlier [report](../ai-pcb-layout-boards-2026-12-20/REPORT.md) already raised this question in recommendation 11.
Item 188 checks a lower limit on a supply pin. It cannot check this upper limit between pins.

### 205. Can the router keep a short path available?

`DecouplingLoopSpec` in `include/kr/sense_tap.hpp` names the four pads and gives the loop limits.
`src/routing_plan.cpp` calls `audit_sense_taps_written` after the stages finish.
`src/sense_tap.cpp` measures the completed paths. The plan can then report `Incomplete`.
A trial that reserves the two paths before signal routing can prevent a detour.
The result must survive zone refill and a check of every other connection.

## Checks on the Parallel report

All 32 raw file references resolve at their cited commits.
The two GitHub tree responses give `truncated: false`.
The repository description still lists two boards and 21 layouts. Git gives 165 additions, two changes and no deletions.
The run table, kit files and judge logs support the inventory in sections 1 and 2.

We matched the figures in section 3 to the published comparison.
The capacitor medians, execution counts, costs and host delays remain author estimates or observations.
The repository lacks the full session logs. The `0.166 mm` figure comes from the channel check.
The agent gives `0.08 mm` in its report. The two sources do not establish the same endpoints.

The Gerber record also flags 82 via holes under paste apertures.
It calls for filled and capped vias. This process flag is separate from the two geometry failures.

The comparison retains the earlier Astra max result. Its worst mismatch is 0.023 mm in the path record.
The December 17 Claude review lists one serious issue on Astra high. The new review lists seven on the same board.

We also checked the earlier cases in section 4.

- The NVMe results confirm the unmatched class patterns and equal clearance.
  The tscircuit log records corrections to two drill offsets and two plated pad shapes.
  The NVMe checker folder contains the five fault tests and the second parser check.
  The buck task requests electrical estimates outside the referee checks.

- The [effort study][sweep] reports 0, 3, 2, 1 and 0 failed fabrication categories.
  The low effort review attributes the USB-A risk to a switch package mismatch. No hardware test confirms a loss of power.

- The [tscircuit review][tsreview] gives 0.91 to 0.98 V and 0.84 to 0.87 V at 0.683 A per hub.
  The separate [hub calculation][hubs] gives about 0.95 V and 0.89 V at about 0.5 A per hub.
  The methods and loads differ.

- The [NVMe reviews][nvchecks] raise concerns about an inductor code, flash package, firmware and crystal route.
  We verified the review text. We did not confirm availability, firmware behavior or electrical interference.

## Decisions on the seven proposals

| Report section 5 | Decision after the check against items 1 to 202 |
|---|---|
| 1. Reserve a bypass loop | Add 205. Items 47, 49 and 61 score placement. Item 194 checks the final paths. None reserves both paths before other nets. |
| 2. Quiet routes | Items 47, 67, 126 and 194 cover separation and keepouts. Item 142 covers the gap in parallel exposure. The reviews give no calibrated coupling limit. |
| 3. Voltage across power domains | Add 204. Check only explicit states and voltage bounds. The files give no device model for transients. |
| 4. Connector faults | Add 203. Check the switch path. Leave fault energy and device survival open without a source model and a trip curve. |
| 5. Return between references | Items 140, 189 and 191 cover nearby returns, plane coverage and slots. A frequency limit needs a validated model for the planes and parts. The hub study supplies none. |
| 6. Paste over a via hole | Item 190 already reports the process requirement. The files do not establish the process that a buyer ordered. |
| 7. Evidence for each rule | Items 62, 108, 142, 170, 173, 186 and 187 cover evidence, applicability and discrepancies. Keep the verdicts separate in item 184. |

## Related items

| Evidence or proposal | Disposition in HyperRoute |
|---|---|
| New model, repeated runs, tool substitution and delays | Items 89, 113, 133, 184 and 185 cover measurement, input sets and tool identity. Keep the hub separate. |
| Integrity, rules, format changes and missing parts | Items 65, 104, 173, 186, 187, 198 and 199 cover these checks. |
| Fast tracks on the back, pair mismatch and reference changes | Items 56 to 60, 90, 140, 189 and 191 cover the copper and the channel. Report the layer split with the path. |
| Supply width, voltage loss, heat and capacitor distance | Items 45, 71, 100, 102, 117, 188, 193, 194 and 196 cover these measurements. |
| Hole gaps, copper fragments and small surface pads | Items 147, 167 and 190 cover artwork and holes. Use item 142 to check the gap in pad dimensions. |
| Firmware, chip choice, subscriptions, model effort and yield forecasts | No deterministic layout test follows from these claims alone. |

[tree]: https://github.com/mgwalkerjr95/ai-pcb-layout-boards/tree/68bce44b810a97944a72cc6066d5031468976ae1
[delta]: https://github.com/mgwalkerjr95/ai-pcb-layout-boards/compare/afedc4a3609ed79e24eb3a4a68dcc72a877f2152...68bce44b810a97944a72cc6066d5031468976ae1
[first]: https://github.com/mgwalkerjr95/ai-pcb-layout-boards/commit/db4ef131cba76137ed432bf729ea667126048d07
[second]: https://github.com/mgwalkerjr95/ai-pcb-layout-boards/commit/68bce44b810a97944a72cc6066d5031468976ae1
[metadata]: https://api.github.com/repos/mgwalkerjr95/ai-pcb-layout-boards
[index]: https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/68bce44b810a97944a72cc6066d5031468976ae1/results.json
[iox]: https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/68bce44b810a97944a72cc6066d5031468976ae1/iox32/start/design.json
[nvme]: https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/68bce44b810a97944a72cc6066d5031468976ae1/nvme/RESULTS.md
[judge]: https://github.com/mgwalkerjr95/ai-pcb-layout-boards/tree/68bce44b810a97944a72cc6066d5031468976ae1/iox32/start/judge
[brief]: https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/68bce44b810a97944a72cc6066d5031468976ae1/pd-hub/checks/REVIEW_BRIEF.md
[results]: https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/68bce44b810a97944a72cc6066d5031468976ae1/pd-hub/opus-5.6/RESULTS.md
[checks]: https://github.com/mgwalkerjr95/ai-pcb-layout-boards/tree/68bce44b810a97944a72cc6066d5031468976ae1/pd-hub/opus-5.6/checks
[times]: https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/68bce44b810a97944a72cc6066d5031468976ae1/pd-hub/opus-5.6/checks/time_split.json
[fab]: https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/68bce44b810a97944a72cc6066d5031468976ae1/pd-hub/opus-5.6/checks/gerber/gerber_check.json
[pairs]: https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/68bce44b810a97944a72cc6066d5031468976ae1/pd-hub/opus-5.6/checks/pair_lengths_and_power.json
[agent]: https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/68bce44b810a97944a72cc6066d5031468976ae1/pd-hub/opus-5.6/boards/opus-5.6_kicad/output/REPORT.md
[effort]: https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/68bce44b810a97944a72cc6066d5031468976ae1/pd-hub/efforts/checks/pair_lengths.json
[volts]: https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/68bce44b810a97944a72cc6066d5031468976ae1/pd-hub/opus-5.6/checks/voltage_1v2.json
[opus]: https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/68bce44b810a97944a72cc6066d5031468976ae1/pd-hub/opus-5.6/checks/review_opus-5.6.md
[pads]: https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/68bce44b810a97944a72cc6066d5031468976ae1/pd-hub/opus-5.6/checks/gerber/netlists/opus-5.6.json
[astra]: https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/68bce44b810a97944a72cc6066d5031468976ae1/pd-hub/opus-5.6/checks/review_astra-6.3_high.md
[strait]: https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/68bce44b810a97944a72cc6066d5031468976ae1/pd-hub/boards/astra-6.3_kicad/Strait.kicad_pcb
[tpd]: https://www.ti.com/lit/ds/symlink/tpd6s300a.pdf
[tps]: https://www.ti.com/lit/ds/symlink/tps55289.pdf
[pcb]: https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/68bce44b810a97944a72cc6066d5031468976ae1/pd-hub/opus-5.6/boards/opus-5.6_kicad/hub/usb_pd_hub.kicad_pcb
[avolts]: https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/68bce44b810a97944a72cc6066d5031468976ae1/pd-hub/efforts/checks/voltage_1v2/v12_high.json
[sweep]: https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/68bce44b810a97944a72cc6066d5031468976ae1/pd-hub/efforts/RESULTS.md
[tsreview]: https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/68bce44b810a97944a72cc6066d5031468976ae1/pd-hub/checks/review_tscircuit.md
[hubs]: https://github.com/mgwalkerjr95/ai-pcb-layout-boards/blob/68bce44b810a97944a72cc6066d5031468976ae1/pd-hub/RESULTS.md
[nvchecks]: https://github.com/mgwalkerjr95/ai-pcb-layout-boards/tree/68bce44b810a97944a72cc6066d5031468976ae1/nvme/prompt-start/checks
