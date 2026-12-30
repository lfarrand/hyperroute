# Item 813. Option B round 4 on M5 Max

Development checkpoint. The sweep is in progress. No export is nominated.
No sealed panel has been opened and no release is approved.

The [ledger](dev_validation.json) records completed fixed-token screens
against the unchanged BF16 parents from [round 3](../2026-12-30_v8-optionb-r3-m5max/README.md).
The [manifest](candidate_hashes.json) records hashes of private artifacts.
Each candidate adds the scaled query and value updates in FP32 before
rounding to BF16. Scores use the same 216 validation choices, including
24 absent facts, and the same 96 independent field choices. Live worker
results are kept separate because its text input disables control-token parsing.
