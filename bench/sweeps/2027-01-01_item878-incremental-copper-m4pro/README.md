# Item 878. Copper update on the Mac mini

On 2027-01-01 the hidden Catch2 test `[heal878_latency]` ran on commit
`09ee1e6ab16109bf58dd6f957b743f7475d65a6e`. The base was
`ab75e76ff05ef38376aa1026a1d177cf52a5ae1c`. Apple Clang 21.0.0 built the Release
test with `-O3 -Werror -ffp-contract=off`. The test used four workers
and ordinary pages on an Apple M4 Pro. The Mac used AC power.
The run used `caffeinate -dims`. The files `pre.json` and `post.json`
give the environment checks from KiCad Python and `tools/bench.py --check-env`.

The synthetic board has four layers, eight split zones, eight thermal
lands and 336 fixed disks. Each step moves a track, a via with its drill
and a two-pad component. The test discards one warm-up pass. It measures
only `IncrementalCopperHealer::update`. Each of the next three passes
uses the same 54 positions. See `steps.csv` for each elapsed time.

| Pass | Minimum (ms) | Median (ms) | Maximum (ms) | Spread |
| --- | ---: | ---: | ---: | ---: |
| 1 | 2.2501 | 2.7781 | 3.5871 | 48.13% |
| 2 | 2.2010 | 2.7985 | 3.6053 | 50.18% |
| 3 | 2.1961 | 2.7842 | 3.2781 | 38.86% |
| All | 2.1961 | 2.7906 | 3.6053 | 50.50% |

All 162 updates took less than 16 ms. Spread is the difference between
the maximum and the minimum divided by the median. The positions have
different amounts of work. This screen excludes routing, rendering,
board input and file output. It gives no speed comparison with other
boards, machines or versions.

The functional test compares the exact native polygons, areas, islands
and contacts with a full Item 848 refill at each position. It repeats
the sequence three times with one and four workers. The canvas tests
check the saved island area and the SHA-256 digest after Undo and Redo.
KiCad 10.0.9 reported zero violations and zero unconnected items on the
two-layer and four-layer fixtures, both with the saved copper and after
a KiCad refill. These checks do not prove equal polygon vertices between
the native engine and KiCad.
