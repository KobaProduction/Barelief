# SDK oracles, graph construction, and opaque frame inspection are fixture-only.
foreach(fixture IN ITEMS
    application_startup_trace compact_spectrogram_tests display_mode_application_tests
    editor_tests fourier_port_visibility_tests full_comparison_gui_tests graph_settings_tests
    gui_presenter_tests gui_views_tests music_gui_tests normalization_scheme_tests
    numeric_application_tests numeric_capture_tests numeric_config_manager_tests numeric_graph_action_tests
    numeric_desktop_workflow_tests numeric_editor_gesture_tests numeric_editor_model_tests
    numeric_history_provider_tests numeric_loopback_probe numeric_native_axes_tests
    numeric_presentation_tests numeric_presenter_incarnation_tests numeric_preview_subscription_tests
    numeric_project_document_tests numeric_view_adapter_tests qt_workspace_resize_tests render_tests
    rhythm_reference_gui_tests test_signal_tests ui_persistence_tests ui_transition_audit
    workspace_graph_gesture_tests workspace_tests)
    if(TARGET ${fixture})
        target_link_libraries(${fixture} PRIVATE application_core_bridge)
    endif()
endforeach()
foreach(fixture IN ITEMS
    desktop_history_demand_tests desktop_serial_stream_tests distributed_transport_tests
    engine_transport_tests gui_delivery_fairness_tests music_profile_control_tests network_runtime_tests
    numeric_desktop_host_tests numeric_example_graph_tests numeric_preview_burst_tests
    numeric_preview_cadence_probe qt_compute_workers_tests qt_owned_ingress_tests
    qt_sourcefix_tests stream_transport_tests)
    if(TARGET ${fixture})
        target_link_libraries(${fixture} PRIVATE desktop_wire_bridge)
    endif()
endforeach()
