# GPU packet verification on all current exports

KiCad 10.0.8 exported the eight demos and 21 corpus boards at `cf53e5e`. A one-worker scalar reference and the asynchronous window-price packet backend each ran on the M5 Max using the same DSN and project rules per board. The packet implementation used Vulkan through MoltenVK and checked every consumed GPU price against the scalar expression. Timing was disabled. The previous StudyPC speed screen used archived exports.

Across 29 boards, the GPU supplied 80,649,149 checked prices on 24 boards. Every pair matched its ordered fine-expansion fingerprint, fine-expansion count, window count, complete expansion and search counts, routed connections and canonical session hash. KiCad independently imported both saved sessions against each exact stripped board. All 58 imports had zero new violations and each pair matched in DRC, connectivity and copper metrics.

| Board | KiCad connected | Vias | GPU prices checked |
|---|---:|---:|---:|
| video | 1347/1458 | 707 | 24,795,862 |
| esp_prog | 45/46 | 18 | 8,274 |
| watchy | 157/192 | 59 | 81,770 |
| ulx3s | 608/827 | 198 | 11,048,544 |
| ecc83-pp | 20/20 | 0 | 0 |
| interf_u | 198/200 | 77 | 879,794 |
| pic_programmer | 125/125 | 7 | 37,025 |
| StickHub | 224/226 | 65 | 46,802 |
| multichannel_mixer-unrouted | 160/160 | 34 | 35,616 |
| complex_hierarchy | 112/112 | 3 | 2,753 |
| kit-dev-coldfire-xilinx_5213 | 518/534 | 284 | 5,343,963 |
| cap_chain | 4/4 | 0 | 0 |
| fb_t2q_fresh | 111/139 | 87 | 3,735,062 |
| fb_t2q_human | 115/139 | 105 | 4,037,970 |
| fb_t2q_pairs | 111/139 | 87 | 3,844,117 |
| fb_t2q_pairs2 | 111/139 | 86 | 5,020,937 |
| flat_hierarchy | 127/127 | 10 | 39,793 |
| glasgow_revC | 657/811 | 262 | 7,089,448 |
| haasoscope_pro_max_test | 256/544 | 78 | 3,759,707 |
| lvds_converter_dualclk | 54/54 | 21 | 7,632 |
| orangecrab_ext_pll | 493/735 | 114 | 6,367,160 |
| qfn_csi_underpad_diff | 4/4 | 3 | 61,063 |
| qfn_diffpair_escape | 1/1 | 0 | 0 |
| qfn_interior_pads | 3/3 | 0 | 0 |
| qfn_underpad_coupling | 0/0 | 0 | 0 |
| rp2350_fpga_eensy_prePlane | 140/227 | 41 | 3,482,510 |
| sonde_u | 66/66 | 4 | 3,173 |
| splitflap_driver | 201/201 | 116 | 237,914 |
| tigard | 261/290 | 98 | 682,260 |

[All 58 route checks](current-verify.jsonl) · [Binary, shader, rules and interval](current-verify-settings.json) · [Scalar KiCad imports](current-trace-cpu-kicad.json) · [GPU KiCad imports](current-verify-cells-async-kicad.json)
