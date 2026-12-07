# Explicit optional GPL/AGPL research composition, absent from ALL and SDK.
if(DEFINED BARELIEF_RHYTHM_SOURCE_ID AND NOT BARELIEF_RHYTHM_SOURCE_ID STREQUAL "" AND
   NOT BARELIEF_RHYTHM_SOURCE_ID STREQUAL BARELIEF_BUILD_ID)
    message(FATAL_ERROR "BARELIEF_RHYTHM_SOURCE_ID differs from the checkout build identity; clear the cached hint or supply the actual BUILD_ID")
endif()
set(BARELIEF_RHYTHM_SOURCE_ID "${BARELIEF_BUILD_ID}")
find_package(Threads REQUIRED)
add_library(rhythm_reference_graphs STATIC EXCLUDE_FROM_ALL
    ../default_graphs/src/numeric_aubio_reference_graph.cpp
    ../default_graphs/src/numeric_reference_graphs.cpp
    ../default_graphs/src/numeric_btrack_reference_graph.cpp
    ../default_graphs/src/numeric_madmom_reference_graph.cpp
    ../default_graphs/src/numeric_essentia_reference_graph.cpp
    ../default_graphs/src/essentia_graph_parts.cpp)
set_target_properties(rhythm_reference_graphs PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
target_link_libraries(rhythm_reference_graphs PUBLIC desktop_numeric_defaults rhythm_graph_adapters)
target_link_libraries(rhythm_reference_graphs PRIVATE BareliefCore::OfflineAnalysis)
target_compile_features(rhythm_reference_graphs PUBLIC cxx_std_20)
if(BARELIEF_RHYTHM_REFERENCE_GUI)
    add_library(desktop_research_profile STATIC research_profile.cpp research_gui_profile.cpp)
    target_compile_features(desktop_research_profile PUBLIC cxx_std_20)
    target_link_libraries(desktop_research_profile PUBLIC rhythm_reference_graphs)
    if(TARGET mir_reference_prepared_operations)
        target_link_libraries(desktop_research_profile PUBLIC mir_reference_prepared_operations)
        target_compile_definitions(desktop_research_profile PRIVATE BARELIEF_MIR_PREPARED_OPERATIONS=1)
    endif()
endif()
add_executable(rhythm_reference_runner EXCLUDE_FROM_ALL main.cpp export_graphs.cpp value_probe.cpp
    fourier_profile.cpp research_profile.cpp offline_run.cpp wave_input.cpp project_synthetic.cpp)
target_sources(rhythm_reference_runner PRIVATE comparison_run.cpp comparison_input.cpp
    comparison_export.cpp comparison_capture.cpp comparison_config.cpp comparison_workers.cpp)
target_link_libraries(rhythm_reference_runner PRIVATE desktop_wire_bridge rhythm_reference_graphs audio_pipeline
    desktop_numeric_remote desktop_compute_workers desktop_resampling desktop_fourier_backend desktop_pffft_backend desktop_analysis graph_document_adapter rhythm_replay_support rhythm_process_resources Qt6::Core Qt6::Network Threads::Threads)
target_compile_features(rhythm_reference_runner PRIVATE cxx_std_20)
target_compile_definitions(rhythm_reference_runner PRIVATE BARELIEF_RHYTHM_ADAPTER_VARIANT="integrated")
if(DEFINED BARELIEF_RHYTHM_SOURCE_ID AND NOT BARELIEF_RHYTHM_SOURCE_ID STREQUAL "")
    target_compile_definitions(rhythm_reference_runner PRIVATE BARELIEF_RHYTHM_SOURCE_ID="${BARELIEF_RHYTHM_SOURCE_ID}")
endif()
if(TARGET mir_reference_prepared_operations)
    target_link_libraries(rhythm_reference_runner PRIVATE mir_reference_prepared_operations)
    target_compile_definitions(rhythm_reference_runner PRIVATE BARELIEF_MIR_PREPARED_OPERATIONS=1)
endif()
deploy_desktop_runtime(rhythm_reference_runner)
include(${PROJECT_SOURCE_DIR}/apps/default_graphs/aubio_btrack_adaptation.cmake)
target_sources(rhythm_reference_graphs PRIVATE
    ../default_graphs/src/numeric_full_comparison.cpp
    ../default_graphs/src/full_comparison_librosa.cpp
    ../default_graphs/src/full_comparison_aubio_btrack.cpp
    ../default_graphs/src/full_comparison_reuse.cpp
    ../default_graphs/src/full_comparison_madmom.cpp
    ../default_graphs/src/full_comparison_essentia.cpp)
if(BUILD_TESTING)
    include(${PROJECT_SOURCE_DIR}/tests/runtime/aubio_btrack_adaptation.cmake)
    add_executable(comparison_process_resources_tests EXCLUDE_FROM_ALL
        ${PROJECT_SOURCE_DIR}/tests/runtime/comparison_process_resources_tests.cpp)
    target_link_libraries(comparison_process_resources_tests PRIVATE rhythm_process_resources)
    set_target_properties(comparison_process_resources_tests PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
    add_test(NAME comparison_process_resources_tests COMMAND comparison_process_resources_tests)
    set_tests_properties(comparison_process_resources_tests PROPERTIES TIMEOUT 30 LABELS "research;comparison;resources;regression")
    add_executable(reference_execution_capability_tests ${PROJECT_SOURCE_DIR}/tests/runtime/reference_execution_capability_tests.cpp)
    target_link_libraries(reference_execution_capability_tests PRIVATE rhythm_graph_adapters)
    set_target_properties(reference_execution_capability_tests PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF CXX_STANDARD 20)
    add_test(NAME reference_execution_capability_tests COMMAND reference_execution_capability_tests)
    set_tests_properties(reference_execution_capability_tests PROPERTIES TIMEOUT 30 LABELS "core;research;unit;scheduler")
    add_executable(comparison_capture_tests EXCLUDE_FROM_ALL
        ${PROJECT_SOURCE_DIR}/tests/runtime/comparison_capture_tests.cpp comparison_capture.cpp research_profile.cpp)
    target_include_directories(comparison_capture_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(comparison_capture_tests PRIVATE rhythm_reference_graphs desktop_resampling desktop_fourier_backend Qt6::Core)
    set_target_properties(comparison_capture_tests PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
    add_test(NAME comparison_capture_tests COMMAND comparison_capture_tests)
    set_tests_properties(comparison_capture_tests PROPERTIES TIMEOUT 120 LABELS "research;integration;comparison;measurement")
    add_executable(comparison_config_tests EXCLUDE_FROM_ALL
        ${PROJECT_SOURCE_DIR}/tests/runtime/comparison_config_tests.cpp comparison_config.cpp)
    target_include_directories(comparison_config_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(comparison_config_tests PRIVATE rhythm_reference_graphs Qt6::Core)
    set_target_properties(comparison_config_tests PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
    add_test(NAME comparison_config_tests COMMAND comparison_config_tests)
    set_tests_properties(comparison_config_tests PROPERTIES TIMEOUT 60 LABELS "research;comparison;configuration")
    add_executable(comparison_execution_tests EXCLUDE_FROM_ALL
        ${PROJECT_SOURCE_DIR}/tests/runtime/comparison_execution_tests.cpp comparison_run.cpp comparison_capture.cpp
        comparison_config.cpp comparison_export.cpp comparison_input.cpp comparison_workers.cpp research_profile.cpp fourier_profile.cpp wave_input.cpp)
    target_include_directories(comparison_execution_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(comparison_execution_tests PRIVATE rhythm_reference_graphs desktop_analysis desktop_compute_workers
        desktop_resampling desktop_fourier_backend desktop_pffft_backend graph_document_adapter rhythm_process_resources Qt6::Core Threads::Threads)
    set_target_properties(comparison_execution_tests PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
    add_test(NAME comparison_execution_tests COMMAND comparison_execution_tests)
    set_tests_properties(comparison_execution_tests PROPERTIES TIMEOUT 120 LABELS "research;comparison;errors;regression")
    add_test(NAME comparison_aubio_receiver_tests COMMAND comparison_execution_tests --aubio-receiver)
    set_tests_properties(comparison_aubio_receiver_tests PROPERTIES TIMEOUT 30 LABELS "research;comparison;causal;regression")
    add_test(NAME comparison_btrack_receiver_tests COMMAND comparison_execution_tests --btrack-receiver)
    set_tests_properties(comparison_btrack_receiver_tests PROPERTIES TIMEOUT 30 LABELS "research;comparison;causal;regression")
    add_executable(projection_transport_tests EXCLUDE_FROM_ALL ${PROJECT_SOURCE_DIR}/tests/runtime/projection_transport_tests.cpp)
    target_link_libraries(projection_transport_tests PRIVATE rhythm_graph_adapters dataflow_runtime)
    set_target_properties(projection_transport_tests PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF CXX_STANDARD 20)
    add_test(NAME projection_transport_tests COMMAND projection_transport_tests)
    set_tests_properties(projection_transport_tests PROPERTIES TIMEOUT 120 LABELS "research;comparison;transport;regression")
    add_executable(full_comparison_pipeline_tests EXCLUDE_FROM_ALL
        ${PROJECT_SOURCE_DIR}/tests/runtime/full_comparison_pipeline_tests.cpp comparison_run.cpp
        comparison_capture.cpp comparison_config.cpp comparison_export.cpp comparison_input.cpp
        comparison_workers.cpp research_profile.cpp fourier_profile.cpp wave_input.cpp)
    target_include_directories(full_comparison_pipeline_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(full_comparison_pipeline_tests PRIVATE rhythm_reference_graphs desktop_analysis desktop_compute_workers
        desktop_resampling desktop_fourier_backend desktop_pffft_backend graph_document_adapter rhythm_process_resources Qt6::Core Threads::Threads)
    set_target_properties(full_comparison_pipeline_tests PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
    add_test(NAME full_comparison_pipeline_tests COMMAND full_comparison_pipeline_tests)
    add_test(NAME comparison_frontend_sharing_tests COMMAND full_comparison_pipeline_tests --frontend-sharing-parity)
    set_tests_properties(comparison_frontend_sharing_tests PROPERTIES TIMEOUT 120 LABELS "research;integration;comparison;regression")
    add_test(NAME comparison_aubio_pair_acf_parity_tests COMMAND full_comparison_pipeline_tests --aubio-pair-acf-parity)
    set_tests_properties(comparison_aubio_pair_acf_parity_tests PROPERTIES TIMEOUT 120 LABELS "research;integration;comparison;regression")
    add_test(NAME comparison_frontend_separated_tests COMMAND full_comparison_pipeline_tests --frontend-separated-parity)
    set_tests_properties(comparison_frontend_separated_tests PROPERTIES TIMEOUT 120 LABELS "research;integration;comparison;regression")
    # The Windows run took 734 s through the first worker parity check.
    # Allow the remaining two worker modes, lifecycle and isolated-family runs, and host variation.
    set_tests_properties(full_comparison_pipeline_tests PROPERTIES TIMEOUT 3600 RUN_SERIAL TRUE LABELS "research;integration;comparison;regression")
    add_executable(rhythm_whole_input_tests EXCLUDE_FROM_ALL
        ${PROJECT_SOURCE_DIR}/tests/runtime/rhythm_whole_input_tests.cpp offline_run.cpp research_profile.cpp fourier_profile.cpp wave_input.cpp)
    target_include_directories(rhythm_whole_input_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(rhythm_whole_input_tests PRIVATE rhythm_reference_graphs desktop_analysis
        desktop_compute_workers desktop_resampling desktop_fourier_backend desktop_pffft_backend graph_document_adapter Qt6::Core Threads::Threads)
    set_target_properties(rhythm_whole_input_tests PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
    add_test(NAME rhythm_whole_input_tests COMMAND rhythm_whole_input_tests)
    set_tests_properties(rhythm_whole_input_tests PROPERTIES TIMEOUT 600 RUN_SERIAL TRUE LABELS "research;reference;regression;whole-input")
    add_executable(research_fourier_profile_tests EXCLUDE_FROM_ALL
        ${PROJECT_SOURCE_DIR}/tests/dsp/research_fourier_profile_tests.cpp fourier_profile.cpp)
    target_include_directories(research_fourier_profile_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(research_fourier_profile_tests PRIVATE domain_numeric desktop_fourier_backend desktop_pffft_backend)
    set_target_properties(research_fourier_profile_tests PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
    add_test(NAME research_fourier_profile_tests COMMAND research_fourier_profile_tests)
    set_tests_properties(research_fourier_profile_tests PROPERTIES TIMEOUT 30 LABELS "numeric;reference;regression;fft")
    add_executable(real_fourier_provider_tests EXCLUDE_FROM_ALL ${PROJECT_SOURCE_DIR}/tests/dsp/real_fourier_provider_tests.cpp)
    target_link_libraries(real_fourier_provider_tests PRIVATE dataflow_runtime desktop_fourier_backend)
    set_target_properties(real_fourier_provider_tests PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
    add_test(NAME real_fourier_provider_tests COMMAND real_fourier_provider_tests)
    set_tests_properties(real_fourier_provider_tests PROPERTIES TIMEOUT 60 LABELS "numeric;reference;regression;fft")
    add_executable(research_control_profile_tests EXCLUDE_FROM_ALL ${PROJECT_SOURCE_DIR}/tests/runtime/research_control_profile_tests.cpp research_profile.cpp)
    target_include_directories(research_control_profile_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(research_control_profile_tests PRIVATE desktop_wire_bridge
        desktop_numeric_remote dataflow_runtime rhythm_reference_graphs desktop_resampling desktop_fourier_backend)
    add_test(NAME research_control_profile_tests COMMAND research_control_profile_tests)
    set_tests_properties(research_control_profile_tests PROPERTIES TIMEOUT 30 LABELS "numeric;reference;regression")
    add_executable(reference_array_geometry_tests EXCLUDE_FROM_ALL ${PROJECT_SOURCE_DIR}/tests/runtime/reference_array_geometry_tests.cpp)
    target_link_libraries(reference_array_geometry_tests PRIVATE dsp_graph_adapters)
    add_test(NAME reference_array_geometry_tests COMMAND reference_array_geometry_tests)
    set_tests_properties(reference_array_geometry_tests PROPERTIES TIMEOUT 30 LABELS "numeric;reference;regression")
    add_executable(aubio_reference_pipeline_tests EXCLUDE_FROM_ALL
        ${PROJECT_SOURCE_DIR}/tests/dsp/aubio_reference_pipeline_tests.cpp)
    target_link_libraries(aubio_reference_pipeline_tests PRIVATE rhythm_reference_graphs desktop_fourier_backend)
    add_test(NAME aubio_reference_pipeline_tests COMMAND aubio_reference_pipeline_tests)
    set_tests_properties(aubio_reference_pipeline_tests PROPERTIES TIMEOUT 180 LABELS "research;reference;aubio")
    foreach(library btrack madmom essentia)
        add_executable(${library}_reference_pipeline_tests EXCLUDE_FROM_ALL
            ${PROJECT_SOURCE_DIR}/tests/dsp/${library}_reference_pipeline_tests.cpp)
        target_link_libraries(${library}_reference_pipeline_tests PRIVATE rhythm_reference_graphs desktop_resampling)
        add_test(NAME ${library}_reference_pipeline_tests COMMAND ${library}_reference_pipeline_tests)
        set_tests_properties(${library}_reference_pipeline_tests PROPERTIES TIMEOUT 120 LABELS "research;reference;${library}")
    endforeach()
    target_link_libraries(btrack_reference_pipeline_tests PRIVATE desktop_fourier_backend)
    target_link_libraries(essentia_reference_pipeline_tests PRIVATE desktop_fourier_backend)
    # Full three-mode, packet/replay and rollover coverage measured 227 seconds.
    set_tests_properties(madmom_reference_pipeline_tests PROPERTIES TIMEOUT 600)

endif()
target_sources(rhythm_reference_graphs PRIVATE
    ../default_graphs/src/numeric_essentia_adapted_graph.cpp)
if(BUILD_TESTING)
    add_executable(essentia_adapted_pipeline_tests EXCLUDE_FROM_ALL
        ${PROJECT_SOURCE_DIR}/tests/runtime/essentia_adapted_pipeline_tests.cpp)
    target_link_libraries(essentia_adapted_pipeline_tests PRIVATE rhythm_reference_graphs
        desktop_resampling desktop_fourier_backend)
    set_target_properties(essentia_adapted_pipeline_tests PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
    add_test(NAME essentia_adapted_pipeline_tests COMMAND essentia_adapted_pipeline_tests)
    set_tests_properties(essentia_adapted_pipeline_tests PROPERTIES TIMEOUT 600
        LABELS "research;rhythm;adapted;essentia")
endif()

if(BUILD_TESTING)
    # Mode aliases run one executable. Loop over executable targets, not test names.
    get_property(reference_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
    foreach(reference_target IN LISTS reference_targets)
        get_target_property(reference_type ${reference_target} TYPE)
        if(reference_type STREQUAL "EXECUTABLE")
            set_property(TARGET ${reference_target} PROPERTY EXCLUDE_FROM_ALL FALSE)
        endif()
    endforeach()
endif()

# Optional local before/after transport experiment. No baseline source is
# installed or downloaded; the caller supplies an explicitly preserved file.
set(BARELIEF_PROJECTION_BEFORE_SOURCE "" CACHE FILEPATH "Preserved pre-optimization projection adapter source")
if(BARELIEF_PROJECTION_BEFORE_SOURCE)
    if(NOT EXISTS "${BARELIEF_PROJECTION_BEFORE_SOURCE}")
        message(FATAL_ERROR "Preserved projection source does not exist")
    endif()
    file(SHA256 "${BARELIEF_PROJECTION_BEFORE_SOURCE}" projection_before_sha)
    add_library(projection_before_adapter OBJECT EXCLUDE_FROM_ALL "${BARELIEF_PROJECTION_BEFORE_SOURCE}")
    target_include_directories(projection_before_adapter PRIVATE ${PROJECT_SOURCE_DIR}/libs/dsp_graph_adapters/src)
    target_link_libraries(projection_before_adapter PRIVATE dsp_graph_adapters)
    set_target_properties(projection_before_adapter PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF CXX_STANDARD 20)
    get_target_property(comparison_runner_sources rhythm_reference_runner SOURCES)
    get_target_property(comparison_runner_libraries rhythm_reference_runner LINK_LIBRARIES)
    add_executable(rhythm_reference_before_runner EXCLUDE_FROM_ALL ${comparison_runner_sources}
        $<TARGET_OBJECTS:projection_before_adapter>)
    target_link_libraries(rhythm_reference_before_runner PRIVATE ${comparison_runner_libraries})
    target_compile_features(rhythm_reference_before_runner PRIVATE cxx_std_20)
    target_compile_definitions(rhythm_reference_before_runner PRIVATE
        BARELIEF_RHYTHM_ADAPTER_VARIANT="before-matrix-bulk-copy"
        BARELIEF_RHYTHM_ADAPTER_OVERLAY_SHA256="${projection_before_sha}")
    if(DEFINED BARELIEF_RHYTHM_SOURCE_ID AND NOT BARELIEF_RHYTHM_SOURCE_ID STREQUAL "")
        target_compile_definitions(rhythm_reference_before_runner PRIVATE BARELIEF_RHYTHM_SOURCE_ID="${BARELIEF_RHYTHM_SOURCE_ID}")
    endif()
    deploy_desktop_runtime(rhythm_reference_before_runner)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        target_link_options(rhythm_reference_before_runner PRIVATE
            "-Wl,-Map,${CMAKE_BINARY_DIR}/rhythm_reference_before_runner.map")
        target_link_options(rhythm_reference_runner PRIVATE
            "-Wl,-Map,${CMAKE_BINARY_DIR}/rhythm_reference_runner.map")
    endif()
    if(BUILD_TESTING)
        add_executable(projection_transport_before_tests EXCLUDE_FROM_ALL
            ${PROJECT_SOURCE_DIR}/tests/runtime/projection_transport_tests.cpp $<TARGET_OBJECTS:projection_before_adapter>)
        target_link_libraries(projection_transport_before_tests PRIVATE rhythm_graph_adapters dataflow_runtime)
        set_target_properties(projection_transport_before_tests PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF CXX_STANDARD 20)
        if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
            target_link_options(projection_transport_before_tests PRIVATE
                "-Wl,-Map,${CMAKE_BINARY_DIR}/projection_transport_before_tests.map")
            target_link_options(projection_transport_tests PRIVATE
                "-Wl,-Map,${CMAKE_BINARY_DIR}/projection_transport_tests.map")
        endif()
    endif()
endif()
