# Item 641 on StudyPC, 30 December 2026

**No NPU qualified.** Windows 11 Pro build 26300 and Ubuntu 24.04.3 under
WSL both returned an empty NPU inventory. The Ryzen 9 9950X3D2 desktop
has a Radeon RX 9070 XT. Windows ComputeAccelerator and DXCore generic ML
enumeration found no supported physical NPU. A separate check of present
PnP devices matched neither the class nor the known AMD and Intel PCI IDs.
WSL exposed no accelerator device directory.

[results.json](results.json) records both runs. ONNX Runtime 1.32.0 listed
`AzureExecutionProvider` and `CPUExecutionProvider` in that order on each OS.

| Request | Hardware | Explicit provider request |
| --- | --- | --- |
| VitisAIExecutionProvider | HardwareAbsent | RuntimeProviderAbsent |
| OpenVINOExecutionProvider with device_type=NPU | HardwareAbsent | RuntimeProviderAbsent |

## What the checks prove

- Both missing providers returned null session options. A separate test supplied
  a stale positive inventory and called both real provider append functions.
  Each failed to load its provider library. No NPU request ran on the CPU.
- The test read back `session.disable_cpu_ep_fallback=1` and
  `session.record_ep_graph_assignment_info=1`. ORT refused to create a
  CPU-only session for a one-node Relu graph with fallback disabled.
  A separate control allowed CPU placement. The ORT graph assignment API
  reported one CPU node and zero NPU nodes. Both audits returned
  `SilentCpuFallbackRefused`, even with identical test logits.
- Synthetic logits exercise maximum and mean absolute error, cosine similarity,
  first maximum and full order including ties. The maximum absolute errors
  allowed by default are 0.05 for INT8, 0.01 for BF16 and 0.12 for INT4.
  Tests check both sides of each bound, a custom inclusive bound, a cosine
  floor of 0.999, rank reversals, zero vectors, invalid sizes and nonfinite data.
- No inference batch ran. Physical quantized parity and provider-internal
  placement remain unmeasured. The [ub-5 record](../2026-12-29_item641-ub5-vitisai-npu/README.md)
  covers physical XDNA 1 with no Vitis AI provider on Linux. Neither record
  authorizes a model or supports a speed claim.

## Recheck

Build the three translation units below outside the checkout with C++20,
Catch2 v3 with its main, and the 1.32.0 SDK. Define `KR_AI_NPU_ORT` for the
live tests and link ONNX Runtime. Without that definition only the portable
policy tests run. Run the test binary with `--rng-seed 641 --colour-mode none`.

- `src/ai_npu.cpp`
- `src/ai_npu_ort_qual.cpp`
- `tests/test_item641_npu_ort_qual.cpp`

Windows used MSVC 19.52.37032 x64 with `/O2 /MD /DNDEBUG /EHsc /fp:strict /W4 /WX`,
external SDK headers and SetupAPI, Cfgmgr32 and DXCore. Put the matching
ORT DLL beside the executable. A PATH-only run selected system ORT 1.17.1.
The API guard now rejects it explicitly. Two seeded native runs gave identical
output. The same suite passed in the capability-free AppContainer from
`tools/ai_e2e_hardware_qa.py` with only the worker command changed in memory.
The container denied network access by policy. Windows calls were not traced.

WSL used GCC 13.3 and 14.2 with `-O3 -DNDEBUG -ffp-contract=off -Wall -Wextra -Werror`
and Clang 18.1.3 with `-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all`.
All builds passed 118 assertions in five cases. A separate GCC 14 build without
ORT passed 91 assertions in three cases. Under `strace -f -qq -e trace=network`
the GCC 13 run made zero network system calls. Clang at `-O0` with
`-fprofile-instr-generate -fcoverage-mapping`, llvm-profdata and llvm-cov
covered 127 of 128 Linux lines in `src/ai_npu_ort_qual.cpp` (99.22%).
The sole unexecuted line was the incompatible-runtime exception tested on Windows.

## Integration

Keep the live binding in the approved offline worker. Discover the local
inventory, disable ORT telemetry and call `prepare_npu_ort` with the live
environment. Only `PendingAudit` supplies options. Create the session with
those unchanged options and check `audit_npu_nodes` before inference.
Reject empty, CPU or foreign assignments. Compare synchronized logits from
that session with an independent FP32 CPU reference using `qualify_npu_ort`.
Reject exceptions and every result except `AvailableQualified`. Keep the
selector's existing model, memory, deadline and repeatability gates. On a
supported NPU also verify vendor compiler placement and hardware activity
before enabling the backend. ORT graph assignments alone cannot see work
delegated inside a provider.
