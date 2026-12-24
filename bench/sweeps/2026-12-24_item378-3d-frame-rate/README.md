# Item 378. Exclusive 3D viewer frame rate and still picture

On 24 December 2026, the exclusive 3D viewer test passed (`rc=0`) on all four boards on the AMD Radeon RX 9070 XT.
[results.json](results.json) holds the full metrics for the passing run and the two earlier attempts.

## Passing exclusive run (09:01 UTC, `rc=0`)

- **Machine:** Windows 11 Pro, AMD Ryzen 9 9950X3D2 (16 cores, 32 threads), 128 GB RAM, AMD Radeon RX 9070 XT (`0x00007550`, ANGLE D3D11).
- **Program and tools:** commit `4125e11ac3bb04554c0cd8ad82f4ad3b3e5e4e9c` (Linux Release binary in WSL Ubuntu, SHA-256 `8240f2f32e0c0518dbae057f6adaf7c3c837d3491fd5a4ef44e83dfbc09cfcc0`), KiCad `10.0.9`, headless `Chrome/159.0.8154.113` with a fresh temporary profile per board.
- **Power and slot:** exclusive work slot, AC power, `High performance` power plan (`STANDBYIDLE = 0`, `HIBERNATEIDLE = 0`), unchanged before and after the run. Total elapsed time: 80.96 s (09:01:17 to 09:02:38 UTC).
- **Limits:** 1,920 by 1,080 drawing buffer, mean frame rate at least 30 fps during slow rotation, and 96 still samples within 3,000 ms after release. The slowest 1% and the time to the first picture have no separate pass limit.
- **GPU on all four boards:** `ANGLE (AMD, AMD Radeon RX 9070 XT (0x00007550) Direct3D11 vs_5_0 ps_5_0, D3D11)` (`gpuMatch = true`).

| Board | Mean fps | Slowest 1% | First picture (command / page) | Release to 96 samples | Peak RSS | JS heap | Other CPU before / after | Verdict |
|---|---:|---:|---:|---:|---:|---:|---:|---|
| `ecc83-pp` | 58.61 | 29.82 | 2,038.0 ms / 970.9 ms | 1,683.2 ms | 342,040 KiB | 7,421,898 B | 7.46% / 15.02% | pass, CPU use above 10% |
| `StickHub` | 58.93 | 29.85 | 4,773.7 ms / 3,147.6 ms | 1,630.9 ms | 720,328 KiB | 31,136,702 B | 13.61% / 9.28% | pass, CPU use above 10% |
| `pic_programmer` | 58.72 | 29.82 | 6,431.1 ms / 5,435.6 ms | 1,708.6 ms | 1,033,916 KiB | 47,263,399 B | 12.16% / 7.38% | pass, CPU use above 10% |
| `synthetic-1024` | 58.23 | 27.73 | 4,111.8 ms / 2,512.7 ms | 1,632.6 ms | 596,744 KiB | 15,763,288 B | 7.11% / 5.70% | pass |

All four boards met both performance limits: mean frame rate 58.23 to 58.93 fps (limit >= 30 fps) and release to 96 samples 1,630.9 to 1,708.6 ms (limit <= 3,000 ms). The slowest 1% ranged from 27.73 to 29.85 fps (no separate limit).

## Method

- Each board exports a fresh GLB scene with KiCad 10.0.9. The test checks the binary, page and board hashes, and verifies the exported scene bytes of `StickHub` and `pic_programmer` against the record for commit `4125e11a`.
- `synthetic-1024` is a synthetic board with 1,024 resistors.
- The browser opens the page at 1,920 by 1,080 and waits for the first 96 samples. It verifies the first picture with a pixel read. The command time starts when the controller requests the board and includes export and browser startup; the page time starts at navigation.
- The test then drags the pointer at about 0.004 radians per frame (total 1.272 radians), discards 12 warm-up intervals, measures 300 intervals with one preview draw per move, and reads a pixel at the last draw.
- After pointer release, it checks that samples 1 through 96 finish in sequence and reads a pixel at sample 96.
- Windows CPU use of other programs is sampled for 1.5 s before each board and after cleanup, taking the higher of the system counter and per-process sum (10% equals 3.2 of 32 logical processors).

## Earlier attempts and CPU rule change (24 December 2026)

Two earlier exclusive attempts ran on the same day, binary and boards:

1. **First run (07:19 to 07:21 UTC, `rc=3`, not valid under the old rule).** All four boards met both performance limits on the RX 9070 XT, but routine Windows background programs exceeded 10% CPU use while no agent job ran.

| Board | Mean fps | Slowest 1% | First picture (command / page) | Release to 96 samples | Peak RSS | Other CPU before / after | Verdict (old rule) |
|---|---:|---:|---:|---:|---:|---:|---|
| `ecc83-pp` | 58.90 | 29.94 | 2,530.5 ms / 1,309.7 ms | 1,650.4 ms | 343,404 KiB | 21.80% / 12.30% | not valid |
| `StickHub` | 58.05 | 29.79 | 4,269.6 ms / 2,892.8 ms | 1,599.6 ms | 725,028 KiB | 8.12% / 11.64% | not valid |
| `pic_programmer` | 57.58 | 25.58 | 5,932.3 ms / 4,331.8 ms | 1,717.0 ms | 1,033,216 KiB | 8.59% / 17.42% | not valid |
| `synthetic-1024` | 59.97 | 57.25 | 4,256.2 ms / 2,919.1 ms | 1,599.8 ms | 595,616 KiB | 15.70% / 18.31% | not valid |

2. **CPU rule change (approved by Lee, 24 December 2026).** Under the old rule, other CPU use above 10% before or after a board made that board not valid. Lee approved a revised rule after the first result and asked for a new run: a board that meets both performance limits passes at any load; a board that misses a limit is not valid above 10% and fails at 10% or less. Reason: other programs can only make the viewer slower; they cannot make a slow viewer pass. No other limit (30 fps, 96 samples, 3 s, 10%), board, resolution, motion or binary changed.
3. **Second attempt (08:02 to 08:16 UTC, `rc=2`, error).** The attempt stopped at 811.16 s while waiting for an exclusive work slot (`WSL returned 124`). No board was measured.

## Integrated graphics

In both complete runs, Chrome was also probed with `--force-low-power-gpu` and `--use-angle=d3d11`. Chrome selected `ANGLE (AMD, AMD Radeon RX 9070 XT (0x00007550) Direct3D11 vs_5_0 ps_5_0, D3D11)` and did not switch to the integrated Radeon without changing Windows graphics settings.

Integrated graphics was therefore not tested. Lee approved closing item 378 on 24 December 2026 on the RX 9070 XT pass and recording this limit.
