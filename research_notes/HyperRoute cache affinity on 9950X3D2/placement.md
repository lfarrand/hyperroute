# Windows thread placement and cache measurements

## Which physical cores share an L3 cache on this PC?

### Takeaway

On 27 November 2026, two independent Windows APIs on Lee's PC identified two groups of eight physical cores. Each group shares 96 MiB of L3. Both groups are in Windows NUMA node 0. [Windows topology API](https://learn.microsoft.com/en-us/windows/win32/api/sysinfoapi/nf-sysinfoapi-getlogicalprocessorinformationex) · [CPU Set API](https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-getsystemcpusetinformation)

### Cited Findings

- Direct read on Windows 11 Pro build 26300, native x64. Win32_Processor returned “AMD Ryzen 9 9950X3D2 16-Core Processor”, 16 physical cores and 32 logical processors (LPs). GetLogicalProcessorInformationEx(RelationCache) returned two level-3 unified caches. Each record had cache size 100,663,296 bytes and 64-byte cache lines. Group 0 masks were `0x0000FFFF` and `0xFFFF0000`. The first domain covers LPs 0–15 and the second LPs 16–31. RelationProcessorCore independently returned masks 3, C, 30, C0, …, 30000000, C0000000 in hexadecimal. The SMT pairs are (0,1), (2,3) through (30,31). GetSystemCpuSetInformation returned LastLevelCacheIndex 0 on LPs 0–15 and 16 on LPs 16–31. Group and NumaNodeIndex were both 0 on every LP. These Windows indices label cache domains. They do not identify physical package die numbers. [Microsoft topology API](https://learn.microsoft.com/en-us/windows/win32/api/sysinfoapi/nf-sysinfoapi-getlogicalprocessorinformationex) · [CPU set record](https://raw.githubusercontent.com/MicrosoftDocs/sdk-api/docs/sdk-api-src/content/winnt/ns-winnt-system_cpu_set_information.md) · [AMD processor specifications](https://www.amd.com/en/products/processors/desktops/ryzen/9000-series/amd-ryzen-9-9950X3D2-dual-edition.html)
- Microsoft Coreinfo can print this mapping. The physical-core, cache and NUMA maps are available from `Coreinfo64.exe -c -l -n`. We used native OS calls for the observed map. Re-enumerate if firmware or SMT changes. WPR, WPA and Coreinfo are present on this host. [Coreinfo](https://learn.microsoft.com/en-us/sysinternals/downloads/coreinfo)

### Inferences

- Use the actual L3 sharing groups “A” and “B” to test placement. A node-affinity change cannot select between them on this Windows configuration. First-touch memory policy at NUMA-node granularity cannot select an L3. A hard mask limits where a thread may run. It does not allocate data into that cache.
- A group mask listing all 16 LPs from one domain permits eight physical cores and both SMT siblings. For an equal-core comparison, select one LP from each chosen physical core.

### Gaps

- The read measured topology. It did not trace any router thread or start a timed workload.

## Which comparisons identify a placement effect?

### Takeaway

Hold worker count and physical cores fixed. Compare eight physical cores in A, eight in B and four in each. Run unrestricted placement at the same worker count as a real-world reference. That reference can use both SMT siblings or more different physical cores over time. [Process affinity](https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-setprocessaffinitymask) · [Thread affinity](https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-setthreadaffinitymask)

### Cited Findings

- A process affinity mask restricts eligible LPs for all its threads. Each thread can still move among the eligible LPs. SetThreadAffinityMask with one eligible bit binds that thread to one LP. Check the return value. Windows CPU Sets provide scheduling preferences, subject to hard masks and other system conditions. Use hard affinity for a controlled placement experiment. [Process affinity](https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-setprocessaffinitymask) · [Thread affinity](https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-setthreadaffinitymask) · [CPU Sets](https://learn.microsoft.com/en-us/windows/win32/procthread/cpu-sets)
- The masks below come from the Windows observations in section 1. All rows permit one LP per selected physical core. Both SMT siblings remain enabled in firmware. These are proposed placements, not timings. [Microsoft topology API](https://learn.microsoft.com/en-us/windows/win32/api/sysinfoapi/nf-sysinfoapi-getlogicalprocessorinformationex)

| Eight-core test | Group 0 mask | Eligible logical processors |
|---|---|---|
| All eight in A | `0x00005555` | 0,2,4,6,8,10,12,14 |
| All eight in B | `0x55550000` | 16,18,20,22,24,26,28,30 |
| Four in each | `0x00550055` | 0,2,4,6,16,18,20,22 |
| Complementary four in each, to rotate cores | `0x55005500` | 8,10,12,14,24,26,28,30 |

### Inferences

- Apply the process mask before the router executes user code. One launcher design is `CreateProcessW(CREATE_SUSPENDED) → SetProcessAffinityMask(child, mask) → verify mask → ResumeThread`. Use it only for the router. Leave KiCad, Python and trace collection outside the mask. Check the effective worker count separately from the mask. Compare one worker in each domain first to screen for chiplet/boost differences. Then run the same multiworker configuration in each row. Compare 16 physical cores or SMT separately as a throughput experiment. Do not interpret eight vs sixteen cores as a pure cache comparison. [Process affinity](https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-setprocessaffinitymask)
- To separate migration and handoff, first observe each process-mask case. If needed, run a matched build that pins each worker to one allowed LP across the parallel phase, pins the coordinating thread consistently where possible, and keeps each worker's task assignment fixed. Inspect trace to confirm both groups executed work. If serial phases share one process, inspect the coordinator separately. A split mask permits workers to migrate and does not guarantee four active workers on either chiplet. With short-lived worker teams, a newly created TID can use a different domain from its predecessor without any migration by either thread.
- The requested test is a recommendation. Interleave at least three runs per condition on Lee's PC, one router at a time. Use identical executable/DSN/flags, `--large-pages` and verified allocation mode, inputs, thermal conditions and power plan. Record active use, chipset driver, firmware, memory configuration, power/temperature and effective clocks when available. Preserve the SES hash and work counters and report per-board median/range, affected phase and a serial phase as control. Separate trace/counter collections from clean timing runs. A faster mixed placement can result from more aggregate L3 capacity, clock headroom or bandwidth. A slower one can result from migration, communication, duplicate cache lines or clock differences. Neither direction identifies the mechanism by itself.

### Gaps

- A host-specific gain or preferred default requires data from the real router. If the ranges overlap or work changes, mark timing unresolved. Label a small-board run a screen and include all 8 demo and 21 KRT boards before a project speed verdict.

## How can Windows identify migration or cache-line transfer?

### Takeaway

ETW records which processor ran each thread. AMD IBS can sample selected loads and identify lines worth investigating if the profiling configuration is supported. A verified cross-L3 migration count and a verified cross-L3 data-transfer count measure different things. [Windows CSwitch](https://learn.microsoft.com/en-us/windows/win32/etw/cswitch) · [AMD IBS](https://docs.amd.com/r/en-US/57368-uProf-user-guide/1.2.2.-Instruction-Based-Sampling-IBS)

### Cited Findings

- The installed recorder's `wpr -profiledetails CPU` yielded CSwitch, ReadyThread, ProcessThread and SampledProfile. An administrator can record a separate diagnostic run using `wpr -start CPU -filemode`, run one router case, then `wpr -stop cache-affinity.etl`. Use WPA's CPU Usage (Precise) to inspect execution by process, TID and processor. Symbolize stacks or use explicit markers to correlate the event times with router phases. [WPR syntax](https://learn.microsoft.com/en-us/windows-hardware/test/wpt/wpr-command-line-options) · [Windows context-switch tracing](https://learn.microsoft.com/en-us/windows-hardware/test/wpt/cswitch)
- For a migration count, identify the correct router PID lifetime and its thread start/end events, order CSwitch events by timestamp and take every switch-in of each NewThreadId. Join the event-header processor index to the saved map. Count adjacent switch-ins by the same live TID into different L3 domains. Ignore the first switch-in and reset state on thread exit or reuse. Report CPU time per domain and crossings per CPU-second by role/phase. Check trace loss, and mark a run with lost switches inconclusive. Count a switch from a thread back to the same chiplet as a within-chiplet resumption. Total context switches alone cannot answer the question. [CSwitch fields](https://learn.microsoft.com/en-us/windows/win32/etw/cswitch) · [ETW buffer processor information](https://learn.microsoft.com/en-us/windows/win32/api/evntrace/ns-evntrace-etw_buffer_context)
- AMD's Cache Analysis configuration `memory` uses IBS OP samples. The CLI reports candidate shared lines, TIDs and local/remote cache Modified-state hits where available. AMD's PCM documentation says metric availability depends on platform, OS and hypervisor. Check `AMDuProfCLI info --list collect-configs` and `AMDuProfPcm info --metrics` on the actual machine before setting up a counter study. If the first lists `memory`, the documented collection syntax is `AMDuProfCLI collect --config memory -o <output-dir> <application> <args>`. Keep matching symbols and validate the source classification on a controlled shared-line test. [Sampling configurations](https://docs.amd.com/r/en-US/57368-uProf-user-guide/Predefined-Sampling-Configuration?contentId=YVCCp0cW0DQ2E4YgXzYc_A) · [AMD cache analysis report](https://docs.amd.com/r/en-US/57368-uProf-user-guide/7.9.3.3.3.-Cache-Analysis-Using-CLI) · [AMD PCM options](https://docs.amd.com/r/en-US/57368-uProf-user-guide/4.5.-AMDuProfPcm-Command-Line-Options) · [CLI collection](https://docs.amd.com/r/en-US/57368-uProf-user-guide/Data-Collection-With-CLI)
- Read event definitions for the exact architecture. AMD labels some derived IBS events as Zen 3 only. Some “local” events include other CCXs in the same node. An event labelled “remote” or a field in an EPYC metric table alone cannot identify inter-CCD traffic on this desktop CPU. L3 misses, memory bandwidth, or total cycles also lack the origin and destination of individual lines. Sampling can show the participating instructions, TIDs, data addresses and latency if the installed version reports the fields. [AMD IBS derived events](https://docs.amd.com/r/en-US/57368-uProf-user-guide/IBS-Derived-Events) · [AMD EPYC-specific metrics](https://docs.amd.com/r/en-US/57368-uProf-user-guide/4.6.3.-Performance-Metrics-for-AMD-EPYC-Zen-4-and-later-Core-Architecture-Processors)

### Inferences

- To support migration/refill, show same-TID cross-L3 moves, a repeatable placement effect with equal work, and reduced crossings or load latency under fixed placement. To support ownership transfer or false sharing, trace fixed workers accessing the same cache-line address, map instructions and offsets to true or unrelated fields, then show a phase-level effect under a targeted layout or ownership change. Sample counts do not give exact fabric bytes. Independent workers can exchange a line while every TID stays put. Alternate placements also change effective cache capacity and frequency.
- A split placement that is slower with stationary workers weakens a migration explanation and points to communication, capacity, clocks or another resource. No repeatable difference means the run gives no evidence that affinity matters at that tested size. Per-window trace overhead or background work can hide a small effect.

### Gaps

- AMD's general uProf guide supports Windows profiling for Zen, but the research found no exact-SKU guarantee for the desired desktop Windows fabric or remote Modified-state event. No uProf CLI was on PATH or in the usual Program Files/AMD location. No driver, counter, cache-line sample or ETW trace was run for this research. Before collecting hardware counters, check version-specific driver, privileges and Hyper-V/VBS requirements. Keep current Windows security settings. If the metric is unavailable, report ETW placement and phase timing alone. [AMD uProf](https://www.amd.com/en/developer/uProf.html) · [AMD prerequisites](https://docs.amd.com/r/en-US/57368-uProf-user-guide/Prerequisites?contentId=wTrz_WeVIbohkfkxvaJANQ)
- Parallel Deep Research completed as `resp_989562d7-474e-4dbe-9d32-af4d21fdb0b7`. The request asked for high effort and the service returned medium. The research output was checked against AMD and Microsoft sources and the read-only host observations above.
