# Item 111. Copperhead process engine

On 19 December 2026, Copperhead called HyperRoute twice on the synthetic
[completion board](../../corpus/copperhead/test/fixtures/microboards/completion/).
The input had 14 open connections. The two runs used the same DSN and gave
the same copper, net IDs and session bytes.

## Test conditions

- Native Windows. The Release build of HyperRoute 0.1.0 used commit
  `345e854065459c87177bf5655d20284677697cb6` and one router thread.
- [Adapter and live test](https://github.com/lfarrand/hyperroute/tree/ce41e9ea69c52d11d8d994b8c4a9a3b7e257bf6e)
  with [Copperhead](https://github.com/copperheadhq/copperhead/tree/313cc2a6a6d76b498f5a2d6fcef3828b75375aca).
  See [registration and test commands](../../../docs/OTHER_ROUTERS.md#run-hyperroute-from-copperhead).
- The board has two copper layers. The adapter used the default rules and
  replaced all routes. The live test used `node tests/copperhead_engine.mjs --live`.

## Results

Each router report showed 14 of 14 connections and six complete nets.
Both [session files](board.ses) had Git blob ID
`54401346c7fc98dd7e3f8e128e79d53100f9009b`. We keep one copy.
The result passed the Copperhead schema check. The export contained
46 segments and one through via. Copperhead found six routed nets,
no open connections, no shorts and no errors. Its routing check passed.
[KiCad 10.0.9](drc.json) found no violations or unconnected items.

An offline check read each session and compared its segments and via with
the saved result. The export matched the saved board byte for byte.
A second KiCad DRC check gave the same findings. To check the saved copper
with Copperhead, run `node tests/copperhead_engine.mjs` without `--live`.

## Adapter checks after the two runs

Offline tests checked the input to the adapter. The adapter now rejects
a repeated copper layer and a DSN size below a project minimum. It accepts
both orders of the outer layers for a through via. The two live runs above
used the earlier adapter. We did not repeat them after these changes.

## Earlier warning and limits

A separate export used the [item 105 session](../2026-12-17_item105-copperhead/completion/board.ses).
Copperhead found six routed nets, no open connections and no shorts.
[KiCad 10.0.9](item105-replay.drc.json) reported one `track_dangling`
warning on VCC on B.Cu at (117.8, 109.1) mm. The offline check reproduced
this warning. It did not occur in the item 111 export. Keep the item 105
verifier investigation open.

This test covers one synthetic board. The manifest permits two to six
copper layers and through vias only. The test does not establish routing
quality on other boards, speed, or operation on physical hardware.
