# Item 84. First-pass BGA guides, 21 December 2026

Functional screen only. Lee's PC was in use. These results give no speed comparison.
The base was `f2ce6a21`. The CPU build used Clang 18 in Ubuntu under WSL.
The Windows Release build used MSVC 19.52.37032 and TheRock AMD Clang 24.0.0git.
Both GPU options were on for the Windows build. The driver reported two adapters.
The router selected the RX 9070 XT at ordinal 1 (`gfx1201`).

The `[gpu_macro]` fixture has two synthetic 4 × 4 arrays on 0.8 mm pitch.
The eight nets join the two adjacent halves. The board has 8 or 16 copper layers.
The grid is 100 µm. The router used ordinary pages and the escape planner.
For the hardware check, a local driver used the same fixture with the normal score providers at 1, 4 and 16 threads.
It wrote each session with the names `macro` and `macro.dsn`. The six Windows sessions matched the six CPU sessions byte for byte.
All twelve had SHA-256 `5b8abbfeaa8c605637f7a74695625e1c3ea8f061def6f5e680cecf23d550cb9c`.

Each run selected 16 escapes and assigned eight nets. The CPU rejected zero scores.
The router connected all eight nets. Each run passed `verify_routes()` and `copper_connected()`.
The [device log](hardware.txt) includes the separate 65,537-row test for each kernel.
The test splits each batch into 65,536 rows and one final row.

The local driver used the board writer from the GPU2 screen for the one-thread HIP output.
The fixture check compared pads and nets before and after routing.
KiCad 10.0.9 found eight opens before routing and zero after routing.
The [8-layer report](synthetic-8-after.drc.json) and [16-layer report](synthetic-16-after.drc.json) show zero errors.

These fixtures exercise the production planner. They do not qualify real carriers or the separate 5,000-net screen.
Item 5 and the exclusive Step M2 comparison remain open.

## Repeat check on 26 December 2026

Item 218 used base `b99eefc9` and the item 84 changes from `d9358798`.
The PC was in use. The check used ordinary pages.
The CPU build used GCC 13.3.0 on Ubuntu under WSL.
The HIP build used MSVC 19.52.37032 and AMD Clang 24.0.0git (`522f87a2`) on Windows.
The RX 9070 XT used driver 32.0.33002.161.

The planner now uses the requested thread count before the router creates its worker pool.
The check used the same two fixtures at 1, 4 and 16 threads.
With the option on, all sessions kept the SHA-256 value above.
With the option off, the CPU and HIP builds gave SHA-256 `9fdab96d6ca385816f1a0b79a2313d5a8aa944d52209e8769f5a0749e7fe28e6`.
KiCad 10.0.9 found zero opens and zero new errors on both boards with the option on.
The [three other synthetic boards](../2026-12-19_gpu2-connections/README.md) also passed.
Their board and project files kept all 12 SHA-256 values.
