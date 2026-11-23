# Item 29 on Lee's PC, 23 November 2026

The 29-board qualification started at 19:19 UTC using HyperRoute `9557422` and KiCad 10.0.8.
The PC was in use. The launch check found zero competing HyperRoute or KiCad CLI processes.
The scored runs use stripped pours, project rules, a 1200 s route cap, 32 threads and large
pages. The KRT off control comes from the same executable in the first KRT PC record.

The serial queue runs both settings on the demos and the planner on the KRT corpus. Two
interleaved comparisons follow on each suite: planner off/on at 32 threads and planner on
at one/32 threads. Each comparison has three rounds. The fresh demo off control passed the full gate, with 2703/2835 KiCad connections and
zero new DRC violations across eight boards. Each board agrees with the previous PC control
on KiCad score, copper, new violations, router work and router routed count. With the planner, KiCad counts 2737/2835 and zero new DRC violations. Coldfire gains 16
connections (517 to 533) and video gains 18 (1347 to 1365); the total vias rise from 1192
to 1648. The pinned planner gate passes at 542/543 router connections on coldfire, 533/534
by KiCad and 287,855,248 expansions. The KRT planner run and timing comparisons are in progress.

[Default demo gate](demos-off-full-gate.txt) · [Planner demo gate](demos-on-planner-gate.txt)

[Host, executable and control provenance](provenance.json) · [Run commands](../2026-11-22_item29-planner-retest/PC_RECORD.md)

## OrangeCrab planner DRC failure

At `9557422`, enabling the planner on `orangecrab_ext_pll` reduced KiCad's routed count
from 494/735 to 478/735 and introduced four violations. Two B.Cu P3.3V segments pass
the FID1 fiducial pad at 0.3492 and 0.2689 mm clearance against its 0.3750 mm minimum.
KiCad also reports a rear solder-mask bridge between the pad and each segment. The
same-build default scores zero new violations. This board fails the KRT planner gate.
[Four KiCad DRC entries](orangecrab-planner-drc.json).
