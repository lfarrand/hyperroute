# Commercially Permissive Physics and Circuit Training Corpora

**Research cutoff: 29 December 2026.** Tiers are as requested: Tier 2 means placement/routing or related schematic advisors; Tier 3 means physics reasoning, simulation and tool-calling. “Not reported” below means the evidence inspected did not establish the count, not that the count is zero.

## Executive Summary

- **The requested 30-plus cleared records are not established.** The records below are leads or quarantined records—not an approved training manifest. The strongest candidates have a permissible dataset-level license, but the complete payload, annotation/metadata rights, exact inventory, or exclusion-list deduplication has not been verified for each one. A published dataset license is evidence of a grant, not proof that every embedded third-party asset was licensable. [3] [8]
- **Best measured RF starting points:** OpenFLRC packages PCB design and VNA validation; TerayTech supplies three named measured `.s2p` files and four Gerber archives. Both warrant file-level and provenance checks before ingestion. [1] [5]
- **Best simulated RF scaling candidates:** RFBench describes **10,000** layout/response pairs and the Mendeley filter dataset describes **21,000** topology/S-parameter pairs; neither substitutes for measured high-speed interconnects. [4] [3]
- **EMC coverage is promising but narrow:** One PCB near-field set is simulated, while a separate chamber repository describes measured CSV campaigns and six PCB shielding variants. Do not label the former as measured data. [7] [8]
- **The requested PCB IR-plus-layout/power dataset remains a gap.** A useful three-board thermal-monitoring repository describes IR-derived temperature logs, but its repository does not establish a qualifying data license; a chiplet thermal set is simulated and is not PCB IR imagery. [21] [11] [11]
- **Do not count excluded or restricted corpora toward the target.** EMVal is noncommercial; OmniLayout’s dataset card reports restrictions and unavailable data; and some otherwise attractive IEEE records are Standard rather than open-access downloads. [19] [20] [26] [29]
- **Decision:** build a small, version-pinned staging queue from the first table, subject to legal and technical clearance. Do not redistribute data or represent model weights as cleared until the exact source files, annotations, upstream rights and license obligations have been reviewed. [16] [4]

## Screening and Licensing Decisions

The standard applied here is stricter than “a repository has an open-looking badge.” A candidate must be accessible, not on the exclusion list or an excluded derivative, and have an allowed license covering **both the actual payload and its metadata/annotations**. It must also support commercial training and the proposed release model. This report does not treat a permissive code license as automatically licensing separately sourced data, a paper’s license as automatically licensing supplementary files, or a data license as clearing third-party design files.

**Status key:**

- **Conditional**: an allowed license is stated for the indicated dataset or project, but one or more of scope, provenance, annotation rights, exact file inventory, or deduplication remain to be verified. These are not approved records.
- **Quarantine**: an expressly disallowed restriction, an excluded identity or derivative, an access failure, or missing/conflicting rights prevents admission.
- **Adjacent**: useful engineering material that is not the requested PCB measurement or corpus type; it cannot fill that gap.

For each selected version, retain the source URL, a downloaded license and dataset card, file paths, checksums, date, creator/attribution, and a file-level license decision. Separate project-generated metadata from metadata copied from other sources. For CC BY, plan to retain attribution, license notices and an indication of changes as applicable. The license assessment is not a legal opinion: the treatment of weights and redistribution can depend on source material and circumstances; an open license is not an express universal warranty that all weights are freely redistributable. ACLD, for example, expressly permits commercial adaptation but also organizes circuits by literature source, which makes provenance review important. [16] [16]

The exact count of physical files in an archive is different from a count of examples or simulated designs. Both are supplied only where the record establishes them. The complete original exclusion list must also be rechecked against every candidate and its upstream sources before any promotion to approved status.

## RF, Signal Integrity and Electromagnetic Compatibility

The strongest RF leads combine explicit permissive dataset statements with relevant engineering payloads. They are **conditional**, not cleared: published item counts do not necessarily enumerate files inside ZIPs, and the evidence inspected does not settle all metadata and embedded-design rights.

| Candidate and exact record | Declared license and evidence | Verified scope, formats and counts | Intended use and remaining gate |
|---|---|---|---|
| **OpenFLRC v1.0** — https://doi.org/10.5281/zenodo.21159006 | CC-BY-4.0, record rights [1] | One **4.9 GB ZIP**; EasyEDA schematic/PCB, Gerbers, NanoVNA Touchstone, TinySA and CSV validation. Internal file count not established. [1] | **Tier 3:** measured RF-to-board reasoning. Inventory archive; verify coverage of all included designs and metadata. |
| **NPL on-wafer VNA comparison** — https://doi.org/10.5281/zenodo.22658069 | CC-BY-4.0, record [2] | `data.zip` and readme; `.s2p` main results and repeatability measurements up to **220 GHz**. Internal S2P count not established. [2] | **Tier 3:** RF metrology and repeatability; not a PCB SI corpus. Inspect ZIP and annotation rights. |
| **Random microstrip dual-band filter** — https://doi.org/10.17632/kxzgzxzw49.1 | CC-BY-4.0, Mendeley record [3] | **21,000** simulated variations; 32×32 binary topologies, paired two-port S-parameters, impedances and frequency points; images and MATLAB/Python access scripts. Complete file count not reported. [3] | **Tier 3:** RF forward/inverse modelling; CST simulation rather than measured hardware. Audit included scripts and labels. |
| **RFBench** — https://huggingface.co/datasets/Jerry1030/RFBench | CC-BY-4.0 data; MIT code, dataset card [4] | **10,000** simulated planar two-port layouts; geometry, images/grids and complex S-matrices at **201** frequencies. **9,000/1,000** train/test designs; physical file count not established. [4] [4] | **Tier 3:** layout-to-response and RF diagnosis. Single substrate; no measured devices or redistributed ADS projects. Verify all panel and annotation licenses. [4] |
| **TerayTech microstrip filters** — https://github.com/TerayTech/microstrip_filters | MIT project license, README and license link [5] | **Three** named measured `.s2p` files and **four** Gerber ZIPs; CSV and plots also shown. The directory has additional files, so these are not a total-repository count. [5] [6] | **Tier 3:** small measured board/filter validation set. Confirm project license covers measurements, Gerbers and metadata and inspect fabrication archives. |
| **PCB near-field EMI** — https://huggingface.co/datasets/vikilee9/pcb-near-field-emi | CC-BY-4.0, dataset card [7] | **10,400** CST-simulated samples from **13** configurations, **16** probes and **50** frequencies; Parquet train/test plus metadata. Total file count not established. [7] | **Tier 3:** near-field classification and frequency-held-out evaluation. Simulated ideal probes, not actual probe-array measurements; check underlying geometry and labels. [7] |
| **EMC shielding campaigns** — https://github.com/StanlayK/emc-shielding-data | CC-BY-4.0 data, MIT code; README and citation file [8] [39] | Chamber and GTEM measurement campaigns, including **six** two-layer PCB shield variants; CSV frequency traces, typically **100 sweeps**, and full S-parameters for specified campaigns. Total files not stated. [8] [8] | **Tier 3:** shielding, chamber and instrument reasoning. Pin a release; audit board design, metadata and documented acquisition quirks. |
| **EMI source imaging** — https://doi.org/10.5281/zenodo.15412144 | CC-BY-4.0, Zenodo record [9] | One **4.5 GB** `data.zip` for subwavelength EMI imaging; internal format and measurement count not established. [9] | **Tier 3:** near-field/EMI imaging candidate. Inspect archive before claiming PCB geometry, sample count or full rights clearance. |
| **Planar windings** — https://doi.org/10.5281/zenodo.21762502 | CC-BY-4.0, record rights [10] | Workbook and readme; **10,110** core, **1,124** out-of-distribution and **55** measured prototype entries, according to the record. [10] [10] | **Tier 3:** PCB winding geometry, inductance and physics. Not Touchstone or a general high-speed SI set; audit spreadsheet annotations. |

Simulation data can be valuable for scalable training, but the single-stack RFBench setting and idealized probes in the EMI set are concrete distribution-shift risks. Keep manufactured-board, chamber and on-wafer records in separate evaluation groups; never mix nominally related variants of a design across train and test. The near-field card itself warns that random splits inflate reported results relative to frequency-blocked testing. [4] [7]

## Thermal and Board-Level Physical Data

The principal gap is not simply “thermal data”: it is a **permissively licensed, paired PCB dataset** with IR measurements, design/layout, power conditions and, ideally, FEA. None of the following establishes that complete bundle under the requested clearance standard.

| Candidate | Declared terms and observed payload | Decision and use |
|---|---|---|
| **PCB temperature monitoring** — https://github.com/Lrrrence/PCB-temp-monitoring | Raw guided-wave measurements and IR-camera temperature logs for **three** boards; the four reported dataset counts are **2,696**, **75**, **332** and **2,002** samples. CSV outputs and timestamped `temp_log.txt` are described. No qualifying repository data license was established. [21] | **Quarantine.** Tier 3 monitoring lead only. The page describes temperature points, not proof of a paired distributable IR-image/layout/FEA dataset. Ask the authors for a payload-and-metadata license. |
| **PCB Thermal Simulator** — https://github.com/electgpl/PCB-Thermal-Simulator | MIT project; an example `.step` and `.csv` are listed, with PNG, table and NPY outputs described. [12] | **Conditional/adjacent.** Tier 3 tool-calling or synthetic generation, not an IR corpus. Check example-file rights and record the simulator version and assumptions. |
| **HotSpot chiplet floorplan thermal** — https://huggingface.co/datasets/clanoman/hotspot-chiplet-floorplan-thermal | CC-BY-4.0 project-generated data and metadata: **10,000** simulated examples, **50** families × **200** workloads; **20** Parquet shards plus metadata. HotSpot itself is not relicensed by the dataset. [11] [11] | **Conditional/adjacent.** Tier 3 thermal-surrogate pretraining, not a PCB or measured IR substitute. Split by structural family and validate transfer separately. |
| **Four-layer PCB electrothermal paper** — https://doi.org/10.1371/journal.pone.0310237 | A four-layer board, thermal imaging/model and a supplementary ZIP are described; a separate explicit rights grant covering the ZIP was not established. [30] [40] | **Quarantine.** The article’s license alone is insufficient to clear every supplementary asset. Obtain the ZIP’s own terms and inventory. |
| **Heated PCB calibration targets** — https://doi.org/10.25835/0pua6j2o | Board design and thermal-expansion data carry **CC-BY-NC-SA-4.0**. [25] | **Quarantine:** noncommercial and share-alike are outside the allowed list, regardless of technical fit. |

The thermal simulator and chiplet set are useful for generating or testing workflows, not evidence that real PCB hot spots are represented. A production acquisition plan should seek a directly licensed bundle with stackup, geometry, power map, operating conditions, calibrated IR arrays, FEA settings, alignment and uncertainty, and rights over both raw and derived labels.

## PCB Layout, Schematic Graphs and Circuit Benchmarks

The highest-value remaining Tier 2 need is a **rights-cleared corpus of actual board geometry plus connectivity and routing decisions**. Image-only schematic datasets can help perception or reconstruction but should not be represented as placement-and-routing demonstrations.

| Record | License evidence; verified content | Decision and potential utility |
|---|---|---|
| **PRISM synthetic PCB references** — https://doi.org/10.5281/zenodo.21101131 | CC-BY-4.0; one **551.8 kB** ZIP of reference synthetic PCB cases and paired board imagery. Internal case/file count not established. [13] | **Conditional:** Tier 2/3 PCB reconstruction and connectivity evaluation; small reference set, not a large routing corpus. Inspect case files and labels. |
| **CGHD handwritten circuit diagrams** — https://doi.org/10.5281/zenodo.17469897 | CC-BY-4.0; **3,269** annotated images and **248,020** boxes reported, plus annotation/segmentation ground truth. [14] | **Conditional/adjacent:** schematic perception and graph extraction, not board layouts or native routing traces. Verify annotation provenance and physical file inventory. |
| **AITEE circuit-image dataset** — https://github.com/CKnievel/aitee-dataset | Apache-2.0 repository; **831** circuit images, YOLO labels and **11** classes. [15] | **Conditional/adjacent:** Tier 2 schematic vision; not a PCB placement graph. Check individual image provenance and annotation license. |
| **ACLD asynchronous logic** — https://github.com/SJTU-YONGFU-RESEARCH-GRP/ACLD-Asynchronous-Circuit-Logic-Dataset | Dataset states CC-BY-4.0. **120** circuit logics; structure describes JSON, SPICE netlist and two testbenches per logic. [16] [16] | **Conditional:** Tier 3 logic/netlist and simulation workflows, not analog PCB placement. Audit literature-derived content and metadata before treating the four described files per design as a verified complete inventory. |
| **AICircuit** — https://github.com/avestimehrresearchgroup/aicircuit | MIT project and a multi-level analog/RF benchmark; repository lists several circuit categories. [17] [41] | **Conditional:** Tier 3 analog design. Verify downloadable payload, source designs, annotations, PDK rights and exact sample counts independently of the code badge. |
| **FALCON** — https://github.com/AsalMehradfar/FALCON | MIT project; claims a large simulated analog/mm-wave design collection. [18] | **Conditional:** Tier 3 layout-constrained analog workflows. The code license alone does not establish rights to all Cadence/PDK-derived assets, metadata or the claimed complete payload. |
| **SKY130 analog circuits** — https://huggingface.co/datasets/gcSniper2/analog-circuits-sky130 | Card declares Apache-2.0 and describes ngspice circuit data. [24] | **Quarantine pending review:** resolve exact file/example counts, sources, annotation rights and whether any upstream source is on the exclusion list. |
| **RFSchemBench permissive configuration** — https://huggingface.co/datasets/anonymous-submission042/RFSchemBench | Card reports **2,258** CC-BY-4.0 rows in a permissive configuration; the broader collection includes a noncommercial/share-alike source class. [23] | **Quarantine pending subset verification:** confirm separate downloadable files, per-row provenance and metadata rights; never ingest the mixed full configuration by default. |

For actual placement/routing training, PRISM and schematic-image records do not close the missing native-board corpus. Require native geometry and connectivity, trace/via representations, board-level grouping and a provenance manifest. Schematic examples may support an auxiliary parsing task, but cannot establish route quality, design-rule compliance or electrical performance.

## Quarantine and Access Controls

The following records must not be silently admitted or counted as new approved datasets. An excluded record can still be useful for independent context, but cannot satisfy the requested discovery target.

| Record | Reason for exclusion or hold |
|---|---|
| **EMVal** — https://huggingface.co/datasets/ArenaPhysica/EMVal | **CC-BY-NC-4.0** and stated restrictions; not eligible for commercial training. [19] |
| **TUHH SI/PI and EMC/EMI databases** — https://tet.tuhh.de/ | Repository-specific terms restrict commercial use and redistribution; general academic accessibility is not sufficient. Verify the actual download terms rather than assuming an open license. [36] [42] |
| **IEEE phaseless PCB near-field** — https://doi.org/10.21227/be5s-db89 | Listed as a **Standard Dataset**, not an established free open-access download; the platform distinguishes Standard and Open Access access. [26] [29] |
| **IEEE n78 microstrip simulations** — https://ieee-dataport.org/documents/electromagnetic-simulation-dataset-n78-microstrip-patch-antennas | Do not assume a license badge resolves access; the inspected IEEE record does not establish the required open-access classification. [43] [38] |
| **OmniLayout** — https://huggingface.co/datasets/OmniEDA/OmniLayout | The dataset card and availability/licensing evidence do not establish an accessible permissive payload. [20] |
| **punkfab PCB corpus** — https://github.com/punkfab/pcb-corpus | Mixed upstream licenses include disallowed terms. A separately isolated, source-audited permissive subset would need its own review. [27] |
| **Open Schematics v4** — https://huggingface.co/datasets/bshada/open-schematics-v4 | Excluded Open Schematics family; its own card also points to original source licenses. A wrapper license cannot clear all source projects. [33] |
| **KiCad netlist SFT** — https://huggingface.co/datasets/AbijahKaj/kicad-netlist-sft-dataset | Excluded identity/derivative; the source projects retain individual licenses. [28] |
| **PrimePCB** — https://github.com/evolvent-ai/PrimePCB | Explicitly excluded, even though its repository has a permissive-looking project license. [34] |
| **PCBSchemaGen benchmarks** — https://huggingface.co/datasets/Hzou9/PCBSchemaGen-Benchmarks | Explicitly excluded. [35] |
| **LOADBench** — https://doi.org/10.5281/zenodo.21759759 | Explicitly excluded; do not count copies or derivatives as new discoveries. [37] |
| **NIST parylene measurements** — https://doi.org/10.18434/mds2-2808 | `.s2p` and `.mat` are promising, but record-specific rights and third-party contributions were not established. NIST’s general statement distinguishes categories of data and rights. [31] [22] |
| **NIST Calnet** — https://data.nist.gov/od/id/mds2-3404 | Touchstone lead; hold until the specific record, accessible payload and rights have been verified. [44] [22] |
| **NIST reverberation chamber** — https://data.nist.gov/od/id/mds2-4091 | Relevant chamber S-parameters, but record-specific license and rights clearance remain unresolved. [32] [22] |

This is a screening table, not a finding that every held record is legally unusable. In particular, NIST explains that certain employee-created data are generally not subject to U.S. copyright and describes broader rights for some data, but that general policy does not identify the rights of every file in each candidate record. Resolve the individual record and contributors before using a public-domain designation. [22]

## Synthesis

**Prioritize by three dimensions: technical fit, rights confidence and evaluation value.** For Tier 3, OpenFLRC and TerayTech are attractive measured board-level starting points; RFBench and the 21,000-example filter set provide scale but are simulation-only; the shielding campaigns add a distinct measured EMC domain. For thermal work, the three-board monitoring lead is closest to PCB experiments but lacks a verified qualifying license, while the licensed chiplet dataset is explicitly out of domain. For Tier 2, the available leads are chiefly small synthetic or schematic-perception resources, not a cleared corpus of real placement and routing trajectories. [1] [5] [4] [21] [13]

**Recommended next actions:**

1. **Stage, do not train:** download and hash the strongest conditional records; unpack archives and count examples and files separately. Confirm all metadata, annotations and embedded designs are under an allowed license and check every upstream identity against the entire exclusion list.
2. **Secure the thermal gap:** request an explicit commercial-use and redistribution grant for the PCB measurements, layouts and labels, or commission a new paired IR/layout/power dataset with a permissive license from inception.
3. **Separate evidence domains:** evaluate measured and simulated data independently, split by board/design family and frequency where relevant, and keep all related variants together. Record solver, substrate, calibration, measurement uncertainty and data limitations.
4. **Release only after review:** preserve attribution and notices, verify the intended redistribution of source-derived materials and weights with counsel, and maintain a revocable manifest so a disputed source can be removed and affected models identified.

**Bottom line:** this is a defensible discovery and quarantine queue, not the requested 30-plus fully cleared datasets. Filling the shortfall requires further file-level verification and, particularly for real PCB thermal and routing data, new rights-cleared acquisitions. [8] [7]

## References

1. *OpenFLRC v1.0: Open-source SX1280 2.4 GHz FLRC Transceiver hardware design files, validation datasets, and benchmarks | Zenodo*. https://zenodo.org/records/21159006
2. *Dataset for the Comparison of Broadband Single-Sweep and Conventional Banded System On-Wafer S-Parameter Measurements up to 220 GHz | Zenodo*. https://zenodo.org/records/22658069
3. *Simulated Scattering Parameter Dataset for a Randomly Generated Non-Parameterized Microstrip Dual-Band Filter between 1 and 10 GHz. - Mendeley Data*. https://data.mendeley.com/datasets/kxzgzxzw49/1
4. *Jerry1030/RFBench · Datasets at Hugging Face*. https://huggingface.co/datasets/Jerry1030/RFBench
5. *GitHub - TerayTech/microstrip_filters: hardware design and measurements of a cople of RO4350B microstrip filters · GitHub*. https://github.com/TerayTech/microstrip_filters
6. *microstrip_filters/MEAS_RESULT at main · TerayTech/microstrip_filters · GitHub*. https://github.com/TerayTech/microstrip_filters/tree/main/MEAS_RESULT
7. *vikilee9/pcb-near-field-emi · Datasets at Hugging Face*. https://huggingface.co/datasets/vikilee9/pcb-near-field-emi
8. *GitHub - StanlayK/emc-shielding-data · GitHub*. https://github.com/StanlayK/emc-shielding-data
9. *Dataset for "Subwavelength imaging of electromagnetic interference sources with application to electrostatic discharges" | Zenodo*. https://zenodo.org/records/15412144
10. *Dataset of Multilayer Rectangle-shaped Planar Windings | Zenodo*. https://zenodo.org/records/21762502
11. *clanoman/hotspot-chiplet-floorplan-thermal · Datasets at Hugging Face*. https://huggingface.co/datasets/clanoman/hotspot-chiplet-floorplan-thermal
12. *GitHub - electgpl/PCB-Thermal-Simulator · GitHub*. https://github.com/electgpl/PCB-Thermal-Simulator
13. *PRISM reference synthetic PCB dataset for semi-automatic connectivity and schematic reconstruction | Zenodo*. https://zenodo.org/records/21101131
14. *A Public Ground-Truth Dataset for Handwritten Circuit Diagram Images | Zenodo*. https://zenodo.org/records/17469897
15. *GitHub - CKnievel/aitee-dataset · GitHub*. https://github.com/CKnievel/aitee-dataset
16. *GitHub - SJTU-YONGFU-RESEARCH-GRP/ACLD-Asynchronous-Circuit-Logic-Dataset: A comprehensive collection of asynchronous circuit logic designs, featuring 4 pipeline structures and 26 asynchronous design templates based on 6 data channel configurations. The dataset contains 120 asynchronous circuit logic designs, serving as a valuable resource for simulating and evaluating diverse asynchronous design methods. · GitHub*. https://github.com/SJTU-YONGFU-RESEARCH-GRP/ACLD-Asynchronous-Circuit-Logic-Dataset
17. *GitHub - AvestimehrResearchGroup/AICircuit: The implementation of AICircuit: A Multi-Level Dataset and Benchmark for AI-Driven Analog Integrated Circuit Design · GitHub*. https://github.com/avestimehrresearchgroup/aicircuit
18. *GitHub - AsalMehradfar/FALCON: The implementation of FALCON: An ML Framework for Fully Automated Layout-Constrained Analog Circuit Design (NeurIPS 2025) · GitHub*. https://github.com/AsalMehradfar/FALCON
19. *ArenaPhysica/EMVal · Datasets at Hugging Face*. https://huggingface.co/datasets/ArenaPhysica/EMVal
20. *OmniEDA/OmniLayout · Datasets at Hugging Face*. https://huggingface.co/datasets/OmniEDA/OmniLayout
21. *GitHub - Lrrrence/PCB-temp-monitoring: Temperature monitoring of PCB components using ultrasonic guided waves and machine learning. · GitHub*. https://github.com/Lrrrence/PCB-temp-monitoring
22. *Copyright, Fair Use, and Licensing Statements for SRD, Data, Software, and Technical Series Publications | NIST*. https://nist.gov/open/license
23. *anonymous-submission042/RFSchemBench · Datasets at Hugging Face*. https://huggingface.co/datasets/anonymous-submission042/RFSchemBench
24. *gcSniper2/analog-circuits-sky130 · Datasets at Hugging Face*. https://huggingface.co/datasets/gcSniper2/analog-circuits-sky130
25. *Thermal Expansion Data of Heated PCB Targets for IR Camera Calibration - Dataset - Forschungsdaten-Repositorium der LUH*. https://data.uni-hannover.de/dataset/pcb-calibration-target-expansion-data
26. *Phaseless Near-Field Data of an RF Front-End PCB | IEEE DataPort*. https://ieee-dataport.org/documents/phaseless-near-field-data-rf-front-end-pcb
27. *GitHub - punkfab/pcb-corpus: 235 real KiCad boards from open-source hardware repositories, prepared as a placement and routing benchmark · GitHub*. https://github.com/punkfab/pcb-corpus
28. *AbijahKaj/kicad-netlist-sft-dataset · Datasets at Hugging Face*. https://huggingface.co/datasets/AbijahKaj/kicad-netlist-sft-dataset
29. *What is the difference between a "Standard Dataset" and an "Open Access Dataset"? | IEEE DataPort*. https://ieee-dataport.org/faq/what-difference-between-standard-dataset-and-open-access-dataset
30. *A modeling method for thermal steady-state simulation of the four-layer printed circuit board | PLOS One*. https://journals.plos.org/plosone/article?id=10.1371%2Fjournal.pone.0310237
31. *PDR: S-parameters of Parylene C microwave microfluidic devices*. https://data.nist.gov/od/id/mds2-2808
32. *National Institute of Standards and Technology - NIST Reverberation Chamber S-Parameter Dataset for Deep Learning-Based Position Inference*. http://catalog.data.gov/dataset/nist-reverberation-chamber-s-parameter-dataset-for-deep-learning-based-position-inference
33. *bshada/open-schematics-v4 · Datasets at Hugging Face*. https://huggingface.co/datasets/bshada/open-schematics-v4
34. *GitHub - evolvent-ai/PrimePCB: A benchmark for evaluating AI agents on end-to-end PCB layout. · GitHub*. https://github.com/evolvent-ai/PrimePCB
35. *Hzou9/PCBSchemaGen-Benchmarks · Datasets at Hugging Face*. https://huggingface.co/datasets/Hzou9/PCBSchemaGen-Benchmarks
36. *License agreement for usage of the EMC/EMI-Database*. https://www.tet.tuhh.de/wordpress/wp-content/uploads/2026/11/EMC-EMI-Database-License-Agreement-26-11-11.pdf
37. *LOADBench: A Large Open Analog Dataset and Benchmark for Machine Learning in IC Design – Dataset | Zenodo*. https://zenodo.org/records/21759759
38. *Getting Started | IEEE DataPort*. https://ieee-dataport.org/getting-started
39. *emc-shielding-data/CITATION.cff at main · StanlayK/emc-shielding-data · GitHub*. https://github.com/StanlayK/emc-shielding-data/blob/main/CITATION.cff
40. *A modeling method for thermal steady-state simulation of the four-layer printed circuit board - PMC*. https://pmc.ncbi.nlm.nih.gov/articles/PMC11410250
41. *AICircuit/Dataset at main · AvestimehrResearchGroup/AICircuit · GitHub*. https://github.com/avestimehrresearchgroup/aicircuit/tree/main/Dataset
42. *SI/PI-Database - Institut für Theoretische Elektrotechnik*. https://www.tet.tuhh.de/si-pi-database
43. *Electromagnetic Simulation Dataset for n78 Microstrip Patch Antennas | IEEE DataPort*. https://ieee-dataport.org/documents/electromagnetic-simulation-dataset-n78-microstrip-patch-antennas
44. *National Institute of Standards and Technology - Test scattering parameter calibration data for on-wafer measurements from 10 MHz to 110 GHz - Calnet*. https://catalog.data.gov/dataset/test-scattering-parameter-calibration-data-for-on-wafer-measurements-from-10-mhz-to-110-gh?from_hint=eyJrZXl3b3JkIjoiT24tV2FmZXIifQ%3D%3D
