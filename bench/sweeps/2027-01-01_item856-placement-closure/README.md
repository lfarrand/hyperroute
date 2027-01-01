# Placement closure on three test boards

This is a functional check on ub-4 with GCC 14 and KiCad 10.0.9.
It measures no speed. The base is
`f45448f94fadaf6056463a8a7d778fbd6284adad`.
The three synthetic inputs are in `tests/fixtures/`.

| Board | Arm | Open before | Open after | New KiCad violations | Final route expansions before / after |
| --- | --- | ---: | ---: | ---: | ---: |
| closure-link | Shift | 1 | 0 | 0 | 0 / 31 |
| closure-dual | Shift | 1 | 0 | 0 | 64 / 95 |
| closure-box | Room | 1 | 0 | 0 | 0 / 45 |

The first two boards were incomplete at the base commit. On each board,
the control and base produced identical board files and reports. The
two boards had two opens in total. Closure removed both. The second
board also kept the other net connected. The box test uses the new
footprint zone transform in both arms. It checks that two neighbors
move together. It does not count toward the two base boards.

## Repeat the check

Use the same two route attempts on each side. Run the ordinary command
twice. Then run it once with `--place-closure`. This run routes the
incumbent and the first trial. Each attempt has one placement round
and one negotiation pass. The Catch2 tests with tag `[856]` also set
a limit of 100000 expansions per attempt on link and dual at one thread.
The CLI runs use the iteration limit because the four-thread check
does not permit an expansion limit.

```sh
hyperroute --place all --place-rounds 1 --place-designators off --max-iterations 1 \
  --threads 1 --pcb-in tests/fixtures/closure-link.kicad_pcb \
  --pcb-out control.kicad_pcb --place-report control.json
```

Use separate output files. For the box test only, add
`--closure-prior counts.json` to the closure command. Write
`{"Shift":[1,0],"Rotate":[1,0],"Swap":[1,0],"Flip":[1,0]}` in that file.
Room is then the first unused arm. Repeat closure with `--threads 4`.
Run the following check on each output file.

```sh
kicad-cli pcb drc --refill-zones --severity-all --format json --output control.drc.json control.kicad_pcb
```

[The results](evidence.json) give the input and output SHA-256 values,
open connections, violations and final route expansions. Each pair of
closure runs produced identical board files and reports. These tests
do not measure the effect on the 29 benchmark boards.
