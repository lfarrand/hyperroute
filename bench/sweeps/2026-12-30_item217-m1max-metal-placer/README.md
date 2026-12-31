# Item 217. Metal placement on the M1 Max, 30 December 2026

The M1 Max reproduced both routed PCB files from the [M5 Max check](../2026-12-29_item217-m5max-metal-placer/README.md)
byte for byte. On all three boards the Metal result repeated **5/5** times with
one thread and again with four. The default CPU placement, PCB and report
matched between builds with Metal placement off and on. Both shared CPU
outputs also matched the earlier baseline, including report bytes.

This MacBook Pro (MacBookPro18,2, Apple M1 Max, 32 GPU cores, 64 GiB) ran
macOS 27.3.1 (26C91), Apple Clang 17.0.0 and KiCad 10.0.9 at
`2829a362f608ff4308aba81e9cd347aa33ee9af8`. The M5 Max used macOS 27.3
(26C62), Apple Clang 21.0.0 and the same KiCad version. The Mac was **in use**.
We took no timings. Item 217 still needs the equal-time routing comparison
on the placement corpus on StudyPC.

| Board | Placer | Start | Routed | Vias | Length (mm) | Expansions | Weighted HPWL (mm) | HPWL vs CPU (mm) |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| reuse-target | CPU | — | 3/3 | 0 | 31.5760 | 21,123 | 4.8375 | — |
| reuse-target | M1 Max | 7 | 3/3 | 0 | 40.5012 | 1,878 | 6.8250 | +1.9875 |
| reuse-target | M5 Max | 7 | 3/3 | 0 | 40.5012 | 1,878 | — | — |
| ecc83-pp | CPU | — | 20/20 | 1 | 276.0231 | 224,752 | 237.9658 | — |
| ecc83-pp | M1 Max | 4 | 20/20 | 0 | 285.5700 | 100,801 | 268.9755 | +31.0097 |
| ecc83-pp | M5 Max | 4 | 20/20 | 0 | 285.5700 | 100,801 | — | — |
| dense | CPU | — | 18/18 | 0 | 30.4953 | 31,274 | 4.1325 | — |
| dense | M1 Max | 2 | 18/18 | 0 | 37.4752 | 120,798 | 4.9500 | +0.8175 |

Metal saved one via on ecc83-pp. The CPU won both synthetic boards on routed
length. Expansions count the retained route only. Starts are zero-based.
The M5 record omits HPWL and the new dense case. Dense stages 18 movable
parts outside a 12 × 11 mm board with two locked headers.

## Checks

Every Metal report identified `metal-grid-lse` on Apple M1 Max with no fallback
and eight scored starts. All 24 written boards passed the native legality and
route checks and KiCad DRC with **zero errors and zero unconnected items**.
Independent checks found **zero courtyard overlaps and zero off-board parts**.
Decision 35 checks every pad against the outline. On ecc83-pp the courtyards of
edge connectors P1–P4 extend beyond it in both placements. All their pads fit.

[results.json](results.json) records separate SHA-256 values for the PCB, report
and poses. The pose digest covers compact JSON rows of reference, layer, x and y
in mm and angle in degrees, sorted by reference. Metal report hashes differ
between devices because the reports identify the GPU and driver.

## Repeat from the repository root

Set `K` to the Contents directory of KiCad.app and `DEMO` to the original
ecc83-pp.kicad_pcb. We used the read-only KiCad 10.0.9 disk image. Preparation
printed a wxApp assertion and succeeded with the same input hash as on M5 Max.
The original demo with its pour was refused as expected.

```sh
set -e
b=/tmp/hr217-m1max-build
cli="$K/MacOS/kicad-cli"
py="$K/Frameworks/Python.framework/Versions/Current/bin/python3"
export PYTHONPATH=.:tests/python
for mode in ON OFF; do
    dir="$b"
    jobs=8
    if [ "$mode" = OFF ]; then dir="$b/portable"; jobs=5; fi
    cmake -G Ninja -S . -B "$dir" -DKR_BUILD_GUI=OFF -DKR_BUILD_TESTS=OFF \
        -DCMAKE_BUILD_TYPE=Release -DKR_METAL_PLACER="$mode"
    cmake --build "$dir" --target hyperroute --parallel "$jobs"
done
"$cli" version
"$py" -c 'import pcbnew; print(pcbnew.GetBuildVersion())'
"$py" tools/kicad_roundtrip.py prepare "$DEMO" "$b/prepared"
if "$b/hyperroute" --pcb-in "$DEMO" --place all --placer-gpu --pcb-out "$b/refused.kicad_pcb" 2>"$b/refusal.log"; then
    exit 1
fi
grep 'cannot verify copper pours' "$b/refusal.log"
test ! -e "$b/refused.kicad_pcb"
python3 -c 'from test_item217_m1max_placer_record import dense_board
import sys
sys.stdout.buffer.write(dense_board())' > "$b/prepared/dense.kicad_pcb"

for board in tests/fixtures/reuse-target.kicad_pcb "$b/prepared/"*.kicad_pcb; do
    name=${board##*/}
    for arm in portable cpu metal1 metal2 metal3 metal4 metal5 four; do
        dir="$b/runs/${name%.kicad_pcb}/$arm"
        mkdir -p "$dir"
        if [ -f "${board%.*}.kicad_pro" ]; then cp "${board%.*}.kicad_pro" "$dir/"; fi
        exe="$b/hyperroute"
        threads=1
        set --
        case "$arm" in
            portable) exe="$b/portable/hyperroute" ;;
            metal*) set -- --placer-gpu ;;
            four) threads=4; set -- --placer-gpu ;;
        esac
        "$exe" --pcb-in "$board" --place all --place-rounds 1 --threads "$threads" \
            --place-report "$dir/report.json" --pcb-out "$dir/$name" "$@"
        "$cli" pcb drc --refill-zones --severity-error --format json -o "$dir/drc.json" "$dir/$name"
        shasum -a 256 "$dir/$name" "$dir/report.json"
        python3 -c 'from test_item217_m1max_placer_record import inspect_pcb
from pathlib import Path
import sys
print(inspect_pcb(Path(sys.argv[1])))' "$dir/$name"
    done
done
python3 -m unittest tests/python/test_item217_m1max_placer_record.py
```
