# Step C6: Via Rise After #112 and Plan Item 16 Follow-Up

Working branch: `step-c6-via-rise-item16` (from `main` at `25380761`).

## Baseline via counts across #113 and #112

From `bench/history/pc/0013` (pre-#113), `pc/0014` (#113), and `pc/0015` (#112):

| Board | pc/0013 (pre-#113) | pc/0014 (#113) | pc/0015 (#112) | Δvias (15−14) | Δrouted (15−14) |
|---|---:|---:|---:|---:|---:|
| ecc83-pp | 20/20 · 0v | 20/20 · 0v | 20/20 · 0v | 0 | 0 |
| interf_u | 198/200 · 77v | 198/200 · 72v | 197/200 · 88v | +16 | −1 |
| pic_programmer | 125/125 · 7v | 125/125 · 2v | 125/125 · 5v | +3 | 0 |
| StickHub | 224/226 · 65v | 224/226 · 59v | 224/226 · 51v | −8 | 0 |
| multichannel_mixer-unrouted | 160/160 · 34v | 160/160 · 29v | 160/160 · 41v | +12 | 0 |
| complex_hierarchy | 112/112 · 3v | 112/112 · 0v | 112/112 · 0v | 0 | 0 |
| kit-dev-coldfire-xilinx_5213 | 518/534 · 284v | 518/534 · 249v | 530/534 · 287v | +38 | +12 |
| video | 1347/1458 · 707v | 1347/1458 · 638v | 1424/1458 · 935v | +297 | +77 |
| **Total (8 demos)** | **2704/2835 · 1177v** | **2704/2835 · 1049v** | **2792/2835 · 1407v** | **+358** | **+88** |

Note: `docs/PLAN.md` quotes 1,190 pre-#113 vias (`pc/0012`/pre-#113 baseline before #98/#104); `pc/0013` has 1,177. Both 10% bars are tracked (≤1,071 against 1,190; ≤1,059 against 1,177).

*(Diagnosis and full 29-board results in progress.)*
