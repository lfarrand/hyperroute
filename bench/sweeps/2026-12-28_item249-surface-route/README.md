# Item 249. Surface distance during routing

Run on 28 and 29 December 2026 on `ub-1` (in use). This is a functional check.
The run used KiCad CLI and pcbnew 10.0.9 and GCC 15.2.0 at `-O3 -Werror`.
No times from this shared host support a speed comparison.

## Synthetic insulation checks

The board has three voltage domains. Each test record specifies 400 V. The distances are test inputs.
They do not specify a safe working voltage. Each domain pair uses 0.5 mm air clearance,
5.5 mm creepage, 0.8 mm minimum groove width and 1 mm inner clearance.
The board is 1.6 mm thick. The project sets a 0.2 mm track width and 0.6/0.3 mm through vias.
The KiCad custom rule applies 5.5 mm creepage between HV1 and LV.
The control uses the file harness to translate this rule to a clearance floor.
The surface run removes that proxy, keeps air clearance and checks each domain pair with item 247.

Each board has two connections. AUX is the control connection. A recovered connection
is a two-pad net present in the surface session and absent from the control session.
The check also requires the KiCad open count to agree and no control connection to disappear.
The count of queries includes segments and vias submitted during search and checks of the
result, the rounded session and the native board. Rejections count candidate paths.

| Fixture | Control | Surface | Recovered | Queries | Rejected | Vias | New DRC |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| slotted | 1 | 2 | 1 | 8 | 0 | 0 | 0 |
| unslotted | 1 | 1 | 0 | 5 | 1 | 0 | 0 |
| undersized | 1 | 1 | 0 | 5 | 1 | 0 | 0 |
| four-layer | 1 | 2 | 1 | 12 | 0 | 1 | 0 |
| via-crossing | 1 | 2 | 1 | 12 | 0 | 1 | 0 |
| inner-track | 1 | 2 | 1 | 20 | 0 | 2 | 0 |

Where present, the 10 mm long rectangular opening is 1 mm wide, except in the undersized case (0.5 mm).
The unslotted case has no opening. The four-layer and via-crossing cases move the second
HV1 pad to the back. The four-layer case has two inner copper layers. The via-crossing
case has two copper layers in total.
The inner-track case has no opening. A pad on each outer face blocks the path.
Both pads belong to separate nets in the HV domain. HV1 crosses on `In1.Cu` with two
through vias. In all six cases the control connected AUX only.

For each board the two surface runs requested one and four threads. The option uses one
search worker in both cases. Session hashes, counts, queries and rejections matched.
KiCad checked each imported session and each direct native output against the original
board with the same project and custom rules. Item 247 checked all three domain pairs
on each of those boards. Each pair passed. No unknown result counted as a pass.

Run the synthetic check from the repository root with KiCad's Python environment.
Use a new output directory outside the checkout.

```sh
PYTHONPATH=tools python3 bench/sweeps/2026-12-28_item249-surface-route/hv.py "$ROUTER" "$OUT"
```

## Default routing

All 8 KiCad demos and 21 KRT boards produced byte-identical sessions with
`--route-surface` off. [Results](results.json) lists the SHA-256 of each input DSN,
the reference session and the new session. The reference is the `base_ses_sha256`
column of [Item 300](../2026-12-26_item300-net-weights/sessions.csv).
Each input DSN matched that record. This check used the saved project flags,
the original input and output file names and default router settings.
It compared the session bytes by hash. It did not repeat DRC on the 29 boards.

The implementation commit is `3923ac2f2` on base `0f631677a`. The functional
build used the GCC 15 base archive and rebuilt the changed sources and CLI.
The reference came from the recorded sessions. No new base run was necessary.

## Verification

The focused Catch2 run used `[insulation],[route_surface],[golden]`.
All 33 cases passed with 2,185 assertions. GCC 15 gcov recorded 148/148 changed
executable production lines and 111/112 changed test lines against `0f631677a`.
Both GCC 13 and 15 compiled the changed translation units at `-O3 -Werror`.
MSVC Release compiled them at `/W4 /WX`. Clang-tidy 21 passed with the repository
checks and `--warnings-as-errors=*`. The eight regression and determinism cases passed.
The six KiCad comparison tests, 47 brief tests and 15 reproducible release tests passed.
The release check used a build stamped with the local implementation commit.
