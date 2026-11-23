include(FetchContent)
set(BARELIEF_BDSP_REVISION "2c68056dfaeffba2f34fc64eee9bc9e331e83c7c")
set(BDSP_INSTALL ON CACHE BOOL "Install transport-neutral BDSP dependency" FORCE)
FetchContent_Declare(BDSP
    GIT_REPOSITORY https://github.com/KobaProduction/BDSP.git
    GIT_TAG "${BARELIEF_BDSP_REVISION}")
FetchContent_MakeAvailable(BDSP)
execute_process(COMMAND git -C "${bdsp_SOURCE_DIR}" rev-parse HEAD
    OUTPUT_VARIABLE bdsp_revision OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE bdsp_result)
execute_process(COMMAND git -C "${bdsp_SOURCE_DIR}" status --porcelain
    OUTPUT_VARIABLE bdsp_dirty OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE bdsp_status)
if(NOT bdsp_result EQUAL 0 OR NOT bdsp_status EQUAL 0 OR bdsp_dirty
   OR NOT bdsp_revision STREQUAL BARELIEF_BDSP_REVISION)
    message(FATAL_ERROR "PortableDSP requires clean BDSP sources at ${BARELIEF_BDSP_REVISION}")
endif()
include("${CMAKE_CURRENT_LIST_DIR}/esp32_sdk.cmake")

add_subdirectory(libs/signal_contracts)
add_subdirectory(libs/wled_protocol)
add_subdirectory(libs/bdsp_protocol)
add_subdirectory(libs/dsp_kernels)
if(NOT BUILD_DSP_ONLY AND NOT PORTABLE_DISABLE_EXCEPTIONS_RTTI)
    include("${PROJECT_SOURCE_DIR}/adapters/desktop/resampling/speex.cmake")
endif()
add_subdirectory(libs/mir_reference_ports)
install(TARGETS mir_reference_catalogue EXPORT portable_sdk_targets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}")
install(FILES "${PROJECT_SOURCE_DIR}/libs/mir_reference_ports/include/mir_reference_ports/source_catalogue.h"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/mir_reference_ports")
add_library(window_math INTERFACE)
target_include_directories(window_math INTERFACE
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/libs/dsp_kernels/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
install(TARGETS window_math EXPORT portable_sdk_targets)
include("${CMAKE_CURRENT_LIST_DIR}/portable_compile_profile.cmake")
barelief_configure_portable_targets(signal_contracts wled_protocol bdsp_protocol dsp_kernels dsp BDSP)

if(PORTABLE_SDK_MIR_REFERENCES)
    include("${CMAKE_CURRENT_LIST_DIR}/portable_sdk_mir.cmake")
endif()
include("${PROJECT_SOURCE_DIR}/adapters/esp_idf/install_sources.cmake")
set(sdk_config_path "${CMAKE_INSTALL_LIBDIR}/cmake/PortableDSP")
include("${CMAKE_CURRENT_LIST_DIR}/PortableDSPAbi.cmake")
barelief_observe_cxx_abi(PORTABLE_DSP_CXX_ABI portable_abi_error)
if(portable_abi_error)
    message(FATAL_ERROR "${portable_abi_error}")
endif()
barelief_compiler_target(PORTABLE_DSP_COMPILER_TARGET)
configure_package_config_file("${CMAKE_CURRENT_LIST_DIR}/PortableDSPConfig.cmake.in"
    "${CMAKE_BINARY_DIR}/PortableDSPConfig.cmake" INSTALL_DESTINATION "${sdk_config_path}")
write_basic_package_version_file("${CMAKE_BINARY_DIR}/PortableDSPConfigVersion.cmake"
    VERSION "${PROJECT_VERSION}" COMPATIBILITY SameMajorVersion)
configure_file("${CMAKE_CURRENT_LIST_DIR}/PortableDSPProfile.cmake.in"
    "${CMAKE_BINARY_DIR}/PortableDSPProfile.cmake" @ONLY)
install(EXPORT portable_sdk_targets NAMESPACE PortableDSP:: DESTINATION "${sdk_config_path}")
install(FILES "${CMAKE_BINARY_DIR}/PortableDSPConfig.cmake"
    "${CMAKE_BINARY_DIR}/PortableDSPConfigVersion.cmake"
    "${CMAKE_BINARY_DIR}/PortableDSPProfile.cmake" "${CMAKE_CURRENT_LIST_DIR}/CheckArtifactInventory.cmake"
    "${CMAKE_CURRENT_LIST_DIR}/PortableDSPAbi.cmake"
    DESTINATION "${sdk_config_path}")
set(BARELIEF_INVENTORY_PATH "${CMAKE_INSTALL_DATADIR}/PortableDSP/sdk-inventory.sha256")
configure_file("${CMAKE_CURRENT_LIST_DIR}/WriteInstallInventory.cmake.in"
    "${CMAKE_BINARY_DIR}/WriteSDKInventory.cmake" @ONLY)
install(SCRIPT "${CMAKE_BINARY_DIR}/WriteSDKInventory.cmake")
