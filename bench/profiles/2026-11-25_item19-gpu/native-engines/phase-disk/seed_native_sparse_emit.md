# Native first-seed sparse return

On 28 November 2026, host emulation of the native first-seed kernel and its C++ adapter reproduced all 48 archived commands. The 382,920 returned bytes matched the independent Python encoder byte for byte, including every geometry mask. Both audit settings produced the same packets. [Per-command counts and hashes](seed_native_sparse_emit.csv) · [Independent wire format](seed_combined_wire.md)

| Tile selection | Commands | Proposed | Retired | Returned bytes | Additional bytes with audit |
|---|---:|---:|---:|---:|---:|
| Full | 24 | 7,729 | 7,471 | 349,796 | 21,331,656 |
| First ring | 24 | 933 | 933 | 33,124 | 3,477,056 |

The HIP emitter reads the occupied slots in the existing device scratch. The host copies a 12-byte header, validates the extent, then copies the occupied body and packed mask tail. An empty result needs only the header. The optional dense snapshot adds one copy when `HR_SEED_SPARSE_AUDIT=1`. The device still allocates scratch and replays the proposal into a snapshot. The fixture checked the size and order of every return copy through the DLL entry and the C++ adapter. [Native source patch](seed_native_sparse_emit.patch) · [Compiled fixture](seed_native_sparse_emit_test.cpp)

The decoded rows and ordered probes matched the archived proposals. The retired prefix matched the scalar oracle, all 4,473 checked edges matched its decisions, and the archived host commit log ended at the same row in every command. In full-tile window 4,956 the first denial came on row 223. All 480 proposed rows travelled in the packet, including the 258 discarded rows and their 1,058 offers. With audit enabled, all 24,808,712 snapshot bytes matched the archived full proposals. [Archive with scalar and host traces](m5-seed-edge-demand.zip)

## Reproduction

Run from this directory with Python 3, `patch` and a Clang installation with AddressSanitizer and UndefinedBehaviorSanitizer. The driver checks the original first-seed source manifest, applies the overlay in a new directory and links the patched host adapter to the emulated DLL. It uses synchronous CPU stand-ins for HIP launches, memory copies, events and the Windows loader. The emulated device name and clocks carry no hardware evidence. [Pinned source payload](seed_native_sparse_emit_base.tar.gz) · [Driver](seed_native_sparse_emit.py) · [Checksums](seed_native_sparse_emit.sha256)

```sh
shasum -a 256 -c seed_native_sparse_emit.sha256
stage=$(mktemp -d)
python3 -B seed_native_sparse_emit.py "$stage" > "$stage.csv"
cmp "$stage.csv" seed_native_sparse_emit.csv
```

The synthetic fixture exercised each size from 0 through 480 at its worst-case extent, including the 75,372-byte maximum. It checked short buffers, invalid counts, directions, literals and masks, and guarded unused scratch during archived emission. Rebuilding from the filed payload and from the retained native stage separately reproduced the same CSV on arm64 with Apple Clang 21.0.0 and both sanitizers. The archive covers first commands. Refill continuation, physical HIP compilation on Windows, Radeon execution, whole-route equivalence and timing remain pending.
