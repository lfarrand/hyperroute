// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/geometry.hpp"
#include "kr/gui_document.hpp"
#include "kr/gui_pcb.hpp"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace kr {

struct Vec3 {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;
    bool operator==(const Vec3&) const = default;
};

struct Box3 {
    Vec3 min{1e300, 1e300, 1e300};
    Vec3 max{-1e300, -1e300, -1e300};

    bool empty() const { return min.x > max.x || min.y > max.y || min.z > max.z; }
    void add(Vec3 p);
    void merge(const Box3& other);
};

// Camera state for offscreen 3D rendering and 3D ray picking.
struct Scene3DCamera {
    Vec3 target_um{};
    double yaw_deg = 0.0;
    double pitch_deg = 60.0;
    double distance_um = 50000.0;
    double fov_y_deg = 45.0;
    std::uint32_t width = 800;
    std::uint32_t height = 600;

    bool operator==(const Scene3DCamera&) const = default;
};

// Unified object identity shared between the 2D board view, the 3D view, and the inspector.
struct SceneSelectionId {
    GuiPcbKind kind = GuiPcbKind::Part;
    std::size_t index = 0;
    std::size_t pad = 0;
    std::string object_key;
    std::string reference;
    std::string net_name;

    bool operator==(const SceneSelectionId&) const = default;
};

struct Scene3DPrimitive {
    SceneSelectionId selection;
    Box3 bounds_um;
    std::optional<Shape> shape_2d;
    std::string layer;
    std::uint32_t triangle_count = 0;
    bool selectable = true;
};

struct Scene3DGeometry {
    std::uint64_t revision_id = 0;
    Box3 board_bounds_um;
    double board_thickness_um = 1600.0;
    std::uint64_t total_triangles = 0;
    std::vector<Scene3DPrimitive> primitives;
};

enum class GraphicsBackendKind { Mock, Direct3D11, OpenGL };

struct WorkerContextHandle {
    std::uint64_t id = 0;
    std::uint64_t device_id = 0;
    std::uint64_t share_group_id = 0;
    GraphicsBackendKind kind = GraphicsBackendKind::Mock;

    bool valid() const { return id != 0; }
    bool operator==(const WorkerContextHandle&) const = default;
};

struct TextureHandle {
    std::uint64_t id = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;

    bool valid() const { return id != 0 && width > 0 && height > 0; }
    bool operator==(const TextureHandle&) const = default;
};

struct FenceToken {
    std::uint64_t value = 0;

    bool valid() const { return value != 0; }
    bool operator==(const FenceToken&) const = default;
};

enum class TextureSlotState { Free, Rendering, ReadyForUi, InUseByUi, Retiring };

// Graphics backend interface for offscreen 3D rendering on the worker thread.
class Scene3DBackend {
public:
    virtual ~Scene3DBackend() = default;
    virtual GraphicsBackendKind kind() const = 0;

    // Worker-thread graphics context lifecycle.
    virtual WorkerContextHandle create_worker_context() = 0;
    virtual void make_worker_context_current(WorkerContextHandle context) = 0;
    virtual void destroy_worker_context(WorkerContextHandle context) = 0;

    // Offscreen texture lifecycle on the worker context.
    virtual TextureHandle create_offscreen_texture(WorkerContextHandle context,
                                                   std::uint32_t width,
                                                   std::uint32_t height) = 0;
    virtual void destroy_offscreen_texture(WorkerContextHandle context,
                                           TextureHandle texture) = 0;

    // Offscreen draw submission and GPU completion fence checks.
    virtual FenceToken render_offscreen(WorkerContextHandle context,
                                        TextureHandle target,
                                        const Scene3DGeometry& scene,
                                        const Scene3DCamera& camera,
                                        const std::function<bool()>& should_cancel) = 0;
    virtual bool is_fence_complete(FenceToken fence) const = 0;
    virtual void wait_fence(FenceToken fence) = 0;

    // Interface-thread texture read boundaries.
    virtual void begin_ui_texture_read(TextureHandle texture, FenceToken completed_fence) = 0;
    virtual void end_ui_texture_read(TextureHandle texture) = 0;

    // Final device release after the worker thread stops.
    virtual void release_device() = 0;
    virtual bool is_device_released() const = 0;
};

enum class BackendEventKind {
    WorkerContextCreated,
    WorkerContextCurrent,
    TextureCreated,
    OffscreenRendered,
    FenceCompleted,
    UiReadBegin,
    UiReadEnd,
    TextureDestroyed,
    WorkerContextDestroyed,
    DeviceReleased,
};

struct BackendAuditReport {
    std::size_t violations_total = 0;
    std::size_t violation_wrong_thread = 0;
    std::size_t violation_read_before_fence = 0;
    std::size_t violation_reuse_before_fence = 0;
    std::size_t violation_concurrent_access = 0;
    std::size_t violation_use_after_release = 0;
    std::size_t violation_device_before_worker_stop = 0;
    std::size_t violation_context_mismatch = 0;
    std::size_t textures_created = 0;
    std::size_t textures_destroyed = 0;
    std::size_t renders_submitted = 0;
    std::size_t ui_reads = 0;
    bool worker_thread_distinct = false;
    bool separate_context_used = false;
    bool device_released = false;
    std::vector<BackendEventKind> events;
};

// Deterministic headless backend that enforces Direct3D 11, OpenGL, or Mock threading rules.
class SimulatedGraphicsBackend final : public Scene3DBackend {
public:
    explicit SimulatedGraphicsBackend(GraphicsBackendKind kind = GraphicsBackendKind::Mock);

    GraphicsBackendKind kind() const override { return kind_; }

    WorkerContextHandle create_worker_context() override;
    void make_worker_context_current(WorkerContextHandle context) override;
    void destroy_worker_context(WorkerContextHandle context) override;

    TextureHandle create_offscreen_texture(WorkerContextHandle context,
                                           std::uint32_t width,
                                           std::uint32_t height) override;
    void destroy_offscreen_texture(WorkerContextHandle context,
                                   TextureHandle texture) override;

    FenceToken render_offscreen(WorkerContextHandle context,
                                TextureHandle target,
                                const Scene3DGeometry& scene,
                                const Scene3DCamera& camera,
                                const std::function<bool()>& should_cancel) override;
    bool is_fence_complete(FenceToken fence) const override;
    void wait_fence(FenceToken fence) override;

    void begin_ui_texture_read(TextureHandle texture, FenceToken completed_fence) override;
    void end_ui_texture_read(TextureHandle texture) override;

    void release_device() override;
    bool is_device_released() const override;

    // Test controls for manual GPU fence completion and render hooks.
    void set_manual_fence_completion(bool manual);
    void complete_fence(FenceToken fence);
    void complete_all_fences();
    void set_render_hook(std::function<void(const Scene3DGeometry&, const Scene3DCamera&,
                                            const std::function<bool()>&)> hook);
    BackendAuditReport audit_report() const;

private:
    struct TextureRecord {
        TextureHandle handle;
        bool alive = false;
        bool ui_reading = false;
        bool worker_rendering = false;
        FenceToken last_fence;
    };

    void record_violation(std::size_t BackendAuditReport::* field);
    void check_worker_context(WorkerContextHandle context, bool require_current);
    TextureRecord* find_alive_texture(TextureHandle handle);

    GraphicsBackendKind kind_;
    std::thread::id ui_thread_id_;
    std::uint64_t ui_device_id_ = 1;
    std::uint64_t ui_share_group_id_ = 100;

    mutable std::mutex mutex_;
    mutable std::condition_variable fence_cv_;
    std::optional<std::thread::id> worker_thread_id_;
    WorkerContextHandle worker_context_{};
    bool worker_context_alive_ = false;
    bool worker_context_current_ = false;
    bool device_released_ = false;
    bool manual_fence_completion_ = false;
    std::uint64_t next_context_id_ = 10;
    std::uint64_t next_texture_id_ = 1;
    std::uint64_t next_fence_value_ = 1;
    std::vector<TextureRecord> textures_;
    std::vector<bool> fence_complete_;
    std::function<void(const Scene3DGeometry&, const Scene3DCamera&,
                       const std::function<bool()>&)> render_hook_;
    BackendAuditReport report_;
};

enum class SceneJobKind { LoadBoard, UpdateCamera, Resize };

struct SceneRenderRequest {
    SceneJobKind kind = SceneJobKind::LoadBoard;
    std::uint64_t revision_id = 0;
    std::shared_ptr<const GuiSnapshot> snapshot;
    Scene3DCamera camera;
    std::vector<std::string> visible_layers;
    bool fit_camera = false;
};

enum class SubmitStatus {
    Queued,
    SupersededQueued,
    RejectedStaleRevision,
    RejectedInvalid,
    RejectedShutDown,
};

enum class PickStatus { Hit, Miss, StaleRevision, NoFrame };

struct ScenePickResult {
    PickStatus status = PickStatus::NoFrame;
    std::uint64_t frame_revision = 0;
    std::uint64_t active_revision = 0;
    std::optional<SceneSelectionId> selection;
    Vec3 world_point_um{};
};

struct SceneWorkerConfig {
    std::size_t max_queue_depth = 4;
    std::size_t texture_slot_count = 3;
    bool release_device_on_shutdown = true;
    std::function<void(std::uint64_t revision_id, std::size_t step_index)> on_build_step;
};

struct SceneWorkerStats {
    std::uint64_t submitted_jobs = 0;
    std::uint64_t completed_frames = 0;
    std::uint64_t presented_frames = 0;
    std::uint64_t jobs_superseded = 0;
    std::uint64_t jobs_canceled = 0;
    std::uint64_t jobs_dropped_overflow = 0;
    std::uint64_t stale_requests_dropped = 0;
    std::uint64_t stale_frames_discarded = 0;
    std::uint64_t stale_picks_discarded = 0;
    std::size_t peak_queue_depth = 0;
    std::size_t current_queue_depth = 0;
    std::uint64_t active_revision = 0;
    bool worker_busy = false;
};

struct SceneWorkerState;

// RAII lease that keeps an offscreen texture in the InUseByUi state while displayed.
class FrameLease {
public:
    FrameLease() = default;
    ~FrameLease();

    FrameLease(const FrameLease&) = delete;
    FrameLease& operator=(const FrameLease&) = delete;
    FrameLease(FrameLease&& other) noexcept;
    FrameLease& operator=(FrameLease&& other) noexcept;

    void release();

    bool valid() const { return state_ != nullptr && token_ != 0 && texture_.valid(); }
    TextureHandle texture() const { return texture_; }
    FenceToken fence() const { return fence_; }
    std::uint64_t revision_id() const { return revision_id_; }
    std::uint64_t frame_sequence() const { return frame_sequence_; }
    const Scene3DCamera& camera() const { return camera_; }
    const std::shared_ptr<const Scene3DGeometry>& geometry() const { return geometry_; }
    bool is_current() const;

private:
    friend class Scene3DWorker;

    FrameLease(std::shared_ptr<SceneWorkerState> state,
               std::size_t slot_index,
               std::uint64_t token,
               TextureHandle texture,
               FenceToken fence,
               std::uint64_t revision_id,
               std::uint64_t frame_sequence,
               Scene3DCamera camera,
               std::shared_ptr<const Scene3DGeometry> geometry);

    std::shared_ptr<SceneWorkerState> state_;
    std::size_t slot_index_ = 0;
    std::uint64_t token_ = 0;
    TextureHandle texture_{};
    FenceToken fence_{};
    std::uint64_t revision_id_ = 0;
    std::uint64_t frame_sequence_ = 0;
    Scene3DCamera camera_{};
    std::shared_ptr<const Scene3DGeometry> geometry_;
};

// Dedicated background thread that builds 3D board geometry and renders offscreen textures.
class Scene3DWorker {
public:
    explicit Scene3DWorker(std::shared_ptr<Scene3DBackend> backend,
                           SceneWorkerConfig config = {});
    ~Scene3DWorker();

    Scene3DWorker(const Scene3DWorker&) = delete;
    Scene3DWorker& operator=(const Scene3DWorker&) = delete;

    // Non-blocking interface-thread operations.
    SubmitStatus try_submit(SceneRenderRequest request);
    std::optional<FrameLease> poll_latest_frame();
    void cancel_pending();
    void set_active_revision(std::uint64_t revision_id);
    std::uint64_t active_revision() const;
    ScenePickResult pick_3d(const FrameLease& frame, Vec2 pixel) const;
    SceneWorkerStats stats() const;
    std::vector<TextureSlotState> slot_states() const;

    // Stop the worker thread, destroy textures and context, then release the device.
    void shutdown();
    bool is_shut_down() const;

private:
    void worker_loop();
    void reclaim_retired_slots(WorkerContextHandle context,
                               std::uint32_t keep_width,
                               std::uint32_t keep_height,
                               bool destroy_all);

    std::shared_ptr<SceneWorkerState> state_;
    std::thread worker_thread_;
};

// Geometry, camera, and unified 2D/3D selection helpers.
SceneSelectionId make_selection_id(const GuiPcb& view,
                                   const GuiPcbObject& obj,
                                   const GuiDesign* design = nullptr);
bool selection_matches_2d(const SceneSelectionId& selection,
                          const GuiPcb& view,
                          const GuiDesign* design = nullptr);
Scene3DCamera fit_scene_camera(const Box3& bounds,
                               std::uint32_t width,
                               std::uint32_t height,
                               double yaw_deg = 0.0,
                               double pitch_deg = 60.0);
std::optional<Vec2> project_world_to_pixel(const Scene3DCamera& camera, Vec3 world_um);
std::optional<SceneSelectionId> pick_scene_geometry(const Scene3DGeometry& geometry,
                                                    const Scene3DCamera& camera,
                                                    Vec2 pixel,
                                                    Vec3* hit_point_um = nullptr);
std::optional<Scene3DGeometry> build_scene_3d_geometry(
    const GuiSnapshot& snapshot,
    const std::vector<std::string>& visible_layers = {},
    const std::function<bool()>& should_cancel = {},
    const std::function<void(std::uint64_t, std::size_t)>& on_build_step = {});

}  // namespace kr
