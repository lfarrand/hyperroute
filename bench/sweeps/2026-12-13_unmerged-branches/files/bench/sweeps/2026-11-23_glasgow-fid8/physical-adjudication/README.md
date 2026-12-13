# Physical DRC adjudication of esp_prog and ulx3s

Manual review clears these two boards’ physical DRC findings for combined source `815c83b852a21fbbaa755bfc38fd2cd0f7c1cbfb`. The automated audit at `145908d35ec34dca755f03841abaa4dbbd34be4e` returned 1. Its original reports, three ulx3s imports and signed counts remain the evidence for that decision. OrangeCrab still fails the connectivity floor. Standalone #103 still has two Glasgow FID8 findings.

**esp_prog** retained 46/46 native connections. Both Fid1 clearance findings on the same pad disappeared. The nearest foreign copper moved from 0.3000 to 1.1678 mm against the 1.016 mm floor. The four remaining U2 contacts involve the same two tracks and two vias on `Net-(C1-Pad1)`. Every pair has one witness. KiCad changed one track and one via from short to zero clearance.

**ulx3s** retained 609/827 native connections on each import. The four BAT1 copper and two BAT1 hole clearance findings disappeared. At the affected pad the nearest foreign copper and hole now have gaps of 0.8553 and 1.0053 mm against the 0.700 mm floor. The remaining sites are the RP1, RP2 and RP3 back-copper polygons and their mask apertures.

Each cell below counts added / removed native witnesses against the stripped board. Counts preserve multiplicity. A removed stripped-board witness contributes to the second column of its own pair.

| Site | Windows control | Combined original | Combined reimport 1 | Combined reimport 2 |
|---|---:|---:|---:|---:|
| BAT1 pad 1 | 6/0 | 0/0 | 0/0 | 0/0 |
| RP1 copper | 2/0 | 2/0 | 2/0 | 2/0 |
| RP1 mask | 3/0 | 3/0 | 3/0 | 3/0 |
| RP2 copper | 1/0 | 1/0 | 1/0 | 1/0 |
| RP2 mask | 1/0 | 1/0 | 1/0 | 1/0 |
| RP3 copper | 2/0 | 2/0 | 2/0 | 2/0 |
| RP3 mask | 5/0 | 5/0 | 9/1 | 5/0 |
| **Total** | **20/0** | **14/0** | **18/1** | **14/0** |

The 283 stripped findings give routed totals of 297, 300 and 297 on the three candidate imports. RP3’s 9/1 case matches the pad, track and via multiplicities of two historical control reimports, including the removed pad witness. The last import’s 5/0 case picks a different track segment on the same opening and net. That segment lies in the pad’s mask expansion, was recorded independently in #96 and is present on the retained local copper. The signed comparisons of the other five RP sites resolve to their own control observations. The full report identifies each physical pair and the applicable control import. [Physical report](physical-report.md) · [Result JSON](reconciliation_data.json)

## Offline replay

The replay uses Python 3.10+ and Git. The Windows control is `95574227d20cfbbda0810b9f8bbf12538c22bdce`; the combined tree is `72ba80a5e9a04e0a730a6df1193a916331c58714`. The two result inputs read from Git are the qualification ZIP at `145908d35ec34dca755f03841abaa4dbbd34be4e` and the #96 identities at `5bd6e0a54a69d1b31bf89abca2fcb9c5d965e496`. Both objects must be present in the repository used for replay. The combined source also contains the hosted same-session reference for run 45246251063.

Use the retained capture inputs named in [the input digest manifest](native-input-sha256.json). The raw native boards and historical reimports are local qualification artifacts. The public ZIP contains selected reports and sessions. Full geometry replay requires the retained native files as well. Supply these directories to [the replay script](reconcile_esp_ulx3s.py).

- `--repo` selects the Git repository containing both pinned objects.
- `--capture` selects the combined capture with `krt/`, `native-review/`, `record-staging/pc-capture/` and the pinned `source/` tree.
- `--control` selects the protected baseline capture. Keep the original relative layout of the 89 files in its before/after inventory.
- `--control-reimports` selects the historical folder containing the three numbered pairs of ulx3s boards and reports.
- `--output` selects a separate directory for the replayed JSON.

```sh
python reconcile_esp_ulx3s.py --repo "$REPO" --capture "$CAPTURE" --control "$CONTROL" --control-reimports "$REIMPORTS" --output "$OUTPUT"
```

A successful replay reproduces all four JSON sections, checks the 39 named source inputs and the 89 protected hashes, and passes nine tests of the physical matching rules. This command only reads existing boards and reports. [File checksums](SHA256SUMS) · [Original automated qualification](../pc-qualification.json)
