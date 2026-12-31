# Three planning horizons, 31 December 2026

Eight audits contributed 107 proposals to [the plan](../../PLAN.md#4-the-items).
The first 980 items retain their scope and status. The 40 additions are open.
Time ranges describe the intended scale of the work. They imply no release date.

| Input | Astra 6.3 Extra High | Gemini Carbon High | Proposals | Destination |
|---|---|---|---:|---|
| Short term, design reviews | S1–S14 | C1–C16 | 30 | DJ–DL |
| Short term, research reviews | PS1–PS13 | PG1–PG12 | 25 | DJ–DL |
| Medium term, research reviews | PM1–PM12 | PMC1–PMC12 | 24 | DM–DO |
| Longer term, research reviews | PL1–PL14 | PLC1–PLC14 | 28 | DP–DR |

## How the proposals were combined

We checked the eight proposal lists against their briefs. A title screen covered
104,860 proposal-to-plan pairs and 5,671 pairs within the new set. We used the
briefs’ nearest items, failure cases and acceptance tests to decide what to
combine. Each input ID below has one primary destination. A shared test or
data source alone does not create a dependency.

- **DJ–DL.** Items 125, 627 and 847 already score placement or capacity.
  Item 981 adds witnesses for a fixed pin order and tests locks across pinouts.
  Item 982 addresses connected paths, separate from the open nets in 852.
  Item 989 checks the final panel and physical strips beyond item 827’s
  cost preview. Items 680, 682, 972, 973 and 975 design or optimize production tools.
  Item 990 holds the physical tool fixed. Items 991–993 model measurement
  errors and bounded repairs separately from instrument control (965) and
  the diagnostic cartridge (976). The review card consumes diffs, leaving
  semantic merge to 964.
- **DM–DO.** Section 5 still excludes parameter sweeps in place of new search,
  bounded shove, free-angle open repair and time-based solver dispatch.
  Items 997–998 preserve item 207 and leave item 30’s search costs alone.
  Item 999 fits local field results under 563 and 933. It adds no proprietary
  neural solver, restricted dataset or second general-purpose solver.
  Item 1007 extends the failure analysis in 672 and 971. Item 1008 groups
  defensive emissions, mesh monitoring, measured integrity and selective
  disclosure around the same approved build and item 962 evidence.
- **DP–DR.** Item 1009 changes topology beyond the parameter sweeps of 933
  and passive structures of 970. Items 1011–1013 extend package interfaces
  in 977. The detachable dielectric link differs from the optical link in 978.
  Open-PDK inputs stop at characterized interfaces. Section 5 excludes IC-only
  development. Items 1014–1017 add motion, state history and device fields to
  979–980. Items 1018–1020 retain the existing lab and repair workflows and
  require replay across interruptions, disassembly and product service.

## Evidence and limits

The six research reviews logged `parallel-cli` reporting **$0.00** available
credit or “Insufficient credit in account”. Paid searches failed. Successful
archive lookups establish earlier work only. The Astra logs record live
Parallel connector searches and source extraction for 27, 36 and 39 selected
sources respectively. The Gemini logs record direct web checks, publisher
and DOI lookups and live literature searches. We used the returned passages
and source records from those reviews. A reachable page or DOI alone cannot
validate an engineering result.

Examples of live primary-source checks recorded in the audits include
[Tektronix on probe loading](https://www.tek.com/en/documents/application-note/how-oscilloscope-probes-affect-your-measurement)
(PS, E23, item 992), the [EMC Directive, Annex II](https://eur-lex.europa.eu/eli/dir/2014/30/2026-05-30)
(PM, EU, item 1006) and a [fabricated pixelated filter](https://www.nature.com/articles/s41598-025-10666-y)
(PL, R1, item 1009). The numbers in the plan are proposed test thresholds.
No prototype, compliance decision or speed improvement follows from these sources.

## Proposal index

| Item | Phase / wave | Source IDs | Work |
|---:|---|---|---|
| **981** | DJ / 58 | `C1`, `PG1`, `PS1`, `S1` | Find pre-route bottlenecks and copper that survives a pinout change |
| **982** | DJ / 58 | `C2`, `PG2` | Explain a routed detour or via and preview a bounded net swap |
| **983** | DJ / 58 | `C3` | Paint local routing preferences on the canvas |
| **984** | DJ / 58 | `C4` | Preview stackup, width and clearance changes on the selected net |
| **985** | DK / 59 | `S4`, `C5`, `PS3`, `PG3` | Check connector orientation, contact order and discrete pin functions |
| **986** | DK / 59 | `S5`, `PG4`, `PG12` | Solve I²C startup and compare fitted circuits across variants |
| **987** | DK / 59 | `C6`, `PG11` | Check fuse clearing against copper damage and footprint process limits |
| **988** | DK / 59 | `C7`, `PS2`, `S14` | Check mating and tool access, paper fit and thermal camera visibility |
| **989** | DK / 59 | `C8`, `S9`, `PS6`, `PS8`, `PG5` | Locate price thresholds and prove that the available strips can feed a panel |
| **990** | DK / 59 | `S7`, `S8`, `PS7`, `PS9` | Replay an existing stencil and fixed test fixture on a new revision |
| **991** | DL / 60 | `C9`, `PG9`, `PS11`, `S13` | Predict cold-board readings and bound first-power current limits |
| **992** | DL / 60 | `S10`, `PS10`, `S11`, `C11`, `PS12`, `S12`, `PS13`, `C10` | Expose probe shorts, loaded waveforms and missed pulses |
| **993** | DL / 60 | `S2`, `C12`, `PG10` | Plan a one-cut, one-wire repair and remove prototype features in Rev B |
| **994** | DL / 60 | `S3`, `S6`, `C13`, `C16`, `PS4`, `PS5`, `PG6` | Print useful board legends and distinguish unmarked assemblies |
| **995** | DL / 60 | `C15`, `PG7` | Export a single-file offline HTML5 Board Companion |
| **996** | DL / 60 | `C14`, `PG8` | Generate a zero-blob hardware change card with hyperroute ci-card |
| **997** | DM / 61 | `PMC1` | Price congestion and select compatible paths from a route pool |
| **998** | DM / 61 | `PMC2` | Check a learned A* potential against the canonical shortest path |
| **999** | DM / 61 | `PMC3` | Bound the error of a passive parametric EM model |
| **1000** | DM / 61 | `PMC4`, `PM3` | Close jitter, crosstalk and PLL limits across radio channels |
| **1001** | DN / 62 | `PMC5`, `PM4`, `PM10` | Balance GaN and SiC commutation paths with cable and shaft limits |
| **1002** | DN / 62 | `PM11`, `PMC6` | Place robot sensors against motor return fields and vibration modes |
| **1003** | DN / 62 | `PM7`, `PMC9` | Distinguish glass-weave filament growth from wet surface migration |
| **1004** | DN / 62 | `PM5`, `PM6`, `PM8` | Trace insulation, timestamp and contact faults to missed system events |
| **1005** | DN / 62 | `PM9`, `PM12` | Schedule moisture-sensitive lots and choose discriminating X-ray views |
| **1006** | DO / 63 | `PM1`, `PM2`, `PMC10` | Allocate safeguards, field loops and representative EMC tests |
| **1007** | DO / 63 | `PMC11` | Compute functional safety metrics with seven physical dependence checks |
| **1008** | DO / 63 | `PMC7`, `PMC8`, `PMC12`, `PLC3` | Bind physical integrity checks and private compliance evidence to a build |
| **1009** | DP / 64 | `PL1`, `PL3`, `PLC1` | Synthesize freeform copper and time-coded microwave surfaces |
| **1010** | DP / 64 | `PL2`, `PLC2` | Shape heat flow and mechanical stop bands around sensitive parts |
| **1011** | DP / 64 | `PL5`, `PLC4` | Co-route two-phase coolant channels and interposer copper |
| **1012** | DP / 64 | `PL4`, `PLC5` | Connect glass-core packages through detachable sub-THz links |
| **1013** | DP / 64 | `PLC6`, `PLC7` | Partition embedded dies and vertical power delivery across the package boundary |
| **1014** | DQ / 65 | `PL6`, `PLC8` | Verify liquid-metal and textile circuits over a full strain history |
| **1015** | DQ / 65 | `PL7`, `PLC9` | Compile a self-deploying circuit and its moving phased array |
| **1016** | DQ / 65 | `PL8`, `PLC10` | Co-design a tactile event readout and a memristive crossbar |
| **1017** | DQ / 65 | `PLC11` | Synthesize trap electrodes and cryogenic fanout for ion and spin devices |
| **1018** | DR / 66 | `PL11`, `PL12`, `PLC12` | Plan a print-and-place cell with bounded recovery and process qualification |
| **1019** | DR / 66 | `PL9`, `PL10`, `PL13`, `PLC13` | Verify reversible and transient assemblies through recovery and power loss |
| **1020** | DR / 66 | `PL14`, `PLC14` | Compile a product service guarantee into a multi-board design |
