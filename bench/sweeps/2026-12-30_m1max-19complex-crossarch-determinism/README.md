# M1 Max complex-board preflight, 30 December 2026

**Blocked. 0/19 complex boards measured.** Every board was a Git LFS pointer and
the local LFS cache was empty. The missing boards total 465,335,627 bytes.
There are no Mac DSNs, sessions, repeat checks, thread comparisons or DRC
results for this corpus. The null Mac entries in [results.json](results.json)
leave every cross-architecture comparison open.

Functional cross-architecture determinism, repeatability, thread-count identity and live KiCad 10.0.9 DRC only. No speed claims.

## What the project files establish

At `2829a362f608ff4308aba81e9cd347aa33ee9af8`, all 19 board pointer
digests and the available project and custom rule files matched the
[item 585 inputs](../../history/complex-boards/0001_2026-12-28_item-585-complex-boards_930db4d.json).
The board bytes could not be checked. The Mac column below records only
the result of calling `kicad_roundtrip.project_rules` with its routing defaults.

Four projects would still stop before routing with the boards present.
Ducktop2 has conditional clearances. The switch engine has multiple conditions
on hole clearance. The BMC project restricts microvias and buried vias.
The video converter sets width and pair gap maxima. Item 592 requires refusal
when these rules cannot be enforced. No rules were dropped.

## Historical x86-64 results

Item 585 used `930db4da9ce4a39011fdd5e6e58258bc2a6ccea4` with
`--threads 8 --max-iterations 1 --repair-rounds 0`, stripped pours and no
zone refill. KiCad counted 26,773/29,215 connections and at least 839 new
errors across five rejected sessions. A plus marks a possible report limit.

| Board | Mac rule check | PC routed/total | PC expansions | PC new DRC |
|---|---|---:|---:|---:|
| `obc-adcs-board` | accepted | 837/938 | 159,395,494 | 0 |
| `artix-dc-scm` | accepted | 1579/1710 | 424,520,815 | 0 |
| `Marble` | accepted | 3577/3766 | 1,272,885,876 | 0 |
| `EDA-03613-V3-1` | accepted | 596/622 | 66,408,914 | 0+ |
| `ddr5-testbed` | accepted | 228/255 | 83,954,072 | 0 |
| `ducktop2-center` | refused | 2033/2313 | 553,355,004 | 555+ |
| `haasoscope_pro_adc_fpga_board` | accepted | 1709/1820 | 465,073,952 | 0 |
| `linecard` | accepted | 2553/2643 | 451,507,808 | 0 |
| `switch-engine` | refused | 1530/1581 | 569,983,305 | 199+ |
| `lpddr5-testbed` | accepted | 736/863 | 110,207,539 | 0 |
| `oculink-to-10gbe-adapter` | accepted | 1271/1311 | 171,668,976 | 0 |
| `iMX8MPLUS-SOM-EVB_Rev_B` | accepted | 893/997 | 206,700,511 | 0 |
| `bmc-reference-osm` | refused | 1506/1627 | 429,546,727 | 0 |
| `satnogs-comms` | accepted | 1106/1631 | 377,218,097 | 0 |
| `sdi-mipi-video-converter` | refused | 964/1079 | 375,564,862 | 83 |
| `sodimm-ddr5-tester` | accepted | 1813/1915 | 717,561,135 | 1 |
| `thunderbolt-to-10gbe-adapter` | accepted | 1818/1883 | 622,508,256 | 1 |
| `thunderbolt-gpu-adapter` | accepted | 1016/1074 | 168,669,256 | 0 |
| `DFTBoard` | accepted | 1008/1187 | 262,312,548 | 0 |

The JSON preserves the PC DSN and session SHA-256 values. A different commit,
routing budget or DSN can change the output independently of architecture.
To isolate architecture, run the same revision and options on both machines
with identical DSN bytes and project rules. KiCad writes the export path in
the DSN header, so compare the raw hashes and inspect any difference first.

## Live control outside the corpus

On the Apple M1 Max, the arm64 Release build used AppleClang 17 with
`-O3 -ffp-contract=off`. The first CMake configuration fetched Catch2.
The control recorded here used a fresh build with `KR_BUILD_TESTS=OFF`
and Git restricted to local files. Both `kicad-cli` and KiCad's bundled
Python module reported 10.0.9. The exported DSN contained
`(host_version "10.0.9")`.

The [synthetic USB-C fixture](../../../tests/fixtures/protection_switch/usb_c.kicad_pcb)
checked the measurement procedure. KiCad's Python ran `prepare` and
`project_rules`. Two default runs and runs with `--threads 1` and
`--threads 4` shared one DSN. Each wrote `usb_c.ses` in a separate
directory because the session header includes its filename.
All four took 2,215,523 expansions and produced SHA-256
`8c145d4cb6ce4fe73e338f1fae2c8458dc0b2b6961e718b98f5df245427b6bb5`.

After `import_ses` on the first session, `scored` counted 72/72 connections.
KiCad DRC with zone refill found zero errors on both stripped and routed
copies. The control contributes no board to the table. The record test
skips the complex-board measurements explicitly until they exist.
