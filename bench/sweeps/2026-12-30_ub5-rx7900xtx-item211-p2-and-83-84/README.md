# Item 211 Part 2 and Items 83 and 84 on RDNA 3

**Measured on Linux ub-5, AMD Radeon RX 7900 XTX (gfx1100) — no StudyPC speed claim.**

Base `2829a362f608ff4308aba81e9cd347aa33ee9af8`. The [machine record](results.json)
contains all five samples, min, median, max, width, percentage spread, strict range
comparisons, common SHA-256 values and the two CLI dispatch reports.

**Close this hybrid for Item 211.** The 16-thread pool won both real
boards with disjoint ranges. On RP2350 the hybrid beat one worker but took
22% longer than the pool. It never beat the pool by median through 1,024
synthetic pads. The 256 and 1,024 ranges overlap, so those rows do not
resolve a win. No crossover was observed. The two real boards had four and
48 open pads. Larger counts in this record are synthetic.

**Parity passed for all three items.** All 12 cases produced five identical
HIP digest pairs with zero differences from the CPU reference. Item 83
selected 2,731 of 8,192 candidates. Item 84 certified 38,200 escape scores
and 320,000 layer scores across its passes. Both advisory operations were
slower than all tested CPU modes with disjoint ranges.

## Median times in milliseconds

| Work | CPU 1t | CPU 4t | CPU 16t | HIP with CPU | HIP vs 16t ranges |
| --- | ---: | ---: | ---: | ---: | --- |
| shared blocker 8 | 2.876 | — | 2.296 | 3.076 | CPU faster |
| shared blocker 16 | 5.475 | — | 4.240 | 6.003 | CPU faster |
| shared blocker 64 | 21.688 | — | 16.828 | 20.528 | CPU faster |
| shared blocker 128 | 44.427 | — | 35.598 | 43.148 | CPU faster |
| shared blocker 256 | 136.506 | — | 119.406 | 134.579 | overlap |
| shared blocker 512 | 292.254 | — | 256.027 | 282.262 | CPU faster |
| shared blocker 1024 | 640.101 | — | 563.977 | 608.402 | overlap |
| StickHub | 67.680 | — | 58.447 | 69.925 | CPU faster |
| rp2350_fpga_eensy_prePlane | 1445.790 | — | 830.860 | 1015.900 | CPU faster |
| 83 MIS | 1.487 | 1.664 | 2.162 | 4.849 | CPU faster |
| 84 carrier | 93.815 | 92.785 | 94.801 | 111.409 | CPU faster |

## What was measured

The host was a Ryzen 9 7940HS with 16 hardware threads, ROCm HIP 7.1 and
KiCad 10.0.9. Each case warmed each variant once. Odd rounds ran 1t, 4t
(83/84 only), 16t, HIP. Even rounds ran in reverse. Each HIP variant used
16 CPU threads where the board allowed. The one-pad board caps the requested
16 workers at two. We ran one benchmark at a time on ordinary pages and
paused the verification build. Other host activity was uncontrolled. Spread is
100 × (max − min) / median. Ranges must be strictly disjoint to claim separation.

### Item 211

Part 1 uses penalised weighted A* and exact geometry. A shortest unweighted
path could name different blockers. This experiment retains Part 1's worker
search, parent ties, track, diagonal, width and via tests, own-stamp exclusion
and second margin pass when no exact hit exists. The probe records accepted
directed grid steps, source terminals and target tree separately from the
per-vertex occupancy and (vertex, net) incidence of the canonical witness.
A disconnected sample alone cannot prove a board unroutable. Only the router
can make that determination.

HIP checks reachability over that sparse graph with one 128-thread block
per searched pad. All windows share a launch, grouped by dimensions.
The device counts occupied witness vertices, finds the first and reduces
the distinct incidences by net. The GPU receives no CPU totals. The test
requires the BFS verdict to agree with the search before applying GPU
counts. Output rows sort by (net ID, pad ID). For the CLI, board order
breaks equal forward counts and the existing serial reverse check restores
the final descending forward and reverse priorities, including reverse-only
blockers. The CPU retains stage wording and scoped proofs.

The timer is the router's whole `explain` phase, including CPU search, graph
capture and packing on the hybrid path, transfers, kernel, readback, merge,
reverse checks and scoped work. It excludes negotiation, CLI formatting and
hashing. Part 1 keeps the default 32-net batches. The hybrid gathers all
searched pads before serial checks. It needs additional memory proportional
to the accepted steps. This measures the hybrid algorithm. Weighted A* stays on the CPU. No default routing path
or build setting changes. The portable API uses CPU reachability and census
when the backend is null, unavailable, fails or is below the requested gate.
The tests force dispatch at one pad. The opt-in API's default gate of 64 is
a batching choice without a speed recommendation.

The synthetic DSNs isolate three nets behind one track throat per tile on
alternating front and back layers, with vias disabled. The singleton uses
two nets. Four complete nets keep 16 workers on the eight-pad board.
An additional four-layer graph suite exercises layer detours, sealed walls,
overlapping owners, duplicate hits, multiple window shapes, reverse input
order and an empty graph. Outside timing, a second launch poisons the reused
device allocation with `0xa5` before uploading the same snapshot.

StickHub used its project rules. The KRT RP2350 board used defaults.
Both were stripped and exported locally. StickHub has four blocked pads
on three nets. RP2350 has 20 blocked pads, seven static failures and 21
without terminals. The last group has no search in Part 1 and stays on CPU.
The 27 searches share one HIP launch. All 48 explanations count towards
report parity. DSN hashes include the export name and can differ between
exports.

We compared bytes against the 1t warm-up before hashing each timed HIP run.
The JSON slice starts at `"unrouted_details":` and stops immediately before
`"connections_not_attempted":`. Text starts at `unrouted connections, explained:`
and runs to EOF. Both real-board pairs also matched the uninstrumented
base executable and the [Part 1 record](../2026-12-28_item211-parallel-explain/results.json).
The repeat count covers all five rounds per case.

### Items 83 and 84

The pinned build and device checks allow gfx1201 only. The commands below
compile the existing kernels for gfx1100 and change the architecture literals
in temporary host copies. The device reports its real name and architecture.
Stock binaries still have the original selector. The native advice directory
contains a trigram example. The routing implementations are in `gpu_mis`
and `experiments/gpu_bga`.

* **83** times fixed-point baseline scoring, optional device dispatch and
  CPU-authoritative MIS selection, including transfers and verification.
  The two-corridor graph has 8,192 candidates, ties, implicit same-net
  exclusions and explicit edges across chunk boundaries. The test directly
  compares raw HIP scores and proposed membership with the certified result,
  checks independence and maximality, then compares canonical selected
  indices and all scores across modes. A separate `--gpu-mis --wide-batch`
  smoke test crosses the 2,048-candidate gate on the first router wave.
* **84** times the complete escape and layer solvers on the connected
  Item 84 carrier fixture, including enumeration, live CPU costs, certification
  and all HIP transfers. The fixture has 100 arrays of 10 × 10 balls,
  0.8 mm pitch, 5,000 nets and 16 layers. Each score is certified against
  the CPU. The digests cover ordered pad, escape layer and score triples,
  and the full assignment vector. Outside timing the CPU joins the 10,000
  escapes, verifies clearance and checks the existing golden copper digest.
  The separate two-array CLI run requires both escape and layer dispatches
  from `--gpu-escape-macros --escape-planner`.

Fixture construction, CLI smoke checks and post-solver hashes are outside
the 83/84 solver timers. The scope ends at the solvers. We made no KiCad DRC measurements.

## Qualification

The portable Catch2 suite ran with GCC 13.4 and 14.3 using
`-O3 -Wall -Wextra -Werror -ffp-contract=off` and with Clang 21 ASan
and UBSan. The live executable uses the same two GCC versions for the
new host and test units, with a shared GCC 14 router library and HIP
objects. LLVM line coverage of `src/unrouted_explain_gpu.cpp` was 114/114
in both the portable and live host checks. The portable decode fixture
supplies a known output row. Only real dispatches count for the live gate.
Both CLI flags and the poisoned second launch are required in the live suite.
Each live build passed all six cases (3,374 assertions). Both complete
network traces were empty. The two portable GCC runs also produced
empty traces. Tracing and sanitizers were separate from the timing runs.

## Reproduction

Run the following Bash block at the pinned tree plus these additions.
It uses GCC 13/14, Clang and LLVM 21, HIP, Ninja, CMake, strace, KiCad's
Python bindings and demos, nlohmann JSON and Catch2 3.7.1. We unpacked the
distribution's libcatch2-dev package into `out/deps` with `dpkg-deb -x`.
All dependencies must already be local. No build system changes are needed.
The temporary copies expose the private search predicates at the pool join.
The test fails on a missing device dispatch, changed report or rejected score.


```bash
set -eu
mkdir -p out/tmp
export TMPDIR=$PWD/out/tmp ROCR_VISIBLE_DEVICES=0
cmake -S . -B out/core -G Ninja -DCMAKE_CXX_COMPILER=g++-14 -DKR_BUILD_TESTS=OFF \
    -DKR_WERROR=ON -DCMAKE_BUILD_TYPE=Release
ninja -C out/core -j8 kr_core
demos=$(dirname "$(dirname "$(command -v kicad-cli)")")/share/kicad/demos
python3 tools/kicad_roundtrip.py prepare "$demos/stickhub/StickHub.kicad_pcb" out/StickHub
b=rp2350_fpga_eensy_prePlane
python3 tools/kicad_roundtrip.py prepare "bench/corpus/krt/$b.kicad_pcb" "out/$b"
cat >out/env <<'END'
export TMPDIR=$PWD/out/tmp ROCR_VISIBLE_DEVICES=0
flags="-std=c++20 -O3 -Wall -Wextra -Werror -ffp-contract=off -DNDEBUG -DKR_EXACT_SIMD_X86_64=1 -Iinclude -Isrc -Iout/core/generated -Iout/deps/usr/include -Iexperiments/gpu_bga"
lib="out/core/libkr_core.a out/core/libkr_worker_io.a -Lout/deps/usr/lib -lCatch2Main -lCatch2 -l:libstdc++.so.6 -pthread -ldl"
hip="-std=c++20 -O3 -ffp-contract=off --offload-arch=gfx1100 -Iinclude -Isrc"
test=tests/test_item211_part2_and_83_84_amd_gpu.cpp
END
cat >out/legacy <<'END'
set -e
source out/env
for i in gpu_mis gpu_bga_escape; do
  sed s/gfx1201/gfx1100/g src/$i.cpp >out/$i.cpp
  g++-14 $flags -DKR_ENABLE_GPU_MIS_HIP=1 -c out/$i.cpp -o out/$i.o
done
g++-14 $flags -DKR_GPU_ESCAPE_MACROS=1 -c src/router_escape.cpp -o out/router_escape.o
hipcc $hip -c src/gpu_mis_hip.hip -o out/mis.o
hipcc $hip -c experiments/gpu_bga/scores.hip -o out/scores.o
END
cat >out/inject.py <<'END'
from pathlib import Path
def load(name):
    return '#include "kr/unrouted_explain_gpu.hpp"\nnamespace probe211 = kr::explain::probe;\n' + Path('src',name+'.cpp').read_text()
def save(name,s):
    Path('out',name+'.cpp').write_text(s)
s=load('router_search')
for parent in ['from','n']:
    a='nr.parent = '+parent+';'
    assert s.count(a)==(1 if parent=='from' else 8)
    s=s.replace(a,a+' if (probe211::current) probe211::current->steps.emplace_back('+parent+', nb);')
save('router_search',s)
s=load('router')
a='const bool found = p.fanout ? false'
s=s.replace(a,'''if (probe211::worker) {
            auto& c = probe211::worker->emplace_back();
            c.index = out.size();
            c.pad.id = bn.pads[k];
            c.pad.window = {nx_, ny_, nl_};
            c.sources = p.terms[k];
            c.targets = tree;
            probe211::current = &c;
        }
        '''+a)
a='route_connection(cx, net, p.terms[k], tree, path));'
s=s.replace(a,a+'\n        if (!found) probe211::current = nullptr;')
a='explain_path(cx, net, path, narrow, e, &grid_cells);'
s=s.replace(a,a+'\n        probe211::current = nullptr;')
a='e.conflict_cells = static_cast<int>(bad.size());'
s=s.replace(a,'''if (auto* c = probe211::current) {
        c->pad.occupied.resize(path.size());
        for (int k : bad) c->pad.occupied[k] = 1;
    } else '''+a)
s=s.replace('++covered;', '''if (probe211::current) probe211::current->pad.hits.push_back({static_cast<unsigned>(ks), static_cast<int>(other)});
                    else ++covered;''')
s=s.replace('if (cells.empty()) scan_blockers(m_);','if (cells.empty() && (!probe211::current || probe211::current->pad.hits.empty())) scan_blockers(m_);')
save('router',s)
s=load('unrouted_explain_pool')
s=s.replace('const std::size_t limit = pooled ?', 'const std::size_t limit = probe211::active && pooled ? todo.size() : pooled ?')
s=s.replace('if (pooled) {','std::vector<std::vector<probe211::Capture>> captures(probe211::active ? count : 0);\n        if (pooled) {')
s=s.replace('explain_net(cx, job);','''if (probe211::active) probe211::worker = &captures[index];
                    explain_net(cx, job);
                    probe211::worker = nullptr;''')
s=s.replace('commit_search_tables();','''commit_search_tables();
            if (probe211::active) {
                std::vector<std::vector<UnroutedExplain>*> reports;
                for (std::size_t i = first; i < first+count; ++i) reports.push_back(&todo[i].explanations);
                probe211::reduce(b_, captures, reports);
            }''')
save('unrouted_explain_pool',s)
END
cat >out/overlay <<'END'
set -e
source out/env
python3 out/inject.py
hipcc $hip -Wall -Wextra -Werror -c experiments/native_gpu/unrouted_explain_hip.hip -o out/explain.o
for i in unrouted_explain_pool router router_search; do
  g++-14 $flags -DKR_EXPLAIN_PROBE -c out/$i.cpp -o out/$i.o &
  pids+=($!)
done
for pid in "${pids[@]}"; do wait "$pid"; done
END
cat >out/live <<'END'
set -e
source out/env
cc=${1:-g++-14}
$cc $flags -DKR_EXPLAIN_PROBE -c $test -o out/tests-$cc.o
$cc $flags -c src/unrouted_explain_gpu.cpp -o out/host-$cc.o
$cc out/tests-$cc.o out/host-$cc.o out/{gpu_mis,gpu_bga_escape,router_escape,mis,scores,router,router_search,unrouted_explain_pool,explain}.o $lib -lamdhip64 -o out/live-$cc
END
cat >out/portable <<'END'
set -e
source out/env
for cc in g++-13 g++-14 clang++; do
  extra=
  if [ "$cc" = clang++ ]; then extra="-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fprofile-instr-generate -fcoverage-mapping"; fi
  $cc $flags $extra -ffunction-sections -fdata-sections -Wl,--gc-sections $test src/unrouted_explain_gpu.cpp src/unrouted_explain_pool.cpp -Lout/deps/usr/lib -lCatch2Main -lCatch2 -l:libstdc++.so.6 -pthread -o out/test-$cc
  LLVM_PROFILE_FILE=out/cpu.profraw out/test-$cc
done
END
cat >out/coverage <<'END'
set -e
source out/env
opts="-fprofile-instr-generate -fcoverage-mapping"
clang++ $flags $opts -c src/unrouted_explain_gpu.cpp -o out/covhost.o
clang++ $opts out/tests-g++-14.o out/covhost.o out/{gpu_mis,gpu_bga_escape,router_escape,mis,scores,router,router_search,unrouted_explain_pool,explain}.o $lib -lamdhip64 -o out/coverage-live
LLVM_PROFILE_FILE=out/live.profraw out/coverage-live '211 irregular*,211 validates*'
llvm-profdata merge -sparse out/{live,cpu}.profraw -o out/all.profdata
llvm-cov report out/coverage-live -instr-profile=out/all.profdata src/unrouted_explain_gpu.cpp
END
cat >out/testsrun <<'END'
set -eu
source out/env
bash out/portable &
portable=$!
bash out/legacy &
legacy=$!
bash out/overlay
wait "$legacy"
wait "$portable"
bash out/live g++-13 &
gcc13=$!
bash out/live g++-14
wait "$gcc13"
for cc in g++-13 g++-14; do
  strace -f -qq --seccomp-bpf -e trace=network -o "out/$cc.trace" "out/live-$cc"
  if grep -E 'AF_INET|AF_PACKET' "out/$cc.trace"; then exit 1; fi
done
bash out/coverage
END
bash out/testsrun
```

Run the timing block separately without tracing or concurrent builds.
Each `RESULT` line includes the five raw samples and five digest pairs.
The table omits the two-worker singleton, which is included in the JSON.

```bash
source out/env
KR_SWEEP=1 out/live-g++-14
```
