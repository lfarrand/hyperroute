# Deferred HIP timing on all 29 current boards

On StudyPC, three interleaved rounds timed a single-worker CPU route, eager HIP and deferred HIP for every current export. All 261 complete processes used large pages and the same native executable and module. The initial 3-board screen and the remaining 26-board run rotated the variants within their respective cohorts. The PC was available for normal use. Each measurement includes router startup, routing, session writing and exit.

Every saved session and JSON report was reopened. Canonical copper, expansions, searches and routed connections matched the independent scalar reference on each exact DSN and project rule set. The 29 independent deferred HIP KiCad imports matched the scalar imports with zero new violations. [Route and KiCad checks](README.md#deferred-hip-on-all-29-current-exports)

| Board | CPU s, median [range] | Eager HIP s | Deferred HIP s | Deferred opened HIP |
|---|---:|---:|---:|:---:|
| ecc83-pp | 0.037 [0.035–0.037] | 0.389 [0.371–0.396] | 0.036 [0.036–0.036] | no |
| interf_u | 8.222 [8.084–8.272] | 8.931 [8.668–8.956] | 8.915 [8.691–8.970] | yes |
| pic_programmer | 0.961 [0.951–0.976] | 1.282 [1.244–1.303] | 0.927 [0.904–0.959] | no |
| StickHub | 1.182 [1.159–1.184] | 1.523 [1.520–1.570] | 1.175 [1.169–1.179] | no |
| multichannel_mixer-unrouted | 0.623 [0.601–0.626] | 0.943 [0.918–1.020] | 0.604 [0.592–0.616] | no |
| complex_hierarchy | 0.248 [0.239–0.252] | 0.574 [0.566–0.600] | 0.238 [0.238–0.249] | no |
| kit-dev-coldfire-xilinx_5213 | 33.671 [33.518–33.986] | 33.925 [33.865–34.362] | 34.420 [33.871–35.390] | yes |
| video | 118.741 [118.403–119.509] | 124.178 [121.208–130.686] | 119.673 [119.385–121.972] | yes |
| cap_chain | 0.029 [0.028–0.029] | 0.353 [0.345–0.356] | 0.030 [0.029–0.030] | no |
| esp_prog | 0.202 [0.201–0.203] | 0.527 [0.515–0.531] | 0.202 [0.201–0.212] | no |
| fb_t2q_fresh | 17.728 [17.598–17.889] | 18.357 [18.355–18.429] | 18.145 [17.997–18.449] | yes |
| fb_t2q_human | 16.355 [16.174–16.361] | 16.981 [16.872–17.043] | 16.693 [16.592–16.785] | yes |
| fb_t2q_pairs | 17.961 [17.856–18.553] | 18.298 [17.954–18.446] | 18.221 [17.941–18.471] | yes |
| fb_t2q_pairs2 | 20.678 [20.553–20.826] | 21.224 [20.940–21.263] | 20.953 [20.878–21.223] | yes |
| flat_hierarchy | 1.533 [1.522–1.540] | 1.808 [1.806–1.905] | 1.509 [1.505–1.568] | no |
| glasgow_revC | 36.092 [35.814–37.192] | 36.871 [36.689–37.681] | 37.837 [36.656–38.089] | yes |
| haasoscope_pro_max_test | 26.986 [26.102–27.462] | 27.015 [26.651–27.308] | 26.807 [26.531–27.880] | yes |
| lvds_converter_dualclk | 0.232 [0.230–0.241] | 0.574 [0.549–0.579] | 0.225 [0.220–0.228] | no |
| orangecrab_ext_pll | 27.717 [26.853–28.525] | 27.951 [27.338–29.002] | 28.414 [27.795–28.817] | yes |
| qfn_csi_underpad_diff | 0.166 [0.166–0.186] | 0.519 [0.472–0.555] | 0.175 [0.172–0.176] | no |
| qfn_diffpair_escape | 0.032 [0.028–0.033] | 0.351 [0.351–0.401] | 0.030 [0.028–0.034] | no |
| qfn_interior_pads | 0.029 [0.028–0.033] | 0.401 [0.355–0.415] | 0.029 [0.029–0.030] | no |
| qfn_underpad_coupling | 0.030 [0.027–0.031] | 0.354 [0.349–0.410] | 0.030 [0.027–0.031] | no |
| rp2350_fpga_eensy_prePlane | 12.894 [12.397–12.911] | 13.351 [12.823–13.633] | 12.871 [12.757–13.363] | yes |
| sonde_u | 0.199 [0.191–0.201] | 0.542 [0.521–0.552] | 0.196 [0.196–0.199] | no |
| splitflap_driver | 2.540 [2.529–2.555] | 3.010 [2.889–3.012] | 2.903 [2.826–3.054] | yes |
| tigard | 6.190 [5.916–6.202] | 6.581 [6.546–6.617] | 6.543 [6.243–6.568] | yes |
| ulx3s | 66.309 [65.490–69.113] | 70.052 [67.188–70.067] | 66.977 [66.468–68.688] | yes |
| watchy | 1.206 [1.194–1.222] | 1.534 [1.500–1.580] | 1.180 [1.178–1.230] | no |

Comparing deferred HIP with CPU, the full timing ranges overlapped on 22 boards. They separated in favour of deferred HIP on lvds_converter_dualclk, which completed on CPU before HIP activation. CPU had the lower range on six boards. On video the CPU and deferred ranges overlap. The 3× identical-video target remains open. Deferral avoided opening the native module on 15 boards.

[Initial 27 timing rows](hip-deferred-timed.jsonl) · [Initial settings](hip-deferred-settings.json) · [Remaining 234 timing rows](hip-deferred-current-26-timed.jsonl) · [Remaining settings](hip-deferred-current-26-timing-settings.json)
