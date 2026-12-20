# StickHub loses three U1 connections to a different copper layout

The protected session routes **224/226** native connections. The graphics session routes **221/226**. A constructed session in this folder restores one of the three, reaching **222/226** with zero added or removed KiCad DRC findings against the local 221 control. KiCad 10.0.8 imported the SES and reproduced all 577 tracks and vias of the constructed native board. The production router has yet to discover this repair.

The protected source is `5e8046b` and the captured graphics board is `5df8d9e`. The latest measured access commit is `b725f8c`. Its native report names the same five opens. Replacing only the session and design filenames in the captured SES gives SHA-256 `de454fd3344ce5189e228efa5ba26258d7a22607ffc5c113e91ae991568a211a`, exactly the StickHub digest in that commit's determinism artifact. PR head `de3d2eb` passed Windows and macOS tests. Its Ubuntu native jobs received no runner. [Captured boards and sessions](https://github.com/lfarrand/hyperroute/actions/runs/45351018933) · [Measured access commit](https://github.com/lfarrand/hyperroute/actions/runs/45354409930/job/138308540752) · [Final production-head CI](https://github.com/lfarrand/hyperroute/actions/runs/45354901772)

## Native pad groups

Compared KiCad's transitive connected items from every connected-net pad, using original pad UUIDs across 47 named nets. Each row below was one connected group on the protected board. No other group changed and no connection was gained.

| Net | Connected on the 221 board | Isolated on the 221 board | Closest protected track or via to any enforced graphic aperture |
|---|---|---|---:|
| /U1D+ | J2-3, D2-2 | U1-19 | 1.982 mm |
| /U4D- | J5-2, D7-2 | U1-11 | 3.804 mm |
| /U7D+ | J8-3, D14-2 | U1-38 | 1.462 mm |

Both boards have the same three +1V8 islands. C4-1, C11-1, C12-1, U1-6, U1-21 and U1-25 form one island. C13-1 and U1-28 are singletons. They account for the other two opens.

## Surface and ownership

The native project has zero mask-to-copper clearance, zero minimum mask web and zero mask expansion. Front and back via tenting are enabled. All 65 protected vias and all 58 graphics-head vias report tented on both faces. A tented via has no opening of its own but its copper may still be exposed by a same-face graphic opening. The test uses KiCad's effective track or via copper shape on each face, including the track or via radius.

There are nine board F.Mask graphics and 19 logo B.Mask graphics in the exported DSN. All 28 are claimable. None exposes a fixed pad on this board. JP1's separate B.Mask graphic covers pads on Net-(J1-Pin_1) and VIN. Its footprint explicitly allows solder-mask bridges, and the DSN omits that graphic. Neither captured board contains a zone. On the protected board the 28 enforced graphics expose no routed net, even with the extra 10 µm routing margin. Each enforced graphic on the 221 board exposes at most one routed net at both reaches.

The older experiment removed every graphic and still left these three U1 pads disconnected. It also created a real bridge between /U3D+ and /U4D+ on front aperture `0a96d217-13e3-4a93-a260-3a3422679755`. Those are different nets from the three losses. [Removal experiment](https://github.com/lfarrand/hyperroute/actions/runs/45344645741)

## First physical blocker and counterfactuals

Replayed each complete protected net over the current fixed board with all other routed tracks and vias removed. Each joined all three pads and incurred zero DRC markers involving its copper. Replacing just its incomplete namesake in the otherwise intact 221 board also joins all three pads, but KiCad then finds foreign-copper violations.

| Restored net | Earliest offending protected copper measured in connectivity hops from U1 |
|---|---|
| /U1D+ | The first B.Cu segment from U1-19 clears the /U1D- through via at (153.0067, 100.8214) mm by **0.0790 mm** against **0.1500 mm**. The target segment runs from (153.0067, 101.3929) to (152.7210, 101.1071) mm. Restoring the target with only the head's complete /U1D- net reproduces the same finding. |
| /U4D- | Three copper hops from U1-11, its B.Cu diagonal crosses GND and violates the default differential-pair gap to /U4D+ at **0.0520 mm** against **0.1500 mm**. |
| /U7D+ | Two hops from U1-38, the B.Cu segment from (146.8638, 98.1786) to (146.8638, 98.5357) mm crosses /U6D-. |

The hop counts describe the archived conductors. The routing trace needed to identify the first rejected search move was not captured.

Restoring both protected /U1D pair members removes their mutual conflicts and leaves one illegal corner. The restored minus via at (152.6496, 100.3214) mm clears the head's +5V F.Cu bend by **0.1323 mm** against **0.1500 mm**. Depending on the imported UUIDs, KiCad can report either or both +5V segments meeting there. Both native segments have the same gap.

The positive control delays that +5V diagonal one grid step to the right (71.4 µm at session precision) and keeps both ends of the run fixed. Its separation from the via becomes **0.1800 mm**. The +5V track stays 0.150 mm wide. The mask, pad, via, drill, hole and copper rules are identical in both sessions.

| SES | Native routed | Electrical DRC |
|---|---:|---|
| [Protected pair with head +5V bend](protected-pair.ses) | 222/226 | Via-to-+5V clearance at the corner |
| [Protected pair with shifted +5V bend](protected-pair-shift-5V.ses) | 222/226 | Zero |

The four remaining opens are /U4D-, /U7D+ and the two +1V8 opens. Local KiCad reports 94 footprint-library warnings on both the unmodified head and the positive native board. Comparing violation type, description and item UUIDs with multiplicity gives zero gained and zero lost. Fresh SES imports regenerate copper UUIDs. Both SES imports reproduced the full respective native segment/via geometries after removing UUIDs and sorting records.

## Next distinguishing test

On a hosted runner with capacity, seed a focused production repair test from the measured 221 layout. Freeze everything except /U1D+, /U1D- and the identified +5V bend. First present the two saved candidates to the router's actual clearance and repair acceptance path with ordinary widths and margins. Require it to reject the original bend and accept the shifted one. Then omit the supplied candidate and record whether ordinary blocker selection reaches /U1D-, then +5V, and whether it tries the one-cell bend change. Record the first rejected primitive and its rule if the known positive fails. This distinguishes a legality mismatch from a candidate the repair search never generates. It also avoids a board-specific change or a broader rip-up budget.

A generated 222 route would recover one native connection. The protected 224 floor, router floor of 231 and expansion ceiling still apply. No new workflow was dispatched, no router was run on the PC, and no timing was taken.

## Reproduce

The [source artifact](https://github.com/lfarrand/hyperroute/actions/runs/45351018933) is `route-StickHub`. Extract it, then run the commands below with KiCad's Python 3 and its 10.0.8 demo project. Use a disposable output directory. The first command rebuilds the native counterfactuals and their DRC reports. The second writes and imports the two SES fixtures. It asserts their copper matches the native counterfactuals and checks the expected DRC polarity.

```text
python replay.py ARTIFACT_DIR StickHub.kicad_pro KICAD_CLI OUTPUT_DIR
python session_pair.py ARTIFACT_DIR StickHub.kicad_pro KICAD_CLI OUTPUT_DIR
```

[Native pad groups, mask ownership, physical witnesses and DRC differences](replay.json) · [Session hashes and native import results](sessions.json)
