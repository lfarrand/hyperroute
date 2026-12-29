# Electrical Engineering Sources for Commercial AI Training

## Executive Summary

- **The 30-source target is not met.** The strongest permissively licensed textbook candidates and several NASA records are identified below, but the available evidence does not establish **30 independently cleared complete artifacts** under the requested employee-authorship and third-party-rights filter. Do not treat the held leads as an approved corpus.
- **Start with six CC BY 4.0 instructional works.** They cover electrical fundamentals, analog design, instrumentation, digital circuits, and laboratory exercises. Ingest only the licensed book material; check separately marked figures, media, code, and ancillary files. [27] [28] [29] [30] [31] [32]
- **NASA workmanship is a strong federal candidate.** NASA-STD-8739.6B has an official archive record identifying it as a U.S. Government work. Preserve its revision and exclude separately copyrighted standards and other third-party content. [5] [6]
- **Public release is not copyright clearance.** Distribution Statement A permits public release and unlimited distribution; it does not, by itself, establish that every contributor was a federal employee or that embedded material is public domain. [3] [4]
- **Thermal and derating guides need segmentation.** NASA’s passive thermal guide acknowledges material collected from varied, sometimes uncited sources; the EEE-INST-002 addendum identifies a contractor originator. Hold the complete files pending rights review. [12] [13]
- **NIST is promising for quantitative SI and EMC.** The official technical-note series contains transmission-line, material-loss, crosstalk, calibration, and uncertainty work, but the NIST policy distinguishes federal-employee material from potentially copyrighted outside contributions. [4] [17] [18]
- **FCC KDB material is useful but not a standards substitute.** Module guidance supports layout and integration questions, while referenced ANSI standards and copied third-party content require separate treatment. KDB guidance should not be represented as the underlying regulation. [21] [20] [42]
- **Commercial model-weight distribution is not automatically resolved by an access label.** Retain provenance and CC BY attribution; assess whether redistributed outputs contain licensed material and obtain legal review for the deployment jurisdiction and intended use. [38] [37]

## Licensing Gate and Dataset Controls

**Use a two-stage decision: identify the license for the exact artifact, then clear its components.** A U.S. Government work is one prepared by a federal officer or employee as part of official duties; 17 U.S.C. § 105 generally makes copyright protection unavailable for that work in the United States. Government funding, a federal website, NASA-center affiliation, or a distribution marking alone does not prove that definition. The government may also receive copyrights by assignment. NIST expressly warns that contractor and other third-party material in its publications can be copyrighted. [1] [2] [4]

For **CC BY 4.0**, commercial copying and adaptation are permitted subject to its conditions, including attribution and indication of changes. Record the title, author, source URL, license URL, revision, acquisition date, and applicable exceptions. A separate grant is needed for material the licensor did not have the right to license. [38] [37]

| Intake state | Evidence needed | Permitted operational action |
|---|---|---|
| **License identified** | Exact artifact is marked CC BY 4.0, or a specific federal work has a supported § 105 basis | Review components; ingest cleared portions with provenance |
| **Hold** | Public access or agency imprint, but authorship, incorporated content, version, or a conflicting license remains unresolved | Keep out of training, distributed retrieval corpora, and releases pending review |
| **Reject for this filter** | NC, SA, copyleft, proprietary terms, or an express conflicting restriction | Do not ingest under the requested policy |

Do not remove a mere bibliography or a factual reference solely because it names a commercial standard. **Do** isolate actual reproduced text, tables, figures, standards, software, photographs, and vendor material whose reuse rights are not established. A named contractor is a provenance flag, not proof that a copyright claim exists; seek the contract’s rights allocation or remove the contributor’s identifiable material. Statement A is a release control, not the copyright analysis. [3] [4]

**Tier 1** below means versioned retrieval with source citations. **Tier 3** means constructing bounded multistep exercises, calculations, or tool calls and checking results against the source and, where appropriate, an independent simulation. Neither category makes an unlicensed source eligible. Model weights should not be described as categorically free of license obligations: whether a particular distribution reproduces protected material or triggers other obligations is fact-specific.

## NASA Engineering Standards and Guides

**The best-supported NASA intake is the specific government-work record, not every file hosted by NASA.** The following are distinct artifacts or collections; the legal state applies to the identified artifact, not to documents it references.

| Source and official URL | Legal basis and required screening | Engineering role |
|---|---|---|
| **NASA-STD-8739.6B, Implementation Requirements for NASA Approved Workmanship Standards** — https://ntrs.nasa.gov/api/citations/20210010458/downloads/NASA-STD-8739.6B-signed.pdf | NTRS identifies the record as **Work of the U.S. Government / public use permitted**; § 105 is the federal-work basis. Check for independently copyrighted inserts and do not ingest incorporated IPC/ANSI/SAE standards. Registry: https://standards.nasa.gov/standard/NASA/NASA-STD-87396 | **Tier 1:** workmanship, inspection, training and certification requirements; **Tier 3:** trace requirements to process and inspection decisions. [5] [6] |
| **Thermal Verification Testing of Commercial Printed-Circuit Boards for Spaceflight** — https://ntrs.nasa.gov/citations/19920002003 | NTRS government-work/public-use record and NASA author affiliation are favorable evidence. **Hold the full file until** contributor status and third-party figures are checked. | **Tier 3:** derive a board thermal-verification plan, compare test conditions and failure criteria. [7] |
| **Investigation of Solder Cracking Problems on Printed Circuit Boards** — https://ntrs.nasa.gov/citations/19670027454 | NTRS government-work/public-use record. Check the report’s contributor and reproduced-image provenance before ingestion. | **Tier 3:** trace thermal expansion, board constraints, solder cracking, and corrective action; historical evidence, not a current manufacturing standard. [8] |
| **X-57 Maxwell electromagnetic-interference report** — https://ntrs.nasa.gov/citations/20240005040 | NASA archive metadata and NASA-center author affiliations support a government-work review; inspect the full artifact for outside contributions. | **Tier 1/3:** avionics EMI case retrieval and cause–mitigation–verification chains. [9] |
| **Partial-discharge measurements on aged magnet wire** — https://ntrs.nasa.gov/citations/20240000618 | NTRS identifies a technical memorandum, NASA-center authors, and government-work/public-use status. Screen figures and contributor provenance. | **Tier 3:** insulation aging, partial-discharge inception, temperature, and electric-machine reliability. [10] [10] |
| **NASA-STD-8739.11 Tutorial Overview** — https://ntrs.nasa.gov/citations/20250008275 | Government-work/public-use presentation record; review any non-federal content. **This is a tutorial, not the standard itself.** | **Tier 1:** find parts-selection and derating topics; do not use it as a substitute for the controlling standard. [11] |

Three valuable **held** NASA leads illustrate why full-file approval matters:

1. **Passive Thermal Control Engineering Guidebook v5.1:** https://ntrs.nasa.gov/api/citations/20220006584/downloads/NASAPassiveThermalGuidebookv5%201Public.pdf. NTRS identifies a U.S. Government work, but the guide describes gathering information from unofficial and published sources, including material without citations. Its thermal modeling, hardware selection, and testing content is useful for both tiers only after component-level clearance. [12] [12]
2. **EEE-INST-002, including the 2008 addendum:** https://nepp.nasa.gov/DocUploads/FFB52B88-36AE-4378-A05B2C084B5EE2CC/EEE-INST-002_add1.pdf. It is valuable for part selection, screening, qualification, and derating, but the addendum identifies a QSS Group originator. Contractor involvement does not prove a retained copyright, yet the available evidence does not clear the combined file under the employee-only filter. [43] [13]
3. **NASA-HDBK-4002B, Mitigating In-Space Charging Effects:** https://standards.nasa.gov/sites/default/files/standards/NASA/B/0/2022-06-07-NASA-HDBK-4002B-Approved.pdf. Public release and unlimited distribution are confirmed, but full authorship and third-party content rights are not. Hold pending review; its charging and circuit-coupling models could otherwise support Tier 3 analysis. [44] [14] [14]

NASA’s archive metadata is useful evidence, not a warranty that every embedded photograph, diagram, or contractor contribution is cleared. Preserve historical dates and avoid presenting older analyses as current design requirements.

## Defense Reliability, EMI and Thermal References

**No complete DoD handbook is cleared here solely on its distribution marking.** The official ASSIST search is https://quicksearch.dla.mil/qsText.aspx. Use it to resolve the exact revision and obtain its official image; do not silently substitute a mirror, an industry-marked copy, or a draft.

| Handbook lead | Engineering value | Intake disposition |
|---|---|---|
| **MIL-HDBK-217F**, reliability prediction | Failure-rate models and reliability calculations | **Hold:** verify the exact official revision, authorship, and any third-party material. Statement A alone does not settle copyright. |
| **MIL-HDBK-338B**, Electronic Reliability Design Handbook | Reliability design and prediction | **Hold:** the handbook indicates industry assistance. Obtain contributor-rights evidence; do not infer a copyright claim merely from assistance. [15] |
| **MIL-HDBK-419A**, grounding, bonding and shielding | Grounding architecture and EMI control | **Hold:** confirm exact official image and copyright provenance. |
| **MIL-HDBK-1857**, grounding and bonding | Installation and grounding practices | **Hold:** verify the exact edition and government/third-party authorship. |
| **MIL-HDBK-240-6**, EMI and ordnance | Electromagnetic environmental effects and hazards | **Hold:** its cover states Distribution A, but that is not an employee-authorship finding. [16] |
| **MIL-HDBK-251** and **MIL-HDBK-241B** | Electronics thermal design; EMI reduction in power supplies | **Hold:** obtain and check official DLA artifacts and their rights before intake. [45] [46] |

For a cleared handbook, **Tier 1** can retrieve a revision-specific equation or procedure; **Tier 3** can apply the formula to a stated circuit, temperature, environment, and component population. Prediction methods have assumptions and age limitations: a handbook estimate should not be equated with demonstrated field reliability. The available evidence does not establish an exact cleared DLA artifact for each lead, so these are **not counted as approved sources**.

## NIST, FCC and Federal RF Metrology

**NIST technical publications are a high-value source of quantitative training material, subject to per-publication provenance.** Their engineering value is more specific than a generic RF textbook: material parameters can feed transmission-line models, and calibration and uncertainty methods can validate simulation or measurement outputs. NIST’s own policy makes employee authorship and outside content material to the legal decision. [4]

| Official artifact or collection | Evidence and disposition | Training use |
|---|---|---|
| **NIST Technical Note 2109:** https://doi.org/10.6028/NIST.TN.2109 | Official NIST technical note; assess author employment and third-party content against the NIST policy before full-file release. | **Tier 3:** waveguide calibration, dimensional effects, and measurement uncertainty. [19] [19] |
| **NIST TN 1520, Dielectric and Conductor-Loss Characterization and Measurements on Electronic Packaging Materials** | NIST technical-note record; **hold** pending contributor and figure review. An exact verified artifact URL is not established here. | **Tier 3:** substrate dielectric and conductor loss, packaging materials, and measurement interpretation. [17] |
| **NIST TN 1512, Dielectric and Magnetic Properties of Printed Wiring Boards and Other Substrate Materials** | Official publication evidence; **hold** pending exact-file and contributor review. | **Tier 1/3:** material-property selection and measurement limitations. [47] |
| **NIST TN 1377, radiated emissions and immunity of microstrip transmission lines** | Official technical-note evidence; **hold** pending exact-file and contributor review. | **Tier 3:** connect microstrip geometry, radiated coupling, chamber measurement, and model comparison. [48] [49] |
| **NISTIR 5015, Crosstalk Between Microstrip Transmission Lines** | NIST Electromagnetic Fields Division authors are identified; **hold** pending author-status and embedded-content checks. | **Tier 3:** coupled-line crosstalk theory versus measurement. [18] [50] |

Do not automatically ingest an **IEEE journal reprint** just because its authors are affiliated with NIST. Check the rights statement for the exact version; IEEE states that its standards are copyrighted. [39]

### FCC module and exposure guidance: held pending rights review

These are official, individually identifiable guides. Their technical utility is clear, but the available evidence does not conclusively establish the authorship and reuse rights of every component. Keep them out of the approved corpus until reviewed.

| FCC artifact | Official URL | Role and caveat |
|---|---|---|
| **996369 D01 Module Certification Guide v04r02** | https://apps.fcc.gov/kdb/GetAttachment.html?id=PobVU%2B%2FX6V85SizKqImfeA%3D%3D&desc=996369%20D01%20Module%20Certification%20Guide%20v04r02&tracking_number=44637 | **Tier 1:** module certification guidance. References ANSI C63.10; do not ingest that standard through the reference. [20] [20] |
| **996369 D02 Module Q&A v02r02** | https://apps.fcc.gov/kdb/GetAttachment.html?id=NsneyWS9ztB2YSJ47YL%2BHQ%3D%3D&desc=996369%20D02%20Module%20Q%20A%20v02r02&tracking_number=44637 | **Tier 3:** trace geometry, shielding, antenna integration, crosstalk, and verification questions. [21] |
| **996369 D03 OEM Manual v01r01** | https://apps.fcc.gov/kdb/GetAttachment.html?id=1SjvWefMMUr61bRufmPyxw%3D%3D&desc=996369%20D03%20OEM%20Manual%20v01r01&tracking_number=44637 | **Tier 1:** OEM installation instructions and conditions. [22] |
| **996369 D04 Module Integration Guide v02** | https://apps.fcc.gov/kdb/GetAttachment.html?id=bNCiEdkFEKnHsZF9GHCNdg%3D%3D&desc=996369%20D04%20Module%20Integration%20Guide%20V02&tracking_number=44637 | **Tier 1/3:** host integration and EMC test planning; distinguish guidance from rules and separately licensed standards. [23] |
| **996369 D05 Split Module v01** | https://apps.fcc.gov/kdb/GetAttachment.html?id=hI68oV%2FetQ%2F1jT6KiK%2F%2FGA%3D%3D&desc=996369%20D05%20Split%20Module%20v01&tracking_number=44637 | **Hold:** the artifact is marked **Public Draft Review**; do not present it as finalized guidance. [24] |
| **447498 D04 Interim General RF Exposure Guidance v01** | https://apps.fcc.gov/kdb/GetAttachment.html?desc=447498%20D04%20Interim%20%20General%20RF%20Exposure%20Guidance%20v01&id=Z0Stk%2FPOk2hqHgYJNt%2FRlQ%3D%3D&tracking_number=20676 | **Tier 1/3:** exposure assessment and illustrative calculations, after rights review. The FCC’s published transition guidance requires a single applicable guidance path rather than mixing portions. [26] |

**Additional hold:** FCC KDB **558074 D01** states that much of its measurement guidance derives from ANSI C63.10; do not ingest the affected material without a rights and segmentation decision. [25] NTIA propagation and coexistence reports are also promising RF leads, but the available evidence does not establish exact artifact-level employee authorship and third-party rights. No FAA or DOE artifact has been cleared in this research; a national-laboratory or contractor affiliation must not be treated as equivalent to federal employee authorship.

## Permissively Licensed Instruction and Problem Sets

**These six works have publisher or repository evidence for CC BY 4.0.** The license applies to the material the rights holder licenses, not automatically to every external resource. Each is suitable for commercial use of its cleared text with attribution; inspect marked exceptions before ingestion.

| Work and exact official URL | License and component caveat | Engineering coverage and role |
|---|---|---|
| **Applied Electrical Engineering Fundamentals**, David J. McLaughlin — https://openbooks.library.umass.edu/funee/ | **CC BY 4.0**, except where otherwise noted. Preserve attribution; inspect individually marked media and exceptions. | Introductory circuits and applications, pencil-and-paper problems and labs. **Tier 1/3:** foundational calculations and lab reasoning. [27] [27] |
| **Structured Electronics Design: A Conceptual Approach to Amplifier Design, 3rd ed.**, Anton J. M. Montagne — https://books.open.tudelft.nl/home/catalog/book/162 | Publisher identifies **CC BY 4.0**. Review separately distributed scripts, figures, and companion assets. | Analog amplifier design and a structured design process. **Tier 3:** translate specifications into circuits and check transfer-function or feedback assumptions. [28] |
| **Electronics and Instrumentation for Non-Electrical Engineers**, Margreet Docter and collaborators — https://books.open.tudelft.nl/home/catalog/book/278 | Publisher identifies **CC BY 4.0**. Check embedded third-party material and interactive components separately. | Electronics, instruments, examples, and exercises. **Tier 1/3:** measurement-chain and circuit reasoning. [29] |
| **Laboratory Manual for Engineering Electronics** — https://oer.galileo.usg.edu/engineering-textbooks/2 | Repository identifies **CC BY 4.0** for the manual. Do not assume linked videos, component datasheets, or other files have the same grant. | Electronics laboratories, measurements, simulation, and active-device circuits. **Tier 3:** prelab calculations compared with measured or simulated results. [30] [30] |
| **Circuits I Lab Manual and Ancillary Materials** — https://oer.galileo.usg.edu/engineering-textbooks/4 | Repository identifies **CC BY 4.0**. Verify the license of each app, code file, worksheet, and separately linked resource before intake. | Circuit-analysis labs and ancillary learning materials. **Tier 3:** formulate circuit problems and compare analytical and experimental results. [31] [51] |
| **Digital Circuit Projects**, Charles W. Kann — https://cupola.gettysburg.edu/oer/1 | Gettysburg repository identifies **CC BY 4.0**. Check separately credited illustrations and downloads. | Integrated-circuit projects and digital-circuit learning. **Tier 3:** design and verify small digital functions. [32] |

**Version-specific warning:** OpenStax *University Physics Volume 2* has conflicting evidence across artifacts: an older PDF identifies CC BY 4.0, while a 2026 version is CC BY-NC-SA and a current preface states an LLM-training restriction. A valid earlier CC grant is generally irrevocable, but the exact artifact, scope of that grant, and application of the later notice need legal resolution. **Hold rather than infer either that all editions are reusable or that an earlier valid grant necessarily disappeared.** [33] [34] [35] [36]

## Explicit Quarantine and Synthesis

### Quarantine list

Exclude these from the requested permissive corpus unless a **specific, separately licensed version** independently satisfies the filter:

- **MIT OpenCourseWare:** CC BY-NC-SA; its stated AI-use policy does not permit the requested commercial use. [52] [53]
- **Fiore circuit books and Steer microwave/RF LibreTexts editions** carrying noncommercial or share-alike restrictions. Check the exact edition rather than assuming all books on a platform share one license. [54] [55]
- **All About Circuits / Kuphaldt Design Science License editions**, **Wikipedia and Wikibooks CC BY-SA**, and other copyleft or share-alike works, because they are outside the user’s license allowlist. A distinct work or later edition explicitly offered under CC BY 4.0 must be assessed on its own terms; do not generalize a license from one Kuphaldt file to another. [56]
- **IPC-2221, IPC-2152, IEC 62368, CISPR 32, and IEEE standards:** commercial or copyrighted standards are not made public domain by a government document’s citation or incorporation by reference. [39] [40]
- **NASA, DOE, or DTIC contractor-authored material and IEEE-copyrighted reprints** unless the exact artifact and contributions are shown to meet the requested public-domain or permissive-license test. A repository label or unrestricted distribution does not settle those rights. [4]
- **NEC v4.2:** LLNL offers a paid individual end-user license; free access for federal-government users is not an open commercial license. [41]
- The specifically excluded repositories, checklists, vendor notes, and Round 1/2 repositories remain excluded. **Novelty relative to those earlier rounds has not been independently established for every lead above**; deduplicate against the actual prior-round inventory before intake.

### Recommended build order

1. **Rights:** start with the six CC BY 4.0 books and the NASA workmanship record, after screening exact files and third-party components. Store license evidence and attribution with each chunk.
2. **Coverage:** add NASA PCB, EMI, and insulation records and NIST metrology only after the indicated provenance checks. These give stronger reliability and SI/EMC reasoning coverage than the introductory texts alone; the DoD, FAA, DOE, and FCC gaps remain open.
3. **Verification:** generate problems with explicit units, assumptions, source revision, and expected intermediate values. Use independent circuit or numerical tools for Tier 3 checking, and label historical or draft source material accordingly.
4. **Release:** maintain a separate hold queue for mixed-rights material and a versioned exclusion list. Review model-output reproduction, attribution, foreign rights, and redistributed weights with counsel before commercial release.

**Bottom line:** this is a defensible starting shortlist, not the requested 30-plus cleared-source inventory or a legal guarantee. The most productive next work is exact-artifact authorship and component clearance for NIST, NASA, and official DLA records—not relaxing the filter to count public accessibility as a license.

## References

1. *17 U.S.C. § 105: Subject matter of copyright: United States Government works*. https://uscode.house.gov/us/usc/t17/s105
2. *17 U.S.C. § 101: Definitions - uscode.house.gov*. https://uscode.house.gov/us/usc/119-118/t17/s101
3. *DoD CUI Program > Distribution Statements*. https://www.dodcui.mil/Distribution-Statements
4. *Copyright, Fair Use, and Licensing Statements for SRD, Data, Software, and Technical Series Publications | NIST*. https://www.nist.gov/open/copyright-fair-use-and-licensing-statements-srd-data-software-and-technical-series-publications
5. *Implementation Requirements for Nasa Approved Workmanship Standards - NASA Technical Reports Server (NTRS)*. https://ntrs.nasa.gov/citations/20210010458
6. *Implementation Requirements for NASA Workmanship Standards | Standards*. https://standards.nasa.gov/standard/NASA/NASA-STD-87396
7. *Thermal verification testing of commercial printed-circuit boards for spaceflight - NASA Technical Reports Server (NTRS)*. https://ntrs.nasa.gov/citations/19920002003
8. *Investigation of Solder Cracking Problems on Printed Circuit Boards - NASA Technical Reports Server (NTRS)*. https://ntrs.nasa.gov/citations/19670027454
9. *X-57 Maxwell High Lift Motor Controller Electromagnetic Interference Test Results - NASA Technical Reports Server (NTRS)*. https://ntrs.nasa.gov/citations/20240005040
10. *Preliminary Measurements of Partial Discharge Inception Voltage Degradation with Constant Temperature Aging of Magnet Wire Twisted Pairs for Electric Aircraft Motors - NASA Technical Reports Server (NTRS)*. https://ntrs.nasa.gov/citations/20240000618
11. *NASA-STD-8739.11 Tutorial Overview - NASA Technical Reports Server (NTRS)*. https://ntrs.nasa.gov/citations/20250008275
12. *NASA Passive Thermal Control Engineering Guidebook v5.1_Public.pdf*. https://ntrs.nasa.gov/api/citations/20220006584/downloads/NASAPassiveThermalGuidebookv5%201Public.pdf
13. *EEE-INST-002: Instructions for EEE Parts Selection, Screening, Qualification, and Derating*. https://nepp.nasa.gov/DocUploads/FFB52B88-36AE-4378-A05B2C084B5EE2CC/EEE-INST-002_add1.pdf
14. *NASA Technical Handbook — Mitigating In-Space Charging Effects (NASA-HDBK-4002B)*. https://standards.nasa.gov/sites/default/files/standards/NASA/B/0/2022-06-07-NASA-HDBK-4002B-Approved.pdf
15. *ELECTRONIC RELIABILITY DESIGN HANDBOOK*. https://quicksearch.dla.mil/Transient/6A3B0B5B974A4074BB14C389F395D0BC.pdf
16. *ELECTROMAGNETIC ENVIRONMENTAL EFFECTS TO ORDNANCE GUIDE*. https://quicksearch.dla.mil/Transient/C69759DC8B2C4D44945E44495D8606D2.pdf
17. *Dielectric and Conductor-Loss Characterization and Measurements on Electronic Packaging Materials*. https://tsapps.nist.gov/publication/get_pdf.cfm?pub_id=20484
18. *Crosstalk between microstrip transmission lines - NIST*. https://nvlpubs.nist.gov/nistpubs/Legacy/IR/nistir5015.pdf
19. *Physical Models and Dimensional Traceability of WR15 Rectangular Waveguide Standards for Determining Systematic Uncertainties of Calibrated Scattering-Parameters*. https://nvlpubs.nist.gov/nistpubs/TechnicalNotes/NIST.TN.2109.pdf
20. *Before the*. https://apps.fcc.gov/kdb/GetAttachment.html?id=PobVU%2B%2FX6V85SizKqImfeA%3D%3D&desc=996369%20D01%20Module%20Certification%20Guide%20v04r02&tracking_number=44637
21. *996369 D02 Module Q&A v02r02 — FCC Office of Engineering and Technology Laboratory Division, November 15, 2024*. https://apps.fcc.gov/kdb/GetAttachment.html?id=NsneyWS9ztB2YSJ47YL%2BHQ%3D%3D&desc=996369%20D02%20Module%20Q%20A%20v02r02&tracking_number=44637
22. *Before the*. https://apps.fcc.gov/kdb/GetAttachment.html?id=1SjvWefMMUr61bRufmPyxw%3D%3D&desc=996369%20D03%20OEM%20Manual%20v01r01&tracking_number=44637
23. *Before the*. https://apps.fcc.gov/kdb/GetAttachment.html?id=bNCiEdkFEKnHsZF9GHCNdg%3D%3D&desc=996369%20D04%20Module%20Integration%20Guide%20V02&tracking_number=44637
24. *Federal Communications Commission Office of Engineering and Technology Laboratory Division Public Draft Review Split Modules Certification October 25, 2022 I.*. https://apps.fcc.gov/kdb/GetAttachment.html?id=hI68oV%2FetQ%2F1jT6KiK%2F%2FGA%3D%3D&desc=996369%20D05%20Split%20Module%20v01&tracking_number=44637
25. *Before the*. https://apps.fcc.gov/kdb/GetAttachment.html?desc=558074%20D01%2015.247%20Meas%20Guidance%20v05r02&id=tylb5MMggvhIlVMK75RrRQ%3D%3D&tracking_number=21124
26. *447498 Mobile and Portable Device, RF Exposure, Equipment Authorization Procedures, 1.1307, 2.1091, 2.1093*. https://apps.fcc.gov/oetcf/kdb/forms/FTSSearchResultPage.cfm?id=20676&switch=P
27. *Applied Electrical Engineering Fundamentals – Simple Book Publishing*. https://openbooks.library.umass.edu/funee/
28. *Structured Electronics Design: A Conceptual Approach to Amplifier Design, 3rd ed. | TU Delft OPEN Books*. https://books.open.tudelft.nl/home/catalog/book/162
29. *Electronics and Instrumentation for Non-Electrical Engineers | TU Delft OPEN Books*. https://books.open.tudelft.nl/home/catalog/book/278
30. *"Laboratory Manual for Engineering Electronics" by Sandip Das, Walter Thain et al.*. https://oer.galileo.usg.edu/engineering-textbooks/2
31. *"Circuits I Lab Manual and Ancillary Materials" by Sandip Das, Craig Chin et al.*. https://oer.galileo.usg.edu/engineering-textbooks/4
32. *"Digital Circuit Projects: An Overview of Digital Circuits Through Impl" by Charles W. Kann*. https://cupola.gettysburg.edu/oer/1
33. *University Physics Volume 2*. https://assets.openstax.org/oscms-prodcms/media/documents/UniversityPhysicsVolume2-WEB.pdf
34. *University Physics Volume 2*. https://assets.openstax.org/oscms-prodcms/media/documents/university-physics-volume-2_-_WEB.pdf
35. *Preface - University Physics Volume 2 | OpenStax*. https://openstax.org/books/university-physics-volume-2/pages/preface
36. *Frequently Asked Questions - CC Public Wiki*. http://wiki.creativecommons.org/FAQ
37. *Deed - Attribution 4.0 International - Creative Commons*. https://creativecommons.org/licenses/by/4.0?atype=html
38. *Legal Code - Attribution 4.0 International - Creative Commons*. https://creativecommons.org/licenses/by/4.0/legalcode
39. *IEEE SA - Document Notices & Disclaimers*. https://saforms.ieee.org/ipr/disclaimers
40. *Copyright - IEC Webstore*. https://webstore.iec.ch/en/copyright
41. *NEC, v4.2 - LLNL - Lawrence Livermore National Laboratory*. https://softwarelicensing.llnl.gov/product/nec-v42
42. *OET Major Guidance Draft Publications*. https://apps.fcc.gov/oetcf/kdb/reports/GuidedPublicationList.cfm
43. *EEE-INST-002 - NASA*. https://nepp.nasa.gov/pages/EEE-INST-002.cfm
44. *Mitigating In-Space Charging Effects-A Guideline | Standards*. https://standards.nasa.gov/standard/nasa/nasa-hdbk-4002
45. *dygeed1.tmp*. https://reliabilityanalytics.com/reliability_engineering_library/MIL-HDBK-251_Reliability_Design_Thermal_Applications_19_Jan_1978/MIL-HDBK-251_Reliability_Design_Thermal_Applications_19_Jan_1978_pp_8.pdf
46. *MIL-HDBK-0200-0299 2/5*. https://everyspec.com/MIL-HDBK/MIL-HDBK-0200-0299?page=2
47. *Dielectric and Magnetic Properties of Printed Wiring Boards and Other Substrate Materials | NIST*. https://www.nist.gov/publications/dielectric-and-magnetic-properties-printed-wiring-boards-and-other-substrate-materials
48. *nvlpubs.nist.gov*. https://nvlpubs.nist.gov/nistpubs/Legacy/TN/nbstechnicalnote1377.pdf
49. *Radiated EMCssions and Immunity of Microstrip Transmission Lines: Theory and Measurements | NIST*. https://www.nist.gov/publications/radiated-emcssions-and-immunity-microstrip-transmission-lines-theory-and-measurements
50. *Crosstalk between Microstrip Transmission Lines | NIST*. https://www.nist.gov/publications/crosstalk-between-microstrip-transmission-lines
51. *Circuits I: Circuit Analysis App, Lab Manual, and Ancillary Materials | OpenALG*. https://alg.manifoldapp.org/projects/circuits-i-lab-manual-ancillary-app
52. *Privacy and Terms of Use | MIT OpenCourseWare | Free Online Course Materials*. https://ocw.mit.edu/terms
53. *Privacy and Terms of Use | MIT OpenCourseWare | Free Online Course Materials*. https://ocw.mit.edu/pages/privacy-and-terms-of-use
54. *Microwave and RF Design: Radio Systems - Open Textbook Library*. https://open.umn.edu/opentextbooks/textbooks/microwave-and-rf-design-radio-systems
55. *Fundamentals of Microwave and RF Design*. https://storage.downloads.libretexts.org/pdf/eng-41233/Full.pdf
56. *Electrical & Computer Engineering – OER Discipline Resource Guide: Concordia University Library – 2nd edition*. https://opentextbooks.concordia.ca/oerbydiscipline2/chapter/electrical-computer-engineering
