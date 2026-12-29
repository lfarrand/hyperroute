// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_device_select.hpp"

#include "kr/board_input.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <exception>
#include <iomanip>
#include <iterator>
#include <locale>
#include <numeric>
#include <set>
#include <sstream>
#include <utility>

namespace kr::ai {
namespace {

bool digest(std::string_view value) {
    return value.size() == 64 && value.find_first_not_of("0123456789abcdef") == value.npos;
}

bool valid(const Workload& w) {
    return digest(w.model_sha256) && digest(w.manifest_sha256) && !w.task.empty() && !w.precision.empty() &&
           w.input_size && w.memory_limit_bytes && !w.public_input.empty() &&
           std::all_of(w.tensor_bounds.begin(), w.tensor_bounds.end(), [](const auto& bound) {
               return !bound.first.empty() && std::isfinite(bound.second) && bound.second >= 0;
           });
}

std::string check_tensor(const Tensor& value, const Tensor* cpu, std::optional<double> bound) {
    if (cpu && value.shape != cpu->shape) return "shape mismatch";
    std::size_t count = 1;
    for (auto extent : value.shape) {
        if (!extent || extent > value.values.size() / count) return "invalid shape";
        count *= static_cast<std::size_t>(extent);
    }
    if (count != value.values.size()) return "invalid shape";
    for (std::size_t i = 0; i < count; ++i) {
        if (!std::isfinite(value.values[i])) return "nonfinite value";
        if (!cpu) continue;
        const double ref = cpu->values[i];
        if (std::abs(value.values[i] - ref) > bound.value_or(0.0001 + 0.001 * std::abs(ref)))
            return bound ? "tensor outside bound" : "score outside bound";
    }
    return {};
}

std::string check_output(const Workload& w, const Output& out, const Output* cpu) {
    if (auto error = check_tensor(out.scores, cpu ? &cpu->scores : nullptr, std::nullopt); !error.empty())
        return error;
    if (out.ids.size() != out.scores.values.size()) return "score ID count";
    std::set<std::string_view> ids;
    for (const auto& id : out.ids)
        if (id.empty() || !ids.insert(id).second) return "invalid stable ID";
    if (out.tensors.size() != w.tensor_bounds.size()) return "tensor set mismatch";
    for (const auto& [name, bound] : w.tensor_bounds) {
        const auto it = out.tensors.find(name);
        if (it == out.tensors.end()) return "missing tensor";
        if (auto error = check_tensor(it->second, cpu ? &cpu->tensors.at(name) : nullptr, bound); !error.empty())
            return error;
    }
    if (cpu) {
        if (out.ids != cpu->ids) return "ID mismatch";
        if (out.masks != cpu->masks) return "mask mismatch";
        if (out.verified_claims != cpu->verified_claims) return "claim mismatch";
        if (out.refusals != cpu->refusals) return "refusal mismatch";
        if (out.actions != cpu->actions) return "action order mismatch";
    }
    return {};
}

// A tolerance-based comparison is not transitive. Sort the CPU scores once. This also
// fixes the order of every overlapping interval, including chains of overlaps.
std::vector<std::string> replay(const Output& cpu) {
    std::vector<std::size_t> order(cpu.ids.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    const auto& scores = cpu.scores.values;
    std::sort(order.begin(), order.end(), [&](auto a, auto b) {
        return scores[a] == scores[b] ? cpu.ids[a] < cpu.ids[b] : scores[a] > scores[b];
    });
    std::vector<std::string> result;
    for (auto i : order) result.push_back(cpu.ids[i]);
    return result;
}

// Normalize before the dot product so a finite tensor near the double limit is safe.
bool aligned(const Tensor& value, const Tensor& reference) {
    const auto scale = [](const Tensor& t) {
        double peak = 0;
        for (double v : t.values) peak = std::max(peak, std::abs(v));
        return peak;
    };
    const double a = scale(value), b = scale(reference);
    if (!a || !b) return a == b;
    double dot = 0, left = 0, right = 0;
    for (std::size_t i = 0; i < value.values.size(); ++i) {
        const double x = value.values[i] / a, y = reference.values[i] / b;
        dot += x * y;
        left += x * x;
        right += y * y;
    }
    return dot >= 0.999 * std::sqrt(left * right);
}

std::string npu_parity(const Output& out, const Output& cpu) {
    if (replay(out) != replay(cpu)) return "rank mismatch";
    if (!aligned(out.scores, cpu.scores)) return "cosine mismatch";
    for (const auto& [name, tensor] : out.tensors)
        if (!aligned(tensor, cpu.tensors.at(name))) return "cosine mismatch";
    return {};
}

bool compatible(const NpuBackend& backend) {
    switch (backend.provider) {
    case NpuProvider::OnnxVitisAi: return backend.device.vendor == NpuVendor::AmdXdna;
    case NpuProvider::OnnxOpenVinoNpu: return backend.device.vendor == NpuVendor::IntelNpu;
    case NpuProvider::OnnxDirectMlNpu: return backend.device.vendor != NpuVendor::AppleAne;
    default: return false;  // QNN and Core ML are diagnostic tags only on these PCI devices.
    }
}

std::string_view status_name(NpuStatus status) {
    switch (status) {
    case NpuStatus::Ready: return "ready";
    case NpuStatus::DriverMissing: return "driver_missing";
    case NpuStatus::PermissionDenied: return "permission_denied";
    case NpuStatus::RuntimeUnavailable: return "runtime_unavailable";
    case NpuStatus::UnsupportedModel: return "unsupported_model";
    case NpuStatus::ParityFailed: return "parity_failed";
    }
    return "unknown";
}

void gate_npu(Trial& t, const Workload& w) {
    const auto& backend = *t.profile.npu;
    const auto& device = backend.device;
    if (device.status != NpuStatus::Ready) {
        t.npu_status = device.status;
        t.rejection = status_name(device.status);
    } else if (!compatible(backend) || backend.provider_version.empty() || t.cpu) {
        t.rejection = "runtime_unavailable";
    } else if (!backend.offline) {
        t.rejection = "network not disabled";
    } else if (w.format != ModelFormat::Onnx || w.workload_class == WorkloadClass::Generic ||
               device.architecture.empty() || device.architecture == "unknown" ||
               (w.workload_class == WorkloadClass::LocalLlm &&
                (!w.allow_npu_llm || !backend.supports_onnx_llm || !w.required_bytes))) {
        t.npu_status = NpuStatus::UnsupportedModel;
        t.rejection = "unsupported_model";
    } else if (w.required_bytes > std::min(t.profile.available_bytes, w.memory_limit_bytes)) {
        t.npu_status = NpuStatus::UnsupportedModel;
        t.rejection = "memory limit";
    }
}

Trial probe(const Runtime& runtime, const Workload& w) {
    Trial t;
    t.requested = runtime.id;
    t.cpu = runtime.cpu;
    if (!runtime.approved) t.rejection = "not approved";
    else if (runtime.id.empty() || !runtime.probe || !runtime.run) t.rejection = "incomplete runtime";
    else {
        try {
            t.profile = runtime.probe();
            const auto& p = t.profile;
            if (p.npu) gate_npu(t, w);
            if (!t.rejection.empty()) return t;
            if (p.hardware.empty() || p.driver.empty() || p.runtime.empty() || !digest(p.runtime_sha256))
                t.rejection = "incomplete profile";
            else if (p.software_driver && !runtime.cpu) t.rejection = "software driver";
            else if (!p.available_bytes) t.rejection = "no available memory";
        } catch (const std::exception&) {
            t.rejection = "probe failed";
        }
    }
    return t;
}

struct Measurements {
    std::vector<double> latency, transfer;
    std::optional<Output> warmup;
};

Sample invoke(const Runtime& runtime, Trial& trial, const Workload& w, std::string_view input,
              Phase phase, const Output* cpu, const DeviceSelector::Clock& now, Measurements* times = nullptr) {
    Sample sample;
    trial.npu_status = NpuStatus::RuntimeUnavailable;
    try {
        const auto start = times || trial.profile.npu ? now() : 0;
        sample = runtime.run(w, input, phase);
        if (times || trial.profile.npu) {
            const auto end = now();
            const auto elapsed = static_cast<std::uint64_t>(end) - static_cast<std::uint64_t>(start);
            if (end < start || (times && !elapsed)) trial.rejection = "invalid clock";
            else if (trial.profile.npu && elapsed > w.npu_timeout_ns) trial.rejection = "timeout";
            else if (times) {
                times->latency.push_back(static_cast<double>(elapsed));
                times->transfer.push_back(static_cast<double>(sample.transfer_ns));
            }
        }
    } catch (const std::exception&) {
        trial.rejection = "runtime failed";
        trial.observed_devices.clear();
        return {};
    }
    trial.observed_devices = sample.observed_devices;
    if (phase == Phase::Warmup) trial.cold_load_ns = sample.cold_load_ns;
    trial.peak_bytes = std::max(trial.peak_bytes, sample.peak_bytes);
    if (!sample.failure.empty()) trial.rejection = sample.failure;
    else if (sample.network_access) trial.rejection = "network access";
    else if (sample.observed_devices.empty()) trial.rejection = "missing operation trace";
    else if (std::any_of(sample.observed_devices.begin(), sample.observed_devices.end(),
                         [&](const auto& device) { return device != runtime.id; }))
        trial.rejection = "undeclared device";
    else if (!sample.peak_bytes || sample.peak_bytes > std::min(w.memory_limit_bytes, trial.profile.available_bytes))
        trial.rejection = "memory limit";
    else if (trial.rejection.empty()) {
        trial.rejection = check_output(w, sample.output, cpu);
        if (trial.profile.npu) {
            if (trial.rejection.empty()) trial.rejection = npu_parity(sample.output, *cpu);
            if (trial.rejection.empty() && times && sample.output != times->warmup)
                trial.rejection = "nondeterministic";
            trial.npu_status = trial.rejection.empty() ? NpuStatus::Ready : NpuStatus::ParityFailed;
        }
    }
    if (!trial.rejection.empty()) return {};
    return sample;
}

double median(std::vector<double>& values) {
    std::sort(values.begin(), values.end());
    return std::midpoint(values[(values.size() - 1) / 2], values[values.size() / 2]);
}

void choose(Selection& report, std::vector<Measurements>& times, const Workload& w) {
    const Trial* best = nullptr;
    const Trial* npu = nullptr;
    for (std::size_t i = 0; i < report.trials.size(); ++i) {
        auto& t = report.trials[i];
        if (!t.rejection.empty()) continue;
        auto& m = times[i];
        t.median_ns = median(m.latency);
        t.min_ns = m.latency.front();
        t.max_ns = m.latency.back();
        t.transfer_ns = median(m.transfer);
        t.units_per_second = static_cast<double>(w.input_size) * 1e9 / t.median_ns;
        // Trials are sorted by stable ID within the non-CPU candidates.
        if (t.profile.npu && w.workload_class != WorkloadClass::LocalLlm) {
            if (t.max_ns < report.trials.front().min_ns && (!npu || t.median_ns < npu->median_ns)) npu = &t;
            continue;
        }
        if (!best || t.median_ns < best->median_ns ||
            (t.median_ns == best->median_ns && t.requested < best->requested)) best = &t;
    }
    const auto& cpu = report.trials.front();
    if (npu) {
        report.selected = npu->requested;
        report.reason = "qualified ONNX NPU";
    } else if (best != &cpu && best->max_ns >= cpu.min_ns && cpu.max_ns >= best->min_ns) {
        report.selected = cpu.requested;
        report.reason = "not resolved";
    } else {
        report.selected = best->requested;
        report.reason = "lowest median";
    }
}

}  // namespace

DeviceProfile ai_device_profile(const gpu::Device& device, std::string runtime, std::string runtime_sha256,
                                std::uint64_t available_bytes, bool software_driver) {
    const auto field = [](const auto& text) {
        return std::string(std::begin(text), std::find(std::begin(text), std::end(text), '\0'));
    };
    return {field(device.name), field(device.driver), std::move(runtime), std::move(runtime_sha256),
            software_driver, device.flags.unified_memory == gpu::Flag::Yes, available_bytes};
}

DeviceProfile ai_device_profile(NpuBackend backend, std::string runtime, std::string runtime_sha256,
                                std::uint64_t available_bytes) {
    const auto& d = backend.device;
    return {d.hardware_id, d.driver, std::move(runtime), std::move(runtime_sha256), false, true,
            available_bytes, std::move(backend)};
}

DeviceSelector::DeviceSelector(Clock clock) : now_(std::move(clock)) {
    if (!now_) now_ = [] {
        using namespace std::chrono;
        return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
    };
}

Selection DeviceSelector::ai_device_select(const Workload& w, std::span<const Runtime> runtimes) {
    Selection report;
    auto stop = [&](std::string reason) {
        cache_.reset();
        report.reason = std::move(reason);
        for (auto& t : report.trials) {
            if (!t.rejection.empty()) continue;
            t.rejection = report.reason;
            t.npu_status = NpuStatus::RuntimeUnavailable;
        }
        return report;
    };
    if (!valid(w)) return stop("invalid workload");
    std::vector<const Runtime*> order;
    for (const auto& runtime : runtimes) order.push_back(&runtime);
    std::sort(order.begin(), order.end(), [](const auto* a, const auto* b) {
        return a->cpu != b->cpu ? a->cpu : a->id < b->id;
    });
    std::set<std::string_view> ids;
    for (const auto* runtime : order) {
        report.trials.push_back(probe(*runtime, w));
        ids.insert(runtime->id);
    }
    if (ids.size() != order.size()) return stop("duplicate device ID");
    if (order.empty() || !order.front()->cpu || !report.trials.front().rejection.empty() ||
        (order.size() > 1 && order[1]->cpu)) return stop("need one approved CPU");
    if (cache_ && cache_->workload == w && cache_->probes == report.trials) {
        report = cache_->selection;
        report.cache_hit = true;
        return report;
    }
    cache_.reset();
    auto probes = report.trials;
    std::vector<Measurements> times(order.size());
    Output reference;
    for (std::size_t i = 0; i < order.size(); ++i) {
        auto& t = report.trials[i];
        if (!t.rejection.empty()) continue;
        auto sample = invoke(*order[i], t, w, w.public_input, Phase::Warmup, i ? &reference : nullptr, now_);
        if (!i) {
            if (!t.rejection.empty()) return stop("CPU reference failed");
            reference = std::move(sample.output);
        } else if (t.profile.npu && t.rejection.empty()) {
            times[i].warmup = std::move(sample.output);
        }
    }
    for (unsigned round = 0; round < std::max(3u, w.rounds); ++round) {
        for (std::size_t j = 0; j < order.size(); ++j) {
            const auto i = round % 2 == 0 ? j : order.size() - 1 - j;
            auto& t = report.trials[i];
            if (!t.rejection.empty()) continue;
            invoke(*order[i], t, w, w.public_input, Phase::Measure, &reference, now_, &times[i]);
            if (t.cpu && !t.rejection.empty()) return stop("CPU comparison failed");
        }
    }
    choose(report, times, w);
    // Without a driver version there is no way to detect an in-place driver upgrade.
    if (std::none_of(probes.begin(), probes.end(), [](const Trial& t) {
            return t.profile.npu && t.profile.npu->device.driver_version.empty();
        })) cache_ = Cache{w, std::move(probes), report};
    return report;
}

Reply DeviceSelector::reply(const Workload& w, std::span<const Runtime> runtimes, std::string_view input) {
    Reply result;
    auto& report = result.selection;
    report = ai_device_select(w, runtimes);
    if (report.selected.empty()) return result;
    auto run = [&](Trial& t, const Output* reference) {
        const auto runtime = std::find_if(runtimes.begin(), runtimes.end(),
                                          [&](const Runtime& r) { return r.id == t.requested; });
        return invoke(*runtime, t, w, input, Phase::Reply, reference, now_);
    };
    auto& cpu = report.trials.front();
    auto reference = run(cpu, nullptr);
    if (cpu.rejection.empty() && report.selected != cpu.requested) {
        auto& device = *std::find_if(report.trials.begin(), report.trials.end(),
                                     [&](const Trial& t) { return t.requested == report.selected; });
        auto candidate = run(device, &reference.output);
        if (!device.rejection.empty()) {
            cache_.reset();
            report.selected = cpu.requested;
            report.reason = "CPU fallback";
            reference = run(cpu, nullptr);
        } else {
            // Do not expose a second, device-dependent order to the caller.
            candidate.output.scores = reference.output.scores;
            result.output = std::move(candidate.output);
        }
    }
    if (!cpu.rejection.empty()) {
        cache_.reset();
        report.selected.clear();
        report.reason = "CPU replay failed";
        return result;
    }
    result.ranked_ids = replay(reference.output);
    if (!result.output) result.output = std::move(reference.output);
    return result;
}

namespace {

std::string quoted_text(std::string_view text) {
    std::string out = "\"";
    constexpr char hex[] = "0123456789abcdef";
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') out += '\\';
        if (byte < 32) {
            out += "\\u00";
            out += hex[byte >> 4];
            out += hex[byte & 15];
        } else {
            out += c;
        }
    }
    return out + '"';
}

std::string_view provider_name(NpuProvider provider) {
    switch (provider) {
    case NpuProvider::OnnxVitisAi: return "onnx_vitis_ai";
    case NpuProvider::OnnxOpenVinoNpu: return "onnx_openvino_npu";
    case NpuProvider::OnnxDirectMlNpu: return "onnx_directml_npu";
    case NpuProvider::OnnxQnn: return "onnx_qnn";
    case NpuProvider::CoreMlAne: return "coreml_ane";
    default: return "none";
    }
}

std::string_view workload_name(WorkloadClass kind) {
    switch (kind) {
    case WorkloadClass::Embedding: return "embedding";
    case WorkloadClass::Routability: return "routability";
    case WorkloadClass::Placement: return "placement";
    case WorkloadClass::Repair: return "repair";
    case WorkloadClass::Portfolio: return "portfolio";
    case WorkloadClass::LocalLlm: return "local_llm";
    default: return "generic";
    }
}

void write_npu(std::ostream& out, const NpuBackend& backend, NpuStatus status,
               WorkloadClass workload, std::string_view rejection) {
    const auto& d = backend.device;
    const auto* vendor = d.vendor == NpuVendor::AmdXdna ? "amd_xdna" :
                         d.vendor == NpuVendor::IntelNpu ? "intel_npu" : "apple_ane";
    out << "{\"kind\":\"npu\",\"vendor\":" << quoted_text(vendor)
        << ",\"hardware_id\":" << quoted_text(d.hardware_id) << ",\"pci_id\":" << quoted_text(d.pci_id)
        << ",\"node\":" << quoted_text(d.node) << ",\"accessible\":" << (d.status == NpuStatus::Ready)
        << ",\"architecture\":" << quoted_text(d.architecture) << ",\"driver\":" << quoted_text(d.driver)
        << ",\"driver_version\":" << quoted_text(d.driver_version)
        << ",\"firmware_version\":" << quoted_text(d.firmware_version)
        << ",\"driver_status\":" << quoted_text(status_name(d.status))
        << ",\"provider\":" << quoted_text(provider_name(backend.provider))
        << ",\"provider_version\":" << quoted_text(backend.provider_version)
        << ",\"status\":" << quoted_text(status_name(status))
        << ",\"qualified\":" << (status == NpuStatus::Ready)
        << ",\"fallback_reason\":" << quoted_text(rejection)
        << ",\"workload_class\":" << quoted_text(workload_name(workload)) << ",\"eligible\":{";
    // A verdict applies to this model and workload only.
    for (auto kind : {WorkloadClass::Embedding, WorkloadClass::Routability, WorkloadClass::Placement,
                      WorkloadClass::Repair, WorkloadClass::Portfolio, WorkloadClass::LocalLlm}) {
        if (kind != WorkloadClass::Embedding) out << ',';
        out << quoted_text(workload_name(kind)) << ':' << (kind == workload && status == NpuStatus::Ready);
    }
    out << "}}";
}

}  // namespace

std::string npu_inventory_json(std::span<const NpuDevice> devices) {
    std::ostringstream out;
    out << std::boolalpha << "{\"schema_version\":1,\"npus\":[";
    bool first = true;
    for (const auto& device : devices) {
        if (!first) out << ',';
        first = false;
        const auto status = device.status == NpuStatus::Ready ? NpuStatus::RuntimeUnavailable : device.status;
        NpuBackend backend;
        backend.device = device;
        write_npu(out, backend, status, WorkloadClass::Generic, status_name(status));
    }
    out << "]}";
    return out.str();
}

std::string Selection::json(const Workload& w) const {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::boolalpha << std::setprecision(17)
        << "{\"model_sha256\":" << quoted_text(w.model_sha256)
        << ",\"manifest_sha256\":" << quoted_text(w.manifest_sha256)
        << ",\"public_input_sha256\":" << quoted_text(input_sha256(w.public_input))
        << ",\"task\":" << quoted_text(w.task) << ",\"precision\":" << quoted_text(w.precision)
        << ",\"input_size\":" << w.input_size << ",\"seed\":" << w.seed
        << ",\"memory_limit_bytes\":" << w.memory_limit_bytes << ",\"rounds\":" << std::max(3u, w.rounds)
        << ",\"selected\":" << quoted_text(selected) << ",\"reason\":" << quoted_text(reason)
        << ",\"cache_hit\":" << cache_hit << ",\"trials\":[";
    bool first = true;
    for (const auto& t : trials) {
        if (!first) out << ',';
        first = false;
        const auto& p = t.profile;
        out << "{\"requested\":" << quoted_text(t.requested) << ",\"cpu\":" << t.cpu
            << ",\"hardware\":" << quoted_text(p.hardware) << ",\"driver\":" << quoted_text(p.driver)
            << ",\"runtime\":" << quoted_text(p.runtime) << ",\"runtime_sha256\":" << quoted_text(p.runtime_sha256)
            << ",\"shared_memory\":" << p.shared_memory << ",\"available_bytes\":" << p.available_bytes
            << ",\"software_driver\":" << p.software_driver << ",\"observed_devices\":[";
        for (std::size_t i = 0; i < t.observed_devices.size(); ++i) {
            if (i) out << ',';
            out << quoted_text(t.observed_devices[i]);
        }
        out << "],\"rejection\":" << quoted_text(t.rejection) << ",\"cold_load_ns\":" << t.cold_load_ns
            << ",\"min_ns\":" << t.min_ns << ",\"median_ns\":" << t.median_ns << ",\"max_ns\":" << t.max_ns
            << ",\"units_per_second\":" << t.units_per_second << ",\"median_transfer_ns\":" << t.transfer_ns
            << ",\"peak_bytes\":" << t.peak_bytes;
        if (p.npu) {
            out << ",\"npu\":";
            std::string_view fallback = t.rejection;
            if (fallback.empty() && t.requested != selected) {
                const auto& cpu = trials.front();
                if (t.min_ns > cpu.max_ns) fallback = "slower than CPU";
                else if (t.max_ns >= cpu.min_ns) fallback = "CPU timing overlap";
                else fallback = "another device selected";
            }
            write_npu(out, *p.npu, t.npu_status, w.workload_class, fallback);
        }
        out << '}';
    }
    out << "]}";
    return out.str();
}

}  // namespace kr::ai
