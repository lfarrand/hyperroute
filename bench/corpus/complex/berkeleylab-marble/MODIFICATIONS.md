# Modification Notice — `berkeleylab-marble`

**This design was modified on 2026-12-27 by Lee Farrand <lee@leefarrand.com> for the HyperRoute complex-board test corpus.**

## Upstream origin and attribution

- **Upstream repository:** https://github.com/BerkeleyLab/Marble
- **Branch / commit:** `main` @ `a426777d92c0f22a546d4740b419a3937e0c1f90`
- **Original format:** KiCad 6 (20211014)
- **Upstream attribution:** Lawrence Berkeley National Laboratory (LBNL)
- **Upstream licence:** `CERN-OHL-1.2` (Upstream README.md states CERN Open Hardware License v1.2 (no separate LICENSE file in repo))

## Licence compliance and notice preservation

Provided pursuant to CERN Open Hardware Licence v1.2, sections 3.1, 3.4(a)-(c), 3.4(e), and 6.2:
- All upstream copyright, attribution, licence, and disclaimer notices are retained intact (including the title-block comments in `Marble.kicad_pcb`).
- Modified Documentation is made available in native KiCad 10 format and remains licensed under CERN Open Hardware Licence v1.2 (verbatim licence text is also archived in `../satnogs-comms/LICENSE` and at https://ohwr.org/cernohl).
- Documentation Location for this modified copy: https://github.com/lfarrand/hyperroute (`bench/corpus/complex/berkeleylab-marble/`).
- Pursuant to section 6.2, references to the upstream licensor and CERN are factual and imply no endorsement or involvement.

## Modified files

- **`Marble.kicad_pcb`** (from `design/Marble.kicad_pcb`): Opened and re-saved with KiCad 10.0.9 (`pcbnew.LoadBoard` / `pcbnew.SaveBoard`) from KiCad 6 (20211014) to KiCad 10 format (`20260206`). Added prominent dated modification notice in `title_block` `comment 4` while preserving all upstream title-block notices verbatim. No copper geometry, pad placement, or net connectivity was altered.
- **`Marble.kicad_pro`** (from `design/Marble.kicad_pro`): Upgraded to KiCad 10.0.9 project format during board conversion. Added prominent dated modification notice in `text_variables.MODIFICATION_NOTICE`.

## Unmodified upstream files

- None (upstream repository did not ship a separate `LICENSE` or `.kicad_dru` file).

## File checksums (SHA-256)

| File | Upstream SHA-256 | Modified SHA-256 |
|---|---|---|
| `Marble.kicad_pcb` | `482850dbaaef9157e2e98af765a3c0d4d9c9f800daae224a54bf10e0621f52b0` | `966412c0bb27056f672665dcf9b95fb39783ada1c002879ffb8ac552d030b050` |
| `Marble.kicad_pro` | `e6f28cc276ea7b2dda702cd2daaf7a2b4fc97e06916971c9b127acbd465bf55c` | `7c1ca7630ea45f80520a5b593a1fbde82b4a54e5f52354bbb6c0a0ed96492aa1` |
