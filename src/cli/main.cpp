#include "vultra/benchmark/bridge_probe.hpp"
#include "vultra/benchmark/bridge_transfer.hpp"
#include "vultra/benchmark/d3d11_texture_share.hpp"
#include "vultra/benchmark/d3d12_peer.hpp"
#include "vultra/benchmark/harness.hpp"
#include "vultra/benchmark/captured_afr.hpp"
#include "benchmark/internal.hpp"
#include "benchmark/common.hpp"
#include "vultra/benchmark/peer_vram.hpp"
#include "vultra/benchmark/host_bridge.hpp"
#include "vultra/benchmark/host_memory_bridge.hpp"
#include "vultra/benchmark/live_shared_harness.hpp"
#include "vultra/benchmark/translation_probe.hpp"
#include "vultra/core/config.hpp"
#include "vultra/translate/passthrough.hpp"
#include "vultra/translate/present_probe.hpp"
#include "vultra/translate/dxgi_probe.hpp"
#include "vultra/translate/feature_probe.hpp"
#include "vultra/translate/sample_probe.hpp"
#include "vultra/translate/swapchain_probe.hpp"
#include "vultra/translate/app_capture.hpp"
#include "vultra/translate/game_capture.hpp"
#include "vultra/translate/shader_probe.hpp"
#include "vultra/translate/d3d11_stencil_probe.hpp"
#include "vultra/translate/vgir.hpp"
#include "vultra/translate/d3d9_shader.hpp"
#include "vultra/translate/frame_capture.hpp"
#include "vultra/translate/frame_sequence.hpp"
#include "vultra/translate/image_export.hpp"
#include "vultra/core/logging.hpp"
#include "vultra/core/paths.hpp"
#include "vultra/core/report_names.hpp"
#include "vultra/core/platform.hpp"
#include "vultra/core/version.hpp"
#include "launcher/library_discovery.hpp"
#include "vultra/present/presenter.hpp"
#include "vultra/present/present_loop.hpp"
#include "vultra/scheduler/cost_model.hpp"
#include "vultra/vulkan/instance.hpp"
#include "vultra/vulkan/loader.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

namespace {

using vultra::bench::BenchmarkOptions;
using vultra::bench::BenchmarkResult;
using vultra::bench::SuiteResult;

void PrintUsage() {
    std::cout <<
        "Vultra benchmark harness\n"
        "\n"
        "Usage:\n"
        "  vultra_bench --list-gpus [--validation]\n"
        "  vultra_bench --scan-steam [--json <path>]\n"
        "  vultra_bench --bridge-capabilities [--json <path>]\n"
        "  vultra_bench --bridge-transfer --bridge-same-device [--gpus n] [--iterations n] [--json <path>]\n"
        "  vultra_bench --bridge-host [--gpus a,b] [--iterations n] [--json <path>]\n"
        "  vultra_bench --bridge-host-memory [--gpus a,b] [--iterations n] [--json <path>]\n"
        "  vultra_bench --bridge-peer-d3d12 [--gpus a,b] [--iterations n] [--json <path>]\n"
        "  vultra_bench --bridge-d3d11-texture [--gpus n] [--json <path>]\n"
        "  vultra_bench --bridge-d3d11-texture-typeless [--gpus n] [--json <path>]\n"
        "  vultra_bench --bridge-peer-vram [--gpus a,b] [--iterations n] [--json <path>]\n"
        "  vultra_bench --translation-probe [--json <path>]\n"
        "  vultra_bench --translation-passthrough [--json <path>]\n"
        "  vultra_bench --translation-present [--json <path>]\n"
        "  vultra_bench --translation-adapters [--json <path>]\n"
        "  vultra_bench --translation-features [--json <path>]\n"
        "  vultra_bench --translation-sample [--json <path>]\n"
        "  vultra_bench --translation-swapchain [--json <path>]\n"
        "  vultra_bench --translation-present1 [--json <path>]\n"
        "  vultra_bench --translation-dxgi-factory [--json <path>]\n"
        "  vultra_bench --translation-app-capture [--json <path>]\n"
        "  vultra_bench --translation-game-capture --game-exe <path> [--game-args <args>] [--json <path>]\n"
        "  vultra_bench --translation-game-shaders --game-exe <path> [--game-args <args>] [--json <path>]\n"
        "  vultra_bench --translation-shader [--json <path>]\n"
        "  vultra_bench --translation-game-shader [--game-vs-dxbc <path>] --game-ps-dxbc <path> [--game-shader-backend] [--json <path>]\n"
        "  vultra_bench --translation-draw-replay --draw-capture-dir <dir> [--draw-replay-external-backend --draw-replay-shader-dir <dir>] [--draw-replay-control] [--draw-replay-perturb-texture] [--draw-replay-perturb-ubo] [--gpus n] [--json <path>]\n"
        "  vultra_bench --translation-depth-replay --draw-capture-dir <dir> [--draw-replay-control] [--gpus n] [--json <path>]\n"
        "  vultra_bench --translation-depth-replay-gate --draw-capture-dir <dir> [--gpus n] [--json <path>]\n"
        "  vultra_bench --translation-atlas-replay --draw-capture-dir <dir> [--draw-replay-control|--atlas-perturb-srv1] [--gpus n] [--json <path>]\n"
        "  vultra_bench --translation-atlas-replay-gate --draw-capture-dir <dir> [--gpus n] [--json <path>]\n"
        "  vultra_bench --translation-atlyss-preview --draw-capture-dir <dir> [--draw-replay-control] [--gpus n] [--json <path>]\n"
        "  vultra_bench --translation-atlyss-preview-gate --draw-capture-dir <dir> [--gpus n] [--json <path>]\n"
        "  vultra_bench --translation-stencil-replay --draw-capture-dir <dir> [--stencil-replay-seed] [--stencil-replay-force-fail] [--gpus n] [--json <path>]\n"
        "  vultra_bench --translation-stencil-replay-gate --draw-capture-dir <dir> [--stencil-replay-seed] [--gpus n] [--json <path>]\n"
        "  vultra_bench --translation-mrt-replay --draw-capture-dir <dir> [--draw-replay-control] [--gpus n] [--json <path>]\n"
        "  vultra_bench --translation-instanced-replay --draw-capture-dir <dir> [--instanced-replay-instances n] [--instanced-replay-start n] [--instanced-replay-index-count n] [--instanced-replay-vertex-count n] [--gpus n] [--json <path>]\n"
        "  vultra_bench --translation-mrt-replay-gate --draw-capture-dir <dir> [--gpus n] [--json <path>]\n"
        "  vultra_bench --stencil-readback-probe [--stencil-readback-value 0x5A] [--stencil-readback-warp] [--width n] [--height n] [--json <path>]\n"
        "  vultra_bench --translation-vgir --draw-capture-dir <dir> [--json <path>]\n"
        "  vultra_bench --translation-frame-validate --draw-capture-dir <dir> [--json <path>]\n"
        "  vultra_bench --translation-frame-sequence --draw-capture-dir <dir> [--draw-replay-external-backend --draw-replay-shader-dir <dir>] [--frame-sequence-image <bmp>] [--json <path>]\n"
        "  vultra_bench --translation-live-shared --draw-capture-dir <dir> [--draw-replay-external-backend --draw-replay-shader-dir <dir>] [--translation-live-shared-flag] [--gpus n] [--json <path>]\n"
        "  vultra_bench --translation-render-present [--json <path>]\n"
        "  vultra_bench --present-distributed [--width n] [--height n] [--json <path>]\n"
        "  vultra_bench --present-loop [--frames n] [--fps n] [--recreate-every n] [--json <path>]\n"
        "  vultra_bench --present-afr [--gpus 0,1] [--afr-unique-frames n] [--frames n] [--fps n] [--json <path>]\n"
        "  vultra_bench --present-captured-afr --frame-capture-dir <dir> [--gpus 0,1] [--frames n] [--fps n] [--json <path>]\n"
        "  vultra_bench --scheduler-plan --scheduler-throughput a,b [--scheduler-link a,b] [--scheduler-latency a,b] [--gpus 0,1] [--json <path>]\n"
        "  vultra_bench --benchmark all|compute|render [options]\n"
        "\n"
        "Options:\n"
        "  --width <pixels>       Image width (default 3840)\n"
        "  --height <pixels>      Image height (default 2160)\n"
        "  --iterations <n>       Measured iterations (default 5; ignored by --present-distributed)\n"
        "  --passes <n>           Shader passes for both workloads (compatibility alias)\n"
        "  --compute-passes <n>   Compute shader passes (default 128)\n"
        "  --render-passes <n>    Render shader passes (default 32)\n"
        "  --layers <n>           Render layers (default 48)\n"
        "  --seed <n>             Deterministic seed (default 0x1337)\n"
        "  --bridge-capabilities  Query external-memory/semaphore support (read-only)\n"
        "  --bridge-transfer      Export/import a Win32 handle and compare with CPU staging\n"
        "  --bridge-same-device   Required: OPAQUE_WIN32 is same-physical-device only\n"
        "  --bridge-host          Host-staged cross-device buffer transfer (valid fallback)\n"
        "  --bridge-host-memory   Shared host memory via VK_EXT_external_memory_host\n"
        "  --bridge-peer-d3d12    D3D12 cross-adapter shared-texture probe\n"
        "  --bridge-d3d11-texture D3D11 shared Texture2D imported into Vulkan (same adapter)\n"
        "  --bridge-d3d11-texture-typeless  Same, with a typeless D3D11 target imported as UNORM\n"
        "  --bridge-d3d11-texture-upload  Same, but upload a host-memory gradient instead of clearing\n"
        "  --bridge-peer-vram     CUDA peer-VRAM capability/transfer probe\n"
        "  --translation-probe    Read-only D3D11/DXGI/D3D12/OpenGL capability probe\n"
        "  --translation-passthrough  Opt-in D3D11 proxy pass-through device-creation probe\n"
        "  --translation-present  Windowed D3D11 swapchain clear/readback/present probe\n"
        "  --translation-adapters Read-only DXGI adapter enumeration\n"
        "  --translation-features Opt-in D3D11/D3D12/OpenGL feature-level probe\n"
        "  --translation-d3d9-capture  Capture one indexed D3D9 draw into --draw-capture-dir\n"
        "  --translation-d3d9-shader   Translate a D3D9 shader file (--d3d9-shader-file, --d3d9-shader-stage vs|ps)\n"
        "  --translation-sample   Shader-driven D3D11 pass-through sample through the proxy\n"
        "  --translation-swapchain  Multi-present/resize swapchain interception probe\n"
        "  --translation-present1   Same probe using IDXGISwapChain1::Present1\n"
        "  --translation-dxgi-factory  CreateSwapChainForHwnd through a DXGI factory proxy\n"
        "  --translation-app-capture   Run a standalone D3D11 app through the staged proxies\n"
        "  --translation-game-capture  Run a real game through the staged proxies and capture frames\n"
        "  --translation-game-shaders  Run a real game and capture its DXBC shader inventory\n"
        "  --translation-shader        Capture the standalone app's HLSL/DXBC, compile SPIR-V and render it\n"
        "  --translation-game-shader   Use captured game DXBC VS/PS as the D3D11 reference; render translated SPIR-V\n"
        "  --game-shader-backend       Translate captured DXBC through VULTRA_DXBC_SPIRV_BACKEND (assumes dxbc-spirv main/cb0/cb1 output)\n"
        "  --translation-draw-replay   Replay a captured real-game D3D11 draw through Vulkan and compare RTVs\n"
        "  --translation-depth-replay  Replay a captured depth-tested draw through Vulkan and compare RTVs\n"
        "  --translation-depth-replay-gate  Require an exact depth replay with zero Vulkan validation errors\n"
        "  --translation-atlas-replay  Replay a captured two-SRV UI text draw through Vulkan and compare RTVs\n"
        "  --translation-atlas-replay-gate  Require an exact two-SRV atlas replay with zero validation errors\n"
        "  --translation-atlyss-preview  Replay the six-VS-CB ATLYSS character preview through Vulkan\n"
        "  --translation-atlyss-preview-gate  Require an exact six-CB preview replay with zero validation errors\n"
        "  --translation-stencil-replay  Replay a captured stencil-only pass and compare stencil contents\n"
        "  --translation-stencil-replay-gate  Require an exact stencil replay with zero validation errors\n"
        "  --stencil-replay-seed       Accept a static captured stencil and validate the captured state with 16/17/1 bands\n"
        "  --stencil-replay-force-fail Force NEVER comparison (negative control; replay mode only)\n"
        "  --translation-mrt-replay    Replay the synthetic 2/3/4-target MRT capture and compare every target\n"
        "  --translation-instanced-replay  Replay the synthetic DrawInstanced/DrawIndexedInstanced(Indirect) capture and compare the RTV\n"
        "  --instanced-replay-instances <n>  Override the replay instance count (expected-mismatch control)\n"
        "  --instanced-replay-start <n>      Override StartInstance (equivalence control)\n"
        "  --instanced-replay-index-count <n>  Override indexCount in an indirect capture (expected-mismatch control)\n"
        "  --instanced-replay-vertex-count <n>  Override vertexCount in a non-indexed indirect capture (expected-mismatch control)\n"
        "  --translation-mrt-replay-gate  Require an exact 2/3/4-target MRT replay with zero validation errors\n"
        "  --stencil-readback-probe    Clear a synthetic D32S8 texture and verify the proxy readback sees nonzero stencil\n"
        "  --stencil-readback-value <n> Stencil clear value for the probe (0-255, default 0x5A)\n"
        "  --stencil-readback-warp     Use the WARP D3D11 device for the probe\n"
        "  --translation-vgir          Build a single-draw VGIR dependency graph from a captured draw\n"
        "  --translation-frame-validate  Validate a frame-range capture (draw order and rtv before/after chain)\n"
        "  --translation-frame-sequence  Replay a validated frame-range capture draw by draw through Vulkan\n"
        "  --frame-sequence-image <bmp>  Export the final replay image as a 32-bit BMP\n"
        "  --draw-replay-image <bmp>   Export the replayed draw image as a 32-bit BMP\n"
        "  --frame-sequence-multi-group  Replay interleaved targets with per-resource color/depth feeds\n"
        "  --translation-live-shared  ABI-3+ live-shared round trip and negative-input harness (one DXGI adapter; external shaders and GPU flag optional)\n"
        "  --draw-capture-dir <dir>    Directory produced by VULTRA_DRAW_FULL_DIR/VULTRA_DRAW_FULL_INDEX, or a VULTRA_DRAW_FULL_RANGE frame capture\n"
        "  --draw-replay-external-backend  Translate the captured draw's DXBC through the external backend (draw/sequence/live-shared)\n"
        "  --translation-live-shared-flag  ABI-4+ GPU flag test: expect 1 for the correct checksum and 0 for a wrong one\n"
        "  --translation-live-shared-depth  Run only the ABI-7 live depth case (color/flag/before/KMT depth textures)\n"
        "  --draw-replay-shader-dir <dir>  Shader inventory directory (manifest.txt + shader_N_*.dxbc)\n"
        "  --draw-replay-tiles <n>     Split the draw into n row bands across --gpus indices and compose\n"
        "  --draw-replay-tiles-sequential  Render split-frame bands one after another (default is parallel)\n"
        "  --draw-replay-edge-tolerance  Accept mismatches only on rendered-color edges (documented rasterizer tie-break)\n"
        "  --draw-replay-interpolation-tolerance  Also accept interpolation ties between adjacent colors\n"
        "  --draw-replay-control       Use the deliberately wrong control pixel shader (expected mismatch)\n"
        "  --atlas-perturb-srv1        Zero the captured second PS SRV (expected mismatch)\n"
        "  --draw-replay-perturb-texture  Replace the captured texture with magenta (expected mismatch)\n"
        "  --draw-replay-perturb-ubo   Halve a captured VS matrix element (expected mismatch)\n"
        "  --translation-render-present  Same, then present the translated frame and validate readback\n"
        "  --game-exe <path>           Game executable for capture or shader extraction\n"
        "  --game-vs-dxbc <path>       Optional captured game DXBC vertex shader for translation\n"
        "  --game-ps-dxbc <path>       Captured game DXBC pixel shader for translation\n"
        "  --game-args <args>          Optional game args (capture/shader modes)\n"
        "      The game capture stages proxies into the game directory and force-terminates\n"
        "      the game after >=10 captured frames or a 30-second timeout (unsaved progress\n"
        "      is lost). If the harness crashes or\n"
        "      is interrupted, proxies may remain; the next run removes stale copies that\n"
        "      match the Vultra proxy binaries.\n"
        "  --present-distributed  Compose one distributed frame and present it in a Vulkan window\n"
        "  --present-loop         Continuous paced presentation of a distributed frame\n"
        "  --present-afr          Alternate deterministic frames across two GPUs, validate and present\n"
        "  --present-captured-afr Present real consecutive captured frames across two GPUs\n"
        "  --frame-capture-dir <dir> Directory written by VULTRA_PROXY_CAPTURE_DIR\n"
        "  --captured-afr-force-fallback  Force the temporal single-GPU fallback path\n"
        "  --captured-afr-force-gpu-fallback  Fail secondary round-trips to exercise per-frame fallback\n"
        "  --captured-afr-max-changed <pct> Temporal changed-pixel threshold (default 25)\n"
        "  --captured-afr-max-delta <n>  Temporal channel-delta threshold (default 192)\n"
        "  --afr-unique-frames <n> Unique AFR frames to render before the paced presentation (default 8)\n"
        "  --afr-force-fallback   Corrupt secondary frames to exercise the primary-reference fallback path\n"
        "  --scheduler-plan       Evaluate the transfer-aware cost model and hysteresis (no GPU work)\n"
        "  --scheduler-cost-model Use measured throughput + supplied link rates to plan the render benchmark\n"
        "  --scheduler-enforce    With --scheduler-cost-model, skip distributed when the model selects single\n"
        "  --scheduler-throughput a,b  Measured per-GPU workload units/ms (required)\n"
        "  --scheduler-link a,b   Measured per-GPU host transfer MiB/s (0 = unknown; benchmark omits for in-run calibration)\n"
        "  --scheduler-latency a,b  Per-GPU fixed link latency in ms (default 0)\n"
        "  --scheduler-target <t> balanced|max-fps|lowest-latency|low-power|max-utilization\n"
        "  --scheduler-primary <n> Device label for the single-GPU plan/primary (default first selected)\n"
        "  --scheduler-total-rows <n>  Frame rows to partition (default 2160)\n"
        "  --scheduler-frames <n> Simulated frames for hysteresis (default 60)\n"
        "  --scheduler-work-per-row <n>  Work units per row (default 1; use the same unit as throughput)\n"
        "  --scheduler-output-mib-per-row <n>  Output MiB per row (default width*4/1MiB)\n"
        "  --scheduler-sync-ms <n>  Fixed per-GPU synchronization cost (default 0.05)\n"
        "  --scheduler-compose-ms <n>  Distributed composition cost (default 0.3)\n"
        "  --scheduler-work-variation <f>  Simulated work variation, 0..5 (default 0.25)\n"
        "  --scheduler-switch-margin <f>  Required predicted gain to switch (default 0.08)\n"
        "  --scheduler-confirm-frames <n>  Consecutive confirmations before switching (default 3, min 2)\n"
        "  --scheduler-cooldown <n>  Frames to hold after a switch (default 30, min 1)\n"
        "  --frames <n>           Presentation loop frames (default 120)\n"
        "  --fps <n>              Presentation loop target FPS (default 60)\n"
        "  --recreate-every <n>   Recreate the loop swapchain every n frames (default 0)\n"
        "  --resize-at <n>        Diagnostic: resize the loop window at frame n\n"
        "  --resize-back-at <n>   Diagnostic: restore the loop window size at frame n\n"
        "  --resize-width <n>     Diagnostic resize width (default: base width)\n"
        "  --resize-height <n>    Diagnostic resize height (default: base height)\n"
        "  --gpus <a,b>           GPU indices for bridge modes (default: first two usable;\n"
        "                         --bridge-d3d11-texture accepts one index, default 0;\n"
        "                         draw replay accepts one index into the usable Vulkan GPU list;\n"
        "                         --translation-live-shared uses one DXGI adapter index, default 0)\n"
        "  --single-only          Disable the multi-GPU run\n"
        "  --validation           Enable Vulkan validation / D3D12 debug layer when available\n"
        "  --json <path>          Write the JSON report to this path\n"
        "  --quick                Preset: 1920x1080, 3 iterations, 32/16 passes, 16 layers\n"
        "                         (overrides explicit workload size/pass/layer options;\n"
        "                         --present-distributed uses 1920x1080 and one frame)\n"
        "  --verbose              Debug logging\n"
        "  --help                 Show this help\n"
        "\n"
        "Exit codes: 0 success (or verified CPU fallback for bridge-transfer), 2 initialization, "
        "setup or report-write error, 3 validation failure, incomplete distributed run, failed "
        "bridge-transfer probe, failed shared-texture probe, a translation pass-through/present "
        "mismatch, a feature-level probe failure, or DXGI adapter enumeration failure.\n";
}

std::optional<uint32_t> ParseU32(const std::string& text, uint32_t maximum) {
    try {
        size_t consumed = 0;
        const unsigned long value = std::stoul(text, &consumed, 0);
        if (consumed != text.size() || value > maximum) return std::nullopt;
        return static_cast<uint32_t>(value);
    } catch (...) {
        return std::nullopt;
    }
}

std::optional<double> ParseDouble(const std::string& text) {
    try {
        size_t consumed = 0;
        const double value = std::stod(text, &consumed);
        if (consumed != text.size() || !std::isfinite(value)) return std::nullopt;
        return value;
    } catch (...) {
        return std::nullopt;
    }
}

bool ParseDoubleList(const std::string& text, std::vector<double>* result) {
    if (result == nullptr || text.empty()) return false;
    result->clear();
    size_t start = 0;
    while (start <= text.size()) {
        const size_t comma = text.find(',', start);
        const std::string token =
            text.substr(start, comma == std::string::npos ? std::string::npos
                                                          : comma - start);
        if (token.empty()) return false;
        const auto value = ParseDouble(token);
        if (!value) return false;
        result->push_back(*value);
        if (comma == std::string::npos) break;
        start = comma + 1;
    }
    return !result->empty();
}

std::filesystem::path UniqueReportPath(const std::string& prefix) {
    const auto directory = vultra::paths::BenchmarkDir();
    const std::string stem = prefix + vultra::paths::TimestampForFilename();
    std::filesystem::path path = directory / (stem + ".json");
    for (int suffix = 1; vultra::platform::FileExists(path) && suffix < 1000; ++suffix) {
        path = directory / (stem + "-" + std::to_string(suffix) + ".json");
    }
    return path;
}

bool ParseGpuList(const std::string& text, std::vector<uint32_t>* result, std::string* error) {
    if (!result) return false;
    result->clear();
    if (text.empty()) {
        if (error) *error = "GPU list is empty";
        return false;
    }
    size_t start = 0;
    while (start <= text.size()) {
        const size_t comma = text.find(',', start);
        const std::string token = text.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
        if (token.empty()) {
            if (error) *error = "GPU list contains an empty entry";
            return false;
        }
        const auto value = ParseU32(token, 1023);
        if (!value) {
            if (error) *error = "invalid GPU index '" + token + "'";
            return false;
        }
        if (std::find(result->begin(), result->end(), *value) != result->end()) {
            if (error) *error = "GPU index " + std::to_string(*value) + " is listed more than once";
            return false;
        }
        result->push_back(*value);
        if (comma == std::string::npos) break;
        start = comma + 1;
    }
    return !result->empty();
}

void PrintGpuDetails(const vultra::gpu::GpuInfo& gpu) {
    std::printf("[%u] %s\n", gpu.index, gpu.name.c_str());
    std::printf("    Vendor    : %s (0x%04x)  Type: %s\n", gpu.vendor_name.c_str(), gpu.vendor_id,
                gpu.device_type_name.c_str());
    std::printf("    API / drv : Vulkan %s / %s (%s %s)\n", gpu.ApiVersionString().c_str(),
                gpu.DriverVersionString().c_str(), gpu.driver_name.c_str(), gpu.driver_info.c_str());
    std::printf("    Memory    : %s device-local (%llu heaps)\n", gpu.MemorySummary().c_str(),
                static_cast<unsigned long long>(gpu.heaps.size()));
    std::printf("    PCI       : %s   UUID: %s\n", gpu.PciSummary().c_str(), gpu.UuidString().c_str());
    std::printf("    Groups    : %s%s\n", gpu.GroupSummary().c_str(),
                gpu.supports_device_group ? " (multi-device group)" : " (independent device)");
    for (const auto& family : gpu.queue_families) {
        std::string flags;
        if (family.flags & VK_QUEUE_GRAPHICS_BIT) flags += "graphics ";
        if (family.flags & VK_QUEUE_COMPUTE_BIT) flags += "compute ";
        if (family.flags & VK_QUEUE_TRANSFER_BIT) flags += "transfer ";
        if (family.flags & VK_QUEUE_SPARSE_BINDING_BIT) flags += "sparse ";
        std::printf("    Queue %u   : %ux %s(timestamp bits %u)\n", family.index, family.queue_count, flags.c_str(),
                    family.timestamp_valid_bits);
    }
    std::printf("    Features  : external-memory-win32=%s external-semaphore-win32=%s memory-budget=%s "
                "timeline-semaphore=%s sync2=%s dynamic-rendering=%s descriptor-indexing=%s\n",
                gpu.supports_external_memory_win32 ? "yes" : "no",
                gpu.supports_external_semaphore_win32 ? "yes" : "no",
                gpu.supports_memory_budget ? "yes" : "no",
                gpu.supports_timeline_semaphore ? "yes" : "no",
                gpu.supports_synchronization2 ? "yes" : "no",
                gpu.supports_dynamic_rendering ? "yes" : "no",
                gpu.supports_descriptor_indexing ? "yes" : "no");
    std::printf("    Benchmark : %s\n\n", gpu.usable_for_benchmark() ? "usable" : "unusable (requires graphics+compute queues and timestamps)");
}

void PrintResult(const BenchmarkResult& result) {
    std::printf("[%s] %s\n", result.kind.c_str(), result.message.c_str());
    std::printf("    status=%s success=%s distributed=%s\n", result.status.c_str(), result.success ? "yes" : "no",
                result.distributed ? "yes" : "no");
    if (!result.single.executed) return;
    std::printf("    single: median %.2f ms (GPU %.2f, transfer %.2f), %.1f fps, checksum %s\n",
                result.single.median_wall_ms, result.single.median_gpu_ms, result.single.median_transfer_ms,
                result.single.Fps(), vultra::json::HexU64(result.single.checksum).c_str());
    if (result.multi.executed) {
        std::printf("    multi : median %.2f ms (GPU %.2f, transfer %.2f), %.1f fps, checksum %s, compose %.2f ms\n",
                    result.multi.median_wall_ms, result.multi.median_gpu_ms, result.multi.median_transfer_ms,
                    result.multi.Fps(), vultra::json::HexU64(result.multi.checksum).c_str(), result.multi.compose_ms);
        std::printf("    speedup: %.2fx; mismatched pixels: %llu\n", result.speedup,
                    static_cast<unsigned long long>(result.mismatched_pixels));
        std::printf("    weights:");
        for (const double weight : result.weights) std::printf(" %.3f", weight);
        std::printf("\n");
        for (const auto& tile : result.tiles) {
            std::printf("    GPU %u rows [%u, %u) = %u rows\n", tile.gpu_index, tile.row_start,
                        tile.row_start + tile.row_count, tile.row_count);
        }
    } else {
        std::printf("    multi : skipped\n");
    }
    if (result.scheduler_used) {
        std::printf("    scheduler: target=%s selected=%s single=%.2f ms distributed=%.2f ms improvement=%+.1f%%%s\n",
                    result.scheduler_target.c_str(),
                    result.scheduler_selected_distributed ? "distributed"
                                                          : "single-gpu",
                    result.scheduler_single_ms, result.scheduler_distributed_ms,
                    result.scheduler_improvement * 100.0,
                    result.scheduler_skipped ? " (enforced single)" : "");
        std::printf("    scheduler reason: %s\n",
                    result.scheduler_reason.c_str());
    }
    std::printf("\n");
}

struct SchedulerPlanOptions {
    std::vector<double> throughput;
    std::vector<double> link;
    std::vector<double> latency;
    std::vector<uint32_t> gpu_indices;
    uint32_t total_rows = 2160;
    uint32_t frames = 60;
    double work_per_row = 0.0;
    double output_per_row = -1.0;
    double sync_ms = 0.05;
    double compose_ms = 0.3;
    double variation = 0.25;
    double switch_margin = 0.08;
    uint32_t confirm_frames = 3;
    uint32_t cooldown = 30;
    vultra::sched::Target target = vultra::sched::Target::Balanced;
    uint32_t primary_gpu = vultra::sched::kAutoPrimaryGpu;
    std::string json_path;
};

int RunSchedulerPlan(const std::vector<vultra::gpu::GpuInfo>& gpu_list,
                     const SchedulerPlanOptions& options) {
    std::vector<uint32_t> selected = options.gpu_indices;
    if (selected.empty()) {
        for (uint32_t i = 0; i < gpu_list.size(); ++i) selected.push_back(i);
    }
    for (const uint32_t index : selected) {
        if (index >= gpu_list.size()) {
            std::cerr << "requested GPU index " << index << " is not usable\n";
            return 2;
        }
    }
    for (size_t i = 0; i < selected.size(); ++i) {
        for (size_t j = 0; j < i; ++j) {
            if (selected[j] == selected[i]) {
                std::cerr << "--gpus must not contain duplicate indices\n";
                return 2;
            }
        }
    }
    if (options.primary_gpu != vultra::sched::kAutoPrimaryGpu &&
        std::find(selected.begin(), selected.end(), options.primary_gpu) ==
            selected.end()) {
        std::cerr << "--scheduler-primary must be one of the selected GPUs\n";
        return 2;
    }
    if (options.throughput.size() != selected.size()) {
        std::cerr << "--scheduler-throughput needs one value per selected GPU\n";
        return 2;
    }
    if (!options.link.empty() && options.link.size() != selected.size()) {
        std::cerr << "--scheduler-link needs one value per selected GPU\n";
        return 2;
    }
    if (!options.latency.empty() &&
        options.latency.size() != selected.size()) {
        std::cerr << "--scheduler-latency needs one value per selected GPU\n";
        return 2;
    }

    std::vector<vultra::sched::GpuCalibration> calibration;
    calibration.reserve(selected.size());
    for (size_t i = 0; i < selected.size(); ++i) {
        if (!(options.throughput[i] > 0.0)) {
            std::cerr << "--scheduler-throughput values must be positive\n";
            return 2;
        }
        vultra::sched::GpuCalibration gpu;
        gpu.gpu_index = selected[i];
        gpu.compute_units_per_ms = options.throughput[i];
        gpu.link_mib_per_s =
            options.link.empty() ? 0.0 : options.link[i];
        gpu.link_latency_ms =
            options.latency.empty() ? 0.0 : options.latency[i];
        if (gpu.link_mib_per_s < 0.0 || gpu.link_latency_ms < 0.0) {
            std::cerr << "link calibration must not be negative\n";
            return 2;
        }
        calibration.push_back(gpu);
    }

    vultra::sched::FrameWorkload workload;
    workload.total_rows = options.total_rows;
    workload.minimum_rows = 16;
    workload.work_units_per_row = options.work_per_row;
    workload.output_mib_per_row = options.output_per_row;
    workload.sync_ms = options.sync_ms;
    workload.compose_ms = options.compose_ms;

    vultra::sched::CostModelConfig model;
    model.target = options.target;
    model.primary_gpu = options.primary_gpu;
    const auto initial =
        vultra::sched::EvaluateSchedule(calibration, workload, model);

    vultra::sched::AdaptiveConfig adaptive;
    adaptive.confirm_frames = options.confirm_frames;
    adaptive.cooldown_frames = options.cooldown;
    adaptive.switch_margin = options.switch_margin;
    vultra::sched::AdaptiveState state;

    vultra::json::Value decisions(vultra::json::Value::Array{});
    uint32_t switch_count = 0;
    double minimum_predicted = 0.0;
    double maximum_predicted = 0.0;
    bool simulation_ok = initial.valid;
    for (uint32_t frame = 0; frame < options.frames; ++frame) {
        const double period =
            options.frames > 1 ? options.frames / 2.0 : 1.0;
        const double phase =
            2.0 * 3.14159265358979323846 *
            static_cast<double>(frame) / period;
        const double scale =
            std::max(0.01, 1.0 + options.variation * std::sin(phase));
        workload.work_units_per_row = options.work_per_row * scale;
        const auto evaluation =
            vultra::sched::EvaluateSchedule(calibration, workload, model);
        simulation_ok = simulation_ok && evaluation.valid;
        const auto decision = vultra::sched::UpdateAdaptiveSchedule(
            &state, evaluation, adaptive);
        if (decision.switched) ++switch_count;
        if (frame == 0) {
            minimum_predicted = decision.predicted_ms;
            maximum_predicted = decision.predicted_ms;
        } else {
            minimum_predicted =
                std::min(minimum_predicted, decision.predicted_ms);
            maximum_predicted =
                std::max(maximum_predicted, decision.predicted_ms);
        }

        vultra::json::Value entry;
        entry.MakeObject();
        entry.Set("frame", frame);
        entry.Set("work_scale", scale);
        entry.Set("candidate",
                  vultra::sched::StrategyName(
                      evaluation.distributed
                          ? vultra::sched::Strategy::Distributed
                          : vultra::sched::Strategy::SingleGpu));
        entry.Set("strategy", vultra::sched::StrategyName(decision.strategy));
        entry.Set("switched", decision.switched);
        entry.Set("held", decision.held);
        entry.Set("predicted_ms", decision.predicted_ms);
        entry.Set("single_gpu_ms", evaluation.single_gpu_ms);
        entry.Set("distributed_ms", evaluation.distributed_ms);
        entry.Set("improvement", evaluation.improvement);
        entry.Set("reason", decision.reason);
        decisions.Push(entry);
    }

    const auto strategy_of = [](bool distributed) {
        return distributed ? vultra::sched::Strategy::Distributed
                           : vultra::sched::Strategy::SingleGpu;
    };

    vultra::json::Value report;
    report.MakeObject();
    report.Set("schema", 2);
    report.Set("tool", "vultra_scheduler_plan");
    report.Set("success", simulation_ok && initial.valid);
    report.Set("build", vultra::BuildInfoSummary());
    report.Set("timestamp", vultra::bench::UtcTimestamp());
    report.Set("target", vultra::sched::TargetName(options.target));
    report.Set("primary_gpu", initial.primary_gpu);
    report.Set("primary_slot", initial.primary_slot);
    report.Set("gpu_count", static_cast<uint32_t>(selected.size()));
    report.Set("total_rows", options.total_rows);
    report.Set("frames", options.frames);
    report.Set("work_per_row", options.work_per_row);
    report.Set("output_mib_per_row", options.output_per_row);
    report.Set("sync_ms", options.sync_ms);
    report.Set("compose_ms", options.compose_ms);
    report.Set("work_variation", options.variation);
    report.Set("switch_margin", options.switch_margin);
    report.Set("confirm_frames", options.confirm_frames);
    report.Set("cooldown", options.cooldown);
    report.Set("single_gpu_ms", initial.single_gpu_ms);
    report.Set("distributed_ms", initial.distributed_ms);
    report.Set("selected_ms", initial.selected_ms);
    report.Set("improvement", initial.improvement);
    report.Set("recommended_strategy",
               vultra::sched::StrategyName(strategy_of(initial.distributed)));
    report.Set("adaptive_start_strategy",
               vultra::sched::StrategyName(
                   vultra::sched::Strategy::SingleGpu));
    report.Set("final_strategy",
               vultra::sched::StrategyName(state.strategy));
    report.Set("switch_count", switch_count);
    report.Set("minimum_predicted_ms", minimum_predicted);
    report.Set("maximum_predicted_ms", maximum_predicted);
    report.Set("plan_valid", initial.plan.valid);
    report.Set("reason", initial.reason);
    report.Set("error", initial.error);

    vultra::json::Value gpu_indices(vultra::json::Value::Array{});
    vultra::json::Value gpu_names(vultra::json::Value::Array{});
    vultra::json::Value throughputs(vultra::json::Value::Array{});
    vultra::json::Value links(vultra::json::Value::Array{});
    vultra::json::Value latencies(vultra::json::Value::Array{});
    for (size_t i = 0; i < selected.size(); ++i) {
        gpu_indices.Push(selected[i]);
        gpu_names.Push(gpu_list[selected[i]].name);
        throughputs.Push(calibration[i].compute_units_per_ms);
        links.Push(calibration[i].link_mib_per_s);
        latencies.Push(calibration[i].link_latency_ms);
    }
    report.Set("gpu_indices", gpu_indices);
    report.Set("gpu_names", gpu_names);
    report.Set("throughput", throughputs);
    report.Set("link_mib_per_s", links);
    report.Set("link_latency_ms", latencies);

    vultra::json::Value costs(vultra::json::Value::Array{});
    for (const auto& cost : initial.costs) {
        vultra::json::Value entry;
        entry.MakeObject();
        entry.Set("gpu_index", cost.gpu_index);
        entry.Set("calibration_slot", cost.calibration_slot);
        entry.Set("rows", cost.row_count);
        entry.Set("compute_ms", cost.compute_ms);
        entry.Set("transfer_ms", cost.transfer_ms);
        entry.Set("sync_ms", cost.sync_ms);
        entry.Set("total_ms", cost.total_ms);
        costs.Push(entry);
    }
    report.Set("costs", costs);

    vultra::json::Value assignments(vultra::json::Value::Array{});
    for (const auto& tile : initial.assignments) {
        vultra::json::Value entry;
        entry.MakeObject();
        entry.Set("gpu_index", tile.gpu_index);
        entry.Set("calibration_slot", tile.calibration_slot);
        entry.Set("row_start", tile.row_start);
        entry.Set("row_count", tile.row_count);
        assignments.Push(entry);
    }
    report.Set("assignments", assignments);
    report.Set("decisions", decisions);
    report.Set("note",
               "Deterministic cost-model evaluation from supplied calibration. "
               "No GPU work is executed; link and throughput values must be "
               "measured separately.");
    const std::string serialized = vultra::json::Serialize(report, true);

    const auto path = options.json_path.empty()
                          ? UniqueReportPath("scheduler-plan-")
                          : std::filesystem::path(
                                vultra::platform::WideFromUtf8(options.json_path));
    if (!vultra::platform::WriteTextFile(path, serialized)) {
        std::cerr << "Failed to write scheduler plan report: "
                  << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
        return 2;
    }

    std::printf("Scheduler plan: target=%s gpus=%u\n",
                vultra::sched::TargetName(options.target),
                static_cast<unsigned>(selected.size()));
    std::printf("  single %.3f ms; distributed %.3f ms; improvement %.1f%%\n",
                initial.single_gpu_ms, initial.distributed_ms,
                initial.improvement * 100.0);
    std::printf("  initial=%s final=%s switches=%u\n",
                vultra::sched::StrategyName(
                    strategy_of(initial.distributed)),
                vultra::sched::StrategyName(state.strategy), switch_count);
    std::printf("  reason: %s\n", initial.reason.c_str());
    if (!simulation_ok || !initial.valid) {
        std::printf("  error: %s\n", initial.error.c_str());
    }
    std::printf("Scheduler report: %s\n",
                vultra::platform::Utf8FromWide(path.wstring()).c_str());
    return simulation_ok && initial.valid ? 0 : 3;
}

int RunSteamScan(const std::string& json_path) {
    const auto discovery =
        vultra::launcher::DiscoverSteamLibraryFromRegistry();
    vultra::json::Value report;
    report.MakeObject();
    report.Set("schema", 1);
    report.Set("tool", "vultra_steam_scan");
    report.Set("success", discovery.steam_found);
    report.Set("build", vultra::BuildInfoSummary());
    report.Set("timestamp", vultra::bench::UtcTimestamp());
    report.Set("steam_found", discovery.steam_found);
    report.Set("steam_root",
               vultra::platform::Utf8FromWide(discovery.steam_root.wstring()));
    vultra::json::Value roots(vultra::json::Value::Array{});
    for (const auto& root : discovery.library_roots) {
        roots.Push(vultra::platform::Utf8FromWide(root.wstring()));
    }
    report.Set("library_roots", roots);
    vultra::json::Value games(vultra::json::Value::Array{});
    for (const auto& game : discovery.games) {
        vultra::json::Value entry;
        entry.MakeObject();
        entry.Set("app_id", game.app_id);
        entry.Set("name", game.name);
        entry.Set("executable",
                  vultra::platform::Utf8FromWide(game.executable.wstring()));
        entry.Set("install_dir",
                  vultra::platform::Utf8FromWide(game.install_dir.wstring()));
        games.Push(entry);
    }
    report.Set("games", games);
    report.Set("manifest_count", discovery.manifest_count);
    report.Set("apps_with_executable", discovery.apps_with_executable);
    report.Set("shared_executable_count", discovery.shared_executable_count);
    vultra::json::Value warnings(vultra::json::Value::Array{});
    for (const auto& warning : discovery.warnings) warnings.Push(warning);
    report.Set("warnings", warnings);

    std::printf("Steam scan: %s\n",
                discovery.steam_found ? "found" : "not found");
    if (discovery.steam_found) {
        std::printf("  root: %s\n",
                    vultra::platform::Utf8FromWide(
                        discovery.steam_root.wstring())
                        .c_str());
        std::printf("  libraries: %u; manifests: %u; apps with exe: %u; unique games: %u; shared: %u; warnings: %u\n",
                    static_cast<unsigned>(discovery.library_roots.size()),
                    discovery.manifest_count,
                    discovery.apps_with_executable,
                    static_cast<unsigned>(discovery.games.size()),
                    discovery.shared_executable_count,
                    static_cast<unsigned>(discovery.warnings.size()));
        for (const auto& game : discovery.games) {
            std::printf("  [%s] %s\n", game.app_id.c_str(),
                        game.name.c_str());
        }
        for (const auto& warning : discovery.warnings) {
            std::printf("  warning: %s\n", warning.c_str());
        }
    }
    const auto path = json_path.empty()
                          ? UniqueReportPath("steam-scan-")
                          : std::filesystem::path(
                                vultra::platform::WideFromUtf8(json_path));
    if (!vultra::platform::WriteTextFile(
            path, vultra::json::Serialize(report, true))) {
        std::cerr << "Failed to write Steam scan report\n";
        return 2;
    }
    std::printf("Steam scan report: %s\n",
                vultra::platform::Utf8FromWide(path.wstring()).c_str());
    return discovery.steam_found ? 0 : 3;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    std::vector<std::string> args;
    args.reserve(static_cast<size_t>(argc));
    for (int i = 1; i < argc; ++i) args.push_back(vultra::platform::Utf8FromWide(argv[i]));

    bool list_gpus = false;
    bool scan_steam = false;
    bool bridge_capabilities = false;
    bool bridge_transfer = false;
    bool bridge_host = false;
    bool bridge_host_memory = false;
    bool bridge_peer_d3d12 = false;
    bool bridge_d3d11_texture = false;
    bool bridge_d3d11_texture_typeless = false;
    bool bridge_d3d11_texture_upload = false;
    bool bridge_d3d11_handoff = false;
    int bridge_render_gpu = -1;
    bool bridge_peer_vram = false;
    bool translation_probe = false;
    bool translation_passthrough = false;
    bool translation_present = false;
    bool translation_adapters = false;
    bool translation_features = false;
    bool translation_d3d9_capture = false;
    bool translation_d3d9_shader = false;
    std::string d3d9_shader_file;
    bool d3d9_shader_pixel = false;
    bool translation_sample = false;
    bool translation_swapchain = false;
    bool translation_present1 = false;
    bool translation_dxgi_factory = false;
    bool translation_app_capture = false;
    bool translation_game_capture = false;
    bool translation_game_shaders = false;
    bool translation_shader = false;
    bool translation_game_shader = false;
    bool game_shader_backend = false;
    bool translation_draw_replay = false;
    bool draw_replay_external = false;
    uint32_t draw_replay_tiles = 1;
    bool draw_replay_tiles_sequential = false;
    bool draw_replay_edge_tolerance = false;
    bool draw_replay_interpolation_tolerance = false;
    bool translation_depth_replay = false;
    bool translation_depth_replay_gate = false;
    bool translation_atlas_replay = false;
    bool translation_atlas_replay_gate = false;
    bool translation_atlyss_preview = false;
    bool translation_atlyss_preview_gate = false;
    bool translation_stencil_replay = false;
    bool translation_stencil_replay_gate = false;
    bool translation_mrt_replay = false;
    bool translation_mrt_replay_gate = false;
    bool translation_instanced_replay = false;
    bool instanced_replay_instances_set = false;
    bool instanced_replay_start_set = false;
    bool instanced_replay_index_count_set = false;
    bool instanced_replay_vertex_count_set = false;
    int instanced_replay_instances = -1;
    int instanced_replay_start = -1;
    int instanced_replay_index_count = -1;
    int instanced_replay_vertex_count = -1;
    bool stencil_replay_force_fail = false;
    bool stencil_replay_seed = false;
    bool stencil_readback_probe = false;
    bool stencil_readback_warp = false;
    bool stencil_readback_value_set = false;
    uint32_t stencil_readback_value = 0x5A;
    bool translation_vgir = false;
    bool translation_frame_validate = false;
    bool translation_frame_sequence = false;
    bool translation_live_shared = false;
    std::string live_shared_chain_dir;
    std::string live_shared_chain_dir2;
    std::string live_shared_chain_dir3;
    std::string live_shared_chain_dir4;
    std::string live_shared_chain_dir5;
    int live_shared_second_gpu = -1;
    bool translation_live_shared_flag = false;
    bool translation_live_shared_depth = false;
    bool translation_live_shared_poison_before = false;
    bool translation_live_shared_reference = false;
    bool draw_replay_control = false;
    bool atlas_perturb_srv1 = false;
    bool draw_replay_perturb_texture = false;
    bool draw_replay_perturb_ubo = false;
    bool translation_render_present = false;
    std::string game_vs_dxbc;
    std::string game_ps_dxbc;
    std::string draw_capture_dir;
    std::string draw_replay_shader_dir;
    std::string game_exe;
    std::string game_args;
    bool present_distributed = false;
    bool present_loop = false;
    bool present_afr = false;
    bool present_captured_afr = false;
    bool afr_force_fallback = false;
    bool afr_unique_frames_set = false;
    uint32_t afr_unique_frames = 8;
    std::string frame_capture_dir;
    bool captured_afr_force_fallback = false;
    bool captured_afr_force_gpu_fallback = false;
    bool captured_afr_options_set = false;
    uint32_t captured_afr_max_changed = 25;
    uint32_t captured_afr_max_delta = 192;
    bool scheduler_plan = false;
    bool scheduler_options_set = false;
    bool scheduler_simulator_options_set = false;
    bool scheduler_cost_model = false;
    bool scheduler_enforce = false;
    std::vector<double> scheduler_throughput;
    std::vector<double> scheduler_link;
    std::vector<double> scheduler_latency;
    uint32_t scheduler_total_rows = 2160;
    uint32_t scheduler_frames = 60;
    double scheduler_work_per_row = 1.0; // workload units per row
    double scheduler_output_per_row = -1.0; // default derived from width
    double scheduler_sync_ms = 0.05;
    double scheduler_compose_ms = 0.3;
    double scheduler_variation = 0.25;
    double scheduler_switch_margin = 0.08;
    uint32_t scheduler_confirm_frames = 3;
    uint32_t scheduler_cooldown = 30;
    vultra::sched::Target scheduler_target =
        vultra::sched::Target::Balanced;
    uint32_t scheduler_primary = vultra::sched::kAutoPrimaryGpu;
    bool loop_frames_set = false;
    uint32_t loop_frames = 120;
    uint32_t loop_fps = 60;
    uint32_t loop_recreate_every = 0;
    uint32_t loop_resize_at = 0;
    uint32_t loop_resize_back_at = 0;
    uint32_t loop_resize_width = 0;
    uint32_t loop_resize_height = 0;
    bool width_set = false;
    bool height_set = false;
    bool bridge_same_device = false;
    bool validation = false;
    bool verbose = false;
    bool quick = false;
    bool benchmark_requested = false;
    std::string benchmark = "all";
    std::string json_path;
    std::string frame_sequence_image;
    std::string draw_replay_image;
    bool frame_sequence_multi_group = false;
    BenchmarkOptions options;

    for (size_t i = 0; i < args.size(); ++i) {
        const std::string& arg = args[i];
        auto value = [&](const char* name) -> std::optional<std::string> {
            if (i + 1 >= args.size()) return std::nullopt;
            (void)name;
            return args[++i];
        };
        if (arg == "--help" || arg == "-h") {
            PrintUsage();
            return 0;
        }
        if (arg == "--list-gpus") {
            list_gpus = true;
            continue;
        }
        if (arg == "--scan-steam") {
            scan_steam = true;
            continue;
        }
        if (arg == "--bridge-capabilities") {
            bridge_capabilities = true;
            continue;
        }
        if (arg == "--bridge-transfer") {
            bridge_transfer = true;
            continue;
        }
        if (arg == "--bridge-host") {
            bridge_host = true;
            continue;
        }
        if (arg == "--bridge-host-memory") {
            bridge_host_memory = true;
            continue;
        }
        if (arg == "--bridge-peer-d3d12") {
            bridge_peer_d3d12 = true;
            continue;
        }
        if (arg == "--bridge-d3d11-texture") {
            bridge_d3d11_texture = true;
            continue;
        }
        if (arg == "--bridge-d3d11-texture-upload") {
            bridge_d3d11_texture = true;
            bridge_d3d11_texture_upload = true;
            continue;
        }
        if (arg == "--bridge-d3d11-handoff") {
            bridge_d3d11_texture = true;
            bridge_d3d11_texture_upload = true;
            bridge_d3d11_handoff = true;
            continue;
        }
        if (arg == "--bridge-render-gpu") {
            const auto v = value("bridge-render-gpu");
            if (!v) { std::cerr << "--bridge-render-gpu requires an index\n"; return 2; }
            bridge_render_gpu = std::atoi(v->c_str());
            continue;
        }
        if (arg == "--bridge-d3d11-texture-typeless") {
            bridge_d3d11_texture = true;
            bridge_d3d11_texture_typeless = true;
            continue;
        }
        if (arg == "--bridge-peer-vram") {
            bridge_peer_vram = true;
            continue;
        }
        if (arg == "--translation-probe") {
            translation_probe = true;
            continue;
        }
        if (arg == "--translation-passthrough") {
            translation_passthrough = true;
            continue;
        }
        if (arg == "--translation-present") {
            translation_present = true;
            continue;
        }
        if (arg == "--translation-adapters") {
            translation_adapters = true;
            continue;
        }
        if (arg == "--translation-features") {
            translation_features = true;
            continue;
        }
        if (arg == "--translation-d3d9-shader") {
            translation_d3d9_shader = true;
            continue;
        }
        if (arg == "--d3d9-shader-file") {
            const auto v = value("d3d9-shader-file");
            if (!v) { std::cerr << "--d3d9-shader-file requires a path\n"; return 2; }
            d3d9_shader_file = *v;
            continue;
        }
        if (arg == "--d3d9-shader-stage") {
            const auto v = value("d3d9-shader-stage");
            if (!v || (*v != "vs" && *v != "ps")) {
                std::cerr << "--d3d9-shader-stage requires vs or ps\n";
                return 2;
            }
            d3d9_shader_pixel = *v == "ps";
            continue;
        }
        if (arg == "--translation-d3d9-capture") {
            translation_d3d9_capture = true;
            continue;
            continue;
        }
        if (arg == "--translation-sample") {
            translation_sample = true;
            continue;
        }
        if (arg == "--translation-swapchain") {
            translation_swapchain = true;
            continue;
        }
        if (arg == "--translation-present1") {
            translation_present1 = true;
            continue;
        }
        if (arg == "--translation-dxgi-factory") {
            translation_dxgi_factory = true;
            continue;
        }
        if (arg == "--translation-app-capture") {
            translation_app_capture = true;
            continue;
        }
        if (arg == "--translation-game-capture") {
            translation_game_capture = true;
            continue;
        }
        if (arg == "--translation-game-shaders") {
            translation_game_shaders = true;
            continue;
        }
        if (arg == "--translation-shader") {
            translation_shader = true;
            continue;
        }
        if (arg == "--translation-game-shader") {
            translation_game_shader = true;
            continue;
        }
        if (arg == "--game-shader-backend") {
            game_shader_backend = true;
            continue;
        }
        if (arg == "--translation-draw-replay") {
            translation_draw_replay = true;
            continue;
        }
        if (arg == "--draw-replay-external-backend") {
            draw_replay_external = true;
            continue;
        }
        if (arg == "--translation-depth-replay") {
            translation_depth_replay = true;
            continue;
        }
        if (arg == "--translation-depth-replay-gate") {
            translation_depth_replay_gate = true;
            continue;
        }
        if (arg == "--translation-atlas-replay") {
            translation_atlas_replay = true;
            continue;
        }
        if (arg == "--translation-atlas-replay-gate") {
            translation_atlas_replay_gate = true;
            continue;
        }
        if (arg == "--translation-atlyss-preview") {
            translation_atlyss_preview = true;
            continue;
        }
        if (arg == "--translation-atlyss-preview-gate") {
            translation_atlyss_preview_gate = true;
            continue;
        }
        if (arg == "--translation-stencil-replay") {
            translation_stencil_replay = true;
            continue;
        }
        if (arg == "--translation-stencil-replay-gate") {
            translation_stencil_replay_gate = true;
            continue;
        }
        if (arg == "--translation-mrt-replay") {
            translation_mrt_replay = true;
            continue;
        }
        if (arg == "--translation-instanced-replay") {
            translation_instanced_replay = true;
            continue;
        }
        if (arg == "--instanced-replay-instances") {
            const auto v = value("instanced-replay-instances");
            const auto parsed = v ? ParseU32(*v, 1024) : std::nullopt;
            if (!parsed || *parsed == 0) {
                std::cerr << "invalid --instanced-replay-instances\n";
                return 2;
            }
            instanced_replay_instances = static_cast<int>(*parsed);
            instanced_replay_instances_set = true;
            continue;
        }
        if (arg == "--instanced-replay-start") {
            const auto v = value("instanced-replay-start");
            const auto parsed = v ? ParseU32(*v, 1024) : std::nullopt;
            if (!parsed) {
                std::cerr << "invalid --instanced-replay-start\n";
                return 2;
            }
            instanced_replay_start = static_cast<int>(*parsed);
            instanced_replay_start_set = true;
            continue;
        }
        if (arg == "--instanced-replay-index-count") {
            const auto v = value("instanced-replay-index-count");
            const auto parsed = v ? ParseU32(*v, 6) : std::nullopt;
            if (!parsed || *parsed == 0) {
                std::cerr << "invalid --instanced-replay-index-count\n";
                return 2;
            }
            instanced_replay_index_count = static_cast<int>(*parsed);
            instanced_replay_index_count_set = true;
            continue;
        } else if (arg == "--instanced-replay-vertex-count") {
            const auto v = value("instanced-replay-vertex-count");
            const auto parsed = v ? ParseU32(*v, 6) : std::nullopt;
            if (!parsed || *parsed == 0) {
                std::cerr << "invalid --instanced-replay-vertex-count\n";
                return 2;
            }
            instanced_replay_vertex_count = static_cast<int>(*parsed);
            instanced_replay_vertex_count_set = true;
        } else if (arg == "--translation-mrt-replay-gate") {
            translation_mrt_replay_gate = true;
        } else if (arg == "--stencil-replay-force-fail") {
            stencil_replay_force_fail = true;
        } else if (arg == "--stencil-replay-seed") {
            stencil_replay_seed = true;
        } else if (arg == "--stencil-readback-probe") {
            stencil_readback_probe = true;
        } else if (arg == "--stencil-readback-warp") {
            stencil_readback_warp = true;
        } else if (arg == "--stencil-readback-value") {
            const auto v = value("stencil-readback-value");
            const auto parsed = v ? ParseU32(*v, 255) : std::nullopt;
            if (!parsed) {
                std::cerr << "invalid --stencil-readback-value\n";
                return 2;
            }
            stencil_readback_value = *parsed;
            stencil_readback_value_set = true;
        } else if (arg == "--translation-vgir") {
            translation_vgir = true;
        } else if (arg == "--translation-frame-validate") {
            translation_frame_validate = true;
        } else if (arg == "--translation-frame-sequence") {
            translation_frame_sequence = true;
        } else if (arg == "--draw-replay-image") {
            const auto v = value("draw-replay-image");
            if (!v) { std::cerr << "--draw-replay-image requires a path\n"; return 2; }
            draw_replay_image = *v;
        } else if (arg == "--frame-sequence-image") {
            const auto v = value("frame-sequence-image");
            if (!v) {
                std::cerr << "--frame-sequence-image requires a path\n";
                return 2;
            }
            frame_sequence_image = *v;
        } else if (arg == "--frame-sequence-multi-group") {
            frame_sequence_multi_group = true;
        } else if (arg == "--translation-live-shared") {
            translation_live_shared = true;
        } else if (arg == "--live-shared-chain-dir5") {
            const auto v = value("live-shared-chain-dir5");
            if (!v) {
                std::cerr << "--live-shared-chain-dir5 requires a path\n";
                return 2;
            }
            live_shared_chain_dir5 = *v;
        } else if (arg == "--live-shared-chain-dir4") {
            const auto v = value("live-shared-chain-dir4");
            if (!v) {
                std::cerr << "--live-shared-chain-dir4 requires a path\n";
                return 2;
            }
            live_shared_chain_dir4 = *v;
        } else if (arg == "--live-shared-chain-dir3") {
            const auto v = value("live-shared-chain-dir3");
            if (!v) {
                std::cerr << "--live-shared-chain-dir3 requires a path\n";
                return 2;
            }
            live_shared_chain_dir3 = *v;
        } else if (arg == "--live-shared-chain-dir2") {
            const auto v = value("live-shared-chain-dir2");
            if (!v) {
                std::cerr << "--live-shared-chain-dir2 requires a path\n";
                return 2;
            }
            live_shared_chain_dir2 = *v;
        } else if (arg == "--live-shared-second-gpu") {
            const auto v = value("live-shared-second-gpu");
            if (!v) {
                std::cerr << "--live-shared-second-gpu requires an adapter index\n";
                return 2;
            }
            live_shared_second_gpu = std::atoi(v->c_str());
        } else if (arg == "--live-shared-chain-dir") {
            const auto v = value("live-shared-chain-dir");
            if (!v) {
                std::cerr << "--live-shared-chain-dir requires a path\n";
                return 2;
            }
            live_shared_chain_dir = *v;
        } else if (arg == "--translation-live-shared-flag") {
            translation_live_shared_flag = true;
        } else if (arg == "--translation-live-shared-depth") {
            translation_live_shared = true;
            translation_live_shared_depth = true;
        } else if (arg == "--translation-live-shared-poison-before") {
            translation_live_shared = true;
            translation_live_shared_depth = true;
            translation_live_shared_poison_before = true;
        } else if (arg == "--translation-live-shared-reference") {
            translation_live_shared = true;
            translation_live_shared_depth = true;
            translation_live_shared_reference = true;
        } else if (arg == "--draw-replay-control") {
            draw_replay_control = true;
        } else if (arg == "--atlas-perturb-srv1") {
            atlas_perturb_srv1 = true;
        } else if (arg == "--draw-replay-perturb-texture") {
            draw_replay_perturb_texture = true;
        } else if (arg == "--draw-replay-perturb-ubo") {
            draw_replay_perturb_ubo = true;
        } else if (arg == "--draw-capture-dir") {
            const auto v = value("draw-capture-dir");
            if (!v) { std::cerr << "--draw-capture-dir requires a path\n"; return 2; }
            draw_capture_dir = *v;
        } else if (arg == "--draw-replay-shader-dir") {
            const auto v = value("draw-replay-shader-dir");
            if (!v) { std::cerr << "--draw-replay-shader-dir requires a path\n"; return 2; }
            draw_replay_shader_dir = *v;
        } else if (arg == "--draw-replay-tiles") {
            const auto v = value("draw-replay-tiles");
            if (!v) { std::cerr << "--draw-replay-tiles requires a count\n"; return 2; }
            const auto parsed = std::strtoul(v->c_str(), nullptr, 10);
            if (parsed < 1 || parsed > 64) {
                std::cerr << "--draw-replay-tiles must be between 1 and 64\n";
                return 2;
            }
            draw_replay_tiles = static_cast<uint32_t>(parsed);
        } else if (arg == "--draw-replay-edge-tolerance") {
            draw_replay_edge_tolerance = true;
        } else if (arg == "--draw-replay-interpolation-tolerance") {
            draw_replay_interpolation_tolerance = true;
        } else if (arg == "--draw-replay-tiles-sequential") {
            draw_replay_tiles_sequential = true;
        } else if (arg == "--game-vs-dxbc") {
            const auto v = value("game-vs-dxbc");
            if (!v) { std::cerr << "--game-vs-dxbc requires a path\n"; return 2; }
            game_vs_dxbc = *v;
        } else if (arg == "--game-ps-dxbc") {
            const auto v = value("game-ps-dxbc");
            if (!v) { std::cerr << "--game-ps-dxbc requires a path\n"; return 2; }
            game_ps_dxbc = *v;
        } else if (arg == "--translation-render-present") {
            translation_render_present = true;
        } else if (arg == "--game-exe") {
            const auto v = value("game-exe");
            if (!v) { std::cerr << "--game-exe requires a path\n"; return 2; }
            game_exe = *v;
        } else if (arg == "--game-args") {
            const auto v = value("game-args");
            if (!v) { std::cerr << "--game-args requires a value\n"; return 2; }
            game_args = *v;
        } else if (arg == "--present-distributed") {
            present_distributed = true;
        } else if (arg == "--present-loop") {
            present_loop = true;
        } else if (arg == "--present-afr") {
            present_afr = true;
        } else if (arg == "--present-captured-afr") {
            present_captured_afr = true;
        } else if (arg == "--frame-capture-dir") {
            const auto v = value("frame-capture-dir");
            if (!v) {
                std::cerr << "invalid --frame-capture-dir\n";
                return 2;
            }
            frame_capture_dir = *v;
        } else if (arg == "--captured-afr-force-fallback") {
            captured_afr_force_fallback = true;
        } else if (arg == "--captured-afr-force-gpu-fallback") {
            captured_afr_force_gpu_fallback = true;
        } else if (arg == "--captured-afr-max-changed") {
            const auto v = value("captured-afr-max-changed");
            const auto parsed = v ? ParseU32(*v, 100) : std::nullopt;
            if (!parsed) {
                std::cerr << "invalid --captured-afr-max-changed\n";
                return 2;
            }
            captured_afr_max_changed = *parsed;
            captured_afr_options_set = true;
        } else if (arg == "--captured-afr-max-delta") {
            const auto v = value("captured-afr-max-delta");
            const auto parsed = v ? ParseU32(*v, 255) : std::nullopt;
            if (!parsed || *parsed == 0) {
                std::cerr << "invalid --captured-afr-max-delta\n";
                return 2;
            }
            captured_afr_max_delta = *parsed;
            captured_afr_options_set = true;
        } else if (arg == "--scheduler-plan") {
            scheduler_plan = true;
        } else if (arg == "--scheduler-cost-model") {
            scheduler_cost_model = true;
        } else if (arg == "--scheduler-enforce") {
            scheduler_enforce = true;
        } else if (arg == "--scheduler-throughput") {
            const auto v = value("scheduler-throughput");
            if (!v || !ParseDoubleList(*v, &scheduler_throughput)) {
                std::cerr << "invalid --scheduler-throughput\n";
                return 2;
            }
            scheduler_options_set = true;
        } else if (arg == "--scheduler-link") {
            const auto v = value("scheduler-link");
            if (!v || !ParseDoubleList(*v, &scheduler_link)) {
                std::cerr << "invalid --scheduler-link\n";
                return 2;
            }
            scheduler_options_set = true;
        } else if (arg == "--scheduler-latency") {
            const auto v = value("scheduler-latency");
            if (!v || !ParseDoubleList(*v, &scheduler_latency)) {
                std::cerr << "invalid --scheduler-latency\n";
                return 2;
            }
            scheduler_options_set = true;
        } else if (arg == "--scheduler-target") {
            const auto v = value("scheduler-target");
            if (!v || !vultra::sched::ParseTarget(*v, &scheduler_target)) {
                std::cerr << "invalid --scheduler-target\n";
                return 2;
            }
            scheduler_options_set = true;
        } else if (arg == "--scheduler-primary") {
            const auto v = value("scheduler-primary");
            const auto parsed = v ? ParseU32(*v, 1023) : std::nullopt;
            if (!parsed) {
                std::cerr << "invalid --scheduler-primary\n";
                return 2;
            }
            scheduler_primary = *parsed;
            scheduler_options_set = true;
        } else if (arg == "--scheduler-total-rows") {
            const auto v = value("scheduler-total-rows");
            const auto parsed = v ? ParseU32(*v, 1000000) : std::nullopt;
            if (!parsed || *parsed == 0) {
                std::cerr << "invalid --scheduler-total-rows\n";
                return 2;
            }
            scheduler_total_rows = *parsed;
            scheduler_options_set = true;
            scheduler_simulator_options_set = true;
        } else if (arg == "--scheduler-frames") {
            const auto v = value("scheduler-frames");
            const auto parsed = v ? ParseU32(*v, 100000) : std::nullopt;
            if (!parsed || *parsed == 0) {
                std::cerr << "invalid --scheduler-frames\n";
                return 2;
            }
            scheduler_frames = *parsed;
            scheduler_options_set = true;
            scheduler_simulator_options_set = true;
        } else if (arg == "--scheduler-work-per-row") {
            const auto v = value("scheduler-work-per-row");
            const auto parsed = v ? ParseDouble(*v) : std::nullopt;
            if (!parsed || *parsed <= 0.0) {
                std::cerr << "invalid --scheduler-work-per-row\n";
                return 2;
            }
            scheduler_work_per_row = *parsed;
            scheduler_options_set = true;
            scheduler_simulator_options_set = true;
        } else if (arg == "--scheduler-output-mib-per-row") {
            const auto v = value("scheduler-output-mib-per-row");
            const auto parsed = v ? ParseDouble(*v) : std::nullopt;
            if (!parsed || *parsed < 0.0) {
                std::cerr << "invalid --scheduler-output-mib-per-row\n";
                return 2;
            }
            scheduler_output_per_row = *parsed;
            scheduler_options_set = true;
            scheduler_simulator_options_set = true;
        } else if (arg == "--scheduler-sync-ms") {
            const auto v = value("scheduler-sync-ms");
            const auto parsed = v ? ParseDouble(*v) : std::nullopt;
            if (!parsed || *parsed < 0.0) {
                std::cerr << "invalid --scheduler-sync-ms\n";
                return 2;
            }
            scheduler_sync_ms = *parsed;
            scheduler_options_set = true;
        } else if (arg == "--scheduler-compose-ms") {
            const auto v = value("scheduler-compose-ms");
            const auto parsed = v ? ParseDouble(*v) : std::nullopt;
            if (!parsed || *parsed < 0.0) {
                std::cerr << "invalid --scheduler-compose-ms\n";
                return 2;
            }
            scheduler_compose_ms = *parsed;
            scheduler_options_set = true;
        } else if (arg == "--scheduler-work-variation") {
            const auto v = value("scheduler-work-variation");
            const auto parsed = v ? ParseDouble(*v) : std::nullopt;
            if (!parsed || *parsed < 0.0 || *parsed > 5.0) {
                std::cerr << "invalid --scheduler-work-variation\n";
                return 2;
            }
            scheduler_variation = *parsed;
            scheduler_options_set = true;
            scheduler_simulator_options_set = true;
        } else if (arg == "--scheduler-switch-margin") {
            const auto v = value("scheduler-switch-margin");
            const auto parsed = v ? ParseDouble(*v) : std::nullopt;
            if (!parsed || *parsed < 0.0 || *parsed > 1.0) {
                std::cerr << "invalid --scheduler-switch-margin\n";
                return 2;
            }
            scheduler_switch_margin = *parsed;
            scheduler_options_set = true;
        } else if (arg == "--scheduler-confirm-frames") {
            const auto v = value("scheduler-confirm-frames");
            const auto parsed = v ? ParseU32(*v, 10000) : std::nullopt;
            if (!parsed || *parsed < 2) {
                std::cerr << "invalid --scheduler-confirm-frames (minimum 2)\n";
                return 2;
            }
            scheduler_confirm_frames = *parsed;
            scheduler_options_set = true;
            scheduler_simulator_options_set = true;
        } else if (arg == "--scheduler-cooldown") {
            const auto v = value("scheduler-cooldown");
            const auto parsed = v ? ParseU32(*v, 1000000) : std::nullopt;
            if (!parsed || *parsed == 0) {
                std::cerr << "invalid --scheduler-cooldown (minimum 1)\n";
                return 2;
            }
            scheduler_cooldown = *parsed;
            scheduler_options_set = true;
            scheduler_simulator_options_set = true;
        } else if (arg == "--afr-force-fallback") {
            afr_force_fallback = true;
        } else if (arg == "--afr-unique-frames") {
            const auto v = value("afr-unique-frames");
            const auto parsed = v ? ParseU32(*v, 64) : std::nullopt;
            if (!parsed || *parsed == 0) {
                std::cerr << "invalid --afr-unique-frames\n";
                return 2;
            }
            afr_unique_frames = *parsed;
            afr_unique_frames_set = true;
        } else if (arg == "--frames") {
            const auto v = value("frames");
            const auto parsed = v ? ParseU32(*v, 100000) : std::nullopt;
            if (!parsed || *parsed == 0) { std::cerr << "invalid --frames\n"; return 2; }
            loop_frames = *parsed;
            loop_frames_set = true;
        } else if (arg == "--fps") {
            const auto v = value("fps");
            const auto parsed = v ? ParseU32(*v, 1000) : std::nullopt;
            if (!parsed || *parsed == 0) { std::cerr << "invalid --fps\n"; return 2; }
            loop_fps = *parsed;
        } else if (arg == "--recreate-every") {
            const auto v = value("recreate-every");
            const auto parsed = v ? ParseU32(*v, 100000) : std::nullopt;
            if (!parsed) { std::cerr << "invalid --recreate-every\n"; return 2; }
            loop_recreate_every = *parsed;
        } else if (arg == "--resize-at") {
            const auto v = value("resize-at");
            const auto parsed = v ? ParseU32(*v, 100000) : std::nullopt;
            if (!parsed) { std::cerr << "invalid --resize-at\n"; return 2; }
            loop_resize_at = *parsed;
        } else if (arg == "--resize-back-at") {
            const auto v = value("resize-back-at");
            const auto parsed = v ? ParseU32(*v, 100000) : std::nullopt;
            if (!parsed) { std::cerr << "invalid --resize-back-at\n"; return 2; }
            loop_resize_back_at = *parsed;
        } else if (arg == "--resize-width") {
            const auto v = value("resize-width");
            const auto parsed = v ? ParseU32(*v, 8192) : std::nullopt;
            if (!parsed || *parsed == 0) { std::cerr << "invalid --resize-width\n"; return 2; }
            loop_resize_width = *parsed;
        } else if (arg == "--resize-height") {
            const auto v = value("resize-height");
            const auto parsed = v ? ParseU32(*v, 8192) : std::nullopt;
            if (!parsed || *parsed == 0) { std::cerr << "invalid --resize-height\n"; return 2; }
            loop_resize_height = *parsed;
        } else if (arg == "--bridge-same-device") {
            bridge_same_device = true;
        } else if (arg == "--validation") {
            validation = true;
        } else if (arg == "--verbose") {
            verbose = true;
        } else if (arg == "--quick") {
            quick = true;
        } else if (arg == "--single-only") {
            options.multi_gpu = false;
        } else if (arg == "--benchmark") {
            const auto v = value("benchmark");
            if (!v) { std::cerr << "--benchmark requires a value\n"; return 2; }
            benchmark = *v;
            benchmark_requested = true;
        } else if (arg.rfind("--benchmark=", 0) == 0) {
            benchmark = arg.substr(12);
            benchmark_requested = true;
        } else if (arg == "--width") {
            const auto v = value("width");
            const auto parsed = v ? ParseU32(*v, 8192) : std::nullopt;
            if (!parsed || *parsed == 0) { std::cerr << "invalid --width\n"; return 2; }
            options.width = *parsed;
            width_set = true;
        } else if (arg == "--height") {
            const auto v = value("height");
            const auto parsed = v ? ParseU32(*v, 8192) : std::nullopt;
            if (!parsed || *parsed == 0) { std::cerr << "invalid --height\n"; return 2; }
            options.height = *parsed;
            height_set = true;
        } else if (arg == "--iterations") {
            const auto v = value("iterations");
            const auto parsed = v ? ParseU32(*v, 100) : std::nullopt;
            if (!parsed || *parsed == 0) { std::cerr << "invalid --iterations\n"; return 2; }
            options.iterations = *parsed;
        } else if (arg == "--passes") {
            const auto v = value("passes");
            const auto parsed = v ? ParseU32(*v, 100000) : std::nullopt;
            if (!parsed || *parsed == 0) { std::cerr << "invalid --passes\n"; return 2; }
            options.compute_passes = *parsed;
            options.render_passes = *parsed;
        } else if (arg == "--compute-passes") {
            const auto v = value("compute-passes");
            const auto parsed = v ? ParseU32(*v, 100000) : std::nullopt;
            if (!parsed || *parsed == 0) { std::cerr << "invalid --compute-passes\n"; return 2; }
            options.compute_passes = *parsed;
        } else if (arg == "--render-passes") {
            const auto v = value("render-passes");
            const auto parsed = v ? ParseU32(*v, 100000) : std::nullopt;
            if (!parsed || *parsed == 0) { std::cerr << "invalid --render-passes\n"; return 2; }
            options.render_passes = *parsed;
        } else if (arg == "--layers") {
            const auto v = value("layers");
            const auto parsed = v ? ParseU32(*v, 4096) : std::nullopt;
            if (!parsed || *parsed == 0) { std::cerr << "invalid --layers\n"; return 2; }
            options.render_layers = *parsed;
        } else if (arg == "--seed") {
            const auto v = value("seed");
            const auto parsed = v ? ParseU32(*v, 0xFFFFFFFFu) : std::nullopt;
            if (!parsed) { std::cerr << "invalid --seed\n"; return 2; }
            options.seed = *parsed;
        } else if (arg == "--gpus") {
            const auto v = value("gpus");
            if (!v) { std::cerr << "--gpus requires a list\n"; return 2; }
            std::string list_error;
            if (!ParseGpuList(*v, &options.gpu_indices, &list_error)) {
                std::cerr << "invalid --gpus: " << list_error << "\n";
                return 2;
            }
        } else if (arg == "--json") {
            const auto v = value("json");
            if (!v) { std::cerr << "--json requires a path\n"; return 2; }
            json_path = *v;
        } else {
            std::cerr << "unknown argument: " << arg << "\n";
            PrintUsage();
            return 2;
        }
    }

    if (scan_steam) {
        const bool scan_conflict =
            benchmark_requested || list_gpus || scheduler_plan ||
            scheduler_cost_model || present_distributed || present_loop ||
            present_afr || present_captured_afr || bridge_capabilities ||
            bridge_transfer || bridge_host || bridge_host_memory ||
            bridge_peer_d3d12 || bridge_d3d11_texture || bridge_peer_vram ||
            translation_probe || translation_passthrough ||
            translation_present || translation_adapters ||
            translation_features || translation_sample ||
            translation_swapchain || translation_present1 ||
            translation_dxgi_factory || translation_app_capture ||
            translation_game_capture || translation_game_shaders ||
            translation_shader || translation_game_shader ||
            translation_draw_replay || translation_depth_replay ||
            translation_depth_replay_gate || translation_atlas_replay ||
            translation_atlas_replay_gate || translation_atlyss_preview ||
            translation_atlyss_preview_gate || translation_stencil_replay ||
            translation_stencil_replay_gate || translation_mrt_replay || translation_instanced_replay ||
            translation_mrt_replay_gate || stencil_readback_probe ||
            translation_vgir || translation_frame_validate || translation_frame_sequence || translation_live_shared ||
            translation_render_present || validation ||
            !game_exe.empty() || !game_args.empty();
        if (scan_conflict) {
            std::cerr << "--scan-steam cannot be combined with other modes\n";
            return 2;
        }
        return RunSteamScan(json_path);
    }

    if (!translation_game_capture && !translation_game_shaders &&
        (!game_exe.empty() || !game_args.empty())) {
        std::cerr << "--game-exe/--game-args require --translation-game-capture or "
                     "--translation-game-shaders\n";
        return 2;
    }
    if (!translation_game_shader && (!game_vs_dxbc.empty() || !game_ps_dxbc.empty())) {
        std::cerr << "--game-vs-dxbc/--game-ps-dxbc require --translation-game-shader\n";
        return 2;
    }
    if (game_shader_backend && !translation_game_shader) {
        std::cerr << "--game-shader-backend requires --translation-game-shader\n";
        return 2;
    }
    if (game_shader_backend && game_vs_dxbc.empty()) {
        std::cerr << "--game-shader-backend requires --game-vs-dxbc <path>\n";
        return 2;
    }
    if (!translation_draw_replay && !translation_live_shared && !translation_vgir &&
        !translation_frame_validate && !translation_frame_sequence &&
        !translation_depth_replay && !translation_depth_replay_gate &&
        !translation_atlas_replay && !translation_atlas_replay_gate &&
        !translation_atlyss_preview && !translation_atlyss_preview_gate &&
        !translation_stencil_replay && !translation_stencil_replay_gate &&
        !translation_mrt_replay && !translation_mrt_replay_gate &&
        !translation_instanced_replay && !bridge_d3d11_handoff &&
        !translation_d3d9_capture && !draw_capture_dir.empty()) {
        std::cerr << "--draw-capture-dir requires --translation-draw-replay, "
                     "--translation-depth-replay, --translation-depth-replay-gate, "
                     "--translation-atlas-replay, --translation-atlas-replay-gate, "
                     "--translation-atlyss-preview, --translation-atlyss-preview-gate, "
                     "--translation-stencil-replay, --translation-stencil-replay-gate, "
                     "--translation-mrt-replay, --translation-mrt-replay-gate, "
                     "--translation-instanced-replay, "
                     "--translation-frame-validate, "
                     "--translation-frame-sequence, "
                     "--translation-vgir or --translation-live-shared\n";
        return 2;
    }
    if (translation_instanced_replay && draw_capture_dir.empty()) {
        std::cerr << "--translation-instanced-replay requires --draw-capture-dir <dir>\n";
        return 2;
    }
    if (!translation_instanced_replay &&
        (instanced_replay_instances_set || instanced_replay_start_set ||
         instanced_replay_index_count_set ||
         instanced_replay_vertex_count_set)) {
        std::cerr << "--instanced-replay-instances/--instanced-replay-start/"
                     "--instanced-replay-index-count/"
                     "--instanced-replay-vertex-count require "
                     "--translation-instanced-replay\n";
        return 2;
    }
    if (translation_draw_replay && draw_capture_dir.empty()) {
        std::cerr << "--translation-draw-replay requires --draw-capture-dir <dir>\n";
        return 2;
    }
    if (!translation_draw_replay && !translation_live_shared &&
        !translation_frame_sequence && !bridge_d3d11_handoff &&
        draw_replay_external) {
        std::cerr << "--draw-replay-external-backend requires --translation-draw-replay, --translation-live-shared, --translation-frame-sequence or --bridge-d3d11-handoff\n";
        return 2;
    }
    if ((translation_draw_replay || translation_live_shared ||
         translation_frame_sequence || bridge_d3d11_handoff) &&
        draw_replay_external && draw_replay_shader_dir.empty()) {
        std::cerr << "--draw-replay-external-backend requires --draw-replay-shader-dir <dir>\n";
        return 2;
    }
    if (!draw_replay_external && !draw_replay_shader_dir.empty()) {
        std::cerr << "--draw-replay-shader-dir requires --draw-replay-external-backend\n";
        return 2;
    }
    if (draw_replay_external &&
        (draw_replay_control || draw_replay_perturb_texture || draw_replay_perturb_ubo)) {
        std::cerr << "--draw-replay-external-backend cannot be combined with control/perturbation modes\n";
        return 2;
    }
    if (translation_depth_replay && draw_capture_dir.empty()) {
        std::cerr << "--translation-depth-replay requires --draw-capture-dir <dir>\n";
        return 2;
    }
    if (translation_depth_replay_gate && draw_capture_dir.empty()) {
        std::cerr << "--translation-depth-replay-gate requires --draw-capture-dir <dir>\n";
        return 2;
    }
    if (translation_atlas_replay && draw_capture_dir.empty()) {
        std::cerr << "--translation-atlas-replay requires --draw-capture-dir <dir>\n";
        return 2;
    }
    if (translation_atlas_replay_gate && draw_capture_dir.empty()) {
        std::cerr << "--translation-atlas-replay-gate requires --draw-capture-dir <dir>\n";
        return 2;
    }
    if (translation_atlyss_preview && draw_capture_dir.empty()) {
        std::cerr << "--translation-atlyss-preview requires --draw-capture-dir <dir>\n";
        return 2;
    }
    if (translation_atlyss_preview_gate && draw_capture_dir.empty()) {
        std::cerr << "--translation-atlyss-preview-gate requires --draw-capture-dir <dir>\n";
        return 2;
    }
    if (translation_stencil_replay && draw_capture_dir.empty()) {
        std::cerr << "--translation-stencil-replay requires --draw-capture-dir <dir>\n";
        return 2;
    }
    if (translation_stencil_replay_gate && draw_capture_dir.empty()) {
        std::cerr << "--translation-stencil-replay-gate requires --draw-capture-dir <dir>\n";
        return 2;
    }
    if (translation_mrt_replay && draw_capture_dir.empty()) {
        std::cerr << "--translation-mrt-replay requires --draw-capture-dir <dir>\n";
        return 2;
    }
    if (translation_mrt_replay_gate && draw_capture_dir.empty()) {
        std::cerr << "--translation-mrt-replay-gate requires --draw-capture-dir <dir>\n";
        return 2;
    }
    if (translation_mrt_replay_gate && draw_replay_control) {
        std::cerr << "--draw-replay-control cannot be combined with the MRT gate\n";
        return 2;
    }
    if (!translation_stencil_replay && stencil_replay_force_fail) {
        std::cerr << "--stencil-replay-force-fail requires --translation-stencil-replay\n";
        return 2;
    }
    if (translation_stencil_replay_gate && stencil_replay_force_fail) {
        std::cerr << "--stencil-replay-force-fail cannot be combined with the stencil gate\n";
        return 2;
    }
    if (!translation_stencil_replay && !translation_stencil_replay_gate &&
        stencil_replay_seed) {
        std::cerr << "--stencil-replay-seed requires --translation-stencil-replay or "
                     "--translation-stencil-replay-gate\n";
        return 2;
    }
    if (stencil_replay_seed && stencil_replay_force_fail) {
        std::cerr << "--stencil-replay-seed cannot be combined with "
                     "--stencil-replay-force-fail\n";
        return 2;
    }
    if (stencil_readback_value_set && !stencil_readback_probe) {
        std::cerr << "--stencil-readback-value requires --stencil-readback-probe\n";
        return 2;
    }
    if (stencil_readback_warp && !stencil_readback_probe) {
        std::cerr << "--stencil-readback-warp requires --stencil-readback-probe\n";
        return 2;
    }
    if (translation_atlas_replay_gate && draw_replay_control) {
        std::cerr << "--draw-replay-control cannot be combined with the atlas replay gate\n";
        return 2;
    }
    if (translation_vgir && draw_capture_dir.empty()) {
        std::cerr << "--translation-vgir requires --draw-capture-dir <dir>\n";
        return 2;
    }
    if (translation_frame_validate && draw_capture_dir.empty()) {
        std::cerr << "--translation-frame-validate requires --draw-capture-dir <dir>\n";
        return 2;
    }
    if (translation_frame_sequence && draw_capture_dir.empty()) {
        std::cerr << "--translation-frame-sequence requires --draw-capture-dir <dir>\n";
        return 2;
    }
    if (translation_live_shared && draw_capture_dir.empty()) {
        std::cerr << "--translation-live-shared requires --draw-capture-dir <dir>\n";
        return 2;
    }
    if (translation_live_shared_flag && !translation_live_shared) {
        std::cerr << "--translation-live-shared-flag requires --translation-live-shared\n";
        return 2;
    }
    if (!translation_draw_replay && !translation_depth_replay &&
        !translation_atlas_replay && !translation_atlyss_preview &&
        !translation_mrt_replay && draw_replay_control) {
        std::cerr << "--draw-replay-control requires --translation-draw-replay, "
                     "--translation-depth-replay, --translation-atlas-replay, "
                     "--translation-atlyss-preview or --translation-mrt-replay\n";
        return 2;
    }
    if (!translation_atlas_replay && atlas_perturb_srv1) {
        std::cerr << "--atlas-perturb-srv1 requires --translation-atlas-replay\n";
        return 2;
    }
    if (atlas_perturb_srv1 && draw_replay_control) {
        std::cerr << "--atlas-perturb-srv1 and --draw-replay-control are mutually exclusive\n";
        return 2;
    }
    if (!translation_draw_replay && draw_replay_perturb_texture) {
        std::cerr << "--draw-replay-perturb-texture requires --translation-draw-replay\n";
        return 2;
    }
    if (!translation_draw_replay && draw_replay_perturb_ubo) {
        std::cerr << "--draw-replay-perturb-ubo requires --translation-draw-replay\n";
        return 2;
    }
    const int draw_control_count = static_cast<int>(draw_replay_control) +
                                   static_cast<int>(draw_replay_perturb_texture) +
                                   static_cast<int>(draw_replay_perturb_ubo);
    if (draw_control_count > 1) {
        std::cerr << "--draw-replay-control/--draw-replay-perturb-texture/"
                     "--draw-replay-perturb-ubo are mutually exclusive\n";
        return 2;
    }

    options.benchmark = benchmark;
    options.validation = validation;
    if (quick) {
        options.width = 1920;
        options.height = 1080;
        options.iterations = 3;
        options.compute_passes = 32;
        options.render_passes = 16;
        options.render_layers = 16;
    }

    vultra::paths::EnsureLayout();
    const auto log_path = vultra::paths::LogsDir() / ("benchmark-" + vultra::paths::TimestampForFilename() + ".log");
    vultra::log::Initialize(log_path, verbose ? vultra::log::Level::Debug : vultra::log::Level::Info);
    vultra::log::Write(vultra::log::Level::Info, "bench", vultra::BuildInfoSummary());

    std::cout << vultra::BuildInfoSummary() << "\n";
    std::cout << "Log: " << vultra::platform::Utf8FromWide(log_path.wstring()) << "\n";

    // Translation modes do not need Vulkan and must run even when the Vulkan
    // loader is unavailable. They inspect/load system D3D/OpenGL DLLs or
    // deliberately create D3D/OpenGL devices for feature-level reporting.
    const bool translation_mode = translation_probe || translation_passthrough ||
                                  translation_present || translation_adapters ||
                                  translation_features || translation_sample ||
                                  translation_swapchain || translation_present1 ||
                                  translation_dxgi_factory || translation_app_capture ||
                                  translation_game_capture || translation_game_shaders ||
                                  translation_shader || translation_game_shader ||
                                  translation_draw_replay || translation_depth_replay ||
                                  translation_depth_replay_gate ||
                                  translation_atlas_replay ||
                                  translation_atlas_replay_gate ||
                                  translation_atlyss_preview ||
                                  translation_atlyss_preview_gate ||
                                  translation_stencil_replay ||
                                  translation_stencil_replay_gate ||
                                  translation_mrt_replay || translation_instanced_replay ||
                                  translation_mrt_replay_gate ||
                                  stencil_readback_probe || translation_vgir ||
                                  translation_frame_validate ||
                                  translation_frame_sequence ||
                                  translation_live_shared ||
                                  translation_render_present;
    if (translation_mode &&
        (bridge_transfer || bridge_capabilities || bridge_same_device || bridge_host ||
         bridge_host_memory || bridge_peer_d3d12 || bridge_d3d11_texture || bridge_peer_vram || list_gpus ||
         benchmark_requested || present_distributed || present_loop ||
         present_afr || present_captured_afr)) {
        std::cerr << "translation modes cannot be combined with other modes\n";
        return 2;
    }
    const int translation_mode_count = static_cast<int>(translation_probe) +
                                       static_cast<int>(translation_passthrough) +
                                       static_cast<int>(translation_present) +
                                       static_cast<int>(translation_adapters) +
                                       static_cast<int>(translation_features) +
                                       static_cast<int>(translation_sample) +
                                       static_cast<int>(translation_swapchain) +
                                       static_cast<int>(translation_present1) +
                                       static_cast<int>(translation_dxgi_factory) +
                                       static_cast<int>(translation_app_capture) +
                                       static_cast<int>(translation_game_capture) +
                                       static_cast<int>(translation_game_shaders) +
                                       static_cast<int>(translation_shader) +
                                       static_cast<int>(translation_game_shader) +
                                       static_cast<int>(translation_draw_replay) +
                                       static_cast<int>(translation_depth_replay) +
                                       static_cast<int>(translation_depth_replay_gate) +
                                       static_cast<int>(translation_atlas_replay) +
                                       static_cast<int>(translation_atlas_replay_gate) +
                                       static_cast<int>(translation_atlyss_preview) +
                                       static_cast<int>(translation_atlyss_preview_gate) +
                                       static_cast<int>(translation_stencil_replay) +
                                       static_cast<int>(translation_stencil_replay_gate) +
                                       static_cast<int>(translation_mrt_replay) +
                                       static_cast<int>(translation_mrt_replay_gate) +
                                       static_cast<int>(translation_instanced_replay) +
                                       static_cast<int>(stencil_readback_probe) +
                                       static_cast<int>(translation_vgir) +
                                       static_cast<int>(translation_frame_validate) +
                                       static_cast<int>(translation_frame_sequence) +
                                       static_cast<int>(translation_live_shared) +
                                       static_cast<int>(translation_render_present);
    if (translation_mode_count > 1) {
        std::cerr << "translation modes cannot be combined with each other\n";
        return 2;
    }
    if (stencil_readback_probe) {
        const auto result = vultra::translate::RunD3D11StencilReadbackProbe(
            options.width, options.height, stencil_readback_value,
            stencil_readback_warp);
        const std::string serialized = vultra::json::Serialize(
            vultra::translate::StencilReadbackProbeToJson(
                result, vultra::BuildInfoSummary(), vultra::bench::UtcTimestamp()),
            true);
        std::cout << "\nVultra D3D11 stencil readback probe\n";
        std::cout << serialized << "\n";

        const auto path = json_path.empty()
                              ? UniqueReportPath("stencil-readback-")
                              : std::filesystem::path(
                                    vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write stencil readback report: "
                      << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "Stencil readback report: "
                  << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
        return result.success ? 0 : 3;
    }
    if (translation_probe) {
        const auto result = vultra::bench::RunTranslationProbe();
        const std::string serialized = vultra::json::Serialize(
            vultra::bench::TranslationProbeToJson(result, vultra::BuildInfoSummary(),
                                                  vultra::bench::UtcTimestamp()),
            true);
        std::cout << "\nVultra translation capability probe\n";
        std::cout << serialized << "\n";

        const auto path = json_path.empty()
                              ? UniqueReportPath("translation-probe-")
                              : std::filesystem::path(vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write translation probe report: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "Translation probe report: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
        return result.success ? 0 : 2;
    }
    if (translation_passthrough) {
        const auto result = vultra::translate::RunPassthroughProbe();
        const std::string serialized = vultra::json::Serialize(
            vultra::translate::PassthroughProbeToJson(result, vultra::BuildInfoSummary(),
                                                      vultra::bench::UtcTimestamp()),
            true);
        std::cout << "\nVultra D3D11 pass-through proxy probe\n";
        std::cout << serialized << "\n";

        const auto path = json_path.empty()
                              ? UniqueReportPath("translation-passthrough-")
                              : std::filesystem::path(vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write translation pass-through report: " << vultra::platform::Utf8FromWide(path.wstring())
                      << "\n";
            return 2;
        }
        std::cout << "Translation pass-through report: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
        if (result.outcome == "setup-failed") return 2;
        return result.success ? 0 : 3;
    }
    if (translation_present) {
        const auto result = vultra::translate::RunPresentProbe();
        const std::string serialized = vultra::json::Serialize(
            vultra::translate::PresentProbeToJson(result, vultra::BuildInfoSummary(),
                                                  vultra::bench::UtcTimestamp()),
            true);
        std::cout << "\nVultra D3D11 windowed pass-through probe\n";
        std::cout << serialized << "\n";

        const auto path = json_path.empty()
                              ? UniqueReportPath("translation-present-")
                              : std::filesystem::path(vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write translation present report: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "Translation present report: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
        if (result.outcome == "setup-failed") return 2;
        return result.success ? 0 : 3;
    }
    if (translation_adapters) {
        const auto result = vultra::translate::RunDxgiProbe();
        const std::string serialized = vultra::json::Serialize(
            vultra::translate::DxgiProbeToJson(result, vultra::BuildInfoSummary(),
                                               vultra::bench::UtcTimestamp()),
            true);
        std::cout << "\nVultra DXGI adapter probe\n";
        std::cout << serialized << "\n";

        const auto path = json_path.empty()
                              ? UniqueReportPath(std::string(vultra::reports::Prefix(
                                    vultra::reports::Kind::TranslationAdapters)))
                              : std::filesystem::path(vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write DXGI adapter report: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "DXGI adapter report: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
        return result.success ? 0 : 3;
    }
    if (translation_d3d9_capture) {
        if (draw_capture_dir.empty()) {
            std::cerr << "--translation-d3d9-capture requires --draw-capture-dir <dir>\n";
            return 2;
        }
        const auto result = vultra::translate::RunD3d9Capture(draw_capture_dir);
        const std::string serialized = vultra::json::Serialize(
            vultra::translate::D3d9CaptureToJson(result, vultra::BuildInfoSummary(),
                                                vultra::bench::UtcTimestamp()),
            true);
        std::cout << "\nVultra D3D9 capture\n";
        std::cout << serialized << "\n";
        if (!json_path.empty()) {
            const auto path = std::filesystem::path(vultra::platform::WideFromUtf8(json_path));
            if (!vultra::platform::WriteTextFile(path, serialized)) {
                std::cerr << "could not write the D3D9 capture report\n";
                return 2;
            }
        }
        return result.capture_written ? 0 : 3;
    }
    if (translation_d3d9_shader) {
        if (d3d9_shader_file.empty()) {
            std::cerr << "--translation-d3d9-shader requires --d3d9-shader-file <path>\n";
            return 2;
        }
        const auto input_path =
            std::filesystem::path(vultra::platform::WideFromUtf8(d3d9_shader_file));
        std::ifstream input(input_path, std::ios::binary | std::ios::ate);
        if (!input) {
            std::cerr << "could not read the D3D9 shader file\n";
            return 2;
        }
        const auto size = input.tellg();
        std::vector<uint8_t> bytes(static_cast<size_t>(size));
        input.seekg(0, std::ios::beg);
        input.read(reinterpret_cast<char*>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
        const auto translation =
            vultra::translate::TranslateD3d9Shader(bytes, d3d9_shader_pixel);
        vultra::json::Value root = vultra::json::Value::Object{};
        root.Set("tool", "vultra_d3d9_shader");
        root.Set("build", vultra::BuildInfoSummary());
        root.Set("timestamp", vultra::bench::UtcTimestamp());
        root.Set("stage", d3d9_shader_pixel ? "ps" : "vs");
        root.Set("input_bytes", static_cast<uint32_t>(bytes.size()));
        root.Set("success", translation.success);
        root.Set("error", translation.error);
        root.Set("instruction_count", translation.instruction_count);
        root.Set("spirv_bytes", static_cast<uint32_t>(translation.spirv.size()));
        if (translation.success) {
            auto output_path = input_path;
            output_path.replace_extension(L".spv");
            std::ofstream output(output_path, std::ios::binary | std::ios::trunc);
            output.write(reinterpret_cast<const char*>(translation.spirv.data()),
                         static_cast<std::streamsize>(translation.spirv.size()));
            if (!output.good()) {
                std::cerr << "could not write the translated SPIR-V\n";
                return 2;
            }
            root.Set("spirv_path", vultra::platform::Utf8FromWide(output_path.wstring()));
        }
        const std::string serialized = vultra::json::Serialize(root, true);
        std::cout << "\nVultra D3D9 shader translation\n" << serialized << "\n";
        if (!json_path.empty()) {
            const auto path = std::filesystem::path(vultra::platform::WideFromUtf8(json_path));
            if (!vultra::platform::WriteTextFile(path, serialized)) {
                std::cerr << "could not write the D3D9 shader report\n";
                return 2;
            }
        }
        return translation.success ? 0 : 3;
    }
    if (translation_features) {
        const auto result = vultra::translate::RunFeatureProbe();
        const std::string serialized = vultra::json::Serialize(
            vultra::translate::FeatureProbeToJson(result, vultra::BuildInfoSummary(),
                                                  vultra::bench::UtcTimestamp()),
            true);
        std::cout << "\nVultra feature-level probe\n";
        std::cout << serialized << "\n";

        const auto path = json_path.empty()
                              ? UniqueReportPath(std::string(vultra::reports::Prefix(
                                    vultra::reports::Kind::TranslationFeatures)))
                              : std::filesystem::path(vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write feature-level report: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "Feature-level report: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
        return result.success ? 0 : 3;
    }
    if (translation_sample) {
        const auto result = vultra::translate::RunSampleProbe();
        const std::string serialized = vultra::json::Serialize(
            vultra::translate::SampleProbeToJson(result, vultra::BuildInfoSummary(),
                                                 vultra::bench::UtcTimestamp()),
            true);
        std::cout << "\nVultra shader-driven D3D11 pass-through sample\n";
        std::cout << serialized << "\n";

        const auto path = json_path.empty()
                              ? UniqueReportPath(std::string(vultra::reports::Prefix(
                                    vultra::reports::Kind::TranslationSample)))
                              : std::filesystem::path(vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write translation sample report: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "Translation sample report: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
        if (result.outcome == "setup-failed") return 2;
        return result.success ? 0 : 3;
    }
    if (translation_swapchain) {
        const auto result = vultra::translate::RunSwapchainProbe();
        const std::string serialized = vultra::json::Serialize(
            vultra::translate::SwapchainProbeToJson(result, vultra::BuildInfoSummary(),
                                                    vultra::bench::UtcTimestamp()),
            true);
        std::cout << "\nVultra D3D11 swapchain interception probe\n";
        std::cout << serialized << "\n";

        const auto path = json_path.empty()
                              ? UniqueReportPath(std::string(vultra::reports::Prefix(
                                    vultra::reports::Kind::TranslationSwapchain)))
                              : std::filesystem::path(vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write swapchain probe report: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "Swapchain probe report: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
        if (result.outcome == "setup-failed") return 2;
        return result.success ? 0 : 3;
    }
    if (translation_present1) {
        const auto result = vultra::translate::RunPresent1Probe();
        const std::string serialized = vultra::json::Serialize(
            vultra::translate::SwapchainProbeToJson(result, vultra::BuildInfoSummary(),
                                                    vultra::bench::UtcTimestamp()),
            true);
        std::cout << "\nVultra D3D11 Present1 interception probe\n";
        std::cout << serialized << "\n";

        const auto path = json_path.empty()
                              ? UniqueReportPath(std::string(vultra::reports::Prefix(
                                    vultra::reports::Kind::TranslationPresent1)))
                              : std::filesystem::path(vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write Present1 probe report: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "Present1 probe report: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
        if (result.outcome == "setup-failed") return 2;
        return result.success ? 0 : 3;
    }
    if (translation_dxgi_factory) {
        const auto result = vultra::translate::RunDxgiFactoryProbe();
        const std::string serialized = vultra::json::Serialize(
            vultra::translate::DxgiFactoryProbeToJson(result, vultra::BuildInfoSummary(),
                                                      vultra::bench::UtcTimestamp()),
            true);
        std::cout << "\nVultra DXGI factory interception probe\n";
        std::cout << serialized << "\n";

        const auto path = json_path.empty()
                              ? UniqueReportPath(std::string(vultra::reports::Prefix(
                                    vultra::reports::Kind::TranslationDxgiFactory)))
                              : std::filesystem::path(vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write DXGI factory probe report: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "DXGI factory probe report: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
        if (result.outcome == "setup-failed") return 2;
        return result.success ? 0 : 3;
    }
    if (translation_app_capture) {
        const auto result = vultra::translate::RunAppCapture();
        const std::string serialized = vultra::json::Serialize(
            vultra::translate::AppCaptureToJson(result, vultra::BuildInfoSummary(),
                                                vultra::bench::UtcTimestamp()),
            true);
        std::cout << "\nVultra standalone-app capture probe\n";
        std::cout << serialized << "\n";

        const auto path = json_path.empty()
                              ? UniqueReportPath(std::string(vultra::reports::Prefix(
                                    vultra::reports::Kind::TranslationAppCapture)))
                              : std::filesystem::path(vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write app capture report: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "App capture report: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
        if (result.outcome == "setup-failed") return 2;
        return result.success ? 0 : 3;
    }
    if (translation_game_capture) {
        if (game_exe.empty()) {
            std::cerr << "--translation-game-capture requires --game-exe <path>\n";
            return 2;
        }
        const auto result = vultra::translate::RunGameCapture(game_exe, game_args);
        const std::string serialized = vultra::json::Serialize(
            vultra::translate::GameCaptureToJson(result, vultra::BuildInfoSummary(),
                                                 vultra::bench::UtcTimestamp()),
            true);
        std::cout << "\nVultra real-game capture probe\n";
        std::cout << serialized << "\n";

        const auto path = json_path.empty()
                              ? UniqueReportPath(std::string(vultra::reports::Prefix(
                                    vultra::reports::Kind::TranslationGameCapture)))
                              : std::filesystem::path(vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write game capture report: "
                      << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "Game capture report: " << vultra::platform::Utf8FromWide(path.wstring())
                  << "\n";
        if (result.outcome == "setup-failed") return 2;
        return result.success ? 0 : 3;
    }
    if (translation_game_shaders) {
        if (game_exe.empty()) {
            std::cerr << "--translation-game-shaders requires --game-exe <path>\n";
            return 2;
        }
        const auto result = vultra::translate::RunGameCapture(game_exe, game_args, true);
        const std::string serialized = vultra::json::Serialize(
            vultra::translate::GameCaptureToJson(result, vultra::BuildInfoSummary(),
                                                 vultra::bench::UtcTimestamp()),
            true);
        std::cout << "\nVultra real-game shader extraction\n";
        std::cout << serialized << "\n";

        const auto path = json_path.empty()
                              ? UniqueReportPath(std::string(vultra::reports::Prefix(
                                    vultra::reports::Kind::TranslationGameShaders)))
                              : std::filesystem::path(vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write game shader report: "
                      << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "Game shader report: " << vultra::platform::Utf8FromWide(path.wstring())
                  << "\n";
        if (result.outcome == "setup-failed") return 2;
        return result.success ? 0 : 3;
    }
    if (translation_live_shared) {
        if (options.gpu_indices.size() > 1) {
            std::cerr << "--translation-live-shared accepts at most one DXGI adapter index\n";
            return 2;
        }
        const uint32_t gpu_index =
            options.gpu_indices.empty() ? 0u : options.gpu_indices.front();
        const auto result =
            vultra::bench::RunLiveSharedHarness(draw_capture_dir, gpu_index, validation,
                                                draw_replay_shader_dir,
                                                draw_replay_external,
                                                translation_live_shared_flag,
                                                translation_live_shared_depth,
                                                translation_live_shared_poison_before,
                                                translation_live_shared_reference,
                                                live_shared_chain_dir,
                                                live_shared_second_gpu,
                                                live_shared_chain_dir2,
                                                live_shared_chain_dir3,
                                                live_shared_chain_dir4,
                                                live_shared_chain_dir5);
        const std::string serialized = vultra::json::Serialize(
            vultra::bench::LiveSharedHarnessToJson(result, vultra::BuildInfoSummary(),
                                                  vultra::bench::UtcTimestamp()),
            true);
        std::cout << "\nVultra live-shared ABI-3+ round-trip harness\n";
        std::cout << serialized << "\n";

        const auto path = json_path.empty()
                              ? UniqueReportPath("live-shared-harness-")
                              : std::filesystem::path(vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write live-shared harness report: "
                      << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "Live-shared harness report: "
                  << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
        if (result.success) return 0;
        if (result.outcome == "setup-failed" || result.outcome == "unsupported") return 2;
        return 3;
    }
    if (translation_vgir) {
        const auto graph = vultra::translate::BuildVgirFromCapture(draw_capture_dir);
        const std::string serialized = vultra::json::Serialize(
            vultra::translate::VgirToJson(graph, vultra::BuildInfoSummary(),
                                          vultra::bench::UtcTimestamp()),
            true);
        std::cout << "\nVultra single-draw VGIR\n";
        std::cout << serialized << "\n";

        const auto path = json_path.empty()
                              ? UniqueReportPath("vgir-")
                              : std::filesystem::path(
                                    vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write VGIR report: "
                      << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "VGIR report: " << vultra::platform::Utf8FromWide(path.wstring())
                  << "\n";
        if (!graph.valid) {
            std::cerr << "VGIR capture is invalid: " << graph.error << "\n";
            return 2;
        }
        return 0;
    }
    if (translation_frame_validate) {
        const auto result =
            vultra::translate::ValidateCapturedFrame(draw_capture_dir);
        const std::string serialized = vultra::json::Serialize(
            vultra::translate::FrameValidationToJson(
                result, vultra::BuildInfoSummary(), vultra::bench::UtcTimestamp()),
            true);
        std::cout << "\nVultra captured-frame validation\n";
        std::cout << serialized << "\n";

        const auto path = json_path.empty()
                              ? UniqueReportPath("frame-capture-")
                              : std::filesystem::path(
                                    vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write frame capture report: "
                      << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "Frame capture report: "
                  << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
        if (!result.valid) {
            std::cerr << "Frame capture is invalid: " << result.error << "\n";
            return 2;
        }
        return 0;
    }
    if (translation_frame_sequence) {
        const int replay_gpu =
            options.gpu_indices.empty()
                ? -1
                : static_cast<int>(options.gpu_indices.front());
        std::vector<int> gpu_assignment;
        for (const uint32_t index : options.gpu_indices) {
            gpu_assignment.push_back(static_cast<int>(index));
        }
        const auto result = vultra::translate::RunCapturedFrameSequence(
            draw_capture_dir, validation, replay_gpu, false,
            frame_sequence_image, draw_replay_shader_dir,
            draw_replay_external, gpu_assignment, frame_sequence_multi_group);
        const std::string serialized = vultra::json::Serialize(
            vultra::translate::FrameSequenceToJson(
                result, vultra::BuildInfoSummary(), vultra::bench::UtcTimestamp()),
            true);
        std::cout << "\nVultra captured-frame sequence replay\n";
        std::cout << serialized << "\n";
        const auto path = json_path.empty()
                              ? UniqueReportPath("frame-sequence-")
                              : std::filesystem::path(
                                    vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write frame sequence report: "
                      << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "Frame sequence report: "
                  << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
        if (!result.image_error.empty()) {
            std::cerr << "Frame sequence image export failed: "
                      << result.image_error << "\n";
            return 2;
        }
        if (result.image_exported) {
            std::cout << "Frame sequence image: " << result.image_path << "\n";
        }
        if (!result.success) {
            std::cerr << "Frame sequence replay failed: " << result.error << "\n";
            if (result.outcome == "unsupported-capture" ||
                result.outcome == "setup-failed") {
                return 2;
            }
            return 3;
        }
        return 0;
    }
    if (translation_depth_replay) {
        if (options.gpu_indices.size() > 1) {
            std::cerr << "--translation-depth-replay accepts at most one --gpus index\n";
            return 2;
        }
        const int replay_gpu =
            options.gpu_indices.empty() ? -1
                                        : static_cast<int>(options.gpu_indices.front());
        const auto result = vultra::translate::RunCapturedDepthBackgroundReplay(
            draw_capture_dir, validation, draw_replay_control, replay_gpu);
        const std::string serialized = vultra::json::Serialize(
            vultra::translate::CapturedDrawReplayToJson(result, vultra::BuildInfoSummary(),
                                                        vultra::bench::UtcTimestamp()),
            true);
        std::cout << "\nVultra depth-tested draw replay\n";
        std::cout << serialized << "\n";

        const auto path = json_path.empty()
                              ? UniqueReportPath("depth-replay-")
                              : std::filesystem::path(
                                    vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write depth replay report: "
                      << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "Depth replay report: "
                  << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
        if (result.outcome == "unsupported-capture" ||
            result.outcome == "unsupported-shaders") {
            return 2;
        }
        return result.success ? 0 : 3;
    }
    if (translation_depth_replay_gate) {
        if (options.gpu_indices.size() > 1) {
            std::cerr << "--translation-depth-replay-gate accepts at most one --gpus index\n";
            return 2;
        }
        const int gate_gpu =
            options.gpu_indices.empty() ? -1
                                        : static_cast<int>(options.gpu_indices.front());
        const auto result = vultra::translate::RunCapturedDepthBackgroundReplay(
            draw_capture_dir, true, false, gate_gpu);
        const auto gate = vultra::translate::CheckCapturedDrawReplayGate(result);
        auto report = vultra::translate::CapturedDrawReplayToJson(
            result, vultra::BuildInfoSummary(), vultra::bench::UtcTimestamp());
        report.Set("gate_passed", gate.passed);
        report.Set("gate_reason", gate.reason);
        const std::string serialized = vultra::json::Serialize(report, true);
        std::cout << "\nVultra depth replay validation gate\n";
        std::cout << serialized << "\n";

        const auto path = json_path.empty()
                              ? UniqueReportPath("depth-replay-gate-")
                              : std::filesystem::path(
                                    vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write depth replay gate report: "
                      << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "Depth replay gate report: "
                  << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
        std::cout << (gate.passed ? "GATE PASS: " : "GATE FAIL: ") << gate.reason << "\n";
        if (result.outcome == "unsupported-capture" ||
            result.outcome == "unsupported-shaders") {
            return 2;
        }
        return gate.passed ? 0 : 3;
    }
    if (translation_mrt_replay_gate) {
        if (options.gpu_indices.size() > 1) {
            std::cerr << "--translation-mrt-replay-gate accepts at most one --gpus index\n";
            return 2;
        }
        const int gate_gpu =
            options.gpu_indices.empty() ? -1
                                        : static_cast<int>(options.gpu_indices.front());
        const auto result = vultra::translate::RunCapturedMrtReplay(
            draw_capture_dir, true, false, gate_gpu);
        const auto gate = vultra::translate::CheckCapturedMrtReplayGate(result);
        auto report = vultra::translate::CapturedDrawReplayToJson(
            result, vultra::BuildInfoSummary(), vultra::bench::UtcTimestamp());
        report.Set("gate_passed", gate.passed);
        report.Set("gate_reason", gate.reason);
        const std::string serialized = vultra::json::Serialize(report, true);
        std::cout << "\nVultra MRT replay validation gate\n";
        std::cout << serialized << "\n";

        const auto path = json_path.empty()
                              ? UniqueReportPath("mrt-replay-gate-")
                              : std::filesystem::path(
                                    vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write MRT replay gate report: "
                      << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "MRT replay gate report: "
                  << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
        std::cout << (gate.passed ? "GATE PASS: " : "GATE FAIL: ") << gate.reason
                  << "\n";
        if (result.outcome == "unsupported-capture" ||
            result.outcome == "unsupported-shaders") {
            return 2;
        }
        return gate.passed ? 0 : 3;
    }
    if (translation_instanced_replay) {
        if (options.gpu_indices.size() > 1) {
            std::cerr << "--translation-instanced-replay accepts at most one --gpus index\n";
            return 2;
        }
        const int replay_gpu =
            options.gpu_indices.empty()
                ? -1
                : static_cast<int>(options.gpu_indices.front());
        const auto result = vultra::translate::RunCapturedInstancedReplay(
            draw_capture_dir, validation, instanced_replay_instances,
            instanced_replay_start, replay_gpu,
            instanced_replay_index_count, instanced_replay_vertex_count);
        const std::string serialized = vultra::json::Serialize(
            vultra::translate::CapturedDrawReplayToJson(
                result, vultra::BuildInfoSummary(),
                vultra::bench::UtcTimestamp()),
            true);
        std::cout << "\nVultra instanced replay\n";
        std::cout << serialized << "\n";

        const auto path = json_path.empty()
                              ? UniqueReportPath("instanced-replay-")
                              : std::filesystem::path(
                                    vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write instanced replay report: "
                      << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "Instanced replay report: "
                  << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
        if (result.outcome == "unsupported-instanced-capture") return 2;
        return result.success ? 0 : 3;
    }
    if (translation_mrt_replay) {
        if (options.gpu_indices.size() > 1) {
            std::cerr << "--translation-mrt-replay accepts at most one --gpus index\n";
            return 2;
        }
        const int replay_gpu =
            options.gpu_indices.empty() ? -1
                                        : static_cast<int>(options.gpu_indices.front());
        const auto result = vultra::translate::RunCapturedMrtReplay(
            draw_capture_dir, validation, draw_replay_control, replay_gpu);
        const std::string serialized = vultra::json::Serialize(
            vultra::translate::CapturedDrawReplayToJson(
                result, vultra::BuildInfoSummary(), vultra::bench::UtcTimestamp()),
            true);
        std::cout << "\nVultra MRT replay\n";
        std::cout << serialized << "\n";

        const auto path = json_path.empty()
                              ? UniqueReportPath("mrt-replay-")
                              : std::filesystem::path(
                                    vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write MRT replay report: "
                      << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "MRT replay report: "
                  << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
        if (result.outcome == "unsupported-capture" ||
            result.outcome == "unsupported-shaders") {
            return 2;
        }
        return result.success ? 0 : 3;
    }
    if (translation_stencil_replay_gate) {
        if (options.gpu_indices.size() > 1) {
            std::cerr << "--translation-stencil-replay-gate accepts at most one --gpus index\n";
            return 2;
        }
        const int gate_gpu =
            options.gpu_indices.empty() ? -1
                                        : static_cast<int>(options.gpu_indices.front());
        const auto result = vultra::translate::RunCapturedStencilClearReplay(
            draw_capture_dir, true, false, gate_gpu, stencil_replay_seed);
        const auto gate = vultra::translate::CheckCapturedStencilReplayGate(result);
        auto report = vultra::translate::CapturedDrawReplayToJson(
            result, vultra::BuildInfoSummary(), vultra::bench::UtcTimestamp());
        report.Set("gate_passed", gate.passed);
        report.Set("gate_reason", gate.reason);
        const std::string serialized = vultra::json::Serialize(report, true);
        std::cout << "\nVultra stencil replay validation gate\n";
        std::cout << serialized << "\n";

        const auto path = json_path.empty()
                              ? UniqueReportPath("stencil-replay-gate-")
                              : std::filesystem::path(
                                    vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write stencil replay gate report: "
                      << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "Stencil replay gate report: "
                  << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
        std::cout << (gate.passed ? "GATE PASS: " : "GATE FAIL: ") << gate.reason << "\n";
        if (result.outcome == "unsupported-capture" ||
            result.outcome == "unsupported-shaders") {
            return 2;
        }
        return gate.passed ? 0 : 3;
    }
    if (translation_stencil_replay) {
        if (options.gpu_indices.size() > 1) {
            std::cerr << "--translation-stencil-replay accepts at most one --gpus index\n";
            return 2;
        }
        const int replay_gpu =
            options.gpu_indices.empty() ? -1
                                        : static_cast<int>(options.gpu_indices.front());
        const auto result = vultra::translate::RunCapturedStencilClearReplay(
            draw_capture_dir, validation, stencil_replay_force_fail, replay_gpu,
            stencil_replay_seed);
        const std::string serialized = vultra::json::Serialize(
            vultra::translate::CapturedDrawReplayToJson(result, vultra::BuildInfoSummary(),
                                                        vultra::bench::UtcTimestamp()),
            true);
        std::cout << "\nVultra stencil-buffer replay\n";
        std::cout << serialized << "\n";

        const auto path = json_path.empty()
                              ? UniqueReportPath("stencil-replay-")
                              : std::filesystem::path(
                                    vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write stencil replay report: "
                      << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "Stencil replay report: "
                  << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
        if (result.outcome == "unsupported-capture" ||
            result.outcome == "unsupported-shaders") {
            return 2;
        }
        return result.success ? 0 : 3;
    }
    if (translation_atlyss_preview_gate) {
        if (options.gpu_indices.size() > 1) {
            std::cerr << "--translation-atlyss-preview-gate accepts at most one --gpus index\n";
            return 2;
        }
        const int gate_gpu =
            options.gpu_indices.empty() ? -1
                                        : static_cast<int>(options.gpu_indices.front());
        const auto result = vultra::translate::RunCapturedAtlyssPreviewReplay(
            draw_capture_dir, true, false, gate_gpu);
        const auto gate = vultra::translate::CheckCapturedDrawReplayGate(result);
        auto report = vultra::translate::CapturedDrawReplayToJson(
            result, vultra::BuildInfoSummary(), vultra::bench::UtcTimestamp());
        report.Set("gate_passed", gate.passed);
        report.Set("gate_reason", gate.reason);
        const std::string serialized = vultra::json::Serialize(report, true);
        std::cout << "\nVultra ATLYSS preview replay validation gate\n";
        std::cout << serialized << "\n";

        const auto path = json_path.empty()
                              ? UniqueReportPath("atlyss-preview-gate-")
                              : std::filesystem::path(
                                    vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write ATLYSS preview gate report: "
                      << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "ATLYSS preview gate report: "
                  << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
        std::cout << (gate.passed ? "GATE PASS: " : "GATE FAIL: ") << gate.reason << "\n";
        if (result.outcome == "unsupported-capture" ||
            result.outcome == "unsupported-shaders") {
            return 2;
        }
        return gate.passed ? 0 : 3;
    }
    if (translation_atlyss_preview) {
        if (options.gpu_indices.size() > 1) {
            std::cerr << "--translation-atlyss-preview accepts at most one --gpus index\n";
            return 2;
        }
        const int replay_gpu =
            options.gpu_indices.empty() ? -1
                                        : static_cast<int>(options.gpu_indices.front());
        const auto result = vultra::translate::RunCapturedAtlyssPreviewReplay(
            draw_capture_dir, validation, draw_replay_control, replay_gpu);
        const std::string serialized = vultra::json::Serialize(
            vultra::translate::CapturedDrawReplayToJson(result, vultra::BuildInfoSummary(),
                                                        vultra::bench::UtcTimestamp()),
            true);
        std::cout << "\nVultra ATLYSS character-preview replay\n";
        std::cout << serialized << "\n";

        const auto path = json_path.empty()
                              ? UniqueReportPath("atlyss-preview-")
                              : std::filesystem::path(
                                    vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write ATLYSS preview report: "
                      << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "ATLYSS preview report: "
                  << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
        if (result.outcome == "unsupported-capture" ||
            result.outcome == "unsupported-shaders") {
            return 2;
        }
        return result.success ? 0 : 3;
    }
    if (translation_atlas_replay_gate) {
        if (options.gpu_indices.size() > 1) {
            std::cerr << "--translation-atlas-replay-gate accepts at most one --gpus index\n";
            return 2;
        }
        const int gate_gpu =
            options.gpu_indices.empty() ? -1
                                        : static_cast<int>(options.gpu_indices.front());
        const auto result = vultra::translate::RunCapturedAtlasTextReplay(
            draw_capture_dir, true, false, gate_gpu);
        const auto gate = vultra::translate::CheckCapturedDrawReplayGate(result);
        auto report = vultra::translate::CapturedDrawReplayToJson(
            result, vultra::BuildInfoSummary(), vultra::bench::UtcTimestamp());
        report.Set("gate_passed", gate.passed);
        report.Set("gate_reason", gate.reason);
        const std::string serialized = vultra::json::Serialize(report, true);
        std::cout << "\nVultra two-SRV atlas replay validation gate\n";
        std::cout << serialized << "\n";

        const auto path = json_path.empty()
                              ? UniqueReportPath("atlas-replay-gate-")
                              : std::filesystem::path(
                                    vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write atlas replay gate report: "
                      << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "Atlas replay gate report: "
                  << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
        std::cout << (gate.passed ? "GATE PASS: " : "GATE FAIL: ") << gate.reason << "\n";
        if (result.outcome == "unsupported-capture" ||
            result.outcome == "unsupported-shaders") {
            return 2;
        }
        return gate.passed ? 0 : 3;
    }
    if (translation_atlas_replay) {
        if (options.gpu_indices.size() > 1) {
            std::cerr << "--translation-atlas-replay accepts at most one --gpus index\n";
            return 2;
        }
        const int replay_gpu =
            options.gpu_indices.empty() ? -1
                                        : static_cast<int>(options.gpu_indices.front());
        const auto result = vultra::translate::RunCapturedAtlasTextReplay(
            draw_capture_dir, validation, draw_replay_control, replay_gpu,
            atlas_perturb_srv1);
        const std::string serialized = vultra::json::Serialize(
            vultra::translate::CapturedDrawReplayToJson(result, vultra::BuildInfoSummary(),
                                                        vultra::bench::UtcTimestamp()),
            true);
        std::cout << "\nVultra two-SRV atlas text replay\n";
        std::cout << serialized << "\n";

        const auto path = json_path.empty()
                              ? UniqueReportPath("atlas-replay-")
                              : std::filesystem::path(
                                    vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write atlas replay report: "
                      << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "Atlas replay report: "
                  << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
        if (result.outcome == "unsupported-capture" ||
            result.outcome == "unsupported-shaders") {
            return 2;
        }
        return result.success ? 0 : 3;
    }
    if (translation_draw_replay) {
        if (options.gpu_indices.size() > 1 && draw_replay_tiles <= 1) {
            std::cerr << "--translation-draw-replay accepts at most one --gpus index "
                         "unless --draw-replay-tiles is used\n";
            return 2;
        }
        const int replay_gpu =
            options.gpu_indices.empty() ? -1
                                        : static_cast<int>(options.gpu_indices.front());
        std::vector<int> tile_gpus;
        for (const uint32_t index : options.gpu_indices) {
            tile_gpus.push_back(static_cast<int>(index));
        }
        const auto result = vultra::translate::RunCapturedDrawReplay(
            draw_capture_dir, validation, draw_replay_control,
            draw_replay_perturb_texture, draw_replay_perturb_ubo, replay_gpu,
            draw_replay_shader_dir, draw_replay_external, draw_replay_tiles,
            tile_gpus, !draw_replay_tiles_sequential,
            draw_replay_edge_tolerance, draw_replay_interpolation_tolerance);
        const std::string serialized = vultra::json::Serialize(
            vultra::translate::CapturedDrawReplayToJson(result, vultra::BuildInfoSummary(),
                                                        vultra::bench::UtcTimestamp()),
            true);
        std::cout << "\nVultra real-game draw replay\n";
        std::cout << serialized << "\n";
        if (!draw_replay_image.empty()) {
            std::string image_error;
            std::vector<uint8_t> image_pixels = result.rendered_pixels;
            // 16-bit float targets are tone-mapped to RGBA8 for the BMP.
            if (image_pixels.size() ==
                static_cast<size_t>(result.width) * result.height * 8) {
                std::vector<uint8_t> converted;
                converted.reserve(image_pixels.size() / 2);
                for (size_t i = 0; i + 7 < image_pixels.size(); i += 8) {
                    for (int channel = 0; channel < 4; ++channel) {
                        const uint16_t half =
                            static_cast<uint16_t>(image_pixels[i + channel * 2]) |
                            static_cast<uint16_t>(
                                image_pixels[i + channel * 2 + 1]) << 8;
                        const int exponent = (half >> 10) & 0x1F;
                        const int mantissa = half & 0x3FF;
                        float value = 0.0f;
                        if (exponent == 0) {
                            value = std::ldexp(static_cast<float>(mantissa), -24);
                        } else if (exponent != 31) {
                            value = std::ldexp(static_cast<float>(mantissa | 0x400),
                                               exponent - 25);
                        }
                        if ((half & 0x8000u) != 0) value = -value;
                        value = (std::min)((std::max)(value, 0.0f), 1.0f);
                        converted.push_back(
                            static_cast<uint8_t>(value * 255.0f + 0.5f));
                    }
                }
                image_pixels = std::move(converted);
            }
            if (image_pixels.empty() ||
                !vultra::translate::WriteBmp32(
                    std::filesystem::path(vultra::platform::WideFromUtf8(draw_replay_image)),
                    result.width, result.height, image_pixels,
                    &image_error)) {
                std::cerr << "Draw replay image export failed: "
                          << (image_error.empty() ? "no rendered image" : image_error)
                          << "\n";
            } else {
                std::cout << "Draw replay image: " << draw_replay_image << "\n";
            }
        }

        const auto path = json_path.empty()
                              ? UniqueReportPath(std::string(vultra::reports::Prefix(
                                    vultra::reports::Kind::TranslationGameDrawReplay)))
                              : std::filesystem::path(vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write draw replay report: "
                      << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "Draw replay report: " << vultra::platform::Utf8FromWide(path.wstring())
                  << "\n";
        if (result.outcome == "unsupported-capture" || result.outcome == "unsupported-shaders") {
            return 2;
        }
        return result.success ? 0 : 3;
    }
    if (translation_game_shader) {
        if (game_ps_dxbc.empty()) {
            std::cerr << "--translation-game-shader requires --game-ps-dxbc <path>\n";
            return 2;
        }
        const auto result =
            vultra::translate::RunGameShaderProbe(game_vs_dxbc, game_ps_dxbc, validation,
                                                  game_shader_backend);
        const std::string serialized = vultra::json::Serialize(
            vultra::translate::GameShaderProbeToJson(result, vultra::BuildInfoSummary(),
                                                     vultra::bench::UtcTimestamp()),
            true);
        std::cout << "\nVultra real-game shader translation\n";
        std::cout << serialized << "\n";

        const auto path =
            json_path.empty()
                ? UniqueReportPath(std::string(vultra::reports::Prefix(
                      vultra::reports::Kind::TranslationGameShader)))
                : std::filesystem::path(vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write game shader report: "
                      << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "Game shader report: " << vultra::platform::Utf8FromWide(path.wstring())
                  << "\n";
        if (result.outcome == "setup-failed") return 2;
        return result.success ? 0 : 3;
    }
    if (translation_shader || translation_render_present) {
        const auto result =
            vultra::translate::RunShaderProbe(validation, translation_render_present);
        const std::string serialized = vultra::json::Serialize(
            vultra::translate::ShaderProbeToJson(result, vultra::BuildInfoSummary(),
                                                 vultra::bench::UtcTimestamp()),
            true);
        std::cout << (translation_render_present
                          ? "\nVultra translated render presentation\n"
                          : "\nVultra shader extraction / SPIR-V probe\n");
        std::cout << serialized << "\n";

        const auto path =
            json_path.empty()
                ? UniqueReportPath(std::string(vultra::reports::Prefix(
                      translation_render_present
                          ? vultra::reports::Kind::TranslationRenderPresent
                          : vultra::reports::Kind::TranslationShader)))
                : std::filesystem::path(vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write shader probe report: "
                      << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "Shader probe report: " << vultra::platform::Utf8FromWide(path.wstring())
                  << "\n";
        if (result.outcome == "setup-failed") return 2;
        return result.success ? 0 : 3;
    }

    vultra::vk::Loader loader;
    std::string error;
    if (!loader.Initialize(&error)) {
        std::cerr << "Vulkan initialization failed: " << error << "\n";
        vultra::log::Write(vultra::log::Level::Error, "bench", error);
        return 2;
    }

    vultra::vk::Instance::Options instance_options;
    instance_options.enable_validation = validation;
    instance_options.enable_debug_messages = validation;
    instance_options.enable_surface =
        present_distributed || present_loop || present_afr ||
        present_captured_afr;
    auto instance = vultra::vk::Instance::Create(loader, instance_options, &error);
    if (!instance) {
        std::cerr << "Vulkan instance creation failed: " << error << "\n";
        return 2;
    }
    if (validation && !instance->validation_enabled()) {
        std::cout << "Validation: " << instance->validation_note() << "\n";
    } else if (validation) {
        std::cout << "Validation: enabled\n";
    }

    std::string enumerate_error;
    const auto gpu_list = instance->EnumerateGpus(&enumerate_error);
    if (gpu_list.empty()) {
        std::cerr << "No Vulkan GPUs found: " << enumerate_error << "\n";
        return 2;
    }

    const bool scheduler_other_mode =
        present_distributed || present_loop || present_afr ||
        present_captured_afr || bridge_capabilities || bridge_transfer ||
        bridge_host || bridge_host_memory || bridge_peer_d3d12 ||
        bridge_d3d11_texture || bridge_peer_vram || bridge_same_device ||
        translation_probe || translation_passthrough || translation_present ||
        translation_adapters || translation_features || translation_sample ||
        translation_swapchain || translation_present1 ||
        translation_dxgi_factory || translation_app_capture ||
        translation_game_capture || translation_game_shaders ||
        translation_shader || translation_game_shader ||
        translation_draw_replay || translation_depth_replay ||
        translation_depth_replay_gate || translation_atlas_replay ||
        translation_atlas_replay_gate || translation_atlyss_preview ||
        translation_atlyss_preview_gate || translation_stencil_replay ||
        translation_stencil_replay_gate || translation_mrt_replay || translation_instanced_replay ||
        translation_mrt_replay_gate || stencil_readback_probe ||
        translation_vgir || translation_frame_validate || translation_frame_sequence || translation_live_shared ||
        translation_render_present || list_gpus || benchmark_requested;
    if (scheduler_plan && scheduler_other_mode) {
        std::cerr << "--scheduler-plan cannot be combined with other modes\n";
        return 2;
    }
    if (scheduler_plan && scheduler_cost_model) {
        std::cerr << "--scheduler-plan cannot be combined with --scheduler-cost-model\n";
        return 2;
    }
    if (scheduler_cost_model && !benchmark_requested) {
        std::cerr << "--scheduler-cost-model requires --benchmark render\n";
        return 2;
    }
    if (scheduler_cost_model && benchmark != "render") {
        std::cerr << "--scheduler-cost-model currently supports --benchmark render only\n";
        return 2;
    }
    if (scheduler_enforce && !scheduler_cost_model) {
        std::cerr << "--scheduler-enforce requires --scheduler-cost-model\n";
        return 2;
    }
    if (scheduler_cost_model && !options.multi_gpu) {
        std::cerr << "--scheduler-cost-model cannot be combined with --single-only\n";
        return 2;
    }
    if (scheduler_cost_model && !scheduler_throughput.empty()) {
        std::cerr << "--scheduler-throughput is not used by --benchmark; throughput is measured\n";
        return 2;
    }
    if (scheduler_cost_model && scheduler_simulator_options_set) {
        std::cerr << "scheduler simulator row/frame options cannot be used with --benchmark\n";
        return 2;
    }
    if (!scheduler_plan && !scheduler_cost_model && scheduler_options_set) {
        std::cerr << "scheduler options require --scheduler-plan or --scheduler-cost-model\n";
        return 2;
    }
    if (scheduler_cost_model) {
        std::vector<uint32_t> selected = options.gpu_indices;
        if (selected.empty()) {
            for (uint32_t i = 0; i < gpu_list.size(); ++i) {
                if (gpu_list[i].usable_for_benchmark()) selected.push_back(i);
            }
        }
        std::string selection_error;
        if (!vultra::bench::ValidateGpuIndices(
                selected, gpu_list.size(), &selection_error)) {
            std::cerr << selection_error << "\n";
            return 2;
        }
        if (selected.empty()) {
            std::cerr << "no usable GPU is available for --scheduler-cost-model\n";
            return 2;
        }
        for (const uint32_t index : selected) {
            if (!gpu_list[index].usable_for_benchmark()) {
                std::cerr << "requested GPU index " << index
                          << " is not usable for the benchmark\n";
                return 2;
            }
        }
        if (!scheduler_link.empty() &&
            scheduler_link.size() != selected.size()) {
            std::cerr << "--scheduler-link needs one value per selected GPU (or omit it to use measured links)\n";
            return 2;
        }
        if (!scheduler_latency.empty() &&
            scheduler_latency.size() != selected.size()) {
            std::cerr << "--scheduler-latency needs one value per selected GPU\n";
            return 2;
        }
        for (size_t i = 0; i < scheduler_link.size(); ++i) {
            if (!(scheduler_link[i] > 0.0)) {
                std::cerr << "--scheduler-link values must be positive\n";
                return 2;
            }
            options.scheduler_link_mib_s[selected[i]] = scheduler_link[i];
        }
        for (size_t i = 0; i < scheduler_latency.size(); ++i) {
            if (scheduler_latency[i] < 0.0) {
                std::cerr << "--scheduler-latency values must not be negative\n";
                return 2;
            }
            options.scheduler_latency_ms[selected[i]] = scheduler_latency[i];
        }
        std::vector<vultra::gpu::GpuInfo> selected_infos;
        selected_infos.reserve(selected.size());
        for (const uint32_t index : selected) {
            selected_infos.push_back(gpu_list[index]);
        }
        vultra::bench::SortGpusForBenchmark(selected_infos);
        const uint32_t reference_index = selected_infos.front().index;
        if (scheduler_primary != vultra::sched::kAutoPrimaryGpu &&
            scheduler_primary != reference_index) {
            std::cerr << "benchmark scheduler primary must be the first selected GPU after the benchmark PCI sort (GPU "
                      << reference_index << ")\n";
            return 2;
        }
        options.scheduler_cost_model = true;
        options.scheduler_enforce = scheduler_enforce;
        options.scheduler_target = scheduler_target;
        options.scheduler_primary_gpu = scheduler_primary;
        options.scheduler_sync_ms = scheduler_sync_ms;
        options.scheduler_compose_ms = scheduler_compose_ms;
    }
    if (scheduler_plan) {
        SchedulerPlanOptions plan;
        plan.throughput = scheduler_throughput;
        plan.link = scheduler_link;
        plan.latency = scheduler_latency;
        plan.gpu_indices = options.gpu_indices;
        plan.total_rows = scheduler_total_rows;
        plan.frames = scheduler_frames;
        plan.work_per_row =
            scheduler_work_per_row > 0.0 ? scheduler_work_per_row : 1.0;
        plan.output_per_row =
            scheduler_output_per_row >= 0.0
                ? scheduler_output_per_row
                : static_cast<double>(options.width) * 4.0 / (1024.0 * 1024.0);
        plan.sync_ms = scheduler_sync_ms;
        plan.compose_ms = scheduler_compose_ms;
        plan.variation = scheduler_variation;
        plan.switch_margin = scheduler_switch_margin;
        plan.confirm_frames = scheduler_confirm_frames;
        plan.cooldown = scheduler_cooldown;
        plan.target = scheduler_target;
        plan.primary_gpu = scheduler_primary;
        plan.json_path = json_path;
        return RunSchedulerPlan(gpu_list, plan);
    }

    if ((present_distributed || present_loop || present_afr ||
         present_captured_afr) &&
        (bridge_transfer || bridge_capabilities || bridge_same_device || bridge_host ||
         bridge_host_memory || bridge_peer_d3d12 || bridge_d3d11_texture || bridge_peer_vram || list_gpus ||
         benchmark_requested)) {
        std::cerr << "presentation modes cannot be combined with other modes\n";
        return 2;
    }
    if (present_distributed && present_loop) {
        std::cerr << "--present-distributed cannot be combined with --present-loop\n";
        return 2;
    }
    if (present_afr && (present_distributed || present_loop || present_captured_afr)) {
        std::cerr << "--present-afr cannot be combined with the other presentation modes\n";
        return 2;
    }
    if (present_captured_afr &&
        (present_distributed || present_loop || present_afr)) {
        std::cerr << "--present-captured-afr cannot be combined with the other presentation modes\n";
        return 2;
    }
    if (present_captured_afr && frame_capture_dir.empty()) {
        std::cerr << "--present-captured-afr requires --frame-capture-dir <dir>\n";
        return 2;
    }
    if (!present_captured_afr &&
        (!frame_capture_dir.empty() || captured_afr_force_fallback ||
         captured_afr_force_gpu_fallback || captured_afr_options_set)) {
        std::cerr << "captured-AFR options require --present-captured-afr\n";
        return 2;
    }
    if (!present_afr && (afr_force_fallback || afr_unique_frames_set)) {
        std::cerr << "--afr-force-fallback/--afr-unique-frames require --present-afr\n";
        return 2;
    }
    if ((present_distributed || present_loop) && !options.multi_gpu) {
        std::cerr << "presentation modes require multi-GPU execution\n";
        return 2;
    }
    if (present_distributed) {
        for (const uint32_t index : options.gpu_indices) {
            if (index >= gpu_list.size()) {
                std::cerr << "requested GPU index " << index << " is not usable\n";
                return 2;
            }
        }
        const bool explicit_width = width_set || quick;
        const bool explicit_height = height_set || quick;
        const uint32_t present_width = explicit_width ? options.width : 1280;
        const uint32_t present_height = explicit_height ? options.height : 720;
        if (present_width == 0 || present_height == 0) {
            std::cerr << "invalid presentation dimensions\n";
            return 2;
        }

        vultra::bench::BenchmarkOptions render_options = options;
        render_options.benchmark = "render";
        render_options.multi_gpu = true;
        render_options.iterations = 1;
        render_options.width = present_width;
        render_options.height = present_height;
        std::vector<uint32_t> composed;
        render_options.composed_output = &composed;

        vultra::bench::BenchmarkHarness harness(loader, *instance);
        std::string run_error;
        vultra::bench::SuiteResult suite = harness.Run(render_options, &run_error);
        const vultra::bench::BenchmarkResult* distributed_render = suite.Find("render");
        const bool distributed_validated =
            distributed_render != nullptr && distributed_render->success &&
            distributed_render->distributed_validated;
        const std::string distributed_status =
            distributed_render != nullptr ? distributed_render->status : "not-run";
        const std::string distributed_message =
            distributed_render != nullptr ? distributed_render->message : run_error;
        const uint64_t distributed_mismatched_pixels =
            distributed_render != nullptr ? distributed_render->mismatched_pixels : 0;
        bool fallback_used = false;
        vultra::bench::SuiteResult fallback_suite;
        const vultra::bench::BenchmarkResult* presented_render = distributed_render;
        if (!distributed_validated) {
            fallback_used = true;
            vultra::bench::BenchmarkOptions fallback_options = render_options;
            fallback_options.multi_gpu = false;
            fallback_options.iterations = 1;
            composed.clear();
            fallback_options.composed_output = &composed;
            fallback_suite = harness.Run(fallback_options, &run_error);
            presented_render = fallback_suite.Find("render");
        }
        if (presented_render == nullptr || !presented_render->success ||
            composed.size() != static_cast<size_t>(present_width) * present_height) {
            std::cerr << "Distributed presentation failed: "
                      << (presented_render != nullptr ? presented_render->message : run_error)
                      << "\n";
            return 3;
        }

        const vultra::gpu::GpuInfo* present_gpu = nullptr;
        vultra::present::PresentResult present;
        for (const auto& gpu : gpu_list) {
            if (!gpu.usable_for_benchmark()) continue;
            if (presented_render->reference_gpu != gpu.name) continue;
            vultra::present::PresentOptions present_options;
            present_options.width = present_width;
            present_options.height = present_height;
            present_options.pixels = &composed;
            present_options.enable_validation = validation;
            present = vultra::present::PresentFrame(loader, *instance, gpu, present_options);
            present_gpu = &gpu;
            break;
        }
        if (present_gpu == nullptr || !present.presented) {
            for (const auto& gpu : gpu_list) {
                if (!gpu.usable_for_benchmark()) continue;
                if (present_gpu != nullptr && gpu.name == present_gpu->name) continue;
                vultra::present::PresentOptions present_options;
                present_options.width = present_width;
                present_options.height = present_height;
                present_options.pixels = &composed;
                present_options.enable_validation = validation;
                present = vultra::present::PresentFrame(loader, *instance, gpu, present_options);
                present_gpu = &gpu;
                if (present.success) break;
            }
        }
        if (present_gpu == nullptr) {
            std::cerr << "No usable GPU for presentation\n";
            return 3;
        }

        const bool composed_checksum_match =
            present.composed_checksum == presented_render->BestSide().checksum;
        const bool overall_success = present.success && composed_checksum_match;
        vultra::json::Value report = vultra::present::PresentResultToJson(
            present, vultra::BuildInfoSummary(), vultra::bench::UtcTimestamp());
        report.Set("success", overall_success);
        if (!composed_checksum_match && present.success) {
            report.Set("outcome", "composed-checksum-mismatch");
        }
        report.Set("distributed_validated", distributed_validated);
        report.Set("distributed_status", distributed_status);
        report.Set("distributed_message", distributed_message);
        report.Set("distributed_mismatched_pixels", distributed_mismatched_pixels);
        report.Set("fallback_used", fallback_used);
        report.Set("fallback_status", fallback_used ? presented_render->status : "");
        report.Set("fallback_message",
                   fallback_used ? "single-GPU fallback after distributed validation did not run"
                                 : "");
        report.Set("fallback_mismatched_pixels",
                   fallback_used ? presented_render->mismatched_pixels : 0);
        report.Set("reference_gpu",
                   distributed_render != nullptr ? distributed_render->reference_gpu : "");
        report.Set("presented_reference_gpu", presented_render->reference_gpu);
        report.Set("present_gpu", present_gpu->name);
        report.Set("presented_render_status", presented_render->status);
        report.Set("presented_render_message", presented_render->message);
        report.Set("presented_render_mismatched_pixels", presented_render->mismatched_pixels);
        report.Set("render_iterations", render_options.iterations);
        report.Set("render_passes", render_options.render_passes);
        report.Set("render_layers", render_options.render_layers);
        report.Set("render_composed_checksum",
                   vultra::json::HexU64(presented_render->BestSide().checksum));
        report.Set("composed_checksum_match", composed_checksum_match);
        report.Set("validation_requested", validation);
        report.Set("validation_enabled", instance->validation_enabled());
        const std::string serialized = vultra::json::Serialize(report, true);
        std::cout << "\nVultra distributed presentation\n";
        std::cout << serialized << "\n";

        const auto path = json_path.empty()
                              ? UniqueReportPath(std::string(vultra::reports::Prefix(
                                    vultra::reports::Kind::PresentDistributed)))
                              : std::filesystem::path(vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write distributed presentation report: " << vultra::platform::Utf8FromWide(path.wstring())
                      << "\n";
            return 2;
        }
        std::cout << "Distributed presentation report: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
        return overall_success ? 0 : 3;
    }

    if (present_captured_afr) {
        for (const uint32_t index : options.gpu_indices) {
            if (index >= gpu_list.size()) {
                std::cerr << "requested GPU index " << index << " is not usable\n";
                return 2;
            }
        }
        vultra::bench::CapturedAfrOptions captured_options;
        captured_options.gpu_indices = options.gpu_indices;
        captured_options.max_changed_percent = captured_afr_max_changed;
        captured_options.max_delta_threshold = captured_afr_max_delta;
        captured_options.force_temporal_fallback = captured_afr_force_fallback;
        captured_options.force_secondary_roundtrip_failure =
            captured_afr_force_gpu_fallback;
        captured_options.validation = validation;
        const auto captured = vultra::bench::RunCapturedAfr(
            loader, gpu_list, frame_capture_dir, captured_options);
        if (!captured.success || captured.sequence.frames.empty() ||
            captured.gpu_indices.empty()) {
            auto failure = vultra::bench::CapturedAfrToJson(
                captured, vultra::BuildInfoSummary(),
                vultra::bench::UtcTimestamp());
            failure.Set("outcome", "captured-afr-failed");
            failure.Set("capture_dir", frame_capture_dir);
            failure.Set("max_changed_percent", captured_afr_max_changed);
            failure.Set("max_delta_threshold", captured_afr_max_delta);
            failure.Set("force_temporal_fallback", captured_afr_force_fallback);
            failure.Set("force_gpu_fallback", captured_afr_force_gpu_fallback);
            const std::string serialized = vultra::json::Serialize(failure, true);
            const auto path = json_path.empty()
                                  ? UniqueReportPath("present-captured-afr-")
                                  : std::filesystem::path(
                                        vultra::platform::WideFromUtf8(json_path));
            if (!vultra::platform::WriteTextFile(path, serialized)) {
                std::cerr << "Failed to write captured-AFR failure report: "
                          << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            }
            std::cerr << "Captured-frame AFR failed: "
                      << (captured.error.empty() ? "unknown error" : captured.error)
                      << " (report: "
                      << vultra::platform::Utf8FromWide(path.wstring()) << ")\n";
            return 3;
        }
        const uint32_t primary_index = captured.gpu_indices.front();
        const vultra::gpu::GpuInfo* present_gpu = nullptr;
        for (const auto& gpu : gpu_list) {
            if (gpu.index == primary_index) {
                present_gpu = &gpu;
                break;
            }
        }
        if (present_gpu == nullptr) {
            std::cerr << "captured-AFR primary GPU is not in the enumerated list\n";
            return 3;
        }
        vultra::present::LoopOptions loop_options;
        loop_options.width = captured.sequence.width;
        loop_options.height = captured.sequence.height;
        loop_options.base_pixels = &captured.sequence.frames.front();
        loop_options.frame_sequence = &captured.sequence.frames;
        loop_options.frames = loop_frames_set
                                  ? loop_frames
                                  : static_cast<uint32_t>(
                                        captured.sequence.frames.size());
        loop_options.target_fps = loop_fps;
        loop_options.recreate_every = loop_recreate_every;
        loop_options.resize_at_frame = loop_resize_at;
        loop_options.resize_back_at_frame = loop_resize_back_at;
        if (loop_resize_at > 0) {
            loop_options.resize_width =
                loop_resize_width > 0 ? loop_resize_width : captured.sequence.width;
            loop_options.resize_height =
                loop_resize_height > 0 ? loop_resize_height : captured.sequence.height;
        }
        const auto loop = vultra::present::PresentLoop(
            loader, *instance, *present_gpu, loop_options);
        const bool success = loop.success;
        auto report = vultra::present::LoopResultToJson(
            loop, vultra::BuildInfoSummary(), vultra::bench::UtcTimestamp());
        report.Set("success", success);
        report.Set("captured_afr", true);
        report.Set("capture_dir", frame_capture_dir);
        report.Set("max_changed_percent", captured_afr_max_changed);
        report.Set("max_delta_threshold", captured_afr_max_delta);
        report.Set("force_temporal_fallback", captured_afr_force_fallback);
        report.Set("force_gpu_fallback", captured_afr_force_gpu_fallback);
        report.Set("captured_width", captured.sequence.width);
        report.Set("captured_height", captured.sequence.height);
        report.Set("captured_dxgi_format", captured.sequence.dxgi_format);
        report.Set("captured_frame_count",
                   static_cast<uint32_t>(captured.sequence.frames.size()));
        report.Set("temporal_compatible", captured.temporal_compatible);
        report.Set("temporal_reason", captured.temporal.reason);
        report.Set("temporal_max_changed_pixels",
                   captured.temporal.max_changed_pixels);
        report.Set("temporal_max_changed_fraction",
                   captured.temporal.max_changed_fraction);
        report.Set("temporal_max_delta", captured.temporal.max_delta);
        report.Set("temporal_mean_delta", captured.temporal.mean_delta);
        report.Set("single_gpu_fallback", captured.single_gpu_fallback);
        report.Set("fallback_reason", captured.fallback_reason);
        report.Set("fallback_frames", captured.fallback_frames);
        report.Set("afr_gpus", [&]() {
            std::string text;
            for (const auto& name : captured.gpu_names) {
                if (!text.empty()) text += ",";
                text += name;
            }
            return text;
        }());
        report.Set("afr_frame_assigned_gpu", [&]() {
            std::string text;
            for (const uint32_t value : captured.assigned_gpu_indices) {
                if (!text.empty()) text += ",";
                text += std::to_string(value);
            }
            return text;
        }());
        report.Set("afr_frame_effective_gpu", [&]() {
            std::string text;
            for (const uint32_t value : captured.effective_gpu_indices) {
                if (!text.empty()) text += ",";
                text += std::to_string(value);
            }
            return text;
        }());
        report.Set("afr_frame_fallback", [&]() {
            std::string text;
            for (const bool value : captured.fallback) {
                if (!text.empty()) text += ",";
                text += value ? "1" : "0";
            }
            return text;
        }());
        report.Set("afr_frame_checksums", [&]() {
            std::string text;
            for (const uint64_t value : captured.frame_checksums) {
                if (!text.empty()) text += ",";
                text += vultra::json::HexU64(value);
            }
            return text;
        }());
        report.Set("outcome",
                   success ? (captured.single_gpu_fallback
                                  ? (captured.temporal_compatible
                                         ? "captured-afr-single-gpu"
                                         : "captured-afr-temporal-fallback")
                                  : captured.fallback_frames > 0
                                        ? "captured-afr-gpu-fallback"
                                        : "captured-afr-validated")
                           : "captured-afr-failed");
        report.Set("note",
                   "Real consecutive Present frames captured by the DXGI swapchain "
                   "proxy. A conservative inter-frame changed-pixel/delta check "
                   "decides temporal compatibility; incompatible or forced "
                   "sequences use the primary GPU for every frame. Each frame is "
                   "executed through a GPU upload/copy/readback round-trip on its "
                   "assigned GPU, then the sequence is presented with pacing and "
                   "per-frame readback validation. Host-staged, offline capture; "
                   "not live in-game AFR.");
        const std::string serialized = vultra::json::Serialize(report, true);
        std::cout << "\nVultra captured-frame AFR presentation\n";
        std::cout << serialized << "\n";
        const auto path = json_path.empty()
                              ? UniqueReportPath("present-captured-afr-")
                              : std::filesystem::path(
                                    vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write captured-AFR report: "
                      << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "Captured-AFR report: "
                  << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
        return success ? 0 : 3;
    }

    if (present_afr) {
        for (const uint32_t index : options.gpu_indices) {
            if (index >= gpu_list.size()) {
                std::cerr << "requested GPU index " << index << " is not usable\n";
                return 2;
            }
        }
        const bool explicit_width = width_set || quick;
        const bool explicit_height = height_set || quick;
        const uint32_t afr_width = explicit_width ? options.width : 1280;
        const uint32_t afr_height = explicit_height ? options.height : 720;
        if (afr_width == 0 || afr_height == 0) {
            std::cerr << "invalid AFR dimensions\n";
            return 2;
        }
        vultra::bench::AfrRenderOptions afr_options;
        afr_options.width = afr_width;
        afr_options.height = afr_height;
        afr_options.unique_frames = (std::min)(afr_unique_frames, loop_frames);
        afr_options.layers = (std::min<uint32_t>)(options.render_layers, 8);
        afr_options.passes = (std::min<uint32_t>)(options.render_passes, 8);
        afr_options.seed = options.seed;
        afr_options.gpu_indices = options.gpu_indices;
        afr_options.force_secondary_mismatch = afr_force_fallback;
        const auto afr = vultra::bench::RenderAfrFrames(loader, gpu_list, afr_options);
        if (!afr.success || afr.frames.empty() || afr.gpu_indices.empty()) {
            vultra::json::Value failure = vultra::json::Value::Object{};
            failure.Set("tool", "vultra_afr_presentation");
            failure.Set("success", false);
            failure.Set("outcome", "afr-render-failed");
            failure.Set("error", afr.error.empty() ? "no frames" : afr.error);
            failure.Set("build", vultra::BuildInfoSummary());
            failure.Set("timestamp", vultra::bench::UtcTimestamp());
            const std::string serialized = vultra::json::Serialize(failure, true);
            const auto path = json_path.empty()
                                  ? UniqueReportPath("present-afr-")
                                  : std::filesystem::path(
                                        vultra::platform::WideFromUtf8(json_path));
            if (!vultra::platform::WriteTextFile(path, serialized)) {
                std::cerr << "Failed to write AFR failure report: "
                          << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            }
            std::cerr << "AFR render failed: "
                      << (afr.error.empty() ? "no frames" : afr.error)
                      << " (report: "
                      << vultra::platform::Utf8FromWide(path.wstring()) << ")\n";
            return 3;
        }
        const uint32_t primary_index = afr.gpu_indices.front();
        const vultra::gpu::GpuInfo* present_gpu = nullptr;
        for (const auto& gpu : gpu_list) {
            if (gpu.index == primary_index) {
                present_gpu = &gpu;
                break;
            }
        }
        if (present_gpu == nullptr) {
            std::cerr << "AFR primary GPU is not in the enumerated list\n";
            return 3;
        }

        vultra::present::LoopOptions loop_options;
        loop_options.width = afr_width;
        loop_options.height = afr_height;
        loop_options.base_pixels = &afr.frames.front();
        loop_options.frame_sequence = &afr.frames;
        loop_options.frames = loop_frames;
        loop_options.target_fps = loop_fps;
        loop_options.recreate_every = loop_recreate_every;
        loop_options.resize_at_frame = loop_resize_at;
        loop_options.resize_back_at_frame = loop_resize_back_at;
        if (loop_resize_at > 0) {
            loop_options.resize_width =
                loop_resize_width > 0 ? loop_resize_width : afr_width;
            loop_options.resize_height =
                loop_resize_height > 0 ? loop_resize_height : afr_height;
        }
        const auto loop = vultra::present::PresentLoop(
            loader, *instance, *present_gpu, loop_options);

        const auto join_u32 = [](const std::vector<uint32_t>& values) {
            std::string text;
            for (const uint32_t value : values) {
                if (!text.empty()) text += ",";
                text += std::to_string(value);
            }
            return text;
        };
        const auto join_bool = [](const std::vector<bool>& values) {
            std::string text;
            for (const bool value : values) {
                if (!text.empty()) text += ",";
                text += value ? "1" : "0";
            }
            return text;
        };
        const auto join_hex = [](const std::vector<uint64_t>& values) {
            std::string text;
            for (const uint64_t value : values) {
                if (!text.empty()) text += ",";
                text += vultra::json::HexU64(value);
            }
            return text;
        };
        const auto join_names = [](const std::vector<std::string>& values) {
            std::string text;
            for (const auto& value : values) {
                if (!text.empty()) text += ",";
                text += value;
            }
            return text;
        };

        const bool success = loop.success;
        auto report = vultra::present::LoopResultToJson(
            loop, vultra::BuildInfoSummary(), vultra::bench::UtcTimestamp());
        report.Set("success", success);
        report.Set("afr", true);
        report.Set("afr_primary_gpu", present_gpu->name);
        report.Set("afr_gpus", join_names(afr.gpu_names));
        report.Set("afr_unique_frames", static_cast<uint32_t>(afr.frames.size()));
        report.Set("afr_fallback_frames", afr.fallback_frames);
        report.Set("afr_single_gpu_fallback", afr.single_gpu_fallback);
        report.Set("afr_force_fallback", afr_force_fallback);
        report.Set("afr_frame_assigned_gpu",
                   join_u32(afr.frame_assigned_gpu_indices));
        // Keep afr_frame_gpu as the assigned GPU for schema-1 compatibility;
        // afr_frame_effective_gpu reflects fallback substitution.
        report.Set("afr_frame_gpu", join_u32(afr.frame_assigned_gpu_indices));
        report.Set("afr_frame_effective_gpu", join_u32(afr.frame_gpu_indices));
        report.Set("afr_frame_fallback", join_bool(afr.fallback));
        report.Set("afr_frame_checksums", join_hex(afr.checksums));
        report.Set("note",
                   "Precomputed alternating-frame AFR probe. Each unique frame is "
                   "rendered on its assigned GPU and validated against the same "
                   "seed on the primary GPU; mismatches fall back to the primary. "
                   "The paced loop then uploads, presents and readback-validates "
                   "each frame on the primary swapchain. Host-staged, not "
                   "zero-copy or a live game.");
        report.Set("outcome",
                   success ? (afr.single_gpu_fallback
                                  ? "afr-loop-validated-single-gpu"
                                  : afr.fallback_frames > 0
                                        ? "afr-loop-validated-with-fallback"
                                        : "afr-loop-validated")
                           : "afr-loop-failed");
        const std::string serialized = vultra::json::Serialize(report, true);
        std::cout << "\nVultra AFR presentation\n";
        std::cout << serialized << "\n";

        const auto path = json_path.empty()
                              ? UniqueReportPath("present-afr-")
                              : std::filesystem::path(
                                    vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write AFR report: "
                      << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "AFR report: "
                  << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
        return success ? 0 : 3;
    }

    if (present_loop) {
        for (const uint32_t index : options.gpu_indices) {
            if (index >= gpu_list.size()) {
                std::cerr << "requested GPU index " << index << " is not usable\n";
                return 2;
            }
        }
        const bool explicit_width = width_set || quick;
        const bool explicit_height = height_set || quick;
        const uint32_t loop_width = explicit_width ? options.width : 1280;
        const uint32_t loop_height = explicit_height ? options.height : 720;
        if (loop_width == 0 || loop_height == 0) {
            std::cerr << "invalid presentation dimensions\n";
            return 2;
        }

        vultra::bench::BenchmarkOptions render_options = options;
        render_options.benchmark = "render";
        render_options.multi_gpu = true;
        render_options.iterations = 1;
        render_options.width = loop_width;
        render_options.height = loop_height;
        std::vector<uint32_t> composed;
        render_options.composed_output = &composed;

        vultra::bench::BenchmarkHarness harness(loader, *instance);
        std::string run_error;
        vultra::bench::SuiteResult suite = harness.Run(render_options, &run_error);
        const vultra::bench::BenchmarkResult* distributed_render = suite.Find("render");
        const bool distributed_validated =
            distributed_render != nullptr && distributed_render->success &&
            distributed_render->distributed_validated;
        const std::string distributed_status =
            distributed_render != nullptr ? distributed_render->status : "not-run";
        const std::string distributed_message =
            distributed_render != nullptr ? distributed_render->message : run_error;
        const uint64_t distributed_mismatched_pixels =
            distributed_render != nullptr ? distributed_render->mismatched_pixels : 0;
        bool fallback_used = false;
        vultra::bench::SuiteResult fallback_suite;
        const vultra::bench::BenchmarkResult* presented_render = distributed_render;
        if (!distributed_validated) {
            fallback_used = true;
            vultra::bench::BenchmarkOptions fallback_options = render_options;
            fallback_options.multi_gpu = false;
            fallback_options.iterations = 1;
            composed.clear();
            fallback_options.composed_output = &composed;
            fallback_suite = harness.Run(fallback_options, &run_error);
            presented_render = fallback_suite.Find("render");
        }
        if (presented_render == nullptr || !presented_render->success ||
            composed.size() != static_cast<size_t>(loop_width) * loop_height) {
            std::cerr << "Presentation loop failed: "
                      << (presented_render != nullptr ? presented_render->message : run_error)
                      << "\n";
            return 3;
        }

        const vultra::gpu::GpuInfo* present_gpu = nullptr;
        for (const auto& gpu : gpu_list) {
            if (!gpu.usable_for_benchmark()) continue;
            if (presented_render->reference_gpu == gpu.name) {
                present_gpu = &gpu;
                break;
            }
            if (present_gpu == nullptr) present_gpu = &gpu;
        }
        if (present_gpu == nullptr) {
            std::cerr << "No usable GPU for presentation loop\n";
            return 3;
        }

        vultra::present::LoopOptions loop_options;
        loop_options.width = loop_width;
        loop_options.height = loop_height;
        loop_options.base_pixels = &composed;
        loop_options.frames = loop_frames;
        loop_options.target_fps = loop_fps;
        loop_options.recreate_every = loop_recreate_every;
        loop_options.resize_at_frame = loop_resize_at;
        loop_options.resize_back_at_frame = loop_resize_back_at;
        if (loop_resize_at > 0) {
            loop_options.resize_width = loop_resize_width > 0 ? loop_resize_width : loop_width;
            loop_options.resize_height = loop_resize_height > 0 ? loop_resize_height : loop_height;
        }
        const vultra::present::LoopResult loop =
            vultra::present::PresentLoop(loader, *instance, *present_gpu, loop_options);

        const bool composed_checksum_match =
            loop.base_checksum == presented_render->BestSide().checksum;
        const bool overall_success = loop.success && composed_checksum_match;
        vultra::json::Value report = vultra::present::LoopResultToJson(
            loop, vultra::BuildInfoSummary(), vultra::bench::UtcTimestamp());
        report.Set("success", overall_success);
        if (!composed_checksum_match && loop.success) {
            report.Set("outcome", "composed-checksum-mismatch");
        }
        report.Set("distributed_validated", distributed_validated);
        report.Set("distributed_status", distributed_status);
        report.Set("distributed_message", distributed_message);
        report.Set("distributed_mismatched_pixels", distributed_mismatched_pixels);
        report.Set("fallback_used", fallback_used);
        report.Set("fallback_status", fallback_used ? presented_render->status : "");
        report.Set("fallback_message",
                   fallback_used ? "single-GPU fallback after distributed validation did not run"
                                 : "");
        report.Set("presented_render_status", presented_render->status);
        report.Set("presented_render_message", presented_render->message);
        report.Set("presented_reference_gpu", presented_render->reference_gpu);
        report.Set("present_gpu", present_gpu->name);
        report.Set("render_composed_checksum",
                   vultra::json::HexU64(presented_render->BestSide().checksum));
        report.Set("composed_checksum_match", composed_checksum_match);
        report.Set("validation_requested", validation);
        report.Set("validation_enabled", instance->validation_enabled());
        const std::string serialized = vultra::json::Serialize(report, true);
        std::cout << "\nVultra distributed presentation loop\n";
        std::cout << serialized << "\n";

        const auto path = json_path.empty()
                              ? UniqueReportPath(std::string(vultra::reports::Prefix(
                                    vultra::reports::Kind::PresentLoop)))
                              : std::filesystem::path(vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write presentation loop report: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "Presentation loop report: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
        return overall_success ? 0 : 3;
    }

    if (bridge_host && (bridge_transfer || bridge_capabilities || bridge_same_device || list_gpus ||
                        benchmark_requested || bridge_host_memory || bridge_peer_d3d12 ||
                        bridge_d3d11_texture || bridge_peer_vram)) {
        std::cerr << "--bridge-host cannot be combined with other modes\n";
        return 2;
    }
    if (bridge_host_memory && (bridge_transfer || bridge_capabilities || bridge_same_device || list_gpus ||
                               benchmark_requested || bridge_host || bridge_peer_d3d12 ||
                               bridge_d3d11_texture || bridge_peer_vram)) {
        std::cerr << "--bridge-host-memory cannot be combined with other modes\n";
        return 2;
    }
    if (bridge_peer_d3d12 && (bridge_transfer || bridge_capabilities || bridge_same_device || list_gpus ||
                              benchmark_requested || bridge_host || bridge_host_memory ||
                              bridge_d3d11_texture || bridge_peer_vram)) {
        std::cerr << "--bridge-peer-d3d12 cannot be combined with other modes\n";
        return 2;
    }
    if (bridge_d3d11_texture && (bridge_transfer || bridge_capabilities || bridge_same_device || list_gpus ||
                                 benchmark_requested || bridge_host || bridge_host_memory ||
                                 bridge_peer_d3d12 || bridge_peer_vram)) {
        std::cerr << "--bridge-d3d11-texture cannot be combined with other modes\n";
        return 2;
    }
    if (bridge_peer_vram && (bridge_transfer || bridge_capabilities || bridge_same_device || list_gpus ||
                             benchmark_requested || bridge_host || bridge_host_memory ||
                             bridge_peer_d3d12 || bridge_d3d11_texture)) {
        std::cerr << "--bridge-peer-vram cannot be combined with other modes\n";
        return 2;
    }
    if (bridge_peer_vram) {
        if (options.gpu_indices.size() > 2) {
            std::cerr << "--bridge-peer-vram accepts at most two GPU indices\n";
            return 2;
        }
        const auto result =
            vultra::bench::RunPeerVramProbe(gpu_list, options.gpu_indices, options.iterations);
        const std::string serialized = vultra::json::Serialize(
            vultra::bench::PeerVramToJson(result, vultra::BuildInfoSummary(), vultra::bench::UtcTimestamp()),
            true);
        std::cout << "\nVultra CUDA peer-VRAM probe\n";
        std::cout << serialized << "\n";

        const auto path = json_path.empty()
                              ? UniqueReportPath("peer-vram-")
                              : std::filesystem::path(vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write peer-VRAM report: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "Peer-VRAM report: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
        if (result.success) return 0;
        if (result.outcome == "setup-failed" || result.outcome == "unsupported") return 2;
        return 3;
    }
    if (bridge_d3d11_texture) {
        if (options.gpu_indices.size() > 1) {
            std::cerr << "--bridge-d3d11-texture accepts at most one GPU index\n";
            return 2;
        }
        std::vector<uint8_t> upload;
        if (bridge_d3d11_handoff) {
            if (draw_capture_dir.empty()) {
                std::cerr << "--bridge-d3d11-handoff requires --draw-capture-dir\n";
                return 2;
            }
            const int import_gpu = options.gpu_indices.empty()
                                       ? 0
                                       : static_cast<int>(options.gpu_indices.front());
            const int render_gpu =
                bridge_render_gpu >= 0
                    ? bridge_render_gpu
                    : (import_gpu == 0 ? 1 : 0);
            const auto rendered = vultra::translate::RunCapturedDrawReplay(
                draw_capture_dir, validation, false, false, false, render_gpu,
                draw_replay_shader_dir, draw_replay_external);
            if (!rendered.success || rendered.rendered_pixels.empty() ||
                rendered.width < 1024 || rendered.height < 1024) {
                std::cerr << "handoff render failed: "
                          << (rendered.error.empty()
                                  ? "capture is smaller than 1024x1024"
                                  : rendered.error)
                          << "\n";
                return 3;
            }
            std::cout << "rendered draw on " << rendered.vulkan_gpu
                      << " (gpu " << render_gpu << "), importing on gpu "
                      << import_gpu << "\n";
            upload.resize(1024 * 1024 * 4);
            for (uint32_t y = 0; y < 1024; ++y) {
                std::memcpy(upload.data() + static_cast<size_t>(y) * 1024 * 4,
                            rendered.rendered_pixels.data() +
                                static_cast<size_t>(y) * rendered.width * 4,
                            1024 * 4);
            }
        } else if (bridge_d3d11_texture_upload) {
            // Deterministic RGBA8 gradient so the D3D11 readback can prove the
            // host-memory upload reached the shared texture.
            upload.resize(1024 * 1024 * 4);
            for (uint32_t y = 0; y < 1024; ++y) {
                for (uint32_t x = 0; x < 1024; ++x) {
                    uint8_t* pixel = upload.data() + (static_cast<size_t>(y) * 1024 + x) * 4;
                    pixel[0] = static_cast<uint8_t>(x * 255 / 1023);
                    pixel[1] = static_cast<uint8_t>(y * 255 / 1023);
                    pixel[2] = static_cast<uint8_t>((x ^ y) & 0xFF);
                    pixel[3] = 255;
                }
            }
        }
        const auto result = vultra::bench::RunD3d11TextureShareProbe(
            *instance, gpu_list, options.gpu_indices, bridge_d3d11_texture_typeless,
            upload.empty() ? nullptr : &upload);
        const std::string serialized = vultra::json::Serialize(
            vultra::bench::D3d11TextureShareToJson(result, vultra::BuildInfoSummary(),
                                                   vultra::bench::UtcTimestamp()),
            true);
        std::cout << "\nVultra D3D11/Vulkan shared-texture probe\n";
        std::cout << serialized << "\n";

        const auto path = json_path.empty()
                              ? UniqueReportPath("shared-texture-")
                              : std::filesystem::path(vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write shared-texture report: "
                      << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "Shared-texture report: " << vultra::platform::Utf8FromWide(path.wstring())
                  << "\n";
        if (result.success) return 0;
        if (result.outcome == "setup-failed" || result.outcome == "unsupported") return 2;
        return 3;
    }
    if (bridge_peer_d3d12) {
        if (options.gpu_indices.size() > 2) {
            std::cerr << "--bridge-peer-d3d12 accepts at most two GPU indices\n";
            return 2;
        }
        const auto result = vultra::bench::RunD3d12PeerProbe(
            gpu_list, options.gpu_indices, options.iterations, validation);
        const std::string serialized = vultra::json::Serialize(
            vultra::bench::D3d12PeerToJson(result, vultra::BuildInfoSummary(), vultra::bench::UtcTimestamp()),
            true);
        std::cout << "\nVultra D3D12 cross-adapter peer probe\n";
        if (validation) {
            std::cout << "D3D12 debug layer: " << result.debug_layer_status << "\n";
        }
        std::cout << serialized << "\n";

        const auto path = json_path.empty()
                              ? UniqueReportPath("peer-d3d12-")
                              : std::filesystem::path(vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write D3D12 peer report: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "D3D12 peer report: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
        if (result.success) return 0;
        if (result.outcome == "setup-failed" || result.outcome == "unsupported") return 2;
        return 3;
    }
    if (bridge_host_memory) {
        if (options.gpu_indices.size() > 2) {
            std::cerr << "--bridge-host-memory accepts at most two GPU indices\n";
            return 2;
        }
        const auto result = vultra::bench::RunHostMemoryBridge(
            loader, *instance, gpu_list, options.gpu_indices, options.iterations);
        const std::string serialized = vultra::json::Serialize(
            vultra::bench::HostMemoryBridgeToJson(result, vultra::BuildInfoSummary(),
                                                  vultra::bench::UtcTimestamp()),
            true);
        std::cout << "\nVultra shared-host-memory cross-device transfer\n";
        std::cout << serialized << "\n";

        const auto path = json_path.empty()
                              ? UniqueReportPath("bridge-host-memory-")
                              : std::filesystem::path(vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write shared-host-memory report: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "Shared-host-memory report: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
        if (result.success) return 0;
        if (result.outcome == "setup-failed" || result.outcome == "unsupported") return 2;
        return 3;
    }
    if (bridge_host) {
        if (options.gpu_indices.size() > 2) {
            std::cerr << "--bridge-host accepts at most two GPU indices\n";
            return 2;
        }
        const auto result = vultra::bench::RunHostBridgeBenchmark(
            loader, *instance, gpu_list, options.gpu_indices, options.iterations);
        const std::string serialized = vultra::json::Serialize(
            vultra::bench::HostBridgeToJson(result, vultra::BuildInfoSummary(), vultra::bench::UtcTimestamp()),
            true);
        std::cout << "\nVultra host-staged cross-device transfer\n";
        std::cout << serialized << "\n";

        const auto path = json_path.empty()
                              ? UniqueReportPath("bridge-host-")
                              : std::filesystem::path(vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write host bridge report: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "Host bridge report: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
        if (result.success) return 0;
        if (result.outcome == "setup-failed" || result.outcome == "unsupported") return 2;
        return 3;
    }

    if (bridge_same_device && !bridge_transfer) {
        std::cerr << "--bridge-same-device is only valid with --bridge-transfer\n";
        return 2;
    }
    if (bridge_transfer) {
        if (!bridge_same_device) {
            std::cerr << "OPAQUE_WIN32 import requires the same physical GPU; use --bridge-same-device\n";
            return 2;
        }
        std::vector<uint32_t> bridge_gpus = options.gpu_indices;
        if (bridge_gpus.empty()) {
            for (const auto& gpu : gpu_list) {
                if (gpu.usable_for_benchmark() && gpu.supports_external_memory_win32) {
                    bridge_gpus = {gpu.index, gpu.index};
                    break;
                }
            }
            if (bridge_gpus.empty()) {
                std::cerr << "no usable external-memory GPU found\n";
                return 2;
            }
        } else if (bridge_gpus.size() == 1) {
            bridge_gpus.push_back(bridge_gpus.front());
        } else {
            std::cerr << "--bridge-transfer accepts one --gpus index (same physical GPU)\n";
            return 2;
        }
        const auto result = vultra::bench::RunBridgeTransferProbe(
            loader, *instance, gpu_list, bridge_gpus, options.iterations);
        const std::string serialized = vultra::json::Serialize(
            vultra::bench::BridgeTransferToJson(result, vultra::BuildInfoSummary(), vultra::bench::UtcTimestamp()),
            true);
        std::cout << "\nVultra Bridge transfer probe\n";
        std::cout << serialized << "\n";

        const auto path = json_path.empty()
                              ? UniqueReportPath("bridge-transfer-")
                              : std::filesystem::path(vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write bridge transfer report: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "Bridge transfer report: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
        if (!result.attempted || result.outcome == "setup-failed" || result.outcome == "unsupported") {
            std::cerr << "Bridge transfer setup failed: " << result.error << "\n";
            return 2;
        }
        if (result.outcome == "external-validated") return 0;
        if (result.outcome == "fallback-only") {
            std::cerr << "External handle path failed; CPU-staged fallback verified. "
                      << (result.error.empty() ? "" : result.error) << "\n";
            return 0;
        }
        return 3;
    }

    if (bridge_capabilities) {
        const auto support = vultra::bench::QueryBridgeSupport(loader.functions(), gpu_list);
        const std::string serialized = vultra::json::Serialize(
            vultra::bench::BridgeSupportToJson(support, vultra::BuildInfoSummary(), vultra::bench::UtcTimestamp()),
            true);
        std::cout << "\nVultra Bridge capability probe (read-only)\n";
        std::cout << serialized << "\n";

        const auto path = json_path.empty()
                              ? (vultra::paths::BenchmarkDir() /
                                 ("bridge-" + vultra::paths::TimestampForFilename() + ".json"))
                              : std::filesystem::path(vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, serialized)) {
            std::cerr << "Failed to write bridge capability report: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "Bridge capability report: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
        return 0;
    }

    vultra::bench::BenchmarkHarness harness(loader, *instance);

    if (list_gpus) {
        std::cout << "\nVulkan devices:\n";
        for (const auto& gpu : gpu_list) PrintGpuDetails(gpu);

        // Also emit a JSON snapshot for the launcher/automation.
        std::string list_error;
        const auto suite = harness.List(&list_error, validation);
        if (!list_error.empty() || suite.gpus.empty()) {
            std::cerr << "GPU snapshot failed: "
                      << (list_error.empty() ? "no devices in snapshot" : list_error) << "\n";
            return 2;
        }
        const auto path = json_path.empty()
                              ? UniqueReportPath("gpus-")
                              : std::filesystem::path(vultra::platform::WideFromUtf8(json_path));
        if (!vultra::platform::WriteTextFile(path, vultra::json::Serialize(suite.ToJson(), true))) {
            std::cerr << "Failed to write GPU snapshot: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
            return 2;
        }
        std::cout << "GPU snapshot: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
        return 0;
    }

    std::cout << "\nRunning benchmark: " << options.benchmark << " at " << options.width << "x" << options.height
              << ", " << options.iterations << " iterations, compute " << options.compute_passes
              << " passes, render " << options.render_passes << " passes x " << options.render_layers
              << " layers, seed " << options.seed << ", multi-GPU=" << (options.multi_gpu ? "on" : "off") << "\n\n";

    const auto suite = harness.Run(
        options, &error,
        [](const std::string& message) { std::cout << "  " << message << "\n" << std::flush; });

    if (!error.empty()) {
        std::cerr << "Benchmark failed to start: " << error << "\n";
        vultra::log::Write(vultra::log::Level::Error, "bench", error);
        return 2;
    }

    for (const auto& result : suite.benchmarks) PrintResult(result);

    const auto path = json_path.empty()
                          ? UniqueReportPath("benchmark-")
                          : std::filesystem::path(vultra::platform::WideFromUtf8(json_path));
    const std::string serialized = vultra::json::Serialize(suite.ToJson(), true);
    const bool report_written = vultra::platform::WriteTextFile(path, serialized);
    if (!report_written) {
        std::cerr << "Failed to write JSON report: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
    } else {
        std::cout << "JSON report: " << vultra::platform::Utf8FromWide(path.wstring()) << "\n";
    }

    bool scheduler_skipped = false;
    for (const auto& result : suite.benchmarks) {
        if (result.status == "distributed-skipped-scheduler") {
            scheduler_skipped = true;
        }
    }
    if (options.multi_gpu && !suite.distributed_validated() &&
        !scheduler_skipped) {
        std::cerr << "Distributed validation was requested but did not complete successfully.\n";
    }
    if (!report_written) return 2;
    if (!suite.all_valid()) return 3;
    return 0;
}
