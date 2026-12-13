# Fine-search overlap within the existing video batches

The table counts accepted A* expansions on one complete video route. Each expansion costs one model step. The asynchronous column allows every net in a batch to run at once while preserving the sequence of windows within each net. The lockstep column adds a barrier between successive window ordinals. Both charge the full cost for windows outside a batch.

| Phase | Fine windows | Net batches | Serial steps | Asynchronous steps | Lockstep steps |
|---|---:|---:|---:|---:|---:|
| negotiate 1 | 1,458 | 194 | 19,199,063 | 17,792,093 | 18,418,877 |
| negotiate 2 | 1,425 | 194 | 41,288,745 | 37,917,694 | 39,221,370 |
| negotiate 3 | 1,375 | 189 | 38,622,591 | 35,592,238 | 36,623,757 |
| negotiate 4 | 1,327 | 184 | 35,649,889 | 33,371,600 | 34,197,770 |
| negotiate 5 | 1,309 | 178 | 34,707,398 | 32,282,951 | 33,286,261 |
| negotiate 6 | 1,282 | 174 | 32,971,736 | 30,820,113 | 31,615,190 |
| negotiate 7 | 1,248 | 166 | 32,753,646 | 30,056,727 | 30,871,473 |
| negotiate 8 | 1,239 | 165 | 32,270,020 | 29,842,688 | 30,548,492 |
| negotiate 9 | 1,240 | 167 | 31,791,804 | 29,644,675 | 30,497,472 |
| negotiate 10 | 1,200 | 161 | 33,554,453 | 31,019,615 | 31,997,475 |
| negotiate 11 | 1,230 | 167 | 32,454,431 | 30,106,496 | 30,706,476 |
| negotiate 12 | 1,213 | 167 | 32,653,137 | 30,301,108 | 31,015,565 |
| negotiate 13 | 1,242 | 174 | 32,464,040 | 29,631,062 | 30,523,859 |
| negotiate 14 | 1,231 | 170 | 34,082,819 | 31,340,196 | 31,979,877 |
| negotiate 15 | 1,206 | 169 | 33,777,904 | 31,237,828 | 31,924,183 |
| endgame | 672 | 0 | 44,869,583 | 44,869,583 | 44,869,583 |
| second chance | 1,150 | 0 | 62,970,539 | 62,970,539 | 62,970,539 |
| cleanup | 1,363 | 0 | 36,401,408 | 36,401,408 | 36,401,408 |
| Total | 22,410 | 2,619 | 642,483,206 | 605,198,614 | 617,669,627 |

All 2,619 batch openings and closings reconciled. Every declared member ran. Each fine window marked concurrent fell inside its recorded batch. Of 538 multi-net batches, the largest had 19 nets. The endgame, second chance and cleanup contributed 144,241,530 serial expansions outside the batches. Thirteen windows performed zero accepted expansions.

All 22,410 ordered per-window key digests, bounds and net IDs matched the saved radix control. The route matched the scalar session, the previously imported video copper and every non-time phase and work field. The Metal pricing log identified the M4 Pro. The diagnostic used one routing worker and left the original radix queue in control. [Raw markers, per-net chains, reports, session, build settings and hashes](m4-video-batches.zip) · [Parser](batch_span.py) · [Instrumentation](live_batches.py)
