add_executable(lsw_host_provision_downloader_test downloader_test.cpp)
target_link_libraries(lsw_host_provision_downloader_test
    PRIVATE
        lsw_host_provision
        LSW::CompileOptions
        Qt6::Network
)
target_compile_definitions(lsw_host_provision_downloader_test PRIVATE
    QT_NO_KEYWORDS
)
add_test(NAME lsw_host_provision_downloader_test COMMAND lsw_host_provision_downloader_test)

add_executable(lsw_host_provision_microsoft_client_test microsoft_client_test.cpp)
target_link_libraries(lsw_host_provision_microsoft_client_test
    PRIVATE
        lsw_host_provision
        LSW::CompileOptions
        Qt6::Network
)
target_compile_definitions(lsw_host_provision_microsoft_client_test PRIVATE
    QT_NO_KEYWORDS
)
add_test(NAME lsw_host_provision_microsoft_client_test
         COMMAND lsw_host_provision_microsoft_client_test)

add_executable(lsw_host_provision_microsoft_client_record microsoft_client_record.cpp)
target_link_libraries(lsw_host_provision_microsoft_client_record
    PRIVATE
        lsw_host_provision
        LSW::CompileOptions
        Qt6::Network
)
target_compile_definitions(lsw_host_provision_microsoft_client_record PRIVATE
    QT_NO_KEYWORDS
)

add_executable(lsw_host_media_language_test media_language_test.cpp)
target_link_libraries(lsw_host_media_language_test PRIVATE lsw_host_provision LSW::CompileOptions)
target_compile_definitions(lsw_host_media_language_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_media_language_test COMMAND lsw_host_media_language_test)

add_executable(lsw_host_no_prompt_media_test no_prompt_media_test.cpp)
target_link_libraries(lsw_host_no_prompt_media_test PRIVATE lsw_host_provision LSW::CompileOptions)
target_compile_definitions(lsw_host_no_prompt_media_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_no_prompt_media_test COMMAND lsw_host_no_prompt_media_test)

add_executable(lsw_host_provision_autounattend_test autounattend_test.cpp)
target_link_libraries(lsw_host_provision_autounattend_test
    PRIVATE
        lsw_host_provision
        LSW::CompileOptions
        Qt6::Xml
)
target_compile_definitions(lsw_host_provision_autounattend_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_provision_autounattend_test
         COMMAND lsw_host_provision_autounattend_test)

add_executable(lsw_host_provision_debloat_plan_test debloat_plan_test.cpp)
target_link_libraries(lsw_host_provision_debloat_plan_test
    PRIVATE
        lsw_host_provision
        LSW::CompileOptions
)
target_compile_definitions(lsw_host_provision_debloat_plan_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_provision_debloat_plan_test
         COMMAND lsw_host_provision_debloat_plan_test)

add_executable(lsw_host_provision_install_image_test install_image_test.cpp)
target_link_libraries(lsw_host_provision_install_image_test
    PRIVATE
        lsw_host_provision
        LSW::CompileOptions
)
target_compile_definitions(lsw_host_provision_install_image_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_provision_install_image_test
         COMMAND lsw_host_provision_install_image_test)
set_tests_properties(lsw_host_provision_install_image_test PROPERTIES TIMEOUT 120)

add_executable(lsw_host_provision_debloat_wim_test debloat_wim_test.cpp)
target_link_libraries(lsw_host_provision_debloat_wim_test
    PRIVATE
        lsw_host_provision
        LSW::CompileOptions
)
target_compile_definitions(lsw_host_provision_debloat_wim_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_provision_debloat_wim_test
         COMMAND lsw_host_provision_debloat_wim_test)
set_tests_properties(lsw_host_provision_debloat_wim_test PROPERTIES TIMEOUT 3600)

add_executable(lsw_host_link_test link_test.cpp)
target_link_libraries(lsw_host_link_test
    PRIVATE
        lsw_host_core
        LSW::CompileOptions
        nlohmann_json::nlohmann_json
)
target_compile_definitions(lsw_host_link_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_link_test COMMAND lsw_host_link_test)

add_executable(lsw_host_domain_xml_test domain_xml_test.cpp)
target_link_libraries(lsw_host_domain_xml_test
    PRIVATE
        lsw_host_core
        LSW::CompileOptions
        Qt6::Xml
)
target_compile_definitions(lsw_host_domain_xml_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_domain_xml_test COMMAND lsw_host_domain_xml_test)

add_executable(lsw_host_adapter_names_test adapter_names_test.cpp)
target_link_libraries(lsw_host_adapter_names_test
    PRIVATE
        lsw_host_provision
        LSW::CompileOptions
)
target_compile_definitions(lsw_host_adapter_names_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_adapter_names_test COMMAND lsw_host_adapter_names_test)

add_executable(lsw_host_driver_catalog_test driver_catalog_test.cpp)
target_link_libraries(lsw_host_driver_catalog_test
    PRIVATE
        lsw_host_provision
        LSW::CompileOptions
)
target_compile_definitions(lsw_host_driver_catalog_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_driver_catalog_test COMMAND lsw_host_driver_catalog_test)

add_executable(lsw_host_gpus_test host_gpus_test.cpp)
target_link_libraries(lsw_host_gpus_test
    PRIVATE
        lsw_host_core
        LSW::CompileOptions
)
target_compile_definitions(lsw_host_gpus_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_gpus_test COMMAND lsw_host_gpus_test)

add_executable(lsw_host_display_modes_test display_modes_test.cpp)
target_link_libraries(lsw_host_display_modes_test
    PRIVATE
        lsw_host_core
        LSW::CompileOptions
)
target_compile_definitions(lsw_host_display_modes_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_display_modes_test COMMAND lsw_host_display_modes_test)

add_executable(lsw_host_one_to_one_desktop_test one_to_one_desktop_test.cpp)
target_link_libraries(lsw_host_one_to_one_desktop_test
    PRIVATE
        lsw_host_core
        LSW::CompileOptions
)
target_compile_definitions(lsw_host_one_to_one_desktop_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_one_to_one_desktop_test COMMAND lsw_host_one_to_one_desktop_test)
set_tests_properties(lsw_host_one_to_one_desktop_test PROPERTIES TIMEOUT 30)

add_executable(lsw_host_vm_priority_test vm_priority_test.cpp)
target_link_libraries(lsw_host_vm_priority_test PRIVATE lsw_host_manager LSW::CompileOptions)
target_compile_definitions(lsw_host_vm_priority_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_vm_priority_test COMMAND lsw_host_vm_priority_test)
set_tests_properties(lsw_host_vm_priority_test PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)

add_executable(lsw_host_display_refresh_test display_refresh_test.cpp)
target_link_libraries(lsw_host_display_refresh_test
    PRIVATE
        lsw_host_core
        LSW::CompileOptions
)
target_compile_definitions(lsw_host_display_refresh_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_display_refresh_test COMMAND lsw_host_display_refresh_test)

add_executable(lsw_host_domain_description_test domain_description_test.cpp)
target_link_libraries(lsw_host_domain_description_test
    PRIVATE
        lsw_host_core
        LSW::CompileOptions
)
target_compile_definitions(lsw_host_domain_description_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_domain_description_test COMMAND lsw_host_domain_description_test)

add_executable(lsw_host_disk_grow_test disk_grow_test.cpp)
target_link_libraries(lsw_host_disk_grow_test PRIVATE lsw_host_core LSW::CompileOptions)
target_compile_definitions(lsw_host_disk_grow_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_disk_grow_test COMMAND lsw_host_disk_grow_test)

add_executable(lsw_host_guest_sessions_test guest_sessions_test.cpp)
target_link_libraries(lsw_host_guest_sessions_test
    PRIVATE lsw_host_core LSW::CompileOptions nlohmann_json::nlohmann_json)
target_compile_definitions(lsw_host_guest_sessions_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_guest_sessions_test COMMAND lsw_host_guest_sessions_test)

add_executable(lsw_host_guest_gpu_status_test guest_gpu_status_test.cpp)
target_link_libraries(lsw_host_guest_gpu_status_test
    PRIVATE lsw_host_core LSW::CompileOptions nlohmann_json::nlohmann_json)
target_compile_definitions(lsw_host_guest_gpu_status_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_guest_gpu_status_test COMMAND lsw_host_guest_gpu_status_test)

add_executable(lsw_host_guest_swap_test guest_swap_test.cpp)
target_link_libraries(lsw_host_guest_swap_test
    PRIVATE lsw_host_manager LSW::CompileOptions)
target_compile_definitions(lsw_host_guest_swap_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_guest_swap_test COMMAND lsw_host_guest_swap_test)

add_executable(lsw_host_guest_app_launcher_test guest_app_launcher_test.cpp)
target_link_libraries(lsw_host_guest_app_launcher_test
    PRIVATE lsw_host_core LSW::CompileOptions nlohmann_json::nlohmann_json)
target_compile_definitions(lsw_host_guest_app_launcher_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_guest_app_launcher_test COMMAND lsw_host_guest_app_launcher_test)
set_tests_properties(lsw_host_guest_app_launcher_test PROPERTIES TIMEOUT 30)

add_executable(lsw_host_guest_file_transfer_test
    guest_file_transfer_test.cpp
    ../../agent/src/apps/upload_store.cpp
    ../../agent/src/util/base64.cpp)
target_include_directories(lsw_host_guest_file_transfer_test PRIVATE ../../agent/include)
target_link_libraries(lsw_host_guest_file_transfer_test
    PRIVATE lsw_host_core LSW::CompileOptions nlohmann_json::nlohmann_json)
target_compile_definitions(lsw_host_guest_file_transfer_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_guest_file_transfer_test COMMAND lsw_host_guest_file_transfer_test)
set_tests_properties(lsw_host_guest_file_transfer_test PROPERTIES TIMEOUT 60)

if(TARGET rwin_link)
    add_executable(lsw_host_desktop_preview_test desktop_preview_test.cpp)
    target_link_libraries(lsw_host_desktop_preview_test
        PRIVATE lsw_host_manager rwin::link LSW::CompileOptions nlohmann_json::nlohmann_json)
    target_compile_definitions(lsw_host_desktop_preview_test PRIVATE QT_NO_KEYWORDS)
    add_test(NAME lsw_host_desktop_preview_test COMMAND lsw_host_desktop_preview_test)
    set_tests_properties(lsw_host_desktop_preview_test PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)
endif()

add_executable(lsw_host_store_app_dialog_test store_app_dialog_test.cpp)
target_link_libraries(lsw_host_store_app_dialog_test
    PRIVATE lsw_host_manager LSW::CompileOptions nlohmann_json::nlohmann_json)
target_compile_definitions(lsw_host_store_app_dialog_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_store_app_dialog_test COMMAND lsw_host_store_app_dialog_test)
set_tests_properties(lsw_host_store_app_dialog_test PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)

add_executable(lsw_host_notice_board_test notice_board_test.cpp)
target_link_libraries(lsw_host_notice_board_test PRIVATE lsw_host_manager LSW::CompileOptions)
target_compile_definitions(lsw_host_notice_board_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_notice_board_test COMMAND lsw_host_notice_board_test)
set_tests_properties(lsw_host_notice_board_test PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)

add_executable(lsw_host_manager_exit_test manager_exit_test.cpp)
target_link_libraries(lsw_host_manager_exit_test PRIVATE lsw_host_manager LSW::CompileOptions)
target_compile_definitions(lsw_host_manager_exit_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_manager_exit_test COMMAND lsw_host_manager_exit_test)
set_tests_properties(lsw_host_manager_exit_test PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)

add_executable(lsw_host_guest_stop_test guest_stop_test.cpp)
target_link_libraries(lsw_host_guest_stop_test PRIVATE lsw_host_manager LSW::CompileOptions)
target_compile_definitions(lsw_host_guest_stop_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_guest_stop_test COMMAND lsw_host_guest_stop_test)
set_tests_properties(lsw_host_guest_stop_test PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)

add_executable(lsw_host_network_settings_test network_settings_test.cpp)
target_link_libraries(lsw_host_network_settings_test PRIVATE lsw_host_manager LSW::CompileOptions)
target_compile_definitions(lsw_host_network_settings_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_network_settings_test COMMAND lsw_host_network_settings_test)
set_tests_properties(lsw_host_network_settings_test PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)

add_executable(lsw_host_network_page_test network_page_test.cpp)
target_link_libraries(lsw_host_network_page_test PRIVATE lsw_host_manager LSW::CompileOptions)
target_compile_definitions(lsw_host_network_page_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_network_page_test COMMAND lsw_host_network_page_test)
set_tests_properties(lsw_host_network_page_test PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)

add_executable(lsw_host_nav_rail_test nav_rail_test.cpp)
target_link_libraries(lsw_host_nav_rail_test PRIVATE lsw_host_manager LSW::CompileOptions)
target_compile_definitions(lsw_host_nav_rail_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_nav_rail_test COMMAND lsw_host_nav_rail_test)
set_tests_properties(lsw_host_nav_rail_test PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)

add_executable(lsw_host_usb_devices_test host_usb_devices_test.cpp)
target_link_libraries(lsw_host_usb_devices_test
    PRIVATE
        lsw_host_core
        LSW::CompileOptions
)
target_compile_definitions(lsw_host_usb_devices_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_usb_devices_test COMMAND lsw_host_usb_devices_test)

add_executable(lsw_host_guest_document_path_test guest_document_path_test.cpp)
target_link_libraries(lsw_host_guest_document_path_test
    PRIVATE
        lsw_host_core
        LSW::CompileOptions
)
target_compile_definitions(lsw_host_guest_document_path_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_guest_document_path_test COMMAND lsw_host_guest_document_path_test)

add_executable(lsw_host_mime_defaults_test mime_defaults_test.cpp)
target_link_libraries(lsw_host_mime_defaults_test
    PRIVATE
        lsw_host_core
        LSW::CompileOptions
)
target_compile_definitions(lsw_host_mime_defaults_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_mime_defaults_test COMMAND lsw_host_mime_defaults_test)

add_executable(lsw_host_guest_bundle_test guest_bundle_test.cpp)
target_link_libraries(lsw_host_guest_bundle_test PRIVATE lsw_host_core LSW::CompileOptions)
target_compile_definitions(lsw_host_guest_bundle_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_guest_bundle_test COMMAND lsw_host_guest_bundle_test)
set_tests_properties(lsw_host_guest_bundle_test PROPERTIES TIMEOUT 60)

add_executable(lsw_host_update_verdict_test update_verdict_test.cpp)
target_link_libraries(lsw_host_update_verdict_test
    PRIVATE lsw_host_core LSW::CompileOptions nlohmann_json::nlohmann_json)
target_compile_definitions(lsw_host_update_verdict_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_update_verdict_test COMMAND lsw_host_update_verdict_test)

add_executable(lsw_host_update_batch_test update_batch_test.cpp)
target_link_libraries(lsw_host_update_batch_test PRIVATE lsw_host_core LSW::CompileOptions)
target_compile_definitions(lsw_host_update_batch_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_update_batch_test COMMAND lsw_host_update_batch_test)

add_executable(lsw_host_payload_iso_test payload_iso_test.cpp)
target_link_libraries(lsw_host_payload_iso_test PRIVATE lsw_host_provision LSW::CompileOptions)
target_compile_definitions(lsw_host_payload_iso_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_payload_iso_test COMMAND lsw_host_payload_iso_test)

add_executable(lsw_host_guest_upkeep_test guest_upkeep_test.cpp)
target_link_libraries(lsw_host_guest_upkeep_test
    PRIVATE lsw_host_core LSW::CompileOptions nlohmann_json::nlohmann_json)
target_compile_definitions(lsw_host_guest_upkeep_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_guest_upkeep_test COMMAND lsw_host_guest_upkeep_test)
set_tests_properties(lsw_host_guest_upkeep_test PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)

add_executable(lsw_host_update_dialog_test update_dialog_test.cpp)
target_link_libraries(lsw_host_update_dialog_test PRIVATE lsw_host_manager LSW::CompileOptions)
target_compile_definitions(lsw_host_update_dialog_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_update_dialog_test COMMAND lsw_host_update_dialog_test)
set_tests_properties(lsw_host_update_dialog_test PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)

add_executable(lsw_host_logging_test logging_test.cpp)
target_link_libraries(lsw_host_logging_test PRIVATE lsw_host_core LSW::CompileOptions)
target_compile_definitions(lsw_host_logging_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_logging_test COMMAND lsw_host_logging_test)
set_tests_properties(lsw_host_logging_test PROPERTIES TIMEOUT 60)

add_executable(lsw_host_log_page_test log_page_test.cpp)
target_link_libraries(lsw_host_log_page_test PRIVATE lsw_host_manager LSW::CompileOptions)
target_compile_definitions(lsw_host_log_page_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_log_page_test COMMAND lsw_host_log_page_test)
set_tests_properties(lsw_host_log_page_test PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)

add_executable(lsw_host_agent_files_test agent_files_test.cpp)
target_link_libraries(lsw_host_agent_files_test PRIVATE lsw_host_core LSW::CompileOptions)
target_compile_definitions(lsw_host_agent_files_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_agent_files_test COMMAND lsw_host_agent_files_test)
set_tests_properties(lsw_host_agent_files_test PROPERTIES TIMEOUT 60)

add_executable(lsw_host_log_collector_test log_collector_test.cpp)
target_link_libraries(lsw_host_log_collector_test PRIVATE lsw_host_core LSW::CompileOptions ZLIB::ZLIB)
target_compile_definitions(lsw_host_log_collector_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_log_collector_test COMMAND lsw_host_log_collector_test)
set_tests_properties(lsw_host_log_collector_test PROPERTIES TIMEOUT 120)

add_executable(lsw_host_log_cleaner_test log_cleaner_test.cpp)
target_link_libraries(lsw_host_log_cleaner_test PRIVATE lsw_host_core LSW::CompileOptions)
target_compile_definitions(lsw_host_log_cleaner_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_log_cleaner_test COMMAND lsw_host_log_cleaner_test)
set_tests_properties(lsw_host_log_cleaner_test PROPERTIES TIMEOUT 120)

add_executable(lsw_host_av_state_dump_test av_state_dump_test.cpp)
target_link_libraries(lsw_host_av_state_dump_test
    PRIVATE
        lsw_host_core
        LSW::CompileOptions
)
target_compile_definitions(lsw_host_av_state_dump_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_av_state_dump_test COMMAND lsw_host_av_state_dump_test)

add_executable(lsw_host_host_window_status_test host_window_status_test.cpp)
target_link_libraries(lsw_host_host_window_status_test
    PRIVATE
        lsw_host_core
        LSW::CompileOptions
)
target_compile_definitions(lsw_host_host_window_status_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_host_window_status_test COMMAND lsw_host_host_window_status_test)

add_executable(lsw_host_qemu_process_test qemu_process_test.cpp)
target_link_libraries(lsw_host_qemu_process_test
    PRIVATE
        lsw_host_core
        LSW::CompileOptions
)
target_compile_definitions(lsw_host_qemu_process_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_qemu_process_test COMMAND lsw_host_qemu_process_test)

add_executable(lsw_host_host_window_alerts_test host_window_alerts_test.cpp)
target_link_libraries(lsw_host_host_window_alerts_test
    PRIVATE
        lsw_host_core
        LSW::CompileOptions
)
target_compile_definitions(lsw_host_host_window_alerts_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_host_window_alerts_test COMMAND lsw_host_host_window_alerts_test)

add_executable(lsw_host_table_header_test table_header_test.cpp)
target_link_libraries(lsw_host_table_header_test PRIVATE lsw_host_core LSW::CompileOptions)
target_compile_definitions(lsw_host_table_header_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_table_header_test COMMAND lsw_host_table_header_test)
set_tests_properties(lsw_host_table_header_test PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)

add_executable(lsw_host_vram_reserve_test vram_reserve_test.cpp)
target_link_libraries(lsw_host_vram_reserve_test
    PRIVATE
        lsw_host_core
        LSW::CompileOptions
)
target_compile_definitions(lsw_host_vram_reserve_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_vram_reserve_test COMMAND lsw_host_vram_reserve_test)

add_executable(lsw_host_balloon_policy_test balloon_policy_test.cpp)
target_link_libraries(lsw_host_balloon_policy_test PRIVATE lsw_host_manager LSW::CompileOptions)
target_compile_definitions(lsw_host_balloon_policy_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_balloon_policy_test COMMAND lsw_host_balloon_policy_test)

add_executable(lsw_host_info_tip_test info_tip_test.cpp)
target_link_libraries(lsw_host_info_tip_test PRIVATE lsw_host_core LSW::CompileOptions)
add_test(NAME lsw_host_info_tip_test COMMAND lsw_host_info_tip_test)
set_tests_properties(lsw_host_info_tip_test PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)

add_executable(lsw_host_agent_heartbeat_test agent_heartbeat_test.cpp)
target_link_libraries(lsw_host_agent_heartbeat_test PRIVATE lsw_host_core LSW::CompileOptions)
target_compile_definitions(lsw_host_agent_heartbeat_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_agent_heartbeat_test COMMAND lsw_host_agent_heartbeat_test)
set_tests_properties(lsw_host_agent_heartbeat_test PROPERTIES TIMEOUT 90)

add_executable(lsw_host_app_config_store_test app_config_store_test.cpp)
target_link_libraries(lsw_host_app_config_store_test PRIVATE lsw_host_core LSW::CompileOptions)
target_compile_definitions(lsw_host_app_config_store_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_app_config_store_test COMMAND lsw_host_app_config_store_test)
set_tests_properties(lsw_host_app_config_store_test PROPERTIES TIMEOUT 30)

add_executable(lsw_host_removed_apps_popup_test removed_apps_popup_test.cpp)
target_link_libraries(lsw_host_removed_apps_popup_test PRIVATE lsw_host_manager LSW::CompileOptions)
target_compile_definitions(lsw_host_removed_apps_popup_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_removed_apps_popup_test COMMAND lsw_host_removed_apps_popup_test)
set_tests_properties(lsw_host_removed_apps_popup_test PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 30)

add_executable(lsw_host_release_check_test release_check_test.cpp)
target_link_libraries(lsw_host_release_check_test
    PRIVATE lsw_host_core LSW::CompileOptions)
target_compile_definitions(lsw_host_release_check_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_release_check_test COMMAND lsw_host_release_check_test)
set_tests_properties(lsw_host_release_check_test PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)

add_executable(lsw_host_packages_service_test packages_service_test.cpp)
target_link_libraries(lsw_host_packages_service_test
    PRIVATE lsw_host_core LSW::CompileOptions nlohmann_json::nlohmann_json)
target_compile_definitions(lsw_host_packages_service_test PRIVATE QT_NO_KEYWORDS
    LSW_WINGET_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/winget-fixtures")
add_test(NAME lsw_host_packages_service_test COMMAND lsw_host_packages_service_test)
set_tests_properties(lsw_host_packages_service_test PROPERTIES TIMEOUT 60)

add_executable(lsw_host_pkg_frontends_test pkg_frontends_test.cpp ../src/app/cli_parser.cpp)
target_link_libraries(lsw_host_pkg_frontends_test
    PRIVATE lsw_host_cli lsw_host_manager LSW::CompileOptions nlohmann_json::nlohmann_json)
target_compile_definitions(lsw_host_pkg_frontends_test PRIVATE QT_NO_KEYWORDS
    LSW_WINGET_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/winget-fixtures")
add_test(NAME lsw_host_pkg_frontends_test COMMAND lsw_host_pkg_frontends_test)
set_tests_properties(lsw_host_pkg_frontends_test PROPERTIES TIMEOUT 120)

add_executable(lsw_host_automation_test automation_test.cpp)
target_link_libraries(lsw_host_automation_test
    PRIVATE lsw_host_cli lsw_host_manager LSW::CompileOptions nlohmann_json::nlohmann_json)
target_compile_definitions(lsw_host_automation_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_automation_test COMMAND lsw_host_automation_test)
set_tests_properties(lsw_host_automation_test PROPERTIES TIMEOUT 120)

add_executable(lsw_host_packages_page_test packages_page_test.cpp)
target_link_libraries(lsw_host_packages_page_test
    PRIVATE lsw_host_manager LSW::CompileOptions nlohmann_json::nlohmann_json)
target_compile_definitions(lsw_host_packages_page_test PRIVATE QT_NO_KEYWORDS
    LSW_WINGET_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/winget-fixtures")
add_test(NAME lsw_host_packages_page_test COMMAND lsw_host_packages_page_test)
set_tests_properties(lsw_host_packages_page_test PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)

add_executable(lsw_host_winget_catalog_test winget_catalog_test.cpp)
target_link_libraries(lsw_host_winget_catalog_test
    PRIVATE lsw_host_core LSW::CompileOptions nlohmann_json::nlohmann_json)
target_compile_definitions(lsw_host_winget_catalog_test PRIVATE QT_NO_KEYWORDS
    LSW_WINGET_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/winget-fixtures")
add_test(NAME lsw_host_winget_catalog_test COMMAND lsw_host_winget_catalog_test)

add_executable(lsw_host_guest_commands_test guest_commands_test.cpp)
target_link_libraries(lsw_host_guest_commands_test PRIVATE lsw_host_core LSW::CompileOptions)
target_compile_definitions(lsw_host_guest_commands_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_guest_commands_test COMMAND lsw_host_guest_commands_test)
set_tests_properties(lsw_host_guest_commands_test PROPERTIES TIMEOUT 60)

# Not a test: drives the Packages page against the real winget CDN (see its header).
add_executable(lsw_host_packages_live packages_live.cpp)
target_link_libraries(lsw_host_packages_live
    PRIVATE lsw_host_manager LSW::CompileOptions nlohmann_json::nlohmann_json)
target_compile_definitions(lsw_host_packages_live PRIVATE QT_NO_KEYWORDS)
set_tests_properties(lsw_host_winget_catalog_test PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 60)

add_executable(lsw_host_kvm_access_test kvm_access_test.cpp)
target_link_libraries(lsw_host_kvm_access_test
    PRIVATE
        lsw_host_core
        LSW::CompileOptions
)
target_compile_definitions(lsw_host_kvm_access_test PRIVATE QT_NO_KEYWORDS)
add_test(NAME lsw_host_kvm_access_test COMMAND lsw_host_kvm_access_test)
