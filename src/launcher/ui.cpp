#include "launcher/ui.hpp"

#include "launcher/addon_view.hpp"
#include "launcher/benchmark_client.hpp"

#include "vultra/core/platform.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <string>

namespace vultra::launcher {
namespace {

constexpr float kSidebarWidth = 224.0f;
constexpr float kHeaderHeight = 78.0f;
constexpr float kContentTop = 102.0f;
constexpr float kContentPad = 32.0f;
constexpr float kStatusHeight = 30.0f;
constexpr float kCardGap = 16.0f;

D2D1_COLOR_F Color(uint32_t rgb, float alpha = 1.0f) {
    return D2D1::ColorF(static_cast<float>((rgb >> 16) & 0xFF) / 255.0f,
                        static_cast<float>((rgb >> 8) & 0xFF) / 255.0f,
                        static_cast<float>(rgb & 0xFF) / 255.0f, alpha);
}

const D2D1_COLOR_F kBackground = Color(0x0E1015);
const D2D1_COLOR_F kSidebar = Color(0x12151D);
const D2D1_COLOR_F kCard = Color(0x191E29);
const D2D1_COLOR_F kCardHover = Color(0x212838);
const D2D1_COLOR_F kBorder = Color(0x2A3142);
const D2D1_COLOR_F kAccent = Color(0x7C6BFF);
const D2D1_COLOR_F kAccentSoft = Color(0x7C6BFF, 0.16f);
const D2D1_COLOR_F kGreen = Color(0x3DDC97);
const D2D1_COLOR_F kGreenSoft = Color(0x3DDC97, 0.14f);
const D2D1_COLOR_F kAmber = Color(0xF2B84B);
const D2D1_COLOR_F kAmberSoft = Color(0xF2B84B, 0.14f);
const D2D1_COLOR_F kRed = Color(0xFF6B6B);
const D2D1_COLOR_F kRedSoft = Color(0xFF6B6B, 0.14f);
const D2D1_COLOR_F kText = Color(0xECEEF5);
const D2D1_COLOR_F kMuted = Color(0x9AA3B7);
const D2D1_COLOR_F kDim = Color(0x6C7488);
const D2D1_COLOR_F kBlack = Color(0x0B0D12);

std::string Fmt(const char* format, ...) {
    char buffer[512];
    va_list args;
    va_start(args, format);
    std::vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    return buffer;
}

std::string Elide(std::string text, size_t maximum) {
    if (text.size() <= maximum) return text;
    if (maximum <= 3) return text.substr(0, maximum);
    size_t cut = maximum - 3;
    // Do not split a UTF-8 multi-byte sequence; WideFromUtf8 would otherwise
    // render a replacement character for truncated paths and names.
    while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80) --cut;
    return text.substr(0, cut) + "...";
}

D2D1_RECT_F Inset(D2D1_RECT_F rect, float dx, float dy) {
    return D2D1::RectF(rect.left + dx, rect.top + dy, rect.right - dx, rect.bottom - dy);
}

bool PointInside(D2D1_RECT_F rect, float x, float y) {
    return x >= rect.left && x <= rect.right && y >= rect.top && y <= rect.bottom;
}

} // namespace

bool Ui::Initialize(HWND window, std::string* error) {
    window_ = window;
    HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory_.ReleaseAndGetAddressOf());
    if (FAILED(hr)) {
        if (error) *error = "Direct2D factory creation failed";
        return false;
    }
    hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                             reinterpret_cast<IUnknown**>(write_factory_.ReleaseAndGetAddressOf()));
    if (FAILED(hr)) {
        if (error) *error = "DirectWrite factory creation failed";
        return false;
    }

    const wchar_t* family = L"Segoe UI";
    const wchar_t* mono_family = L"Consolas";
    struct FormatSpec {
        IDWriteTextFormat** target;
        const wchar_t* family;
        float size;
        DWRITE_FONT_WEIGHT weight;
        DWRITE_TEXT_ALIGNMENT alignment;
        DWRITE_PARAGRAPH_ALIGNMENT paragraph;
    };
    const FormatSpec specs[] = {
        {title_format_.ReleaseAndGetAddressOf(), family, 24.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
         DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR},
        {heading_format_.ReleaseAndGetAddressOf(), family, 17.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
         DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR},
        {card_title_format_.ReleaseAndGetAddressOf(), family, 15.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
         DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR},
        {body_format_.ReleaseAndGetAddressOf(), family, 13.0f, DWRITE_FONT_WEIGHT_NORMAL,
         DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR},
        {small_format_.ReleaseAndGetAddressOf(), family, 11.5f, DWRITE_FONT_WEIGHT_NORMAL,
         DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR},
        {mono_format_.ReleaseAndGetAddressOf(), mono_family, 11.5f, DWRITE_FONT_WEIGHT_NORMAL,
         DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR},
        {button_format_.ReleaseAndGetAddressOf(), family, 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
         DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER},
        {number_format_.ReleaseAndGetAddressOf(), family, 26.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
         DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR},
    };
    for (const auto& spec : specs) {
        hr = write_factory_->CreateTextFormat(spec.family, nullptr, spec.weight, DWRITE_FONT_STYLE_NORMAL,
                                              DWRITE_FONT_STRETCH_NORMAL, spec.size, L"en-us", spec.target);
        if (FAILED(hr)) {
            if (error) *error = "DirectWrite text format creation failed";
            return false;
        }
        (*spec.target)->SetTextAlignment(spec.alignment);
        (*spec.target)->SetParagraphAlignment(spec.paragraph);
    }
    return true;
}

void Ui::Shutdown() {
    brush_.Reset();
    target_.Reset();
    title_format_.Reset();
    heading_format_.Reset();
    card_title_format_.Reset();
    body_format_.Reset();
    small_format_.Reset();
    mono_format_.Reset();
    button_format_.Reset();
    number_format_.Reset();
    write_factory_.Reset();
    factory_.Reset();
}

void Ui::SetDpi(float dpi) {
    if (dpi <= 0.0f) return;
    if (std::fabs(dpi - dpi_) < 0.5f) return;
    dpi_ = dpi;
    target_.Reset();
}

void Ui::Scroll(float wheel_delta) {
    scroll_ -= wheel_delta / static_cast<float>(WHEEL_DELTA) * 96.0f;
    scroll_ = std::clamp(scroll_, 0.0f, max_scroll_);
}

void Ui::ResetScroll() {
    scroll_ = 0.0f;
}

void Ui::EnsureTarget(HWND window, int width, int height) {
    if (width <= 0 || height <= 0) return;
    const auto pixel_size = D2D1::SizeU(static_cast<UINT32>(width), static_cast<UINT32>(height));
    if (target_) {
        const auto current = target_->GetPixelSize();
        float target_dpi_x = 0.0f;
        float target_dpi_y = 0.0f;
        target_->GetDpi(&target_dpi_x, &target_dpi_y);
        if (current.width == pixel_size.width && current.height == pixel_size.height &&
            std::fabs(target_dpi_x - dpi_) < 0.5f) {
            return;
        }
    }
    target_.Reset();
    brush_.Reset();
    const auto size = D2D1::SizeU(pixel_size.width, pixel_size.height);
    if (FAILED(factory_->CreateHwndRenderTarget(D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
                                                                            D2D1::PixelFormat(), dpi_, dpi_),
                                                D2D1::HwndRenderTargetProperties(window, size),
                                                target_.ReleaseAndGetAddressOf()))) {
        return;
    }
    target_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    target_->CreateSolidColorBrush(kText, brush_.ReleaseAndGetAddressOf());
}

void Ui::Fill(D2D1_RECT_F rect, D2D1_COLOR_F color) {
    brush_->SetColor(color);
    target_->FillRectangle(rect, brush_.Get());
}

void Ui::FillRounded(D2D1_RECT_F rect, float radius, D2D1_COLOR_F color) {
    brush_->SetColor(color);
    target_->FillRoundedRectangle(D2D1::RoundedRect(rect, radius, radius), brush_.Get());
}

void Ui::StrokeRounded(D2D1_RECT_F rect, float radius, D2D1_COLOR_F color, float width) {
    brush_->SetColor(color);
    target_->DrawRoundedRectangle(D2D1::RoundedRect(rect, radius, radius), brush_.Get(), width);
}

void Ui::Text(const std::string& utf8, D2D1_RECT_F rect, IDWriteTextFormat* format, D2D1_COLOR_F color,
              DWRITE_TEXT_ALIGNMENT alignment, DWRITE_WORD_WRAPPING wrapping) {
    if (!format || utf8.empty()) return;
    const std::wstring wide = platform::WideFromUtf8(utf8);
    if (wide.empty()) return;
    format->SetTextAlignment(alignment);
    format->SetWordWrapping(wrapping);
    brush_->SetColor(color);
    target_->DrawTextW(wide.c_str(), static_cast<UINT32>(wide.size()), format, rect, brush_.Get(),
                       D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void Ui::TextFitted(const std::string& utf8, D2D1_RECT_F rect, IDWriteTextFormat* format, D2D1_COLOR_F color) {
    if (!format || utf8.empty() || !write_factory_) return;
    const float max_width = std::max(0.0f, rect.right - rect.left);
    const float max_height = std::max(0.0f, rect.bottom - rect.top);
    if (max_width <= 0.0f || max_height <= 0.0f) return;
    const std::wstring wide = platform::WideFromUtf8(utf8);
    if (wide.empty()) return;

    format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (FAILED(write_factory_->CreateTextLayout(wide.c_str(), static_cast<UINT32>(wide.size()), format, max_width,
                                                max_height, layout.GetAddressOf()))) {
        return;
    }
    Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsis;
    if (SUCCEEDED(write_factory_->CreateEllipsisTrimmingSign(format, ellipsis.GetAddressOf())) && ellipsis) {
        const DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        layout->SetTrimming(&trimming, ellipsis.Get());
    }
    brush_->SetColor(color);
    target_->DrawTextLayout(D2D1::Point2F(rect.left, rect.top), layout.Get(), brush_.Get(),
                            D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void Ui::Mono(const std::string& utf8, D2D1_RECT_F rect, D2D1_COLOR_F color, DWRITE_TEXT_ALIGNMENT alignment) {
    Text(utf8, rect, mono_format_.Get(), color, alignment, DWRITE_WORD_WRAPPING_NO_WRAP);
}

void Ui::Panel(D2D1_RECT_F rect, bool highlight) {
    FillRounded(rect, 12.0f, kCard);
    StrokeRounded(rect, 12.0f, highlight ? Color(0x7C6BFF, 0.7f) : kBorder);
}

void Ui::Button(D2D1_RECT_F rect, const std::string& label, bool primary, bool enabled, UiAction action) {
    if (!enabled) {
        FillRounded(rect, 8.0f, Color(0x232936));
        Text(label, rect, button_format_.Get(), kDim, DWRITE_TEXT_ALIGNMENT_CENTER);
        return;
    }
    const bool hover = Hovered(rect);
    if (primary) {
        FillRounded(rect, 8.0f, hover ? Color(0x9385FF) : kAccent);
    } else {
        FillRounded(rect, 8.0f, hover ? kCardHover : Color(0x1E2431));
        StrokeRounded(rect, 8.0f, hover ? Color(0x7C6BFF, 0.8f) : kBorder);
    }
    Text(label, rect, button_format_.Get(), primary ? kBlack : kText, DWRITE_TEXT_ALIGNMENT_CENTER);
    AddHit(rect, std::move(action));
}

void Ui::Pill(D2D1_RECT_F rect, const std::string& label, D2D1_COLOR_F color) {
    D2D1_COLOR_F soft = color;
    soft.a = 0.15f;
    FillRounded(rect, 6.0f, soft);
    D2D1_RECT_F text_rect = D2D1::RectF(rect.left + 8.0f, rect.top + 3.0f, rect.right - 8.0f, rect.bottom - 1.0f);
    Text(label, text_rect, small_format_.Get(), color);
}

void Ui::AddHit(D2D1_RECT_F rect, UiAction action) {
    Hit hit;
    hit.rect = rect;
    hit.action = std::move(action);
    hits_.push_back(std::move(hit));
}

bool Ui::Hovered(D2D1_RECT_F rect) const {
    return PointInside(rect, mouse_x_, mouse_y_);
}

bool Ui::FindHit(UiAction::Kind kind, int value, const std::string& text,
                 D2D1_RECT_F* rect) const {
    for (auto it = hits_.rbegin(); it != hits_.rend(); ++it) {
        if (it->action.kind != kind) continue;
        if (value >= 0 && it->action.value != value) continue;
        if (!text.empty() && it->action.text != text) continue;
        if (rect != nullptr) *rect = it->rect;
        return true;
    }
    return false;
}

float Ui::ContentWidth(float window_width) const {
    return window_width - kSidebarWidth - kContentPad * 2.0f;
}

void Ui::AdvanceContent(float bottom) {
    content_bottom_ = std::max(content_bottom_, bottom);
}

UiAction Ui::Render(const ViewModel& vm, int mouse_x, int mouse_y, bool clicked, int client_width, int client_height) {
    if (!factory_ || !write_factory_ || client_width <= 0 || client_height <= 0) return {};
    const float scale = 96.0f / dpi_;
    const float width = static_cast<float>(client_width) * scale;
    const float height = static_cast<float>(client_height) * scale;
    mouse_x_ = static_cast<float>(mouse_x) * scale;
    mouse_y_ = static_cast<float>(mouse_y) * scale;
    visible_ = client_width > 0 && client_height > 0;

    EnsureTarget(window_, client_width, client_height);
    if (!target_) return {};
    if (!brush_) {
        if (FAILED(target_->CreateSolidColorBrush(kText, brush_.ReleaseAndGetAddressOf()))) return {};
    }

    if (vm.page != last_page_) {
        scroll_ = 0.0f;
        last_page_ = vm.page;
    }

    hits_.clear();
    content_bottom_ = kContentTop;

    target_->BeginDraw();
    target_->SetTransform(D2D1::Matrix3x2F::Identity());
    target_->Clear(kBackground);

    DrawSidebar(vm, width, height);
    DrawHeader(vm, width);

    target_->PushAxisAlignedClip(D2D1::RectF(kSidebarWidth, kHeaderHeight, width, height - kStatusHeight),
                                 D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    const float content_x = kSidebarWidth + kContentPad;
    const float content_width = ContentWidth(width);
    const float content_y = kContentTop - scroll_;
    switch (vm.page) {
    case Page::Dashboard: DrawDashboard(vm, content_x, content_y, content_width); break;
    case Page::Benchmark: DrawBenchmarkPage(vm, content_x, content_y, content_width); break;
    case Page::Library: DrawLibraryPage(vm, content_x, content_y, content_width); break;
    case Page::Addons: DrawAddonsPage(vm, content_x, content_y, content_width); break;
    case Page::Settings: DrawSettingsPage(vm, content_x, content_y, content_width); break;
    case Page::About: DrawAboutPage(vm, content_x, content_y, content_width); break;
    }
    target_->PopAxisAlignedClip();

    const float viewport_bottom = height - kStatusHeight - 8.0f;
    max_scroll_ = std::max(0.0f, content_bottom_ - viewport_bottom);
    scroll_ = std::clamp(scroll_, 0.0f, max_scroll_);

    DrawStatusBar(vm, width, height);

    const HRESULT hr = target_->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        target_.Reset();
        brush_.Reset();
    }

    UiAction action;
    if (clicked) {
        // Controls inside the scrollable content must only receive clicks while
        // the pointer is inside the visible viewport; otherwise a control that
        // is scrolled under the header/status bar could still be activated.
        const D2D1_RECT_F viewport =
            D2D1::RectF(kSidebarWidth, kHeaderHeight, width, height - kStatusHeight);
        for (auto it = hits_.rbegin(); it != hits_.rend(); ++it) {
            const bool in_content = it->rect.left >= kSidebarWidth;
            if (in_content && !PointInside(viewport, mouse_x_, mouse_y_)) continue;
            if (PointInside(it->rect, mouse_x_, mouse_y_)) {
                action = it->action;
                break;
            }
        }
    }
    return action;
}

void Ui::DrawSidebar(const ViewModel& vm, float width, float height) {
    (void)width;
    Fill(D2D1::RectF(0.0f, 0.0f, kSidebarWidth, height), kSidebar);
    Fill(D2D1::RectF(kSidebarWidth - 1.0f, 0.0f, kSidebarWidth, height), kBorder);

    const D2D1_RECT_F logo = D2D1::RectF(24.0f, 24.0f, 58.0f, 58.0f);
    FillRounded(logo, 10.0f, kAccent);
    Text("V", D2D1::RectF(logo.left, logo.top + 1.0f, logo.right, logo.bottom), title_format_.Get(), kBlack,
         DWRITE_TEXT_ALIGNMENT_CENTER);
    Text("VULTRA", D2D1::RectF(70.0f, 26.0f, kSidebarWidth - 16.0f, 50.0f), heading_format_.Get(), kText);
    Text("multi-GPU runtime", D2D1::RectF(70.0f, 48.0f, kSidebarWidth - 16.0f, 66.0f), small_format_.Get(),
         kDim);

    struct NavItem {
        Page page;
        const char* label;
    };
    const NavItem items[] = {
        {Page::Dashboard, "Dashboard"}, {Page::Benchmark, "Benchmark"}, {Page::Library, "Game library"},
        {Page::Addons, "Addons"},       {Page::Settings, "Settings"},   {Page::About, "About"},
    };
    float y = 100.0f;
    for (const auto& item : items) {
        const D2D1_RECT_F rect = D2D1::RectF(16.0f, y, kSidebarWidth - 16.0f, y + 40.0f);
        const bool active = vm.page == item.page;
        if (active) {
            FillRounded(rect, 8.0f, kAccentSoft);
            FillRounded(D2D1::RectF(rect.left, rect.top + 10.0f, rect.left + 3.0f, rect.bottom - 10.0f), 2.0f,
                        kAccent);
        } else if (Hovered(rect)) {
            FillRounded(rect, 8.0f, Color(0xFFFFFF, 0.04f));
        }
        Text(item.label, D2D1::RectF(rect.left + 18.0f, rect.top, rect.right - 10.0f, rect.bottom),
             body_format_.Get(), active ? kText : kMuted);
        AddHit(rect, UiAction{UiAction::Kind::Navigate, static_cast<int>(item.page), {}});
        y += 46.0f;
    }

    const float footer_top = height - 134.0f;
    Fill(D2D1::RectF(24.0f, footer_top, kSidebarWidth - 24.0f, footer_top + 1.0f), kBorder);
    Text("EXPERIMENTAL BUILD", D2D1::RectF(24.0f, footer_top + 14.0f, kSidebarWidth - 16.0f, footer_top + 32.0f),
         small_format_.Get(), kAmber);
    Text("Version " + vm.version, D2D1::RectF(24.0f, footer_top + 38.0f, kSidebarWidth - 16.0f, footer_top + 56.0f),
         small_format_.Get(), kMuted);
    Text("Vulkan 1.2+ / Windows", D2D1::RectF(24.0f, footer_top + 58.0f, kSidebarWidth - 16.0f, footer_top + 76.0f),
         small_format_.Get(), kDim);
    Text("No vendor binaries redistributed", D2D1::RectF(24.0f, footer_top + 82.0f, kSidebarWidth - 16.0f,
                                                        footer_top + 100.0f),
         small_format_.Get(), kDim);
}

void Ui::DrawHeader(const ViewModel& vm, float width) {
    const char* title = "Dashboard";
    const char* subtitle = "Detected Vulkan devices and the latest loaded run.";
    switch (vm.page) {
    case Page::Dashboard:
        title = "System overview";
        subtitle = "Detected Vulkan devices and the latest loaded run.";
        break;
    case Page::Benchmark:
        title = "Benchmark";
        subtitle = "Single-GPU reference versus weighted multi-GPU execution.";
        break;
    case Page::Library:
        title = "Game library";
        subtitle = "Profiles and launch settings. Games run unmodified.";
        break;
    case Page::Addons:
        title = "Addons";
        subtitle = "Validated manifests, explicit grants and out-of-process execution.";
        break;
    case Page::Settings:
        title = "Settings";
        subtitle = "Preferences stored in your Vultra data directory.";
        break;
    case Page::About:
        title = "About Vultra";
        subtitle = "Version, build information and current limitations.";
        break;
    }
    Text(title, D2D1::RectF(kSidebarWidth + kContentPad, 16.0f, width - 340.0f, 46.0f), title_format_.Get(), kText);
    Text(subtitle, D2D1::RectF(kSidebarWidth + kContentPad, 46.0f, width - 340.0f, 66.0f), small_format_.Get(),
         kMuted);

    float pill_right = width - kContentPad;
    if (vm.busy) {
        const D2D1_RECT_F busy_rect = D2D1::RectF(pill_right - 168.0f, 26.0f, pill_right, 52.0f);
        Pill(busy_rect, "RUNNING", kAmber);
        Text(Elide(vm.busy_label.empty() ? "Benchmark process" : vm.busy_label, 28),
             D2D1::RectF(busy_rect.left - 240.0f, busy_rect.top, busy_rect.left - 10.0f, busy_rect.bottom),
             small_format_.Get(), kMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);
    } else {
        const D2D1_RECT_F badge = D2D1::RectF(pill_right - 150.0f, 26.0f, pill_right, 52.0f);
        Pill(badge, "EXPERIMENTAL", kAmber);
        size_t usable = 0;
        size_t selected = 0;
        size_t unknown = 0;
        for (const auto& gpu : vm.gpus) {
            if (!gpu.usable_known) ++unknown;
            else if (gpu.usable) {
                ++usable;
                if (gpu.selected) ++selected;
            }
        }
        std::string gpu_count;
        if (vm.gpus.empty()) {
            gpu_count = "No GPU scan yet";
        } else if (unknown > 0 && usable == 0) {
            gpu_count = std::to_string(unknown) + " GPU(s), usability unknown";
        } else {
            gpu_count = std::to_string(selected) + " of " + std::to_string(usable) + " GPU(s) selected";
            if (unknown > 0) gpu_count += " / " + std::to_string(unknown) + " unknown";
        }
        Text(gpu_count, D2D1::RectF(badge.left - 190.0f, badge.top, badge.left - 10.0f, badge.bottom),
             small_format_.Get(), kMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);
    }
    Fill(D2D1::RectF(kSidebarWidth, kHeaderHeight - 1.0f, width, kHeaderHeight), kBorder);
}

void Ui::DrawStatusBar(const ViewModel& vm, float width, float height) {
    const float top = height - kStatusHeight;
    Fill(D2D1::RectF(kSidebarWidth, top, width, height), Color(0x0B0D12));
    Fill(D2D1::RectF(kSidebarWidth, top, width, top + 1.0f), kBorder);
    const std::string message =
        vm.status_message.empty() ? "Ready. Reports are written under the Vultra data directory." : vm.status_message;
    TextFitted(message, D2D1::RectF(kSidebarWidth + kContentPad, top + 6.0f, width - kContentPad, height - 4.0f),
               small_format_.Get(), vm.status_is_error ? kRed : kMuted);
}

void Ui::DrawDashboard(const ViewModel& vm, float x, float y, float width) {
    Text("Graphics devices", D2D1::RectF(x, y, x + width - 140.0f, y + 24.0f), heading_format_.Get(), kText);
    Button(D2D1::RectF(x + width - 132.0f, y - 2.0f, x + width, y + 28.0f), "Detect again", false, !vm.busy,
           UiAction{UiAction::Kind::RefreshGpus, 0, {}});
    y += 40.0f;

    if (vm.gpus.empty()) {
        Panel(D2D1::RectF(x, y, x + width, y + 96.0f));
        Text(vm.gpu_note.empty() ? "Scanning Vulkan devices..." : vm.gpu_note,
             D2D1::RectF(x + 20.0f, y + 18.0f, x + width - 20.0f, y + 50.0f), body_format_.Get(), kMuted,
             DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_WORD_WRAPPING_WRAP);
        Text("If this persists, check that a Vulkan-capable GPU driver is installed.",
             D2D1::RectF(x + 20.0f, y + 54.0f, x + width - 20.0f, y + 80.0f), small_format_.Get(), kDim,
             DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_WORD_WRAPPING_WRAP);
        y += 112.0f;
    } else {
        const float minimum_card = 320.0f;
        int columns = static_cast<int>((width + kCardGap) / (minimum_card + kCardGap));
        columns = std::clamp(columns, 1, 3);
        const float card_width = (width - kCardGap * static_cast<float>(columns - 1)) / static_cast<float>(columns);
        int column = 0;
        float row_y = y;
        for (const auto& gpu : vm.gpus) {
            const float card_x = x + static_cast<float>(column) * (card_width + kCardGap);
            DrawGpuCard(gpu, card_x, row_y, card_width, 188.0f);
            ++column;
            if (column == columns) {
                column = 0;
                row_y += 204.0f;
            }
        }
        if (column != 0) row_y += 204.0f;
        y = row_y + 8.0f;
    }

    size_t usable = 0;
    size_t unknown = 0;
    for (const auto& gpu : vm.gpus) {
        if (!gpu.usable_known) ++unknown;
        else if (gpu.usable) ++usable;
    }
    const auto usable_indices = UsableGpuIndices(vm.gpus);
    const auto selected_indices = SelectedGpuIndices(vm.gpus);

    if (!vm.gpus.empty()) {
        Panel(D2D1::RectF(x, y, x + width, y + 92.0f));
        Text("GPU selection for Vultra runs", D2D1::RectF(x + 20.0f, y + 12.0f, x + width - 280.0f, y + 32.0f),
             card_title_format_.Get(), kText);
        std::string summary =
            std::to_string(selected_indices.size()) + " of " + std::to_string(usable_indices.size()) +
            " usable GPU(s) selected";
        if (!selected_indices.empty()) {
            summary += "  |  using";
            for (size_t i = 0; i < selected_indices.size() && i < 4; ++i) {
                summary += (i == 0 ? " GPU " : ", GPU ") + std::to_string(selected_indices[i]);
            }
            if (selected_indices.size() > 4) summary += ", +" + std::to_string(selected_indices.size() - 4);
        }
        Text(Elide(summary, 100), D2D1::RectF(x + 20.0f, y + 34.0f, x + width - 20.0f, y + 52.0f),
             small_format_.Get(), kMuted);
        Text("Applies to Vultra benchmark and bridge child processes. Games still launch unmodified; the live "
             "game renderer is not implemented.",
             D2D1::RectF(x + 20.0f, y + 56.0f, x + width - 280.0f, y + 86.0f), small_format_.Get(), kDim,
             DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_WORD_WRAPPING_WRAP);
        Button(D2D1::RectF(x + width - 264.0f, y + 14.0f, x + width - 142.0f, y + 46.0f), "Use all", false,
               !vm.busy && !usable_indices.empty(), UiAction{UiAction::Kind::SelectAllGpus, 0, {}});
        Button(D2D1::RectF(x + width - 130.0f, y + 14.0f, x + width - 20.0f, y + 46.0f), "Discrete only", false,
               !vm.busy && !usable_indices.empty(), UiAction{UiAction::Kind::SelectDiscreteGpus, 0, {}});
        y += 108.0f;
    }

    const bool multi_selected = selected_indices.size() >= 2;
    const bool multi = multi_selected && vm.multi_gpu_enabled;
    const bool no_selection = !usable_indices.empty() && selected_indices.empty();
    std::string path_title;
    std::string path_text;
    if (multi) {
        path_title = "Multi-GPU validation path ready";
        path_text = "Weighted row tiles are rendered on independent logical devices, then read back and composed on "
                    "the CPU to validate the combined frame. This is a benchmark/validation path, not the "
                    "production Vultra Bridge.";
    } else if (multi_selected) {
        path_title = "Multi-GPU disabled in Settings";
        path_text = "Multiple usable GPUs are selected, but multi-GPU is disabled. Vultra will request a validated "
                    "single-GPU reference only; enable multi-GPU in Settings to exercise distributed execution.";
    } else if (no_selection) {
        path_title = "No GPU selected";
        path_text = "The saved selection matched no current usable device, or every device was excluded. Select at "
                    "least one usable GPU above before running a benchmark or bridge.";
    } else if (usable >= 2) {
        path_title = "Single-GPU run selected";
        path_text = "Only one GPU is selected, so Vultra will request a validated single-GPU reference and skip "
                    "distributed execution. Select two or more devices above to exercise the multi-GPU path.";
    } else if (unknown > 0) {
        path_title = "GPU usability unknown";
        path_text = "The loaded report predates the usability fields. Run Detect again to query the live devices; "
                    "the launcher will not infer usability from a legacy selection flag.";
    } else {
        path_title = "Single-GPU execution";
        path_text = "Two or more usable Vulkan devices are required to validate distributed execution. The launcher "
                    "does not fabricate a second device.";
    }
    Panel(D2D1::RectF(x, y, x + width, y + 92.0f), multi);
    FillRounded(D2D1::RectF(x + 20.0f, y + 24.0f, x + 32.0f, y + 36.0f), 6.0f,
                multi ? kGreen
                      : (multi_selected ? kAmber
                                        : (no_selection ? kRed : (unknown > 0 ? kAmber : kMuted))));
    Text(path_title, D2D1::RectF(x + 44.0f, y + 16.0f, x + width - 20.0f, y + 40.0f),
         card_title_format_.Get(), kText);
    Text(path_text, D2D1::RectF(x + 44.0f, y + 42.0f, x + width - 20.0f, y + 82.0f), small_format_.Get(), kMuted,
         DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_WORD_WRAPPING_WRAP);
    y += 108.0f;

    Text("Latest benchmark", D2D1::RectF(x, y, x + width - 500.0f, y + 24.0f), heading_format_.Get(), kText);
    Button(D2D1::RectF(x + width - 486.0f, y - 2.0f, x + width - 350.0f, y + 28.0f), "Run shared", false,
           !vm.busy, UiAction{UiAction::Kind::RunHostMemoryBridge, 0, {}});
    Button(D2D1::RectF(x + width - 336.0f, y - 2.0f, x + width - 220.0f, y + 28.0f), "Run bridge", false,
           !vm.busy, UiAction{UiAction::Kind::RunHostBridge, 0, {}});
    Button(D2D1::RectF(x + width - 206.0f, y - 2.0f, x + width, y + 28.0f), "Run quick benchmark", true, !vm.busy,
           UiAction{UiAction::Kind::RunQuickBenchmark, 0, {}});
    y += 40.0f;

    if (!vm.last_benchmark.available || vm.last_benchmark.results.empty()) {
        Panel(D2D1::RectF(x, y, x + width, y + 96.0f));
        Text("No benchmark report yet",
             D2D1::RectF(x + 20.0f, y + 18.0f, x + width - 20.0f, y + 42.0f), card_title_format_.Get(), kMuted);
        Text("Run the deterministic compute and render suite to compare single-GPU and distributed execution "
             "with checksum validation.",
             D2D1::RectF(x + 20.0f, y + 46.0f, x + width - 20.0f, y + 82.0f), small_format_.Get(), kDim,
             DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_WORD_WRAPPING_WRAP);
        y += 112.0f;
    } else {
        for (const auto& result : vm.last_benchmark.results) {
            y = DrawResultCard(result, x, y, width, false) + kCardGap;
        }
        Text("Report " + Elide(vm.last_benchmark.timestamp, 24) + "   " +
                 Elide(vm.last_benchmark.host, 22) + "   " + Elide(vm.last_benchmark.os, 30),
             D2D1::RectF(x, y - 4.0f, x + width, y + 16.0f), small_format_.Get(), kDim);
        y += 26.0f;
    }

    Text("Recent activity", D2D1::RectF(x, y, x + width, y + 24.0f), heading_format_.Get(), kText);
    y += 32.0f;
    const float activity_height =
        std::max(48.0f, 24.0f + 17.0f * static_cast<float>(vm.activity.size()));
    Panel(D2D1::RectF(x, y, x + width, y + activity_height));
    if (vm.activity.empty()) {
        Text("No activity recorded yet.", D2D1::RectF(x + 20.0f, y + 16.0f, x + width - 20.0f, y + 34.0f),
             small_format_.Get(), kDim);
    } else {
        float line_y = y + 12.0f;
        for (const auto& line : vm.activity) {
            Mono("> " + Elide(line, 118), D2D1::RectF(x + 20.0f, line_y, x + width - 20.0f, line_y + 17.0f),
                 kMuted);
            line_y += 17.0f;
        }
    }
    AdvanceContent(y + activity_height + 16.0f);
}

float Ui::DrawGpuCard(const GpuView& gpu, float x, float y, float width, float height) {
    const D2D1_RECT_F rect = D2D1::RectF(x, y, x + width, y + height);
    Panel(rect);
    Text("GPU " + std::to_string(gpu.index) + (gpu.discrete ? "  /  DISCRETE" : "  /  VULKAN"),
         D2D1::RectF(x + 18.0f, y + 14.0f, x + width - 130.0f, y + 32.0f), small_format_.Get(), kDim);
    const char* state = !gpu.usable_known ? "UNKNOWN" : (gpu.usable ? "USABLE" : "UNAVAILABLE");
    const D2D1_COLOR_F state_color = !gpu.usable_known ? kAmber : (gpu.usable ? kGreen : kRed);
    Pill(D2D1::RectF(x + width - 112.0f, y + 12.0f, x + width - 18.0f, y + 34.0f), state, state_color);

    Text(Elide(gpu.name, 46), D2D1::RectF(x + 18.0f, y + 38.0f, x + width - 18.0f, y + 62.0f),
         card_title_format_.Get(), kText);
    Text(gpu.vendor + "  /  " + FormatBytes(gpu.memory_bytes) + "  /  Vulkan " + gpu.api_version,
         D2D1::RectF(x + 18.0f, y + 64.0f, x + width - 18.0f, y + 82.0f), small_format_.Get(), kMuted);
    Text("Driver " + gpu.driver + "   PCI " + gpu.pci,
         D2D1::RectF(x + 18.0f, y + 86.0f, x + width - 18.0f, y + 104.0f), small_format_.Get(), kDim);
    const std::string short_uuid = gpu.uuid.size() > 8 ? gpu.uuid.substr(0, 8) + "..." : gpu.uuid;
    Text(Elide("UUID " + short_uuid + "   " + gpu.group, 34),
         D2D1::RectF(x + 18.0f, y + 108.0f, x + width - 18.0f, y + 126.0f), small_format_.Get(), kDim);
    std::string capability;
    D2D1_COLOR_F capability_color = kGreen;
    if (!gpu.usable_known) {
        capability = "Usability not recorded in this legacy report";
        capability_color = kAmber;
    } else if (gpu.usable) {
        capability = "Graphics + compute, timestamps";
        if (gpu.participated) capability += " / last run";
    } else {
        capability = "Missing graphics/compute queue or timestamp support";
        capability_color = kRed;
    }
    Text(Elide(capability, 60), D2D1::RectF(x + 18.0f, y + 130.0f, x + width - 18.0f, y + 146.0f),
         small_format_.Get(), capability_color);
    const bool index_fits =
        gpu.index <= static_cast<uint32_t>(std::numeric_limits<int>::max());
    if (gpu.usable_known && gpu.usable && index_fits) {
        const D2D1_RECT_F select_rect = D2D1::RectF(x + 14.0f, y + 152.0f, x + width - 14.0f, y + 180.0f);
        const bool hovered = Hovered(select_rect);
        FillRounded(select_rect, 8.0f, gpu.selected ? kGreenSoft : Color(hovered ? 0x232B3A : 0x1E2431));
        StrokeRounded(select_rect, 8.0f, gpu.selected ? Color(0x3DDC97, 0.7f) : kBorder);
        const D2D1_RECT_F box = D2D1::RectF(select_rect.left + 10.0f, select_rect.top + 7.0f,
                                           select_rect.left + 24.0f, select_rect.top + 21.0f);
        FillRounded(box, 4.0f, gpu.selected ? kGreen : Color(0x2A3142));
        StrokeRounded(box, 4.0f, gpu.selected ? kGreen : kDim);
        Text(gpu.selected ? "Selected for Vultra runs" : "Excluded from Vultra runs",
             D2D1::RectF(select_rect.left + 34.0f, select_rect.top + 5.0f, select_rect.right - 10.0f,
                         select_rect.bottom - 5.0f),
             small_format_.Get(), gpu.selected ? kGreen : kMuted);
        AddHit(select_rect, UiAction{UiAction::Kind::ToggleGpuSelection, static_cast<int>(gpu.index), {}});
    } else {
        Text(gpu.usable_known
                 ? (index_fits ? "Unavailable devices cannot be selected"
                               : "Invalid device index; selection disabled")
                 : "Selection unavailable in a legacy report",
             D2D1::RectF(x + 18.0f, y + 158.0f, x + width - 18.0f, y + 176.0f), small_format_.Get(), kDim);
    }
    return y + height;
}

float Ui::DrawResultCard(const BenchView& result, float x, float y, float width, bool detailed) {
    const float height = detailed ? 176.0f : 108.0f;
    Panel(D2D1::RectF(x, y, x + width, y + height));
    std::string kind = result.kind;
    std::transform(kind.begin(), kind.end(), kind.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    Text(kind, D2D1::RectF(x + 20.0f, y + 14.0f, x + width - 260.0f, y + 34.0f), small_format_.Get(), kAccent);
    const bool legacy = result.legacy_report;
    const bool validated = result.success && !legacy &&
                           (!result.multi_gpu_requested || result.distributed_validated);
    const bool not_distributed = result.status == "single-gpu-only" || result.status == "distributed-skipped";
    const D2D1_COLOR_F status_color =
        validated ? kGreen : (not_distributed || result.status == "skipped" || legacy ? kAmber : kRed);
    const std::string status_label = legacy ? "unverified" : (result.status.empty() ? "unknown" : result.status);
    Pill(D2D1::RectF(x + width - 176.0f, y + 12.0f, x + width - 20.0f, y + 34.0f), Elide(status_label, 22),
         status_color);
    const std::string message =
        legacy ? "Legacy report (no workload/validation metadata): " + result.message : result.message;
    Text(Elide(message, detailed ? 150 : 110),
         D2D1::RectF(x + 20.0f, y + 40.0f, x + width - 20.0f, y + 60.0f), small_format_.Get(), kMuted);

    struct Metric {
        const char* label;
        std::string value;
        D2D1_COLOR_F color;
    };
    const Metric metrics[] = {
        {"SINGLE", result.single.executed ? Fmt("%.1f fps", result.single.fps) : "not run", kText},
        {"MULTI", result.multi.executed ? Fmt("%.1f fps", result.multi.fps) : "skipped", kText},
        {"SPEEDUP", result.distributed ? Fmt("%.2fx", result.speedup) : "n/a",
         result.distributed ? (validated && result.speedup >= 1.0 ? kGreen : kRed) : kDim},
        {"MISMATCH",
         result.distributed ? Fmt("%llu px", static_cast<unsigned long long>(result.mismatched_pixels)) : "n/a",
         !result.distributed ? kDim : (validated && result.mismatched_pixels == 0 ? kGreen : kRed)},
        {detailed ? "SINGLE WALL" : "SINGLE MS",
         result.single.executed ? Fmt("%.2f", result.single.median_wall_ms) : "-", kText},
        {detailed ? "MULTI WALL" : "MULTI MS",
         result.multi.executed ? Fmt("%.2f", result.multi.median_wall_ms) : "-", kText},
    };
    const int count = detailed ? 6 : 4;
    const float metric_width = (width - 40.0f) / static_cast<float>(count);
    for (int i = 0; i < count; ++i) {
        const float mx = x + 20.0f + static_cast<float>(i) * metric_width;
        Text(metrics[i].label, D2D1::RectF(mx, y + 64.0f, mx + metric_width - 8.0f, y + 80.0f), small_format_.Get(),
             kDim);
        Text(metrics[i].value, D2D1::RectF(mx, y + 80.0f, mx + metric_width - 8.0f, y + 102.0f), body_format_.Get(),
             metrics[i].color);
    }

    if (detailed) {
        const std::string checksums =
            "single " + (result.single.checksum.empty() ? "-" : result.single.checksum) + "   multi " +
            (result.multi.checksum.empty() ? "-" : result.multi.checksum);
        Mono(Elide(checksums, 110), D2D1::RectF(x + 20.0f, y + 108.0f, x + width - 20.0f, y + 124.0f), kDim);
        std::string tiles;
        for (size_t i = 0; i < result.tiles.size(); ++i) {
            if (i) tiles += "   ";
            tiles += result.tiles[i];
        }
        Mono(Elide(tiles.empty() ? "no distributed tiles" : tiles, 130),
             D2D1::RectF(x + 20.0f, y + 126.0f, x + width - 20.0f, y + 142.0f), kMuted);
        if (!result.weights.empty()) {
            std::string weights = "calibrated weights:";
            for (const double weight : result.weights) weights += Fmt(" %.3f", weight);
            weights += Fmt("   compose %.2f ms", result.multi.compose_ms);
            Mono(Elide(weights, 120), D2D1::RectF(x + 20.0f, y + 144.0f, x + width - 20.0f, y + 160.0f), kDim);
        }
    }
    return y + height;
}

void Ui::DrawBenchmarkPage(const ViewModel& vm, float x, float y, float width) {
    Button(D2D1::RectF(x, y, x + 176.0f, y + 36.0f), "Run quick benchmark", true, !vm.busy,
           UiAction{UiAction::Kind::RunQuickBenchmark, 0, {}});
    Button(D2D1::RectF(x + 188.0f, y, x + 364.0f, y + 36.0f), "Run full suite", false, !vm.busy,
           UiAction{UiAction::Kind::RunFullBenchmark, 0, {}});
    Button(D2D1::RectF(x + 376.0f, y, x + 528.0f, y + 36.0f), "Run host bridge", false, !vm.busy,
           UiAction{UiAction::Kind::RunHostBridge, 0, {}});
    Button(D2D1::RectF(x + 540.0f, y, x + 692.0f, y + 36.0f), "Run shared mem", false, !vm.busy,
           UiAction{UiAction::Kind::RunHostMemoryBridge, 0, {}});
    Button(D2D1::RectF(x + 704.0f, y, x + 856.0f, y + 36.0f), "Open reports", false, true,
           UiAction{UiAction::Kind::OpenReports, 0, {}});
    Text(vm.benchmark_note, D2D1::RectF(x, y + 44.0f, x + width, y + 84.0f), small_format_.Get(), kDim,
         DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_WORD_WRAPPING_WRAP);
    y += 96.0f;

    Panel(D2D1::RectF(x, y, x + width, y + 84.0f), vm.busy);
    Text(vm.busy ? "Benchmark process running" : "Benchmark process idle",
         D2D1::RectF(x + 20.0f, y + 14.0f, x + width - 20.0f, y + 36.0f), card_title_format_.Get(),
         vm.busy ? kAmber : kText);
    Text(vm.busy ? "The benchmark runs as a child process. Results appear here when it exits; the launcher "
                   "stays responsive and a GPU crash cannot take the UI down."
                 : "Runs vultra_bench.exe with JSON reports. Multi-GPU results are only marked successful when "
                   "the composed output matches the single-GPU reference checksum.",
         D2D1::RectF(x + 20.0f, y + 40.0f, x + width - 20.0f, y + 74.0f), small_format_.Get(), kMuted,
         DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_WORD_WRAPPING_WRAP);
    y += 100.0f;

    if (vm.last_benchmark.available) {
        Panel(D2D1::RectF(x, y, x + width, y + 128.0f));
        Text("Last report", D2D1::RectF(x + 20.0f, y + 14.0f, x + 180.0f, y + 34.0f), card_title_format_.Get(), kText);
        Text("Timestamp", D2D1::RectF(x + 220.0f, y + 16.0f, x + 290.0f, y + 32.0f), small_format_.Get(), kDim);
        Text(vm.last_benchmark.timestamp.empty() ? "-" : vm.last_benchmark.timestamp,
             D2D1::RectF(x + 220.0f, y + 32.0f, x + 420.0f, y + 50.0f), body_format_.Get(), kText);
        Text("Host", D2D1::RectF(x + 440.0f, y + 16.0f, x + 500.0f, y + 32.0f), small_format_.Get(), kDim);
        Text(Elide(vm.last_benchmark.host + " / " + vm.last_benchmark.os, 44),
             D2D1::RectF(x + 440.0f, y + 32.0f, x + width - 20.0f, y + 50.0f), body_format_.Get(), kText);
        Mono(Elide("CPU " + vm.last_benchmark.cpu, 86),
             D2D1::RectF(x + 20.0f, y + 56.0f, x + width - 20.0f, y + 72.0f), kDim);

        const auto& workload = vm.last_benchmark.workload;
        const std::string workload_text =
            workload.recorded
                ? Fmt("%ux%u, %u iterations, %u compute / %u render passes, %u layers, seed %u", workload.width,
                      workload.height, workload.iterations, workload.compute_passes, workload.render_passes,
                      workload.render_layers, workload.seed)
                : "not recorded (legacy report)";
        Mono(Elide("Workload " + workload_text, 110),
             D2D1::RectF(x + 20.0f, y + 72.0f, x + width - 20.0f, y + 88.0f), kMuted);
        Mono(Elide("Build " + (vm.last_benchmark.build.empty() ? "-" : vm.last_benchmark.build), 110),
             D2D1::RectF(x + 20.0f, y + 88.0f, x + width - 20.0f, y + 104.0f), kDim);
        if (!vm.last_benchmark.validation_note.empty()) {
            Mono(Elide("Validation: " + vm.last_benchmark.validation_note, 110),
                 D2D1::RectF(x + 20.0f, y + 104.0f, x + width - 20.0f, y + 120.0f), kMuted);
        } else {
            Mono(Elide("Report: " + vm.last_benchmark.json_path, 110),
                 D2D1::RectF(x + 20.0f, y + 104.0f, x + width - 20.0f, y + 120.0f), kDim);
        }
        y += 144.0f;
    } else {
        Panel(D2D1::RectF(x, y, x + width, y + 72.0f));
        Text("No report loaded. Run a benchmark or check that vultra_bench.exe is present.",
             D2D1::RectF(x + 20.0f, y + 24.0f, x + width - 20.0f, y + 48.0f), body_format_.Get(), kMuted);
        y += 88.0f;
    }

    y = DrawReportHistory(vm, x, y, width);

    if (vm.last_host_bridge.available) {
        const auto& bridge = vm.last_host_bridge;
        Panel(D2D1::RectF(x, y, x + width, y + 104.0f), bridge.content_match);
        Text("Host-staged bridge", D2D1::RectF(x + 20.0f, y + 12.0f, x + 260.0f, y + 32.0f),
             card_title_format_.Get(), kText);
        Pill(D2D1::RectF(x + width - 156.0f, y + 12.0f, x + width - 20.0f, y + 34.0f),
             bridge.content_match ? "validated" : "failed", bridge.content_match ? kGreen : kRed);
        Text(Elide(bridge.source_name + " -> " + bridge.destination_name, 70),
             D2D1::RectF(x + 20.0f, y + 36.0f, x + width - 20.0f, y + 54.0f), small_format_.Get(), kMuted);
        Mono(Elide(Fmt("%s, %u iterations, %.2f ms total, %.0f MiB/s, readback %.2f / upload %.2f / host %.2f ms",
                       FormatBytes(bridge.bytes).c_str(), bridge.iterations, bridge.total_ms, bridge.mib_per_s,
                       bridge.readback_ms, bridge.upload_ms, bridge.host_copy_ms),
                    120),
             D2D1::RectF(x + 20.0f, y + 58.0f, x + width - 20.0f, y + 76.0f), kDim);
        Mono(Elide(bridge.error.empty() ? "Report: " + bridge.json_path : bridge.error, 110),
             D2D1::RectF(x + 20.0f, y + 78.0f, x + width - 20.0f, y + 96.0f),
             bridge.error.empty() ? kDim : kRed);
        y += 120.0f;
    }

    if (vm.last_host_memory_bridge.available) {
        const auto& bridge = vm.last_host_memory_bridge;
        Panel(D2D1::RectF(x, y, x + width, y + 104.0f), bridge.success);
        Text("Shared host memory", D2D1::RectF(x + 20.0f, y + 12.0f, x + 280.0f, y + 32.0f),
             card_title_format_.Get(), kText);
        Pill(D2D1::RectF(x + width - 156.0f, y + 12.0f, x + width - 20.0f, y + 34.0f),
             bridge.success ? "validated" : "failed", bridge.success ? kGreen : kRed);
        Text(Elide(bridge.source_name + " -> " + bridge.destination_name, 70),
             D2D1::RectF(x + 20.0f, y + 36.0f, x + width - 20.0f, y + 54.0f), small_format_.Get(), kMuted);
        Mono(Elide(Fmt("%s, %u/%u iterations, %.2f ms total, %.0f MiB/s, write %.2f / read %.2f ms, align %llu",
                       FormatBytes(bridge.bytes).c_str(), bridge.completed_iterations, bridge.iterations,
                       bridge.total_ms, bridge.mib_per_s, bridge.write_ms, bridge.read_ms,
                       static_cast<unsigned long long>(bridge.host_alignment)),
                    120),
             D2D1::RectF(x + 20.0f, y + 58.0f, x + width - 20.0f, y + 76.0f), kDim);
        Mono(Elide(bridge.error.empty() ? "Report: " + bridge.json_path : bridge.error, 110),
             D2D1::RectF(x + 20.0f, y + 78.0f, x + width - 20.0f, y + 96.0f),
             bridge.error.empty() ? kDim : kRed);
        y += 120.0f;
    }

    if (vm.last_benchmark.results.empty()) {
        AdvanceContent(y + 20.0f);
        return;
    }
    Text("Results", D2D1::RectF(x, y, x + width, y + 24.0f), heading_format_.Get(), kText);
    y += 34.0f;
    for (const auto& result : vm.last_benchmark.results) {
        y = DrawResultCard(result, x, y, width, true) + kCardGap;
    }

    Panel(D2D1::RectF(x, y, x + width, y + 66.0f));
    Text("How to read these numbers", D2D1::RectF(x + 20.0f, y + 12.0f, x + width - 20.0f, y + 30.0f),
         small_format_.Get(), kText);
    Text("Wall time includes submission, rendering, device-to-host readback and CPU composition. It is end-to-end "
         "and therefore conservative; a production external-memory bridge is expected to reduce the transfer and "
         "composition cost. None of these results are a game frame-rate claim.",
         D2D1::RectF(x + 20.0f, y + 30.0f, x + width - 20.0f, y + 60.0f), small_format_.Get(), kMuted,
         DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_WORD_WRAPPING_WRAP);
    y += 82.0f;
    AdvanceContent(y);
}

float Ui::DrawReportHistory(const ViewModel& vm, float x, float y, float width) {
    Text("Report history (" + std::to_string(vm.report_history.size()) + ")",
         D2D1::RectF(x, y, x + width - 130.0f, y + 24.0f), heading_format_.Get(), kText);
    Button(D2D1::RectF(x + width - 112.0f, y - 2.0f, x + width, y + 28.0f), "Refresh", false, true,
           UiAction{UiAction::Kind::RefreshReports, 0, {}});
    y += 34.0f;

    if (vm.report_history.empty()) {
        Panel(D2D1::RectF(x, y, x + width, y + 72.0f));
        Text("No benchmark reports found", D2D1::RectF(x + 20.0f, y + 14.0f, x + width - 20.0f, y + 36.0f),
             card_title_format_.Get(), kMuted);
        Text("Run a benchmark or place benchmark-*.json reports in the data directory.",
             D2D1::RectF(x + 20.0f, y + 40.0f, x + width - 20.0f, y + 60.0f), small_format_.Get(), kDim);
        return y + 88.0f;
    }

    for (const auto& entry : vm.report_history) {
        const D2D1_RECT_F row = D2D1::RectF(x, y, x + width, y + 58.0f);
        const bool hovered = Hovered(row);
        Panel(row, entry.selected || hovered);
        if (entry.selected) {
            FillRounded(D2D1::RectF(x + 12.0f, y + 12.0f, x + 15.0f, y + 46.0f), 1.5f, kGreen);
        }
        Text(entry.timestamp, D2D1::RectF(x + 24.0f, y + 10.0f, x + 280.0f, y + 28.0f),
             body_format_.Get(), entry.parse_ok ? kText : kMuted);
        TextFitted(entry.file_name, D2D1::RectF(x + 290.0f, y + 12.0f, x + width - 150.0f, y + 28.0f),
                   small_format_.Get(), kDim);
        std::string detail;
        if (entry.parse_ok) {
            detail = entry.host.empty() ? "Host not recorded" : entry.host;
            if (!entry.workload.empty()) detail += "   " + entry.workload;
        } else {
            detail = "Unreadable: " + entry.error;
        }
        TextFitted(detail, D2D1::RectF(x + 24.0f, y + 32.0f, x + width - 150.0f, y + 48.0f),
                   small_format_.Get(), kMuted);
        const char* status = "unreadable";
        D2D1_COLOR_F status_color = kRed;
        if (entry.parse_ok && entry.selected) {
            status = "selected";
            status_color = kGreen;
        } else if (entry.parse_ok && entry.legacy) {
            status = "legacy";
            status_color = kAmber;
        } else if (entry.parse_ok && entry.all_valid) {
            status = "validated";
            status_color = kGreen;
        } else if (entry.parse_ok) {
            status = "review";
            status_color = kAmber;
        }
        Pill(D2D1::RectF(x + width - 130.0f, y + 16.0f, x + width - 20.0f, y + 42.0f), status,
             status_color);
        AddHit(row, UiAction{UiAction::Kind::SelectReport, 0, entry.path});
        y += 66.0f;
    }
    return y + 6.0f;
}

void Ui::DrawLibraryPage(const ViewModel& vm, float x, float y, float width) {
    Button(D2D1::RectF(x, y, x + 172.0f, y + 36.0f), "Add game executable", true, true,
           UiAction{UiAction::Kind::AddGame, 0, {}});
    Button(D2D1::RectF(x + 184.0f, y, x + 348.0f, y + 36.0f), "Scan Steam library", false,
           !vm.busy, UiAction{UiAction::Kind::ScanSteamLibrary, 0, {}});
    Text("Profiles are stored as JSON under the Vultra data directory.", D2D1::RectF(x + 364.0f, y + 8.0f,
                                                                                     x + width, y + 30.0f),
         small_format_.Get(), kDim);
    y += 52.0f;

    if (vm.library.empty()) {
        Panel(D2D1::RectF(x, y, x + width, y + 118.0f));
        Text("Your library is empty", D2D1::RectF(x + 20.0f, y + 20.0f, x + width - 20.0f, y + 44.0f),
             card_title_format_.Get(), kText);
        Text("Add an executable to create a launch profile. Vultra does not download games or modify them.",
             D2D1::RectF(x + 20.0f, y + 50.0f, x + width - 20.0f, y + 72.0f), small_format_.Get(), kMuted);
        y += 134.0f;
    } else {
        int index = 0;
        for (const auto& item : vm.library) {
            const D2D1_RECT_F rect = D2D1::RectF(x, y, x + width, y + 88.0f);
            Panel(rect, Hovered(rect));
            Text(Elide(item.name, 44), D2D1::RectF(x + 20.0f, y + 14.0f, x + width - 300.0f, y + 36.0f),
                 card_title_format_.Get(), kText);
            Mono(Elide(item.executable, 74), D2D1::RectF(x + 20.0f, y + 38.0f, x + width - 300.0f, y + 54.0f),
                 kDim);
            std::string badges = "API " + item.api + "   strategy " + item.strategy;
            badges += item.multi_gpu ? "   multi-GPU: metadata only" : "   single GPU: metadata only";
            Text(badges, D2D1::RectF(x + 20.0f, y + 58.0f, x + width - 300.0f, y + 76.0f), small_format_.Get(),
                 kMuted);
            Button(D2D1::RectF(x + width - 286.0f, y + 26.0f, x + width - 196.0f, y + 60.0f), "Launch", true, true,
                   UiAction{UiAction::Kind::LaunchProfile, index, item.id});
            Button(D2D1::RectF(x + width - 184.0f, y + 26.0f, x + width - 92.0f, y + 60.0f), "Remove", false, true,
                   UiAction{UiAction::Kind::RemoveProfile, index, item.id});
            Button(D2D1::RectF(x + width - 80.0f, y + 26.0f, x + width - 20.0f, y + 60.0f), "Data", false, true,
                   UiAction{UiAction::Kind::OpenDataFolder, 0, {}});
            y += 100.0f;
            ++index;
        }
    }

    Panel(D2D1::RectF(x, y, x + width, y + 96.0f));
    Text("Launch behavior in this build", D2D1::RectF(x + 20.0f, y + 14.0f, x + width - 20.0f, y + 34.0f),
         small_format_.Get(), kAmber);
    Text("Games launch unmodified. The D3D/OpenGL interception layer, shader pipeline and Vultra Bridge "
         "external-memory path are not implemented yet, so per-profile multi-GPU settings are recorded metadata "
         "only. Launching is never blocked and no anti-cheat bypass is attempted.",
         D2D1::RectF(x + 20.0f, y + 36.0f, x + width - 20.0f, y + 84.0f), small_format_.Get(), kMuted,
         DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_WORD_WRAPPING_WRAP);
    y += 112.0f;
    AdvanceContent(y);
}

void Ui::DrawToggleRow(const std::string& title, const std::string& description, bool enabled,
                       const UiAction& action, float x, float y, float width) {
    const D2D1_RECT_F rect = D2D1::RectF(x, y, x + width, y + 68.0f);
    Panel(rect, Hovered(rect));
    Text(title, D2D1::RectF(x + 20.0f, y + 12.0f, x + width - 100.0f, y + 32.0f), card_title_format_.Get(), kText);
    Text(description, D2D1::RectF(x + 20.0f, y + 34.0f, x + width - 100.0f, y + 58.0f), small_format_.Get(),
         kMuted);
    const D2D1_RECT_F track = D2D1::RectF(x + width - 76.0f, y + 20.0f, x + width - 20.0f, y + 44.0f);
    FillRounded(track, 12.0f, enabled ? Color(0x3DDC97, 0.30f) : Color(0x2A3142));
    if (enabled) {
        FillRounded(track, 12.0f, kGreenSoft);
        StrokeRounded(track, 12.0f, Color(0x3DDC97, 0.6f));
    }
    const float knob_x = enabled ? track.right - 20.0f : track.left + 4.0f;
    FillRounded(D2D1::RectF(knob_x, track.top + 4.0f, knob_x + 16.0f, track.bottom - 4.0f), 8.0f,
                enabled ? kGreen : kDim);
    AddHit(rect, action);
    AddHit(track, action);
}

void Ui::DrawAddonsPage(const ViewModel& vm, float x, float y, float width) {
    Text("Installed addons", D2D1::RectF(x, y, x + width - 250.0f, y + 26.0f),
         heading_format_.Get(), kText);
    Button(D2D1::RectF(x + width - 236.0f, y - 2.0f, x + width - 128.0f, y + 30.0f),
           "Refresh", false, true, UiAction{UiAction::Kind::RefreshAddons, 0, {}});
    Button(D2D1::RectF(x + width - 116.0f, y - 2.0f, x + width, y + 30.0f),
           "Open folder", false, true, UiAction{UiAction::Kind::OpenAddonsFolder, 0, {}});
    y += 42.0f;

    Panel(D2D1::RectF(x, y, x + width, y + 82.0f));
    Text("Isolated native execution", D2D1::RectF(x + 18.0f, y + 10.0f, x + width - 18.0f, y + 28.0f),
         small_format_.Get(), kText);
    Text("The launcher validates addon.json but never loads addon DLLs. A run is allowed only when every "
         "requested permission is granted and executes in vultra_addon_host.exe under a 10 s kill-on-close job. "
         "The host is process-isolated, not an OS sandbox.",
         D2D1::RectF(x + 18.0f, y + 30.0f, x + width - 18.0f, y + 72.0f), small_format_.Get(), kMuted,
         DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_WORD_WRAPPING_WRAP);
    y += 98.0f;

    if (vm.addon_running) {
        Panel(D2D1::RectF(x, y, x + width, y + 46.0f), true);
        Text(vm.addon_run_label, D2D1::RectF(x + 18.0f, y + 12.0f, x + width - 18.0f, y + 32.0f),
             body_format_.Get(), kAmber);
        y += 58.0f;
    }

    if (vm.addons.empty()) {
        Panel(D2D1::RectF(x, y, x + width, y + 92.0f));
        Text("No addon manifests found", D2D1::RectF(x + 20.0f, y + 16.0f, x + width - 20.0f, y + 38.0f),
             card_title_format_.Get(), kMuted);
        Text("Place an addon folder containing addon.json under the addons directory. Use the example manifest in "
             "examples/addons/example-telemetry as a starting point.",
             D2D1::RectF(x + 20.0f, y + 42.0f, x + width - 20.0f, y + 74.0f), small_format_.Get(), kDim,
             DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_WORD_WRAPPING_WRAP);
        TextFitted(vm.addons_note, D2D1::RectF(x + 20.0f, y + 76.0f, x + width - 20.0f, y + 90.0f),
                   small_format_.Get(), kDim);
        AdvanceContent(y + 108.0f);
        return;
    }

    for (const auto& addon : vm.addons) {
        float content_y = y + 84.0f;
        if (!addon.valid) {
            content_y += 46.0f;
        } else {
            if (!addon.description.empty()) content_y += 34.0f;
            content_y += 20.0f;
            content_y += 22.0f;
            content_y += addon.permissions.empty()
                              ? 26.0f
                              : 56.0f * static_cast<float>(addon.permissions.size());
            content_y += 16.0f * static_cast<float>(addon.warnings.size());
            content_y += 46.0f;
        }
        const float card_bottom = content_y + 10.0f;
        Panel(D2D1::RectF(x, y, x + width, card_bottom));
        const std::string title =
            addon.name.empty()
                ? std::filesystem::path(addon.directory).filename().string()
                : addon.name;
        TextFitted(title, D2D1::RectF(x + 18.0f, y + 12.0f, x + width - 150.0f, y + 34.0f),
                   card_title_format_.Get(), kText);
        Pill(D2D1::RectF(x + width - 136.0f, y + 12.0f, x + width - 18.0f, y + 38.0f),
             addon.valid ? "valid" : "invalid", addon.valid ? kGreen : kRed);
        if (addon.valid) {
            TextFitted(Elide(addon.id + "   " + addon.kind + "   v" + addon.version, 96),
                       D2D1::RectF(x + 18.0f, y + 38.0f, x + width - 18.0f, y + 56.0f),
                       small_format_.Get(), kMuted);
        } else {
            TextFitted("Manifest rejected: " + addon.error,
                       D2D1::RectF(x + 18.0f, y + 38.0f, x + width - 18.0f, y + 56.0f),
                       small_format_.Get(), kRed);
        }
        Mono(Elide(addon.directory, 120),
             D2D1::RectF(x + 18.0f, y + 58.0f, x + width - 18.0f, y + 74.0f), kDim);

        if (!addon.valid) {
            Text("This manifest is not trusted and no permissions can be granted.",
                 D2D1::RectF(x + 18.0f, y + 88.0f, x + width - 18.0f, y + 106.0f),
                 small_format_.Get(), kAmber);
        } else {
            float cy = y + 84.0f;
            if (!addon.description.empty()) {
                Text(addon.description, D2D1::RectF(x + 18.0f, cy, x + width - 18.0f, cy + 30.0f),
                     small_format_.Get(), kMuted, DWRITE_TEXT_ALIGNMENT_LEADING,
                     DWRITE_WORD_WRAPPING_WRAP);
                cy += 34.0f;
            }
            std::string capabilities = "Capabilities: ";
            if (addon.capabilities.empty()) {
                capabilities += "none declared";
            } else {
                for (size_t i = 0; i < addon.capabilities.size(); ++i) {
                    if (i != 0) capabilities += ", ";
                    capabilities += addon.capabilities[i];
                }
            }
            TextFitted(Elide(capabilities, 120),
                       D2D1::RectF(x + 18.0f, cy, x + width - 18.0f, cy + 18.0f),
                       small_format_.Get(), kDim);
            cy += 20.0f;
            Text("Requested permissions", D2D1::RectF(x + 18.0f, cy, x + width - 18.0f, cy + 18.0f),
                 small_format_.Get(), kText);
            cy += 22.0f;
            if (addon.permissions.empty()) {
                Text("No permissions requested.", D2D1::RectF(x + 18.0f, cy, x + width - 18.0f, cy + 20.0f),
                     small_format_.Get(), kMuted);
            } else {
                for (const auto& permission : addon.permissions) {
                    const D2D1_RECT_F row =
                        D2D1::RectF(x + 12.0f, cy, x + width - 12.0f, cy + 48.0f);
                    const bool hovered = Hovered(row);
                    if (hovered) FillRounded(row, 8.0f, Color(0xFFFFFF, 0.025f));
                    TextFitted(permission.id,
                               D2D1::RectF(x + 22.0f, cy + 5.0f, x + width - 330.0f, cy + 23.0f),
                               mono_format_.Get(), kText);
                    if (permission.risky) {
                        Pill(D2D1::RectF(x + width - 324.0f, cy + 5.0f, x + width - 254.0f, cy + 27.0f),
                             "RISKY", kAmber);
                    }
                    TextFitted(permission.description,
                               D2D1::RectF(x + 22.0f, cy + 25.0f, x + width - 150.0f, cy + 43.0f),
                               small_format_.Get(), kMuted);
                    Button(D2D1::RectF(x + width - 130.0f, cy + 8.0f, x + width - 22.0f, cy + 38.0f),
                           permission.granted ? "Revoke" : "Grant", !permission.granted, true,
                           UiAction{UiAction::Kind::ToggleAddonPermission, 0,
                                    AddonPermissionAction(addon.id, permission.id)});
                    cy += 56.0f;
                }
            }
            for (const auto& warning : addon.warnings) {
                TextFitted(Elide("note: " + warning, 120),
                           D2D1::RectF(x + 18.0f, cy, x + width - 18.0f, cy + 16.0f),
                           small_format_.Get(), kAmber);
                cy += 16.0f;
            }

            std::string run_note;
            if (addon.entry_point.empty()) {
                run_note = "No native entry point declared.";
            } else if (!addon.all_permissions_granted) {
                run_note = "Grant every requested permission to enable the isolated run.";
            } else if (!addon.host_available) {
                run_note = "vultra_addon_host.exe is missing next to the launcher.";
            } else {
                run_note = "Runs only in vultra_addon_host.exe (10 s job-object timeout).";
            }
            TextFitted(run_note,
                       D2D1::RectF(x + 18.0f, cy + 8.0f, x + width - 196.0f, cy + 30.0f),
                       small_format_.Get(), addon.runnable ? kMuted : kDim);
            const bool run_enabled = addon.runnable && !vm.addon_running;
            const bool running_this =
                vm.addon_running && vm.addon_run_label.find(addon.name) != std::string::npos;
            Button(D2D1::RectF(x + width - 178.0f, cy + 5.0f, x + width - 18.0f, cy + 37.0f),
                   running_this ? "Running..." : "Run isolated", true, run_enabled,
                   UiAction{UiAction::Kind::RunAddon, 0, addon.id});
            cy += 46.0f;
        }
        y = card_bottom + 12.0f;
    }

    if (vm.addon_run.available) {
        std::vector<std::string> lines;
        size_t start = 0;
        while (start <= vm.addon_run.response_json.size() && lines.size() < 10) {
            const size_t end = vm.addon_run.response_json.find('\n', start);
            const std::string line = vm.addon_run.response_json.substr(
                start, end == std::string::npos ? std::string::npos : end - start);
            lines.push_back(line);
            if (end == std::string::npos) break;
            start = end + 1;
        }
        const float error_height = vm.addon_run.error.empty() ? 0.0f : 18.0f;
        const float panel_height =
            76.0f + error_height + 16.0f * static_cast<float>(lines.size());
        Panel(D2D1::RectF(x, y, x + width, y + panel_height), vm.addon_run.passed);
        Text("Last isolated addon run",
             D2D1::RectF(x + 18.0f, y + 10.0f, x + width - 160.0f, y + 32.0f),
             card_title_format_.Get(), kText);
        const char* status = vm.addon_run.timed_out
                                 ? "timeout"
                                 : (vm.addon_run.passed ? "passed" : "failed");
        const D2D1_COLOR_F status_color = vm.addon_run.timed_out
                                              ? kAmber
                                              : (vm.addon_run.passed ? kGreen : kRed);
        Pill(D2D1::RectF(x + width - 136.0f, y + 10.0f, x + width - 18.0f, y + 34.0f),
             status, status_color);
        char details[256] = {};
        std::snprintf(details, sizeof(details),
                      "%s   exit %d   %.0f ms   kill-on-close job %s",
                      vm.addon_run.addon_name.c_str(), vm.addon_run.exit_code,
                      vm.addon_run.duration_ms,
                      vm.addon_run.kill_on_close ? "attached" : "unavailable");
        TextFitted(details, D2D1::RectF(x + 18.0f, y + 34.0f, x + width - 18.0f, y + 52.0f),
                   small_format_.Get(), kMuted);
        float line_y = y + 56.0f;
        if (!vm.addon_run.error.empty()) {
            TextFitted(Elide("error: " + vm.addon_run.error, 120),
                       D2D1::RectF(x + 18.0f, line_y, x + width - 18.0f, line_y + 16.0f),
                       small_format_.Get(), kRed);
            line_y += 18.0f;
        }
        for (const auto& line : lines) {
            Mono(Elide(line, 120),
                 D2D1::RectF(x + 18.0f, line_y, x + width - 18.0f, line_y + 16.0f), kDim);
            line_y += 16.0f;
        }
        y += panel_height + 12.0f;
    }
    AdvanceContent(y);
}

void Ui::DrawSettingsPage(const ViewModel& vm, float x, float y, float width) {
    Text("Rendering preferences", D2D1::RectF(x, y, x + width, y + 26.0f), heading_format_.Get(), kText);
    y += 34.0f;

    DrawToggleRow("Enable multi-GPU by default",
                  "New profiles request the distributed path. Experimental: games are still launched unmodified.",
                  vm.multi_gpu_enabled, UiAction{UiAction::Kind::ToggleMultiGpu, 0, {}}, x, y, width);
    y += 78.0f;
    DrawToggleRow("Request Vulkan validation",
                  "Enables VK_LAYER_KHRONOS_validation for benchmark child processes when the layer is installed.",
                  vm.validation, UiAction{UiAction::Kind::ToggleValidation, 0, {}}, x, y, width);
    y += 78.0f;
    DrawToggleRow("V-Sync preference",
                  "Stored for future presentation work. Benchmarks render offscreen and are not v-synced.",
                  vm.vsync, UiAction{UiAction::Kind::ToggleVsync, 0, {}}, x, y, width);
    y += 78.0f;
    DrawToggleRow("Performance overlay",
                  "Separate always-on-top window: last benchmark FPS, frame lows, measured GPU busy/VRAM and live "
                  "CPU/RAM. No game injection or live game FPS.",
                  vm.overlay_enabled, UiAction{UiAction::Kind::ToggleOverlay, 0, {}}, x, y, width);
    y += 86.0f;

    Text("Benchmark GPU selection", D2D1::RectF(x, y, x + width, y + 24.0f), heading_format_.Get(), kText);
    y += 30.0f;
    bool any_usable = false;
    for (const auto& gpu : vm.gpus) {
        if (!gpu.usable_known || !gpu.usable) continue;
        any_usable = true;
        if (gpu.index > static_cast<uint32_t>(std::numeric_limits<int>::max())) {
            Panel(D2D1::RectF(x, y, x + width, y + 54.0f));
            Text("A usable GPU reported an invalid index; selection is disabled for it.",
                 D2D1::RectF(x + 20.0f, y + 16.0f, x + width - 20.0f, y + 38.0f), small_format_.Get(), kRed);
            y += 66.0f;
            continue;
        }
        std::string description = gpu.vendor + " / " + FormatBytes(gpu.memory_bytes) + " / " +
                                  (gpu.discrete ? "discrete" : "integrated or virtual") +
                                  " / Vulkan " + gpu.api_version;
        DrawToggleRow("GPU " + std::to_string(gpu.index) + "  |  " + Elide(gpu.name, 44), description,
                      gpu.selected, UiAction{UiAction::Kind::ToggleGpuSelection,
                                             static_cast<int>(gpu.index), {}},
                      x, y, width);
        y += 78.0f;
    }
    if (!any_usable) {
        Panel(D2D1::RectF(x, y, x + width, y + 54.0f));
        Text(vm.gpus.empty() ? "No live GPU scan is loaded. Use Detect again on the Dashboard."
                             : "No usable GPU is available for selection.",
             D2D1::RectF(x + 20.0f, y + 16.0f, x + width - 20.0f, y + 38.0f), small_format_.Get(), kDim);
        y += 66.0f;
    } else {
        Button(D2D1::RectF(x, y, x + 112.0f, y + 32.0f), "Use all", false, !vm.busy,
               UiAction{UiAction::Kind::SelectAllGpus, 0, {}});
        Button(D2D1::RectF(x + 124.0f, y, x + 260.0f, y + 32.0f), "Discrete only", false, !vm.busy,
               UiAction{UiAction::Kind::SelectDiscreteGpus, 0, {}});
        Text("Applies to benchmark and bridge child processes.", D2D1::RectF(x + 276.0f, y + 8.0f,
                                                                            x + width, y + 28.0f),
             small_format_.Get(), kDim);
        y += 46.0f;
    }
    y += 8.0f;

    Text("Rendering mode", D2D1::RectF(x, y, x + width, y + 24.0f), heading_format_.Get(), kText);
    y += 32.0f;
    const char* modes[] = {"auto", "native", "single"};
    for (int i = 0; i < 3; ++i) {
        const bool active = vm.rendering_mode == modes[i];
        const D2D1_RECT_F button = D2D1::RectF(x + static_cast<float>(i) * 120.0f, y,
                                               x + 104.0f + static_cast<float>(i) * 120.0f, y + 34.0f);
        if (active) {
            FillRounded(button, 8.0f, kAccentSoft);
            StrokeRounded(button, 8.0f, kAccent);
        } else {
            FillRounded(button, 8.0f, Color(0x1E2431));
            StrokeRounded(button, 8.0f, kBorder);
        }
        Text(modes[i], button, button_format_.Get(), active ? kAccent : kMuted, DWRITE_TEXT_ALIGNMENT_CENTER);
        AddHit(button, UiAction{UiAction::Kind::SelectMode, i, {}});
    }
    y += 52.0f;

    Button(D2D1::RectF(x, y, x + 168.0f, y + 36.0f), "Save preferences", true, true,
           UiAction{UiAction::Kind::SaveSettings, 0, {}});
    Button(D2D1::RectF(x + 180.0f, y, x + 332.0f, y + 36.0f), "Open data folder", false, true,
           UiAction{UiAction::Kind::OpenDataFolder, 0, {}});
    y += 56.0f;

    Panel(D2D1::RectF(x, y, x + width, y + 96.0f));
    Text("Storage", D2D1::RectF(x + 20.0f, y + 14.0f, x + width - 20.0f, y + 34.0f), small_format_.Get(), kText);
    Mono(Elide("Data  " + vm.data_directory, 110), D2D1::RectF(x + 20.0f, y + 40.0f, x + width - 20.0f, y + 56.0f),
         kMuted);
    Mono(Elide("Config  " + vm.config_path, 110),
         D2D1::RectF(x + 20.0f, y + 58.0f, x + width - 20.0f, y + 74.0f), kDim);
    y += 112.0f;
    AdvanceContent(y);
}

void Ui::DrawAboutPage(const ViewModel& vm, float x, float y, float width) {
    Panel(D2D1::RectF(x, y, x + width, y + 112.0f), true);
    Text("VULTRA", D2D1::RectF(x + 24.0f, y + 18.0f, x + 220.0f, y + 42.0f), small_format_.Get(), kAccent);
    Text("Multi-GPU graphics runtime for Windows", D2D1::RectF(x + 24.0f, y + 42.0f, x + width - 24.0f, y + 70.0f),
         title_format_.Get(), kText);
    Mono("Version " + vm.version + "   " + vm.build_info, D2D1::RectF(x + 24.0f, y + 78.0f, x + width - 24.0f,
                                                                       y + 98.0f),
         kMuted);
    y += 128.0f;

    Text("Verified in this build", D2D1::RectF(x, y, x + width, y + 24.0f), heading_format_.Get(), kGreen);
    y += 32.0f;
    const char* verified[] = {
        "Dynamic Vulkan loader discovery and per-GPU logical devices",
        "Deterministic integer compute benchmark with byte-exact checksums",
        "Split-frame render benchmark validated against a single-GPU reference",
        "Measured-throughput weighted row scheduling with largest-remainder assignment",
        "JSON reports, structured logs and a child-process isolation boundary",
        "Validated addon manifests with explicit, persisted permission grants",
    };
    for (const char* line : verified) {
        Text("-  " + std::string(line), D2D1::RectF(x + 8.0f, y, x + width - 8.0f, y + 22.0f), body_format_.Get(),
             kMuted);
        y += 24.0f;
    }
    y += 10.0f;

    Text("Not implemented yet", D2D1::RectF(x, y, x + width, y + 24.0f), heading_format_.Get(), kAmber);
    y += 32.0f;
    const char* pending[] = {
        "D3D11/D3D12/OpenGL interception and Vulkan translation",
        "Vultra Bridge external-memory sharing (current validation path stages through host memory)",
        "Shader translation, SPIR-V optimization pipeline and persistent caches",
        "Frame pacing, live in-game overlay capture and production game runtime injection",
        "Native addon execution, stable binary ABI, permission prompt and sandboxing",

    };
    for (const char* line : pending) {
        Text("-  " + std::string(line), D2D1::RectF(x + 8.0f, y, x + width - 8.0f, y + 22.0f), body_format_.Get(),
             kMuted);
        y += 24.0f;
    }
    y += 10.0f;

    Panel(D2D1::RectF(x, y, x + width, y + 96.0f));
    Text("Compatibility and safety policy", D2D1::RectF(x + 20.0f, y + 14.0f, x + width - 20.0f, y + 34.0f),
         small_format_.Get(), kText);
    Text("No DRM or anti-cheat bypass, no unsigned kernel drivers and no silent system modification. Protected "
         "games launch unmodified in normal mode. Runtime changes are opt-in and reversible; the driver package "
         "loader is used only for this process when the system has no registered Vulkan ICD.",
         D2D1::RectF(x + 20.0f, y + 38.0f, x + width - 20.0f, y + 86.0f), small_format_.Get(), kMuted,
         DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_WORD_WRAPPING_WRAP);
    y += 112.0f;

    Text("Reports: " + vm.data_directory + "\\benchmarks", D2D1::RectF(x, y, x + width, y + 20.0f),
         small_format_.Get(), kDim);
    y += 26.0f;
    AdvanceContent(y);
}

} // namespace vultra::launcher
