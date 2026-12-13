// SPDX-License-Identifier: AGPL-3.0-or-later
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

using Words = std::vector<uint32_t>;
namespace fs = std::filesystem;
static Words read_words(const fs::path& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    in.exceptions(std::ios::badbit | std::ios::failbit);
    auto n=in.tellg();
    if (n<0 || n%4) throw std::runtime_error("unaligned input");
    Words words(size_t(n)/4);
    in.seekg(0);
    in.read(reinterpret_cast<char*>(words.data()),n);
    return words;
}

static void run(id<MTLDevice> dev,id<MTLCommandQueue> queue,id<MTLComputePipelineState> kernel,
                fs::path input,const fs::path& dest) {
    auto words=read_words(input);
    if (words.size()<30 || words[0]!=1 || words[5]!=4 || words[14]>72 || words[15]>72 ||
        !words[14] || !words[15] || words[20]>128 || words[25]>2048 || !words[26] || words[26]>256)
        throw std::runtime_error("invalid patch header");
    size_t area=words[14]*words[15], diameter=2*words[20]+1;
    if (words.size()!=30+2*words[26]+72+8*words[5]+3*words[25]+diameter*diameter+
                        area*(6+9*words[5])) throw std::runtime_error("invalid patch length");
    auto raw=[dev newBufferWithBytes:words.data() length:4*words.size() options:MTLResourceStorageModeShared];
    // At most eleven new entries per accepted pop, including a partially serviced pop.
    auto heap=[dev newBufferWithLength:8*(256+128*11) options:MTLResourceStorageModeShared];
    auto result=[dev newBufferWithLength:4*(2+128*73) options:MTLResourceStorageModeShared];
    auto cmd=[queue commandBuffer]; auto enc=[cmd computeCommandEncoder];
    if (!raw || !heap || !result || !enc) throw std::runtime_error("Metal allocation failed");
    [enc setComputePipelineState:kernel]; [enc setBuffer:raw offset:0 atIndex:0];
    [enc setBuffer:heap offset:0 atIndex:1]; [enc setBuffer:result offset:0 atIndex:2];
    [enc dispatchThreads:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(1,1,1)];
    [enc endEncoding]; [cmd commit]; [cmd waitUntilCompleted];
    if (cmd.status!=MTLCommandBufferStatusCompleted)
        throw std::runtime_error(cmd.error.localizedDescription.UTF8String);
    const auto* output=static_cast<const uint32_t*>(result.contents);
    uint32_t n=output[0], stop=output[1];
    if (n>128 || stop>6) throw std::runtime_error("invalid device result");
    Words packed{n,stop};
    for (uint32_t i=0;i<n;++i) {
        const auto* row=output+2+i*73;
        if (row[2]>11) throw std::runtime_error("invalid generated offer count");
        packed.insert(packed.end(),row,row+7+6*row[2]);
    }
    auto name=input.stem().string();
    auto path=dest/(name+".device");
    if (fs::exists(path)) throw std::runtime_error("existing device output "+path.string());
    std::ofstream out(path,std::ios::binary);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.write(reinterpret_cast<const char*>(packed.data()),packed.size()*4); out.close();
    const auto reference=read_words(input.replace_extension(".oracle"));
    if (reference.size()<packed.size()-2) throw std::runtime_error("incomplete CPU oracle");
    auto diff=std::mismatch(packed.begin()+2,packed.end(),reference.begin());
    if (diff.first!=packed.end()) throw std::runtime_error(name+" differs at output word "+
        std::to_string(diff.second-reference.begin())+" device "+std::to_string(*diff.first)+
        " scalar "+std::to_string(*diff.second));
    std::cout<<name<<" "<<n<<" "<<stop<<" "<<words.size()*4<<" "<<packed.size()*4<<"\n";
}

int main(int argc,char** argv) {
    @autoreleasepool {
        try {
            if (argc<4) throw std::runtime_error("usage: check kernel.metal output_folder patch.bin ...");
            auto device=MTLCreateSystemDefaultDevice();
            if (!device) throw std::runtime_error("Metal unavailable");
            std::cerr<<"patch device "<<device.name.UTF8String<<"\n";
            NSError* error=nil;
            auto source=[NSString stringWithContentsOfFile:[NSString stringWithUTF8String:argv[1]]
                          encoding:NSUTF8StringEncoding error:&error];
            if (!source) throw std::runtime_error(error.localizedDescription.UTF8String);
            auto options=[MTLCompileOptions new]; options.mathMode=MTLMathModeSafe;
            auto lib=[device newLibraryWithSource:source options:options error:&error];
            if (!lib) throw std::runtime_error(error.localizedDescription.UTF8String);
            auto kernel=[device newComputePipelineStateWithFunction:[lib newFunctionWithName:@"run_patch"] error:&error];
            if (!kernel) throw std::runtime_error(error.localizedDescription.UTF8String);
            auto queue=[device newCommandQueue];
            for (int i=3;i<argc;++i) @autoreleasepool { run(device,queue,kernel,argv[i],argv[2]); }
        } catch (const std::exception& e) { std::cerr<<e.what()<<"\n"; return 1; }
    }
}
