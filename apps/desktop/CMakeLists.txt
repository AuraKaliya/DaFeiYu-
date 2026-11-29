include("${PROJECT_SOURCE_DIR}/cmake/WebView2.cmake")
add_library(dfy_ui_scope STATIC src/host/frame_scope.cpp src/host/frame_scope.hpp)
target_include_directories(dfy_ui_scope PUBLIC src/host)
target_link_libraries(dfy_ui_scope PRIVATE dfy_build_options)
dfy_group_target(dfy_ui_scope App)

# 同一份原生窗口实现供正式桌面和协议测试使用，各入口独立选择是否链接本体夹具。
function(dfy_configure_desktop_window target)
  set(src "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/src")
  target_sources(${target} PRIVATE "${src}/main.cpp" "${src}/interaction_probe.cpp" "${src}/interaction_probe.hpp"
    "${src}/host/local_content.cpp" "${src}/host/local_content.hpp" "${src}/host/webview_support.hpp"
    "${src}/host/frame_channel.cpp" "${src}/host/frame_channel.hpp" "${src}/host/probe_host.cpp" "${src}/host/probe_host.hpp"
    "${src}/host/browser_lifetime.cpp" "${src}/host/browser_lifetime.hpp")
  target_link_libraries(${target} PRIVATE dfy_ui_scope dfy_resident_tray dfy_webview2 dfy_build_options
    dfy_management_client nlohmann_json::nlohmann_json ole32 shell32 user32 dwmapi)
  target_compile_definitions(${target} PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
endfunction()

add_executable(dafeiyu WIN32)
dfy_configure_desktop_window(dafeiyu)
set_target_properties(dafeiyu PROPERTIES FOLDER App
  VS_DEBUGGER_WORKING_DIRECTORY "$<TARGET_FILE_DIR:dafeiyu>"
  RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin/$<CONFIG>")
# 运行和安装使用同一份前端产物；每个配置单独校验 Vite 生成的入口、分块和许可证。
find_program(DFY_NPM_EXECUTABLE NAMES npm.cmd REQUIRED)
set(DFY_UI_WEB "${CMAKE_CURRENT_SOURCE_DIR}/web")
add_custom_target(dfy_ui_assets
  COMMAND "${CMAKE_COMMAND}" "-DWEB_DIR=${DFY_UI_WEB}" "-DNPM=${DFY_NPM_EXECUTABLE}"
    "-DASSET_DIR=${PROJECT_BINARY_DIR}/bin/$<CONFIG>/ui" "-DSTATE_DIR=${CMAKE_CURRENT_BINARY_DIR}/web/$<CONFIG>"
    "-DLOCK_FILE=${PROJECT_SOURCE_DIR}/build/desktop-web.lock"
    -P "${PROJECT_SOURCE_DIR}/cmake/BuildDesktopWeb.cmake" VERBATIM)
set_target_properties(dfy_ui_assets PROPERTIES FOLDER App)
add_dependencies(dafeiyu dfy_ui_assets dafeiyu-host)
install(TARGETS dafeiyu RUNTIME DESTINATION . CONFIGURATIONS Release COMPONENT Runtime)
install(DIRECTORY "${PROJECT_BINARY_DIR}/bin/Release/ui/" DESTINATION ui CONFIGURATIONS Release COMPONENT Runtime)
install(FILES "${DFY_USER_MANUAL_DIR}/桌面管理中心说明.md" DESTINATION . RENAME UI验证说明.md CONFIGURATIONS Release COMPONENT Runtime)

if(BUILD_TESTING)
  add_subdirectory(tests)
endif()
