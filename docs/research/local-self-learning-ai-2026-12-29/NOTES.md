# Local AI for circuit design

**29 December 2026.** We checked HyperRoute at `ded6a73a63985a4822b5fcc1af73958e324caea8`.
[Phase BX](../../PLAN.md#620-supervise-one-offline-ai-worker-per-project) adds 15 open items.
The first useful comparison is a verified example against the same question without that example.
A faster model that cites the wrong pin fails this comparison.

## Research record

Both runs used Parallel CLI with processor `ultra` and text output.
The archive preserves the supplied prompts and report text.
Only the Windows line ends changed to LF. The SHA-256 values below identify the archived reports.

- [Prompt 1](PROMPT-01.txt) and [report 1](REPORT-01.md) cover the worker, hardware, memory and adapters.
  Run `trun_a9856c037042402897e2b0eb0fb41662`.
  SHA-256 `22f887201549fa5ef208ffb131870d978c9c65d43fececbdf969ec3c867ad45d`.
- [Prompt 2](PROMPT-02.txt) and [report 2](REPORT-02.md) cover placement, routing and repair.
  Run `trun_a9856c0370424028abbc67349716e071`.
  SHA-256 `4590ce453095647744f4febb88abcda1cb94b62a71ec14a1b7e61050ff584b0a`.

The reports give research leads. We checked the primary sources below on 2026-12-29.
A date beside a paper gives its issue, publication or revision date. A live manual can change after the access date.
A license for code does not grant rights to boards, documents, weights or model output.
We used no third-party implementation, dataset or model in HyperRoute.

## Gap analysis for items 1 to 619

We compared the item table and numbered sections for all 619 items.
We searched the sections for model, memory, retrieval, GPU, feedback, placement, routing, repair and verification work.
We checked the nearest matches against the source and the [earlier portfolio review](../parallel-deep-research-2026-12-16/REPORT-09-auto-configuration-learning.md).
The earlier exclusion of a learned default route policy still applies.

| Earlier work | Evidence at the base revision | New work only |
|---|---|---|
| 286, 295, 430, 587 | The offline tests and process supervisor exist. `CpuModel.predict` in [the local helper](../../../tools/local_circuit_llm.py) starts an isolated interpreter per arm. | 620 gives one owner control of a resident AI worker. It reuses the supervisor. |
| 206 to 217, 296, 589 | [Native GPU modules](../../../experiments/native_gpu/README.md) dispatch router kernels. [Core ML](../../../tools/local_circuit_coreml.py) and [GPU comparisons](../../../tools/local_circuit_gpu.py) use the word model. | 621 and 622 qualify real model operations and select a device per workload. Router capability alone cannot qualify an AI runtime. |
| 409, 434, 441, 472, 481, 587 | Item 409 removed the server. [The CLI](../../../tools/design_query_mcp.py) retains six queries. [The bridge](../../../src/circuit_advisor_bridge.cpp) checks a footprint and its pads before and after each call. [Part advice](../../../tools/ai_part_class_suggest.py) uses a separate service. | 623 adds local dialogue with a finite set of IDs and independent checks at each turn. The assistant uses no server or remote fallback. |
| 157, 388, 412, 481, 586, 604 | [CircuitMemory](../../../tools/circuit_memory.py) checks canonical graphs, evidence and grants. Item 604 concerns linked design blocks. | 624 adds immediate hybrid retrieval of episodes and document pages. It never copies a design block. |
| 45, 404 to 406, 513, 515, 558 to 568, 590, 597, 598 | These items cover solvers, measurements, verification, local clearance and rule explanations. [Review records](../../../tools/review_record.py) compare findings. | 625 binds decisions to independent checks and grants. It adds no solver, waiver or neural substitute for physics. |
| 206, 209, 553 | [Wave columns](../../../src/cli.cpp) give net, search and expansion counts. Item 206 still requires window detail. [Conflict cells](../../../include/kr/conflict_replay.hpp) contain grid indices. | 626 builds graphs and time-ordered labels. A cell cannot describe a legal trace. A wave total cannot supply a cell label. |
| 46, 49, 61, 175, 217, 299, 350, 509, 552 | Placement rules and short route trials already exist. | 627 predicts risk before routing. Item 628 compares initial positions and learned costs with the same full trials. |
| 11, 55, 78, 134, 135, 280, 549 | [The portfolio](../../../src/variant_portfolio.cpp) has a fixed selector and five additional arms. Item 549 prices the via span. | 629 freezes joint proposals for separate attempts. Item 630 ranks available arms from verified family results. The default route and final selector stay intact. |
| 53, 64, 74, 149, 236, 502, 548, 553 | A repair queue, draft, replay and [post-refill repair](../../../src/drc_refill_repair.cpp) exist. | 631 ranks regions and legal trial actions. It adds no new repair move. |
| 134, 586 to 589 | [The evaluator](../../../tools/local_circuit_eval.py) compares three arms on two task types. It has family checks, revocation and rollback. | 632 and 633 compare real adapters, preferences and synthetic cases. Item 634 extends the promotion gate to all model types and their dependent artifacts. |

Items 587 to 589 remain in progress. Item 587 still owns the first real model comparison.
The [bridge contract](../../../include/kr/circuit_advisor_bridge.hpp) already carries separate revision and selection identities.

The trigram limits are 1,024 words, 4,096 triples and 16 output words.
The default adapter budget is 4,096 bytes. These limits describe the control. They do not size a transformer.

## Direct checks of project documentation and licenses

- [llama.cpp build guide](https://raw.githubusercontent.com/ggml-org/llama.cpp/master/docs/build.md), [CPU options](https://raw.githubusercontent.com/ggml-org/llama.cpp/master/ggml/CMakeLists.txt), [SYCL](https://raw.githubusercontent.com/ggml-org/llama.cpp/master/docs/backend/SYCL.md) and [OpenCL](https://raw.githubusercontent.com/ggml-org/llama.cpp/master/docs/backend/OPENCL.md).
  The build has separate CPU, Metal, CUDA, HIP, Vulkan, SYCL and OpenCL paths.
  The OpenCL guide concentrates on Adreno and some Intel devices.
  A driver alone gives no assurance of model support.
  The [llama.cpp license](https://raw.githubusercontent.com/ggml-org/llama.cpp/master/LICENSE) and [ggml license](https://raw.githubusercontent.com/ggml-org/ggml/master/LICENSE) specify MIT.

- [Grammar guide](https://raw.githubusercontent.com/ggml-org/llama.cpp/master/grammars/README.md).
  The converter accepts a subset of JSON Schema. It can omit unsupported constraints without notice.
  Restrict the grammar to local IDs. Check the result again outside the decoder.
  For example, two valid IDs can identify a pin and an unrelated part.

- [MLX memory model](https://raw.githubusercontent.com/ml-explore/mlx/main/README.md) and [MLX LM adapter guide](https://raw.githubusercontent.com/ml-explore/mlx-lm/main/mlx_lm/LORA.md).
  MLX arrays share memory. MLX LM offers LoRA and QLoRA for specific model families.
  The [MLX license](https://raw.githubusercontent.com/ml-explore/mlx/main/LICENSE) and [MLX LM license](https://raw.githubusercontent.com/ml-explore/mlx-lm/main/LICENSE) specify MIT.
  A local file and a successful inference do not establish support for a gradient step.

- [Faiss description](https://raw.githubusercontent.com/facebookresearch/faiss/main/README.md) and [MIT license](https://raw.githubusercontent.com/facebookresearch/faiss/main/LICENSE).
  Normalized vectors permit cosine comparisons by dot product.
  Use a full scan as the recall control before any approximate index.
  No library choice follows from this survey.

- [KiCad 10.0.9 release, 2026-12-12](https://www.kicad.org/blog/2026/12/KiCad-10.0.9-Release/), [CLI manual](https://docs.kicad.org/10.0/en/cli/cli.html) and [licenses](https://www.kicad.org/about/licenses/).
  The DRC command supports a zone refill. Compare complete reports before and after each change.
  The program uses GPL-3.0-or-later. The manuals permit GPL-3.0-or-later or CC BY 3.0 or later.
  The [mesh manual](https://docs.openems.de/en/stable/concepts/mesh.html) identifies unit and resolution risks for field results.
  A clean DRC report cannot establish EMC compliance.

## Direct checks of vendor documents

- Microsoft lists [execution providers](https://onnxruntime.ai/docs/execution-providers/) for CUDA, Core ML, OpenVINO, DirectML and MIGraphX.
  The [ROCm notice](https://onnxruntime.ai/docs/execution-providers/ROCm-ExecutionProvider.html) records removal of that provider in 1.23.
  HIP in another runtime remains a separate choice. [DirectML](https://onnxruntime.ai/docs/execution-providers/DirectML-ExecutionProvider.html) receives maintenance.
  [CUDA](https://onnxruntime.ai/docs/execution-providers/CUDA-ExecutionProvider.html) needs compatible libraries. ONNX Runtime uses the [MIT license](https://raw.githubusercontent.com/microsoft/onnxruntime/main/LICENSE).

- Intel describes [OpenCL driver use](https://docs.openvino.ai/2025/openvino-workflow/running-inference/inference-devices-and-modes/gpu-device.html) for the OpenVINO GPU plugin.
  OpenVINO uses [Apache-2.0](https://raw.githubusercontent.com/openvinotoolkit/openvino/master/LICENSE).
  Check the actual SYCL device and Level Zero driver separately.
  Neither OpenCL nor Level Zero appears as a direct provider in the Microsoft list that we checked.

- AMD lists the RX 9070 XT and RX 7900 XTX in the ROCm 7.2.1 [Windows](https://rocm.docs.amd.com/projects/radeon-ryzen/en/latest/docs/compatibility/compatibilityrad/windows/windows_compatibility.html) and [Linux](https://rocm.docs.amd.com/projects/radeon-ryzen/en/latest/docs/compatibility/compatibilityrad/native_linux/native_linux_compatibility.html) tables.
  The Windows note limits the claim to specific components.
  The [10.2.0 matrix](https://rocm.docs.amd.com/en/latest/compatibility/compatibility-matrix.html) names specific Radeon 780M systems with `gfx1103`.
  Check the exact processor, OS and driver. A 780M result cannot qualify every integrated GPU.

- Apple defines [permitted units](https://developer.apple.com/tutorials/data/documentation/coreml/mlcomputeunits.json) and describes [performance reports](https://developer.apple.com/videos/play/wwdc2024/10161/) at WWDC24.
  CPU and ANE permission still permits CPU execution.
  Record the observed device for each operation. Record unknown when a trace cannot identify the device.
  Shared memory does not eliminate the memory limit.

- [Apple GPU course](https://developer.apple.com/videos/play/wwdc2024/10160/), [NVIDIA LoRA](https://docs.nvidia.com/nemo/rl/guides/lora) and [AMD adaptation](https://developer.amd.com/playbooks/pytorch-finetuning) describe specific software paths.
  [PyTorch reproducibility, 2026-11-20](https://docs.pytorch.org/docs/main/notes/randomness.html) warns about differences across devices and releases.
  These sources give no universal parity guarantee. Check SDK and driver terms before distribution.
  No vendor document grants rights to the proposed weights.

## Peer-reviewed papers

We checked the papers or abstracts at the links below. We did not repeat the experiments.
Treat each article as reference material. Do not assume reuse rights for code or data from a paper.

### PCB evidence

- [FanoutNet, AAAI, 2023-06-26](https://api.crossref.org/works/10.1609/aaai.v37i7.26030).
  The publisher abstract in Crossref describes a CNN, attention and a policy for fanout.
  Its industrial result measures that workflow. It cannot predict completion on the HyperRoute boards.

- [TRouter, IEEE TCAD, October 2023](https://www.cse.cuhk.edu.hk/~byu/papers/J94-TCAD2023-TRouter.pdf).
  The authors use a temperature estimate to guide detours and via locations.
  Item 625 requires an independent thermal check for a thermal claim.

- [Vassallo and Bajada, DATE, March 2024](https://past.date-conference.com/proceedings-archive/2024/DATA/1040_pdf_upload.pdf).
  The authors use nine seed circuits with three to twelve components each.
  Their [project](https://raw.githubusercontent.com/LukeVassallo/RL_PCB/main/README.md) uses an [MIT license](https://raw.githubusercontent.com/LukeVassallo/RL_PCB/main/LICENSE) for code.
  Compare proposed positions after legalization and full routing. Count board families separately from their variants.

- [GPCB Routing, IEEE TCAD](https://gc.sjtu.edu.cn/~wkqian/papers/Chen_Tu_Wang_Zheng_Liu_Bai_He_Qian_GPCB_Routing_Generative_Pre-Trained_Transformers_Based_Printed_Circuit_Board_Routing_Method.pdf), [April 2025 issue](https://api.crossref.org/works/10.1109/TCAD.2024.3486241).
  The authors predict local tokens from a flow representation.
  A token cannot establish continuous clearance. Item 629 limits the model to trial parameters.

- [PCBRouteNet, IEEE TVLSI, January 2026](https://doi.org/10.1109/TVLSI.2025.3600764) and
  [world-model PCB routing, Expert Systems with Applications, 2026-05](https://doi.org/10.1016/j.eswa.2026.131424).
  We checked only the [first publication record](https://api.crossref.org/works/10.1109/TVLSI.2025.3600764) and [second publication record](https://api.crossref.org/works?query.title=Automation%20of%20PCB%20autorouting%20via%20world-model&rows=1).
  We did not verify the completion percentages or dataset rights.

### IC methods for a PCB experiment

- [RoutePlacer, KDD, 2024-08-24](https://doi.org/10.1145/3637528.3671895), [author abstract](https://arxiv.org/abs/2406.02651) and [publication record](https://api.crossref.org/works/10.1145/3637528.3671895).
  The graph joins geometry with connectivity. IC overflow differs from a clean PCB connection.
  Use the method as a hypothesis for item 627.

- [Net order, IJCAI, August 2025](https://www.ijcai.org/proceedings/2025/1055), DOI `10.24963/ijcai.2025/1055`.
  The authors report extra cost for feature and order generation. The largest case still has violations.
  Compare complete attempts under equal limits. Measure proposal cost separately.

- [Offline RL, DATE, 2026-04-20](https://doi.org/10.23919/DATE69613.2026.11539594), [publication record](https://api.crossref.org/works?query.title=Accelerating%20Detailed%20Routing%20Convergence%20through%20Offline%20Reinforcement%20Learning&rows=1) and [author abstract](https://arxiv.org/abs/2512.03594).
  The authors select cost weights to reduce iterations on IC cases.
  This result gives no PCB speed estimate. Item 631 requires a control with a fixed queue.

### Model updates and evaluation

- [LoRA, ICLR, 2022-04-01](https://www.microsoft.com/en-us/research/publication/lora-low-rank-adaptation-of-large-language-models/) freezes the base weights.
  [QLoRA, NeurIPS 2023](https://proceedings.neurips.cc/paper_files/paper/2023/hash/1feb87871436031bdc0f2beaa62a049b-Abstract-Conference.html) uses a frozen four-bit base.
  [DPO, NeurIPS 2023](https://proceedings.neurips.cc/paper_files/paper/2023/hash/a85b405ed65c6477a4fe8302b5e06ce7-Abstract-Conference.html) uses preference pairs.
  The [QLoRA manuscript](https://arxiv.org/abs/2305.14314) and [DPO manuscript](https://arxiv.org/abs/2305.18290) specify CC BY 4.0.
  Neither paper certifies a proposed board fix.

- [Off-policy Bandits with Deficient Support, KDD, 2020-08-20](https://api.crossref.org/works/10.1145/3394486.3403139) and [author abstract](https://arxiv.org/abs/2006.09438).
  A log can omit an action for a given context. Do not assign a reward to that action.
  Use complete trials or retain the fixed selector.

- [Model collapse, Nature, 2024-07-24](https://api.crossref.org/works/10.1038/s41586-024-07566-y), CC BY 4.0.
  Recursive synthetic data can remove rare cases from the distribution.
  Preserve real examples and check rare faults on each update. No safe universal synthetic fraction follows from this paper.

## Open experiments and preprints

- [PCB graph placement experiment](https://raw.githubusercontent.com/elcruzo/learned-pcb-placement/main/README.md), [MIT license](https://raw.githubusercontent.com/elcruzo/learned-pcb-placement/main/LICENSE).
  We counted four reductions in half-perimeter wire length in twelve rows.
  On `stickhub` the length fell from 1125.9 to 1022.1. The total cost rose from 1127.8 to 1757.3.
  A single proxy can select the wrong layout.

- [CircuitNet](https://raw.githubusercontent.com/circuitnet/CircuitNet/main/README.md), [BSD-3-Clause for code](https://raw.githubusercontent.com/circuitnet/CircuitNet/main/LICENSE), describes IC congestion and DRC tasks.
  [MAGNet, 2025-06-08](https://arxiv.org/abs/2506.07126), CC BY 4.0 for the manuscript, combines tiles and a graph.
  Compare the GBDT, raster CNN and GNN on identical PCB families. Do not import IC data.

- [PCBWorld, revision 6, 2026-12-27](https://arxiv.org/abs/2607.05915) describes interactive feedback from a PCB engine.
  The [project](https://raw.githubusercontent.com/LGAI-Research/PCBWorld/main/README.md) separates the [BSD-3-Clause environment](https://raw.githubusercontent.com/LGAI-Research/PCBWorld/main/LICENSE) from the GPLv3 engine.
  [CADET, revision 2, 2026-12-20](https://arxiv.org/abs/2611.16913) describes synthetic demonstrations.
  The [project terms](https://raw.githubusercontent.com/LGAI-Research/CADET/main/README.md) separate [BSD-3-Clause code](https://raw.githubusercontent.com/LGAI-Research/CADET/main/LICENSE) from restricted checkpoints.
  Both projects specify noncommercial terms for their published checkpoints and output.
  We checked the manuscripts only as preprints. We did not verify the stated 2027 conference acceptances.

## Limits and proposed decisions

Report 1 cites an older PCB manual. Use the KiCad 10.0 manual and the 10.0.9 executable.

Report 2 proposes a score tolerance. Item 622 adopts that value only for normalized scores.
It gives no tolerance for geometry, IDs or accepted actions. The CPU resolves uncertain ranks.
Check original session bytes without normalization.

The proposed 1,000-example fixture and the 95th percentile define a repeatable test for the 10 ms target.
No local measurement establishes that target or a preferred accelerator.
We did not check Vulkan gradient support, an ANE trace, model conversion fidelity or memory use on the named devices.
No paper establishes a gain from a bandit, GBDT, GNN, CNN or adapter on HyperRoute.
Keep the original control if any safety gate fails or the sample cannot support a conclusion.
