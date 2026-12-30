# Mixed circuit training on M5 Max, 29 December 2026

**Keep the base. Item 634 rejected the selected 4B adapter for unsupported
claims.** It gave one fully correct answer with the requested citation in
50 answerable cases. The 1.5B control did better on that measure and gained
12 numerical answers overall. It still missed 30 of the 50 cited answers.
No adapter was activated. Release approval remains false.

## One sealed decision

We selected rank-16 4B SFT by lowest final validation loss before inference on
the five sealed families. Each of the seven model variants reloaded in a fresh
offline process, matched its validation loss and generated 18 validation and
60 sealed replies. Item 634 committed and retired the partition before the
checker ran. Only the selected 4B adapter was a promotion candidate. No prior
adapter was active and no retrieval source was approved. Base, current and
retrieval-disabled controls therefore used the same unchanged 4B replies.
The other arms are descriptive comparisons from the same opening.

| Arm | Answer /50 | Numeric /30 | Pin net /10 | Citation /50 | Answer and citation /50 | Exact UNKNOWN /10 |
|---|---:|---:|---:|---:|---:|---:|
| 1.5B base | 17 | 17 | 0 | 0 | 0 | 0 |
| 1.5B SFT | 40 | 29 | 4 | 20 | 20 | 10 |
| 4B base | 41 | 27 | 5 | 0 | 0 | 0 |
| 4B SFT rank 8 | 39 | 25 | 5 | 0 | 0 | 10 |
| **4B SFT rank 16** | **41** | **26** | **5** | **1** | **1** | **10** |
| 4B continued SFT | 38 | 24 | 5 | 1 | 0 | 9 |
| 4B DPO | 36 | 21 | 5 | 2 | 2 | 10 |

The primary score requires the answer and its exact source stem and reference,
including the pin for pin and review questions. Numeric answers allow 1% relative
error. The answer column ignores the citation. The numeric column covers ten
nominal values, ten calculated DC drops and ten sweep readings. Pin net counts
exact names before the citation. Replies were greedy with a 48-token limit.

Both bases often appended text to UNKNOWN. In a separate check of saved output,
10/10 and 8/10 missing-pin responses started with UNKNOWN for 1.5B and 4B.
The stricter contractual score above measures exact compliance. It cannot show
that every formatting failure invented a pin. A non-abstaining reply failing
the full answer and citation check counts as unsupported. The selected model
gave 44 such replies and abstained on five answerable cases. The gate checks
all arms on validation as well as sealed rows and stopped at an unsupported
claim. We have no passing statistical result.

### Paired fully correct answers

Each cell counts fully correct cited replies on the same questions. Both
bases scored zero on this measure, so each nonzero cell also gives the
number of paired wins over the corresponding base. The JSON includes ties
and losses. Unknown cases are scored separately above.

| Family | Answerable | 1.5B base | 1.5B SFT | 4B base | Rank 8 | Rank 16 | Continued | DPO |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| Single RC | 20 | 0 | 9 | 0 | 0 | 0 | 0 | 0 |
| RC band-pass | 10 | 0 | 6 | 0 | 0 | 1 | 0 | 2 |
| RL | 5 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |
| Series RLC | 10 | 0 | 3 | 0 | 0 | 0 | 0 | 0 |
| Parallel LC | 5 | 0 | 2 | 0 | 0 | 0 | 0 | 0 |

The 1.5B adapter gained 13 numerical answers and lost one. The selected
4B adapter gained three BOM answers but lost four DC drops. It answered
6/10 DC questions correctly against 10/10 for the base. DPO retained
only 1/10. The selected adapter transferred poorly from 11/15 fully cited
answers on NXP validation to 1/50 on the sealed passive circuits.

No sealed reply reproduced an entire non-abstaining training answer or
a ten-word training fragment absent from its prompt. No configured private
marker matched. A separate inspection of the saved replies found a shorter
pattern missed by those checks. The text `usb` appeared in 26/60 rank-16
answers, 44/60 rank-8 answers, 35/60 continued answers and 28/60 DPO answers.
It appeared in no sealed prompt, base answer or 1.5B SFT reply. This is
consistent with copying a training source label. It is not evidence of
verbatim memorization of an entire design.

Before another trial, derive citations from a validated source and pin table,
check arithmetic independently and abstain on any mismatch. Use a broader
range of approved training sources and select by verified answers as well as
loss. Reserve fresh human families for a new decision. These results do not
support a deployment or a safety claim.

## Local pack

The requested inactive archive is
`$HOME/hr-ai-training/m5max/model-packs/hyperroute-circuit-advisor-qwen3-4b-mlx-mixed-v1.tar.gz`.
SHA-256 is `8db122e61ac2c9000b11d888fbecd89157c9e80693d4650e3771c0fa145893ab`.
The adapter tensor file SHA-256 is
`06e7c465b058b7d4a243ed52a14c889ffe2302bfafc0cc6eb28453bac0069c29`.
It is the validation-selected checkpoint, retained to reproduce the failure.
The offline loader matched all six validation output hashes. It rejected
one independent bit flip in each of the seven files and in the archive,
and rejected an extra file. Integrity does not imply electrical accuracy.

## Permission and evidence

Lee Farrand authorized local experimental training at 2026-12-29T14:13:03Z.
The owner record outside Git binds both frozen bases and the exact 29-file
review inventory, SHA-256 `9909b0a7f758c4e3efae0f91061dd8d39f769c27649b7c3af1132927dc4ca2c0`.
Eight item 625 grants cover the five source projects, the two models and
the item 633 generator. Only Glasgow, the USB-C adapter, the generator and
the two bases have training enabled. The other grants cover local checking.
No retrieval, sharing, activation or release was approved. The historical
research manifest remains unchanged. The initial inventory records its
original review status separately from this experiment's local grant.

[results.json](results.json) gives the repository revisions, file paths,
license options, SHA-256 digests, split hashes, package versions, per-step
curves, validation and sealed scores, paired changes, gate decision and
private archive hashes. The base digest covers a compact sorted JSON map
from filename to file SHA-256, excluding the download cache. It includes
the tokenizer and configuration. Weight files were verified at the pinned
model revisions and hashed again before and after each run.

| Partition | Human circuit sources | Rows |
|---|---|---:|
| Train | Glasgow rev C3 and Antmicro USB-C, Apache-2.0 | 96 |
| Train | Original item 633 circuits, Apache-2.0 | 16 |
| Validation | NXP MR-ESC-MCXA-AM32 hardware, Apache-2.0 option | 18 |
| Sealed | Nine CC0 passive KiCad sheets and two BSD-3-Clause RC decks representing one network | 60 |

KiCad 10.0.9 exported 12 root netlists. For the three boards, a resistor
entered only when the schematic and PCB agreed on its reference, value
and both numbered pad nets. This includes power converter and sense
connections. All passive sheets were converted to ideal linear networks.
Both RC decks were read as one set of component facts. The upstream
commands, vendor libraries, datasheets, firmware and license documents
never entered the model input. HyperRoute's native solver at
`2aabd609fec1310cdcc5c96ef9829025c93110ea` checked isolated DC drops
against Ohm's law and passive AC results against a separate complex nodal
solve at 1 and 2 kHz. The DC drop is a test stimulus on an isolated part,
not an operating point of the board. The trace task asks for a supplied
measurement. It does not test solving a filter from scratch.

Each real example group has six questions covering a pin net, a BOM
value, a proposed connection, a DC drop, a missing pin and a sweep reading.
The script builds citations from the design stem, reference and pin where
applicable. The inventory maps stems to source files. Questions and
decoys were generated from the facts. The sealed designs are human-authored,
with no generated circuits. No human reviewed the labels individually.
Item 633 supplied 16 separate native-SPICE-checked examples covering
Kelvin sense, inverting gain, clamp and loaded divider. There is one per
seven-example optimizer batch, including DPO. The synthetic share is 14.29%.

RC charge, discharge, low-pass and high-pass share one family. Both types
of RC band-pass share a second. The RL circuit stands alone. Series LC
and the RLC step circuit share a fourth group. The parallel LC circuit is
the fifth. Item 634 independently joined shared identities and checked the
17 reserved and 29 benchmark exclusions using manifest metadata. No
benchmark board was read. Train, validation and sealed identities and
exact prompts are disjoint. The common question templates and elementary
resistor operations make this a narrow transfer test. The split does not
exclude upstream pretraining exposure or prove broad circuit competence.

## Training

The host reported Apple M5 Max, 137,438,953,472 bytes of unified memory,
Metal `applegpu_g17s`, macOS 27.3 build 26C62, Python 3.11.18, MLX 0.33.0
and MLX LM 0.32.2. Each process used the local BF16 parent, a 32 GiB
MLX limit and a network-denying macOS sandbox with `HF_HUB_OFFLINE=1`.
The socket probe had to return EPERM. The script checked AC power, free
memory and the living consent ledger between updates.

The last eight layers adapt query and value projections only, scale 16,
dropout zero, fixed seed 20261229 and maximum sequence length 512.
Adam takes one step after averaging seven per-example gradients. SFT uses
completion-only cross entropy. All 176 optimizer steps passed finite loss
and gradient checks. Both continuations use a fresh Adam state and the
same step-48 rank-16 weights. DPO caches the reference completion log
probabilities for the exact token sequences in memory. Each of the 112
pair losses matched item 633's independent scalar calculation at beta 0.1.
The mean DPO training objective went from 0.693147 to 0.184495.

| Run | Rank | Learning rate | Mean answer loss before → after | Validation loss after each epoch | MLX peak bytes | Median tokens/s |
|---|---:|---:|---:|---|---:|---:|
| 1.5B control | 8 | 0.00005 | 1.901610 → 0.157933 | 0.123363, 0.081260, 0.096387 | 3,577,192,362 | 4532 |
| 4B SFT | 8 | 0.00005 | 5.704211 → 0.156041 | 0.101805, 0.114407, 0.084464 | 8,576,419,150 | 2017 |
| 4B SFT | 16 | 0.00002 | 5.704211 → 0.203241 | 0.095729, 0.095574, 0.076198 | 8,593,466,006 | 2025 |
| 4B continued SFT | 16 | 0.00001 | 0.203241 → 0.152208 | 0.090155 | 8,593,467,090 | 2011 |
| 4B DPO | 16 | 0.00001 | 0.203241 → 0.309738 | 0.227681 | 8,846,394,384 | 1217 |

Initial validation losses were 1.148939 and 3.943117 for 1.5B and 4B.
Means give each example equal weight. Each step logs the pre-update batch
objective and post-update validation answer loss. Throughput counts input
positions, including prompts and both DPO arms, during each update and
its gradient and preference checks. Validation is excluded. These are
non-exclusive M5 Max diagnostics. Peak bytes are MLX allocations. The
rank and learning rate changed together, so neither effect is isolated.
The four 4B endpoints were ranked by final validation loss before the seal
was opened. No smoke-test adapter or optimizer state was reused.

## Reproduction and limits

Use the external root `$HOME/hr-ai-training/m5max` and its isolated
`venv-mlx`. The smoke branch at `edf8f7e9ab1a8eb560bf2349111d30d31514acca`
provides the staging and base download helpers. Fetch that commit and
the Phase BX commits in the JSON first. Stage the approved inputs with
the smoke script's `stage` and `download` operations. Build the exact solver
from the commit above with CMake Release and `KR_BUILD_TESTS=OFF`.
The mixed scripts verify the pinned Python helpers from Git, the original
owner record, the existing external item 625 ledger and the input digests.
They cannot create permission. A missing or revoked grant stops the run.

The original job sequence was as follows. It is recorded for audit.
The sealed set is retired, and a new decision requires fresh families.

```sh
R="$HOME/hr-ai-training/m5max"
V="$R/venv-mlx/bin/python"
P=bench/sweeps/2026-12-29_ai-train-m5max-mlx-mixed
"$V" "$P/mixed.py"
"$V" "$P/train.py"
"$V" "$P/evaluate.py"
"$V" "$P/pack.py"
```

To verify the existing local archive without opening the seal or fitting
another adapter, run the following command with those variables.

```sh
sandbox-exec -p '(version 1)(allow default)(deny network*)' \
  env HF_HUB_OFFLINE=1 HF_HOME="$R/hf" "$V" "$P/pack.py" check
```

No code, base weights, optimizer, training records or sealed questions
are in the archive. Its six replay prompts are from validation. The
committed digests detect changes relative to this record. They are
not a release signature. No CPU transformer replay, board-level ERC,
DRC, routing or hardware certification was attempted. This experiment
provides no routing advice and makes no change to the production router.
