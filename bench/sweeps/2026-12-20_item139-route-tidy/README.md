# Item 139. WSL evaluation screen for `--route-tidy` on 20 December 2026

This note records a 12-board screen of the opt-in `--route-tidy` passes in WSL Ubuntu with KiCad 10.0.9.
This screen checks route-quality metrics, protected-intent refusals, connectivity, determinism, and live KiCad DRC.
It is not a PC speed measurement and does not close the 29-board PC kill gate (`>= 10%` improvement on `>= 20/29` boards).

## Method

- Base: `origin/main` (`d6c0b563`) merged with `origin/item-138-route-quality` (`d8914350`).
- Compiler: `clang++-18` (`-O3`, `-ffp-contract=off`).
- Harness: `tools/kicad_roundtrip.py run BOARD OUTDIR hyperroute --threads 4` with and without `--route-tidy`.
- Fixed pass order behind `ImprovementGate`: `jog_removal`, `via_pair_removal`, `straight_pad_entry`.
- Each edit quantizes to Specctra SES resolution and verifies exact continuous clearance (`verify_routes()`) and physical pad-component plus plane-contact parity before commit.

## Screen results (6 KiCad demos and 6 KRT boards)

| Board | Unconnected (off / on) | New KiCad DRC (off / on) | Jogs (before -> after) | Jog drop | Vias (before -> after) | Non-straight pad entries (before -> after) | Pad-entry drop | Protected refusals |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| ecc83-pp | 0 / 0 | 0 / 0 | 0 -> 0 | n/a | 0 -> 0 | 40 -> 10 | 75.0% | 0 |
| pic_programmer | 0 / 0 | 0 / 0 | 2 -> 2 | 0.0% | 4 -> 4 | 236 -> 136 | 42.4% | 0 |
| complex_hierarchy | 0 / 0 | 0 / 0 | 4 -> 1 | 75.0% | 1 -> 1 | 221 -> 81 | 63.3% | 0 |
| multichannel_mixer-unrouted | 40 / 40 | 0 / 0 | 3 -> 2 | 33.3% | 38 -> 38 | 310 -> 163 | 47.4% | 0 |
| interf_u | 2 / 2 | 0 / 0 | 24 -> 17 | 29.2% | 86 -> 86 | 387 -> 133 | 65.6% | 0 |
| StickHub | 4 / 4 | 0 / 0 | 10 -> 7 | 30.0% | 50 -> 50 | 378 -> 311 | 17.7% | 50 |
| esp_prog | 1 / 1 | 0 / 0 | 0 -> 0 | n/a | 14 -> 14 | 76 -> 37 | 51.3% | 29 |
| flat_hierarchy | 0 / 0 | 0 / 0 | 0 -> 0 | n/a | 2 -> 2 | 245 -> 145 | 40.8% | 0 |
| sonde_u | 0 / 0 | 0 / 0 | 0 -> 0 | n/a | 3 -> 3 | 128 -> 57 | 55.5% | 0 |
| watchy | 14 / 14 | 48 / 47* | 12 -> 11 | 8.3% | 73 -> 73 | 286 -> 208 | 27.3% | 0 |
| splitflap_driver | 0 / 0 | 0 / 0 | 3 -> 2 | 33.3% | 96 -> 96 | 347 -> 237 | 31.7% | 0 |
| fb_t2q_human | 21 / 21 | 0 / 0 | 32 -> 26 | 18.8% | 115 -> 115 | 184 -> 109 | 40.8% | 0 |
| **Total (12 boards)** | **82 / 82** | **48 / 47** | **90 -> 68** | **24.4%** | **482 -> 482** | **2838 -> 1627** | **42.7%** | **79** |

\* The screen counted 48 violations with the option off and 47 with it on.
The corpus has no project file for `watchy`. The counts alone cannot identify new violations.
The [29-board check](../2026-12-21_item139-29boards/README.md) found zero new violations in both runs.

## Key observations

- **Connectivity and DRC:** All 12 boards kept the exact same unconnected count (`82 / 82`) and did not increase the KiCad 10.0.9 DRC count.
- **Determinism:** `interf_u` with `--route-tidy` gave byte-identical `.ses` output at 1 thread and 4 threads (`SHA-256` prefix `286899fb9b57025e`).
- **Protected-intent guard:** Coupled USB differential-pair segments were automatically protected on `StickHub` (`50` refusals) and `esp_prog` (`29` refusals).
- **Per-pass screen summary:**
  - `straight_pad_entry` reduced non-straight pad entries by `42.7%` overall (`17.7%` to `75.0%` across all 12 boards).
  - `jog_removal` reduced jogs by `24.4%` overall (`90 -> 68`, improving 7 of 8 boards that had jogs, and `>= 10%` on 6 of 8).
  - `via_pair_removal` removed `0` via pairs on these 12 default-routed boards because `src/router_cleanup.cpp` already ran grid via-pair reduction before smoothing. The 29-board check confirmed this result.
