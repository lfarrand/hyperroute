# Items 587 and 588 on Apple M4 Pro, 30 December 2026

Development qualification on macOS 27.3.1, arm64, from HyperRoute
`2829a362f608ff4308aba81e9cd347aa33ee9af8`. Two full runs with fresh markers
and temporary projects gave byte-identical [results](results.json).

## What ran

The source-built worker uses `lfarrand/llama.cpp` at
`379017bc3909573e259db5376c52aac66bc9072b`. All ten private-pipe launches
reported a working runtime, sandbox enforcement, fixture mode off and Metal
and CPU devices. Metal loaded all six layers. The ledger pins the executable,
runtime, Metal library and model by SHA-256.

The local test file `tiny.gguf` has GGUF name `llama`, 292,800 parameters,
F32 weights, an embedded tokenizer and 1,185,376 bytes. Its SHA-256 is
`270cba1bd5109f42d03350f60406024560464db173c0e387d91f0426d3bd256d`.
Its upstream identity and licence remain unverified. No weights ship here.

- **587.** Four synthetic project pairs cover a buck feedback divider, USB-C
  clamp, crystal load capacitors and differential termination. Each pair ran
  alone and with a saved correction twice, in fresh workers at seed and
  temperature zero. All eight structured replies replayed exactly. The
  grammar offered one applicable proposal with local citation aliases or
  abstention. The host re-read the evidence and reconstructed the display
  text. Only the divider has a numerical check. The other three verify pin
  maps. This tests constrained selection, with no claim about free-form prose.
- **588, live GGUF.** Four further calls offered both check types and unknown
  on two synthetic validation families. The base chose the right task on
  one of two. The scorer rejected its divider choice. With the evaluator's
  retrieval prompt both were correct. This sample cannot establish a gain.
- **588, update controls.** The existing evaluator trains CPU word counts.
  Its synthetic base omits one divider transition. On the first two synthetic
  holdouts, retrieval abstained twice and the adapter restored both answers.
  The evaluator rejected a renamed training family and contradictory feedback.
  An injected interruption after the durable opening preserved the active
  version and barred reuse of those cases. Rollback restored the predecessor
  then the base. Revoking an example with previous, active and pending versions
  disabled all three, removed their deltas and refused rollback and promotion.
  The GGUF stayed frozen throughout.

## Steward notes

A fresh private marker in the saved reasons had zero hits in prompts, streams,
worker diagnostics, captured logs, evaluation history or exported results.
Source deletion alone left bytes on SQLite free pages on this machine.
The harness explicitly compacts its disposable source library and scans again.
Production deletion needs its own cleanup policy. This check covers managed
files only and makes no claim about disk-level erasure.

There were zero Python socket audit events and zero network events in the
worker-scoped macOS logs. The worker denies networking. These observations
do not establish a complete native syscall trace. The synthetic selections
and an independent, checked-in board, copper session and DRC report from
item 94 were byte-stable. No router, new DRC run or GUI integration was exercised.

Only disposable synthetic partitions exercised the evaluator's internal
seal logic. No release seal was opened. `sealed_opened` and `release_approved`
remain false. Final v8 weights await Item 813 and Lee's offline Ed25519
`--signoff`. Repeat with verified release assets and independent projects
before drawing release conclusions.

## Reproduce from the repository root

```sh
out=bench/sweeps/2026-12-30_items587-588-m4pro-live-llm
tmp=$(mktemp -d)
python3 -B tools/verify_items_587_588_live_llm.py \
  --worker "$HOME/hr-build/lfarrand-llama-worker/hyperroute-ai-worker" \
  --model "$HOME/hr-blitz/item-755-tools/tiny.gguf" > "$tmp/results.json"
cmp "$tmp/results.json" "$out/results.json"
python3 -m unittest tests/python/test_verify_items_587_588_live_llm.py \
  tests/python/test_local_circuit_llm.py tests/python/test_local_circuit_eval.py
export COVERAGE_FILE="$tmp/.coverage"
/opt/homebrew/bin/python3 -B -m coverage run --include='*/tools/verify_items_587_588_live_llm.py' \
  -m unittest tests/python/test_verify_items_587_588_live_llm.py \
  tests/python/test_local_circuit_llm.py tests/python/test_local_circuit_eval.py
/opt/homebrew/bin/python3 -m coverage report -m --fail-under=95
python3 tools/check_version.py --sources
python3 tools/check_local_paths.py
git diff --check
```
