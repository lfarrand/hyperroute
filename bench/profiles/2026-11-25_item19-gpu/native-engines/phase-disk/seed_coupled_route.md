# Full-directory first-seed policy on video

Work-plan experiment 36, 28 November 2026. One complete one-thread route on the Apple M5 Max exercised the 81 live core tiles and up to 128 ordered seed keys at each of 24 first-seed entries. On the six held-out windows per phase, the selector retired **2,287 negotiation rows** and **2,369 second-chance rows**. The archived original layout retired 1,994 and 2,031 on those windows. [Per-window results](seed_coupled_route_windows.csv) · [Route, binary, source, captures and fresh import](seed_coupled_route.zip)

| Phase | Six-window split | Original retired | Selected ceiling | Selected retired |
|---|---|---:|---:|---:|
| Negotiation | Training | 1,620 | 1,786 | 1,786 |
| Negotiation | Held out | 1,994 | 2,288 | 2,287 |
| Second chance | Training | 1,826 | 2,280 | 2,280 |
| Second chance | Held out | 2,031 | 2,369 | 2,369 |

At negotiation window 16,982 the portable search retired 269 rows and encountered the goal. It returned stop 5 before emitting the goal row. The scalar window and the selector's ceiling include that 270th pop. Three held-out windows lost coverage against the original layout. Negotiation window 18,304 fell from 320 rows to 98. Second-chance windows 20,316 and 20,361 fell from 348 to 334 and from 376 to 361. The sample used an eight-tile ray in negotiation and a four-tile ray in second chance. It measures the selected windows only. [Selection, ceilings and clipped replay](seed_coupled_policy.md)

The independent selector reconstructed every directory, key and external floor from the archived original inputs. The verifier checked all 8,722 retired rows and their 26,532 ordered probes against the scalar oracle. Replaying the 8,980 proposed rows reconstructed all 24 returned snapshots word for word. The host's ordered commits and its 3,548 directed geometry checks agreed with the scalar decisions through retirement and the first denial. At window 4,956 direction 1 at node 3,313,344 failed on row 223. The host retained the first 222 rows and discarded the last 258. [Verification code](seed_coupled_route_verify.py) · [Original scalar and control captures](m5-seed-edge-demand.zip)

The canonical original scalar copper and complete logical report matched, including 715,034,267 expansions. All 22,410 ordered fine-window digests and modes matched. A fresh same-export KiCad 10.0.8 import and DRC returned 1,347 of 1,458 connections, 5,371 tracks, 707 vias and zero new violations. [Same-export import](seed_coupled_route_import.py)

The patched router linked the CPU implementation of the prefix kernel, which decoded the wire on the Apple M5 Max CPU. The arm64 release build used Apple Clang 21.0.0 and disabled floating-point contraction. The launch used one router worker and requested large pages, which the runtime reported as unsupported. The process journal records the sole local router and its parent. Both controls came from the pinned prior archives. [Build and launch](seed_coupled_route_run.py) · [Published source and archive pins](seed_coupled_policy_pins.json)

| One instrumented Mac correctness trial | Seconds |
|---|---:|
| Negotiation | 74.37687 |
| Second chance | 17.98370 |
| Sum of those phases | 92.36057 |
| Whole process | 109.7473835 |

The phase clocks come from the route report and whole time from process launch through exit. They include capture and audit work. Release performance on StudyPC remains open.

To audit the archived route from this directory, run `python3 -B seed_coupled_route_verify.py seed_coupled_route.zip`. It reads the published source, selection and scalar archives alongside the new zip and emits the per-window CSV and the four clocks.
