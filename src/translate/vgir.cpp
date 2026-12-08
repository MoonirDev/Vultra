#include "vultra/translate/vgir.hpp"

#include "vultra/core/checksum.hpp"
#include "vultra/core/platform.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace vultra::translate {
namespace {

namespace fs = std::filesystem;

using Tokens = std::unordered_map<std::string, std::string>;

bool ReadText(const fs::path& path, std::string* text) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) return false;
    stream.seekg(0, std::ios::end);
    const std::streamoff size = stream.tellg();
    if (size < 0 || size > 16ll * 1024 * 1024) return false;
    stream.seekg(0, std::ios::beg);
    text->resize(static_cast<size_t>(size));
    stream.read(text->data(), size);
    return stream.good() || stream.eof();
}

Tokens ParseTokens(const std::string& text) {
    Tokens values;
    std::istringstream stream(text);
    std::string token;
    while (stream >> token) {
        const auto separator = token.find('=');
        if (separator == std::string::npos) continue;
        values[token.substr(0, separator)] = token.substr(separator + 1);
    }
    return values;
}

bool ParseU32(const Tokens& values, const char* key, uint32_t* out) {
    const auto found = values.find(key);
    if (found == values.end()) return false;
    try {
        *out = static_cast<uint32_t>(std::stoul(found->second, nullptr, 10));
    } catch (...) {
        return false;
    }
    return true;
}

bool ParseI32(const Tokens& values, const char* key, int32_t* out) {
    const auto found = values.find(key);
    if (found == values.end()) return false;
    try {
        *out = static_cast<int32_t>(std::stol(found->second, nullptr, 10));
    } catch (...) {
        return false;
    }
    return true;
}

bool SafeCaptureFile(const std::string& file, const char* prefix) {
    return !file.empty() && file.rfind(prefix, 0) == 0 &&
           file.find("..") == std::string::npos &&
           file.find(':') == std::string::npos &&
           file.find('\\') == std::string::npos &&
           file.find('/') == std::string::npos;
}

uint64_t FileSize(const fs::path& path) {
    std::error_code ec;
    const auto size = fs::file_size(path, ec);
    return ec ? 0 : static_cast<uint64_t>(size);
}

std::string ChecksumFile(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) return {};
    std::array<uint8_t, 64 * 1024> buffer{};
    uint64_t hash = 14695981039346656037ull;
    while (stream) {
        stream.read(reinterpret_cast<char*>(buffer.data()),
                    static_cast<std::streamsize>(buffer.size()));
        const std::streamsize count = stream.gcount();
        if (count > 0) {
            hash = checksum::Fnv1a64(buffer.data(), static_cast<size_t>(count), hash);
        }
    }
    return json::HexU64(hash);
}

uint64_t TextureMipSize(uint32_t format, uint32_t width, uint32_t height) {
    switch (format) {
    case 71:
    case 72:
        return (static_cast<uint64_t>((width + 3) / 4) * ((height + 3) / 4)) * 8;
    case 77:
    case 78:
        return (static_cast<uint64_t>((width + 3) / 4) * ((height + 3) / 4)) * 16;
    case 28:
    case 29:
    case 87:
    case 91:
        return static_cast<uint64_t>(width) * height * 4;
    default:
        return 0;
    }
}

uint64_t TextureChainSize(uint32_t format, uint32_t width, uint32_t height,
                          uint32_t mips) {
    uint64_t total = 0;
    for (uint32_t mip = 0; mip < mips; ++mip) {
        const uint32_t mip_width = (std::max)(1u, width >> mip);
        const uint32_t mip_height = (std::max)(1u, height >> mip);
        const uint64_t size = TextureMipSize(format, mip_width, mip_height);
        if (size == 0) return 0;
        total += size;
    }
    return total;
}

std::string DxgiFormatName(uint32_t format) {
    switch (format) {
    case 2: return "R32G32B32A32_FLOAT";
    case 6: return "R32G32B32_FLOAT";
    case 16: return "R32G32_FLOAT";
    case 28: return "R8G8B8A8_UNORM";
    case 29: return "R8G8B8A8_UNORM_SRGB";
    case 57: return "R16_UINT";
    case 71: return "BC1_UNORM";
    case 72: return "BC1_UNORM_SRGB";
    case 77: return "BC3_UNORM";
    case 78: return "BC3_UNORM_SRGB";
    case 87: return "B8G8R8A8_UNORM";
    case 91: return "B8G8R8A8_UNORM_SRGB";
    case 20: return "D32_FLOAT_S8X24_UINT";
    case 40: return "D32_FLOAT";
    case 45: return "D24_UNORM_S8_UINT";
    case 55: return "D16_UNORM";
    default: return "DXGI_FORMAT_" + std::to_string(format);
    }
}

std::string TopologyName(uint32_t topology) {
    switch (topology) {
    case 1: return "point-list";
    case 2: return "line-list";
    case 3: return "line-strip";
    case 4: return "triangle-list";
    case 5: return "triangle-strip";
    default: return "topology-" + std::to_string(topology);
    }
}

std::string CullName(uint32_t cull) {
    switch (cull) {
    case 1: return "none";
    case 2: return "front";
    case 3: return "back";
    default: return "cull-" + std::to_string(cull);
    }
}

std::string DepthFuncName(uint32_t func) {
    switch (func) {
    case 1: return "never";
    case 2: return "less";
    case 3: return "equal";
    case 4: return "less-equal";
    case 5: return "greater";
    case 6: return "not-equal";
    case 7: return "greater-equal";
    case 8: return "always";
    default: return "depth-func-" + std::to_string(func);
    }
}

VgirResource& AddResource(std::vector<VgirResource>& resources, std::string id,
                          std::string kind, std::string usage) {
    VgirResource resource;
    resource.id = std::move(id);
    resource.kind = std::move(kind);
    resource.usage = std::move(usage);
    resources.push_back(std::move(resource));
    return resources.back();
}

} // namespace

VgirGraph BuildVgirFromCapture(const std::string& capture_dir) {
    VgirGraph graph;
    graph.capture_dir = capture_dir;
    const fs::path root = platform::WideFromUtf8(capture_dir);

    std::string manifest;
    if (!ReadText(root / "manifest.txt", &manifest)) {
        graph.error = "manifest.txt is missing";
        return graph;
    }
    const Tokens values = ParseTokens(manifest);

    VgirPass pass;
    pass.id = "pass0";
    pass.kind = "draw";

    const auto type = values.find("type");
    if (type == values.end() ||
        (type->second != "Draw" && type->second != "DrawIndexed")) {
        graph.error = "manifest.txt has no supported draw type";
        return graph;
    }
    pass.draw_type = type->second;

    uint32_t draw_index = 0;
    uint32_t rtv_format = 0;
    uint32_t rtv_width = 0;
    uint32_t rtv_height = 0;
    uint32_t rtv_ok = 0;
    uint32_t rtv_samples = 0;
    uint32_t topology = 0;
    uint32_t blend = 0;
    uint32_t depth = 0;
    uint32_t depth_write = 0;
    uint32_t depth_func = 0;
    uint32_t dsv_ok = 0;
    uint32_t depth_format = 0;
    uint32_t depth_width = 0;
    uint32_t depth_height = 0;
    uint32_t depth_samples = 0;
    uint32_t cull = 1;
    uint32_t stride = 0;
    uint32_t ib_format = 0;
    uint32_t texture_ok = 0;
    uint32_t texture_format = 0;
    uint32_t texture_width = 0;
    uint32_t texture_height = 0;
    uint32_t texture_mips = 0;
    uint32_t write_mask = 0;
    ParseU32(values, "draw_index", &draw_index);
    ParseU32(values, "index_count", &pass.index_count);
    ParseU32(values, "vertex_count", &pass.vertex_count);
    ParseU32(values, "instances", &pass.instances);
    ParseU32(values, "start_index", &pass.start_index);
    ParseI32(values, "base_vertex", &pass.base_vertex);
    ParseU32(values, "rtv_format", &rtv_format);
    ParseU32(values, "rtv_width", &rtv_width);
    ParseU32(values, "rtv_height", &rtv_height);
    ParseU32(values, "rtv_ok", &rtv_ok);
    ParseU32(values, "rtv_samples", &rtv_samples);
    ParseU32(values, "topology", &topology);
    ParseU32(values, "blend", &blend);
    ParseU32(values, "src_blend", &pass.blend_src);
    ParseU32(values, "dest_blend", &pass.blend_dst);
    ParseU32(values, "blend_op", &pass.blend_op);
    ParseU32(values, "src_blend_alpha", &pass.blend_src_alpha);
    ParseU32(values, "dest_blend_alpha", &pass.blend_dst_alpha);
    ParseU32(values, "blend_op_alpha", &pass.blend_op_alpha);
    ParseU32(values, "depth", &depth);
    ParseU32(values, "depth_write", &depth_write);
    ParseU32(values, "depth_func", &depth_func);
    ParseU32(values, "dsv_ok", &dsv_ok);
    ParseU32(values, "depth_format", &depth_format);
    ParseU32(values, "depth_width", &depth_width);
    ParseU32(values, "depth_height", &depth_height);
    ParseU32(values, "depth_samples", &depth_samples);
    ParseU32(values, "cull", &cull);
    ParseU32(values, "stride", &stride);
    ParseU32(values, "ib_format", &ib_format);
    ParseU32(values, "texture_ok", &texture_ok);
    ParseU32(values, "texture_format", &texture_format);
    ParseU32(values, "texture_width", &texture_width);
    ParseU32(values, "texture_height", &texture_height);
    ParseU32(values, "texture_mips", &texture_mips);
    ParseU32(values, "write_mask", &write_mask);

    const auto vs = values.find("vs");
    const auto ps = values.find("ps");
    if (vs != values.end()) pass.vs_hash = vs->second;
    if (ps != values.end()) pass.ps_hash = ps->second;

    float viewport_width = 0.0f;
    float viewport_height = 0.0f;
    const auto viewport = values.find("viewport");
    if (viewport != values.end()) {
        float x = 0.0f;
        float y = 0.0f;
        if (sscanf_s(viewport->second.c_str(), "%f,%f,%fx%f", &x, &y, &viewport_width,
                     &viewport_height) == 4) {
            pass.viewport_width = static_cast<uint32_t>(viewport_width);
            pass.viewport_height = static_cast<uint32_t>(viewport_height);
        }
    }

    if (rtv_width == 0 || rtv_height == 0) {
        graph.error = "manifest.txt has no render-target dimensions";
        return graph;
    }
    if (rtv_ok == 0) {
        graph.error = "capture has no render target";
        return graph;
    }
    if (!ParseU32(values, "rtv_samples", &rtv_samples)) {
        std::string probe;
        if (ReadText(root / "rtv_probe.txt", &probe)) {
            ParseU32(ParseTokens(probe), "samples", &rtv_samples);
        }
    }

    pass.topology = TopologyName(topology);
    pass.blend = blend != 0;
    pass.depth_test = depth != 0;
    pass.depth_write = (depth != 0) && (depth_write != 0);
    pass.depth_func = DepthFuncName(depth_func);
    pass.cull = CullName(cull);
    pass.write_mask = write_mask;

    std::string layout;
    if (ReadText(root / "input_layout.txt", &layout)) {
        std::istringstream stream(layout);
        std::string line;
        while (std::getline(stream, line)) {
            const Tokens element = ParseTokens(line);
            const auto semantic = element.find("semantic");
            if (semantic == element.end()) continue;
            VgirInputElement input;
            input.semantic = semantic->second;
            ParseU32(element, "semantic_index", &input.semantic_index);
            ParseU32(element, "format", &input.format);
            ParseU32(element, "offset", &input.offset);
            ParseU32(element, "slot", &input.slot);
            pass.input_layout.push_back(std::move(input));
        }
    }

    const auto add_read = [&pass](const std::string& id) {
        if (std::find(pass.reads.begin(), pass.reads.end(), id) == pass.reads.end()) {
            pass.reads.push_back(id);
        }
    };

    std::string vb_slots_text;
    if (ReadText(root / "vb_slots.txt", &vb_slots_text)) {
        std::istringstream stream(vb_slots_text);
        std::string line;
        while (std::getline(stream, line)) {
            const Tokens entry = ParseTokens(line);
            uint32_t slot = 0;
            uint32_t slot_stride = 0;
            uint32_t expected_bytes = 0;
            const auto file = entry.find("file");
            if (!ParseU32(entry, "slot", &slot) || file == entry.end() ||
                !ParseU32(entry, "stride", &slot_stride) ||
                !ParseU32(entry, "bytes", &expected_bytes)) {
                graph.valid = false;
                graph.error = "vb_slots.txt is missing required fields";
                return graph;
            }
            if (!SafeCaptureFile(file->second, "vb")) {
                graph.valid = false;
                graph.error = "vb_slots.txt contains an unsafe file name";
                return graph;
            }
            if (expected_bytes == 0 || FileSize(root / file->second) != expected_bytes) {
                graph.valid = false;
                graph.error = "vb_slots.txt references a missing or truncated file";
                return graph;
            }
            VgirResource& vb = AddResource(graph.resources, "vb" + std::to_string(slot),
                                           "buffer", "vertex");
            vb.stride = slot_stride;
            vb.bytes = expected_bytes;
            add_read(vb.id);
        }
    } else {
        VgirResource vertex;
        vertex.id = "vb0";
        vertex.kind = "buffer";
        vertex.usage = "vertex";
        vertex.bytes = FileSize(root / "vb.bin");
        if (vertex.bytes == 0) {
            uint64_t vb_bytes = 0;
            const auto found = values.find("vb_bytes");
            if (found != values.end()) {
                try {
                    vb_bytes = std::stoull(found->second, nullptr, 10);
                } catch (...) {
                    vb_bytes = 0;
                }
            }
            vertex.bytes = vb_bytes;
        }
        vertex.stride = stride;
        graph.resources.push_back(std::move(vertex));
        add_read("vb0");
    }

    const bool indexed = pass.draw_type == "DrawIndexed";
    if (indexed) {
        VgirResource index;
        index.id = "ib0";
        index.kind = "buffer";
        index.usage = "index";
        index.format = DxgiFormatName(ib_format);
        index.bytes = FileSize(root / "ib.bin");
        graph.resources.push_back(std::move(index));
        add_read("ib0");
    }

    std::string constant_buffers;
    if (ReadText(root / "constant_buffers.txt", &constant_buffers)) {
        std::istringstream stream(constant_buffers);
        std::string line;
        while (std::getline(stream, line)) {
            const Tokens entry = ParseTokens(line);
            const auto stage = entry.find("stage");
            const auto slot = entry.find("slot");
            if (stage == entry.end() || slot == entry.end()) continue;
            const std::string id = "cb_" + stage->second + "_" + slot->second;
            VgirResource& cb = AddResource(graph.resources, id, "buffer", "constant");
            uint32_t bytes = 0;
            if (ParseU32(entry, "bytes", &bytes)) cb.bytes = bytes;
            add_read(id);
        }
    }

    if (texture_ok != 0) {
        VgirResource& srv = AddResource(graph.resources, "srv0", "texture", "srv");
        srv.format = DxgiFormatName(texture_format);
        srv.width = texture_width;
        srv.height = texture_height;
        srv.mips = texture_mips;
        srv.samples = 1;
        srv.bytes = texture_mips > 1 ? FileSize(root / "texture_chain.bin")
                                     : FileSize(root / "texture.bin");
        add_read("srv0");
    }

    if (dsv_ok != 0 && depth_width != 0 && depth_height != 0) {
        VgirResource& depth_res =
            AddResource(graph.resources, "depth0", "texture", "depth-stencil");
        depth_res.format = DxgiFormatName(depth_format);
        depth_res.width = depth_width;
        depth_res.height = depth_height;
        depth_res.samples = depth_samples;
        depth_res.bytes = FileSize(root / "depth_before.bin");
        depth_res.before_checksum = ChecksumFile(root / "depth_before.bin");
        depth_res.after_checksum = ChecksumFile(root / "depth_after.bin");
        depth_res.changed =
            !depth_res.before_checksum.empty() && !depth_res.after_checksum.empty() &&
            depth_res.before_checksum != depth_res.after_checksum;
        add_read("depth0");
        if (pass.depth_write) pass.writes.push_back("depth0");
    }

    VgirResource& rtv = AddResource(graph.resources, "rtv0", "texture", "render-target");
    rtv.format = DxgiFormatName(rtv_format);
    rtv.width = rtv_width;
    rtv.height = rtv_height;
    rtv.samples = rtv_samples;
    rtv.resolved_on_capture = rtv_samples > 1;
    rtv.bytes = FileSize(root / "rtv_before.bin");
    rtv.before_checksum = ChecksumFile(root / "rtv_before.bin");
    rtv.after_checksum = ChecksumFile(root / "rtv_after.bin");
    rtv.changed =
        !rtv.before_checksum.empty() && rtv.before_checksum != rtv.after_checksum;
    add_read("rtv0");
    pass.writes.push_back("rtv0");

    graph.passes.push_back(std::move(pass));
    const auto require_file = [&](const fs::path& path, const char* label,
                                  std::string* missing) {
        if (FileSize(path) != 0) return true;
        if (missing->empty()) *missing = label;
        return false;
    };
    const auto require_size = [&](const fs::path& path, uint64_t expected,
                                  const char* label, std::string* missing) {
        if (expected != 0 && FileSize(path) == expected) return true;
        if (missing->empty()) *missing = label;
        return false;
    };
    std::string missing;
    bool complete = true;
    complete &= require_file(root / "vb.bin", "vb.bin", &missing);
    if (indexed) {
        const uint64_t index_bytes =
            (static_cast<uint64_t>(pass.start_index) + pass.index_count) * 2;
        complete &= require_size(root / "ib.bin", index_bytes, "ib.bin", &missing);
    }
    const uint64_t rtv_bytes =
        static_cast<uint64_t>(rtv_width) * rtv_height * 4;
    complete &= require_size(root / "rtv_before.bin", rtv_bytes, "rtv_before.bin",
                             &missing);
    complete &= require_size(root / "rtv_after.bin", rtv_bytes, "rtv_after.bin",
                             &missing);
    if (texture_ok != 0) {
        const uint64_t texture_bytes =
            texture_mips > 1
                ? TextureChainSize(texture_format, texture_width, texture_height,
                                   texture_mips)
                : TextureMipSize(texture_format, texture_width, texture_height);
        complete &= require_size(texture_mips > 1 ? root / "texture_chain.bin"
                                                  : root / "texture.bin",
                                 texture_bytes,
                                 texture_mips > 1 ? "texture_chain.bin" : "texture.bin",
                                 &missing);
    }
    if (dsv_ok != 0) {
        const uint64_t depth_bytes =
            static_cast<uint64_t>(depth_width) * depth_height * 8;
        complete &= require_size(root / "depth_before.bin", depth_bytes,
                                 "depth_before.bin", &missing);
        complete &= require_size(root / "depth_after.bin", depth_bytes,
                                 "depth_after.bin", &missing);
    }
    std::string cb_text;
    if (ReadText(root / "constant_buffers.txt", &cb_text)) {
        std::istringstream cb_stream(cb_text);
        std::string cb_line;
        while (std::getline(cb_stream, cb_line)) {
            const Tokens entry = ParseTokens(cb_line);
            const auto file = entry.find("file");
            uint32_t bytes = 0;
            if (file == entry.end() || !ParseU32(entry, "bytes", &bytes) ||
                (!SafeCaptureFile(file->second, "vs_cb") &&
                 !SafeCaptureFile(file->second, "ps_cb"))) {
                complete = false;
                if (missing.empty()) missing = "constant_buffers.txt";
                break;
            }
            if (!require_size(root / file->second, bytes, file->second.c_str(),
                              &missing)) {
                complete = false;
                break;
            }
        }
    }
    if (!complete) {
        graph.valid = false;
        graph.error = std::string("incomplete capture: missing ") + missing;
        graph.notes.push_back(graph.error);
        return graph;
    }
    graph.valid = true;
    graph.notes.push_back(
        "Single captured draw. Frame ordering, queue submission, resource aliasing, "
        "barriers and multi-pass dependencies are not represented yet.");
    graph.notes.push_back(
        "Dependencies are conservative: rtv0 is listed as both read (load) and written "
        "(store) by pass0; vertex, index, constant, SRV and depth resources are read-only "
        "unless the captured state writes depth.");
    if (rtv_samples > 1) {
        graph.notes.push_back(
            "rtv0 was resolved by the proxy before capture; samples records the source "
            "sample count and resolved_on_capture=true. Per-sample MSAA rasterization is "
            "not represented.");
    }
    if (depth != 0) {
        if (dsv_ok != 0) {
            graph.notes.push_back(
                "depth0 is the captured depth-stencil attachment; pass0 lists it as a "
                "read. Depth writes are recorded only when the captured state writes depth.");
        } else {
            graph.notes.push_back(
                "Depth state is recorded, but the captured directory does not contain a "
                "depth buffer; depth-test correctness is not represented.");
        }
    }
    if (depth == 0 && depth_write != 0) {
        graph.notes.push_back(
            "depth_write is normalized to false because depth testing is disabled.");
    }
    if (!rtv.changed && !rtv.before_checksum.empty() && !rtv.after_checksum.empty()) {
        graph.notes.push_back(
            "rtv0 before and after checksums are identical; this capture does not "
            "demonstrate a visible draw effect.");
    }
    if (rtv.before_checksum.empty() || rtv.after_checksum.empty()) {
        graph.notes.push_back(
            "rtv_before.bin or rtv_after.bin is missing; RTV checksums and the changed "
            "flag are unavailable.");
    }
    if (texture_ok == 0) {
        graph.notes.push_back("This capture has no SRV texture.");
    } else if (texture_mips > 1) {
        graph.notes.push_back(
            "srv0 records the full captured mip-chain size when texture_chain.bin is "
            "present; texture.bin remains the top mip for older replay paths.");
    }
    graph.notes.push_back(
        "Captured DXBC is external; this graph stores shader hashes only and embeds no "
        "game bytecode.");
    return graph;
}

json::Value VgirToJson(const VgirGraph& graph, const std::string& build,
                       const std::string& timestamp) {
    json::Value root = json::Value::Object{};
    root.Set("tool", "vultra_vgir");
    root.Set("schema", 1);
    root.Set("build", build);
    root.Set("timestamp", timestamp);
    root.Set("valid", graph.valid);
    root.Set("error", graph.error);
    root.Set("capture_dir", graph.capture_dir);
    root.Set("frame_kind", graph.frame_kind);

    json::Value::Array passes;
    json::Value::Array edges;
    for (const VgirPass& pass : graph.passes) {
        json::Value node = json::Value::Object{};
        node.Set("id", pass.id);
        node.Set("kind", pass.kind);
        node.Set("draw_type", pass.draw_type);
        node.Set("index_count", pass.index_count);
        node.Set("vertex_count", pass.vertex_count);
        node.Set("instances", pass.instances);
        node.Set("start_index", pass.start_index);
        node.Set("base_vertex", pass.base_vertex);
        node.Set("topology", pass.topology);
        node.Set("vs", pass.vs_hash);
        node.Set("ps", pass.ps_hash);

        json::Value state = json::Value::Object{};
        state.Set("blend", pass.blend);
        state.Set("blend_src", pass.blend_src);
        state.Set("blend_dst", pass.blend_dst);
        state.Set("blend_op", pass.blend_op);
        state.Set("blend_src_alpha", pass.blend_src_alpha);
        state.Set("blend_dst_alpha", pass.blend_dst_alpha);
        state.Set("blend_op_alpha", pass.blend_op_alpha);
        state.Set("depth_test", pass.depth_test);
        state.Set("depth_write", pass.depth_write);
        state.Set("depth_func", pass.depth_func);
        state.Set("cull", pass.cull);
        state.Set("write_mask", pass.write_mask);
        state.Set("viewport_width", pass.viewport_width);
        state.Set("viewport_height", pass.viewport_height);
        node.Set("state", std::move(state));

        json::Value::Array layout;
        for (const VgirInputElement& input : pass.input_layout) {
            json::Value element = json::Value::Object{};
            element.Set("semantic", input.semantic);
            element.Set("semantic_index", input.semantic_index);
            element.Set("format", DxgiFormatName(input.format));
            element.Set("offset", input.offset);
            element.Set("slot", input.slot);
            layout.push_back(std::move(element));
        }
        node.Set("input_layout", std::move(layout));

        json::Value::Array reads;
        for (const std::string& id : pass.reads) {
            reads.push_back(json::Value(id));
            json::Value edge = json::Value::Object{};
            edge.Set("from", pass.id);
            edge.Set("to", id);
            edge.Set("access", "read");
            edges.push_back(std::move(edge));
        }
        json::Value::Array writes;
        for (const std::string& id : pass.writes) {
            writes.push_back(json::Value(id));
            json::Value edge = json::Value::Object{};
            edge.Set("from", pass.id);
            edge.Set("to", id);
            edge.Set("access", "write");
            edges.push_back(std::move(edge));
        }
        node.Set("reads", std::move(reads));
        node.Set("writes", std::move(writes));
        passes.push_back(std::move(node));
    }
    root.Set("passes", std::move(passes));
    root.Set("edges", std::move(edges));

    json::Value::Array resources;
    for (const VgirResource& resource : graph.resources) {
        json::Value value = json::Value::Object{};
        value.Set("id", resource.id);
        value.Set("kind", resource.kind);
        value.Set("usage", resource.usage);
        value.Set("format", resource.format);
        value.Set("bytes", resource.bytes);
        value.Set("width", resource.width);
        value.Set("height", resource.height);
        value.Set("stride", resource.stride);
        value.Set("mips", resource.mips);
        value.Set("samples", resource.samples);
        value.Set("resolved_on_capture", resource.resolved_on_capture);
        value.Set("changed", resource.changed);
        value.Set("before_checksum", resource.before_checksum);
        value.Set("after_checksum", resource.after_checksum);
        resources.push_back(std::move(value));
    }
    root.Set("resources", std::move(resources));

    json::Value::Array notes;
    for (const std::string& note : graph.notes) notes.push_back(json::Value(note));
    root.Set("notes", std::move(notes));
    return root;
}

} // namespace vultra::translate
