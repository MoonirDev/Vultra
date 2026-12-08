#pragma once

#include "vultra/core/json.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace vultra::translate {

// Minimal VGIR (Vultra Graphics Intermediate Representation) node set for a
// single captured D3D11 draw. This is intentionally conservative: it records
// the command state and the resources the draw reads/writes, but it does not
// yet model frame ordering, queues, barriers, aliasing or multiple passes.
struct VgirInputElement {
    std::string semantic;
    uint32_t semantic_index = 0;
    uint32_t format = 0;
    uint32_t offset = 0;
    uint32_t slot = 0;
};

struct VgirResource {
    std::string id;
    std::string kind;   // "buffer" or "texture"
    std::string usage;  // "vertex", "index", "constant", "srv", "render-target"
    std::string format; // human-readable DXGI format name where known
    uint64_t bytes = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t stride = 0;
    uint32_t mips = 0;
    uint32_t samples = 0;
    // The proxy resolves a multisampled render target before capturing it.
    // When true, `samples` is the source sample count and the captured bytes
    // are single-sample resolved pixels.
    bool resolved_on_capture = false;
    bool changed = false;
    std::string before_checksum;
    std::string after_checksum;
};

struct VgirPass {
    std::string id;
    std::string kind;      // "draw"
    std::string draw_type; // "Draw" or "DrawIndexed"
    uint32_t index_count = 0;
    uint32_t vertex_count = 0;
    uint32_t instances = 1;
    uint32_t start_index = 0;
    int32_t base_vertex = 0;
    std::string topology;
    std::string vs_hash;
    std::string ps_hash;
    bool blend = false;
    uint32_t blend_src = 0;
    uint32_t blend_dst = 0;
    uint32_t blend_op = 0;
    uint32_t blend_src_alpha = 0;
    uint32_t blend_dst_alpha = 0;
    uint32_t blend_op_alpha = 0;
    bool depth_test = false;
    bool depth_write = false;
    std::string depth_func;
    std::string cull;
    uint32_t write_mask = 0;
    uint32_t viewport_width = 0;
    uint32_t viewport_height = 0;
    std::vector<VgirInputElement> input_layout;
    std::vector<std::string> reads;
    std::vector<std::string> writes;
};

struct VgirGraph {
    bool valid = false;
    std::string error;
    std::string capture_dir;
    uint32_t schema = 1;
    std::string frame_kind = "captured-single-draw";
    std::vector<VgirPass> passes;
    std::vector<VgirResource> resources;
    std::vector<std::string> notes;
};

// Parses a captured-draw directory (manifest.txt, input_layout.txt,
// constant_buffers.txt and the captured binaries) into a single-pass VGIR
// graph. The captured DXBC is not required or embedded.
VgirGraph BuildVgirFromCapture(const std::string& capture_dir);

json::Value VgirToJson(const VgirGraph& graph, const std::string& build,
                       const std::string& timestamp);

} // namespace vultra::translate
