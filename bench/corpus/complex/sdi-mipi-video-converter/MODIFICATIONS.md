# Modification Notice — `sdi-mipi-video-converter`

**This design was modified on 2026-12-27 by Lee Farrand <lee@leefarrand.com> for the HyperRoute complex-board test corpus.**

## Upstream origin and attribution

- **Upstream repository:** https://github.com/antmicro/sdi-mipi-video-converter-hw
- **Branch / commit:** `main` @ `5e181748d4a3a20ef88889025bc3085ef7652e36`
- **Original format:** KiCad 9 (20241229)
- **Upstream attribution:** Copyright (c) 2022-2025 Antmicro
- **Upstream licence:** `Apache-2.0` (Upstream LICENSE file (Apache-2.0))

## Licence compliance and notice preservation

Provided pursuant to Apache License, Version 2.0, section 4(b) (prominent notices on modified files) and section 4(c) (retention of upstream notices). The verbatim upstream `LICENSE` file is preserved in this directory. Pursuant to section 6, references to the upstream licensor are factual and imply no endorsement.

## Modified files

- **`sdi-mipi-video-converter.kicad_pcb`** (from `sdi-mipi-video-converter.kicad_pcb`): Opened and re-saved with KiCad 10.0.9 (`pcbnew.LoadBoard` / `pcbnew.SaveBoard`) from KiCad 9 (20241229) to KiCad 10 format (`20260206`). Added prominent dated modification notice in `title_block` `comment 1` while preserving all upstream title-block notices verbatim. No copper geometry, pad placement, or net connectivity was altered.
- **`sdi-mipi-video-converter.kicad_pro`** (from `sdi-mipi-video-converter.kicad_pro`): Upgraded to KiCad 10.0.9 project format and edited net-class through-via drill settings: Raised via_drill from 0.10 mm to 0.20 mm across all 8 net classes in sdi-mipi-video-converter.kicad_pro to satisfy min_through_hole_diameter (0.20 mm) and min_via_annular_width (0.125 mm). Added prominent dated modification notice in `text_variables.MODIFICATION_NOTICE`.

## Unmodified upstream files

- **`LICENSE`** (from `LICENSE`): Retained byte-for-byte unmodified (SHA-256 `a811694afc28d400996148898d4f17099d2a21bc902c522f210df5ed6a0e335c`).
- **`sdi-mipi-video-converter.kicad_dru`** (from `sdi-mipi-video-converter.kicad_dru`): Retained byte-for-byte unmodified (SHA-256 `606b3b576266d40dc47d2e73b52a8137d49a00f5c5725d37d9c31de3f099e057`).

## File checksums (SHA-256)

| File | Upstream SHA-256 | Modified SHA-256 |
|---|---|---|
| `sdi-mipi-video-converter.kicad_pcb` | `cd01fdc9ecd4e91e3519e5053be797c5cb0d1485a55ecff66248cf3c94cadf8e` | `1717481e6834e09ae3088eee0aca590894c8f3a3d19cb985ba4158b1393c435b` |
| `sdi-mipi-video-converter.kicad_pro` | `238145d0a4c2926ebab5c27fda12e2ca832866b75185a4c6dccabc16026c49f3` | `c75b546bba6652d1a806fc7037cb9aded9e9b9864291b7bf2c150760720f5550` |
