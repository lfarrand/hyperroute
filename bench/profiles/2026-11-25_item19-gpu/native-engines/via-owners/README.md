# Precomputing static via legality

In the StudyPC video profile, 423 of 8,645 CPU samples landed on the static disk scan in `via_check`. The router already marks sites that are free for everybody. At other sites it can revisit each layer of the disk to find out whether the current net may use it.

This experiment computes the answer for **every net at once**. Each cell permits all nets, one named net, or none. The CPU first intersects the ownership requirements of all copper layers at each coordinate. For each via class, one GPU invocation per centre then intersects the disk cells and the centre's mask and no-via restrictions. Crossing the board edge rejects the centre. A complete field costs four extra bytes per site per class. The router reads that field throughout the search and still checks current occupancy and path-dependent via spacing. The earlier GPU via classification calculated only the all-nets-free flag. [Earlier classification](../../native-via/README.md)

## Full Metal correctness run

On the M5 Max, 33 fields across 28 boards contained 25,534,603 entries. The remaining board had no routable via class. Every GPU entry matched the CPU field builder. The instrumented router also compared the lookup to the original static decision at all 1,214,089,979 uncached via checks. All 29 complete sessions, expansion counts, search counts and connection counts matched the independent one-worker scalar records on the saved exports and project rules. The native pricing engine also checked the prices consumed during these runs. Timing this diagnostic would include the original scan and both field calculations. [Per-board audit logs, reports, sessions and pins](metal-all-boards.zip)

Video used two fields of 4,068,545 entries, just over 31 MiB of persistent storage. The table answered the static part of 355,590,013 live via checks. It retained 715,034,267 expansions, 37,011 searches and 1,347 of 1,458 connections. A separate Release build with the original static scan and verification disabled also reproduced the complete video session and work. [Release-build video check](metal-video-release.zip)

KiCad 10.0.8 imported each candidate session and its paired scalar session on copies of the same stripped board. All 58 imports agreed on connectivity, copper and DRC, with zero new violations on these exports. The workspace recovered the stripped boards from hash-checked original PC demos and corpus projects, verified the re-exported DSN body, then paired the sessions with the exact saved DSN and rules. 13 of the 29 regenerated stripped boards also matched the earlier stripped-file checksum. The archive retains both stripped-file identities and both import results per board. [Paired KiCad evidence](paired-kicad.zip)

| Board | Via classes | Field entries | Checked via queries | KiCad connected |
|---|---:|---:|---:|---:|
| ecc83-pp | 1 | 56,224 | 14,993 | 20/20 |
| interf_u | 2 | 1,007,142 | 35,057,998 | 198/200 |
| pic_programmer | 2 | 1,274,354 | 2,272,073 | 125/125 |
| StickHub | 1 | 133,340 | 3,353,550 | 224/226 |
| multichannel_mixer-unrouted | 1 | 1,232,075 | 2,469,820 | 160/160 |
| complex_hierarchy | 1 | 326,400 | 416,535 | 112/112 |
| kit-dev-coldfire-xilinx_5213 | 2 | 4,047,050 | 93,833,238 | 518/534 |
| video | 2 | 8,137,090 | 355,590,013 | 1347/1458 |
| cap_chain | 1 | 54,325 | 986 | 4/4 |
| esp_prog | 1 | 48,450 | 641,454 | 45/46 |
| fb_t2q_fresh | 1 | 445,797 | 87,581,567 | 111/139 |
| fb_t2q_human | 1 | 445,797 | 72,009,953 | 115/139 |
| fb_t2q_pairs | 1 | 445,797 | 87,581,567 | 111/139 |
| fb_t2q_pairs2 | 1 | 445,797 | 92,974,762 | 111/139 |
| flat_hierarchy | 2 | 3,883,380 | 2,655,103 | 127/127 |
| glasgow_revC | 1 | 398,475 | 81,523,339 | 657/811 |
| haasoscope_pro_max_test | 1 | 635,536 | 31,658,705 | 256/544 |
| lvds_converter_dualclk | 1 | 179,275 | 1,045,904 | 54/54 |
| orangecrab_ext_pll | 1 | 120,042 | 64,753,488 | 493/735 |
| qfn_csi_underpad_diff | 1 | 90,525 | 249,462 | 4/4 |
| qfn_diffpair_escape | 1 | 42,025 | 3 | 1/1 |
| qfn_interior_pads | 1 | 42,025 | 35 | 3/3 |
| qfn_underpad_coupling | 0 | 0 | 0 | 0/0 |
| rp2350_fpga_eensy_prePlane | 1 | 66,612 | 21,495,852 | 140/227 |
| sonde_u | 1 | 370,116 | 353,525 | 66/66 |
| splitflap_driver | 1 | 746,449 | 11,486,272 | 201/201 |
| tigard | 1 | 216,225 | 20,107,467 | 261/290 |
| ulx3s | 1 | 484,785 | 141,142,946 | 608/827 |
| watchy | 1 | 159,495 | 3,819,369 | 157/192 |

Across the checked routes, video made 43.7 live via checks per prepared entry and orangecrab_ext_pll made 539.4. Six boards made fewer live checks than there were entries to prepare. At the extreme, qfn_diffpair_escape asked three questions after preparing 42,025 entries. These ratios describe demand, including repeated queries for the same site, and give a way to choose boards for profiling initialization overhead. A speed decision still requires the whole-route timings.

## Reproduce

Apply `python3 instrument.py /path/to/isolated-source` to a clean copy of `0c39bb0`. Build with CMake Release, `KR_NATIVE_GPU=ON`, the native pricing engine for the host, and `HR_OWNER_FIELD=ON`. On the Mac, `HR_OWNER_METAL=ON` enables the Metal producer. Select `HR_GPU_ENGINE=cpu` for CPU preparation and CPU pricing, or `HR_GPU_ENGINE=metal` for Metal preparation and Metal pricing in the same binary. On StudyPC, `HR_OWNER_HIP=ON` enables the HIP field whenever `HR_GPU_ENGINE=hip` and uses the native CPU producer for the CPU arm. These options apply to the experimental copy. The audit adds `HR_OWNER_AUDIT=ON` and enables `HR_GPU_VERIFY=1` during routing.

The standalone fixture `check_field.cpp` compares the CPU and Metal field producers with direct layer-by-layer permission checks on a non-square grid, including net zero, competing owners, centre restrictions, empty disks and boundary crossings. Compile it with `owner_field.cpp` for CPU or with `owner_field.cpp owner_field.mm -DHR_OWNER_METAL -fobjc-arc -framework Metal -framework Foundation` for Metal, using C++20.

The StudyPC driver is shared with [the octile screen](../octile-cache). Copy its `run-study.ps1` and `screen.py`, this directory’s source files and the original source archive into the experiment directory. Run `run-study.ps1 -ViaOwners` after the preceding jobs complete. It builds three pinned executables with the same native HIP pricing module. The control retains the scalar static disk scan. Three interleaved trials per board compare the control and candidate with CPU and HIP pricing. Timing includes allocating, filling, transferring and using the owner fields. The all-board Metal check establishes correctness. StudyPC timings will decide whether the preparation and extra memory pay for themselves.

The Mac hardware comparison runs the same four arms, three interleaved rounds and three boards as StudyPC. `experiments/native_gpu/bench.py` checks that the control and candidate load identical pricing modules. To reopen results on either host, run `python3 compare.py TIMINGS INPUTS SCALAR_REFERENCES CONTROL_EXE CANDIDATE_EXE SUMMARY.json`. The comparison checks the binaries, DSNs, rules, scalar sessions, expansion and via counts, phase sequence and every trial before reporting medians and full ranges. Its static-build and negotiation times come from the same trial as the recorded process time.

## M5 Max whole-route timings

Three interleaved rounds ran with one routing worker while the Mac was available for ordinary use. Each entry gives median seconds [minimum–maximum]. All 36 sessions, searches, expansions, connections and uncached via-check counts matched the independent scalar records. [Sessions, reports, settings and raw timings](m5-max-timings.zip) · [Whole-route plot](m5-max-timings.svg)

| Board | CPU scan | CPU field | Metal pricing with scan | Metal pricing with Metal field |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.014 [0.014–0.015] | 0.015 [0.015–0.178] | 0.042 [0.042–0.376] | 0.048 [0.048–0.114] |
| StickHub | 1.007 [0.975–1.012] | 0.911 [0.884–0.913] | 1.045 [1.018–1.045] | 0.964 [0.922–0.970] |
| video | 107.748 [107.362–107.773] | 99.729 [99.634–99.875] | 107.855 [107.658–108.047] | 99.586 [98.875–99.653] |

On video, reusing the field saved 8.019 s at the CPU medians and 8.269 s at the Metal medians. The field also shortened every StickHub trial relative to its corresponding control. For video, the two field arms overlap end to end. They differ in both field preparation and pricing. Static build includes the board setup as well as field preparation. Negotiation sums all 15 passes within each individual trial before summarizing.

| Video arm | Static build (s) | Negotiation (s) |
|---|---:|---:|
| CPU scan | 0.298 [0.296–0.299] | 73.185 [72.878–73.210] |
| CPU field | 0.808 [0.802–0.811] | 68.397 [68.275–68.628] |
| Metal pricing with scan | 0.323 [0.320–0.324] | 73.196 [73.187–73.403] |
| Metal pricing with Metal field | 0.365 [0.358–0.366] | 68.620 [67.810–68.638] |

## Radeon audit and qualification

The ROCm audit on the RX 9070 XT also matched both 4,068,545-entry fields, every one of the 355,590,013 live static via checks and the complete scalar video route. The audit verified 34,362,810 consumed GPU prices. Its report and canonical session were reopened against the saved scalar input and rules. [StudyPC video session, report, audit and pinned binaries’ hashes](studypc-video-audit.zip)

The subsequent three-board StudyPC comparison uses the same four arms as the Mac. After its 36 trials pass, the serial [remaining-board driver](remaining-study.ps1) reuses the pinned audit and timing executables. It audits the other 28 boards on the Radeon, compares field sizes and live check counts to the Metal audit, and times the 26 boards outside the original screen. To reproduce, place the driver in a sibling directory of the original screen and make `metal-reference.json` by indexing the `.checked` records in `metal-all-boards.zip` by board name. The 312 additional timings bring the planned four-arm comparison to 348 trials across all 29 boards.

### Three-board whole-route timings on StudyPC

All 36 trials on the Ryzen 9 9950X3D2 and Radeon RX 9070 XT matched their independent scalar sessions, expansions, searches, connections and uncached via-check counts. The PC was available for ordinary use. Each value is median seconds [minimum–maximum] from three interleaved rounds with one worker and large pages. [Raw trials, sessions, reports, pins and phase times](studypc-timings.zip) · [Whole-route plot](studypc-timings.svg)

| Board | CPU scan | CPU field | HIP pricing with scan | HIP pricing with HIP field |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.160 [0.141–0.160] | 0.164 [0.162–0.172] | 0.509 [0.490–0.539] | 0.509 [0.505–0.522] |
| StickHub | 1.349 [1.296–1.469] | 1.282 [1.233–1.300] | 1.757 [1.669–1.767] | 1.648 [1.641–1.661] |
| video | 125.992 [125.972–126.943] | 118.803 [117.267–120.955] | 124.741 [123.642–128.468] | 118.046 [117.918–119.942] |

Precomputation saved 7.189 s at the CPU video medians and 6.695 s at the HIP video medians. Both comparisons have separated ranges. The two field arms overlap end to end. On this board the HIP field arm ran 1.067× faster than the scalar scan control. Negotiation accounts for much of the saving despite the extra work in static build.

| Video arm | Static build (s) | Negotiation (s) |
|---|---:|---:|
| CPU scan | 0.462 [0.461–0.465] | 82.139 [81.781–83.249] |
| CPU field | 1.014 [1.010–1.018] | 76.320 [76.170–79.687] |
| HIP pricing with scan | 0.757 [0.741–0.780] | 80.743 [80.272–83.155] |
| HIP pricing with HIP field | 0.863 [0.803–0.901] | 77.033 [76.569–78.548] |

### All-board Radeon correctness

The Radeon completed the 28 remaining audits using the pinned executable from the video check. On the 29 boards, all 33 fields (25,534,603 entries), 1,214,089,979 live via checks and every complete session agreed with the Metal audit and independent scalar routes. The Radeon verified 102,676,226 consumed prices. Reopening the journals also checked the saved DSNs, project rules, device logs, connections, expansions, searches and non-time work counters.

KiCad 10.0.8 imported all 29 Radeon sessions on the same stripped boards used for the paired scalar and Metal checks above. Each import reproduced its scalar copper, connectivity and DRC result, including zero new violations. The per-board entries retain the stripped board, project, DSN and canonical session hashes, track length, via count and DRC counts. [Radeon audit logs, settings, sessions, reports and all KiCad metrics](studypc-all-board-audit.zip)

### All-board StudyPC timings

All 348 complete timed sessions matched the independent scalar output and non-time work. Comparing scan against field construction with HIP enabled in both arms, field times were below the entire scan range on seven boards (StickHub, video, kit-dev-coldfire-xilinx_5213, fb_t2q_fresh, fb_t2q_pairs, fb_t2q_pairs2 and orangecrab_ext_pll). The other 22 ranges overlapped. With CPU pricing, five boards had separated ranges in favour of fields, two in favour of scans and 22 overlapped. Comparing the two field implementations directly, CPU and HIP overlapped on 11 boards including video. CPU was faster across the observed range on the other 18. These are three-run ranges per arm on a PC available for normal use. [Every board’s whole-route, static-build and negotiation ranges and raw trials](studypc-all-board-timings.md)

Windows loaded the system HIP runtime in the observed fb_t2q_pairs2 round-three HIP scan (PID 74820). A subsequent live field-enabled video profile also loaded that runtime. The 10.2.0 SDK pins the builds for this series. The installed system runtime has file version 10.0.3686.0, distinct from the 10.2.0 SDK copy (10.0.3581.0) and the November 26 nightly (10.0.3688.0). Module paths were sampled on individual processes. Historical timing rows carry executable and pricing-module hashes. [Loaded field-profile modules and runtime hashes](runtime-evidence.json)
