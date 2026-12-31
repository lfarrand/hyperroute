# Item 225. Public check for the v0.3 defaults

ub-2 Linux — deterministic connectivity, expansion, via, 1t==Nt SHA-256 determinism, and KiCad 10.0.9 DRC ablation record (no PC wall-clock speed claim)

**`CANDIDATE_READY_FOR_SEALED_CHECK`**. The four options together routed **6,756 of 7,523** connections,
up from 6,729. The gain of **27** clears the minimum of 10 by 17. Ten boards improved and
19 stayed level. KiCad found zero new DRC errors in all 290 board and option combinations.
The selected set used 16 more vias and 18,475,932 more expansions.

Keep the current defaults and golden hashes unchanged pending review and a separate sealed check.
Item 284 remained closed (`sealed_opened: false`).

## Selection and leave-one-out results

Every arm used `--pass-rollback` (Decision 52). The four eligible options were
C (`--conflict-repair`), R (`--post-smooth-recovery`), T (`--route-tidy`, straight pad entry)
and P (`--pour-layer-cost`). Each passed alone on all 29 boards. Item 225 selects the
largest passing set. Equal sizes would be ranked by gain, then option order C, R, T, P.

ub-2 Linux — deterministic connectivity, expansion, via, 1t==Nt SHA-256 determinism, and KiCad 10.0.9 DRC ablation record (no PC wall-clock speed claim)

| Arm | Routed | vs default | vs combined | Losing boards vs default | New DRC | Vias | Total expansions |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| default | 6,729 | 0 | -27 | 0 | 0 | 3,145 | 5,007,410,822 |
| C | 6,731 | +2 | -25 | 0 | 0 | 3,152 | 5,025,004,014 |
| R | 6,754 | +25 | -2 | 0 | 0 | 3,154 | 5,008,296,079 |
| T | 6,729 | 0 | -27 | 0 | 0 | 3,145 | 5,007,410,822 |
| P | 6,729 | 0 | -27 | 0 | 0 | 3,145 | 5,007,410,822 |
| **CRTP (combined)** | 6,756 | +27 | 0 | 0 | 0 | 3,161 | 5,025,886,754 |
| RTP (omit C) | 6,754 | +25 | -2 | 0 | 0 | 3,154 | 5,008,296,079 |
| CTP (omit R) | 6,731 | +2 | -25 | 0 | 0 | 3,152 | 5,025,004,014 |
| CRP (omit T) | 6,756 | +27 | 0 | 0 | 0 | 3,161 | 5,025,886,754 |
| CRT (omit P) | 6,756 | +27 | 0 | 0 | 0 | 3,161 | 5,025,886,754 |

Removing R cost 25 connections and removing C cost two. Removing T left all counts intact
but changed 27 sessions. Removing P left all 29 sessions byte-identical. The benchmark strips
pours, so it cannot establish the effect of P on retained pours.

## Per-board connectivity

The first eight rows are KiCad demos (2,805 to 2,808). The other 21 are KRT boards
(3,924 to 3,948), counting the four `fb_t2q` files separately. The four omission columns
give routed counts. New DRC and total expansions refer to CRTP.

ub-2 Linux — deterministic connectivity, expansion, via, 1t==Nt SHA-256 determinism, and KiCad 10.0.9 DRC ablation record (no PC wall-clock speed claim)

| Board | Possible | Default | CRTP | Gain | Omit C | Omit R | Omit T | Omit P | New DRC | Vias | Total expansions |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `ecc83-pp` | 20 | 20 | 20 | 0 | 20 | 20 | 20 | 20 | 0 | 0 | 51,955 |
| `interf_u` | 200 | 198 | 198 | 0 | 198 | 198 | 198 | 198 | 0 | 86 | 34,487,328 |
| `pic_programmer` | 125 | 125 | 125 | 0 | 125 | 125 | 125 | 125 | 0 | 4 | 3,247,439 |
| `StickHub` | 226 | 222 | 224 | +2 | 223 | 223 | 224 | 224 | 0 | 51 | 9,566,213 |
| `multichannel_mixer-unrouted` | 160 | 160 | 160 | 0 | 160 | 160 | 160 | 160 | 0 | 38 | 4,342,918 |
| `complex_hierarchy` | 112 | 112 | 112 | 0 | 112 | 112 | 112 | 112 | 0 | 1 | 1,029,658 |
| `kit-dev-coldfire-xilinx_5213` | 534 | 534 | 534 | 0 | 534 | 534 | 534 | 534 | 0 | 359 | 251,654,514 |
| `video` | 1458 | 1434 | 1435 | +1 | 1435 | 1434 | 1435 | 1435 | 0 | 929 | 1,005,292,798 |
| `cap_chain` | 4 | 4 | 4 | 0 | 4 | 4 | 4 | 4 | 0 | 0 | 3,252 |
| `esp_prog` | 46 | 45 | 45 | 0 | 45 | 45 | 45 | 45 | 0 | 14 | 882,569 |
| `fb_t2q_fresh` | 139 | 115 | 116 | +1 | 116 | 115 | 116 | 116 | 0 | 124 | 157,691,219 |
| `fb_t2q_human` | 139 | 118 | 121 | +3 | 120 | 119 | 121 | 121 | 0 | 121 | 129,447,384 |
| `fb_t2q_pairs` | 139 | 115 | 116 | +1 | 116 | 115 | 116 | 116 | 0 | 124 | 157,691,219 |
| `fb_t2q_pairs2` | 139 | 118 | 118 | 0 | 118 | 118 | 118 | 118 | 0 | 103 | 119,647,409 |
| `flat_hierarchy` | 127 | 127 | 127 | 0 | 127 | 127 | 127 | 127 | 0 | 2 | 5,283,367 |
| `glasgow_revC` | 811 | 739 | 743 | +4 | 743 | 739 | 743 | 743 | 0 | 267 | 234,038,576 |
| `haasoscope_pro_max_test` | 544 | 336 | 338 | +2 | 338 | 336 | 338 | 338 | 0 | 177 | 2,048,321,487 |
| `lvds_converter_dualclk` | 54 | 54 | 54 | 0 | 54 | 54 | 54 | 54 | 0 | 17 | 1,547,820 |
| `orangecrab_ext_pll` | 735 | 542 | 550 | +8 | 550 | 542 | 550 | 550 | 0 | 124 | 221,360,690 |
| `qfn_csi_underpad_diff` | 4 | 4 | 4 | 0 | 4 | 4 | 4 | 4 | 0 | 3 | 1,511,886 |
| `qfn_diffpair_escape` | 1 | 1 | 1 | 0 | 1 | 1 | 1 | 1 | 0 | 0 | 4 |
| `qfn_interior_pads` | 3 | 3 | 3 | 0 | 3 | 3 | 3 | 3 | 0 | 0 | 38 |
| `qfn_underpad_coupling` | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| `rp2350_fpga_eensy_prePlane` | 227 | 179 | 183 | +4 | 183 | 179 | 183 | 183 | 0 | 79 | 99,064,538 |
| `sonde_u` | 66 | 66 | 66 | 0 | 66 | 66 | 66 | 66 | 0 | 3 | 1,221,785 |
| `splitflap_driver` | 201 | 201 | 201 | 0 | 201 | 201 | 201 | 201 | 0 | 96 | 9,764,432 |
| `tigard` | 290 | 290 | 290 | 0 | 290 | 290 | 290 | 290 | 0 | 108 | 16,395,620 |
| `ulx3s` | 827 | 689 | 690 | +1 | 690 | 689 | 690 | 690 | 0 | 258 | 505,150,337 |
| `watchy` | 192 | 178 | 178 | 0 | 178 | 178 | 178 | 178 | 0 | 73 | 7,190,299 |

## Evidence and reproduction

The same 29 DSNs and project rules were used for every arm. KiCad 10.0.9 `pcbnew` stripped
tracks, vias and pours, exported each DSN and imported each 12-thread session. The benchmark
scorer excludes off-board pads. Via counts come from imported copper. The DRC comparison
subtracts error signatures on the stripped board with multiplicity (`kicad-cli pcb drc --severity-error`).
As in Item 94, `total_expansions` adds the separate recovery searches to the main count.
For CRTP that is 5,025,004,014 + 882,740.

All **29 of 29** CRTP sessions had identical SHA-256 digests with `--threads 1` and `--threads 12`.
These are requested thread counts. The router can use fewer workers on small boards.
[results.json](results.json) contains both full digests per board under `determinism`,
the DSN hashes and rules under `inputs`, and each arm’s measurements and deltas under `arms`.

Build commit `2829a362f608ff4308aba81e9cd347aa33ee9af8` with GCC 15.2.0 in Release mode
(`-O3 -DNDEBUG -ffp-contract=off`, `-DKR_BUILD_GUI=OFF`). Run the study script from this
branch with that binary, KiCad 10.0.9 and its demos. Use a fresh work directory.

```sh
KR_NO_SWIG=0 python3 tools/select_v03_defaults.py --router /tmp/hr225-build/hyperroute \
  --threads 12 --work /tmp/hr225-work/repeat --output /tmp/hr225-work/repeat.json
```
