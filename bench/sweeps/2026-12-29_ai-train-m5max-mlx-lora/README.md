# M5 Max circuit adapter smoke test, 29 December 2026

**Keep the base.** Both adapters reduced validation loss. Every model missed all
four numerical answers, including after preference training. No release was
approved. No sealed family was opened. The private archive tests the loader only.

## What ran

HyperRoute at `2aabd609fec1310cdcc5c96ef9829025c93110ea` supplied the native
SPICE solver. The script loads the separate Phase BX files from the commits in
[results.json](results.json). Item 633 generated the only training data. Each row
passed its closed form, independent equation and native SPICE checks, including
the fault verdict. This checks ideal electrical models only. No KiCad board,
third-party model, private correction, benchmark or reserved design entered
training or evaluation. No ERC, DRC or physical validation is claimed.

This deliberately synthetic-only smoke run is outside the 20% limit for the
mixed training campaign. Never combine its checkpoints with an approved run.
The 16 training pairs cover the loaded divider, inverting amplifier, RC low-pass
and Kelvin sense circuits. The four validation pairs cover an ideal clamp and
a series RLC band-pass circuit, each with a good and faulty case. Both members
of a pair use the same value and unit and opposite verdicts. Only the correct
answer enters supervised fine-tuning (SFT).

Apple M5 Max, 137,438,953,472 bytes unified memory, macOS 27.3 (26C62),
Metal `applegpu_g17s`, Python 3.11.18, MLX 0.33.0 and MLX LM 0.32.2.
MLX LM loaded the BF16 models and added LoRA to query and value projections
in the last eight layers. The script computes masked answer loss and gradients
with MLX. Seed 20261229, rank 8, scale 16, no dropout, batch one, limit 512
tokens. Adam used 0.00005 for two passes in fixed order. Each 4B continuation
started from the same step-32 adapter with a fresh Adam optimizer at 0.00001.
The DPO run cached the parent's exact completion log probabilities in memory.
Each step matched item 633's scalar DPO calculation at beta 0.1. The mean
training preference loss fell from 0.693147 to 0.566015. All 96 optimizer
steps had finite losses and gradients. Every base digest matched before and after.

| Model and stage | Steps | Mean train loss before → after | Mean validation loss before → after | Peak MLX bytes | Median tokens/s |
|---|---:|---:|---:|---:|---:|
| Qwen2.5 1.5B SFT | 32 | 2.245373 → 0.591899 | 2.353917 → 1.393543 | 3,522,909,538 | 4098 |
| Qwen3 4B SFT | 32 | 3.040322 → 0.654791 | 3.449124 → 1.101248 | 8,490,377,586 | 1889 |
| 4B continued SFT | 16 | 0.654791 → 0.574280 | 1.101248 → 1.071471 | 8,490,443,114 | 1903 |
| 4B DPO | 16 | 0.654791 → 0.699679 | 1.101248 → 1.291763 | 8,732,950,496 | 1140 |

Means use equal-weight per-answer token cross entropy, including for the DPO
checkpoint. The JSON records every update's pre-update objective, post-update
validation loss, MLX peak allocation and throughput. Tokens/s count input
positions including prompts during each optimizer step, both sequences for
DPO, including its scalar check and excluding validation. These are non-exclusive
M5 Max diagnostics. Memory is the MLX high-water mark. Validation loss rose
after its minimum at step 22 for 1.5B and step 23 for 4B. We kept the fixed
step-32 endpoints.

## Fresh offline replay

Each worker ran under a macOS sandbox denying network access with
`HF_HUB_OFFLINE=1`. A local socket probe had to return EPERM. All validation
losses replayed and all 24 greedy output hashes repeated. The first two score
columns count pairs in which the model gave the correct answer a higher total
log probability. The other columns score generated text, capped at 40 tokens.

| Model | Clamp preference /2 | RLC preference /2 | Parsed /4 | Correct verdict /4 | Correct number and unit /4 | Unknown pin /4 |
|---|---:|---:|---:|---:|---:|---:|
| 1.5B base | 1 | 1 | 0 | 0 | 0 | 4 |
| 1.5B SFT | 0 | 0 | 2 | 1 | 0 | 4 |
| 4B base | 1 | 1 | 2 | 1 | 0 | 4 |
| 4B SFT | 1 | 2 | 2 | 1 | 0 | 4 |
| 4B continued SFT | 1 | 2 | 4 | 2 | 0 | 4 |
| 4B DPO | 1 | 2 | 4 | 2 | 0 | 4 |

We added these field checks after seeing zero exact matches. A parsed answer
needs a verdict followed by a parenthesized number and unit. The numerical
check allows 1% relative error and requires the specified unit. An additional
prompt asks for a pin and page without a device identity or pin map. All arms
returned the requested UNKNOWN on these probes. This small validation set
cannot establish citation accuracy, general reasoning or refusal safety.
The 1.5B preference regression and zero numerical passes rule out deployment.

## Review queue and qualification

The pinned research manifest gives no training approval. The 29 read-only files
for review include license evidence, Glasgow C3, the USB-C adapter, nine passive
simulation sheets, two RC decks from one network and the NXP controller hardware.
The JSON lists every path, digest, upstream revision, grant and proposed option.
The ngspice COPYING document has its own share-alike notice. It is evidence only.
No upstream control commands ran. No third-party SPICE library or firmware was
fetched as a training input. The review inventory SHA-256 is
`9909b0a7f758c4e3efae0f91061dd8d39f769c27649b7c3af1132927dc4ca2c0`.

A mixed run needs the separately signed file list, owner permissions under item
625 and job consent. It must start again from authorized bases, check the actual
electrical facts and reserve at least five human-only families for the item 634
decision. No production training, sealed scores or shareable pack exists here.

The private archive uses continued SFT because it had the lowest final validation
loss. It lives under `$R/smoke/private-4b-rehearsal.tar.gz`. Its SHA-256 is
`6250ebe24a55eb5d3022f43bdb91f2a7a21a4ffb34bdcbbf38cac8487f3f038d`.
The seven files include only the adapter, config, manifest, license, notice,
card and test vectors. Item 621 hashes the directory. The loader checked the
archive, every file and the separate base. It rejected one flipped bit in each
file and the archive in eight independent tests. All four vector hashes matched
offline. The item 632 single-step MLX check agreed with its CPU reference.
The actual transformer did not undergo CPU qualification. With an empty owner
registry item 634 rejected the archive for missing provenance before evaluation.
This negative test grants no authority to install, activate or share it.

## Reproduce the smoke run

Use a fresh external root on an M5 Max with AC power. The base digest is SHA-256
of the compact sorted JSON map from filename to SHA-256, excluding the download
cache. The pins include the tokenizer, template configuration and license.
The script requires the listed Phase BX commits in the local Git object store.
Run from the checkout using the requested base commit for the solver.

```sh
R="$HOME/hr-ai-training/m5max"
P=bench/sweeps/2026-12-29_ai-train-m5max-mlx-lora
git fetch origin t3/research-ai-training-circuits t3/item-621-local-ai-backends \
  t3/item-625-local-ai-certification t3/item-632-ai-lora-trainer \
  t3/item-633-ai-dpo-synthetic-circuits t3/item-634-ai-update-rollback
python3.11 -m venv "$R/venv-mlx"
V="$R/venv-mlx/bin/python"
"$V" -m pip install mlx==0.33.0 mlx-metal==0.33.0 mlx-lm==0.32.2 \
  numpy==2.4.6 transformers==5.27.1 huggingface_hub==2.8.0 safetensors==0.8.0
cmake -S . -B "$R/build" -DKR_BUILD_TESTS=OFF -DCMAKE_BUILD_TYPE=Release
cmake --build "$R/build" --target hyperroute -j 10
"$V" "$P/train_m5max_mlx.py" stage
"$V" "$P/train_m5max_mlx.py" download
"$V" "$P/train_m5max_mlx.py" smoke
"$V" "$P/train_m5max_mlx.py" compare
"$V" "$P/train_m5max_mlx.py" diagnostics
"$V" "$P/train_m5max_mlx.py" rehearse
"$V" "$P/train_m5max_mlx.py" report
```

The report goes to `$R/results.json`. To recheck the original private archive
against the committed digests run `"$V" "$P/train_m5max_mlx.py" check`.
The hashes detect changes relative to that trusted copy. They provide no
publisher signature. No model, corpus, environment or checkpoint belongs in Git.
