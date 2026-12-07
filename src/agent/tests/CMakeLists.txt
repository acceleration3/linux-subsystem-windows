add_executable(lsw_agent_logic_test
    agent_logic_test.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/util/base64.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/install/url_file_name.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/install/job_id_generator.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/util/wide_string.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/rpc/params.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/core/command_line.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/session/session_selector.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/session/session_routing.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/session/pipe_codec.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/session/pending_calls.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/system/scale_steps.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/system/display_request.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/system/host_link_plan.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/apps/start_menu_filter.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/apps/program_command.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/apps/launch_continuation.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/apps/window_announcements.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/win/discovered_window.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/win/task_window.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/win/pixel_rect.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/win/window_move.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/win/key_strokes.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/system/agent_features.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/system/screenshot_request.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/system/basic_display_plan.cpp
)

target_include_directories(lsw_agent_logic_test
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../include)

target_link_libraries(lsw_agent_logic_test PRIVATE
    LSW::CompileOptions
    LSW::LinkProto
    nlohmann_json::nlohmann_json)

add_test(NAME lsw_agent_logic_test COMMAND lsw_agent_logic_test)

add_executable(lsw_agent_upload_test
    upload_test.cpp
    ../src/apps/app_installer_window.cpp
    ../src/apps/upload_store.cpp
    ../src/apps/launch_command.cpp
    ../src/util/base64.cpp
    ../src/util/wide_string.cpp)
target_include_directories(lsw_agent_upload_test PRIVATE ../include)
target_link_libraries(lsw_agent_upload_test PRIVATE LSW::CompileOptions LSW::LinkProto)
add_test(NAME lsw_agent_upload_test COMMAND lsw_agent_upload_test)

add_executable(lsw_agent_pkg_test
    pkg_test.cpp
    ../src/pkg/winget_table.cpp
    ../src/pkg/winget_output.cpp
    ../src/pkg/winget_strings.cpp
    ../src/pkg/winget_strings_table.cpp
    ../src/pkg/winget_stream.cpp
    ../src/pkg/winget_exit.cpp
    ../src/pkg/winget_command.cpp
    ../src/pkg/winget_api.cpp
    ../src/pkg/package_job.cpp
    ../src/pkg/job_book.cpp
    ../src/pkg/self_guard.cpp
    ../src/pkg/byte_rate.cpp)
target_include_directories(lsw_agent_pkg_test PRIVATE ../include)
target_compile_definitions(lsw_agent_pkg_test PRIVATE
    LSW_PKG_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/pkg-fixtures")
target_link_libraries(lsw_agent_pkg_test PRIVATE
    LSW::CompileOptions
    nlohmann_json::nlohmann_json)
add_test(NAME lsw_agent_pkg_test COMMAND lsw_agent_pkg_test)

add_executable(lsw_agent_winget_mode_test
    winget_mode_test.cpp
    ../winget/src/request.cpp
    ../winget/src/records.cpp)
target_include_directories(lsw_agent_winget_mode_test PRIVATE ../winget/include)
target_link_libraries(lsw_agent_winget_mode_test PRIVATE
    LSW::CompileOptions
    nlohmann_json::nlohmann_json)
add_test(NAME lsw_agent_winget_mode_test COMMAND lsw_agent_winget_mode_test)
