include("${PROJECT_SOURCE_DIR}/tests/support/mir_case_registration.cmake")

if(TARGET dataflow_runtime AND TARGET desktop_pffft_backend AND TARGET desktop_soxr_backend)
    add_executable(mir_pffft_soxr_tests "${CMAKE_CURRENT_LIST_DIR}/mir_pffft_soxr_tests.cpp")
    target_link_libraries(mir_pffft_soxr_tests PRIVATE dataflow_runtime desktop_fourier_backend desktop_pffft_backend desktop_soxr_backend)
    target_compile_features(mir_pffft_soxr_tests PRIVATE cxx_std_20)
    target_include_directories(mir_pffft_soxr_tests PRIVATE "${PROJECT_SOURCE_DIR}/tests/support" "${PROJECT_SOURCE_DIR}/apps/rhythm_reference")
    target_sources(mir_pffft_soxr_tests PRIVATE "${PROJECT_SOURCE_DIR}/apps/rhythm_reference/fourier_profile.cpp")
    mir_add_cases(mir_pffft_soxr_tests "numeric;mir;dsp;kernel;source;fft;resampling" 45
        pffft-real
        soxr-complete-window
        endpoint-window)
endif()
if(TARGET mir_reference_native_registry AND TARGET mir_native_fourier_backend AND TARGET mir_native_pocketfft_service AND TARGET mir_silvet_ports AND TARGET mir_gist_ports AND TARGET mir_rubber_band_ports AND TARGET mir_xtract_ooura_math)
    add_executable(mir_source_component_tests "${CMAKE_CURRENT_LIST_DIR}/mir_source_component_tests.cpp")
    target_link_libraries(mir_source_component_tests PRIVATE mir_reference_native_registry mir_native_fourier_backend mir_native_pocketfft_service mir_silvet_ports mir_gist_ports mir_rubber_band_ports mir_xtract_ooura_math)
    target_compile_features(mir_source_component_tests PRIVATE cxx_std_20)
    target_include_directories(mir_source_component_tests PRIVATE "${PROJECT_SOURCE_DIR}/tests/support")
    mir_add_cases(mir_source_component_tests "numeric;mir;dsp;kernel;source" 45
        source-window-and-lower-median
        fftsg-profiles
        source-resampler-state
        reference-provider-ownership)
    if(TARGET mir_essentia_native_execution)
        target_compile_definitions(mir_source_component_tests PRIVATE BARELIEF_MIR_WITH_ESSENTIA=1)
        mir_add_cases(mir_source_component_tests "numeric;mir;dsp;source;admission" 25
            essentia-tool-admission)
    endif()
endif()
