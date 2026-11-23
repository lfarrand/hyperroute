# The KiCad Routing Tools boards

21 boards copied on 2026-11-23 from
[KiCad Routing Tools](https://github.com/drandyhaas/KiCadRoutingTools) (KRT) at commit `61565f3`
(version 0.24.2), on Lee's request: the boards its `kicad_files` folder ships as demos and
tests, less the ones HyperRoute already benchmarks, and the four boards of its bus bench (`awx`).
They are the benchmark's second suite, beside the 8 KiCad demos (Lee, 2026-11-23: "add all of
the new boards to the benchmark"; `AGENTS.md`, "The benchmark's boards"): a corpus
(`docs/BENCHMARKS.md`, "A corpus of your own boards"), recorded in the series `krt-boards`,
and routed by every router in the comparison on `main`:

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
(`.gitattributes`). The upstream licence texts that could be fetched are in `licences/`, with
the copyright lines in `licences/NOTICES.md`: a licence's notice goes with every copy, in a
private repository too. **ulx3s's licence adds a condition: its three logotypes stay on the
top silkscreen, so do not edit that silkscreen.** **Before the repository is made public, check
each board against its licence's terms and take out what has none:** three are reciprocal or
share-alike (tigard, orangecrab, esp_prog), the texts of the two CERN licences are not here,
and **five have no licence stated at all**: the four `fb_t2q_*` boards, whose source repository
shows none, and `rp2350_fpga_eensy_prePlane`, whose origin KRT does not give. Those five were
first held back and were copied on Lee's instruction of 2026-11-23.

| Board | Layers | What it is | From | Licence, and how it is known |
|---|---|---|---|---|
| `cap_chain` | 2 | KRT test board: four capacitors in a chain | KRT | MIT (KRT's) |
| `esp_prog` | 2 | Real design | OLIMEX/ESP-PROG | CERN-OHL-S v2 for the hardware, by the upstream README (read 2026-11-23); KRT's manifest says GPL-3.0, which is the software's |
| `fb_t2q_fresh` | 2 | KRT's bus bench: an Allwinner H3 and its DDR3, both ball arrays, and the bus between them, as KRT's fanout left it; with its project. The same file as `fb_t2q_pairs` | hvwyl/allwinner-h3-ddr3-16x1-kicad, cut down by KRT | None stated: the repository's page shows no licence (read 2026-11-23) |
| `fb_t2q_human` | 2 | The same bench with its designer's routing of the bus; with its project | as above | None stated, as above |
| `fb_t2q_pairs` | 2 | The same bench with the differential pairs named; with its project | as above | None stated, as above |
| `fb_t2q_pairs2` | 2 | The same bench after a second fanout; with its project | as above | None stated, as above |
| `flat_hierarchy` | 2 | KiCad demo of earlier releases, a serial PIC programmer; with its project | KiCad | KiCad's; the 10.0.8 demo package names GPL v2 for the software and nothing separate for demos |
| `glasgow_revC` | 4 | Real design with a ball array; with its project | GlasgowEmbedded/glasgow | 0BSD or Apache-2.0, by the repository's two licence files (in `licences/`) |
| `haasoscope_pro_max_test` | 10 | A cut of a real design: 8 parts, two ball arrays | KRT's author | MIT (KRT's) |
| `lvds_converter_dualclk` | 2 | KRT test board with differential pairs | KRT | MIT (KRT's) |
| `orangecrab_ext_pll` | 6 | Real design with two ball arrays; comes partly routed | orangecrab-fpga/orangecrab-hardware | CERN OHL v1.2, by the board's title block and the upstream README |
| `qfn_csi_underpad_diff` | 4 | KRT test board: a QFN's differential pairs escaping under the pad | KRT | MIT (KRT's) |
| `qfn_diffpair_escape` | 2 | KRT test board: a QFN's differential pair escape | KRT | MIT (KRT's) |
| `qfn_interior_pads` | 2 | KRT test board: a QFN with interior pads | KRT | MIT (KRT's) |
| `qfn_underpad_coupling` | 2 | KRT test board: an under-pad escape beside a pair | KRT | MIT (KRT's) |
| `rp2350_fpga_eensy_prePlane` | 6 | Real design; comes partly routed | not stated by KRT; the title block names "American Embedded" | Unknown: neither origin nor licence is stated |
| `sonde_u` | 2 | KiCad's "sonde xilinx" demo with its tracks removed | KiCad | KiCad's, as `flat_hierarchy` |
| `splitflap_driver` | 2 | Real design | probably scottbez1/splitflap; KRT does not say | Apache-2.0 if so, by that repository's LICENSE.txt (in `licences/`) |
| `tigard` | 4 | Real design | tigard-tools/tigard | CC-BY-SA 4.0, by the board's title block and the upstream LICENSE.txt (in `licences/`) |
| `ulx3s` | 4 | Real design with a ball array | emard/ulx3s | MIT with one more condition (the logotypes on the top silkscreen stay), by the upstream LICENSE.md (in `licences/`) |
| `watchy` | 4 | Real design | sqfmi/watchy-hardware | MIT, by the upstream LICENSE (in `licences/`) |

Layers are copper layers, from `corpus.json`.

## What was not copied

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

- **No project file comes with 15 of the 21**, so they are routed at the harness's defaults, not
  at rules their designers set. `flat_hierarchy`, `glasgow_revC` and the four `fb_t2q_*` have
  theirs.
- **The four `fb_t2q_*` are one bench**, the Allwinner H3 to DDR3 bus of Haas's paper
  (arXiv:2610.35601): the same parts, pads and nets with different copper, and `fb_t2q_fresh`
  and `fb_t2q_pairs` are the same file. The harness strips the copper before routing, so what
  differs between them is their projects' rules. It is the only bus between two ball arrays here.
  `fb_t2q_human` comes routed, so its row carries the designer's own tracks and vias beside ours.
- **Five are KRT's feature tests** (`cap_chain` and the four `qfn_*`), of a handful of nets each.
  They exercise things HyperRoute does not do yet (differential pairs, under-pad escapes;
  `docs/KRT_PARITY.md`), so "routed" there says less than it seems.
- **Four more have ball arrays** on boards meant for planes (`glasgow_revC`, `orangecrab_ext_pll`,
  `ulx3s` and `haasoscope_pro_max_test`, which has ten copper layers). The harness strips pours, as on
  the demos, so their power nets are routed as tracks unless `--keep-pours` names them.
- The [first PC record](../../history/krt-boards/0001_2026-11-23_first-krt-baseline-on-windows_9557422.json)
  at `9557422` scored 2916/4688 with 32 new DRC violations. A first look on a
  cloud machine, a screen, is in `bench/sweeps/2026-11-23_krt-boards-first-look`: 2572 of 4688
  connections, 10 boards complete, and new DRC violations on esp_prog, watchy and ulx3s.
