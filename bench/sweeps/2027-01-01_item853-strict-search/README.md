# Item 853. Strict A* search checks on the M5 Max

All three options stay off by default. The Mac was in use. These results give counts only.
The exclusive StudyPC Step M2 comparison is open. Test each option separately and in
combination before a decision about defaults. Include the cost of the breadth-first checks.

## Method

- Use the Apple M5 Max, Apple Clang 21.0.0, Release, `-O3 -ffp-contract=off`, ordinary pages
  and `--threads 18`. The tables give the actual worker count.
- Use KiCad 10.0.9 and its bundled Python with `pcbnew`. Reuse the exported boards and
  verify the DSN host version. Use the same DSN and the flags in [rules.json](rules.json)
  for both runs. Compare session bytes. Import each session and use KiCad to count
  open connections and new DRC violations against the stripped board.
- Use Release build `b41269f2900dff70f6759c429b8806b4da84c2de` for all runs.
  With the controls off, the sessions matched the reference for main
  `cc7cdce8fad4ddb34684054ab7da03299c839f65` on all 35 boards.
- Sum `failed_strict_expansions` across the phases of each report. This count excludes
  discarded speculative results. An earlier development build counted those results.
  Both sides of every comparison below use the corrected counter.
  A positive saving means that failed strict searches expanded fewer nodes.
  Total expansions can increase if other work increases.

## Default options

[defaults.csv](defaults.csv) gives the session hashes for the eight demos and 21 KRT
boards. Sessions and expansion counts matched on all 29 boards. KiCad counted 6,729
connections in both runs. No board lost a connection. There were zero new DRC violations.

## Direction and reachability

[strict.csv](strict.csv) compares the default search with `--crowded-source` and
`--reachability-abort` together. The memory limit was off. This screen includes all
11 KRT boards with open connections and the six large boards. The check ran 2,149
times and stopped 404 searches.

| Suite | Before | After | Expansions saved | Reduction | Change in connections |
| --- | ---: | ---: | ---: | ---: | ---: |
| Incomplete KRT | 155,809,366 | 73,208,798 | 82,600,568 | 53.01% | +8 |
| Large | 269,978,234 | 88,582,307 | 181,395,927 | 67.19% | +1 |
| Combined | 425,787,600 | 161,791,105 | 263,996,495 | 62.00% | +9 |

| Board | Before | After | Expansions saved | Change in connections | New DRC violations |
| --- | ---: | ---: | ---: | ---: | ---: |
| `data-center-rdimm-ddr4-tester` | 12,227,860 | 3,445,366 | 8,782,494 | 0 | 0 |
| `data-center-rdimm-ddr5-tester` | 37,201,254 | 10,506,056 | 26,695,198 | +1 | 0 |
| `esp_prog` | 18,899 | 18,387 | 512 | 0 | 0 |
| `fb_t2q_fresh` | 28,290,686 | 6,134,635 | 22,156,051 | +1 | 0 |
| `fb_t2q_human` | 20,171,951 | 8,465,405 | 11,706,546 | +1 | 0 |
| `fb_t2q_pairs` | 28,290,686 | 6,134,635 | 22,156,051 | +1 | 0 |
| `fb_t2q_pairs2` | 9,745,612 | 25,953,618 | -16,208,006 | +1 | 0 |
| `glasgow_revC` | 40,546,258 | 3,894,804 | 36,651,454 | +3 | 0 |
| `haasoscope_pro_max_test` | 4,478,891 | 1,498,771 | 2,980,120 | 0 | 0 |
| `jetson-agx-thor-baseboard` | 7,007,586 | 2,227,480 | 4,780,106 | 0 | 0 |
| `k410t-devboard` | 79,265,795 | 14,456,972 | 64,808,823 | 0 | 0 |
| `lpddr4-test-board` | 3,254,995 | 4,818,360 | -1,563,365 | 0 | 0 |
| `orangecrab_ext_pll` | 3,760,865 | 800,826 | 2,960,039 | +1 | 0 |
| `polarfire-som` | 131,020,744 | 53,128,073 | 77,892,671 | 0 | 0 |
| `rp2350_fpga_eensy_prePlane` | 6,789,993 | 5,236,516 | 1,553,477 | 0 | 0 |
| `ulx3s` | 13,595,932 | 14,940,492 | -1,344,560 | 0 | 0 |
| `watchy` | 119,593 | 130,709 | -11,116 | 0 | 0 |

The reduction on `esp_prog` was less than 15%. Failed strict expansions increased
on `fb_t2q_pairs2`, `lpddr4-test-board`, `ulx3s` and `watchy`.
A negative saving means the search expanded more nodes.

## Memory limit

[limit.csv](limit.csv) gives a separate stress test of `--search-mem-mb 1`.
Both other controls were off. The largest charge was 1,048,320 bytes.
The limit can exclude a legal detour or the terminals themselves. The three boards
lost 183 connections in total. Do not use this value as a default.

| Board | Before | After | Expansions saved | Change in connections | New DRC violations |
| --- | ---: | ---: | ---: | ---: | ---: |
| `esp_prog` | 18,899 | 63,852 | -44,953 | -9 | 0 |
| `rp2350_fpga_eensy_prePlane` | 6,789,993 | 1,391,233 | 5,398,760 | -81 | 0 |
| `watchy` | 119,593 | 51,425 | 68,168 | -93 | 0 |
