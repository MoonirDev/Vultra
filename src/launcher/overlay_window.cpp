#include "launcher/overlay_window.hpp"

#include "vultra/core/platform.hpp"

#include <algorithm>
#include <cstdio>
#include <string>

namespace vultra::launcher {
namespace {

constexpr wchar_t kOverlayClass[] = L"VultraPerformanceOverlay";
constexpr int kOverlayWidth = 460;
constexpr int kOverlayHeight = 392;

constexpr COLORREF kBackground = RGB(10, 12, 16);
constexpr COLORREF kPanel = RGB(16, 19, 26);
constexpr COLORREF kBorder = RGB(45, 52, 67);
constexpr COLORREF kText = RGB(232, 235, 242);
constexpr COLORREF kMuted = RGB(157, 165, 181);
constexpr COLORREF kDim = RGB(105, 113, 130);
constexpr COLORREF kAccent = RGB(147, 133, 255);
constexpr COLORREF kGreen = RGB(61, 220, 151);
constexpr COLORREF kAmber = RGB(240, 185, 80);
constexpr COLORREF kRed = RGB(235, 96, 96);

std::wstring Wide(const std::string& text) {
    return platform::WideFromUtf8(text);
}

} // namespace

bool OverlayWindow::Create(HINSTANCE instance, HWND owner, std::string* error) {
    if (hwnd_ != nullptr) return true;
    instance_ = instance;

    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.style = CS_HREDRAW | CS_VREDRAW;
    window_class.lpfnWndProc = &OverlayWindow::WindowProc;
    window_class.hInstance = instance;
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    window_class.hbrBackground = nullptr;
    window_class.lpszClassName = kOverlayClass;
    if (RegisterClassExW(&window_class) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        if (error) *error = "could not register the overlay window class";
        return false;
    }

    title_font_ = CreateFontW(-18, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                              OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                              DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    body_font_ = CreateFontW(-14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                             DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    small_font_ = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                              OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                              DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    mono_font_ = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                             FIXED_PITCH | FF_MODERN, L"Consolas");

    RECT work{0, 0, 1280, 720};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const int x = std::max(8, static_cast<int>(work.right) - kOverlayWidth - 18);
    const int y = static_cast<int>(work.top) + 18;
    hwnd_ = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED,
                            kOverlayClass, L"Vultra performance overlay", WS_POPUP, x, y,
                            kOverlayWidth, kOverlayHeight, owner, nullptr, instance, this);
    if (hwnd_ == nullptr) {
        if (error) *error = "could not create the overlay window";
        Destroy();
        return false;
    }
    SetLayeredWindowAttributes(hwnd_, 0, 238, LWA_ALPHA);
    return true;
}

void OverlayWindow::Destroy() {
    if (hwnd_ != nullptr) {
        HWND window = hwnd_;
        hwnd_ = nullptr;
        DestroyWindow(window);
    }
    visible_ = false;
    if (title_font_) DeleteObject(title_font_);
    if (body_font_) DeleteObject(body_font_);
    if (small_font_) DeleteObject(small_font_);
    if (mono_font_) DeleteObject(mono_font_);
    title_font_ = body_font_ = small_font_ = mono_font_ = nullptr;
}

void OverlayWindow::Show() {
    if (hwnd_ == nullptr) return;
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    visible_ = true;
}

void OverlayWindow::Hide() {
    if (hwnd_ != nullptr) ShowWindow(hwnd_, SW_HIDE);
    visible_ = false;
}

bool OverlayWindow::visible() const { return visible_; }

void OverlayWindow::Update(const OverlayMetrics& metrics) {
    metrics_ = metrics;
    if (hwnd_ != nullptr && visible_) InvalidateRect(hwnd_, nullptr, FALSE);
}

LRESULT CALLBACK OverlayWindow::WindowProc(HWND window, UINT message, WPARAM wparam,
                                           LPARAM lparam) {
    OverlayWindow* overlay =
        reinterpret_cast<OverlayWindow*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
        overlay = static_cast<OverlayWindow*>(create->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(overlay));
        if (overlay != nullptr) overlay->hwnd_ = window;
    }
    if (overlay != nullptr) return overlay->HandleMessage(window, message, wparam, lparam);
    return DefWindowProcW(window, message, wparam, lparam);
}

LRESULT OverlayWindow::HandleMessage(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
    case WM_ERASEBKGND:
        return 1;
    case WM_NCHITTEST:
        return HTCAPTION;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        RECT client{};
        GetClientRect(window, &client);
        Paint(dc, client);
        EndPaint(window, &paint);
        return 0;
    }
    case WM_DESTROY:
        hwnd_ = nullptr;
        visible_ = false;
        return 0;
    default:
        return DefWindowProcW(window, message, wparam, lparam);
    }
}

void OverlayWindow::Paint(HDC dc, const RECT& client) {
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    if (width <= 0 || height <= 0) return;

    HDC memory = CreateCompatibleDC(dc);
    HBITMAP bitmap = CreateCompatibleBitmap(dc, width, height);
    if (memory == nullptr || bitmap == nullptr) {
        if (bitmap) DeleteObject(bitmap);
        if (memory) DeleteDC(memory);
        return;
    }
    const HGDIOBJ old_bitmap = SelectObject(memory, bitmap);
    RECT full{0, 0, width, height};
    HBRUSH background = CreateSolidBrush(kBackground);
    FillRect(memory, &full, background);
    DeleteObject(background);

    SetBkMode(memory, TRANSPARENT);
    const auto draw = [&](const std::string& text, RECT rect, HFONT font, COLORREF color,
                          UINT flags = DT_LEFT) {
        if (text.empty()) return;
        SelectObject(memory, font);
        SetTextColor(memory, color);
        const std::wstring wide = Wide(text);
        if ((flags & DT_WORDBREAK) == 0) flags |= DT_SINGLELINE;
        DrawTextW(memory, wide.c_str(), static_cast<int>(wide.size()), &rect,
                  flags | DT_NOPREFIX);
    };

    draw("VULTRA OVERLAY", RECT{14, 8, 250, 30}, title_font_, kAccent);
    draw("separate topmost window - no game injection", RECT{14, 30, 320, 48}, small_font_,
         kDim);
    if (!metrics_.report_timestamp.empty()) {
        draw(metrics_.report_timestamp, RECT{width - 244, 14, width - 14, 32}, small_font_,
             kMuted, DT_RIGHT);
    }

    if (metrics_.report_available) {
        char line[256] = {};
        std::snprintf(line, sizeof(line), "%.1f FPS", metrics_.frames.fps);
        draw(line, RECT{14, 44, 210, 74}, title_font_, kText);
        std::snprintf(line, sizeof(line), "%.2f ms avg", metrics_.frames.average_ms);
        draw(line, RECT{216, 48, 400, 68}, body_font_, kMuted);
        std::snprintf(line, sizeof(line), "1%% low %.2f ms   0.1%% low %.2f ms   n=%zu",
                      metrics_.frames.low_1pct_ms, metrics_.frames.low_0_1pct_ms,
                      metrics_.frames.sample_count);
        draw(line, RECT{14, 74, width - 14, 92}, small_font_, kMuted);

        draw("iteration wall time (measured benchmark samples)", RECT{14, 98, width - 14, 114},
             small_font_, kDim);
        const int graph_top = 118;
        const int graph_bottom = 154;
        const int graph_left = 14;
        const int graph_width = width - 28;
        HPEN grid_pen = CreatePen(PS_SOLID, 1, kBorder);
        HGDIOBJ old_pen = SelectObject(memory, grid_pen);
        MoveToEx(memory, graph_left, graph_bottom, nullptr);
        LineTo(memory, graph_left + graph_width, graph_bottom);
        SelectObject(memory, old_pen);
        DeleteObject(grid_pen);
        if (!metrics_.frames.samples.empty()) {
            const double maximum =
                *std::max_element(metrics_.frames.samples.begin(), metrics_.frames.samples.end());
            const size_t count = metrics_.frames.samples.size();
            const int bar_slot = std::max(3, std::min(12, graph_width / static_cast<int>(count)));
            HBRUSH bar_brush = CreateSolidBrush(kAccent);
            for (size_t i = 0; i < count; ++i) {
                const int bar_left = graph_left + static_cast<int>(i) * bar_slot;
                if (bar_left >= graph_left + graph_width) break;
                const double ratio = maximum > 0.0 ? metrics_.frames.samples[i] / maximum : 0.0;
                const int bar_height =
                    std::max(1, static_cast<int>(ratio * (graph_bottom - graph_top)));
                RECT bar{bar_left, graph_bottom - bar_height,
                         std::min(graph_left + graph_width, bar_left + bar_slot - 1), graph_bottom};
                FillRect(memory, &bar, bar_brush);
            }
            DeleteObject(bar_brush);
        } else {
            draw("no iteration samples in this report", RECT{graph_left, graph_top, width - 14,
                                                             graph_bottom}, small_font_, kDim);
        }

        int y = 164;
        draw("GPUs (benchmark busy, VRAM total, workload weight)", RECT{14, y, width - 14,
                                                                       y + 16},
             small_font_, kDim);
        y += 20;
        if (metrics_.gpus.empty()) {
            draw("no participating GPU metadata", RECT{14, y, width - 14, y + 18}, body_font_,
                 kMuted);
            y += 22;
        } else {
            for (const auto& gpu : metrics_.gpus) {
                if (y + 20 > 250) break;
                const std::string name =
                    "GPU " + std::to_string(gpu.index) + "  " + gpu.name;
                draw(name, RECT{14, y, 270, y + 19}, body_font_, kText,
                     DT_LEFT | DT_END_ELLIPSIS);
                const std::string busy =
                    gpu.busy_available ? FormatOverlayPercent(gpu.busy_percent) : "busy n/a";
                const std::string vram_text = FormatOverlayBytes(gpu.memory_bytes);
                char detail[160] = {};
                std::snprintf(detail, sizeof(detail), "%s   VRAM %s   weight %.0f%%",
                              busy.c_str(), vram_text.c_str(), gpu.weight * 100.0);
                draw(detail, RECT{278, y + 1, width - 14, y + 19}, small_font_, kMuted,
                     DT_RIGHT);
                y += 21;
            }
        }

        char line2[256] = {};
        std::snprintf(line2, sizeof(line2), "GPU %.2f ms   transfer %.2f ms   compose %.2f ms",
                      metrics_.gpu_ms, metrics_.transfer_ms, metrics_.compose_ms);
        draw(line2, RECT{14, 258, width - 14, 276}, mono_font_, kMuted);
        std::snprintf(line2, sizeof(line2), "%s - %s - %s - speedup %.2fx",
                      metrics_.result_kind.c_str(), metrics_.mode.c_str(),
                      metrics_.validated ? "validated" : "unvalidated", metrics_.speedup);
        draw(line2, RECT{14, 278, width - 14, 296}, small_font_,
             metrics_.validated ? kGreen : kAmber);
        std::snprintf(line2, sizeof(line2), "mismatches %llu   %s",
                      static_cast<unsigned long long>(metrics_.mismatched_pixels),
                      metrics_.report_legacy ? "legacy report" : "current report");
        draw(line2, RECT{14, 296, width - 14, 312}, small_font_,
             metrics_.mismatched_pixels == 0 ? kMuted : kRed);
    } else {
        draw("No benchmark report loaded", RECT{14, 52, width - 14, 78}, title_font_, kMuted);
        draw("Run a benchmark in Vultra; this overlay reads the report and never injects into a game.",
             RECT{14, 82, width - 14, 122}, body_font_, kDim, DT_LEFT | DT_WORDBREAK);
    }

    char system[256] = {};
    const std::string cpu =
        metrics_.system.cpu_valid ? FormatOverlayPercent(metrics_.system.cpu_percent) : "n/a";
    std::string ram_text = "n/a";
    if (metrics_.system.memory_valid) {
        const uint64_t used = metrics_.system.system_total_bytes -
                              std::min(metrics_.system.system_total_bytes,
                                       metrics_.system.system_available_bytes);
        ram_text = FormatOverlayBytes(used) + " / " +
                   FormatOverlayBytes(metrics_.system.system_total_bytes);
    }
    std::snprintf(system, sizeof(system), "CPU %s   RAM %s", cpu.c_str(), ram_text.c_str());
    draw(system, RECT{14, 320, width - 14, 340}, body_font_, kText);
    draw("temp/power n/a (no vendor telemetry) - live game FPS is not captured",
         RECT{14, 342, width - 14, 358}, small_font_, kDim);
    draw("toggle in Vultra Settings - drag to move", RECT{14, 358, width - 14, 374},
         small_font_, kDim);

    HPEN border_pen = CreatePen(PS_SOLID, 1, kBorder);
    HGDIOBJ old = SelectObject(memory, border_pen);
    HGDIOBJ old_brush = SelectObject(memory, GetStockObject(NULL_BRUSH));
    Rectangle(memory, 0, 0, width, height);
    SelectObject(memory, old_brush);
    SelectObject(memory, old);
    DeleteObject(border_pen);

    BitBlt(dc, 0, 0, width, height, memory, 0, 0, SRCCOPY);
    SelectObject(memory, old_bitmap);
    DeleteObject(bitmap);
    DeleteDC(memory);
}

} // namespace vultra::launcher
