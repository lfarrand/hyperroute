---
key: plan
labels: [performance, benchmarking]
---

# Decide whether main-thread pinning is worthwhile on asynchronous video

CPU 20 beat normal scheduling in five of six rounds on this Ryzen 9 9950X3D2. Its median paired saving was 4.26 s (3.45%). Normal scheduling fell from 160.13 s in round one to 119.91 s in round six. Across the last four rounds, CPU 20's median paired saving was 1.99 s (1.65%). This descriptive check makes run order and host conditions worth investigating. All 18 sessions matched the CPU reference. [Recorded runs](../bench/gridless_rt/video_async_pin_repeat_results.json)

1. **Locate the timing drift.** Use the 18 saved reports to rank phases by their contribution to the change in wall time. Compare main-thread CPU time and expansions in the slow and fast rounds. Retain all six rounds in the primary analysis.
2. **Define what makes pinning worthwhile.** Proposed criterion for the fresh experiment: at least 3% median paired wall-time saving, wins in at least 10 of 12 pairs, and a positive median in each of two sessions. Report the range of paired differences and the results split by run order. Treat the existing six rounds as exploratory.
3. **Lock the benchmark and correctness checks.** Fingerprint the executable, shader, DSN and CPU reference. Use the same 32-thread, large-page, asynchronous GPU configuration in the exclusive slot. Pin only the main thread and audit worker masks. For every video run require direct equality with the 245,191-byte reference, 37,011 searches, 715,031,871 expansions and successful async work. Preserve and investigate any mismatch.
4. **Measure ordinary run-to-run variation.** After a fixed warm-up, run four normal-scheduling pairs with the same launcher. Record signed drift, absolute wall-time differences and main-thread CPU time. If variation is comparable to the proposed gain, use the phase data to stabilize the protocol before starting the confirmation run.
5. **Confirm CPU 20 on fresh runs.** Compare it directly with Windows scheduling in 12 asynchronous video pairs across two sessions. Use six pairs per session with three of each order, randomized in advance. Warm both conditions equally, retain every valid pair and document retries. Apply step 2 before expanding the experiment.
6. **Explain the difference in the expensive phase.** Capture a matched diagnostic pair with Windows scheduler events, main-thread on-CPU and ready time, SMT sibling activity, GPU fence waits and available per-core frequency telemetry. Compare cycles per instruction inside search_window where the saved phase totals point. Keep profiled timings separate from step 5. If the confirmation misses its target, direct the next experiment at the largest measured source of delay.
7. **Test whether core selection transfers.** If step 5 passes, preselect one additional physical core on each CCD. Test those alongside CPUs 4 and 20 against normal scheduling in balanced order. Record sibling load and cache topology to distinguish a useful selection rule from a result specific to CPU 20.
8. **Check other workloads.** Apply the candidate policy to interf_u and coldfire against each board's own CPU reference. Include synchronous video as a control. Record per-board wall time, routing work and byte equality. Limit any recommendation to the boards and modes where the benefit repeats.
9. **Document the supported choice.** If the timing and correctness criteria pass, expose main-thread pinning as an opt-in launcher setting with topology validation, an affinity audit and a fallback to Windows scheduling. If the benefit is confined to this host, document a host-specific benchmark preset. If the confirmation fails, record the result and retain normal scheduling.
10. **Verify the decision with a held-out run.** For an adopted option, rerun the deployed launcher on a separate day, compare output and performance, and run the project's determinism and KiCad regression checks. If normal scheduling wins the decision, use the diagnostic finding from step 6 to select one intervention and retain the same byte-equality gate.

```mermaid
flowchart TD
  A["1 · Inspect saved timings"] --> B["2 · Set criteria"]
  B --> C["3 · Lock benchmark"]
  C --> D["4 · Measure noise"]
  D --> E["5 · Confirm CPU 20"]
  E --> F["6 · Diagnose the phase"]
  E -->|Meets target| G["7 · Test more cores"]
  G --> H["8 · Test other workloads"]
  H --> I["9 · Choose policy"]
  F --> I
  I --> J["10 · Verify decision"]
```
