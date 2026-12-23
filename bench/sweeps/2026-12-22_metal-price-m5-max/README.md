# Metal price module against the CPU on the MacBook Pro M5 Max (2026-12-22)

This folder holds the first speed run for Metal on the machine that Lee named for it.
[Decision 48 of the plan](../../../docs/PLAN.md#3-decisions-for-lee) names the machine.
The run compares the CPU path with the Metal price module of item 19, on the current router, on the 29 benchmark boards.
[docs/GPU_VENDOR_FEATURES_RESEARCH.md](../../../docs/GPU_VENDOR_FEATURES_RESEARCH.md) uses the result.

## Result

**The Metal price module gives no gain on the current router.**

- All 29 boards have the same session, the same routed count and the same expansion count in the two arms.
- The sum of the 29 medians is 271.862 s for the CPU and 272.175 s for Metal.
- On 13 boards the ranges of the two arms overlap. The result there is "not resolved". These boards take 0.94 s to 78.7 s.
- On 16 boards Metal is slower, by 34 ms to 61 ms. Each of these boards takes less than 1.2 s.
- No board is faster with Metal.

The module was the method of item 19. This run measures it again on the current router, as decision 44 requires.
It does not test the new uses of items 211 to 217. No kernel exists for them.

The seconds are for this Mac only. Do not compare them with seconds from StudyPC.

## Table

Each time is the median of three runs, with the range. The time is the wall time of the full process.
"Batches" and "Prices used" come from the check pass, not from the timed runs.

| Board | CPU, s | Metal, s | CPU spread | Metal spread | Ranges | Same route | Batches | Prices used |
|---|---:|---:|---:|---:|---|---|---:|---:|
| StickHub | 1.105 [1.066..1.112] | 1.167 [1.121..1.172] | 4.1% | 4.3% | metal higher | yes | 160 | 45,619 |
| cap_chain | 0.011 [0.011..0.012] | 0.051 [0.048..0.052] | 8.1% | 7.8% | metal higher | yes | 1 | 0 |
| complex_hierarchy | 0.189 [0.184..0.191] | 0.226 [0.220..0.227] | 3.6% | 3.1% | metal higher | yes | 8 | 39,099 |
| ecc83-pp | 0.017 [0.017..0.017] | 0.054 [0.051..0.056] | 2.9% | 9.8% | metal higher | yes | 1 | 0 |
| esp_prog | 0.111 [0.110..0.113] | 0.153 [0.148..0.154] | 2.4% | 4.0% | metal higher | yes | 52 | 138,856 |
| fb_t2q_fresh | 13.372 [12.879..13.378] | 13.456 [12.855..13.490] | 3.7% | 4.7% | overlap | yes | 23 | 3,884 |
| fb_t2q_human | 10.416 [10.011..10.569] | 10.435 [10.148..10.819] | 5.3% | 6.4% | overlap | yes | 16 | 13,977 |
| fb_t2q_pairs | 13.324 [12.898..13.753] | 13.417 [12.943..13.726] | 6.4% | 5.8% | overlap | yes | 23 | 5,955 |
| fb_t2q_pairs2 | 8.149 [7.884..8.382] | 8.047 [7.913..8.188] | 6.1% | 3.4% | overlap | yes | 29 | 49,760 |
| flat_hierarchy | 1.086 [1.056..1.097] | 1.144 [1.102..1.146] | 3.8% | 3.8% | metal higher | yes | 102 | 407,791 |
| glasgow_revC | 17.739 [17.155..18.183] | 17.802 [17.593..17.843] | 5.8% | 1.4% | overlap | yes | 221 | 164,690 |
| haasoscope_pro_max_test | 78.724 [76.289..81.036] | 78.485 [76.192..81.281] | 6.0% | 6.5% | overlap | yes | 22 | 0 |
| interf_u | 2.372 [2.308..2.422] | 2.367 [2.348..2.427] | 4.8% | 3.4% | overlap | yes | 242 | 63,461 |
| kit-dev-coldfire-xilinx_5213 | 20.418 [20.161..20.634] | 20.285 [19.966..20.523] | 2.3% | 2.7% | overlap | yes | 1 | 0 |
| lvds_converter_dualclk | 0.174 [0.173..0.176] | 0.210 [0.209..0.214] | 1.7% | 2.3% | metal higher | yes | 21 | 44,921 |
| multichannel_mixer-unrouted | 0.418 [0.409..0.425] | 0.462 [0.452..0.468] | 3.8% | 3.5% | metal higher | yes | 117 | 810,291 |
| orangecrab_ext_pll | 13.164 [12.884..13.367] | 13.405 [12.947..13.498] | 3.7% | 4.1% | overlap | yes | 79 | 214,701 |
| pic_programmer | 0.477 [0.458..0.490] | 0.518 [0.499..0.527] | 6.9% | 5.5% | metal higher | yes | 39 | 239,873 |
| qfn_csi_underpad_diff | 0.141 [0.136..0.145] | 0.181 [0.172..0.186] | 6.0% | 8.0% | metal higher | yes | 0 | 0 |
| qfn_diffpair_escape | 0.011 [0.010..0.011] | 0.051 [0.047..0.052] | 10.1% | 9.4% | metal higher | yes | 1 | 0 |
| qfn_interior_pads | 0.011 [0.010..0.011] | 0.050 [0.046..0.051] | 7.5% | 9.9% | metal higher | yes | 1 | 0 |
| qfn_underpad_coupling | 0.010 [0.009..0.010] | 0.043 [0.043..0.046] | 10.3% | 6.2% | metal higher | yes | 0 | 0 |
| rp2350_fpga_eensy_prePlane | 10.620 [10.250..10.684] | 10.336 [10.169..10.653] | 4.1% | 4.7% | overlap | yes | 39 | 773,221 |
| sonde_u | 0.155 [0.151..0.155] | 0.195 [0.188..0.200] | 2.7% | 6.0% | metal higher | yes | 25 | 37,898 |
| splitflap_driver | 0.811 [0.806..0.827] | 0.848 [0.842..0.873] | 2.6% | 3.7% | metal higher | yes | 226 | 513,412 |
| tigard | 0.938 [0.933..0.972] | 0.971 [0.959..0.997] | 4.1% | 3.9% | overlap | yes | 14 | 0 |
| ulx3s | 17.275 [17.067..17.518] | 17.605 [17.154..17.650] | 2.6% | 2.8% | overlap | yes | 168 | 421,331 |
| video | 60.077 [59.390..61.511] | 59.607 [59.461..60.188] | 3.5% | 1.2% | overlap | yes | 287 | 511,180 |
| watchy | 0.546 [0.544..0.561] | 0.603 [0.593..0.604] | 3.1% | 1.8% | metal higher | yes | 10 | 0 |

## What the run shows about the module

- The module opened the device on all 29 boards. It used a price on 19 boards.
- It sent 1,928 batches and used 4,499,920 prices in 5,109,117,001 expansions. That is less than one price for each 1,000 expansions.
- `video` used 511,180 prices. The record of November used 37.0 to 38.1 million prices on `video`, with one worker and an older router.
  The module gives prices to the first worker only. The current router has 18 workers and routes nets in wide batches.
- On `haasoscope_pro_max_test` the module sent 22 batches and used no price. This board takes 78.7 s, the longest time.
- Seven of the 16 slower boards used no price. The added time there is the time to load the module and open the device.
  This is an inference from the counts. The run has no separate time for device start.

## Conditions

| Subject | Value |
|---|---|
| Machine | MacBook Pro (Mac17,6), Apple M5 Max, 18 CPU cores, 40 GPU cores, 128 GB |
| System | macOS 27.3 (26C62) |
| Power | AC power. Power mode 0 (automatic). Low power mode off. `caffeinate -i -s` prevented sleep |
| Thermal state | No thermal warning and no performance warning, before and after |
| Source | `84655f54`. Its router source is equal to `main` at `63e222f4` |
| Compiler | Apple clang 21.0.0 (clang-2100.5.3.3), `-DCMAKE_BUILD_TYPE=Release` |
| Metal build | `-DKR_NATIVE_GPU=ON -DKR_GPU_ENGINES=metal`. The two arms use this one executable |
| Arms | `cpu`: `HR_GPU_ENGINE=cpu`. `metal`: `HR_GPU_ENGINE=metal` |
| Threads | The default. The router used 18 workers on 20 boards and 1 to 17 workers on 9 small boards |
| Pages | Ordinary pages |
| Inputs | DSN files that KiCad 10.0.9 exported with `pcbnew`, with the rules of each project. Pours stripped |
| Protocol | `tools/ab_bench.py --idle --warmup 1 --rounds 3 --require-identical`. The arm order rotates |
| Block | 36 minutes. Largest clock drift in one run: 0.0002 s. `timing.valid` is true |

`video` has a spread of 3.5% on the CPU arm and 1.2% on the Metal arm. The limit of the protocol is 5%.
Five other long boards have a spread of 5.3% to 6.5% on one arm or on the two arms.

**The slot.** No build, router, benchmark or KiCad process ran at the two checks, before and after the block.
The slot check of `ab_bench.py` operates only on Windows. Thus this check was made by hand, and not between the runs.
Desktop programs were active. The five busiest used 9% to 39% of one core each. [machine-state.txt](machine-state.txt) has the two checks.

## Checks after the timed block

[post.py](post.py) made one more pass on the 29 boards with two more arms:

- **The default build** (no `KR_NATIVE_GPU`). All 29 sessions and expansion counts are equal to the CPU arm.
- **Metal with `HR_GPU_VERIFY=1`.** The router compared each of the 4,499,920 used prices with the CPU value, bit for bit. No price was different.
  All 29 sessions are equal to the CPU arm.

The session files were also compared with the [record of item 94](../2026-12-19_item94-escape-lanes/README.md), made at `80b3995a`.
All 29 session files have the same SHA-256 as the default sessions of that record. KiCad 10.0.9 found no new DRC violation in those sessions.
The expansion counts and the routed counts are equal to `pc/0035` and `krt-boards/0028` on all 29 boards.
Thus the Mac with 18 workers gives the same bytes as StudyPC with 16 threads. The routed total is 6,857 of 7,635 connections.

## First block, not used

A first timed block ran on DSN files from the SWIG-free exporter of `tools/kicad_roundtrip.py`.
The system Python of this Mac has no `pcbnew` module, and the tool then uses that exporter without a message.
Those files are not the benchmark inputs. Their counts were different from the StudyPC records on 26 of the 29 boards.
The block was valid and gave the same answer: the same sessions in the two arms, 199.061 s against 199.149 s.
Its data is not in this folder. **On this Mac, export the boards with the Python of KiCad.**

## How to repeat

```sh
cmake -S . -B WORK/build-native -DCMAKE_BUILD_TYPE=Release -DKR_NATIVE_GPU=ON -DKR_GPU_ENGINES=metal
cmake -S . -B WORK/build-default -DCMAKE_BUILD_TYPE=Release
cmake --build WORK/build-native --parallel --target hyperroute hr_gpu_check
cmake --build WORK/build-default --parallel --target hyperroute
WORK/build-native/hr_gpu_check metal
# Export each of the 29 boards with the Python of KiCad, which has pcbnew:
/Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3 \
    tools/kicad_roundtrip.py prepare BOARD.kicad_pcb WORK/kdsns
# WORK/hr-cpu and WORK/hr-metal are two-line scripts:
#   HR_GPU_ENGINE=cpu   exec WORK/build-native/hyperroute "$@"
#   HR_GPU_ENGINE=metal exec WORK/build-native/hyperroute "$@"
cp bench/sweeps/2026-12-22_metal-price-m5-max/state.sh WORK/
python3 bench/sweeps/2026-12-22_metal-price-m5-max/run.py . WORK
python3 bench/sweeps/2026-12-22_metal-price-m5-max/post.py . WORK
```

The 29 boards are the 8 KiCad demos and the 21 boards of `bench/corpus/krt/`.
Check that line 6 of each DSN file has `(host_version "10.0.9")`. The SWIG-free exporter writes `"noswig"` there.

## What was not done

- One thread count only, the default. The record of November used one worker.
- The six boards of `bench/corpus/large/` and the private boards of item 5 were not run.
- Three rounds only. A difference smaller than the spread stays "not resolved".
- The slot was not checked between the runs.
- KiCad did not import these sessions on the Mac. The files have the same bytes as the sessions of item 94, which KiCad checked.
- The time of device start was not measured apart from the route.

## Files

| File | Contents |
|---|---|
| [ab.json](ab.json) | The summary and the 174 timed runs from `tools/ab_bench.py` |
| [post.json](post.json) | The 58 runs of the check pass, with the batches and the prices used |
| [inputs.json](inputs.json) | SHA-256 of each DSN file, each session file and each executable, and the rule options of each board |
| [machine-state.txt](machine-state.txt) | Power, power mode, thermal state and load, before and after the block |
| [run.py](run.py), [post.py](post.py), [state.sh](state.sh) | The scripts of the run |
| [reduce.py](reduce.py) | Makes the table and the totals of this page from the two JSON files |
