# One resident adaptive search on StudyPC · 28 November 2026

**The RX 9070 XT reproduced the complete suffix of video window 19,903. Its fastest dispatch took 14.585 s.** In the four-mode model, all 6,866 selected suffixes together have 4.523–7.435 s for execution and integration. Charging just this window at its fastest observed dispatch exceeds that allowance by 7.151–10.062 s on every reference trial, even granting every other selected window zero time. The model pays for the scalar prefixes and grants twice-as-fast block-grid work. The comparison assumes synchronous dispatch on the routing critical path. [Twelve phase and process comparisons](seed_adaptive_pc_budget.csv) · [Original six-trial model](seed_deep_transfer.md)

## What the replay checked

The Windows CPU and HIP executables started at accepted expansion 8,193 with the same checkpoint. Each computed the subsequent queue keys, costs and offers, rebuilt the heap at both heuristic activations and returned the 498-node path. Both full audits matched all 12 independent scalar streams byte for byte, including 223,692 accepted pops, 158,529 stale pops, 667,483 improving offers, the exit labels and the remaining heap. Each unaudited trial reproduced the final search state and path. The inputs supplied the geometry and backward fields collected retrospectively for this window. Live production of those fields, the board route and a new KiCad import are outside this replay. The scalar capture supplying its oracle has a complete verified route and import. [Scalar capture and import](seed_adaptive_crossing.md) · [Input construction and limits](seed_adaptive_resident.md)

## Three interleaved timing pairs

Times are milliseconds, shown as median [minimum–maximum] across the three runs without a full audit. One CPU and one HIP audit preceded the timing pairs. Each executable used the same 1,024-operation quota and retained the search state between dispatches. The CPU column measures the portable resident implementation on the Ryzen 9 9950X3D2. The original in-router scalar clocks are a separate reference.

| Interval | CPU | RX 9070 XT |
|---|---:|---:|
| Prepare checkpoint inputs | 17.692 [15.918–19.737] | 17.683 [16.787–22.954] |
| Allocate, upload and synchronize | 2.732 [2.622–3.213] | 227.720 [214.771–248.516] |
| Execute 1,319 dispatches and poll status | 291.791 [291.436–302.521] | 14,698.558 [14,585.425–14,705.864] |
| Return state and path | 0.007 [0.007–0.010] | 0.410 [0.335–0.457] |
| Enter main through writing the result and state | 315.171 [310.775–324.253] | 14,952.582 [14,818.472–14,971.189] |
| Launch process through exit | 897.540 [809.684–1,052.470] | 15,381.496 [15,340.318–20,642.974] |

The original complete window took 85.462–94.990 ms across six StudyPC routes. Its exclusive suffix after the handoff point took 47.049–52.765 ms. Even if checkpoint preparation, upload, result return and process startup were free, the tested one-lane device loop and status polls used over 14 seconds. The data do not assign separate times to heap operations and polls. Each ordinary replay uploaded 25,432,960 bytes, polled 5,276 status bytes and returned 1,992 path bytes plus 112 bytes of state. Audit mode used 1,404 dispatches and read back an extra 38,674,928 bytes. [Every clock and byte count](seed_adaptive_pc.csv) · [Original window clocks](seed_deep_rekey.md)

The pre-trial guard waited for other work. Of 29 redacted process samples, 12 saw one of the three timed HIP executables or the HIP audit. One sample saw foreign work alongside the first timed HIP trial. Neither later timed HIP trial had observed overlap. Their dispatches took 14.706 and 14.699 s. The observer missed all four short CPU executions. A clear pre-trial guard supplies no evidence about overlap after launch. The archive retains the recorded trial intervals, guards and process samples. [Physical evidence](studypc-adaptive-resident.zip)

## Reproduction and recovery

The Windows host used its existing clang 23.1.6 and TheRock AMD clang 24.0.0git, target gfx1201. The first build completed both executables and stopped before the trials on a PowerShell file-hash binding error. The second build passed the CPU audit. Its HIP launch saw the integrated gfx1036 adapter first and rejected the kernel image. The final harness selected the discrete device using a process-local visibility setting, checked its name and architecture before launch, and recorded them from the runtime in every HIP trial. All attempts used the same kernel source and inputs.

The first collector expanded a PowerShell array into invalid archive paths. Its partial archive was discarded on StudyPC. Recovery enumerated 66 regular output files by name, checked every hash and transferred only those files. The original trials were preserved. Archive SHA-256 is `ed72759729d48ff8f409a1baf9e0d143d743e763d141c1601974ea6dda1abdb8`. The verifier checks the pinned payload, both binaries, trial order, independent scalar outputs and clock boundaries.

```sh
python3 -B seed_adaptive_pc.py studypc-adaptive-resident.zip
python3 -B seed_adaptive_pc.py studypc-adaptive-resident.zip --budgets
python3 -B -m unittest test_seed_adaptive_pc
```
