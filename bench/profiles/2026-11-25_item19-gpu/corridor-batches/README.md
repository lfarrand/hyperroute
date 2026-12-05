# Independent coarse corridor searches from video

The capture contains the first coarse corridor search per net during the first negotiation pass when the normal router clipped concurrent nets to a disjoint batch. There are 58 queries in 35 original batch groups. Seventeen groups supplied one query, thirteen supplied two, and five supplied three. The queries made 40,805 coarse expansions. A group identifies independent nets. Their tree and pad inputs are known here from the capture, so replaying a group together already assumes the inputs are ready together. Concatenating all 58 gives an optimistic throughput screen.

One GPU lane runs each query, reusing the immutable coarse grid on the device. The binary heap orders positive binary32 priority and node ID. The reference uses the production radix heap with generation-tagged CPU scratch. Both use the same precomputed table of rounded octile values. Both reproduced the ordered expansion hash, expansion count and every node of the CPU corridor's parent chain on all 58 queries. Apple M5 Max/Metal ran the hardware correctness check. The full instrumented route produced the expected video session and 715,031,871 total expansions.

Apply `instrument.py` to a separate source copy at `cf53e5e`, build Release and run the [video input and options](../video/README.md) with one worker. The capture writes `corridors.bin` in the working directory. Alternatively extract [the actual inputs and expected CPU results](video.zip). Build `cpu.cpp` with `-std=c++20 -O3 -ffp-contract=off -I<source>/src`. Run `python replay.py corridors.bin` for the GPU correctness check, or add `--cpu <executable> --output pc.json` for six rotated rounds, the first a warm-up. The GPU measurements include request encoding, scratch allocation and initialization, uploads, dispatch, waits, and path readback. The common board and pipeline are loaded once before replay.

## Replay on StudyPC

Five rotated measured rounds after warm-up. Ryzen 9 9950X3D2 with Clang 23.1.6 Release and RX 9070 XT on Windows 11. The PC was available for normal use. [Raw samples](pc.json)

| Execution | Median ms | Range ms |
|---|---:|---:|
| Single CPU worker | 3.38 | 3.19–3.58 |
| GPU with the original batch groups | 399.21 | 388.05–402.12 |
| GPU with all requests in one dispatch | 92.88 | 92.23–94.21 |

GPU setup was 593 ms separately. All measured requests matched their live CPU checks. Combining the captured requests reduced dispatch overhead, but both GPU variants took longer than the CPU. This screen measures already-prepared requests. An integrated search also has to form the request from the live state.
