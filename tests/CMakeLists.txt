set(BARELIEF_TEST_QPA_PLATFORM "offscreen" CACHE STRING "Qt platform plugin used by GUI tests")
# Canonical numeric integration, plus independent retained capture, transport,
# DSP and workspace oracles. The registrations below define current coverage;
# retired executor/schema/migration fixtures and old evidence do not cover it.

function(add_extended_test_labels test)
    get_property(labels TEST ${test} PROPERTY LABELS)
    list(REMOVE_ITEM labels quick)
    set_property(TEST ${test} PROPERTY LABELS ${labels} ${ARGN})
endfunction()

function(add_test_build_target profile)
    set(build_target barelief-${profile}-tests)
    add_custom_target(${build_target})
    if(TARGET portable_test_runtime)
        add_dependencies(${build_target} portable_test_runtime)
    endif()
    # These commands use only the interpreter and files from the source tree.
    set(script_tests esp32_sdk_preflight esp32_sdk_runner_tests linux_package_verification_tests application_product_sdk_boundary)
    get_property(registered_tests DIRECTORY PROPERTY TESTS)
    foreach(test IN LISTS registered_tests)
        get_property(labels TEST ${test} PROPERTY LABELS)
        if(profile IN_LIST labels)
            get_property(target TEST ${test} PROPERTY BARELIEF_TEST_TARGET)
            if(NOT target)
                set(target ${test})
            endif()
            if(TARGET ${target})
                add_dependencies(${build_target} ${target})
            elseif(NOT test IN_LIST script_tests)
                message(FATAL_ERROR "Declare the build dependency for ${profile} test ${test}")
            endif()
        endif()
    endforeach()
endfunction()

include(ui/probes.cmake)

if(MSVC)
    add_compile_options(/UNDEBUG)
else()
    add_compile_options(-UNDEBUG)
endif()
include(support/foundation_registration.cmake)
if(BUILD_DSP_ONLY OR BUILD_PORTABLE_SDK)
    include(sdk_tests.cmake)
    deploy_compiler_runtime_directory(portable_test_runtime "$<TARGET_FILE_DIR:signal_contracts_tests>")
    include(support/allocation_overrides.cmake)
    add_test_build_target(unit)
    add_test_build_target(quick)
    return()
endif()
if(BUILD_BARELIEF_CORE OR BARELIEF_BUILD_CORE_FROM_SOURCE)
    include(portable_foundation.cmake)
endif()
if(NOT BUILD_BARELIEF_CORE)
    include(desktop_foundation.cmake)
    if(NOT TARGET dataflow_runtime_tests)
        add_foundation_test(dataflow_runtime_tests dataflow_runtime runtime/dataflow_runtime_tests.cpp)
        target_link_libraries(dataflow_runtime_tests PRIVATE graph_core desktop_numeric_defaults)
        add_extended_test_labels(dataflow_runtime_tests integration)
        set_tests_properties(dataflow_runtime_tests PROPERTIES TIMEOUT 600)
        add_foundation_test(rhythm_preset_integration_tests dataflow_runtime runtime/rhythm_preset_integration_tests.cpp)
        target_link_libraries(rhythm_preset_integration_tests PRIVATE desktop_numeric_defaults)
        add_extended_test_labels(rhythm_preset_integration_tests integration examples rhythm)
    endif()
endif()
if(TARGET dataflow_runtime_tests)
    target_include_directories(dataflow_runtime_tests PRIVATE
        ${CMAKE_SOURCE_DIR}/adapters/desktop/include)
endif()
if(BARELIEF_BUILD_SDK_FOR_QUALITY)
    include(dsp/mir_sdk_contracts.cmake)
endif()
include(dsp/mir_contracts.cmake)
if(BUILD_BARELIEF_CORE OR BARELIEF_BUILD_CORE_FROM_SOURCE)
    include(runtime/mir_contracts.cmake)
endif()
include(tooling/mir_contracts.cmake)
include(platform/mir_contracts.cmake)
include(dsp/oracles/mir_contracts.cmake)
if(NOT BUILD_BARELIEF_CORE)
    add_foundation_test(resampler_runtime_tests desktop_resampling runtime/resampler_runtime_tests.cpp)
    add_foundation_test(compact_spectrogram_pipeline_tests desktop_analysis runtime/compact_spectrogram_pipeline_tests.cpp)
    target_link_libraries(compact_spectrogram_pipeline_tests PRIVATE desktop_numeric_defaults graph_document_adapter dataflow_runtime desktop_resampling)
    set_tests_properties(compact_spectrogram_pipeline_tests PROPERTIES TIMEOUT 60 LABELS "numeric;integration")
    target_link_libraries(resampler_runtime_tests PRIVATE dataflow_runtime)
    foreach(test IN ITEMS rhythm_preset_integration_tests dataflow_runtime_tests)
        target_link_libraries(${test} PRIVATE desktop_resampling)
        target_compile_definitions(${test} PRIVATE BARELIEF_TEST_DESKTOP_SPEEX=1)
    endforeach()
    set_tests_properties(resampler_runtime_tests PROPERTIES TIMEOUT 60)
endif()
if(TARGET embedded_support AND (BUILD_BARELIEF_CORE OR BARELIEF_BUILD_CORE_FROM_SOURCE))
    include(platform/embedded_sdk_tests.cmake)
endif()
if(BUILD_BARELIEF_CORE)
    get_property(core_tests DIRECTORY PROPERTY TESTS)
    if(core_tests)
        set_property(TEST ${core_tests} APPEND PROPERTY LABELS core)
    endif()
    include(support/allocation_overrides.cmake)
    add_test_build_target(unit)
    add_test_build_target(quick)
    return()
endif()
add_test(NAME rhythm_corpus_measurement_tests
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tooling/rhythm_corpus_measurement_tests.py)
add_test(NAME rhythm_policy_selection_tests
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tooling/rhythm_policy_selection_tests.py)
set_tests_properties(rhythm_policy_selection_tests PROPERTIES TIMEOUT 120 LABELS "research;rhythm;selection;component")
add_test(NAME rhythm_evaluation_tests
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/dsp/rhythm_evaluation_tests.py)
set_tests_properties(rhythm_corpus_measurement_tests rhythm_evaluation_tests
    PROPERTIES TIMEOUT 120 LABELS "research;corpus;measurement;evaluation")
if(TARGET rhythm_reference_runner)
add_test(NAME streaming_btrack_grid_cli_tests COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/platform/streaming_btrack_grid_cli_tests.py
    --runner $<TARGET_FILE:rhythm_reference_runner>
    --out ${CMAKE_CURRENT_BINARY_DIR}/streaming_btrack_grid_cli_evidence)
set_tests_properties(streaming_btrack_grid_cli_tests PROPERTIES TIMEOUT 60 BARELIEF_TEST_TARGET rhythm_reference_runner
    LABELS "numeric;integration;rhythm;resources")
add_test(NAME full_comparison_cli_tests COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/platform/rhythm_comparison_cli_tests.py
    --runner $<TARGET_FILE:rhythm_reference_runner>
    --out ${CMAKE_CURRENT_BINARY_DIR}/full_comparison_cli_evidence)
set_tests_properties(full_comparison_cli_tests PROPERTIES TIMEOUT 1800 RUN_SERIAL TRUE
    LABELS "research;comparison;integration;measurement")
add_test(NAME comparison_aubio_btrack_pair_cli_tests COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/platform/rhythm_comparison_cli_tests.py
    --runner $<TARGET_FILE:rhythm_reference_runner> --aubio-btrack-pair-only
    --out ${CMAKE_CURRENT_BINARY_DIR}/comparison_aubio_btrack_pair_evidence)
set_tests_properties(comparison_aubio_btrack_pair_cli_tests PROPERTIES TIMEOUT 180 RUN_SERIAL TRUE
    LABELS "research;comparison;integration;measurement")
add_test(NAME rhythm_process_resources_cli_tests COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/platform/rhythm_comparison_cli_tests.py
    --runner $<TARGET_FILE:rhythm_reference_runner> --process-resources-only
    --out ${CMAKE_CURRENT_BINARY_DIR}/rhythm_process_resources_evidence)
set_tests_properties(rhythm_process_resources_cli_tests PROPERTIES TIMEOUT 300 RUN_SERIAL TRUE
    LABELS "research;comparison;integration;resources")
add_test(NAME full_comparison_ready_task_cli_tests COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/platform/rhythm_comparison_cli_tests.py
    --runner $<TARGET_FILE:rhythm_reference_runner> --ready-pilot
    --out ${CMAKE_CURRENT_BINARY_DIR}/full_comparison_ready_task_evidence)
set_tests_properties(full_comparison_ready_task_cli_tests PROPERTIES TIMEOUT 600 RUN_SERIAL TRUE
    LABELS "core;research;comparison;integration;scheduler")
endif()
if(TARGET rhythm_graph_adapters)
    include(${CMAKE_CURRENT_SOURCE_DIR}/dsp/rhythm_originals_targets.cmake)
endif()
function(add_desktop_test_executable target library source)
    add_executable(${target} "${source}")
    target_link_libraries(${target} PRIVATE ${library})
endfunction()
function(add_desktop_check target library source)
    add_desktop_test_executable(${target} "${library}" "${source}")
    add_test(NAME ${target} COMMAND ${target})
    set_tests_properties(${target} PROPERTIES LABELS "numeric;quick" TIMEOUT 15)
endfunction()
function(add_desktop_test_mode target mode labels timeout)
    string(REGEX REPLACE "_tests$" "" suite ${target})
    string(REPLACE "-" "_" case ${mode})
    set(test ${suite}_${case})
    add_test(NAME ${test} COMMAND ${target} "--${mode}")
    set_tests_properties(${test} PROPERTIES
        BARELIEF_TEST_TARGET ${target} LABELS "${labels}" TIMEOUT ${timeout})
endfunction()
add_desktop_check(numeric_example_graph_tests audio_pipeline runtime/numeric_example_graph_tests.cpp)
target_link_libraries(numeric_example_graph_tests PRIVATE desktop_numeric_defaults)
set_tests_properties(numeric_example_graph_tests PROPERTIES LABELS "numeric;integration;examples" TIMEOUT 120 RUN_SERIAL TRUE)
add_desktop_check(numeric_project_document_tests graph_document_adapter runtime/numeric_project_document_tests.cpp)
add_desktop_check(numeric_source_format_tests desktop_source_formats runtime/numeric_source_format_tests.cpp)
target_link_libraries(numeric_source_format_tests PRIVATE graph_document_adapter desktop_numeric_defaults)
add_desktop_check(music_profile_tests desktop_analysis runtime/music_profile_tests.cpp)
target_link_libraries(music_profile_tests PRIVATE dsp_kernels)
add_desktop_check(rhythm_pattern_data_tests desktop_analysis dsp/rhythm_pattern_data_tests.cpp)
add_desktop_test_executable(music_scan_tests desktop_analysis runtime/music_scan_tests.cpp)
target_link_libraries(music_scan_tests PRIVATE dsp_kernels)
add_test(NAME music_scan_tests COMMAND music_scan_tests --analysis)
add_test(NAME music_scan_file_enumeration_tests COMMAND music_scan_tests --file-enumeration)
set_tests_properties(music_scan_tests music_scan_file_enumeration_tests PROPERTIES
    BARELIEF_TEST_TARGET music_scan_tests LABELS "numeric;quick" TIMEOUT 15 RUN_SERIAL TRUE)
add_desktop_check(music_archive_tests desktop_analysis runtime/music_archive_tests.cpp)
set_tests_properties(music_archive_tests PROPERTIES TIMEOUT 60)
add_desktop_check(rhythm_replay_tests rhythm_replay_support runtime/rhythm_replay_tests.cpp)
set_target_properties(rhythm_replay_tests PROPERTIES AUTOMOC OFF)
set_tests_properties(rhythm_replay_tests PROPERTIES TIMEOUT 60 LABELS "numeric;integration;long")
add_test(NAME rhythm_replay_tempo_tests COMMAND rhythm_replay_tests --tempo-evidence)
add_test(NAME rhythm_replay_contextual_accent_tests COMMAND rhythm_replay_tests --contextual-accent)
add_test(NAME rhythm_replay_note_onsets_tests COMMAND rhythm_replay_tests --note-onsets)
set_tests_properties(rhythm_replay_note_onsets_tests PROPERTIES TIMEOUT 60
    LABELS "numeric;integration;rhythm" BARELIEF_TEST_TARGET rhythm_replay_tests)
set_tests_properties(rhythm_replay_contextual_accent_tests PROPERTIES TIMEOUT 30 LABELS "numeric;integration;rhythm")
set_tests_properties(rhythm_replay_tempo_tests PROPERTIES TIMEOUT 60 LABELS "numeric;integration;long")
add_desktop_check(streaming_rhythm_evidence_tests rhythm_replay_support runtime/streaming_rhythm_evidence_tests.cpp)
target_link_libraries(streaming_rhythm_evidence_tests PRIVATE desktop_numeric_defaults dataflow_runtime dsp_graph_adapters desktop_resampling)
target_include_directories(streaming_rhythm_evidence_tests PRIVATE "${PROJECT_SOURCE_DIR}")
set_target_properties(streaming_rhythm_evidence_tests PROPERTIES AUTOMOC OFF)
set_tests_properties(streaming_rhythm_evidence_tests PROPERTIES TIMEOUT 60 LABELS "numeric;integration;rhythm;evidence")
add_desktop_check(streaming_rhythm_capacity_tests rhythm_replay_support runtime/streaming_rhythm_capacity_tests.cpp)
target_include_directories(streaming_rhythm_capacity_tests PRIVATE "${PROJECT_SOURCE_DIR}")
target_link_libraries(streaming_rhythm_capacity_tests PRIVATE dataflow_runtime desktop_numeric_defaults rhythm_process_resources)
set_target_properties(streaming_rhythm_capacity_tests PROPERTIES AUTOMOC OFF)
set_tests_properties(streaming_rhythm_capacity_tests PROPERTIES TIMEOUT 120 LABELS "numeric;integration;rhythm;capacity")
add_test(NAME streaming_rhythm_capacity_cli_tests COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/platform/streaming_rhythm_capacity_tests.py
    --runner $<TARGET_FILE:rhythm_replay> --out ${CMAKE_CURRENT_BINARY_DIR}/streaming_rhythm_capacity_evidence)
set_tests_properties(streaming_rhythm_capacity_cli_tests PROPERTIES TIMEOUT 180 BARELIEF_TEST_TARGET rhythm_replay
    RUN_SERIAL TRUE LABELS "numeric;integration;rhythm;capacity;process_resources")
add_test(NAME streaming_rhythm_policy_cli_tests COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/platform/streaming_rhythm_policy_tests.py
    --runner $<TARGET_FILE:rhythm_replay> --out ${CMAKE_CURRENT_BINARY_DIR}/streaming_rhythm_policy_evidence)
set_tests_properties(streaming_rhythm_policy_cli_tests PROPERTIES TIMEOUT 180 BARELIEF_TEST_TARGET rhythm_replay
    RUN_SERIAL TRUE LABELS "numeric;integration;rhythm;selection;pcm")
add_test(NAME streaming_rhythm_pcm_tests COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/platform/streaming_rhythm_pcm_tests.py
    --runner $<TARGET_FILE:rhythm_replay> --out ${CMAKE_CURRENT_BINARY_DIR}/streaming_rhythm_pcm_evidence)
set_tests_properties(streaming_rhythm_pcm_tests PROPERTIES TIMEOUT 1200 BARELIEF_TEST_TARGET rhythm_replay
    LABELS "research;integration;rhythm;pcm;evidence")
set_tests_properties(music_profile_tests PROPERTIES TIMEOUT 60)
add_desktop_check(music_profile_control_tests desktop_numeric_remote protocol/music_profile_control_tests.cpp)
set_tests_properties(music_profile_control_tests PROPERTIES TIMEOUT 60)
add_test(NAME linux_package_verification_tests COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/platform/verify_linux_package_tests.py)
set_tests_properties(linux_package_verification_tests PROPERTIES LABELS "quick;component;packaging" TIMEOUT 15)
if(BUILD_GUI)
    get_filename_component(music_qt_platform_path "${Qt6_DIR}/../../../plugins/platforms" ABSOLUTE)
    add_desktop_check(compute_worker_settings_tests "desktop_gui_composition;desktop_numeric_routing;desktop_numeric_defaults;desktop_compute_workers" ui/compute_worker_settings_tests.cpp)
    set_tests_properties(compute_worker_settings_tests PROPERTIES TIMEOUT 60 LABELS "numeric;ui;integration;scheduler"
        ENVIRONMENT "QT_QPA_PLATFORM=${BARELIEF_TEST_QPA_PLATFORM};QT_QPA_PLATFORM_PLUGIN_PATH=${music_qt_platform_path};QT_QUICK_BACKEND=software;QT_FORCE_STDERR_LOGGING=1")
    add_desktop_check(music_analysis_dialog_tests desktop_gui_composition ui/music_analysis_dialog_tests.cpp)
    add_desktop_check(music_workflow_tests desktop_gui_composition ui/music_workflow_tests.cpp)
    deploy_desktop_runtime(music_workflow_tests QML)
    set_tests_properties(music_workflow_tests PROPERTIES TIMEOUT 60
        ENVIRONMENT "QT_QPA_PLATFORM=${BARELIEF_TEST_QPA_PLATFORM};QT_QPA_PLATFORM_PLUGIN_PATH=${music_qt_platform_path};QT_QUICK_BACKEND=software;QT_FORCE_STDERR_LOGGING=1")
    add_desktop_check(normalization_scheme_tests desktop_gui_composition ui/normalization_scheme_tests.cpp)
    set_tests_properties(normalization_scheme_tests PROPERTIES TIMEOUT 60
        ENVIRONMENT "QT_QPA_PLATFORM=${BARELIEF_TEST_QPA_PLATFORM};QT_QPA_PLATFORM_PLUGIN_PATH=${music_qt_platform_path};QT_QUICK_BACKEND=software;QT_FORCE_STDERR_LOGGING=1")
    add_executable(music_gui_tests ui/music_gui_tests.cpp)
    target_link_libraries(music_gui_tests PRIVATE desktop_gui_composition)
    add_test(NAME music_gui_tests COMMAND music_gui_tests
        --export "${CMAKE_SOURCE_DIR}/.agent-workspace/music/music-research-example.json"
        --image-dir "${CMAKE_SOURCE_DIR}/.agent-workspace/music/gui-render")
    target_link_libraries(music_gui_tests PRIVATE desktop_analysis)
    set_tests_properties(music_gui_tests PROPERTIES TIMEOUT 120
        ENVIRONMENT "QT_QPA_PLATFORM=${BARELIEF_TEST_QPA_PLATFORM};QT_QPA_PLATFORM_PLUGIN_PATH=${music_qt_platform_path};QT_QUICK_BACKEND=software;QT_FORCE_STDERR_LOGGING=1")
    add_test(NAME music_gui_native32000 COMMAND music_gui_tests --native32000)
    add_test(NAME music_scanner_gui COMMAND music_gui_tests --scanner-only)
    set_tests_properties(music_scanner_gui PROPERTIES TIMEOUT 30 LABELS "numeric;ui;integration"
        ENVIRONMENT "QT_QPA_PLATFORM=${BARELIEF_TEST_QPA_PLATFORM};QT_QPA_PLATFORM_PLUGIN_PATH=${music_qt_platform_path};QT_QUICK_BACKEND=software;QT_FORCE_STDERR_LOGGING=1")
    set_tests_properties(music_gui_native32000 PROPERTIES TIMEOUT 120
        ENVIRONMENT "QT_QPA_PLATFORM=${BARELIEF_TEST_QPA_PLATFORM};QT_QPA_PLATFORM_PLUGIN_PATH=${music_qt_platform_path};QT_QUICK_BACKEND=software;QT_FORCE_STDERR_LOGGING=1")
    set_tests_properties(music_analysis_dialog_tests PROPERTIES TIMEOUT 30
        ENVIRONMENT "QT_QPA_PLATFORM=${BARELIEF_TEST_QPA_PLATFORM};QT_QPA_PLATFORM_PLUGIN_PATH=${music_qt_platform_path};QT_QUICK_BACKEND=software;QT_FORCE_STDERR_LOGGING=1")
endif()
add_desktop_check(numeric_wled_output_policy_tests graph_core protocol/numeric_wled_output_policy_tests.cpp)
target_link_libraries(numeric_wled_output_policy_tests PRIVATE wled_protocol)
add_desktop_check(capture_buffer_tests audio_pipeline platform/capture_buffer_tests.cpp)
add_desktop_check(test_signal_tests audio_pipeline runtime/test_signal_tests.cpp)
target_link_libraries(test_signal_tests PRIVATE desktop_numeric_defaults desktop_numeric_routing)
add_desktop_test_executable(numeric_capture_tests audio_pipeline platform/numeric_capture_tests.cpp)
target_link_libraries(numeric_capture_tests PRIVATE desktop_numeric_defaults)
add_desktop_test_mode(numeric_capture_tests resource-admission "quick;integration;capture" 15)
add_desktop_test_mode(numeric_capture_tests continuity "quick;integration;capture" 15)
add_desktop_test_mode(numeric_capture_tests packet-cadence "integration;capture;performance" 15)
set_tests_properties(numeric_capture_packet_cadence PROPERTIES RUN_SERIAL TRUE)
add_desktop_check(numeric_history_provider_tests audio_pipeline runtime/numeric_history_provider_tests.cpp)
add_desktop_check(desktop_history_demand_tests audio_pipeline runtime/desktop_history_demand_tests.cpp)
target_link_libraries(desktop_history_demand_tests PRIVATE desktop_numeric_defaults desktop_numeric_remote dataflow_runtime)
# The full-depth History cycle and eight additional bounded scenarios share one process.
# A successful serial run used 14.71 s. Leave headroom around their individual liveness checks.
set_tests_properties(desktop_history_demand_tests PROPERTIES RUN_SERIAL TRUE TIMEOUT 24)
target_link_libraries(numeric_history_provider_tests PRIVATE desktop_numeric_defaults)
set_tests_properties(numeric_history_provider_tests PROPERTIES TIMEOUT 20 LABELS "numeric;integration")
add_desktop_check(numeric_runtime_startup_tests dataflow_runtime runtime/numeric_runtime_startup_tests.cpp)
target_link_libraries(numeric_runtime_startup_tests PRIVATE desktop_numeric_defaults wled_protocol)
add_desktop_check(device_poller_tests Threads::Threads platform/device_poller_tests.cpp)
add_desktop_test_executable(desktop_byte_transport_tests core protocol/desktop_byte_transport_tests.cpp)
add_desktop_test_mode(desktop_byte_transport_tests serial-device "quick;component;protocol;transport" 15)
add_desktop_test_mode(desktop_byte_transport_tests tcp-loopback "quick;integration;protocol;transport" 15)
deploy_desktop_runtime(desktop_byte_transport_tests)
add_desktop_check(display_refresh_rates_tests core ui/display_refresh_rates_tests.cpp)
add_desktop_check(desktop_packet_socket_tests core protocol/desktop_packet_socket_tests.cpp)
add_desktop_check(registry_discovery_tests aggregator-library protocol/registry_discovery_tests.cpp)
target_link_libraries(registry_discovery_tests PRIVATE desktop_numeric_remote)
add_desktop_check(aggregator_wire_tests core protocol/aggregator_wire_tests.cpp)
set_tests_properties(aggregator_wire_tests PROPERTIES LABELS "quick;unit;protocol")
deploy_desktop_runtime(aggregator_wire_tests)
add_desktop_check(capabilities_tests aggregator-library protocol/capabilities_tests.cpp)
add_desktop_check(performance_tests core runtime/performance_tests.cpp)
add_desktop_check(runtime_tests core runtime/runtime_tests.cpp)
add_desktop_test_executable(numeric_desktop_host_tests "desktop_numeric_routing;desktop_numeric_defaults" runtime/numeric_desktop_host_tests.cpp)
add_desktop_test_executable(qt_compute_workers_tests "desktop_numeric_routing;desktop_numeric_defaults" runtime/qt_compute_workers_tests.cpp)
add_test(NAME qt_compute_workers_tests COMMAND qt_compute_workers_tests)
set_tests_properties(qt_compute_workers_tests PROPERTIES TIMEOUT 90 LABELS "numeric;runtime;integration;scheduler")
add_desktop_check(qt_owned_ingress_tests "desktop_numeric_routing;desktop_numeric_defaults;desktop_compute_workers" runtime/qt_owned_ingress_tests.cpp)
set_tests_properties(qt_owned_ingress_tests PROPERTIES TIMEOUT 60 LABELS "numeric;runtime;integration;scheduler")
add_desktop_check(qt_sourcefix_tests "desktop_numeric_routing;desktop_numeric_defaults;desktop_compute_workers" runtime/qt_sourcefix_tests.cpp)
set_tests_properties(qt_sourcefix_tests PROPERTIES TIMEOUT 90 LABELS "numeric;runtime;integration;scheduler")
add_desktop_check(qt_cold_retirement_tests "desktop_compute_workers;Qt6::Core" runtime/qt_cold_retirement_tests.cpp)
set_tests_properties(qt_cold_retirement_tests PROPERTIES TIMEOUT 30 LABELS "numeric;runtime;integration;scheduler")
foreach(mode IN ITEMS async-delivery async-snapshot async-subscription wide-preview
        delivery-resources eviction-gap vector-history local-history)
    add_desktop_test_mode(numeric_desktop_host_tests ${mode} "numeric;runtime;integration" 30)
endforeach()
add_desktop_test_mode(numeric_desktop_host_tests preview-cadence "numeric;runtime;integration;performance" 30)
set_tests_properties(numeric_desktop_host_preview_cadence PROPERTIES RUN_SERIAL TRUE)
foreach(mode IN ITEMS remote-delivery remote-history)
    add_desktop_test_mode(numeric_desktop_host_tests ${mode} "numeric;protocol;transport;integration" 30)
endforeach()
add_desktop_check(numeric_preview_subscription_tests "desktop_numeric_routing;desktop_numeric_defaults" runtime/numeric_preview_subscription_tests.cpp)
add_desktop_check(numeric_preview_burst_tests desktop_numeric_routing runtime/numeric_preview_burst_tests.cpp)
add_desktop_check(gui_delivery_fairness_tests desktop_numeric_routing ui/gui_delivery_fairness_tests.cpp)
foreach(test IN ITEMS engine_transport_tests stream_transport_tests network_runtime_tests distributed_transport_tests desktop_serial_stream_tests)
    add_desktop_check(${test} desktop_numeric_routing protocol/${test}.cpp)
    target_link_libraries(${test} PRIVATE desktop_numeric_defaults)
    set_tests_properties(${test} PROPERTIES LABELS "numeric;transport;integration" TIMEOUT 20)
endforeach()
add_desktop_check(console_config_tests graph_document_adapter platform/console_config_tests.cpp)
target_link_libraries(console_config_tests PRIVATE desktop_numeric_defaults Qt6::Network)
add_dependencies(console_config_tests pipeline_cli)
add_test(NAME package_fixture_startup COMMAND pipeline_cli --synthetic
    --config "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/linux-package.json" --duration 1200)
set_tests_properties(package_fixture_startup PROPERTIES
    LABELS "numeric;integration;packaging;smoke" TIMEOUT 15 RUN_SERIAL TRUE)
include(ui/desktop_tests.cmake)
include(ui/mir_contracts.cmake)

include(dsp/gmf_fft_benchmark.cmake)
include(dsp/resampler_packet_benchmark.cmake)

# Explicit native artifact collection, never part of offscreen CTest or ALL.
# Run with an owned artifact directory and the native Qt platform plugin.
if(BUILD_GUI)
    add_executable(block_ui_native_probe EXCLUDE_FROM_ALL ui/block_ui_native_probe.cpp)
    target_link_libraries(block_ui_native_probe PRIVATE desktop_gui_composition)
    deploy_desktop_runtime(block_ui_native_probe)
endif()

# The quick label selects the existing fast gate. Integration can be quick.
foreach(test IN ITEMS resampler_runtime_tests music_profile_tests music_profile_control_tests)
    add_extended_test_labels(${test} integration long)
endforeach()
foreach(test IN ITEMS numeric_runtime_startup_tests desktop_history_demand_tests console_config_tests)
    add_extended_test_labels(${test} integration)
endforeach()
set_property(TEST desktop_packet_socket_tests registry_discovery_tests
    APPEND PROPERTY LABELS integration transport)
set_property(TEST runtime_tests music_archive_tests APPEND PROPERTY LABELS integration)
set_property(TEST performance_tests APPEND PROPERTY LABELS performance)
set_tests_properties(performance_tests PROPERTIES RUN_SERIAL TRUE)
set_tests_properties(numeric_presentation_tests PROPERTIES LABELS "quick;component" TIMEOUT 15)
add_desktop_check(plot_viewport_component_tests Qt6::Core ui/plot_viewport_component_tests.cpp)
target_include_directories(plot_viewport_component_tests PRIVATE ${CMAKE_SOURCE_DIR}/presentation/qt/include)
set_tests_properties(plot_viewport_component_tests PROPERTIES LABELS "quick;ui;component;plot" TIMEOUT 15)
set_property(TEST numeric_presentation_tests plot_viewport_component_tests APPEND PROPERTY LABELS unit presentation)
if(BUILD_GUI)
    foreach(test IN ITEMS music_analysis_dialog_tests normalization_scheme_tests)
        add_extended_test_labels(${test} ui integration)
    endforeach()
    set_property(TEST music_workflow_tests APPEND PROPERTY LABELS ui integration)
    set_property(TEST music_gui_tests music_gui_native32000 APPEND PROPERTY LABELS ui integration long)
    set_tests_properties(numeric_config_manager_tests PROPERTIES LABELS "quick;component" TIMEOUT 15)
    set_tests_properties(frame_schedule_tests qt_frame_pump_tests latest_preparation_tests
        PROPERTIES LABELS "quick;ui;primitive" TIMEOUT 15)
    # These geometry and axis checks use bounded values, without an app fixture
    # or renderer surface. The port check uses only an editor model and form.
    set_property(TEST surface_settings_helpers_tests APPEND PROPERTY LABELS ui geometry)
    set_property(TEST spectrogram_geometry_tests numeric_spectrogram_axis_tests
        APPEND PROPERTY LABELS ui geometry)
    set_property(TEST frame_schedule_tests surface_settings_helpers_tests spectrogram_geometry_tests
        numeric_spectrogram_axis_tests APPEND PROPERTY LABELS unit presentation)
    deploy_desktop_runtime(spectrogram_geometry_tests)
    set_tests_properties(fourier_port_visibility_tests
        PROPERTIES LABELS "quick;ui;node;component" TIMEOUT 30
        ENVIRONMENT "QT_QPA_PLATFORM=${BARELIEF_TEST_QPA_PLATFORM};QT_QPA_PLATFORM_PLUGIN_PATH=${qt_test_platform_path};QT_FORCE_STDERR_LOGGING=1")
    # Multiple full Qt/QML workspaces consumed each other's rendering/startup
    # budgets even with isolated project files. Serialize GUI processes while
    # preserving parallel portable/core checks and every existing deadline.
    get_property(gui_resource_tests DIRECTORY PROPERTY TESTS)
    foreach(gui_resource_test IN LISTS gui_resource_tests)
        get_test_property(${gui_resource_test} ENVIRONMENT gui_resource_environment)
        if(gui_resource_environment MATCHES "(^|;)QT_QPA_PLATFORM=")
            set_property(TEST ${gui_resource_test} APPEND PROPERTY RESOURCE_LOCK barelief_qt_gui)
        endif()
    endforeach()
else()
    deploy_desktop_runtime(plot_viewport_component_tests)
endif()

include(support/allocation_overrides.cmake)
include(support/private_bridge_fixtures.cmake)
include(platform/application_consumer/registration.cmake)
add_test_build_target(unit)
add_test_build_target(quick)
# This quick check is registered alongside the example it builds.
if(TARGET rhythm_operations_composition)
    add_dependencies(barelief-quick-tests rhythm_operations_composition)
endif()
