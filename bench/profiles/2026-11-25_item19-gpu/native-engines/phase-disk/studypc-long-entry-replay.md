# StudyPC replay of four long negotiation searches

Four frozen windows from video negotiation pass 2 were replayed in seven mixed-order rounds on the Ryzen 9 9950X3D2 and Radeon RX 9070 XT. Each comparison uses the same weighted, prepared graph and seeds. Every CPU invocation checked its ordered-key fingerprint, path, boundary flag and accepted count. Four separate Radeon audit traces matched all 161,105 original ordered keys and all 893 path nodes. Every measured device output reported the expected device and path length. The earlier attempt stopped during compilation before any trial. Its original script, pins, PID and error logs are preserved. [All 84 process records, stdout, binaries, source pins, fixtures and failed build](studypc-long-entry-replay.zip) · [Independent reader](long_entry_results.py)

Each process ran one window twice. The first two columns give the first and second invocation. The process interval includes both invocations, startup, verification and teardown. The resident interval includes launching the search, packing the result, synchronization and path retrieval. Upload adds graph, window and seed transfers. Host graph construction is outside both replay intervals. Milliseconds are medians [full ranges] over seven processes per row.

| Window | Mode | First (ms) | Repeat (ms) | Process (ms) |
|---:|---|---:|---:|---:|
| 1,477 | cpu | 1.393 [1.317–1.684] | 0.888 [0.848–0.954] | 162.825 [159.174–176.301] |
| 1,477 | resident | 150.474 [143.550–155.465] | 121.078 [105.846–125.839] | 567.947 [556.076–589.301] |
| 1,477 | upload | 154.187 [139.863–160.121] | 120.209 [111.504–127.491] | 567.603 [538.983–615.235] |
| 1,517 | cpu | 2.248 [2.171–2.505] | 1.879 [1.829–2.194] | 159.951 [157.942–181.918] |
| 1,517 | resident | 214.720 [201.778–223.471] | 166.115 [144.930–170.218] | 636.245 [608.098–668.996] |
| 1,517 | upload | 214.047 [191.718–217.470] | 165.391 [142.943–169.201] | 637.129 [597.064–700.857] |
| 1,646 | cpu | 5.175 [4.912–5.478] | 3.968 [3.862–4.258] | 162.546 [158.896–186.280] |
| 1,646 | resident | 451.576 [425.360–465.354] | 341.719 [324.632–353.453] | 1066.148 [1030.992–1077.646] |
| 1,646 | upload | 458.431 [435.928–468.058] | 343.069 [325.456–349.545] | 1069.993 [1039.619–1098.737] |
| 2,412 | cpu | 4.097 [3.999–5.017] | 3.364 [3.344–3.461] | 161.158 [159.700–191.480] |
| 2,412 | resident | 363.034 [330.506–455.548] | 262.278 [235.250–296.422] | 886.589 [875.872–999.068] |
| 2,412 | upload | 365.474 [345.249–367.065] | 263.307 [221.002–266.971] | 874.096 [852.797–903.356] |

## Original windows inside complete routes

The earlier six diagnostic routes clocked these same window ordinals from entry to exit. The graph replay starts with precomputed cells and can omit substantial original work. The columns compare these distinct measurements on StudyPC. The resident kernel takes longer than the entire original window on every one of the four samples, even before charging for graph preparation. [Complete route clock boundaries and trials](studypc-window-clocks.md)

| Window | Live CPU (ms) | Live HIP route (ms) | CPU prepared repeat (ms) | Radeon resident repeat (ms) |
|---:|---:|---:|---:|---:|
| 1,477 | 1.603 [1.508–1.605] | 1.676 [1.549–1.802] | 0.888 [0.848–0.954] | 121.078 [105.846–125.839] |
| 1,517 | 3.230 [3.177–3.421] | 3.181 [3.154–3.477] | 1.879 [1.829–2.194] | 166.115 [144.930–170.218] |
| 1,646 | 7.856 [7.087–7.890] | 7.449 [7.092–7.839] | 3.968 [3.862–4.258] | 341.719 [324.632–353.453] |
| 2,412 | 5.841 [5.593–6.406] | 5.861 [5.751–5.995] | 3.364 [3.344–3.461] | 262.278 [235.250–296.422] |

These four windows support testing a different unit of parallel work. Keeping inputs resident already removes initial graph upload from the measured device interval. A faster implementation must address the cost of ordered expansion itself. The screen covers four samples from one negotiation pass. Second chance uses a different heuristic.
