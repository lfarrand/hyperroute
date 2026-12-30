# Item 779. Private v7 qualification on Apple M5 Max

**Release on hold.** This is the 30 December 2026 private run from `9f973897`. No model is active.

**Item 634 rejected all eight dense exports.** Fast MLX 8-bit lost
one previously correct measurement field. Pro Q4_K_M lost one pad
traversal. Every other export lost at least two answers. The base-only
MoE placement test lost four known answers with one expert layer on CPU.

The joint panel used 16 owners and 281 questions, including 250 known facts. All 16 reserved owners are retired. The tables count known answers after verification, raw guesses on missing facts, explicit refusals on known facts, and complete two-step ngspice chains. A raw guess earns no credit.

## Single sealed decision

All comparisons use the same 281 sealed cases. Losses in the table are
sealed only. Fast Q4_K_M also lost three validation answers. The other
seven dense exports lost none on validation. The exact p values describe
owner-level gains independently of the gate. Item 634 stops on the first
lost correct answer, even if the owner has a net gain.

| Tier | Runtime | Known | Gains / losses | Owner wins / losses / ties | Exact p | Guesses | Over-refusals | Unsupported | ngspice | Item 634 |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| Fast | base | 209/250 | – | – | – | 13/31 | 4 | 0 | 3/11 | control |
| Fast | MLX 8-bit | 246/250 | 38 / 1 | 11 / 1 / 4 | 13/4096 | 0/31 | 2 | 0 | 11/11 | rejected |
| Fast | Q8_0 | 243/250 | 39 / 5 | 11 / 1 / 4 | 13/4096 | 0/31 | 4 | 0 | 11/11 | rejected |
| Fast | Q6_K | 244/250 | 38 / 3 | 11 / 1 / 4 | 13/4096 | 0/31 | 3 | 0 | 11/11 | rejected |
| Fast | Q4_K_M | 233/250 | 40 / 16 | 11 / 2 / 3 | 23/2048 | 0/31 | 11 | 0 | 9/11 | rejected |
| Pro | base | 209/250 | – | – | – | 15/31 | 0 | 0 | 2/11 | control |
| Pro | MLX 8-bit | 240/250 | 33 / 2 | 11 / 0 / 5 | 1/2048 | 2/31 | 0 | 0 | 9/11 | rejected |
| Pro | Q8_0 | 240/250 | 33 / 2 | 11 / 0 / 5 | 1/2048 | 1/31 | 0 | 0 | 9/11 | rejected |
| Pro | Q6_K | 238/250 | 31 / 2 | 11 / 0 / 5 | 1/2048 | 3/31 | 0 | 0 | 9/11 | rejected |
| Pro | Q4_K_M | 241/250 | 33 / 1 | 11 / 0 / 5 | 1/2048 | 2/31 | 0 | 0 | 8/11 | rejected |
| MoE | Metal Q4_K_M | 185/250 | – | – | – | 7/31 | 43 | 0 | 1/11 | control |
| MoE | 1 CPU expert layer | 181/250 | 0 / 4 | 0 / 3 / 13 | 1 | 6/31 | 47 | 0 | 0/11 | placement failed |

The MoE rows compare the same Qwen3-30B-A3B Q4_K_M with FP16 KV. Raw agreement was 273/281 on the sealed panel and 204/216 on validation. The CPU arm also lost seven validation answers. The score-only comparison cannot approve the weights.

## SPICE terminals and measurement fields

| Tier | Export | Validation raw | Sealed terminal | Sealed field | Terminal / field losses | Raw agreement with MLX 8-bit |
|---|---|---:|---:|---:|---:|---:|
| Fast | base | 186/216 | 24/24 | 24/24 | 0 / 0 | – |
| Fast | MLX 8-bit | 216/216 | 24/24 | 23/24 | 0 / 1 | – |
| Fast | Q8_0 | 216/216 | 24/24 | 21/24 | 0 / 3 | 276/281 |
| Fast | Q6_K | 216/216 | 24/24 | 22/24 | 0 / 2 | 279/281 |
| Fast | Q4_K_M | 211/216 | 24/24 | 16/24 | 0 / 8 | 264/281 |
| Pro | base | 156/216 | 24/24 | 23/24 | 0 / 0 | – |
| Pro | MLX 8-bit | 207/216 | 24/24 | 23/24 | 0 / 0 | – |
| Pro | Q8_0 | 207/216 | 24/24 | 23/24 | 0 / 0 | 280/281 |
| Pro | Q6_K | 206/216 | 24/24 | 23/24 | 0 / 0 | 276/281 |
| Pro | Q4_K_M | 207/216 | 24/24 | 23/24 | 0 / 0 | 276/281 |

The larger calibration changed Fast Q4_K_M validation accuracy from 208/216 to 211/216. Losses fell from five to three and over-refusals from two to one. Pro went from 206/216 to 207/216 and removed its single loss. Both selected the 128-chunk matrix.

## Metal development panel

TTFT is in milliseconds, prefill and decode in tokens per second, and peak memory in MiB. The table shows medians of three runs, maximum memory and minimum accuracy across those runs. Losses count distinct facts or refusals lost against the FP16 Metal control. The JSON includes ranges, spread and raw agreement.

| Tier | KV | CPU layers | Cold TTFT | Cached TTFT | Prefill | Decode | Peak Metal | Peak RSS | Correct | Losses | FP16 agreement |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Fast | FP16 | 0 | 45.27 | 9.75 | 2172.3 | 98.40 | 4684 | 4534 | 22/24 | 0 | 24/24 |
| Fast | Q8_0 | 0 | 46.48 | 10.22 | 2120.0 | 86.82 | 4552 | 4402 | 22/24 | 0 | 24/24 |
| Fast | Q4_0 | 0 | 46.33 | 10.36 | 2117.0 | 87.22 | 4480 | 4331 | 23/24 | 0 | 23/24 |
| Pro | FP16 | 0 | 69.25 | 15.82 | 1391.3 | 59.95 | 8290 | 8759 | 21/24 | 0 | 24/24 |
| Pro | Q8_0 | 0 | 71.40 | 16.66 | 1373.6 | 56.37 | 8158 | 8628 | 21/24 | 0 | 24/24 |
| Pro | Q4_0 | 0 | 71.43 | 16.77 | 1354.6 | 56.54 | 8086 | 8557 | 18/24 | 3 | 20/24 |
| MoE | FP16 | 0 | 69.36 | 6.42 | 1430.8 | 122.28 | 18032 | 18061 | 19/24 | 0 | 24/24 |
| MoE | Q8_0 | 0 | 70.69 | 7.89 | 1399.6 | 110.51 | 17946 | 17977 | 20/24 | 0 | 23/24 |
| MoE | Q4_0 | 0 | 70.86 | 8.91 | 1391.5 | 103.93 | 17898 | 17929 | 16/24 | 3 | 19/24 |
| MoE | FP16 | 1 | 86.00 | 6.96 | 1153.3 | 112.72 | 17659 | 18468 | 20/24 | 0 | 23/24 |
| MoE | Q8_0 | 1 | 86.92 | 7.75 | 1132.8 | 99.68 | 17573 | 18383 | 20/24 | 0 | 22/24 |
| MoE | Q4_0 | 1 | 89.35 | 8.55 | 1120.8 | 99.72 | 17525 | 18336 | 19/24 | 1 | 21/24 |

Fast and Pro use Q8_0 GGUF weights in this table. The MoE uses Q4_K_M.

The host was on AC power with low power mode off and caffeinate active. A concurrent system test was visible before Fast even though the environment tool classified the slot as exclusive. Every row is treated as in use.

## Native worker checks

- Fast. Cold and cached TTFT were 399.31 and 183.85 ms, with 51.79 tokens/s. All five checks after setup passed.
- Pro. Cold and cached TTFT were 584.26 and 317.21 ms, with 38.81 tokens/s. Citation and repair checks failed. Cache, abstention and isolation passed.
- MoE. Cold and cached TTFT were 248.81 and 127.95 ms, with 63.83 tokens/s. All five checks after setup passed.

These Item 766 samples use a board prefix and grammar-constrained JSON. Item 770 measures a resident model on a different prompt and decode workload. Cold setup remains incomplete for all three tiers because the private GGUFs have no approved signed pack.

Both private dense adapter packs passed offline double replay, wrong-parent rejection, archive and per-file tamper rejection, wrong-output rejection and isolated rollback to empty. All four dense exports also replayed twice on validation. The MoE is an unchanged downloaded GGUF, verified by publisher digest.

## What the scores cover

The model sees an excerpt and chooses one of four values or UNKNOWN.
The same verifier checks every model choice against source fields before
attaching a citation. It withholds a wrong choice. A missing answer, a
wrong answer and an explicit refusal are counted separately. Unsupported
displays count only what passed the guard. Raw exact accuracy counts a guess on a missing fact as an error.

The v6 losses motivated two changes. The training set now includes terminal
and raw sweep lookups. The host labels **every** supplied terminal and field
by position, before either base or adapter sees it. The labels depend only
on the excerpt. They never depend on the requested index or correct option.
This tests the model and formatter together. A new test population and
different formatting preclude a direct score comparison with v6.

For a two-step call the first answer must fetch the named board fact.
The host verifies that fact and checks the second choice of tool, resistance
and current. A failed lookup gets no chain credit. The isolated second step
is still scored. Accepted loads run in ngspice on generated ideal circuits.
No upstream deck or script runs. These constrained decisions do not establish
free-form circuit repair or board routing quality.

## Corpus and split

[The manifest](corpus_manifest.json) records 154 training owner groups.
Circuit and measurement facts came from 89. The other 65 supplied audit
metadata only, for licence lookup and abstention on absent approval records.
There were seven validation owners and 16 reserved Round 4 test owners.
The developer panel for Metal also includes four independent generated
load rows. No benchmark boards entered training, calibration or evaluation.
The exclusion checks read the repository's board hash lists.

The Round 4 manifests contain 58 and 26 permissive entries, with 76 distinct
owner strings across the original entries. Five URLs overlap. Two deposits
have different owner labels across audits. Taking the first label per URL
gives 74 labels for 79 URLs. Each duplicate has one scope using the stricter
audit. No hold or exclusion row from Round 4 was admitted. No images,
NIST figures, datasheets, external device models, vendor libraries, firmware
or software from the OVC driver subtree were used. PC104 is pinned to
`e074bc1ffe`. The nfs25 projection contains no footprint data.

All eleven named Group A overrides supplied board net names. The projection
discards footprint and symbol blocks, vendor notices in component assets,
models and graphics. Dual terms remain recorded for the PSU and Sensything.
The rover scope is KiCad, Pionix is Yeti and ACCURATE2 is PCB only.
Vinyl ADC has seven boards and eight KiCad connectivity exports. The latter
are not SPICE decks. We used board net changes, with no commercial rights
inferred from its README. Resolve the personal and educational qualification
before considering distribution.

The zams intake found 399 files with the selected SPICE extensions. Circuit
examples also came from the DIAMOND root deck and 39 hash-checked additional
decks across eight owners. The transient solver supplied only its two public
example decks and matching CSVs. The overlapping audit excludes development
duplicates, hidden tests, oracles and benchmark answers. EE628 terminals
are validation only. The MOS book netlists share that owner and are
development only. The multi-board comparisons use presence or absence of
net names in two snapshots, without assuming which revision fixed a fault.
The atostat and ESPHome examples include declarations and board net lists.

We checked older owner inventories, pinned input hashes and held-out board
fingerprints. These checks cannot identify every uncredited derivative,
alias or exposure during Qwen pretraining. The test owners are retired after
one joint decision. No test feedback selects a checkpoint, format or cache.

## Training and decision

Both dense tiers use BF16 Qwen3 and rank 8 LoRA, scale 12, Q and V projections
in the final eight layers, seed 779625, batch size eight and gradient clipping
at 1. The initial SFT used two passes over 5,291 rows at 0.00005. The initial
preference sweep used 1,024 pairs at 0.000004. Refinement starts from the
selected initial SFT, with explicit field labels, 1,372 additional training
rows at 0.00001 and up to 384 repeated rows. The refinement DPO sweep used
a frozen SFT reference, beta 0.15, cross-entropy weight 0.2 and 384 pairs at
0.000002. Fast started refinement at initial step 1,324 and selected
refinement step 196 and DPO step 40. Pro rescored 15 initial checkpoints
with field labels, chose step 1,024 and refined for 212 steps. That left
one validation regression. A further two passes over 1,280 training rows
at 0.00002 focused on pad traversal and tool selection. Pro used the final
320th update and all 32 DPO updates on 256 pairs at 0.000002.
Selection uses development data only. The validation scores reflect
repeated checkpoint selection.

We fused each selected adapter and exported MLX 8-bit and F16 GGUF. The first
192 shuffled initial training examples supplied 32 calibration chunks for
llama.cpp. We supplied that matrix to llama-quantize for Q8_0, Q6_K and Q4_K_M.
MLX uses groups of 64 for Fast and 32 for Pro. We also tried 128 chunks from a shuffled set of 768 training
prompts with the chat template for Q4_K_M. We ranked the two calibrations
by validation losses plus over-refusals, then correct known answers, then
guesses. The private pack hashes for imatrix.gguf describe the initial
matrix. The calibration trial hashes identify the alternate matrix and
selected Q4_K_M. A separate Fast diagnostic used Q6_K attention, embedding
and output tensors. It scored 211/216 with three losses and no over-refusals.
We kept the standard Q4_K_M recipe for qualification. All dense exports use the same chat template and allowed token IDs.

Item 634 compares each frozen runtime to its unchanged BF16 base. Retrieval
is disabled. With no active model, current and retrieval controls use the
same answers as base. A single lost correct answer or citation on validation
or test fails the gate. The one-sided exact sign test uses owner groups,
drops ties and requires p ≤ 0.05 with at least five groups. We also check
unnecessary refusals, unsupported displays and exact runtime agreement.
The gate covers each adapter under pinned runtime hashes. Its 512 MiB limit
does not certify a standalone GGUF. The MoE comparison uses the same paired
scorer for a change in expert placement only. There is no MoE adapter,
promotion journal or standalone weight qualification.

## Live hardware measurements

The [results](results.json) include the native Item 766 checks and Item 770
driver measurements. The private GGUFs cannot satisfy the signed, approved
pack prerequisite. We ran the native sandbox, self-test, latency, citation,
repair and abstention checks directly. No approval flag was changed. Item
776 still needs signed pack and runtime evidence, matching qualification
hashes and a complete native report. The development metrics above cannot
substitute for those release inputs.

We used a 2,048-token context with Flash Attention, full Metal layer offload
and either zero or one initial MoE layer's expert tensors placed on CPU.
The local driver applies the llama.cpp tensor overrides for `--n-cpu-moe`
and checks CPU placement in the runtime log. One warm-up round was discarded.
The next three rounds run in forward, reverse and forward order.
Each process primes the kernels before measuring. Cold TTFT uses an empty
KV cache with the model resident. Prefill divides prompt tokens by time to
first choice. Cached TTFT reuses all but the final prompt token. Decode uses
12 greedy full-vocabulary steps. Accuracy uses the same 24 development
questions for all cache modes. Metal allocation and process peak RSS share
unified memory and must not be added. This is an in-use hardware screen.
No exclusive speed comparison or deployment recommendation follows.

The Item 770 table uses the minimum agreement with the all-Metal FP16
control across three rounds. The loss column counts a control success
that became a failure at least once. A corrected answer can break exact
agreement without adding a loss. All 36 measured cache probes produced the
same first choice before and after prefix reuse. Pro and all-Metal MoE
each lost two facts and one correct refusal at Q4_0. With one MoE expert
layer on CPU, Q4_0 lost one fact. Q8_0 lost no control successes. The
driver scored token choices without displaying answers. Its unsupported
display counter is zero by construction. The native worker independently
tested actual citations on three board prompts.

The measurement rows use the Item 776 field names. The release check
also needs per-case parity on the qualified population. The development
panel and null pack, runtime archive and release evidence hashes leave
that check open. Timings are local observations, with no ranking or
cross-machine comparison.

## What needs to change

Fast preserved every SPICE terminal answer. It still lost measurement
fields in every export. Pro preserved every terminal and every previously
correct measurement field. All Pro exports lost a traversal, and all
except Q4_K_M lost one capacitance answer. The first three Fast exports
completed all 11 ngspice chains. A two-step success cannot offset a lost
answer elsewhere under Item 634.

Before another qualification, test exact field copying, pad traversal,
capacitance units and refusal behaviour on independent development owners
across every quantization. Exercise the native grammar separately. Pro
returned three syntactically valid citations with zero resolved sources
and left both the width and open-pin errors. Require a fresh sealed
population, complete signed-pack checks and matching Item 776 evidence
before any promotion. Never tune on or reopen the retired panel.
