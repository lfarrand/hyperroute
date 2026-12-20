# Primary-Source Verification Notes: `https://cathode.ai` (2026-12-20)

## Scope and Clean-Room Method

This note records direct primary-source checks performed on 2026-12-20 alongside the Parallel CLI `ultra` deep-research report (`REPORT.md`, task `trun_a9856c03704240288410518f0c29c6af`, kept verbatim as received).

1. We extracted live pages from `https://cathode.ai` with `parallel-cli extract --full-content --max-age-seconds 600`.
2. The checked URLs cover the full `https://cathode.ai/sitemap.xml` surface: `/`, `/download`, `/pricing`, `/demo`, `/case-studies/two-hour-pcb-race`, `/resources/`, `/resources/pcb-trace-resistance-calculator`, `/terms`, and `/privacy`.
3. We checked HTTP `HEAD` headers on the four download endpoints without downloading binaries or GPL-3.0 source archives.
4. We inspected the two public KiCad board files delivered by Cathode in `mgwalkerjr95/ai-pcb-layout-boards` (`afedc4a3609ed79e24eb3a4a68dcc72a877f2152`) from an external read-only folder.
5. We did not copy any file from `ai-pcb-layout-boards` into this repository. We did not download or read Cathode's GPL-3.0 desktop source archive (`cathode-desktop-d6b698ead031676696191ac70870a96db747ec0c.zip`). Every Phase Z plan item is a clean-room specification from public functional behavior and serialized KiCad file structure.

## Verified Product, Distribution, and Legal Facts

- **Company:** `https://cathode.ai/terms` and `https://cathode.ai/privacy` (both updated `2026-11-18`) identify the operator as **Cathode Labs, Inc.**, `350 Sansome St, Suite 820 PMB 1281, San Francisco, CA 94104, United States`. Public pages do not name individual founders or engineers.
- **Desktop installers (`2026-12-20` HTTP `HEAD` checks):**
  - Windows x64 (`https://cathode.ai/api/download?platform=windows-x64`): `cathode-0.1.1577-windows-x64.exe` (`HTTP 200`).
  - macOS Apple silicon (`https://cathode.ai/api/download?platform=macos-arm64`): `cathode-0.1.1577-macos-arm64.dmg` (`HTTP 200`).
  - Linux x86_64 Beta (`https://cathode.ai/api/download?platform=linux-x64`): `Cathode-x86_64.AppImage` (`HTTP 200`).
  - The benchmark runs in `ai-pcb-layout-boards` used earlier build `0.1.1185`.
- **Licensing split:** `https://cathode.ai/download` states that Cathode contains a modified KiCad-derived desktop component under **GNU GPL v3 or later** and offers corresponding source at `https://cathode.ai/api/desktop-source` (`HTTP 200`, `Content-Disposition: attachment; filename="cathode-desktop-d6b698ead031676696191ac70870a96db747ec0c.zip"`). All other desktop and cloud components are proprietary.
- **Hosted execution and data retention:** `https://cathode.ai/privacy` states that hosted AI requests pass through Cathode's gateway to model providers (listed integrations: Cloudflare, WorkOS, Stripe, PostHog, and OpenAI). Under `https://cathode.ai/terms` (Section 3) and `https://cathode.ai/privacy`, Cathode collects hosted chats, tool calls, actions, and copies of project files opened in the desktop application (including files the agent does not read) for evaluation, dataset creation, and model training, with no fixed expiration date. Private deployment and customer-owned models require a Teams & Enterprise agreement.
- **Pricing (`https://cathode.ai/pricing`, observed `2026-12-20`):**
  - **Hobby:** `$24 / month`, `500` credits per 30 days, `Pro` agent model, standard speed, 7-day trial.
  - **Pro:** `$100 / month` (an X post on `2026-12-10` cited `$99 / month`), `2,500` credits per 30 days, `Pro` and `Lite` agent models, `Fast` mode, `Superfast` mode until `2027-03-01`, live BOM pricing.
  - **Teams & Enterprise:** Custom pricing, pooled credits, `Max` mode, shared libraries, SSO, private deployment.
  - Unused monthly credits do not roll over. When credits reach zero, the AI agent pauses and manual schematic/PCB editing stays active. No public headless CLI exists.
- **Documentation surface:** `https://cathode.ai/sitemap.xml` lists `23` public URLs (`15` of them basic electronics calculators under `/resources/`). Cathode publishes no public technical manual, agent tool schema, routing algorithm paper, or changelog.

## Discrepancy Found Between `REPORT.md` Cache and Live `2026-12-20` Case Study

`REPORT.md` (Section 2, Reference 12) cites an earlier cached version of `https://cathode.ai/case-studies/two-hour-pcb-race` (`Design boards 7.6x faster`, `15 min 47 s`, `34 x 25 mm`, `19 parts`, accelerated mode).

Our live extraction of `https://cathode.ai/case-studies/two-hour-pcb-race` on `2026-12-20` (`--max-age-seconds 600`) shows that Cathode updated that page to:
- Headline: `21x faster than designing it by hand` (`5 min 42 s` against the 2-hour Predictable Designs video limit).
- Board: STM32F042 USB-C board with 3.3 V regulator, LED, RESET and BOOT buttons, and 5-pin debug header (`26 x 22 mm`, `2` layers, `18` parts).
- Stated mode: `Cathode's Pro model at medium thinking, without Fast mode. The board hasn't been manufactured yet.`

Both figures are vendor claims on an unmanufactured 2-layer board and compare total runtime against a 2-hour human contest ceiling rather than an identical layout task. `REPORT.md` is kept unchanged as received.

## Direct Inspection of Public Cathode Board Files (`ai-pcb-layout-boards`)

### 1. `buck/boards/cathode-pro_cathode/buck.kicad_pcb`

- **Header:** `(version 20260206)`, `(generator "pcbnew")`, `(generator_version "10.99")`. Cathode natively wrote KiCad `10.99` (`(version 20261031)`) and converted the delivered board to KiCad `10.0` (`20260206`) with its bundled `kicad-cli pcb downgrade`.
- **Benchmark result:** `7.7 min`, `$2.39` reported Pro credit cost, `25` parts (`75` pads, `15` nets, `4` copper layers, `45 x 33 mm`), `0` DRC violations, `0` unconnected items, `0` schematic-parity issues, `PASS` on `referee.py --finished`.
- **Copper primitives:** `85` straight track segments (`0` arcs, `0` non-45-degree segments), `22` distinct track widths (`0.17 mm` to `1.50 mm`), `29` through vias (all `0.6 mm` size / `0.3 mm` drill), and `5` `(zone ...)` objects using KiCad 10 named net tokens `(net "...")`:
  1. `Output bus`: net `"/VOUT"`, `F.Cu`, `16` vertices, `priority 3`, `(connect_pads yes (clearance 0.24))`, `min_thickness 0.18`.
  2. `Compact SW bridge`: net `"/SW"`, `F.Cu`, `10` vertices, `priority 4`, `(connect_pads yes (clearance 0.24))`, `min_thickness 0.18`. Joins `Q1`, `Q2`, and `L1` on `F.Cu` with **zero vias** on `/SW`.
  3. `Input hot-loop feed`: net `"/VIN"`, `F.Cu`, `14` vertices, `priority 3`, `(connect_pads yes (clearance 0.24))`, `min_thickness 0.18`.
  4. `Ground return and heat spreading`: net `"GND"`, multilayer `(layers "F.Cu" "B.Cu" "In1.Cu" "In2.Cu")`, `4` vertices (`0,0` to `45,33`), default `priority 0`, `(connect_pads yes (clearance 0.24))`. Because priority is `0 < 3 < 4`, KiCad carves `F.Cu` `GND` automatically around the three top-side power zones.
  5. `Parallel output bus`: net `"/VOUT"`, multilayer `(layers "B.Cu" "In2.Cu")`, `8` vertices, `priority 3`, `(connect_pads yes (clearance 0.26))`, `min_thickness 0.20`, fed by `5` `/VOUT` vias at `L1`.
- **Via distribution across nets (`29` total):** `GND: 14`, `/VOUT: 5`, `/BST: 2`, `/ILIM: 2`, `/LG: 2`, `/VCC: 2`, `/VIN: 2`. Nets `/SW`, `/HG`, `/FB`, `/FB_RC`, `/COMP`, `/COMP_RC`, `/RT`, and `/SS` use **`0` vias** and stay on `F.Cu`.
- **Gate return and Kelvin sense structure:** `/HG` (`1` segment, `3.28 mm`, width `0.23 mm`, `F.Cu`) runs beside an explicit `/SW` return track (`0.23 mm`, `F.Cu`). `/LG` (`8` segments, `11.73 mm`, `F.Cu` and `In2.Cu`) uses `GND` vias near `U1` and `Q2`. `/FB` (`10` segments, `18.36 mm`, `0.20 mm`, `F.Cu`) taps `/VOUT` at output capacitor `C6` away from `/SW`.
- **Silkscreen witnesses:** `6` `gr_text` polarity and voltage strings on `F.SilkS` (`+`, `GND`, `18-30 V IN`, `5 V / 5 A OUT`, `+`, `GND`) and `3` `gr_circle` pin-1 dots (`U1`, `Q1`, `Q2`).
- **Unverified physical behavior:** Cathode's `REPORT.md` states that input loop inductance, `SW` ringing, and `5 A` voltage drop and temperature rise were neither simulated nor measured.

### 2. `iox32/boards/cathode-pro_cathode/iox32.kicad_pcb`

- **Header:** `(version 20260206)`, `(generator "pcbnew")`, `(generator_version "10.99")`. Its companion schematic required format-version downgrade before stock KiCad `10.0.8` `--schematic-parity` could run.
- **Benchmark result:** `11.7 min`, `$3.75` reported Pro credit cost, `119` footprints (`338` pads, `111` nets, `2` copper layers, `68 x 34 mm`), `0` DRC violations, `0` unconnected items, `0` schematic-parity issues, `PASS` on `referee.py --finished`.
- **Placement and routing trade-off:** All `32` LEDs (`D1` to `D32`) sit on one collinear row (`y = 23.90 mm`, `x = 9.80` to `58.20 mm`, uniform `90.0 deg` rotation) in monotonic channel order `0..31` above `J1`, with `U1` (`23.85, 15.80`) and `U2` (`44.15, 15.80`) centered behind channels `0..15` and `16..31`. All `449` segments are 0/45/90 degrees (`0` arcs). `22` of `32` LED channel nets use `0` vias and `10` use `1` via (`35` total vias: `GND: 9`, `/VDD: 5`, `/SCL: 4`, `/SDA: 4`, `/RESET: 3`, ten `/IO*` channels: `1` each). Total track length is `954.353 mm` (`F.Cu 660.769 mm`, `B.Cu 293.584 mm`), the longest of all `10` published `iox32` runs (`524.3` to `954.4 mm`), showing that strict channel-order placement trades extra wirelength for visual order and low via count.
- **Zone connection difference by side:** `F.Cu` `Top ground fill` uses solid `(connect_pads yes (clearance 0.16))`, while `B.Cu` `Ground plane` uses thermal reliefs `(connect_pads (clearance 0.16))`.

## Deduplication Against Plan Items `1..191`

| Candidate from `REPORT.md` and board audit | Existing items checked | Disposition |
|---|---|---|
| `R1` Terminal-aware power-stage polygon bridges (`SW`, `VIN`, `VOUT`) and priority-nested multilayer zone families | `17`, `68`, `93` (`power_planes.cpp` excludes `_SW` suffixes and requires disjoint per-layer split zones rather than priority-nested outer-layer bridges or linked parallel output zones) | **New Item 192** (Phase Z) |
| `R2` Asymmetric gate-drive and switching-return loop routing and audit (`HG`–`SW`, `LG`–`GND`) | `56–60`, `90`, `140`, `189` (symmetric differential pairs require differential impedance/skew; `140` checks plane transitions, not `HG`–`SW` return pairing) | **New Item 193** (Phase Z) |
| `R3` Physical Kelvin sense-tap branch location and quiet-zone copper topology contracts | `67`, `102`, `188` (`188` separates sense branches for DC drop and `max_sense_mohm`, but does not check where on same-net copper `/FB` physically taps `/VOUT` relative to `L1`, `C6`, and `SW`) | **New Item 194** (Phase Z) |
| `R4` Ordered repeated-channel placement macros with quantified wirelength trade-off | `46`, `47`, `101`, `125` (`125` swaps placed allow-listed footprints pairwise; no item detects isomorphic multi-part channel slices or places pitch/rotation-locked arrays with free-vs-ordered wirelength reporting) | **New Item 195** (Phase Z) |
| `R5` Local ground-pour return-detour obligations after zone refill | `68`, `93`, `115`, `120`, `140` (`68` bridges disconnected islands; geodesic return detours around wide connectors fit `140`'s return-path audit) | **Folded into Item 140** (`Added 2026-12-20` note) |
| `R6` Switching commutation-loop copper geometry and calibrated partial-inductance audit | `45`, `71`, `102`, `150` (`102` checks pad-only placement polygon area; `thermal_dc` is DC/steady-state only; no item checks refilled copper commutation loops or partial inductance in nH) | **New Item 196** (Phase Z) |
| `R7` Schematic-to-board parity (`--schematic-parity`) and multilayer zone conversion gate | `65`, `104`, `136`, `164`, `184`, `186` (`kicad_roundtrip.py` and `kicad_noswig.py` never run `--schematic-parity`, and `186` checks pads/footprints/nets rather than multilayer zone priorities, pad-connect modes, and post-refill equivalence across downgrade) | **New Item 198** (Phase Z) + note on `184` |
| `R8` Semantic pin-1 orientation and connector-polarity silkscreen audit | `71`, `126` (`SilkscreenHazard` checks pad overlap, under-body text, and text height, not pin-1 visibility or `+`/`GND` terminal-association correctness under side mirroring) | **New Item 197** (Phase Z) |
| `R9` Constraint-linked review witnesses and unassessed-assumption badges | `62`, `63`, `71`, `126`, `170` (`170` already links JSON and HTML rows to board object IDs and geometry; electrical-intent witness highlighting folds directly into `170`) | **Folded into Item 170** (`Added 2026-12-20` note) |
| Datasheet component selection, live distributor pricing, schematic capture, hosted chat | Out of scope for a local deterministic C++20 placement, routing, pour, and verification engine | **Excluded on purpose** |
