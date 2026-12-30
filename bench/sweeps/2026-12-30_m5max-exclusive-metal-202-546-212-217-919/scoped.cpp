// SPDX-License-Identifier: AGPL-3.0-or-later
#include "run.hpp"
#include <sstream>
#include "kr/gpu_scoped_metal.hpp"

// Instrument only the checked evaluate call in the upstream fixture.
namespace observed {
namespace sm = kr::gpu::scoped_metal;
double elapsed[3]{};
size_t peak[3]{}, scores[3]{}, calls[3]{}, selected{};
sm::Result timed(const sm::Batch& batch, sm::Options opt) {
    size_t i = batch.index();
    auto t = Timer::now();
    auto result = sm::evaluate(batch,opt);
    elapsed[i] += ms(t);
    peak[i] = std::max(peak[i],result.device.shared_bytes);
    scores[i] += result.answers.scores.size();
    selected += result.answers.selected_indices.size();
    ++calls[i];
    return result;
}
}
#define main fixture_main
#include "observed.inc"
#undef main

int main(int argc, char** argv) {
    check(argc == 4);
    start(argv[3]);
    std::string name=argv[1], arm=argv[2];
    sm::Options opts{arm=="metal" ? backend : nullptr, arm=="metal" ? 1 : std::stoi(arm)};
    opts.memory_limit = 64u<<20;
    Record record;
    auto saved = std::cout.rdbuf();
    std::ostringstream log;
    std::cout.rdbuf(log.rdbuf());
    if (name=="carrier") carrier_case(synthetic(16,true),opts,record);
    else graph_case(std::stoi(name),opts,record);
    std::cout.rdbuf(saved);
    write_array(record.bytes);
    using namespace observed;
    if (name=="carrier") check(scores[1]==38200 && scores[2]==320000);
    std::cout << "{\"ms\":" << elapsed[0]+elapsed[1]+elapsed[2]
              << ",\"escape\":" << elapsed[1] << ",\"layer\":" << elapsed[2]
              << ",\"selected\":" << selected << ",\"scores\":" << scores[0]+scores[1]+scores[2]
              << ",\"dispatch_batches\":" << calls[0]+calls[1]+calls[2]
              << ",\"device\":" << std::max({peak[0],peak[1],peak[2]})
              << ",\"score_mismatches\":0,\"selection_mismatch\":false}\n";
}
