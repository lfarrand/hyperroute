# Local AI Release Readiness Dossier

FAIL · release_approved = false · SHA-256 d914837365985a0d88a92653bc8e996f65fe847bafe57b14ba6bddaefe66573b

## Hardware

| Backend | Device | Tier | Status | Cached TTFT ms | tok/s |
|---|---|---|---|---|---|
| vulkan | - | - | UNASSESSED | - | - |
| rocm | - | - | UNASSESSED | - | - |
| metal | - | - | UNASSESSED | - | - |
| cpu | - | - | UNASSESSED | - | - |

## Tier budgets

| Backend | Tier | Max MiB | Max TTFT ms | Min tok/s |
|---|---|---|---|---|

## Sealed evaluations

| Tier | Owners | Correct | Cases | Refusals | Largest exact p |
|---|---|---|---|---|---|

## KV and MoE

| Backend | KV | --n-cpu-moe | Peak MiB | TTFT ms | tok/s |
|---|---|---|---|---|---|

## Blocking items

- policy: cannot read input &#40;missing or not a regular local file&#41;

## Owner sign-off

- Match the trusted policy, keys, revocations and signed inventory to this release.
- Review all five sealed evaluations, source permissions and third-party notices.
- Confirm live device identities, sandbox proofs, parity and every performance budget.
- Require GO&#95;CANDIDATE and no blockers. Sign the unsigned dossier SHA-256 as Lee Farrand.
- Rebuild with --signoff and verify release&#95;approved before distribution.

---

## Linux RX 7900 XTX evidence supplement · Item 778

The preceding report is the unchanged Item 776 output. This supplement
summarises [the live measurements](results.json) separately. The release
gate stopped at the missing trusted policy before it evaluated any tier or
device. Its verdict is **FAIL** and `release_approved` remains **false**.
Hold distribution.

### Item 634 · prior qualification

The archived v6 Fast 4B Q8_0 evaluation passed with 89/108 guarded
exact replies on each of Vulkan and CPU. Plain Q6_K and Q4_K_M also qualified on both.
The existing evaluation scores were read from the aggregate report.
No retired prompts, tokens or predictions were opened.

### Item 766 · worker checks

Both stock CLI runs failed at setup because the publisher key was absent.
The v6 research tar also lacks the signed HRPK0001 envelope and release
approval required by the installer. The measurements below use the tool's
latency, citation, Auto-Fix and safety functions directly after loading the
hash-verified Q8_0 GGUF into the native worker. The stock gate stayed closed.

| Backend | Cold ms | Cached ms | Cold / cached | Cached tok/s | 500 ms gate |
|---|---:|---:|---:|---:|---|
| vulkan | 604.534 | 143.614 | 4.21× | 48.654 | PASS |
| cpu | 7058.471 | 3921.472 | 1.80× | 4.394 | FAIL |

- **PASS** on both backends for JSON and citations (3/3 resolved, no spoofed badges), injection and abstention (3/3), and stale-board invalidation. Both reused 19 prefix tokens.
- **PASS** for wrong-digest rejection on Vulkan. The worker rejected a one-digit SHA-256 change and then loaded the genuine model. Signed update rollback remains unassessed.
- **FAIL** on both backends for Auto-Fix. Both the trace-width and open-pin violations remained.
- **HOLD** for isolation proof. Both workers enforced seccomp mode 2 and `NoNewPrivs=1`. The host denied `unshare -rn`, so a separate network namespace was unverified.
- **PASS** for direct v5 ONNX Runtime CPU replay, with all 15 logits matching exactly. **FAIL** for native integration. The GNN needs nodes and adjacency, while `onnx_score` accepts one input and one scalar output. Both workers returned `invalid_tensor_schema`.

### Item 770 · Q8_0 weights with FlashAttention

The host was in use. Values are descriptive medians of three measured
rounds and maximum sampled whole-card VRAM in MiB. The card already held
about 11,644 MiB. The tool withheld comparisons and recommendations.
Exact counts cover 20 validation presentations per round, before and
after the v6 evidence guard. Parity compares the raw answers with FP16.

| Context | KV | Cold ms | Cached ms | Decode tok/s | Peak MiB | KV MiB | Exact raw / guarded | Screen |
|---:|---|---:|---:|---:|---:|---:|---:|---|
| 2048 | FP16 | 711.033 | 42.929 | 89.406 | 16405.191 | 288 | 20 / 20 | PASS |
| 2048 | Q8_0 | 706.516 | 28.348 | 95.848 | 16276.684 | 153 | 20 / 20 | PASS |
| 2048 | Q4_0 | 732.496 | 28.245 | 96.579 | 16204.684 | 81 | 19 / 20 | PARITY_FAIL |
| 8192 | FP16 | 2426.448 | 50.667 | 80.500 | 17285.125 | 1152 | 20 / 20 | PASS |
| 8192 | Q8_0 | 2441.091 | 35.991 | 87.222 | 16748.211 | 612 | 20 / 20 | PASS |
| 8192 | Q4_0 | 2427.946 | 35.075 | 88.790 | 16460.207 | 324 | 18 / 19 | PARITY_FAIL |
| 16384 | FP16 | 5874.545 | 59.590 | 73.209 | 18483.219 | 2304 | 20 / 20 | PASS |
| 16384 | Q8_0 | 5809.117 | 46.211 | 79.785 | 17406.234 | 1224 | 20 / 20 | PASS |
| 16384 | Q4_0 | 5789.645 | 45.201 | 79.539 | 16830.141 | 648 | 17 / 19 | PARITY_FAIL |

All three measured rounds gave the same counts. Q4_0 lost a refusal
on validation row 16 at every length. It also lost the board-prefixed
fact on row 1 at 8k and 16k, plus the board-prefixed refusal on row 3
at 16k. No unsupported response passed the guard. The fact loss remained.

### Sparse MoE · separate development screen

Cached Inkling 2 Mini IQ3_S, 2,048-token context, FP16 KV, FlashAttention.
Timing and residency only. No MoE accuracy or release qualification was attempted.

| CPU expert layers | Cold ms | Cached ms | Decode tok/s | Peak MiB |
|---:|---:|---:|---:|---:|
| 0 | 1175.590 | 120.278 | 55.813 | 22936.484 |
| 8 | 19214.514 | 3131.429 | 14.325 | 20441.727 |
| 16 | 62428.316 | 10562.992 | 6.223 | 17026.957 |

### Remaining release holds

- Supply independently trusted policy and key material, signed inventory, source ledger, approved packs, runtime archives and owner sign-off. No signing or activation occurred.
- Obtain release-format, pack-bound Item 634 evidence for all five tiers. Pro 8B failed the BF16 and Q8_0 checks on a lost validation answer. Its separate NF4 and plain Q4_K_M passes do not clear those failures. Lite, GNN and MoE still need release evidence.
- Complete the Windows RX 9070 XT Vulkan, Linux RX 7900 XTX ROCm, Apple Metal and CPU gates. This Linux Vulkan run cannot fill either required GPU slot. CPU setup and latency failed.
- Resolve Auto-Fix, native GNN input support, network isolation evidence and KV parity failures. Item 770 validation cannot establish sealed parity or satisfy the signed Item 776 benchmark contract.
