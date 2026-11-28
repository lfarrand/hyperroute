exit: exp3c-norm-krt exit 0
| board | pre42-hypot (s) | pr42-sqrt (s) | session | exp |
|---|---|---|---|---|
| cap_chain | 0.12 [0.12..0.14] ÔÜá | 0.12 [0.12..0.15] (0.98x) ÔÜá | same | same |
| esp_prog | 0.40 [0.39..0.48] ÔÜá | 0.38 [0.38..0.48] (1.07x) ÔÜá | same | same |
| fb_t2q_fresh | 27.90 [27.89..37.16] ÔÜá | 27.41 [27.33..37.29] (1.02x) ÔÜá | same | same |
| fb_t2q_human | 28.78 [28.72..39.53] ÔÜá | 28.92 [28.31..39.21] (0.99x) ÔÜá | same | same |
| fb_t2q_pairs | 28.71 [28.27..38.91] ÔÜá | 28.25 [27.44..38.02] (1.02x) ÔÜá | same | same |
| fb_t2q_pairs2 | 27.11 [26.40..35.85] ÔÜá | 26.44 [26.10..34.72] (1.02x) ÔÜá | same | same |
| flat_hierarchy | 6.82 [6.71..8.90] ÔÜá | 6.91 [6.56..8.91] (0.99x) ÔÜá | same | same |
| glasgow_revC | 1.76 [1.72..2.01] ÔÜá | 1.70 [1.68..1.91] (1.04x) ÔÜá | same | same |
| haasoscope_pro_max_test | 76.78 [59.34..81.27] ÔÜá | 76.75 [59.48..81.38] (1.00x) ÔÜá | same | same |
| lvds_converter_dualclk | 0.73 [0.60..0.77] ÔÜá | 0.69 [0.57..0.74] (1.07x) ÔÜá | same | same |
| orangecrab_ext_pll | 57.95 [46.12..58.50] ÔÜá | 57.54 [45.71..57.88] (1.01x) ÔÜá | same | same |
| qfn_csi_underpad_diff | 0.44 [0.39..0.51] ÔÜá | 0.46 [0.37..0.48] (0.96x) ÔÜá | same | same |
| qfn_diffpair_escape | 0.12 [0.12..0.13] ÔÜá | 0.12 [0.11..0.13] (1.02x) ÔÜá | same | same |
| qfn_interior_pads | 0.13 [0.11..0.15] ÔÜá | 0.12 [0.10..0.15] (1.05x) ÔÜá | same | same |
| qfn_underpad_coupling | 0.11 [0.11..0.14] ÔÜá | 0.12 [0.10..0.13] (0.93x) ÔÜá | same | same |
| rp2350_fpga_eensy_prePlane | 10.05 [8.31..10.20] ÔÜá | 9.70 [7.96..9.80] (1.04x) ÔÜá | same | same |
| sonde_u | 0.57 [0.49..0.60] ÔÜá | 0.55 [0.50..0.61] (1.03x) ÔÜá | same | same |
| splitflap_driver | 9.08 [7.46..9.22] ÔÜá | 8.58 [7.16..8.66] (1.06x) ÔÜá | same | same |
| tigard | 20.69 [16.26..20.74] ÔÜá | 19.82 [15.77..19.97] (1.04x) ÔÜá | same | same |
| ulx3s | 144.04 [115.33..145.02] ÔÜá | 143.14 [142.85..145.03] (1.01x) | same | same |
| watchy | 5.50 [5.44..5.68] | 5.27 [5.17..5.30] (1.04x) | same | same |
failures: []
differences: []
wide ranges (>5%): ['cap_chain/pre42-hypot 18%', 'cap_chain/pr42-sqrt 26%', 'esp_prog/pre42-hypot 23%', 'esp_prog/pr42-sqrt 28%', 'fb_t2q_fresh/pre42-hypot 33%', 'fb_t2q_fresh/pr42-sqrt 36%', 'fb_t2q_human/pre42-hypot 38%', 'fb_t2q_human/pr42-sqrt 38%', 'fb_t2q_pairs/pre42-hypot 37%', 'fb_t2q_pairs/pr42-sqrt 37%', 'fb_t2q_pairs2/pre42-hypot 35%', 'fb_t2q_pairs2/pr42-sqrt 33%', 'flat_hierarchy/pre42-hypot 32%', 'flat_hierarchy/pr42-sqrt 34%', 'glasgow_revC/pre42-hypot 17%', 'glasgow_revC/pr42-sqrt 13%', 'haasoscope_pro_max_test/pre42-hypot 29%', 'haasoscope_pro_max_test/pr42-sqrt 29%', 'lvds_converter_dualclk/pre42-hypot 23%', 'lvds_converter_dualclk/pr42-sqrt 25%', 'orangecrab_ext_pll/pre42-hypot 21%', 'orangecrab_ext_pll/pr42-sqrt 21%', 'qfn_csi_underpad_diff/pre42-hypot 28%', 'qfn_csi_underpad_diff/pr42-sqrt 23%', 'qfn_diffpair_escape/pre42-hypot 15%', 'qfn_diffpair_escape/pr42-sqrt 23%', 'qfn_interior_pads/pre42-hypot 29%', 'qfn_interior_pads/pr42-sqrt 39%', 'qfn_underpad_coupling/pre42-hypot 23%', 'qfn_underpad_coupling/pr42-sqrt 25%', 'rp2350_fpga_eensy_prePlane/pre42-hypot 19%', 'rp2350_fpga_eensy_prePlane/pr42-sqrt 19%', 'sonde_u/pre42-hypot 19%', 'sonde_u/pr42-sqrt 20%', 'splitflap_driver/pre42-hypot 19%', 'splitflap_driver/pr42-sqrt 17%', 'tigard/pre42-hypot 22%', 'tigard/pr42-sqrt 21%', 'ulx3s/pre42-hypot 21%']
sha256: {
 "exp3c-norm-krt.json": "c8672f26337d59322f84d79046ebb7d841ffd7460aa1a28195f39745f0ec4464",
 "exp3c-norm-krt.out": "91f2277239db12b6c2a09f018a2f9a336091a5074cc9590b7b3036ade8417c9c",
 "exp3c-norm-krt.err": "94be72845a9deaee816d76b49f19810c52dd09afeebb395b543e2b56521a017f",
 "exp3c-norm-krt.exit": "9641ef32970dac7eb951607a831802e12f902f0149fb5a6beb2cc8a716ab389e",
 "runs.jsonl": "428f09b54f495ff1363e9005eb6362707270c00165d70dc8e1948fd349b396fb"
}
