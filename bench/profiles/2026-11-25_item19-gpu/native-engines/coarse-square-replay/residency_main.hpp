// SPDX-License-Identifier: AGPL-3.0-or-later
// Compiled after the unchanged price_squares kernel and HIP error helpers from check_hip.hip.
#include <chrono>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <memory>

namespace {
using Clock = std::chrono::steady_clock;
long long ns(Clock::time_point start) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
}
struct Stream {
    hipStream_t value{};
    Stream() { require(hipStreamCreateWithFlags(&value, hipStreamNonBlocking)); }
    ~Stream() { (void)hipStreamDestroy(value); }
};
struct Event {
    hipEvent_t value{};
    Event() { require(hipEventCreate(&value)); }
    ~Event() { (void)hipEventDestroy(value); }
    void mark(const Stream& stream) { require(hipEventRecord(value, stream.value)); }
    float ms_until(const Event& next) const {
        float ms = 0;
        require(hipEventElapsedTime(&ms, value, next.value));
        return ms;
    }
};
template<class T> struct Pinned {
    T* ptr{};
    explicit Pinned(size_t n) { require(hipHostMalloc(&ptr, n*sizeof(T))); }
    ~Pinned() { (void)hipHostFree(ptr); }
};
enum class Mode { cpu, staged, resident };
constexpr unsigned capacity = 256;
struct Device {
    Stream stream;
    Event start, uploaded, computed, downloaded;
    Buffer<squares::Input> inputs;
    Buffer<unsigned> output;
    Pinned<squares::Input> staging{capacity};
    Pinned<unsigned> returned{capacity};
    Device(size_t count, bool resident) : inputs(resident ? count : capacity), output(count) {}
};
struct Sample {
    unsigned begin, count;
    long long wall_ns{}, pack_ns{}, enqueue_ns{}, wait_ns{};
    float upload_ms{}, kernel_ms{}, download_ms{};
};

void pass(const squares::Batch& batch, Mode mode, Device* gpu, std::vector<Sample>& samples,
          std::vector<unsigned>& result, long long& wall_ns) {
    const auto& p = batch.params;
    const auto n = static_cast<unsigned>(batch.input.size());
    samples.clear();
    // Poison each output independently of the warm-up, outside the timing interval.
    std::transform(batch.expected.begin(), batch.expected.end(), result.begin(), [](unsigned v){ return ~v; });
    if (gpu) {
        require(hipMemcpyAsync(gpu->output.ptr, result.data(), n*sizeof(unsigned),
                               hipMemcpyHostToDevice, gpu->stream.value));
        require(hipStreamSynchronize(gpu->stream.value));
    }
    const auto start = Clock::now();
    for (unsigned at=0; at<n; at+=capacity) {
        const auto clock = Clock::now();
        Sample s{at, std::min(capacity,n-at)};
        if (mode == Mode::cpu) {
            for (unsigned i=at; i<at+s.count; ++i) result[i] = squares::scalar(batch.input[i],p);
        } else {
            auto& d = *gpu;
            if (mode == Mode::staged) {
                const auto pack = Clock::now();
                std::memcpy(d.staging.ptr,batch.input.data()+at,s.count*sizeof(squares::Input));
                s.pack_ns = ns(pack);
            }
            const auto enqueue = Clock::now();
            d.start.mark(d.stream);
            if (mode == Mode::staged)
                require(hipMemcpyAsync(d.inputs.ptr,d.staging.ptr,s.count*sizeof(squares::Input),
                                       hipMemcpyHostToDevice,d.stream.value));
            d.uploaded.mark(d.stream);
            const auto* input = d.inputs.ptr + (mode == Mode::resident ? at : 0);
            price_squares<<<(s.count+7)/8,128,0,d.stream.value>>>(input,make_uint4(p[0],p[1],p[2],s.count),d.output.ptr+at);
            require(hipGetLastError());
            d.computed.mark(d.stream);
            require(hipMemcpyAsync(d.returned.ptr,d.output.ptr+at,s.count*sizeof(unsigned),hipMemcpyDeviceToHost,d.stream.value));
            d.downloaded.mark(d.stream);
            s.enqueue_ns = ns(enqueue);
            const auto wait = Clock::now();
            require(hipEventSynchronize(d.downloaded.value));
            s.wait_ns = ns(wait);
            std::copy_n(d.returned.ptr,s.count,result.data()+at);
            if (mode == Mode::staged) s.upload_ms = d.start.ms_until(d.uploaded);
            s.kernel_ms = d.uploaded.ms_until(d.computed);
            s.download_ms = d.computed.ms_until(d.downloaded);
        }
        s.wall_ns = ns(clock);
        samples.push_back(s);
    }
    wall_ns = ns(start);
    if (batch.expected != result) throw std::runtime_error("price bits differ from the saved route");
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc != 3) throw std::runtime_error("usage: residency.exe MODE BUILD.bin");
        const std::string arm(argv[1]);
        Mode mode = Mode::cpu;
        if (arm == "staged") mode = Mode::staged;
        else if (arm == "resident") mode = Mode::resident;
        else if (arm != "cpu") throw std::runtime_error("invalid mode");
        const auto batch = squares::load(argv[2]);
        std::unique_ptr<Device> gpu;
        std::string device = "CPU";
        long long initial_upload_ns = 0;
        const auto setup = Clock::now();
        if (mode != Mode::cpu) {
            int count = 0, id = 0;
            hipDeviceProp_t info{};
            require(hipGetDeviceCount(&count));
            for (; id<count; ++id) {
                require(hipGetDeviceProperties(&info,id));
                if (!info.integrated && std::string(info.gcnArchName).starts_with("gfx1201")) break;
            }
            if (id == count) throw std::runtime_error("RX 9070 XT unavailable");
            require(hipSetDevice(id));
            device = info.name;
            gpu = std::make_unique<Device>(batch.input.size(),mode == Mode::resident);
            if (mode == Mode::resident) {
                const auto upload = Clock::now();
                require(hipMemcpyAsync(gpu->inputs.ptr, batch.input.data(), batch.input.size()*sizeof(squares::Input),
                                       hipMemcpyHostToDevice, gpu->stream.value));
                require(hipStreamSynchronize(gpu->stream.value));
                initial_upload_ns = ns(upload);
            }
        }
        const auto setup_ns = ns(setup);
        std::vector<unsigned> result(batch.input.size());
        std::vector<Sample> samples;
        samples.reserve((batch.input.size()+capacity-1)/capacity);
        long long wall_ns = 0;
        pass(batch,mode,gpu.get(),samples,result,wall_ns);
        pass(batch,mode,gpu.get(),samples,result,wall_ns);
        std::cout << std::setprecision(9) << "{\"device\":" << std::quoted(device) << ",\"mode\":" << std::quoted(arm)
                  << ",\"count\":" << result.size() << ",\"setup_ns\":" << setup_ns
                  << ",\"initial_upload_ns\":" << initial_upload_ns << ",\"wall_ns\":" << wall_ns << ",\"batches\":[";
        for (const auto& s : samples) {
            if (s.begin) std::cout << ',';
            std::cout << "{\"begin\":" << s.begin << ",\"count\":" << s.count << ",\"wall_ns\":" << s.wall_ns
                      << ",\"pack_ns\":" << s.pack_ns << ",\"enqueue_ns\":" << s.enqueue_ns << ",\"wait_ns\":" << s.wait_ns
                      << ",\"upload_ms\":" << s.upload_ms << ",\"kernel_ms\":" << s.kernel_ms << ",\"download_ms\":" << s.download_ms << '}';
        }
        std::cout << "]}\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
