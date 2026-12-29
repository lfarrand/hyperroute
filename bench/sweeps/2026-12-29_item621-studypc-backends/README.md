# Item 621. Local model checks on StudyPC

29 December 2026. The PC was **in use**. These results give no speed comparison.
The base commit was `2aabd609fec1310cdcc5c96ef9829025c93110ea`.
The [results](results.json) give the file digests, builds, device numbers, operations and output for each trial.

## Results

StudyPC ran Windows 11 Pro 10.0.26300 on an AMD Ryzen 9 9950X3D2.
The CPU probe found AVX2 and AVX512F.

DXGI adapter 0 and Vulkan0 identified the AMD Radeon RX 9070 XT.
The adapter LUID was 117674. The driver version was 32.0.33002.161.
HIP used a different device order. The same card was ROCm1.

| Trial | Result |
| --- | --- |
| Graph with 2 and 5 nodes | The CPU and DirectML gave equal float32 embeddings and scores. DirectML ran DmlFusedMatMul and MatMul. No operation used the CPU in either DirectML trace. |
| Graph with a determinant | DirectML ran the score operations. The CPU ran Det. The trace showed MemcpyFromHost. Strict mode refused the graph. |
| Invalid graph | The ONNX checker refused NotAnOperator. |
| GGUF CPU and Vulkan | Both gave "check the upper resistor" for token IDs 1, 301, 283. Both gave "compare the upper resistor" for 1, 301, 308. |
| GGUF HIP | Both prompts reached the 90 s limit. The worker stopped each process. No answer or trace qualified this device. |

The GGUF model has one transformer block and a vocabulary of 351 tokens.
The local fixture fits its output weights to four sentences from item 587.

The CPU used zero GPU layers. Vulkan reported two of two layers on the GPU.
The trace did not identify each kernel. Strict mode refuses this evidence.
This fixture checks execution. Item 587 still needs production weights and a separate quality check.

The ONNX build had no MIGraphX, legacy ROCm, OpenCL, Vulkan, CUDA or OpenVINO provider.
The Windows x64 Vulkan package had no OpenCL or SYCL device.
StudyPC has no NVIDIA or Intel GPU. No Mac or Linux device took part.
The MLX and Core ML package checks do not establish execution on an Apple GPU or ANE.

Peak memory means the Windows `PeakWorkingSetSize` of the ONNX process or the completion process.
It excludes separate GPU memory. Each Python audit recorded zero network attempts.
The audit cannot observe native socket calls. The native process used local files and offline mode.
A system trace of the full process tree remains open under item 620.

## Repeat the checks

1. Make an empty tool directory outside the tracked files. Use Python 3.12.
2. In that directory, make a virtual environment and install the optional test tools.

```powershell
py -3.12 -m venv venv
./venv/Scripts/python -m pip install numpy==2.6.0 onnx==1.24.0 onnxruntime-directml==1.24.4 gguf==0.19.0
```

3. Get both Windows x64 archives from [llama.cpp b13800](https://github.com/ggml-org/llama.cpp/releases/tag/b13800).
4. Check each SHA-256 digest. Extract the archives into the specified directories.

| Archive suffix | Directory | SHA-256 |
| --- | --- | --- |
| `win-vulkan-x64.zip` | `llama` | `cecb2f90529c985f5b77e02c87a3a676648b4389340748d8db9008f9fba46b12` |
| `win-rocm-10.0-x64.zip` | `hip-full` | `2cc373aec278efc89d8f8bb8f3aa4f81375a8a6e8253f06f4fe352f48bc43fd0` |

The HIP archive lacked `hipblas.dll`.
StudyPC supplied the dependencies from the local TheRock build (HIP 7.16.26363, `b2099a6b87`).
The [script](qualify.py) pins the complete package digests.

5. Copy the two directories `rocblas` and `hipblaslt` from the TheRock binary directory into `hip-full`.
6. Copy these DLLs from the same location into `hip-full`.

```text
hipblas.dll
rocblas.dll
rocsolver.dll
libhipblaslt.dll
libtensilelite-host.dll
origami.dll
```

7. Check the device numbers and the driver on StudyPC.
8. Set `$repo` to the repository directory. Run the script from the tool directory.

```powershell
$env:OPENBLAS_NUM_THREADS = "1"
./venv/Scripts/python "$repo/bench/sweeps/2026-12-29_item621-studypc-backends/qualify.py"
```

The script creates the two models and `results.json` in the tool directory.
The invalid graph replaces the valid graph at the end of the graph checks.
Do not add these model files or binary packages to Git.
