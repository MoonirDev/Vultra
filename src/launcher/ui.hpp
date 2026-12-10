#pragma once

#include "launcher/model.hpp"

#include <d2d1.h>
#include <dwrite.h>
#include <windows.h>
#include <wrl/client.h>

#include <string>
#include <vector>

namespace vultra::launcher {

struct UiAction {
    enum class Kind {
        None,
        Navigate,
        RefreshGpus,
        RunQuickBenchmark,
        RunFullBenchmark,
        RunHostBridge,
        RunHostMemoryBridge,
        OpenReports,
        SelectReport,
        RefreshReports,
        AddGame,
        ScanSteamLibrary,
        RefreshAddons,
        ToggleAddonPermission,
        OpenAddonsFolder,
        RunAddon,
        RemoveProfile,
        LaunchProfile,
        SaveSettings,
        ToggleMultiGpu,
        ToggleGpuSelection,
        SelectAllGpus,
        SelectDiscreteGpus,
        ToggleValidation,
        ToggleVsync,
        ToggleOverlay,
        SelectMode,
        OpenDataFolder,
    };
    Kind kind = Kind::None;
    int value = 0;
    std::string text;
};

// Immediate-mode style renderer built on Direct2D/DirectWrite. Layout is
// recalculated every frame and interactive regions are collected for hit
// testing, so the UI stays simple and stateless apart from scroll/DPI.
class Ui {
public:
    bool Initialize(HWND window, std::string* error);
    void Shutdown();

    void SetDpi(float dpi);
    float dpi() const { return dpi_; }
    void Scroll(float wheel_delta);
    void ResetScroll();

    // Renders one frame. mouse_x/mouse_y and client_width/client_height are in
    // physical pixels. Returns the clicked action, if any.
    UiAction Render(const ViewModel& vm, int mouse_x, int mouse_y, bool clicked, int client_width,
                    int client_height);

    // Test hook: returns the most recently rendered hit for an action. Value is
    // ignored when negative; text is ignored when empty. The rectangle is in
    // logical (96-DPI) UI coordinates.
    bool FindHit(UiAction::Kind kind, int value, const std::string& text,
                 D2D1_RECT_F* rect) const;

private:
    struct Hit {
        D2D1_RECT_F rect{};
        UiAction action;
    };

    void EnsureTarget(HWND window, int width, int height);
    void DrawSidebar(const ViewModel& vm, float width, float height);
    void DrawHeader(const ViewModel& vm, float width);
    void DrawStatusBar(const ViewModel& vm, float width, float height);
    void DrawDashboard(const ViewModel& vm, float x, float y, float width);
    void DrawBenchmarkPage(const ViewModel& vm, float x, float y, float width);
    float DrawReportHistory(const ViewModel& vm, float x, float y, float width);
    void DrawLibraryPage(const ViewModel& vm, float x, float y, float width);
    void DrawAddonsPage(const ViewModel& vm, float x, float y, float width);
    void DrawSettingsPage(const ViewModel& vm, float x, float y, float width);
    void DrawAboutPage(const ViewModel& vm, float x, float y, float width);

    float DrawGpuCard(const GpuView& gpu, float x, float y, float width, float height);
    float DrawResultCard(const BenchView& result, float x, float y, float width, bool detailed);
    void DrawToggleRow(const std::string& title, const std::string& description, bool enabled,
                       const UiAction& action, float x, float y, float width);

    void Panel(D2D1_RECT_F rect, bool highlight = false);
    void Button(D2D1_RECT_F rect, const std::string& label, bool primary, bool enabled, UiAction action);
    void Pill(D2D1_RECT_F rect, const std::string& label, D2D1_COLOR_F color);
    void Text(const std::string& utf8, D2D1_RECT_F rect, IDWriteTextFormat* format, D2D1_COLOR_F color,
              DWRITE_TEXT_ALIGNMENT alignment = DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_WORD_WRAPPING wrapping = DWRITE_WORD_WRAPPING_NO_WRAP);
    // Single-line text fitted to the rectangle with a real DirectWrite ellipsis.
    // Used where a fixed character budget cannot match the rendered width.
    void TextFitted(const std::string& utf8, D2D1_RECT_F rect, IDWriteTextFormat* format, D2D1_COLOR_F color);
    void Mono(const std::string& utf8, D2D1_RECT_F rect, D2D1_COLOR_F color,
              DWRITE_TEXT_ALIGNMENT alignment = DWRITE_TEXT_ALIGNMENT_LEADING);
    void Fill(D2D1_RECT_F rect, D2D1_COLOR_F color);
    void FillRounded(D2D1_RECT_F rect, float radius, D2D1_COLOR_F color);
    void StrokeRounded(D2D1_RECT_F rect, float radius, D2D1_COLOR_F color, float width = 1.0f);
    void AddHit(D2D1_RECT_F rect, UiAction action);
    bool Hovered(D2D1_RECT_F rect) const;
    float ContentWidth(float window_width) const;
    void AdvanceContent(float bottom);

    HWND window_ = nullptr;
    Microsoft::WRL::ComPtr<ID2D1Factory> factory_;
    Microsoft::WRL::ComPtr<IDWriteFactory> write_factory_;
    Microsoft::WRL::ComPtr<ID2D1HwndRenderTarget> target_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush_;

    Microsoft::WRL::ComPtr<IDWriteTextFormat> title_format_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> heading_format_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> card_title_format_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> body_format_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> small_format_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> mono_format_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> button_format_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> number_format_;

    std::vector<Hit> hits_;
    float dpi_ = 96.0f;
    float scroll_ = 0.0f;
    float max_scroll_ = 0.0f;
    float content_bottom_ = 0.0f;
    float mouse_x_ = -1.0f;
    float mouse_y_ = -1.0f;
    bool visible_ = false;
    Page last_page_ = Page::Dashboard;
};

} // namespace vultra::launcher
