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

add_executable(vultra_tests vultra_tests.cpp
  ../src/launcher/library.cpp
  ../src/launcher/library_discovery.cpp
  ../src/launcher/report_history.cpp
  ../src/launcher/addon_view.cpp
  ../src/launcher/overlay_metrics.cpp)
target_link_libraries(vultra_tests PRIVATE vultra_core)
add_dependencies(vultra_tests vultra_d3d11_proxy vultra_dxgi_proxy vultra_d3dcompiler_proxy
  vultra_mock_dxbc_backend vultra_mock_live_render_bad_abi vultra_live_render Vultra)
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
