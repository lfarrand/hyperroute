# Pass-3 `Net-(D1-Pad4)` geometry and predicate diagnostic

- **Verdict:** `GENUINELY_BLOCKED_BELOW_375UM_FLOOR`
- **Control SES:** capture `c91ea3a0ba36ef7efd1c6fbd4f42aabf51b2dcfc59a51543abeeaf4a5cb69c16`, eval `c91ea3a0ba36ef7efd1c6fbd4f42aabf51b2dcfc59a51543abeeaf4a5cb69c16`; expected `c91ea3a0ba36ef7efd1c6fbd4f42aabf51b2dcfc59a51543abeeaf4a5cb69c16`: `True`
- **Candidate SES:** `1ce68e5ea9ae85772aacca913e300b5a7022a7d995b52ff63ca839642b875cd9`; expected `1ce68e5ea9ae85772aacca913e300b5a7022a7d995b52ff63ca839642b875cd9`: `True`
- **Trace counters equal to the archived run 45345672034 (arms d and c):** `False` control_capture=False (256191093 exp), candidate_capture_eval=False (202475449 exp), control_eval=False (256191093 exp)
- **Pass identity:** {'pass1_identical': True, 'pass2_identical': True, 'pass3_identical': False}
- **Pass-3 entry node state diffs (count/count_m/hist/site_occ along the reference path):** `0`
- **Predicate reconstruction exact (single-cell disk, no neck, default width):** `True`
- **Control pass 3:** 26 nodes, 23 segments (0 on B.Cu), 2 vias
- **Candidate pass 3:** 26 nodes, 23 segments (0 on B.Cu), 2 vias
- **Control path, rejected under Candidate state:** 0 edges, 1 vias; newly rejected (legal under Control): 0 edges, 1 vias
- **Only FID1 blocks the new rejections:** `True`; other floored pads blocking: `[]`
- **Least FID1 copper gap among new rejections:** `350.258016306` um (floor 375, required with margin 385)

## Newly rejected elements
```json
{
  "edges": [],
  "vias": [
    {
      "k": 4,
      "at": [
        32,
        162
      ],
      "centre_um": [
        137450,
        -98450
      ],
      "layers": [
        "F.Cu",
        "In1.Cu"
      ],
      "diameter_um": 600,
      "drill_um": 300,
      "no_via": false,
      "vc_free": false,
      "all_layers_static_ok": false,
      "dest_cell_track_ok": true,
      "verifier_violations": [
        "clearance 350.258 um < 385 um between Net-(D1-Pad4) and <obstacle>"
      ],
      "reason": "exact_geometry",
      "failing_disk_offsets_by_layer": {
        "B.Cu": 8
      },
      "fid1_copper_gap_um": 350.258016306,
      "fid1_required_copper_gap_um": 385,
      "fid1_hole_gap_um": 500.258016306,
      "blocking_items": [
        {
          "item_idx": 1102,
          "kind": "Pad",
          "layer": "B.Cu",
          "net": -1,
          "pad_floor": 385,
          "copper_gap_um": 350.258016306,
          "required_copper_gap_um": 385,
          "hole_gap_um": 500.258016306,
          "required_hole_gap_um": 385,
          "is_fid1": true
        }
      ]
    }
  ]
}
```
