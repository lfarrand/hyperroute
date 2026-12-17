# Item 81 — where MC9 first changes the route

The [#262 runs](../2026-12-16_mc9-rnd-switches/tables.md) count a deferral only
when a result is set aside after a conflicting commit. Two of the three real
boards that lost connections recorded **no such event**.

| Board | Default routed | Parallel endgame routed | Waves | Nets tried | Deferred |
|---|---:|---:|---:|---:|---:|
| `interf_u` | 198 | 197 | 31 | 48 | 2 |
| `kit-dev-coldfire-xilinx_5213` | 534 | 533 | 40 | 46 | 0 |
| `orangecrab_ext_pll` | 547 | 544 | 165 | 332 | 0 |

Compare the first changed selection, candidate and commit against the default
order, including nets passed over when building a disjoint wave. A change to a
neighbour can make a legal result stale even if it passes the conflict check.

On synthetic `video-4x`, #262 changed both the global corridors and the endgame
when comparing global routing alone (5,520) with global routing plus RND (5,462).
The difference of 58 cannot be attributed to portals alone. Hold the endgame
fixed when measuring the effect of portal guidance.
