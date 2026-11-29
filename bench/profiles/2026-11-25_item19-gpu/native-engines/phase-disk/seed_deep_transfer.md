# Transferring video search state at accepted pop 8,193

At an assumed **20× faster exclusive suffix**, the four-mode selector leaves **0.708–3.821 s** for all integration across 6,866 starts. Applying the archived Radeon upload rates to the 6,498 known sparse checkpoints costs **4.343 s** in one direction. Packing the current-generation labels reduces that estimate to **3.340 s**. Four of the six whole-process trials would still miss their target. The other two leave **0.192 s and 0.481 s** for the 368 unsized checkpoints and every remaining cost. This is a screen on video. The HIP archive measures a tile packet, and the 20× execution rate is hypothetical. [Trial budgets](seed_deep_transfer.csv) · [Crossing selector](seed_deep_selection.md)

## Allowance for one handoff per selected suffix

Keep the scalar prefix through 8,192 accepted pops. At the next accepted key select soft corridor, soft open, penalised forbid or hard open under the existing eligibility rules. The whole-process target is 41.997 s. Each constrained phase targets half of its duration in the same trial. For each scope the allowance for execution plus integration is the target minus measured duration, plus half the measured block-only time, plus the selected exclusive suffix time. The exclusive clock already subtracts nested coarse work. At a suffix speed factor of 20, subtract one twentieth of that exclusive time to get the integration allowance. The phase budgets sit inside the whole-process budget. [Six original StudyPC clocks](studypc-window-clocks.md) · [Block and suffix accounting](seed_deep_ownership.csv)

| Scope | Starts with sizes / selected | Execution plus integration (s) | Integration at 20× (s) | Mean allowance per start at 20× (µs) | After compact upload at phase sample rates (s) |
|---|---:|---:|---:|---:|---:|
| Negotiation | 6,276 / 6,276 | 16.872–18.035 | 14.168–15.152 | 2,258–2,414 | +10.884 to +11.868 |
| Second chance | 222 / 222 | 3.063–3.503 | 2.588–2.975 | 11,658–13,400 | +2.532 to +2.919 |
| Whole process | 6,498 / 6,866 | 4.523–7.435 | 0.708–3.821 | 103–556 | −2.632 to +0.481 |

| Archived trial | Whole integration at 20× (s) | After known sparse upload (s) | After known compact upload (s) |
|---|---:|---:|---:|
| HIP 1 | 0.708 | −3.635 | −2.632 |
| CPU 1 | 1.580 | −2.764 | −1.760 |
| CPU 2 | 1.320 | −3.023 | −2.020 |
| HIP 2 | 3.193 | −1.151 | −0.148 |
| HIP 3 | 3.821 | −0.522 | +0.481 |
| CPU 3 | 3.533 | −0.811 | +0.192 |

The CPU and HIP labels identify the original full-route clocks. All six rows use the same byte counts and Radeon transfer observations. At 3× suffix speed, every trial exceeds all three targets even with free integration. Instantaneous execution would leave 659–1,083 µs per start averaged over the whole process. These averages allow expensive starts to be offset by cheap ones. [Per-window exclusive clocks and phase identities](seed_deep_transfer_windows.csv)

## What the checkpoint contains

The archived route saved counts for all 6,276 selected negotiation crossings and all 222 selected second-chance crossings. It recorded the current key separately from the pending heap, including stale entries. The sparse layout uses 20 bytes per current-generation label (board ID and complete 16-byte node record), five per additional flags-only node and eight per current or pending key. The known footprint breaks down into **2,471,425,440 label bytes, 18,544,230 flag bytes and 718,092,544 key bytes**. The other 144 endgame and 224 cleanup crossings have measured suffix clocks and unknown checkpoint sizes. Their byte columns are empty. [Original capture](frontier_handoff.py) · [Checkpoint counts and sizes](seed_deep_transfer_windows.csv)

Video has 16,274,180 layer-cells. A 24-bit board ID addresses all of them with room for the null-parent sentinel. Store each current label as three little-endian ID bytes, the four bytes of the original floating-point cost, three parent bytes and all four direction/flags/via-distance/padding bytes. A 16-byte header per crossing carries the shared generation and three stream counts. Retain the full-width flag stream and every 64-bit queue key. The resulting 14-byte label layout gives the following counts including its header. The baseline sparse counts follow the original headerless accounting.

| Scope | Sparse bytes | Compact bytes | Estimated sparse upload (s) | Estimated compact upload (s) |
|---|---:|---:|---:|---:|
| Negotiation | 3,112,843,295 | 2,394,441,089 | 4.269 | 3.284 |
| Second chance | 95,218,919 | 72,297,461 | 0.074 | 0.056 |
| Known total | 3,208,062,214 | 2,466,738,550 | 4.343 | 3.340 |

Across the 19 matched part-zero tile captures, **151,088 distinct current-generation labels counted per checkpoint** survived encoding and decoding bit for bit. Each input matched the archived HIP core hash, board dimensions, ordinal, part, net, bounds and accepted key. Clipped tile-edge duplicates had to agree. The size calculation applies to all 123,571,272 counted labels from the known checkpoints. It saves 741,323,664 bytes (23.11%). Only the captured subset supplies actual label values. A wider board needs a wider ID representation. [Codec and archive join](seed_deep_transfer.py) · [Per-entry verification counts](seed_deep_transfer_samples.csv)

## What the Radeon measured

StudyPC's RX 9070 XT uploaded a dictionary-encoded core, packed border and parent fields, then decoded the packet in a synchronized command. Of 24 archived entries, 12 negotiation and seven second-chance entries match the selector. Their 3,307,516 upload bytes took 86.945 ms of host preparation and 14.174 ms of submission through synchronization in total. Host preparation includes the first-use setup. Submission through synchronization already encloses the device transfer and decode. Adding the device events to that host interval would charge the same work twice. [HIP component clocks](studypc-border-decode-runs.csv) · [Original HIP log, payload pins and entries](studypc-border-decode.zip)

For a transfer-rate estimate, require a positive H2D event, a nonnegative decode event, both inside the host interval in total and bytes within the 63.015 GB/s one-way physical ceiling. The decode clock went negative at windows 980 and 20,068. Their host times remain in the totals above. The latter is the only sampled penalised-forbid crossing. Rates below divide total usable bytes by total usable H2D nanoseconds, in decimal GB/s.

| Phase | Usable / matched entries | Usable bytes / H2D ns | Pooled GB/s | Individual event range (GB/s) |
|---|---:|---:|---:|---:|
| Negotiation | 11 / 12 | 1,884,500 / 2,584,660 | 0.729 | 0.384–1.868 |
| Second chance | 6 / 7 | 1,121,012 / 868,430 | 1.291 | 0.664–2.269 |

Pricing each phase at its fastest and slowest usable sample gives **1.313–6.346 s** for the compact known bytes across both phases. This sensitivity range describes the sampled tile packet sizes and clocks. A contiguous checkpoint may achieve a different rate. At the physical ceiling alone the known bytes need at least 0.051 s sparse or 0.039 s compact, before protocol or command costs. The quickest matched preparation plus submission was 2.906 ms in negotiation and 3.172 ms in second chance. Applying those phase minima once per known crossing would cost 18.942 s, already above the entire 4.523–7.435 s whole-process allowance even with instantaneous suffixes. That extrapolation prices the archived command path. The compact layout has no native gather, copy, decode or handback timing. [Sample measurements](seed_deep_transfer_samples.csv) · [Link properties](studypc-current-label-link.json)

The matched entries also show how much data persists across sampled windows. Core packets occupied 2,507,496 bytes with the recorded dictionary history and 2,521,760 bytes with a cold dictionary per entry. The observed saving was 14,264 bytes (0.57%). The dictionary crossed its capacity twice at selected entries, and unselected entries also contributed to its history. An independent occupancy replay counted 2,895 fresh tiles, 43 clean hits and 199 dirty hits at these entries, including 2,335 replacements with zero. An implementation reusing occupancy must propagate clears. These sample counts supply no whole-route reuse fraction. [Dictionary and occupancy columns](seed_deep_transfer_samples.csv)

A complete suffix also needs access to board and price state, geometry, heuristic changes and exit data. For scale, a single 32-bit plane across the board costs 65,096,720 bytes once if immutable and resident. Sending a clipped plane at every selected crossing would cost 30,255,712,992 bytes. Neither is charged against the sparse-label estimate. Only 854 selected crossings meet the existing native price-submit size range of 256–65,536 layer-cells. Eligibility identifies neither an actual command nor a resident price plane. The selected suffixes include 134 fine heuristic activation calls across all four phases. In negotiation and second chance, 338,135,027 pops invoked at least one measured callback category, including 876,313 with an edge miss or exact geometry check. A resident implementation would need to serve those dependencies and return a verified exit. The outstanding evidence for a speed decision is a complete measured handoff, including the missing endgame/cleanup sizes, on a continuing search. [Window ledger](seed_deep_transfer_windows.csv) · [Callback definitions](pop_callbacks.hpp)

## Reproduction

From this directory, run `python3 -B -m unittest -v seed_deep_transfer_test`. It rebuilds each CSV in memory and compares its bytes with the saved file. It independently replays all 24 archived HIP upload entries from their raw clocks and payloads, checks bit preservation and address boundaries, and tests rejected device clocks. To write the same three tables, run `python3 -B seed_deep_transfer.py`. Both commands read archived measurements. [Tests](seed_deep_transfer_test.py)
