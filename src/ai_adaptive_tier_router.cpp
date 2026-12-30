// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_adaptive_tier_router.hpp"

#include <algorithm>
#include <array>

#ifdef __APPLE__
#include <dlfcn.h>
#include <mach/mach.h>
#include <objc/message.h>
#include <sys/sysctl.h>
#endif

namespace kr::ai::adaptive {

Triage classify(std::string_view prompt, BoardContext b) {
    // Bound work even for pasted netlists. Treat an unexamined suffix as high
    // risk, never as evidence of a simple lookup. ASCII folding is locale-free.
    constexpr std::size_t limit = 8192;
    if (prompt.size() > limit) return {Tier::MoE, 0, 0, 100, 100, "oversized input"};
    bool safety = b.safety_critical, vision = b.digitization, rules = false, edit = false;
    bool many = b.sheets > 1 || b.nets_in_scope > 1 || b.tools > 1;
    bool emc = false, spice = false, thermal = false, eco = false, synthesis = false;
    std::array<char, limit> text;
    std::string_view previous;
    std::size_t start = 0;
    for (std::size_t i = 0; i <= prompt.size(); ++i) {
        char c = i < prompt.size() ? prompt[i] : ' ';
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            text[i] = c;
            continue;
        }
        if (i != start) {
            std::string_view word(text.data() + start, i - start);
            safety |= word == "mains" || word == "creepage" || word == "safety" || word == "isolation" ||
                      (previous == "high" && word == "voltage");
            vision |= word == "digitize" || word == "digitise" || word == "pinout" || word == "datasheet" ||
                      word == "derating" || word == "bga";
            emc |= word == "emc" || word == "emi";
            spice |= word == "spice" || word == "ngspice";
            thermal |= word == "thermal";
            eco |= word == "eco";
            synthesis |= word == "synthesis";
            rules |= word == "rule" || word == "rules" || word == "drc" || word == "clearance";
            edit |= word == "edit" || word == "route" || word == "reroute" || word == "change" ||
                    word == "move" || word == "rename" || word == "connect" ||
                    (previous == "single" && word == "net");
            many |= word == "sheets" || (previous == "multi" && word == "sheet");
            previous = word;
        }
        start = i + 1;
    }
    const unsigned domains = emc + spice + thermal + eco;
    // Fixed priority resolves mixed intents. Scope alone cannot turn a hover
    // on a multi-sheet board into a synthesis task.
    const unsigned task = domains ? 55 : vision ? 50 : rules ? 35 : edit ? 25 : 5;
    const unsigned scope = domains > 1 || many || synthesis ? 25 : prompt.size() > 1024 ? 15 : 0;
    const unsigned risk = safety ? 80 : 0;
    const unsigned total = std::min(100u, task + scope + risk);
    const Tier tier = total >= 80 ? Tier::MoE : total >= 45 ? Tier::Pro : total >= 20 ? Tier::Fast : Tier::Lite;
    return {tier,
            task,
            scope,
            risk,
            total,
            safety    ? "safety critical"
            : domains ? "engineering synthesis"
            : vision  ? "datasheet extraction"
            : rules   ? "rule explanation"
            : edit    ? "net edit"
                      : "lookup"};
}

namespace {
Bytes subtract(Bytes a, Bytes b) {
    return a > b ? a - b : 0;
}

#ifdef __APPLE__
// Resolve Metal at runtime so the otherwise portable C++ target has no
// framework link requirement. Retain the framework for the process lifetime.
bool metal_limits(Memory& m) {
    static auto* lib = dlopen("/System/Library/Frameworks/Metal.framework/Metal", RTLD_LOCAL | RTLD_LAZY);
    if (!lib) return false;
    auto create = reinterpret_cast<id (*)()>(dlsym(lib, "MTLCreateSystemDefaultDevice"));
    auto selector = reinterpret_cast<SEL (*)(const char*)>(dlsym(lib, "sel_registerName"));
    auto send = dlsym(lib, "objc_msgSend");
    if (!create || !selector || !send) return false;
    id device = create();
    if (!device) return false;
    auto bytes = reinterpret_cast<Bytes (*)(id, SEL)>(send);
    m.working_set = bytes(device, selector("recommendedMaxWorkingSetSize"));
    m.allocated = bytes(device, selector("currentAllocatedSize"));
    m.unified = reinterpret_cast<BOOL (*)(id, SEL)>(send)(device, selector("hasUnifiedMemory"));
    reinterpret_cast<void (*)(id, SEL)>(send)(device, selector("release"));
    return m.unified && m.working_set;
}
#endif
} // namespace

Memory probe_apple_memory(Bytes viewport, Bytes kicad) {
    Memory m;
    m.viewport = viewport;
    m.kicad = kicad;
#ifdef __APPLE__
    std::size_t size = sizeof(m.total);
    if (sysctlbyname("hw.memsize", &m.total, &size, nullptr, 0) || !metal_limits(m)) return {};
    vm_statistics64_data_t stats{};
    auto count = static_cast<mach_msg_type_number_t>(HOST_VM_INFO64_COUNT);
    const auto host = mach_host_self();
    auto result = host_statistics64(host, HOST_VM_INFO64, reinterpret_cast<host_info64_t>(&stats), &count);
    mach_port_deallocate(mach_task_self(), host);
    // Mach gives separate totals for inactive and anonymous pages. Assume
    // every anonymous page is inactive before crediting any file cache.
    // Never count active file pages, compressed pages or swap as headroom.
    if (result == KERN_SUCCESS) {
        const Bytes inactive_files = subtract(stats.inactive_count, stats.internal_page_count);
        m.available = (Bytes(stats.free_count) + inactive_files) * vm_page_size;
    }
#endif
    return m;
}

Bytes reference_peak(Tier t, Quant q, unsigned context) {
    // Rounded-up MiB including quantization metadata. All MoE experts reside
    // in memory even though only a subset is active for an individual token.
    constexpr Bytes weights[][4] = {{3500, 1900, 1500, 1200},
                                    {8200, 4300, 3400, 2600},
                                    {16384, 8704, 6656, 5120},
                                    {61440, 32768, 25600, 18432}};
    constexpr Bytes kv_kib[] = {128, 160, 192, 256};
    if (t < Tier::Lite || t > Tier::MoE || q < Quant::BF16 || q > Quant::Q4_K_M || context < 4096 ||
        context > 65536)
        return 0;
    return (weights[int(t)][int(q)] + 768) * MiB + kv_kib[int(t)] * 1024 * context;
}

std::optional<Plan> select_plan(Tier target, Memory m, unsigned desired, ManualOverride manual,
                                const Peak& peak) {
    if (manual.pin) target = *manual.pin;
    if (!peak || target < Tier::Lite || target > Tier::MoE || desired < 4096) return {};
    const Bytes free = std::min({m.total, m.available, subtract(m.working_set, m.allocated)});
    const Bytes margin = std::max(512 * MiB, free / 10);
    const Bytes budget = subtract(subtract(subtract(free, m.viewport), m.kicad), margin);
    if (!budget) return {};
    for (int i = int(target); i >= (manual.pin ? int(target) : 0); --i) {
        const Tier tier = Tier(i);
        for (unsigned ctx = 65536; ctx >= 4096; ctx /= 2) {
            if (ctx > desired) continue;
            for (Quant q : {Quant::BF16, Quant::Q8_0, Quant::Q6_K, Quant::Q4_K_M}) {
                const Bytes bytes = peak(tier, q, ctx);
                if (bytes && bytes <= budget)
                    return Plan{tier, q, ctx, bytes, budget, 0, tier <= Tier::Fast ? 4u : 0u};
            }
        }
    }
    return {};
}

void ProgressQueue::post(Progress event) noexcept {
    const auto n = written_.load(std::memory_order_relaxed);
    if (n < events_.size()) {
        events_[n] = event;
        written_.store(n + 1, std::memory_order_release);
    }
}

void ProgressQueue::drain(const std::function<void(Progress)>& callback) {
    while (read_ < written_.load(std::memory_order_acquire))
        callback(events_[read_++]);
}

Outcome run_session(Triage triage, const Host& h, GpuArbiter& gpu, const CancelToken& token,
                    ProgressQueue& progress, ManualOverride manual, unsigned desired) {
    Tier target = manual.pin.value_or(triage.target);
    Stage stage = Stage::Started;
    try {
        for (;;) {
            if (token.cancelled()) return Outcome::Cancelled;
            Feedback feedback;
            Tier active;
            {
                GpuArbiter::Lease lease(gpu);
                if (!lease) return Outcome::Busy;
                // Re-probe under the lease, including after every unload. An
                // escalation may never silently reload the lower tier.
                const auto pin = stage == Stage::Started ? manual : ManualOverride{target};
                auto plan = select_plan(target, h.probe(), desired, pin, h.peak);
                if (token.cancelled()) return Outcome::Cancelled;
                if (!plan) return Outcome::MemoryRefused;
                active = plan->tier;
                progress.post({stage, active});
                feedback = h.run(*plan, token);
            }
            if (token.cancelled()) return Outcome::Cancelled;
            if (feedback.confidence_permille > 1000) return Outcome::WorkerFailed;
            if (manual.pin || active == Tier::MoE) break;
            if (feedback.safety_escalation)
                stage = Stage::Safety;
            else if (feedback.tool_calls > 1)
                stage = Stage::MultiTool;
            else if (feedback.confidence_permille < 700)
                stage = Stage::LowConfidence;
            else
                break;
            target = active == Tier::Pro || stage == Stage::Safety ? Tier::MoE : Tier::Pro;
        }
        // No inference result can opt out of a checker or short-circuit it.
        const bool cpu = h.verify_cpu();
        const bool kicad = h.verify_kicad();
        const bool spice = h.verify_ngspice();
        if (token.cancelled()) return Outcome::Cancelled;
        return cpu && kicad && spice ? Outcome::Verified : Outcome::VerificationFailed;
    } catch (...) {
        return token.cancelled() ? Outcome::Cancelled : Outcome::WorkerFailed;
    }
}
} // namespace kr::ai::adaptive
