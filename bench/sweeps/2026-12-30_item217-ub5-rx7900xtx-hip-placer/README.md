# Item 217 on ub-5 · 30 December 2026

This is a functional and repeatability check on Linux x86-64 with KiCad 10.0.9.
Item 217 remains in progress. StudyPC owns the equal-time placement corpus gate.
The pinned base is `2829a362f608ff4308aba81e9cd347aa33ee9af8`.

| Board | HIP start (0-based) | Routed | Vias | Length (mm) | Expansions | Identical PCB and report | DRC errors | Unconnected |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| reuse-target | 7 | 3/3 | 0 | 40.5012 | 1,878 | 5/5 | 0 | 0 |
| ecc83-pp | 4 | 20/20 | 0 | 285.5700 | 100,801 | 5/5 | 0 | 0 |
| dense | 7 | 12/12 | 0 | 63.6860 | 25,743 | 5/5 | 0 | 0 |

The RX 7900 XTX ran eight starts, 120 steps and two 16 × 16 density grids per
start. A 64-thread block owns one start. The two Wave32 waves synchronize
after summing each grid and after writing the next poses. A single dispatch
uses two pose ranges in VRAM. Only the final poses return to the host.

The CPU legalized and scored all eight starts on each board. It checked fixed
poses, outlines, hard rules and same-side courtyards before routing. The
existing one-round loop checked the written poses and routed copper. Item 46
prefers more connections, then fewer vias, then less wire. The retained route
supplies the expansion count. The default CPU placer used zero vias and less
wire on reuse-target and dense. On ecc83-pp it used one via and 276.0231 mm.

## Evidence

- [results.json](results.json) records every SHA-256 pair, including the
  unchanged CPU default in both standalone builds. Each HIP run used one
  router thread for the first three trials and four for the last two.
  The portable grid gave the same PCB bytes. Its fallback reason is explicit.
- HIP 7.1 reported `AMD Radeon RX 7900 XTX`, `gfx1100`, driver `70152801`,
  `totalGlobalMem` 25753026560 bytes and `multiProcessorCount` 48. The
  integrated Radeon 780M (`gfx1103`) was excluded. Automatic selection and
  the `--device-name` substring selected the same adapter. An additional
  four-thread run on each board reversed the device order and selected the
  discrete card at ordinal 1 with the same PCB and report hashes.
- For reversed order, build both images. On this ROCm installation the loader
  can fail in `hipLaunchKernel` with only a gfx1100 image and the APU first.
  The host now checks kernel attributes before dispatch. With that order the
  single-image build reports an invalid kernel file and takes the CPU path.
  The five primary trials used gfx1100 alone in normal order. All recorded
  live trials require the HIP variant and reject fallback.
- KiCad prepared the installed ecc83-pp demo without tracks, vias or pours.
  Its project rules matched the original SHA-256. The original demo and
  automatic planes were refused before writing. The dense fixture has 24 probes,
  eight on the back, a locked TP1 and a hard fence for TP2 through TP4.
- The sweep checked each distinct PCB with zone refill and error severity.
  It intersected same-side KiCad courtyard polygons and checked pads against
  the outline. Every board had zero overlaps, off-board pads, hard-rule
  failures and verifier violations. The placement processes and live Catch2
  suite made zero network calls under strace, including child threads.
- GCC 13 and 14 passed the portable tests with release warnings as errors.
  Clang 21 ASan and UBSan passed the portable host and tests. LLVM covered
  182/182 executable host lines in the live build. This excludes device code.
  An extra live sanitizer experiment reported 5,160 bytes in 90 allocations
  at process exit in the HIP/HSA runtime. A separate one-integer HIP kernel
  with no placer code reproduced the same allocation counts and sizes.

## Standalone build

Run from the repository root with a local Catch2 v3.7.1 checkout in
`CATCH2_SRC` (absolute path without spaces). The unchanged CMake target gives
the default baseline. Only the standalone loop object redirects the grid call.
The test translation unit supplies a CLI adapter under `KR_ITEM217_CLI`.
Production integration should call `kr::hip_placer::place` at the existing grid
dispatch after the pour and plane checks, pass the optional name filter in
`GpuPlacerOptions::device`, and carry `Result::adapter` into the report.
Keep the CPU default and build the HIP translation unit only on request.

```bash
set -eu
: "${CATCH2_SRC:?set CATCH2_SRC to a local Catch2 v3.7.1 source tree}"
for v in 14 13; do
    b=out/build
    if [ "$v" = 13 ]; then b=out/b13; fi
    cmake -S . -B "$b" -G Ninja -DCMAKE_CXX_COMPILER=g++-$v -DCMAKE_BUILD_TYPE=Release \
        -DKR_WERROR=ON -DFETCHCONTENT_FULLY_DISCONNECTED=ON \
        -DFETCHCONTENT_SOURCE_DIR_CATCH2="$CATCH2_SRC" -DKR_BUILD_TESTS=ON
    cmake --build "$b" --target hyperroute Catch2WithMain -j10
    deps="$b/_deps/catch2-build"
    f="-std=c++20 -O3 -DNDEBUG -Wall -Wextra -Werror -Iinclude -ffp-contract=off"
    t=tests/test_item217_hip_placer.cpp
    h=src/placer_hip.cpp
    inc="-I$CATCH2_SRC/src -I$deps/generated-includes"
    lib="$b/libkr_core.a $b/libkr_worker_io.a"
    catch="$deps/src/libCatch2Main.a $deps/src/libCatch2.a"
    g++-$v $f $inc "$t" "$h" $lib $catch -o out/gcc$v
    out/gcc$v
    if [ "$v" = 13 ]; then continue; fi

    g++-14 $f -DKR_EXACT_SIMD_X86_64=1 -I"$b/generated" -Isrc -Dplace_board_gpu=item217_grid \
        -c src/place_route_loop.cpp -o out/loop.o
    g++-14 $f -DKR_ITEM217_CLI "$t" "$h" out/loop.o $lib -o out/portable
    g++-14 $f -DKR_HIP_PLACER -c "$h" -o out/host.o
    for image in live dual; do
        extra=
        if [ "$image" = dual ]; then extra=--offload-arch=gfx1103; fi
        hipcc --offload-arch=gfx1100 $extra $f -c src/placer_hip_kernels.hip -o out/$image.o
        g++-14 $f -DKR_ITEM217_CLI "$t" out/host.o out/$image.o out/loop.o $lib -lamdhip64 -o out/$image
    done
    g++-14 $f $inc -DKR_HIP_PLACER "$t" out/host.o out/live.o $lib $catch -lamdhip64 -o out/test-hip
    strace -qq -f -e trace=network -o out/network.trace out/test-hip
    test ! -s out/network.trace
    clang++-21 $f $inc -O1 -fsanitize=address,undefined -fno-sanitize-recover=all \
        -fno-omit-frame-pointer "$t" "$h" $lib $catch -o out/san
    out/san
    clang++-21 $f $inc -O0 -DKR_HIP_PLACER -fprofile-instr-generate -fcoverage-mapping \
        "$t" "$h" out/live.o $lib $catch -lamdhip64 -o out/cov
    LLVM_PROFILE_FILE=out/test.profraw out/cov
    llvm-profdata-21 merge -sparse out/test.profraw -o out/test.profdata
    llvm-cov-21 report out/cov -instr-profile=out/test.profdata "$h"
done
```

## Reproduce the sweep

Run the following Python block with the system KiCad Python interpreter
from the repository root. For example, extract the block and compare it
with the checked-in data using these commands.

```sh
sweep=bench/sweeps/2026-12-30_item217-ub5-rx7900xtx-hip-placer
sed -n '/^```python$/,/^```$/p' "$sweep/README.md" | sed '1d;$d' >out/check.py
/usr/bin/python3 out/check.py >out/results.json && diff -u "$sweep/results.json" out/results.json
```

```python
from pathlib import Path
import json
root = Path("out")
dense = root / "dense.kicad_pcb"
with dense.open("w") as f:
    print("""(kicad_pcb (version 20260206) (generator "pcbnew")
(layers (0 "F.Cu" signal) (2 "B.Cu" signal) (1 "F.Mask" user) (3 "B.Mask" user)
 (25 "Edge.Cuts" user) (31 "F.CrtYd" user) (29 "B.CrtYd" user)
 (35 "F.Fab" user) (33 "B.Fab" user))
(gr_rect (start 10 10) (end 34 28)
 (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts"))""", file=f)
    for i in range(24):
        side = "B" if i >= 16 else "F"
        lock = "(locked yes)" if i == 0 else ""
        print(f"""(footprint "Test:Probe" (layer "{side}.Cu") {lock}
 (uuid "00000000-0000-4000-8000-{i+1:012d}") (at {12+i%6*4} {12+i//6*4})
 (property "Reference" "TP{i+1}" (at 0 -2) (layer "{side}.Fab") (hide yes))
 (property "Value" "Probe" (at 0 2) (layer "{side}.Fab") (hide yes))
 (fp_rect (start -1.5 -1.25) (end 1.5 1.25)
  (stroke (width 0.05) (type default)) (fill no) (layer "{side}.CrtYd"))
 (pad "1" smd circle (at 0 0) (size 1.2 1.2) (layers "{side}.Cu" "{side}.Mask") (net "N{i//2}")))""", file=f)
    print(")", file=f)
fence = root / "fence.json"
fence.write_text(json.dumps({"schema_version":1,"blocks":[{"name":"west","refs":["TP2","TP3","TP4"],
    "hard_fence_exclusive":False,"hard_fence_um":{"x0":10000,"x1":21000,"y0":-28000,"y1":-10000}}]}))

import hashlib, os, shutil, subprocess, sys
import pcbnew
sys.path.insert(0, "tools")
from kicad_roundtrip import board_outline, off_board_pads

def overlaps(pcb):
    from itertools import combinations
    count = 0
    for layer in (pcbnew.F_Cu, pcbnew.B_Cu):
        shapes = [p.GetCourtyard(layer) for p in pcb.GetFootprints()]
        for a, b in combinations([s for s in shapes if s.OutlineCount()], 2):
            overlap = pcbnew.SHAPE_POLY_SET()
            overlap.BooleanIntersection(a,b)
            count += bool(overlap.OutlineCount())
    return count

def sha(p):
    return hashlib.sha256(p.read_bytes()).hexdigest()

def run(*args, **kw):
    return subprocess.check_output(args, text=True, **kw).strip()

version = run("kicad-cli", "version")
assert version == pcbnew.GetBuildVersion().split("-")[0] == "10.0.9"
demo = Path("/usr/share/kicad/demos/ecc83/ecc83-pp.kicad_pcb")
reuse = Path("tests/fixtures/reuse-target.kicad_pcb")
prepared = root / "prepared" / demo.name
run(sys.executable, "tools/kicad_roundtrip.py", "prepare", demo, prepared.parent)
assert sha(demo.with_suffix(".kicad_pro")) == sha(prepared.with_suffix(".kicad_pro"))
work = root / "verified"
work.mkdir(exist_ok=True)
for source, args in [(demo, []), (reuse, ["--auto-planes"])]:
    refused = work / "refused.kicad_pcb"
    p = subprocess.run(["out/live", "--pcb-in", source, "--place", "all", "--placer-gpu",
                        "--pcb-out", refused, *args], text=True, capture_output=True)
    assert p.returncode and "cannot verify copper pours" in p.stderr and not refused.exists()

results = {"base":"2829a362f608ff4308aba81e9cd347aa33ee9af8", "host":"ub-5",
           "scope":"functional, discrete selection, repeatability and live KiCad DRC",
           "compiler":run("g++-14","--version").splitlines()[0],
           "hip":run("hipcc","--version").splitlines()[0], "kicad":version,
           "unstripped_demo_refused":True, "automatic_planes_refused":True,
           "grid":{"starts":8,"steps":120,"cells_per_side":[16,16],"seed":1}}
for board in (reuse, prepared, dense):
    target = work / board.name
    report = target.with_suffix(".json")
    project = board.with_suffix(".kicad_pro")
    rows = results[board.stem] = {"input_sha256":sha(board)}
    if project.exists():
        shutil.copyfile(project, target.with_suffix(".kicad_pro"))
        rows["project_sha256"] = sha(project)
    if board == dense:
        rows["floorplan_sha256"] = sha(fence)
    for label, binary, threads in [
            ("baseline","build/hyperroute",1), ("portable_default","portable",1),
            ("hip_build_default","live",1), ("portable_grid","portable",1),
            *[(f"hip_{i}","live",t) for i,t in enumerate([1,1,1,4,4],1)],
            ("reversed","dual",4)]:
        grid = label not in ("baseline","hip_build_default","portable_default")
        env = os.environ.copy()
        if binary == "dual":
            env["HIP_VISIBLE_DEVICES"] = "1,0"
        target.unlink(missing_ok=True)
        report.unlink(missing_ok=True)
        trace = work / (board.stem + "-" + label + ".trace")
        log = run("strace","-qq","-f","-e","trace=network","-o",trace,root / binary,
                  "--pcb-in",board,"--place","all","--place-rounds","1","--threads",str(threads),
                  "--place-report",report,"--pcb-out",target,
                  *(["--floorplan",fence] if board == dense else []),
                  *(["--placer-gpu"] if grid else []),
                  *(["--device-name","7900 XTX"] if label in ("hip_2","hip_4") else []),env=env)
        assert not trace.read_bytes(), trace
        data = json.loads(report.read_text())
        r = data["rounds"][0]
        assert r["placement_legal"] and r["connections_routed"] == r["connections"]
        assert r["placement_violations"] == r["verifier_violations"] == r["connections_off_board"] == 0
        if board == dense:
            assert data["floorplan_rules"]["ok"] and data["floorplan_rules"]["met"] == 2
        row = rows[label] = {"threads":threads,"pcb_sha256":sha(target),"report_sha256":sha(report)}
        if not grid:
            assert "gpu_placement" not in data
        else:
            gpu = data["gpu_placement"]
            assert gpu["scored"] == gpu["starts"] == 8 and not gpu["error"]
            if binary == "portable":
                assert gpu["fallback_reason"] and gpu["variant"] == "cpu-grid-lse"
            else:
                assert gpu["variant"] == "hip-grid-lse" and not gpu["fallback_reason"]
                assert gpu["device"] == "AMD Radeon RX 7900 XTX" and int(gpu["driver"]) > 0
                _, ordinal, arch, integrated, memory, units, wave = next(
                    line.split() for line in log.splitlines() if line.startswith("HIP "))
                assert (arch, integrated, wave) == ("gfx1100", "0", "32")
                if binary == "dual":
                    assert int(ordinal) != rows["hip_1"]["ordinal"]
                device = dict(device_name=gpu["device"],gcnArchName=arch,driver=gpu["driver"],
                              totalGlobalMem=int(memory),multiProcessorCount=int(units),
                              integrated=False,wave_size=int(wave))
                assert results.setdefault("adapter",device) == device
                row["ordinal"] = int(ordinal)
        if label in ("baseline","portable_grid","hip_1"):
            row.update({k:r[k] for k in ("connections_routed","connections","vias","total_length_mm",
                        "expansions","placement_violations","verifier_violations")})
            if grid:
                row["gpu_placement"] = gpu
            pcb = pcbnew.LoadBoard(str(target))
            assert board_outline(pcbnew,pcb)[0]
            row["off_board_pads"] = len(off_board_pads(pcbnew,pcb))
            assert not row["off_board_pads"]
            if board == dense:
                lock = pcb.FindFootprintByReference("TP1")
                assert lock.IsLocked() and lock.GetPosition() == pcbnew.VECTOR2I_MM(12,12)
                assert sum(p.IsFlipped() for p in pcb.GetFootprints()) == 8
            drc = work / (board.stem + "-" + label + "-drc.json")
            run("kicad-cli","pcb","drc","--refill-zones","--severity-error","--format","json","-o",drc,target)
            checks = json.loads(drc.read_text())
            assert checks["kicad_version"] == version
            for key in ("violations","unconnected_items"):
                row["kicad_"+key] = len(checks[key])
                assert not checks[key], checks[key]
            row["courtyard_overlaps"] = overlaps(pcb)
            row["hard_rule_violations"] = data.get("floorplan_rules",{}).get("hard_not_met",0)
            assert row["courtyard_overlaps"] == row["hard_rule_violations"] == 0
        else:
            reference = rows["hip_1" if grid else "baseline"]
            assert all(row[k] == reference[k] for k in ("pcb_sha256","report_sha256")), (board,label,row)
    assert rows["hip_1"]["pcb_sha256"] == rows["portable_grid"]["pcb_sha256"]
    rows["identical_hip_runs"] = 5
print(json.dumps(results,indent=2))
```
