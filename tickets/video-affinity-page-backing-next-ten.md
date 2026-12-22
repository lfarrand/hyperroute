# Next ten steps for CPU 20 and Windows large-page allocation on video

Three GPT-6.2 Astra High agents audited the saved allocations, traced the Windows allocator, and designed the affinity experiment. In the three rejected warm-ups, `nodes` accounted for five-sixths of the missing large-page bytes and `class_occ` accounted for one-sixth. `hist` obtained full backing each time. The earlier normal-scheduling calibration varied by a median of 4.68%, above the proposed 3% gain. [Warm-up evidence](../bench/gridless_rt/video_async_matched_normal_calibration.json) · [Timing evidence](../bench/gridless_rt/video_async_normal_calibration_recovery.json)

1. **Specify the ordinary-page experiment.** Use the saved executable, shader, DSN, 32 threads and asynchronous GPU settings. Omit `--large-pages` and check `requested == false` and `large_bytes == 0`. Record the input hashes, exclusive slot, per-run backing, order and wall-time formula before measuring. This experiment estimates the affinity effect when the router uses ordinary pages.
2. **Capture the first Windows allocation refusal.** Prepare an isolated diagnostic build that records allocation order, array, original and rounded sizes, and `GetLastError()` immediately after a failed `VirtualAlloc`. Record setup failures at their own calls. A 260,386,880-byte `nodes` block requests 262,144,000 bytes after rounding. [Allocator](../src/page_alloc.cpp)
3. **Validate the diagnostic.** Exercise requests below, at and above the 2 MiB page boundary, plus an injected allocation failure. Verify the error code, fallback writability and report accounting. Establish output equivalence for the diagnostic build before using its observations.
4. **Calibrate ordinary-page timing.** Run one full warm-up and four pairs under normal scheduling. Compute each absolute difference as a percentage of the first run. A median below 3% qualifies this page mode for the affinity trial.
5. **Trace residual variation if step 4 misses.** Measure negotiation passes, main-thread CPU and ready time, effective clock, SMT sibling activity and GPU queue or fence waits in a diagnostic pair. Negotiation accounted for 26.66 seconds of the earlier 40.21-second swing. Repeat calibration once after addressing a measured source of variance. [Phase timings](../bench/gridless_rt/video_async_pin_phase_attribution.json)
6. **Test CPU 20 with ordinary pages if calibration passes.** Compare normal scheduling with pinning only the main thread. Run 12 pairs across two sessions with balanced orders and equal warm-ups. Pass requires at least 3% median paired wall-time saving, wins in at least 10 pairs, and a positive median saving in both sessions.
7. **Explain the large-page fallback.** Use one untimed full-size diagnostic warm-up to correlate the first refusal with allocation size, order, available memory and system commit. Record whether the failure is reproducible and what the error supports. Propose a single targeted change only when evidence explains why it could help.
8. **Requalify full large-page backing.** After a documented change to allocation conditions, use the original benchmark binary for one warm-up and four normal-scheduling pairs. Require every reported array to have full backing and median absolute timing variation below 3%. Preserve partial allocations and cap retries at two per warm-up or whole pair.
9. **Run the original CPU 20 confirmation when step 8 passes.** Use the prescribed 12 interleaved pairs, two sessions and balanced orders. Each free and pinned run must have full backing. Apply the original adoption criteria to this configuration. [Confirmation protocol](../bench/gridless_rt/video_async_affinity_protocol_v2.json)
10. **Decide what to offer on this host.** Verify a qualifying policy on a separate day through the actual launcher. Offer pinning as an opt-in for the page mode that passes. Use normal scheduling where that evidence is absent. Before a broader recommendation, repeat on `interf_u` and `coldfire` against each board's CPU reference.

**Verification for every video run.** Compare the session byte for byte with the 245,191-byte CPU reference. Require 37,011 searches, 715,031,871 expansions, successful async work, zero conflicts and failures, and worker access to all 32 logical CPUs. Halt on correctness or affinity mismatches. Preserve each otherwise valid pair irrespective of timing. For interference or a monitoring gap, rerun the whole pair in its assigned order, up to two times.

**Dependencies.** Protocol preparation and diagnostic development can proceed in parallel. Route one board at a time in the exclusive benchmark slot. An ordinary-page result applies to ordinary-page routing. The fully backed experiment keeps its own entry criteria.

```mermaid
flowchart TD
    A["1 · Ordinary-page protocol"] --> D["4 · Calibrate normal scheduling"]
    B["2 · Capture allocation failure"] --> C["3 · Test the diagnostic"]
    D -->|Pass| F["6 · Ordinary-page CPU 20 trial"]
    D -->|Miss| E["5 · Profile variance"]
    E -->|One recalibration passes| F
    E -->|Noise persists| J["10 · Decide and validate"]
    C --> G["7 · Explain refusal"]
    G -->|Changed allocation conditions| H["8 · Qualify full backing"]
    H -->|Pass| I["9 · Full-backing CPU 20 trial"]
    H -->|Blocked| J
    G -->|No supported change| J
    F --> J
    I --> J
```
