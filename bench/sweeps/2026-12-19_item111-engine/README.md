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

Offline tests checked the input to the adapter. The adapter rejects
a repeated copper layer and a DSN size below a project minimum. It accepts
both orders of the outer layers for a through via.

On 20 December 2026, we repeated `node tests/copperhead_engine.mjs` and
`node tests/copperhead_engine.mjs --live` with the updated adapter in
native WSL Ubuntu (`clang++-18` 18.1.3 Release build of HyperRoute 0.1.0,
Node.js v24.7.0, KiCad 10.0.9, one router thread). Both live runs produced
14 of 14 connections, 467,192 expansions and the same `board.ses` SHA-256
(`7807791b28de74463b55e23de2d13d1d09a87c8c8be4c64635e13eac39c6c97b`) as
the saved session. Copperhead verified all six nets with no opens, no shorts
and no errors. KiCad 10.0.9 DRC found no violations and no unconnected items.
This check does not make a wall-clock speed claim.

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
