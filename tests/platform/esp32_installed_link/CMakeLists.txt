cmake_minimum_required(VERSION 3.30)
# The ESP-IDF Generic platform uses GNU ld but does not register RESCAN.
set(CMAKE_LINK_GROUP_USING_esp32_rescan_SUPPORTED TRUE)
set(CMAKE_LINK_GROUP_USING_esp32_rescan "LINKER:--start-group" "LINKER:--end-group")
set(COMPONENTS main)
include("$ENV{IDF_PATH}/tools/cmake/project.cmake")
include("${BARELIEF_ESP32_PREFIX}/share/PortableDSP/esp32/cxx_allocation_profile.cmake")
barelief_esp_idf_require_allocation_profile("${BARELIEF_ESP32_PREFIX}")
project(barelief_installed_link)
