# Precomputing clearance checks for forward A*

A complete video route asked the default-class edge cache 31,841,874 times and issued 1,868,071 exact CPU geometry queries. This experiment sends the static obstacles and the grid's edge-slot index to Vulkan once during preparation. For each directed edge near an obstacle, a GPU thread compares its endpoints against conservative inner and outer obstacle rectangles. A definite hit and all possible hits must agree on their owner, or two definite blockers must already make the edge impassable. An ambiguous result leaves the CPU cache entry unknown, so the ordinary exact query runs on first use. Holes and unsupported polygons have an outer bound only. The shader works on integer grid bounds computed on the CPU.

Three boards, one route worker, large pages requested, `cf53e5e`, Clang 23.1.6 Release. The PC was available for ordinary use. A separate verification route checked each certificate that the running router actually needed against an exact CPU query before accepting it for the measurements. Three rotated pairs of fresh processes followed. Every route produced the same session hash as the [KiCad-checked outputs](../native-via/kicad.json) and preserved expansions, searches and connections. The GPU times include preparing bounds, device startup, transfers, dispatch, filling the CPU cache, and the rest of routing. [PC samples](pc.jsonl)

| Board | Exact CPU queries in control | Queries answered by GPU certificate | CPU wall s, median [range] | GPU wall s, median [range] |
|---|---:|---:|---:|---:|
| ecc83-pp | 7,707 | 4,094 (53.1%) | 0.101 [0.039–0.101] | 0.248 [0.238–0.852] |
| StickHub | 102,101 | 18,705 (18.3%) | 1.292 [1.268–1.314] | 1.473 [1.417–3.738] |
| video | 1,868,071 | 647,704 (34.7%) | 118.354 [117.942–121.438] | 120.087 [119.019–121.284] |

The reduction in exact queries is reproducible. The video wall-time ranges overlap, and the two smaller boards took longer with the GPU. This is a screen of three boards. Its 3× video target remains unmet.

To reproduce, run `python integrate.py <separate-cf53e5e-source>` with the adjacent native-via directory present, compile `glslc -O edges.comp -o edges.spv`, and build that source tree in Release in `build`. From the directory containing the shader and `build/hyperroute.exe`, run `python route_ab.py <repo> <PC-input-capture> <new-output-directory> ecc83-pp StickHub video`. One shader thread writes eight directional slots for each near cell. The experimental buffer must fit the adapter's maximum storage buffer range.
