#include "kr/gpu_placer.hpp"

#include "kr/floorplan_check.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <random>
#include <stdexcept>

#ifdef KR_GPU_PLACER
#include <vulkan/vulkan_raii.hpp>
#endif

namespace kr {
namespace {

// Use board-local coordinates in um. Each record has the layout of a shader vec4.
// Keep all indices below 2^24 so that a float can store each index exactly.
struct Record {
    float x, y, z, w;
};

struct Step {
    unsigned count, input, output;
    float gamma, density_weight, step, width, height;
};
static_assert(sizeof(Record) == 16 && sizeof(Step) == 32);

using Data = std::vector<Record>;

float narrow(double value) {
    if (!std::isfinite(value) || std::abs(value) > std::numeric_limits<float>::max())
        throw std::invalid_argument("The placement data exceed the range of the shader.");
    return static_cast<float>(value);
}

Data prepare(const PlacerBoard& board, const FloorplanSpec& floorplan, const GpuPlacerOptions& options,
             Step& step) {
    const auto& opt = options.placement;
    const auto box = board.outline_bbox();
    step.width = narrow(box.x1 - box.x0);
    step.height = narrow(box.y1 - box.y0);
    step.gamma = narrow(opt.lse_gamma_um);
    const double cell = std::min(step.width, step.height) / 16.0;
    step.density_weight = narrow(cell * opt.density_weight);
    if (cell <= 0 || step.gamma <= 0) throw std::invalid_argument("The grid or the smoothing length is zero.");

    const auto n = board.parts.size();
    std::size_t pins = 0;
    for (const auto& part : board.parts) pins += part.pins.size();
    if (n * (2 + 2 * options.starts) + 2 * pins >= (1u << 24))
        throw std::invalid_argument("The placement needs too many grid records.");
    step.count = static_cast<unsigned>(n);
    const auto mask = classify_movable_mask(board, opt.mode, &floorplan);
    std::map<std::string, float> weights;
    for (const auto& net : board.nets) weights[net.name] = narrow(net.weight);
    std::map<std::string, Data> nets;
    Data data(2 * n);
    for (unsigned i = 0; i < n; ++i) {
        auto part = board.parts[i];
        part.pos_um = {};
        const auto b = placer_part_courtyard_world(part);
        const double w = b.x1 - b.x0, h = b.y1 - b.y0;
        const double sx = std::max(w / 2, step.width / 16.0);
        const double sy = std::max(h / 2, step.height / 16.0);
        data[2*i] = {narrow((b.x0 + b.x1) / 2), narrow((b.y0 + b.y1) / 2), narrow(sx), narrow(sy)};
        data[2*i+1] = {0, 0, part.side == PlacerSide::Front ? 0.f : 1.f, narrow((w / sx) * (h / sy))};
        for (const auto& pin : part.pins) {
            if (pin.net_name.empty()) continue;
            const auto offset = placer_part_pin_world(part, pin);
            nets[pin.net_name].push_back({narrow(offset.x), narrow(offset.y), float(i), 0});
        }
    }

    // Store pins by net. Each part then has a list of its own pins and their net ranges.
    std::vector<Data> links(n);
    for (const auto& [name, net] : nets) {
        if (net.size() < 2) continue;
        const float weight = weights.contains(name) ? weights.at(name) : 1.f;
        const auto begin = data.size();
        for (const auto& pin : net) {
            links[unsigned(pin.z)].push_back({float(data.size()), float(begin), float(begin + net.size()), weight});
            data.push_back(pin);
        }
    }
    for (unsigned i = 0; i < n; ++i) {
        data[2*i+1].x = float(data.size());
        data.insert(data.end(), links[i].begin(), links[i].end());
        data[2*i+1].y = float(data.size());
    }

    step.input = static_cast<unsigned>(data.size());
    step.output = step.input + step.count * options.starts;
    std::mt19937_64 rng(opt.seed);
    auto sample = [&] { return float(rng() >> 40) / 16777216.f; };
    for (unsigned start = 0; start < options.starts; ++start) {
        for (unsigned i = 0; i < n; ++i) {
            const auto& p = board.parts[i].pos_um;
            data.push_back(mask[i] ? Record{sample() * step.width, sample() * step.height, 1, 0}
                                   : Record{narrow(p.x - box.x0), narrow(p.y - box.y0), 0, 0});
        }
    }
    data.resize(step.output + n * options.starts);
    return data;
}

float wire_gradient(const Data& data, unsigned base, Record link, float Record::*axis, float gamma) {
    auto position = [&](unsigned j) {
        const auto pin = data[j];
        return data[base + unsigned(pin.z)].*axis + pin.*axis;
    };
    const float at = position(unsigned(link.x));
    float lo = at, hi = at;
    for (unsigned j = unsigned(link.y); j < unsigned(link.z); ++j) {
        lo = std::min(lo, position(j));
        hi = std::max(hi, position(j));
    }
    float positive = 0, negative = 0;
    for (unsigned j = unsigned(link.y); j < unsigned(link.z); ++j) {
        positive += std::exp((position(j) - hi) / gamma);
        negative += std::exp((lo - position(j)) / gamma);
    }
    return link.w * (std::exp((at - hi) / gamma) / positive - std::exp((lo - at) / gamma) / negative);
}

// Use the same grid, sums and step limit as placer_density.comp.
void reference_step(Data& data, const Step& s, unsigned start) {
    const unsigned base = s.input + start * s.count;
    std::array<std::array<float, 2>, 256> density{};
    auto visit = [&](unsigned i, auto accumulate) {
        const auto pos = data[base+i], shape = data[2*i], part = data[2*i+1];
        for (unsigned c = 0; c < density.size(); ++c) {
            const float dx = ((c % 16 + 0.5f) * (s.width / 16) - pos.x - shape.x) / shape.z;
            const float dy = ((c / 16 + 0.5f) * (s.height / 16) - pos.y - shape.y) / shape.w;
            const float mass = part.w * std::exp(-0.5f * (dx * dx + dy * dy));
            accumulate(density[c][unsigned(part.z)], mass, dx / shape.z, dy / shape.w);
        }
    };
    for (unsigned i = 0; i < s.count; ++i)
        visit(i, [](float& sum, float mass, float, float) { sum += mass; });
    for (unsigned i = 0; i < s.count; ++i) {
        auto pos = data[base+i];
        if (pos.z != 0) {
            const auto part = data[2*i+1];
            float gx = 0, gy = 0;
            for (unsigned j = unsigned(part.x); j < unsigned(part.y); ++j) {
                gx += wire_gradient(data, base, data[j], &Record::x, s.gamma);
                gy += wire_gradient(data, base, data[j], &Record::y, s.gamma);
            }
            visit(i, [&](float sum, float mass, float dx, float dy) {
                gx += s.density_weight * sum * mass * dx;
                gy += s.density_weight * sum * mass * dy;
            });
            const float divisor = std::max(1.f, std::hypot(gx, gy));
            pos.x = std::clamp(pos.x - s.step * gx / divisor, 0.f, s.width);
            pos.y = std::clamp(pos.y - s.step * gy / divisor, 0.f, s.height);
        }
        data[s.output + start * s.count + i] = pos;
    }
}

template<class Dispatch>
void iterate(Step& step, int iterations, Dispatch dispatch) {
    for (int i = 0; i < iterations; ++i) {
        step.step = std::min(step.width, step.height) / (16.f + 4.f * i);
        dispatch(step);
        std::swap(step.input, step.output);
    }
}

#ifdef KR_GPU_PLACER
void vulkan(Data& data, Step& step, const GpuPlacerOptions& options, GpuPlacerResult& result) {
    // Load Vulkan only on request. The CPU path also works without a loader.
    vk::raii::Context context;
    auto instance = context.createInstance(vk::InstanceCreateInfo{});
    auto devices = instance.enumeratePhysicalDevices();
    const vk::raii::PhysicalDevice* selected = nullptr;
    unsigned family = 0;
    for (const auto& candidate : devices) {
        const auto props = candidate.getProperties();
        if (!options.device.empty() && options.device != props.deviceName.data()) continue;
        const auto queues = candidate.getQueueFamilyProperties();
        for (unsigned q = 0; q < queues.size(); ++q) {
            if (!(queues[q].queueFlags & vk::QueueFlagBits::eCompute)) continue;
            if (!selected || props.deviceType == vk::PhysicalDeviceType::eDiscreteGpu) {
                selected = &candidate;
                family = q;
            }
            break;
        }
    }
    if (!selected) throw std::runtime_error("No matching Vulkan compute device.");
    const auto props = selected->getProperties();
    const auto bytes = data.size() * sizeof(Record);
    if (bytes > props.limits.maxStorageBufferRange) throw std::runtime_error("The grid buffer is too large.");
    const float priority = 1;
    const vk::DeviceQueueCreateInfo queue_info({}, family, 1, &priority);
    auto device = selected->createDevice(vk::DeviceCreateInfo({}, 1, &queue_info));
    auto queue = device.getQueue(family, 0);
    vk::raii::DeviceMemory memory(nullptr);
    auto buffer = device.createBuffer({{}, bytes, vk::BufferUsageFlagBits::eStorageBuffer});
    const auto req = buffer.getMemoryRequirements();
    const auto types = selected->getMemoryProperties();
    const auto flags = vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent;
    unsigned type = 0;
    while (type < types.memoryTypeCount && (!(req.memoryTypeBits & (1u << type)) ||
           (types.memoryTypes[type].propertyFlags & flags) != flags)) ++type;
    if (type == types.memoryTypeCount) throw std::runtime_error("No coherent Vulkan memory for the grid.");
    memory = device.allocateMemory({req.size, type});
    buffer.bindMemory(*memory, 0);
    auto* mapped = memory.mapMemory(0, bytes);
    std::memcpy(mapped, data.data(), bytes);

    constexpr auto compute = vk::ShaderStageFlagBits::eCompute;
    constexpr auto storage = vk::DescriptorType::eStorageBuffer;
    const vk::DescriptorSetLayoutBinding binding(0, storage, 1, compute);
    auto layout = device.createDescriptorSetLayout({{}, 1, &binding});
    const vk::DescriptorPoolSize size(storage, 1);
    auto pool = device.createDescriptorPool({vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet, 1, 1, &size});
    auto sets = device.allocateDescriptorSets({*pool, 1, &*layout});
    const vk::DescriptorBufferInfo info(*buffer, 0, bytes);
    device.updateDescriptorSets(vk::WriteDescriptorSet(*sets.front(), 0, 0, 1, storage, nullptr, &info), {});
    const vk::PushConstantRange range(compute, 0, sizeof(Step));
    auto pipeline_layout = device.createPipelineLayout({{}, 1, &*layout, 1, &range});
    static constexpr std::uint32_t code[] =
#include "placer_density.inc"
    ;
    auto shader = device.createShaderModule({{}, sizeof(code), code});
    const vk::PipelineShaderStageCreateInfo stage({}, compute, *shader, "main");
    auto pipeline = device.createComputePipeline(nullptr, {{}, stage, *pipeline_layout});
    auto commands = device.createCommandPool({{}, family});
    auto buffers = device.allocateCommandBuffers({*commands, vk::CommandBufferLevel::ePrimary, 1});
    auto& cmd = buffers.front();
    cmd.begin(vk::CommandBufferBeginInfo{});
    cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *pipeline);
    cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *pipeline_layout, 0, *sets.front(), {});
    constexpr auto kernel = vk::PipelineStageFlagBits::eComputeShader;
    constexpr auto write = vk::AccessFlagBits::eShaderWrite;
    Step current = step;
    iterate(current, options.placement.max_global_iters, [&](const Step& parameters) {
        cmd.pushConstants(*pipeline_layout, compute, 0, sizeof(Step), &parameters);
        cmd.dispatch(options.starts, 1, 1);
        cmd.pipelineBarrier(kernel, kernel, {}, vk::MemoryBarrier(write, vk::AccessFlagBits::eShaderRead), {}, {});
    });
    cmd.pipelineBarrier(kernel, vk::PipelineStageFlagBits::eHost, {},
                        vk::MemoryBarrier(write, vk::AccessFlagBits::eHostRead), {}, {});
    cmd.end();
    queue.submit(vk::SubmitInfo(0, nullptr, nullptr, 1, &*cmd), nullptr);
    queue.waitIdle();
    std::memcpy(data.data(), mapped, bytes);
    memory.unmapMemory();
    step = current;
    result.device = props.deviceName.data();
    result.driver = std::to_string(props.driverVersion);
    result.variant = "vulkan-grid-lse";
}
#endif

// The CPU verifier permits some locked overlaps under board rules. Exclude these too.
bool valid_poses(const PlacerBoard& board, const PlacerBoard& original, const PlacerOptions& opt,
                 const std::vector<std::uint8_t>& movable) {
    std::vector<Box> boxes;
    for (const auto& part : board.parts) {
        const auto index = boxes.size();
        const auto& input = original.parts[index];
        if (part.side != input.side && (!opt.allow_side_flip || !input.allow_side_flip)) return false;
        if (movable[index]) {
            const auto& rotations = input.allowed_rotations_deg;
            if ((opt.quarter_turns_only || !rotations.empty()) && std::fmod(part.angle_deg, 90.0) != 0)
                return false;
            if (!rotations.empty() && std::none_of(rotations.begin(), rotations.end(), [&](int angle) {
                    return std::fmod(part.angle_deg - angle, 360.0) == 0;
                })) return false;
        }
        const auto b = placer_part_courtyard_world(part);
        for (std::size_t i = 0; i < boxes.size(); ++i) {
            const auto& a = boxes[i];
            if (part.side == board.parts[i].side && std::min(a.x1, b.x1) > std::max(a.x0, b.x0) &&
                std::min(a.y1, b.y1) > std::max(a.y0, b.y0)) return false;
        }
        boxes.push_back(b);
    }
    return true;
}

std::string quote(std::string_view text) {
    constexpr char hex[] = "0123456789abcdef";
    std::string out = "\"";
    for (unsigned char c : text) {
        if (c < 32) {
            out += "\\u00";
            out += hex[c / 16];
            out += hex[c % 16];
        } else {
            if (c == '"' || c == '\\') out += '\\';
            out += static_cast<char>(c);
        }
    }
    return out + '"';
}

}  // namespace

std::string GpuPlacerResult::to_json() const {
    return "{\"device\":" + quote(device) + ",\"driver\":" + quote(driver) +
           ",\"variant\":" + quote(variant) + ",\"fallback_reason\":" + quote(fallback_reason) +
           ",\"scored\":" + std::to_string(scored) + ",\"selected_start\":" +
           (board ? std::to_string(selected_start) : "null") + ",\"routed_connections\":" +
           std::to_string(score.routed_connections) + ",\"error\":" + quote(error) + "}";
}

GpuPlacerResult place_board_gpu(const PlacerBoard& board, const FloorplanSpec& floorplan,
                                const GpuPlacerOptions& options, const PlacerRouteScorer& scorer) {
    GpuPlacerResult result;
    const auto& opt = options.placement;
    if (!scorer || !options.starts || options.starts > 65535 || board.parts.empty() ||
        opt.max_global_iters < 1 || opt.mode == PlacerMode::Off) {
        result.error = "Supply a router, parts, a placement mode, 1 to 65535 starts and at least one step.";
        return result;
    }
    if (!validate_placer_board(board, opt, &result.error) || !validate_floorplan(floorplan, &result.error))
        return result;
    if (!floorplan.empty() && !check_floorplan_feasibility(board, floorplan, opt).ok) {
        result.error = "The floorplan is not feasible.";
        return result;
    }
    Step step{};
    Data data;
    try {
        data = prepare(board, floorplan, options, step);
    } catch (const std::invalid_argument& e) {
        result.error = e.what();
        return result;
    }
    if (!options.cpu_reference) {
#ifdef KR_GPU_PLACER
        try {
            vulkan(data, step, options, result);
        } catch (const std::runtime_error& e) {
            result.fallback_reason = e.what();
        }
#else
        result.fallback_reason = "This build does not include Vulkan placement.";
#endif
    }
    if (options.cpu_reference || !result.fallback_reason.empty()) {
        iterate(step, opt.max_global_iters, [&](const Step& s) {
            for (unsigned k = 0; k < options.starts; ++k) reference_step(data, s, k);
        });
    }

    const auto bounds = board.outline_bbox();
    const auto movable = classify_movable_mask(board, opt.mode, &floorplan);
    for (unsigned k = 0; k < options.starts; ++k) {
        PlacerBoard candidate = board;
        for (unsigned i = 0; i < step.count; ++i) {
            if (!movable[i]) continue;
            const auto p = data[step.input + k * step.count + i];
            candidate.parts[i].pos_um = {bounds.x0 + p.x, bounds.y0 + p.y};
        }
        if (!validate_placer_board(candidate, opt) ||
            !legalize_placement(candidate, floorplan, opt, board) ||
            !verify_placement_legality(candidate, floorplan, opt, &board).ok ||
            !valid_poses(candidate, board, opt, movable) ||
            !check_placer_part_rules(candidate, floorplan).ok()) continue;
        const auto score = scorer(candidate, opt.seed + k);
        ++result.scored;
        if (!score.legal || score.new_drc_violations != 0 || score.routed_connections < 0 ||
            score.routed_connections > score.total_connections || score.vias < 0 ||
            score.wirelength_um < 0 || !std::isfinite(score.wirelength_um) ||
            !std::isfinite(score.smooth_objective)) continue;
        if (!result.board || placer_route_score_better(score, result.score)) {
            result.board = std::move(candidate);
            result.selected_start = k;
            result.score = score;
        }
    }
    if (!result.board) result.error = "No start passed the placement and routing checks.";
    return result;
}

}  // namespace kr
