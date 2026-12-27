# Modification Notice — `thunderbolt-10gbe-adapter`

**This design was modified on 2026-12-27 by Lee Farrand <lee@leefarrand.com> for the HyperRoute complex-board test corpus.**

## Upstream origin and attribution

- **Upstream repository:** https://github.com/antmicro/thunderbolt-10gbe-adapter
- **Branch / commit:** `main` @ `0097d4ea868c25498fb966b2110dd78354d77d2c`
- **Original format:** KiCad 9 (20241229)
- **Upstream attribution:** Copyright (c) 2026 Antmicro
- **Upstream licence:** `Apache-2.0` (Upstream LICENSE file (Apache-2.0))

## Licence compliance and notice preservation

Provided pursuant to Apache License, Version 2.0, section 4(b) (prominent notices on modified files) and section 4(c) (retention of upstream notices). The verbatim upstream `LICENSE` file is preserved in this directory. Pursuant to section 6, references to the upstream licensor are factual and imply no endorsement.

## Modified files

- **`thunderbolt-to-10gbe-adapter.kicad_pcb`** (from `thunderbolt-to-10gbe-adapter.kicad_pcb`): Opened and re-saved with KiCad 10.0.9 (`pcbnew.LoadBoard` / `pcbnew.SaveBoard`) from KiCad 9 (20241229) to KiCad 10 format (`20260206`). Added prominent dated modification notice in `title_block` `comment 2` while preserving all upstream title-block notices verbatim. No copper geometry, pad placement, or net connectivity was altered.
- **`thunderbolt-to-10gbe-adapter.kicad_pro`** (from `thunderbolt-to-10gbe-adapter.kicad_pro`): Upgraded to KiCad 10.0.9 project format and edited net-class through-via drill settings: Raised via_drill from 0.10 mm to 0.15 mm across all 5 net classes in thunderbolt-to-10gbe-adapter.kicad_pro to satisfy min_through_hole_diameter (0.15 mm) and min_via_annular_width (0.075 mm). Added prominent dated modification notice in `text_variables.MODIFICATION_NOTICE`.

## Unmodified upstream files

- **`LICENSE`** (from `LICENSE`): Retained byte-for-byte unmodified (SHA-256 `c95bae1d1ce0235ecccd3560b772ec1efb97f348a79f0fbe0a634f0c2ccefe2c`).
- **`thunderbolt-to-10gbe-adapter.kicad_dru`** (from `thunderbolt-to-10gbe-adapter.kicad_dru`): Retained byte-for-byte unmodified (SHA-256 `323bd2fbbfb5060c902324ca8425a3c0cc457e03ae3f129674a9b1ddd85a2da1`).

## File checksums (SHA-256)

| File | Upstream SHA-256 | Modified SHA-256 |
|---|---|---|
| `thunderbolt-to-10gbe-adapter.kicad_pcb` | `1baed02714ded936f980ab4c61a20942d580d23d967ac60f282f6ba31bcbaaef` | `cfd17acf1dd46f160c1111da9893ea0cd19c16c41645b566fab1b3f703397eb2` |
| `thunderbolt-to-10gbe-adapter.kicad_pro` | `0973c99db7685904c57959373c9b9d134e10db89029c6881dda02b473fd94059` | `6ed05b582d9bb5335b534ea29c182344c56252052ef152588140d9dc429f96ac` |
