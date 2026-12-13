# Unmerged branches, gathered on 13 December 2026

On 13 December 2026 the repository had 54 remote branches that were not merged to `main` (at `c419703`) and had no open pull request. Every one of them conflicts with `main`. This folder, and the pull request that added it, gather them in one place, so that the branches can be deleted and nothing is lost.

## What was gathered, and how

- **Files.** 215 files (7.0 MB) were on these branches and not on `main`. 214 are under `files/`, at the path they had on their branch. One path had two versions: the second is under `variants/`. Each is the same git blob as on its branch, byte for byte.
- **History.** The pull request's branch joins the 51 branches that share history with `main` in one merge commit. That merge keeps the files of `main` exactly: it changes no file. It makes the 269 commits of those branches part of the pull request, so GitHub keeps them after the branches are deleted.
- **Not gathered: other versions of a file that `main` has.** When a branch changed a file that `main` also has, that version is in the history and not in this folder. No file of `main` is changed. The version on `main` is newer, or the change was instrumentation for one hosted run, or it was a candidate that was measured and not taken.
- **Not gathered: the history of 3 branches.** `feature/split-router`, `feature/track-pcb-routing`, `wip/items-1-2` start from a different first commit than `main`: the history of `main` starts at #26. A merge would join the two histories, and that is not for this pull request to decide. Their files that `main` does not have are here. Their commits stay on the branches until Lee deletes them.

## Nothing here is built or run

The scripts, source files and workflows under `files/` are records. The workflows are not in `.github/workflows/`, so GitHub does not run them. No build and no test reads this folder. Paths inside the files (to `tools/`, `receipts/`, `reports/` and so on) are the paths of the branch, not of `main`.

## To get a branch back

```
git fetch origin <tip>
git branch <name> FETCH_HEAD
```

The table gives the first eight characters of each tip, and `branches.json` gives all 40. GitHub serves the tips of the 51 joined branches for as long as the pull request exists, merged or closed. `branches.json` also lists, for each branch, its merge base with `main` and each file kept here with its git blob id.

## The branches

### Evidence (36)

Each was made to run one hosted check, or to file one comparison, for the pull request or plan item in its name. The review of 13 December found their findings on `main`, with that pull request or under `bench/sweeps/`.

| Branch | Tip | Last commit | Commits | Files here | Subject of the last commit |
|---|---|---|---:|---:|---|
| `evidence/item39-large-workers-and-verdict` | `a10b241c` | 2026-11-23 | 12 | 1 | Reuse retained arms, recover rule sessions and score actual large-board worker pairs |
| `evidence/item39-phase-budget-eb5553b` | `681cfbd7` | 2026-11-23 | 3 | — | Hosted item 39 capture at pinned router and classifier commits |
| `evidence/item39-reserve-20m-16m` | `5e86ae68` | 2026-11-23 | 6 | — | Trial minimum opening balances of 20M for repair and 16M after cleanup |
| `evidence/item39-reserve-hosted-5e86ae6` | `b18a368a` | 2026-11-23 | 8 | — | Include all three rule-fidelity boards in the small gate and determinism check |
| `evidence/item40-historical-replay` | `a88de9a2` | 2026-11-23 | 13 | 1 | Gate published verdicts on independent whole-board re-import of every saved trial |
| `evidence/item40-native-recheck` | `c9494078` | 2026-11-24 | 21 | 1 | Sync item-40 verifier branch with repaired island audit and tests |
| `evidence/orangecrab-4arm-isolation` | `bbe51878` | 2026-11-24 | 8 | 38 | Pass-3 receipts: say which hashes are of CRLF files on disk |
| `evidence/pr100-orangecrab-fid1-causality` | `b37a3cf3` | 2026-11-24 | 11 | 43 | Screen earlier OrangeCrab handoffs with all pad floors |
| `evidence/pr100-pad-functional` | `ac89b756` | 2026-11-23 | 19 | 4 | Pin artifact-only replay to the per-arm manifest repair |
| `evidence/pr103-100-fid8-23b06be-3cc3823` | `44f08dff` | 2026-11-23 | 34 | 1 | Compare the combined Glasgow route to the pinned #103-only native artifact |
| `evidence/pr103-fid8-receipts` | `e9c8d2c5` | 2026-11-24 | 13 | 16 | Adjudicate esp_prog and ulx3s physical DRC on the combined Windows capture |
| `evidence/pr103-glasgow-23b06be` | `1f299c74` | 2026-11-23 | 12 | 2 | Run pinned real Glasgow, native DRC and combined binding controls |
| `evidence/pr103-glasgow-c2952df` | `daa26d14` | 2026-11-23 | 11 | 2 | Run pinned real Glasgow, native DRC and combined binding controls |
| `evidence/pr103-historical-fid8-cf2d5be` | `741927e6` | 2026-11-23 | 4 | 1 | Identify the FID8 DRC pair against the archived Glasgow session digest |
| `evidence/pr104-disjoint-access-de3d2eb` | `aee37fa5` | 2026-11-24 | 9 | 32 | Isolate three lost StickHub pad groups and file a native 222-connection witness |
| `evidence/pr104-isolated-mask-copper-floor` | `448d7136` | 2026-11-24 | 18 | 2 | Validate mask floor on all demos and with the ulx3s pad fixes |
| `evidence/pr104-live-export` | `9b4a90de` | 2026-11-24 | 78 | 1 | Capture live #104 copper, mask and stripped-board expectations |
| `evidence/pr104-mask-floor-combined` | `86f942bf` | 2026-11-24 | 56 | — | Merge branch 'prepare-krtfix-104' into evidence/pr104-mask-floor-combined |
| `evidence/pr104-native-graphics` | `4b2d9d48` | 2026-11-23 | 6 | 23 | Archive all twelve signed comparisons and select only the changed arms |
| `evidence/pr104-pr100-graphics-1` | `5a124a43` | 2026-11-23 | 21 | — | Combine exact graphic obstacles and per-pad floors for hosted functional comparison |
| `evidence/pr104-pr100-graphics-2` | `ac3513e5` | 2026-11-23 | 23 | — | Combine exact graphic obstacles and per-pad floors for hosted functional comparison |
| `evidence/pr104-pr100-graphics-3` | `b75a538f` | 2026-11-23 | 25 | — | Combine exact graphic obstacles and per-pad floors for hosted functional comparison |
| `evidence/pr104-pr100-graphics-4` | `2d7ab607` | 2026-11-23 | 26 | — | Qualify corrected glyph geometry together with pinned pad floors |
| `evidence/pr104-pr100-graphics-5` | `b18c9d34` | 2026-11-23 | 29 | — | Combine current PR 104 and the pinned pad floors for hosted evidence |
| `evidence/pr104-pr100-graphics-6` | `ce25e6b3` | 2026-11-24 | 33 | — | Merge commit '5df8d9ef6beae6c048fd394410f9947337cdee1d' into HEAD |
| `evidence/pr104-stickhub-mask` | `ac494308` | 2026-11-24 | 18 | 6 | Archive the StickHub isolation, native mask fixtures and the 5df8d9e seven-board results |
| `evidence/pr90-fallback-fixture` | `80e80b5e` | 2026-11-23 | 9 | 3 | Probe thin retained copper beside the wide clearance disk |
| `evidence/pr95-98-103-window-e94ba6b` | `193be8bd` | 2026-11-23 | 9 | 1 | Run focused three-head integration on a hosted runner |
| `evidence/pr95-pr98-a63eca9-c8a5a89` | `51624e59` | 2026-11-23 | 7 | — | Dispatch the eight CI checks against the pinned integration commit |
| `evidence/pr98-alias-and-window-5d0fa82` | `57abeaf8` | 2026-11-23 | 11 | 2 | Retain per-phase counters and replay the archived RP2350 binary |
| `evidence/pr98-copper-tie-candidate` | `823bb9b9` | 2026-11-23 | 4 | — | Screen installed route length as the last endgame victim tie-break |
| `evidence/pr98-matched-functional` | `08ed2e4b` | 2026-11-23 | 3 | 1 | Run the two PR 98 functional controls on pinned source revisions |
| `evidence/pr98-rp2350-historical-replay` | `1f4255d5` | 2026-11-24 | 15 | 3 | Fetch archived squash-merged RP2350 source explicitly |
| `evidence/pr98-ulx3s-connectivity` | `423260c1` | 2026-11-24 | 8 | 7 | Record cross-board screen 45281565869 and reject promoting 823bb9b into PR #98 |
| `evidence/pr98-ulx3s-routing-trace` | `e36d08cb` | 2026-11-24 | 12 | 9 | Allow long source trees in ulx3s isolation trace reader |
| `evidence/step16-glasgow-functional` | `105d1cb4` | 2026-11-23 | 4 | — | CI evidence: targeted glasgow_revC functional comparison for step 16 (cf2d5be) |

### Experiments (9)

Each tried one way to land or merge #98, #100 or #104 and measured it.

| Branch | Tip | Last commit | Commits | Files here | Subject of the last commit |
|---|---|---|---:|---:|---|
| `experiment/pr100-merge-speed` | `4462c5e3` | 2026-11-25 | 1 | 4 | Screen the PR 100 merge cost per expansion on one hosted runner |
| `experiment/pr104-merge-equivalence` | `bc27c6be` | 2026-11-25 | 81 | 4 | Verify the merged graphic change against its published output |
| `experiment/pr98-landing-a1` | `b0256335` | 2026-11-25 | 56 | — | Merge commit 'f32aefafb67097f0357fc62e989948e33341543a' into experiment/pr98-landing-a1 |
| `experiment/pr98-landing-a2` | `bd2de7da` | 2026-11-25 | 65 | — | Merge commit 'c1c245705addf4c37da4c38c86cc9604e418e1d8' into experiment/pr98-landing-a2 |
| `experiment/pr98-landing-b1` | `029a02fa` | 2026-11-25 | 81 | — | Merge commit '6ac6a6633fed683663f1845c603ac8ed8131f49b' into experiment/pr98-landing-b1 |
| `experiment/pr98-landing-b2` | `3e89f861` | 2026-11-25 | 90 | — | Merge commit 'c1c245705addf4c37da4c38c86cc9604e418e1d8' into experiment/pr98-landing-b2 |
| `experiment/pr98-landing-compare` | `72468a1c` | 2026-11-25 | 57 | 4 | Compare PR 98 on both proposed landing bases |
| `experiment/pr98-merge-equivalence` | `eb9aebba` | 2026-11-25 | 10 | 4 | Verify the explicit pad binding merge against arm B2 |
| `experiment/pr98-settlement-priority` | `a09a4026` | 2026-11-24 | 9 | 3 | Experiment with conflict-settlement priority by clean branches |

### Archives (2)

| Branch | Tip | Last commit | Commits | Files here | What it is |
|---|---|---|---:|---:|---|
| `archive/item-30-integer-costs` | `f4d23102` | 2026-11-22 | 1 | 1 | Plan item 30, integer costs: measured and rejected. The record is `bench/sweeps/2026-11-22_item30-integer-costs/`. |
| `wip/item-24-study-data` | `0688e305` | 2026-11-20 | 2 | 52 | Raw data of the plan item 24 study. |

### Superseded (4)

| Branch | Tip | Last commit | Commits | Files here | What it is |
|---|---|---|---:|---:|---|
| `docs/item12-archive-status` | `1ee6b0c9` | 2026-11-28 | 13 | — | Status text of 26 to 28 November. `STATUS.md` has since replaced it. |
| `item-34-large-pages` | `85c10cda` | 2026-11-22 | 5 | — | Plan item 34. On `main` through #65, in another form. |
| `item-7-ipc-plugin` | `6b90ccb4` | 2026-11-20 | 10 | — | Plan item 7. The fixes of its last review are on `main`, in another form. |
| `t3/gpu-accelerated-astar-research` | `c87cd09c` | 2026-11-29 | 1 | — | Closed #129. On `main` through #135. |

### Separate root (3)

Not in the history of the pull request. "Commits" counts all the commits of the branch.

| Branch | Tip | Last commit | Commits | Files here | What it is |
|---|---|---|---:|---:|---|
| `feature/split-router` | `52ae434e` | 2026-11-18 | 70 | — | Holds the head of #16, merged on 18 November, and later commits. |
| `feature/track-pcb-routing` | `6ee752ed` | 2026-11-19 | 74 | — | Holds the head of #20, merged on 19 November, and later commits. #23 replaced it. |
| `wip/items-1-2` | `e10c8842` | 2026-11-17 | 60 | 10 | Work on plan items 1 and 2, of 17 November. |

## The files, by the first part of their path

| Path on the branch | Files | Size |
|---|---:|---:|
| `wip-runs/` | 62 | 4.6 MB |
| `bench/` | 23 | 917 KB |
| `reports/` | 26 | 517 KB |
| `receipts/` | 36 | 449 KB |
| `diagnostics/` | 29 | 211 KB |
| `tools/` | 21 | 177 KB |
| `(top level)` | 10 | 140 KB |
| `experiments/` | 2 | 15 KB |
| `.github/` | 5 | 11 KB |
| `src/` | 1 | 9 KB |
