# Item 41. What left 30 demo connections open

30 December 2026, StudyPC. **PC in use — deterministic functional, connectivity, expansion, SHA-256, and KiCad 10.0.9 DRC record only (no wall-clock speed claim)**

KiCad 10.0.9 counted **2,805 of 2,835** on the eight demos at default settings.
All 30 open edges on 27 nets have a matched diagnostic path and pad geometry in [ledger.json](ledger.json).
No edge is unaccounted for. The default router and its floors are unchanged.

| Demo | Routed | Open | New DRC | Routing expansions | Session SHA-256 |
| --- | ---: | ---: | ---: | ---: | --- |
| `StickHub` | 222/226 | 4 | 0 | 8,840,897 | `49109c462cdea6b306a6fde37a4fd788804256530d4a1bc13c5497bfe17396b8` |
| `complex_hierarchy` | 112/112 | 0 | 0 | 1,029,658 | `14f6a629341c598c650bf44321674a20bbf0477847afe02422dd66e49c9abf12` |
| `ecc83-pp` | 20/20 | 0 | 0 | 51,955 | `5ac6e1e20abe486347c8f10d15136b868023756557adbb64b31f54026f116056` |
| `interf_u` | 198/200 | 2 | 0 | 32,889,047 | `4eac340394912ca1fc47462b57f376296cb0957b4af1f48e257ad20cc7c6f6ff` |
| `kit-dev-coldfire-xilinx_5213` | 534/534 | 0 | 0 | 251,654,514 | `17f4e0bcff0ebc8f937d745b8807561e220ea5644ef366f02c1aaf47ff121390` |
| `multichannel_mixer-unrouted` | 160/160 | 0 | 0 | 4,342,918 | `624e8084bcdd8b091622f73e219ab0f8a8d9d0f4e342071849d03ab1663ed485` |
| `pic_programmer` | 125/125 | 0 | 0 | 3,247,439 | `b322b8dbcba09e189d7fa123f7670eb469cb0aea5f526942b3150e0c61993107` |
| `video` | 1434/1458 | 24 | 0 | 1,003,230,893 | `355cc5450a1dc9926e320e912fff4fad2b31cf2dfa72fc722e4034d4146679cd` |

Decision 31 keeps pours stripped, including coldfire and video. KiCad and the router exclude
the same 40 off-board pads on multichannel. The expansion column excludes the separately
recorded `explain` phase. Each session matches PC record 0038 byte for byte.

## Evidence per connection

The router found **27 edges with copper conflicts and three with a clear final search path**
for the 30 KiCad ratsnest edges. The raw router kind is `blocked by other nets` for all 30.
For the three clear paths both conflict counts are zero and the blocker list is empty.
All three closed in the local trial. Assigning a physical barrier to them would be wrong.

- Each row starts at the pad named by `--explain-unrouted`. KiCad can name either track
  at a junction, as two runs showed on `/ADR6`. Resolve each DRC endpoint by UUID to its connected
  pads. The target is the nearest pad centre on the opposite island, with ties by pin name.
  The JSON records both sets of pads, pad centres in KiCad millimetres, dimensions,
  KiCad shape codes, layer, orientation, neighbouring pad and the full blocker list.
- The gap is the KiCad shape clearance to the nearest other-net pad by centre on that footprint
  and layer, resolved to 1 nm. Default track width plus two clearances is 450 µm on StickHub,
  908 µm on interf_u and 600 µm on video. StickHub's U1 pads are rotated 225°.
  The category comes from `gap_report`. A narrow gap constrains access but cannot prove a net is trapped.
- The blocker column names the net with most conflicting path cells, followed by its count
  and the total conflicting cells on the path. Blockers can overlap. Window cores apply only
  to the candidates tried in the stated window.
- Every net connected in a separate `--only-nets` trial on the stripped DSN. The local column
  reports a separate `--c10-pad-recovery` trial that retained every default wire and via.
  KiCad connectivity verified seven closures. No trial added a DRC or class-width error.
  “Not found” means the bounded local search left the connection open. It does not prove impossibility.

| Demo | Net | Source → target | Category | Gap (µm) | Main blocker (cells) | Local path |
| --- | --- | --- | --- | ---: | --- | --- |
| StickHub | `+1V8` | `C13.1` → `U1.28` | congestion | 499.998 | `+3.3V` (10/10) | verified |
| StickHub | `+1V8` | `U1.28` → `U1.25` | fine-pitch | 199.999 | `+3.3V` (10/10) | verified |
| StickHub | `/U3D-` | `U1.13` → `J4.2` | fine-pitch | 200 | `GND` (7/13) | not found |
| StickHub | `/U7D-` | `U1.37` → `J8.2` | fine-pitch | 200 | `+3.3V` (9/9) | not found |
| interf_u | `/DONE` | `U9.L11` → `U8.20` | congestion | 1140 | `/LED1` (1/2) | not found |
| interf_u | `/PC-A5` | `BUS1.57` → `U2.2` | congestion | 762 | `/PC-A4` (10/16) | not found |
| video | `/ADR4` | `U11.66` → `U24.139` | fine-pitch | 250 | `/BE-3` (16/48) | not found |
| video | `/ADR6` | `U23.39` → `U24.143` | fine-pitch | 250 | `/ADR3` (9/10) | verified |
| video | `/BE-2` | `U11.62` → `U24.146` | fine-pitch | 250 | `/DQ3` (9/49) | not found |
| video | `/BT812_WR-` | `U23.70` → `U10.83` | fine-pitch | 250 | `/MXA4` (12/42) | not found |
| video | `/CSYNC-OUT` | `U24.13` → `R30.2` | fine-pitch | 250 | `/DQ15` (9/60) | not found |
| video | `/DQ1` | `U10.93` → `U9.15` | fine-pitch | 250 | `/DQ4` (9/17) | not found |
| video | `/DQ1` | `U24.22` → `U11.99` | fine-pitch | 250 | `/DQ2` (11/20) | not found |
| video | `/DQ12` | `U4.6` → `U24.36` | congestion | 670 | `/DQ14` (25/34) | not found |
| video | `/DQ5` | `U10.97` → `U9.19` | fine-pitch | 250 | `/DQ6` (7/12) | not found |
| video | `/F_PALIN` | `U24.43` → `U10.104` | fine-pitch | 250 | `/TVB5` (9/26) | not found |
| video | `/IRQ_SRL` | `U24.134` → `U11.57` | fine-pitch | 250 | `/SELECT-` (9/33) | not found |
| video | `/PTBE-1` | `U23.21` → `U24.157` | fine-pitch | 250 | `/PTBE-2` (15/21) | not found |
| video | `/PTBE-1` | `U24.157` → `U11.118` | fine-pitch | 250 | `/PTBE-0` (19/35) | not found |
| video | `/PTWR` | `U23.16` → `U24.12` | fine-pitch | 250 | `/PTATN-` (9/21) | not found |
| video | `/TVG3` | `U10.71` → `U22.70` | fine-pitch | 250 | `/TVG2` (12/28) | not found |
| video | `/TVG4` | `U10.70` → `U22.71` | fine-pitch | 250 | `/SYSRST-` (11/22) | not found |
| video | `/TVG6` | `U10.68` → `U22.80` | fine-pitch | 250 | `/TVR6` (9/25) | verified |
| video | `/TVR0` | `U10.65` → `U22.82` | fine-pitch | 250 | `/TVR6` (9/25) | not found |
| video | `/TVR1` | `U10.64` → `U22.83` | fine-pitch | 250 | `/TVR6` (9/9) | not found |
| video | `/TVR5` | `U10.60` → `U22.87` | fine-pitch | 250 | `/TVR6` (10/11) | not found |
| video | `/X_CLK` | `U23.86` → `U24.119` | no-blocker | 250 | Clear (0) | verified |
| video | `/buspci.sch/EA9` | `U11.113` → `RR5.3` | fine-pitch | 250 | `/X_IRQ` (7/8) | not found |
| video | `/graphic/HDOUT` | `U24.7` → `U7.1` | no-blocker | 250 | Clear (0) | verified |
| video | `/graphic/HDREFOUT` | `U24.6` → `U7.2` | no-blocker | 250 | Clear (0) | verified |

## Reproduce

PC in use — deterministic count/DRC record only (no speed claim).
The first run used 9 workers on ecc83-pp, 20 on coldfire, 17 on video and 32 on each other board.
Replaying the two sets of KiCad artifacts after resolving the track tie gave identical ledger bytes.
The ledger SHA-256 is `93398e20c2acfb43de7c9333c43f5dec9c2c8f0e9b2c5984d06bcb64a0536aab`.

Build the router from `2829a362f608ff4308aba81e9cd347aa33ee9af8` (merge-train-29).
Use a native x64 developer shell with MSVC 19.52.37032, Ninja and CMake 4.5.2.
Set `$build` and `$work` to separate scratch directories outside the checkout.
Set `$py` to KiCad's bundled Python and put the matching KiCad 10.0.9 bin directory first on PATH.
Use the ledger tool from this sweep with that clean router binary.

```powershell
cmake -S . -B $build -G Ninja -DCMAKE_BUILD_TYPE=Release -DKR_BUILD_TESTS=OFF -DKR_BUILD_GUI=OFF
cmake --build $build --target hyperroute --parallel 10
$router = Join-Path $build hyperroute.exe
& $router --version
$env:KR_NO_SWIG = '0'
$env:PYTHONUTF8 = '1'
& $py tools/demo_open_ledger.py --router $router --work $work --output "$work.json"
python tools/demo_open_ledger.py --verify --saved "$work.json"
python -m unittest tests/python/test_demo_open_ledger.py
```

For a single live gate use `--verify` in place of `--output "$work.json"`.
The harness runs `bench.py --demos --explain-unrouted` with project rules, ordinary pages and
automatic threads. It compares KiCad DRC signatures with the stripped board, including multiplicity.
The gate checks both routed floors and compares each board's complete evidence with the ledger.
A changed path, pad pair, session or count requires review even if the total holds.
Only the recorded router commit may differ on replay. Keep the raw board files local.
