#pragma once

#include <string_view>

namespace vultra::reports {

// Report filename prefixes are part of the launcher's report discovery
// contract. Keep them distinct so a host-bridge report is never mistaken for
// a benchmark report.
enum class Kind { GpuList, Benchmark, HostBridge, HostMemoryBridge, D3d12Peer, PeerVram, TranslationProbe, TranslationPassthrough, TranslationPresent, TranslationAdapters, TranslationFeatures, TranslationSample, TranslationSwapchain, TranslationPresent1, TranslationDxgiFactory, TranslationAppCapture, TranslationGameCapture, TranslationGameShaders, TranslationShader, TranslationGameShader, TranslationGameDrawReplay, TranslationRenderPresent, PresentDistributed, PresentLoop };

constexpr std::string_view Prefix(Kind kind) {
    switch (kind) {
    case Kind::GpuList:
        return "gpus-";
    case Kind::HostBridge:
        return "bridge-host-";
    case Kind::HostMemoryBridge:
        return "bridge-host-memory-";
    case Kind::D3d12Peer:
        return "peer-d3d12-";
    case Kind::PeerVram:
        return "peer-vram-";
    case Kind::TranslationProbe:
        return "translation-probe-";
    case Kind::TranslationPassthrough:
        return "translation-passthrough-";
    case Kind::TranslationPresent:
        return "translation-present-";
    case Kind::TranslationAdapters:
        return "translation-adapters-";
    case Kind::TranslationFeatures:
        return "translation-features-";
    case Kind::TranslationSample:
        return "translation-sample-";
    case Kind::TranslationSwapchain:
        return "translation-swapchain-";
    case Kind::TranslationPresent1:
        return "translation-present1-";
    case Kind::TranslationDxgiFactory:
        return "translation-dxgi-factory-";
    case Kind::TranslationAppCapture:
        return "translation-app-capture-";
    case Kind::TranslationGameCapture:
        return "translation-game-capture-";
    case Kind::TranslationGameShaders:
        return "translation-game-shaders-";
    case Kind::TranslationShader:
        return "translation-shader-";
    case Kind::TranslationGameShader:
        return "translation-game-shader-";
    case Kind::TranslationGameDrawReplay:
        return "translation-game-draw-";
    case Kind::TranslationRenderPresent:
        return "translation-render-present-";
    case Kind::PresentDistributed:
        return "present-distributed-";
    case Kind::PresentLoop:
        return "present-loop-";
    case Kind::Benchmark:
        break;
    }
    return "benchmark-";
}

} // namespace vultra::reports
