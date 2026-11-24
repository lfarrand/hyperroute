# OrangeCrab Four-Arm Hosted Isolation (`run 45345672034`)

**Disposition:** `pc_reference_mismatch_requires_review`

| Arm | Native routed | Router routed | Complete | Expansions | Passes | `edge_val` bytes (`kStaticNear`) | `ECP5_VREF` opens (sizes) | New DRC | `HR_PAD_V1` | SES SHA-256 (12) |
|---|---:|---:|---:|---:|---:|---:|---|---:|---:|---|
| `arm_a_control_9557422` | 494/735 | 518/760 | 28/154 | 256,191,093 | 19 | 8,836,352 (276,136) | 4 ([12, 1, 1, 1, 1]) | 0 | 0 | `c91ea3a0ba36` |
| `arm_b_pr103_23b06be` | 494/735 | 518/760 | 28/154 | 256,191,093 | 19 | 8,836,352 (276,136) | 4 ([12, 1, 1, 1, 1]) | 0 | 0 | `c91ea3a0ba36` |
| `arm_c_pr100_3cc3823` | 484/735 | 508/760 | 33/154 | 202,475,449 | 14 | 8,848,288 (276,509) | 15 ([1x16]) | 0 | 6 | `1ce68e5ea9ae` |
| `arm_d_pr100_bin_on_control_dsn` | 494/735 | 518/760 | 28/154 | 256,191,093 | 19 | 8,836,352 (276,136) | 4 ([12, 1, 1, 1, 1]) | 0 | 0 | `c91ea3a0ba36` |

## Comparison against saved Windows PC references
- `arm_a_vs_pc_control` vs `pc_control_9557422`: **MISMATCH (1 fields)**
  - `dsn_body_sha256`: actual=`70f20335a5b5ee8bca342b0acca9afdde6a2c11fc7d94dc7c9bb7780fac4f484` vs expected=`2e01540e40c80de0ecb1f587434568b4a0bbc5d6523fb280cae996a82279d05b`
- `arm_b_vs_pc_control` vs `pc_control_9557422`: **MISMATCH (1 fields)**
  - `dsn_body_sha256`: actual=`70f20335a5b5ee8bca342b0acca9afdde6a2c11fc7d94dc7c9bb7780fac4f484` vs expected=`2e01540e40c80de0ecb1f587434568b4a0bbc5d6523fb280cae996a82279d05b`
- `arm_c_vs_pc_candidate` vs `pc_candidate_815c83b`: **MISMATCH (1 fields)**
  - `dsn_body_sha256`: actual=`659208b559b6fcdb8dd92cc48a9e82295f7ec7833dddd1273a9511a91cd5f779` vs expected=`77cb34e11b6802191db7c1a25d9da7019c93060ba09e20281748cbdccab70704`
- `arm_d_vs_pc_control` vs `pc_control_9557422`: **MISMATCH (1 fields)**
  - `dsn_body_sha256`: actual=`70f20335a5b5ee8bca342b0acca9afdde6a2c11fc7d94dc7c9bb7780fac4f484` vs expected=`2e01540e40c80de0ecb1f587434568b4a0bbc5d6523fb280cae996a82279d05b`

## Pairwise arm contrasts
- `arm_b_vs_arm_a`: identical_ses=`True`, open_delta_sum=`+0`, diffs=`0`, first_neg_pass_diff=`None`
- `arm_c_vs_arm_a`: identical_ses=`False`, open_delta_sum=`+10`, diffs=`8`, first_neg_pass_diff=`1`
- `arm_d_vs_arm_a`: identical_ses=`True`, open_delta_sum=`+0`, diffs=`0`, first_neg_pass_diff=`None`
- `arm_c_vs_arm_d`: identical_ses=`False`, open_delta_sum=`+10`, diffs=`8`, first_neg_pass_diff=`1`
