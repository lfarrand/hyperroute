// SPDX-License-Identifier: AGPL-3.0-or-later
// Compile once as a scripted price driver and once as its client. The client
// links the archived Prices and Engine implementations without a native runtime.
#include "engine.hpp"
#include "seed_native_goal_receipt_price.hpp"
#include <cstring>
#include <vector>
using namespace kr::gpu;

#ifdef RECEIPT_TEST_DRIVER
namespace {
Cell input[Engine::capacity];
float output[Engine::capacity];
unsigned polls;
bool submit(void*,std::uint32_t cells,float) noexcept {
    polls=0;
    return cells==29040;
}
int poll(void*) noexcept { return ++polls==3; }
}
extern "C" bool hr_open_gpu_v1(std::uint32_t capacity,Queue* q,char*,std::uint32_t) noexcept {
    if (capacity!=Engine::capacity) return false;
    q->input=input;
    q->output=output;
    q->submit=submit;
    q->poll=poll;
    std::strcpy(q->device,"portable scripted price queue");
    return true;
}
#else
int main() {
    namespace receipt=seed_native_goal_receipt;
    Prices prices;
    prices.configure();
    std::vector<float> history(29040);
    std::vector<std::uint16_t> occupancy(29040);
    auto begin=[&](int width) {
        return prices.begin(20000000,0,0,width-1,65,4,110,66,history.data(),occupancy.data(),1);
    };
    auto require=[](bool ok) { if (!ok) throw std::runtime_error("price engine guard"); };
    bool pending=begin(110);
    unsigned tick=0;
    const float* output=nullptr;
    require(pending && prices.submitted==1 && prices.outstanding());
    require(!receipt::quiet(pending,output,tick,prices.outstanding()));
    // A second eligible begin sees the first command busy (driver poll 1).
    // An ineligible begin also returns false and never queries the driver.
    require(!begin(110) && !prices.begin(20000000,0,0,0,0,1,1,1,history.data(),occupancy.data(),1));
    require(!receipt::quiet(false,nullptr,0,prices.outstanding()) && prices.submitted==1);
    // The original scalar poll would obtain the result on its second attempt.
    // Repeated guard inspections must never advance the simulated driver event.
    for (unsigned pop=1;pop<=270;++pop) {
        require(!receipt::quiet(pending,output,tick,prices.outstanding()));
        require(receipt::poll_if_due(pending,output,tick,prices)==(pop==1 || pop==65));
        require(bool(output)==(pop>=65));
    }
    require(!prices.outstanding() && prices.submitted==1 && tick==65);
    require(receipt::quiet(false,nullptr,0,prices.outstanding()));
}
#endif
