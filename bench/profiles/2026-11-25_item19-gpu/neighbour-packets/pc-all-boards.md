# StudyPC window-price packets on all 29 archived inputs

The one-worker Vulkan cells-async probe was measured against the paired scalar router on the exact archived DSNs and project rules. StudyPC was available for ordinary use. Both arms requested large pages. Six timed runs per board followed the two ordered-trace verification runs. Each timed cell is the median seconds [minimum–maximum] over three interleaved trials. The interval covers the entire process. The new native HIP window-pricing engine has its own screen on current exports.

| Board | Scalar CPU, s | Asynchronous GPU packets, s | Router connected | GPU time ranges |
|---|---:|---:|---:|---|
| ecc83-pp | 0.038 [0.038–0.042] | 0.164 [0.162–0.167] | 20/20 | longer |
| interf_u | 8.019 [7.997–8.374] | 10.355 [10.263–10.544] | 198/200 | longer |
| pic_programmer | 0.801 [0.784–0.803] | 1.065 [1.054–1.079] | 125/125 | longer |
| StickHub | 1.217 [1.177–1.244] | 1.581 [1.575–1.591] | 224/226 | longer |
| multichannel_mixer-unrouted | 0.614 [0.580–0.628] | 0.949 [0.919–0.949] | 160/160 | longer |
| complex_hierarchy | 0.215 [0.214–0.219] | 0.367 [0.363–0.367] | 112/112 | longer |
| kit-dev-coldfire-xilinx_5213 | 36.314 [35.854–36.460] | 45.647 [44.450–47.209] | 517/534 | longer |
| video | 121.794 [119.774–121.877] | 177.749 [174.884–181.282] | 1347/1458 | longer |
| cap_chain | 0.032 [0.030–0.033] | 0.151 [0.146–0.151] | 4/4 | longer |
| esp_prog | 0.151 [0.145–0.153] | 0.327 [0.316–0.336] | 46/46 | longer |
| fb_t2q_fresh | 18.459 [18.145–18.741] | 23.883 [23.631–24.351] | 111/139 | longer |
| fb_t2q_human | 16.332 [16.297–17.128] | 22.793 [22.430–23.133] | 115/139 | longer |
| fb_t2q_pairs | 18.121 [18.019–18.671] | 23.910 [23.735–24.785] | 111/139 | longer |
| fb_t2q_pairs2 | 21.163 [20.837–22.639] | 28.038 [27.456–28.068] | 111/139 | longer |
| flat_hierarchy | 1.318 [1.315–1.362] | 1.581 [1.563–1.639] | 127/127 | longer |
| glasgow_revC | 36.345 [35.889–36.526] | 51.358 [50.398–56.675] | 724/879 | longer |
| haasoscope_pro_max_test | 27.167 [26.910–27.562] | 40.333 [39.486–40.337] | 256/544 | longer |
| lvds_converter_dualclk | 0.234 [0.228–0.237] | 0.450 [0.434–0.452] | 54/54 | longer |
| orangecrab_ext_pll | 32.212 [31.614–32.587] | 46.336 [45.728–48.919] | 499/740 | longer |
| qfn_csi_underpad_diff | 0.175 [0.171–0.177] | 0.402 [0.394–0.409] | 4/4 | longer |
| qfn_diffpair_escape | 0.031 [0.030–0.035] | 0.150 [0.149–0.151] | 1/1 | longer |
| qfn_interior_pads | 0.031 [0.030–0.031] | 0.150 [0.150–0.152] | 3/3 | longer |
| qfn_underpad_coupling | 0.029 [0.029–0.031] | 0.029 [0.029–0.030] | 0/0 | overlap |
| rp2350_fpga_eensy_prePlane | 12.887 [12.662–13.094] | 19.071 [18.838–19.140] | 154/241 | longer |
| sonde_u | 0.160 [0.155–0.164] | 0.330 [0.323–0.362] | 66/66 | longer |
| splitflap_driver | 2.565 [2.458–2.684] | 3.512 [3.456–3.581] | 201/201 | longer |
| tigard | 6.212 [6.000–6.406] | 8.345 [8.325–8.566] | 282/311 | longer |
| ulx3s | 61.929 [60.039–63.186] | 89.635 [89.138–90.667] | 609/831 | longer |
| watchy | 1.528 [1.429–1.556] | 2.284 [2.179–2.319] | 159/192 | longer |

All 232 saved reports and sessions were reopened. Within each board, the input hash, canonical copper, searches, expansions and connected count matched. The CPU and GPU ordered expansion trace also matched on all 29 verification pairs. The GPU range lay above scalar on 28 boards, below scalar on 0 boards and overlapped on 1. These are results for this packet algorithm and the saved exports. Fourteen of the archived DSNs differ from today's exporter in graphic keepouts or local pad clearances. [Every row](pc-routes.jsonl) · [Export audit and method](README.md)

KiCad 10.0.8 imported both verification sessions on all 29 exact stripped boards (58 imports). The paired canonical sessions, connectivity, track/via metrics and total new-violation counts matched on every board. On these saved exports both arms introduced 6 errors on esp_prog, 2 on glasgow_revC, 21 on ulx3s and 6 on watchy, with zero on the other 25 boards. KiCad classified some violations differently between independent imports of the same copper on esp_prog and ulx3s. Both sets of classifications are preserved. The older eight-worker control has a different session on three boards. [Scalar imports](pc-packet-kicad-scalar.json) · [GPU imports](pc-packet-kicad-gpu.json)
