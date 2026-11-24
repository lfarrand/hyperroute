# OrangeCrab Horizon-19 & First-Divergence Diagnostic (`run 45352864385`)

Diagnostic only (not a global iteration change). Binary: `3cc3823` (`-ffp-contract=off`), KiCad `10.0.8`, `--large-pages --threads 2`, archived DSNs from Run `45345672034` (`14898441483`).

## Headline comparison

| Arm | Options | Native routed | Router routed | Complete | Expansions | Passes | `edge_val` B | `ECP5_VREF` opens (sizes) | New DRC | Min fid gap | SES SHA-256 (12) |
|---|---|---:|---:|---:|---:|---:|---:|---|---:|---:|---|
| `diag_control_profile` | default + `--profile-nets` (0 floors) | 494/735 | 518/760 | 28/154 | 256,191,093 | 19 | 8,836,352 | 4 ([12, 1, 1, 1, 1]) | 0 | 427.98 µm (FID6) | `c91ea3a0ba36` |
| `diag_candidate_profile` | default + `--profile-nets` (6×375 µm) | 484/735 | 508/760 | 33/154 | 202,475,449 | 14 | 8,848,288 | 15 ([1x16]) | 0 | 425.0 µm (FID2) | `1ce68e5ea9ae` |
| `diag_candidate_horizon19` | `--stall-iterations 0 --max-iterations 19 --profile-nets` (6×375 µm) | 478/735 | 502/760 | 32/154 | 253,799,505 | 19 | 8,848,288 | 9 ([7, 1, 1, 1, 1, 1, 1, 1, 1, 1]) | 0 | 389.79 µm (FID2) | `d90e434e3df2` |

## Direct answers
- **Profile-nets invariance verified:** Control SES == `c91ea3a0ba36`, Candidate default SES == `1ce68e5ea9ae`; Horizon-19 passes 1..14 identical to Candidate default = `True`.
- **Does horizon 19 recover `ECP5_VREF`?** `False` (`ECP5_VREF` opens: ctrl `4` -> cand `15` -> h19 `9`; sizes: `[7, 1, 1, 1, 1, 1, 1, 1, 1, 1]`).
- **Does horizon 19 recover protected `494/735`?** `False` (native `478/735`, router `502/760`, delta vs ctrl `-16`, delta vs cand `-6`).
- **Expansion cost:** `253,799,505` (vs ctrl `256,191,093`, `-2,391,588`; vs cand `202,475,449`, `+51,324,056`).
- **DRC & fiducials at horizon 19:** `205 -> 205` (`0` new, `0` gone); gaps `< 385 µm` to `FID1..FID6` = `0`.

## First differing net / geometry (`--profile-nets`, Control vs Candidate)
- **Pass 1:** `44` of `154` routed nets differed.
  - **Earliest differing net:** order `0`, batch `0`, net `/sheetHyperRAM/RAM_ZQ` (idx `35`), expansions `47768 -> 47768` (`+0`), complete `0 -> 0`, read_box fids ctrl=`['FID1', 'FID2', 'FID3', 'FID4', 'FID5', 'FID6']` cand=`['FID1', 'FID2', 'FID3', 'FID4', 'FID5', 'FID6']`, route_new_box fids ctrl=`[]` cand=`[]`.
- **Pass 1 conflicts:** `88 -> 88`; only_ctrl=`[]`, only_cand=`[]`, changed_hash_or_box=`0` (`[]`).
- **Pass 2 conflicts:** `85 -> 85`; only_ctrl=`[]`, only_cand=`[]`, changed_hash_or_box=`0` (`[]`).
- **Pass 3 conflicts:** `83 -> 82`; only_ctrl=`['Net-(D1-Pad3)']`, only_cand=`[]`, changed_hash_or_box=`6` (`['/sheetIO/_USB_D_P', 'GND', 'Net-(D1-Pad4)', 'PUSB_VBUS', 'SD0_DAT3', 'VBATT']`).

## Horizon-19 negotiation passes 15..19
- Pass 14: expansions=`7,754,590`, searches=`514`, conflicts=`81`
- Pass 15: expansions=`7,803,244`, searches=`507`, conflicts=`80`
- Pass 16: expansions=`7,184,407`, searches=`507`, conflicts=`81`
- Pass 17: expansions=`7,463,849`, searches=`515`, conflicts=`79`
- Pass 18: expansions=`7,307,912`, searches=`507`, conflicts=`80`
- Pass 19: expansions=`6,825,715`, searches=`504`, conflicts=`79`
