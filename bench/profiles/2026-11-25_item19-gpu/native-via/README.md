# Native Vulkan via-site experiment

An isolated build of CPU revision `cf53e5e` calls Vulkan inside `GridRouter::build_via_classes`. One shader evaluates the existing via disk for each interior site using the CPU's layer-combined free map, no-via map and pre-stamped mask restrictions. The original CPU search then consumes the returned bytes. Cells with an individual mask owner retain their CPU checks. The normal HyperRoute build does not include this integration.

Run `python integrate.py <separate-source-copy>` in this directory. In a Windows developer PowerShell with the Vulkan SDK, compile the shader with `glslc -O sites.comp -o sites.spv`, then build that source copy in Release with CMake, Ninja and Clang. The experiment uses `HR_VIA_SHADER` to supply the shader path; with it unset, the same executable runs the original CPU loop. Setting `HR_VIA_VERIFY` additionally compares every returned site with the CPU. The test build fails on an unavailable GPU or Vulkan error. The device and pipeline are reused across classes in a process; each class allocates and maps a coherent buffer, copies its input, submits one dispatch, waits and copies the packed sites back.

The [whole-route driver](route_ab.py) imports the repository's process timing, interleaving and canonical session hashing from `tools/ab_bench.py`. Place it alongside `sites.spv` and `build/hyperroute.exe`. Its arguments are the repository, the item 13 PC capture containing the DSNs and rule manifest, an unused results directory and the board names. It verifies the DSN hash and compares the canonical SES, connections, searches and expansions across variants and rounds. The PC build lives under `D:/hr-gpu-item19-a6b3dc2/native-via`.

## Complete routes on three boards

Three paired rounds per board on StudyPC, in fresh processes with the GPU started at first use. One route worker, large pages requested, Clang 23.1.6 Release, `cf53e5e`, Ryzen 9 9950X3D2 and Radeon RX 9070 XT. The machine was available for ordinary use. A project-rule-matched KiCad 10.0.8 import of each first-round GPU session on the Mac checked the resulting copper against its stripped input. Each canonical session hash matched every other round and the CPU control. [All 18 process runs](pc-routes.jsonl) · [KiCad counts and hashes](kicad.json)

| Board | CPU wall s, median [range] | GPU wall s, median [range] | Searches | Expansions | KiCad connections | New DRC errors |
|---|---:|---:|---:|---:|---:|---:|
| ecc83-pp | 0.260 [0.255–0.294] | 0.350 [0.349–0.445] | 35 | 51,968 | 20/20 | 0 |
| StickHub | 1.378 [1.359–1.591] | 1.531 [1.516–1.551] | 4,682 | 6,632,984 | 224/226 | 0 |
| video | 120.381 [119.558–122.011] | 122.204 [118.219–122.428] | 37,011 | 715,031,871 | 1,347/1,458 | 0 |

The cold GPU route took longer on ecc83-pp. The difference on video and StickHub was unresolved. This three-board screen falls short of item 19's 3× video target. A [29-board stage experiment](stages.md) tested starting the device early and separating the warm classification loop from whole preparation.
