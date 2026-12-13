# How much video search must run beyond pop 8,192?

Even if all forward work through pop 8,192 in **every one of the 22,410 video windows** took zero time, the six original StudyPC routes would still take 93.817–100.137 s. This grants free entry, free return and a separate 2× improvement to block-grid backward work. To reach 41.997 s and both phase targets by accelerating forward search, at least **1,369–1,595 distinct windows** must also save time after pop 8,192. Each trial's lower bound grants those windows instantaneous execution for their entire remaining forward search. [Original Windows clocks](studypc-window-clocks.md) · [All 18 constraints](seed_deep_ownership.csv)

| StudyPC trial | Negotiation after free prefixes (s) | Second chance after free prefixes (s) | Whole after free prefixes (s) | Minimum deep windows for all targets | Negotiation / second chance / endgame / cleanup |
|---|---:|---:|---:|---:|---|
| HIP 1 | 66.721 | 16.440 | 99.756 | 1,595 | 1,371 / 108 / 63 / 53 |
| CPU 1 | 66.564 | 16.936 | 99.493 | 1,553 | 1,327 / 109 / 64 / 53 |
| CPU 2 | 67.347 | 16.732 | 100.137 | 1,576 | 1,354 / 107 / 64 / 51 |
| HIP 2 | 64.118 | 15.886 | 95.288 | 1,414 | 1,200 / 103 / 62 / 49 |
| HIP 3 | 63.191 | 15.618 | 93.817 | 1,369 | 1,157 / 103 / 61 / 48 |
| CPU 3 | 62.654 | 16.997 | 95.271 | 1,396 | 1,178 / 105 / 62 / 51 |

The input assigns a total interval and a nested coarse interval to each window. A second clock measures both quantities from accepted pop 8,193 to exit. Subtracting nested coarse time from each interval gives disjoint exclusive forward time on either side of the split. The model gives away the entire first interval, including setup, short windows and windows without an eligible device implementation. It reduces block-only backward time by half exactly once. All other phase and process work retains its measured cost. Negotiation and second chance each use half their own trial's original duration as their target. [Disjoint whole-route model](studypc-whole-window-budget.md)

Exactly 7,205 windows have positive exclusive suffix time in each trial. To find the minimum number required, sort suffix times longest first within each constrained phase and take enough to close its phase gap. Then pool every remaining suffix, including endgame and cleanup, and take the longest until the whole-route gap closes. For any fixed count within a phase, exchanging a chosen suffix for a longer one can only improve the saving. Every feasible solution needs at least the independently required count from each phase. After making those exchanges, the longest remaining suffixes maximize the additional whole-route saving for each further window. The phase counts in the last column describe one optimum obtained with hindsight.

The new 4,096-pop cap and the original 480-pop cap both fit inside the first clock interval. These references cannot resolve the time difference between the two. They establish how far even a perfect implementation of that interval would fall short. The smaller 24-window experiments supply independent counts of the work the layouts can actually retire. [Long-prefix counts](seed_coupled_long_prefix.md) · [Calculation](seed_deep_ownership.py) · [Exhaustive subset and archive checks](test_seed_deep_ownership.py)
