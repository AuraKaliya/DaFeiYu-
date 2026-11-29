# 用独立协议测试窗口接入真实页面和本体夹具，读取同一配置的正式运行资源。
dfy_test_executable(dfy_ui_panel_tests WIN32)
dfy_configure_desktop_window(dfy_ui_panel_tests)
target_sources(dfy_ui_panel_tests PRIVATE
  ui_run_status_probe.cpp ui_run_status_probe.hpp ui_fixture_messages.hpp ui_room_preview.cpp
  ui_main_panel.cpp ui_main_panel_fixture.hpp ui_dialogue_queue.cpp ui_dialogue_recovery.cpp ui_tray_panel.cpp ui_history_panel.cpp
  ui_mailbox_panel.cpp ui_plugin_settings.cpp ui_plugin_windows.cpp ui_plugin_actions.cpp ui_host_settings.cpp)
target_include_directories(dfy_ui_panel_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(dfy_ui_panel_tests PRIVATE DFY_UI_RUN_STATUS_TEST
  "DFY_UI_TEST_ASSETS=L\"$<TARGET_FILE_DIR:dafeiyu>/ui\"")
target_link_libraries(dfy_ui_panel_tests PRIVATE dfy_management)
add_dependencies(dfy_ui_panel_tests dafeiyu dfy_status_example)

dfy_test_executable(dfy_ui_scope_tests ui_frame_scope.cpp)
target_link_libraries(dfy_ui_scope_tests PRIVATE dfy_ui_scope dfy_build_options)
add_test(NAME ui.frame_scope COMMAND dfy_ui_scope_tests)

dfy_test_executable(dfy_ui_fixture_messages_tests ui_fixture_messages.cpp ui_fixture_messages.hpp)
target_link_libraries(dfy_ui_fixture_messages_tests PRIVATE dfy_model nlohmann_json::nlohmann_json dfy_build_options)
add_test(NAME ui.fixture_business_messages COMMAND dfy_ui_fixture_messages_tests)

set(run_status_temp "${PROJECT_BINARY_DIR}/ui-run-temp")
file(MAKE_DIRECTORY "${run_status_temp}")
add_test(NAME ui.asset_incremental COMMAND "${CMAKE_COMMAND}"
  "-DSCRIPT=${PROJECT_SOURCE_DIR}/cmake/BuildDesktopWeb.cmake" "-DTEST_DIR=${CMAKE_CURRENT_BINARY_DIR}/assets-test/$<CONFIG>"
  -P "${CMAKE_CURRENT_SOURCE_DIR}/web_assets_test.cmake")
set_tests_properties(ui.asset_incremental PROPERTIES TIMEOUT 45)
add_test(NAME ui.message_history_state COMMAND "${DFY_NPM_EXECUTABLE}" run test:history)
set_tests_properties(ui.message_history_state PROPERTIES WORKING_DIRECTORY "${DFY_UI_WEB}" TIMEOUT 15)
add_test(NAME ui.mc_trace_viewer COMMAND "${DFY_NPM_EXECUTABLE}" run test:mc-trace)
get_filename_component(dfy_ui_npm_dir "${DFY_NPM_EXECUTABLE}" DIRECTORY)
set_tests_properties(ui.mc_trace_viewer PROPERTIES WORKING_DIRECTORY "${DFY_UI_WEB}" TIMEOUT 30
  ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${dfy_ui_npm_dir}")
add_test(NAME ui.mailbox_observer COMMAND "${DFY_NPM_EXECUTABLE}" run test:mailbox)
set_tests_properties(ui.mailbox_observer PROPERTIES WORKING_DIRECTORY "${DFY_UI_WEB}" TIMEOUT 15)
add_test(NAME ui.plugin_directory COMMAND "${DFY_NPM_EXECUTABLE}" run test:plugins)
set_tests_properties(ui.plugin_directory PROPERTIES WORKING_DIRECTORY "${DFY_UI_WEB}" TIMEOUT 15)
add_test(NAME ui.host_settings COMMAND "${DFY_NPM_EXECUTABLE}" run test:host-settings)
set_tests_properties(ui.host_settings PROPERTIES WORKING_DIRECTORY "${DFY_UI_WEB}" TIMEOUT 15)
foreach(mode IN ITEMS smoke offline interaction lifecycle close-early close-controller)
  add_test(NAME "ui.${mode}" COMMAND dafeiyu "--${mode}")
  set_tests_properties("ui.${mode}" PROPERTIES TIMEOUT 35)
endforeach()
foreach(sample IN ITEMS idle busy)
  add_test(NAME ui.room_preview_${sample} COMMAND dfy_ui_panel_tests --check-room-preview ${sample})
  set_tests_properties(ui.room_preview_${sample} PROPERTIES TIMEOUT 45 ENVIRONMENT "TEMP=${run_status_temp};TMP=${run_status_temp}")
endforeach()
add_test(NAME ui.main_panel COMMAND dfy_ui_panel_tests --check-main-panel)
set_tests_properties(ui.main_panel PROPERTIES TIMEOUT 45 ENVIRONMENT "TEMP=${run_status_temp};TMP=${run_status_temp}")
add_test(NAME ui.plugin_settings_samples COMMAND dfy_ui_panel_tests --check-plugin-settings)
set_tests_properties(ui.plugin_settings_samples PROPERTIES TIMEOUT 45 ENVIRONMENT "TEMP=${run_status_temp};TMP=${run_status_temp}")
