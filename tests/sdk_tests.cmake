add_foundation_test(signal_contracts_tests signal_contracts runtime/signal_contracts_tests.cpp)
add_foundation_test(allocation_override_tests signal_contracts runtime/allocation_override_tests.cpp)

add_foundation_test(numeric_contract_tests signal_contracts runtime/numeric_contract_tests.cpp)
add_foundation_test(numeric_frame_gather_tests signal_contracts runtime/numeric_frame_gather_tests.cpp)

add_foundation_test(correlation_tests dsp_kernels dsp/correlation_tests.cpp)
add_foundation_test(tempo_evidence_tests dsp_kernels dsp/tempo_evidence_tests.cpp)
add_foundation_test(madmom_precision_tests dsp_kernels dsp/madmom_precision_tests.cpp)
set_tests_properties(madmom_precision_tests PROPERTIES TIMEOUT 60 LABELS "portable;kernel;reference;regression")

add_foundation_test(rfft_tests dsp_kernels dsp/rfft_tests.cpp)
add_foundation_test(complex_fft_tests dsp_kernels dsp/complex_fft_tests.cpp)

add_foundation_test(fft_table_lifecycle_tests dsp_kernels dsp/fft_table_lifecycle_tests.cpp)
target_sources(fft_table_lifecycle_tests PRIVATE dsp/fft_vendor_memory_probe.c dsp/fft_vendor_memory_probe2.c)
target_link_libraries(fft_table_lifecycle_tests PRIVATE dsp)
include(dsp/fft_size_benchmark.cmake)
add_foundation_test(esp_dsp_dispatch_tests signal_contracts dsp/esp_dsp_dispatch_tests.cpp)
target_sources(esp_dsp_dispatch_tests PRIVATE ${CMAKE_SOURCE_DIR}/libs/dsp_kernels/src/backend_esp_dsp.cpp)
target_include_directories(esp_dsp_dispatch_tests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/dsp/fft_fake_esp_dsp ${CMAKE_SOURCE_DIR}/libs/dsp_kernels/include)
add_foundation_test(musical_features_tests dsp_kernels dsp/musical_features_tests.cpp)
add_foundation_test(frequency_curve_tests dsp_kernels dsp/frequency_curve_tests.cpp)
add_foundation_test(rhythm_kernel_tests dsp_kernels dsp/rhythm_kernel_tests.cpp)
add_foundation_test(rhythm_timing_tests dsp_kernels dsp/rhythm_timing_tests.cpp)
add_foundation_test(onset_tests dsp_kernels dsp/onset_tests.cpp)

add_foundation_test(beat_tracker_tests dsp_kernels dsp/beat_tracker_tests.cpp)

add_foundation_test(onset_fusion_tests dsp_kernels dsp/onset_fusion_tests.cpp)

add_executable(rhythm_parity_driver dsp/rhythm_parity_driver.cpp)
target_link_libraries(rhythm_parity_driver PRIVATE dsp_kernels)
set_target_properties(rhythm_parity_driver PROPERTIES AUTOMOC OFF CXX_STANDARD 20)
find_package(Python3 COMPONENTS Interpreter REQUIRED)
add_test(NAME rhythm_parity COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/dsp/rhythm_parity.py $<TARGET_FILE:rhythm_parity_driver>)
set_tests_properties(rhythm_parity PROPERTIES LABELS "portable;kernel;rhythm" TIMEOUT 180)

if(MSVC)
    target_compile_options(numeric_contract_tests PRIVATE $<$<BOOL:${PORTABLE_DISABLE_EXCEPTIONS_RTTI}>:/GR-> /EHs-c-)
else()
    target_compile_options(numeric_contract_tests PRIVATE -fno-exceptions $<$<BOOL:${PORTABLE_DISABLE_EXCEPTIONS_RTTI}>:-fno-rtti>)
endif()

add_foundation_test(numeric_data_codec_tests bdsp_protocol protocol/numeric_data_codec_tests.cpp)
add_foundation_test(bdsp_protocol_tests bdsp_protocol protocol/bdsp_protocol_tests.cpp)
add_foundation_test(numeric_control_codec_tests bdsp_protocol protocol/numeric_control_codec_tests.cpp)
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_link_options(numeric_control_codec_tests PRIVATE -Wl,--wrap=malloc -Wl,--wrap=calloc -Wl,--wrap=realloc)
endif()
if(MSVC)
    target_compile_options(numeric_control_codec_tests PRIVATE $<$<BOOL:${PORTABLE_DISABLE_EXCEPTIONS_RTTI}>:/GR-> /EHs-c-)
else()
    target_compile_options(numeric_control_codec_tests PRIVATE -fno-exceptions $<$<BOOL:${PORTABLE_DISABLE_EXCEPTIONS_RTTI}>:-fno-rtti>)
endif()
if(MSVC)
    target_compile_options(numeric_data_codec_tests PRIVATE $<$<BOOL:${PORTABLE_DISABLE_EXCEPTIONS_RTTI}>:/GR-> /EHs-c-)
else()
    target_compile_options(numeric_data_codec_tests PRIVATE -fno-exceptions $<$<BOOL:${PORTABLE_DISABLE_EXCEPTIONS_RTTI}>:-fno-rtti>)
endif()
add_foundation_test(stream_fragment_tests bdsp_protocol protocol/stream_fragment_tests.cpp)

add_foundation_test(dsp_kernels_characterization_tests portable_dsp dsp/dsp_kernels_characterization_tests.cpp)
add_foundation_test(dsp_kernels_resource_tests dsp_kernels dsp/dsp_kernels_resource_tests.cpp)
add_foundation_test(scalar_reduce_tests dsp_kernels dsp/scalar_reduce_tests.cpp)
foreach(numeric_test IN ITEMS numeric_conversion_tests numeric_reduction_tests pcm_conversion_tests)
    add_foundation_test(${numeric_test} dsp_kernels dsp/${numeric_test}.cpp)
    if(MSVC)
        target_compile_options(${numeric_test} PRIVATE $<$<BOOL:${PORTABLE_DISABLE_EXCEPTIONS_RTTI}>:/GR-> /EHs-c-)
    else()
        target_compile_options(${numeric_test} PRIVATE -fno-exceptions $<$<BOOL:${PORTABLE_DISABLE_EXCEPTIONS_RTTI}>:-fno-rtti>)
    endif()
endforeach()
add_foundation_test(wled_protocol_tests wled_protocol protocol/wled_protocol_tests.cpp)
# Compile the historical forwarding header without pulling transport sources
# into the pure codec test.
target_include_directories(wled_protocol_tests PRIVATE ${CMAKE_SOURCE_DIR}/libs/bdsp_protocol/include)
if(PORTABLE_DISABLE_EXCEPTIONS_RTTI)
    foreach(helper_test IN ITEMS scalar_reduce_tests wled_protocol_tests)
        if(MSVC)
            target_compile_options(${helper_test} PRIVATE $<$<BOOL:${PORTABLE_DISABLE_EXCEPTIONS_RTTI}>:/GR-> /EHs-c-)
        else()
            target_compile_options(${helper_test} PRIVATE -fno-exceptions $<$<BOOL:${PORTABLE_DISABLE_EXCEPTIONS_RTTI}>:-fno-rtti>)
        endif()
    endforeach()
endif()
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_compile_definitions(dsp_kernels_characterization_tests PRIVATE DSP_KERNELS_WRAP_ALLOCATOR=1)
    target_link_options(dsp_kernels_characterization_tests PRIVATE -Wl,--wrap=malloc -Wl,--wrap=calloc -Wl,--wrap=realloc)
endif()

foreach(test IN ITEMS portable_dsp_tests portable_dsp_backend_tests)
    add_executable(${test} dsp/${test}.cpp)
    target_link_libraries(${test} PRIVATE portable_dsp dsp)
    add_test(NAME ${test} COMMAND ${test})
    set_tests_properties(${test} PROPERTIES LABELS "dsp;quick" TIMEOUT 15)
endforeach()
add_test(NAME esp32_sdk_preflight COMMAND ${CMAKE_COMMAND}
    "-DSDK_ROOT=${CMAKE_SOURCE_DIR}" "-DTEST_BINARY_DIR=${CMAKE_CURRENT_BINARY_DIR}/esp32-preflight"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/platform/esp32_sdk_preflight_tests.cmake")
set_tests_properties(esp32_sdk_preflight PROPERTIES LABELS "sdk;quick" TIMEOUT 10)

if(NOT PORTABLE_DISABLE_EXCEPTIONS_RTTI)
    add_foundation_test(reference_precision_tests dsp_kernels dsp/reference_precision_tests.cpp)
    set_tests_properties(reference_precision_tests PROPERTIES LABELS "numeric;kernel;desktop-reference")
endif()

foreach(kernel_test IN ITEMS rfft_tests complex_fft_tests fft_table_lifecycle_tests
        esp_dsp_dispatch_tests musical_features_tests dsp_kernels_characterization_tests
        dsp_kernels_resource_tests scalar_reduce_tests numeric_conversion_tests
        numeric_reduction_tests pcm_conversion_tests)
    set_property(TEST ${kernel_test} APPEND PROPERTY LABELS kernel)
endforeach()

# These registered invocations use in-memory inputs and deterministic oracles.
set_property(TEST signal_contracts_tests allocation_override_tests numeric_contract_tests
    numeric_frame_gather_tests APPEND PROPERTY LABELS unit contracts)
set_property(TEST correlation_tests tempo_evidence_tests complex_fft_tests fft_table_lifecycle_tests
    esp_dsp_dispatch_tests frequency_curve_tests rhythm_kernel_tests rhythm_timing_tests onset_tests beat_tracker_tests
    onset_fusion_tests dsp_kernels_characterization_tests dsp_kernels_resource_tests scalar_reduce_tests
    numeric_conversion_tests numeric_reduction_tests pcm_conversion_tests APPEND PROPERTY LABELS unit dsp)
set_property(TEST numeric_data_codec_tests numeric_control_codec_tests bdsp_protocol_tests
    stream_fragment_tests wled_protocol_tests APPEND PROPERTY LABELS unit protocol)
set_tests_properties(musical_features_tests rfft_tests PROPERTIES TIMEOUT 60)
add_extended_test_labels(musical_features_tests long)
add_extended_test_labels(rfft_tests long)
set_property(TEST portable_dsp_tests portable_dsp_backend_tests APPEND PROPERTY LABELS kernel)
add_foundation_test(numeric_array_kernel_tests dsp_kernels dsp/numeric_array_kernel_tests.cpp)
set_property(TEST numeric_array_kernel_tests APPEND PROPERTY LABELS kernel dsp unit)
add_foundation_test(resampler_accuracy_tests dsp_kernels dsp/resampler_accuracy_tests.cpp)
set_tests_properties(resampler_accuracy_tests PROPERTIES TIMEOUT 60)
add_extended_test_labels(resampler_accuracy_tests kernel long)
if(TARGET desktop_resampling)
    add_foundation_test(resampling_modes_tests desktop_resampling dsp/resampling_modes_tests.cpp)
    set_tests_properties(resampling_modes_tests PROPERTIES TIMEOUT 60)
    add_extended_test_labels(resampling_modes_tests kernel host long)
endif()
include(dsp/mir_sdk_contracts.cmake)
include(dsp/oracles/mir_contracts.cmake)
get_property(sdk_tests DIRECTORY PROPERTY TESTS)
set_property(TEST ${sdk_tests} APPEND PROPERTY LABELS sdk)
