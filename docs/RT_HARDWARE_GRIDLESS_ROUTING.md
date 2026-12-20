# Ray tracing hardware for gridless PCB routing

27 November 2026. Parallel Deep Research response `resp_df406ab3-b1ad-4609-8cc6-c863d4359dd9`.

**Start with a batch of finite track probes near fixed obstacles.** A ray accelerator can traverse a bounding-volume hierarchy (BVH) for each proposed track. The router then checks the candidate obstacle IDs against its own copper and hole geometry. The strongest published measurements cover spatial queries and collision detection. A whole-board speedup with clean KiCad DRC remains unverified.

## Three routing operations

| Operation | Ray query | What the router must resolve |
|---|---|---|
| Check a proposed track | Cast from one endpoint to the other, in a slab representing its layer. Enlarge obstacle bounds for the proposed half-width, applicable clearance and numeric error. | Check the full capsule, including its ends, against each candidate. A short track can lie wholly inside a pad. Use solid bounds and an explicit containment test for ambiguous or zero-length probes. |
| Find the next obstacle during line exploration | Cast a group of rays in allowed directions from room entries or pad exits. | Compute the distance to each true clearance boundary. Pick the smallest valid distance, breaking ties by stable obstacle ID. A loose box around a diagonal track can appear ahead of the pad that actually blocks the path. |
| Test proposed via sites | Cast a vertical segment at each proposed centre through layer slabs covering its permitted span. Expand the planar bounds for the via pad, drill and applicable gaps. | Check copper, keepouts and hole spacing on every affected layer and against other drills where the rules require it. A via can clear both outer layers and hit an inner-layer plane. |

Use board-local coordinates and outward rounding when converting bounds to FP32. Include an error allowance for the converted ray endpoints and direction. Tangent, endpoint and nearly parallel probes need a conservative fallback wherever the numeric bound is uncertain. CPU checks can remove false positives only among the candidates they receive. Clearances can vary by net and object class. Use a proven upper bound for each query class, and measure how many extra candidates an inflated box returns.

## Published measurements

- **RayJoin** maps 2D segment intersections to finite rays and bounding boxes. Across eight datasets it ran 1.7–6.0× faster in processing and 1.5–2.4× faster when the authors included loading, grouping and BVH construction, relative to the best baseline for each dataset. The full-cost range is the more useful figure for a router that changes copper. The authors discuss precision loss in hardware traversal. [Paper, §5.2](https://dl.acm.org/doi/10.1145/3650200.3656610) · [Author code](https://github.com/pwrliang/RayJoin)
- **LibRTS** implements mutable spatial indexes with ray tracing. The authors report up to 11× for range-intersection queries against the CPU/GPU libraries they studied. Its point and containment queries have different costs. Measure updates and query selectivity on the layout being routed. [Paper](https://doi.org/10.1145/3710848.3710850) · [Author code](https://github.com/RTSpatial/RTSpatial)
- **Sui, Sentis and Bylard** report checking 4,096 robot poses against a scene of more than 190,000 triangles in 4 ms. Table I also records a 0.07% false-negative rate for one collision-check configuration. It illustrates why a fast hardware query needs comparison with an exhaustive reference at close clearance boundaries. [Paper](https://arxiv.org/html/2409.09918v2) · [Author code](https://github.com/Ssz990220/RTCollisionDetection)

## A hardware-specific test for HyperRoute

Replay identical batches from a dense pad field and an open routing window in three modes. Use the CPU spatial index, GPU compute traversal, and hardware ray queries on the same GPU. Give both GPU modes identical geometry, precision policy and final legality checks. This comparison measures what the ray hardware adds over moving work to a GPU.

Keep static pads, holes and keepouts in one index. Start with a small CPU index for recent copper changes and query both against the same board revision. Also test a GPU index for changed copper with rebuild costs included. Record batch-size distribution, time waiting for a batch, uploads, index builds, traversal, returned IDs, CPU refinement and total time. A result-list overflow must trigger a retry or CPU fallback.

On AMD Windows, check for Vulkan acceleration-structure and ray-query support. Procedural bounding boxes let a compute shader inspect candidates before confirming a hit. On Apple Silicon, check the actual GPU and Metal capabilities. Apple documents hardware acceleration on the M3 family. RayJoin's OptiX implementation supplies an algorithm reference for both ports. [Vulkan traversal specification](https://docs.vulkan.org/spec/latest/chapters/raytraversal.html) · [Vulkan ray tracing guide](https://docs.vulkan.org/guide/latest/extensions/ray_tracing.html) · [Apple hardware guidance](https://developer.apple.com/videos/play/tech-talks/111375/)

Compare candidate IDs with exhaustive CPU geometry at tangencies, endpoints, overlaps, large coordinate offsets, zero-length segments and after rip-up. Require every true blocker and identical final legality. Then measure complete runs on Lee's PC, including exact checks and index maintenance. Item 19 requires at least 3× end-to-end speedup on video with identical output, alongside the project’s 29-board measurements and DRC gates. [Plan](PLAN.md#19-gpu-backend-spike-with-a-gono-go) · [Project gates](../AGENTS.md)
