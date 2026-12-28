// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/scene_worker.hpp"

#include "board_shapes.hpp"

#include <algorithm>
#include <cmath>
#include <deque>
#include <limits>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDefaultBoardThicknessUm = 1600.0;
constexpr double kCopperHalfHeightUm = 20.0;
constexpr double kPartHalfFootprintUm = 600.0;
constexpr double kPartBodyHeightUm = 1000.0;
constexpr double kShapePickToleranceUm = 10.0;

Vec3 add3(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 sub3(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 scale3(Vec3 a, double s) { return {a.x * s, a.y * s, a.z * s}; }
double dot3(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 cross3(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
Vec3 normalize3(Vec3 v) {
    const double len = std::sqrt(dot3(v, v));
    if (len <= 1e-12) return {0.0, 0.0, -1.0};
    return scale3(v, 1.0 / len);
}

struct CameraBasis {
    Vec3 eye;
    Vec3 forward;
    Vec3 right;
    Vec3 up;
    double half_w = 1.0;
    double half_h = 1.0;
};

CameraBasis compute_camera_basis(const Scene3DCamera& camera) {
    const double yaw = camera.yaw_deg * (kPi / 180.0);
    const double clamped_pitch = std::clamp(camera.pitch_deg, -89.9, 89.9);
    const double pitch = clamped_pitch * (kPi / 180.0);
    const double dist = std::max(100.0, camera.distance_um);
    const double cos_p = std::cos(pitch);
    const double sin_p = std::sin(pitch);

    const Vec3 offset{cos_p * std::sin(yaw) * dist, -cos_p * std::cos(yaw) * dist, sin_p * dist};
    const Vec3 eye = add3(camera.target_um, offset);
    const Vec3 forward = normalize3(sub3(camera.target_um, eye));
    const Vec3 world_up = std::abs(clamped_pitch) < 89.5
                              ? Vec3{0.0, 0.0, 1.0}
                              : Vec3{-std::sin(yaw), std::cos(yaw), 0.0};
    const Vec3 right = normalize3(cross3(forward, world_up));
    const Vec3 up = cross3(right, forward);

    const double fov = std::clamp(camera.fov_y_deg, 5.0, 140.0) * (kPi / 180.0);
    const double aspect = static_cast<double>(camera.width) / static_cast<double>(camera.height);
    const double half_h = std::tan(fov * 0.5);
    const double half_w = half_h * aspect;
    return {eye, forward, right, up, half_w, half_h};
}

std::string lookup_object_key(const GuiDesign* design, std::size_t byte_start) {
    if (!design) return {};
    const auto it = design->object_keys.find(byte_start);
    return it != design->object_keys.end() ? it->second : std::string{};
}

int selection_priority(GuiPcbKind kind) {
    switch (kind) {
        case GuiPcbKind::Pad: return 5;
        case GuiPcbKind::Part: return 4;
        case GuiPcbKind::Via: return 3;
        case GuiPcbKind::Segment:
        case GuiPcbKind::Arc: return 2;
        case GuiPcbKind::Zone: return 1;
        case GuiPcbKind::Edge: return 0;
    }
    return 0;
}

bool layer_is_visible(const std::vector<std::string>& visible_layers, std::string_view layer) {
    if (visible_layers.empty()) return true;
    return std::find(visible_layers.begin(), visible_layers.end(), layer) != visible_layers.end();
}

double layer_z_um(const std::vector<std::string>& copper_layers,
                  std::string_view layer,
                  double thickness_um) {
    const double half_t = thickness_um * 0.5;
    if (copper_layers.size() <= 1) return half_t;
    const auto it = std::find(copper_layers.begin(), copper_layers.end(), layer);
    if (it == copper_layers.end()) return half_t;
    const double index = static_cast<double>(it - copper_layers.begin());
    const double span = static_cast<double>(copper_layers.size() - 1);
    return half_t - (thickness_um * index) / span;
}

std::optional<std::pair<double, double>> intersect_ray_box(Vec3 origin, Vec3 dir, const Box3& box) {
    if (box.empty()) return std::nullopt;
    double tmin = -std::numeric_limits<double>::infinity();
    double tmax = std::numeric_limits<double>::infinity();
    const double o[3] = {origin.x, origin.y, origin.z};
    const double d[3] = {dir.x, dir.y, dir.z};
    const double bmin[3] = {box.min.x, box.min.y, box.min.z};
    const double bmax[3] = {box.max.x, box.max.y, box.max.z};

    for (int axis = 0; axis < 3; ++axis) {
        if (std::abs(d[axis]) < 1e-12) {
            if (o[axis] < bmin[axis] || o[axis] > bmax[axis]) return std::nullopt;
            continue;
        }
        double t0 = (bmin[axis] - o[axis]) / d[axis];
        double t1 = (bmax[axis] - o[axis]) / d[axis];
        if (t0 > t1) std::swap(t0, t1);
        tmin = std::max(tmin, t0);
        tmax = std::min(tmax, t1);
        if (tmax < tmin) return std::nullopt;
    }
    if (tmax < 0.0) return std::nullopt;
    return std::make_pair(std::max(0.0, tmin), tmax);
}

struct QueuedSceneJob {
    std::uint64_t job_id = 0;
    SceneRenderRequest request;
};

struct TextureSlot {
    TextureSlotState state = TextureSlotState::Free;
    TextureHandle texture{};
    FenceToken render_fence{};
    std::uint64_t revision_id = 0;
    std::uint64_t frame_sequence = 0;
    std::uint64_t lease_token = 0;
    bool retire_on_release = false;
    Scene3DCamera camera{};
    std::shared_ptr<const Scene3DGeometry> geometry;
};

}  // namespace

struct SceneWorkerState {
    std::shared_ptr<Scene3DBackend> backend;
    SceneWorkerConfig config;

    mutable std::mutex mutex;
    std::condition_variable cv;
    bool context_initialized = false;
    bool shut_down = false;
    bool stop_requested = false;
    bool worker_stopped = false;
    bool worker_busy = false;
    std::uint64_t active_revision = 0;
    std::uint64_t active_job_revision = 0;
    std::uint64_t cancel_epoch = 0;
    std::uint64_t next_job_id = 1;
    std::uint64_t next_frame_sequence = 0;
    std::uint64_t next_lease_token = 0;
    std::uint32_t latest_target_width = 0;
    std::uint32_t latest_target_height = 0;
    std::deque<QueuedSceneJob> queue;
    std::vector<TextureSlot> slots;
    SceneWorkerStats stats;
};

void Box3::add(Vec3 p) {
    min.x = std::min(min.x, p.x);
    min.y = std::min(min.y, p.y);
    min.z = std::min(min.z, p.z);
    max.x = std::max(max.x, p.x);
    max.y = std::max(max.y, p.y);
    max.z = std::max(max.z, p.z);
}

void Box3::merge(const Box3& other) {
    if (other.empty()) return;
    add(other.min);
    add(other.max);
}

// ---------------------------------------------------------------------------
// SimulatedGraphicsBackend
// ---------------------------------------------------------------------------

SimulatedGraphicsBackend::SimulatedGraphicsBackend(GraphicsBackendKind kind)
    : kind_(kind), ui_thread_id_(std::this_thread::get_id()) {}

void SimulatedGraphicsBackend::record_violation(std::size_t BackendAuditReport::* field) {
    ++report_.violations_total;
    ++(report_.*field);
}

void SimulatedGraphicsBackend::check_worker_context(WorkerContextHandle context, bool require_current) {
    if (device_released_) record_violation(&BackendAuditReport::violation_use_after_release);
    if (!worker_thread_id_ || std::this_thread::get_id() != *worker_thread_id_) {
        record_violation(&BackendAuditReport::violation_wrong_thread);
    }
    if (!worker_context_alive_ || context != worker_context_ ||
        (require_current && !worker_context_current_)) {
        record_violation(&BackendAuditReport::violation_context_mismatch);
    }
}

SimulatedGraphicsBackend::TextureRecord* SimulatedGraphicsBackend::find_alive_texture(TextureHandle handle) {
    if (handle.id == 0 || handle.id > textures_.size()) {
        record_violation(&BackendAuditReport::violation_use_after_release);
        return nullptr;
    }
    auto& rec = textures_[static_cast<std::size_t>(handle.id - 1)];
    if (!rec.alive || rec.handle != handle) {
        record_violation(&BackendAuditReport::violation_use_after_release);
        return nullptr;
    }
    return &rec;
}

WorkerContextHandle SimulatedGraphicsBackend::create_worker_context() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (device_released_) record_violation(&BackendAuditReport::violation_use_after_release);
    const auto tid = std::this_thread::get_id();
    worker_thread_id_ = tid;
    if (tid == ui_thread_id_) {
        record_violation(&BackendAuditReport::violation_wrong_thread);
    } else {
        report_.worker_thread_distinct = true;
    }
    const std::uint64_t device_id = kind_ == GraphicsBackendKind::OpenGL ? ui_device_id_ : ui_device_id_ + 1;
    const std::uint64_t share_group = kind_ == GraphicsBackendKind::OpenGL ? ui_share_group_id_ : 0;
    worker_context_ = {next_context_id_++, device_id, share_group, kind_};
    worker_context_alive_ = true;
    worker_context_current_ = false;
    report_.separate_context_used = worker_context_.valid() &&
                                    (kind_ == GraphicsBackendKind::OpenGL
                                         ? worker_context_.share_group_id == ui_share_group_id_
                                         : worker_context_.device_id != ui_device_id_);
    report_.events.push_back(BackendEventKind::WorkerContextCreated);
    return worker_context_;
}

void SimulatedGraphicsBackend::make_worker_context_current(WorkerContextHandle context) {
    std::lock_guard<std::mutex> lock(mutex_);
    check_worker_context(context, false);
    worker_context_current_ = true;
    report_.events.push_back(BackendEventKind::WorkerContextCurrent);
}

void SimulatedGraphicsBackend::destroy_worker_context(WorkerContextHandle context) {
    std::lock_guard<std::mutex> lock(mutex_);
    check_worker_context(context, false);
    for (const auto& rec : textures_) {
        if (rec.alive) record_violation(&BackendAuditReport::violation_use_after_release);
    }
    worker_context_alive_ = false;
    worker_context_current_ = false;
    report_.events.push_back(BackendEventKind::WorkerContextDestroyed);
}

TextureHandle SimulatedGraphicsBackend::create_offscreen_texture(WorkerContextHandle context,
                                                                 std::uint32_t width,
                                                                 std::uint32_t height) {
    std::lock_guard<std::mutex> lock(mutex_);
    check_worker_context(context, true);
    const TextureHandle handle{next_texture_id_++, width, height};
    textures_.push_back({handle, true, false, false, {}});
    ++report_.textures_created;
    report_.events.push_back(BackendEventKind::TextureCreated);
    return handle;
}

void SimulatedGraphicsBackend::destroy_offscreen_texture(WorkerContextHandle context,
                                                         TextureHandle texture) {
    std::lock_guard<std::mutex> lock(mutex_);
    check_worker_context(context, true);
    auto* rec = find_alive_texture(texture);
    if (!rec) return;
    if (rec->ui_reading || rec->worker_rendering) {
        record_violation(&BackendAuditReport::violation_concurrent_access);
    }
    if (rec->last_fence.valid() &&
        (rec->last_fence.value > fence_complete_.size() ||
         !fence_complete_[static_cast<std::size_t>(rec->last_fence.value - 1)])) {
        record_violation(&BackendAuditReport::violation_reuse_before_fence);
    }
    rec->alive = false;
    ++report_.textures_destroyed;
    report_.events.push_back(BackendEventKind::TextureDestroyed);
}

FenceToken SimulatedGraphicsBackend::render_offscreen(WorkerContextHandle context,
                                                      TextureHandle target,
                                                      const Scene3DGeometry& scene,
                                                      const Scene3DCamera& camera,
                                                      const std::function<bool()>& should_cancel) {
    std::function<void(const Scene3DGeometry&, const Scene3DCamera&, const std::function<bool()>&)> hook;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        check_worker_context(context, true);
        auto* rec = find_alive_texture(target);
        if (!rec) return {};
        if (rec->ui_reading || rec->worker_rendering) {
            record_violation(&BackendAuditReport::violation_concurrent_access);
        }
        if (rec->last_fence.valid() &&
            (rec->last_fence.value > fence_complete_.size() ||
             !fence_complete_[static_cast<std::size_t>(rec->last_fence.value - 1)])) {
            record_violation(&BackendAuditReport::violation_reuse_before_fence);
        }
        rec->worker_rendering = true;
        hook = render_hook_;
    }

    if (hook) hook(scene, camera, should_cancel);

    std::lock_guard<std::mutex> lock(mutex_);
    auto& rec = textures_[static_cast<std::size_t>(target.id - 1)];
    rec.worker_rendering = false;
    const FenceToken fence{next_fence_value_++};
    const bool complete_now = !manual_fence_completion_;
    fence_complete_.push_back(complete_now);
    rec.last_fence = fence;
    ++report_.renders_submitted;
    report_.events.push_back(BackendEventKind::OffscreenRendered);
    if (complete_now) report_.events.push_back(BackendEventKind::FenceCompleted);
    return fence;
}

bool SimulatedGraphicsBackend::is_fence_complete(FenceToken fence) const {
    if (!fence.valid()) return true;
    std::lock_guard<std::mutex> lock(mutex_);
    return fence.value <= fence_complete_.size() &&
           fence_complete_[static_cast<std::size_t>(fence.value - 1)];
}

void SimulatedGraphicsBackend::wait_fence(FenceToken fence) {
    if (!fence.valid()) return;
    std::unique_lock<std::mutex> lock(mutex_);
    fence_cv_.wait(lock, [&] {
        return fence.value <= fence_complete_.size() &&
               fence_complete_[static_cast<std::size_t>(fence.value - 1)];
    });
}

void SimulatedGraphicsBackend::begin_ui_texture_read(TextureHandle texture, FenceToken completed_fence) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (device_released_) record_violation(&BackendAuditReport::violation_use_after_release);
    if (std::this_thread::get_id() != ui_thread_id_) {
        record_violation(&BackendAuditReport::violation_wrong_thread);
    }
    auto* rec = find_alive_texture(texture);
    if (!rec) return;
    if (rec->worker_rendering || rec->ui_reading) {
        record_violation(&BackendAuditReport::violation_concurrent_access);
    }
    if (!completed_fence.valid() || completed_fence.value > fence_complete_.size() ||
        !fence_complete_[static_cast<std::size_t>(completed_fence.value - 1)]) {
        record_violation(&BackendAuditReport::violation_read_before_fence);
    }
    rec->ui_reading = true;
    ++report_.ui_reads;
    report_.events.push_back(BackendEventKind::UiReadBegin);
}

void SimulatedGraphicsBackend::end_ui_texture_read(TextureHandle texture) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (device_released_) record_violation(&BackendAuditReport::violation_use_after_release);
    if (std::this_thread::get_id() != ui_thread_id_) {
        record_violation(&BackendAuditReport::violation_wrong_thread);
    }
    auto* rec = find_alive_texture(texture);
    if (!rec) return;
    if (!rec->ui_reading) {
        record_violation(&BackendAuditReport::violation_use_after_release);
        return;
    }
    rec->ui_reading = false;
    report_.events.push_back(BackendEventKind::UiReadEnd);
}

void SimulatedGraphicsBackend::release_device() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (std::this_thread::get_id() != ui_thread_id_) {
        record_violation(&BackendAuditReport::violation_wrong_thread);
    }
    if (worker_context_alive_) {
        record_violation(&BackendAuditReport::violation_device_before_worker_stop);
    }
    for (const auto& rec : textures_) {
        if (rec.alive) record_violation(&BackendAuditReport::violation_device_before_worker_stop);
    }
    device_released_ = true;
    report_.device_released = true;
    report_.events.push_back(BackendEventKind::DeviceReleased);
}

bool SimulatedGraphicsBackend::is_device_released() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return device_released_;
}

void SimulatedGraphicsBackend::set_manual_fence_completion(bool manual) {
    std::lock_guard<std::mutex> lock(mutex_);
    manual_fence_completion_ = manual;
}

void SimulatedGraphicsBackend::complete_fence(FenceToken fence) {
    if (!fence.valid()) return;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (fence.value <= fence_complete_.size() &&
            !fence_complete_[static_cast<std::size_t>(fence.value - 1)]) {
            fence_complete_[static_cast<std::size_t>(fence.value - 1)] = true;
            report_.events.push_back(BackendEventKind::FenceCompleted);
        }
    }
    fence_cv_.notify_all();
}

void SimulatedGraphicsBackend::complete_all_fences() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (std::size_t i = 0; i < fence_complete_.size(); ++i) {
            if (!fence_complete_[i]) {
                fence_complete_[i] = true;
                report_.events.push_back(BackendEventKind::FenceCompleted);
            }
        }
    }
    fence_cv_.notify_all();
}

void SimulatedGraphicsBackend::set_render_hook(
    std::function<void(const Scene3DGeometry&, const Scene3DCamera&,
                       const std::function<bool()>&)> hook) {
    std::lock_guard<std::mutex> lock(mutex_);
    render_hook_ = std::move(hook);
}

BackendAuditReport SimulatedGraphicsBackend::audit_report() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return report_;
}

// ---------------------------------------------------------------------------
// FrameLease
// ---------------------------------------------------------------------------

FrameLease::FrameLease(std::shared_ptr<SceneWorkerState> state,
                       std::size_t slot_index,
                       std::uint64_t token,
                       TextureHandle texture,
                       FenceToken fence,
                       std::uint64_t revision_id,
                       std::uint64_t frame_sequence,
                       Scene3DCamera camera,
                       std::shared_ptr<const Scene3DGeometry> geometry)
    : state_(std::move(state)),
      slot_index_(slot_index),
      token_(token),
      texture_(texture),
      fence_(fence),
      revision_id_(revision_id),
      frame_sequence_(frame_sequence),
      camera_(camera),
      geometry_(std::move(geometry)) {}

FrameLease::~FrameLease() { release(); }

FrameLease::FrameLease(FrameLease&& other) noexcept
    : state_(std::move(other.state_)),
      slot_index_(other.slot_index_),
      token_(other.token_),
      texture_(other.texture_),
      fence_(other.fence_),
      revision_id_(other.revision_id_),
      frame_sequence_(other.frame_sequence_),
      camera_(other.camera_),
      geometry_(std::move(other.geometry_)) {
    other.token_ = 0;
    other.texture_ = {};
    other.fence_ = {};
}

FrameLease& FrameLease::operator=(FrameLease&& other) noexcept {
    if (this != &other) {
        release();
        state_ = std::move(other.state_);
        slot_index_ = other.slot_index_;
        token_ = other.token_;
        texture_ = other.texture_;
        fence_ = other.fence_;
        revision_id_ = other.revision_id_;
        frame_sequence_ = other.frame_sequence_;
        camera_ = other.camera_;
        geometry_ = std::move(other.geometry_);
        other.token_ = 0;
        other.texture_ = {};
        other.fence_ = {};
    }
    return *this;
}

bool FrameLease::is_current() const {
    if (!valid()) return false;
    std::lock_guard<std::mutex> lock(state_->mutex);
    return !state_->shut_down && state_->active_revision == revision_id_;
}

void FrameLease::release() {
    if (!state_ || token_ == 0) return;
    TextureHandle tex_to_end{};
    bool should_end = false;
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        auto& slot = state_->slots[slot_index_];
        if (!state_->shut_down && slot.state == TextureSlotState::InUseByUi && slot.lease_token == token_) {
            tex_to_end = slot.texture;
            slot.lease_token = 0;
            should_end = true;
        }
    }
    if (should_end) {
        // Keep the slot in InUseByUi until end_ui_texture_read returns so the worker cannot touch it.
        state_->backend->end_ui_texture_read(tex_to_end);
        {
            std::lock_guard<std::mutex> lock(state_->mutex);
            auto& slot = state_->slots[slot_index_];
            const bool retire = slot.retire_on_release || state_->stop_requested;
            slot.retire_on_release = false;
            slot.state = retire ? TextureSlotState::Retiring : TextureSlotState::Free;
        }
        state_->cv.notify_all();
    }
    token_ = 0;
    texture_ = {};
    fence_ = {};
    geometry_.reset();
    state_.reset();
}

// ---------------------------------------------------------------------------
// Scene3DWorker
// ---------------------------------------------------------------------------

Scene3DWorker::Scene3DWorker(std::shared_ptr<Scene3DBackend> backend, SceneWorkerConfig config)
    : state_(std::make_shared<SceneWorkerState>()) {
    if (!backend) throw std::invalid_argument("Scene3DWorker requires a graphics backend.");
    config.max_queue_depth = std::clamp<std::size_t>(config.max_queue_depth, 1, 16);
    config.texture_slot_count = std::clamp<std::size_t>(config.texture_slot_count, 2, 4);
    state_->backend = std::move(backend);
    state_->config = std::move(config);
    state_->slots.resize(state_->config.texture_slot_count);

    worker_thread_ = std::thread(&Scene3DWorker::worker_loop, this);

    std::unique_lock<std::mutex> lock(state_->mutex);
    state_->cv.wait(lock, [&] { return state_->context_initialized || state_->worker_stopped; });
}

Scene3DWorker::~Scene3DWorker() { shutdown(); }

SubmitStatus Scene3DWorker::try_submit(SceneRenderRequest request) {
    SubmitStatus status = SubmitStatus::Queued;
    bool notify = false;
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (state_->shut_down) return SubmitStatus::RejectedShutDown;
        if (request.revision_id == 0 || request.camera.width == 0 || request.camera.height == 0) {
            return SubmitStatus::RejectedInvalid;
        }
        if (request.kind == SceneJobKind::LoadBoard) {
            if (!request.snapshot || !request.snapshot->design ||
                request.snapshot->revision != request.revision_id) {
                return SubmitStatus::RejectedInvalid;
            }
        }
        if (request.revision_id < state_->active_revision) {
            ++state_->stats.stale_requests_dropped;
            return SubmitStatus::RejectedStaleRevision;
        }

        bool superseded = false;
        bool push_job = true;
        if (request.revision_id > state_->active_revision) {
            state_->active_revision = request.revision_id;
            if (!state_->queue.empty()) {
                state_->stats.jobs_superseded += state_->queue.size();
                state_->queue.clear();
                superseded = true;
            }
            if (state_->worker_busy && state_->active_job_revision < state_->active_revision) {
                ++state_->cancel_epoch;
                superseded = true;
            }
            for (auto& slot : state_->slots) {
                if (slot.state == TextureSlotState::ReadyForUi &&
                    slot.revision_id != state_->active_revision) {
                    slot.state = TextureSlotState::Retiring;
                    ++state_->stats.stale_frames_discarded;
                } else if (slot.state == TextureSlotState::InUseByUi &&
                           slot.revision_id != state_->active_revision) {
                    slot.retire_on_release = true;
                }
            }
        } else {
            // Coalesce obsolete same-revision camera or resize jobs in the bounded queue.
            const bool size_changed = state_->latest_target_width != 0 &&
                                      (request.camera.width != state_->latest_target_width ||
                                       request.camera.height != state_->latest_target_height);
            if (request.kind == SceneJobKind::Resize || size_changed) {
                for (auto& slot : state_->slots) {
                    if (slot.state == TextureSlotState::ReadyForUi &&
                        (slot.texture.width != request.camera.width ||
                         slot.texture.height != request.camera.height)) {
                        slot.state = TextureSlotState::Retiring;
                    } else if (slot.state == TextureSlotState::InUseByUi &&
                               (slot.texture.width != request.camera.width ||
                                slot.texture.height != request.camera.height)) {
                        slot.retire_on_release = true;
                    }
                }
            }
            if (request.kind == SceneJobKind::LoadBoard) {
                if (!state_->queue.empty()) {
                    state_->stats.jobs_superseded += state_->queue.size();
                    state_->queue.clear();
                    superseded = true;
                }
                if (state_->worker_busy) {
                    ++state_->cancel_epoch;
                    superseded = true;
                }
            } else {
                // Keep a queued LoadBoard job and update its target camera and dimensions.
                bool updated_load = false;
                for (auto it = state_->queue.begin(); it != state_->queue.end();) {
                    if (it->request.kind == SceneJobKind::LoadBoard) {
                        it->request.camera = request.camera;
                        if (request.fit_camera) it->request.fit_camera = true;
                        if (!request.visible_layers.empty()) it->request.visible_layers = request.visible_layers;
                        updated_load = true;
                        ++it;
                    } else {
                        it = state_->queue.erase(it);
                        ++state_->stats.jobs_superseded;
                        superseded = true;
                    }
                }
                if (updated_load) {
                    push_job = false;
                    superseded = true;
                }
            }
        }

        state_->latest_target_width = request.camera.width;
        state_->latest_target_height = request.camera.height;
        if (push_job) {
            while (state_->queue.size() >= state_->config.max_queue_depth) {
                state_->queue.pop_front();
                ++state_->stats.jobs_dropped_overflow;
                superseded = true;
            }
            state_->queue.push_back({state_->next_job_id++, std::move(request)});
            state_->stats.peak_queue_depth = std::max(state_->stats.peak_queue_depth, state_->queue.size());
        }
        ++state_->stats.submitted_jobs;
        state_->stats.current_queue_depth = state_->queue.size();
        state_->stats.active_revision = state_->active_revision;
        status = superseded ? SubmitStatus::SupersededQueued : SubmitStatus::Queued;
        notify = true;
    }
    if (notify) state_->cv.notify_one();
    return status;
}

std::optional<FrameLease> Scene3DWorker::poll_latest_frame() {
    std::optional<std::size_t> ready_index;
    TextureHandle tex{};
    FenceToken fence{};
    std::uint64_t rev = 0;
    std::uint64_t seq = 0;
    std::uint64_t token = 0;
    Scene3DCamera cam{};
    std::shared_ptr<const Scene3DGeometry> geom;
    bool notify_worker = false;

    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (state_->shut_down) return std::nullopt;

        std::uint64_t best_seq = 0;
        for (std::size_t i = 0; i < state_->slots.size(); ++i) {
            auto& slot = state_->slots[i];
            if (slot.state != TextureSlotState::ReadyForUi) continue;
            if (slot.revision_id != state_->active_revision) {
                slot.state = TextureSlotState::Retiring;
                ++state_->stats.stale_frames_discarded;
                notify_worker = true;
                continue;
            }
            if (!state_->backend->is_fence_complete(slot.render_fence)) continue;
            if (slot.frame_sequence >= best_seq) {
                best_seq = slot.frame_sequence;
                ready_index = i;
            }
        }
        if (ready_index) {
            auto& chosen = state_->slots[*ready_index];
            chosen.state = TextureSlotState::InUseByUi;
            chosen.retire_on_release = false;
            token = ++state_->next_lease_token;
            chosen.lease_token = token;
            tex = chosen.texture;
            fence = chosen.render_fence;
            rev = chosen.revision_id;
            seq = chosen.frame_sequence;
            cam = chosen.camera;
            geom = chosen.geometry;
            ++state_->stats.presented_frames;
        }
    }

    if (notify_worker) state_->cv.notify_one();
    if (!ready_index) return std::nullopt;

    state_->backend->begin_ui_texture_read(tex, fence);
    return FrameLease(state_, *ready_index, token, tex, fence, rev, seq, cam, std::move(geom));
}

void Scene3DWorker::cancel_pending() {
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (state_->shut_down) return;
        state_->stats.jobs_canceled += state_->queue.size();
        state_->queue.clear();
        state_->stats.current_queue_depth = 0;
        if (state_->worker_busy) ++state_->cancel_epoch;
    }
    state_->cv.notify_all();
}

void Scene3DWorker::set_active_revision(std::uint64_t revision_id) {
    bool notify = false;
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (state_->shut_down || revision_id <= state_->active_revision) return;
        state_->active_revision = revision_id;
        state_->stats.active_revision = revision_id;
        if (!state_->queue.empty()) {
            state_->stats.jobs_superseded += state_->queue.size();
            state_->queue.clear();
            state_->stats.current_queue_depth = 0;
        }
        if (state_->worker_busy && state_->active_job_revision < revision_id) {
            ++state_->cancel_epoch;
            notify = true;
        }
        for (auto& slot : state_->slots) {
            if (slot.state == TextureSlotState::ReadyForUi && slot.revision_id != revision_id) {
                slot.state = TextureSlotState::Retiring;
                ++state_->stats.stale_frames_discarded;
                notify = true;
            } else if (slot.state == TextureSlotState::InUseByUi && slot.revision_id != revision_id) {
                slot.retire_on_release = true;
            }
        }
    }
    if (notify) state_->cv.notify_all();
}

std::uint64_t Scene3DWorker::active_revision() const {
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->active_revision;
}

ScenePickResult Scene3DWorker::pick_3d(const FrameLease& frame, Vec2 pixel) const {
    std::uint64_t current_rev = 0;
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        current_rev = state_->active_revision;
        if (!frame.valid() || !frame.geometry()) {
            return {PickStatus::NoFrame, 0, current_rev, std::nullopt, {}};
        }
        if (frame.revision_id() != current_rev || frame.geometry()->revision_id != current_rev) {
            ++state_->stats.stale_picks_discarded;
            return {PickStatus::StaleRevision, frame.revision_id(), current_rev, std::nullopt, {}};
        }
    }

    Vec3 hit_point{};
    auto picked = pick_scene_geometry(*frame.geometry(), frame.camera(), pixel, &hit_point);
    if (!picked) {
        return {PickStatus::Miss, frame.revision_id(), current_rev, std::nullopt, {}};
    }
    return {PickStatus::Hit, frame.revision_id(), current_rev, std::move(picked), hit_point};
}

SceneWorkerStats Scene3DWorker::stats() const {
    std::lock_guard<std::mutex> lock(state_->mutex);
    auto copy = state_->stats;
    copy.current_queue_depth = state_->queue.size();
    copy.active_revision = state_->active_revision;
    copy.worker_busy = state_->worker_busy;
    return copy;
}

std::vector<TextureSlotState> Scene3DWorker::slot_states() const {
    std::lock_guard<std::mutex> lock(state_->mutex);
    std::vector<TextureSlotState> out;
    out.reserve(state_->slots.size());
    for (const auto& slot : state_->slots) out.push_back(slot.state);
    return out;
}

bool Scene3DWorker::is_shut_down() const {
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->shut_down && state_->worker_stopped;
}

void Scene3DWorker::shutdown() {
    std::vector<std::pair<std::size_t, TextureHandle>> ui_held;
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (state_->shut_down) return;
        state_->shut_down = true;
        state_->stats.jobs_canceled += state_->queue.size();
        state_->queue.clear();
        state_->stats.current_queue_depth = 0;
        ++state_->cancel_epoch;
        for (std::size_t i = 0; i < state_->slots.size(); ++i) {
            auto& slot = state_->slots[i];
            if (slot.state == TextureSlotState::InUseByUi) {
                if (slot.lease_token != 0 && slot.texture.valid()) {
                    ui_held.emplace_back(i, slot.texture);
                    slot.lease_token = 0;
                }
            } else if (slot.state == TextureSlotState::ReadyForUi) {
                slot.state = TextureSlotState::Retiring;
            }
        }
    }

    // End every active interface-thread read before signaling the worker thread to destroy textures.
    for (const auto& [idx, tex] : ui_held) {
        (void)idx;
        state_->backend->end_ui_texture_read(tex);
    }

    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        for (const auto& [idx, tex] : ui_held) {
            (void)tex;
            state_->slots[idx].state = TextureSlotState::Retiring;
            state_->slots[idx].retire_on_release = false;
        }
        state_->stop_requested = true;
    }
    state_->cv.notify_all();

    if (worker_thread_.joinable()) worker_thread_.join();

    if (state_->config.release_device_on_shutdown && !state_->backend->is_device_released()) {
        state_->backend->release_device();
    }
}

void Scene3DWorker::reclaim_retired_slots(WorkerContextHandle context,
                                          std::uint32_t keep_width,
                                          std::uint32_t keep_height,
                                          bool destroy_all) {
    while (true) {
        std::optional<std::size_t> slot_idx;
        TextureHandle tex{};
        FenceToken fence{};
        {
            std::lock_guard<std::mutex> lock(state_->mutex);
            for (std::size_t i = 0; i < state_->slots.size(); ++i) {
                auto& slot = state_->slots[i];
                if (destroy_all) {
                    if (slot.texture.valid() || slot.render_fence.valid() ||
                        slot.state != TextureSlotState::Free) {
                        slot_idx = i;
                        tex = slot.texture;
                        fence = slot.render_fence;
                        break;
                    }
                } else if (slot.state == TextureSlotState::Retiring) {
                    slot_idx = i;
                    tex = slot.texture;
                    fence = slot.render_fence;
                    break;
                }
            }
        }
        if (!slot_idx) break;

        if (fence.valid() && !state_->backend->is_fence_complete(fence)) {
            state_->backend->wait_fence(fence);
        }
        const bool must_destroy = tex.valid() &&
                                  (destroy_all || keep_width == 0 || keep_height == 0 ||
                                   tex.width != keep_width || tex.height != keep_height);
        if (must_destroy) {
            state_->backend->destroy_offscreen_texture(context, tex);
            tex = {};
        }

        std::lock_guard<std::mutex> lock(state_->mutex);
        auto& slot = state_->slots[*slot_idx];
        slot.texture = tex;
        slot.render_fence = {};
        slot.geometry.reset();
        slot.revision_id = 0;
        slot.frame_sequence = 0;
        slot.retire_on_release = false;
        slot.state = TextureSlotState::Free;
    }
}

void Scene3DWorker::worker_loop() {
    WorkerContextHandle context = state_->backend->create_worker_context();
    state_->backend->make_worker_context_current(context);
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        state_->context_initialized = true;
    }
    state_->cv.notify_all();

    std::shared_ptr<const GuiSnapshot> cached_snapshot;
    std::shared_ptr<const Scene3DGeometry> cached_geometry;
    std::vector<std::string> cached_layers;

    while (true) {
        QueuedSceneJob job{};
        std::uint64_t job_cancel_epoch = 0;
        std::uint32_t target_w = 0;
        std::uint32_t target_h = 0;

        {
            std::unique_lock<std::mutex> lock(state_->mutex);
            state_->cv.wait(lock, [&] {
                if (state_->stop_requested || !state_->queue.empty()) return true;
                for (const auto& slot : state_->slots) {
                    if (slot.state == TextureSlotState::Retiring) return true;
                }
                return false;
            });

            if (state_->stop_requested) break;

            target_w = state_->latest_target_width;
            target_h = state_->latest_target_height;

            if (state_->queue.empty()) {
                lock.unlock();
                reclaim_retired_slots(context, target_w, target_h, false);
                continue;
            }

            job = std::move(state_->queue.front());
            state_->queue.pop_front();
            state_->stats.current_queue_depth = state_->queue.size();
            state_->worker_busy = true;
            state_->active_job_revision = job.request.revision_id;
            job_cancel_epoch = state_->cancel_epoch;
        }

        const auto should_cancel = [&]() -> bool {
            std::lock_guard<std::mutex> lock(state_->mutex);
            return state_->stop_requested ||
                   state_->cancel_epoch != job_cancel_epoch ||
                   job.request.revision_id != state_->active_revision;
        };

        reclaim_retired_slots(context, job.request.camera.width, job.request.camera.height, false);

        if (job.request.snapshot && job.request.snapshot->design) {
            cached_snapshot = job.request.snapshot;
        }

        std::shared_ptr<const Scene3DGeometry> geometry;
        const bool layers_changed = !job.request.visible_layers.empty() &&
                                    job.request.visible_layers != cached_layers;
        const bool need_build = job.request.kind == SceneJobKind::LoadBoard ||
                                !cached_geometry ||
                                cached_geometry->revision_id != job.request.revision_id ||
                                layers_changed;
        if (need_build) {
            const GuiSnapshot* source = nullptr;
            if (job.request.snapshot && job.request.snapshot->design) {
                source = job.request.snapshot.get();
            } else if (cached_snapshot && cached_snapshot->revision == job.request.revision_id) {
                source = cached_snapshot.get();
            }
            if (source) {
                auto built = build_scene_3d_geometry(*source,
                                                     job.request.visible_layers,
                                                     should_cancel,
                                                     state_->config.on_build_step);
                if (built) {
                    geometry = std::make_shared<const Scene3DGeometry>(std::move(*built));
                    cached_geometry = geometry;
                    cached_layers = job.request.visible_layers;
                }
            }
        } else {
            geometry = cached_geometry;
        }

        if (!geometry || should_cancel()) {
            std::lock_guard<std::mutex> lock(state_->mutex);
            if (!state_->stop_requested) {
                if (job.request.revision_id != state_->active_revision) {
                    ++state_->stats.stale_frames_discarded;
                } else {
                    ++state_->stats.jobs_canceled;
                }
            }
            state_->worker_busy = false;
            state_->active_job_revision = 0;
            continue;
        }

        // Acquire a free or unconsumed slot without blocking the interface thread.
        std::optional<std::size_t> slot_idx;
        TextureHandle slot_tex{};
        FenceToken prev_fence{};
        while (!slot_idx && !should_cancel()) {
            reclaim_retired_slots(context, job.request.camera.width, job.request.camera.height, false);
            std::unique_lock<std::mutex> lock(state_->mutex);
            if (state_->stop_requested || state_->cancel_epoch != job_cancel_epoch ||
                job.request.revision_id != state_->active_revision) {
                break;
            }
            for (std::size_t i = 0; i < state_->slots.size(); ++i) {
                const auto& slot = state_->slots[i];
                if (slot.state == TextureSlotState::Free && slot.texture.valid() &&
                    slot.texture.width == job.request.camera.width &&
                    slot.texture.height == job.request.camera.height) {
                    slot_idx = i;
                    break;
                }
            }
            if (!slot_idx) {
                for (std::size_t i = 0; i < state_->slots.size(); ++i) {
                    if (state_->slots[i].state == TextureSlotState::Free) {
                        slot_idx = i;
                        break;
                    }
                }
            }
            if (!slot_idx) {
                for (std::size_t i = 0; i < state_->slots.size(); ++i) {
                    if (state_->slots[i].state == TextureSlotState::ReadyForUi) {
                        slot_idx = i;
                        ++state_->stats.jobs_superseded;
                        break;
                    }
                }
            }
            if (slot_idx) {
                auto& slot = state_->slots[*slot_idx];
                slot.state = TextureSlotState::Rendering;
                slot_tex = slot.texture;
                prev_fence = slot.render_fence;
                break;
            }
            state_->cv.wait(lock, [&] {
                if (state_->stop_requested || state_->cancel_epoch != job_cancel_epoch ||
                    job.request.revision_id != state_->active_revision) {
                    return true;
                }
                for (const auto& slot : state_->slots) {
                    if (slot.state != TextureSlotState::InUseByUi) return true;
                }
                return false;
            });
        }

        if (!slot_idx) {
            std::lock_guard<std::mutex> lock(state_->mutex);
            if (!state_->stop_requested) ++state_->stats.jobs_canceled;
            state_->worker_busy = false;
            state_->active_job_revision = 0;
            continue;
        }

        if (prev_fence.valid() && !state_->backend->is_fence_complete(prev_fence)) {
            state_->backend->wait_fence(prev_fence);
        }
        if (slot_tex.valid() &&
            (slot_tex.width != job.request.camera.width ||
             slot_tex.height != job.request.camera.height)) {
            state_->backend->destroy_offscreen_texture(context, slot_tex);
            slot_tex = {};
        }
        if (!slot_tex.valid()) {
            slot_tex = state_->backend->create_offscreen_texture(
                context, job.request.camera.width, job.request.camera.height);
        }

        Scene3DCamera effective_camera = job.request.camera;
        if (job.request.fit_camera) {
            effective_camera = fit_scene_camera(geometry->board_bounds_um,
                                                job.request.camera.width,
                                                job.request.camera.height,
                                                job.request.camera.yaw_deg,
                                                job.request.camera.pitch_deg);
        }

        const FenceToken new_fence = state_->backend->render_offscreen(
            context, slot_tex, *geometry, effective_camera, should_cancel);

        {
            std::lock_guard<std::mutex> lock(state_->mutex);
            auto& slot = state_->slots[*slot_idx];
            slot.texture = slot_tex;
            slot.render_fence = new_fence;
            const bool stale_after_render = job.request.revision_id != state_->active_revision;
            const bool discard_after_render = state_->stop_requested ||
                                              state_->cancel_epoch != job_cancel_epoch ||
                                              stale_after_render;
            if (!discard_after_render) {
                for (std::size_t i = 0; i < state_->slots.size(); ++i) {
                    if (i != *slot_idx && state_->slots[i].state == TextureSlotState::ReadyForUi) {
                        state_->slots[i].state = TextureSlotState::Retiring;
                    }
                }
                slot.revision_id = job.request.revision_id;
                slot.frame_sequence = ++state_->next_frame_sequence;
                slot.camera = effective_camera;
                slot.geometry = geometry;
                slot.state = TextureSlotState::ReadyForUi;
                ++state_->stats.completed_frames;
            } else {
                if (stale_after_render) {
                    ++state_->stats.stale_frames_discarded;
                } else if (!state_->stop_requested) {
                    ++state_->stats.jobs_canceled;
                }
                slot.state = TextureSlotState::Retiring;
            }
            state_->worker_busy = false;
            state_->active_job_revision = 0;
        }
    }

    reclaim_retired_slots(context, 0, 0, true);
    state_->backend->destroy_worker_context(context);

    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        state_->worker_busy = false;
        state_->worker_stopped = true;
    }
    state_->cv.notify_all();
}

// ---------------------------------------------------------------------------
// Geometry, camera, and unified 2D/3D selection helpers
// ---------------------------------------------------------------------------

SceneSelectionId make_selection_id(const GuiPcb& view,
                                   const GuiPcbObject& obj,
                                   const GuiDesign* design) {
    SceneSelectionId id;
    id.kind = obj.kind;
    id.index = obj.index;
    id.pad = obj.pad;
    const auto& board = view.board();
    switch (obj.kind) {
        case GuiPcbKind::Part: {
            const auto& fp = board.footprints.at(obj.index);
            id.object_key = lookup_object_key(design, fp.byte_start);
            id.reference = fp.reference;
            break;
        }
        case GuiPcbKind::Pad: {
            const auto& fp = board.footprints.at(obj.index);
            const auto& pad = fp.pads.at(obj.pad);
            id.object_key = lookup_object_key(design, pad.byte_start);
            id.reference = fp.reference;
            id.net_name = pad.net_name;
            break;
        }
        case GuiPcbKind::Via: {
            const auto& via = board.vias.at(obj.index);
            id.object_key = lookup_object_key(design, via.byte_start);
            id.net_name = via.net_name;
            break;
        }
        case GuiPcbKind::Segment: {
            const auto& seg = board.segments.at(obj.index);
            id.object_key = lookup_object_key(design, seg.byte_start);
            id.net_name = seg.net_name;
            break;
        }
        case GuiPcbKind::Arc: {
            const auto& arc = board.arcs.at(obj.index);
            id.object_key = lookup_object_key(design, arc.byte_start);
            id.net_name = arc.net_name;
            break;
        }
        case GuiPcbKind::Zone: {
            const auto& zone = board.zones.at(obj.index);
            id.object_key = lookup_object_key(design, zone.byte_start);
            id.reference = zone.name;
            id.net_name = zone.net_name;
            break;
        }
        case GuiPcbKind::Edge:
            break;
    }
    return id;
}

bool selection_matches_2d(const SceneSelectionId& selection,
                          const GuiPcb& view,
                          const GuiDesign* design) {
    const auto* selected = view.selected();
    if (!selected) return false;
    const auto id2d = make_selection_id(view, *selected, design);
    if (design != nullptr) return selection == id2d;
    return selection.kind == id2d.kind &&
           selection.index == id2d.index &&
           selection.pad == id2d.pad &&
           selection.reference == id2d.reference &&
           selection.net_name == id2d.net_name;
}

Scene3DCamera fit_scene_camera(const Box3& bounds,
                               std::uint32_t width,
                               std::uint32_t height,
                               double yaw_deg,
                               double pitch_deg) {
    Scene3DCamera cam;
    cam.width = std::max<std::uint32_t>(1, width);
    cam.height = std::max<std::uint32_t>(1, height);
    cam.yaw_deg = yaw_deg;
    cam.pitch_deg = pitch_deg;
    cam.fov_y_deg = 45.0;
    if (bounds.empty()) {
        cam.target_um = {0.0, 0.0, 0.0};
        cam.distance_um = 50000.0;
        return cam;
    }
    cam.target_um = {(bounds.min.x + bounds.max.x) * 0.5,
                     (bounds.min.y + bounds.max.y) * 0.5,
                     (bounds.min.z + bounds.max.z) * 0.5};
    const double dx = bounds.max.x - bounds.min.x;
    const double dy = bounds.max.y - bounds.min.y;
    const double dz = bounds.max.z - bounds.min.z;
    const double radius = std::max(500.0, 0.5 * std::sqrt(dx * dx + dy * dy + dz * dz));
    const double half_fov = cam.fov_y_deg * 0.5 * (kPi / 180.0);
    cam.distance_um = std::max(5000.0, (radius / std::sin(half_fov)) * 1.15);
    return cam;
}

std::optional<Vec2> project_world_to_pixel(const Scene3DCamera& camera, Vec3 world_um) {
    if (camera.width == 0 || camera.height == 0) return std::nullopt;
    const auto basis = compute_camera_basis(camera);
    const Vec3 rel = sub3(world_um, basis.eye);
    const double depth = dot3(rel, basis.forward);
    if (depth <= 1e-6) return std::nullopt;
    const double ndc_x = dot3(rel, basis.right) / (depth * basis.half_w);
    const double ndc_y = dot3(rel, basis.up) / (depth * basis.half_h);
    const double px = (ndc_x + 1.0) * 0.5 * static_cast<double>(camera.width) - 0.5;
    const double py = (1.0 - ndc_y) * 0.5 * static_cast<double>(camera.height) - 0.5;
    return Vec2{px, py};
}

std::optional<SceneSelectionId> pick_scene_geometry(const Scene3DGeometry& geometry,
                                                    const Scene3DCamera& camera,
                                                    Vec2 pixel,
                                                    Vec3* hit_point_um) {
    if (camera.width == 0 || camera.height == 0) return std::nullopt;
    if (pixel.x < 0.0 || pixel.y < 0.0 ||
        pixel.x >= static_cast<double>(camera.width) ||
        pixel.y >= static_cast<double>(camera.height)) {
        return std::nullopt;
    }

    const auto basis = compute_camera_basis(camera);
    const double ndc_x = ((pixel.x + 0.5) / static_cast<double>(camera.width)) * 2.0 - 1.0;
    const double ndc_y = 1.0 - ((pixel.y + 0.5) / static_cast<double>(camera.height)) * 2.0;
    const Vec3 ray_dir = normalize3(
        add3(basis.forward, add3(scale3(basis.right, ndc_x * basis.half_w),
                                 scale3(basis.up, ndc_y * basis.half_h))));

    std::optional<std::size_t> best_index;
    double best_t = std::numeric_limits<double>::infinity();
    int best_priority = -1;
    Vec3 best_hit{};

    for (std::size_t i = 0; i < geometry.primitives.size(); ++i) {
        const auto& prim = geometry.primitives[i];
        if (!prim.selectable) continue;
        const auto interval = intersect_ray_box(basis.eye, ray_dir, prim.bounds_um);
        if (!interval) continue;

        const double t_entry = interval->first;
        const double t_exit = interval->second;
        double t_sample = (t_entry + t_exit) * 0.5;
        if (std::abs(ray_dir.z) > 1e-9) {
            const double z_mid = (prim.bounds_um.min.z + prim.bounds_um.max.z) * 0.5;
            const double t_plane = (z_mid - basis.eye.z) / ray_dir.z;
            if (t_plane >= t_entry && t_plane <= t_exit) t_sample = t_plane;
        }
        const Vec3 sample_pt = add3(basis.eye, scale3(ray_dir, t_sample));
        if (prim.shape_2d) {
            if (prim.selection.kind == GuiPcbKind::Zone) {
                if (!point_in_shape({sample_pt.x, sample_pt.y}, *prim.shape_2d)) continue;
            } else if (dist_point_shape({sample_pt.x, sample_pt.y}, *prim.shape_2d) > kShapePickToleranceUm) {
                continue;
            }
        }

        const int prio = selection_priority(prim.selection.kind);
        const bool closer = t_entry + 1e-3 < best_t;
        const bool tied_better = std::abs(t_entry - best_t) <= 1e-3 && prio > best_priority;
        if (closer || tied_better) {
            best_t = t_entry;
            best_priority = prio;
            best_index = i;
            best_hit = sample_pt;
        }
    }

    if (!best_index) return std::nullopt;
    if (hit_point_um) *hit_point_um = best_hit;
    return geometry.primitives[*best_index].selection;
}

std::optional<Scene3DGeometry> build_scene_3d_geometry(
    const GuiSnapshot& snapshot,
    const std::vector<std::string>& visible_layers,
    const std::function<bool()>& should_cancel,
    const std::function<void(std::uint64_t, std::size_t)>& on_build_step) {
    if (!snapshot.design) return std::nullopt;
    std::size_t step_index = 0;
    const auto check_step = [&]() -> bool {
        if (on_build_step) on_build_step(snapshot.revision, step_index++);
        return should_cancel && should_cancel();
    };
    if (check_step()) return std::nullopt;

    const KiCadPcb board = read_kicad_pcb(snapshot.design->board, UnknownBoardToken::Preserve);
    if (check_step()) return std::nullopt;

    Scene3DGeometry out;
    out.revision_id = snapshot.revision;
    out.board_thickness_um = std::clamp(
        board.stackup.board_thickness_um.value_or(kDefaultBoardThicknessUm), 200.0, 10000.0);
    const double half_t = out.board_thickness_um * 0.5;
    const auto copper_layers = board.copper_layer_names();

    const auto add_primitive = [&](Scene3DPrimitive prim) {
        out.board_bounds_um.merge(prim.bounds_um);
        out.total_triangles += prim.triangle_count;
        out.primitives.push_back(std::move(prim));
    };

    // Board substrate from Edge.Cuts (non-selectable, matching the 2D view).
    const auto edges = detail::read_edge_cuts(board);
    if (!edges.segments.empty()) {
        Box edge_box;
        for (const auto& edge : edges.segments) {
            edge_box.add(edge.a);
            edge_box.add(edge.b);
        }
        if (!edge_box.empty()) {
            Scene3DPrimitive slab;
            slab.selection.kind = GuiPcbKind::Edge;
            slab.bounds_um.add({edge_box.x0, edge_box.y0, -half_t});
            slab.bounds_um.add({edge_box.x1, edge_box.y1, half_t});
            slab.layer = "Edge.Cuts";
            slab.triangle_count = 12;
            slab.selectable = false;
            add_primitive(std::move(slab));
        }
    }

    for (std::size_t i = 0; i < board.zones.size(); ++i) {
        if (check_step()) return std::nullopt;
        const auto& zone = board.zones[i];
        if (zone.outline_um.size() < 3) continue;
        const Shape area = zone.area();
        const Box bbox = area.bbox();
        for (const auto& layer : zone.layers) {
            if (!layer_is_visible(visible_layers, layer)) continue;
            const double z = layer_z_um(copper_layers, layer, out.board_thickness_um);
            Scene3DPrimitive prim;
            prim.selection.kind = GuiPcbKind::Zone;
            prim.selection.index = i;
            prim.selection.object_key = lookup_object_key(snapshot.design.get(), zone.byte_start);
            prim.selection.reference = zone.name;
            prim.selection.net_name = zone.net_name;
            prim.bounds_um.add({bbox.x0, bbox.y0, z - kCopperHalfHeightUm});
            prim.bounds_um.add({bbox.x1, bbox.y1, z + kCopperHalfHeightUm});
            prim.shape_2d = area;
            prim.layer = layer;
            prim.triangle_count = static_cast<std::uint32_t>(zone.outline_um.size() * 2);
            add_primitive(std::move(prim));
        }
    }

    for (std::size_t i = 0; i < board.segments.size(); ++i) {
        if (check_step()) return std::nullopt;
        const auto& seg = board.segments[i];
        if (!layer_is_visible(visible_layers, seg.layer)) continue;
        const Shape shape = Shape::capsule(seg.start_um, seg.end_um, seg.width_um * 0.5);
        const Box bbox = shape.bbox();
        const double z = layer_z_um(copper_layers, seg.layer, out.board_thickness_um);
        Scene3DPrimitive prim;
        prim.selection.kind = GuiPcbKind::Segment;
        prim.selection.index = i;
        prim.selection.object_key = lookup_object_key(snapshot.design.get(), seg.byte_start);
        prim.selection.net_name = seg.net_name;
        prim.bounds_um.add({bbox.x0, bbox.y0, z - kCopperHalfHeightUm});
        prim.bounds_um.add({bbox.x1, bbox.y1, z + kCopperHalfHeightUm});
        prim.shape_2d = shape;
        prim.layer = seg.layer;
        prim.triangle_count = 16;
        add_primitive(std::move(prim));
    }

    for (std::size_t i = 0; i < board.arcs.size(); ++i) {
        if (check_step()) return std::nullopt;
        const auto& arc = board.arcs[i];
        if (!layer_is_visible(visible_layers, arc.layer)) continue;
        const double z = layer_z_um(copper_layers, arc.layer, out.board_thickness_um);
        for (const auto& chord : arc.chords()) {
            const Shape shape = Shape::capsule(chord.start_um, chord.end_um, chord.width_um * 0.5);
            const Box bbox = shape.bbox();
            Scene3DPrimitive prim;
            prim.selection.kind = GuiPcbKind::Arc;
            prim.selection.index = i;
            prim.selection.object_key = lookup_object_key(snapshot.design.get(), arc.byte_start);
            prim.selection.net_name = arc.net_name;
            prim.bounds_um.add({bbox.x0, bbox.y0, z - kCopperHalfHeightUm});
            prim.bounds_um.add({bbox.x1, bbox.y1, z + kCopperHalfHeightUm});
            prim.shape_2d = shape;
            prim.layer = arc.layer;
            prim.triangle_count = 16;
            add_primitive(std::move(prim));
        }
    }

    for (std::size_t i = 0; i < board.vias.size(); ++i) {
        if (check_step()) return std::nullopt;
        const auto& via = board.vias[i];
        bool shown = false;
        double z_min = half_t;
        double z_max = -half_t;
        for (const auto& layer : via.span_layers) {
            if (!layer_is_visible(visible_layers, layer)) continue;
            shown = true;
            const double z = layer_z_um(copper_layers, layer, out.board_thickness_um);
            z_min = std::min(z_min, z - kCopperHalfHeightUm);
            z_max = std::max(z_max, z + kCopperHalfHeightUm);
        }
        if (!shown) continue;
        const Shape shape = Shape::circle(via.position_um, via.size_um * 0.5);
        const Box bbox = shape.bbox();
        Scene3DPrimitive prim;
        prim.selection.kind = GuiPcbKind::Via;
        prim.selection.index = i;
        prim.selection.object_key = lookup_object_key(snapshot.design.get(), via.byte_start);
        prim.selection.net_name = via.net_name;
        prim.bounds_um.add({bbox.x0, bbox.y0, z_min});
        prim.bounds_um.add({bbox.x1, bbox.y1, z_max});
        prim.shape_2d = shape;
        prim.layer = via.start_layer;
        prim.triangle_count = 32;
        add_primitive(std::move(prim));
    }

    const auto pad_geoms = detail::exact_pad_geometry(board);
    for (std::size_t i = 0; i < board.footprints.size(); ++i) {
        if (check_step()) return std::nullopt;
        const auto& fp = board.footprints[i];
        if (layer_is_visible(visible_layers, fp.layer)) {
            const bool is_bottom = fp.layer == "B.Cu";
            const double z0 = is_bottom ? -half_t - kCopperHalfHeightUm - kPartBodyHeightUm
                                        : half_t + kCopperHalfHeightUm;
            const double z1 = z0 + kPartBodyHeightUm;
            Scene3DPrimitive body;
            body.selection.kind = GuiPcbKind::Part;
            body.selection.index = i;
            body.selection.object_key = lookup_object_key(snapshot.design.get(), fp.byte_start);
            body.selection.reference = fp.reference;
            body.bounds_um.add({fp.position_um.x - kPartHalfFootprintUm,
                                fp.position_um.y - kPartHalfFootprintUm, z0});
            body.bounds_um.add({fp.position_um.x + kPartHalfFootprintUm,
                                fp.position_um.y + kPartHalfFootprintUm, z1});
            body.layer = fp.layer;
            body.triangle_count = 12;
            add_primitive(std::move(body));
        }

        for (std::size_t j = 0; j < fp.pads.size(); ++j) {
            const auto& pad = fp.pads[j];
            for (const auto& layer : pad.copper_layers) {
                if (!layer_is_visible(visible_layers, layer)) continue;
                const double z = layer_z_um(copper_layers, layer, out.board_thickness_um);
                for (const auto& shape : pad_geoms.at(&pad).shapes) {
                    const Box bbox = shape.bbox();
                    Scene3DPrimitive prim;
                    prim.selection.kind = GuiPcbKind::Pad;
                    prim.selection.index = i;
                    prim.selection.pad = j;
                    prim.selection.object_key = lookup_object_key(snapshot.design.get(), pad.byte_start);
                    prim.selection.reference = fp.reference;
                    prim.selection.net_name = pad.net_name;
                    prim.bounds_um.add({bbox.x0, bbox.y0, z - kCopperHalfHeightUm});
                    prim.bounds_um.add({bbox.x1, bbox.y1, z + kCopperHalfHeightUm});
                    prim.shape_2d = shape;
                    prim.layer = layer;
                    prim.triangle_count = 12;
                    add_primitive(std::move(prim));
                }
            }
        }
    }

    return out;
}

}  // namespace kr
