# Item 641 on ub-5, 29 December 2026

**Blocked at the Linux execution provider.** AMD XRT detected and validated the
physical NPU on the running kernel. The isolated Python interpreter reported
only `AzureExecutionProvider` and `CPUExecutionProvider`. No Tier 2 graph was
exported, compiled or run. There were zero inference sessions and zero batches.
Offloaded node counts, ORT profiles, output hashes, numerical errors, ranking
agreement and repeatability remain unmeasured. Zero CPU fallback is unproven.

## Evidence

| Check | Observation |
| --- | --- |
| Host | Ubuntu 26.04.1 LTS, Linux 7.0.0-56-generic, Ryzen 9 7940HS (Phoenix) |
| NPU | XDNA 1, `0000:c8:00.1`, `1022:1502` rev 00, RyzenAI-npu1, aie2 6x5 |
| Driver | In-tree amdxdna, srcversion `164AA59DE545F6F8216470A`, firmware 1.5.5.391 |
| Device access | `/dev/accel/accel0`, root:render, 0660 with ACL, user in render. Traced open returned fd 3 during XRT examination. |
| Ubuntu XRT | 1:2.21.75+dfsg-4, Boost 1.90.0-6ubuntu1, Phoenix validation archive from Xilinx VTD. Examine, latency and throughput tests passed. |
| AMD Ryzen AI 1.9.0 driver archive | XRT 2.26.89, xrt_plugin-amdxdna 2.26.260102.59.release, Boost 1.83.0-2.1ubuntu3. Examine and both validation tests passed in default mode. |
| Host ORT | libonnxruntime1.23 and libonnxruntime-providers 1.23.2+dfsg-6ubuntu1, DNNL and shared libraries. No Python binding in system Python 3.14.4. |
| Isolated Python | CPython 3.12.14, stock ONNX Runtime 1.32.0, ONNX 1.24.0. Quantization module import succeeded after installing ONNX. Vitis AI EP absent. |
| HyperRoute | `--ai-npus` returned identical JSON before and after XRT setup. Driver ready, provider none, status and fallback reason runtime_unavailable, qualified false, every workload ineligible. |

[results.json](results.json) contains the live JSON and host audit. The existing
Item 641 GCC binary came from `/tmp/hr641-gcc`. Its source checkout was at
`efb20ba98480d9e1f3f163a877d2cb117d8e4649`. The NPU header, discovery and
`src/ai_device_select.cpp` matched the fetched base
`9f5214c32466672582064fc78fe53c24151950f3`. No C++ defect surfaced.
XRT self-tests exercise the device independently of ONNX. No speed claim follows.

## Why installation stopped

- AMD's [APU table](https://ryzenai.docs.amd.com/en/latest/app_development.html)
  assigns this PCI ID to PHX/HPT. Its [1.9.0 Linux guide](https://ryzenai.docs.amd.com/en/latest/linux.html)
  says “Linux support is available on newer consumer APUs, beginning with Strix Point,
  and on newer embedded APUs, beginning with Ryzen™ AI Embedded P100.”
  [1.8](https://ryzenai.docs.amd.com/en/1.8/linux.html) gives the same boundary.
  [1.7.1](https://ryzenai.docs.amd.com/en/1.7.1/linux.html) and
  [1.6.1](https://ryzenai.docs.amd.com/en/1.6.1/linux.html) name STX and KRK.
  The 1.9.0 guide specifies Ubuntu 24.04 LTS, kernel >= 6.10 and Python 3.12.x.
  A kernel downgrade alone cannot change the APU support boundary.
- [Model deployment](https://ryzenai.docs.amd.com/en/latest/modelrun.html)
  restricts BF16 to STX/KRK or newer. The PHX/HPT INT8 recipe uses target
  `X1` and `voe-4.0-win_amd64\xclbins\phoenix\4x4.xclbin`. This Windows
  path does not establish Linux support. No matching Linux PHX runtime,
  `vaip_config.json` or VAIP library was identified. No provider options or
  cache directory were fabricated.
- The [1.9.0 setup script](https://download.amd.com/opendownload/RyzenAI/1.9.0/setup_ryzen_ai.sh)
  references bundled `onnxruntime-vitisai` and `voe` and requires explicit
  [license acceptance](https://ryzenai.docs.amd.com/en/latest/licenses.html).
  Public installer URLs responded to HEAD. No license was accepted, installer
  run or authenticated portal entered. PyPI returned 404 for
  `onnxruntime-vitisai` and `onnxruntime-providers-ryzenai`. Its `voe`
  1.5.0.dev20250602211920 describes itself as a dummy, and `vaip` 3.1 is a
  Vertex AI SDK. AMD Quark 0.14.1 provides quantization. None supplies the
  missing Linux Phoenix EP.

**Action needed.** For this exact host and OS, obtain AMD confirmation and
licensed Linux x86-64 PHX support with compatible ORT/VOE wheels, libraries,
X1 device binary and configuration. Have the license holder review the terms.
Alternatively authorize a different test target, either a supported Strix Point
or newer Linux machine on AMD's documented stack, or a separate supported
Windows Phoenix installation for INT8. Neither qualifies Linux Phoenix.
On a supported setup require independent CPU references, two fresh NPU
sessions over 256 or more identical batches, compiler placement counts
(including any VITIS_EP_CPU work), ORT kernel traces and concurrent hardware
evidence before reporting parity.

## Recheck

[commands.md](commands.md) records the shell probes, download locations, errors
and local extraction steps. Both sets of debs were unpacked with `dpkg-deb -x`
inside `~/hr-npu-vitisai`. No package hooks, DKMS, module changes, reboot,
training directory writes or changes to existing virtual environments were needed.
The only privileged operation affecting runtime settings was a noninteractive
`prlimit` on each disposable diagnostic shell. At the inherited 8 MiB limit,
a 64 MiB MAP_LOCKED request returned EAGAIN. With a 256 MiB per-process limit,
both XRT versions passed. The parent limit remained 8 MiB. See the
[driver FAQ](https://github.com/amd/xdna-driver#q-how-to-allocate-huge-size-bo).

From the sweep directory, `python3 verify.py` checks the saved observation
offline. To repeat the live diagnostic on ub-5, use the existing workspace and
a disposable Bash shell with sufficient memlock. The live check returns 2 for
the confirmed blocker, 1 for errors or changed evidence. It never creates a
model session or accepts a provider list as proof of offload.

```bash
export SWEEP="$PWD"
(
  cd "$HOME/hr-npu-vitisai" || exit 1
  sudo -n /usr/bin/prlimit --pid "$BASHPID" --memlock=268435456:268435456 || exit 1
  export XILINX_XRT="$PWD/amd/root/opt/xilinx/xrt"
  export PATH="$XILINX_XRT/bin/unwrapped:$PATH"
  export LD_LIBRARY_PATH="$XILINX_XRT/lib:$PWD/amd/root/usr/lib/x86_64-linux-gnu"
  export HOME="$PWD/home" TMPDIR="$PWD/tmp" XDG_CACHE_HOME="$PWD/cache"
  export XDG_DATA_HOME="$PWD/home/.local/share"
  venv/bin/python -B "$SWEEP/verify.py" --live /tmp/hr641-gcc/hyperroute
)
```
