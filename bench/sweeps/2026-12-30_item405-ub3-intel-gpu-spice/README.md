# Item 405 · Intel ADL-N fallback on ub-3 · 2026-12-30

**HyperRoute detected missing FP64 support and returned the complete CPU trace.**
The Intel-only Vulkan probe found `Intel(R) Graphics (ADL-N)` (8086:46d1),
Vulkan 1.4.354, Mesa 26.2.4-1ubuntu1~26.04.1, subgroup size 32 and
`shaderFloat64=false`. The live ladder requests had no injected limits. Each returned
`NoFloat64` with `Vulkan shaderFloat64 is unavailable` before any compute
dispatch. No FP32 solve ran.

Both R+C+CC ladders (14,000 and 35,000 nodes) used the Item 405 drive and
probes at 1–4 ps. Each of five processes requested PCG limits 0, 1 and 32.
All 30 returned traces matched both default and explicit CPU PEX replay
(symmetric sparse LDLᵀ) byte for byte, **0.0 V** maximum error. All five
combined SHA-256 hashes matched. The CLI also produced identical default and
explicit native reports. [Results](results.json) include the raw CPU samples
and independent deck errors in probe order.

## Independent references

Worst probe across both ladders, with adaptive KLU samples interpolated to
the four fixed steps. The [AMD runs](../2026-12-28_item405-spice-gpu/README.md)
used FP64. The Intel row measures the CPU fallback against the same references.

| Device | Returned path | Sparse LU peak (V) | KLU version | KLU RMS (mV) | KLU peak (mV) |
| --- | --- | ---: | ---: | ---: | ---: |
| Intel ADL-N | CPU fallback | 4.337e-19 | 45.2 | 0.304068 | 0.405843 |
| AMD RX 9070 XT | Vulkan FP64 | 4.337e-19 | 47 | 0.304059 | 0.405823 |
| AMD RX 7900 XTX | Vulkan FP64 | 4.337e-19 | 45.2 | 0.304068 | 0.405843 |
| AMD Radeon 780M | Vulkan FP64 | 4.337e-19 | 45.2 | 0.304068 | 0.405843 |

The KLU limits are 1 mV RMS and 5 mV peak. Intel FP64 execution on capable
hardware, NVIDIA cuDSS and exclusive StudyPC 2× timing remain open.

## Reproduction

Base `2829a362f608ff4308aba81e9cd347aa33ee9af8`, GCC 15.2 Release
(`-O3 -DNDEBUG -ffp-contract=off`), Catch2 3.7.1 and KLU-enabled ngspice 45.2.
Run from the repository root with render access. On ub-3 the test processes
had the render group and a private temporary filesystem for ngspice because
the host temporary volume was at quota. The build directory was disk-backed.
The cuDSS configure probe found no library.

```bash
B=/tmp/hr405-intel-build
export TMPDIR="$B" CCACHE_BASEDIR="$PWD"
mkdir -p "$B"
cmake -S . -B "$B" -G Ninja -DCMAKE_BUILD_TYPE=Release -DKR_BUILD_GUI=OFF \
  -DKR_BUILD_TESTS=ON -DKR_SPICE_VULKAN=ON -DKR_SPICE_CUDSS=ON -DKR_WERROR=ON \
  -DCMAKE_CXX_COMPILER_LAUNCHER=ccache -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cmake --build "$B" --target kr_tests hyperroute -j4
unset DISPLAY WAYLAND_DISPLAY XDG_RUNTIME_DIR KR_REQUIRE_SPICE_VULKAN
export VK_DRIVER_FILES=/usr/share/vulkan/icd.d/intel_icd.json
export KR_SPICE_DEVICE=ADL-N KR_TEST_NGSPICE=1 KR_SPICE_REPORT=1
trace_live() {
  local log=$1
  shift
  strace -f -qq -e trace=%network -e signal=none -o "$B/$log.net" "$@"
}
trace_live intel vulkaninfo > "$B/probe-intel.txt"
trace_live item "$B/tests/kr_tests" '[spice_gpu],[sparse_lu],[golden]' --rng-seed 405
trace_live all "$B/tests/kr_tests" '*spice*,[spice_gpu],[spice_sim],[ngspice],[item640],[sparse_lu],[sparse_sweep],[item636],[sparse_lu_accelerate],[gpu_capability],[pex_extract],[schematic_sweeps],[em3d_macromodel],[ibis],[mlcc],[item407]' --rng-seed 405
python3 -m unittest tests/python/test_item405_intel_spice_record.py
```

The original filter passed **47/47 cases** (2,574 assertions). The broader
SPICE filter passed **150/150** (38,374 assertions), including all seven
GPU tests and all 40 `[spice_sim]` cases. The filters overlap. Both include the
small schematic, extracted board and simulated preflight refusals. The Vulkan probe, both filters,
five API runs and six CLI runs recorded zero network syscalls across all
traced processes.

<details>
<summary>Repeat the API and CLI checks</summary>

The CLI exposes the native and external deck engines. This temporary driver
uses the test's own ladder, ramp and deck builder to exercise the Vulkan API
in the same Release core. Hash the six traces in size then iteration order,
with each trace containing two rows of four little-endian binary64 voltages.

```bash
set -e
{
  echo '#include "kr/pex_extract.hpp"'
  echo '#include "kr/spice_gpu.hpp"'
  echo '#include <fstream>'
  echo '#include <iostream>'
  echo '#include <sstream>'
  echo 'using namespace kr;'
  sed -n '/^PexResult ladder(/,/^}/p; /^SpiceTransient ramp(/,/^}/p' tests/test_spice_gpu.cpp
  cat <<'CPP'
int main() {
    for (int n : {14000, 35000}) {
        auto p = ladder(n);
        auto t = ramp();
        auto stem = std::to_string(n);
CPP
  sed -n '/^    std::ostringstream deck;/,/^    for (const auto& name : t.probes)/p' tests/test_spice_gpu.cpp
  cat <<'CPP'
        std::ofstream(stem + ".cir") << deck.str() << '\n';
        if (t.backend != SpiceBackend::Cpu || t.device_limits) return 1;
        auto save = [&](std::string suffix, SpiceRefusal expected) {
            auto r = simulate_pex_transient(p, t);
            if (r.used != SpiceBackend::Cpu || r.refusal != expected ||
                r.vulkan_factorizations || r.pcg_solves || r.direct_solves != 4 ||
                r.volts.size() != 2) throw std::runtime_error("unexpected solver");
            std::cout << stem << suffix << " CPU " << r.diagnostic << '\n';
            std::ofstream out(stem + suffix, std::ios::binary);
            for (auto& row : r.volts) {
                if (row.size() != 4) throw std::runtime_error("incomplete probe");
                out.write(reinterpret_cast<const char*>(row.data()), 4 * sizeof(double));
            }
            out.close();
            if (!out) throw std::runtime_error("write failed");
        };
        save(".default", SpiceRefusal::None);
        t.backend = SpiceBackend::Cpu;
        save(".cpu", SpiceRefusal::None);
        t.backend = SpiceBackend::Vulkan;
        for (auto limit : {0, 1, 32}) {
            t.pcg_iterations = limit;
            save(".vk" + std::to_string(limit), SpiceRefusal::NoFloat64);
        }
    }
}
CPP
} > "$B/probe.cpp"
c++ -std=c++20 -O3 -DNDEBUG -ffp-contract=off -Iinclude "$B/probe.cpp" "$B/libkr_core.a" -lvulkan -o "$B/probe"
cd "$B"
for i in 1 2 3 4 5; do
  mkdir -p "run$i"
  (
    cd "run$i"
    trace_live "api$i" ../probe > probe.log
    for n in 14000 35000; do
      for suffix in cpu vk0 vk1 vk32; do cmp "$n.default" "$n.$suffix"; done
    done
    cat 14000.vk{0,1,32} 35000.vk{0,1,32} | sha256sum > waves.sha256
    cat waves.sha256
  )
done
cd "$B/run1"
for n in 14000 35000; do
  trace_live "$n.default" "$B/hyperroute" --spice "$n.cir" --report "$n.default.json"
  for engine in native ngspice; do
    trace_live "$n.$engine" "$B/hyperroute" --spice "$n.cir" --spice-engine "$engine" --report "$n.$engine.json"
  done
  cmp "$n.default.json" "$n.native.json"
done
wc -l "$B"/{intel,item,all,api{1,2,3,4,5},14000.*,35000.*}.net
```

</details>
