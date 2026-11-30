dfy_test_executable(dfy_management_host_tests management_host.cpp)
target_link_libraries(dfy_management_host_tests PRIVATE dfy_management dfy_build_options)
add_test(NAME app.management_host COMMAND dfy_management_host_tests "${CMAKE_CURRENT_BINARY_DIR}/management-host")
set_tests_properties(app.management_host PROPERTIES TIMEOUT 15)

dfy_test_executable(dfy_management_settings_tests management_settings.cpp)
target_link_libraries(dfy_management_settings_tests PRIVATE dfy_management dfy_build_options)
add_test(NAME app.management_settings COMMAND dfy_management_settings_tests "${CMAKE_CURRENT_BINARY_DIR}/management-settings/$<CONFIG>")
set_tests_properties(app.management_settings PROPERTIES TIMEOUT 90)

dfy_test_executable(dfy_host_settings_tests host_settings.cpp)
target_link_libraries(dfy_host_settings_tests PRIVATE dfy_application dfy_build_options)
add_test(NAME app.host_settings COMMAND dfy_host_settings_tests "${CMAKE_CURRENT_BINARY_DIR}/host-settings/$<CONFIG>")

dfy_test_executable(dfy_resident_settings_tests resident_settings.cpp resident_process.hpp)
target_link_libraries(dfy_resident_settings_tests PRIVATE dfy_management dfy_build_options)
add_dependencies(dfy_resident_settings_tests dafeiyu-host)
add_test(NAME app.resident_settings COMMAND dfy_resident_settings_tests "$<TARGET_FILE:dafeiyu-host>" "${CMAKE_CURRENT_BINARY_DIR}/resident-settings/$<CONFIG>")
set_tests_properties(app.resident_settings PROPERTIES TIMEOUT 90)

dfy_test_executable(dfy_resident_archive_tests resident_archive.cpp resident_process.hpp)
target_link_libraries(dfy_resident_archive_tests PRIVATE dfy_management dfy_build_options winsqlite3)
add_dependencies(dfy_resident_archive_tests dafeiyu-host)
add_test(NAME app.resident_archive COMMAND dfy_resident_archive_tests "$<TARGET_FILE:dafeiyu-host>" "${CMAKE_CURRENT_BINARY_DIR}/resident-archive/$<CONFIG>")
set_tests_properties(app.resident_archive PROPERTIES TIMEOUT 60)

dfy_test_executable(dfy_management_pipe_tests management_pipe.cpp)
target_link_libraries(dfy_management_pipe_tests PRIVATE dfy_management dfy_build_options)
add_test(NAME app.management_pipe COMMAND dfy_management_pipe_tests "${CMAKE_CURRENT_BINARY_DIR}/management-pipe")
set_tests_properties(app.management_pipe PROPERTIES TIMEOUT 20)

dfy_test_executable(dfy_management_resident_tests management_resident.cpp)
target_link_libraries(dfy_management_resident_tests PRIVATE dfy_terminal dfy_build_options)
add_test(NAME app.management_resident COMMAND dfy_management_resident_tests "${CMAKE_CURRENT_BINARY_DIR}/management-resident")
set_tests_properties(app.management_resident PROPERTIES TIMEOUT 20)

dfy_test_executable(dfy_message_store_tests message_store.cpp)
target_link_libraries(dfy_message_store_tests PRIVATE dfy_application dfy_build_options nlohmann_json::nlohmann_json winsqlite3)
add_test(NAME app.message_store COMMAND dfy_message_store_tests "${CMAKE_CURRENT_BINARY_DIR}/message-store")

dfy_test_executable(dfy_tool_contract_trace_tests tool_contract_trace.cpp)
target_link_libraries(dfy_tool_contract_trace_tests PRIVATE dfy_application dfy_build_options nlohmann_json::nlohmann_json)
add_test(NAME app.tool_contract_trace COMMAND dfy_tool_contract_trace_tests "${CMAKE_CURRENT_BINARY_DIR}/tool-contract-trace")

dfy_test_executable(dfy_binding_work_tests binding_works.cpp)
target_link_libraries(dfy_binding_work_tests PRIVATE dfy_application nlohmann_json::nlohmann_json dfy_build_options)
add_test(NAME app.binding_works COMMAND dfy_binding_work_tests)

dfy_test_executable(dfy_room_perception_tests room_perception.cpp)
target_link_libraries(dfy_room_perception_tests PRIVATE dfy_application dfy_build_options)
add_test(NAME app.room_perception COMMAND dfy_room_perception_tests)

dfy_test_executable(dfy_room_motion_tests room_motion.cpp)
target_link_libraries(dfy_room_motion_tests PRIVATE dfy_application dfy_build_options)
add_test(NAME app.room_motion COMMAND dfy_room_motion_tests "${CMAKE_CURRENT_BINARY_DIR}/room-motion")

dfy_test_executable(dfy_room_dialogue_tests room_dialogue.cpp)
target_link_libraries(dfy_room_dialogue_tests PRIVATE dfy_application dfy_build_options nlohmann_json::nlohmann_json)
add_test(NAME app.room_dialogue COMMAND dfy_room_dialogue_tests "${CMAKE_CURRENT_BINARY_DIR}/room-dialogue")

dfy_test_executable(dfy_message_protocol_tests message_protocol.cpp message_read_concurrency.cpp)
target_link_libraries(dfy_message_protocol_tests PRIVATE dfy_management dfy_build_options winsqlite3)
add_test(NAME app.message_protocol COMMAND dfy_message_protocol_tests "${CMAKE_CURRENT_BINARY_DIR}/message-protocol")

dfy_test_executable(dfy_persistent_dialogue_tests persistent_dialogue.cpp)
target_link_libraries(dfy_persistent_dialogue_tests PRIVATE dfy_application dfy_build_options nlohmann_json::nlohmann_json)
add_test(NAME app.persistent_dialogue COMMAND dfy_persistent_dialogue_tests "${CMAKE_CURRENT_BINARY_DIR}/persistent-dialogue")

dfy_test_executable(dfy_delegation_store_tests delegation_store.cpp)
target_link_libraries(dfy_delegation_store_tests PRIVATE dfy_application dfy_build_options nlohmann_json::nlohmann_json)
add_test(NAME app.delegation_store COMMAND ${CMAKE_COMMAND} "-DPROGRAM=$<TARGET_FILE:dfy_delegation_store_tests>"
  "-DROOT=${CMAKE_CURRENT_BINARY_DIR}/delegation-store" -P "${CMAKE_CURRENT_SOURCE_DIR}/delegation_store.cmake")

dfy_test_executable(dfy_message_recovery_tests message_recovery.cpp)
target_sources(dfy_message_recovery_tests PRIVATE legacy_memory_schema.hpp chat_recovery_fixture.cpp)
target_link_libraries(dfy_message_recovery_tests PRIVATE dfy_management dfy_build_options winsqlite3)
add_test(NAME app.message_recovery COMMAND dfy_message_recovery_tests "${CMAKE_CURRENT_BINARY_DIR}/message-recovery")
if(BUILD_CLI)
  add_dependencies(dfy_message_recovery_tests dafeiyu-cli)
  add_test(NAME app.chat_storage_log COMMAND powershell.exe -NoProfile -ExecutionPolicy Bypass
    -File "${CMAKE_CURRENT_SOURCE_DIR}/chat_storage_log.ps1" -Cli "$<TARGET_FILE:dafeiyu-cli>"
    -Fixture "$<TARGET_FILE:dfy_message_recovery_tests>" -Root "${CMAKE_CURRENT_BINARY_DIR}/chat-storage-log")
  set_tests_properties(app.chat_storage_log PROPERTIES TIMEOUT 45)
endif()

dfy_test_executable(dfy_companion_messages_tests companion_messages.cpp)
target_link_libraries(dfy_companion_messages_tests PRIVATE dfy_application dfy_build_options)
add_test(NAME app.companion_messages COMMAND dfy_companion_messages_tests)

dfy_test_executable(dfy_diagnostic_files_tests diagnostic_files.cpp)
target_link_libraries(dfy_diagnostic_files_tests PRIVATE dfy_agent_test_support dfy_application dfy_build_options)
add_test(NAME app.diagnostic_files COMMAND dfy_diagnostic_files_tests "${CMAKE_CURRENT_BINARY_DIR}/diagnostic-files/$<CONFIG>")
set_tests_properties(app.diagnostic_files PROPERTIES TIMEOUT 20)

# 使用合成逻辑库验证本体记忆检索的第一组固定对照。
dfy_test_executable(dfy_memory_recall_tests memory_recall/experiment.cpp)
target_link_libraries(dfy_memory_recall_tests PRIVATE dfy_build_options nlohmann_json::nlohmann_json winsqlite3)
add_test(NAME app.memory_recall_baseline COMMAND dfy_memory_recall_tests "${CMAKE_CURRENT_SOURCE_DIR}/memory_recall")
set_tests_properties(app.memory_recall_baseline PROPERTIES TIMEOUT 15)

dfy_test_executable(dfy_memory_revocation_tests memory_revocation.cpp)
target_link_libraries(dfy_memory_revocation_tests PRIVATE dfy_management dfy_build_options nlohmann_json::nlohmann_json winsqlite3)
add_test(NAME app.memory_revocation COMMAND dfy_memory_revocation_tests "${CMAKE_CURRENT_BINARY_DIR}/memory-revocation")

dfy_test_executable(dfy_main_memory_tests main_memory.cpp)
target_link_libraries(dfy_main_memory_tests PRIVATE dfy_host_commands dfy_application dfy_build_options nlohmann_json::nlohmann_json)
add_test(NAME app.main_memory COMMAND ${CMAKE_COMMAND} "-DPROGRAM=$<TARGET_FILE:dfy_main_memory_tests>"
  "-DROOT=${CMAKE_CURRENT_BINARY_DIR}/main-memory/$<CONFIG>" -P "${CMAKE_CURRENT_SOURCE_DIR}/main_memory_restart.cmake")
set_tests_properties(app.main_memory PROPERTIES TIMEOUT 40)

dfy_test_executable(dfy_dialogue_memory_tests dialogue_memory.cpp)
target_sources(dfy_dialogue_memory_tests PRIVATE legacy_memory_schema.hpp)
target_link_libraries(dfy_dialogue_memory_tests PRIVATE dfy_application dfy_build_options nlohmann_json::nlohmann_json winsqlite3)
add_test(NAME app.dialogue_memory COMMAND dfy_dialogue_memory_tests "${CMAKE_CURRENT_SOURCE_DIR}/memory_recall/dialogue.jsonl"
  "${CMAKE_CURRENT_BINARY_DIR}/dialogue-memory/$<CONFIG>")
set_tests_properties(app.dialogue_memory PROPERTIES TIMEOUT 40)
add_test(NAME app.memory_themes COMMAND dfy_dialogue_memory_tests "${CMAKE_CURRENT_SOURCE_DIR}/memory_recall/memory_themes.jsonl"
  "${CMAKE_CURRENT_BINARY_DIR}/memory-themes/$<CONFIG>")
set_tests_properties(app.memory_themes PROPERTIES TIMEOUT 40)
add_test(NAME app.memory_reflection COMMAND dfy_dialogue_memory_tests "${CMAKE_CURRENT_SOURCE_DIR}/memory_recall/reflection.jsonl"
  "${CMAKE_CURRENT_BINARY_DIR}/memory-reflection/$<CONFIG>")
set_tests_properties(app.memory_reflection PROPERTIES TIMEOUT 40)
add_test(NAME app.experience_reflection COMMAND dfy_dialogue_memory_tests "${CMAKE_CURRENT_SOURCE_DIR}/memory_recall/experience.jsonl"
  "${CMAKE_CURRENT_BINARY_DIR}/experience-reflection/$<CONFIG>")
set_tests_properties(app.experience_reflection PROPERTIES TIMEOUT 40)
