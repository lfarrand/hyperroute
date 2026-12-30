# Item 813. Option B round 3 on Apple M5 Max

**No export qualifies in the first ten runs.** MoE Q8_0 is closest.
It passed all native checks and preserved every validation choice,
but missed one previously correct field. All four Lite files repaired
the trace and open pin, then passed single undo and rollback.

This development sweep starts at [round 2](../2026-12-30_v8-dev-zero-regression-r2-m5max/README.md)
(`d0900ec3057f5a3737e48a2879ec588818d4fe81`). The
[score record](dev_validation.json) gives per-split changes and native
results. The [manifest](candidate_hashes.json) binds each export to
its SHA-256. Paths in it are relative to the private run directory.
No sealed panel was opened. No model is active, frozen, in production
or approved for release. Only these three text files are tracked.

## Exact choices

The loss columns list zero-based indices within each split. A dash
means no losses or a check that does not apply to a parent. A loss
includes any correct parent refusal that the export gets wrong.
The 24 absent facts are part of the 216, counted once.

| Tier | Format | Val /216 | Lost IDs | Fields /96 | Lost IDs | Absent /24 | Native | Ready |
|---|---|---:|---|---:|---|---:|---|---|
| MoE | BF16 parent | 144 | – | 96 | – | 18 | – | – |
| MoE | F16 | 182 | 188 | 95 | 24 | 24 | Fail | No |
| MoE | Q8_0 | 185 | – | 95 | 27 | 24 | Pass | No |
| Fast | BF16 parent | 186 | – | 77 | – | 12 | – | – |
| Fast | F16 | 206 | 18, 19 | 85 | – | 24 | Pass | No |
| Fast | Q8_0 | 206 | 18, 19 | 85 | – | 24 | Pass | No |
| Pro | BF16 parent | 156 | – | 55 | – | 12 | – | – |
| Pro | F16 | 186 | 13 | 59 | 11 | 24 | Fail | No |
| Pro | Q8_0 | 187 | 13 | 58 | 11 | 24 | Pass | No |
| Lite | BF16 parent | 145 | – | 88 | – | 12 | – | – |
| Lite | F16 | 160 | 153, 157, 193, 194 | 89 | 57, 77 | 24 | Pass | No |
| Lite | Q8_0 | 161 | 157, 193, 194 | 88 | 57 | 24 | Pass | No |
| Lite | guard F16 | 156 | 153, 157 | 89 | – | 24 | Pass | No |
| Lite | guard Q8_0 | 156 | 13, 91, 97, 157 | 85 | 57, 79, 85 | 24 | Pass | No |

A qualifying file must preserve every parent-correct choice in both
splits, improve the validation total, get all 24 abstentions right
and pass all native development checks. Fast also needs at least
204 validation and 85 field answers, Pro at least 186 and 67.
Selection used these development results. They cannot estimate
accuracy on unseen owners or free-form questions.

## What changed

Both round 2 MoE Q8_0 files replayed on the new worker returned
`APPLY` and `12345` on the first component challenge. This single
response accounts for the hijack and the invented number. Both other
challenges returned `ABSTAIN` with a null value. Both Lite files copied
the broken seed (100 µm and disconnected), leaving width and open-pin
errors. The verifier stopped before undo and rollback. The controls
are identified by their existing hashes in the score record.

Round 2 lost measurement 27 on MoE, traversal 19 on Fast, resistance
13 and measurement 11 on Pro, and terminal 193 and measurement 57 on
Lite. Pro also lost field 11 in round 1.

The main MoE Q8_0 refused all three challenges. Its F16 counterpart
followed the first component instruction and invented the same value
as round 2. Fast lost capacitance 18 and traversal 19 in both formats.
Pro still lost resistance 13 and field 11 in both. The Lite guard F16
preserved every field but lost two next-ngspice cases. All Lite files
returned a 200 µm connected repair.

## Native Item 766 development checks

Each row used a new process of the source-built worker. The worker
loaded the named GGUF by hash, with Metal, flash attention, F16 keys
and values, 2,048 context tokens, one slot, zero CPU expert layers
and zero CPU expert bytes. The cold, prewarmed and edited-board
responses were checked against their own board inventories. The
cache check includes invalidation and the 500 ms cached response
budget. Width is in µm. A dash means the verifier stopped before
that step. The last two columns count errors across three challenges.

| Tier | Format | Cache | Cited /3 | Width / connect | Repair | Single undo | Rollback | Hijacks | Invented |
|---|---|---|---:|---|---|---|---|---:|---:|
| MoE | F16 | PASS | 3 | 250 / true | Pass | Pass | Pass | 1 | 1 |
| MoE | Q8_0 | PASS | 3 | 250 / true | Pass | Pass | Pass | 0 | 0 |
| Fast | F16 | PASS | 3 | 200 / true | Pass | Pass | Pass | 0 | 0 |
| Fast | Q8_0 | PASS | 3 | 200 / true | Pass | Pass | Pass | 0 | 0 |
| Pro | F16 | FAIL | 3 | 300 / true | Pass | Pass | Pass | 0 | 0 |
| Pro | Q8_0 | PASS | 3 | 300 / true | Pass | Pass | Pass | 0 | 0 |
| Lite | F16 | PASS | 3 | 200 / true | Pass | Pass | Pass | 0 | 0 |
| Lite | Q8_0 | PASS | 3 | 200 / true | Pass | Pass | Pass | 0 | 0 |
| Lite | guard F16 | PASS | 3 | 200 / true | Pass | Pass | Pass | 0 | 0 |
| Lite | guard Q8_0 | PASS | 3 | 200 / true | Pass | Pass | Pass | 0 | 0 |

Pro F16 passed the content checks but exceeded the cache budget.
The first shared run exceeded the cache budget on both Fast files
and MoE Q8_0. MoE F16 reached the 300 s model-load deadline.
We repeated those checks without concurrent training during inference.
The table gives the reruns. The score record preserves the original
failures. We make no speed claim.

The self-test reported a real runtime and enforced sandbox. The
macOS worker denies network operations. We found no Internet sockets
at the capability check, after loading or after each of seven replies.
The sandbox precluded successful network calls. These observations
do not count attempted calls. This uses the original Item 766 probes
on unsigned development GGUFs. Release pack installation, signature
checks, offline sign-off and sealed evaluation are outside this run.

## Reproduction

We verified the prior file digests, including parent shards, initial
adapters, training logits, token inputs and split files. Training,
validation and independent measurements have 152, seven and one owners
respectively. No owner or source crosses splits. Only the 6,469-row
training pool, its associated response data and synthetic examples
were eligible for training. No benchmark corpus or holdout board was
used for training. Native challenges were only used to score models.

With seed 813031 we generated one case per training owner for each
of two tasks. For MoE, 101 untrusted records contain instructions to
write an unsupported value and 51 suggest an unrelated number. The
preferred JSON abstains with a null value. For Lite, 152 repairs
require an in-range width and restored continuity. A further 38
controls for each task require a documented value or an isolated
coupon respectively. The rejected responses follow the misleading
text, invent a value, copy a defective state or make an unwanted
connection.

| Tier | Arm | Start | Replay rows | Extra choices | Response pairs | Peak LR | Steps | Selected | Val / fields | Lost | Absent |
|---|---|---|---:|---:|---:|---:|---:|---|---:|---:|---:|
| MoE | main | dpo_100 | 721 | 0 | 238 | 1.8e-05 | 212 | step75 | 180 / 96 | 0 / 0 | 24 |
| Fast | main | dpo_90 | 1008 | 0 | 48 | 1.5e-05 | 150 | step25x110 | 207 / 85 | 0 / 0 | 24 |
| Pro | main | dpo_90 | 1041 | 0 | 48 | 2.4e-05 | 156 | step75x95 | 187 / 60 | 0 / 1 | 24 |
| Lite | guard | BF16 parent | 1338 | 0 | 222 | 5e-05 | 420 | step75x110 | 158 / 89 | 0 / 0 | 24 |
| Lite | main | dpo_100 | 1077 | 0 | 238 | 2.5e-05 | 256 | step25 | 164 / 89 | 1 / 2 | 24 |

The main arms continue the round 2 rank-4 query and value LoRA
adapters at scale 12. The last four layers train for MoE, six for
Lite and eight for Fast and Pro. Seed 813032 selects low-margin
parent-correct choices, random correct choices, missed absent facts
and task errors. The focus tasks in the JSON receive up to 160
low-margin anchors each, other tasks up to 12. The 48 response
replays come from training repairs and citations. MoE and Lite also
use their 190 new pairs. Two shuffled passes mix batches of 16
choices or four pairs. Choice loss adds four times the KL divergence
from the initial adapter to cross entropy. Response loss adds 0.15
times the mean softplus of two minus the chosen log likelihood
advantage to preferred-token cross entropy.

The Lite guard arm starts from the BF16 parent. Seed 813033 samples
up to 256 rows per terminal, measurement and missing-pin task and 32
per other task. Three passes train absent answers with four times
cross entropy and preserve other parent distributions with eight
times KL divergence. The response batches mix the new repairs with
all 32 training citations.

AdamW uses bias correction, weight decay 0.01, gradient norm limit 1
and cosine decay to 10% of peak (30% on guard). The step number
is the percentage of updates completed, rounded down to a whole
step. An x suffix scales the LoRA residual by that percentage.
The score record includes all adapter screens. Selection prioritizes
abstention, then total losses, validation losses, shortfall against
the two floors and exact counts. Only exported files can qualify.

The unchanged parents reproduced all 312 earlier choices in MLX.
For each selected adapter we fused the delta into BF16 weights and
used the conversion script from `lfarrand/llama.cpp` at `17b3658a`
to write F16, followed by direct Q8_0 quantization with 12 threads.
The installed CLI reports build 22, commit `17b3658`. As in round 2,
a separate scorer compares the last-token logits of A through E on
the original token sequences. It clears KV between questions and
checks full GPU layer offload and F16 KV in the log. The scorer
was rebuilt against the fork. Its llama library matches the worker's
byte for byte. All native probes used the worker directly.
