# StudyPC synthetic model pack qualification, 29 December 2026

PC in use. Training and qualification only, no timing claim.
Base commit `2aabd609fec1310cdcc5c96ef9829025c93110ea`. Windows, AMD Radeon RX 9070 XT
16 GB, driver 32.0.33002.161, DirectML adapter 0. See [results](results.json) for
the environment, input digests, training curves, held-out counts and pack hashes.

**Do not release either pack.** This is an original synthetic smoke test. Research
revision `fafabc734eb831b8686176a282d3b322b38969aa` gives no import approval for
Tier A. No external circuit files, manufacturer data, private examples or item 134
boards entered this run. No manifest row changed. Neither the synthetic holdout
nor the offline pack checks establish the human-only sealed result needed for release.

## Tier 2

On 1,024 original 10 by 10 obstruction maps, four possible terminal positions per
map, a 7–24–3 network learned unit-cost BFS labels for reachability, no detour
and short connections. The sum of the three scores ranks candidate placements
or moves. The top-k check accepts any shortest path tie. This is a single-layer
proxy without copper widths or design rules. No router output changed.

The RX trained all layers. Mean squared error fell from 0.25672 to 0.09445.
On 256 new 12 by 12 maps the CPU Brier scores were 0.0850, 0.1303 and 0.0665.
AUC was 0.9281, 0.8989 and 0.9737. Top one found a shortest choice on 212/256
maps and top two on 241/256. CPU and DirectML agreed on the full order for all
256. The maximum absolute score difference was 1.79e-7. Both profiled nodes
ran on DirectML with CPU fallback disabled. Repeating training produced identical
ONNX bytes. Intermediate reduction results can differ in their last digits.

## Tier 3

Item 633 generated ideal examples and checked each with an independent derivation.
We used 72 training and 16 validation prompts. Six disjoint synthetic families
provided 48 one-use test prompts. The task gives the calculated value and asks
whether it meets the stated limits. It tests binary judgement only. It does not
test solving circuits or free-form engineering advice.

Qwen2.5-1.5B-Instruct was frozen on CPU. We cached the last answer-position
input of layer 27's down projection and the residual before final normalization.
A rank-8 LoRA update at that projection changes only the remaining normalization
and output logits at that position. DirectML trained 83,968 parameters using
the two answer logits. The base weight digest matched before and after.
This hybrid run fit. Full GPU training, 4B, quantization and Vulkan were not tested.

At step 100 train loss fell from 0.67383 to 0.66752 and validation loss from
0.69937 to 0.66990. A fresh CPU process reproduced 88/88 decisions with a
maximum logit difference of 1.34e-5. PEFT also loaded the saved adapter and
reproduced the four rounded pack vectors through the full model.

The base scored 27/48 and the adapter 29/48. Impedance and dropout each gained
one answer. Four families tied. No previously correct answer was lost. Item 634's
paired scoring function returned **inconclusive gain** (one-sided p = 1/4).
The synthetic set is retired. We did not run the full approval ledger, retrieval
and previous-model controls, board checks, or electrical and release review.

## Repeat offline

Use Python 3.11 in a fresh external environment. Install the package versions
in the results plus huggingface-hub 0.36.2. Fetch the item 633 and 634 commits
named in [train.py](train.py). Their Python modules are read with git show.
Set HR_AI_HOME to an empty folder outside the checkout. Put TEMP, TMP, HF_HOME
and all caches under it. Set HF_HUB_OFFLINE and TRANSFORMERS_OFFLINE to 1.
Prestage the pinned Apache-2.0 Qwen base in its base subdirectory. Use LICENSE,
config.json, generation_config.json, merges.txt, model.safetensors, tokenizer.json,
tokenizer_config.json and vocab.json at revision
`989aa7980e4cf806f80c7fef2b1adb7bc71aa306`. Check the base and tokenizer
hashes in the results before loading. Use the same adapter order and driver.

Run `python train.py` with each stage in order, each in its own process.
Use a fresh synthetic test set for any new model decision.

1. `dataset` generates the three local splits.
2. `tier2` trains and compares ONNX providers. Repeat once for the byte check.
3. `tier3` saves the lowest validation loss checkpoint.
4. `replay3` compares CPU results and scores the frozen synthetic test.
5. `packs` writes the two local archives under model-packs and results.json
   under HR_AI_HOME. It checks each digest, rejects a changed byte, stages
   inactive, replays on CPU, switches in an isolated store and rolls back to off.

## Pack contract

The pack CLI takes a build metadata JSON, a dedicated public directory and an
output path for `create`. The build-only public_sha256 map must match every
reviewed payload and notice. The archive replaces it with sizes and digests.
The generated metadata2.json and metadata3.json are local examples. Never give
the builder private inputs. Only an independent review can classify the bytes.
For `verify`, supply the base digest, independently obtained archive digest
and pack path. `stage` takes the same arguments plus the store directory.
`activate` takes base digest, pack digest, store and trusted offline executable.
`rollback` omits the pack digest. The library also accepts a replay callback.
The Tier 2 parent is the canonical feature schema. Tier 3 requires the exact
base and tokenizer. The host must check permissions and qualify the combined
layers before using a private delta. The store only resolves compatible paths.

These unsigned local candidates are separate from all nine core archives.
Before distribution require an independent publisher signature, revocation
and grant checks, real board validation, and fresh human-only sealed evidence.
