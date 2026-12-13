# Item 12 Stage 1 Screen: Exact Copper Stamp-Overlap K-Coloring

> **Scope note:** This GitHub Actions run is a **5-board functional, stamp-overlap coloring, and expansion screen** (matched options: `--profile-nets --max-scratch-mb 8192 --conflict-color N`). Wall-clock speed verdicts are **not** claimed from a 5-board cloud subset; PC wall-clock timing across all 8 demos and all 21 KRT boards runs only after the coordinator grants the PC slot.

- **Checked-out commit:** `3679536a3a884af2d3aa4c942f50fa80a4434b51` (PR head `3679536a3a884af2d3aa4c942f50fa80a4434b51`, PR base `95574227d20cfbbda0810b9f8bbf12538c22bdce`)
- **KiCad:** `10.0.8` (`lfarrand/kicad-packages@ae141b87213936c3b8d472889a5ad0f48c2a652a`)
- **Compiler:** `c++ (Ubuntu 13.3.0-6ubuntu2~24.04.1) 13.3.0`

## 1. Five-Board Functional, Per-Net Preservation, Stamp-Overlap Coloring, and Expansion Screen

| Board | Variant | Routed (KiCad) | Δ KiCad | Δ Router | Lost Nets (Router / KiCad) | New DRC | Passes | Total Exp | Exp vs Default | Neg Exp Ratio | Avg Batch | Max Colors | Cut % | Fallback | Pred 8w Lag-LPT | Pred 8w Ora-LPT |
|---|---|---:|---:|---:|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| pic_programmer | `default` | 125/125 | 0 | 0 | 0 / 0 | 0 | 17 | 5,311,093 | 1.000x | 1.000x | 1.2 | 0 | - | 0 | 1.01x | 1.01x |
| pic_programmer | `cc0` | 125/125 | +0 | +0 | 0 / 0 | 0 | 17 | 5,013,079 | 0.944x | 0.930x | 3.0 | 5 | 100.0% | 0 | 1.54x | 1.54x |
| pic_programmer | `cc1` | 125/125 | +0 | +0 | 0 / 0 | 0 | 19 | 9,148,784 | 1.723x | 1.725x | 15.2 | 1 | 0.0% | 0 | 4.37x | 4.37x |
| pic_programmer | `cc2` | 125/125 | +0 | +0 | 0 / 0 | 0 | 22 | 7,302,014 | 1.375x | 1.362x | 3.9 | 2 | 74.1% | 0 | 1.94x | 1.94x |
| pic_programmer | `cc3` | 125/125 | +0 | +0 | 0 / 0 | 0 | 13 | 4,063,258 | 0.765x | 0.767x | 3.4 | 3 | 93.8% | 0 | 1.55x | 1.55x |
| pic_programmer | `cc4` | 125/125 | +0 | +0 | 0 / 0 | 0 | 14 | 4,279,716 | 0.806x | 0.801x | 2.8 | 4 | 98.1% | 0 | 1.34x | 1.34x |
| StickHub | `default` | 224/226 | 0 | 0 | 0 / 0 | 0 | 40 | 6,632,984 | 1.000x | 1.000x | 1.1 | 0 | - | 0 | 1.01x | 1.01x |
| StickHub | `cc0` | 221/226 | -3 | -3 | 3 / 3 | 0 | 17 | 15,607,947 | 2.353x | 0.755x | 5.0 | 6 | 100.0% | 0 | 1.41x | 1.41x |
| StickHub | `cc1` | 218/226 | -6 | -6 | 5 / 5 | 0 | 40 | 23,539,293 | 3.549x | 2.429x | 26.5 | 1 | 0.0% | 0 | 3.30x | 3.30x |
| StickHub | `cc2` | 218/226 | -6 | -6 | 3 / 3 | 0 | 18 | 35,105,242 | 5.293x | 1.000x | 13.9 | 2 | 61.7% | 0 | 2.30x | 2.30x |
| StickHub | `cc3` | 217/226 | -7 | -7 | 7 / 7 | 0 | 13 | 14,582,306 | 2.198x | 0.638x | 8.7 | 3 | 88.1% | 0 | 1.74x | 1.74x |
| StickHub | `cc4` | 218/226 | -6 | -6 | 3 / 3 | 0 | 29 | 8,962,065 | 1.351x | 1.080x | 3.5 | 4 | 97.3% | 0 | 1.26x | 1.26x |
| interf_u | `default` | 198/200 | 0 | 0 | 0 / 0 | 0 | 19 | 57,178,706 | 1.000x | 1.000x | 1.2 | 0 | - | 0 | 1.05x | 1.05x |
| interf_u | `cc0` | 191/200 | -7 | -7 | 7 / 7 | 0 | 21 | 68,122,644 | 1.191x | 1.464x | 9.8 | 11 | 100.0% | 0 | 2.97x | 2.98x |
| interf_u | `cc1` | 190/200 | -8 | -8 | 7 / 7 | 0 | 40 | 86,168,444 | 1.507x | 2.602x | 60.4 | 1 | 0.0% | 0 | 7.92x | 7.95x |
| interf_u | `cc2` | 189/200 | -9 | -9 | 8 / 8 | 0 | 28 | 81,744,846 | 1.430x | 1.439x | 31.4 | 2 | 58.7% | 0 | 6.04x | 6.76x |
| interf_u | `cc3` | 192/200 | -6 | -6 | 7 / 7 | 0 | 13 | 50,467,184 | 0.883x | 0.732x | 22.5 | 3 | 80.1% | 0 | 5.13x | 5.49x |
| interf_u | `cc4` | 188/200 | -10 | -10 | 9 / 9 | 0 | 12 | 90,073,007 | 1.575x | 0.754x | 17.9 | 4 | 90.7% | 0 | 4.21x | 4.24x |
| coldfire | `default` | 517/534 | 0 | 0 | 0 / 0 | 0 | 16 | 192,475,837 | 1.000x | 1.000x | 1.3 | 0 | - | 0 | 1.03x | 1.03x |
| coldfire | `cc0` | 519/534 | +2 | +2 | 12 / 12 | 0 | 17 | 218,175,244 | 1.134x | 1.181x | 11.6 | 23 | 100.0% | 0 | 3.02x | 3.03x |
| coldfire | `cc1` | 513/534 | -4 | -4 | 14 / 14 | 0 | 40 | 595,182,672 | 3.092x | 4.640x | 120.2 | 1 | 0.0% | 0 | 7.98x | 7.99x |
| coldfire | `cc2` | 507/534 | -10 | -10 | 21 / 21 | 0 | 27 | 319,637,838 | 1.661x | 2.145x | 46.8 | 2 | 55.0% | 0 | 7.03x | 7.09x |
| coldfire | `cc3` | 510/534 | -7 | -7 | 16 / 16 | 0 | 20 | 247,459,674 | 1.286x | 1.531x | 33.0 | 3 | 75.6% | 0 | 5.47x | 5.51x |
| coldfire | `cc4` | 517/534 | +0 | +0 | 12 / 12 | 0 | 13 | 198,182,152 | 1.030x | 0.979x | 26.9 | 4 | 85.6% | 0 | 4.57x | 4.67x |
| video | `default` | 1347/1458 | 0 | 0 | 0 / 0 | 0 | 15 | 715,031,871 | 1.000x | 1.000x | 1.5 | 0 | - | 0 | 1.08x | 1.08x |
| video | `cc0` | 1347/1458 | +0 | +0 | 0 / 0 | 0 | 15 | 715,031,871 | 1.000x | 1.000x | 1.6 | 1 | - | 14 | 1.12x | 1.12x |
| video | `cc1` | 1347/1458 | +0 | +0 | 0 / 0 | 0 | 15 | 715,031,871 | 1.000x | 1.000x | 1.6 | 1 | - | 14 | 1.12x | 1.12x |
| video | `cc2` | 1347/1458 | +0 | +0 | 0 / 0 | 0 | 15 | 715,031,871 | 1.000x | 1.000x | 1.6 | 1 | - | 14 | 1.12x | 1.12x |
| video | `cc3` | 1347/1458 | +0 | +0 | 0 / 0 | 0 | 15 | 715,031,871 | 1.000x | 1.000x | 1.6 | 1 | - | 14 | 1.12x | 1.12x |
| video | `cc4` | 1347/1458 | +0 | +0 | 0 / 0 | 0 | 15 | 715,031,871 | 1.000x | 1.000x | 1.6 | 1 | - | 14 | 1.12x | 1.12x |

## 2. `video` Negotiation Speedup Sensitivity (Same-Candidate 8w vs 1w, and Candidate vs Default)

Item 12's canonical speed bar is **>= 5.0x measured negotiation wall-clock speedup of the same candidate at 8 threads vs 1 thread on `video` on Lee's PC** (with total expansions `<= 1.10x`, no fewer routed connections, `0` new DRC). The tables below separate the two distinct comparisons (using unrounded floats for all threshold checks; deferred solo reroutes are modeled sequentially on worker 0 after each parallel batch, and pass-1 lagged-LPT uses search-window area as a proxy for the runtime's `pads * round(hpwl)` fallback):

### 2a. Same-candidate 8-worker vs 1-worker scaling: `W_same(s) = 1 / (s + (1 - s) / E_8)`

| Variant | `E_8` (lag-LPT) | Heuristic (`E_8 >= 5.5x`) | `W_same` `s=0%` | `W_same` `s=3%` | `W_same` `s=5%` | `W_same` `s=8%` | Same-cand clears `5.0x` at `s=3%..5%`? |
|---|---:|---|---:|---:|---:|---:|---|
| `default` | 1.08x | no | 1.08x | 1.08x | 1.07x | 1.07x | no |
| `cc0` | 1.12x | no | 1.12x | 1.11x | 1.11x | 1.11x | no |
| `cc1` | 1.12x | no | 1.12x | 1.11x | 1.11x | 1.11x | no |
| `cc2` | 1.12x | no | 1.12x | 1.11x | 1.11x | 1.11x | no |
| `cc3` | 1.12x | no | 1.12x | 1.11x | 1.11x | 1.11x | no |
| `cc4` | 1.12x | no | 1.12x | 1.11x | 1.11x | 1.11x | no |

### 2b. Candidate 8-worker vs `default` 1-worker net estimate: `W_vs_def(s) = 1 / (s + R_neg * (1 - s) / E_8)`

| Variant | `R_neg` vs default | `E_8` (lag-LPT) | `W_vs_def` `s=0%` | `W_vs_def` `s=3%` | `W_vs_def` `s=5%` | `W_vs_def` `s=8%` |
|---|---:|---:|---:|---:|---:|---:|
| `default` | 1.000x | 1.08x | 1.08x | 1.08x | 1.07x | 1.07x |
| `cc0` | 1.000x | 1.12x | 1.12x | 1.11x | 1.11x | 1.11x |
| `cc1` | 1.000x | 1.12x | 1.12x | 1.11x | 1.11x | 1.11x |
| `cc2` | 1.000x | 1.12x | 1.12x | 1.11x | 1.11x | 1.11x |
| `cc3` | 1.000x | 1.12x | 1.12x | 1.11x | 1.11x | 1.11x |
| `cc4` | 1.000x | 1.12x | 1.12x | 1.11x | 1.11x | 1.11x |

## 3. Determinism (`pic_programmer`, `StickHub`, `interf_u`, 1 vs 8 workers)

- `default`: PASS (pic_programmer=a637a27bf6 (routed 125, exp 5,311,093); StickHub=d089c233bb (routed 231, exp 6,632,984); interf_u=39659d734e (routed 198, exp 57,178,706))
- `cc0`: PASS (pic_programmer=314e069009 (routed 125, exp 5,013,079); StickHub=6d580d53b4 (routed 228, exp 15,607,947); interf_u=e47fa076e1 (routed 191, exp 68,122,644))
- `cc1`: PASS (pic_programmer=81b6853ca5 (routed 125, exp 9,148,784); StickHub=70cb847844 (routed 225, exp 23,539,293); interf_u=f13115fda2 (routed 190, exp 86,168,444))
- `cc2`: PASS (pic_programmer=79e0317e9b (routed 125, exp 7,302,014); StickHub=e586d14902 (routed 225, exp 35,105,242); interf_u=18aceffc1e (routed 189, exp 81,744,846))
- `cc3`: PASS (pic_programmer=a64c1c8102 (routed 125, exp 4,063,258); StickHub=fda4a1469d (routed 224, exp 14,582,306); interf_u=8fd2141725 (routed 192, exp 50,467,184))
- `cc4`: PASS (pic_programmer=1ed21e79ff (routed 125, exp 4,279,716); StickHub=fe6b96091e (routed 225, exp 8,962,065); interf_u=416054ca80 (routed 188, exp 90,073,007))

## 4. Per-Candidate Stage 1 Triage Decision

- `cc0`: **DO_NOT_ADVANCE** — StickHub: KiCad routed -3 vs default; StickHub: router routed -3 vs default; StickHub: router per-net loss on +3.3V(+3), /U7D+(+1), Net-(D15-1)(+1); StickHub: KiCad per-net loss on +3.3V(+3), /U7D+(+1), Net-(D15-1)(+1); interf_u: KiCad routed -7 vs default; interf_u: router routed -7 vs default; interf_u: router per-net loss on /MA16(+1), /MD1(+1), /OE-(+1), /PC-A10(+2), /PC-A4(+2), /PC-A5(+1); interf_u: KiCad per-net loss on /MA16(+1), /MD1(+1), /OE-(+1), /PC-A10(+2), /PC-A4(+2), /PC-A5(+1); coldfire: router per-net loss on /CLKMOD0(+1), /DDAT0(+1), /DDAT2(+1), /DSO(+1), /DSPI_DOUT(+1), /GPT0(+1); coldfire: KiCad per-net loss on /CLKMOD0(+1), /DDAT0(+1), /DDAT2(+1), /DSO(+1), /DSPI_DOUT(+1), /GPT0(+1); video: conflict-graph budget fallback on 14 passes; coldfire: total expansions 1.1335x > 1.10x cap; video: predicted 8w lagged-LPT E_8=1.117x < 5.5x heuristic
- `cc1`: **DO_NOT_ADVANCE** — StickHub: KiCad routed -6 vs default; StickHub: router routed -6 vs default; StickHub: router per-net loss on +1V8(+2), /U1D-(+1), /U3D+(+1), /U3D-(+1), /U5D-(+1); StickHub: KiCad per-net loss on +1V8(+2), /U1D-(+1), /U3D+(+1), /U3D-(+1), /U5D-(+1); interf_u: KiCad routed -8 vs default; interf_u: router routed -8 vs default; interf_u: router per-net loss on /MA13(+1), /MD0(+1), /PC-A1(+2), /PC-A4(+2), /PC-A6(+1), /PC-A8(+2); interf_u: KiCad per-net loss on /MA13(+1), /MD0(+1), /PC-A1(+2), /PC-A4(+2), /PC-A6(+1), /PC-A8(+2); coldfire: KiCad routed -4 vs default; coldfire: router routed -4 vs default; coldfire: router per-net loss on +3.3V(+3), /AN0(+1), /DSPI_DOUT(+1), /DTIN2(+1), /GPT1(+1), /IRQ-3(+2); coldfire: KiCad per-net loss on +3.3V(+3), /AN0(+1), /DSPI_DOUT(+1), /DTIN2(+1), /GPT1(+1), /IRQ-3(+2); video: conflict-graph budget fallback on 14 passes; coldfire: total expansions 3.0922x > 1.10x cap; video: predicted 8w lagged-LPT E_8=1.117x < 5.5x heuristic
- `cc2`: **DO_NOT_ADVANCE** — StickHub: KiCad routed -6 vs default; StickHub: router routed -6 vs default; StickHub: router per-net loss on +1V8(+4), /U3D+(+1), GND(+1); StickHub: KiCad per-net loss on +1V8(+4), /U3D+(+1), GND(+1); interf_u: KiCad routed -9 vs default; interf_u: router routed -9 vs default; interf_u: router per-net loss on /MA16(+1), /MD0(+1), /MD1(+1), /MD2(+1), /PC-A0(+2), /PC-A3(+1); interf_u: KiCad per-net loss on /MA16(+1), /MD0(+1), /MD1(+1), /MD2(+1), /PC-A0(+2), /PC-A3(+1); coldfire: KiCad routed -10 vs default; coldfire: router routed -10 vs default; coldfire: router per-net loss on /BKPT-(+1), /CANRX(+1), /CLKIN/EXTAL(+1), /DSO(+1), /DSPI_DOUT(+1), /DTIN1(+1); coldfire: KiCad per-net loss on /BKPT-(+1), /CANRX(+1), /CLKIN/EXTAL(+1), /DSO(+1), /DSPI_DOUT(+1), /DTIN1(+1); video: conflict-graph budget fallback on 14 passes; coldfire: total expansions 1.6607x > 1.10x cap; video: predicted 8w lagged-LPT E_8=1.117x < 5.5x heuristic
- `cc3`: **DO_NOT_ADVANCE** — StickHub: KiCad routed -7 vs default; StickHub: router routed -7 vs default; StickHub: router per-net loss on /D+(+1), /U2D+(+1), /U5D-(+1), /U6D+(+1), /U7D-(+1), GND(+1); StickHub: KiCad per-net loss on /D+(+1), /U2D+(+1), /U5D-(+1), /U6D+(+1), /U7D-(+1), GND(+1); interf_u: KiCad routed -6 vs default; interf_u: router routed -6 vs default; interf_u: router per-net loss on /CS1-(+1), /MA0(+1), /MA7(+1), /MD7(+1), /PC-A0(+1), /PC-A2(+1); interf_u: KiCad per-net loss on /CS1-(+1), /MA0(+1), /MA7(+1), /MD7(+1), /PC-A0(+1), /PC-A2(+1); coldfire: KiCad routed -7 vs default; coldfire: router routed -7 vs default; coldfire: router per-net loss on /AN0(+1), /CLKIN/EXTAL(+1), /DDAT2(+1), /DSCLK(+1), /DSPI_DOUT(+2), /IRQ-2(+1); coldfire: KiCad per-net loss on /AN0(+1), /CLKIN/EXTAL(+1), /DDAT2(+1), /DSCLK(+1), /DSPI_DOUT(+2), /IRQ-2(+1); video: conflict-graph budget fallback on 14 passes; coldfire: total expansions 1.2857x > 1.10x cap; video: predicted 8w lagged-LPT E_8=1.117x < 5.5x heuristic
- `cc4`: **DO_NOT_ADVANCE** — StickHub: KiCad routed -6 vs default; StickHub: router routed -6 vs default; StickHub: router per-net loss on +1V8(+4), /U1D-(+1), /U2D+(+1); StickHub: KiCad per-net loss on +1V8(+4), /U1D-(+1), /U2D+(+1); interf_u: KiCad routed -10 vs default; interf_u: router routed -10 vs default; interf_u: router per-net loss on /D0(+1), /MA11(+1), /MD2(+1), /PC-A0(+2), /PC-A3(+2), /PC-A5(+1); interf_u: KiCad per-net loss on /D0(+1), /MA11(+1), /MD2(+1), /PC-A0(+2), /PC-A3(+2), /PC-A5(+1); coldfire: router per-net loss on +3.3V(+2), /CLKIN/EXTAL(+1), /DDAT2(+1), /DTIN1(+1), /DTIN3(+1), /IRQ-3(+1); coldfire: KiCad per-net loss on +3.3V(+2), /CLKIN/EXTAL(+1), /DDAT2(+1), /DTIN1(+1), /DTIN3(+1), /IRQ-3(+1); video: conflict-graph budget fallback on 14 passes; video: predicted 8w lagged-LPT E_8=1.117x < 5.5x heuristic

## 5. Evidence Validation

All provenance, option, denominator, KiCad DRC, determinism, inline-vs-file cross-check, and `--profile-nets` / `conflict_graph` tally checks passed. Status: **`SCREEN_NO_ADVANCE`**.
