#pragma once

#include "launcher/benchmark_client.hpp"
#include "launcher/model.hpp"
#include "launcher/overlay_telemetry.hpp"
#include "launcher/overlay_window.hpp"
#include "launcher/ui.hpp"

#include "vultra/core/config.hpp"
#include "vultra/core/platform.hpp"

#include <windows.h>

#include <filesystem>
#include <future>
#include <string>

namespace vultra::launcher {

struct UiSmokeOptions {
    std::filesystem::path report_path;
    size_t select_index = 1;
};

class App {
public:
    static App& Instance();

    int Run(HINSTANCE instance, int show_command, const UiSmokeOptions& smoke = {});

private:
    App() = default;
    App(const App&) = delete;
    App& operator=(const App&) = delete;

    static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam);
    LRESULT HandleMessage(HWND window, UINT message, WPARAM wparam, LPARAM lparam);

    bool OnCreate(HWND window);
    void OnPaint();
    void OnAction(const UiAction& action);
    void OnTimer();
    void DriveUiSmoke();
    bool ClickUiHit(UiAction::Kind kind, int value, const std::string& text);
    void FinishUiSmoke(bool passed, const std::string& error);
    bool EnsureOverlay();
    void RefreshOverlay();

    void RefreshGpus();
    void StartBenchmark(bool quick);
    void StartHostBridge();
    void StartHostMemoryBridge();
    void PollClient();
    void LoadLatestReport();
    bool LoadReport(const std::string& path);
    void RefreshReportHistory();
    void LoadLatestHostBridge();
    void LoadLatestHostMemoryBridge();
    void RefreshLibrary();
    void RefreshAddons();
    void ToggleAddonPermission(const std::string& action_text);
    void StartAddonRun(const std::string& addon_id);
    void PollAddonRun();
    void AddGame();
    void ScanSteamLibrary();
    void RemoveProfile(const std::string& id);
    void LaunchGame(const std::string& id);
    void SaveSettings();
    bool SaveGpuSelection(std::string* error, bool* persisted);
    void OpenFolder(const std::filesystem::path& path);
    void ApplyConfig();
    void UpdateDpi();
    void AppendProcessOutput(const platform::ProcessResult& process);
    void Invalidate();

    HWND window_ = nullptr;
    HINSTANCE instance_ = nullptr;
    Ui ui_;
    OverlayWindow overlay_;
    SystemTelemetrySampler telemetry_;
    config::ConfigStore store_;
    BenchmarkClient client_;
    ViewModel vm_;
    std::filesystem::path bench_executable_;
    POINT mouse_{-1, -1};
    POINT click_point_{-1, -1};
    bool click_pending_ = false;
    bool tracking_mouse_ = false;
    UINT dpi_ = 96;
    bool initialized_ = false;

    enum class SmokeStage { Off, WaitForWindow, ClickBenchmark, ClickReport, Verify, Done };
    std::future<platform::ProcessResult> addon_run_future_;
    std::string addon_run_id_;
    std::string addon_run_name_;

    UiSmokeOptions smoke_;
    SmokeStage smoke_stage_ = SmokeStage::Off;
    int smoke_ticks_ = 0;
    int smoke_attempts_ = 0;
    bool smoke_failed_ = false;
    std::string smoke_initial_latest_path_;
};

} // namespace vultra::launcher
