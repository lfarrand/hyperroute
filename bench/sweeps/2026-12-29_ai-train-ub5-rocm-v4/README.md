# Local AI v4 on ub-5, 29 December 2026

Private research only. `release_approved: false`. No production activation.
The run covers **40 owners in total, 26 of them in training**. It falls short
of 35–45 training owners. The eight human-designed evaluation families are
retired after this opening.

## Decision and sealed results

**Item 634 qualified the guarded 4B DPO pipeline.** One opening and one
decision produced 8 wins, no ties and no losses against each unchanged
control. The one-sided exact sign-test probability is 1/256 (0.00390625).
The gain was 67 known answers. There were zero known-answer regressions
on validation or sealed, 24/24 correct sealed refusals and zero displayed
unsupported claims. The unguarded model produced four unsupported replies.
Three missed a multi-hop question and one missed an isolation review.
The model got all 16 tool traces exactly right.

| Arm | Validation raw / guarded, of 72 | Sealed raw / guarded, of 96 | Known cited, of 72 | Raw / displayed unsupported |
| --- | ---: | ---: | ---: | ---: |
| 1.5B base | 18 / 18 | 22 / 24 | 0 | 44 / 0 |
| 1.5B SFT | 43 / 43 | — | — | — |
| 1.5B DPO | 46 / 46 | 56 / 56 | 32 | 32 / 0 |
| 4B base | 1 / 19 | 1 / 25 | 1 | 95 / 0 |
| 4B SFT | 63 / 63 | — | — | — |
| 4B DPO | 68 / 68 | 92 / 92 | 68 | 4 / 0 |

The last two columns refer to sealed cases. SFT was validation-only.
The raw metric rejects any unsolicited text or malformed citation, so an
unsupported reply does not necessarily assert a false electrical fact.
The control's raw DPO outputs still needed 32 suppressions. On 12 validation
pairs per arm CPU and GPU preference rankings agreed 36/36 for 4B and
35/36 for 1.5B. The disagreement was on 1.5B SFT. BF16 log probabilities
differed across devices. The exact logit parity below applies only to Tier 2.

**Tier 2 met the three conflict targets and missed the completion goal.**
Every sealed probe completed. A constant prediction of completion thus had
zero Brier loss. No negative examples existed for AUC, and no mixed groups
existed for P@3. The seal must stay retired. A future completion study
would need new owners and a preregistered range of harder probe loads.

| Metric | Validation fixed | Validation GNN | Sealed fixed | Sealed GNN |
| --- | ---: | ---: | ---: | ---: |
| Conflict AUC | 0.75254 | 0.92471 | 0.74571 | 0.94416 |
| Conflict Brier ↓ | 0.13923 | 0.08212 | 0.15437 | 0.07414 |
| Conflict hit@3 | 0.55670 | 0.79381 | 0.70186 | 0.82609 |
| Completion AUC | 0.50000 | 0.99163 | undefined | undefined |
| Completion Brier ↓ | 0.18229 | 0.03360 | 0.00000 | 0.05473 |
| Completion P@3 | 0.88889 | 1.00000 | undefined | undefined |

Validation had 157/192 completions, six mixed groups and 97 conflict-rankable
probes. Sealed had 256/256 completions, zero mixed groups, 543 positive net
labels out of 2,338 and 161 rankable probes. The two independent fits
selected epoch 26 and produced identical ONNX bytes, SHA-256
`e4b1c014c212471e11cffbb23279492b586904598eae322d5fa5490fc1dfa2dc`.
Maximum CPU versus ONNX logit difference was 0.0 and top-three agreement
was 100% on both partitions.

| Sealed owner | 1.5B DPO /12 | 4B base /12 | 4B DPO /12 | Conflict AUC | Hit@3 |
| --- | ---: | ---: | ---: | ---: | ---: |
| AlbertaSat | 7 | 3 | 12 | 0.9521 | 0.7391 |
| id8-engineering | 6 | 3 | 11 | 0.8744 | 0.7333 |
| mawson-rovers | 8 | 3 | 12 | 0.9619 | 0.9286 |
| metro94 | 6 | 3 | 11 | 0.9326 | 0.5789 |
| sedlak477 | 10 | 4 | 12 | 0.9288 | 0.8889 |
| SpaceTeam | 7 | 3 | 11 | 0.9587 | 1.0000 |
| taroz | 7 | 3 | 11 | 1.0000 | 1.0000 |
| ultimaterobotics | 5 | 3 | 12 | 0.8917 | 0.8667 |

The answer counts above include guarded refusals. Each owner had three
missing-evidence questions. The graph columns show the model.

## Private archives

Both packs under `$HOME/hr-ai-training/ub5-v4/model-packs/` passed offline
replay, three one-bit corruption tests, bad-replay rejection, activation in
a disposable store and rollback to an empty pointer. Item 634's pointer
also stayed empty. No pack or model was promoted.

| File | Replay vectors | SHA-256 |
| --- | ---: | --- |
| `hyperroute-guidance-v4.tar.gz` | 1 graph | `4a83471fd99deade6922a07811d30ca3101b61602b5cc0973b2ca156cd10142d` |
| `hyperroute-qwen3-4b-dpo-v4.tar.gz` | 12 preference pairs | `f3ededa7b2a98c2b952c933446c3fa7a550342665023ed284368feb710408bd2` |

## Source audit

Lee authorized this local run at 17:50 UTC on 29 December. Both pinned
Round 2 manifests remain unchanged. Their approval fields describe research
intake. The separate private authorization binds the accepted PCB hashes,
source terms, exclusions, partitions and two base revisions. Item 625 has
one local ledger entry per accepted project, base and the Item 633 generator
(43 in all). It grants training only to the train partition, bases and
generator. No recipients were added. This records Lee's authorization of
local use under the reviewed licenses. It makes no claim of individual
upstream author endorsements or redistribution clearance.

| Partition | Owners | PCB questions | Item 633 | Real pad probes |
| --- | ---: | ---: | ---: | ---: |
| Train | 26 | 624 | 104 | 832 |
| Validation | 6 | 72 | 0 | 192 |
| Sealed | 8 | 96 | 0 | 256 |

The Codex and Neon manifests have 87 and 103 entries respectively. Each
entry has one first matching disposition in `results.json`. Of 190 entries,
41 were on hold or excluded for rights, 37 were outside the verified PCB
scope, 20 belonged to retired or benchmark owners, 37 were reserved or
duplicate Antmicro entries, 11 duplicated repositories, two duplicated
owners and one had conflicting rights reviews (linear PSU). Of 41 candidate
owners, Cimos had only two supply nets and unannotated fixture references.
The other 40 contributed one board each. One owner means one case-folded
GitHub account. This does not establish independent beneficial ownership.

The intake checked the pinned Git object, raw SHA-256, repository, owner,
canonical geometry and pairwise near-duplicate fingerprints. It excluded
the 8 demos, 21 KRT, complex, power, large, hard regions, Copperhead and both
held-out inventories, plus historical sources and retired panels. Counts of
these overlapping inventories are in the results. Of the accepted boards,
16 v3 training owners remained in training and four v3 validation owners
remained in validation. No v3 adapter, optimizer or reference scores were
loaded. An early 18-owner 4B pilot was set aside before validation selection
when a second review identified eight more owners in mixed-format projects.
The final fits started again from the two pinned base inventories.

The eight additional training sources are the OpenFASOC test setup,
atopile ESP32 example, BerkeleyHCI CAN adapter, SKiDL conversion example,
Circuit Synth reference PCB, CodeYourPCB hand-built STM32 benchmark,
KiCad Evaltor logger and PCB Inspector mixed-signal fixture. The PCB
category includes reference designs, hardware-as-code examples and authored
test fixtures. It is not a count of manufactured boards. No completed routes,
source libraries, firmware or review prose serve as targets. KiCad 10.0.9
found 75 ERC entries and 36 DRC violations plus 71 unconnected items on the
Circuit Synth reference. These designs supply assignments and locations only.
No original design is labeled safe, compliant or ready for manufacture.

## Training and verification

The RX 7900 XTX (gfx1100) was selected by UUID. PyTorch 2.12.1+rocm7.1
used HIP on ROCm 7.1.1. Another process held about 13 GiB of the 24 GiB.
The run used the 1.5B control and 4B primary only. Frozen BF16 bases and
FP32 rank-eight LoRA on Q and V projections used alpha 16 and zero dropout.
Each stage used 104 updates with six distinct PCB owners and one generated
case per update. SFT used AdamW at 0.00012. DPO used 0.000008, beta 0.1,
and the same arm's frozen SFT log probabilities. Gradient norms were clipped
at one. The private inventory checks cover every base file before and after.

The 104 fresh generated pairs comprise 14.29% of 728. All ran through
the Item 633 independent derivation, native SPICE and ngspice 45.2 in
batch mode. The 52 AC examples also checked series impedance. The
`impedance(parameters)` and `ngspice -b case.cir` targets teach the invocation
order. These are training examples only. No sealed simulator accuracy is
claimed and no model text is executed as shell input.

PCB examples use four local rows with randomized node aliases, exact pin
names and optional unambiguous passive values. The 624 training questions
include 88 pin-to-node-to-passive hops, 104 ordered Item 409 traces, 104
explanations of a two-pin isolation rule and 156 missing-evidence cases.
The remaining 172 cover connectivity and values. The isolation exercise
checks a stated electrical constraint, not a full KiCad DRC explanation.
The closed `verify_claims(A,B)` syntax selects two rows in order. Only the
host constructs the corresponding strict Item 409 claims through the C++
Item 623 bridge. A hop requires two pad claims and one nominal value.
The host checks the visible rows, the exact response template and the
project receipt. Every missing-evidence case also tests a bridge turn
without admissible claims. A failed check yields `UNKNOWN`.

Development checks caught a whitespace-sensitive nominal value in the
earlier parser. The final parser accepts only complete, single-token values.
The KiCad 10.99 Quad Power Profiler used an explicit unit-scale transform
conversion for its 1,138 footprint poses in geometry extraction. Item 409
rejects that original board version. Its 18 known training targets were
withheld in bridge preflight. All other known training and all 54 known
validation targets had receipts. This restriction stays in the host.

## Protocol

Validation compares base, SFT and DPO. The predeclared primary is 4B DPO
with the bridge. The small arm is descriptive. Greedy decoding has a
32-token budget. Raw exact requires the entire answer, including ordered
citations. Refusal accuracy is reported separately. Guarded exact includes
correct refusals. Item 634 counts only correct cited known answers for
gain, checks each known case for losses, and tests paired owner gains on
the seal. All three unchanged controls use the same base and inline facts.
There is no external retrieval index or active adapter. The three controls
therefore give one comparison. A qualification applies only to this
guarded task and cannot authorize promotion.

Tier 2 uses 100 fresh synthetic channel probes and 32 ordered terminal
subsets per PCB. HyperRoute ran single-threaded with a 200 µm grid, four
iterations, a 180 µm trace and 150 µm clearance. Subsets preserve pad
centers and layer count but use bounded circles, a rectangular envelope,
and 5–14 two-terminal nets. Labels are first-pass conflicts and final
subset completion. No original pour, trace or via is a feature. The 85-node
GNN uses 30 geometry features, three message rounds, conflict ordering
and within-owner completion ranking. Validation Brier sum selects the
epoch before fixed-point rounding and ONNX export. Two independent fits
must produce identical bytes before the seal opens. The baseline is the
fixed geometry heuristic inherited from the earlier sweep.

Conflict hit@3 asks whether the predicted top three include a maximum
conflict count on a nonconstant subset. Completion P@3 uses only mixed
consecutive groups of eight within each owner. AUC is pooled and undefined
for a single class. Undefined per-owner metrics are null. These are
subset prediction results, not routing improvements on full boards.

## Reproduction and audit

Run from the root of the pinned `035be480f85707aac9e57741910a5406f0a83a66`
tree plus these sweep scripts. Private files live under
`$HOME/hr-ai-training/ub5-v4`. The environment uses the existing
`ub5/venv-rocm` Python 3.13 environment and historical exclusion metadata
in `ub5` and `ub5-v3`. No earlier adapter path is an input. The router
and bridge are compiled against the pinned source. The run built with
three parallel jobs. The wrapper serializes the same steps for replay.

1. In a fresh authorized location, run `bash` on this directory's
   `support.sh` and source `env.sh`. The support script copies both pinned
   manifests and the four helper modules from the mixed sweep. The local
   run used byte-identical modules from the earlier checkout.
2. Place the two pinned base folders and their inventory locks under
   `$R/models`. Only those base files were copied from the earlier cache.
   `bases.py` also supplies the original pinned asset downloader.
   Under `$R`, download the Ubuntu amd64 ngspice 45.2+ds-1 package and
   extract with `dpkg-deb -x` into `ng`. The binary hash is enforced.
3. Run `python "$V/intake.py" trees` then `python "$V/intake.py" audit`.
   Check the local rights, normalized geometry and partitions against
   the published hashes. The mixed-format paths are explicitly pinned.
   No external repository scripts are executed.
4. `consent.py` records this specific authorization once. Never use it to
   infer permission for a different corpus or experiment. `bash "$V/run.sh"`
   requires the recorded approval and an unopened workspace. It consumes
   the seal. It must not be used to make a second decision on this panel.
5. For a read-only summary check with the private files present, source
   `env.sh` and run `python "$V/report_v4.py"`. This rechecks the receipts,
   saved grades, hashes, journal and inactive pointer without inference.
   Treat the hash of the opening as run-specific. It binds local builds,
   code and the selection record. The separate pack hashes bind the final
   archive bytes.

Review the per-entry dispositions, source and model checksums, training
summaries, per-task scores, owner-level metrics and pack evidence in
`results.json`. The committed files exclude the data, simulator decks,
decoded responses, model files and archives.
