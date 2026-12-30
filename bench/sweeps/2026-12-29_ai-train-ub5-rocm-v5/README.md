# Local AI v5 on ub-5, 29 December 2026

Both guarded DPO arms qualified under Item 634. **No production activation.
`release_approved: false`.** Pro had the highest guarded DPO validation count
and was selected for the private GGUF comparison.

## Tier 3 results

| Arm | Validation /72 | Sealed /132 | Known cited /99 | Correct refusals /33 | Unsupported raw / displayed |
| --- | ---: | ---: | ---: | ---: | ---: |
| Fast 4B base | 18 | 34 | 1 | 33 | 131 / 0 |
| Fast 4B SFT | 64 | — | — | — | — |
| Fast 4B DPO | 62 | 109 | 76 | 33 | 22 / 0 |
| Pro 8B base | 21 | 33 | 0 | 33 | 132 / 0 |
| Pro 8B SFT | 67 | — | — | — | — |
| Pro 8B DPO | 66 | 115 | 82 | 33 | 16 / 0 |

Validation and sealed totals include correct refusals. The last three columns
cover the sealed panel. DPO trailed SFT on validation by two answers on Fast
and one on Pro. This sweep supports a gain over the base only.

| Item 634 candidate | Known gain | Known losses, validation / sealed | Owner wins / ties / losses | Exact one-sided p | Verdict |
| --- | ---: | ---: | ---: | ---: | --- |
| Qwen3-4B DPO | +75 | 0 / 0 | 11 / 0 / 0 | 1/2048 | qualified |
| Qwen3-8B DPO | +82 | 0 / 0 | 11 / 0 / 0 | 1/2048 | qualified |

The guards are essential. Both raw models emitted unsupported replies.
Neither sign test compares the two model sizes directly.

## Tier 2 routing subsets

| Sealed metric | Fixed | GNN |
| --- | ---: | ---: |
| Conflict AUC | 0.73819 | 0.90860 |
| Conflict Brier | 0.14831 | 0.09636 |
| Conflict precision@3 | 0.47665 | 0.70692 |
| Conflict hit@3 | 0.55556 | 0.82609 |
| Completion AUC | 0.50000 | 0.82711 |
| Completion Brier | 0.17614 | 0.11461 |
| Completion precision@3 | 0.77778 | 0.91358 |

The 352 sealed probes had 290 completions, 62 incompletions and 27 mixed
groups of eight. Of 3,256 net labels, 682 were positive. There were 207
rankable probes. Training used 1,408 real-board probes and 97 synthetic
channels. The 192 validation probes had 147 completions. Both independent
fits selected epoch 34. Their ONNX exports were byte-identical, SHA-256
`8a265bca4c8a33919425881d5192a508e6ea68515ae680e45276d7b466c49688`.
Maximum CPU versus ONNX logit difference was 0.0 with 100% top-three
agreement on both validation and sealed probes.

## Private GGUF replay

The original BF16 Pro base and DPO adapter were merged on CPU with explicit
device placement after automatic placement exhausted free VRAM and then
requested disk offload. The QLoRA reference used the NF4 base on ROCm.
The exported models quantize a BF16 merge, so changes include the base
representation, quantization and runtime. The same greedy token prompts ran
offline through llama.cpp Vulkan on the integrated Radeon 780M, with 37 of
37 layers on GPU for Q4_K_M and 30 of 37 for Q8_0. These are independent
parity checks against RX 7900 XTX PyTorch outputs, without tuning or a new
qualification decision.

| Pro export | Exact raw | Exact guarded | Guarded correct | Lost correct | Displayed unsupported |
| --- | ---: | ---: | ---: | ---: | ---: |
| Q4_K_M | 116/132 (87.88%) | 122/132 (92.42%) | 117/132 | 4 | 0 |
| Q8_0 | 124/132 (93.94%) | 127/132 (96.21%) | 118/132 | 1 | 0 |

Lost correct counts answers that the native guarded model got right and
the export missed. A higher overall count cannot cancel an individual loss.
The GGUF files remain research artifacts without Item 634 qualification.

## Private packs

Three archives passed two offline replays each, rejection of three separate
one-bit corruptions per archive, rejection of a bad replay, isolated
activation and rollback to empty via the repository pack API. The language
packs carry adapters and require their exact matching bases and Item 623.
They do not contain GGUF files. The ONNX pack uses one validation graph.
Each adapter pack uses 12 validation preference pairs. Archive and export
digests are in the aggregate measurements.

## Scope and controls

Private research on ub-5. Lee's Item 625 approval covered permissively licensed
inputs for local use on 29 December 2026. No weight release or production
activation was approved. Both Item 634 journals started with no active model.
The production pointer was never written.

The worktree starts at `035be480f85707aac9e57741910a5406f0a83a66`.
[Source pins and split](corpus_manifest.json) include manifest hashes and both
Round 3 research branch revisions. The Round 3 manifests are outside this base.
The audit preserves their historical approval fields. Separate local grants
implement the owner's later training approval. Distribution stays disabled.
This sweep contains the records and two verification helpers. Private inputs,
adapters, code, journals, model packs and tool logs stay under
`$HOME/hr-ai-training/ub5-v5/`.

We retained 26 training and six validation PCB owners from v4. All eight
retired v4 test owners were excluded. Fresh test owners came only from Round 3,
after excluding the prior owner inventory and reserved benchmark fingerprints.
All comparisons use 11 owners as the independent units. No benchmark board
entered the corpus. Screening used owner, revision, license, duplicate and
geometry metadata before prompt or probe generation.

Of 67 distinct owners, 50 contributed to training, six to validation and 11 to
the sealed panel. The pool contains one Round 1 owner, 32 Round 2 owners and
34 Round 3 owners. Tier 2 used 44 training PCB owners. Tier 3 used 43 of those
plus six additional owners. The Item 623 bridge withheld all nine known
development facts on the i2cjak board, so its entire language set was dropped.
The CameraNexus sensor board carried a CERN-OHL-S v2 notice that conflicts with
the permissive summary. It was excluded. TinyTapeout did not pass structural
screening. AWI i1 and i2 were treated as one owner. Only i2 contributed probes.
The better_erc inventory was restricted to scoped fixtures. A KiCad-exported
I2C fixture provided training facts.

## What was measured

Both language arms used the same 672 pairs in the same order, with rank 8,
alpha 16, query and value projections, 96 updates per stage, effective batch
seven, SFT rate 0.00012, DPO rate 0.000008 and beta 0.1. Each DPO reference
was the frozen SFT parent. Fast used BF16 LoRA. Pro used NF4 QLoRA with BF16
compute and gradient checkpointing. The RX 7900 XTX had 10.82 GiB free before
training. The existing GPU workload was left running.

The 516 board pairs cover pin and passive facts, isolation rules, citations,
tool traces and missing evidence. There are 86 independently checked synthetic
circuit pairs and 70 further grounded pairs. These include 20 multi-hop calls,
eight revision comparisons, 40 RF or chamber rows and two stackup refusals.
Tool traces are supervised text. Model text is never executed. The ngspice
gain targets were checked against the transfer function. The optical sensor
revision keeps the nominal 33 ms RC product while changing the loaded divider
gain. KiCad 10.0.9 with zone refill found three unconnected items on uSMU v10
and two on v10r1. Both retained 31 error-level DRC violations. No revision was
labelled a successful repair solely because it came later.

The panel tests PCB questions only. It does not establish RF, ECO or live tool
competence. All arms receive the same inline evidence, no external retrieval
and at most 32 greedy tokens with thinking disabled. Item 623 checks the
proposed claim, row labels and scoped board evidence before display. Failed
proofs become UNKNOWN. The raw unsupported count includes formatting and
citation failures. It is separate from displayed unsupported claims.

Each owner contributes nine known and three missing-evidence tasks. For each
tier the unchanged base supplies the base, identical-retrieval and current
controls because both the external index and active adapter are empty.
Validation includes SFT. Only the base and the prespecified DPO candidate
enter the joint sealed opening. The exact one-sided paired sign test drops
tied owners. A known-fact or citation loss on validation or test vetoes
qualification, as do an unsafe refusal or displayed unsupported claim.
The p threshold is 0.05 per Item 634 decision. The two tests share a panel.
There is no pooled claim or multiplicity adjustment.

Tier 2 uses 32 deterministic two-terminal subset probes per board, five to
14 nets each. A rectangular envelope and circular pad approximations preserve
placement while removing existing copper. The probes use 150 micrometre
clearance, 180 to 450 micrometre widths and one or three negotiation passes.
The model sees geometry and declared limits. First-pass conflicts and final
completion are labels. Conflict precision counts positive nets among the top
three on rankable probes. Hit rate asks whether the top three include a net
with maximum conflict count. Completion precision uses mixed consecutive groups
of eight probes within an owner. These are subset measurements with no live
routing advice or whole-board qualification.

The export policy chooses the qualified model with most guarded validation
answers, breaking ties in favor of Fast. Each GGUF replay uses the same input
token IDs and Item 623 bridge. The parity run cannot change a gate verdict.
The panel is retired after this campaign. All replay checks for model packs
use validation vectors and temporary stores.

[Aggregate measurements](results.json) can be checked locally with
`python3 verify.py` in this directory. The checker requires only the two JSON
records. It verifies counts, exact sign tests, split membership and recorded
artifact checks. It cannot rerun training or attest to private artifacts.

## Rejected development run

The first Pro validation produced gibberish after the first token. Before the
panel opened, [an isolated NF4 check](check_nf4.py) compared bitsandbytes
0.51.0 on gfx1100 to the same dequantized weights under BF16 linear algebra.
The default operation differed on 20 of 24 shapes, with a maximum absolute
difference of 5.96875. The unfused operation matched on all 24. The initial
Pro run was quarantined, including its SFT reference. The reported run
started over from the pinned original weights, with the process-local
`bitsandbytes.backends.cuda.ops._gemm_4bit_custom_max_m` set to zero before
loading for training, validation, qualification and pack replay. This is
specific to the tested versions. The pack requires the same runtime setting.
