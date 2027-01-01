# Item 874 — Mobile Studio on the M4 Pro

The instructions below apply only to the December prototype. The current hub uses
the Release CLI. See the [January check](../2027-01-01_item874-studio-cli/README.md)
and the [operating instructions](../../../docs/USER_GUIDE.md#mobile-studio).

Checked on 2026-12-30 on the Mac mini, from base
`2829a362f608ff4308aba81e9cd347aa33ee9af8`. This checks rendering and local
transport. It makes no router speed claim.

## Run on a trusted network

From the repository root, build the optional Metal executable outside the checkout.
The Python hub and the client have no package or service dependencies.

```sh
build=$(mktemp -d)
cmake -S . -B "$build" -G Ninja -DKR_BUILD_TESTS=OFF
cmake --build "$build" --target kr_core -j 7
PYTHONPATH=tools python3 -B -c 'import studio_render_mobile_hub as m; print(m.METAL_SOURCE)' |
  clang++ -std=c++20 -O2 -ffp-contract=off -Iinclude -Isrc -I"$build/generated" \
    -x c++ - -x none "$build/libkr_core.a" "$build/libkr_worker_io.a" \
    -framework Metal -framework Foundation -o "$build/mobile-metal"
export KR_MOBILE_METAL="$build/mobile-metal"
python3 tools/studio_render_mobile_hub.py --project examples/tutorial \
  --metal --executable "$KR_MOBILE_METAL" --qr "$build/pair.svg"
```

The command listens on 127.0.0.1 by default. For a phone on the same trusted
network, add `--allow-lan-interface PRIVATE_IP` with the desktop's actual RFC1918
address. Open the SVG locally and scan it. A wildcard without that option fails.
With the option the listener binds only the named address. No service starts on
import. Stop with Ctrl-C to close the listener and remove the temporary SVG.

Keep the QR and stderr private. The fragment contains a fresh 32-byte random
secret. The page clears the fragment and sends only a per-request signature.
Only the empty page is public. The session expires after one hour or ten idle
minutes. Restart for a new code. Keep device clocks within 30 seconds. Plain
HTTP exposes images and board names to network observers and cannot protect the
page against an active intermediary. Use only a trusted LAN.

## What ran

The tutorial simple board went through signed loopback requests with HeroMacro,
Purple, Silver, yaw 12°, pitch 5°, zoom 1.1 and focus at (0.4, 0.6). The bridge
requires a GPU frame. Each poll renders the requested sample count from scratch.
The client checks the PNG digest before displaying it or enabling Save 2K PNG.

| Pixels | Samples per pixel | PNG SHA-256 |
| --- | ---: | --- |
| 512 × 320 | 1 | `54d06683bc77ebcfb678b52b3f701e73d97db16cd7edb254887d4d672ac04166` |
| 768 × 480 | 4 | `6c2d6232d5a445807f99369adc7765cc4e3f71b0b4541d010e2b81d654685fde` |
| 1024 × 640 | 16 | `ede1dc7462e000ff0c6550af9582cfe361b7e2de209b84f18a607435e3fbb3d6` |
| 1280 × 800 | 64 | `89918bd5e7d252c307403f60b567d567f46263957fd55a782645e8525ea26bcd` |
| 2048 × 1280 | 256 | `5720052c5d555bfc6797753e9f67a183825fb08076c50cf46d2da6466f4ea2b6` |

- All 14 mobile tests passed with unittest. The combined mobile and desktop
  pytest run passed all 21 cases, including the standalone desktop smoke test.
  Python line coverage was 310 of 318 statements (97%). The embedded JavaScript
  and C++ have separate execution checks.
- Core Image decoded the SVG modules to the complete pairing URL. The served
  script ran in Node with a small DOM substitute, real signed HTTP requests,
  simulated pointer events and an independently hashed download blob.
- The macOS sandbox denied network access except loopback for the client,
  frame, cancellation and Metal roundtrips. The same five frame hashes were
  observed in a separate sandboxed run. A newer camera generation terminated
  a live Metal child and its replacement succeeded.
- Physical phone and tablet browsers, camera scanning on those devices and a
  connection across Wi-Fi remain unverified. Check those before shipping.

To repeat the mobile checks with the optional tools installed, keep
`KR_MOBILE_METAL` set and run the following.

```sh
python3 tests/python/test_phase_cu_mobile_hub.py -v
export COVERAGE_FILE="$build/.coverage"
python3 -m coverage run --source=studio_render_mobile_hub tests/python/test_phase_cu_mobile_hub.py
python3 -m coverage report -m --fail-under=95
```

## Steward integration

The existing hub stays unchanged. The mobile entry point reuses its snapshots,
PNG metadata, five renderer flags, routes and cancellation events. It requires
`X-HR-Token` signatures in place of the desktop bearer credential. Without
`--metal` the original standalone renderer supports the four desktop presets.
A host can pass `runner(board_path, options, cancel_event)` to `Hub` for the full
mobile controls. Return PNG bytes and check the event between tiles.

The optional bridge compiles the matching tracer implementation to share its
triangle index and focus ray. Keep the bridge and core on the same revision.
A future native interface for view, material and picking parameters could
remove the dependency on private tracer types.
