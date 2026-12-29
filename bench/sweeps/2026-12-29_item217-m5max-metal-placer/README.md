# Item 217. Metal placement on the M5 Max, 29 December 2026

This is a functional screen on two boards. The Mac was **in use**. We took no
timings. Item 217 stays open for the equal-time placement corpus test on StudyPC.

The host was an Apple M5 Max with macOS 27.3 (26C62), Apple Clang 21.0.0
and KiCad 10.0.9. The baseline was `2aabd609fec1310cdcc5c96ef9829025c93110ea`.
We used the synthetic `reuse-target` fixture and the installed `ecc83-pp` demo.
The standard KiCad preparation step removed the tracks, vias and pour from
the demo and copied its project rules. Both placers used the same inputs,
`--place all`, seed 1 and one routing round.

| Board | Placer | Routed | Vias | Length (mm) | Expansions | KiCad errors | Unconnected |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| reuse-target (synthetic) | Default CPU | 3/3 | 0 | 31.5760 | 21,123 | 0 | 0 |
| reuse-target (synthetic) | Metal | 3/3 | 0 | 40.5012 | 1,878 | 0 | 0 |
| ecc83-pp | Default CPU | 20/20 | 1 | 276.0231 | 224,752 | 0 | 0 |
| ecc83-pp | Metal | 20/20 | 0 | 285.5700 | 100,801 | 0 | 0 |

Item 46 ranks more connections first, then fewer vias, then shorter routes.
The CPU won on the synthetic board. Metal saved one via on the demo and won
there. Expansions are for the retained route only. Each Metal run scored
eight starts. The CPU baseline placed each board once. These counts give no
speed comparison.

## Checks

- The Metal kernel used one group per start, 120 steps, a 16 by 16 grid on
  each side and smooth pin wirelength. Starts 7 and 4 won, counting from zero.
  The CPU legalized the starts and checked fixed poses, hard rules and courtyard
  intersections before scoring. All eight starts on each board passed the
  placer checks with zero overlaps. The native board check ran again after
  writing the poses. The selected routes had zero verifier violations.
- Three separate Metal runs with one router thread and a fourth with four
  threads gave identical PCB and report bytes on each board. The report
  includes the score. The Catch2 tests also compared the bits of all four
  candidate poses over three runs on a synthetic board with a hard fence,
  a locked part and parts on both sides.
- With the option off, both builds matched the baseline board and report
  bytes. With the option on, the portable build reported the CPU grid fallback.
  Its PCB matched the Metal PCB on each input. KiCad checked each distinct
  result with the project rules and zone refill. See [results.json](results.json)
  for SHA-256 values and scores.
- In an initial check on the original demo, KiCad found one starved thermal
  relief on P1 after it refilled the ground pour. The internal verifier cannot
  check that connection. The command now refuses copper pours and plane
  generation. The test checks that refusal before it runs the prepared demo.
- LLVM source coverage reached 148 of 152 changed executable host lines
  (97.4%). This counts the changed C++ and Objective-C++ production files,
  including the internal header. LLVM does not instrument the Metal shader.
  The live test requires the Metal variant and fails on fallback.

## Repeat the check

Run these commands at the repository root. Set `BASE` to the Release
executable from a separate checkout of the baseline. Use the same compiler
and warning flags for all three builds. Set `K` to the Contents directory
of KiCad.app and `DEMO` to the original installed ecc83-pp.kicad_pcb.

```sh
for backend in OFF ON
do
    cmake -S . -B "../grid-$backend" -DCMAKE_BUILD_TYPE=Release -DKR_WERROR=ON \
        -DCMAKE_CXX_FLAGS="-Wall -Wextra -Werror" -DKR_METAL_PLACER="$backend"
    cmake --build "../grid-$backend" --parallel 12
done
tests='[gpu_placer],[placer],[placement_rules],[height345],[golden],[place_route_loop],[thermal_placement],[operating_power],[placement-trial],[connector],[item221]'
../grid-OFF/tests/kr_tests "$tests"
KR_REQUIRE_METAL_PLACER=1 ../grid-ON/tests/kr_tests "$tests"
sweep=bench/sweeps/2026-12-29_item217-m5max-metal-placer
"$K/Frameworks/Python.framework/Versions/Current/bin/python3" "$sweep/check.py" \
    "$BASE" ../grid-OFF/hyperroute ../grid-ON/hyperroute "$K/MacOS/kicad-cli" "$DEMO" \
    > ../item217-results.json
diff -u "$sweep/results.json" ../item217-results.json
```

The KiCad Python exporter printed a wxApp assertion on this Mac. It returned
success and the two complete runs of [check.py](check.py) produced identical
inputs and results.
