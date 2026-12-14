cmake_minimum_required(VERSION 3.25)
project(Vultra VERSION 0.1.0 LANGUAGES CXX)

# Ship a self-contained package: all binaries use the static MSVC runtime so
# the portable zip does not require the VC++ redistributable.
if(MSVC)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT WIN32)
  message(FATAL_ERROR "Vultra currently targets Windows. Linux support is a future milestone.")
endif()

option(VULTRA_BUILD_TESTS "Build Vultra unit tests" ON)
option(VULTRA_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" ON)

# ---------------------------------------------------------------------------
# Toolchain discovery
# ---------------------------------------------------------------------------
if(DEFINED ENV{VULKAN_SDK})
  set(VULKAN_SDK_DIR "$ENV{VULKAN_SDK}")
else()
  file(GLOB _vulkan_dirs "C:/VulkanSDK/*")
  if(_vulkan_dirs)
    list(SORT _vulkan_dirs)
    list(REVERSE _vulkan_dirs)
    list(GET _vulkan_dirs 0 VULKAN_SDK_DIR)
  endif()
endif()
if(NOT VULKAN_SDK_DIR OR NOT EXISTS "${VULKAN_SDK_DIR}/Include/vulkan/vulkan.h")
  message(FATAL_ERROR "Vulkan SDK not found. Set VULKAN_SDK to a Vulkan SDK installation.")
endif()
message(STATUS "Vulkan SDK: ${VULKAN_SDK_DIR}")

find_program(GLSLC_EXECUTABLE
  NAMES glslc
  HINTS "${VULKAN_SDK_DIR}/Bin"
  DOC "glslc shader compiler from the Vulkan SDK")
if(NOT GLSLC_EXECUTABLE)
  message(FATAL_ERROR "glslc not found (expected in ${VULKAN_SDK_DIR}/Bin).")
endif()

find_package(Python3 COMPONENTS Interpreter REQUIRED)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

# ---------------------------------------------------------------------------
# Shaders: compile GLSL -> SPIR-V -> embedded C++ header
# ---------------------------------------------------------------------------
set(SHADER_GEN_DIR "${CMAKE_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${SHADER_GEN_DIR}")

set(COMPUTE_SPV "${SHADER_GEN_DIR}/compute_bench.spv")
set(RENDER_VERT_SPV "${SHADER_GEN_DIR}/render_bench.vert.spv")
set(RENDER_FRAG_SPV "${SHADER_GEN_DIR}/render_bench.frag.spv")
set(GAME_PASSTHROUGH_VERT_SPV "${SHADER_GEN_DIR}/game_passthrough.vert.spv")
set(GAME_MATRIX_VERT_SPV "${SHADER_GEN_DIR}/game_matrix.vert.spv")
set(GAME_PASSTHROUGH_FRAG_SPV "${SHADER_GEN_DIR}/game_passthrough.frag.spv")
set(GAME_COLOR_VERT_SPV "${SHADER_GEN_DIR}/game_color.vert.spv")
set(GAME_COLOR_FRAG_SPV "${SHADER_GEN_DIR}/game_color.frag.spv")
set(APERTURE_SPRITE_VERT_SPV "${SHADER_GEN_DIR}/aperture_sprite.vert.spv")
set(APERTURE_SPRITE_FRAG_SPV "${SHADER_GEN_DIR}/aperture_sprite.frag.spv")
set(DEPTH_BACKGROUND_VERT_SPV "${SHADER_GEN_DIR}/depth_background.vert.spv")
set(DEPTH_BACKGROUND_FRAG_SPV "${SHADER_GEN_DIR}/depth_background.frag.spv")
set(D3D9_PROBE_VERT_SPV "${SHADER_GEN_DIR}/d3d9_probe.vert.spv")
set(D3D9_PROBE_FRAG_SPV "${SHADER_GEN_DIR}/d3d9_probe.frag.spv")
set(UNITY_SPRITE_VERT_SPV "${SHADER_GEN_DIR}/unity_sprite.vert.spv")
set(UNITY_SPRITE_FRAG_SPV "${SHADER_GEN_DIR}/unity_sprite.frag.spv")
set(UNITY_SPRITE_CONTROL_FRAG_SPV "${SHADER_GEN_DIR}/unity_sprite_control.frag.spv")
set(UI_ATLAS_VERT_SPV "${SHADER_GEN_DIR}/ui_atlas.vert.spv")
set(UI_ATLAS_FRAG_SPV "${SHADER_GEN_DIR}/ui_atlas.frag.spv")
set(UI_ATLAS_CONTROL_FRAG_SPV "${SHADER_GEN_DIR}/ui_atlas_control.frag.spv")
set(ATLYSS_PREVIEW_VERT_SPV "${SHADER_GEN_DIR}/atlyss_preview.vert.spv")
set(ATLYSS_PREVIEW_FRAG_SPV "${SHADER_GEN_DIR}/atlyss_preview.frag.spv")
set(ATLYSS_PREVIEW_CONTROL_FRAG_SPV "${SHADER_GEN_DIR}/atlyss_preview_control.frag.spv")
set(STENCIL_FULLSCREEN_VERT_SPV "${SHADER_GEN_DIR}/stencil_fullscreen.vert.spv")
set(STENCIL_EMPTY_FRAG_SPV "${SHADER_GEN_DIR}/stencil_empty.frag.spv")
set(MRT_PROBE_VERT_SPV "${SHADER_GEN_DIR}/mrt_probe.vert.spv")
set(MRT_PROBE_FRAG_SPV "${SHADER_GEN_DIR}/mrt_probe.frag.spv")
set(MRT_PROBE_MULTI_FRAG_SPV "${SHADER_GEN_DIR}/mrt_probe_multi.frag.spv")
set(MRT_PROBE_CONTROL_FRAG_SPV "${SHADER_GEN_DIR}/mrt_probe_control.frag.spv")
set(INSTANCED_PROBE_VERT_SPV "${SHADER_GEN_DIR}/instanced_probe.vert.spv")
set(INSTANCED_PROBE_FRAG_SPV "${SHADER_GEN_DIR}/instanced_probe.frag.spv")
set(IMAGE_CHECKSUM_SPV "${SHADER_GEN_DIR}/image_checksum.comp.spv")
set(IMAGE_FLAG_SPV "${SHADER_GEN_DIR}/image_flag.comp.spv")
set(IMAGE_FLAG_COMPARE_SPV "${SHADER_GEN_DIR}/image_flag_compare.comp.spv")
set(SHADERS_HEADER "${SHADER_GEN_DIR}/vultra_shaders_embedded.hpp")

add_custom_command(
  OUTPUT "${COMPUTE_SPV}"
  COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O
          -fshader-stage=compute "${CMAKE_SOURCE_DIR}/shaders/compute_bench.comp"
          -o "${COMPUTE_SPV}"
  DEPENDS "${CMAKE_SOURCE_DIR}/shaders/compute_bench.comp"
  COMMENT "Compiling compute benchmark shader")

add_custom_command(
  OUTPUT "${RENDER_VERT_SPV}"
  COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O
          -fshader-stage=vertex "${CMAKE_SOURCE_DIR}/shaders/render_bench.vert"
          -o "${RENDER_VERT_SPV}"
  DEPENDS "${CMAKE_SOURCE_DIR}/shaders/render_bench.vert"
  COMMENT "Compiling render vertex shader")

add_custom_command(
  OUTPUT "${RENDER_FRAG_SPV}"
  COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O
          -fshader-stage=fragment "${CMAKE_SOURCE_DIR}/shaders/render_bench.frag"
          -o "${RENDER_FRAG_SPV}"
  DEPENDS "${CMAKE_SOURCE_DIR}/shaders/render_bench.frag"
  COMMENT "Compiling render fragment shader")

add_custom_command(
  OUTPUT "${GAME_PASSTHROUGH_VERT_SPV}"
  COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O
          -fshader-stage=vertex "${CMAKE_SOURCE_DIR}/shaders/game_passthrough.vert"
          -o "${GAME_PASSTHROUGH_VERT_SPV}"
  DEPENDS "${CMAKE_SOURCE_DIR}/shaders/game_passthrough.vert"
  COMMENT "Compiling translated game-shader vertex stage")

add_custom_command(
  OUTPUT "${GAME_MATRIX_VERT_SPV}"
  COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O
          -fshader-stage=vertex "${CMAKE_SOURCE_DIR}/shaders/game_matrix.vert"
          -o "${GAME_MATRIX_VERT_SPV}"
  DEPENDS "${CMAKE_SOURCE_DIR}/shaders/game_matrix.vert"
  COMMENT "Compiling translated game-shader matrix vertex stage")

add_custom_command(
  OUTPUT "${GAME_PASSTHROUGH_FRAG_SPV}"
  COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O
          -fshader-stage=fragment "${CMAKE_SOURCE_DIR}/shaders/game_passthrough.frag"
          -o "${GAME_PASSTHROUGH_FRAG_SPV}"
  DEPENDS "${CMAKE_SOURCE_DIR}/shaders/game_passthrough.frag"
  COMMENT "Compiling translated game-shader pixel stage")

add_custom_command(
  OUTPUT "${GAME_COLOR_VERT_SPV}"
  COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O
          -fshader-stage=vertex "${CMAKE_SOURCE_DIR}/shaders/game_color.vert"
          -o "${GAME_COLOR_VERT_SPV}"
  DEPENDS "${CMAKE_SOURCE_DIR}/shaders/game_color.vert"
  COMMENT "Compiling generic vertex-color vertex stage")

add_custom_command(
  OUTPUT "${GAME_COLOR_FRAG_SPV}"
  COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O
          -fshader-stage=fragment "${CMAKE_SOURCE_DIR}/shaders/game_color.frag"
          -o "${GAME_COLOR_FRAG_SPV}"
  DEPENDS "${CMAKE_SOURCE_DIR}/shaders/game_color.frag"
  COMMENT "Compiling generic vertex-color pixel stage")

add_custom_command(
  OUTPUT "${APERTURE_SPRITE_VERT_SPV}"
  COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O
          -fshader-stage=vertex "${CMAKE_SOURCE_DIR}/shaders/aperture_sprite.vert"
          -o "${APERTURE_SPRITE_VERT_SPV}"
  DEPENDS "${CMAKE_SOURCE_DIR}/shaders/aperture_sprite.vert"
  COMMENT "Compiling Aperture sprite vertex stage")

add_custom_command(
  OUTPUT "${APERTURE_SPRITE_FRAG_SPV}"
  COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O
          -fshader-stage=fragment "${CMAKE_SOURCE_DIR}/shaders/aperture_sprite.frag"
          -o "${APERTURE_SPRITE_FRAG_SPV}"
  DEPENDS "${CMAKE_SOURCE_DIR}/shaders/aperture_sprite.frag"
  COMMENT "Compiling Aperture sprite pixel stage")

add_custom_command(
  OUTPUT "${DEPTH_BACKGROUND_VERT_SPV}"
  COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O
          -fshader-stage=vertex "${CMAKE_SOURCE_DIR}/shaders/depth_background.vert"
          -o "${DEPTH_BACKGROUND_VERT_SPV}"
  DEPENDS "${CMAKE_SOURCE_DIR}/shaders/depth_background.vert"
  COMMENT "Compiling depth-tested background vertex stage")

add_custom_command(
  OUTPUT "${DEPTH_BACKGROUND_FRAG_SPV}"
  COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O
          -fshader-stage=fragment "${CMAKE_SOURCE_DIR}/shaders/depth_background.frag"
          -o "${DEPTH_BACKGROUND_FRAG_SPV}"
  DEPENDS "${CMAKE_SOURCE_DIR}/shaders/depth_background.frag"
  COMMENT "Compiling depth-tested background pixel stage")

add_custom_command(
  OUTPUT "${D3D9_PROBE_VERT_SPV}"
  COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O
          -fshader-stage=vertex "${CMAKE_SOURCE_DIR}/shaders/d3d9_probe.vert"
          -o "${D3D9_PROBE_VERT_SPV}"
  DEPENDS "${CMAKE_SOURCE_DIR}/shaders/d3d9_probe.vert"
  COMMENT "Compiling hand-written D3D9 probe vertex stage")

add_custom_command(
  OUTPUT "${D3D9_PROBE_FRAG_SPV}"
  COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O
          -fshader-stage=fragment "${CMAKE_SOURCE_DIR}/shaders/d3d9_probe.frag"
          -o "${D3D9_PROBE_FRAG_SPV}"
  DEPENDS "${CMAKE_SOURCE_DIR}/shaders/d3d9_probe.frag"
  COMMENT "Compiling hand-written D3D9 probe pixel stage")

add_custom_command(
  OUTPUT "${UNITY_SPRITE_VERT_SPV}"
  COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O
          -fshader-stage=vertex "${CMAKE_SOURCE_DIR}/shaders/unity_sprite.vert"
          -o "${UNITY_SPRITE_VERT_SPV}"
  DEPENDS "${CMAKE_SOURCE_DIR}/shaders/unity_sprite.vert"
  COMMENT "Compiling translated Unity sprite vertex stage")

add_custom_command(
  OUTPUT "${UNITY_SPRITE_FRAG_SPV}"
  COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O
          -fshader-stage=fragment "${CMAKE_SOURCE_DIR}/shaders/unity_sprite.frag"
          -o "${UNITY_SPRITE_FRAG_SPV}"
  DEPENDS "${CMAKE_SOURCE_DIR}/shaders/unity_sprite.frag"
  COMMENT "Compiling translated Unity sprite pixel stage")

add_custom_command(
  OUTPUT "${UNITY_SPRITE_CONTROL_FRAG_SPV}"
  COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O
          -fshader-stage=fragment "${CMAKE_SOURCE_DIR}/shaders/unity_sprite_control.frag"
          -o "${UNITY_SPRITE_CONTROL_FRAG_SPV}"
  DEPENDS "${CMAKE_SOURCE_DIR}/shaders/unity_sprite_control.frag"
  COMMENT "Compiling Unity sprite replay negative-control pixel stage")

add_custom_command(
  OUTPUT "${UI_ATLAS_VERT_SPV}"
  COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O
          -fshader-stage=vertex "${CMAKE_SOURCE_DIR}/shaders/ui_atlas.vert"
          -o "${UI_ATLAS_VERT_SPV}"
  DEPENDS "${CMAKE_SOURCE_DIR}/shaders/ui_atlas.vert"
  COMMENT "Compiling two-texture UI text vertex stage")

add_custom_command(
  OUTPUT "${UI_ATLAS_FRAG_SPV}"
  COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O
          -fshader-stage=fragment "${CMAKE_SOURCE_DIR}/shaders/ui_atlas.frag"
          -o "${UI_ATLAS_FRAG_SPV}"
  DEPENDS "${CMAKE_SOURCE_DIR}/shaders/ui_atlas.frag"
  COMMENT "Compiling two-texture UI text pixel stage")

add_custom_command(
  OUTPUT "${UI_ATLAS_CONTROL_FRAG_SPV}"
  COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O
          -fshader-stage=fragment "${CMAKE_SOURCE_DIR}/shaders/ui_atlas_control.frag"
          -o "${UI_ATLAS_CONTROL_FRAG_SPV}"
  DEPENDS "${CMAKE_SOURCE_DIR}/shaders/ui_atlas_control.frag"
  COMMENT "Compiling two-texture UI text negative-control pixel stage")

add_custom_command(
  OUTPUT "${ATLYSS_PREVIEW_VERT_SPV}"
  COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O
          -fshader-stage=vertex "${CMAKE_SOURCE_DIR}/shaders/atlyss_preview.vert"
          -o "${ATLYSS_PREVIEW_VERT_SPV}"
  DEPENDS "${CMAKE_SOURCE_DIR}/shaders/atlyss_preview.vert"
  COMMENT "Compiling ATLYSS character-preview vertex stage")

add_custom_command(
  OUTPUT "${ATLYSS_PREVIEW_FRAG_SPV}"
  COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O
          -fshader-stage=fragment "${CMAKE_SOURCE_DIR}/shaders/atlyss_preview.frag"
          -o "${ATLYSS_PREVIEW_FRAG_SPV}"
  DEPENDS "${CMAKE_SOURCE_DIR}/shaders/atlyss_preview.frag"
  COMMENT "Compiling ATLYSS character-preview pixel stage")

add_custom_command(
  OUTPUT "${ATLYSS_PREVIEW_CONTROL_FRAG_SPV}"
  COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O
          -fshader-stage=fragment "${CMAKE_SOURCE_DIR}/shaders/atlyss_preview_control.frag"
          -o "${ATLYSS_PREVIEW_CONTROL_FRAG_SPV}"
  DEPENDS "${CMAKE_SOURCE_DIR}/shaders/atlyss_preview_control.frag"
  COMMENT "Compiling ATLYSS character-preview negative-control pixel stage")

add_custom_command(
  OUTPUT "${STENCIL_FULLSCREEN_VERT_SPV}"
  COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O
          -fshader-stage=vertex "${CMAKE_SOURCE_DIR}/shaders/stencil_fullscreen.vert"
          -o "${STENCIL_FULLSCREEN_VERT_SPV}"
  DEPENDS "${CMAKE_SOURCE_DIR}/shaders/stencil_fullscreen.vert"
  COMMENT "Compiling stencil-only fullscreen vertex stage")

add_custom_command(
  OUTPUT "${STENCIL_EMPTY_FRAG_SPV}"
  COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O
          -fshader-stage=fragment "${CMAKE_SOURCE_DIR}/shaders/stencil_empty.frag"
          -o "${STENCIL_EMPTY_FRAG_SPV}"
  DEPENDS "${CMAKE_SOURCE_DIR}/shaders/stencil_empty.frag"
  COMMENT "Compiling stencil-only empty pixel stage")

add_custom_command(
  OUTPUT "${MRT_PROBE_VERT_SPV}"
  COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O
          -fshader-stage=vertex "${CMAKE_SOURCE_DIR}/shaders/mrt_probe.vert"
          -o "${MRT_PROBE_VERT_SPV}"
  DEPENDS "${CMAKE_SOURCE_DIR}/shaders/mrt_probe.vert"
  COMMENT "Compiling MRT probe vertex stage")

add_custom_command(
  OUTPUT "${MRT_PROBE_FRAG_SPV}"
  COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O
          -fshader-stage=fragment "${CMAKE_SOURCE_DIR}/shaders/mrt_probe.frag"
          -o "${MRT_PROBE_FRAG_SPV}"
  DEPENDS "${CMAKE_SOURCE_DIR}/shaders/mrt_probe.frag"
  COMMENT "Compiling MRT probe pixel stage")

add_custom_command(
  OUTPUT "${MRT_PROBE_MULTI_FRAG_SPV}"
  COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O
          -fshader-stage=fragment "${CMAKE_SOURCE_DIR}/shaders/mrt_probe_multi.frag"
          -o "${MRT_PROBE_MULTI_FRAG_SPV}"
  DEPENDS "${CMAKE_SOURCE_DIR}/shaders/mrt_probe_multi.frag"
  COMMENT "Compiling multi-target MRT probe pixel stage")

add_custom_command(
  OUTPUT "${MRT_PROBE_CONTROL_FRAG_SPV}"
  COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O
          -fshader-stage=fragment "${CMAKE_SOURCE_DIR}/shaders/mrt_probe_control.frag"
          -o "${MRT_PROBE_CONTROL_FRAG_SPV}"
  DEPENDS "${CMAKE_SOURCE_DIR}/shaders/mrt_probe_control.frag"
  COMMENT "Compiling MRT probe negative-control pixel stage")

add_custom_command(
  OUTPUT "${INSTANCED_PROBE_VERT_SPV}"
  COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O
          -fshader-stage=vertex "${CMAKE_SOURCE_DIR}/shaders/instanced_probe.vert"
          -o "${INSTANCED_PROBE_VERT_SPV}"
  DEPENDS "${CMAKE_SOURCE_DIR}/shaders/instanced_probe.vert"
  COMMENT "Compiling instanced probe vertex stage")

add_custom_command(
  OUTPUT "${INSTANCED_PROBE_FRAG_SPV}"
  COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O
          -fshader-stage=fragment "${CMAKE_SOURCE_DIR}/shaders/instanced_probe.frag"
          -o "${INSTANCED_PROBE_FRAG_SPV}"
  DEPENDS "${CMAKE_SOURCE_DIR}/shaders/instanced_probe.frag"
  COMMENT "Compiling instanced probe pixel stage")

add_custom_command(
  OUTPUT "${IMAGE_CHECKSUM_SPV}"
  COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O
          -fshader-stage=compute "${CMAKE_SOURCE_DIR}/shaders/image_checksum.comp"
          -o "${IMAGE_CHECKSUM_SPV}"
  DEPENDS "${CMAKE_SOURCE_DIR}/shaders/image_checksum.comp"
  COMMENT "Compiling GPU frame-checksum compute shader")

add_custom_command(
  OUTPUT "${IMAGE_FLAG_SPV}"
  COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O
          -fshader-stage=compute "${CMAKE_SOURCE_DIR}/shaders/image_flag.comp"
          -o "${IMAGE_FLAG_SPV}"
  DEPENDS "${CMAKE_SOURCE_DIR}/shaders/image_flag.comp"
  COMMENT "Compiling GPU checksum-flag compute shader")

add_custom_command(
  OUTPUT "${IMAGE_FLAG_COMPARE_SPV}"
  COMMAND "${GLSLC_EXECUTABLE}" --target-env=vulkan1.1 -O
          -fshader-stage=compute
          "${CMAKE_SOURCE_DIR}/shaders/image_flag_compare.comp"
          -o "${IMAGE_FLAG_COMPARE_SPV}"
  DEPENDS "${CMAKE_SOURCE_DIR}/shaders/image_flag_compare.comp"
  COMMENT "Compiling GPU two-checksum compare shader")

add_custom_command(
  OUTPUT "${SHADERS_HEADER}"
  COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/scripts/embed_spirv.py"
          --output "${SHADERS_HEADER}"
          --shader compute_bench="${COMPUTE_SPV}"
          --shader render_bench_vert="${RENDER_VERT_SPV}"
          --shader render_bench_frag="${RENDER_FRAG_SPV}"
          --shader game_passthrough_vert="${GAME_PASSTHROUGH_VERT_SPV}"
          --shader game_matrix_vert="${GAME_MATRIX_VERT_SPV}"
          --shader game_passthrough_frag="${GAME_PASSTHROUGH_FRAG_SPV}"
          --shader game_color_vert="${GAME_COLOR_VERT_SPV}"
          --shader game_color_frag="${GAME_COLOR_FRAG_SPV}"
          --shader aperture_sprite_vert="${APERTURE_SPRITE_VERT_SPV}"
          --shader aperture_sprite_frag="${APERTURE_SPRITE_FRAG_SPV}"
          --shader depth_background_vert="${DEPTH_BACKGROUND_VERT_SPV}"
          --shader depth_background_frag="${DEPTH_BACKGROUND_FRAG_SPV}"
          --shader d3d9_probe_vert="${D3D9_PROBE_VERT_SPV}"
          --shader d3d9_probe_frag="${D3D9_PROBE_FRAG_SPV}"
          --shader unity_sprite_vert="${UNITY_SPRITE_VERT_SPV}"
          --shader unity_sprite_frag="${UNITY_SPRITE_FRAG_SPV}"
          --shader unity_sprite_control_frag="${UNITY_SPRITE_CONTROL_FRAG_SPV}"
          --shader ui_atlas_vert="${UI_ATLAS_VERT_SPV}"
          --shader ui_atlas_frag="${UI_ATLAS_FRAG_SPV}"
          --shader ui_atlas_control_frag="${UI_ATLAS_CONTROL_FRAG_SPV}"
          --shader atlyss_preview_vert="${ATLYSS_PREVIEW_VERT_SPV}"
          --shader atlyss_preview_frag="${ATLYSS_PREVIEW_FRAG_SPV}"
          --shader atlyss_preview_control_frag="${ATLYSS_PREVIEW_CONTROL_FRAG_SPV}"
          --shader stencil_fullscreen_vert="${STENCIL_FULLSCREEN_VERT_SPV}"
          --shader stencil_empty_frag="${STENCIL_EMPTY_FRAG_SPV}"
          --shader mrt_probe_vert="${MRT_PROBE_VERT_SPV}"
          --shader mrt_probe_frag="${MRT_PROBE_FRAG_SPV}"
          --shader mrt_probe_multi_frag="${MRT_PROBE_MULTI_FRAG_SPV}"
          --shader mrt_probe_control_frag="${MRT_PROBE_CONTROL_FRAG_SPV}"
          --shader instanced_probe_vert="${INSTANCED_PROBE_VERT_SPV}"
          --shader instanced_probe_frag="${INSTANCED_PROBE_FRAG_SPV}"
          --shader image_checksum="${IMAGE_CHECKSUM_SPV}"
          --shader image_flag="${IMAGE_FLAG_SPV}"
          --shader image_flag_compare="${IMAGE_FLAG_COMPARE_SPV}"
  DEPENDS "${COMPUTE_SPV}" "${RENDER_VERT_SPV}" "${RENDER_FRAG_SPV}"
          "${D3D9_PROBE_VERT_SPV}" "${D3D9_PROBE_FRAG_SPV}"
          "${GAME_PASSTHROUGH_VERT_SPV}" "${GAME_MATRIX_VERT_SPV}"
          "${GAME_PASSTHROUGH_FRAG_SPV}" "${UNITY_SPRITE_VERT_SPV}"
          "${GAME_COLOR_VERT_SPV}" "${GAME_COLOR_FRAG_SPV}"
          "${APERTURE_SPRITE_VERT_SPV}" "${APERTURE_SPRITE_FRAG_SPV}"
          "${DEPTH_BACKGROUND_VERT_SPV}" "${DEPTH_BACKGROUND_FRAG_SPV}"
          "${UNITY_SPRITE_FRAG_SPV}" "${UNITY_SPRITE_CONTROL_FRAG_SPV}"
          "${UI_ATLAS_VERT_SPV}" "${UI_ATLAS_FRAG_SPV}" "${UI_ATLAS_CONTROL_FRAG_SPV}"
          "${ATLYSS_PREVIEW_VERT_SPV}" "${ATLYSS_PREVIEW_FRAG_SPV}"
          "${ATLYSS_PREVIEW_CONTROL_FRAG_SPV}" "${STENCIL_FULLSCREEN_VERT_SPV}"
          "${STENCIL_EMPTY_FRAG_SPV}" "${MRT_PROBE_VERT_SPV}"
          "${MRT_PROBE_FRAG_SPV}" "${MRT_PROBE_MULTI_FRAG_SPV}"
          "${MRT_PROBE_CONTROL_FRAG_SPV}"
          "${INSTANCED_PROBE_VERT_SPV}" "${INSTANCED_PROBE_FRAG_SPV}"
          "${IMAGE_CHECKSUM_SPV}"
          "${IMAGE_FLAG_SPV}"
          "${IMAGE_FLAG_COMPARE_SPV}"
          "${CMAKE_SOURCE_DIR}/scripts/embed_spirv.py"
  COMMENT "Embedding SPIR-V shaders")

add_custom_target(vultra_shaders DEPENDS "${SHADERS_HEADER}")

# ---------------------------------------------------------------------------
# Core runtime library
# ---------------------------------------------------------------------------
set(VULTRA_CORE_SOURCES
  src/addon/manifest.cpp
  src/core/json.cpp
  src/core/logging.cpp
  src/core/paths.cpp
  src/core/platform.cpp
  src/core/config.cpp
  src/core/checksum.cpp
  src/scheduler/partition.cpp
  src/scheduler/cost_model.cpp
  src/vulkan/loader.cpp
  src/vulkan/instance.cpp
  src/vulkan/device.cpp
  src/gpu/gpu_info.cpp
  src/benchmark/compute_bench.cpp
  src/benchmark/render_bench.cpp
  src/benchmark/captured_afr.cpp
  src/benchmark/harness.cpp
  src/benchmark/report.cpp
  src/benchmark/bridge_probe.cpp
  src/benchmark/bridge_transfer.cpp
  src/benchmark/host_bridge.cpp
  src/benchmark/host_memory_bridge.cpp
  src/benchmark/d3d12_peer.cpp
  src/benchmark/d3d11_texture_share.cpp
  src/benchmark/live_shared_harness.cpp
  src/benchmark/peer_vram.cpp
  src/benchmark/translation_probe.cpp
  src/translate/passthrough.cpp
  src/translate/present_probe.cpp
  src/translate/dxgi_probe.cpp
  src/translate/proxy_staging.cpp
  src/translate/feature_probe.cpp
  src/translate/sample_probe.cpp
  src/translate/swapchain_probe.cpp
  src/translate/app_capture.cpp
  src/translate/game_capture.cpp
  src/translate/shader_probe.cpp
  src/translate/frame_capture.cpp
  src/translate/frame_sequence.cpp
  src/translate/image_export.cpp
  src/translate/dxbc_spirv.cpp
  src/translate/glsl_spirv.cpp
  src/translate/d3d9_shader.cpp
  src/translate/vgir.cpp
  src/sdk/sdk.cpp
  src/present/presenter.cpp
  src/present/present_loop.cpp
)

find_package(Git QUIET)
set(VULTRA_GIT_COMMIT "unknown")
if(GIT_FOUND)
  execute_process(
    COMMAND "${GIT_EXECUTABLE}" rev-parse --short=12 HEAD
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    OUTPUT_VARIABLE VULTRA_GIT_COMMIT
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET)
  execute_process(
    COMMAND "${GIT_EXECUTABLE}" status --porcelain
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    OUTPUT_VARIABLE VULTRA_GIT_STATUS
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET)
  if(NOT VULTRA_GIT_STATUS STREQUAL "")
    string(APPEND VULTRA_GIT_COMMIT "-dirty")
  endif()
  if(VULTRA_GIT_COMMIT STREQUAL "")
    set(VULTRA_GIT_COMMIT "unknown")
  endif()
endif()
string(TIMESTAMP VULTRA_BUILD_TIMESTAMP "%Y-%m-%dT%H:%M:%SZ" UTC)

add_library(vultra_core STATIC ${VULTRA_CORE_SOURCES} "${SHADERS_HEADER}" src/core/version.cpp)
add_dependencies(vultra_core vultra_shaders)
target_link_libraries(vultra_core PUBLIC d3d12 dxgi version user32)
target_include_directories(vultra_core
  PUBLIC
    "${CMAKE_SOURCE_DIR}/src/include"
    "${CMAKE_SOURCE_DIR}/src"
    "${SHADER_GEN_DIR}"
    "${VULKAN_SDK_DIR}/Include")
target_compile_definitions(vultra_core
  PUBLIC
    VK_USE_PLATFORM_WIN32_KHR
    UNICODE
    _UNICODE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    VULTRA_VERSION="${PROJECT_VERSION}"
    VULTRA_BUILD_ID="${VULTRA_BUILD_TIMESTAMP} ${VULTRA_GIT_COMMIT}")
target_compile_options(vultra_core PRIVATE /W4 /permissive- /utf-8 /EHsc)
if(VULTRA_WARNINGS_AS_ERRORS)
  target_compile_options(vultra_core PRIVATE /WX)
endif()

# ---------------------------------------------------------------------------
# Process-isolated addon host and example addon
# ---------------------------------------------------------------------------
add_executable(vultra_addon_host src/addon/host.cpp)
target_link_libraries(vultra_addon_host PRIVATE vultra_core)

add_executable(vultra_sdk_info examples/sdk/sdk_info.cpp)
target_link_libraries(vultra_sdk_info PRIVATE vultra_core)

add_executable(vultra_sdk_replay examples/sdk/sdk_replay.cpp)
target_link_libraries(vultra_sdk_replay PRIVATE vultra_core)

add_executable(vultra_sdk_sequence examples/sdk/sdk_sequence.cpp)
target_link_libraries(vultra_sdk_sequence PRIVATE vultra_core)

add_executable(vultra_sdk_chain examples/sdk/sdk_chain.cpp)
target_link_libraries(vultra_sdk_chain PRIVATE vultra_core)
set_target_properties(vultra_addon_host PROPERTIES
  MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
target_compile_options(vultra_addon_host PRIVATE /W4 /permissive- /utf-8 /EHsc)
if(VULTRA_WARNINGS_AS_ERRORS)
  target_compile_options(vultra_addon_host PRIVATE /WX)
endif()

add_library(vultra_example_addon SHARED examples/addons/example-telemetry/addon.cpp)
target_include_directories(vultra_example_addon PRIVATE
  ${CMAKE_SOURCE_DIR}/src/include)
set_target_properties(vultra_example_addon PROPERTIES
  MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
target_compile_options(vultra_example_addon PRIVATE /W4 /permissive- /utf-8 /EHsc)
if(VULTRA_WARNINGS_AS_ERRORS)
  target_compile_options(vultra_example_addon PRIVATE /WX)
endif()

# ---------------------------------------------------------------------------
# In-process live Vulkan renderer loaded by the D3D11 proxy
# ---------------------------------------------------------------------------
add_library(vultra_live_render SHARED src/translate/live_render.cpp)
target_link_libraries(vultra_live_render PRIVATE vultra_core)
add_dependencies(vultra_live_render vultra_shaders)
target_compile_options(vultra_live_render PRIVATE /W4 /permissive- /utf-8 /EHsc)
if(VULTRA_WARNINGS_AS_ERRORS)
  target_compile_options(vultra_live_render PRIVATE /WX)
endif()

# ---------------------------------------------------------------------------
# Opt-in D3D11 pass-through proxy (never installed over the system DLL)
# ---------------------------------------------------------------------------
add_library(vultra_d3d11_proxy SHARED
  src/translate/d3d11_proxy.cpp
  src/translate/d3d11_proxy.def)
# Keep the proxy self-contained: it may eventually be loaded into a process
# that does not have the matching VC runtime in its search path.
set_target_properties(vultra_d3d11_proxy PROPERTIES
  MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
target_compile_definitions(vultra_d3d11_proxy PRIVATE
  UNICODE
  _UNICODE
  NOMINMAX
  WIN32_LEAN_AND_MEAN)
target_include_directories(vultra_d3d11_proxy PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src/include)
target_compile_options(vultra_d3d11_proxy PRIVATE /W4 /permissive- /utf-8 /EHsc)
if(VULTRA_WARNINGS_AS_ERRORS)
  target_compile_options(vultra_d3d11_proxy PRIVATE /WX)
endif()

# Opt-in D3D9 proxy (vtable interception; never installed over the system DLL)
add_library(vultra_d3d9_proxy SHARED
  src/translate/d3d9_proxy.cpp
  src/translate/d3d9_proxy.def)
set_target_properties(vultra_d3d9_proxy PROPERTIES
  MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
target_compile_definitions(vultra_d3d9_proxy PRIVATE
  UNICODE
  _UNICODE
  NOMINMAX
  WIN32_LEAN_AND_MEAN)
target_include_directories(vultra_d3d9_proxy PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src/include)
target_compile_options(vultra_d3d9_proxy PRIVATE /W4 /permissive- /utf-8 /EHsc)
if(VULTRA_WARNINGS_AS_ERRORS)
  target_compile_options(vultra_d3d9_proxy PRIVATE /WX)
endif()

# D3D9 test app used with the staged proxy
add_executable(vultra_d3d9_app src/apps/d3d9_test_app.cpp)
target_link_libraries(vultra_d3d9_app PRIVATE d3d9 d3dcompiler)

add_executable(vultra_d3d12_app src/apps/d3d12_test_app.cpp)
target_link_libraries(vultra_d3d12_app PRIVATE d3d12 dxgi d3dcompiler)

add_executable(vultra_opengl_app src/apps/opengl_test_app.cpp)
target_link_libraries(vultra_opengl_app PRIVATE opengl32 gdi32 user32)

# Opt-in OpenGL proxy (never installed over the system DLL)
add_library(vultra_opengl32_proxy SHARED
  src/translate/opengl32_proxy.cpp
  src/translate/opengl32_proxy.def)
set_target_properties(vultra_opengl32_proxy PROPERTIES
  OUTPUT_NAME "vultra_opengl32_proxy"
  MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
target_compile_definitions(vultra_opengl32_proxy PRIVATE
  UNICODE
  _UNICODE
  NOMINMAX
  WIN32_LEAN_AND_MEAN)
target_compile_options(vultra_opengl32_proxy PRIVATE /W4 /permissive- /utf-8 /EHsc)
if(VULTRA_WARNINGS_AS_ERRORS)
  target_compile_options(vultra_opengl32_proxy PRIVATE /WX)
endif()
# Forward a few exports to the real DLL to check linker support for
# forwarders; the generated .def handles the rest once this works.
target_link_libraries(vultra_opengl32_proxy PRIVATE
  "${CMAKE_BINARY_DIR}/opengl32_real.lib")

# Vulkan side of the D3D12 layer, loaded by the d3d12 proxy at runtime
add_library(vultra_d3d12_render SHARED src/translate/d3d12_render.cpp)
target_link_libraries(vultra_d3d12_render PRIVATE vultra_core)
set_target_properties(vultra_d3d12_render PROPERTIES
  MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# Opt-in D3D12Core proxy (first increment: logs interface acquisition)
add_library(vultra_d3d12core_proxy SHARED
  src/translate/d3d12core_proxy.cpp
  src/translate/d3d12core_proxy.def)
set_target_properties(vultra_d3d12core_proxy PROPERTIES
  OUTPUT_NAME "D3D12Core"
  MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
target_compile_definitions(vultra_d3d12core_proxy PRIVATE
  UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_compile_options(vultra_d3d12core_proxy PRIVATE /W4 /permissive- /utf-8 /EHsc)
if(VULTRA_WARNINGS_AS_ERRORS)
  target_compile_options(vultra_d3d12core_proxy PRIVATE /WX)
endif()
target_link_libraries(vultra_d3d12core_proxy PRIVATE
  "${CMAKE_BINARY_DIR}/d3d12core_real.lib")

# Opt-in D3D12 pass-through proxy (first increment: logs device creation)
add_library(vultra_d3d12_proxy SHARED
  src/translate/d3d12_proxy.cpp
  src/translate/d3d12_proxy.def)
set_target_properties(vultra_d3d12_proxy PROPERTIES
  MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
target_compile_definitions(vultra_d3d12_proxy PRIVATE
  UNICODE
  _UNICODE
  NOMINMAX
  WIN32_LEAN_AND_MEAN)
target_compile_options(vultra_d3d12_proxy PRIVATE /W4 /permissive- /utf-8 /EHsc)
if(VULTRA_WARNINGS_AS_ERRORS)
  target_compile_options(vultra_d3d12_proxy PRIVATE /WX)
endif()
target_link_libraries(vultra_d3d12_proxy PRIVATE
  "${CMAKE_BINARY_DIR}/d3d12_real.lib")

# Opt-in DXGI factory proxy (never installed over the system DLL)
add_library(vultra_dxgi_proxy SHARED
  src/translate/dxgi_proxy.cpp
  src/translate/dxgi_proxy.def)
set_target_properties(vultra_dxgi_proxy PROPERTIES
  MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
target_compile_definitions(vultra_dxgi_proxy PRIVATE
  UNICODE
  _UNICODE
  NOMINMAX
  WIN32_LEAN_AND_MEAN)
target_include_directories(vultra_dxgi_proxy PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src/include)
target_compile_options(vultra_dxgi_proxy PRIVATE /W4 /permissive- /utf-8 /EHsc)
if(VULTRA_WARNINGS_AS_ERRORS)
  target_compile_options(vultra_dxgi_proxy PRIVATE /WX)
endif()

# Standalone D3D11 test application (no Vultra code; used for proxy capture)
add_executable(vultra_d3d11_app src/apps/d3d11_test_app.cpp)
target_link_libraries(vultra_d3d11_app PRIVATE d3d11 dxgi user32)
set_target_properties(vultra_d3d11_app PROPERTIES
  MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
target_compile_definitions(vultra_d3d11_app PRIVATE
  UNICODE
  _UNICODE
  NOMINMAX
  WIN32_LEAN_AND_MEAN)
target_compile_options(vultra_d3d11_app PRIVATE /W4 /permissive- /utf-8 /EHsc)
if(VULTRA_WARNINGS_AS_ERRORS)
  target_compile_options(vultra_d3d11_app PRIVATE /WX)
endif()

add_executable(vultra_dxbc_spirv src/apps/dxbc_spirv.cpp)
target_link_libraries(vultra_dxbc_spirv PRIVATE vultra_core)
target_compile_options(vultra_dxbc_spirv PRIVATE /W4 /permissive- /utf-8 /EHsc)
if(VULTRA_WARNINGS_AS_ERRORS)
  target_compile_options(vultra_dxbc_spirv PRIVATE /WX)
endif()

# Opt-in D3DCompiler shader-capture proxy (never installed over the system DLL)
add_library(vultra_d3dcompiler_proxy SHARED
  src/translate/d3dcompiler_proxy.cpp
  src/translate/d3dcompiler_proxy.def)
set_target_properties(vultra_d3dcompiler_proxy PROPERTIES
  MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
target_compile_definitions(vultra_d3dcompiler_proxy PRIVATE
  UNICODE
  _UNICODE
  NOMINMAX
  WIN32_LEAN_AND_MEAN)
target_compile_options(vultra_d3dcompiler_proxy PRIVATE /W4 /permissive- /utf-8 /EHsc)
if(VULTRA_WARNINGS_AS_ERRORS)
  target_compile_options(vultra_d3dcompiler_proxy PRIVATE /WX)
endif()

# ---------------------------------------------------------------------------
# CLI benchmark harness
# ---------------------------------------------------------------------------
add_executable(vultra_bench src/cli/main.cpp src/translate/d3d11_stencil_probe.cpp
  src/launcher/library.cpp
  src/launcher/library_discovery.cpp)
target_link_libraries(vultra_bench PRIVATE vultra_core d3d11)
add_dependencies(vultra_bench vultra_d3d11_proxy vultra_dxgi_proxy vultra_d3dcompiler_proxy vultra_d3d11_app)
target_compile_options(vultra_bench PRIVATE /W4 /permissive- /utf-8 /EHsc)
if(VULTRA_WARNINGS_AS_ERRORS)
  target_compile_options(vultra_bench PRIVATE /WX)
endif()

# ---------------------------------------------------------------------------
# Launcher (Win32 + Direct2D)
# ---------------------------------------------------------------------------
add_executable(Vultra WIN32
  src/launcher/main.cpp
  src/launcher/app.cpp
  src/launcher/ui.cpp
  src/launcher/library.cpp
  src/launcher/library_discovery.cpp
  src/launcher/benchmark_client.cpp
  src/launcher/report_history.cpp
  src/launcher/addon_view.cpp
  src/launcher/overlay_metrics.cpp
  src/launcher/overlay_telemetry.cpp
  src/launcher/overlay_window.cpp)
target_link_libraries(Vultra PRIVATE
  vultra_core
  d2d1
  dwrite
  dwmapi
  windowscodecs
  shell32
  ole32
  uuid
  user32
  gdi32
  advapi32)
target_compile_options(Vultra PRIVATE /W4 /permissive- /utf-8 /EHsc)
if(VULTRA_WARNINGS_AS_ERRORS)
  target_compile_options(Vultra PRIVATE /WX)
endif()

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
if(VULTRA_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

# ---------------------------------------------------------------------------
# Portable install layout
# ---------------------------------------------------------------------------
install(TARGETS
  Vultra
  vultra_bench
  vultra_dxbc_spirv
  vultra_live_render
  vultra_d3d11_proxy
  vultra_dxgi_proxy
  vultra_d3dcompiler_proxy
  vultra_d3d11_app
  RUNTIME DESTINATION .
  LIBRARY DESTINATION .)
install(FILES README.md LICENSES.md CHANGELOG.md DESTINATION .)
install(FILES docs/PACKAGING.md DESTINATION docs)

message(STATUS "Vultra ${PROJECT_VERSION} configured for ${CMAKE_BUILD_TYPE}")
