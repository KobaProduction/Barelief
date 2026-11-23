cmake_minimum_required(VERSION 3.24)
option(PORTABLE_SDK_ESP_DSP "Use the existing optimized ESP-DSP component" ON)
get_filename_component(embedded_core_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(PORTABLE_DSP_SOURCE_ROOT "${embedded_core_root}" CACHE PATH "Location of the portable SDK ESP-IDF sources")
set(EXTRA_COMPONENT_DIRS
    "${PORTABLE_DSP_SOURCE_ROOT}/adapters/esp_idf/bdsp"
    "${PORTABLE_DSP_SOURCE_ROOT}/adapters/esp_idf/portable_sdk"
    "${embedded_core_root}/adapters/esp_idf/barelief_core"
    "${CMAKE_CURRENT_LIST_DIR}/../../adapters/esp_idf/stream_adapter"
    "${CMAKE_CURRENT_LIST_DIR}/../../adapters/esp_idf/persistence")
if(NOT DEFINED ENV{IDF_PATH})
    message(FATAL_ERROR "ESP-IDF is not installed/configured. Configure the host test separately; do not install from this project.")
endif()
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
include("${PORTABLE_DSP_SOURCE_ROOT}/adapters/esp_idf/cxx_allocation_profile.cmake")
barelief_esp_idf_allocation_profile()
idf_build_set_property(PORTABLE_SDK_ESP_DSP "${PORTABLE_SDK_ESP_DSP}")
project(esp32_streamer)
