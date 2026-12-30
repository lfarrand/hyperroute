// SPDX-License-Identifier: AGPL-3.0-or-later
#include "kr/gpu_intel_cuda_212_213_216.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <vulkan/vulkan.hpp>

namespace kr::intel_cuda {
namespace {
constexpr Word capacity = 8u << 20; // 32 MiB coherent arena, reused across batches
constexpr Word max_cells = 1u << 20;
constexpr Word limit = 1u << 30;
using Params = std::array<Word, 12>;

void require(bool ok) {
    if (!ok) throw std::invalid_argument("invalid or out-of-range GPU table input");
}

Word cells(Grid g) {
    require(g.width && g.height && g.width <= 8192 && g.height <= 8192 && g.width * g.height <= max_cells);
    return g.width * g.height;
}

void append(Words& dst, Point a) {
    constexpr int bound = static_cast<int>(limit);
    require(a.x > -bound && a.x < bound && a.y > -bound && a.y < bound);
    dst.push_back(static_cast<Word>(a.x));
    dst.push_back(static_cast<Word>(a.y));
}

void check_rows(const Words& row, size_t n, size_t entries) {
    require(n && row.size() == n + 1 && !row.front() && row.back() == entries &&
            std::is_sorted(row.begin(), row.end()));
}
} // namespace

struct Intel::State {
    std::string name;
    bool fp64{};
    vk::UniqueInstance instance;
    vk::UniqueDevice device;
    vk::Queue queue;
    vk::UniqueDeviceMemory memory;
    vk::UniqueBuffer buffer;
    vk::UniqueDescriptorSetLayout layout;
    vk::UniqueDescriptorPool pool;
    vk::DescriptorSet set;
    vk::UniquePipelineLayout pipeline_layout;
    vk::UniquePipeline pipeline;
    vk::UniqueCommandPool commands;
    vk::CommandBuffer cmd;
    Word* data{};

    explicit State(std::span<const Word> code) {
        require(code.size() >= 5 && code.front() == 0x07230203);
        instance = vk::createInstanceUnique({});
        for (auto physical : instance->enumeratePhysicalDevices()) {
            const auto prop = physical.getProperties();
            const auto features = physical.getFeatures();
            if (prop.vendorID != 0x8086 || prop.deviceType != vk::PhysicalDeviceType::eIntegratedGpu ||
                !features.shaderInt64 || prop.limits.maxStorageBufferRange < capacity * sizeof(Word))
                continue;
            const auto families = physical.getQueueFamilyProperties();
            for (Word f = 0; f < families.size(); ++f) {
                if (!(families[f].queueFlags & vk::QueueFlagBits::eCompute)) continue;
                name = prop.deviceName.data();
                fp64 = features.shaderFloat64;
                setup(physical, f, code);
                return;
            }
        }
        throw std::runtime_error("Intel integrated Vulkan compute with shaderInt64 required");
    }
    ~State() { device->unmapMemory(*memory); }

    void setup(vk::PhysicalDevice physical, Word family, std::span<const Word> code) {
        const float priority = 1;
        vk::DeviceQueueCreateInfo info({}, family, 1, &priority);
        vk::PhysicalDeviceFeatures features;
        features.shaderInt64 = true;
        device = physical.createDeviceUnique(vk::DeviceCreateInfo({}, info, {}, {}, &features));
        queue = device->getQueue(family, 0);
        constexpr auto bytes = capacity * sizeof(Word);
        buffer = device->createBufferUnique({{}, bytes, vk::BufferUsageFlagBits::eStorageBuffer});
        const auto req = device->getBufferMemoryRequirements(*buffer);
        const auto mem = physical.getMemoryProperties();
        constexpr auto flags = vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent;
        for (Word i = 0; i < mem.memoryTypeCount; ++i) {
            if ((req.memoryTypeBits & (1u << i)) && (mem.memoryTypes[i].propertyFlags & flags) == flags) {
                memory = device->allocateMemoryUnique({req.size, i});
                break;
            }
        }
        if (!memory) throw std::runtime_error("no coherent Vulkan storage");
        device->bindBufferMemory(*buffer, *memory, 0);
        constexpr auto storage = vk::DescriptorType::eStorageBuffer;
        constexpr auto compute = vk::ShaderStageFlagBits::eCompute;
        const vk::DescriptorSetLayoutBinding binding(0, storage, 1, compute);
        layout = device->createDescriptorSetLayoutUnique(vk::DescriptorSetLayoutCreateInfo({}, binding));
        const vk::DescriptorPoolSize size(storage, 1);
        pool = device->createDescriptorPoolUnique(vk::DescriptorPoolCreateInfo({}, 1, size));
        set = device->allocateDescriptorSets({*pool, *layout}).front();
        const vk::DescriptorBufferInfo buffer_info(*buffer, 0, bytes);
        const vk::WriteDescriptorSet write(set, 0, 0, 1, storage, nullptr, &buffer_info);
        device->updateDescriptorSets(write, {});
        const vk::PushConstantRange range(compute, 0, sizeof(Params));
        pipeline_layout = device->createPipelineLayoutUnique(vk::PipelineLayoutCreateInfo({}, *layout, range));
        auto module = device->createShaderModuleUnique({{}, code.size_bytes(), code.data()});
        const vk::PipelineShaderStageCreateInfo stage({}, compute, *module, "main");
        pipeline = device->createComputePipelineUnique({}, {{}, stage, *pipeline_layout}).value;
        commands = device->createCommandPoolUnique({vk::CommandPoolCreateFlagBits::eResetCommandBuffer, family});
        cmd = device->allocateCommandBuffers({*commands, vk::CommandBufferLevel::ePrimary, 1}).front();
        data = static_cast<Word*>(device->mapMemory(*memory, 0, bytes));
    }

    void begin() {
        cmd.begin(vk::CommandBufferBeginInfo{});
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, *pipeline);
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *pipeline_layout, 0, set, {});
    }
    void dispatch(Params p, Word op, Word count) {
        p[0] = op;
        p[1] = count;
        cmd.pushConstants(*pipeline_layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(p), p.data());
        cmd.dispatch((count + 63) / 64, 1, 1);
        constexpr auto stage = vk::PipelineStageFlagBits::eComputeShader;
        constexpr auto write = vk::AccessFlagBits::eShaderWrite;
        const vk::MemoryBarrier barrier(write, write | vk::AccessFlagBits::eShaderRead);
        cmd.pipelineBarrier(stage, stage, {}, barrier, {}, {});
    }
    void submit() {
        const vk::MemoryBarrier readback(vk::AccessFlagBits::eShaderWrite, vk::AccessFlagBits::eHostRead);
        cmd.pipelineBarrier(vk::PipelineStageFlagBits::eComputeShader, vk::PipelineStageFlagBits::eHost, {},
                            readback, {}, {});
        cmd.end();
        queue.submit(vk::SubmitInfo(0, nullptr, nullptr, 1, &cmd));
        queue.waitIdle();
    }
};

Intel::Intel(std::span<const Word> code) : state(std::make_unique<State>(code)) {}
Intel::~Intel() = default;
std::string Intel::name() const { return state->name; }
bool Intel::float64() const { return state->fp64; }
void Intel::poison(Word pattern) { std::fill_n(state->data, capacity, pattern); }

Raster Intel::raster(Grid grid, Word pitch, std::span<const Shape> stamps, std::span<const Shape> outlines,
                     std::span<const Word> seeds) {
    auto& gpu = *state;
    const auto [width, height] = grid;
    const Word n = cells(grid);
    require(pitch && pitch < limit && std::uint64_t(pitch) * (std::max(width, height) - 1) < limit &&
            seeds.size() == n && !outlines.empty());
    Words records;
    require(outlines.front().test != Test::Clearance);
    Word total = 0;
    auto pack = [&](std::span<const Shape> shapes) {
        for (const auto& s : shapes) {
            require(s.vertices.size() >= 2 && s.vertices.size() <= capacity / 2 && s.radius < limit &&
                    s.clearance < limit - s.radius && (!s.radius || s.vertices.size() == 2) &&
                    (s.test != Test::Ring || s.vertices.size() >= 3));
            // A zero clearance stamp is empty, even on the polygon interior.
            if (s.test == Test::Clearance && s.clearance == 0) continue;
            records.insert(records.end(), {Word(s.test), s.clearance + s.radius, Word(s.vertices.size())});
            for (auto v : s.vertices)
                append(records, v);
            require(8 * n + height + records.size() <= capacity);
            ++total;
        }
    };
    pack(stamps);
    const Word copper = total;
    pack(outlines);
    const Params p{0, 0, n, width, height, pitch, copper, total};
    auto* d = gpu.data;
    std::copy(seeds.begin(), seeds.end(), d + 7 * n);
    std::copy(records.begin(), records.end(), d + 8 * n + height);
    gpu.begin();
    for (Word stage = 0; stage <= 6; ++stage)
        gpu.dispatch(p, stage, stage == 2 || stage == 3 ? height : n);
    gpu.submit();
    Raster out;
    out.occupancy.assign(d, d + n);
    out.zone.assign(d + n, d + 2 * n);
    out.ids.assign(d + 4 * n, d + 5 * n);
    out.squared.reserve(n);
    for (Word i = 0; i < n; ++i) {
        const Word dist = d[6 * n + i];
        out.squared.push_back(dist == infinity ? UINT64_MAX : dist);
        const int id = out.ids[i];
        if (id == -1) continue;
        if (id == int(out.sizes.size())) out.sizes.push_back(0);
        ++out.sizes.at(id);
        ++out.count;
    }
    if (out.count) out.main = int(std::max_element(out.sizes.begin(), out.sizes.end()) - out.sizes.begin());
    return out;
}

Tables Intel::wave(const Wave& a, std::span<const Region> dirty) {
    const Word plane = cells(a.grid);
    require(a.layers && a.layers <= max_cells / plane);
    const Word n = plane * a.layers;
    check_rows(a.row, n, a.edges.size());
    require(a.counts.size() == n && a.cells.size() == n && a.rim.size() == n && !a.disk.empty() &&
            a.disk.size() <= capacity && 8 * n + 2 + 2 * a.edges.size() + 3 * a.disk.size() <= capacity);
    auto& gpu = *state;
    auto* d = gpu.data;
    require(std::all_of(a.counts.begin(), a.counts.end(), [](Word count) { return count <= UINT16_MAX; }));
    std::copy(a.counts.begin(), a.counts.end(), d);
    std::copy(a.cells.begin(), a.cells.end(), d + n);
    std::copy(a.rim.begin(), a.rim.end(), d + 2 * n);
    std::fill_n(d + 5 * n, n, infinity);
    for (Word goal : a.goals) {
        require(goal < n);
        d[5 * n + goal] = 0;
    }
    Word pos = 8 * n + 1;
    for (Word i = 0; i <= n; ++i)
        d[7 * n + i] = pos + 2 * a.row[i];
    for (auto [to, cost] : a.edges) {
        // Every simple shortest path fits, reserving UINT32_MAX for unreachable.
        require(to < n && cost <= (infinity - 1) / n);
        d[pos++] = to;
        d[pos++] = cost;
    }
    const Word disk = pos;
    for (auto [dy, left, right] : a.disk) {
        require(-8192 <= dy && dy <= 8192 && -8192 <= left && left <= right && right <= 8192);
        d[pos++] = Word(dy);
        d[pos++] = Word(left);
        d[pos++] = Word(right);
    }
    Params p{0, 0, n, a.grid.width, a.grid.height, disk, pos, 5 * n, 6 * n};
    // An even batch returns to the same buffer. Only the change flag crosses
    // to the host before convergence, including for disconnected components.
    for (Word iteration = 0;; iteration += 8) {
        d[pos] = 0;
        gpu.begin();
        if (!iteration) gpu.dispatch(p, 7, n);
        for (int j = 0; j < 8; ++j) {
            gpu.dispatch(p, 8, n);
            std::swap(p[7], p[8]);
        }
        gpu.submit();
        if (!d[pos]) break;
        if (iteration >= n) throw std::logic_error("distance table did not converge");
    }
    Tables out;
    for (auto [first, count] : dirty) {
        require(first <= n && count <= n - first);
        auto read = [&](auto& dst, Word offset) {
            const auto* start = d + offset + first;
            dst.insert(dst.end(), start, start + count);
        };
        read(out.occupancy, 3 * n);
        read(out.blocker, 4 * n);
        read(out.distance, 5 * n);
    }
    return out;
}

Words Intel::candidates(std::span<const Segment> queries, std::span<const Segment> obstacles, Word clearance) {
    require(!queries.empty() && !obstacles.empty() && queries.size() <= max_cells / obstacles.size() &&
            clearance < limit);
    const Word width = obstacles.size(), height = queries.size(), n = width * height;
    const Word groups = (width + 15) / 16, boxes = n + 4 * (width + height);
    require(boxes + 4 * groups <= capacity);
    Words segments;
    for (auto list : {queries, obstacles})
        for (auto s : list) {
            append(segments, s.a);
            append(segments, s.b);
        }
    auto& gpu = *state;
    std::copy(segments.begin(), segments.end(), gpu.data + n);
    const Params p{0, 0, n, width, height, n + 4 * height, boxes, clearance};
    gpu.begin();
    gpu.dispatch(p, 9, groups);
    gpu.dispatch(p, 10, n);
    gpu.submit();
    return Words(gpu.data, gpu.data + n);
}

Solution Intel::solve(const Matrix& a) const {
    const auto reason = float64() ? Refusal::vulkan_solver_unavailable : Refusal::shaderFloat64_unsupported;
    const auto n = a.rhs.size();
    check_rows(a.row, n, a.column.size());
    require(a.value.size() == a.column.size());
    std::vector<double> x(n), next(n), diag(n);
    double norm = 0;
    for (size_t i = 0; i < n; ++i) {
        norm += a.rhs[i] * a.rhs[i];
        for (Word j = a.row[i]; j < a.row[i + 1]; ++j) {
            require(a.column[j] < n);
            if (a.column[j] == i) {
                require(!diag[i] && a.value[j] != 0);
                diag[i] = a.value[j];
            }
        }
        require(diag[i] != 0);
    }
    for (int step = 0; step < 10000; ++step) {
        double residual = 0;
        for (size_t i = 0; i < n; ++i) {
            double sum = a.rhs[i];
            for (Word j = a.row[i]; j < a.row[i + 1]; ++j)
                if (a.column[j] != i) sum -= a.value[j] * x[a.column[j]];
            next[i] = sum / diag[i];
            const double error = sum - diag[i] * x[i];
            residual += error * error;
        }
        const double relative = std::sqrt(residual / (norm == 0 ? 1 : norm));
        if (relative < 1e-14) return {reason, std::move(x), relative};
        x.swap(next);
    }
    throw std::runtime_error("CPU FP64 Jacobi failed to converge");
}
} // namespace kr::intel_cuda
