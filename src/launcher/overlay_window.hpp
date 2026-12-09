#pragma once

#include "launcher/overlay_metrics.hpp"

#include <windows.h>

#include <string>

namespace vultra::launcher {

// A separate topmost tool window. It never injects into a game, hooks a
// swapchain or reads another process; it only renders the last benchmark
// snapshot plus standard Windows CPU/memory counters.
class OverlayWindow {
public:
    bool Create(HINSTANCE instance, HWND owner, std::string* error);
    void Destroy();
    void Show();
    void Hide();
    bool visible() const;
    void Update(const OverlayMetrics& metrics);
    HWND hwnd() const { return hwnd_; }

private:
    static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam);
    LRESULT HandleMessage(HWND window, UINT message, WPARAM wparam, LPARAM lparam);
    void Paint(HDC dc, const RECT& client);

    HWND hwnd_ = nullptr;
    HINSTANCE instance_ = nullptr;
    HFONT title_font_ = nullptr;
    HFONT body_font_ = nullptr;
    HFONT small_font_ = nullptr;
    HFONT mono_font_ = nullptr;
    OverlayMetrics metrics_;
    bool visible_ = false;
};

} // namespace vultra::launcher
