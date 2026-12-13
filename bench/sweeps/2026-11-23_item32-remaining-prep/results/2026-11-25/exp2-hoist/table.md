exit: exp2-hoist exit 0
| board | clang-base (s) | clang-hoist (s) | session | exp |
|---|---|---|---|---|
| StickHub | 1.59 [1.58..1.64] | 1.58 [1.53..1.59] (1.01x) | same | same |
| cap_chain | 0.12 [0.11..0.15] ÔÜá | 0.11 [0.11..0.15] (1.05x) ÔÜá | same | same |
| complex_hierarchy | 0.35 [0.32..0.40] ÔÜá | 0.35 [0.33..0.40] (0.99x) ÔÜá | same | same |
| ecc83-pp | 0.12 [0.12..0.15] ÔÜá | 0.12 [0.11..0.14] (0.97x) ÔÜá | same | same |
| esp_prog | 0.26 [0.25..0.29] ÔÜá | 0.26 [0.25..0.29] (0.99x) ÔÜá | same | same |
| fb_t2q_fresh | 23.57 [23.11..24.14] | 23.72 [23.16..23.91] (0.99x) | same | same |
| fb_t2q_human | 20.53 [20.51..22.62] ÔÜá | 21.02 [20.15..21.34] (0.98x) ÔÜá | same | same |
| fb_t2q_pairs | 23.48 [22.34..23.81] ÔÜá | 22.46 [22.10..22.85] (1.04x) | same | same |
| fb_t2q_pairs2 | 27.73 [26.47..28.49] ÔÜá | 26.64 [25.73..28.13] (1.04x) ÔÜá | same | same |
| flat_hierarchy | 1.77 [1.68..2.00] ÔÜá | 1.74 [1.66..1.85] (1.02x) ÔÜá | same | same |
| glasgow_revC | 0.66 [0.64..1.00] ÔÜá | 0.63 [0.60..0.71] (1.04x) ÔÜá | same | same |
| haasoscope_pro_max_test | 34.85 [34.39..37.07] ÔÜá | 33.90 [33.75..36.03] (1.03x) ÔÜá | same | same |
| interf_u | 9.97 [9.58..10.98] ÔÜá | 10.07 [9.60..11.06] (0.99x) ÔÜá | same | same |
| kit-dev-coldfire-xilinx_5213 | 45.19 [44.09..50.44] ÔÜá | 44.88 [43.66..48.87] (1.01x) ÔÜá | same | same |
| lvds_converter_dualclk | 0.35 [0.31..0.40] ÔÜá | 0.33 [0.32..0.41] (1.06x) ÔÜá | same | same |
| multichannel_mixer-unrouted | 0.85 [0.79..0.90] ÔÜá | 0.85 [0.76..0.91] (1.01x) ÔÜá | same | same |
| orangecrab_ext_pll | 39.59 [39.56..44.25] ÔÜá | 38.72 [38.09..41.82] (1.02x) ÔÜá | same | same |
| pic_programmer | 1.02 [0.91..1.11] ÔÜá | 1.08 [1.03..1.18] (0.94x) ÔÜá | same | same |
| qfn_csi_underpad_diff | 0.30 [0.28..0.32] ÔÜá | 0.29 [0.28..0.31] (1.02x) ÔÜá | same | same |
| qfn_diffpair_escape | 0.11 [0.10..0.13] ÔÜá | 0.10 [0.10..0.12] (1.01x) ÔÜá | same | same |
| qfn_interior_pads | 0.11 [0.10..0.12] ÔÜá | 0.10 [0.10..0.12] (1.07x) ÔÜá | same | same |
| qfn_underpad_coupling | 0.10 [0.10..0.12] ÔÜá | 0.10 [0.09..0.11] (1.00x) ÔÜá | same | same |
| rp2350_fpga_eensy_prePlane | 10.44 [10.26..11.29] ÔÜá | 10.83 [9.87..11.26] (0.96x) ÔÜá | same | same |
| sonde_u | 0.27 [0.25..0.31] ÔÜá | 0.27 [0.23..0.27] (0.98x) ÔÜá | same | same |
| splitflap_driver | 3.10 [2.91..3.13] ÔÜá | 3.14 [2.83..3.23] (0.99x) ÔÜá | same | same |
| tigard | 7.60 [7.22..8.05] ÔÜá | 7.18 [7.08..7.67] (1.06x) ÔÜá | same | same |
| ulx3s | 79.95 [78.09..82.39] ÔÜá | 78.07 [76.99..78.41] (1.02x) | same | same |
| video | 148.75 [147.79..149.58] | 146.62 [144.29..148.22] (1.01x) | same | same |
| watchy | 1.94 [1.89..2.04] ÔÜá | 1.97 [1.93..2.01] (0.99x) | same | same |
failures: []
differences: []
wide ranges (>5%): ['cap_chain/clang-base 28%', 'cap_chain/clang-hoist 30%', 'complex_hierarchy/clang-base 23%', 'complex_hierarchy/clang-hoist 19%', 'ecc83-pp/clang-base 23%', 'ecc83-pp/clang-hoist 25%', 'esp_prog/clang-base 19%', 'esp_prog/clang-hoist 16%', 'fb_t2q_human/clang-base 10%', 'fb_t2q_human/clang-hoist 6%', 'fb_t2q_pairs/clang-base 6%', 'fb_t2q_pairs2/clang-base 7%', 'fb_t2q_pairs2/clang-hoist 9%', 'flat_hierarchy/clang-base 18%', 'flat_hierarchy/clang-hoist 11%', 'glasgow_revC/clang-base 55%', 'glasgow_revC/clang-hoist 17%', 'haasoscope_pro_max_test/clang-base 8%', 'haasoscope_pro_max_test/clang-hoist 7%', 'interf_u/clang-base 14%', 'interf_u/clang-hoist 15%', 'kit-dev-coldfire-xilinx_5213/clang-base 14%', 'kit-dev-coldfire-xilinx_5213/clang-hoist 12%', 'lvds_converter_dualclk/clang-base 26%', 'lvds_converter_dualclk/clang-hoist 27%', 'multichannel_mixer-unrouted/clang-base 13%', 'multichannel_mixer-unrouted/clang-hoist 17%', 'orangecrab_ext_pll/clang-base 12%', 'orangecrab_ext_pll/clang-hoist 10%', 'pic_programmer/clang-base 20%', 'pic_programmer/clang-hoist 14%', 'qfn_csi_underpad_diff/clang-base 13%', 'qfn_csi_underpad_diff/clang-hoist 9%', 'qfn_diffpair_escape/clang-base 27%', 'qfn_diffpair_escape/clang-hoist 14%', 'qfn_interior_pads/clang-base 15%', 'qfn_interior_pads/clang-hoist 12%', 'qfn_underpad_coupling/clang-base 22%', 'qfn_underpad_coupling/clang-hoist 18%', 'rp2350_fpga_eensy_prePlane/clang-base 10%', 'rp2350_fpga_eensy_prePlane/clang-hoist 13%', 'sonde_u/clang-base 21%', 'sonde_u/clang-hoist 14%', 'splitflap_driver/clang-base 7%', 'splitflap_driver/clang-hoist 13%', 'tigard/clang-base 11%', 'tigard/clang-hoist 8%', 'ulx3s/clang-base 5%', 'watchy/clang-base 8%']
sha256: {
 "exp2-hoist.json": "248be5d66ef8bd40be317f1d2d752168d396d8e71a4103d0dc615a1835a23c6f",
 "exp2-hoist.out": "7023ad2ead84054d6afd9c453e3d659f29628db38b13efe61cd2511f86707e93",
 "exp2-hoist.err": "9808adbf8d72dfec28d8f58a88f13204483186a80514f8c206b29d22ddef108e",
 "exp2-hoist.exit": "cf87101569f522d9e5dd44881ad9bce9707566cf47085eea330f579b4369ac3d",
 "runs.jsonl": "1a791f9b73cef3e173e342fd5b778594d7135df6b767d04a77caf96ebbc3c83a"
}
