# Source checks for the five reports of 2026-12-22

## Scope and method

We used these reports for the plan review of 2026-12-22 (plan items 206 to 305).
Parallel CLI made each report with the `ultra` processor. Each `PROMPT` file contains the exact request.
Each `REPORT` file contains the reply as received. We changed no word in a report.
The prompts name neither this project nor its author. They describe the router in general terms only.
No board file and no private result went to the service.

| prompt | report | run | subject |
|---|---|---|---|
| [PROMPT-01](PROMPT-01-topological-any-angle.txt) | [REPORT-01](REPORT-01-topological-any-angle.md) | `trun_a9856c0370424028948b32fe75299c1c` | free-angle and topological routing |
| [PROMPT-02](PROMPT-02-insulation-high-current.txt) | [REPORT-02](REPORT-02-insulation-high-current.md) | `trun_a9856c0370424028b030cfc2f24f6af9` | insulation distances and high-current copper |
| [PROMPT-03](PROMPT-03-pin-swap-assignment.txt) | [REPORT-03](REPORT-03-pin-swap-assignment.md) | `trun_a9856c0370424028ad9de5a56444b215` | pin, gate and pair assignment |
| [PROMPT-04](PROMPT-04-users-products-evaluation.txt) | [REPORT-04](REPORT-04-users-products-evaluation.md) | `trun_a9856c0370424028ae65cd2376aa6043` | user comments, products and evaluation |
| [PROMPT-05](PROMPT-05-dfm-dft-handoff.txt) | [REPORT-05](REPORT-05-dfm-dft-handoff.md) | `trun_a9856c0370424028b5b8ece4a9384f53` | manufacture, test access and hand-off |

## What we checked

We read the summary, the ranked table and the list of gaps of each report.
We compared each ranked proposal with plan items 1 to 205. A proposal that a plan item already does is not a new item.
We read two sources on the web on 2026-12-22.

- **GridLess.** The [repository page](https://github.com/bat654321/GridLess) shows an MIT licence and a command line for KiCad 10 boards.
  Its README gives the author's results for a board named Carrier: zero clearance errors, 28 vias and four unconnected items.
  The README says that the four items are islands of a ground pour.
  It gives about 12 DRC violations and three open nets for a board named Beacon.
  REPORT-01 gives a clean result for a board named StandaloneProgrammer from another page of the repository. We did not read that page.
  The README says that the same binary gives the same bytes for the same board. It makes no statement about other platforms.
- **Topola.** The [home page](https://topola.dev/) says that Topola is free, open source and in development.
  It says that Topola operates as a command-line tool without a display.
  The repository at Codeberg refused our request (HTTP 403). We did not confirm the licence or the DSN and session interface.

We checked the repository facts that the plan items use. Each item names its source: a pull request, a benchmark record or a plan item.

## What we did not check

- We did not read IEC 60664-1, IEC 62109-1, IPC-2221, IPC-2152, IPC-4761 or any other standard. These are licensed documents.
- We did not read the papers, the application notes or the supplier pages that the reports cite.
- We did not check the KiCad defect report about creepage near slots, or its present state.
- We did not check that KiCad 10 has pin and gate swap with back annotation. Item 248 checks this in KiCad 10.0.9.
- We did not check the Freerouting result on PCBench (872 of 1,157 boards). Item 277 measures it under one referee.
- We did not read the patents that REPORT-01 names. Item 229 gives them to Lee for a legal review before any release.
- We did not build or run Topola, GridLess or any other tool from a report. Item 226 does that on public boards.
- We did not check the user comments in REPORT-04. The report says that its sample is small.

## How the plan uses the reports

No plan item relies on a figure from a report. Each figure is a statement of its source.
An item that comes from a report has a measurement of its own, and most have a Kill gate.

| report | phase | items | first measurement |
|---|---|---|---|
| REPORT-01 | AE, free-angle studies | 226 to 233 | Item 228 counts the open connections that only a free-angle path can close. |
| REPORT-02 | AF, insulation and high current | 234 to 243 | Item 236 compares the surface distance check with KiCad 10.0.9 at each limit. |
| REPORT-03 | AG, pin assignment | 244 to 250 | Item 245 routes each permitted permutation of a small group. |
| REPORT-05 | AH, manufacture and test | 251 to 260 | Item 252 counts the nets that a test fixture can reach. |
| REPORT-04 | AI, editor and review | 261 to 269 | Item 262 compares the stated causes with two reviewers. |
| REPORT-04 | AJ, evaluation and record | 270 to 277 | Item 271 repeats a record from a clean checkout. |

## What we left out

Section 1 of [the plan](../../PLAN.md) lists the proposals that did not become items, with the reason for each.
The largest are a second complete router, pin data for programmable devices and automatic inference of voltage domains.
No code, board, data set or text from a cited tool or standard enters the repository.
