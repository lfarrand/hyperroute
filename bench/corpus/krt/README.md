# The KiCad Routing Tools boards

16 boards copied on 2026-11-23 from the `kicad_files` folder of
[KiCad Routing Tools](https://github.com/drandyhaas/KiCadRoutingTools) (KRT) at commit `61565f3`
(version 0.24.2), on Lee's request: the boards KRT ships as its own demos and tests, less the ones
HyperRoute already benchmarks. They are a corpus (`docs/BENCHMARKS.md`, "A corpus of your own
boards"), recorded in the series `krt-boards`, apart from the 8 KiCad demos:

```bash
python3 tools/corpus.py show bench/corpus/krt
python3 tools/bench.py --router build/hyperroute --boards bench/corpus/krt --route-timeout 1200 \
    --out /tmp/krt-out --json krt.json
python3 tools/bench_history.py record krt.json --series krt-boards --label "..." --commit $(git rev-parse --short HEAD)
```

**These are not HyperRoute's files and not under its licence.** Each board keeps the licence of
where it came from; the table says what that is and how it is known. `PROVENANCE.json` holds the
same per file, with each file's sha256, and `tests/python/test_corpus_krt.py` fails if a file
here is changed, added or removed without it. The files are stored byte for byte
(`.gitattributes`). **The repository is private today. Before it is made public, read each
upstream licence and add its text here:** two are share-alike (tigard, orangecrab), one is
GPL-3.0 (esp_prog), and one was not read at all (ulx3s).

| Board | Layers | What it is | From | Licence, and how it is known |
|---|---|---|---|---|
| `cap_chain` | 2 | KRT test board: four capacitors in a chain | KRT | MIT (KRT's) |
| `esp_prog` | 2 | Real design | OLIMEX/ESP-PROG | GPL-3.0, by KRT's stress manifest; not read upstream |
| `flat_hierarchy` | 2 | KiCad demo of earlier releases, a serial PIC programmer; with its project | KiCad | KiCad's; the 10.0.8 demo package names GPL v2 for the software and nothing separate for demos |
| `glasgow_revC` | 4 | Real design with a ball array; with its project | GlasgowEmbedded/glasgow | 0BSD or Apache-2.0, by the repository's two licence files (page read 2026-11-23) |
| `haasoscope_pro_max_test` | 10 | A cut of a real design: 8 parts, two ball arrays | KRT's author | MIT (KRT's) |
| `lvds_converter_dualclk` | 2 | KRT test board with differential pairs | KRT | MIT (KRT's) |
| `orangecrab_ext_pll` | 6 | Real design with two ball arrays; comes partly routed | orangecrab-fpga/orangecrab-hardware | CERN OHL v1.2, by the board's title block |
| `qfn_csi_underpad_diff` | 4 | KRT test board: a QFN's differential pairs escaping under the pad | KRT | MIT (KRT's) |
| `qfn_diffpair_escape` | 2 | KRT test board: a QFN's differential pair escape | KRT | MIT (KRT's) |
| `qfn_interior_pads` | 2 | KRT test board: a QFN with interior pads | KRT | MIT (KRT's) |
| `qfn_underpad_coupling` | 2 | KRT test board: an under-pad escape beside a pair | KRT | MIT (KRT's) |
| `sonde_u` | 2 | KiCad's "sonde xilinx" demo with its tracks removed | KiCad | KiCad's, as `flat_hierarchy` |
| `splitflap_driver` | 2 | Real design | probably scottbez1/splitflap; KRT does not say | Apache-2.0 if so, by that repository's README (read 2026-11-23) |
| `tigard` | 4 | Real design | tigard-tools/tigard | CC-BY-SA 4.0, by the board's title block |
| `ulx3s` | 4 | Real design with a ball array | emard/ulx3s | "modified MIT LICENSE", by the repository's README; its LICENSE.md could not be fetched and is not read |
| `watchy` | 4 | Real design | sqfmi/watchy-hardware | MIT, by KRT's stress manifest; not read upstream |

Layers are copper layers, from `corpus.json`.

## What was not copied

- **Held for Lee, for want of a licence:** `rp2350_fpga_eensy_prePlane` (KRT states neither where
  it came from nor a licence; its title block names "American Embedded"), and the four
  `awx/fb_t2q_*` boards, the Allwinner H3 to DDR3 bus bench of Haas's paper
  (arXiv:2610.35601), cut from `hvwyl/allwinner-h3-ddr3-16x1-kicad`,
  whose repository states no licence (page read 2026-11-23). That bench is the only bus between
  two ball arrays KRT holds. Say the word and they are added.
- **Already in the 8 demos:** `interf_u_unrouted` and `kit-dev-coldfire-xilinx_5213`.
- **The same board again:** `interf_u_unrouted_placed` (interf_u with another placement),
  `routed_output` (`haasoscope_pro_max_test` routed) and `lvds_converter_dualclk_gnd`
  (`lvds_converter_dualclk` with a ground pour and part of its routing).
- **`tests/fixtures`, 54 boards:** each reproduces one issue of KRT's; none is a board to
  benchmark.
- **KRT's stress corpus, 625 boards in 36 manifests** (`tests/stress/manifest_set*.json`): the
  boards KRT is really measured on. They are not in its repository: its harness downloads each
  from its own repository. Most carry the licence note "see repo".

## What to know before reading a result

- **No project file comes with 14 of the 16**, so they are routed at the harness's defaults, not
  at rules their designers set. `flat_hierarchy` and `glasgow_revC` have theirs.
- **Five are KRT's feature tests** (`cap_chain` and the four `qfn_*`), of a handful of nets each.
  They exercise things HyperRoute does not do yet (differential pairs, under-pad escapes;
  `docs/KRT_PARITY.md`), so "routed" there says less than it seems.
- **Four have ball arrays** on boards meant for planes (`glasgow_revC`, `orangecrab_ext_pll`,
  `ulx3s` and `haasoscope_pro_max_test`, which has ten copper layers). The harness strips pours, as on
  the demos, so their power nets are routed as tracks unless `--keep-pours` names them.
- No record is filed yet: the first is to be made on Lee's PC (`AGENTS.md`). A first look on a
  cloud machine, a screen, is in `bench/sweeps/2026-11-23_krt-boards-first-look`: 1979 of 3905
  connections, 11 boards complete, and new DRC violations on esp_prog, watchy and ulx3s.
