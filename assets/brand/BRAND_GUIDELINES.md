# HyperRoute identity

The H consists of two traces separated by a 45° channel. A half turn maps one
trace onto the other. Keep the cyan pad at upper right and the copper pad at
lower left. The holes show the surface underneath. The chamfers on the H and R
in the lettering repeat the cut on the traces.

![HyperRoute on a light background](svg/hyperroute-wordmark-light.svg)

## Choose the artwork

| Use | File | Minimum display size |
| --- | --- | --- |
| Header on a dark surface | [Dark header](svg/hyperroute-wordmark-dark.svg) | 160 px wide |
| Header on a light surface | [Light header](svg/hyperroute-wordmark-light.svg) | 160 px wide |
| About panel or square card | [Dark](svg/hyperroute-wordmark-stacked-dark.svg) or [light](svg/hyperroute-wordmark-stacked-light.svg) | 144 px wide |
| Standalone emblem on navy | [Primary mark](svg/hyperroute-mark.svg) | 24 px |
| Tray or single ink | [Light ink](svg/hyperroute-mark-mono-light.svg) or [dark ink](svg/hyperroute-mark-mono-dark.svg) | 20 px |
| App tile | [App icon](svg/hyperroute-mark-appicon.svg) | 16 px |
| Social preview | [Social card](svg/hyperroute-social-og.svg) | Export at 1200 × 630 |
| Splash or hero | [Splash](svg/hyperroute-splash.svg) | Export at 1280 × 720 or 2560 × 1440 |

Wordmark suffixes describe the background. Monochrome suffixes describe the ink.
At small sizes use the supplied tile or favicon. Its dark field protects the
contrast on either canvas. The toolbar stencil joins each upright to its pad so
the silhouette stays connected at 24 px. Keep action names available as text.

Leave **one pad diameter** of clear space on every side of the visible artwork.
The app tile, toolbar icons and complete banners have their own padding. On the
100-unit app grid each trace is 12 units wide, the pad diameter is 24 and the
drill diameter is 10. For silkscreen, check the narrowest gap and the drill
against the fabricator’s minimum line and space before plotting. Keep the aspect
ratio, spacing, cut-outs and capitalization. All lettering is outlined. Supply
the accessible name `HyperRoute` when the mark stands alone, or empty alt text
when adjacent text already says the name.

## Colour and contrast

Ratios use WCAG relative luminance for the solid sRGB colours on the specified
studio canvases. They exclude antialiased edges.

| Element | Ink | Canvas | Contrast |
| --- | --- | --- | --- |
| Dark header lettering | `#F7F8FA` | `#0E1116` | 17.80:1 |
| Light header lettering | `#0E1116` | `#F7F8FA` | 17.80:1 |
| Signal | `#43E6DC` | `#0E1116` | 12.24:1 |
| Copper | `#FFAB48` | `#0E1116` | 10.06:1 |
| Signal on light | `#00777C` | `#F7F8FA` | 5.03:1 |
| Copper on light | `#B34D09` | `#F7F8FA` | 4.96:1 |
| Banner caption | `#ACCAD9` | `#173245` | 7.73:1 |

The tile runs from `#1E3449` to `#070F1B` with a `#6F96B2` to `#162A3E` rim.
Signal runs from `#70FDE6` to `#0FB9E1` and copper from `#FFCF63` to `#FF8032`.
The small in-app badge uses flat colours over `#0F1D2D`. Keep brand colours
separate from board layers and status indicators.

## Build the assets

Run from the repository root. The first command refreshes all ten SVGs,
the compact files in `assets/brand/icons`, the Windows resource in
`src/gui_icon.ico` and the twelve toolbar PNGs in `kicad_plugin/hyperroute_ipc`.
Only the full web export needs an SVG renderer. Install it in a design environment.

```sh
python tools/build_brand_assets.py
python -m pip install resvg-py==0.6.0
python tools/build_brand_assets.py --out ../hyperroute-art
python tests/python/test_brand_assets.py
```

Edit the outlines in `tools/build_brand_assets.py` and keep the 100-unit
geometry in `tools/gui_icon.py`, `src/gui_icon.cpp` and `src/gui_app.cpp` in sync.
The standard desktop build uses Python and the platform icon tools. The macOS
bundle builds its own ICNS from the same PNG representations. Linux uses the
native window renderer and the 512 px PNG is available for launchers.
The PCM archive takes `resources/icon.png` from `icons/pcm-64.png`.

The export folder contains the SVGs, platform icons, PNGs from 16 through
2048 px, `og-card.png`, `hero-2560x1440.png` and `previews/brand_sheet.png`.
Use `icons/favicon.ico` and the opaque `icons/apple-touch-icon.png` on the web.
Keep the larger generated previews outside the repository.
