# Compact storage for static via permissions

The field-enabled video router performs 355,590,013 uncached via checks over two immutable tables. Each lookup previously loaded one signed 32-bit owner at a grid site. This experiment stores each distinct group of eight adjacent values once per via class. A 16-bit index selects the group and the low three bits of the site index select its owner. All values, including net IDs and special values, retain their exact 32 bits. Hash matches are checked by comparing all eight entries. The final partial group repeats its last value for padding. A field keeps the dense representation if the compact payload would be larger or equal, or if it would require more than 65,536 distinct groups.

On the M5 Max, Metal generated the fields from all 29 saved DSNs and project rules. The capture stopped after static preparation. The C++ checker reopened all 33 fields and compared every one of the 25,534,603 decoded values against its original entry. Two boundary tests also exercised exactly 65,536 distinct groups and a larger field that fell back to dense storage. The table counts the retained index and owner elements. Construction still uses a dense field and a temporary hash map. The GPU returns the existing dense buffer, so the savings apply to host lookup storage after construction. Measuring the complete route includes that construction and the cost of the additional indexed load. [Per-field checksums, sizes, input identities and build pins](m5-field-sizes.json)

| Board | Fields | Dense bytes | Compact bytes | Reduction |
|---|---:|---:|---:|---:|
| ecc83-pp | 1 | 224,896 | 32,840 | 85.4% |
| interf_u | 2 | 4,028,568 | 421,900 | 89.5% |
| pic_programmer | 2 | 5,097,416 | 532,928 | 89.5% |
| StickHub | 1 | 533,360 | 61,624 | 88.4% |
| multichannel_mixer-unrouted | 1 | 4,928,300 | 403,988 | 91.8% |
| complex_hierarchy | 1 | 1,305,600 | 142,496 | 89.1% |
| kit-dev-coldfire-xilinx_5213 | 2 | 16,188,200 | 1,537,364 | 90.5% |
| video | 2 | 32,548,360 | 3,319,236 | 89.8% |
| cap_chain | 1 | 217,300 | 19,598 | 91.0% |
| esp_prog | 1 | 193,800 | 35,730 | 81.6% |
| fb_t2q_fresh | 1 | 1,783,188 | 182,746 | 89.8% |
| fb_t2q_human | 1 | 1,783,188 | 183,962 | 89.7% |
| fb_t2q_pairs | 1 | 1,783,188 | 182,746 | 89.8% |
| fb_t2q_pairs2 | 1 | 1,783,188 | 182,458 | 89.8% |
| flat_hierarchy | 2 | 15,533,520 | 1,195,392 | 92.3% |
| glasgow_revC | 1 | 1,593,900 | 274,724 | 82.8% |
| haasoscope_pro_max_test | 1 | 2,542,144 | 208,772 | 91.8% |
| lvds_converter_dualclk | 1 | 717,100 | 69,588 | 90.3% |
| orangecrab_ext_pll | 1 | 480,168 | 97,820 | 79.6% |
| qfn_csi_underpad_diff | 1 | 362,100 | 29,064 | 92.0% |
| qfn_diffpair_escape | 1 | 168,100 | 13,036 | 92.2% |
| qfn_interior_pads | 1 | 168,100 | 14,540 | 91.4% |
| qfn_underpad_coupling | 0 | 0 | 0 | — |
| rp2350_fpga_eensy_prePlane | 1 | 266,448 | 55,694 | 79.1% |
| sonde_u | 1 | 1,480,464 | 130,866 | 91.2% |
| splitflap_driver | 1 | 2,985,796 | 295,638 | 90.1% |
| tigard | 1 | 864,900 | 141,450 | 83.6% |
| ulx3s | 1 | 1,939,140 | 348,686 | 82.0% |
| watchy | 1 | 637,980 | 87,170 | 86.3% |
| **All boards** | **33** | **102,138,412** | **10,202,056** | **90.0%** |

## Complete M5 Max routes

All 29 routes using the compact field reproduced their independent scalar sessions, searches, connections and non-time work counters. The routes performed 2,927,274,208 expansions in total. KiCad 10.0.8 imported the new sessions into the stripped boards used for the scalar comparisons. Connectivity, track and via metrics and DRC agreed on all 29 boards, with zero new violations. The run used one routing worker, Metal pricing and the saved rule floors for each board. [Sessions, reports, device logs, binary pins and per-board KiCad results](m5-all-board-routes.zip)

## Reproduction

Use two private copies of the [owner-field experiment](../via-owners/README.md). Apply [capture.py](capture.py) to the first and build with owner fields and Metal enabled. Run `fields.py ROUTER INPUTS NEW_CAPTURE_DIR`. Compile `check.cpp` with a C++20 compiler and run `verify.py CHECKER CAPTURE_DIR OUTPUT.json`. Applying [instrument.py](instrument.py) to the second copy enables the compact table in the complete router. Its CPU and GPU producers share the same decoder.

On StudyPC, [after-profile.ps1](after-profile.ps1) waits for the checked field-enabled video profile before using the [four-arm timing driver](../via-cached-reject/study.ps1). Place both drivers, `instrument.py`, `capture.py` and `compact.hpp` in the new experiment directory. The dense owner-field control and candidate share the same pinned ROCm 10.2.0 pricing DLL. The Radeon checks precede the three-round screen on ecc83-pp, StickHub and video. The requested M5 Max comparison uses the same four arms with Metal.

## Three-board StudyPC verification

The RX 9070 XT completed ecc83-pp, StickHub and video with the compact field. Reopening the three DSNs, rules, reports and sessions against independent scalar references confirmed every canonical route and non-time work counter. Their session hashes also match the published KiCad imports on the same boards. The checked video run consumed 29,076,030 prices; StickHub consumed 55,453. On ecc83-pp the GPU opened and submitted seven batches, and the host consumed zero prices. [Pinned binaries’ hashes, device logs, sessions, reports and matched KiCad records](studypc-three-checks.zip)

## M5 Max whole-route timings

On video, the CPU median fell by 1.023 s (1.0%) with compact storage. The dense CPU range was 98.727–99.580 s, and the compact range was 98.207–98.433 s. The Metal median went from 98.114 to 98.561 s with overlapping ranges. The 89.8% reduction refers to the retained lookup data. Neither software arm measured a comparable reduction in complete route time. Both StickHub timing comparisons overlapped. Three rounds per arm were interleaved on the M5 Max with one worker; the resumed run retained its first ten rows. All 36 routes matched scalar sessions and work. [Every trial and all per-board elapsed, setup and negotiation ranges](m5-max-timings.md)

## StudyPC whole-route timings

Dense and compact whole-route ranges overlapped in both comparisons on ecc83-pp, StickHub and video. The video CPU median moved from 115.964 to 115.859 s and the HIP median from 115.831 to 117.632 s. The largest compact HIP time was 118.469 s. Each median comes from three interleaved runs with one routing worker and large pages. All 36 complete sessions and reports matched independent scalar references. On these three boards the storage benefit is established and the whole-route speed difference on StudyPC remains unresolved. [Per-board medians, full ranges and raw trials](studypc-timings.md)
