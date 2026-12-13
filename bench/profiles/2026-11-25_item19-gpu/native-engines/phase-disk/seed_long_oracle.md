# The two scalar traces beyond row 1,024

The independent scalar video route certified all 337 remaining proposals from the longer-cap replay, with 589 ordered improving offers and 589 ordered probes. All 193 directed geometry requests in those rows were allowed. Replaying each complete prefix from its original first seed reproduced the retained tile image. The 24-window total rises from 12,137 to **12,474 certified rows**. [Earlier cap experiment](seed_coupled_long_prefix.md) · [Capture and per-row evidence](seed_long_oracle.zip)

| Second-chance window | Newly certified rows | Extra offers | Extra probes | Near / terminal checks | First unsupported access |
|---:|---:|---:|---:|---:|---|
| 20,068 | 1,025–1,036 | 50 | 50 | 0 / 0 | Row 1,037, direction 3 reads missing tile 31,170 |
| 20,830 | 1,025–1,349 | 539 | 539 | 165 / 28 | Row 1,350, the next scalar pop takes the first excluded key |

In 20,068 both queues selected key `14117188010212474403`, node 1,981,987 on layer 0 at (1112, 575). The first three neighbor reads addressed resident tiles. Direction 3 requested (1111, 576), outside the 81-tile directory. The scalar search continued and made five improving offers on that row. Those offers belong to the scalar continuation.

In 20,830 the retained heap's smallest key was `14063434926852196189`, on layer 3 at (3078, 580). The excluded queue began at the smaller key `14063432860968882391`. The scalar search popped that exact key at node 10,162,391 on layer 2 at (3086, 587). Its heuristic was finite and the node was unexpanded. That scalar row made zero improving offers. The kernel stopped at the key comparison before looking up the retained node. [Queue and first-access verification](seed_long_oracle_verify.py)

## Complete route and recovery

The previous Mac process and its parent had exited during negotiation, after 10,188 window records. Its cache held a partial log and startup journals. The archive preserves those under `interrupted/`. A fresh private directory held one complete scalar route using the pinned DSN, project, original options and archived scalar source with observation extended through rows 1,037 and 1,350. The portable kernel replay used the original 81-tile packets, seed keys and 4,096-pop limit. The probe and row bytes through 1,024 also reproduced the previous scalar capture. [Scalar observer](seed_long_oracle_run.py) · [Pinned kernel replay](seed_coupled_long_prefix.py)

The complete non-time report, all 22,410 ordered window records and the canonical scalar session matched, with 37,011 searches and 715,034,267 expansions. Fresh KiCad 10.0.8 import and DRC on the pinned stripped board gave 1,347 of 1,458 connections, 5,371 tracks, 707 vias and zero violations. One observed Apple M5 Max CPU diagnostic took 77.784 s in negotiation and 17.541 s in second chance, 95.325 s combined and 113.526 s for the process. These clocks describe this single correctness run. [Import and DRC procedure](seed_coupled_route_import.py)

The archive contains the scalar binary, changed source, build settings, process journals, full log, report, session, import result and both window traces. Each of the 337 entries in `rows.jsonl` records the complete pop and offer words, ordered probe nodes, request mask and ordered scalar edge decisions. The archive SHA-256 is `d76a1e624e02e5616e7c16ccfc1016e85ea226d8b39cf4db2f8ec6f3d4abe4b8`. From this directory the following commands recompile the portable fixture and verify the archive, including negative tests for a wrong neighbor and a wrong queue key. [Tests](seed_long_oracle_test.py)

```sh
python3 -B seed_long_oracle_verify.py seed_long_oracle.zip
python3 -B -m unittest seed_long_oracle_test seed_coupled_long_prefix_test
```
