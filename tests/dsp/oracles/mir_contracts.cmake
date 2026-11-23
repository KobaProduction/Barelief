# External-source comparisons and opt-in byte capture producers.
# They never substitute for the built-in contract checks or quick profile.
set(mir_oracle_source "${CMAKE_CURRENT_LIST_DIR}/mir")
set(mir_oracle_support "${PROJECT_SOURCE_DIR}/tests/support/mir")

function(add_mir_observer target source)
    add_executable(${target} EXCLUDE_FROM_ALL "${mir_oracle_source}/${source}")
    target_compile_features(${target} PRIVATE cxx_std_20)
    target_include_directories(${target} PRIVATE "${mir_oracle_support}")
    target_link_libraries(${target} PRIVATE ${ARGN})
endfunction()

foreach(family IN ITEMS aubio gist libxtract rubber_band)
    if(TARGET mir_${family}_ports)
        add_mir_observer(mir_${family}_native_observer classical/${family}_native_main.cpp mir_${family}_ports)
    endif()
endforeach()
if(TARGET mir_aubio_ports AND TARGET mir_reference_native_registry AND TARGET mir_classical_graph)
    add_mir_observer(mir_aubio_graph_observer classical/aubio_native_main.cpp
        mir_aubio_ports mir_reference_native_registry mir_classical_graph mir_classical_bindings)
    target_compile_definitions(mir_aubio_graph_observer PRIVATE MIR_AUBIO_GRAPH_OBSERVER=1)
    target_sources(mir_aubio_graph_observer PRIVATE "${mir_oracle_source}/classical/aubio_graph_observer.cpp")
endif()
if(TARGET mir_reference_inspect AND TARGET mir_reference_native_registry AND TARGET mir_classical_graph)
    set(mir_cli_source "${PROJECT_SOURCE_DIR}/apps/mir_reference_cli")
    add_mir_observer(mir_stage_graph_observer classical/graph_stage_observer.cpp
        mir_reference_native_registry mir_classical_graph tinycbor_runtime)
    target_include_directories(mir_stage_graph_observer PRIVATE "${mir_cli_source}")
    target_sources(mir_stage_graph_observer PRIVATE "${mir_cli_source}/cbor_document.cpp"
        "${mir_cli_source}/value_codec.cpp" "${mir_cli_source}/runner_request.cpp")
endif()
if(TARGET mir_gist_native_observer)
    target_link_libraries(mir_gist_native_observer PRIVATE mir_native_fourier_backend)
endif()
if(TARGET mir_aubio_ports)
    add_mir_observer(mir_aubio_source_observer classical/aubio_source_main.cpp mir_aubio_ports)
    add_mir_observer(mir_aubio_frontend_probe classical/aubio_frontend_probe.cpp mir_aubio_ports)
    add_mir_observer(mir_aubio_fcomb_trace classical/aubio_fcomb_trace.cpp mir_aubio_ports)
    foreach(target IN ITEMS mir_aubio_frontend_probe mir_aubio_fcomb_trace)
        target_include_directories(${target} PRIVATE "${PROJECT_SOURCE_DIR}/libs/mir_classical_ports/src/aubio")
    endforeach()
endif()
if(TARGET mir_rubber_band_ports)
    add_mir_observer(mir_rubber_band_float_native_observer classical/rubber_band_native_main.cpp mir_rubber_band_ports)
    target_compile_definitions(mir_rubber_band_float_native_observer PRIVATE MIR_CLASSIFIER_SAMPLE_TYPE=float)
endif()
if(TARGET mir_essentia_native_execution AND TARGET mir_reference_native_registry)
    add_mir_observer(mir_essentia_typed_observer essentia/registry_capture_main.cpp mir_reference_native_registry
        mir_essentia_reference_ports mir_native_fourier_backend mir_native_pocketfft_service)
    target_include_directories(mir_essentia_typed_observer PRIVATE
        "${PROJECT_SOURCE_DIR}/libs/mir_reference_ports/src/essentia/kernels"
        "${PROJECT_SOURCE_DIR}/libs/mir_reference_ports/src/essentia/support")
    if(MINGW AND CMAKE_SIZEOF_VOID_P EQUAL 8)
        add_mir_observer(mir_essentia_noise_observer essentia/registry_capture_main.cpp mir_reference_native_registry
            mir_essentia_reference_ports mir_native_fourier_backend mir_native_pocketfft_service)
        target_include_directories(mir_essentia_noise_observer PRIVATE
            "$<TARGET_PROPERTY:mir_essentia_typed_observer,INCLUDE_DIRECTORIES>")
        target_sources(mir_essentia_noise_observer PRIVATE "${mir_oracle_source}/essentia/test_entropy_words.cpp")
        target_link_options(mir_essentia_noise_observer PRIVATE "-Wl,--wrap=__imp__time64,--wrap=clock")
    endif()
endif()
if(TARGET mir_librosa_native AND TARGET mir_reference_native_registry)
    add_mir_observer(mir_reference_soxr_observer librosa/mir_reference_soxr_observer.cpp
        mir_reference_native_registry mir_librosa_native
        mir_native_fourier_backend mir_native_pocketfft_service desktop_pffft_backend desktop_soxr_backend)
    set_target_properties(mir_reference_soxr_observer PROPERTIES OUTPUT_NAME mir_d_runtime_observer)
    target_sources(mir_reference_soxr_observer PRIVATE "${mir_oracle_source}/librosa/source_probe.cpp")
    target_include_directories(mir_reference_soxr_observer PRIVATE
        "${PROJECT_SOURCE_DIR}/libs/mir_librosa_ports/src"
        "${PROJECT_SOURCE_DIR}/adapters/desktop/mir_librosa_native/src")
endif()
if(TARGET mir_silvet_chordino_native AND TARGET mir_reference_native_registry)
    add_mir_observer(mir_e_typed_observer silvet/typed_observer.cpp mir_reference_native_registry
        mir_native_fourier_backend mir_native_pocketfft_service mir_silvet_ports)
    add_mir_observer(mir_e_observer silvet/native_observer.cpp mir_chordino_ports
        mir_silvet_ports mir_native_pocketfft_service)
endif()

function(add_mir_original_test name target)
    add_test(NAME "${name}" COMMAND ${target} ${ARGN})
    set_tests_properties("${name}" PROPERTIES LABELS "numeric;mir;dsp;audit;original" TIMEOUT 90)
endfunction()

if(WIN32 AND TARGET mir_aubio_ports AND TARGET rhythm_reference_ports AND TARGET mir_native_fourier_backend
   AND MIR_AUBIO_ORIGINAL_SOURCE_ROOT)
    foreach(check IN ITEMS precision whitening onset)
        add_executable(mir_source_${check}_tests "${mir_oracle_source}/aubio/mir_source_${check}_tests.cpp")
        target_include_directories(mir_source_${check}_tests PRIVATE "${MIR_AUBIO_ORIGINAL_SOURCE_ROOT}/src")
        target_link_libraries(mir_source_${check}_tests PRIVATE mir_aubio_ports rhythm_reference_ports mir_native_fourier_backend)
        if(NOT MIR_AUBIO_ORIGINAL_LIBRARY)
            # Real source headers suffice for compilation/quality. DLL-backed
            # original-oracle execution remains separately opt-in below.
            set_target_properties(mir_source_${check}_tests PROPERTIES EXCLUDE_FROM_ALL TRUE)
        endif()
    endforeach()
    target_link_libraries(mir_source_precision_tests PRIVATE mir_classical_bindings)
    if(TARGET mir_classical_graph)
        target_compile_definitions(mir_source_precision_tests PRIVATE MIR_AUBIO_SOURCE_PREPARED_ROUTES=1)
        target_include_directories(mir_source_precision_tests PRIVATE "${mir_oracle_support}")
        target_link_libraries(mir_source_precision_tests PRIVATE mir_classical_graph)
        if(MIR_AUBIO_ORIGINAL_LIBRARY)
            add_mir_original_test(mir_aubio_original_prepared_routes mir_source_precision_tests
                "${MIR_AUBIO_ORIGINAL_LIBRARY}" prepared-routes)
            add_mir_original_test(mir_aubio_original_prepared_full_onset_ports mir_source_precision_tests
                "${MIR_AUBIO_ORIGINAL_LIBRARY}" prepared-full-onset-ports)
        endif()
    endif()
    if(MIR_AUBIO_ORIGINAL_LIBRARY)
        add_mir_original_test(mir_aubio_original_registered mir_source_precision_tests "${MIR_AUBIO_ORIGINAL_LIBRARY}" registered)
        add_mir_original_test(mir_aubio_original_registered_statistics mir_source_precision_tests "${MIR_AUBIO_ORIGINAL_LIBRARY}" registered-statistics)
        add_mir_original_test(mir_aubio_original_pitch mir_source_precision_tests "${MIR_AUBIO_ORIGINAL_LIBRARY}")
        add_mir_original_test(mir_aubio_original_spectrum mir_source_precision_tests "${MIR_AUBIO_ORIGINAL_LIBRARY}" spectrum)
        add_mir_original_test(mir_aubio_original_whitening mir_source_whitening_tests "${MIR_AUBIO_ORIGINAL_LIBRARY}")
        add_mir_original_test(mir_aubio_original_spectral_onset mir_source_onset_tests "${MIR_AUBIO_ORIGINAL_LIBRARY}" spectral)
        add_mir_original_test(mir_aubio_original_onset_timing mir_source_onset_tests "${MIR_AUBIO_ORIGINAL_LIBRARY}" timing)
    endif()
endif()
if(TARGET mir_chordino_ports AND TARGET mir_nnls_math AND NNLS_ORIGINAL_ROOT)
    include("${mir_oracle_source}/chordino/original_fixture.cmake")
    mir_prepare_nnls_original("${NNLS_ORIGINAL_ROOT}" mir_pinned_nnls_source)
    add_library(mir_nnls_original_test OBJECT "${mir_pinned_nnls_source}")
    target_include_directories(mir_nnls_original_test PRIVATE "${NNLS_ORIGINAL_ROOT}")
    set_source_files_properties("${mir_pinned_nnls_source}" PROPERTIES LANGUAGE CXX)
    target_compile_definitions(mir_nnls_original_test PRIVATE nnls=original_nnls)
    add_executable(mir_chordino_tests "${mir_oracle_source}/chordino/chordino_tests.cpp" $<TARGET_OBJECTS:mir_nnls_original_test>)
    target_link_libraries(mir_chordino_tests PRIVATE mir_chordino_ports mir_nnls_math)
    add_mir_original_test(mir_chordino_original_nnls_mutation mir_chordino_tests)
endif()

# Offline archive-backed evidence is explicit and independent of the quick suite.
# Both paths are external verified input artifacts, never producer or app dependencies.
set(MIR_EQUIVALENCE_ORACLE_ROOT "" CACHE PATH "Root of retained MIR original source evidence")
set(MIR_EQUIVALENCE_SNAPSHOT "" CACHE FILEPATH "Current source and observer SHA snapshot for MIR equivalence")

function(add_mir_equivalence_case cohort manifest)
    add_test(NAME "mir_equivalence_${cohort}" COMMAND "${Python3_EXECUTABLE}"
        "${mir_oracle_source}/equivalence/run_audit.py" --manifest "${mir_oracle_source}/${manifest}"
        --cohort "${cohort}"
        --oracle-root "${MIR_EQUIVALENCE_ORACLE_ROOT}" --snapshot "${MIR_EQUIVALENCE_SNAPSHOT}"
        --checkout "${PROJECT_SOURCE_DIR}" --output-root "${CMAKE_CURRENT_BINARY_DIR}/mir-equivalence")
    cmake_path(GET CMAKE_CXX_COMPILER PARENT_PATH runtime_bin)
    set_tests_properties("mir_equivalence_${cohort}" PROPERTIES
        LABELS "numeric;mir;audit;original" TIMEOUT 1800
        ENVIRONMENT "MIR_EQUIVALENCE_RUNTIME_BIN=${runtime_bin};MIR_NATIVE_RUNTIME_BIN=${runtime_bin}")
endfunction()

if(MIR_EQUIVALENCE_ORACLE_ROOT AND MIR_EQUIVALENCE_SNAPSHOT)
    add_mir_equivalence_case(classical classical/registered_cases.json)
    add_mir_equivalence_case(classical_registry classical/registry_cases.json)
    add_mir_equivalence_case(classical_controls classical/control_cases.json)
    add_mir_equivalence_case(libxtract_state classical/libxtract_state_cases.json)
    add_mir_equivalence_case(classical_stages classical/stage_registered_cases.json)
    if(TARGET mir_stage_graph_observer)
        add_mir_equivalence_case(graph_stages classical/graph_stage_cases.json)
    endif()
    add_mir_equivalence_case(librosa librosa/registered_cases.json)
    add_mir_equivalence_case(libfmp librosa/registered_libfmp_cases.json)
    add_mir_equivalence_case(cqt_template_pipeline librosa/offline_pipeline.json)
    add_mir_equivalence_case(essentia essentia/registered_cases.json)
    add_mir_equivalence_case(essentia_variants essentia/variant_cases.json)
    add_mir_equivalence_case(essentia_adversarial_variants essentia/variant_adversarial_cases.json)
    add_mir_equivalence_case(essentia_pyin essentia/pyin_cases.json)
    add_mir_equivalence_case(essentia_klapuri essentia/klapuri_cases.json)
    if(TARGET mir_essentia_noise_observer)
        add_mir_equivalence_case(essentia_noise essentia/noise_cases.json)
    endif()
    add_mir_equivalence_case(silvet silvet/registered_cases.json)
    add_mir_equivalence_case(silvet_stages silvet/stage_registered_cases.json)
    add_mir_equivalence_case(silvet_stage_variants silvet/stage_variant_cases.json)
    add_mir_equivalence_case(silvet_stage_extra_variants silvet/stage_variant_extra_cases.json)
    if(TARGET mir_reference_inspect AND TARGET mir_essentia_typed_observer AND
       TARGET mir_reference_soxr_observer AND TARGET mir_e_typed_observer AND
       TARGET mir_source_precision_tests)
        add_test(NAME mir_public_variant_matrix COMMAND "${Python3_EXECUTABLE}"
            "${mir_oracle_source}/equivalence/variant_matrix.py"
            --checkout "${PROJECT_SOURCE_DIR}" --build-dir "${CMAKE_BINARY_DIR}" --ctest "${CMAKE_CTEST_COMMAND}"
            --catalogue-command $<TARGET_FILE:mir_reference_inspect>
            --catalogue-lock "${mir_oracle_source}/equivalence/variant_catalogue.tsv"
            --authority-lock "${mir_oracle_source}/equivalence/variant_authorities.json"
            --oracle-root "${MIR_EQUIVALENCE_ORACLE_ROOT}"
            --output-root "${CMAKE_CURRENT_BINARY_DIR}/mir-equivalence" --require-registration)
        set_tests_properties(mir_public_variant_matrix PROPERTIES LABELS "numeric;mir;audit" TIMEOUT 120)
    endif()
endif()

# The independent Float32 classifier build uses unchanged archived upstream
# translation units and test observer. It has no link to any Barelief DSP target.
if(WIN32 AND MINGW AND MIR_EQUIVALENCE_ORACLE_ROOT AND TARGET mir_rubber_band_float_native_observer)
    set(original_source "${MIR_EQUIVALENCE_ORACLE_ROOT}/mir-retired-worktrees-2026-11-16/oracles/.agent-workspace/mir-original-sources/rubber_band-e4296ac8")
    set(original_observers "${MIR_EQUIVALENCE_ORACLE_ROOT}/mir-f-proof-fixes-handoff-v5/sources/tests/mir_originals")
    file(SHA256 "${original_source}/PIN.json" original_pin_sha)
    file(SHA256 "${original_observers}/rubber_band_original_main.cpp" original_observer_sha)
    if(NOT original_pin_sha STREQUAL "8a5e8903afffe3d0fc1f9ef121c82e860cdaa6dc04b46b02288c0d2dc84bc94e" OR
       NOT original_observer_sha STREQUAL "bd2de81aa9b07d546402f513d789e814af4eef884dfeb3cf0ef9d0f56945b5bd")
        message(FATAL_ERROR "Independent Rubber Band observer source identity changed")
    endif()
    file(READ "${original_source}/PIN.json" original_pin)
    set(original_rubber_units faster/AudioCurveCalculator.cpp faster/PercussiveAudioCurve.cpp
        common/Allocators.cpp common/sysutils.cpp common/Profiler.cpp common/Thread.cpp)
    set(original_rubber_sources)
    foreach(unit IN LISTS original_rubber_units)
        string(JSON expected GET "${original_pin}" files "src/${unit}" sha256)
        file(SHA256 "${original_source}/src/${unit}" actual)
        if(NOT actual STREQUAL expected)
            message(FATAL_ERROR "Independent Rubber Band source identity changed: ${unit}")
        endif()
        list(APPEND original_rubber_sources "${original_source}/src/${unit}")
    endforeach()
    add_executable(mir_rubber_band_float_original_observer EXCLUDE_FROM_ALL
        "${original_observers}/rubber_band_original_main.cpp" ${original_rubber_sources})
    target_include_directories(mir_rubber_band_float_original_observer PRIVATE
        "${original_source}/src" "${original_observers}")
    target_compile_features(mir_rubber_band_float_original_observer PRIVATE cxx_std_20)
    target_compile_definitions(mir_rubber_band_float_original_observer PRIVATE
        PROCESS_SAMPLE_TYPE=float USE_OWN_ALIGNED_MALLOC NDEBUG)
    target_compile_options(mir_rubber_band_float_original_observer PRIVATE -O2 -ffunction-sections -fdata-sections)
    target_link_options(mir_rubber_band_float_original_observer PRIVATE -Wl,--gc-sections)
endif()
