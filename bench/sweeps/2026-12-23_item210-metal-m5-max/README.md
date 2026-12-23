# The Metal variant on the Apple M5 Max (item 210, 2026-12-23)

This folder holds the last checks of [plan item 210](../../../docs/PLAN.md#210-gpu-capability-probe-variant-selection-and-provenance-in-the-report).
They ran on Lee's MacBook Pro M5 Max. The checks for HIP are in [PR #411](https://github.com/lfarrand/hyperroute/pull/411).

## Result

**The forced variant `metal-shared` gives the same `.ses` bytes as the CPU on all 29 benchmark boards.**

- 97 runs, 0 failures. In 53 of the runs the router used the Metal device.
- Each run with the device gives the same `.ses` file, routed count and expansion count as the CPU run with the same thread count.
- These runs sent 6,132 batches and used 7,945,154 GPU prices.
- With `HR_GPU_VERIFY=1`, the router compared 6,550,450 of these prices with the CPU, bit for bit. No price was different.
- `--report` gives the device, the driver, the flags and the variant in each of the 53 runs.

There is no speed claim. The runs shared the processor cores.
The [speed record of 22 December](../2026-12-22_metal-price-m5-max/README.md) shows no gain from this variant.

## The flags

This is the `device` object of `--report`. It is the same in all 53 runs.

| Field | Value |
|---|---|
| `name` | Apple M5 Max |
| `driver` | macOS Version 27.3 (Build 26C62) |
| `unified_memory` | yes |
| `max_buffer_bytes` | 86,586,540,032 |
| `ray_traversal` | yes |
| `int64` | yes |
| `atomics64` | no |
| `float64` | no |
| `conservative_raster` | unknown |
| `watchdog`, `watchdog_limit_ms` | unknown |

[probe.mm](probe.mm) is a separate program. It reads the same properties and compiles one small kernel for each type of arithmetic.
Its [output](probe.txt) agrees with each flag that is yes or no.

The probe also corrects a comment in `metal.mm`, which said that the atomic functions take 32-bit types only.
The M5 Max runs a 64-bit atomic maximum on `atomic_ulong`. A 64-bit atomic add and compare-exchange do not compile.
The flag stays no, because it needs all of these operations. A later kernel that needs only a minimum or a maximum can use a new flag.

Lee asked for a second check of the add and the compare-exchange. A throwaway program (not in this folder) gave these results:

- The public functions refuse `ulong` and `long` for load, store, exchange, compare-exchange, add, subtract, OR and maximum with a return value.
  This is so in language versions 2.4, 3.0, 3.1, 3.2, 4.0 and 4.1, in `device` and in `threadgroup` memory.
- The compiler builtins below the public functions also refuse `ulong` for the add and the compare-exchange (versions 3.0, 4.0, 4.1 and the default).
- The same code with `uint` compiles, and 1,000,000 threads on one cell give the correct sum. Thus the test method is correct.
- The 64-bit minimum and maximum without a return value give the correct result with 1,000,000 threads. They compile in `device` memory only.

[Apple's feature tables](https://developer.apple.com/metal/Metal-Feature-Set-Tables.pdf) (23 October 2026) disagree.
They say that the full set of 64-bit atomic operations is supported from family Apple9. The M5 is in family Apple10.
Thus the hardware possibly has these operations, but the compiler of macOS 27.3 gives no access to them. Repeat the check after a macOS update.
Hand-written GPU code below the Metal language was not tested.

## Runs

| Boards | Threads | Arms |
|---|---|---|
| `ecc83-pp`, `StickHub`, `interf_u` | 1, 4 and 18 | default build, CPU, automatic, forced, forced with verification |
| The other 26 boards | 4 | CPU, forced with verification |

The three boards are those of the HIP check. The arms are:

- **Default build:** a build without `KR_NATIVE_GPU`.
- **CPU:** the Metal build with `HR_GPU_ENGINE=cpu`.
- **Automatic:** the Metal build with no `HR_GPU_` variable. It selects `metal-shared` on this Mac.
- **Forced:** `HR_GPU_VARIANT=metal-shared`.
- **Forced with verification:** also `HR_GPU_VERIFY=1`.

The device opened in all 53 runs, but 15 runs used no price. These are small boards, or boards with few long rows.
No run used a price on these 7 of the 29 boards: `cap_chain`, `kit-dev-coldfire-xilinx_5213`, `qfn_csi_underpad_diff`,
`qfn_diffpair_escape`, `qfn_interior_pads`, `qfn_underpad_coupling` and `tigard`.

## Other checks

- `hr_gpu_check metal`, `hr_gpu_check metal metal-shared` and `hr_gpu_check auto` pass. Six batches match the CPU bit for bit.
- `hr_gpu_check metal hip-staged` stops with an error, as it must.
- `hr_metal_error_check` passes. It tests a command encoder that Metal does not supply.
- CTest on the Metal build: 1,771 of 1,774 tests passed. Three tests with a live KiCad were skipped.
- The seven tests of the emulated variants also pass on macOS.

## Comparison with the record of 22 December

The routed counts and the expansion counts are equal on all 29 boards. The sessions are equal on 19 boards.
On the other 10 boards the difference has no relation to the GPU: the default CPU build also has it.
Item 231 ([PR #419](https://github.com/lfarrand/hyperroute/pull/419)) merged after that record. It cuts free track ends from the session.
The old source `84655f54` was built again and routed `splitflap_driver` and `tigard` from the DSN files of this folder's run.
It gave the old sessions, with 4 and with 18 threads. The other 8 boards were not traced in this way.

## Conditions

| Subject | Value |
|---|---|
| Machine | MacBook Pro (Mac17,6), Apple M5 Max, 18 CPU cores, 40 GPU cores, 128 GB |
| System | macOS 27.3 (26C62), AC power |
| Source | `99e13dbd` |
| Compiler | Apple clang 21.0.0 (clang-2100.5.3.3), Release |
| Inputs | DSN files that KiCad 10.0.9 exported with `pcbnew`, with the rules of each project |

## How to repeat

```sh
cmake -S . -B WORK/hr-metal -DCMAKE_BUILD_TYPE=Release -DKR_NATIVE_GPU=ON -DKR_GPU_ENGINES=metal
cmake -S . -B WORK/hr-default -DCMAKE_BUILD_TYPE=Release
cmake --build WORK/hr-metal --parallel
cmake --build WORK/hr-default --parallel --target hyperroute
WORK/hr-metal/hr_gpu_check metal
# Export each of the 29 boards with the Python of KiCad, which has pcbnew:
/Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3 \
    tools/kicad_roundtrip.py prepare BOARD.kicad_pcb WORK/kdsns
python3 bench/sweeps/2026-12-23_item210-metal-m5-max/check.py . WORK
xcrun clang++ -std=c++17 -fobjc-arc bench/sweeps/2026-12-23_item210-metal-m5-max/probe.mm \
    -framework Metal -framework Foundation -o WORK/probe && WORK/probe
```

## What was not done

- No fault was caused on the actual device. The emulated modules test a failure during a route.
- KiCad did not import these sessions on the Mac.
- Only the M5 Max was used. An older Apple GPU can have different flags.
- The first version of `check.py` compared the sessions with the wrong hash list of the old record.
  That comparison was removed from the script and from the summary. The run data did not change.

## Files

| File | Contents |
|---|---|
| [results.json](results.json) | The summary, the hash of each DSN file without its first line (a path), and the 97 runs |
| [check.py](check.py) | The comparison |
| [probe.mm](probe.mm), [probe.txt](probe.txt) | The separate probe and its output |
