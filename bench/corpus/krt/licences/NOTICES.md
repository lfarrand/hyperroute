# Licence notices for the boards beside this folder

Fetched from each board's own repository on 2026-11-23, after a review of pull request #83
pointed out that a licence's notice goes with every copy, private repository or not. The files
here are the upstream texts, byte for byte. `../PROVENANCE.json` names the file or files that
go with each board.

| Board | Copyright and licence, as upstream states it | Text here |
|---|---|---|
| `ulx3s` | Copyright (c) 2016-2018 EMARD. MIT's terms for "this hardware, software, and associated documentation files", with one more condition: the logotypes "EMARD", "RADIONA" and "FER" stay unmodified, visible and in their place on the top silkscreen. **Do not edit that silkscreen.** The benchmark strips tracks, vias and pours only | `ulx3s-LICENSE.md` |
| `watchy` | Copyright (c) 2026 SQFMI. MIT | `watchy-LICENSE` |
| `tigard` | Copyright 2020 Franklin Harding. Creative Commons Attribution-ShareAlike 4.0 International | `tigard-LICENSE.txt` |
| `glasgow_revC` | Copyright (C) Glasgow Interface Explorer contributors. 0BSD or Apache-2.0 | `glasgow-LICENSE-0BSD.txt`, `glasgow-LICENSE-Apache-2.0.txt` |
| `splitflap_driver` | Copyright 2015-2021 Scott Bezek and the splitflap contributors. Apache-2.0. KRT does not say that this board is from that repository; it probably is | `splitflap-LICENSE.txt` |
| `esp_prog` | OLIMEX. The upstream README: "Hardware is released under CERN Open Hardware Licence Version 2 - Strongly Reciprocal". Its repository ships the GPL's text, which is the software's licence, and no text of the hardware's | none upstream: CERN-OHL-S v2 is published by CERN |
| `orangecrab_ext_pll` | Good Stuff Department. The upstream README: "Hardware in this repository is licensed under CERN OHL v1.2", and the board's title block says the same | none upstream: CERN OHL v1.2 is published by CERN |
| `flat_hierarchy`, `sonde_u` | KiCad's demos. The kicad-demos 10.0.8 package names GPL v2 for the software and says nothing separate for the demos | none |
| `cap_chain`, `lvds_converter_dualclk`, the four `qfn_*`, `haasoscope_pro_max_test` | Copyright (c) 2026 drandyhaas. MIT | `../LICENSE.KiCadRoutingTools` |
| the four `fb_t2q_*`, `rp2350_fpga_eensy_prePlane` | **No licence is stated by their sources.** Copied on Lee's instruction of 2026-11-23 | none exists |

The two CERN licences' texts could not be fetched from here (the machine reaches GitHub only).
They, and a check of each board against its licence's terms, are still to do before the
repository is made public.
