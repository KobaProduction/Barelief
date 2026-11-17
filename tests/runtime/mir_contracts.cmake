include("${PROJECT_SOURCE_DIR}/tests/support/mir_case_registration.cmake")

if(TARGET mir_graph_adapters)
    add_executable(mir_foundation_tests "${CMAKE_CURRENT_LIST_DIR}/mir_foundation_tests.cpp")
    target_link_libraries(mir_foundation_tests PRIVATE mir_graph_adapters)
    target_compile_features(mir_foundation_tests PRIVATE cxx_std_20)
    target_include_directories(mir_foundation_tests PRIVATE "${PROJECT_SOURCE_DIR}/tests/support")
    mir_add_cases(mir_foundation_tests "numeric;mir;runtime;component;quick" 20
        library-owned-stable-ids
        exact-dispatch-and-atomic-install)
endif()
if(TARGET mir_native_runtime)
    add_executable(mir_native_typed_tests "${CMAKE_CURRENT_LIST_DIR}/mir_native_typed_tests.cpp")
    target_link_libraries(mir_native_typed_tests PRIVATE mir_native_runtime)
    target_compile_features(mir_native_typed_tests PRIVATE cxx_std_20)
    target_include_directories(mir_native_typed_tests PRIVATE "${PROJECT_SOURCE_DIR}/tests/support")
    mir_add_cases(mir_native_typed_tests "numeric;mir;runtime;component;quick" 20
        typed-payloads-and-shape
        compound-event-presence)
endif()
if(TARGET mir_native_runtime)
    add_executable(mir_native_settings_tests "${CMAKE_CURRENT_LIST_DIR}/mir_native_settings_tests.cpp")
    target_link_libraries(mir_native_settings_tests PRIVATE mir_native_runtime)
    target_compile_features(mir_native_settings_tests PRIVATE cxx_std_20)
    target_include_directories(mir_native_settings_tests PRIVATE "${PROJECT_SOURCE_DIR}/tests/support")
    add_test(NAME mir_native_settings_tests COMMAND mir_native_settings_tests)
    set_tests_properties(mir_native_settings_tests PROPERTIES LABELS "numeric;mir;runtime;component;quick" TIMEOUT 20)
endif()
if(TARGET mir_native_runtime)
    add_executable(mir_native_runtime_tests "${CMAKE_CURRENT_LIST_DIR}/mir_native_runtime_tests.cpp")
    target_link_libraries(mir_native_runtime_tests PRIVATE mir_native_runtime)
    target_compile_features(mir_native_runtime_tests PRIVATE cxx_std_20)
    target_include_directories(mir_native_runtime_tests PRIVATE "${PROJECT_SOURCE_DIR}/tests/support")
    mir_add_cases(mir_native_runtime_tests "numeric;mir;runtime;integration" 45
        typed-transport-and-owned-clock
        reset-recreate-and-eof
        atomic-refusal-and-observation)
endif()
if(TARGET mir_native_publication)
    add_executable(mir_native_publication_tests "${CMAKE_CURRENT_LIST_DIR}/mir_native_publication_tests.cpp")
    target_link_libraries(mir_native_publication_tests PRIVATE mir_native_publication)
    target_compile_features(mir_native_publication_tests PRIVATE cxx_std_20)
    target_include_directories(mir_native_publication_tests PRIVATE "${PROJECT_SOURCE_DIR}/tests/support")
    mir_add_cases(mir_native_publication_tests "numeric;mir;runtime;component;quick" 20
        exact-physical-dtypes
        ieee-policy-and-axis-lease
        complex-and-ragged)
endif()
if(TARGET mir_essentia_native_execution AND TARGET mir_native_fourier_backend)
    add_executable(mir_native_essentia_runtime_tests "${CMAKE_CURRENT_LIST_DIR}/mir_native_essentia_runtime_tests.cpp")
    target_link_libraries(mir_native_essentia_runtime_tests PRIVATE mir_essentia_native_execution mir_native_fourier_backend)
    target_compile_features(mir_native_essentia_runtime_tests PRIVATE cxx_std_20)
    target_include_directories(mir_native_essentia_runtime_tests PRIVATE "${PROJECT_SOURCE_DIR}/tests/support")
    mir_add_cases(mir_native_essentia_runtime_tests "numeric;mir;runtime;integration;source" 45
        tuning-continuity
        pitch-melodia-complete-batch)
endif()
if(TARGET mir_classical_bindings AND TARGET mir_native_binding_support AND TARGET mir_native_fourier_backend)
    add_executable(mir_classical_native_tests "${CMAKE_CURRENT_LIST_DIR}/mir_classical_native_tests.cpp")
    target_link_libraries(mir_classical_native_tests PRIVATE mir_classical_bindings mir_native_binding_support mir_native_fourier_backend)
    target_compile_features(mir_classical_native_tests PRIVATE cxx_std_20)
    target_include_directories(mir_classical_native_tests PRIVATE "${PROJECT_SOURCE_DIR}/tests/support")
    mir_add_cases(mir_classical_native_tests "numeric;mir;runtime;integration;source" 45
        registered-method-lifecycle
        binding-dtypes-and-ieee
        pitch-state-and-source-admission)
endif()
if(TARGET mir_classical_graph AND TARGET mir_classical_bindings AND TARGET mir_gist_ports AND TARGET mir_native_fourier_backend AND TARGET mir_reference_native_registry)
    add_executable(mir_classical_graph_tests "${CMAKE_CURRENT_LIST_DIR}/mir_classical_graph_tests.cpp")
    target_link_libraries(mir_classical_graph_tests PRIVATE mir_classical_graph mir_classical_bindings mir_gist_ports mir_native_fourier_backend mir_reference_native_registry)
    target_compile_features(mir_classical_graph_tests PRIVATE cxx_std_20)
    target_include_directories(mir_classical_graph_tests PRIVATE "${PROJECT_SOURCE_DIR}/tests/support" "${PROJECT_SOURCE_DIR}/tests/support/mir")
    mir_add_cases(mir_classical_graph_tests "numeric;mir;runtime;integration;source" 45
        aubio-prepared-lifecycle
        silvet-graph-and-port-order
        source-owned-placement
        prepared-routes
        gist-borrowed-provider)
endif()
if(TARGET mir_reference_native_registry AND TARGET mir_native_fourier_backend AND TARGET mir_native_pocketfft_service AND TARGET mir_chordino_ports AND TARGET mir_silvet_ports)
    add_executable(mir_silvet_chordino_binding_tests "${CMAKE_CURRENT_LIST_DIR}/mir_silvet_chordino_binding_tests.cpp")
    target_link_libraries(mir_silvet_chordino_binding_tests PRIVATE mir_reference_native_registry mir_native_fourier_backend mir_native_pocketfft_service mir_chordino_ports mir_silvet_ports)
    target_compile_features(mir_silvet_chordino_binding_tests PRIVATE cxx_std_20)
    target_include_directories(mir_silvet_chordino_binding_tests PRIVATE "${PROJECT_SOURCE_DIR}/tests/support")
    mir_add_cases(mir_silvet_chordino_binding_tests "numeric;mir;runtime;integration;source" 45
        timestamped-pipeline-eof
        source-parameter-domain
        nnls-window-and-decoder
        optional-model-shifts-and-resampler
        compressor-overlap-and-typed-stream)
endif()
if(TARGET mir_pffft_soxr_tests)
    mir_add_cases(mir_pffft_soxr_tests "numeric;mir;runtime;integration;fft" 45
        named-graph-route)
endif()
if(TARGET mir_source_component_tests)
    mir_add_cases(mir_source_component_tests "numeric;mir;runtime;integration;source" 45
        silvet-registered-stream)
endif()
