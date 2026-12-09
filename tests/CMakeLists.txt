add_executable(vultra_mock_dxbc_backend mock_dxbc_backend.cpp)
target_compile_options(vultra_mock_dxbc_backend PRIVATE /W4 /permissive- /utf-8 /EHsc)
if(VULTRA_WARNINGS_AS_ERRORS)
  target_compile_options(vultra_mock_dxbc_backend PRIVATE /WX)
endif()

add_library(vultra_mock_live_render_bad_abi SHARED mock_live_render_bad_abi.cpp)
target_compile_options(vultra_mock_live_render_bad_abi PRIVATE /W4 /permissive- /utf-8 /EHsc)
if(VULTRA_WARNINGS_AS_ERRORS)
  target_compile_options(vultra_mock_live_render_bad_abi PRIVATE /WX)
endif()

add_library(vultra_mock_live_render_stale_abi3 SHARED mock_live_render_stale_abi3.cpp)
target_compile_options(vultra_mock_live_render_stale_abi3 PRIVATE /W4 /permissive- /utf-8 /EHsc)
if(VULTRA_WARNINGS_AS_ERRORS)
  target_compile_options(vultra_mock_live_render_stale_abi3 PRIVATE /WX)
endif()

add_library(vultra_bad_abi_addon SHARED bad_abi_addon.cpp)
target_include_directories(vultra_bad_abi_addon PRIVATE
  ${CMAKE_SOURCE_DIR}/src/include)
set_target_properties(vultra_bad_abi_addon PROPERTIES
  MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
target_compile_options(vultra_bad_abi_addon PRIVATE /W4 /permissive- /utf-8 /EHsc)
if(VULTRA_WARNINGS_AS_ERRORS)
  target_compile_options(vultra_bad_abi_addon PRIVATE /WX)
endif()

add_executable(vultra_tests vultra_tests.cpp
  ../src/launcher/library.cpp
  ../src/launcher/library_discovery.cpp
  ../src/launcher/report_history.cpp
  ../src/launcher/addon_view.cpp
  ../src/launcher/overlay_metrics.cpp)
target_link_libraries(vultra_tests PRIVATE vultra_core)
add_dependencies(vultra_tests vultra_d3d11_proxy vultra_dxgi_proxy vultra_d3dcompiler_proxy
  vultra_mock_dxbc_backend vultra_mock_live_render_bad_abi
  vultra_mock_live_render_stale_abi3 vultra_live_render Vultra
  vultra_addon_host vultra_example_addon vultra_bad_abi_addon)
target_compile_options(vultra_tests PRIVATE /W4 /permissive- /utf-8 /EHsc)
if(VULTRA_WARNINGS_AS_ERRORS)
  target_compile_options(vultra_tests PRIVATE /WX)
endif()

add_test(NAME vultra_tests COMMAND vultra_tests)

# Real-window launcher smoke test. The script skips itself on non-interactive
# sessions, so hosted CI with no desktop does not fail.
add_test(NAME vultra_launcher_smoke
  COMMAND powershell -ExecutionPolicy Bypass
          -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/smoke-launcher-ui.ps1"
          -Launcher "$<TARGET_FILE:Vultra>")
set_tests_properties(vultra_launcher_smoke PROPERTIES
  TIMEOUT 45
  LABELS "ui")

add_test(NAME vultra_addon_host_smoke
  COMMAND powershell -ExecutionPolicy Bypass
          -File "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/test-addon-host.ps1"
          -HostExe "$<TARGET_FILE:vultra_addon_host>"
          -ExampleAddon "$<TARGET_FILE:vultra_example_addon>"
          -BadAbiAddon "$<TARGET_FILE:vultra_bad_abi_addon>"
          -ExampleManifest "${CMAKE_CURRENT_SOURCE_DIR}/../examples/addons/example-telemetry/addon.json")
set_tests_properties(vultra_addon_host_smoke PROPERTIES
  TIMEOUT 60
  LABELS "addon")
