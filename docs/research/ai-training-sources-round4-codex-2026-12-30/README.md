# Local AI source review, round 4

30 December 2026 · Codex · Research only

The [manifest](manifest.json) has **26 permissive candidates, 8 holds and 6 exclusions**.
Every entry has `training_approved: false`. Lee decides whether a particular example
may be used under item 625. No data, designs, models or papers ship with these notes.

## Where to start

| Priority | Source and evidence | Question worth testing |
|---|---|---|
| 1 | [RCB-F9T adapter](https://github.com/carstenandrich/Adapter_RCB_F9T/commit/915670866a9d71d3efc6d4ff0edbf99fbb8d20e8) · `rev-1` to `rev-2` | Which change has bench evidence? The author reports that removing the 4.7 kΩ pull-down R41 restored operation. The EDA change also moves FB41 away from a hole. The revised board was unbuilt and the fabrication files still represent revision 1. |
| 2 | [OTA and regulator](https://github.com/nilaymastaadmi/analog-pmic-sky130/tree/66a09ae0039bb3f2965a46426b9e657cf9294f5e) and [inverter](https://github.com/edneymatheus/open-analog-diamond-testbench/tree/c7a2bc04cf8c13c3924125d0290a5e2ba627e6cb) | For v6, ask for instance, ordered terminals, analysis, measured expression, result field and units separately. In `ldo/tb_ldo_ac.spice`, `psrr_1k` reads `vdb(vout)` at 1 kHz. In the inverter, `tphl` starts on an input rise and ends on an output fall. Swapping either edge changes the question. |
| 3 | [RPDAP pinout correction](https://github.com/rubenbaldewsing/RPDAP/commit/396a47e3fbcf0826c0a54026aeaa4edd9aacea01) · `v0.1.0` to `v0.1.2` | Can an atopile edit move SWDIO from pad 7 to 13 and SWCLK from 9 to 11 without learning unrelated dependency edits? Check the three routed variants separately. For Prompt-to-PCB, compare module ports and pad nets after grammar validation. |
| 4 | [MIST.1010 errata](https://github.com/UzixLS/mist1010-board/blob/803038f2f173a9b4bd2cf95c222a2d7754514df9/pcb/rev.A/ERRATA.txt) and [PowerSensor3](https://zenodo.org/records/15039399) | Separate wrong connectivity, wrong values and connector setbacks. Keep each six-board family in one split. Masking a connector on a sibling board can otherwise leak the answer. |
| 5 | [OpenAmp-BLE](https://pmc.ncbi.nlm.nih.gov/articles/PMC13825650) and [mixed-signal assertions](https://github.com/VLSIDA/cocotbext-ams/tree/c64ad5c8a5b0a7550243520ab5d08651306edf0d) | Distinguish a 10 kΩ feedback resistor from 9.09 kΩ effective transimpedance. Distinguish a toggling oscillator from a locked PLL. Both errors can survive a numerically plausible answer. |
| 6 | [Chamber measurements](https://zenodo.org/records/167116), [thermal cycling](https://zenodo.org/records/14066602) and [PCB-Vision](https://zenodo.org/records/10617721) | Match matrix axes to the measured fixture, flag the misconfigured first soak and identify parts against masks. A component mask gives no thermal or EM ground truth. Keep plots derived from measurements separate from board photographs. |

The manifest gives the exact scope of each candidate. Its 27 distinct board hashes
include four earlier files from the receiver and debugger. These count revisions
and sublayouts, not independent products. For all boards, review first-party
connectivity, placement and routing only. Leave out library geometry, embedded
artwork, logos, vendor files and linked material. No approval extends to generated
outputs, weights or redistribution.

## What changed the decisions

- [PassStat](https://zenodo.org/records/5719382) lists CC BY, includes a GPLv3
  licence and assigns strongly reciprocal terms to hardware in the
  [paper](https://pmc.ncbi.nlm.nih.gov/articles/PMC9058825). Hold the package.
  For other journal entries, the scope ends at the named author prose.
- [PCB DSLR](https://zenodo.org/records/3886553) limits use to non-commercial
  research in the description despite CC BY metadata. The OSSC Pro board and
  button panel contain reserved-rights footprint text. Exclude both sources.
- [MPI-PCB](https://zenodo.org/records/8213098) lists 56 defect JPEGs in the ZIP
  and describes 55. The only candidate is one named good training image.
  Leave the entire test split untouched for training.
- NASA, NIST and several space-hardware owners already occurred in earlier work.
  For the remaining government leads, public distribution alone did not establish
  federal authorship under 17 USC 105. No government work passed this round.
  The tscircuit export lacked a licence. The SKiDL example ends at a netlist.

## How to audit the review

The [query log](raw_queries.json) records 41 Parallel CLI advanced searches
(715 result rows before filtering) and six extraction batches (37 pages).
Match `discovery_query` and one-based `result_rank` to a search ID. Searches
included journal and institutional archives, federal and teaching materials,
specialty hardware, OSHWA and alternative forges. Search hits are leads. The log
keeps query text and counts without republishing previous source lists.

Before searching, the review indexed all 50 files in the seven earlier research
folders and 425 files under the evaluation corpus at the recorded base.
The five manifests supplied 389 rows. Checks covered case-folded URLs and forge
owners, bare repository names, archive and concept IDs, titles, authors and
board hashes. All 140 evaluation PCB files stay excluded, including the
byte-identical pair. One coauthor match removed a separate RF record.
A byte check cannot detect an uncredited redraw.

For forges, the revision comes from the source archive. The licence hash covers
the actual file and was checked against the pinned raw copy. Checks included
README, notices and relevant source files. For Zenodo, owner denotes the first
listed creator. The record, description, archive inventory and named samples
bound the review. Large image and EM archives were read by range with member
CRC checks. No claims cover unseen members. For the sun sensor CSV set, hash
each file, concatenate lowercase hex digests in filename order, then hash that
ASCII string with SHA-256. Journal evidence links to the article XML permissions.

## Before use

Recheck attribution, third-party boundaries, revocation and family overlap at
the exact revision. Record separate project and family permissions for capture,
retrieval, evaluation, training and use. Keep all variants together, including
article and design pairs. Preserve existing test splits. Never use the
evaluation corpus or these entries as automatic preference labels.

This review did not run simulators, validate board fixes or measure model gains.
For each proposed correction, record the original fault, changed nets and
before/after evidence under identical rules. Require the exact CPU verifier,
independent connectivity, KiCad 10.0.9 refill and reload DRC, and applicable
SPICE, SI, thermal and EM checks. A maintainer report is evidence to investigate.
Only a verified reason and explicit permission can qualify a negative example.
