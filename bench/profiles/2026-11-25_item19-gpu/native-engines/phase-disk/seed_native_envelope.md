# Pricing the Radeon first starts on video

On 2026-11-28 the Radeon RX 9070 XT committed 7,471 of 7,729 proposed pops from 24 full-tile first starts on video. **Gather alone exceeded the allocated 3× allowance on every start in every reference trial.** Command execution through the returned header accounted for 820.06 ms of the 935.07 ms charged across the 24 starts. With these starts paid and the remaining eligible forward search running at 3×, even free remaining handoffs miss the 41.997 s process target by at least 8.184–15.647 s, depending on placement and reference. [72 start comparisons](seed_native_envelope_entries.csv) · [72 constraints](seed_native_envelope_constraints.csv) · [Three route comparisons](seed_native_envelope_route.csv)

## Measured starts

Each phase supplied 12 distinct starts, each compared with all three physical HIP references. The table gives ranges across those comparisons. Only window 4956 discarded a suffix. It retired 222 of 480 proposed pops and discarded the remaining 258. The scalar edge trace confirmed the first rejection and every preceding commit.

| Phase | Allocated allowance (µs) | Gather (µs) | Excess before audit (ms) | Excess including audit and mirror (ms) |
|---|---:|---:|---:|---:|
| Negotiation | 0.264–3.726 | 540.8–976.0 | 8.642–77.050 | 9.079–77.488 |
| Second chance | 1.235–5.009 | 496.8–800.5 | 13.023–86.495 | 13.340–86.984 |

Encoding, host setup, upload, command through header, proposal return, traced validation, audit transfer and host mirror each also exceeded the allowance in all 72 comparisons. Device setup alone exceeded it in 18. Removing the snapshot transfer and mirror would save 11.845 ms across all 24 starts, leaving 923.225 ms through traced validation. Even after crediting the entire scalar prefix upper bound, the audited charge exceeded the possible displaced scalar time by at least 7.988 ms in every comparison. Window 21004 reported a −12.39 µs replay event. This nested reading has no usable duration and contributes nothing to the charge. [Per-stage clocks and prefix bounds](seed_native_envelope_entries.csv)

## What fits after paying the starts

The table gives the **maximum budget remaining**, in seconds, after the audited sample charge, at 3× remaining forward speed and 2× block-only backward speed. A positive value still has to pay for the unsampled starts and refills. Each negative whole-route value is a minimum miss with both free. The per-start allowance is a proportional allocation. The 24 observed starts use only part of each pooled phase budget.

| HIP reference | Placement | Negotiation (s) | Second chance (s) | Whole route (s) |
|---:|---|---:|---:|---:|
| 1 | Causal | 3.161 | 0.232 | −15.647 |
| 2 | Causal | 3.088 | 0.213 | −12.645 |
| 3 | Causal | 3.050 | 0.208 | −11.791 |
| 1 | Every entry | 6.218 | 0.494 | −11.737 |
| 2 | Every entry | 5.954 | 0.465 | −8.964 |
| 3 | Every entry | 5.861 | 0.455 | −8.184 |

Causal placement leaves 8,297 unobserved starts and at least 1,266,966 refills on the whole route. Every-entry placement leaves 22,386 and at least 1,328,389. Even with instantaneous remaining forward execution and free unsampled starts, the whole-route average refill ceiling is 10.16, 11.65 or 11.99 µs for causal placement and 14.11, 15.27 or 15.51 µs for every-entry placement, in trial order. The diagnostic measured zero refills. The 3× whole-route deficit was already present before charging the observed starts. [Both charge choices and speed assumptions](seed_native_envelope_constraints.csv)

## Physical route

This single instrumented route took **165.004 s**, including 109.500 s in negotiation and 27.295 s in second chance. The two phases together took 136.795 s. The table compares the same route with each earlier HIP trial. Phase targets are half that trial’s phase time. All three use the 41.997 s process target.

| HIP reference | Negotiation target / miss (s) | Second-chance target / miss (s) | Whole target / miss (s) |
|---:|---:|---:|---:|
| 1 | 39.414 / +70.085 | 10.519 / +16.776 | 41.997 / +123.007 |
| 2 | 37.779 / +71.721 | 10.154 / +17.141 | 41.997 / +123.007 |
| 3 | 37.211 / +72.289 | 9.994 / +17.301 | 41.997 / +123.007 |

The observer recorded 157 polls and zero observation errors. It saw the owned router in 13 polls, unrelated work in 144 and both in three. Polls can miss brief overlap. The run used one worker and large pages. Its non-time routing report and copper matched the scalar capture. The archived KiCad 10.0.8 import recorded 1,347 of 1,458 connections routed, 5,371 tracks, 707 vias and zero new DRC violations. The partial start clocks explain 0.935 s of measured diagnostic work. The run provides no attribution for the rest of the process difference and no release speed estimate. [Process and host observations](seed_native_envelope_route.csv) · [Physical capture](studypc-seed-edge-demand.zip)

The first Windows build stopped at a collision between the `rpcndr.h` macro `small` and a local Boolean. The corrected source uses `first_ring_only`. The v2 payload, hash `ad9b392c6606b3e43cbdf5fa394c29bbbe8045a258e2a5158be332e8295cdbcf`, built in a separate directory using the existing TheRock 10.3.0a20261126 gfx1201 installation. The archive contains the 114 source and dependency pins, build settings, executable and prefix DLL. The original stage was preserved. No system installation changed.

## Accounting and reproduction

From this directory, regenerate the three tables, compare them with the original physical references and run the focused tests.

```sh
python3 -B seed_native_envelope.py studypc-seed-edge-demand.zip
python3 -B seed_native_envelope_check.py studypc-seed-edge-demand.zip
python3 -B -m unittest test_studypc_seed_edge seed_native_envelope_test
```

The archive SHA-256 is `e2c63d338072fb713355b329d9ea8b5f120f7d86499f62bf3521ede1d937d4c1`. The independent check verified its 178 pinned members and compared native inputs, proposals, probes, masks and dense snapshots with the full-tile capture. It checked retirements against the independent scalar oracle, reconstructed the budgets and window bounds from the original traces, and checked all 147 filed rows. [Second check](seed_native_envelope_check.py) · [Full-tile and scalar evidence](m5-seed-edge-demand.zip) · [Original StudyPC clocks](studypc-window-clocks.zip)

**Per-entry costs.** Each of the 72 rows in `seed_native_envelope_entries.csv` matches one of 24 full-tile native first starts to one of three earlier HIP reference trials. The reader checks the archive manifest for the inputs it uses. It reconstructs costs from the native device, transfer, gather and proposal log records, compares them to the packager’s entries and joins each window to its reference phase, proposal count and committed count. Its phase allowance is the reference trial’s spare seconds at 3× eligible forward speed, multiplied by the fraction of eligible phase pops that actually committed, converted to microseconds. This is an allocation of the phase budget. The half-phase target pools the costs of all its windows. [Phase allowances](device_ownership_budget_constraints.csv) · [First-seed clocks](seed_clock_coverage.md)

A positive cost-minus-allowance value gives the gap in microseconds. The stage columns identify which costs individually exceed the allowance and which first crosses it when accumulated in the packager’s accounting order. The partial charge through traced validation sums gather, encoding, host and device setup, upload, command through header, proposal return and traced edge checks. The second charge adds the returned dense audit and host mirror work. Audit bytes cross the device boundary once. The mirror is local. The three HIP events lie inside the command clock. Their signed raw readings are retained and nonpositive events are flagged. Every charged clock must be finite and positive.

The native diagnostic also unpacks, retires and logs work outside those intervals. The audited charge is a lower bound on the time spent on that diagnostic entry. An untraced release implementation needs its own clocks. The interval from `with_audit_minus_scalar_lower_us` to `with_audit_minus_scalar_upper_us` bounds the **measured partial charge minus displaced scalar prefix time** across this comparison. The reference scalar prefix can consume anywhere from zero to its window’s exclusive time before expansion 8,193 or exit. No per-pop clock narrows that interval. The archive contains one instrumented route and measures no native refills.

**Start and refill envelope.** The 72 rows in `seed_native_envelope_constraints.csv` cover the two placements, three HIP references, three targets, two forward-speed assumptions and both sample charges. Only 480 accepted pops per command were demonstrated. Refills are the minimum required by window boundaries at that limit. Rejections and early handbacks may require more. No price from a sampled first start is assigned to a refill or an unsampled start. The whole-process model includes cleanup, endgame and work outside both sampled phases. [Ownership assumptions and original counts](device_ownership_budget.md)

Let T be the target, L the reference floor granting twice-as-fast block-only backward work, F eligible scalar forward seconds, U the sum of the sampled scalar prefix upper bounds, and C the sum of the selected native partial charges in seconds. When the remaining forward work runs at speed v, the budget available after the observed starts is at most

```text
H = T − L − F/v + U/v − C
```

The U/v credit avoids charging the displaced prefix execution twice. The instant-forward case sets both terms divided by v to zero. This bound is conditional on reproducing the sampled charge and the reference floor. At 3×, unsampled handoff costs mean time **additional to** the execution already in F/v. For S unsampled starts, at least R refills and nonnegative average additional costs e and r in microseconds, a necessary condition is

```text
S × e + R × r ≤ 1,000,000 × H
```

A negative H gives a minimum target miss even with free remaining handoffs. A positive H gives optimistic intercepts for e and r, each with the other charge set to zero. For a common cost pair, apply the phase and process inequalities together within the same trial and placement. Unobserved integration costs have no measured upper bound. The two charge choices show how the diagnostic snapshot and host verification affect the budget.

The focused tests generate synthetic native clocks in a temporary zip. They cover all 72 entry comparisons, the 480-pop envelope, the rejected suffix, unusable nested event clocks, audit accounting and host overlap. Run `python3 -B -m unittest test_studypc_seed_edge seed_native_envelope_test` from this directory. [Reader](seed_native_envelope.py) · [Tests](seed_native_envelope_test.py)
