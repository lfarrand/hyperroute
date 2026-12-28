// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/scene_worker.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {
namespace fs = std::filesystem;

const std::string kWorkspaceBoard = R"((kicad_pcb (version 20260206) (generator "pcbnew")
  (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (4 "In1.Cu" power) (25 "Edge.Cuts" user))
  (net "GND")
  (gr_rect (start 0 0) (end 40 20) (stroke (width 0.05) (type default)) (layer "Edge.Cuts"))
  (footprint "R" (layer "F.Cu") (at 10 10)
    (property "Reference" "R1") (property "Value" "10k" (effects (font (size 1 1))))
    (pad "1" smd rect (at -2 0 90) (size 4 2) (layers "F.Cu") (net "GND"))
    (pad "2" thru_hole circle (at 2 0) (size 2 2) (drill 1) (layers "*.Cu") (net "GND")))
  (footprint "C" (layer "B.Cu") (locked yes) (at 30 10)
    (property "Reference" "C1") (property "Value" "1u"))
  (segment (start 12 10) (end 28 10) (width 0.5) (layer "F.Cu") (net "GND"))
  (segment (start 12 10) (end 28 10) (width 0.5) (layer "B.Cu") (net "GND"))
  (via (at 25 10) (size 2) (drill 1) (layers "F.Cu" "B.Cu") (net "GND"))
  (arc (start 14 7) (mid 17 4) (end 20 7) (width 0.4) (layer "F.Cu") (net "GND"))
  (zone (net "GND") (layer "F.Cu") (name "Return")
    (connect_pads (clearance 0.3)) (min_thickness 0.2)
    (polygon (pts (xy 28 2) (xy 38 2) (xy 38 8) (xy 28 8)))
    (polygon (pts (xy 30 4) (xy 33 4) (xy 33 6) (xy 30 6)))))
)";

std::string make_large_board(std::size_t part_count) {
    std::ostringstream out;
    out << "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n"
        << "  (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (25 \"Edge.Cuts\" user))\n"
        << "  (net \"GND\")\n"
        << "  (gr_rect (start 0 0) (end 120 80) (stroke (width 0.05) (type default)) (layer \"Edge.Cuts\"))\n";
    for (std::size_t i = 0; i < part_count; ++i) {
        const double x = 6.0 + static_cast<double>(i % 16) * 6.5;
        const double y = 6.0 + static_cast<double>(i / 16) * 8.0;
        out << "  (footprint \"R\" (layer \"F.Cu\") (at " << x << " " << y << ")\n"
            << "    (property \"Reference\" \"R" << (i + 1) << "\") (property \"Value\" \"10k\")\n"
            << "    (pad \"1\" smd rect (at -1.5 0) (size 1.2 1.2) (layers \"F.Cu\") (net \"GND\"))\n"
            << "    (pad \"2\" smd rect (at 1.5 0) (size 1.2 1.2) (layers \"F.Cu\") (net \"GND\")))\n";
    }
    for (std::size_t i = 0; i < 20; ++i) {
        const double y = 10.0 + static_cast<double>(i) * 2.5;
        out << "  (segment (start 5 " << y << ") (end 95 " << y
            << ") (width 0.3) (layer \"F.Cu\") (net \"GND\"))\n";
    }
    out << ")\n";
    return out.str();
}

struct TempBoardFixture {
    fs::path dir;
    fs::path board_path;
    kr::GuiDocument doc;

    explicit TempBoardFixture(const std::string& content) {
        static std::atomic<std::uint64_t> counter{0};
        dir = fs::temp_directory_path() /
              ("kr-scene-worker-" +
               std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" +
               std::to_string(counter.fetch_add(1)));
        REQUIRE(fs::create_directories(dir));
        board_path = dir / "board.kicad_pcb";
        write_board(content);
        doc.open(board_path);
    }

    ~TempBoardFixture() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }

    void write_board(const std::string& content) const {
        std::ofstream out(board_path, std::ios::binary);
        out << content;
        out.close();
        REQUIRE(out.good());
    }
};

template <typename Pred>
bool wait_until(Pred&& pred, std::chrono::milliseconds timeout = std::chrono::milliseconds(5000)) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline) {
        if (pred()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return pred();
}

std::optional<kr::FrameLease> poll_until_frame(
    kr::Scene3DWorker& worker,
    std::chrono::milliseconds timeout = std::chrono::milliseconds(5000)) {
    std::optional<kr::FrameLease> lease;
    wait_until([&] {
        lease = worker.poll_latest_frame();
        return lease.has_value();
    }, timeout);
    return lease;
}

kr::SceneRenderRequest make_load_request(const kr::GuiSnapshot& snap,
                                         std::uint32_t width = 800,
                                         std::uint32_t height = 600,
                                         double pitch_deg = 90.0) {
    kr::SceneRenderRequest req;
    req.kind = kr::SceneJobKind::LoadBoard;
    req.revision_id = snap.revision;
    req.snapshot = std::make_shared<const kr::GuiSnapshot>(snap.revision, snap.design);
    req.camera.width = width;
    req.camera.height = height;
    req.camera.yaw_deg = 0.0;
    req.camera.pitch_deg = pitch_deg;
    req.fit_camera = true;
    return req;
}

}  // namespace

TEST_CASE("Worker pause during a large load keeps 2D input live and cancels cleanly",
          "[scene_worker][item417]") {
    TempBoardFixture fixture(make_large_board(64));
    const auto snap = fixture.doc.snapshot();

    kr::GuiPcb view2d;
    view2d.load(snap, true);
    view2d.resize({800, 600});

    std::mutex pause_mutex;
    std::condition_variable pause_cv;
    bool allow_pause = true;
    bool paused_inside_build = false;
    bool release_pause = false;

    auto backend = std::make_shared<kr::SimulatedGraphicsBackend>(kr::GraphicsBackendKind::Direct3D11);
    kr::SceneWorkerConfig cfg;
    cfg.max_queue_depth = 2;
    cfg.texture_slot_count = 3;
    cfg.on_build_step = [&](std::uint64_t, std::size_t step) {
        if (step != 3) return;
        std::unique_lock<std::mutex> lock(pause_mutex);
        if (!allow_pause) return;
        paused_inside_build = true;
        pause_cv.notify_all();
        pause_cv.wait(lock, [&] { return release_pause; });
    };

    kr::Scene3DWorker worker(backend, std::move(cfg));
    CHECK(worker.try_submit(make_load_request(snap)) == kr::SubmitStatus::Queued);

    {
        std::unique_lock<std::mutex> lock(pause_mutex);
        REQUIRE(pause_cv.wait_for(lock, std::chrono::seconds(5), [&] { return paused_inside_build; }));
    }

    // While the worker pauses on the large board, the interface thread pans and picks in 2D without blocking.
    const auto start_center = view2d.camera().center;
    for (int i = 0; i < 20; ++i) {
        CHECK_FALSE(worker.poll_latest_frame().has_value());
        view2d.pan({12.0, -6.0});
        view2d.zoom({400.0, 300.0}, (i % 2 == 0) ? 1.0 : -1.0);
    }
    CHECK(view2d.camera().center.x != start_center.x);
    view2d.fit();
    view2d.pick(view2d.camera().screen({6000.0, 6000.0}));
    REQUIRE(view2d.selected() != nullptr);
    CHECK(view2d.selected()->kind == kr::GuiPcbKind::Part);

    // Rapid camera and resize requests stay within the bounded queue.
    for (int i = 0; i < 8; ++i) {
        kr::SceneRenderRequest cam_req;
        cam_req.kind = (i % 2 == 0) ? kr::SceneJobKind::UpdateCamera : kr::SceneJobKind::Resize;
        cam_req.revision_id = snap.revision;
        cam_req.camera.width = static_cast<std::uint32_t>(800 + i * 16);
        cam_req.camera.height = 600;
        cam_req.camera.yaw_deg = static_cast<double>(i) * 5.0;
        const auto st = worker.try_submit(std::move(cam_req));
        CHECK((st == kr::SubmitStatus::Queued || st == kr::SubmitStatus::SupersededQueued));
    }
    const auto during_stats = worker.stats();
    CHECK(during_stats.peak_queue_depth <= 2);
    CHECK(during_stats.worker_busy);
    CHECK(during_stats.jobs_superseded > 0);

    // Cancel the paused load and release the worker barrier.
    worker.cancel_pending();
    {
        std::lock_guard<std::mutex> lock(pause_mutex);
        allow_pause = false;
        release_pause = true;
    }
    pause_cv.notify_all();

    REQUIRE(wait_until([&] { return !worker.stats().worker_busy; }));
    CHECK_FALSE(worker.poll_latest_frame().has_value());
    CHECK(worker.stats().completed_frames == 0);
    CHECK(worker.stats().jobs_canceled > 0);

    // A fresh load after cancel completes normally and presents a valid frame.
    CHECK(worker.try_submit(make_load_request(snap)) == kr::SubmitStatus::Queued);
    auto lease = poll_until_frame(worker);
    REQUIRE(lease.has_value());
    CHECK(lease->revision_id() == snap.revision);
    CHECK(lease->geometry()->primitives.size() > 100);
    lease->release();

    worker.shutdown();
    const auto audit = backend->audit_report();
    CHECK(audit.violations_total == 0);
    CHECK(audit.worker_thread_distinct);
    CHECK(audit.separate_context_used);
    CHECK(audit.device_released);
    CHECK(audit.textures_created == audit.textures_destroyed);
}

TEST_CASE("Stale frames never accept a 3D click after a revision change",
          "[scene_worker][item417]") {
    TempBoardFixture fixture(kWorkspaceBoard);
    const auto snap_v1 = fixture.doc.snapshot();

    auto backend = std::make_shared<kr::SimulatedGraphicsBackend>(kr::GraphicsBackendKind::OpenGL);
    kr::Scene3DWorker worker(backend);

    // No frame lease gives NoFrame.
    kr::FrameLease empty_lease;
    CHECK_FALSE(empty_lease.is_current());
    CHECK(worker.pick_3d(empty_lease, {100.0, 100.0}).status == kr::PickStatus::NoFrame);

    CHECK(worker.try_submit(make_load_request(snap_v1)) == kr::SubmitStatus::Queued);
    auto frame_v1 = poll_until_frame(worker);
    REQUIRE(frame_v1.has_value());
    REQUIRE(frame_v1->is_current());

    const auto r1_pixel = kr::project_world_to_pixel(frame_v1->camera(), {10000.0, 10000.0, 1300.0});
    REQUIRE(r1_pixel.has_value());

    const auto hit_v1 = worker.pick_3d(*frame_v1, *r1_pixel);
    REQUIRE(hit_v1.status == kr::PickStatus::Hit);
    REQUIRE(hit_v1.selection.has_value());
    CHECK(hit_v1.selection->kind == kr::GuiPcbKind::Part);
    CHECK(hit_v1.selection->reference == "R1");

    // Out-of-bounds click misses.
    CHECK(worker.pick_3d(*frame_v1, {-1.0, 10.0}).status == kr::PickStatus::Miss);
    CHECK(worker.pick_3d(*frame_v1, {9999.0, 9999.0}).status == kr::PickStatus::Miss);

    // Advance the document to revision 2.
    kr::GuiCommand cmd;
    cmd.base_revision = fixture.doc.revision();
    cmd.edits.upsert_properties.push_back({"Revision", "2"});
    fixture.doc.stage(cmd);
    fixture.doc.accept();
    const auto snap_v2 = fixture.doc.snapshot();
    REQUIRE(snap_v2.revision > snap_v1.revision);

    worker.set_active_revision(snap_v2.revision);
    CHECK(worker.active_revision() == snap_v2.revision);
    CHECK_FALSE(frame_v1->is_current());

    // Kill criterion: a click on the stale frame must always be discarded.
    const auto stale_pick = worker.pick_3d(*frame_v1, *r1_pixel);
    CHECK(stale_pick.status == kr::PickStatus::StaleRevision);
    CHECK_FALSE(stale_pick.selection.has_value());
    CHECK(stale_pick.frame_revision == snap_v1.revision);
    CHECK(stale_pick.active_revision == snap_v2.revision);
    CHECK(worker.stats().stale_picks_discarded == 1);

    // Submitting a stale revision request is rejected immediately.
    CHECK(worker.try_submit(make_load_request(snap_v1)) == kr::SubmitStatus::RejectedStaleRevision);
    CHECK(worker.stats().stale_requests_dropped == 1);

    // Submitting revision 2 and polling produces a fresh frame that accepts clicks again.
    CHECK(worker.try_submit(make_load_request(snap_v2)) == kr::SubmitStatus::Queued);
    auto frame_v2 = poll_until_frame(worker);
    REQUIRE(frame_v2.has_value());
    CHECK(frame_v2->revision_id() == snap_v2.revision);
    CHECK(frame_v2->is_current());
    const auto hit_v2 = worker.pick_3d(*frame_v2, *r1_pixel);
    REQUIRE(hit_v2.status == kr::PickStatus::Hit);
    CHECK(hit_v2.selection->reference == "R1");

    frame_v1->release();
    frame_v2->release();

    // Unconsumed ReadyForUi frames are also discarded when the revision advances.
    const auto before_v2_again = worker.stats().completed_frames;
    CHECK(worker.try_submit(make_load_request(snap_v2)) == kr::SubmitStatus::Queued);
    REQUIRE(wait_until([&] { return worker.stats().completed_frames > before_v2_again; }));
    worker.set_active_revision(snap_v2.revision + 1);
    CHECK_FALSE(worker.poll_latest_frame().has_value());
    CHECK(worker.stats().stale_frames_discarded >= 1);

    worker.shutdown();
    CHECK(backend->audit_report().violations_total == 0);
}

TEST_CASE("2D and 3D views select identical inspector identities across board objects",
          "[scene_worker][item417]") {
    TempBoardFixture fixture(kWorkspaceBoard);
    const auto snap = fixture.doc.snapshot();

    kr::GuiPcb view2d;
    view2d.load(snap, true);
    view2d.resize({800, 600});

    auto backend = std::make_shared<kr::SimulatedGraphicsBackend>(kr::GraphicsBackendKind::Mock);
    kr::Scene3DWorker worker(backend);
    CHECK(worker.try_submit(make_load_request(snap, 800, 600, 90.0)) == kr::SubmitStatus::Queued);
    auto frame = poll_until_frame(worker);
    REQUIRE(frame.has_value());

    struct TargetCase {
        kr::Vec2 world_2d;
        kr::Vec3 world_3d;
        kr::GuiPcbKind expected_kind;
    };
    const std::vector<TargetCase> cases = {
        {{10000.0, 10000.0}, {10000.0, 10000.0, 1300.0}, kr::GuiPcbKind::Part},
        {{8000.0, 11500.0}, {8000.0, 11500.0, 800.0}, kr::GuiPcbKind::Pad},
        {{12000.0, 10000.0}, {12000.0, 10000.0, 800.0}, kr::GuiPcbKind::Pad},
        {{25000.0, 10000.0}, {25000.0, 10000.0, 800.0}, kr::GuiPcbKind::Via},
        {{22000.0, 10000.0}, {22000.0, 10000.0, 800.0}, kr::GuiPcbKind::Segment},
        {{17000.0, 4000.0}, {17000.0, 4000.0, 800.0}, kr::GuiPcbKind::Arc},
        {{35000.0, 5000.0}, {35000.0, 5000.0, 800.0}, kr::GuiPcbKind::Zone},
    };

    for (const auto& tc : cases) {
        view2d.pick(view2d.camera().screen(tc.world_2d));
        REQUIRE(view2d.selected() != nullptr);
        CHECK(view2d.selected()->kind == tc.expected_kind);

        const auto px = kr::project_world_to_pixel(frame->camera(), tc.world_3d);
        REQUIRE(px.has_value());
        const auto pick3d = worker.pick_3d(*frame, *px);
        REQUIRE(pick3d.status == kr::PickStatus::Hit);
        REQUIRE(pick3d.selection.has_value());
        CHECK(pick3d.selection->kind == tc.expected_kind);
        CHECK(kr::selection_matches_2d(*pick3d.selection, view2d, snap.design.get()));
        CHECK(kr::selection_matches_2d(*pick3d.selection, view2d, nullptr));
        CHECK_FALSE(pick3d.selection->object_key.empty());
    }

    // Zone cutout misses in both 2D and 3D views.
    view2d.pick(view2d.camera().screen({31500.0, 5000.0}));
    CHECK(view2d.selected() == nullptr);
    const auto cutout_px = kr::project_world_to_pixel(frame->camera(), {31500.0, 5000.0, 800.0});
    REQUIRE(cutout_px.has_value());
    CHECK(worker.pick_3d(*frame, *cutout_px).status == kr::PickStatus::Miss);
    CHECK_FALSE(kr::selection_matches_2d({}, view2d, snap.design.get()));

    // Check bottom-side part C1 from a bottom camera angle.
    kr::SceneRenderRequest bottom_req;
    bottom_req.kind = kr::SceneJobKind::UpdateCamera;
    bottom_req.revision_id = snap.revision;
    bottom_req.camera = kr::fit_scene_camera(frame->geometry()->board_bounds_um, 800, 600, 0.0, -80.0);
    bottom_req.visible_layers = {"B.Cu"};
    CHECK(worker.try_submit(std::move(bottom_req)) == kr::SubmitStatus::Queued);
    auto bottom_frame = poll_until_frame(worker);
    REQUIRE(bottom_frame.has_value());

    view2d.show(0, false);
    view2d.activate(2);
    view2d.pick(view2d.camera().screen({30000.0, 10000.0}));
    REQUIRE(view2d.selected() != nullptr);
    const auto c1_px = kr::project_world_to_pixel(bottom_frame->camera(), {30000.0, 10000.0, -1300.0});
    REQUIRE(c1_px.has_value());
    const auto pick_c1 = worker.pick_3d(*bottom_frame, *c1_px);
    REQUIRE(pick_c1.status == kr::PickStatus::Hit);
    CHECK(pick_c1.selection->reference == "C1");
    CHECK(kr::selection_matches_2d(*pick_c1.selection, view2d, snap.design.get()));

    frame->release();
    bottom_frame->release();
    worker.shutdown();
    CHECK(backend->audit_report().violations_total == 0);
}

TEST_CASE("Resize, reload, fence barrier, and shutdown lifecycle hold on Direct3D 11 and OpenGL",
          "[scene_worker][item417]") {
    const auto backend_kind = GENERATE(kr::GraphicsBackendKind::Direct3D11,
                                       kr::GraphicsBackendKind::OpenGL,
                                       kr::GraphicsBackendKind::Mock);
    TempBoardFixture fixture(kWorkspaceBoard);
    const auto snap1 = fixture.doc.snapshot();

    auto backend = std::make_shared<kr::SimulatedGraphicsBackend>(backend_kind);
    backend->set_manual_fence_completion(true);

    kr::SceneWorkerConfig cfg;
    cfg.max_queue_depth = 3;
    cfg.texture_slot_count = 2;
    cfg.release_device_on_shutdown = true;

    std::optional<kr::FrameLease> held_across_shutdown;
    {
        kr::Scene3DWorker worker(backend, cfg);

        // 1. Submit initial load; verify UI never reads before GPU fence completion.
        CHECK(worker.try_submit(make_load_request(snap1, 640, 480, 60.0)) == kr::SubmitStatus::Queued);
        REQUIRE(wait_until([&] { return backend->audit_report().renders_submitted == 1; }));
        CHECK_FALSE(worker.poll_latest_frame().has_value());

        const auto states_before = worker.slot_states();
        CHECK(std::find(states_before.begin(), states_before.end(), kr::TextureSlotState::ReadyForUi) !=
              states_before.end());

        backend->complete_all_fences();
        auto active_frame = poll_until_frame(worker);
        REQUIRE(active_frame.has_value());
        CHECK(active_frame->texture().width == 640);
        CHECK(active_frame->texture().height == 480);

        // 2. Exercise resizes while UI holds a live frame lease (testing slot retirement and replacement).
        for (const auto& [w, h] : std::vector<std::pair<std::uint32_t, std::uint32_t>>{{1024, 768}, {1280, 720}}) {
            const auto prev_renders = backend->audit_report().renders_submitted;
            kr::SceneRenderRequest resize_req;
            resize_req.kind = kr::SceneJobKind::Resize;
            resize_req.revision_id = snap1.revision;
            resize_req.camera = active_frame->camera();
            resize_req.camera.width = w;
            resize_req.camera.height = h;
            const auto st = worker.try_submit(std::move(resize_req));
            CHECK((st == kr::SubmitStatus::Queued || st == kr::SubmitStatus::SupersededQueued));
            REQUIRE(wait_until([&] { return backend->audit_report().renders_submitted > prev_renders; }));
            backend->complete_all_fences();
            auto resized = poll_until_frame(worker);
            REQUIRE(resized.has_value());
            CHECK(resized->texture().width == w);
            CHECK(resized->texture().height == h);
            // Move-assign releases the old slot and triggers retirement cleanup on the worker.
            active_frame = std::move(resized);
        }

        // 3. Reload the board from disk (new revision) while an earlier frame is still held.
        fixture.doc.open(fixture.board_path);
        const auto snap2 = fixture.doc.snapshot();
        REQUIRE(snap2.revision > snap1.revision);
        const auto before_reload_renders = backend->audit_report().renders_submitted;
        CHECK(worker.try_submit(make_load_request(snap2, 1280, 720, 60.0)) == kr::SubmitStatus::Queued);
        REQUIRE(wait_until([&] { return backend->audit_report().renders_submitted > before_reload_renders; }));
        backend->complete_all_fences();
        auto reloaded = poll_until_frame(worker);
        REQUIRE(reloaded.has_value());
        CHECK(reloaded->revision_id() == snap2.revision);

        // Hold both slots simultaneously in a 2-slot pool, submit another update, then release one slot.
        const auto before_cam_renders = backend->audit_report().renders_submitted;
        kr::SceneRenderRequest cam_req;
        cam_req.kind = kr::SceneJobKind::UpdateCamera;
        cam_req.revision_id = snap2.revision;
        cam_req.camera = reloaded->camera();
        cam_req.camera.yaw_deg = 25.0;
        CHECK(worker.try_submit(std::move(cam_req)) == kr::SubmitStatus::Queued);
        active_frame->release();
        REQUIRE(wait_until([&] { return backend->audit_report().renders_submitted > before_cam_renders; }));

        // Keep one frame lease alive AND one uncompleted fence when shutdown() starts.
        held_across_shutdown = std::move(reloaded);
        std::thread fence_completer([backend] {
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
            backend->complete_all_fences();
        });
        worker.shutdown();
        fence_completer.join();

        CHECK(worker.is_shut_down());
        // Shutdown is idempotent and rejects later submissions.
        worker.shutdown();
        CHECK(worker.try_submit(make_load_request(snap2)) == kr::SubmitStatus::RejectedShutDown);
        CHECK_FALSE(worker.poll_latest_frame().has_value());
    }

    // Releasing a lease after worker destruction must never use a released texture or dangle.
    held_across_shutdown.reset();

    const auto audit = backend->audit_report();
    CHECK(audit.violations_total == 0);
    CHECK(audit.worker_thread_distinct);
    CHECK(audit.separate_context_used);
    CHECK(audit.device_released);
    CHECK(audit.textures_created > 0);
    CHECK(audit.textures_created == audit.textures_destroyed);

    // Verify strict lifecycle order: UiReadEnd < TextureDestroyed < WorkerContextDestroyed < DeviceReleased.
    std::size_t last_ui_end = 0;
    std::size_t last_tex_destroy = 0;
    std::size_t ctx_destroy = 0;
    std::size_t dev_release = 0;
    for (std::size_t i = 0; i < audit.events.size(); ++i) {
        if (audit.events[i] == kr::BackendEventKind::UiReadEnd) last_ui_end = i;
        if (audit.events[i] == kr::BackendEventKind::TextureDestroyed) last_tex_destroy = i;
        if (audit.events[i] == kr::BackendEventKind::WorkerContextDestroyed) ctx_destroy = i;
        if (audit.events[i] == kr::BackendEventKind::DeviceReleased) dev_release = i;
    }
    CHECK(last_ui_end < last_tex_destroy);
    CHECK(last_tex_destroy < ctx_destroy);
    CHECK(ctx_destroy < dev_release);
}

TEST_CASE("Queue bounds, invalid requests, and geometry edge cases behave deterministically",
          "[scene_worker][item417]") {
    CHECK_THROWS_AS(kr::Scene3DWorker(nullptr), std::invalid_argument);

    TempBoardFixture fixture(kWorkspaceBoard);
    const auto snap = fixture.doc.snapshot();

    auto backend = std::make_shared<kr::SimulatedGraphicsBackend>(kr::GraphicsBackendKind::Mock);
    std::mutex render_mutex;
    std::condition_variable render_cv;
    bool in_render = false;
    bool finish_render = false;
    backend->set_render_hook([&](const kr::Scene3DGeometry&, const kr::Scene3DCamera&,
                                 const std::function<bool()>&) {
        std::unique_lock<std::mutex> lock(render_mutex);
        in_render = true;
        render_cv.notify_all();
        render_cv.wait(lock, [&] { return finish_render; });
    });

    kr::SceneWorkerConfig cfg;
    cfg.max_queue_depth = 1;
    cfg.texture_slot_count = 3;
    kr::Scene3DWorker worker(backend, cfg);

    // Invalid requests are rejected without touching the queue.
    kr::SceneRenderRequest bad;
    CHECK(worker.try_submit(bad) == kr::SubmitStatus::RejectedInvalid);
    bad.revision_id = snap.revision;
    bad.camera.width = 0;
    CHECK(worker.try_submit(bad) == kr::SubmitStatus::RejectedInvalid);
    bad.camera.width = 100;
    bad.camera.height = 100;
    CHECK(worker.try_submit(bad) == kr::SubmitStatus::RejectedInvalid);

    // Queue a load, let worker enter render, then coalesce a queued LoadBoard with a camera update.
    CHECK(worker.try_submit(make_load_request(snap, 400, 300)) == kr::SubmitStatus::Queued);
    {
        std::unique_lock<std::mutex> lock(render_mutex);
        REQUIRE(render_cv.wait_for(lock, std::chrono::seconds(5), [&] { return in_render; }));
    }

    auto load_again = make_load_request(snap, 400, 300);
    CHECK(worker.try_submit(std::move(load_again)) == kr::SubmitStatus::SupersededQueued);

    kr::SceneRenderRequest cam_on_queued_load;
    cam_on_queued_load.kind = kr::SceneJobKind::UpdateCamera;
    cam_on_queued_load.revision_id = snap.revision;
    cam_on_queued_load.camera.width = 640;
    cam_on_queued_load.camera.height = 480;
    cam_on_queued_load.visible_layers = {"F.Cu"};
    cam_on_queued_load.fit_camera = true;
    CHECK(worker.try_submit(std::move(cam_on_queued_load)) == kr::SubmitStatus::SupersededQueued);
    CHECK(worker.stats().current_queue_depth == 1);

    {
        std::lock_guard<std::mutex> lock(render_mutex);
        finish_render = true;
    }
    render_cv.notify_all();

    auto frame = poll_until_frame(worker);
    REQUIRE(frame.has_value());
    CHECK(frame->texture().width == 640);
    CHECK(frame->texture().height == 480);

    // Move constructor coverage for FrameLease.
    kr::FrameLease moved_lease(std::move(*frame));
    CHECK(moved_lease.valid());
    CHECK(moved_lease.fence().valid());
    CHECK(moved_lease.frame_sequence() > 0);
    moved_lease.release();

    // Pure geometry and camera edge cases.
    kr::Box3 empty_box;
    empty_box.merge(kr::Box3{});
    CHECK(empty_box.empty());
    const auto default_cam = kr::fit_scene_camera(empty_box, 0, 0);
    CHECK(default_cam.width == 1);
    CHECK(default_cam.height == 1);
    kr::Scene3DCamera zero_cam;
    zero_cam.width = 0;
    CHECK_FALSE(kr::project_world_to_pixel(zero_cam, {0.0, 0.0, 0.0}).has_value());
    CHECK_FALSE(kr::pick_scene_geometry({}, zero_cam, {0.0, 0.0}).has_value());

    // Point behind camera does not project.
    const auto behind = kr::project_world_to_pixel(default_cam, {0.0, -200000.0, 200000.0});
    CHECK_FALSE(behind.has_value());

    // Empty design snapshot returns nullopt.
    const kr::GuiSnapshot empty_snap{1, nullptr};
    CHECK_FALSE(kr::build_scene_3d_geometry(empty_snap).has_value());

    // Make_selection_id handles Edge safely.
    kr::GuiPcb view2d;
    view2d.load(snap, true);
    kr::GuiPcbObject edge_obj{kr::GuiPcbKind::Edge, 0, 0, {}, {}};
    CHECK(kr::make_selection_id(view2d, edge_obj, snap.design.get()).kind == kr::GuiPcbKind::Edge);

    worker.shutdown();
    CHECK(backend->audit_report().violations_total == 0);
}

TEST_CASE("SimulatedGraphicsBackend audits every graphics safety violation",
          "[scene_worker][item417]") {
    kr::SimulatedGraphicsBackend backend(kr::GraphicsBackendKind::Direct3D11);
    backend.set_manual_fence_completion(true);

    // Wrong-thread context creation (on UI thread) and bad context handle.
    const auto ctx = backend.create_worker_context();
    backend.make_worker_context_current({999, 0, 0, kr::GraphicsBackendKind::Direct3D11});
    backend.make_worker_context_current(ctx);

    const auto tex = backend.create_offscreen_texture(ctx, 256, 256);
    kr::Scene3DGeometry geom;
    kr::Scene3DCamera cam;
    const auto fence = backend.render_offscreen(ctx, tex, geom, cam, {});
    CHECK_FALSE(backend.is_fence_complete(fence));

    // Read before fence completion and double read (concurrent access).
    backend.begin_ui_texture_read(tex, fence);
    backend.begin_ui_texture_read(tex, fence);

    // Render and destroy while UI still reads and before fence completion.
    (void)backend.render_offscreen(ctx, tex, geom, cam, {});
    backend.destroy_offscreen_texture(ctx, tex);

    // End read on a released texture and invalid handles.
    backend.end_ui_texture_read(tex);
    backend.end_ui_texture_read({999, 1, 1});
    backend.begin_ui_texture_read({999, 1, 1}, fence);
    backend.destroy_offscreen_texture(ctx, {999, 1, 1});
    (void)backend.render_offscreen(ctx, {999, 1, 1}, geom, cam, {});

    // Complete fence and also trigger device release before worker context stop.
    backend.complete_fence(fence);
    CHECK(backend.is_fence_complete(fence));
    const auto tex2 = backend.create_offscreen_texture(ctx, 128, 128);
    backend.release_device();

    // Context destruction while tex2 is alive and after device release.
    backend.destroy_worker_context(ctx);
    (void)tex2;

    const auto report = backend.audit_report();
    CHECK(report.violation_wrong_thread > 0);
    CHECK(report.violation_context_mismatch > 0);
    CHECK(report.violation_read_before_fence > 0);
    CHECK(report.violation_reuse_before_fence > 0);
    CHECK(report.violation_concurrent_access > 0);
    CHECK(report.violation_use_after_release > 0);
    CHECK(report.violation_device_before_worker_stop > 0);
    CHECK(report.violations_total >= 7);
}
