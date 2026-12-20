// SPDX-License-Identifier: AGPL-3.0-or-later
// C ABI for VRAM-resident RX 9070 XT GPU-native wide-batch wavefront solver.
#pragma once
#include <cstdint>

#ifdef __cplusplus
extern "C" {
#endif

struct HrGpuViaSpan {
    int32_t dy;
    int32_t dx0;
    int32_t dx1;
};

struct HrGpuOffset {
    int32_t dx;
    int32_t dy;
};

struct HrGpuViaClassDesc {
    const uint8_t* sites;     // layer_cells bytes: 0=CheckStatic, 1=Free, 2=MaskBlocked
    const HrGpuViaSpan* spans;
    uint32_t num_spans;
    const HrGpuOffset* disk;
    uint32_t num_disk;
    int32_t r;
};

struct HrGpuBoardStatic {
    int32_t nl;
    int32_t nx;
    int32_t ny;
    int32_t cf;
    int32_t cnx;
    int32_t cny;
    int32_t blk_nx;
    int32_t blk_ny;
    const uint32_t* static_cell;   // nl * nx * ny
    const uint8_t* no_via;         // nx * ny
    const int32_t* edge_slot;      // nl * nx * ny
    const int32_t* edge_val;       // num_edge_slots * 8
    uint32_t num_edge_slots;
    const float* dir_step;         // nl * 8
    const float* bend_tab;         // 9 * 8 = 72
    const HrGpuViaClassDesc* via_classes;
    uint32_t num_via_classes;
    uint32_t scratch_cell_cap;     // e.g. 33554432 (32M cells)
};

struct HrGpuBoardDynamic {
    const uint16_t* count;         // nl * nx * ny
    const uint16_t* count_m;       // nl * nx * ny (nullable if !upload_margin)
    const uint16_t* site_occ;      // nx * ny
    const uint16_t* site_m_nz;     // nx * ny (nullable if !upload_margin)
    const uint16_t* blk_nz;        // blk_nx * blk_ny
    const uint16_t* blk_nz_m;      // blk_nx * blk_ny (nullable if !upload_margin)
    const float* hist;             // nl * nx * ny
    int32_t upload_margin;         // 1 to sync count_m/site_m_nz/blk_nz_m too
};

struct HrGpuTermCell {
    int32_t node;       // global node id
    uint8_t exit_mask;  // bit d = exact_ok(node, node + step[d])
    uint8_t pad[3];
};

struct HrGpuJobDesc {
    int32_t net;
    int32_t via_class;
    int32_t rx0, ry0, rx1, ry1;
    int32_t tx0, ty0, tx1, ty1;
    uint32_t scratch_base;    // filled by GPU runner during chunking
    uint32_t site_base;       // filled by GPU runner during chunking
    uint32_t src_off, src_cnt;
    uint32_t goal_off, goal_cnt;
    uint32_t term_off, term_cnt;
    uint32_t own_exact_off, own_exact_cnt;
    uint32_t own_margin_off, own_margin_cnt;
    uint32_t own_via_off, own_via_cnt;
    uint32_t corr_off;        // offset into corr_bits (uint32_t words)
    int32_t corr_on;
    int32_t corr_cx0, corr_cy0, corr_cw, corr_ch;
    float pres;
    float via_cost;
    float hw;
    uint32_t no_track_layers;
    int32_t hard;
    int32_t allow_via;
};

struct HrGpuBatchReq {
    const HrGpuJobDesc* jobs;
    uint32_t num_jobs;
    const int32_t* sources;        // global node ids
    uint32_t num_sources;
    const int32_t* goals;          // global node ids
    uint32_t num_goals;
    const HrGpuTermCell* terms;
    uint32_t num_terms;
    const int32_t* own_vias;       // global 2D site indices y*nx+x
    uint32_t num_own_vias;
    const uint32_t* corr_bits;
    uint32_t num_corr_words;
    uint32_t path_cap;             // max nodes per path (e.g. 4096)
};

struct HrGpuJobRes {
    uint32_t goal_cost_bits;
    uint32_t path_len;        // 0 = not found, > path_cap = overflow/unconverged
    uint32_t rounds;
    uint32_t expanded_cells;
};

struct HrGpuStats {
    uint64_t batches;
    uint64_t jobs_total;
    uint64_t jobs_found;
    uint64_t sync_calls;
    double sync_ms;
    double own_upload_ms;
    double batch_upload_ms;
    double kernel_ms;
    double readback_ms;
};

struct HrGpuWbCtx;

#ifdef _WIN32
#define HR_GPU_API __declspec(dllexport)
#else
#define HR_GPU_API __attribute__((visibility("default")))
#endif

HR_GPU_API HrGpuWbCtx* hr_gpu_wb_create(const HrGpuBoardStatic* board, char* device_name_out, int device_name_cap,
                                        char* err_out, int err_cap);
HR_GPU_API int hr_gpu_wb_sync_dynamic(HrGpuWbCtx* ctx, const HrGpuBoardDynamic* dyn, char* err_out, int err_cap);
HR_GPU_API int hr_gpu_wb_upload_own(HrGpuWbCtx* ctx, const uint32_t* own_exact, uint32_t n_exact,
                                    const uint32_t* own_margin, uint32_t n_margin, char* err_out, int err_cap);
HR_GPU_API int hr_gpu_wb_solve_batch(HrGpuWbCtx* ctx, const HrGpuBatchReq* req, HrGpuJobRes* res_out,
                                     int32_t* paths_out, char* err_out, int err_cap);
HR_GPU_API void hr_gpu_wb_stats(const HrGpuWbCtx* ctx, HrGpuStats* out);
HR_GPU_API void hr_gpu_wb_destroy(HrGpuWbCtx* ctx);

#ifdef __cplusplus
}
#endif
