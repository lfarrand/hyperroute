# RX 9070 XT redistribution of eight captured video buckets

Each cell gives median milliseconds [minimum–maximum] from seven interleaved measurements. One process kept the device allocations and host bucket capacities across all rounds. Round zero warmed each input and mode once before measurement.

| Input keys | CPU | Resident HIP | Staged HIP |
|---:|---:|---:|---:|
| 5,993 | 0.0086 [0.0059–0.0193] | 0.1042 [0.0947–0.1495] | 0.5523 [0.4104–0.7403] |
| 13,272 | 0.0132 [0.0114–0.0162] | 0.1053 [0.0776–0.1513] | 0.5867 [0.4180–0.6434] |
| 19,423 | 0.0318 [0.0285–0.0457] | 0.0904 [0.0747–0.1419] | 0.5514 [0.4185–1.0707] |
| 43,771 | 0.0433 [0.0412–0.0483] | 0.0920 [0.0673–0.1573] | 0.9055 [0.5572–1.2010] |
| 80,666 | 0.1030 [0.0792–0.1993] | 0.1423 [0.0773–0.1677] | 0.8278 [0.6903–1.0140] |
| 198,449 | 0.1902 [0.1864–0.2086] | 0.1789 [0.1472–0.2227] | 0.9653 [0.8455–1.2621] |
| 320,401 | 0.3021 [0.2984–0.7502] | 0.2306 [0.2186–0.3043] | 1.1317 [0.9979–1.3366] |
| 533,228 | 0.6582 [0.6433–0.7846] | 0.3168 [0.2811–0.4730] | 1.6876 [1.3374–2.2144] |

## Warm-up intervals in milliseconds

| Input keys | CPU | Resident HIP | Staged HIP |
|---:|---:|---:|---:|
| 5,993 | 0.0064 | 1.1645 | 0.5287 |
| 13,272 | 0.0595 | 0.1269 | 0.6326 |
| 19,423 | 0.1197 | 0.1564 | 0.7171 |
| 43,771 | 0.0415 | 0.1052 | 0.7896 |
| 80,666 | 0.3590 | 0.1792 | 0.8134 |
| 198,449 | 0.9348 | 0.1825 | 1.0981 |
| 320,401 | 1.9686 | 0.2938 | 1.3155 |
| 533,228 | 3.1930 | 0.3391 | 1.6801 |

The resident interval includes five kernel launches and host synchronization. The staged interval also uploads the keys, downloads the results and fills the CPU buckets. The CPU interval constructs the buckets directly. Each trial checks the popped minimum, 65 counts and the complete ordered survivors against the captured CPU refill. GPU trials also check the two output guards. Verification is outside the interval.

[All 192 raw intervals, device logs and pins](studypc-refill-partitions.zip) · [Original inputs and expected arrays](m4-refill-partitions.zip)
