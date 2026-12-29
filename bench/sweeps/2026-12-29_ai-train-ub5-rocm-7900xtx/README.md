# Local ROCm training on ub-5, 29 December 2026

**Keep both packs inactive.** The graph scorer improved synthetic board completion estimates.
The 4B preference update lost two correct choices overall against both base and SFT.
Item 634 rejected the synthetic test population. Neither pack has a release signature or approval.

## Scope and evidence

The checkout starts at `2aabd609fec1310cdcc5c96ef9829025c93110ea`. The research snapshot
`fafabc734eb831b8686176a282d3b322b38969aa` marks all 83 rows unapproved for circuit import.
The five requested Tier A entries supplied only 70 file names and object IDs for a read-only
review list. No signed file list or Item 625 training grants were available. No manufacturer
documents, external circuits, private designs or previous benchmark boards entered the models.
Both reserved board suites (17 and 20 boards) stayed closed. The audit read exclusion metadata only.
The two pinned Apache-2.0 checkpoints supplied model and tokenizer assets only.

The synthetic runs have separate, limited claims. They use Item 626 trace readers, the Item 627
geometry boundary and Item 633's original circuit verifier and loss oracle. The PEFT worker
implements a full transformer fit separately from Item 632's small reference head. No human
reviews were available for the Item 633 mixed experiment. The synthetic-only pilot cannot
satisfy its mixed-source cap or qualify a released model. No signed ledger was manufactured.

## Device and repeatability

Linux 7.0.0-56-generic, ROCm tools 7.1.1, PyTorch 2.12.1+rocm7.1, HIP 7.1.52802.
The RX 7900 XTX exposed 25,753,026,560 bytes. PyTorch returned a generic marketing name.
Its UUID matched the single filtered HSA GPU, an AMD Radeon RX 7900 XTX on bus 6 with
gfx1100. The integrated GPU was hidden. About 11.6 GB were free before the probe.
FP16 and BF16 forward scalars and all gradient elements repeated exactly at seed 1229626.
Training used deterministic algorithms. A second graph fit reproduced the entire ONNX file.
The two language fits were each run once. Device probes occasionally emitted a missing-file
diagnostic from the runtime. Device identity, arithmetic and model checks completed.

## Tier 2

The generator made two-layer original DSNs with paired pads, permutations, varying pitch and
a shared channel that can narrow on both layers. The local router ran one thread at 200 um
and four negotiation iterations with its default expansion settings. Every included trace
matched the board and session hashes, had zero router verifier violations and finished without
an early stop. These are router outcomes. No independent board refill or manufacturing
certification was performed.

The training, validation and test partitions contain 668, 222 and 335 distinct boards.
They use disjoint net counts (4, 6, 8, 10, 12, 14), (7, 11) and (5, 9, 13).
All share a layout generator, so this is size transfer within one design pattern.
The feature builder accepts only initial pins, height and gap. No previous pass exists at
dispatch, so the Item 631 completed-pass history is empty. Conflict counts are labels only.
A positive board has every connection routed. A positive net has at least 40 first-pass
conflict incidences. Incomplete frames are masked. No such frames occurred.

Three mean aggregation rounds use 64 channels and a 32-unit hidden score layer.
The fixed graph has a board node, 14 net slots, 28 pins, 28 parts and 14 channel tiles.
Edges connect board to nets, nets to pins and midpoint tiles, pins to parts and adjacent tiles.
Inputs and weights use increments of 1/512 at inference, intermediate activations and logits
1/128. Mask padded nets and resolve ties in ascending net order. The CPU and ONNX Runtime
matched exactly on every test logit and top-three list.

| Test metric | Fixed demand | Graph |
| --- | ---: | ---: |
| Completion Brier | 0.08342 | 0.04578 |
| Completion AUC | 0.96503 | 0.98244 |
| Congestion Brier, 3,027 nets | 0.24500 | 0.15652 |
| Congestion AUC | 0.66675 | 0.85224 |
| Worst net in top three, 317 nonconstant boards | 55.52% | 57.10% |
| Mean fraction of true top three recovered | 47.11% | 50.47% |

The fixed control clips a linear function of channel demand for completion and uses crossings,
detour and demand for congestion. Five-net completion AUC, nine-net top-three hits and
thirteen-net overlap fell below that control. See [results.json](results.json) for each size.
These results do not establish routing improvements on real boards.

## Tier 3

Each family belongs to one partition. All 120 pairs passed two calculations and a verdict
check. The 90 cases with native decks also passed the local SPICE check. Train on 72,
validate on 12 and score the 36 held-out pairs from six families once per model.
The score compares summed conditional log probabilities of two supplied answers including EOS.
Both alternatives contain the computed value. This measures preference for the right verdict,
not independent calculation, generation, citations or safe refusal.

Each base received 72 BF16 SFT steps and 72 DPO steps on query and value projections
with rank 8, alpha 16, batch one and FP32 adapter updates. DPO used beta 0.1 and cached
frozen SFT log probabilities for the same masked sequences. Learning rates were 0.0001 and
0.00001. The 4B mean losses were 1.27066 and 0.51786. Peak allocated memory reached
9,799,331,328 bytes. Full loss and pre-clip norm curves remain in the local training records.
SHA-256 inventories matched before and after each job and fresh offline replay.

| GPU correct | Base | SFT | DPO |
| --- | ---: | ---: | ---: |
| 1.5B validation / 12 | 6 | 10 | 10 |
| 4B validation / 12 | 8 | 9 | 9 |
| 1.5B synthetic test / 36 | 18 | 24 | 22 |
| 4B synthetic test / 36 | 21 | 21 | 19 |

After observing a validation tie, the larger validation mean margin selected DPO for inspection
before test scoring. The six test families are retired. The 4B DPO update lost 12 previously
correct base answers and five previously correct SFT answers. Item 634's partition check
returned `Synthetic holdout`. No release trial, promotion or rollback was attempted.

Fresh CPU and GPU workers agreed on 11, 12 and 12 of 12 validation rankings for the 4B
base, SFT and DPO. For 1.5B they agreed on 12, 10 and 12. BF16 scores differ across
devices. The maximum absolute 4B DPO log probability difference was 3.61577.
Reloading the packaged adapter on the GPU reproduced all its stored scores exactly.

## Reproduction and local packs

Use a fresh ub-5 campaign root, CPython 3.13, uv, curl, Git, CMake, Ninja and a C++ compiler.
Fetch the research and Item 626, 633 and 634 refs named below if absent. The setup script
pins their commit IDs. Run from the checkout root with normal Python assertions enabled.

```sh
git fetch origin t3/research-ai-training-circuits t3/item-626-ai-route-decision-trace \
  t3/item-633-ai-dpo-synthetic-circuits t3/item-634-ai-update-rollback
S=bench/sweeps/2026-12-29_ai-train-ub5-rocm-7900xtx
bash "$S/prepare.sh"
bash "$S/run.sh"
```

Preparation refuses to replace an existing campaign. To check the existing archives offline,
source `env.sh` from this directory while at the checkout root and run `python "$S/verify.py"`.
Each directory under `$HOME/hr-ai-training/ub5/model-packs` contains its same-named tar.gz,
a manifest, notices and test vectors. The 4B adapter requires the matching base separately.
The archive and manifest digests are recorded in [results.json](results.json).
