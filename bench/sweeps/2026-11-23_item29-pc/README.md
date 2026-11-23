# Item 29 on Lee's PC, 23 November 2026

The 29-board qualification started at 19:19 UTC using HyperRoute `9557422` and KiCad 10.0.8.
The PC was in use. The launch check found zero competing HyperRoute or KiCad CLI processes.
The scored runs use stripped pours, project rules, a 1200 s route cap, 32 threads and large
pages. The KRT off control comes from the same executable in the first KRT PC record.

The serial queue runs both settings on the demos and the planner on the KRT corpus. Two
interleaved comparisons follow on each suite: planner off/on at 32 threads and planner on
at one/32 threads. Each comparison has three rounds. The fresh demo off control passed the full gate, with 2703/2835 KiCad connections and
zero new DRC violations across eight boards. Each board agrees with the previous PC control
on KiCad score, copper, new violations, router work and router routed count. The planner-on
measurements are in progress.

[Host, executable and control provenance](provenance.json) · [Run commands](../2026-11-22_item29-planner-retest/PC_RECORD.md)
