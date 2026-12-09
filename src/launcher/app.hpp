#pragma once

#include "launcher/benchmark_client.hpp"
#include "launcher/model.hpp"
#include "launcher/ui.hpp"

#include "vultra/core/config.hpp"

#include <windows.h>

#include <filesystem>
#include <string>

namespace vultra::launcher {

class App {
public:
    static App& Instance();

    int Run(HINSTANCE instance, int show_command);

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
    void AddGame();
    void ScanSteamLibrary();
    void RemoveProfile(const std::string& id);
    void LaunchGame(const std::string& id);
    void SaveSettings();
    void OpenFolder(const std::filesystem::path& path);
    void ApplyConfig();
    void UpdateDpi();
    void AppendProcessOutput(const platform::ProcessResult& process);
    void Invalidate();

    HWND window_ = nullptr;
    HINSTANCE instance_ = nullptr;
    Ui ui_;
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
};

} // namespace vultra::launcher
