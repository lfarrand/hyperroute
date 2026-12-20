# PR 98 on its proposed landing bases

Prediction recorded before routing:

| Arm | ulx3s native | Glasgow native | Glasgow route-induced DRC |
| --- | --- | --- | --- |
| A1, main + #100 + #103 | 609/827 | 657/811 | 0 |
| A2, A1 + #98 | 605/827 | 657/811 | 0 |
| B1, A1 + #104 | 608/827 | 657/811 | 0 |
| B2, B1 + #98 | 608/827 | 657/811 | 0 |

I expect the BTN_L membership change to still disturb conflict settlement on A2, since #100's pad floors primarily fix the BAT1 locality and #103's clearance improvement is on Glasgow. The B2 prediction is less certain: #104 already changes copper around RP1–RP3 and may change the blocker and repair sequence enough to avoid the old loss. I do not expect the parser fix to affect native Glasgow connectivity after the window and pad-floor fixes are present. Both A arms may retain existing ulx3s DRC; I expect the B arms to keep #104's zero. Identical ulx3s copper has previously attracted 14 and 18 KiCad report findings due to witness selection, so the comparison also checks positions and copper sessions.

The temporary arms retain all source merges. Where generated history markdown conflicted, the base page was retained. B2 kept #104’s gate rows for coldfire and video and the #98 StickHub count, as those gate thresholds are outside the measurement and are not run by this workflow. Raw record files are not used to score the arms.
