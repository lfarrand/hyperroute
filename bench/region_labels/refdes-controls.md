# What stops the frozen motor trial (item 175)

**A repeated mounting-hole reference can suppress a complete channel.
Unique references alone cannot make the Buildbotics circuit match.**

We tested the [frozen path check](https://github.com/lfarrand/hyperroute/blob/1a811032aa264425994ff455efb4684d3604dc61/tests/motor_trial.hpp#L27-L76)
with [synthetic inputs](refdes_controls.cpp). The check scans all references
before it looks for a connector. It makes no exception for parts without nets.

## Paths returned

The complete channel has one `Motor` connector, one TPL7407L and one 74HC595.
Two mounting holes have no nets. Two test points connect to ground.
One hole has the reference `REF**` in every case. In the last column we moved
one test point from ground to output D. Outputs A to C stayed the same.

| Change to references | Two pads on D | Three pads on D |
|---|---:|---:|
| None, all unique | 4 | 0 |
| Second hole also named `REF**` | 0 | 0 |
| Both test points named TP1 | 0 | 0 |
| Source and driver both named U1 | 0 | 0 |

Read the first column to isolate each duplicate. A single `REF**` works.
Even a duplicate outside the signal path stops the check. A hole and a
grounded test point that share `REF**` also gave zero paths. These results
do not show that it is safe to ignore duplicate electrical references.

Read the first row to isolate connectivity. The check requires exactly two
pad incidences per output. An extra pad on the last phase discards the first
three paths too. Four pads on three parts also gave zero paths. Three other
changes each gave zero paths on their own with unique references and two
pads per output. We changed the connector value to `43045-0402`, removed
the pin 5 supply while retaining five physical pads, or changed the driver
value to `DRV8711DCP`.

## What this explains

We inspected the [recorded PCB](buildbotics-results.md#evidence-and-replay)
without editing it. Four mounting holes share `REF**`. This explains the first
return. Even with unique references, no footprint has the value `Motor`.
The trial would skip every connector. J1, J7, J8 and J9 each have pins 1 to 4
and an unnumbered non-plated hole. The [reader](https://github.com/lfarrand/hyperroute/blob/1a811032aa264425994ff455efb4684d3604dc61/src/region_infer.cpp#L1132-L1167)
counts five pads, but there is no pin 5 for +12 V. Each of the 16 outputs
has four pads across three parts. Neither required IC value occurs.
These are independent obstacles. The original run stopped before testing them.

The controls exercise only `trace()`. They do not score labels, change the
[verification results](buildbotics-results.md), or explain the production
classifier's errors. Motor qualification stays open.

## Repeat on Windows

Use an x64 Visual Studio developer prompt at the item 175 repository root.
The local Git object database must contain the item 96 commit below.
Set `OUT` to a new external directory. Stop if a command fails.

```bat
set "OUT=%TEMP%\item175-refdes"
mkdir "%OUT%"
git archive -o "%OUT%\trial.tar" 1a811032aa264425994ff455efb4684d3604dc61 include/kr tests/motor_trial.hpp
tar -xf "%OUT%\trial.tar" -C "%OUT%"
copy bench\region_labels\refdes_controls.cpp "%OUT%\"
cd /d "%OUT%"
cl /std:c++20 /EHsc /utf-8 /MD /Gy /fp:strict /W4 /Iinclude /Itests refdes_controls.cpp /Fe:refdes_controls.exe /link /OPT:REF /INCREMENTAL:NO
refdes_controls.exe
```

MSVC 19.52.37032 x64 passed all 13 cases in both part orders.
The two runs printed identical output. The test checks the connector, driver,
phase, control and output for all four paths. It fails on any unexpected path.
