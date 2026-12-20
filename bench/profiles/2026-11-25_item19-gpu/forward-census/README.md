# How much of video can a bounded forward kernel reach?

The instrumented full route made 22,410 fine-window calls, including 642,481,426 forward expansions. Another 72,550,445 coarse and backward expansions brought the report to 715,031,871. The 37,011 total searches in the report also include coarse calls. The final session matched the uninstrumented control. Each row below gives the cumulative number of forward expansions inside a candidate window-size limit, before any GPU work quota. These are operation counts from the Mac. They do not predict time saved.

| Maximum layer-cells | Default class, clipped concurrent negotiation | Default class, any phase with no backward heuristic requested | All fine searches |
|---:|---:|---:|---:|
| 32,768 | 835,522 (0.13%) | 12,576,051 (1.96%) | 12,786,156 (1.99%) |
| 131,072 | 8,024,198 (1.25%) | 52,697,934 (8.20%) | 55,261,548 (8.60%) |
| 524,288 | 50,174,122 (7.81%) | 187,597,525 (29.20%) | 199,237,641 (31.01%) |
| 2,097,152 | 116,764,858 (18.17%) | 378,149,151 (58.86%) | 403,929,005 (62.87%) |
| Unlimited | 116,764,858 (18.17%) | 499,185,688 (77.70%) | 642,481,426 (100.00%) |

At the 32,768-cell limit, the live integration can offer at most 835,522 expansions out of 642.5 million. Larger windows carry most of the work even before accounting for other classes, source-tree dependencies or the cost of constructing a dense graph. To reproduce, apply `instrument.py` to a separate `cf53e5e` source tree and run the [video capture arguments](../video/README.md) using one worker. The recorder logs every exit from `search_window`; the heuristic column marks attempted activation, including failed builds. [Full call census](video.zip)
