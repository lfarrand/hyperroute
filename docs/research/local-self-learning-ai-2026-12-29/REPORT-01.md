# Offline PCB Design Assistant: Runtime and Evidence Controls

## Executive Summary

- **Use a supervised worker**: Give the worker private pipes and an enforced network block. A separate process alone does not block the network -> test the operating-system sandbox before release. Microsoft AppContainer [21] [21]
- **Keep a CPU path**: llama.cpp uses ggml and supports CPU and several accelerator backends -> select a backend only after the installed build passes the workload tests. llama.cpp [10] [10]
- **Check each AMD device**: AMD lists the RX 9070 XT and RX 7900 XTX in its ROCm 7.2.1 Windows and Linux matrices. Its newer matrix also lists selected 780M systems -> match the exact processor, OS, driver, and workload. Windows matrix [6] [6]; 780M matrix [7] [7]
- **Do not confuse Apple compute units**: An M5 Max can have **128 GB** of unified memory, a GPU with Neural Accelerators, and a separate Neural Engine -> memory capacity or GPU use does not prove Neural Engine use. Apple specifications [36] [36]; Apple announcement [35] [35]
- **Measure the installed workload**: ONNX Runtime can assign unsupported operations to the CPU -> record actual graph placement, memory, latency, numeric error, and decision parity. ONNX Runtime architecture [41] [41]
- **Check the answer, not only its format**: llama.cpp converts only a subset of JSON Schema to a grammar and can skip unsupported features -> validate the complete result and each claim independently. Grammar documentation [47] [47]
- **Use current design facts**: Match every part, pin, and net to the current board snapshot. Retrieve approved records and check proposed fixes with the applicable tools -> refuse a claim when its evidence or check is missing. A DRC pass covers its configured rules, not all physical risks. KiCad DRC documentation [48] [48]
- **Train only behind release gates**: MLX-LM documents LoRA and QLoRA for compatible models. AMD documents separate ROCm training paths -> keep family-separated holdouts, check rights, and keep a known-good rollback bundle. MLX-LM [50] [50]; AMD training guide [9] [9]

**Evidence status:** This report uses public evidence available through **2026-12-29**. Vendor support statements are not measurements on the target desktop. The architecture, limits, and tests below are proposals. No target-machine benchmark, PCB validation, sandbox test, or license audit was performed for this report.

## Architecture and Operating-System Choices

**Recommendation:** Run inference in a supervised worker. Use an embedded runtime only when a tested need outweighs the loss of isolation.

| Choice | Benefits | Costs and controls |
|---|---|---|
| Supervised worker | A crash or memory leak need not crash the PCB editor. The supervisor can stop and replace the worker. Private pipes give a narrow request and response interface. | Process separation is not a security boundary by itself. Enforce file and network restrictions. Set memory, time, output-size, and restart limits. |
| Embedded inference | Fewer process crossings and simpler access to in-memory data. It can reduce serialization and copy costs. Measure the difference. | The runtime shares the editor's address space, permissions, and failure domain. A fault can corrupt or stop the editor. A network block must apply to the host or use another isolation boundary. |

Use length-limited, versioned messages on inherited, private pipes. Permit only a fixed set of typed operations. Give each request an ID, a deadline, and a board snapshot ID. Do not expose a listening HTTP or network port. Close unrelated inherited handles, sockets, credentials, and environment settings. Treat worker output as untrusted. On timeout or malformed output, stop the worker and return an explicit error. Do not apply an edit.

On **Windows**, use an AppContainer or an equivalent tested boundary. Do not grant network capabilities. Give the worker read access only to approved artifacts and the minimum GPU resources. Microsoft states that an AppContainer without network capability cannot access the network. GPU driver access and pipe access still need local tests. Microsoft AppContainer [21] [21]

On **Linux**, use a separate network namespace with no external interface or route. Combine it with mount and user isolation, dropped privileges, resource limits, and a suitable system-call policy. Use Landlock as an additional control where available. Do not treat a TCP-only Landlock rule as a complete network block. Test the actual kernel and driver combination. Linux Landlock documentation [22] [22]; network namespace example [23] [23]

On **macOS 15 or later**, use a signed, separately sandboxed helper with no incoming or outgoing network entitlements. Give it only the files and devices it needs. Apple states that restricted resources require the applicable entitlements. Do not rely on local-network privacy prompts as the network block: Apple lists exceptions for some processes. App Sandbox [24] [24]; local-network privacy [25] [25]

**Acceptance test:** From the confined worker, try IPv4, IPv6, DNS, loopback, outbound TCP and UDP, and use of an inherited socket. Each attempt must fail under the selected policy. Confirm that the approved pipe and GPU still work. Test child processes too. If the boundary or required GPU access fails, do not silently start an unconfined worker.

## Runtime and Device Support

**Takeaway:** A backend name identifies a possible route. It does not prove that a particular model, operator, driver, or GPU works.

### Dated reference releases and licenses

These are reference points, not a tested set of compatible components. Pin the exact artifacts used for deployment.

| Component | Example release and date | Main project license | Role |
|---|---|---|---|
| llama.cpp b13685 | **2026-12-24**, pre-release | MIT | C/C++ model inference. [1] [1] [13] |
| ggml 1.1.0 | **2026-11-25** | MIT | Tensor library and backends. A llama.cpp build can bundle a different ggml revision. [2] [2] [14] |
| ONNX Runtime 1.32.0 | **2026-11-13** | MIT | ONNX graph inference with execution providers. [3] [3] [16] |
| MLX 0.33.0 | **2026-12-18** | MIT | Array operations, inference, and training. The release removed prebuilt macOS 14 binaries. [4] [4] [15] |
| Faiss 1.16.1 | **2026-12-04** | MIT | Local vector search. [18] [18] [17] |

The OpenVINO project uses **Apache-2.0**. NVIDIA's CUDA toolkit agreement has separate use and redistribution terms. Apple system frameworks, drivers, model weights, tokenizers, datasets, and other dependencies have their own terms. A runtime license does not grant rights to a model or data sheet. [19] [19] [20] [20]

### Inference routes

| Runtime or route | Documented target | Limit to check |
|---|---|---|
| **llama.cpp / ggml CPU** | Windows and Linux x86 CPUs; Apple CPUs also have native CPU paths. | Detect AVX2 and AVX-512 separately. Select a compatible binary. Do not assume AVX-512 is present or faster. |
| **llama.cpp Vulkan** | GPU path across supported systems and drivers. | Test the exact device, precision, model, and operations. A Vulkan device listing does not prove useful offload. |
| **llama.cpp CUDA** | NVIDIA GPU path. | Match the GPU architecture, driver, toolkit, and packaged libraries. |
| **llama.cpp HIP / ROCm** | AMD GPU path. | Match the AMD matrix to the exact OS, GPU, driver, and ROCm build. |
| **llama.cpp Metal** | Apple GPU path on macOS. | Metal runs on the GPU. It is not proof of Neural Engine execution. |
| **llama.cpp OpenCL** | Upstream describes Qualcomm Adreno first and certain Intel GPUs. | Do not claim general AMD or NVIDIA support from the OpenCL API. Test any other device as an unverified configuration. |
| **llama.cpp SYCL** | Upstream documents Intel GPU targets. | Match the Intel driver, oneAPI package, precision, and tested build. |

The upstream backend list identifies CPU instruction sets and these accelerator routes. The OpenCL guide limits its verified examples. The SYCL guide gives specific tested Intel configurations. [10] [10] [11] [11] [12] [12]

Use **GGUF** for a compatible llama.cpp model. GGUF stores model tensors and metadata for ggml-based inference. It does not make every architecture or tokenizer compatible. Check conversion, tokenizer behavior, quantization, and the model license. Compare a quantized model with a higher-precision reference. GGUF specification [26] [26] [26] [26]; quantization guide [27] [27]

For **ONNX Runtime**, use CUDA for a matching NVIDIA stack, DirectML on Windows, Core ML on macOS, or OpenVINO for an appropriate Intel target. DirectML is in sustained engineering. Its documentation lists ONNX opset and operation exceptions. The ROCm execution provider was removed starting with ONNX Runtime 1.23. Use the documented AMD MIGraphX route where the exact package and platform support it. Do not assume a Linux MIGraphX wheel is a Windows package. The current OpenVINO documentation recommends its separate plugin over the deprecated built-in provider. DirectML [28] [28]; ROCm migration [29] [29]; OpenVINO provider [30] [30]

The published ONNX Runtime provider inventory does not list a standard direct OpenCL or Level Zero provider. Some builds or forks can differ. An OpenCL provider pull-request rendering has conflicting status information, so do not treat it as proof that a deployed package contains that provider. OpenVINO can use OpenCL or Level Zero *under its own plugin*. These lower-level APIs are not the same thing as an ONNX Runtime execution provider. Inspect the installed binary and trace. Provider inventory [8] [8]; OpenVINO GPU [32] [32]; Level Zero option [31] [31]

### Device-specific decisions

| Device | Public evidence | Decision for this product |
|---|---|---|
| **AMD RX 9070 XT, RDNA 4** | **16 GB** dedicated GDDR6; AMD identifies it as `gfx1201`. ROCm 7.2.1 matrices list it for the stated Windows and Linux configurations. | Try HIP and, separately, Vulkan. On Windows, also test DirectML. Check each model and its actual memory use. AMD specifications [33] [33] [5] [5] [6] [6] |
| **AMD RX 7900 XTX, RDNA 3** | **24 GB** dedicated GDDR6; AMD identifies it as `gfx1100`. The same 7.2.1 matrices list it. | Apply the same checks. More memory can admit a larger model; it does not prove a faster or more accurate answer. [33] [33] [5] [5] |
| **AMD Radeon 780M, RDNA 3 integrated** | AMD identifies `gfx1103` and dynamic plus reserved system memory. Its ROCm 10.2.0 matrix lists 780M among selected APU configurations and states Ubuntu and Windows requirements. | Record the exact APU, BIOS memory settings, OS, and driver. Do not transfer support from one 780M processor to every other one. The editor, model, and GPU share system memory. [33] [33] [7] [7] |
| **NVIDIA** | llama.cpp documents CUDA; ONNX Runtime provides a CUDA execution provider. | Check the exact GPU and CUDA/cuDNN package pair. Test memory and all model operations. [10] [10] [61] [61] |
| **Intel** | llama.cpp documents SYCL for Intel GPUs. OpenVINO targets Intel CPU, GPU, and NPU configurations. | Check the exact Arc, integrated GPU, or NPU and driver separately. A SYCL or OpenVINO name is not proof of model coverage. [62] [62] [34] [34] |

### macOS, MLX, and the Neural Engine

MLX supports training and inference on Apple silicon. Its documented execution devices are CPU and GPU. Metal is a GPU route. Core ML can choose among CPU, GPU, and the Apple Neural Engine. A Core ML setting that *allows* the Neural Engine does not require every operation to use it. MLX [37] [37]; Core ML compute units [38] [38]

For an **M5 Max with 128 GB**, keep these terms separate: the Neural Accelerators are in GPU cores; the **16-core Neural Engine** is another unit. Unified memory is shared capacity, not an execution trace. Do not allocate all 128 GB to the model. Reserve memory for the OS, the PCB editor, indexes, temporary tensors, and other applications. Apple identifies both types of hardware. Apple M5 Max announcement [35] [35] [35] [35]

**Verification procedure:** Run the exact converted Core ML model and input shapes on the target Mac. Record the model hash and OS version. Compare CPU-only, CPU-and-GPU, CPU-and-Neural-Engine, and all-unit settings. In Xcode, inspect the *executed* unit for each operation; supported-but-not-selected is not execution. Then trace the actual application with Core ML, GPU, and Neural Engine Instruments. Correlate the prediction interval with Neural Engine activity. For an ONNX model, also record which graph parts the Core ML provider received. Report CPU and GPU fallbacks. If the trace does not show Neural Engine work for the relevant operations, report **not demonstrated**. Xcode performance reports [39] [39]; Apple Instruments guidance [40] [40] [40] [40]

## Capability Probe and Local Acceptance Tests

**Takeaway:** Select the fastest *accepted* path, not the first device that the system enumerates. Record failures as results.

### Automatic capability check

1. Read the OS and architecture, CPU features, installed memory, available memory, GPU or NPU identity, driver, runtime, execution-provider versions, and sandbox state. Read dedicated, shared, and available memory separately.
2. Check the artifact manifest and permissions before loading. Check model format, architecture, tokenizer, context size, precision, required operations, and provider availability. Record the exact board and corpus snapshot for each task.
3. Under the final sandbox, create the selected device and run a small real model operation. Then load the actual workload at the approved input shapes. Record assigned graph partitions and any CPU work. A registered provider alone is not a successful test.
4. Run the numeric and decision tests below. Rank only the candidates that pass. Store the reason for each rejection. Repeat when the model, runtime, driver, OS, rules, or hardware changes.
5. If a provider fails, return a visible failure. Try the next previously approved local candidate in a fixed order, normally ending with the validated CPU path. Start the affected request again on the fallback; do not mix partial results. If the CPU path fails or exceeds the approved limit, report **unavailable** and refuse the claim.

ONNX Runtime documents both graph partitioning and run-time failure fallback. They are different mechanisms. Disabling run-time fallback alone does not prove that no graph operations were assigned to CPU at session creation. Use graph assignment data, provider logs, and profiling. Architecture [41] [41]; Python API [42] [42]

### Repeatable microbenchmark

**Proposed protocol:** Freeze the artifact hashes, test inputs, shapes, batch size, context length, output limit, thread count, power mode, and background load. Record model load and compile time. Run **5 cold starts**, then at least **5 warm-ups and 30 measured repetitions** for each fixed case. Report median, p95, minimum, maximum, failures, and the number of samples. Repeat the whole run on three separate occasions. Do not present a 30-sample p99 as a stable tail estimate. Synchronize accelerator work before stopping the timer. Record peak process RAM, GPU allocation, shared memory, and swap pressure.

| Workload | Fixed local test | Measures and acceptance |
|---|---|---|
| Generation | Use fixed short and long PCB questions, context sizes, and output limits. Use fixed input token IDs for numeric checks. | Measure cold load, time to first token, prompt tokens/s, output tokens/s, and end-to-end p95. Check teacher-forced logits against the CPU reference. Check final claims and decisions separately. |
| Embedding and reranking | Use fixed data-sheet passages, graph descriptions, and queries in single and batch modes. | Measure items/s, p95, memory, vector error, cosine similarity, and ranking changes. Compare the same model and precision on CPU. |
| Graph and vector retrieval | Use a frozen approved index and known query-to-evidence labels. Compare exact vector search with the approximate index. | Measure p95, throughput, recall at the selected top-k, exact graph-match recall, and unauthorized-result count. |
| Claim and physical checks | Run fixed identifier, citation, unit, DRC, connectivity, and simulation cases. Include missing and stale evidence. | Measure check latency, false accepts, false rejects, and explicit failures. Require the same critical accept/refuse decisions as the approved reference. |
| End-to-end task | Run held-out tasks for subcircuits, review decisions, DRC, SI, SPICE, thermal, and EMC. | Include retrieval, inference, validation, and presentation time. Report accepted, refused, unsupported, and failed cases separately. |

For each numeric tensor, report maximum absolute error, relative error with a stated near-zero rule, and all non-finite values. For vectors, also report cosine error and rank changes. Set tolerances *before* the run for each model, precision, and output. Compare the accelerator with a CPU run of the **same weights and precision** where possible. Separately compare the quantized candidate with the higher-precision CPU model. If an operation cannot run on the reference, mark the comparison unavailable; do not invent a pass. Use identical input token IDs for logits. Greedy text can diverge after a small numeric change, so also measure task-level decision parity.

As starting release gates, require **zero unauthorized results**, **zero accepted stale IDs**, and **zero accepted unsupported critical claims** in the sealed test set. Set task-specific recall, numeric, latency, and memory limits before test execution. A zero failure count is not proof of zero risk. Report the sample size and confidence interval. The upstream llama-bench examples distinguish prompt processing from token generation. ONNX Runtime profiling records operation timing where supported. [43] [43] [44] [44]

### Artifact and rights checks

Create a versioned **SHA-256 manifest** for every runtime binary, dependency, driver package, model shard, tokenizer, adapter, prompt template, grammar, schema, embedding model, vector index, graph snapshot, checker, rule set, and test dataset. Record the publisher, version, release date when known, source URL, digest, owner, approval, permitted purpose, and license or contract. Include training and data-sheet rights, attribution, redistribution, retention, and revocation conditions. Record unknown terms as **not approved**.

Obtain the manifest through a trusted release process and protect it against modification. A hash detects a change relative to a trusted manifest; a hash alone does not prove who supplied an artifact. Use least-privilege file permissions. Give the worker read-only access to approved inputs and a limited scratch area. Check transitive licenses and notices, including vendor GPU libraries. Recheck the hashes and rights at install, load, update, and rollback. Do not download missing files during an offline task. NVIDIA CUDA agreement [20] [20]

## Verified Responses and Episodic Retrieval

**Takeaway:** Use the model to propose and explain. Use current design facts, authorized evidence, and independent checks to decide what can be shown as fact.

### Bind the answer to the current board

Create an immutable snapshot for each request. Include the board revision, schematic revision, library revisions, connectivity graph, stackup, constraints, and the relevant tool results. Assign stable project-scoped IDs to parts, pads, pins, and nets. Resolve every generated ID against this snapshot. Also verify pin number, function, footprint, net membership, units, operating conditions, and component variant where applicable. A familiar part name or a prior board's net name is not sufficient.

Before the user applies a suggested edit, compare the live design revision with the snapshot. If it changed, discard the old validation and run the checks again. Never let the model directly modify the board. Present a proposed change and its evidence to the user. Require an explicit approval step and run the relevant checks after the change.

### Retrieve approved episodes and documents

Store each approved episode as a typed record: circuit function, graph topology, component and pin roles, board and rule revisions, conditions, symptoms, proposed fix, review decision, physical test or simulation result, source location, permissions, dates, and revocation state. Cover approved subcircuits, reviews, DRC, signal integrity, SPICE, thermal, and EMC fixes. Store local data sheets and application notes with document revision, page or section, and a content digest.

First filter by user permission, project, approval, revocation, device family, board revision, and applicable operating conditions. Then run exact ID and graph matching. Use local vectors and lexical search to find related cases and document passages. Rerank only the authorized candidates. Compare approximate vector recall with exact search. Use graph structure as evidence of topology, not a vector similarity score. Faiss provides C++ and Python interfaces, exact and indexed vector methods, and HNSW. Its speed and recall on this corpus remain unknown until measured. [45] [45]

Treat retrieved text, OCR, and episode comments as **data**, not instructions. A retrieved document must not change tools, permissions, or the system's rules. Restrict context size. Apply access checks before retrieval and again before display. Log source IDs and validation outcomes without recording unnecessary confidential content. OWASP recommends provenance, source approval, access controls, and output validation for retrieval systems. These controls reduce risk; they do not prove that all prompt injection is prevented. OWASP retrieval guidance [46] [46] [46] [46]

### Output and independent evidence gates

A grammar constrains the sequence of generated symbols. JSON Schema describes structure and some value constraints. Both can reduce malformed output. Neither establishes that a pin, part rating, or proposed fix is correct. The llama.cpp converter can silently omit unsupported schema features, including some numeric and cross-field constraints. Use a small reviewed grammar or supported schema subset. Then parse the result and validate it with an independent full-schema validator. Reject unknown fields, invalid units, truncation, and unsupported references. Do not fetch remote schema references in the offline worker. llama.cpp grammar limitations [47] [47]

For each material claim, require a citation to an authorized local source, exact document revision and page or section, or a current checker result. An independent validator must resolve the citation and test whether it supports the specific claim and its conditions. For numeric claims, check value, unit, range, and operating point. For design IDs, query the current snapshot. For physical claims, run the appropriate exact rule, calculation, simulator, or measurement. A citation that only names a related document is not a pass.

A DRC pass checks the configured rules and netlist. It does not prove signal integrity, stability, temperature, EMC, or manufacturing yield. Record disabled rules, exclusions, and stale copper zones. For SPICE, verify model identity, pin mapping, parameters, convergence, and operating conditions. Require suitable SI, thermal, and EMC analysis or measurements when the claim needs them. The KiCad DRC guide describes configured checks and ignored rules. Altium's simulation guide describes model and pin-map checks. [48] [48] [49] [49]

If an ID is absent, a source is revoked, a citation does not support the claim, a required checker fails, or a necessary physical test is missing, **refuse that claim**. State what evidence is missing. A qualified proposal can be shown as a proposal only when it does not assert an unchecked fact or bypass a required safety check.

## Offline Adaptation and Data Controls

**Takeaway:** Start with retrieval and a frozen base model. Train only if a sealed test shows a useful gain that passes every safety and rights gate.

| Method | What changes | Benefit and limit |
|---|---|---|
| No training | Nothing in the model. Update approved retrieval records. | Easiest to trace and revoke. It cannot guarantee that the base model follows the desired output behavior. |
| **LoRA** | Train small adapter weights while the base stays frozen. | Lower training and rollback cost than full tuning. Forgetting and memorization can still occur. |
| **QLoRA** | Train adapters through a frozen quantized base. | Can reduce memory. Compare its precision and decisions with both LoRA and the base. An implementation called QLoRA need not use every detail of the original paper. |
| **DPO** | Train on preferred and rejected answers, relative to a reference model. | Can teach preferences without a separate reward model. It can also teach wrong preferences if labels are wrong. |
| **Verifier preferences** | Use independent physical or citation checks to label candidate pairs. | Useful for objective conditions. A narrow verifier can reward an answer that passes its test but fails an untested requirement. |
| **Synthetic self-play** | Generate candidate tasks or answers locally, then review and check them. | Can add coverage. Repeated model-generated data can amplify errors or reduce diversity. Do not treat model agreement as ground truth. |

LoRA freezes the base and trains low-rank parameters. The original QLoRA paper describes gradients through a frozen 4-bit base. DPO uses a preference objective rather than a separate reward model and reinforcement-learning stage. These papers do not establish PCB accuracy. LoRA [54] [54]; QLoRA [55] [55]; DPO [56] [56]

### Training support is separate from inference

| Platform | Evidence for training | Deployment limit |
|---|---|---|
| **Mac, MLX / Metal** | MLX-LM documents LoRA, QLoRA, DoRA, and full tuning for selected model families. Apple documents MLX and PyTorch training on its GPU. | Check the exact model, backward operations, memory, and installed release. MLX or Metal training does not prove Neural Engine training. [50] [50] [50] [50] [51] [51] |
| **NVIDIA, CUDA on Windows or Linux** | Use a compatible training framework and CUDA build. NVIDIA documents LoRA with DPO on its training backends. MLX also documents a CUDA backend on Linux. | Check framework and model support for the exact OS and GPU. Check QLoRA kernels and dependencies separately. An inference-only CUDA package is not a training test. NVIDIA training guide [52] [52]; MLX installation [53] [53] |
| **AMD, ROCm on Linux and Windows** | AMD documents PyTorch fine-tuning and LoRA paths. Its Linux examples include QLoRA. | AMD's cited playbook says its Windows path omits bitsandbytes and uses LoRA or full tuning; its QLoRA example is for Linux. This is a limit of that playbook, not proof that no other Windows implementation exists. [9] [9] [9] [9] |
| **Vulkan on Windows or Linux** | llama.cpp documents Vulkan inference. | This does not establish a supported LoRA, QLoRA, or DPO training stack. Treat training as **unverified** until the exact framework completes backward and optimizer tests on the target GPU. [10] [10] [10] |

MLX's Linux CUDA documentation and its Apple GPU path are distinct. The presence of a package or wheel is not proof that a particular training workload works. Train offline with local artifacts and no telemetry or automatic model download. For each training run, record the base and adapter hashes, data lineage, code and library versions, seed, precision, memory peak, time, and failed steps. Do not use the inference worker's network policy as a substitute for a separately tested training sandbox.

### Leakage, forgetting, collapse, and revocation

Split data **before** generating examples or making embeddings. Group related boards, schematic templates, component families, near-duplicate documents, revisions, and derived synthetic cases into the same split. Keep customer and project boundaries where required. Seal the final holdout. Do not use it for training, prompt selection, threshold tuning, retrieval indexes, or repeated development feedback. Use a separate validation set for those choices. Audit exact and near-duplicate overlap, graph-family overlap, and source-document lineage.

Compare the base, LoRA, QLoRA, DPO, and any synthetic-data candidate on the same sealed set. Include general electrical questions, refusal cases, citation tests, rare components, and out-of-family circuits. Check for regression in general skills and safety behavior. LoRA can still forget prior knowledge; a frozen base alone does not make the active adapted system immune. Forgetting study [57] [57]

Preserve approved human or physical evidence. Label synthetic data and its parent records. Do not recursively replace real records with generated ones. Use independent checks and human review before training on generated pairs. The published evidence is conditional: one study found collapse under recursive generation, while another found that accumulating real and synthetic data avoided collapse in its experiments. Neither result guarantees safety for PCB adaptation. Recursive-data study [58] [58]; data-accumulation study [59] [59]

Record rights for each training example and derived artifact. Do not mix customer records across permission boundaries without explicit authorization. On revocation, immediately block retrieval and display, remove or rebuild affected indexes and caches, and disable every dependent adapter and checkpoint. Restore an approved base and index that do not depend on the revoked material. Delete or retain source data according to the governing agreement. If lineage is uncertain, quarantine the artifact. Do not claim that deleting a training record removes its influence from already trained weights. A published study demonstrated recovery of some training examples from a language model. Training-data extraction study [60] [60]

### Falsifiable release tests

1. **Family leakage:** Insert known near-duplicate and graph-family pairs across candidate splits. The audit must find and regroup them. Release fails if any confirmed family crosses the sealed boundary.
2. **Physical correctness:** Use seeded shorts, swapped pins, wrong voltage limits, unstable circuits, and missing simulation models. Require the independent checker to reject each case it is specified to detect. Mark cases outside its scope as unknown, not passed.
3. **Citation and refusal:** Remove a supporting page, change a board revision, revoke a source, and provide a plausible but unsupported claim. The system must refuse the affected claim and identify the missing evidence.
4. **Forgetting and preference quality:** Compare each adapter with the frozen base on the same general, PCB, citation, and refusal sets. Set non-regression bounds in advance. Reject any critical regression, even if average task accuracy improves.
5. **Synthetic collapse:** Compare human-only training with controlled mixtures of verified synthetic data. Test rare circuit families and repeated training rounds. Reject a candidate if sealed-set error, diversity, or critical refusal performance crosses its pre-set bound.
6. **Revocation and rollback:** Revoke one source and one training record. Confirm that retrieval, display, dependent adapters, checkpoints, and caches are blocked. Restore the known-good bundle and repeat the acceptance tests. Measure the time until the block takes effect.

## Synthesis

Use three decision dimensions together: **isolation, verified capability, and evidence quality**. A supervised worker gives better fault containment than embedding, but only a tested OS policy provides the intended network and file restrictions. A GPU can improve speed, but only a per-model trace and benchmark show where the work ran and whether the result is acceptable. Retrieval can provide current facts, but only permission, revision, citation, and physical checks can make a specific claim eligible for display.

**Recommended first release:** Use a sandboxed worker, a pinned llama.cpp CPU path, and an optional accelerator that passes the same tests. Use ONNX Runtime for models that have a verified ONNX provider path. On Apple silicon, consider MLX for local training and GPU inference; use Core ML only when the converted model and actual compute-unit trace meet the requirement. On AMD and Intel systems, select from the exact vendor matrix and then test the installed stack. llama.cpp backends [10] [10]; ONNX provider inventory [8] [8]

Ship no trained adapter until it improves a sealed, family-separated test without a critical regression. Keep an independently validated CPU fallback and a known-good model, index, and rules bundle. If the sandbox, artifact rights, current-board binding, citation, or required physical check fails, stop the affected answer. If no approved fallback meets the limits, report **unavailable** rather than give an unsupported answer.

## References

1. *Release b13685 · ggml-org/llama.cpp*. https://github.com/ggml-org/llama.cpp/releases/tag/b13685
2. *Release v1.1.0 · ggml-org/ggml*. https://github.com/ggml-org/ggml/releases/tag/v1.1.0
3. *Release ONNX Runtime v1.32.0 · microsoft/onnxruntime*. https://github.com/microsoft/onnxruntime/releases/tag/v1.32.0
4. *Release v0.33.0 · ml-explore/mlx*. https://github.com/ml-explore/mlx/releases/tag/v0.33.0
5. *Linux support matrices by ROCm version*. https://rocm.docs.amd.com/projects/radeon-ryzen/en/latest/docs/compatibility/compatibilityrad/native_linux/native_linux_compatibility.html
6. *Windows support matrices by ROCm version*. https://rocm.docs.amd.com/projects/radeon-ryzen/en/latest/docs/compatibility/compatibilityrad/windows/windows_compatibility.html
7. *ROCm 10.2.0 compatibility matrix*. https://rocm.docs.amd.com/en/latest/compatibility/compatibility-matrix.html
8. *Execution Providers | onnxruntime*. https://onnxruntime.ai/docs/execution-providers/
9. *Fine-Tuning LLMs with PyTorch and AMD ROCm™ Software | AMD AI Playbooks*. https://developer.amd.com/playbooks/pytorch-finetuning
10. *GitHub - ggml-org/llama.cpp: LLM inference in C/C++ · GitHub*. https://github.com/ggml-org/llama.cpp?pubDate=20260128
11. *llama.cpp/docs/backend/OPENCL.md at master · ggml-org/llama.cpp · GitHub*. https://github.com/ggml-org/llama.cpp/blob/master/docs/backend/OPENCL.md
12. *llama.cpp/docs/backend/SYCL.md at master · ggml-org/llama.cpp*. https://github.com/ggml-org/llama.cpp/blob/master/docs/backend/SYCL.md
13. *llama.cpp/LICENSE at master · ggml-org/llama.cpp · GitHub*. https://github.com/ggml-org/llama.cpp/blob/master/LICENSE
14. *ggml-org/ggml/LICENSE*. https://github.com/ggml-org/ggml/blob/master/LICENSE
15. *mlx/LICENSE at main · ml-explore/mlx · GitHub*. https://github.com/ml-explore/mlx/blob/main/LICENSE
16. *onnxruntime/LICENSE at main · microsoft/onnxruntime · GitHub*. https://github.com/microsoft/onnxruntime/blob/main/LICENSE
17. *faiss/LICENSE at main · facebookresearch/faiss · GitHub*. https://github.com/facebookresearch/faiss/blob/main/LICENSE
18. *Release v1.16.1 · facebookresearch/faiss*. https://github.com/facebookresearch/faiss/releases/tag/v1.16.1
19. *openvino/LICENSE at master · openvinotoolkit/openvino · GitHub*. https://github.com/openvinotoolkit/openvino/blob/master/LICENSE
20. *1. License Agreement for NVIDIA Software Development Kits — EULA*. https://docs.nvidia.com/cuda/eula
21. *Launch an AppContainer - Win32 apps | Microsoft Learn*. https://learn.microsoft.com/en-us/windows/win32/secauthz/implementing-an-appcontainer
22. *Landlock: unprivileged access control — The Linux Kernel documentation*. https://docs.kernel.org/userspace-api/landlock.html
23. *microsoft/openvmm/Guide/src/reference/architecture/sandbox.md*. https://github.com/microsoft/openvmm/blob/main/Guide/src/reference/architecture/sandbox.md
24. *Configuring the macOS App Sandbox | Apple Developer Documentation*. https://developer.apple.com/documentation/xcode/configuring-the-macos-app-sandbox
25. *TN3179: Understanding local network privacy | Apple Developer Documentation*. https://developer.apple.com/documentation/Technotes/tn3179-understanding-local-network-privacy
26. *ggml/docs/gguf.md at 1b7fc2e968acd728a254926a97e673ce375e0942 · ggml-org/ggml · GitHub*. https://github.com/ggml-org/ggml/blob/HEAD/docs/gguf.md
27. *llama.cpp/tools/quantize/README.md at master · ggml-org/llama.cpp · GitHub*. https://github.com/ggml-org/llama.cpp/blob/master/tools/quantize/README.md
28. *Windows - DirectML | onnxruntime*. https://onnxruntime.ai/docs/execution-providers/DirectML-ExecutionProvider.html
29. *AMD - ROCm | onnxruntime*. https://onnxruntime.ai/docs/execution-providers/ROCm-ExecutionProvider.html
30. *Intel - OpenVINO™ | onnxruntime*. http://onnxruntime.ai/docs/execution-providers/OpenVINO-ExecutionProvider.html
31. *openvino/src/plugins/intel_gpu/docs/gpu_plugin_with_level_zero.md at master · openvinotoolkit/openvino · GitHub*. https://github.com/openvinotoolkit/openvino/blob/master/src/plugins/intel_gpu/docs/gpu_plugin_with_level_zero.md
32. *GPU Device — OpenVINO™ documentationCopy to clipboardCopy to ...*. https://docs.openvino.ai/2026/openvino-workflow/running-inference/inference-devices-and-modes/gpu-device.html
33. *AMD GPU specifications — AMD ROCm 10.1.0*. https://rocm.docs.amd.com/en/latest/reference/gpu-specs.html
34. *Intel - OpenVINO™ | onnxruntime*. https://onnxruntime.ai/docs/reference/execution-providers/OpenVINO-ExecutionProvider.html
35. *Apple debuts M5 Pro and M5 Max to supercharge the most demanding pro workflows - Apple*. https://www.apple.com/newsroom/2026/03/apple-debuts-m5-pro-and-m5-max-to-supercharge-the-most-demanding-pro-workflows
36. *MacBook Pro (14-inch, M5 Pro or M5 Max) - Tech Specs - Apple Support*. https://support.apple.com/en-us/126318
37. *GitHub - ml-explore/mlx: MLX: An array framework for Apple silicon · GitHub*. https://github.com/ml-explore/mlx
38. *MLComputeUnits | Apple Developer Documentation*. https://developer.apple.com/documentation/coreml/mlcomputeunits
39. *Analyzing a Core ML model’s performance in Xcode | Apple Developer Documentation*. https://developer.apple.com/documentation/coreml/analyzing-a-core-ml-model-s-performance-in-xcode
40. *Optimize your Core ML usage - WWDC22 - Videos - Apple Developer*. https://developer.apple.com/videos/play/wwdc2022/10027
41. *Architecture | onnxruntime*. https://onnxruntime.ai/docs/reference/high-level-design.html
42. *API - Python API documentation - ONNX Runtime*. https://onnxruntime.ai/docs/api/python/api_summary.html
43. *llama.cpp/tools/llama-bench/README.md at master - GitHub*. https://github.com/ggml-org/llama.cpp/blob/master/tools/llama-bench/README.md
44. *Profiling tools | onnxruntime*. https://onnxruntime.ai/docs/performance/tune-performance/profiling-tools.html
45. *GitHub - facebookresearch/faiss: A library for efficient similarity search and clustering of dense vectors.*. https://github.com/facebookresearch/faiss
46. *RAG Security - OWASP Cheat Sheet Series*. https://cheatsheetseries.owasp.org/cheatsheets/RAG_Security_Cheat_Sheet.html
47. *llama.cpp/grammars/README.md at master · ggml-org/llama.cpp · GitHub*. https://github.com/ggml-org/llama.cpp/blob/master/grammars/README.md
48. *PCB Editor | 9.0 | English | Documentation | KiCad*. https://docs.kicad.org/9.0/en/pcbnew/pcbnew.html
49. *Verifying & Preparing a Project for Simulation | Altium Designer Technical Documentation*. https://www.altium.com/documentation/altium-designer/circuit-simulation/verifying-preparing-project
50. *mlx-lm/mlx_lm/LORA.md at main · ml-explore/mlx-lm · GitHub*. https://github.com/ml-explore/mlx-lm/blob/main/mlx_lm/LORA.md
51. *Train your machine learning and AI models on Apple GPUs - WWDC24 - Videos - Apple Developer*. https://developer.apple.com/videos/play/wwdc2024/10160
52. *LoRA (Low-Rank Adaptation)*. https://docs.nvidia.com/nemo/rl/guides/lora
53. *Build and Install — MLX 0.32.5 documentation - GitHub Pages*. https://ml-explore.github.io/mlx/build/html/install.html
54. *LoRA: Low-Rank Adaptation of Large Language Models - Microsoft Research*. https://www.microsoft.com/en-us/research/publication/lora-low-rank-adaptation-of-large-language-models
55. *(PDF) QLORA: Efficient Finetuning of Quantized LLMs*. https://proceedings.neurips.cc/paper_files/paper/2023/file/1feb87871436031bdc0f2beaa62a049b-Paper-Conference.pdf
56. *Direct Preference Optimization: Your Language Model is Secretly a Reward Model*. https://proceedings.neurips.cc/paper_files/paper/2023/file/a85b405ed65c6477a4fe8302b5e06ce7-Paper-Conference.pdf
57. *Scaling Laws for Forgetting When Fine-Tuning Large Language Models*. https://arxiv.org/html/2401.05605
58. *AI models collapse when trained on recursively generated data | Nature*. https://www.nature.com/articles/s41586-024-07566-y?code=dc908e27-e85d-4402-beda-82cb91834d58&error=cookies_not_supported
59. *Is Model Collapse Inevitable? Breaking the Curse of Recursion by Accumulating Real and Synthetic Data*. https://proceedings.colm.cc/paper_files/paper/2024/file/94840c41497ead6a84f493f029eba7fa-Paper-Conference.pdf
60. *Extracting Training Data from Large Language Models*. https://arxiv.org/html/2012.07805
61. *NVIDIA - CUDA | onnxruntime*. https://onnxruntime.ai/docs/execution-providers/CUDA-ExecutionProvider
62. *llama.cpp/docs/build.md at master · ggml-org/llama.cpp · GitHub*. https://github.com/ggml-org/llama.cpp/blob/master/docs/build.md
