# Item 183. Historical KRT connection losses traced by physical pad

This audit traces the historical KRT connection losses from PR `#100` (`15674e8a`), PR `#104`
(`4b6d8c1a`), and PR `#98` (`cf53e5e5`) against the current item 127 open-connection ledger
([`bench/sweeps/2026-12-19_item127-pad-access/ledger.csv`](../2026-12-19_item127-pad-access/ledger.csv))
and benchmark record [`krt-boards/0027`](../../history/krt-boards/0027_2026-12-19_pr-278-default-routing-on-krt-boards_80b3995.json).
Every disposition uses physical pad identity (`ref-pin`, KiCad pad UUID, coordinates, and net),
not net-level counts alone.

Replay command (reads tracked repository files only):

```sh
python3 bench/sweeps/2026-12-20_item183-krt-pad-losses/trace_losses.py --check
```

Machine-readable outputs: [ledger.json](ledger.json) and [ledger.csv](ledger.csv).

## Summary by PR and board

| PR | Board | Historical net delta | Tracked records | Recovered | Still open | Unmatchable |
| --- | --- | --- | ---: | ---: | ---: | ---: |
| `#100` | `orangecrab_ext_pll` | `494/735 -> 484/735` (`-10` net; 33 gross splits vs 23 joins) | 33 | 26 | 7 | 0 |
| `#104` | `esp_prog` | `46/46 -> 45/46` (`-1`) | 1 | 0 | 1 | 0 |
| `#104` | `watchy` | `159/192 -> 157/192` (`-2`) | 2 | 0 | 2 | 0 |
| `#104` | `ulx3s` | `609/827 -> 608/827` (`-1` net; 5 newly unrouted 2-pad nets vs 4 newly complete) | 6 | 1 | 4 | 1 |
| `#98` | `ulx3s` | `609/827 -> 605/827` pre-`#104` (`-4` net; 5 lost vs 1 gained); `608/827 -> 608/827` post-`#104` (`0`) | 5 | 0 | 5 | 0 |
| `#98` | `rp2350_fpga_eensy_prePlane` | `139/227 -> 140/227` (`+1` net; 3 lost nets vs 4 gained gaps) | 3 | 2 | 0 | 1 |
| **Total** | | | **50** | **29** | **19** | **2** |

Two `ulx3s` nets (`/usb/ANT_433MHz` at `AE1-1` and `FTDI_TXD` at `U6-17`) appear in both `#104`
and `#98`. Removing those two duplicate entries leaves **17 distinct physical pads** still open
across `orangecrab_ext_pll` (7), `esp_prog` (1), `watchy` (2), and `ulx3s` (7).

## Why physical pad matching beats count-only tracking

- **OrangeCrab `P1.1V`.** Total open connections rose from 17 (`0001`) to 18 (`#100`) and then
  to 22 (`0027`). A count-only check treats the `#100` loss as open. Physical pad matching shows
  that `#100` detached `C59-1`, and `C59-1` reconnected in `0027` inside the 8-pad connected
  group (`C50-1`, `C54-1`, `C56-1`, `C57-1`, `C59-1`, `C60-1`, `TP32-1`, `U9-17`). Five other
  pads opened later.
- **OrangeCrab `/sheetIO/A1`.** Total open connections went `1 -> 2 -> 1`. Physical pad matching
  shows that `RN10-7` was already open in `0001` and stays open in `0027`, while the `#100` split
  between `J2-6` and `U9-7` reconnected.
- **OrangeCrab `P1.35V`.** Net open count fell (`13 -> 12`, `-1` gain) in `#100`, but
  `connectivity_score.diff_pad_groups` finds one intra-net split (`C68-1`) offset by two joins.
  `C68-1` reconnected in `0027`.

## Surviving displacements and blockers

### PR `#100` — `orangecrab_ext_pll` (7 surviving pads; 26 recovered)

- **First divergence.** In `static build`, six `375 um` local pad clearances on `FID1`–`FID6`
  added 373 `kStaticNear` grid cells. In `negotiate 3`, a `Net-(D1-Pad4)` via at `(137.45, 98.45)` mm
  was rejected at `FID1` (`350.258 um < 385 um` required with margin; archived verdict
  `GENUINELY_BLOCKED_BELOW_375UM_FLOOR`). Candidate reached its best conflict count (`79`) at
  pass 8 instead of pass 13 and stopped at pass 14 instead of pass 19.
- **Still open in item 127 (`0027`):**
  - `ECP5_VREF`: 4 of 11 `#100` splits stay open (`C20-1` edge 31, `C25-1` edge 30 blocked by
    `GND`, `C44-2` edge 35 blocked by `GND`, `C45-2` edge 36 blocked by `RAM_CAS#` and
    `/sheetHyperRAM/RAM_VDD`). The other 7 splits in the 12-pad group reconnected.
  - `RAM_A1`: `U3-D2` (edge 63, `fine-pitch`, blocked by `RAM_A2`).
  - `SD0_CLK`: `J4-5` (edge 151, `fine-pitch`, no local sampled blocker).
  - `USB_D+`: `R21-2` (edge 166, `fine-pitch`, no local sampled blocker).
- **Rule retained.** Keep all six `375 um` fiducial pad clearance floors.

### PR `#104` — `esp_prog` (1), `watchy` (2), and `ulx3s` (4 still open, 1 recovered, 1 unmatchable)

- **`esp_prog` `U2-2` (`Net-(C1-Pad1)`, edge 1) and `watchy` `AE1-1` (`Net-(AE1-FEED)`, edge 9)
  and `AE1-2` (`GND`, edge 2).** All three are Case 1b SMD pads enclosed inside `<no net>` `F.Cu`
  footprint copper polygons. Item 127 classifies all three as `no-terminal` and `walled`. No
  settlement change can route them without adding KiCad DRC errors.
- **`ulx3s` (`609/827 -> 608/827`).** `reports/45351018933/routes.json` (`combined-ce25e6b`,
  matching `krt-boards/0005` at `538,353,737` expansions and `0` new DRC) shows five newly
  unrouted 2-pad nets against four newly complete 2-pad nets:
  - `/serdes/STXP11` (`U1-W17 <-> C71-2`): **recovered** (`0` open in item 127).
  - `/usb/ANT_433MHz` (`AE1-1`, edge 66, `indeterminate`; opposite pad `U1-G1` blocked `15/64` by `CLK_25MHz`): **still open**.
  - `FTDI_TXD` (`U6-17`, edge 99, `fine-pitch`; blocked `13/30` by `FTDI_nDTR`): **still open**.
  - `GP1` (`J1-8`, edge 3, `congestion`): **still open**.
  - `LED0` (`R41-1`, edge 6, `congestion`; blocked `19/64` by `LED4`): **still open**.
  - **Unmatchable residual:** 140 nets stayed in `unrouted_nets` before and after `#104`. Because
    the `#104` `ulx3s` `.ses` (`000c4e9beb2a...`) is not stored in the repository, balanced pad
    swaps inside those 140 nets cannot be resolved.
- **Rule retained.** Keep footprint copper and solder-mask graphic obstacles.

### PR `#98` — `ulx3s` (5 still open) and `rp2350_fpga_eensy_prePlane` (2 recovered, 1 unmatchable)

- **`ulx3s` first changed settlement (`ordering.json`).** Removing duplicate `@`-pin membership
  lowered `BTN_L`'s victim rank from `3` to `2`, tying `SD_D1` (`1` conflict each). At victim
  index 25, `settle_conflicts()` evicted `BTN_L` instead of `SD_D1`. Copper diverged on `BTN_L`,
  `SD_D1`, and `+3V3` during `settle`, reached `/flash/FLASH_MOSI`, `FTDI_TXD`, `FTDI_nDTR`, and
  `WIFI_GPIO26` in `repair 0`, and reached `/usb/ANT_433MHz` and `USB_FTDI_D-` in `last chance`.
- **All five `#98` `ulx3s` witness pads stay open in item 127 (`0027`):**
  - `/flash/FLASH_MOSI` (`U1-W2`, edge 135, `fine-pitch`, blocked by `/flash/FLASH_MISO` and `/flash/FLASH_nWP`)
  - `/usb/ANT_433MHz` (`AE1-1`, edge 66, `indeterminate`; opposite pad `U1-G1` blocked by `CLK_25MHz`)
  - `FTDI_TXD` (`U6-17`, edge 99, `fine-pitch`, blocked by `FTDI_nDTR`, the exact net gained in `#98`)
  - `USB_FTDI_D-` (`U6-9`, edge 136, `fine-pitch`, blocked by `USB_FTDI_D+`)
  - `WIFI_GPIO26` (`U9-11`, edge 91, `fine-pitch`, no local sampled blocker)
- **`rp2350_fpga_eensy_prePlane`.** `/T8F49I2X/PIN.10` and `/T8F49I2X/PIN.19` both **recovered**
  (`0` open in item 127). `Net-(U2-GPIOR_35_CSO)` is **unmatchable** at exact pad identity because
  `cross-board-screen.json` recorded only the net delta `0 -> 1` across three pads (`U2-G6` and
  two distinct `SW1-1` pads); item 127 reports `U2-G6` open at edge 38.
- **Rule retained.** Keep unique physical pad membership per net.

## Review of archived settlement-priority experiments

1. **Clean-branch priority (`experiment/pr98-settlement-priority`, commit `a09a4026`).**
   Replaced `states_[n].connections` with clean routed branch count (`conn_conflicts(n, branch) == 0`)
   in `src/router_endgame.cpp`. Archived unmerged under
   `bench/sweeps/2026-12-13_unmerged-branches/files/diagnostics/settlement-pr98/` with no
   qualifying 29-board pass record.
2. **Installed-step tie-break (`evidence/pr98-copper-tie-candidate`, commit `823bb9b9`).**
   Recovered `ulx3s` (`605 -> 609/827`) in hosted run `45281565869`, but regressed required CI
   board `interf_u` (`198/200 -> 197/200`) and added `19,524` expansions on `rp2350`. Rejected.

**Decision.** Do not propose another endgame priority heuristic. Instead, deduplicate repeated
pad tokens per physical pad inside each net in `src/dsn_reader.cpp` so repeated DSN tokens cannot
change `states_[n].connections`, settlement order, or `.ses` bytes, while keeping distinct
physical pads that share a printed pin number separate.
