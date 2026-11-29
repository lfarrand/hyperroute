# Persistent ray queries on the full video board

The CPU routed video in a median 154.821 s. Enabling the persistent Vulkan index raised the median to 170.822 s, a 10.3% increase. All six session files matched byte for byte. Every run routed 1,347 of 1,458 connections, ran 37,011 searches and expanded 715,031,871 nodes. The experimental build option defaults to off.

| Process wall time | Pair 1 | Pair 2 | Pair 3 | Median |
|---|---:|---:|---:|---:|
| CPU | 147.273 s | 156.936 s | 154.821 s | 154.821 s |
| Persistent RT | 170.822 s | 158.901 s | 177.812 s | 170.822 s |

The prototype accelerates static track clearance inside HyperRoute’s existing grid search. A miss in the edge cache triggers probes for the surrounding 16 × 16 tile on that layer. A ray that misses every clearance-expanded obstacle box certifies an edge as free. The CPU applies its existing geometry rules to the remaining candidates. The index covers fixed geometry and persists across all negotiation passes. Dynamic copper and via checks follow the ordinary route.

Each GPU run built one index and issued 18,850 synchronous batches. Of 15,865,092 speculative probes, 440,028 certified a free edge (2.77%). CPU edge-cache misses fell from 1,868,071 to 1,472,990. That saving came with a submission and wait on each batch. Separate GPU timestamps would be needed to apportion the extra time between generating probes, dispatch, contention and traversal.

## Reproduction

Measured on the Windows PC with the Ryzen 9 9950X3D2 and Radeon RX 9070 XT. Used the same Release executable for both variants on source base `e53a43c`, 32 requested threads, large pages active, the project rules beside the DSN, and a fresh router process per run. Pair orders were RT/CPU, CPU/RT and RT/CPU. The timer includes Vulkan initialization, routing, verification inside the router, writing the session, and process shutdown. Byte comparison and hashing follow the timed interval. This experiment used the existing video DSN and its project file. Session SHA-256 was `761edb859a2be6ebb4feb2c9aa25e20dea3a35a2d956152fe475c6d3b34f4569`.

```powershell
$env:VULKAN_SDK = 'C:\VulkanSDK\1.4.363.1'
$b = 'D:/hr-persistent-rt-f042771b'
cmake -S . -B $b -G 'Visual Studio 18 2026' -A x64 -DKR_PERSISTENT_RT=ON -DKR_BUILD_TESTS=OFF
cmake --build $b --config Release --target hyperroute
python bench/gridless_rt/time_board.py --exe "$b/Release/hyperroute.exe" --shader "$b/persistent.spv" --dsn D:/hr-item16-demos/video/video.dsn --out "$b/fresh-comparison"
```

The comparison script sets `HYPERROUTE_RT_SHADER` for the GPU process only. It checks the raw session bytes and the index activity counters for every run. The JSON records the full input, binary and shader hashes, timings and page allocation status. [Individual measurements](video_persistent_results.json)
