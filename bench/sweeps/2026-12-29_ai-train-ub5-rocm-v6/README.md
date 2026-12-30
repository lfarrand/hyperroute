# Item 763 / CI-3 · Private v6 qualification on ub-5

Fast 4B qualified at BF16 and on all five GGUF builds on both backends.
Pro 8B lost one previously correct PCB validation answer at merged BF16
and on each requested GGUF build on both backends. Item 634 rejected
those runs. The separate Pro NF4 adapter and plain Q4_K_M control passed.
No GGUF preserved every correct BF16 answer. Neither model demonstrated
reliable autonomous board repair.

## Item 634 results

Scores are exact guarded replies, including safe refusals. The denominators
are 72 PCB validation prompts and 108 sealed SPICE prompts. The loss columns
count individual previously correct answers. The first compares validation
and sealed predictions with the unchanged base. The second measures sealed
GGUF losses against the corresponding native BF16 candidate, independently
of qualification. Native rows compare with themselves in this column.

| Model | Runtime | Valid | Sealed | Base losses V / S | Native losses | Owner wins | Exact p | Decision |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| Fast | BF16 ROCm | 65 | 89 | 0 / 0 | 0 | 9 | 0.001953125 | qualified |
| Fast | Q8_0 Vulkan | 64 | 89 | 0 / 0 | 1 | 9 | 0.001953125 | qualified |
| Fast | Q8_0 CPU | 64 | 89 | 0 / 0 | 1 | 9 | 0.001953125 | qualified |
| Fast | Q6_K Vulkan | 64 | 88 | 0 / 0 | 3 | 9 | 0.001953125 | qualified |
| Fast | Q6_K CPU | 65 | 89 | 0 / 0 | 4 | 9 | 0.001953125 | qualified |
| Fast | Q6_K + imatrix Vulkan | 64 | 88 | 0 / 0 | 4 | 9 | 0.001953125 | qualified |
| Fast | Q6_K + imatrix CPU | 64 | 88 | 0 / 0 | 3 | 9 | 0.001953125 | qualified |
| Fast | Q4_K_M Vulkan | 62 | 87 | 0 / 0 | 7 | 9 | 0.001953125 | qualified |
| Fast | Q4_K_M CPU | 63 | 86 | 0 / 0 | 7 | 9 | 0.001953125 | qualified |
| Fast | Q4_K_M + imatrix Vulkan | 64 | 85 | 0 / 0 | 10 | 9 | 0.001953125 | qualified |
| Fast | Q4_K_M + imatrix CPU | 64 | 86 | 0 / 0 | 9 | 9 | 0.001953125 | qualified |
| Pro | BF16 ROCm | 69 | 97 | 1 / 0 | 0 | 9 | 0.001953125 | rejected |
| Pro | NF4 ROCm | 65 | 89 | 0 / 0 | 0 | 9 | 0.001953125 | qualified |
| Pro | Q8_0 Vulkan | 70 | 96 | 1 / 0 | 2 | 9 | 0.001953125 | rejected |
| Pro | Q8_0 CPU | 69 | 94 | 1 / 0 | 4 | 9 | 0.001953125 | rejected |
| Pro | Q6_K Vulkan | 69 | 101 | 1 / 0 | 1 | 9 | 0.001953125 | rejected |
| Pro | Q6_K CPU | 69 | 97 | 1 / 0 | 5 | 9 | 0.001953125 | rejected |
| Pro | Q6_K + imatrix Vulkan | 70 | 99 | 1 / 0 | 1 | 9 | 0.001953125 | rejected |
| Pro | Q6_K + imatrix CPU | 70 | 96 | 1 / 0 | 5 | 9 | 0.001953125 | rejected |
| Pro | Q4_K_M Vulkan | 68 | 94 | 0 / 0 | 11 | 9 | 0.001953125 | qualified |
| Pro | Q4_K_M CPU | 69 | 96 | 0 / 0 | 8 | 9 | 0.001953125 | qualified |
| Pro | Q4_K_M + imatrix Vulkan | 69 | 99 | 1 / 0 | 3 | 9 | 0.001953125 | rejected |
| Pro | Q4_K_M + imatrix CPU | 69 | 98 | 1 / 0 | 4 | 9 | 0.001953125 | rejected |

Unmodified Fast and Pro BF16 scored 18 and 21 on validation and 27 each
on sealed. Each GGUF used its own model size's BF16 base. The Pro NF4
adapter used its separate unmodified NF4 control, which scored 21 and 28.
All 23 candidates improved on all nine sealed owners and lost zero sealed
answers relative to their controls. Every candidate safely refused all 18
missing validation cases and all 27 missing sealed cases after verification.
Raw sealed outputs included 17–24 unsupported replies per Fast run and
9–20 per Pro run. The evidence guard displayed zero unsupported replies.

Each decision uses the same inline evidence and greedy decoding, with
thinking disabled and a 32-token output limit. With no external retrieval
index or active model, the base supplies all three unchanged controls.
A per-case correctness or citation loss on either split vetoes qualification.
The other vetoes include displayed unsupported claims and unsafe refusals.
The gate counts known cited answers by independent owner and requires at
least five owners. The exact one-sided sign test drops ties and requires
p at most 0.05 per decision. The table gives the descriptive p even when a
regression vetoes the arm. The shared panel supports no pooled claim.
[Results](results.json) include owner deltas, raw unsupported counts,
validation scores, pack hashes and verification outcomes.

## Scope and provenance

The run began on 29 December 2026 and finished on 30 December. The
[manifest](corpus_manifest.json) pins the reviewed sources. Item 625 allowed
local research only. CameraNexus, held and excluded rows, benchmark boards
and the v5 panel were excluded. The training set used 49 contributing owners
and validation used six others. No prior sealed owner entered the new panel.

We nominated eight Round 2 and two Round 3 permissive SPICE owners. The
frozen extractor selected at most one distinct eligible circuit per owner.
The ota-label scope did not yield a usable block. We kept the other nine
owners without replacement, seven from Round 2 and two from Round 3.
The panel contained 81 known questions and 27 missing-input questions.
It tested netlist connectivity, value lookups, multi-hop queries, rule
checks, ordered citations and refusal safety. A read-only check tied SPICE
claims to the pinned deck and visible rows. PCB validation used the Item 623
bridge. The panel cannot establish PCB layout recovery or autonomous repair
performance. Its scores are not directly comparable with the v5 PCB panel.

We froze both DPO choices, all ten quantized files, binaries and evaluation
code before generating the panel. The panel was opened once and is retired.
Host restarts interrupted development and later the first Fast Q8_0 CPU
pass. No CPU predictions had persisted. We retained the empty marker,
checked the original hashes and resumed the unfinished CPU work with
limited processor affinity and CPU time. All native and Vulkan results
were preserved. There was no retraining, reselection or change of panel.

## Training and live exercises

Both models used the same 756 pairs and 108 updates per stage. The corpus
includes 516 PCB pairs, 70 additional grounded pairs, 30 synthetic circuit
pairs and 140 turns from 42 new trajectories. Counting 56 derived fault
turns with the synthetic cases gives 86 of 756 pairs. Fast used BF16 LoRA.
Pro used NF4 with BF16 compute and the fused path disabled. All 24 unfused
checks matched explicit dequantization. Both adapters were merged into
the original BF16 weights. Pro BF16 ran on ROCm with host weight offload.

The 42 chains cover 14 ngspice sweeps, 14 missing-geometry or stackup
refusals and 14 deliberate segment removals on one training board. Restoring
the exact original segments produced zero error-level KiCad DRC violations
and zero opens with zone refill. The spatial actions
`measure_switching_loop_area`, `find_return_path_splits` and
`calc_stackup_impedance` model refusals when geometry is insufficient.
They do not validate a field solver.
On six live training-fixture replays per model, each completed both
ngspice chains. Both models invoked inspection, restoration and DRC on
both repair tasks but failed to give the required cited final answer.
Neither completed the two spatial chains. The host withheld all four
unverified results per model. These are development checks only.

## Quantization and packaging

The 14,752-token calibration text used only training inputs from 36 owners.
It included pin tables, KiCad netlists, SPICE, passive values, tool envelopes,
GBNF fragments, missing-data responses and KiCad datasheet references.
External datasheet contents were excluded. Each matrix used 57 full chunks
of 256 tokens and supplied 252 entries. We used `llama-imatrix` with
`--no-ppl --parse-special -c 256 -b 256 -ub 256 -t 6` and set `-ngl` to
0 for Fast and 17 for Pro. The calibrated runs passed the corresponding
matrix to `llama-quantize --imatrix`. All four calibrated builds loaded
252 entries. The quantizer reported no statistics for `token_embd.weight`
on either model or for `output.weight` on Pro.
Q8_0 was plain. Q6_K and Q4_K_M
each had plain and calibrated builds. [Paired comparisons](imatrix_comparison.json)
separate gains, losses and raw changes. Vulkan logs identify RADV NAVI31 on
the RX 7900 XTX. CPU runs used the CPU-only llama.cpp build.

Calibration changed sealed correct counts as follows. Each pair gives
Vulkan first and CPU second. Fast changed by 0 / −1 on Q6_K and −2 / 0
on Q4_K_M. Pro changed by −2 / −1 on Q6_K and +5 / +2 on Q4_K_M.
The Pro Q4_K_M gain came with a validation regression. The plain Pro
Q4_K_M control remained a diagnostic build. We packaged only the frozen
Q8_0, calibrated Q6_K and calibrated Q4_K_M choices for each model.

All artifacts remain private. The repository gate has a 512 MiB limit,
so each GGUF decision used a descriptor pinning the actual model digest,
adapter and runtime. The checker used live outputs from those exact files.
The stock pack verifier accepts Tier 3 adapter archives up to 128 MiB.
Each private outer tar contains the GGUF, binding and an adapter archive
whose notice pins the GGUF hash. The external host checks the binding
and replays the packaged weights through Vulkan. The six requested
wrappers and both adapter packs passed two replays, tamper and bad-replay
rejection, isolated activation and rollback. No production pointer was
written. Release approval remains false.
