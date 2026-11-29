add_library(dfy_mc_scenario STATIC
  host.hpp session.cpp board.hpp board.cpp review.cpp commands.cpp run.cpp inbox.cpp inbox.hpp
  companion_visit.cpp companion_visit.hpp companion_question.cpp companion_question.hpp
  companion_delivery.cpp companion_delivery.hpp companion_mining.cpp companion_mining.hpp)
target_link_libraries(dfy_mc_scenario PUBLIC dfy_application PRIVATE dfy_terminal nlohmann_json::nlohmann_json dfy_build_options)
set_target_properties(dfy_mc_scenario PROPERTIES FOLDER "Tests")

# 从同一原生入口生成隔离包，只有这一份 DLL 装入固定工具定义。
add_library(dfy_mc_scenario_plugin SHARED "${PROJECT_SOURCE_DIR}/plugins/mc/src/native.cpp" native_tools.hpp)
target_compile_definitions(dfy_mc_scenario_plugin PRIVATE DFY_PLUGIN_BUILD DFY_MC_NATIVE_TOOL_EXTENSION="native_tools.hpp")
target_include_directories(dfy_mc_scenario_plugin PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(dfy_mc_scenario_plugin PRIVATE dfy_mc_partner_runtime dfy_mc_bridge dfy_sdk dfy_build_options nlohmann_json::nlohmann_json)
set_target_properties(dfy_mc_scenario_plugin PROPERTIES FOLDER "Tests" OUTPUT_NAME dfy_mc_companion
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/mc.companion")
foreach(asset IN ITEMS plugin.json defaults.json agent/status.json)
  file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/mc.companion/${asset}" INPUT "${PROJECT_SOURCE_DIR}/plugins/mc/resources/${asset}")
endforeach()

dfy_test_executable(dfy_mc_scenario_catalog_tests catalog.cpp)
target_link_libraries(dfy_mc_scenario_catalog_tests PRIVATE dfy_plugin_tools dfy_build_options)
add_dependencies(dfy_mc_scenario_catalog_tests dfy_mc_companion dfy_mc_scenario_plugin)
add_test(NAME mc.scenario_catalog COMMAND dfy_mc_scenario_catalog_tests "$<TARGET_FILE_DIR:dfy_mc_companion>"
  "$<TARGET_FILE_DIR:dfy_mc_scenario_plugin>" "${PROJECT_BINARY_DIR}/tests/mc-scenario-catalog")

find_program(DFY_MC_NODE NAMES node)
if(DFY_MC_NODE)
  foreach(check IN ITEMS exploration delivery custody)
    add_test(NAME mc.${check} COMMAND "${DFY_MC_NODE}" --test "${CMAKE_CURRENT_SOURCE_DIR}/${check}.test.cjs")
  endforeach()
  set_tests_properties(mc.custody PROPERTIES ENVIRONMENT "NODE_PATH=${CMAKE_CURRENT_SOURCE_DIR}/../read-only-game")
  foreach(answer IN ITEMS decline tamper)
    add_test(NAME mc.scenario_visit_${answer} COMMAND "${DFY_MC_NODE}" "${CMAKE_CURRENT_SOURCE_DIR}/visit-wire.cjs"
      "$<TARGET_FILE:dfy_mc_game_visit_tests>" "$<TARGET_FILE_DIR:dfy_mc_scenario_plugin>" "${PROJECT_BINARY_DIR}/tests/mc-scenario-visit" ${answer})
    set_tests_properties(mc.scenario_visit_${answer} PROPERTIES TIMEOUT 20)
  endforeach()
endif()
