# Item 874. Mobile Studio with the Release CLI

On 1 January 2027, the Mac mini with Apple M4 Pro ran the Release build at
`a45c43781741220e9e705c54a363bcc2095261ce`. This check covers function only.

## Repeat the checks

Use a Release build with Metal hardware ray tracing. Set `KR_MOBILE_METAL`
to the absolute path of the HyperRoute CLI. Run the commands from the checkout.
The tests use Node for the browser script, Core Image for the QR code and OpenSSL
for a temporary TLS certificate.

```sh
export KR_STUDIO_EXECUTABLE="$KR_MOBILE_METAL"
export KR_STUDIO_BOARD="$PWD/examples/tutorial/01_simple_board/simple_board.kicad_pcb"
python3 -m coverage run tests/python/test_studio_render_hub.py
python3 -m coverage run -a tests/python/test_phase_cu_mobile_hub.py
python3 -m coverage report -m
```

## Results

The signed loopback hub returned three Metal images of the tutorial board.
The camera was HeroMacro with yaw 12 degrees, pitch 5 degrees, zoom 1.1
and focus at (0.4, 0.6). The mask was purple. The finish was silver.

| Pixels | Samples per pixel | PNG SHA-256 |
| --- | ---: | --- |
| 320 × 200 | 1 | `3ac031f1b409a0d737d37ae52539ac06890bb01e6a6398224c636d325e5eaba7` |
| 768 × 480 | 4 | `d021cc8d370866f20fd7575ff7f16fff57948c1cc17ededcccbd4d8d5763bf55` |
| 2048 × 1280 | 16 | `15955b45a53516612d934f8ed591e1247dd0bd3b6c7c2da4737bc7d1a13f54af` |

The served script ran in Node with simulated pointer events. A drag stopped
a 256-sample render. The test checked the digest of the new 2K download.
On a separate 64 × 40 image at 16 samples, the CPU and Metal outputs had a
mean absolute difference of 0.6224 per 8-bit channel. The test limit was 1.

The macOS sandbox blocked all outbound connections for the hub and its
renderer. A signed render still passed. A separate local check counted IPv4
and IPv6 destinations in `connect`, `connectx`, `sendto` and `sendmsg`. It
detected the control connection. It found zero outbound calls from the hub
and the three renderer processes. The browser page used no external resources.

The tests checked the LAN address policy without opening a LAN listener.
Check QR pairing, touch controls and downloads over Wi-Fi in iOS Safari
and Android Chrome before release.
