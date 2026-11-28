# Pricing the Radeon first starts on video

Item 33 awaits the packaged native StudyPC run. From the repository root, this command takes the verified archive produced by the prepared packager and writes three CSV tables beside the reader.

```sh
python3 -B bench/profiles/2026-11-25_item19-gpu/native-engines/phase-disk/seed_native_envelope.py "$HOME/Library/Caches/hyperroute-item19/retained-pivot.S7RnKU/native-seed-edge-demand/studypc-seed-edge-demand.zip"
```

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

**Route and host conditions.** `seed_native_envelope_route.csv` gives the diagnostic process and phase clocks, target and signed gap for each reference. All three rows use the same native run. The route table records the native log digest, owned-router polls, foreign-process polls, polls with concurrent foreign work and observer errors. Eight-second polling can miss brief overlap. These records cannot establish a repeatable speed change or the release cost.

The focused tests generate synthetic native clocks in a temporary zip. They cover all 72 entry comparisons, the 480-pop envelope, the rejected suffix, unusable nested event clocks, audit accounting and host overlap. Run `python3 -B -m unittest seed_native_envelope_test` from this directory. [Reader](seed_native_envelope.py) · [Tests](seed_native_envelope_test.py)
