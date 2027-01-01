// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <algorithm>
#include <charconv>
#include <climits>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "gui_app.hpp"
#include "gui_icon.hpp"
#include "gui_png.hpp"
#include "imgui.h"
#include "kr/gui_activebom_collab.hpp"
#include "kr/gui_options.hpp"
#include "kr/gui_theme.hpp"
#include "kr/version.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11.h>
#include <dwmapi.h>
#include <tchar.h>
#include <windows.h>
#include <shellapi.h>
#include <clocale>
#include <memory>

#include "backends/imgui_impl_dx11.h"
#include "backends/imgui_impl_win32.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);
#else
#if defined(__APPLE__) && !defined(GL_SILENCE_DEPRECATION)
// GLFW uses the macOS OpenGL framework for this backend. Keep other SDK deprecations visible.
#define GL_SILENCE_DEPRECATION
#endif
#include <GLFW/glfw3.h>

#include "backends/imgui_impl_glfw.h"
#include "backends/imgui_impl_opengl3.h"
#endif

namespace fs = std::filesystem;

namespace {
void draw_bom(kr::workbench::ActiveBomWindow& window, const kr::GuiApp& app) {
    window.draw();
    if (!window.open || !window.panel || !window.panel->split) return;
    bool show = true;
    ImGui::SetNextWindowSize({960, 640}, ImGuiCond_FirstUseEver);
    if (ImGui::Begin("ActiveBOM cross-probe", &show))
        kr::draw_cross_probe(*window.panel->split, app.tokens());
    ImGui::End();
    if (!show) window.panel->split.reset();
}


struct GuiLaunchArgs {
    bool no_onboarding = false;
    int width = 1440;
    int height = 920;
    int exit_after_frames = 0;
    bool has_theme_override = false;
    kr::GuiThemeMode theme_override = kr::GuiThemeMode::Dark;
    bool has_zoom_override = false;
    float zoom_override = kr::kGuiZoomDefault;
    std::string screenshot_dark;
    std::string screenshot_light;
    std::string screenshot_search;
    std::string screenshot_run;
    std::string screenshot_quickstart;
    std::string screenshot_xray;
    std::string xray_net;
    std::string screenshot_layers;
    std::string demo_board;
    std::string router_binary;
    bool print_help = false;
    bool print_version = false;

    bool automated_mode() const {
        return exit_after_frames > 0 || !screenshot_dark.empty() || !screenshot_light.empty() ||
               !screenshot_search.empty() || !screenshot_run.empty() || !screenshot_quickstart.empty() ||
               !screenshot_xray.empty() || !screenshot_layers.empty();
    }
};

float g_pending_zoom_wheel = 0.0f;

void drain_pending_zoom_wheel(kr::GuiApp& app) {
    while (g_pending_zoom_wheel >= 1.0f) {
        app.step_ui_zoom(+1, true);
        g_pending_zoom_wheel -= 1.0f;
    }
    while (g_pending_zoom_wheel <= -1.0f) {
        app.step_ui_zoom(-1, true);
        g_pending_zoom_wheel += 1.0f;
    }
}

void print_gui_usage() {
    std::cout
        << "hyperroute-gui " << KR_VERSION << " - HyperRoute Desktop GUI\n\n"
        << "Usage: hyperroute-gui [options]\n"
        << "  --theme dark|light|system   Start with the selected theme\n"
        << "  --zoom SCALE                Initial UI zoom factor (0.75-2.50 or 75%-250%, default 1.0)\n"
        << "  --router PATH               Path to the hyperroute CLI executable\n"
        << "  --no-onboarding             Skip setup for this launch only\n"
        << "  --width N --height N        Initial size in logical pixels (captures use physical pixels) (default 1440x920)\n"
        << "  --screenshot-dark PATH      Render Dark theme view to PNG\n"
        << "  --screenshot-light PATH     Render Light theme view to PNG\n"
        << "  --screenshot-search PATH    Render Search & Filter view to PNG\n"
        << "  --screenshot-run PATH       Run a board check and render Live Output view to PNG\n"
        << "  --screenshot-quickstart PATH  Render Quick Start view (loads --demo-board if set)\n"
        << "  --screenshot-xray PATH      Render the X-Ray view of --demo-board to PNG\n"
        << "  --xray-net NAME             Highlight this net in --screenshot-xray\n"
        << "  --screenshot-layers PATH    Render Multi-Layer Copper Preview Grid to PNG (loads --demo-board if set)\n"
        << "  --demo-board PATH           Board file (.hr, .kicad_pcb or .dsn) for screenshot capture\n"
        << "  --exit-after-frames N       Exit after rendering N frames\n"
        << "  --version                   Print version and exit\n"
        << "  -h, --help                  Print this help text\n";
}

bool parse_gui_launch_args(int argc, char** argv, GuiLaunchArgs& out) {
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto need_val = [&](std::string& dst) -> bool {
            if (i + 1 >= argc || std::string_view(argv[i + 1]).starts_with("--") || !*argv[i + 1]) {
                std::cerr << "error: " << a << " needs a value\n";
                return false;
            }
            dst = argv[++i];
            return true;
        };
        auto integer = [&](int& value, int lo, int hi) {
            std::string v;
            if (!need_val(v)) return false;
            const auto end = v.data() + v.size();
            const auto parsed = std::from_chars(v.data(), end, value);
            if (parsed.ec == std::errc{} && parsed.ptr == end && value >= lo && value <= hi) return true;
            std::cerr << "error: " << a << " needs an integer from " << lo << " to " << hi << "\n";
            return false;
        };
        if (a == "-h" || a == "--help") {
            out.print_help = true;
            return true;
        }
        if (a == "--version") {
            out.print_version = true;
            return true;
        }
        if (a == "--theme") {
            std::string v;
            if (!need_val(v)) return false;
            if (!kr::gui_parse_theme_mode(v, out.theme_override)) {
                std::cerr << "error: --theme must be dark, light, or system\n";
                return false;
            }
            out.has_theme_override = true;
        } else if (a == "--zoom") {
            std::string v;
            if (!need_val(v)) return false;
            if (!kr::gui_parse_zoom(v, out.zoom_override)) {
                std::cerr << "error: --zoom must be between 0.75 and 2.50 (or 75% to 250%)\n";
                return false;
            }
            out.has_zoom_override = true;
        } else if (a == "--router") {
            if (!need_val(out.router_binary)) return false;
        } else if (a == "--no-onboarding") {
            out.no_onboarding = true;
        } else if (a == "--width") {
            if (!integer(out.width, 800, 3840)) return false;
        } else if (a == "--height") {
            if (!integer(out.height, 600, 2160)) return false;
        } else if (a == "--exit-after-frames") {
            if (!integer(out.exit_after_frames, 1, INT_MAX)) return false;
        } else if (a == "--screenshot-dark") {
            if (!need_val(out.screenshot_dark)) return false;
        } else if (a == "--screenshot-light") {
            if (!need_val(out.screenshot_light)) return false;
        } else if (a == "--screenshot-search") {
            if (!need_val(out.screenshot_search)) return false;
        } else if (a == "--screenshot-run") {
            if (!need_val(out.screenshot_run)) return false;
        } else if (a == "--screenshot-quickstart") {
            if (!need_val(out.screenshot_quickstart)) return false;
        } else if (a == "--screenshot-xray") {
            if (!need_val(out.screenshot_xray)) return false;
        } else if (a == "--xray-net") {
            if (!need_val(out.xray_net)) return false;
        } else if (a == "--screenshot-layers") {
            if (!need_val(out.screenshot_layers)) return false;
        } else if (a == "--demo-board") {
            if (!need_val(out.demo_board)) return false;
        } else {
            std::cerr << "error: unknown option '" << a << "'\n";
            return false;
        }
    }
    if ((!out.xray_net.empty() && out.screenshot_xray.empty()) ||
        (!out.screenshot_xray.empty() && out.demo_board.empty())) {
        std::cerr << "error: use --demo-board and --screenshot-xray together for X-Ray capture\n";
        return false;
    }
    return true;
}

kr::GuiFonts load_system_fonts(float scale, [[maybe_unused]] const std::string& paths = {}) {
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();

    ImFontConfig cfg;
    cfg.OversampleH = 3;
    cfg.OversampleV = 2;
    cfg.PixelSnapH = true;

    auto first_existing = [](const std::vector<const char*>& paths) -> const char* {
        std::error_code ec;
        for (const char* p : paths) {
            if (p && fs::is_regular_file(p, ec)) return p;
        }
        return nullptr;
    };

#ifdef _WIN32
    const char* sans_reg = first_existing({
        "C:\\Windows\\Fonts\\segoeui.ttf",
        "C:\\Windows\\Fonts\\arial.ttf",
    });
    const char* sans_bold = first_existing({
        "C:\\Windows\\Fonts\\segoeuib.ttf",
        "C:\\Windows\\Fonts\\seguisb.ttf",
        "C:\\Windows\\Fonts\\arialbd.ttf",
    });
    const char* mono_reg = first_existing({
        "C:\\Windows\\Fonts\\CascadiaMono.ttf",
        "C:\\Windows\\Fonts\\consola.ttf",
    });
#elif defined(__APPLE__)
    const char* sans_reg = first_existing({
        "/System/Library/Fonts/SFNS.ttf",
        "/System/Library/Fonts/Helvetica.ttc",
        "/Library/Fonts/Arial.ttf",
    });
    const char* sans_bold = first_existing({
        "/System/Library/Fonts/SFNSDisplay-Bold.otf",
        "/Library/Fonts/Arial Bold.ttf",
    });
    const char* mono_reg = first_existing({
        "/System/Library/Fonts/Menlo.ttc",
        "/System/Library/Fonts/SFNSMono.ttf",
    });
#else
    const char* sans_reg = first_existing({
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/truetype/ubuntu/Ubuntu-R.ttf",
    });
    const char* sans_bold = first_existing({
        "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf",
        "/usr/share/fonts/truetype/ubuntu/Ubuntu-B.ttf",
    });
    const char* mono_reg = first_existing({
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationMono-Regular.ttf",
    });
#endif

    kr::GuiFonts fonts;
    const float base_px = std::round(15.5f * scale);
    const float title_px = std::round(21.0f * scale);
    const float mono_px = std::round(13.5f * scale);

    // ImGui 1.91 bakes the atlas up front. Merge only the glyphs used
    // in filenames so an ASCII-only launch never loads a CJK font.
#ifdef _WIN32
    static ImVector<ImWchar> ranges;
    ranges.clear();
    if (std::any_of(paths.begin(), paths.end(), [](unsigned char c) { return c >= 128; })) {
        ImFontGlyphRangesBuilder builder;
        builder.AddText(paths.c_str());
        builder.BuildRanges(&ranges);
    }
#endif
    auto merge_paths = [&]([[maybe_unused]] float size) {
#ifdef _WIN32
        if (ranges.empty()) return;
        ImFontConfig fallback;
        fallback.MergeMode = true;
        fallback.OversampleH = fallback.OversampleV = 1;
        for (const auto* font : {"C:/Windows/Fonts/segoeui.ttf", "C:/Windows/Fonts/msyh.ttc",
                                 "C:/Windows/Fonts/YuGothM.ttc", "C:/Windows/Fonts/malgun.ttf"})
            if (first_existing({font})) io.Fonts->AddFontFromFileTTF(font, size, &fallback, ranges.Data);
#endif
    };
    if (sans_reg) {
        fonts.regular = io.Fonts->AddFontFromFileTTF(sans_reg, base_px, &cfg);
        merge_paths(base_px);
        fonts.bold = io.Fonts->AddFontFromFileTTF(sans_bold ? sans_bold : sans_reg, base_px, &cfg);
        merge_paths(base_px);
        fonts.title = io.Fonts->AddFontFromFileTTF(sans_bold ? sans_bold : sans_reg, title_px, &cfg);
    } else {
        fonts.regular = io.Fonts->AddFontDefault();
        fonts.bold = fonts.regular;
        fonts.title = fonts.regular;
    }
    if (mono_reg) {
        fonts.mono = io.Fonts->AddFontFromFileTTF(mono_reg, mono_px, &cfg);
        merge_paths(mono_px);
    } else {
        fonts.mono = fonts.regular;
    }
    io.FontDefault = fonts.regular;
    return fonts;
}

struct CaptureTask {
    enum class Stage { Dark, Light, Search, Run, QuickStart, Xray, Layers };
    Stage stage = Stage::Dark;
    std::string output_path;
    int warmup_frames = 4;
    bool initialized = false;
    bool run_started = false;
    int wait_frames = 0;
    bool failed = false;
};

std::vector<CaptureTask> build_capture_queue(const GuiLaunchArgs& args) {
    std::vector<CaptureTask> q;
    if (!args.screenshot_dark.empty()) q.push_back({CaptureTask::Stage::Dark, args.screenshot_dark, 4, false, false, 0});
    if (!args.screenshot_light.empty()) q.push_back({CaptureTask::Stage::Light, args.screenshot_light, 4, false, false, 0});
    if (!args.screenshot_search.empty()) q.push_back({CaptureTask::Stage::Search, args.screenshot_search, 4, false, false, 0});
    if (!args.screenshot_run.empty()) q.push_back({CaptureTask::Stage::Run, args.screenshot_run, 4, false, false, 0});
    if (!args.screenshot_quickstart.empty()) q.push_back({CaptureTask::Stage::QuickStart, args.screenshot_quickstart, 4, false, false, 0});
    if (!args.screenshot_xray.empty()) q.push_back({CaptureTask::Stage::Xray, args.screenshot_xray});
    if (!args.screenshot_layers.empty()) q.push_back({CaptureTask::Stage::Layers, args.screenshot_layers, 4, false, false, 0});
    return q;
}

void prepare_capture_stage(CaptureTask& task, kr::GuiApp& app, const GuiLaunchArgs& args) {
    if (task.initialized) return;
    task.initialized = true;
    auto& st = app.state();

    if (task.stage == CaptureTask::Stage::QuickStart ||
        task.stage == CaptureTask::Stage::Xray ||
        task.stage == CaptureTask::Stage::Layers) {
        app.set_app_mode(kr::GuiAppMode::QuickStart);
        if (args.has_theme_override) app.set_theme_mode(args.theme_override);
        else app.set_theme_mode(kr::GuiThemeMode::Dark);
        if (!args.demo_board.empty()) {
            const bool loaded = app.open_quick_board(args.demo_board);
            if (!loaded || (task.stage == CaptureTask::Stage::Xray && !app.show_xray(args.xray_net)) ||
                (task.stage == CaptureTask::Stage::Layers && !app.layer_error().empty())) {
                const auto& reason = !loaded ? app.board_error() :
                    task.stage == CaptureTask::Stage::Layers ? app.layer_error() : app.xray().error;
                std::cerr << "error: cannot capture " << args.demo_board << ": " << reason << "\n";
                task.failed = true;
            }
        }
        if (task.stage == CaptureTask::Stage::Layers) {
            app.set_quick_split_mode(kr::GuiQuickSplitMode::Layers);
        } else if (task.stage == CaptureTask::Stage::QuickStart) {
            app.set_quick_split_mode(kr::GuiQuickSplitMode::Split2D3D);
        }
        return;
    }

    app.show_options();
    if (task.stage == CaptureTask::Stage::Dark) {
        app.set_theme_mode(kr::GuiThemeMode::Dark);
        st.reset_all();
        st.set_string("input", "board.dsn");
        st.set_string("output", "board.ses");
        st.set_string("pcb_in", "board.kicad_pcb");
        st.set_string("report", "route.json");
        st.set_bool("auto_planes", true);
        st.set_bool("progress", true);
        st.set_bool("checkpoint", true);
        st.set_int("threads", 8);
        app.set_search_query("");
        app.set_show_advanced(false);
        app.set_modified_only(false);
        app.set_category(kr::GuiCategory::QuickStart);
    } else if (task.stage == CaptureTask::Stage::Light) {
        app.set_theme_mode(kr::GuiThemeMode::Light);
        app.set_search_query("");
        app.set_show_advanced(false);
        app.set_modified_only(false);
        app.set_category(kr::GuiCategory::RoutingSearch);
    } else if (task.stage == CaptureTask::Stage::Search) {
        app.set_theme_mode(kr::GuiThemeMode::Dark);
        app.set_show_advanced(true);
        app.set_modified_only(false);
        app.set_search_query("plane");
    } else if (task.stage == CaptureTask::Stage::Run) {
        app.set_theme_mode(kr::GuiThemeMode::Light);
        st.reset_all();
        app.set_search_query("");
        app.set_show_advanced(true);
        app.set_modified_only(false);
        if (!args.demo_board.empty()) {
            const std::string ext = kr::gui_path_text(kr::gui_path(args.demo_board).extension());
            const fs::path out_dir = kr::gui_path(task.output_path).parent_path();
            if (ext == ".kicad_pcb" || ext == ".hr") {
                st.set_string("pcb_in", args.demo_board);
                st.set_bool("audit_board", true);
                st.set_string("audit_json", kr::gui_path_text(out_dir / "gui_demo_audit.json"));
                st.set_string("report_html", kr::gui_path_text(out_dir / "gui_demo_audit.html"));
                app.set_category(kr::GuiCategory::AuditsSignoff);
            } else {
                st.set_string("input", args.demo_board);
                st.set_string("output", kr::gui_path_text(out_dir / "gui_demo_out.ses"));
                st.set_bool("verbose", true);
                app.set_category(kr::GuiCategory::QuickStart);
            }
        } else {
            st.set_string("doctor", "text");
            app.set_category(kr::GuiCategory::QuickStart);
        }
        if (!args.demo_board.empty()) {
            kr::GuiQuickBoardScene scene;
            std::string error;
            if (!kr::gui_load_quick_board_file(args.demo_board, scene, error)) {
                std::cerr << "error: cannot capture " << args.demo_board << ": " << error << "\n";
                task.failed = true;
                return;
            }
        }
        app.trigger_run();
        task.run_started = true;
    }
}

#ifdef _WIN32

struct Dx11State {
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    IDXGISwapChain* swap_chain = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    UINT pending_w = 0;
    UINT pending_h = 0;
};

Dx11State g_dx{};

void create_rtv() {
    ID3D11Texture2D* back_buf = nullptr;
    if (SUCCEEDED(g_dx.swap_chain->GetBuffer(0, IID_ID3D11Texture2D,
                                             reinterpret_cast<void**>(&back_buf))) && back_buf) {
        g_dx.device->CreateRenderTargetView(back_buf, nullptr, &g_dx.rtv);
        back_buf->Release();
    }
}

void cleanup_rtv() {
    if (g_dx.rtv) {
        g_dx.rtv->Release();
        g_dx.rtv = nullptr;
    }
}

bool create_dx11_device(HWND hwnd) {
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Width = 0;
    sd.BufferDesc.Height = 0;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 60;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.SampleDesc.Quality = 0;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    D3D_FEATURE_LEVEL feature_level{};
    const D3D_FEATURE_LEVEL levels[2] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
    HRESULT hr = D3D11CreateDeviceAndSwapChain(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 2, D3D11_SDK_VERSION,
        &sd, &g_dx.swap_chain, &g_dx.device, &feature_level, &g_dx.ctx);
    if (hr == DXGI_ERROR_UNSUPPORTED || FAILED(hr)) {
        hr = D3D11CreateDeviceAndSwapChain(
            nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 2, D3D11_SDK_VERSION,
            &sd, &g_dx.swap_chain, &g_dx.device, &feature_level, &g_dx.ctx);
    }
    if (FAILED(hr)) return false;
    create_rtv();
    return true;
}

void cleanup_dx11_device() {
    cleanup_rtv();
    if (g_dx.swap_chain) { g_dx.swap_chain->Release(); g_dx.swap_chain = nullptr; }
    if (g_dx.ctx) { g_dx.ctx->Release(); g_dx.ctx = nullptr; }
    if (g_dx.device) { g_dx.device->Release(); g_dx.device = nullptr; }
}

bool capture_dx11_png(const std::string& path, std::string& error) {
    ID3D11Texture2D* back_buf = nullptr;
    if (FAILED(g_dx.swap_chain->GetBuffer(0, IID_ID3D11Texture2D,
                                          reinterpret_cast<void**>(&back_buf))) || !back_buf) {
        error = "failed to get DX11 backbuffer";
        return false;
    }
    D3D11_TEXTURE2D_DESC desc{};
    back_buf->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;

    ID3D11Texture2D* staging = nullptr;
    if (FAILED(g_dx.device->CreateTexture2D(&desc, nullptr, &staging)) || !staging) {
        back_buf->Release();
        error = "failed to create DX11 staging texture";
        return false;
    }
    g_dx.ctx->CopyResource(staging, back_buf);
    back_buf->Release();

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(g_dx.ctx->Map(staging, 0, D3D11_MAP_READ, 0, &mapped))) {
        staging->Release();
        error = "failed to map DX11 staging texture";
        return false;
    }
    // Ensure alpha channel is 255 for clean opaque PNG output.
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(desc.Width) * desc.Height * 4u);
    for (UINT y = 0; y < desc.Height; ++y) {
        const auto* src = static_cast<const std::uint8_t*>(mapped.pData) + static_cast<std::size_t>(y) * mapped.RowPitch;
        auto* dst = rgba.data() + static_cast<std::size_t>(y) * desc.Width * 4u;
        for (UINT x = 0; x < desc.Width; ++x) {
            dst[x * 4 + 0] = src[x * 4 + 0];
            dst[x * 4 + 1] = src[x * 4 + 1];
            dst[x * 4 + 2] = src[x * 4 + 2];
            dst[x * 4 + 3] = 255u;
        }
    }
    g_dx.ctx->Unmap(staging, 0);
    staging->Release();

    return kr::gui_write_png_rgba(path, static_cast<int>(desc.Width), static_cast<int>(desc.Height),
                                  rgba.data(), static_cast<int>(desc.Width * 4u), error);
}

void apply_win32_titlebar_theme(HWND hwnd, kr::GuiThemeId id) {
    constexpr DWORD kDwmwaUseImmersiveDarkMode = 20;
    const BOOL dark = (id == kr::GuiThemeId::Dark) ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, kDwmwaUseImmersiveDarkMode, &dark, sizeof(dark));
}

LRESULT WINAPI gui_wnd_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    if (msg == WM_MOUSEWHEEL && (GetKeyState(VK_CONTROL) & 0x8000) != 0) {
        const short delta = GET_WHEEL_DELTA_WPARAM(wparam);
        g_pending_zoom_wheel += static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA);
        return 0;
    }
    // Some accessibility keyboards send OEM +/- with no scan code. The backend
    // maps these two punctuation keys by scan code, including inside modals.
    if ((msg == WM_KEYDOWN || msg == WM_KEYUP) && (wparam == VK_OEM_PLUS || wparam == VK_OEM_MINUS) &&
        (lparam & 0x00ff0000) == 0)
        lparam |= static_cast<LPARAM>(MapVirtualKeyW(static_cast<UINT>(wparam), MAPVK_VK_TO_VSC) & 0xff) << 16;
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wparam, lparam)) return TRUE;
    switch (msg) {
        case WM_CLOSE:
            if (auto* app = reinterpret_cast<kr::GuiApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
                app && !app->confirm_close()) return 0;
            break;
        case WM_SIZE:
            if (wparam == SIZE_MINIMIZED) return 0;
            g_dx.pending_w = static_cast<UINT>(LOWORD(lparam));
            g_dx.pending_h = static_cast<UINT>(HIWORD(lparam));
            return 0;
        case WM_SYSCOMMAND:
            if ((wparam & 0xfff0u) == SC_KEYMENU) return 0;
            break;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

int run_platform_gui(const GuiLaunchArgs& args) {
    ImGui_ImplWin32_EnableDpiAwareness();

    HINSTANCE hinst = GetModuleHandleW(nullptr);
    HICON icon_big = static_cast<HICON>(LoadImageW(
        hinst, MAKEINTRESOURCEW(IDI_HYPERROUTE_ICON), IMAGE_ICON,
        GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
    HICON icon_sm = static_cast<HICON>(LoadImageW(
        hinst, MAKEINTRESOURCEW(IDI_HYPERROUTE_ICON), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_CLASSDC;
    wc.lpfnWndProc = gui_wnd_proc;
    wc.hInstance = hinst;
    wc.hIcon = icon_big;
    wc.hIconSm = icon_sm;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.lpszClassName = L"HyperRouteGuiWindowClass";
    RegisterClassExW(&wc);

    RECT wr{0, 0, args.width, args.height};
    AdjustWindowRect(&wr, WS_OVERLAPPEDWINDOW, FALSE);
    int win_w = wr.right - wr.left;
    int win_h = wr.bottom - wr.top;
    int x = CW_USEDEFAULT, y = CW_USEDEFAULT;
    if (!args.automated_mode()) {
        POINT cursor{};
        GetCursorPos(&cursor);
        const auto monitor = MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY);
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (GetMonitorInfoW(monitor, &info)) {
            const float scale = ImGui_ImplWin32_GetDpiScaleForMonitor(monitor);
            const auto& work = info.rcWork;
            win_w = std::min<int>(work.right - work.left, static_cast<int>(win_w * scale));
            win_h = std::min<int>(work.bottom - work.top, static_cast<int>(win_h * scale));
            x = work.left + (work.right - work.left - win_w) / 2;
            y = work.top + (work.bottom - work.top - win_h) / 2;
        }
    }
    const std::wstring title = L"HyperRoute Desktop GUI";

    HWND hwnd = CreateWindowExW(
        0, wc.lpszClassName, title.c_str(), WS_OVERLAPPEDWINDOW,
        x, y, win_w, win_h,
        nullptr, nullptr, wc.hInstance, nullptr);
    if (!hwnd) {
        if (icon_big) DestroyIcon(icon_big);
        if (icon_sm) DestroyIcon(icon_sm);
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        std::cerr << "error: failed to create Win32 window\n";
        return 1;
    }
    if (icon_big) SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon_big));
    if (icon_sm) SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(icon_sm));

    if (!create_dx11_device(hwnd)) {
        cleanup_dx11_device();
        DestroyWindow(hwnd);
        if (icon_big) DestroyIcon(icon_big);
        if (icon_sm) DestroyIcon(icon_sm);
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        std::cerr << "error: failed to initialize DirectX 11 device\n";
        return 1;
    }

    ShowWindow(hwnd, args.automated_mode() ? SW_SHOWNOACTIVATE : SW_SHOWDEFAULT);
    UpdateWindow(hwnd);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_DockingEnable;
    io.ConfigFlags |= ImGuiConfigFlags_ViewportsEnable;

    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g_dx.device, g_dx.ctx);

    kr::GuiApp app;
    kr::workbench::ActiveBomWindow active_bom;
    ID3D11ShaderResourceView* studio_view = nullptr;
    app.studio().upload = [&](unsigned w, unsigned h, const unsigned char* pixels) -> ImTextureID {
        if (studio_view) studio_view->Release();
        studio_view = nullptr;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = w;
        desc.Height = h;
        desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA data{pixels, w * 4, 0};
        ID3D11Texture2D* image = nullptr;
        if (FAILED(g_dx.device->CreateTexture2D(&desc, &data, &image))) return 0;
        auto result = g_dx.device->CreateShaderResourceView(image, nullptr, &studio_view);
        image->Release();
        return SUCCEEDED(result) ? reinterpret_cast<ImTextureID>(studio_view) : 0;
    };
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&app));
    app.initialize({}, {}, !args.automated_mode());
    app.enable_desktop();
    if (args.no_onboarding) app.suppress_setup();
    if (args.has_theme_override) app.set_theme_mode(args.theme_override);
    if (args.has_zoom_override) app.set_ui_zoom(args.zoom_override, false, false);
    if (!args.router_binary.empty()) app.set_router_binary(args.router_binary);

    float dpi_scale = args.automated_mode()
        ? 1.0f
        : std::clamp(ImGui_ImplWin32_GetDpiScaleForHwnd(hwnd), 1.0f, 2.5f);
    app.set_dpi_scale(dpi_scale);
    float loaded_font_scale = dpi_scale * app.ui_zoom();
    std::string font_paths = args.demo_board + app.font_paths();
    app.set_fonts(load_system_fonts(loaded_font_scale, font_paths));

    auto captures = build_capture_queue(args);
    std::size_t capture_idx = 0;
    int frame_count = 0;
    bool done = false;
    int exit_status = 0;

    while (!done) {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0U, 0U, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (msg.message == WM_QUIT) done = true;
        }
        if (done) break;

        if (!args.automated_mode()) {
            const float cur_dpi = std::clamp(ImGui_ImplWin32_GetDpiScaleForHwnd(hwnd), 1.0f, 2.5f);
            if (std::fabs(cur_dpi - dpi_scale) > 0.001f) {
                dpi_scale = cur_dpi;
                app.set_dpi_scale(dpi_scale);
            }
        }
        drain_pending_zoom_wheel(app);

        const float target_font_scale = dpi_scale * app.ui_zoom();
        const auto next_paths = args.demo_board + app.font_paths();
        if (std::fabs(target_font_scale - loaded_font_scale) > 0.001f || next_paths != font_paths) {
            font_paths = next_paths;
            ImGui_ImplDX11_InvalidateDeviceObjects();
            const kr::GuiFonts rebuilt = load_system_fonts(target_font_scale, font_paths);
            loaded_font_scale = target_font_scale;
            app.set_fonts(rebuilt);
        }

        if (g_dx.pending_w != 0 && g_dx.pending_h != 0) {
            cleanup_rtv();
            g_dx.swap_chain->ResizeBuffers(0, g_dx.pending_w, g_dx.pending_h, DXGI_FORMAT_UNKNOWN, 0);
            g_dx.pending_w = 0;
            g_dx.pending_h = 0;
            create_rtv();
        }

        if (capture_idx < captures.size()) {
            prepare_capture_stage(captures[capture_idx], app, args);
            if (captures[capture_idx].failed) {
                exit_status = 1;
                break;
            }
        }

        app.sync_theme([hwnd](kr::GuiThemeId tid) { apply_win32_titlebar_theme(hwnd, tid); });

        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();

        app.render_frame();
        draw_bom(active_bom, app);

        ImGui::Render();
        if (io.WantSaveIniSettings) app.save_desktop();
        const auto& bg = app.tokens().canvas_bg;
        const float clear_col[4] = {bg.r, bg.g, bg.b, 1.0f};
        g_dx.ctx->OMSetRenderTargets(1, &g_dx.rtv, nullptr);
        g_dx.ctx->ClearRenderTargetView(g_dx.rtv, clear_col);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        if (app.xray().ready_to_export()) {
            capture_dx11_png(app.xray().export_path, app.xray().error);
            app.xray().export_path.clear();
        }

        if (capture_idx < captures.size()) {
            auto& task = captures[capture_idx];
            bool ready_to_capture = false;
            if (task.stage == CaptureTask::Stage::Run) {
                ++task.wait_frames;
                if (!app.runner().is_running() && task.warmup_frames > 0) {
                    --task.warmup_frames;
                }
                if ((!app.runner().is_running() && task.warmup_frames <= 0) || task.wait_frames > 900) {
                    ready_to_capture = true;
                }
            } else {
                if (task.warmup_frames > 0) --task.warmup_frames;
                ready_to_capture = (task.warmup_frames <= 0);
            }
            if (ready_to_capture) {
                std::string cap_err;
                if (!capture_dx11_png(task.output_path, cap_err)) {
                    std::cerr << "error: screenshot capture failed: " << cap_err << "\n";
                    exit_status = 1;
                } else {
                    std::cout << "captured screenshot: " << task.output_path << "\n";
                }
                ++capture_idx;
            }
        }

        if (const std::string exp_path = app.take_pending_export_png(); !exp_path.empty()) {
            std::string exp_err;
            const bool exp_ok = capture_dx11_png(exp_path, exp_err);
            app.notify_export_png_result(exp_ok, exp_path, exp_err);
        }

        if (io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable) {
            ImGui::UpdatePlatformWindows();
            ImGui::RenderPlatformWindowsDefault();
        }
        g_dx.swap_chain->Present(args.automated_mode() ? 0 : 1, 0);
        ++frame_count;

        if (!captures.empty() && capture_idx >= captures.size()) {
            done = true;
        } else if (args.exit_after_frames > 0 && frame_count >= args.exit_after_frames && captures.empty()) {
            done = true;
        } else if (capture_idx < captures.size() && captures[capture_idx].stage == CaptureTask::Stage::Run &&
                   app.runner().is_running()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
    }

    app.save_desktop();
    if (studio_view) studio_view->Release();
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    cleanup_dx11_device();
    DestroyWindow(hwnd);
    if (icon_big) DestroyIcon(icon_big);
    if (icon_sm) DestroyIcon(icon_sm);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return exit_status;
}

#else

bool capture_gl_png(int width, int height, const std::string& path, std::string& error) {
    if (width <= 0 || height <= 0) {
        error = "invalid OpenGL framebuffer size";
        return false;
    }
    std::vector<std::uint8_t> flipped(static_cast<std::size_t>(width) * height * 4u);
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, flipped.data());
    std::vector<std::uint8_t> top_down(flipped.size());
    const std::size_t row_bytes = static_cast<std::size_t>(width) * 4u;
    for (int y = 0; y < height; ++y) {
        const auto* src = flipped.data() + static_cast<std::size_t>(height - 1 - y) * row_bytes;
        auto* dst = top_down.data() + static_cast<std::size_t>(y) * row_bytes;
        std::copy(src, src + row_bytes, dst);
        for (int x = 0; x < width; ++x) dst[x * 4 + 3] = 255u;
    }
    return kr::gui_write_png_rgba(path, width, height, top_down.data(), static_cast<int>(row_bytes), error);
}

int run_platform_gui(const GuiLaunchArgs& args) {
    if (!glfwInit()) {
        std::cerr << "error: failed to initialize GLFW\n";
        return 1;
    }
#ifdef __APPLE__
    const char* glsl_version = "#version 150";
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 2);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GL_TRUE);
#else
    const char* glsl_version = "#version 130";
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
#endif
    GLFWwindow* window = glfwCreateWindow(args.width, args.height, "HyperRoute Desktop GUI", nullptr, nullptr);
    if (!window) {
        glfwTerminate();
        std::cerr << "error: failed to create GLFW window\n";
        return 1;
    }
    glfwMakeContextCurrent(window);
    glfwSwapInterval(args.automated_mode() ? 0 : 1);

    // Apply custom HyperRoute window icons (32x32 and 64x64 RGBA) for Linux/GLFW window managers.
    {
        kr::GuiIconRgba icon32 = kr::gui_render_app_icon_rgba(32);
        kr::GuiIconRgba icon64 = kr::gui_render_app_icon_rgba(64);
        GLFWimage imgs[2]{};
        imgs[0].width = icon32.width;
        imgs[0].height = icon32.height;
        imgs[0].pixels = icon32.pixels.data();
        imgs[1].width = icon64.width;
        imgs[1].height = icon64.height;
        imgs[1].pixels = icon64.pixels.data();
        glfwSetWindowIcon(window, 2, imgs);
    }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_DockingEnable;
    io.ConfigFlags |= ImGuiConfigFlags_ViewportsEnable;

    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init(glsl_version);
    glfwSetScrollCallback(window, [](GLFWwindow* w, double xoff, double yoff) {
        const bool ctrl = glfwGetKey(w, GLFW_KEY_LEFT_CONTROL) == GLFW_PRESS ||
                          glfwGetKey(w, GLFW_KEY_RIGHT_CONTROL) == GLFW_PRESS;
#ifdef __APPLE__
        const bool super = glfwGetKey(w, GLFW_KEY_LEFT_SUPER) == GLFW_PRESS ||
                           glfwGetKey(w, GLFW_KEY_RIGHT_SUPER) == GLFW_PRESS;
        const bool zoom_mod = ctrl || super;
#else
        const bool zoom_mod = ctrl;
#endif
        if (zoom_mod) {
            g_pending_zoom_wheel += static_cast<float>(yoff);
            return;
        }
        ImGui_ImplGlfw_ScrollCallback(w, xoff, yoff);
    });

    kr::GuiApp app;
    kr::workbench::ActiveBomWindow active_bom;
    GLuint studio_texture = 0;
    app.studio().upload = [&](unsigned w, unsigned h, const unsigned char* pixels) -> ImTextureID {
        GLint previous = 0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
        if (!studio_texture) glGenTextures(1, &studio_texture);
        glBindTexture(GL_TEXTURE_2D, studio_texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, GLsizei(w), GLsizei(h), 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
        glBindTexture(GL_TEXTURE_2D, GLuint(previous));
        return studio_texture;
    };
    app.initialize({}, {}, !args.automated_mode());
    app.enable_desktop();
    if (args.no_onboarding) app.suppress_setup();
    if (args.has_theme_override) app.set_theme_mode(args.theme_override);
    if (args.has_zoom_override) app.set_ui_zoom(args.zoom_override, false, false);
    if (!args.router_binary.empty()) app.set_router_binary(args.router_binary);

    auto compute_glfw_scales = [&](float& out_layout_dpi, float& out_atlas_scale, float& out_font_global) {
        float xscale = 1.0f;
        float yscale = 1.0f;
        glfwGetWindowContentScale(window, &xscale, &yscale);
        int win_w = 0, win_h = 0, fb_w = 0, fb_h = 0;
        glfwGetWindowSize(window, &win_w, &win_h);
        glfwGetFramebufferSize(window, &fb_w, &fb_h);
        const float fb_scale = (win_w > 0 && fb_w > 0) ? (static_cast<float>(fb_w) / static_cast<float>(win_w)) : 1.0f;
        const float dpi = args.automated_mode() ? 1.0f : std::clamp(xscale, 1.0f, 2.5f);
        if (fb_scale > 1.05f) {
            out_layout_dpi = 1.0f;
            out_atlas_scale = fb_scale * app.ui_zoom();
            out_font_global = 1.0f / fb_scale;
        } else {
            out_layout_dpi = dpi;
            out_atlas_scale = dpi * app.ui_zoom();
            out_font_global = 1.0f;
        }
    };

    float layout_dpi = 1.0f;
    float loaded_atlas_scale = 1.0f;
    float font_global_scale = 1.0f;
    compute_glfw_scales(layout_dpi, loaded_atlas_scale, font_global_scale);
    app.set_dpi_scale(layout_dpi);
    io.FontGlobalScale = font_global_scale;
    app.set_fonts(load_system_fonts(loaded_atlas_scale));

    auto captures = build_capture_queue(args);
    std::size_t capture_idx = 0;
    int frame_count = 0;
    int exit_status = 0;

    while (!glfwWindowShouldClose(window)) {
        glfwPollEvents();
        if (glfwWindowShouldClose(window) && !app.confirm_close()) glfwSetWindowShouldClose(window, false);
        drain_pending_zoom_wheel(app);
        float next_layout_dpi = 1.0f;
        float next_atlas_scale = 1.0f;
        float next_font_global = 1.0f;
        compute_glfw_scales(next_layout_dpi, next_atlas_scale, next_font_global);
        app.set_dpi_scale(next_layout_dpi);
        io.FontGlobalScale = next_font_global;
        if (std::fabs(next_atlas_scale - loaded_atlas_scale) > 0.001f) {
            ImGui_ImplOpenGL3_DestroyFontsTexture();
            const kr::GuiFonts rebuilt = load_system_fonts(next_atlas_scale);
            loaded_atlas_scale = next_atlas_scale;
            app.set_fonts(rebuilt);
        }
        if (capture_idx < captures.size()) {
            prepare_capture_stage(captures[capture_idx], app, args);
            if (captures[capture_idx].failed) {
                exit_status = 1;
                break;
            }
        }
        app.sync_theme();

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();

        app.render_frame();
        draw_bom(active_bom, app);

        ImGui::Render();
        if (io.WantSaveIniSettings) app.save_desktop();
        int fb_w = 0;
        int fb_h = 0;
        glfwGetFramebufferSize(window, &fb_w, &fb_h);
        glViewport(0, 0, fb_w, fb_h);
        const auto& bg = app.tokens().canvas_bg;
        glClearColor(bg.r, bg.g, bg.b, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        if (app.xray().ready_to_export()) {
            capture_gl_png(fb_w, fb_h, app.xray().export_path, app.xray().error);
            app.xray().export_path.clear();
        }

        if (capture_idx < captures.size()) {
            auto& task = captures[capture_idx];
            bool ready_to_capture = false;
            if (task.stage == CaptureTask::Stage::Run) {
                ++task.wait_frames;
                if (!app.runner().is_running() && task.warmup_frames > 0) --task.warmup_frames;
                if ((!app.runner().is_running() && task.warmup_frames <= 0) || task.wait_frames > 900) {
                    ready_to_capture = true;
                }
            } else {
                if (task.warmup_frames > 0) --task.warmup_frames;
                ready_to_capture = (task.warmup_frames <= 0);
            }
            if (ready_to_capture) {
                std::string cap_err;
                if (!capture_gl_png(fb_w, fb_h, task.output_path, cap_err)) {
                    std::cerr << "error: screenshot capture failed: " << cap_err << "\n";
                    exit_status = 1;
                } else {
                    std::cout << "captured screenshot: " << task.output_path << "\n";
                }
                ++capture_idx;
            }
        }

        if (const std::string exp_path = app.take_pending_export_png(); !exp_path.empty()) {
            std::string exp_err;
            const bool exp_ok = capture_gl_png(fb_w, fb_h, exp_path, exp_err);
            app.notify_export_png_result(exp_ok, exp_path, exp_err);
        }

        if (io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable) {
            auto* previous = glfwGetCurrentContext();
            ImGui::UpdatePlatformWindows();
            ImGui::RenderPlatformWindowsDefault();
            glfwMakeContextCurrent(previous);
        }
        glfwSwapBuffers(window);
        ++frame_count;
        if (!captures.empty() && capture_idx >= captures.size()) break;
        if (args.exit_after_frames > 0 && frame_count >= args.exit_after_frames && captures.empty()) break;
    }

    app.save_desktop();
    if (studio_texture) glDeleteTextures(1, &studio_texture);
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();
    return exit_status;
}

#endif

}  // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    const std::unique_ptr<wchar_t*[], decltype(&LocalFree)> wide(
        CommandLineToArgvW(GetCommandLineW(), &argc), &LocalFree);
    if (!wide || !std::setlocale(LC_CTYPE, ".UTF8")) {
        std::cerr << "Cannot read Windows arguments as UTF-8.\n";
        return 64;
    }
    std::vector<std::string> utf8;
    for (int i = 0; i < argc; ++i) utf8.push_back(kr::gui_path_text(wide[i]));
    std::vector<char*> pointers;
    for (auto& arg : utf8) pointers.push_back(arg.data());
    argv = pointers.data();
#endif
    GuiLaunchArgs args;
    if (!parse_gui_launch_args(argc, argv, args)) return 64;
    if (args.print_help) {
        print_gui_usage();
        return 0;
    }
    if (args.print_version) {
        std::cout << "hyperroute-gui " << KR_VERSION << "\n";
        return 0;
    }
    return run_platform_gui(args);
}
