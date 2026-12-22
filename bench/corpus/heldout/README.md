# Held-out native KiCad corpus (Plan item 54 / Step E4)

17 held-out native KiCad boards (8 real open-source hardware boards from PCBWorld D3 + 9
deterministic controlled-difficulty synthetic KiCad 10 boards), kept disjoint from both existing
benchmark suites (the 8 KiCad demos and the 21 boards of `bench/corpus/krt/`) and from any
training/tuning set. Neither existing gate (`tools/ci_regression.py` or `bench/corpus/krt/`) is
modified.

- **Machine-readable manifest and checksums:** [`manifest.json`](manifest.json) (checked by
  `tools/heldout_corpus.py validate` and `tests/python/test_heldout_corpus.py`).
- **Standard harness manifest:** [`corpus.json`](corpus.json) (compatible with `tools/corpus.py`
  and `tools/bench.py --boards bench/corpus/heldout`).
- **Third-party licence texts and notices:** [`licences/NOTICES.md`](licences/NOTICES.md).
- **Files stored byte-for-byte:** `.gitattributes` sets `bench/corpus/** -text`.

**Licensing boundary:** The 8 real `.kicad_pcb` files under `real/` are third-party designs and are
**not** under HyperRoute's AGPL-3.0-or-later licence; each carries a verified permissive upstream
licence (`MIT` or `BSD-2-Clause`) checked directly against its upstream GitHub repository on
2026-12-13, with its notice text copied under `licences/`. Each legacy KiCad 5 real `.kicad_pcb` is
kept byte-for-byte unmodified and paired with a `.kicad_pro` derived faithfully from its own
upstream `(setup ...)` and `(net_class ...)` blocks (`tools/heldout_corpus.py:extract_legacy_kicad_project`)
so KiCad 10 preserves the board's designer rules instead of substituting KiCad 10 defaults. The 9
synthetic boards under `synthetic/` are generated deterministically by `tools/heldout_corpus.py`
under HyperRoute's AGPL-3.0-or-later licence.

## Sources audited

| Source | Revision | Licence | Disposition |
|---|---|---|---|
| [PCBWorld](https://github.com/LGAI-Research/PCBWorld) ([arXiv:2607.05915](https://arxiv.org/abs/2607.05915)) | `5773825041` | BSD-3-Clause (env/splits); GPL-3.0 engine unused | Used `configs/datasets/d3.json` (677 real boards) to select 8 verified permissive real boards across easy/medium/hard |
| [PCBench](https://github.com/PCBench/PCBench) | `dec3be75cb` | MIT wrapper; designs audited per upstream repo | Upstream host of PCBWorld D3 `.kicad_pcb` files; filtered strictly to verified permissive upstream licences |
| `tools/heldout_corpus.py` | in-repo | AGPL-3.0-or-later | Generates 9 deterministic synthetic KiCad 10 boards in an orthogonal 3×3 stratified design |
| [OmniEDA/OmniRouting](https://huggingface.co/datasets/OmniEDA/OmniRouting) | `47837aeecb` | Manually gated (`HTTP 401` on raw README/LICENSE) | **Excluded** — gated and empty (`usedStorage: 0`; dataset files not yet uploaded as of 2026-12-13) |

## Stratification

Every board is classified deterministically from its physical geometry (`tools/heldout_corpus.py:classify_strata`):

- **Layer count:** `2L` (≤2 copper layers), `4L` (3–4), `6L` (≥5).
- **Density:** `high` (≥80 estimated connections or ≥3.5 connections/cm²), `medium` (≥25 connections
  or ≥1.2 connections/cm²), `low` (below both).
- **Pad access:** `dense-bga-like` (≥16 SMD pads in ≥4×4 interior grid at ≤1.27 mm pitch),
  `fine-pitch-smd` (SMD ratio ≥0.5 and minimum pad pitch ≤0.85 mm), `standard-tht` (through-hole or
  coarse pitch >0.85 mm).
- **Origin:** `real` (8 disjoint PCBWorld D3 boards covering 2L & 4L, low/medium/high density, and
  all three pad-access strata) vs `synthetic` (9 orthogonal boards covering every pair of
  `2L`/`4L`/`6L` × `low`/`medium`/`high` × `standard-tht`/`fine-pitch-smd`/`dense-bga-like`,
  including 6L coverage absent from permissively licensed PCBench designs).

## Corpus boards (17 total)

### Real PCBWorld D3 boards (`real/`, 8 boards)

| Board | Layers | Density | Pad access | Pads | Nets | Est. conns | Default rules (w / clr / via mm) | Upstream repo & commit | PCBWorld D3 | Licence | SHA-256 (prefix) |
|---|---|---|---|---:|---:|---:|---|---|---|---|---|
| `tepmachcha` | 2L | low | standard-tht | 54 | 9 | 12 | 0.25 / 0.20 / 0.60:0.40 | `DAI-Maker-Lab/tepmachcha` (`9ce47c966c`) | `0057` (easy/test) | MIT | `ab3cd566c745` |
| `swd_uart` | 2L | medium | standard-tht | 23 | 8 | 11 | 0.254 / 0.1524 / 0.889:0.635 | `myelin/breakout-boards` (`fb98e9bb4d`) | `0043` (easy/test) | MIT | `af508df9d6da` |
| `gamelights_leds` | 2L | high | standard-tht | 59 | 15 | 30 | 0.30 / 0.20 / 0.80:0.40 | `skorokithakis/gamelights` (`70f5cbf8e2`) | `0178` (medium/train) | BSD-2-Clause | `a514f3e58a6f` |
| `mavbridge` | 2L | high | standard-tht | 102 | 20 | 64 | 0.25 / 0.20 / 0.60:0.40 | `festlv/mavbridge` (`423cc15648`) | `0344` (medium/test) | MIT | `da96310c6d21` |
| `fan_controller` | 2L | high | fine-pitch-smd | 158 | 37 | 115 | 0.25 / 0.20 / 0.60:0.40 | `slightlynybbled/fan_controller` (`27579e00bc`) | `0499` (hard/train) | MIT | `908ff3564ade` |
| `tinytracker_ub` | 4L | high | fine-pitch-smd | 230 | 42 | 161 | 0.15 / 0.15 / 0.60:0.30 | `daveshah1/TinyTracker` (`c2ab7a6109`) | `0566` (hard/train) | MIT | `64df4bb09f73` |
| `a123_bcm` | 4L | high | fine-pitch-smd | 262 | 59 | 165 | 0.25 / 0.20 / 0.80:0.40 | `MITEVT/a123-battery-integration` (`384b11266e`) | `0581` (hard/train) | MIT | `4b1603769e1e` |
| `rxadc_14` | 4L | high | dense-bga-like | 178 | 49 | 127 | 0.1524 / 0.1524 / 0.6858:0.3302 | `emeb/rxadc_14` (`aa23c4336a`) | `0532` (hard/train) | MIT | `be193b0b3689` |

### Controlled-difficulty synthetic boards (`synthetic/`, 9 boards)

| Board | Layers | Density | Pad access | Pads | Nets | Est. conns | Default rules (w / clr / via mm) | Seed | Licence | SHA-256 (prefix) |
|---|---|---|---|---:|---:|---:|---|---:|---|---|
| `synth_2l_low_tht` | 2L | low | standard-tht | 24 | 8 | 16 | 0.25 / 0.20 / 0.80:0.40 | 54101 | AGPL-3.0-or-later | `070067d79de4` |
| `synth_2l_med_fine` | 2L | medium | fine-pitch-smd | 80 | 32 | 48 | 0.15 / 0.127 / 0.50:0.25 | 54102 | AGPL-3.0-or-later | `f7eab527ee78` |
| `synth_2l_high_bga` | 2L | high | dense-bga-like | 96 | 36 | 60 | 0.127 / 0.127 / 0.45:0.20 | 54103 | AGPL-3.0-or-later | `5da2088c0e1a` |
| `synth_4l_low_fine` | 4L | low | fine-pitch-smd | 32 | 16 | 16 | 0.15 / 0.127 / 0.50:0.25 | 54104 | AGPL-3.0-or-later | `3bb7a25c3518` |
| `synth_4l_med_bga` | 4L | medium | dense-bga-like | 72 | 36 | 36 | 0.127 / 0.127 / 0.45:0.20 | 54105 | AGPL-3.0-or-later | `9f52da4954a6` |
| `synth_4l_high_tht` | 4L | high | standard-tht | 96 | 12 | 84 | 0.25 / 0.20 / 0.80:0.40 | 54106 | AGPL-3.0-or-later | `485377ef365f` |
| `synth_6l_low_bga` | 6L | low | dense-bga-like | 45 | 20 | 20 | 0.127 / 0.127 / 0.45:0.20 | 54107 | AGPL-3.0-or-later | `0edc1955271e` |
| `synth_6l_med_tht` | 6L | medium | standard-tht | 40 | 10 | 30 | 0.25 / 0.20 / 0.80:0.40 | 54108 | AGPL-3.0-or-later | `6d924f2300c9` |
| `synth_6l_high_fine` | 6L | high | fine-pitch-smd | 128 | 32 | 96 | 0.15 / 0.127 / 0.50:0.25 | 54109 | AGPL-3.0-or-later | `b3eceda78633` |

## Exclusions and deduplication

All exclusions are recorded in [`manifest.json`](manifest.json):

1. **OmniRouting (`OmniEDA/OmniRouting`, HF SHA `47837aeecbc97309d04f9dd7e896c6cdbb53e045`):**
   Audited live via the Hugging Face API on 2026-12-13. The repository has `gated: "manual"`, raw
   `README.md` and `LICENSE.md` return `HTTP 401 Unauthorized`, `usedStorage: 0`, only
   `.gitattributes`, `LICENSE.md`, and `README.md` exist, and the dataset card states *"Dataset
   files have not yet been uploaded."* Excluded.
2. **Unlicensed or non-permissive PCBench / PCBWorld boards:** Out of 1,194 boards in
   `PCBench/PCBench` (`dec3be75cb`), 632 have no licence (`None`/empty), 96 have `NOASSERTION`,
   106 are `GPL-3.0`, 15 are `GPL-2.0`, 17 are `CC-BY-SA-4.0`, and 177 carry other non-permissive
   or ambiguous licence records. All were excluded.
3. **All 6-layer and 8-layer PCBench boards:** All four (`KiwiSDR_PCB_kiwi`,
   `front-end-modules_LimeSDR_Sony`, `kitspace_ulx4m` under `CC-BY-SA-4.0` + `CERN-OHL-S-2.0`,
   `oskirby_logicbone`) lack permissive licences and were excluded. 6L evaluation coverage is
   supplied by the synthetic suite (`synth_6l_*`).
4. **Autosave duplicates in PCBWorld D3:** `_autosave-` entries (such as
   `0001_rufs__autosave-simple_kicad_schema_and_pcb_v1` beside
   `0002_rufs_simple_kicad_schema_and_pcb_v1`) were excluded.
5. **Legacy layer naming:** `0469_NRC2016_usb_sio` (EAGLE-imported KiCad 5 file using `Top`/`Bottom`
   instead of `F.Cu`/`B.Cu`) was excluded because `tools/corpus.py`'s `*.Cu` scanner reports 0 layers.
6. **Geometry deduplication against existing suites:** All 17 held-out boards were checked against
   all 8 KiCad 10.0.8 demos (`kicad_demos_8`) and all 21 `bench/corpus/krt/` boards (`krt_21`)
   using translation-, 90°-rotation-, track-stripping-, and rename-invariant canonical pad clouds
   plus near-duplicate Jaccard checks (`>= 0.85`). **0 exact or near duplicates** were found.

## Usage

```bash
# Validate checksums, licences, strata, and deduplication against KRT and installed KiCad demos
python3 tools/heldout_corpus.py validate bench/corpus/heldout \
    --references krt_21=bench/corpus/krt --check-demos

# Evaluate on frozen placements with KiCad 10 and tools/connectivity_score.py
python3 tools/heldout_corpus.py evaluate \
    --corpus bench/corpus/heldout \
    --router build/hyperroute \
    --out /tmp/heldout-out \
    --threads 4 \
    --json bench/sweeps/2026-12-13_e4-heldout-corpus/scores.json
```
