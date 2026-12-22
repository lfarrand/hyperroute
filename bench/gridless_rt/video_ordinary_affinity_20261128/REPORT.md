# Ordinary-page main-thread affinity on asynchronous `video`, 28–29 November 2026

**`CPU 20` (CCD1) passed the ordinary-page adoption gate (`recovery-02`) on all 37 byte-identical runs: 0.73% calibration noise, 11/12 wins, and +5.52% median wall-time saving (−0.49% to +7.14%; Session 1 +5.86%, Session 2 +2.63%; `free/CPU20` +5.85%, `CPU20/free` +5.27%).** Lossless ETW/PMC traces show the mechanism is a ~7.3–9.8% reduction in cycles per retired instruction (CPI) on CCD1 despite a ~2.2% lower effective clock (~5.04 GHz vs ~5.15 GHz on CCD0).

## Protocol and inputs

All runs used StudyPC (AMD Ryzen 9 9950X3D2, 16 cores / 32 logical processors, Windows 11), the saved asynchronous persistent Vulkan RT build (`HYPERROUTE_RT_ASYNC=1`), 32 requested threads, ordinary pages (`large_pages.requested == false`, `large_bytes == 0`), and the exclusive benchmark mutex (`Local\HyperRouteVideoAffinityPlan47`). Worker threads kept the full 32-CPU mask (`0xffffffff`); only the main thread changed mask before resume in pinned runs. Every accepted session matched the 245,191-byte CPU reference directly (`SHA-256 761edb859a2be6ebb4feb2c9aa25e20dea3a35a2d956152fe475c6d3b34f4569`), with 37,011 searches, 715,031,871 expansions, and zero async conflicts or failures. [Protocol](protocol.json)

## Summary of runs

1. **`recovery-01` (calibration paused):** First four `free/free` calibration runs averaged 238.56 s while the last four averaged 148.63 s, yielding 4.34% median absolute paired change (above the 3% limit), so zero confirmation pairs ran. All 11 sessions matched the CPU reference byte for byte. [Result](recovery-01-result.json) · [Audit](recovery-01-audit.json)
2. **Three lossless ETW/PMC diagnostic pairs (0 lost events, 0 lost buffers, 0.000 s unclassified negotiation time):**

| Pair | Run 1 | Run 2 | Whole-run wall | Neg 1–15 wall | Neg CPI | Neg GHz | Neg Ready | Decoded replay |
|---|---|---|---:|---:|---:|---:|---:|---|
| `free` vs `free` (`retry-2`) | `free` (98.5% CCD0) | `free` (98.2% CCD0) | 143.82 s / 145.68 s | 90.72 s / 90.23 s | 0.322 / 0.321 | 5.169 / 5.153 | 0.062 s / 0.039 s | [etw/free-vs-free.md](etw/free-vs-free.md) |
| `free` vs `CPU 20` | `free` (99.2% CCD0) | `CPU 20` (100% CCD1) | 143.14 s / **132.02 s** (−7.77%) | 89.75 s / **83.79 s** (−6.64%) | 0.320 / **0.288** (−9.8%) | 5.155 / 5.039 | 0.019 s / 0.135 s | [etw/free-vs-cpu20.md](etw/free-vs-cpu20.md) |
| `CPU 20` vs `CPU 4` | `CPU 20` (100% CCD1) | `CPU 4` (100% CCD0) | **134.53 s** / 140.91 s (−4.53%) | **84.58 s** / 88.81 s (−4.76%) | **0.291** / 0.314 (−7.3%) | 5.036 / 5.149 | **0.141 s** / 0.962 s | [etw/cpu20-vs-cpu4.md](etw/cpu20-vs-cpu4.md) |

   - `CPU 20` won **all 15 of 15 negotiation passes** against both `free` and pinned `CPU 4`, in both run orders, with identical retired instructions per expansion (~2,520–2,523).
   - Pinning to `CPU 4` (CCD0) lowered negotiation CPI only slightly (0.320 → 0.314) while increasing negotiation ready time to 0.962 s, separating CCD1 isolation (`CPU 20`) from generic single-core pinning.
   - The earlier ~239 s slowdown from `recovery-01` did not recur during ETW tracing, so its cause remains uncaptured.
3. **`recovery-02` (recalibration + 12-pair confirmation, adoption gate passed):**
   - Calibration (4 `free/free` pairs): **0.73%** median absolute paired change (1.44%, 0.98%, 0.09%, 0.47%; warm-up 133.73 s; `cal-2` ran both halves at 162.4 / 160.8 s).
   - Confirmation (12 counterbalanced `free` vs `CPU 20` pairs across 2 sessions): **+5.52%** median wall-time saving (+5.40% median main-thread CPU saving), **11 / 12 wins**, range **−0.49% to +7.14%**, Session 1 median **+5.86%** (6/6), Session 2 median **+2.63%** (5/6), order medians **`free/CPU20` +5.85%** and **`CPU20/free` +5.27%**.
   - Independent audit verified all **37 / 37** `video.ses` files directly byte-for-byte against the CPU reference and confirmed exact search, expansion, ordinary-page, async, and affinity invariants. [Result](recovery-02-result.json) · [Audit](recovery-02-audit.json)

## Limits

This confirms a host-specific ordinary-page gain for pinning the main thread to `CPU 20` on `video` on StudyPC. Before changing router defaults, any pinning policy needs a portable topology-based core selection rule (not a hardcoded CPU index), full `--large-pages` verification, and A/B measurements across all 29 benchmark boards.
