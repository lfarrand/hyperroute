# Item 640 solver verification, 29 December 2026

All six analyses passed against both ngspice 45.2 and serial XyceNF Release
7.10.0 on Linux x86-64. The full run used 10,000 PDN rows. A separate
native run exercised the 250,000-row limit. Both sizes include ground.
The largest scaled equation residual was 1.167e-9 against a limit of 1.
See [results.json](results.json) for the inputs' digests, phase counts,
per-probe errors, event checks and separate local diagnostics.

| Full analysis | Rows | Estimated fill | Structural verdict | ngspice peak error (V) | Xyce peak error (V) |
| --- | ---: | ---: | --- | ---: | ---: |
| Schematic transient | 4 | skipped | below_min_n | 5.809e-4 | 5.914e-4 |
| Coupled mesh transient | 2,006 | 29.795 | eligible | 2.491e-4 | 2.711e-4 |
| Coupled mesh AC | 2,006 | 25.824 | eligible | 4.244e-13 | 1.784e-12 |
| Supply mesh operating point | 10,000 | skipped | below_min_reuse | 3.553e-15 | 9.104e-15 |
| Supply mesh transient | 10,000 | 2.951 | below_min_fill | 1.411e-5 | 1.524e-5 |
| Active chain transient | 10,001 | 1.250 | below_min_fill | 2.330e-4 | 2.294e-4 |

The fill estimate uses the first probed matrix on Linux. Dimension and
reuse exits avoid symbolic work. The AC trial disables only the reuse
threshold. Both eligible trials reported Accelerate unavailable on Linux.
No Apple factorization was measured. The portable solve remains authoritative.

The complete transient records agreed on both edges and final level.
The worst RMS error was 0.336 mV and the worst peak error was 0.591 mV.
The limits were 1 mV RMS and 5 mV peak. Each window spans 16 ns with
0.25 ns dwell, 0.5 ns timing tolerance and a maximum sample gap of 0.51 ns.
The thresholds were 10 mV for the schematic and coupled mesh, 993 mV
for the supply rail and 25 mV for the active chain. AC and operating
point samples met the 1 nV plus 1 ppm tolerance.

TICER eliminated one internal node of the extracted feed while driving
the 3D mesh. The maximum probe change was 2.23e-13 V against 10 µV.
The PDN load sweep used one preparation for the nominal solve and
2, 10 and 5 ohm trials. Each trial matched a fresh solve in JSON and HTML.

## Reproduction

Use a Release build with GCC 15, contraction off, and both installed
executables on PATH. The harness uses the isolated process adapters.
The native runs and CTest need neither external executable.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DKR_WERROR=ON
cmake --build build --target spice_regime_bench -j 4
bench=build/spice_regime_bench
"$bench" --full 10000 --threads 4 --ticer --ngspice --xyce --diagnostics >full.json
"$bench" --full 250000 --threads 4 --ticer --diagnostics >max.json
"$bench" --threads 8 --ticer --ngspice --xyce >ci-live.json
for t in 1 4 8; do
    "$bench" --threads "$t" --ticer >"ci-$t.json"
    "$bench" --threads "$t" --ticer --ngspice --xyce >"ci-live-$t.json"
    "$bench" --threads "$t" --ticer --ngspice --xyce --full 10000 >"full-live-$t.json"
    for n in 10000 250000; do
        "$bench" --threads "$t" --ticer --full "$n" >"$n-$t.json"
    done
done
for size in ci ci-live full-live 10000 250000; do
    cmp "$size-1.json" "$size-4.json" && cmp "$size-1.json" "$size-8.json"
done
```

The three outputs map to `full_live`, `native_250000` and `ci_live`.
The SHA-256 values cover the exact CLI bytes including the final LF.
All three native sizes matched byte for byte at 1, 4 and 8 workers.
The CI and 10,000-row suites also matched at all three counts with both
external engines. The two live digests exclude the diagnostics wrapper.

The Linux observations are non-exclusive diagnostics. In this run LU
accounted for the largest phase of both mesh analyses, parsing for the
one-shot PDN solve and assembly for the active chain. Assembly includes
excitation, packing and sample collection. Peak RSS is cumulative for the
harness process and excludes simulator children. Only the verification
object participates in comparisons. These measurements support no PC
or Apple speed claim.
