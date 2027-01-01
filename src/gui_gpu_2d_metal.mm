// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/gui_gpu_2d_renderer.hpp"

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

namespace kr::gpu2d {
const char* vertex_body();
const char* fragment_body();

namespace {
std::string source() {
    return std::string(R"(
#include <metal_stdlib>
using namespace metal;
struct Instance { float4 rect, axis; uint4 ids; };
struct Uniforms { float4 palette[64]; float4 camera; uint4 screen, flags; float4 hole, highlight; };
struct Output {
    float4 pos [[position]];
    float4 color [[flat]];
    float2 uv;
    float4 shape [[flat]];
    uint kind [[flat]];
    float4 drill [[flat]];
};
#define F2 float2
#define F3 float3
#define F4 float4
#define OUT_POS o.pos
#define OUT_COLOR o.color
#define OUT_LOCAL o.uv
#define OUT_SHAPE o.shape
#define OUT_KIND o.kind
#define OUT_HOLE o.drill
#define Y_SCALE -2.0
vertex Output board_vertex(uint vertexNo [[vertex_id]], uint index [[instance_id]],
                           device const Instance* data [[buffer(0)]], constant Uniforms& u [[buffer(1)]]) {
    Output o;
    uint vid = vertexNo;
    float4 rect = data[index].rect, axis = data[index].axis;
    uint4 ids = data[index].ids, screen = u.screen, flags = u.flags;
    float4 camera = u.camera, hole = u.hole, highlight = u.highlight;
    constant float4* palette = u.palette;
)") + vertex_body() +
           R"(
    return o;
}
#define IN_LOCAL i.uv
#define IN_SHAPE i.shape
#define IN_KIND i.kind
#define IN_HOLE i.drill
#define IN_COLOR i.color
#define KILL discard_fragment()
#define RETURN_COLOR(x) return x
fragment float4 board_pixel(Output i [[stage_in]]) {
)" + fragment_body() +
           "}\n";
}

class Metal final : public Device {
    id<MTLDevice> gpu_ = MTLCreateSystemDefaultDevice();
    id<MTLCommandQueue> queue_ = [gpu_ newCommandQueue];
    id<MTLRenderPipelineState> pipeline_ = nil;
    id<MTLBuffer> instances_ = nil;
    id<MTLBuffer> params_ = [gpu_ newBufferWithLength:sizeof(Uniforms) options:MTLResourceStorageModeShared];
    id<MTLTexture> target_ = nil;
    NSUInteger count_ = 0;
    bool active_ = false;

public:
    bool init() {
        if (!queue_ || !params_) return false;
        NSError* error = nil;
        NSString* code = [NSString stringWithUTF8String:source().c_str()];
        auto library = [gpu_ newLibraryWithSource:code options:nil error:&error];
        if (library) {
            auto p = [MTLRenderPipelineDescriptor new];
            p.vertexFunction = [library newFunctionWithName:@"board_vertex"];
            p.fragmentFunction = [library newFunctionWithName:@"board_pixel"];
            auto color = p.colorAttachments[0];
            color.pixelFormat = MTLPixelFormatRGBA8Unorm;
            color.blendingEnabled = YES;
            color.sourceRGBBlendFactor = MTLBlendFactorSourceAlpha;
            color.destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
            color.sourceAlphaBlendFactor = MTLBlendFactorOne;
            color.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
            pipeline_ = [gpu_ newRenderPipelineStateWithDescriptor:p error:&error];
        }
        if (!pipeline_) NSLog(@"Board renderer: %@", error);
        return pipeline_ != nil;
    }

    bool upload(std::span<const Instance> items) override {
        count_ = items.size();
        if (!count_) return true;
        if (items.size_bytes() > gpu_.maxBufferLength) return false;
        instances_ = [gpu_ newBufferWithBytes:items.data()
                                       length:items.size_bytes()
                                      options:MTLResourceStorageModeShared];
        return instances_ != nil;
    }

    bool update(const Uniforms& u) override {
        @autoreleasepool {
            const auto w = u.view[0], h = u.view[1];
            if (target_.width != w || target_.height != h) {
                auto d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                                            width:w
                                                                           height:h
                                                                        mipmapped:NO];
                d.usage = MTLTextureUsageRenderTarget;
                d.storageMode = MTLStorageModeShared;
                target_ = [gpu_ newTextureWithDescriptor:d];
            }
            active_ = u.view[2] < 64;
            memcpy(params_.contents, &u, sizeof(u));
            return target_ != nil;
        }
    }

    bool draw(Image* pixels) override {
        @autoreleasepool {
            auto pass = [MTLRenderPassDescriptor renderPassDescriptor];
            auto color = pass.colorAttachments[0];
            color.texture = target_;
            color.loadAction = MTLLoadActionClear;
            color.storeAction = MTLStoreActionStore;
            color.clearColor = MTLClearColorMake(0, 0, 0, 0);
            auto command = [queue_ commandBuffer];
            auto encoder = [command renderCommandEncoderWithDescriptor:pass];
            if (!encoder) return false;
            if (count_) {
                [encoder setRenderPipelineState:pipeline_];
                [encoder setVertexBuffer:instances_ offset:0 atIndex:0];
                [encoder setVertexBuffer:params_ offset:0 atIndex:1];
                [encoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:6 instanceCount:count_];
                if (active_)
                    [encoder drawPrimitives:MTLPrimitiveTypeTriangle
                                vertexStart:6
                                vertexCount:6
                              instanceCount:count_];
            }
            [encoder endEncoding];
            [command commit];
            // The OpenGL window and the next uniform update both need the completed frame.
            [command waitUntilCompleted];
            if (command.status != MTLCommandBufferStatusCompleted) return false;
            if (pixels) {
                pixels->resize(target_.width * target_.height);
                [target_ getBytes:pixels->data()
                      bytesPerRow:target_.width * 4
                       fromRegion:MTLRegionMake2D(0, 0, target_.width, target_.height)
                      mipmapLevel:0];
            }
            return true;
        }
    }
    std::uintptr_t texture() const override { return 0; }
};
} // namespace

bool metal_available() {
    @autoreleasepool {
        return MTLCreateSystemDefaultDevice() != nil;
    }
}

std::unique_ptr<Device> metal_device() {
    @autoreleasepool {
        auto device = std::make_unique<Metal>();
        if (!device->init()) return {};
        return device;
    }
}
} // namespace kr::gpu2d
