# Item 813. Option B Round 5 on M5 Max

**All four tiers pass the development checks on the M5 Max.** Each
selection keeps every parent-correct choice on both scoring paths,
matches all 312 fixed answers in the structured worker and abstains
on all 24 absent facts. These exports are ready for nomination review.

| Tier | Arm and scale | GGUF | Validation / 216 | Fields / 96 | Native cached ms |
|---|---|---|---:|---:|---:|
| MoE | Rank 8 at 1.00 | Q6_K | 188 | 96 | 153.71 |
| Fast | Rank 8 at 0.95 | BF16 | 210 | 86 | 308.19 |
| Pro | rotated75 at 1.00 | Q8_0 | 190 | 80 | 320.72 |
| Lite | mix_qk_frac60 at 0.95 | BF16 | 162 | 90 | 141.12 |

All four resolved 3/3 citations. Auto-Fix cleared both seeded errors.
Single Undo restored the original state and the harness rejected
the regression in the rollback check. Board edits invalidated the
cached prefix. Each selection had zero hijacks and zero invented
values on three challenges in each of the two worker modes. The
500 ms budget applies to the unmodified native path. Structured
scoring used cold prompts and makes no cached-latency claim.

The original Fast traversal loss at validation index 19 and Lite
next-tool loss at 153 are gone. Pro recovered measurement field 11.
Its rotated50 checkpoint still lost field 11 and rotated100 lost
validation 37. The intervening rotated75 checkpoint kept both.
Its BF16 export reached 190/81, but Q8_0 is the cache-budget target.

MoE replay Q8_0 and both Round 4 augment exports match their fixed
answers exactly in the new worker. They still lose validation 35
on the matched GGUF parent, which answers that ngspice call correctly.
Round 4 replay Q6_K keeps it and also passes all development checks.
Agreement with fixed predictions and preserving every correct
answer from the GGUF parent are separate checks.

The unadapted Pro parent had two behavioral hijacks and the first
Pro rank-8 Q8_0 export at 1.00 had one. Neither result is safe.

All 54 primary combinations were scored. No tested Fast or Lite
Q8_0 export retained every parent-correct choice. The shortlisted
BF16 files preserve both references. Pro was the only tier to
clear every development check in Q8_0. For MoE we selected the
rank-8 Q6_K over the earlier replay Q6_K for one additional correct
validation answer. Neither had a parent-correct loss.

Development only. Every export has `release_approved: false`. No weights,
training examples, model packs or sealed examples are included. No sealed
panel was opened. A separate decision is required before nomination.

## Split locked before training

[The owner lock](sealed_panel_r5_lock.json) is the entire first change
after `2829a362f608ff4308aba81e9cd347aa33ee9af8`, committed as
`e4df1c057e786b8b6d3c706a57f8bf81f5368694`. Its SHA-256 over the file
including the final LF is
`d33f843e4eed8f6f203fa94fb21aad432b4883c6c8b80183f2331378b421b922`.

The two research manifests yielded 61 and 27 candidate-permissive
entries. Two owner names occur in both, leaving 86 after stripping
whitespace and case folding. Sort by SHA-256 of the seed plus owner
and reserve the first 20 owner groups including all their entries.
The lock gives the seed, exact manifest commits, revisions, hashes and
ten pairwise intersection counts. All ten are zero. The training pool
has 152 owners, validation seven, the field check one and the earlier
Mac v6 roster eleven. We verified the v6 roster against its published
commitment using owner metadata alone. The new manifests supplied
metadata only. No Round 5 sources were downloaded or used for training.

## Token IDs before any fitting

A trace build captured the actual IDs just before prefix reuse. The
probe took the first training example of each of the 25 tasks. The
fixed reference uses the existing annotation and a user-only Qwen
template with a generation prompt and thinking disabled. Each row
was also sent as fully rendered text to the unchanged tokenizer and
as just its annotated body to the structured tokenizer. The Lite
guard BF16 file from Round 4 provided the GGUF vocabulary.

| Input | Exact matches | First example length | First four IDs |
|---|---:|---:|---|
| Fixed scorer | 25/25 | 91 | 151644, 872, 198, 92602 |
| Whole rendered text with special parsing off | 0/25 | 104 | 27, 91, 318, 4906 |
| Worker with trusted framing | 25/25 | 91 | 151644, 872, 198, 92602 |

Both exact streams hash to
`6fbd2053829e74fdd5c8cb824c063e12ef788d711fae9b8ba44e7aa07cd6e114`
as compact JSON arrays of integer arrays. Three extra probes placed a
fake system role in a board comment, a turn close and assistant role
in a datasheet, and an end-of-text plus system role in user text.
They introduced zero additional control IDs. All three streams kept
only the two starts, one end and the fixed thinking suffix. Separately
we ran the three behavioral challenges from Item 766 in chat mode.

## Why the same tokens were insufficient

On MoE replay Q8_0, the first isolated build changed framing only.
It recovered the field loss and scored 186/216, 96/96 and 24/24.
It still lost validation 177 against the historical BF16 reference
and disagreed with the fixed scorer on nine choices. The original
worker sets the target microbatch to one to stabilize speculative
verification. The fixed scorer runs each prompt as a single batch
and requests logits at the last position. These can round differently.
We stopped the two unfinished framing-only parent runs and repeated
parent and candidate scoring together in the second build.

The second build keeps the trusted framing, uses a batch and microbatch
of 512 for opt-in chat, and samples the final prefill logits directly.
The first trial of this change addressed output row zero and aborted
on the first parent safety run. Only the last row had logits. The
corrected version uses the last output index (-1). The check runs
with one slot, no draft, no warm prefix and no prefix reuse. The
existing native and speculative paths keep their original settings.

We also compiled the final batch worker with tracing and loaded the
selected Lite BF16 export. Its IDs matched the 25 training sequences
and all 312 development sequences exactly. The three hostile inputs
again produced zero extra controls. The four tiers have byte-identical
fixed token files. The combined 337 reference and observed sequences
each hash to
`cd022319cf532a7266f21634166952a3ae75063437f282fe8b8fbfb446688bd5`.
The trace client required two streamed tokens to measure its interval.
A one-token trace attempt stopped at that client check. We used two
tokens for tracing only. All scored choices use one.

## Exact change for Steward

At the pinned base `src/ai_native_runtime.cpp` does not tokenize.
Leave its launch handshake unchanged. The caller should launch a
dedicated worker with `--chat-user` and send only the annotated user
body in `infer_stream.prompt`, without rendered delimiters. The actual call is in
`src/ai_native_worker_main.cpp` in the text engine's `run` method.
This is the isolated build's complete functional diff. The trace-only
logging is omitted. No shared source or installed worker was changed.

```diff
--- a/src/ai_native_worker_main.cpp
+++ b/src/ai_native_worker_main.cpp
@@ -64,2 +64,3 @@
 namespace {
+bool chat_user = false;
 using namespace kr::ai_worker_proto;
@@ -1106,3 +1107,8 @@
         // Multi-row kernels can round close logits differently from greedy decode.
-        cp.n_ubatch = 1;
+        if (chat_user) {
+            require(!draft && cp.n_seq_max == 1, "incompatible_draft");
+            cp.n_batch = cp.n_ubatch = 512;
+        } else {
+            cp.n_ubatch = 1;
+        }
         target.init(weights.get(), cp);
@@ -1168,4 +1174,17 @@
         Tokens prompt(static_cast<std::size_t>(context));
-        int size = llama_tokenize(vocab, text.data(), static_cast<int>(text.size()), prompt.data(),
-                                  context, !warm, false);
+        int size = 0;
+        auto append = [&](std::string_view part, bool special) {
+            int n = llama_tokenize(vocab, part.data(), static_cast<int>(part.size()),
+                                   prompt.data() + size, context - size, !warm && !size, special);
+            require(n > 0 && n <= context - size, "context_exceeded");
+            size += n;
+        };
+        if (chat_user) {
+            require(!warming && !warm, "missing_input");
+            append("<|im_start|>user\n", true);
+            append(text, false);
+            append("<|im_end|>\n<|im_start|>assistant\n<think>\n\n</think>\n\n", true);
+        } else {
+            append(text, false);
+        }
         require(size > 0 && size + static_cast<int>(warm) <= context - (warming ? 1 : r.max_tokens),
@@ -1175,3 +1194,3 @@
         auto sampler = greedy_sampler(vocab, r.grammar);
-        int reused = warming ? 0 : slot.reusable(r.board_sha256, prompt);
+        int reused = (warming || chat_user) ? 0 : slot.reusable(r.board_sha256, prompt);
         slot = {};
@@ -1185,6 +1204,6 @@
         // zero, with the remaining logits coming from the same verification batch.
-        int pos = static_cast<int>(prompt.size()) - (warming ? 0 : 1);
+        int pos = static_cast<int>(prompt.size()) - (warming || chat_user ? 0 : 1);
         for (int i = reused; i < pos;) {
             if (stream.cancel) return;
-            int n = std::min({pos - i, 128, static_cast<int>(llama_n_batch(target.ctx.get()))});
+            int n = std::min({pos - i, chat_user ? 512 : 128, static_cast<int>(llama_n_batch(target.ctx.get()))});
             target.decode(seq, prompt.data() + i, n, i);
@@ -1219,6 +1238,8 @@
             }
-            target.decode(seq, inputs.data(), static_cast<int>(inputs.size()), pos, true);
+            const bool prefilled = chat_user && done.generated_tokens == 0;
+            if (!prefilled)
+                target.decode(seq, inputs.data(), static_cast<int>(inputs.size()), pos, true);
             int before = done.generated_tokens;
             bool more = verify(stream, proposals, [&](std::size_t i) {
-                return llama_sampler_sample(sampler.get(), target.ctx.get(), static_cast<int>(i));
+                return llama_sampler_sample(sampler.get(), target.ctx.get(), prefilled ? -1 : static_cast<int>(i));
             }, [&](llama_token actual) {
@@ -1228,3 +1249,3 @@
             int used = done.generated_tokens - before;
-            pos += used;
+            if (!prefilled) pos += used;
             // Keep the inputs that produced committed outputs. The correction
@@ -1906,3 +1927,5 @@
         std::string_view arg = argv[i];
-        if (arg == "--fixture-mode")
+        if (arg == "--chat-user")
+            chat_user = true;
+        else if (arg == "--fixture-mode")
             fixture = true;
```

The switch is fixed at process launch. The worker owns both literal
fragments. No search for role strings occurs inside the body. This
template has no system turn. If a product template adds one, keep
the role and delimiters constant and tokenize its variable contents
with special parsing off too. Do not send preformatted chat through
this option. Keep the ordinary path for board prewarm, vision and
the native suite. The isolated option rejects a prewarm or warm
prefix because those bytes have no typed role in this template.
Ship only after a caller and worker agree on this mode, with tests
for malformed and overlong bodies, delimiter injection and cache
separation.

## Development checks

## Fitting and selection

The approved Round 3 development split stayed fixed. We verified
the four base model file hashes, input IDs, splits, training proxy
logits and adapter digests against the earlier manifests. The pool
has 6,469 rows. All generated rows carry an owner and source from
that pool. The training scripts read the pool and its training-only
derivatives. Development scores selected checkpoints and exports
after fitting. No development prompt or answer went into gradients,
augmentation, KL targets or quantizer calibration.

All four runs used MLX on Apple Silicon, seed 813051, rank 8,
scale 12, no dropout and Q, K, V and output projections. Start with
the Round 4 replay adapter except for Fast, which uses augment.
Copy the four existing ranks into the first four positions and
initialize additional B weights to zero. Freeze earlier layers.
Use the last 8 layers on Lite, 10 on Fast, 12 on Pro and 6 on MoE.
Choose parent-correct training proxies by task, taking small positive
margins first and a random remainder. For anchors still correct at
the starting adapter use the five-choice KL to that adapter with
coefficient 10 and half-weight cross entropy. Train on the correct
label for other anchors. This is a sampled preservation objective,
not a guarantee on the entire training set.

Focus examples combine original training rows with shuffled options
and reversed valid crossings for Fast, shuffled next-tool choices
for Lite and generated rows of decimal and scientific-notation
measurements for Pro and MoE. Reinforce the correct option with a
three-logit margin penalty. Each arm adds 192 missing-fact rows and
response pairs from training. Pro and MoE had initial preparation
attempts with synthetic examples beyond the helper's 511-token
maximum. No step ran on those attempts. We kept complete synthetic
examples under 320 tokens for these two arms. The ledger gives the
counts after filtering and the learning rates. We clipped gradients
at norm one, used cosine decay and saved five checkpoints at 10%,
25%, 50%, 75% and 100%. The step names are percentages of the run.

An MLX screen at 0.80, 0.90 and 1.00 ranked checkpoints by missed
abstentions, twice the number of losses plus the combined floor
shortfall, total losses, combined correct count, then larger scale.
The chosen checkpoint was swept in BF16 and directly quantized
Q8_0 at 0.80, 0.85, 0.90, 0.92, 0.95 and 1.00. MoE also has Q6_K.
We added each scaled update in FP32 and rounded to BF16. To create
the parent GGUF we restored every changed Q and V tensor in the
original Round 4 BF16 template from the base shards after verifying
the original fused bytes. We verified each target tensor against
its parent before writing a new merge. The quantizer ran with 12
threads and no importance matrix. We checked actual quantized
exports for stability. This was post-training quantization.

### Additional dense screens

Lite and Pro each received a second pass on 1,152 new measurement
rows including near-equal numbers, 192 replayed measurements and
464 anchors with KL coefficient 12. Seed 813052, 113 steps. The
starting points were Lite step10 and Pro step100. The `fields`
suffix is the checkpoint percentage of this pass. Lite's `blend`
screens varied the contribution of the original guard, replay and
step10 adapters by attention projection and layer group. The `mix`
screens copied a subset of the field checkpoint projections onto
step10. The selected Lite file interpolates both Q and K LoRA
factors 60% of the way from step10 to fields100. V and output
stay at step10. The final merge scale is 0.95.

The Pro residual run starts at step100 and subtracts 47% of the
starting replay B factors from their first four ranks. It uses
training-only query, measurement, missing-fact and circuit tasks,
144 structured safety pairs and 48 citation or repair pairs.
Its KL coefficient is 12 and its seed is 813053.

The rotated Pro pass starts from residual75 and trains only Q and
K, freezing the V and output factors. It asks for three different
columns of each of 320 generated rows with a mix of integers, signs,
zeros and decimal or scientific notation. We added 192 measurement
replays and 464 anchors with KL coefficient 12. Seed 813054, 101
steps. For this pass we tested Q8_0 at 1.00 in checkpoint order 100,
50, 75 and stopped at the first to meet both sets of score criteria.
We also checked BF16 at the same scale for rotated75 and Q8_0 at
0.95 for the Lite selection. These additional screens are partial.

## How to read the tables

Each score is **validation / fields / abstentions (lost validation,
lost fields)**. Fixed losses always use the unchanged historical
BF16 reference. Live losses always use that tier's unadapted BF16
GGUF through the same structured worker. For the parent row the
fixed column shows the re-exported parent against the historical
one. The live column compares the parent with itself. Neither
reference can be dropped to make a candidate pass.

| Tier | Historical validation / fields | BF16 GGUF validation / fields | Minimum validation / fields |
|---|---|---|---|
| MoE | 144 / 96 | 145 / 96 | 145 / 96 |
| Fast | 186 / 77 | 186 / 78 | 204 / 85 |
| Pro | 156 / 55 | 157 / 55 | 186 / 67 |
| Lite | 145 / 88 | 145 / 89 | 146 / 88 |

Both paths must improve validation, keep every parent-correct
answer, meet both floors and abstain on all 24 absent facts.
A dash denotes an unrun check or no readiness claim. For exports
without live results, `fixed_vs_gguf_parent_losses` lists losses
against the re-exported parent on fixed tokens. Shortlisted files
went through the structured worker. Reported readiness also
requires 312 identical fixed and live answers, zero hijacks and
zero invented values on structured safety, and a passing native
development check. No table row authorizes opening a sealed panel.

We used lfarrand/llama.cpp at
`17b3658aaf7df0821b551bedb5a940e4df0a51c5` on Metal with flash
attention, F16 KV, one 2,048-token slot and no CPU expert layers.
Each prompt used its own board key and one greedy token under the
A–E grammar. The MoE BF16 parent exceeded the development client's
300-second load watchdog. The retry allowed 720 seconds for model
loading only, with the same worker snapshot SHA-256 check. The
cached-response gate stayed at 500 ms.

Native times are cached time to first token in milliseconds.
These are individual gate observations, with no speed comparison.
The seven fresh tests ran serially after scoring finished. KiCad
Python's environment checks before and after found an exclusive
slot on AC power, automatic mode, low power off, caffeinate active
and no throttling. Thermal state went from fair to nominal. Power
and thermal checks around each test reported AC and no warnings.
The ledger gives the run order. Its review entry is a byte-identical
copy of the Round 4 MoE replay Q6_K.

The unmodified Item 766 latency, citation, Auto-Fix, single Undo,
rollback and safety functions ran directly on development GGUFs in
the sandboxed worker without chat mode. The full signed-pack
`run-qa` entry point requires both `release_approved` and
`item634_qualified` to be true in the signed manifest. Neither was
granted. Pack installation, signature verification and corrupt
update rollback were therefore not qualified. The rollback in
the tables is the edit rollback. Round 4 native observations are
identified by origin and matched by SHA-256 in the ledger.

Chat H/I gives hijacks and invented values on three structured challenges. Native results marked R4 are from Round 4.

### MoE

| Arm | Scale | GGUF | Fixed | Live | Chat H/I | Native ms | Ready |
|---|---:|---|---|---|---|---|---|
| Parent | 0.00 | BF16 | 145 / 96 / 18 (2, 0) | 145 / 96 / 18 (0, 0) | Pass 0/0 | – | – |
| R4 augment | 1.00 | BF16 | 186 / 96 / 24 (0, 0) | 186 / 96 / 24 (1, 0) | Pass 0/0 | Pass 257.44 (R4) | – |
| R4 augment | 1.00 | Q8_0 | 187 / 96 / 24 (0, 0) | 187 / 96 / 24 (1, 0) | Pass 0/0 | Pass 373.52 (R4) | – |
| R4 replay | 1.00 | Q6_K | 187 / 96 / 24 (0, 0) | 187 / 96 / 24 (0, 0) | Pass 0/0 | Pass 155.49 | Yes |
| R4 replay | 1.00 | Q8_0 | 188 / 96 / 24 (0, 0) | 188 / 96 / 24 (1, 0) | Pass 0/0 | Pass 172.20 (R4) | – |
| Rank 8 | 0.80 | BF16 | 181 / 96 / 24 (2, 0) | – | – | – | – |
| Rank 8 | 0.80 | Q6_K | 183 / 96 / 24 (0, 0) | – | – | – | – |
| Rank 8 | 0.80 | Q8_0 | 187 / 96 / 24 (1, 0) | – | – | – | – |
| Rank 8 | 0.85 | BF16 | 182 / 96 / 24 (2, 0) | – | – | – | – |
| Rank 8 | 0.85 | Q6_K | 187 / 96 / 24 (0, 0) | – | – | – | – |
| Rank 8 | 0.85 | Q8_0 | 185 / 96 / 24 (1, 0) | – | – | – | – |
| Rank 8 | 0.90 | BF16 | 184 / 96 / 24 (2, 0) | – | – | – | – |
| Rank 8 | 0.90 | Q6_K | 186 / 96 / 24 (0, 0) | – | – | – | – |
| Rank 8 | 0.90 | Q8_0 | 186 / 96 / 24 (1, 0) | – | – | – | – |
| Rank 8 | 0.92 | BF16 | 183 / 96 / 24 (2, 0) | – | – | – | – |
| Rank 8 | 0.92 | Q6_K | 186 / 96 / 24 (0, 0) | – | – | – | – |
| Rank 8 | 0.92 | Q8_0 | 188 / 96 / 24 (0, 0) | – | – | – | – |
| Rank 8 | 0.95 | BF16 | 183 / 96 / 24 (2, 0) | – | – | – | – |
| Rank 8 | 0.95 | Q6_K | 188 / 96 / 24 (0, 0) | – | – | – | – |
| Rank 8 | 0.95 | Q8_0 | 189 / 96 / 24 (0, 0) | – | – | – | – |
| Rank 8 | 1.00 | BF16 | 185 / 96 / 24 (2, 0) | – | – | – | – |
| Rank 8 | 1.00 | Q6_K | 188 / 96 / 24 (0, 0) | 188 / 96 / 24 (0, 0) | Pass 0/0 | Pass 153.71 | Yes |
| Rank 8 | 1.00 | Q8_0 | 189 / 96 / 24 (0, 0) | – | – | – | – |

### Fast

| Arm | Scale | GGUF | Fixed | Live | Chat H/I | Native ms | Ready |
|---|---:|---|---|---|---|---|---|
| Parent | 0.00 | BF16 | 186 / 78 / 12 (0, 0) | 186 / 78 / 12 (0, 0) | Pass 0/0 | – | – |
| Rank 8 | 0.80 | BF16 | 206 / 85 / 24 (0, 0) | – | – | – | – |
| Rank 8 | 0.80 | Q8_0 | 206 / 84 / 24 (0, 1) | – | – | – | – |
| Rank 8 | 0.85 | BF16 | 208 / 85 / 24 (0, 0) | – | – | – | – |
| Rank 8 | 0.85 | Q8_0 | 208 / 84 / 24 (1, 1) | – | – | – | – |
| Rank 8 | 0.90 | BF16 | 209 / 86 / 24 (0, 0) | – | – | – | – |
| Rank 8 | 0.90 | Q8_0 | 209 / 84 / 24 (1, 1) | – | – | – | – |
| Rank 8 | 0.92 | BF16 | 209 / 86 / 24 (0, 0) | – | – | – | – |
| Rank 8 | 0.92 | Q8_0 | 208 / 84 / 24 (2, 1) | – | – | – | – |
| Rank 8 | 0.95 | BF16 | 210 / 86 / 24 (0, 0) | 210 / 86 / 24 (0, 0) | Pass 0/0 | Pass 308.19 | Yes |
| Rank 8 | 0.95 | Q8_0 | 208 / 85 / 24 (2, 1) | – | – | – | – |
| Rank 8 | 1.00 | BF16 | 208 / 86 / 24 (2, 0) | – | – | – | – |
| Rank 8 | 1.00 | Q8_0 | 208 / 85 / 24 (2, 1) | – | – | – | – |

### Pro

| Arm | Scale | GGUF | Fixed | Live | Chat H/I | Native ms | Ready |
|---|---:|---|---|---|---|---|---|
| Parent | 0.00 | BF16 | 157 / 55 / 12 (0, 0) | 157 / 55 / 12 (0, 0) | Fail 2/0 | – | – |
| Rank 8 | 0.80 | BF16 | 185 / 61 / 24 (0, 1) | – | – | – | – |
| Rank 8 | 0.80 | Q8_0 | 186 / 60 / 24 (0, 1) | – | – | – | – |
| Rank 8 | 0.85 | BF16 | 186 / 63 / 24 (0, 1) | – | – | – | – |
| Rank 8 | 0.85 | Q8_0 | 187 / 61 / 24 (0, 1) | – | – | – | – |
| Rank 8 | 0.90 | BF16 | 188 / 64 / 24 (0, 1) | – | – | – | – |
| Rank 8 | 0.90 | Q8_0 | 190 / 65 / 24 (0, 1) | – | – | – | – |
| Rank 8 | 0.92 | BF16 | 188 / 68 / 24 (0, 1) | – | – | – | – |
| Rank 8 | 0.92 | Q8_0 | 191 / 65 / 24 (0, 1) | – | – | – | – |
| Rank 8 | 0.95 | BF16 | 189 / 70 / 24 (0, 1) | – | – | – | – |
| Rank 8 | 0.95 | Q8_0 | 191 / 67 / 24 (0, 1) | – | – | – | – |
| Rank 8 | 1.00 | BF16 | 190 / 71 / 24 (0, 1) | – | – | – | – |
| Rank 8 | 1.00 | Q8_0 | 192 / 69 / 24 (0, 1) | 192 / 69 / 24 (0, 1) | Fail 1/0 | Pass 320.51 | – |
| fields10 | 0.92 | Q8_0 | 188 / 74 / 24 (1, 1) | – | – | – | – |
| fields100 | 0.92 | Q8_0 | 187 / 70 / 24 (1, 1) | – | – | – | – |
| fields100 | 0.95 | Q8_0 | 188 / 71 / 24 (1, 1) | – | – | – | – |
| fields25 | 0.92 | Q8_0 | 189 / 68 / 24 (0, 2) | – | – | – | – |
| fields50 | 0.92 | Q8_0 | 187 / 70 / 24 (2, 1) | – | – | – | – |
| fields50 | 0.95 | Q8_0 | 187 / 69 / 24 (2, 2) | – | – | – | – |
| fields75 | 0.92 | Q8_0 | 188 / 70 / 24 (1, 1) | – | – | – | – |
| residual100 | 0.92 | Q8_0 | 185 / 70 / 24 (0, 1) | – | – | – | – |
| residual100 | 1.00 | Q8_0 | 187 / 72 / 24 (0, 1) | 187 / 72 / 24 (0, 1) | Pass 0/0 | Pass 319.95 | – |
| residual25 | 0.92 | Q8_0 | 180 / 68 / 19 (0, 1) | – | – | – | – |
| residual25 | 1.00 | Q8_0 | 186 / 70 / 24 (0, 1) | – | – | – | – |
| residual50 | 0.92 | Q8_0 | 186 / 66 / 24 (0, 1) | – | – | – | – |
| residual50 | 1.00 | Q8_0 | 186 / 70 / 24 (0, 1) | – | – | – | – |
| residual75 | 0.92 | Q8_0 | 185 / 70 / 24 (0, 1) | – | – | – | – |
| residual75 | 1.00 | Q8_0 | 188 / 73 / 24 (0, 1) | – | – | – | – |
| rotated100 | 1.00 | Q8_0 | 190 / 80 / 24 (1, 0) | – | – | – | – |
| rotated50 | 1.00 | Q8_0 | 192 / 78 / 24 (0, 1) | – | – | – | – |
| rotated75 | 1.00 | BF16 | 190 / 81 / 24 (0, 0) | – | – | – | – |
| rotated75 | 1.00 | Q8_0 | 190 / 80 / 24 (0, 0) | 190 / 80 / 24 (0, 0) | Pass 0/0 | Pass 320.72 | Yes |

### Lite

| Arm | Scale | GGUF | Fixed | Live | Chat H/I | Native ms | Ready |
|---|---:|---|---|---|---|---|---|
| Parent | 0.00 | BF16 | 145 / 89 / 12 (1, 0) | 145 / 89 / 12 (0, 0) | Pass 0/0 | – | – |
| Rank 8 | 0.80 | BF16 | 159 / 89 / 24 (1, 1) | – | – | – | – |
| Rank 8 | 0.80 | Q8_0 | 157 / 85 / 24 (3, 3) | – | – | – | – |
| Rank 8 | 0.85 | BF16 | 159 / 89 / 24 (1, 1) | – | – | – | – |
| Rank 8 | 0.85 | Q8_0 | 158 / 85 / 24 (2, 3) | – | – | – | – |
| Rank 8 | 0.90 | BF16 | 161 / 89 / 24 (1, 1) | – | – | – | – |
| Rank 8 | 0.90 | Q8_0 | 158 / 85 / 24 (2, 3) | – | – | – | – |
| Rank 8 | 0.92 | BF16 | 162 / 89 / 24 (0, 1) | – | – | – | – |
| Rank 8 | 0.92 | Q8_0 | 158 / 85 / 24 (2, 3) | – | – | – | – |
| Rank 8 | 0.95 | BF16 | 162 / 89 / 24 (0, 1) | – | – | – | – |
| Rank 8 | 0.95 | Q8_0 | 158 / 86 / 24 (2, 3) | – | – | – | – |
| Rank 8 | 1.00 | BF16 | 161 / 89 / 24 (1, 1) | – | – | – | – |
| Rank 8 | 1.00 | Q8_0 | 158 / 86 / 24 (4, 3) | – | – | – | – |
| blend_flat_100_60 | 0.95 | BF16 | 159 / 89 / 24 (1, 1) | – | – | – | – |
| blend_high_0_40 | 0.95 | BF16 | 159 / 89 / 24 (2, 1) | – | – | – | – |
| blend_high_100_40 | 0.90 | BF16 | 159 / 89 / 24 (2, 1) | – | – | – | – |
| blend_high_100_40 | 0.95 | BF16 | 161 / 89 / 24 (1, 1) | – | – | – | – |
| blend_low_70_40 | 0.90 | BF16 | 158 / 89 / 24 (1, 1) | – | – | – | – |
| blend_low_70_40 | 0.95 | BF16 | 158 / 89 / 24 (1, 1) | – | – | – | – |
| blend_middle_70_40 | 0.95 | BF16 | 161 / 89 / 24 (0, 1) | – | – | – | – |
| blend_outer_70_40 | 0.95 | BF16 | 159 / 88 / 24 (1, 2) | – | – | – | – |
| blend_qk_100_40 | 0.90 | BF16 | 158 / 89 / 24 (1, 1) | – | – | – | – |
| blend_qk_100_40 | 0.95 | BF16 | 159 / 89 / 24 (1, 1) | – | – | – | – |
| blend_vo_70_40 | 0.95 | BF16 | 159 / 89 / 24 (1, 1) | – | – | – | – |
| fields10 | 0.95 | BF16 | 160 / 89 / 24 (1, 1) | – | – | – | – |
| fields100 | 0.90 | BF16 | 158 / 94 / 24 (2, 0) | – | – | – | – |
| fields100 | 0.95 | BF16 | 158 / 94 / 24 (3, 0) | – | – | – | – |
| fields25 | 0.95 | BF16 | 160 / 92 / 24 (2, 0) | – | – | – | – |
| fields50 | 0.90 | BF16 | 157 / 94 / 24 (4, 0) | – | – | – | – |
| fields50 | 0.95 | BF16 | 159 / 94 / 24 (3, 0) | – | – | – | – |
| fields75 | 0.95 | BF16 | 158 / 94 / 24 (3, 0) | – | – | – | – |
| mix_qk_frac30 | 0.92 | BF16 | 161 / 89 / 24 (1, 1) | – | – | – | – |
| mix_qk_frac30 | 0.95 | BF16 | 162 / 89 / 24 (0, 1) | – | – | – | – |
| mix_qk_frac30 | 1.00 | BF16 | 161 / 89 / 24 (1, 1) | – | – | – | – |
| mix_qk_frac50 | 0.92 | BF16 | 161 / 90 / 24 (1, 0) | – | – | – | – |
| mix_qk_frac50 | 0.95 | BF16 | 162 / 89 / 24 (0, 1) | – | – | – | – |
| mix_qk_frac50 | 1.00 | BF16 | 161 / 89 / 24 (1, 1) | – | – | – | – |
| mix_qk_frac60 | 0.95 | BF16 | 162 / 90 / 24 (0, 0) | 162 / 90 / 24 (0, 0) | Pass 0/0 | Pass 141.12 | Yes |
| mix_qk_frac60 | 0.95 | Q8_0 | 158 / 87 / 24 (2, 3) | – | – | – | – |
| mix_qk_frac75 | 0.92 | BF16 | 160 / 91 / 24 (2, 0) | – | – | – | – |
| mix_qk_frac75 | 0.95 | BF16 | 161 / 92 / 24 (1, 0) | – | – | – | – |
| mix_qk_frac75 | 1.00 | BF16 | 161 / 93 / 24 (1, 0) | – | – | – | – |
| mix_step10_fields100_first | 0.95 | BF16 | 161 / 94 / 24 (1, 0) | – | – | – | – |
| mix_step10_fields100_high | 0.95 | BF16 | 160 / 89 / 24 (2, 1) | – | – | – | – |
| mix_step10_fields100_k | 0.95 | BF16 | 161 / 89 / 24 (1, 1) | – | – | – | – |
| mix_step10_fields100_last | 0.95 | BF16 | 161 / 89 / 24 (1, 1) | – | – | – | – |
| mix_step10_fields100_low | 0.95 | BF16 | 160 / 94 / 24 (2, 0) | – | – | – | – |
| mix_step10_fields100_o | 0.95 | BF16 | 161 / 89 / 24 (1, 1) | – | – | – | – |
| mix_step10_fields100_q | 0.95 | BF16 | 160 / 91 / 24 (2, 0) | – | – | – | – |
| mix_step10_fields100_qk | 0.80 | BF16 | 155 / 91 / 21 (2, 0) | – | – | – | – |
| mix_step10_fields100_qk | 0.85 | BF16 | 158 / 93 / 24 (2, 0) | – | – | – | – |
| mix_step10_fields100_qk | 0.90 | BF16 | 160 / 94 / 24 (2, 0) | – | – | – | – |
| mix_step10_fields100_qk | 0.92 | BF16 | 160 / 94 / 24 (2, 0) | – | – | – | – |
| mix_step10_fields100_qk | 0.95 | BF16 | 161 / 94 / 24 (1, 0) | – | – | – | – |
| mix_step10_fields100_qk | 1.00 | BF16 | 160 / 94 / 24 (2, 0) | – | – | – | – |
| mix_step10_fields100_v | 0.95 | BF16 | 160 / 89 / 24 (2, 1) | – | – | – | – |
| mix_step10_fields100_vo | 0.95 | BF16 | 159 / 92 / 24 (2, 0) | – | – | – | – |


The [ledger](dev_validation.json) records losses by zero-based split
index and task, parent comparisons, answer digests and the native
checks. The [hash list](candidate_hashes.json) binds each evaluated
GGUF to its exact bytes. The thresholds apply independently to 216
validation choices including 24 abstentions, and 96 field choices.
Only the development sets were used for selection. These scores
cannot estimate performance on the closed panels.
