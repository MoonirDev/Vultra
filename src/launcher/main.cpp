#include "launcher/app.hpp"

#include <objbase.h>
#include <windows.h>

#include <cstdint>

namespace {

void EnableDpiAwareness() {
    using SetDpiContextFn = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
    const auto set_context = reinterpret_cast<SetDpiContextFn>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext"));
    if (set_context) {
        // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 without relying on SDK guards.
        const auto per_monitor_v2 = reinterpret_cast<DPI_AWARENESS_CONTEXT>(static_cast<INT_PTR>(-4));
        if (set_context(per_monitor_v2)) return;
    }
    SetProcessDPIAware();
}

} // namespace

int APIENTRY wWinMain(HINSTANCE instance, HINSTANCE previous, PWSTR command_line, int show_command) {
    (void)previous;
    (void)command_line;
    EnableDpiAwareness();

    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const int result = vultra::launcher::App::Instance().Run(instance, show_command);
    if (SUCCEEDED(com)) CoUninitialize();
    return result;
}
