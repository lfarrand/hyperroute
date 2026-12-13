# First-seed sparse returns and goal handback through one native interface

28 November 2026. One native first-seed host adapter, DLL export and search kernel passed 384 archived command replays on the Mac. With the coupled directory and receipt enabled, selecting the sparse codec reduced the combined return for the 24 commands from 1,069,876 to 409,448 bytes. Both formats returned the same 8,980 ordinary rows. Geometry accepted 8,722 of them. The goal added one pop and 55 path nodes. These figures count the entire return frame, excluding the separately controlled snapshot. [Per-command ledger](seed_native_integration.csv) · [Source patch against the prepared native baseline](seed_native_integration.patch)

| Witness with sparse rows and receipt enabled | Returned bytes | Host decision in the fixture |
|---|---:|---|
| Coupled 4,956 | 24,408 | Accept 222 of 480 ordinary rows. Replaying just those offers recovers the next scalar key at the first denial. |
| Coupled 16,982 | 13,628 | Accept 269 ordinary rows and certify the archived goal key and all 55 path nodes. Disabling receipt leaves the goal pop to scalar. |
| Coupled 20,316 | 11,436 | Accept 334 rows. The next pop lies outside the supplied tiles. |
| Original directory 20,316 | 11,944 | Certify exhaustion, account for 348 rows and release the window once. Disabling receipt leaves completion to scalar. |

## What runs together

The native router gathers the selected keys and directory, checks price eligibility, calls the real C++ adapter and validates geometry in order. The adapter resolves the versioned symbol `hr_prefix_seed_integrated_v1` in its sibling DLL. The single HIP search produces both the ordinary rows and the optional goal chain. The sparse emitter reads the same four-masks-per-word scratch that the literal emitter uses. A successful goal appends its key and path once. Both encoders use a 480-row ceiling and a 481-node maximum path. The device echoes the invocation number and format bits in the 16-byte envelope. The DLL checks this header and caller capacity before copying the body. The adapter checks the identity again before applying the proposal to its mirror. [Fixture and host checks](seed_native_integration_test.cpp)

| Control | Effect at value 1 |
|---|---|
| `HR_COUPLED_SEED_POLICY` | Gather up to 128 keys and select 81 tiles using the phase-specific direction. At 0, use the original 256-key budget and directory. The kernel honors the external floor for either directory. |
| `HR_PACKED_RETURN` | Encode ordinary rows with the native sparse emitter. At 0, use the receipt lane’s literal occupied row and probe fields. Both forms carry packed direction masks. |
| `HR_SEED_NATIVE_GOAL_RECEIPT` | Request a bounded goal chain and allow certified goal or empty completion. At 0, validated ordinary rows can still retire and scalar owns completion. |
| `HR_SEED_SPARSE_AUDIT` | Replay the proposal into a clean device snapshot, download it and compare it with the host mirror. Explicit 0 disables it. The unset default enables audit for literal rows and disables it for sparse rows. |
| `HR_PREFIX_CPU_CONTROL` | Keep all sampled forward prefixes on the scalar path. Ordinary native price submission and polling still follow the engine settings. |

Only the string `1` enables the three feature controls. The existing one-worker, first-command diagnostic checks the current pending price flag, materialized pointer, poll count and the engine’s outstanding flag. A pending batch from either the current window or an earlier one keeps the prefix on the scalar path from pop one. Completion checks prices again before retiring the window. Native price eligibility for window 16,982 remains unmeasured. [Price evidence](seed_native_goal_receipt.md)

## Reproduce

From this directory, supply a new private path on the Mac. The driver checks its inputs, extracts the pinned native sources, applies the patch with zero fuzz, verifies all 116 resulting file hashes and rebuilds both sides of the ABI. To read the original prepared native stage instead of the archived baseline, supply its directory with `--native`. Both rebuilds compare the replay output byte for byte with the filed CSV. [Driver](seed_native_integration.py) · [Input and source pins](seed_native_integration_pins.json) · [Baseline source archive](seed_native_sparse_emit_base.tar.gz)

```sh
python3 -B seed_native_integration.py "$(mktemp -d)/replay"
```

Apple Clang 21.0.0 compiled the DLL source as C++17 and the host adapter and fixture as C++20 with FP contraction off, ASan and UBSan. The host loaded the shared library through a Win32 loader shim backed by the Mac dynamic loader. Synchronous CPU calls stood in for HIP launches, events and memory transfers. The native router translation unit passed a separate syntax check with Windows tracing declarations. The archived price engine ran against its scripted driver, including an outstanding operation from a previous window.

The matrix covers 24 windows, two complete directories, both row formats, receipt on and off, and audit on and off. Each case regathers the keys from the original full entry, checks every selected tile, and compares upload, frame, rows, ordered probes, masks, accepted geometry and any downloaded snapshot with the archived evidence or independent encoder. The same library storage serves successive calls. Additional checks reject a short destination or stale serial after the first header copy, a changed generation or expansion count at retirement, and a corrupt goal chain. [Independent sparse encoder](seed_combined_wire.py) · [Archived goal and empty evidence](seed_goal_handback.md)

If item 38 selects this candidate, the parent can take the source patch, complete tree pins and replay driver into the selected-image build. Its scope is the first sampled command, with an explicit scalar control and a host mirror even when snapshot download is disabled. Refill continuation and retained-state integration require their own evidence. Selection still depends on the release and phase evidence. Qualification requires an actual gfx1201 build, measured price eligibility, complete scalar and candidate routes, ordered windows and reports, copper comparison and a fresh KiCad import. This preparation ran only local packet and price fixtures. Items 38, 39 and 43 remain open.
