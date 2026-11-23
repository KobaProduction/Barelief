# Explicit source manifest: compile the exact public desktop/host SDK sources
# with the target toolchain. Never link a desktop archive into ESP firmware.
get_filename_component(PORTABLE_SDK_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
foreach(module IN ITEMS libs/signal_contracts libs/wled_protocol libs/bdsp_protocol
    libs/bdsp_protocol/vendor/tinycbor libs/bdsp_protocol/vendor/nanopb libs/dsp_kernels)
    include("${PORTABLE_SDK_ROOT}/${module}/sources.cmake")
endforeach()
set(PORTABLE_SDK_SOURCES ${signal_contracts_sources} ${wled_protocol_sources}
    ${bdsp_protocol_sources} ${tinycbor_runtime_sources} ${nanopb_runtime_sources} ${dsp_kernels_sources})
set(PORTABLE_SDK_INCLUDES
    libs/signal_contracts/include libs/bdsp_protocol/include libs/wled_protocol/include
    libs/dsp_kernels/include)
set(PORTABLE_SDK_PRIVATE_INCLUDES
    libs/bdsp_protocol/vendor/tinycbor/src libs/bdsp_protocol/vendor/tinycbor/include
    libs/bdsp_protocol/vendor/nanopb libs/bdsp_protocol/generated libs/dsp_kernels/vendor/pocketfft)
if(PORTABLE_SDK_ESP_DSP)
    list(APPEND PORTABLE_SDK_SOURCES "${PORTABLE_SDK_ROOT}/libs/dsp_kernels/src/backend_esp_dsp.cpp")
else()
    list(APPEND PORTABLE_SDK_SOURCES "${PORTABLE_SDK_ROOT}/libs/dsp_kernels/src/backend_ansi.cpp")
    set(ansi_root libs/dsp_kernels/vendor/esp_dsp)
    foreach(source IN ITEMS common/misc/dsps_pwroftwo.cpp
        fft/float/dsps_fft2r_fc32_ansi.c fft/float/dsps_fft4r_fc32_ansi.c
        fft/float/dsps_fft2r_bitrev_tables_fc32.c fft/float/dsps_fft4r_bitrev_tables_fc32.c)
        list(APPEND PORTABLE_SDK_SOURCES "${PORTABLE_SDK_ROOT}/${ansi_root}/${source}")
    endforeach()
    # Use ESP-IDF's esp_err/esp_attr/log headers, not the host simulation headers.
    list(APPEND PORTABLE_SDK_PRIVATE_INCLUDES "${ansi_root}/common/include" "${ansi_root}/fft/include")
endif()
list(TRANSFORM PORTABLE_SDK_PRIVATE_INCLUDES PREPEND "${PORTABLE_SDK_ROOT}/")
list(TRANSFORM PORTABLE_SDK_INCLUDES PREPEND "${PORTABLE_SDK_ROOT}/")
