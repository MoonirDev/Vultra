#include "launcher/app.hpp"

#include "launcher/addon_view.hpp"
#include "launcher/library.hpp"
#include "launcher/library_discovery.hpp"
#include "launcher/report_history.hpp"
#include "vultra/addon/manifest.hpp"

#include "vultra/core/json.hpp"
#include "vultra/core/logging.hpp"
#include "vultra/core/paths.hpp"
#include "vultra/core/report_names.hpp"
#include "vultra/core/platform.hpp"
#include "vultra/core/version.hpp"

#include <dwmapi.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <windowsx.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <exception>
#include <iterator>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace vultra::launcher {
namespace {

constexpr UINT_PTR kPollTimer = 1;
constexpr UINT kPollIntervalMs = 250;

UINT SystemDpi() {
    using GetDpiForSystemFn = UINT(WINAPI*)();
    static const auto fn = reinterpret_cast<GetDpiForSystemFn>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForSystem"));
    if (fn) {
        const UINT dpi = fn();
        if (dpi >= 72) return dpi;
    }
    HDC dc = GetDC(nullptr);
    const UINT dpi = dc ? static_cast<UINT>(GetDeviceCaps(dc, LOGPIXELSX)) : 96;
    if (dc) ReleaseDC(nullptr, dc);
    return dpi < 72 ? 96 : dpi;
}

UINT WindowDpi(HWND window) {
    using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
    static const auto fn = reinterpret_cast<GetDpiForWindowFn>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
    if (fn) {
        const UINT dpi = fn(window);
        if (dpi >= 72) return dpi;
    }
    HDC dc = GetDC(nullptr);
    const UINT dpi = dc ? static_cast<UINT>(GetDeviceCaps(dc, LOGPIXELSX)) : 96;
    if (dc) ReleaseDC(nullptr, dc);
    return dpi < 72 ? 96 : dpi;
}

std::string LocalTimeString() {
    const auto now = std::chrono::system_clock::now();
    const auto time = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
    localtime_s(&tm, &time);
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%02d:%02d:%02d", tm.tm_hour, tm.tm_min, tm.tm_sec);
    return buffer;
}

std::string LastLines(const std::string& text, size_t maximum_lines) {
    std::vector<std::string> lines;
    std::istringstream stream(text);
    std::string line;
    while (std::getline(stream, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.empty()) continue;
        lines.push_back(line);
    }
    if (lines.empty()) return {};
    const size_t start = lines.size() > maximum_lines ? lines.size() - maximum_lines : 0;
    std::string result;
    for (size_t i = start; i < lines.size(); ++i) {
        if (!result.empty()) result += " | ";
        result += lines[i];
    }
    return result;
}

std::string FormatDouble(const char* format, double value) {
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), format, value);
    return buffer;
}

std::wstring JoinGpuIndices(const std::vector<uint32_t>& indices) {
    std::wstring result;
    for (size_t i = 0; i < indices.size(); ++i) {
        if (i != 0) result += L',';
        result += std::to_wstring(indices[i]);
    }
    return result;
}

const GpuView* FindReportGpu(const BenchmarkSummaryView& report, const GpuView& live) {
    if (!live.uuid.empty()) {
        for (const auto& gpu : report.gpus) {
            if (!gpu.uuid.empty() && gpu.uuid == live.uuid) return &gpu;
        }
    }
    if (!live.pci.empty()) {
        for (const auto& gpu : report.gpus) {
            if (!gpu.pci.empty() && gpu.pci == live.pci) return &gpu;
        }
    }
    // Index is only a fallback for report entries that have neither UUID nor
    // PCI. A stale report with a matching index but different identity must not
    // mark the wrong GPU.
    for (const auto& gpu : report.gpus) {
        if (gpu.uuid.empty() && gpu.pci.empty() && gpu.index == live.index) return &gpu;
    }
    return nullptr;
}

void MergeReportParticipation(ViewModel& vm) {
    if (!vm.last_benchmark.available) return;
    for (auto& gpu : vm.gpus) {
        const GpuView* reported = FindReportGpu(vm.last_benchmark, gpu);
        gpu.participated = reported ? reported->participated : false;
    }
}

} // namespace

App& App::Instance() {
    static App app;
    return app;
}

int App::Run(HINSTANCE instance, int show_command, const UiSmokeOptions& smoke) {
    instance_ = instance;
    smoke_ = smoke;
    smoke_stage_ = smoke_.report_path.empty() ? SmokeStage::Off : SmokeStage::WaitForWindow;
    paths::EnsureLayout();
    const auto log_path = paths::LogsDir() / ("launcher-" + paths::TimestampForFilename() + ".log");
    log::Initialize(log_path, log::Level::Info);
    log::Write(log::Level::Info, "launcher", BuildInfoSummary());

    std::string config_error;
    if (!store_.Load(&config_error)) {
        log::Write(log::Level::Warn, "launcher", "configuration load failed: " + config_error);
    }
    store_.LoadProfiles(nullptr);
    ApplyConfig();
    LoadLatestReport();
    if (smoke_stage_ != SmokeStage::Off) {
        smoke_initial_latest_path_ = vm_.last_benchmark.json_path;
    }
    LoadLatestHostBridge();
    LoadLatestHostMemoryBridge();
    RefreshLibrary();
    RefreshAddons();

    vm_.status_message = "Ready. Reports are written under " + paths::BenchmarkDir().string();
    vm_.gpu_note = "Scanning Vulkan devices...";

    bench_executable_ = paths::BenchmarkExecutable();
    if (!platform::FileExists(bench_executable_)) {
        vm_.gpu_note = "vultra_bench.exe was not found next to Vultra.exe. Build the full project to enable "
                       "device detection and benchmarks.";
        vm_.SetStatus("Missing vultra_bench.exe; device detection is unavailable.", true);
        vm_.AddActivity(LocalTimeString() + "  launcher error: " + vm_.gpu_note);
    }

    const wchar_t* class_name = L"VultraLauncherWindow";
    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.style = CS_HREDRAW | CS_VREDRAW;
    window_class.lpfnWndProc = &App::WindowProc;
    window_class.hInstance = instance;
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    window_class.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    window_class.hbrBackground = nullptr;
    window_class.lpszClassName = class_name;
    if (!RegisterClassExW(&window_class)) {
        log::Write(log::Level::Error, "launcher", "RegisterClassExW failed");
        return 1;
    }

    const UINT initial_dpi = SystemDpi();
    RECT rect{0, 0, MulDiv(1280, static_cast<int>(initial_dpi), 96),
              MulDiv(860, static_cast<int>(initial_dpi), 96)};
    AdjustWindowRectEx(&rect, WS_OVERLAPPEDWINDOW, FALSE, 0);
    const int width = rect.right - rect.left;
    const int height = rect.bottom - rect.top;
    const int screen_width = GetSystemMetrics(SM_CXSCREEN);
    const int screen_height = GetSystemMetrics(SM_CYSCREEN);
    const int x = std::max(0, (screen_width - width) / 2);
    const int y = std::max(0, (screen_height - height) / 2);

    window_ = CreateWindowExW(0, class_name, L"Vultra", WS_OVERLAPPEDWINDOW, x, y, width, height, nullptr, nullptr,
                              instance, this);
    if (!window_) {
        log::Write(log::Level::Error, "launcher", "CreateWindowExW failed");
        return 1;
    }

    BOOL dark = TRUE;
    (void)DwmSetWindowAttribute(window_, 20, &dark, sizeof(dark)); // DWMWA_USE_IMMERSIVE_DARK_MODE
    ShowWindow(window_, show_command);
    UpdateWindow(window_);
    SetTimer(window_, kPollTimer, kPollIntervalMs, nullptr);
    UpdateDpi();
    if (vm_.overlay_enabled && !EnsureOverlay()) {
        vm_.overlay_enabled = false;
        vm_.SetStatus("The performance overlay window could not be created.", true);
    }
    if (platform::FileExists(bench_executable_)) RefreshGpus();

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    KillTimer(window_, kPollTimer);
    if (smoke_stage_ != SmokeStage::Off && smoke_stage_ != SmokeStage::Done) {
        FinishUiSmoke(false, "launcher exited before the smoke sequence completed");
    }
    if (addon_run_future_.valid()) addon_run_future_.wait();
    overlay_.Destroy();
    if (initialized_) ui_.Shutdown();
    client_.Poll(nullptr);
    log::Write(log::Level::Info, "launcher", "launcher exiting");
    log::Shutdown();
    return smoke_failed_ ? 2 : static_cast<int>(message.wParam);
}

LRESULT CALLBACK App::WindowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    App* app = reinterpret_cast<App*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
        app = static_cast<App*>(create->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
        if (app) app->window_ = window;
    }
    if (app) return app->HandleMessage(window, message, wparam, lparam);
    return DefWindowProcW(window, message, wparam, lparam);
}

LRESULT App::HandleMessage(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
    case WM_CREATE:
        return OnCreate(window) ? 0 : -1;
    case WM_PAINT:
        OnPaint();
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_SIZE:
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(lparam);
        const UINT dpi = WindowDpi(window);
        info->ptMinTrackSize.x = MulDiv(1024, static_cast<int>(dpi), 96);
        info->ptMinTrackSize.y = MulDiv(700, static_cast<int>(dpi), 96);
        return 0;
    }
    case WM_DPICHANGED: {
        dpi_ = HIWORD(wparam);
        ui_.SetDpi(static_cast<float>(dpi_));
        const auto* suggested = reinterpret_cast<RECT*>(lparam);
        SetWindowPos(window, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
                     suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    }
    case WM_MOUSEMOVE:
        mouse_.x = GET_X_LPARAM(lparam);
        mouse_.y = GET_Y_LPARAM(lparam);
        if (!tracking_mouse_) {
            TRACKMOUSEEVENT track{};
            track.cbSize = sizeof(track);
            track.dwFlags = TME_LEAVE;
            track.hwndTrack = window;
            TrackMouseEvent(&track);
            tracking_mouse_ = true;
        }
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    case WM_MOUSELEAVE:
        tracking_mouse_ = false;
        mouse_ = POINT{-1, -1};
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    case WM_LBUTTONDOWN:
        click_point_.x = GET_X_LPARAM(lparam);
        click_point_.y = GET_Y_LPARAM(lparam);
        click_pending_ = true;
        SetFocus(window);
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    case WM_MOUSEWHEEL: {
        const int delta = GET_WHEEL_DELTA_WPARAM(wparam);
        ui_.Scroll(static_cast<float>(delta));
        InvalidateRect(window, nullptr, FALSE);
        return 0;
    }
    case WM_TIMER:
        if (wparam == kPollTimer) OnTimer();
        return 0;
    case WM_CLOSE:
        DestroyWindow(window);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(window, message, wparam, lparam);
    }
}

bool App::OnCreate(HWND window) {
    std::string error;
    if (!ui_.Initialize(window, &error)) {
        log::Write(log::Level::Error, "launcher", error);
        MessageBoxW(window, platform::WideFromUtf8("The launcher UI could not start: " + error).c_str(), L"Vultra",
                    MB_ICONERROR | MB_OK);
        return false;
    }
    initialized_ = true;
    dpi_ = WindowDpi(window);
    ui_.SetDpi(static_cast<float>(dpi_));
    return true;
}

void App::OnPaint() {
    PAINTSTRUCT paint{};
    HDC dc = BeginPaint(window_, &paint);
    RECT client{};
    GetClientRect(window_, &client);
    const bool clicked = click_pending_;
    click_pending_ = false;
    const int mouse_x = clicked ? click_point_.x : mouse_.x;
    const int mouse_y = clicked ? click_point_.y : mouse_.y;
    const UiAction action =
        ui_.Render(vm_, mouse_x, mouse_y, clicked, client.right, client.bottom);
    EndPaint(window_, &paint);
    (void)dc;
    if (action.kind != UiAction::Kind::None) OnAction(action);
}

void App::OnTimer() {
    PollClient();
    PollAddonRun();
    if (vm_.overlay_enabled) RefreshOverlay();
    if (smoke_stage_ != SmokeStage::Off) DriveUiSmoke();
}

bool App::EnsureOverlay() {
    if (overlay_.hwnd() != nullptr) {
        overlay_.Show();
        return true;
    }
    std::string error;
    if (!overlay_.Create(instance_, window_, &error)) {
        log::Write(log::Level::Warn, "launcher", "overlay create failed: " + error);
        return false;
    }
    overlay_.Show();
    return true;
}

void App::RefreshOverlay() {
    if (!vm_.overlay_enabled || overlay_.hwnd() == nullptr) return;
    const SystemMetrics system = telemetry_.Sample();
    overlay_.Update(BuildOverlayMetrics(vm_.last_benchmark, system));
}

bool App::ClickUiHit(UiAction::Kind kind, int value, const std::string& text) {
    D2D1_RECT_F rect{};
    if (!ui_.FindHit(kind, value, text, &rect)) return false;
    const float scale = static_cast<float>(dpi_) / 96.0f;
    const int x = static_cast<int>((rect.left + rect.right) * 0.5f * scale);
    const int y = static_cast<int>((rect.top + rect.bottom) * 0.5f * scale);
    const LPARAM point = MAKELPARAM(x, y);
    PostMessage(window_, WM_LBUTTONDOWN, MK_LBUTTON, point);
    PostMessage(window_, WM_LBUTTONUP, 0, point);
    return true;
}

void App::DriveUiSmoke() {
    if (!initialized_) return;
    ++smoke_ticks_;
    switch (smoke_stage_) {
    case SmokeStage::WaitForWindow:
        if (smoke_ticks_ < 4) return;
        if (vm_.report_history.size() < 2) {
            FinishUiSmoke(false, "smoke test needs at least two benchmark reports");
            return;
        }
        if (!ClickUiHit(UiAction::Kind::Navigate, static_cast<int>(Page::Benchmark), {})) {
            if (++smoke_attempts_ > 10) {
                FinishUiSmoke(false, "Benchmark navigation hit region was not found");
                return;
            }
            return;
        }
        smoke_stage_ = SmokeStage::ClickBenchmark;
        smoke_ticks_ = 0;
        smoke_attempts_ = 0;
        break;
    case SmokeStage::ClickBenchmark:
        if (smoke_ticks_ < 1) return;
        smoke_stage_ = SmokeStage::ClickReport;
        smoke_ticks_ = 0;
        break;
    case SmokeStage::ClickReport: {
        if (smoke_ticks_ < 1 && smoke_attempts_ == 0) return;
        const size_t index = std::min(smoke_.select_index, vm_.report_history.size() - 1);
        const std::string& target = vm_.report_history[index].path;
        if (!ClickUiHit(UiAction::Kind::SelectReport, -1, target)) {
            if (++smoke_attempts_ > 10) {
                FinishUiSmoke(false, "report-history hit region was not found");
                return;
            }
            return;
        }
        smoke_stage_ = SmokeStage::Verify;
        smoke_ticks_ = 0;
        smoke_attempts_ = 0;
        break;
    }
    case SmokeStage::Verify: {
        if (smoke_ticks_ < 1) return;
        const size_t index = std::min(smoke_.select_index, vm_.report_history.size() - 1);
        const std::string& expected = vm_.report_history[index].path;
        const std::string file_name = std::filesystem::path(expected).filename().string();
        size_t selected_count = 0;
        bool expected_selected = false;
        for (const auto& entry : vm_.report_history) {
            if (entry.selected) ++selected_count;
            if (entry.selected && entry.path == expected) expected_selected = true;
        }
        const bool page_ok = vm_.page == Page::Benchmark;
        const bool last_ok = vm_.last_benchmark.available &&
                             vm_.last_benchmark.json_path == expected;
        const bool status_ok =
            vm_.status_message.find(file_name) != std::string::npos;
        const bool selected_ok = selected_count == 1 && expected_selected;
        const bool passed = page_ok && last_ok && status_ok && selected_ok;
        if (!passed && ++smoke_attempts_ <= 5) {
            smoke_ticks_ = 0;
            return;
        }
        std::string error;
        if (!page_ok) error = "Benchmark page was not active";
        else if (!last_ok) error = "Last report did not switch to the selected report";
        else if (!status_ok) error = "Status bar did not report the selected report";
        else if (!selected_ok) error = "Exactly one history row was not marked selected";
        FinishUiSmoke(passed, error);
        break;
    }
    case SmokeStage::Off:
    case SmokeStage::Done:
        break;
    }
}

void App::FinishUiSmoke(bool passed, const std::string& error) {
    if (smoke_stage_ == SmokeStage::Done) return;
    smoke_stage_ = SmokeStage::Done;
    smoke_failed_ = !passed;

    size_t selected_index = 0;
    size_t selected_count = 0;
    std::string selected_path;
    for (size_t i = 0; i < vm_.report_history.size(); ++i) {
        if (!vm_.report_history[i].selected) continue;
        ++selected_count;
        selected_index = i;
        selected_path = vm_.report_history[i].path;
    }
    const std::string expected =
        vm_.report_history.empty()
            ? std::string()
            : vm_.report_history[std::min(smoke_.select_index,
                                          vm_.report_history.size() - 1)]
                  .path;

    json::Value root = json::Value::Object{};
    root.Set("tool", "vultra_ui_smoke");
    root.Set("passed", passed);
    root.Set("error", error);
    root.Set("window_created", window_ != nullptr && IsWindow(window_) != FALSE);
    root.Set("window_visible", window_ != nullptr && IsWindowVisible(window_) != FALSE);
    root.Set("status_is_error", vm_.status_is_error);
    root.Set("last_report_available", vm_.last_benchmark.available);
    root.Set("last_report_timestamp", vm_.last_benchmark.timestamp);
    root.Set("history_count", static_cast<uint64_t>(vm_.report_history.size()));
    root.Set("select_index", static_cast<uint64_t>(smoke_.select_index));
    root.Set("selected_index", static_cast<uint64_t>(selected_index));
    root.Set("selected_count", static_cast<uint64_t>(selected_count));
    root.Set("initial_latest_path", smoke_initial_latest_path_);
    root.Set("expected_path", expected);
    root.Set("selected_path", selected_path);
    root.Set("last_benchmark_path", vm_.last_benchmark.json_path);
    root.Set("status_message", vm_.status_message);
    root.Set("gpu_note", vm_.gpu_note);
    root.Set("gpu_count", static_cast<uint64_t>(vm_.gpus.size()));
    json::Value selected_gpus = json::Value::Array{};
    for (const uint32_t index : SelectedGpuIndices(vm_.gpus)) {
        selected_gpus.Push(static_cast<uint32_t>(index));
    }
    root.Set("gpu_selected", std::move(selected_gpus));
    root.Set("page", vm_.page == Page::Benchmark ? "benchmark" : "other");
    root.Set("timestamp", paths::TimestampForFilename());
    std::error_code ec;
    if (!smoke_.report_path.parent_path().empty()) {
        std::filesystem::create_directories(smoke_.report_path.parent_path(), ec);
    }
    const std::string text = json::Serialize(root);
    if (!platform::WriteTextFile(smoke_.report_path, text)) {
        log::Write(log::Level::Error, "launcher",
                   "could not write UI smoke report: " + smoke_.report_path.string());
        smoke_failed_ = true;
    }
    log::Write(passed ? log::Level::Info : log::Level::Error, "launcher",
               std::string("UI smoke ") + (passed ? "passed" : "failed") +
                   (error.empty() ? "" : ": " + error));
    if (window_ != nullptr) PostMessage(window_, WM_CLOSE, 0, 0);
}

void App::OnAction(const UiAction& action) {
    switch (action.kind) {
    case UiAction::Kind::None:
        break;
    case UiAction::Kind::Navigate:
        vm_.page = static_cast<Page>(std::clamp(action.value, 0, 5));
        Invalidate();
        break;
    case UiAction::Kind::RefreshGpus:
        RefreshGpus();
        break;
    case UiAction::Kind::RunQuickBenchmark:
        StartBenchmark(true);
        break;
    case UiAction::Kind::RunFullBenchmark:
        StartBenchmark(false);
        break;
    case UiAction::Kind::RunHostBridge:
        StartHostBridge();
        break;
    case UiAction::Kind::RunHostMemoryBridge:
        StartHostMemoryBridge();
        break;
    case UiAction::Kind::OpenReports:
        OpenFolder(paths::BenchmarkDir());
        break;
    case UiAction::Kind::SelectReport:
        LoadReport(action.text);
        break;
    case UiAction::Kind::RefreshReports:
        RefreshReportHistory();
        vm_.SetStatus("Report history refreshed: " + std::to_string(vm_.report_history.size()) +
                      " recent report(s).");
        vm_.AddActivity(LocalTimeString() + "  report history refreshed (" +
                        std::to_string(vm_.report_history.size()) + ")");
        Invalidate();
        break;
    case UiAction::Kind::AddGame:
        AddGame();
        break;
    case UiAction::Kind::ScanSteamLibrary:
        ScanSteamLibrary();
        break;
    case UiAction::Kind::RefreshAddons:
        RefreshAddons();
        vm_.SetStatus("Addon manifests rescanned: " + std::to_string(vm_.addons.size()) +
                      " found.");
        Invalidate();
        break;
    case UiAction::Kind::ToggleAddonPermission:
        ToggleAddonPermission(action.text);
        break;
    case UiAction::Kind::OpenAddonsFolder:
        OpenFolder(paths::AddonsDir());
        break;
    case UiAction::Kind::RunAddon:
        StartAddonRun(action.text);
        break;
    case UiAction::Kind::RemoveProfile:
        RemoveProfile(action.text);
        break;
    case UiAction::Kind::LaunchProfile:
        LaunchGame(action.text);
        break;
    case UiAction::Kind::SaveSettings:
        SaveSettings();
        break;
    case UiAction::Kind::ToggleMultiGpu:
        vm_.multi_gpu_enabled = !vm_.multi_gpu_enabled;
        vm_.SetStatus(vm_.multi_gpu_enabled ? "Multi-GPU will be requested by default (experimental)."
                                            : "Multi-GPU disabled by default.");
        Invalidate();
        break;
    case UiAction::Kind::ToggleGpuSelection: {
        if (action.value < 0) {
            vm_.SetStatus("Invalid GPU index in the selection action.", true);
            Invalidate();
            break;
        }
        const auto index = static_cast<uint32_t>(action.value);
        const GpuView* target = nullptr;
        for (const auto& gpu : vm_.gpus) {
            if (gpu.index == index) target = &gpu;
        }
        if (target == nullptr || !target->usable_known || !target->usable) {
            vm_.SetStatus("GPU " + std::to_string(index) +
                              " is not selectable (unusable or from a legacy report).",
                          true);
        } else if (!ToggleGpuSelection(index, &vm_.gpus)) {
            vm_.SetStatus("Keep at least one usable GPU selected.", true);
        } else {
            const bool now_selected = std::any_of(
                vm_.gpus.begin(), vm_.gpus.end(),
                [&](const GpuView& gpu) { return gpu.index == index && gpu.selected; });
            const size_t count = SelectedGpuIndices(vm_.gpus).size();
            std::string save_error;
            bool persisted = false;
            const bool saved = SaveGpuSelection(&save_error, &persisted);
            vm_.SetStatus("GPU " + std::to_string(index) + (now_selected ? " selected" : " excluded") +
                              " for Vultra runs; " + std::to_string(count) + " GPU(s) selected." +
                              (saved ? (persisted ? " Saved." : "") : " Could not save: " + save_error),
                          !saved);
            vm_.AddActivity(LocalTimeString() + "  GPU " + std::to_string(index) +
                            (now_selected ? " selected" : " excluded"));
        }
        Invalidate();
        break;
    }
    case UiAction::Kind::SelectAllGpus: {
        const bool has_live_usability =
            std::any_of(vm_.gpus.begin(), vm_.gpus.end(),
                        [](const GpuView& gpu) { return gpu.usable_known; });
        if (!has_live_usability) {
            vm_.SetStatus("GPU selection is unavailable in this report. Run Detect again.", true);
            Invalidate();
            break;
        }
        const size_t count = SelectAllGpus(&vm_.gpus);
        if (count == 0) {
            vm_.SetStatus("No usable GPU is available to select.", true);
        } else {
            std::string save_error;
            bool persisted = false;
            const bool saved = SaveGpuSelection(&save_error, &persisted);
            vm_.SetStatus("All " + std::to_string(count) + " usable GPU(s) selected for Vultra runs." +
                              (saved ? (persisted ? " Saved." : "") : " Could not save: " + save_error),
                          !saved);
            vm_.AddActivity(LocalTimeString() + "  selected all usable GPUs");
        }
        Invalidate();
        break;
    }
    case UiAction::Kind::SelectDiscreteGpus: {
        const bool has_live_usability =
            std::any_of(vm_.gpus.begin(), vm_.gpus.end(),
                        [](const GpuView& gpu) { return gpu.usable_known; });
        if (!has_live_usability) {
            vm_.SetStatus("GPU selection is unavailable in this report. Run Detect again.", true);
            Invalidate();
            break;
        }
        if (!SelectDiscreteGpus(&vm_.gpus)) {
            vm_.SetStatus("No usable discrete GPU was found; the previous selection is unchanged.", true);
        } else {
            const size_t count = SelectedGpuIndices(vm_.gpus).size();
            std::string save_error;
            bool persisted = false;
            const bool saved = SaveGpuSelection(&save_error, &persisted);
            vm_.SetStatus("Selected " + std::to_string(count) +
                              " discrete GPU(s); integrated/virtual devices are excluded." +
                              (saved ? (persisted ? " Saved." : "") : " Could not save: " + save_error),
                          !saved);
            vm_.AddActivity(LocalTimeString() + "  selected discrete GPUs only");
        }
        Invalidate();
        break;
    }
    case UiAction::Kind::ToggleValidation:
        vm_.validation = !vm_.validation;
        vm_.SetStatus(vm_.validation ? "Vulkan validation will be requested for benchmark children."
                                     : "Vulkan validation disabled.");
        Invalidate();
        break;
    case UiAction::Kind::ToggleVsync:
        vm_.vsync = !vm_.vsync;
        vm_.SetStatus("V-Sync preference updated. Benchmarks are offscreen and unaffected.");
        Invalidate();
        break;
    case UiAction::Kind::ToggleOverlay:
        vm_.overlay_enabled = !vm_.overlay_enabled;
        if (vm_.overlay_enabled) {
            if (!EnsureOverlay()) {
                vm_.overlay_enabled = false;
                store_.config().overlay_enabled = false;
                vm_.SetStatus("The performance overlay window could not be created.", true);
                vm_.AddActivity(LocalTimeString() + "  overlay create failed");
            } else {
                store_.config().overlay_enabled = true;
                RefreshOverlay();
                vm_.SetStatus("Performance overlay enabled. It is a separate topmost window; no game injection.");
                vm_.AddActivity(LocalTimeString() + "  overlay enabled");
            }
        } else {
            overlay_.Hide();
            store_.config().overlay_enabled = false;
            vm_.SetStatus("Performance overlay disabled.");
            vm_.AddActivity(LocalTimeString() + "  overlay disabled");
        }
        Invalidate();
        break;
    case UiAction::Kind::SelectMode: {
        const char* modes[] = {"auto", "native", "single"};
        const int index = std::clamp(action.value, 0, 2);
        vm_.rendering_mode = modes[index];
        vm_.SetStatus("Rendering mode preference set to '" + vm_.rendering_mode +
                      "'. Modes beyond native/single are not implemented yet.");
        Invalidate();
        break;
    }
    case UiAction::Kind::OpenDataFolder:
        OpenFolder(paths::DataDir());
        break;
    }
}

void App::RefreshGpus() {
    if (client_.busy()) {
        vm_.SetStatus("A benchmark process is already running.");
        return;
    }
    if (!platform::FileExists(bench_executable_)) {
        vm_.SetStatus("vultra_bench.exe was not found next to the launcher.", true);
        Invalidate();
        return;
    }
    std::vector<std::wstring> args;
    if (vm_.validation) args.push_back(L"--validation");
    std::string error;
    if (!client_.StartListGpus(bench_executable_, args, &error)) {
        vm_.SetStatus(error, true);
        vm_.AddActivity(LocalTimeString() + "  GPU scan failed: " + error);
        Invalidate();
        return;
    }
    vm_.busy = true;
    vm_.busy_label = client_.label();
    vm_.gpu_note = "Scanning Vulkan devices...";
    vm_.SetStatus("Scanning Vulkan devices in a child process.");
    vm_.AddActivity(LocalTimeString() + "  started Vulkan device scan");
    Invalidate();
}

void App::StartBenchmark(bool quick) {
    if (client_.busy()) {
        vm_.SetStatus("A benchmark or device scan is already running.");
        return;
    }
    if (!platform::FileExists(bench_executable_)) {
        vm_.SetStatus("vultra_bench.exe was not found next to the launcher.", true);
        return;
    }
    std::vector<std::wstring> args;
    if (quick) {
        args.push_back(L"--quick");
    } else {
        const auto& benchmark = store_.config().benchmark;
        args.push_back(L"--width");
        args.push_back(std::to_wstring(benchmark.width));
        args.push_back(L"--height");
        args.push_back(std::to_wstring(benchmark.height));
        args.push_back(L"--iterations");
        args.push_back(std::to_wstring(benchmark.iterations));
        args.push_back(L"--compute-passes");
        args.push_back(std::to_wstring(benchmark.compute_passes));
        args.push_back(L"--render-passes");
        args.push_back(std::to_wstring(benchmark.render_passes));
        args.push_back(L"--layers");
        args.push_back(std::to_wstring(benchmark.render_layers));
    }

    // The launcher selection is authoritative when a live scan exists. Without
    // a scan, fall back to the persisted list; an empty list keeps the CLI's
    // automatic all-usable behavior.
    const auto selection = BuildBenchmarkGpuSelection(
        vm_.gpus, store_.config().rendering.selected_gpus, vm_.multi_gpu_enabled);
    if (!selection.valid) {
        vm_.SetStatus(selection.error, true);
        return;
    }
    if (!selection.gpus.empty()) {
        // Always pass the explicit list when a selection is known, so a device
        // that becomes usable after the scan cannot silently receive work.
        args.push_back(L"--gpus");
        args.push_back(JoinGpuIndices(selection.gpus));
    }
    if (selection.single_only) args.push_back(L"--single-only");
    if (vm_.validation) args.push_back(L"--validation");

    std::string error;
    if (!client_.StartBenchmark(bench_executable_, args, &error)) {
        vm_.SetStatus(error, true);
        vm_.AddActivity(LocalTimeString() + "  benchmark failed to start: " + error);
        return;
    }
    std::string selection_text;
    if (!selection.gpus.empty()) {
        selection_text = ", GPU";
        for (size_t i = 0; i < selection.gpus.size(); ++i) {
            if (i != 0) selection_text += ",";
            selection_text += std::to_string(selection.gpus[i]);
        }
    }
    vm_.busy = true;
    vm_.busy_label = client_.label();
    vm_.SetStatus(std::string("Benchmark started") + (quick ? " (quick preset" : " (full suite") + selection_text +
                  (selection.single_only ? ", single-GPU)." : ", multi-GPU)."));
    vm_.AddActivity(LocalTimeString() + "  started benchmark child process" +
                    (selection.gpus.empty() ? std::string()
                                            : " for GPU " + selection_text.substr(5)));
    Invalidate();
}

void App::StartHostBridge() {
    if (client_.busy()) {
        vm_.SetStatus("A benchmark or device scan is already running.");
        return;
    }
    if (!platform::FileExists(bench_executable_)) {
        vm_.SetStatus("vultra_bench.exe was not found next to the launcher.", true);
        return;
    }
    std::vector<std::wstring> args;
    args.push_back(L"--iterations");
    args.push_back(std::to_wstring(store_.config().benchmark.iterations));
    const auto bridge = BuildBridgeGpuSelection(vm_.gpus, store_.config().rendering.selected_gpus);
    if (!bridge.valid) {
        vm_.SetStatus(bridge.error, true);
        return;
    }
    if (!bridge.gpus.empty()) {
        args.push_back(L"--gpus");
        args.push_back(JoinGpuIndices(bridge.gpus));
    }
    if (vm_.validation) args.push_back(L"--validation");

    std::string error;
    if (!client_.StartHostBridge(bench_executable_, args, &error)) {
        vm_.SetStatus(error, true);
        vm_.AddActivity(LocalTimeString() + "  host bridge failed to start: " + error);
        return;
    }
    vm_.busy = true;
    vm_.busy_label = client_.label();
    vm_.SetStatus(bridge.gpus.size() == 2
                      ? "Host-staged transfer started on GPU " + std::to_string(bridge.gpus[0]) + " -> GPU " +
                            std::to_string(bridge.gpus[1]) + "."
                      : "Host-staged cross-device transfer started.");
    vm_.AddActivity(LocalTimeString() + "  started host bridge child process");
    Invalidate();
}

void App::StartHostMemoryBridge() {
    if (client_.busy()) {
        vm_.SetStatus("A benchmark or device scan is already running.");
        return;
    }
    if (!platform::FileExists(bench_executable_)) {
        vm_.SetStatus("vultra_bench.exe was not found next to the launcher.", true);
        return;
    }
    std::vector<std::wstring> args;
    args.push_back(L"--iterations");
    args.push_back(std::to_wstring(store_.config().benchmark.iterations));
    const auto bridge = BuildBridgeGpuSelection(vm_.gpus, store_.config().rendering.selected_gpus);
    if (!bridge.valid) {
        vm_.SetStatus(bridge.error, true);
        return;
    }
    if (!bridge.gpus.empty()) {
        args.push_back(L"--gpus");
        args.push_back(JoinGpuIndices(bridge.gpus));
    }
    if (vm_.validation) args.push_back(L"--validation");

    std::string error;
    if (!client_.StartHostMemoryBridge(bench_executable_, args, &error)) {
        vm_.SetStatus(error, true);
        vm_.AddActivity(LocalTimeString() + "  shared-memory bridge failed to start: " + error);
        return;
    }
    vm_.busy = true;
    vm_.busy_label = client_.label();
    vm_.SetStatus(bridge.gpus.size() == 2
                      ? "Shared-host-memory transfer started on GPU " + std::to_string(bridge.gpus[0]) + " -> GPU " +
                            std::to_string(bridge.gpus[1]) + "."
                      : "Shared-host-memory cross-device transfer started.");
    vm_.AddActivity(LocalTimeString() + "  started shared-memory bridge child process");
    Invalidate();
}

void App::PollClient() {
    JobOutcome outcome;
    if (!client_.Poll(&outcome)) return;

    vm_.busy = false;
    vm_.busy_label.clear();
    AppendProcessOutput(outcome.process);
    if (!outcome.process.kill_on_close) {
        vm_.AddActivity(LocalTimeString() +
                        "  child was not attached to a kill-on-close job; it may outlive the launcher");
    }

    if (!outcome.json_text) {
        if (outcome.kind == JobKind::HostBridge) vm_.last_host_bridge = HostBridgeView{};
        if (outcome.kind == JobKind::HostMemoryBridge) vm_.last_host_memory_bridge = HostMemoryBridgeView{};
        vm_.SetStatus("The benchmark process did not produce a report. " + outcome.json_error, true);
        vm_.AddActivity(LocalTimeString() + "  missing report: " + outcome.json_error);
        Invalidate();
        return;
    }
    if (outcome.kind == JobKind::HostBridge) {
        HostBridgeView view;
        std::string parse_error;
        if (!ParseHostBridgeReport(*outcome.json_text, &view, &parse_error)) {
            vm_.last_host_bridge = HostBridgeView{};
            vm_.SetStatus("Host bridge report is unreadable: " + parse_error, true);
            vm_.AddActivity(LocalTimeString() + "  host bridge parse error: " + parse_error);
            Invalidate();
            return;
        }
        view.json_path = outcome.json_path.string();
        vm_.last_host_bridge = std::move(view);
        const auto& bridge = vm_.last_host_bridge;
        if (bridge.outcome == "host-staged-validated" && bridge.content_match) {
            vm_.SetStatus("Host bridge validated: " + FormatDouble("%.0f", bridge.mib_per_s) + " MiB/s from " +
                          bridge.source_name + " to " + bridge.destination_name + ".");
        } else {
            vm_.SetStatus("Host bridge did not validate: " + bridge.error, true);
        }
        vm_.AddActivity(LocalTimeString() + "  host bridge: " + bridge.outcome + ", " +
                        FormatDouble("%.0f", bridge.mib_per_s) + " MiB/s");
        Invalidate();
        return;
    }

    if (outcome.kind == JobKind::HostMemoryBridge) {
        HostMemoryBridgeView view;
        std::string parse_error;
        if (!ParseHostMemoryBridgeReport(*outcome.json_text, &view, &parse_error)) {
            vm_.last_host_memory_bridge = HostMemoryBridgeView{};
            vm_.SetStatus("Shared-memory bridge report is unreadable: " + parse_error, true);
            vm_.AddActivity(LocalTimeString() + "  shared-memory bridge parse error: " + parse_error);
            Invalidate();
            return;
        }
        view.json_path = outcome.json_path.string();
        vm_.last_host_memory_bridge = std::move(view);
        const auto& bridge = vm_.last_host_memory_bridge;
        if (bridge.outcome == "shared-host-memory-validated" && bridge.content_match) {
            vm_.SetStatus("Shared-memory bridge validated: " + FormatDouble("%.0f", bridge.mib_per_s) +
                          " MiB/s from " + bridge.source_name + " to " + bridge.destination_name + ".");
        } else {
            vm_.SetStatus("Shared-memory bridge did not validate: " + bridge.error, true);
        }
        vm_.AddActivity(LocalTimeString() + "  shared-memory bridge: " + bridge.outcome + ", " +
                        FormatDouble("%.0f", bridge.mib_per_s) + " MiB/s");
        Invalidate();
        return;
    }

    if (outcome.kind == JobKind::ListGpus) {
        std::vector<GpuView> gpus;
        std::string parse_error;
        if (ParseGpuList(*outcome.json_text, &gpus, &parse_error)) {
            vm_.gpus = std::move(gpus);
            ApplyGpuSelection(store_.config().rendering.selected_gpus, &vm_.gpus);
            MergeReportParticipation(vm_);
            size_t usable = 0;
            size_t selected = 0;
            for (const auto& gpu : vm_.gpus) {
                if (gpu.usable) ++usable;
                if (gpu.usable && gpu.selected) ++selected;
            }
            vm_.gpu_note = std::to_string(vm_.gpus.size()) + " Vulkan device(s), " +
                           std::to_string(usable) + " usable for benchmarking, " +
                           std::to_string(selected) + " selected.";
            const bool stale_selection =
                !store_.config().rendering.selected_gpus.empty() && selected == 0 && usable > 0;
            if (stale_selection) {
                vm_.gpu_note += " Saved selection matched no usable device; select a GPU again.";
            }
            vm_.SetStatus("Detected " + vm_.gpu_note, stale_selection);
            vm_.AddActivity(LocalTimeString() + "  scan: " + vm_.gpu_note);
        } else {
            vm_.SetStatus("Unable to read the GPU scan: " + parse_error, true);
            vm_.AddActivity(LocalTimeString() + "  scan parse error: " + parse_error);
        }
    } else {
        BenchmarkSummaryView summary;
        std::string parse_error;
        if (ParseBenchmarkReport(*outcome.json_text, &summary, &parse_error)) {
            summary.json_path = outcome.json_path.string();
            vm_.last_benchmark = std::move(summary);
            // Never overwrite a live GPU scan with selection state from a
            // benchmark report. Report GPU entries are a fallback only; merge
            // participation flags by UUID/PCI, with index only as a legacy
            // fallback.
            if (vm_.gpus.empty()) {
                vm_.gpus = vm_.last_benchmark.gpus;
                ApplyGpuSelection(store_.config().rendering.selected_gpus, &vm_.gpus);
            }
            MergeReportParticipation(vm_);
            RefreshReportHistory();
            const auto& loaded = vm_.last_benchmark;
            bool any_failure = false;
            bool any_distributed_skipped = false;
            bool any_transfer_bound = false;
            for (const auto& result : loaded.results) {
                std::string line = LocalTimeString() + "  " + result.kind + ": " + result.status;
                if (result.distributed) {
                    line += " (speedup " + FormatDouble("%.2fx", result.speedup) + ")";
                    if (result.success && result.speedup < 1.0) any_transfer_bound = true;
                }
                vm_.AddActivity(line);
                if (result.status == "distributed-skipped") any_distributed_skipped = true;
                else if (!result.success) any_failure = true;
            }
            const bool exit_ok = outcome.process.exit_code == 0 || outcome.process.exit_code == 3;
            if (!exit_ok) {
                vm_.SetStatus("Benchmark child exited with code " +
                                  std::to_string(outcome.process.exit_code) +
                                  "; the report is not treated as validated.",
                              true);
            } else if (loaded.legacy_report) {
                vm_.SetStatus("Loaded a legacy report. Suite-level distributed validation cannot be verified; "
                              "re-run the benchmark to produce current evidence.",
                              true);
                vm_.AddActivity(LocalTimeString() + "  legacy report: " + loaded.json_path);
            } else if (any_distributed_skipped) {
                vm_.SetStatus("Single-GPU reference completed, but distributed validation was requested and did "
                              "not run. This run is not a multi-GPU validation success.",
                              true);
            } else if (any_failure || !loaded.all_valid) {
                vm_.SetStatus("Benchmark finished with validation failures. Review the report before using the "
                              "distributed path.",
                              true);
            } else if (loaded.multi_gpu_requested && !loaded.distributed_validated) {
                vm_.SetStatus("Benchmark report is missing distributed validation evidence; do not treat it as a "
                              "multi-GPU success.",
                              true);
            } else if (any_transfer_bound) {
                vm_.SetStatus("Benchmark validated, but end-to-end multi-GPU time was slower than single-GPU. "
                              "Check the transfer time in " + loaded.json_path);
            } else if (!loaded.multi_gpu_requested) {
                vm_.SetStatus("Benchmark finished; single-GPU run requested and validated. Report saved to " +
                              loaded.json_path);
            } else {
                vm_.SetStatus("Benchmark finished and validated. Report saved to " + loaded.json_path);
            }
        } else {
            vm_.SetStatus("Benchmark finished but the report is unreadable: " + parse_error, true);
            vm_.AddActivity(LocalTimeString() + "  report parse error: " + parse_error);
        }
    }
    if (outcome.process.exit_code != 0 && outcome.process.exit_code != 3) {
        vm_.AddActivity(LocalTimeString() + "  child exit code " + std::to_string(outcome.process.exit_code));
    }
    Invalidate();
}

void App::AppendProcessOutput(const platform::ProcessResult& process) {
    const std::string combined = process.stdout_text + "\n" + process.stderr_text;
    const std::string tail = LastLines(combined, 3);
    if (!tail.empty()) vm_.AddActivity(LocalTimeString() + "  " + tail);
}

void App::RefreshReportHistory() {
    vm_.report_history = DiscoverBenchmarkReports(paths::BenchmarkDir());
    for (auto& entry : vm_.report_history) {
        const auto text = platform::ReadTextFile(entry.path);
        if (!text) {
            entry.error = "unreadable";
            continue;
        }
        BenchmarkSummaryView summary;
        std::string error;
        if (!ParseBenchmarkReport(*text, &summary, &error)) {
            entry.error = error;
            continue;
        }
        entry.parse_ok = true;
        if (!summary.timestamp.empty()) entry.timestamp = summary.timestamp;
        entry.host = summary.host;
        entry.workload = DescribeWorkload(summary.workload);
        entry.legacy = summary.legacy_report;
        entry.all_valid = summary.all_valid;
    }
    MarkSelectedReport(&vm_.report_history, vm_.last_benchmark.json_path);
}

bool App::LoadReport(const std::string& path) {
    const std::filesystem::path report_path(path);
    const std::string file_name = report_path.filename().string();
    const auto text = platform::ReadTextFile(report_path);
    if (!text) {
        log::Write(log::Level::Warn, "launcher", "report is unreadable: " + path);
        vm_.SetStatus("Report is unreadable: " + path, true);
        vm_.AddActivity(LocalTimeString() + "  report is unreadable: " + file_name);
        Invalidate();
        return false;
    }
    BenchmarkSummaryView summary;
    std::string error;
    if (!ParseBenchmarkReport(*text, &summary, &error)) {
        log::Write(log::Level::Warn, "launcher",
                   "skipping unreadable report " + file_name + ": " + error);
        vm_.SetStatus("Report " + file_name + " is unreadable: " + error, true);
        vm_.AddActivity(LocalTimeString() + "  report parse error: " + error);
        Invalidate();
        return false;
    }
    summary.json_path = path;
    vm_.last_benchmark = std::move(summary);
    if (vm_.gpus.empty()) {
        vm_.gpus = vm_.last_benchmark.gpus;
        ApplyGpuSelection(store_.config().rendering.selected_gpus, &vm_.gpus);
    }
    MergeReportParticipation(vm_);
    MarkSelectedReport(&vm_.report_history, path);
    if (vm_.last_benchmark.legacy_report) {
        vm_.SetStatus("Loaded " + file_name + ". This is a legacy report; suite-level validation cannot be "
                                             "verified.",
                      true);
    } else if (!vm_.last_benchmark.all_valid) {
        vm_.SetStatus("Loaded " + file_name + " with validation failures. Review it before using the results.",
                      true);
    } else {
        vm_.SetStatus("Loaded " + file_name + ".");
    }
    vm_.AddActivity(LocalTimeString() + "  loaded report " + file_name +
                    (vm_.last_benchmark.legacy_report ? " (legacy; unverified)" : ""));
    Invalidate();
    return true;
}

void App::LoadLatestReport() {
    RefreshReportHistory();
    if (vm_.report_history.empty()) {
        log::Write(log::Level::Info, "launcher", "no benchmark reports found");
        return;
    }
    LoadReport(vm_.report_history.front().path);
}

void App::LoadLatestHostBridge() {
    const auto candidates = paths::FindReportsByPrefix(
        paths::BenchmarkDir(), reports::Prefix(reports::Kind::HostBridge));
    for (const auto& candidate : candidates) {
        const auto text = platform::ReadTextFile(candidate);
        if (!text) {
            log::Write(log::Level::Warn, "launcher", "host bridge report is unreadable: " + candidate.string());
            continue;
        }
        HostBridgeView view;
        std::string error;
        if (!ParseHostBridgeReport(*text, &view, &error)) {
            log::Write(log::Level::Warn, "launcher",
                       "skipping unreadable host bridge report " + candidate.filename().string() + ": " + error);
            continue;
        }
        view.json_path = candidate.string();
        vm_.last_host_bridge = std::move(view);
        vm_.AddActivity(LocalTimeString() + "  loaded host bridge report " + candidate.filename().string());
        return;
    }
}

void App::LoadLatestHostMemoryBridge() {
    const auto candidates = paths::FindReportsByPrefix(
        paths::BenchmarkDir(), reports::Prefix(reports::Kind::HostMemoryBridge));
    for (const auto& candidate : candidates) {
        const auto text = platform::ReadTextFile(candidate);
        if (!text) {
            log::Write(log::Level::Warn, "launcher",
                       "shared-host-memory report is unreadable: " + candidate.string());
            continue;
        }
        HostMemoryBridgeView view;
        std::string error;
        if (!ParseHostMemoryBridgeReport(*text, &view, &error)) {
            log::Write(log::Level::Warn, "launcher",
                       "skipping unreadable shared-host-memory report " + candidate.filename().string() + ": " +
                           error);
            continue;
        }
        view.json_path = candidate.string();
        vm_.last_host_memory_bridge = std::move(view);
        vm_.AddActivity(LocalTimeString() + "  loaded shared-memory bridge report " +
                        candidate.filename().string());
        return;
    }
}

void App::RefreshLibrary() {
    vm_.library = BuildLibraryView(store_);
}

void App::StartAddonRun(const std::string& addon_id) {
    if (addon_run_future_.valid()) {
        vm_.SetStatus("An isolated addon run is already in progress.", true);
        return;
    }
    const AddonView* target = nullptr;
    for (const auto& addon : vm_.addons) {
        if (addon.id == addon_id) {
            target = &addon;
            break;
        }
    }
    if (target == nullptr || !target->valid) {
        vm_.SetStatus("Addon is not installed or its manifest is invalid.", true);
        return;
    }
    if (target->entry_point.empty()) {
        vm_.SetStatus("Addon has no native entry point.", true);
        return;
    }
    bool all_granted = true;
    for (const auto& permission : target->permissions) {
        if (!permission.granted) all_granted = false;
    }
    if (!all_granted) {
        vm_.SetStatus("Grant every requested permission before running this addon.", true);
        return;
    }
    const auto host = paths::AddonHostExecutable();
    if (!platform::FileExists(host)) {
        vm_.SetStatus("vultra_addon_host.exe is missing next to the launcher.", true);
        return;
    }

    std::vector<std::wstring> arguments;
    arguments.push_back(L"--manifest");
    arguments.push_back(
        (std::filesystem::path(target->directory) / "addon.json").wstring());
    for (const auto& permission : target->permissions) {
        arguments.push_back(L"--grant");
        arguments.push_back(platform::WideFromUtf8(permission.id));
    }
    arguments.push_back(L"--request");
    arguments.push_back(L"{}");

    addon_run_id_ = target->id;
    addon_run_name_ = target->name;
    vm_.addon_running = true;
    vm_.addon_run_label = "Running " + target->name + " in vultra_addon_host.exe";
    vm_.SetStatus("Running " + target->name +
                  " out-of-process with a 10 s job-object timeout...");
    vm_.AddActivity(LocalTimeString() + "  isolated addon start: " + target->name);
    try {
        const auto directory = std::filesystem::path(target->directory);
        addon_run_future_ = std::async(
            std::launch::async,
            [host, arguments, directory]() {
                return platform::RunProcess(host, arguments, 10000, directory);
            });
    } catch (const std::exception& error) {
        vm_.addon_running = false;
        vm_.SetStatus(std::string("Could not start the addon host: ") + error.what(), true);
        vm_.AddActivity(LocalTimeString() + "  isolated addon start failed");
        Invalidate();
        return;
    }
    Invalidate();
}

void App::PollAddonRun() {
    if (!addon_run_future_.valid()) return;
    if (addon_run_future_.wait_for(std::chrono::milliseconds(0)) !=
        std::future_status::ready) {
        return;
    }
    const platform::ProcessResult result = addon_run_future_.get();
    vm_.addon_running = false;

    AddonRunView view;
    view.available = true;
    view.addon_id = addon_run_id_;
    view.addon_name = addon_run_name_;
    view.timed_out = result.timed_out;
    view.kill_on_close = result.kill_on_close;
    view.exit_code = result.exit_code;
    view.duration_ms = result.duration_ms;
    view.passed = false;
    view.loaded = false;

    std::string parse_error;
    const auto parsed = vultra::json::Parse(result.stdout_text, &parse_error);
    if (parsed && parsed->IsObject()) {
        if (const auto* value = parsed->Find("passed")) view.passed = value->AsBool(false);
        if (const auto* value = parsed->Find("loaded")) view.loaded = value->AsBool(false);
        if (const auto* value = parsed->Find("error")) view.error = value->AsString();
        if (const auto* response = parsed->Find("response")) {
            view.response_json = vultra::json::Serialize(*response, true);
        } else {
            view.response_json = "null";
        }
    } else {
        view.response_json = result.stdout_text;
        view.error = "host output is not JSON: " + parse_error;
    }
    if (result.timed_out) {
        view.passed = false;
        view.error = "isolated host exceeded 10 s and was terminated";
    } else if (!result.launched && view.error.empty()) {
        view.error = "isolated host could not be launched";
    } else if (!view.error.empty() && view.passed) {
        view.passed = false;
    }
    if (!view.passed && view.error.empty() && !result.stderr_text.empty()) {
        view.error = "host stderr: " + result.stderr_text;
    }

    vm_.addon_run = std::move(view);
    if (vm_.addon_run.timed_out) {
        vm_.SetStatus(vm_.addon_run.addon_name +
                          " was terminated after the isolated-host timeout.",
                      true);
        vm_.AddActivity(LocalTimeString() + "  isolated addon timeout: " +
                        vm_.addon_run.addon_name);
    } else if (vm_.addon_run.passed) {
        vm_.SetStatus(vm_.addon_run.addon_name + " ran in the isolated host and passed.");
        vm_.AddActivity(LocalTimeString() + "  isolated addon passed: " +
                        vm_.addon_run.addon_name);
    } else {
        vm_.SetStatus(vm_.addon_run.addon_name + " isolated run failed: " +
                          (vm_.addon_run.error.empty() ? "unknown error" : vm_.addon_run.error),
                      true);
        vm_.AddActivity(LocalTimeString() + "  isolated addon failed: " +
                        vm_.addon_run.addon_name);
    }
    addon_run_id_.clear();
    addon_run_name_.clear();
    Invalidate();
}

void App::RefreshAddons() {
    vultra::addon::LoadOptions options;
    options.host_version = std::string(vultra::VersionString());
    options.enforce_permissions = false;
    const auto entries =
        vultra::addon::ScanAddonDirectory(paths::AddonsDir(), options);
    vm_.addons = BuildAddonViews(entries, store_.config().addon_permissions);
    const bool host_available = platform::FileExists(paths::AddonHostExecutable());
    size_t valid = 0;
    for (auto& addon : vm_.addons) {
        if (addon.valid) ++valid;
        addon.host_available = host_available;
        addon.runnable = addon.runnable && host_available;
    }
    vm_.addons_note = std::to_string(valid) + " valid / " +
                      std::to_string(vm_.addons.size() - valid) +
                      " invalid manifest(s) in " + paths::AddonsDir().string() +
                      ". Metadata only; no native code is loaded.";
}

void App::ToggleAddonPermission(const std::string& action_text) {
    std::string addon_id;
    std::string permission_id;
    if (!ParseAddonPermissionAction(action_text, &addon_id, &permission_id)) {
        vm_.SetStatus("Invalid addon permission action.", true);
        return;
    }
    const AddonView* target = nullptr;
    for (const auto& addon : vm_.addons) {
        if (addon.id == addon_id && addon.valid) {
            target = &addon;
            break;
        }
    }
    if (target == nullptr) {
        vm_.SetStatus("Addon is not installed or its manifest is invalid.", true);
        return;
    }
    const auto requested = std::find_if(
        target->permissions.begin(), target->permissions.end(),
        [&](const AddonPermissionView& permission) {
            return permission.id == permission_id;
        });
    if (requested == target->permissions.end()) {
        vm_.SetStatus("The addon does not request " + permission_id + ".", true);
        return;
    }

    const bool granted = IsAddonPermissionGranted(
        store_.config().addon_permissions, addon_id, permission_id);
    const auto previous = store_.config().addon_permissions;
    if (!SetAddonPermission(&store_.config().addon_permissions, addon_id, permission_id,
                            !granted)) {
        vm_.SetStatus("Addon permission was already in the requested state.");
        return;
    }
    std::string error;
    if (!store_.Save(&error)) {
        store_.config().addon_permissions = previous;
        vm_.SetStatus("Could not save addon permission: " + error, true);
        return;
    }
    RefreshAddons();
    vm_.SetStatus(std::string(granted ? "Revoked " : "Granted ") + permission_id +
                  " for " + addon_id + ". No addon code was executed.");
    vm_.AddActivity(LocalTimeString() + "  addon permission " +
                    (granted ? "revoked: " : "granted: ") + addon_id + " / " +
                    permission_id);
    Invalidate();
}

void App::AddGame() {
    Microsoft::WRL::ComPtr<IFileOpenDialog> dialog;
    HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog));
    if (FAILED(hr)) {
        vm_.SetStatus("The file picker could not be created.", true);
        return;
    }
    const COMDLG_FILTERSPEC filters[] = {{L"Game executables", L"*.exe"}, {L"All files", L"*.*"}};
    dialog->SetFileTypes(static_cast<UINT>(std::size(filters)), filters);
    dialog->SetTitle(L"Add a game executable to Vultra");
    if (dialog->Show(window_) != S_OK) return;
    Microsoft::WRL::ComPtr<IShellItem> item;
    if (FAILED(dialog->GetResult(&item))) return;
    PWSTR raw_path = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &raw_path)) || !raw_path) return;
    const std::filesystem::path executable(raw_path);
    CoTaskMemFree(raw_path);

    std::string name;
    std::string error;
    if (!AddProfileFromExecutable(store_, executable, &name, &error)) {
        vm_.SetStatus(error, true);
        vm_.AddActivity(LocalTimeString() + "  could not add game: " + error);
        return;
    }
    RefreshLibrary();
    vm_.SetStatus("Added '" + name + "' to the library. It will launch unmodified.");
    vm_.AddActivity(LocalTimeString() + "  profile added: " + name);
    Invalidate();
}

void App::ScanSteamLibrary() {
    const auto discovery = DiscoverSteamLibraryFromRegistry();
    if (!discovery.steam_found) {
        vm_.SetStatus(discovery.warnings.empty()
                          ? "Steam was not found; no library was imported."
                          : discovery.warnings.front(),
                      true);
        Invalidate();
        return;
    }
    const auto summary = ImportDiscoveredGames(store_, discovery);
    RefreshLibrary();
    std::string status =
        "Steam: " + std::to_string(discovery.games.size()) +
        " installed game(s) discovered; " + std::to_string(summary.imported) +
        " imported, " + std::to_string(summary.skipped) + " already present";
    if (!discovery.warnings.empty()) {
        status += "; " + std::to_string(discovery.warnings.size()) +
                  " warning(s)";
    }
    status += ".";
    if (!summary.errors.empty()) {
        status += " " + summary.errors.front();
        vm_.SetStatus(status, true);
    } else if (discovery.games.empty()) {
        status = "Steam was found, but no installed game with a launchable "
                 "executable was discovered.";
        if (!discovery.warnings.empty()) {
            status += " " + discovery.warnings.front();
        }
        vm_.SetStatus(status, true);
    } else {
        vm_.SetStatus(status);
    }
    vm_.AddActivity(LocalTimeString() + "  Steam scan: " +
                    std::to_string(summary.imported) + " imported");
    Invalidate();
}

void App::RemoveProfile(const std::string& id) {
    std::string error;
    if (!store_.DeleteProfile(id, &error)) {
        vm_.SetStatus(error, true);
        return;
    }
    RefreshLibrary();
    vm_.SetStatus("Profile removed. No game files were touched.");
    vm_.AddActivity(LocalTimeString() + "  profile removed: " + id);
    Invalidate();
}

void App::LaunchGame(const std::string& id) {
    const config::GameProfile* profile = store_.FindProfile(id);
    if (!profile) {
        vm_.SetStatus("That profile no longer exists.", true);
        return;
    }
    uint32_t pid = 0;
    std::string error;
    if (!LaunchProfile(*profile, &pid, &error)) {
        vm_.SetStatus(error, true);
        vm_.AddActivity(LocalTimeString() + "  launch failed: " + error);
        return;
    }
    vm_.SetStatus("Launched " + profile->name + " (PID " + std::to_string(pid) +
                  ") unmodified. Runtime injection is not implemented in this build.");
    vm_.AddActivity(LocalTimeString() + "  launched " + profile->name + " (pid " + std::to_string(pid) + ")");
    Invalidate();
}

void App::SaveSettings() {
    auto& rendering = store_.config().rendering;
    const bool has_live_usability =
        std::any_of(vm_.gpus.begin(), vm_.gpus.end(),
                    [](const GpuView& gpu) { return gpu.usable_known; });
    const auto usable = UsableGpuIndices(vm_.gpus);
    const auto selected = SelectedGpuIndices(vm_.gpus);
    const bool selection_updated = PersistGpuSelection(vm_.gpus, &rendering.selected_gpus);
    rendering.multi_gpu = vm_.multi_gpu_enabled;
    rendering.vsync = vm_.vsync;
    rendering.mode = vm_.rendering_mode;
    store_.config().benchmark.validation = vm_.validation;
    store_.config().overlay_enabled = vm_.overlay_enabled;
    std::string error;
    if (!store_.Save(&error)) {
        vm_.SetStatus("Could not save settings: " + error, true);
        return;
    }
    std::string selection_note;
    if (selection_updated) {
        selection_note = " " + std::to_string(selected.size()) + " GPU(s) selected.";
    } else if (has_live_usability && !usable.empty()) {
        selection_note = " GPU selection unchanged; select at least one GPU.";
    }
    vm_.SetStatus("Settings saved to " + store_.path().string() + selection_note);
    vm_.AddActivity(LocalTimeString() + "  settings saved");
    Invalidate();
}

bool App::SaveGpuSelection(std::string* error, bool* persisted) {
    if (persisted != nullptr) *persisted = false;
    // Legacy report fallbacks and an empty usable set must not rewrite the
    // persisted selection. The caller still saves the rest of the settings.
    if (!PersistGpuSelection(vm_.gpus, &store_.config().rendering.selected_gpus)) {
        return true;
    }
    if (persisted != nullptr) *persisted = true;
    return store_.Save(error);
}

void App::OpenFolder(const std::filesystem::path& path) {
    std::error_code ec;
    std::filesystem::create_directories(path, ec);
    const HINSTANCE result = ShellExecuteW(window_, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(result) <= 32) {
        vm_.SetStatus("Windows could not open " + path.string(), true);
        return;
    }
    vm_.SetStatus("Opened " + path.string());
    Invalidate();
}

void App::ApplyConfig() {
    const auto& config = store_.config();
    vm_.multi_gpu_enabled = config.rendering.multi_gpu;
    vm_.validation = config.benchmark.validation;
    vm_.vsync = config.rendering.vsync;
    vm_.overlay_enabled = config.overlay_enabled;
    vm_.rendering_mode = config.rendering.mode;
    if (std::any_of(vm_.gpus.begin(), vm_.gpus.end(),
                    [](const GpuView& gpu) { return gpu.usable_known; })) {
        ApplyGpuSelection(config.rendering.selected_gpus, &vm_.gpus);
    }
    vm_.data_directory = paths::DataDir().string();
    vm_.config_path = store_.path().string();
    vm_.benchmark_note = "Full suite uses config.json: " + std::to_string(config.benchmark.width) + "x" +
                         std::to_string(config.benchmark.height) + ", " +
                         std::to_string(config.benchmark.iterations) + " iterations, " +
                         std::to_string(config.benchmark.compute_passes) + " compute / " +
                         std::to_string(config.benchmark.render_passes) + " render passes, " +
                         std::to_string(config.benchmark.render_layers) + " layers.";
    vm_.version = std::string(VersionString());
    vm_.build_info = BuildInfoSummary();
}

void App::UpdateDpi() {
    if (!window_) return;
    dpi_ = WindowDpi(window_);
    ui_.SetDpi(static_cast<float>(dpi_));
}

void App::Invalidate() {
    if (window_) InvalidateRect(window_, nullptr, FALSE);
}

} // namespace vultra::launcher
