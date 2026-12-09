add_executable(numeric_presentation_tests ui/numeric_presentation_tests.cpp)
target_include_directories(numeric_presentation_tests PRIVATE
    ${CMAKE_SOURCE_DIR}/application/include
    ${CMAKE_SOURCE_DIR}/presentation/qt/include)
target_link_libraries(numeric_presentation_tests PRIVATE BareliefApplication::Session)
set_target_properties(numeric_presentation_tests PROPERTIES AUTOMOC OFF CXX_STANDARD 20)
add_test(NAME numeric_presentation_tests COMMAND numeric_presentation_tests)
if(BUILD_GUI)
    find_package(Qt6 REQUIRED COMPONENTS Test)
    add_desktop_check(aggregator_tests aggregator-library protocol/aggregator_tests.cpp)
    target_link_libraries(aggregator_tests PRIVATE Qt6::Test)
    set_tests_properties(aggregator_tests PROPERTIES LABELS "quick;protocol;integration;transport")
    get_filename_component(qt_test_platform_path "${Qt6_DIR}/../../../plugins/platforms" ABSOLUTE)
    add_desktop_check(product_branding_tests desktop_gui_composition platform/product_branding_tests.cpp)
    deploy_desktop_runtime(product_branding_tests)
    set_tests_properties(product_branding_tests PROPERTIES LABELS "ui;integration" TIMEOUT 30
        ENVIRONMENT "QT_QPA_PLATFORM=${BARELIEF_TEST_QPA_PLATFORM};QT_QPA_PLATFORM_PLUGIN_PATH=${qt_test_platform_path};QT_FORCE_STDERR_LOGGING=1;QT_QUICK_BACKEND=software")
    add_desktop_check(numeric_application_tests desktop_gui_composition ui/numeric_application_tests.cpp)
    add_desktop_check(display_mode_application_tests desktop_gui_composition ui/display_mode_application_tests.cpp)
    set_tests_properties(display_mode_application_tests PROPERTIES LABELS "ui;integration" TIMEOUT 30
        ENVIRONMENT "QT_QPA_PLATFORM=${BARELIEF_TEST_QPA_PLATFORM};QT_QPA_PLATFORM_PLUGIN_PATH=${qt_test_platform_path};QT_FORCE_STDERR_LOGGING=1")
    add_executable(numeric_loopback_probe EXCLUDE_FROM_ALL platform/numeric_loopback_probe.cpp)
    target_link_libraries(numeric_loopback_probe PRIVATE desktop_gui_composition)
    # Explicit native scenario: requires a real OpenGL platform and evidence path.
    add_executable(numeric_native_axes_tests EXCLUDE_FROM_ALL ui/numeric_native_axes_tests.cpp)
    target_link_libraries(numeric_native_axes_tests PRIVATE desktop_gui_composition)
    add_desktop_check(fourier_port_visibility_tests desktop_gui_composition ui/fourier_port_visibility_tests.cpp)
    set_tests_properties(fourier_port_visibility_tests PROPERTIES LABELS "numeric;ui;integration" TIMEOUT 30
        ENVIRONMENT "QT_QPA_PLATFORM=${BARELIEF_TEST_QPA_PLATFORM};QT_QPA_PLATFORM_PLUGIN_PATH=${qt_test_platform_path};QT_FORCE_STDERR_LOGGING=1")
    add_desktop_check(numeric_graph_action_tests desktop_gui_composition ui/numeric_graph_action_tests.cpp)
    target_link_libraries(numeric_graph_action_tests PRIVATE Qt6::Test)
    # Opens every catalog view; measured completion is39s on the reference host.
    set_tests_properties(numeric_graph_action_tests PROPERTIES LABELS "numeric;ui;integration" TIMEOUT 60
        ENVIRONMENT "QT_QPA_PLATFORM=${BARELIEF_TEST_QPA_PLATFORM};QT_QPA_PLATFORM_PLUGIN_PATH=${qt_test_platform_path};QT_FORCE_STDERR_LOGGING=1")
    if(BARELIEF_RHYTHM_REFERENCE_GUI)
        add_desktop_check(full_comparison_gui_tests desktop_gui_composition ui/full_comparison_gui_tests.cpp)
        target_link_libraries(full_comparison_gui_tests PRIVATE Qt6::Test)
        set_tests_properties(full_comparison_gui_tests PROPERTIES
            LABELS "numeric;ui;integration;reference;comparison" TIMEOUT 240 RUN_SERIAL TRUE
            ENVIRONMENT "QT_QPA_PLATFORM=${BARELIEF_TEST_QPA_PLATFORM};QT_QPA_PLATFORM_PLUGIN_PATH=${qt_test_platform_path};QT_FORCE_STDERR_LOGGING=1;QT_QUICK_BACKEND=software")
        add_test(NAME full_comparison_cold_gui_tests COMMAND full_comparison_gui_tests --cold)
        add_test(NAME full_comparison_streaming_gui_tests COMMAND full_comparison_gui_tests --streaming)
        set_tests_properties(full_comparison_cold_gui_tests full_comparison_streaming_gui_tests PROPERTIES BARELIEF_TEST_TARGET full_comparison_gui_tests
            LABELS "numeric;ui;integration;reference;comparison" TIMEOUT 90 RUN_SERIAL TRUE
            ENVIRONMENT "QT_QPA_PLATFORM=${BARELIEF_TEST_QPA_PLATFORM};QT_QPA_PLATFORM_PLUGIN_PATH=${qt_test_platform_path};QT_FORCE_STDERR_LOGGING=1;QT_QUICK_BACKEND=software")
        add_desktop_check(rhythm_reference_gui_tests desktop_gui_composition ui/rhythm_reference_gui_tests.cpp)
        target_link_libraries(rhythm_reference_gui_tests PRIVATE Qt6::Test rhythm_graph_adapters)
        set_tests_properties(rhythm_reference_gui_tests PROPERTIES
            LABELS "numeric;ui;integration;reference" TIMEOUT 180 RUN_SERIAL TRUE
            ENVIRONMENT "QT_QPA_PLATFORM=${BARELIEF_TEST_QPA_PLATFORM};QT_QPA_PLATFORM_PLUGIN_PATH=${qt_test_platform_path};QT_FORCE_STDERR_LOGGING=1;QT_QUICK_BACKEND=software")
    endif()
    add_desktop_check(numeric_editor_gesture_tests desktop_gui_composition ui/numeric_editor_gesture_tests.cpp)
    target_link_libraries(numeric_editor_gesture_tests PRIVATE Qt6::Test)
    set_tests_properties(numeric_editor_gesture_tests PROPERTIES LABELS "numeric;ui;integration" TIMEOUT 40
        ENVIRONMENT "QT_QPA_PLATFORM=${BARELIEF_TEST_QPA_PLATFORM};QT_QPA_PLATFORM_PLUGIN_PATH=${qt_test_platform_path};QT_FORCE_STDERR_LOGGING=1")
    foreach(source IN ITEMS ui/numeric_desktop_workflow_tests
            ui/numeric_editor_action_tests ui/editor_navigation_tests ui/ui_tests
            ui/gui_presenter_tests ui/ui_architecture_tests ui/ui_persistence_tests)
        get_filename_component(test "${source}" NAME)
        add_desktop_check(${test} desktop_gui_composition ${source}.cpp)
        target_link_libraries(${test} PRIVATE Qt6::Test)
        set_tests_properties(${test} PROPERTIES LABELS "numeric;ui;integration" TIMEOUT 20
            ENVIRONMENT "QT_QPA_PLATFORM=${BARELIEF_TEST_QPA_PLATFORM};QT_QPA_PLATFORM_PLUGIN_PATH=${qt_test_platform_path};QT_FORCE_STDERR_LOGGING=1")
    endforeach()
    add_dependencies(gui_presenter_tests core_app)
    add_desktop_test_executable(numeric_shutdown_tests desktop_gui_composition platform/numeric_shutdown_tests.cpp)
    target_link_libraries(numeric_shutdown_tests PRIVATE Qt6::Test)
    foreach(mode IN ITEMS enabled disabled protected)
        # One child per test, with separate spawn, readiness and unwind deadlines.
        add_desktop_test_mode(numeric_shutdown_tests ${mode} "numeric;ui;integration" 25)
        set_tests_properties(numeric_shutdown_${mode} PROPERTIES RUN_SERIAL TRUE
            ENVIRONMENT "QT_QPA_PLATFORM=${BARELIEF_TEST_QPA_PLATFORM};QT_QPA_PLATFORM_PLUGIN_PATH=${qt_test_platform_path};QT_FORCE_STDERR_LOGGING=1")
    endforeach()
    add_test(NAME numeric_desktop_history_workflow COMMAND numeric_desktop_workflow_tests --history)
    set_tests_properties(numeric_desktop_history_workflow PROPERTIES LABELS "numeric;ui;integration;history" TIMEOUT 20
        ENVIRONMENT "QT_QPA_PLATFORM=${BARELIEF_TEST_QPA_PLATFORM};QT_QPA_PLATFORM_PLUGIN_PATH=${qt_test_platform_path};QT_FORCE_STDERR_LOGGING=1")
    foreach(test IN ITEMS gui_views_tests graph_settings_tests render_tests graph_panel_axes_tests qml_graph_tests)
        add_desktop_check(${test} desktop_gui_composition ui/${test}.cpp)
        target_link_libraries(${test} PRIVATE Qt6::Test)
        set_tests_properties(${test} PROPERTIES LABELS "numeric;ui;integration" TIMEOUT 60
            ENVIRONMENT "QT_QPA_PLATFORM=${BARELIEF_TEST_QPA_PLATFORM};QT_QPA_PLATFORM_PLUGIN_PATH=${qt_test_platform_path};QT_FORCE_STDERR_LOGGING=1")
    endforeach()
    add_desktop_test_executable(workspace_tests desktop_gui_composition ui/workspace_tests.cpp)
    target_link_libraries(workspace_tests PRIVATE Qt6::Test)
    add_test(NAME workspace_tests COMMAND workspace_tests --presets)
    add_test(NAME workspace_closed_layout_tests COMMAND workspace_tests --closed-layout)
    add_test(NAME workspace_startup_tabs COMMAND workspace_tests --startup-tabs)
    set_tests_properties(workspace_tests workspace_closed_layout_tests workspace_startup_tabs PROPERTIES
        BARELIEF_TEST_TARGET workspace_tests LABELS "numeric;ui;integration" TIMEOUT 60 RUN_SERIAL TRUE
        ENVIRONMENT "QT_QPA_PLATFORM=${BARELIEF_TEST_QPA_PLATFORM};QT_QPA_PLATFORM_PLUGIN_PATH=${qt_test_platform_path};QT_FORCE_STDERR_LOGGING=1")
    add_executable(qt_workspace_resize_tests ui/qt_workspace_resize_tests.cpp)
    target_link_libraries(qt_workspace_resize_tests PRIVATE desktop_gui_composition Qt6::Test)
    foreach(mode IN ITEMS selection narrow footer startup chrome windows docking chart)
        add_test(NAME qt_workspace_resize_${mode} COMMAND qt_workspace_resize_tests ${mode})
        set_tests_properties(qt_workspace_resize_${mode} PROPERTIES LABELS "numeric;ui;integration" TIMEOUT 60
            ENVIRONMENT "QT_QPA_PLATFORM=${BARELIEF_TEST_QPA_PLATFORM};QT_QPA_PLATFORM_PLUGIN_PATH=${qt_test_platform_path};QT_FORCE_STDERR_LOGGING=1")
    endforeach()
    add_desktop_check(numeric_presenter_incarnation_tests desktop_gui_composition ui/numeric_presenter_incarnation_tests.cpp)
    add_desktop_check(gui_autosave_tests desktop_gui_composition ui/gui_autosave_tests.cpp)
    add_test(NAME gui_autosave_conflict_tests COMMAND gui_autosave_tests --conflict)
    add_test(NAME gui_autosave_pending_preset_tests COMMAND gui_autosave_tests --pending-preset)
    set_tests_properties(gui_autosave_tests gui_autosave_conflict_tests gui_autosave_pending_preset_tests PROPERTIES LABELS "numeric;ui;integration" TIMEOUT 60
        ENVIRONMENT "QT_QPA_PLATFORM=${BARELIEF_TEST_QPA_PLATFORM};QT_QPA_PLATFORM_PLUGIN_PATH=${qt_test_platform_path};QT_FORCE_STDERR_LOGGING=1;QT_QUICK_BACKEND=software")
    add_test(NAME numeric_application_rejected COMMAND numeric_application_tests --rejected)
    add_test(NAME numeric_application_workspace_persistence COMMAND numeric_application_tests --workspace-persistence)
    set_tests_properties(numeric_application_workspace_persistence PROPERTIES LABELS "numeric;ui;integration" TIMEOUT 120 ENVIRONMENT "QT_QPA_PLATFORM=${BARELIEF_TEST_QPA_PLATFORM};QT_QPA_PLATFORM_PLUGIN_PATH=${qt_test_platform_path};QT_FORCE_STDERR_LOGGING=1;QT_QUICK_BACKEND=software")
    add_test(NAME numeric_application_temporal_fft COMMAND numeric_application_tests --temporal-fft)
    add_test(NAME numeric_application_selector_save COMMAND numeric_application_tests --selector-save)
    add_test(NAME numeric_application_matrix_bypass COMMAND numeric_application_tests --matrix-center-ring-bypass)
    set_tests_properties(numeric_application_matrix_bypass PROPERTIES LABELS "numeric;ui;integration" TIMEOUT 30
        ENVIRONMENT "QT_QPA_PLATFORM=${BARELIEF_TEST_QPA_PLATFORM};QT_QPA_PLATFORM_PLUGIN_PATH=${qt_test_platform_path};QT_FORCE_STDERR_LOGGING=1")
    # These build explicit offline fixtures, outside the single product entry.
    set_tests_properties(numeric_application_temporal_fft PROPERTIES LABELS "numeric;ui;integration;fixture" TIMEOUT 30
        ENVIRONMENT "QT_QPA_PLATFORM=${BARELIEF_TEST_QPA_PLATFORM};QT_QPA_PLATFORM_PLUGIN_PATH=${qt_test_platform_path};QT_FORCE_STDERR_LOGGING=1")
    set_tests_properties(numeric_application_selector_save PROPERTIES LABELS "numeric;ui;integration;fixture" TIMEOUT 15
        ENVIRONMENT "QT_QPA_PLATFORM=${BARELIEF_TEST_QPA_PLATFORM};QT_QPA_PLATFORM_PLUGIN_PATH=${qt_test_platform_path};QT_FORCE_STDERR_LOGGING=1")
    set_tests_properties(numeric_application_tests numeric_application_rejected numeric_presenter_incarnation_tests PROPERTIES LABELS "numeric;ui;integration" TIMEOUT 15
        ENVIRONMENT "QT_QPA_PLATFORM=${BARELIEF_TEST_QPA_PLATFORM};QT_QPA_PLATFORM_PLUGIN_PATH=${qt_test_platform_path};QT_FORCE_STDERR_LOGGING=1")
    set(numeric_preset_test_environment "QT_QPA_PLATFORM=${BARELIEF_TEST_QPA_PLATFORM};QT_QPA_PLATFORM_PLUGIN_PATH=${qt_test_platform_path};QT_FORCE_STDERR_LOGGING=1;QT_QUICK_BACKEND=software")
    add_test(NAME numeric_application_builtin_labels COMMAND numeric_application_tests --builtin-labels)
    set_tests_properties(numeric_application_builtin_labels PROPERTIES LABELS "numeric;ui;integration;fixture" TIMEOUT 60 RUN_SERIAL TRUE ENVIRONMENT "${numeric_preset_test_environment}")
    add_test(NAME numeric_application_basic_signal COMMAND numeric_application_tests --basic-signal)
    add_test(NAME numeric_application_streaming_rhythm COMMAND numeric_application_tests --streaming-rhythm-editor)
    set_tests_properties(numeric_application_streaming_rhythm PROPERTIES LABELS "numeric;ui;integration;rhythm"
        BARELIEF_TEST_TARGET numeric_application_tests TIMEOUT 40 RUN_SERIAL TRUE ENVIRONMENT "${numeric_preset_test_environment}")
    add_test(NAME numeric_application_reference_beat COMMAND numeric_application_tests --current-examples reference-beat)
    set_tests_properties(numeric_application_reference_beat PROPERTIES LABELS "numeric;ui;integration;reference" TIMEOUT 35 RUN_SERIAL TRUE ENVIRONMENT "${numeric_preset_test_environment}")
    set_tests_properties(numeric_application_basic_signal PROPERTIES LABELS "numeric;ui;integration;basic" TIMEOUT 30 RUN_SERIAL TRUE ENVIRONMENT "${numeric_preset_test_environment}")
    add_executable(numeric_config_manager_tests runtime/numeric_project_document_tests.cpp)
    target_compile_definitions(numeric_config_manager_tests PRIVATE NUMERIC_CONFIG_MANAGER_TESTS)
    target_link_libraries(numeric_config_manager_tests PRIVATE desktop_gui_configuration)
    add_test(NAME numeric_config_manager_tests COMMAND numeric_config_manager_tests)
    foreach(test IN ITEMS numeric_editor_literal_tests numeric_editor_model_tests matrix_phase_editor_tests)
        add_desktop_check(${test} desktop_gui_composition ui/${test}.cpp)
        target_link_libraries(${test} PRIVATE Qt6::Test)
        set_tests_properties(${test} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=${BARELIEF_TEST_QPA_PLATFORM};QT_QPA_PLATFORM_PLUGIN_PATH=${qt_test_platform_path};QT_FORCE_STDERR_LOGGING=1" LABELS "numeric;ui;integration")
    endforeach()
    add_executable(editor_tests ui/editor_tests.cpp)
    add_test(NAME numeric_editor_accumulator COMMAND numeric_editor_model_tests --accumulator-only)
    set_tests_properties(numeric_editor_accumulator PROPERTIES TIMEOUT 15 LABELS "numeric;ui;integration" ENVIRONMENT "QT_QPA_PLATFORM=${BARELIEF_TEST_QPA_PLATFORM};QT_QPA_PLATFORM_PLUGIN_PATH=${qt_test_platform_path};QT_FORCE_STDERR_LOGGING=1")
    target_link_libraries(editor_tests PRIVATE desktop_gui_composition Qt6::Test)
    foreach(phase IN ITEMS lazy catalogue oscillator dimensional grouped bypass canonical preview widget)
        add_test(NAME editor_tests_${phase} COMMAND editor_tests --phase ${phase})
        set_tests_properties(editor_tests_${phase} PROPERTIES TIMEOUT 15 LABELS "numeric;ui;integration"
            ENVIRONMENT "QT_QPA_PLATFORM=${BARELIEF_TEST_QPA_PLATFORM};QT_QPA_PLATFORM_PLUGIN_PATH=${qt_test_platform_path};QT_FORCE_STDERR_LOGGING=1")
    endforeach()
    add_desktop_check(numeric_view_adapter_tests core_app_components ui/numeric_view_adapter_tests.cpp)
    set_tests_properties(numeric_view_adapter_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=${BARELIEF_TEST_QPA_PLATFORM};QT_QPA_PLATFORM_PLUGIN_PATH=${qt_test_platform_path};QT_FORCE_STDERR_LOGGING=1" LABELS "numeric;ui;integration")
    foreach(test IN ITEMS surface_settings_helpers_tests spectrogram_geometry_tests)
        add_desktop_check(${test} Qt6::Gui ui/${test}.cpp)
        target_include_directories(${test} PRIVATE ${CMAKE_SOURCE_DIR}/presentation/qt/include)
    endforeach()
    add_desktop_check(numeric_spectrogram_axis_tests Qt6::Widgets ui/numeric_spectrogram_axis_tests.cpp)
    target_include_directories(numeric_spectrogram_axis_tests PRIVATE ${CMAKE_SOURCE_DIR}/presentation/qt/include)
    add_desktop_check(workspace_graph_gesture_tests desktop_gui_composition ui/workspace_graph_gesture_tests.cpp)
    target_link_libraries(workspace_graph_gesture_tests PRIVATE Qt6::Test)
    set_tests_properties(workspace_graph_gesture_tests PROPERTIES TIMEOUT 60 ENVIRONMENT "QT_QPA_PLATFORM=${BARELIEF_TEST_QPA_PLATFORM};QT_QPA_PLATFORM_PLUGIN_PATH=${qt_test_platform_path};QT_FORCE_STDERR_LOGGING=1" LABELS "numeric;ui;workspace;integration")
    add_desktop_check(workspace_ide_tests qt_workspace ui/workspace_ide_tests.cpp)
    target_link_libraries(workspace_ide_tests PRIVATE Qt6::Test)
    set_tests_properties(workspace_ide_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=${BARELIEF_TEST_QPA_PLATFORM};QT_QPA_PLATFORM_PLUGIN_PATH=${qt_test_platform_path};QT_FORCE_STDERR_LOGGING=1" LABELS "ui;workspace;integration")
endif()

# Qt Quick software rendering gives deterministic offscreen 2D pixels. These
# checks do not claim acceptance of the native OpenGL/FBO surface pipeline.
if(BUILD_GUI)
    add_executable(ui_transition_audit ui/ui_transition_audit.cpp ui/ui_audit_workspace.cpp ui/ui_audit_graphs.cpp ui/ui_audit_application.cpp)
    target_link_libraries(ui_transition_audit PRIVATE desktop_gui_composition Qt6::Test)
    deploy_desktop_runtime(ui_transition_audit)
    # These checks verify that evidence collection executes, not UX acceptance.
    foreach(group IN ITEMS workspace graphs application)
        add_test(NAME ui_audit_${group} COMMAND ui_transition_audit "${CMAKE_BINARY_DIR}/ui-audit-ctest" ${group})
        set_tests_properties(ui_audit_${group} PROPERTIES TIMEOUT 100 LABELS "ui;audit;integration"
            ENVIRONMENT "QT_QPA_PLATFORM=${BARELIEF_TEST_QPA_PLATFORM};QT_QPA_PLATFORM_PLUGIN_PATH=${qt_test_platform_path};QT_FORCE_STDERR_LOGGING=1")
    endforeach()
    get_property(desktop_checks DIRECTORY PROPERTY TESTS)
    foreach(desktop_check IN LISTS desktop_checks)
        get_test_property(${desktop_check} ENVIRONMENT desktop_check_environment)
        if(desktop_check_environment MATCHES "QT_QPA_PLATFORM=${BARELIEF_TEST_QPA_PLATFORM}")
            set_property(TEST ${desktop_check} APPEND PROPERTY ENVIRONMENT "QT_QUICK_BACKEND=software")
        endif()
    endforeach()
endif()

if(BUILD_GUI)
    add_executable(frame_schedule_tests ui/frame_schedule_tests.cpp)
    target_include_directories(frame_schedule_tests PRIVATE ${CMAKE_SOURCE_DIR}/presentation/qt/include)
    add_test(NAME frame_schedule_tests COMMAND frame_schedule_tests)
endif()

if(BUILD_GUI)
    add_executable(qt_frame_pump_tests ui/qt_frame_pump_tests.cpp)
    target_include_directories(qt_frame_pump_tests PRIVATE ${CMAKE_SOURCE_DIR}/presentation/qt/include)
    target_link_libraries(qt_frame_pump_tests PRIVATE Qt6::Core)
    deploy_desktop_runtime(qt_frame_pump_tests)
    add_test(NAME qt_frame_pump_tests COMMAND qt_frame_pump_tests)
    add_executable(latest_preparation_tests ui/latest_preparation_tests.cpp)
    target_include_directories(latest_preparation_tests PRIVATE ${CMAKE_SOURCE_DIR}/presentation/qt/include)
    target_link_libraries(latest_preparation_tests PRIVATE Qt6::Core)
    deploy_desktop_runtime(latest_preparation_tests)
    add_test(NAME latest_preparation_tests COMMAND latest_preparation_tests)
endif()
