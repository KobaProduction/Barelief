include("${PROJECT_SOURCE_DIR}/tests/support/mir_case_registration.cmake")

if(TARGET mir_native_fourier_backend)
    add_executable(mir_native_fourier_tests "${CMAKE_CURRENT_LIST_DIR}/mir_native_fourier_tests.cpp")
    target_link_libraries(mir_native_fourier_tests PRIVATE mir_native_fourier_backend)
    target_compile_features(mir_native_fourier_tests PRIVATE cxx_std_20)
    target_include_directories(mir_native_fourier_tests PRIVATE "${PROJECT_SOURCE_DIR}/tests/support")
    mir_add_cases(mir_native_fourier_tests "numeric;mir;dsp;kernel;source;fft" 30
        kiss-policy
        ooura-policy
        non-power-of-two
        admission-and-ieee)
endif()
if(TARGET mir_native_pocketfft_service)
    add_executable(mir_native_service_tests "${CMAKE_CURRENT_LIST_DIR}/mir_native_service_tests.cpp")
    target_link_libraries(mir_native_service_tests PRIVATE mir_native_pocketfft_service)
    target_compile_features(mir_native_service_tests PRIVATE cxx_std_20)
    target_include_directories(mir_native_service_tests PRIVATE "${PROJECT_SOURCE_DIR}/tests/support")
    mir_add_cases(mir_native_service_tests "numeric;mir;dsp;kernel;source;fft" 30
        arbitrary-geometry-and-scaling
        precision-ieee-and-admission)
endif()
if(TARGET mir_native_fourier_backend AND TARGET desktop_fourier_backend)
    # Query-only regression compiles the same local provider/vendor sizing code
    # with signed-overflow traps where the compiler supports them. It deliberately
    # does not link the uninstrumented desktop provider or allocate giant plans.
    set(mir_kiss_vendor_dir ${PROJECT_SOURCE_DIR}/adapters/desktop/fourier/vendor/kiss_fft130)
    add_executable(mir_native_fourier_admission_tests
        "${CMAKE_CURRENT_LIST_DIR}/mir_native_fourier_admission_tests.cpp"
        ${PROJECT_SOURCE_DIR}/adapters/desktop/mir_fourier/native_kiss_backend.cpp
        ${PROJECT_SOURCE_DIR}/adapters/desktop/fourier/kiss_backend.cpp
        ${mir_kiss_vendor_dir}/kiss_fft.c ${mir_kiss_vendor_dir}/tools/kiss_fftr.c)
    target_include_directories(mir_native_fourier_admission_tests PRIVATE
        ${PROJECT_SOURCE_DIR}/adapters/desktop/mir_fourier
        ${PROJECT_SOURCE_DIR}/adapters/desktop/fourier
        ${mir_kiss_vendor_dir} ${mir_kiss_vendor_dir}/tools)
    target_link_libraries(mir_native_fourier_admission_tests PRIVATE dsp_kernels mir_reference_catalogue)
    target_compile_features(mir_native_fourier_admission_tests PRIVATE cxx_std_20)
    set_target_properties(mir_native_fourier_admission_tests PROPERTIES AUTOMOC OFF C_STANDARD 99)
    get_target_property(mir_kiss_symbol_prefixes desktop_fourier_backend COMPILE_DEFINITIONS)
    target_compile_definitions(mir_native_fourier_admission_tests PRIVATE ${mir_kiss_symbol_prefixes})
    target_compile_options(mir_native_fourier_admission_tests PRIVATE
        $<$<COMPILE_LANG_AND_ID:C,GNU,Clang>:-ftrapv>
        $<$<COMPILE_LANG_AND_ID:CXX,GNU,Clang>:-ftrapv>)
    add_test(NAME mir_native_fourier_admission_tests COMMAND mir_native_fourier_admission_tests)
    set_tests_properties(mir_native_fourier_admission_tests PROPERTIES TIMEOUT 20 LABELS "numeric;mir;dsp;kernel;source;fft;admission")
endif()
if(TARGET mir_librosa_ports AND TARGET desktop_soxr_backend AND TARGET mir_native_pocketfft_service)
    add_executable(mir_librosa_source_methods_tests "${CMAKE_CURRENT_LIST_DIR}/mir_librosa_source_methods_tests.cpp")
    target_link_libraries(mir_librosa_source_methods_tests PRIVATE mir_librosa_ports desktop_soxr_backend mir_native_pocketfft_service)
    target_compile_features(mir_librosa_source_methods_tests PRIVATE cxx_std_20)
    target_include_directories(mir_librosa_source_methods_tests PRIVATE "${PROJECT_SOURCE_DIR}/tests/support")
    mir_add_cases(mir_librosa_source_methods_tests "numeric;mir;dsp;kernel;source" 45
        yin-pyin-and-admission
        hpss-boundary-and-mask
        stft-and-window
        cqt-with-prepared-resampling)
endif()
if(TARGET mir_libfmp_ports)
    add_executable(mir_libfmp_source_methods_tests "${CMAKE_CURRENT_LIST_DIR}/mir_libfmp_source_methods_tests.cpp")
    target_link_libraries(mir_libfmp_source_methods_tests PRIVATE mir_libfmp_ports)
    target_compile_features(mir_libfmp_source_methods_tests PRIVATE cxx_std_20)
    target_include_directories(mir_libfmp_source_methods_tests PRIVATE "${PROJECT_SOURCE_DIR}/tests/support")
    mir_add_cases(mir_libfmp_source_methods_tests "numeric;mir;dsp;kernel;source" 45
        template-and-chord-evaluation
        viterbi-ties-and-predecessors)
endif()
if(TARGET mir_essentia_reference_ports AND TARGET rhythm_reference_peaks AND TARGET mir_native_fourier_backend)
    add_executable(mir_essentia_source_contracts_tests "${CMAKE_CURRENT_LIST_DIR}/mir_essentia_source_contracts_tests.cpp")
    target_link_libraries(mir_essentia_source_contracts_tests PRIVATE mir_essentia_reference_ports rhythm_reference_peaks mir_native_fourier_backend)
    target_compile_features(mir_essentia_source_contracts_tests PRIVATE cxx_std_20)
    target_include_directories(mir_essentia_source_contracts_tests PRIVATE "${PROJECT_SOURCE_DIR}/tests/support" "${PROJECT_SOURCE_DIR}/tests/dsp/oracles/mir/essentia" "${PROJECT_SOURCE_DIR}/tests/support/mir" "${PROJECT_SOURCE_DIR}/libs/mir_reference_ports/src/essentia/kernels" "${PROJECT_SOURCE_DIR}/libs/mir_reference_ports/src/essentia/support")
    mir_add_cases(mir_essentia_source_contracts_tests "numeric;mir;dsp;kernel;source" 45
        peaks-and-windowing
        klapuri-laid-out-inputs
        decoder-state-and-probability
        tuning-and-beat-clock)
endif()
if(TARGET rhythm_reference_ports AND TARGET mir_native_fourier_backend)
    add_executable(mir_state_continuity_tests "${CMAKE_CURRENT_LIST_DIR}/mir_state_continuity_tests.cpp")
    target_link_libraries(mir_state_continuity_tests PRIVATE rhythm_reference_ports mir_native_fourier_backend)
    target_compile_features(mir_state_continuity_tests PRIVATE cxx_std_20)
    target_include_directories(mir_state_continuity_tests PRIVATE "${PROJECT_SOURCE_DIR}/tests/support")
    mir_add_cases(mir_state_continuity_tests "numeric;mir;dsp;kernel;source" 45
        owned-backend-profile
        hop-history-and-controls
        onset-recipe-state)
endif()
if(TARGET rhythm_reference_ports AND TARGET mir_native_fourier_backend)
    add_executable(mir_source_callback_tests "${CMAKE_CURRENT_LIST_DIR}/mir_source_callback_tests.cpp")
    target_link_libraries(mir_source_callback_tests PRIVATE rhythm_reference_ports mir_native_fourier_backend)
    target_compile_features(mir_source_callback_tests PRIVATE cxx_std_20)
    target_include_directories(mir_source_callback_tests PRIVATE "${PROJECT_SOURCE_DIR}/tests/support")
    add_test(NAME mir_source_callback_tests COMMAND mir_source_callback_tests)
    set_tests_properties(mir_source_callback_tests PROPERTIES LABELS "numeric;mir;dsp;kernel;source" TIMEOUT 45)
endif()
if(TARGET mir_state_continuity_tests AND TARGET mir_aubio_ports)
    target_link_libraries(mir_state_continuity_tests PRIVATE mir_aubio_ports)
    target_compile_definitions(mir_state_continuity_tests PRIVATE MIR_TEST_SOURCE_OOURA=1)
endif()
if(TARGET desktop_pffft_backend AND TARGET desktop_soxr_backend)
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
        source-resampler-state)
    if(TARGET mir_essentia_native_execution)
        target_compile_definitions(mir_source_component_tests PRIVATE BARELIEF_MIR_WITH_ESSENTIA=1)
        mir_add_cases(mir_source_component_tests "numeric;mir;dsp;source;admission" 25
            essentia-tool-admission)
    endif()
endif()
