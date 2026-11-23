add_subdirectory(domain)
add_subdirectory(core)
add_subdirectory(libs/dataflow_runtime)
add_subdirectory(libs/dsp_graph_adapters)
add_subdirectory(adapters/control)
add_subdirectory(adapters/project_storage)
add_subdirectory(libs/mir_graph_adapters)
set(barelief_core_host_targets "")
if(TARGET desktop_resampling)
    add_library(barelief_core_host_dsp STATIC "${PROJECT_SOURCE_DIR}/core/src/host_dsp_profile.cpp")
    set_target_properties(barelief_core_host_dsp PROPERTIES EXPORT_NAME HostDspProfile)
    add_library(BareliefCore::HostDspProfile ALIAS barelief_core_host_dsp)
    target_link_libraries(barelief_core_host_dsp PUBLIC graph_core dataflow_runtime
        PRIVATE dsp_graph_adapters desktop_resampling)
    list(APPEND barelief_core_host_targets barelief_core_host_dsp)
endif()
if(NOT PORTABLE_DISABLE_EXCEPTIONS_RTTI)
    add_subdirectory(libs/mir_native_runtime)
    list(APPEND barelief_core_host_targets mir_native_runtime)
endif()
if(BARELIEF_MIR_NATIVE_REFERENCES)
    if(NOT TARGET mir_native_runtime)
        message(FATAL_ERROR "Core MIR bindings require an exceptions/RTTI host profile")
    endif()
    if(BARELIEF_BUILD_SDK_FOR_QUALITY)
        include("${CMAKE_CURRENT_LIST_DIR}/mir_sdk_providers.cmake")
    endif()
    include("${CMAKE_CURRENT_LIST_DIR}/mir_core_bindings.cmake")
endif()

set(barelief_core_targets graph_core graph_domain domain_model domain_numeric domain_signal domain_music
    dataflow_runtime dsp_graph_adapters portable_control_mapper portable_numeric_control_session
    numeric_array_codec mir_graph_adapters barelief_core_offline_analysis ${barelief_core_host_targets})
if(BARELIEF_BUILD_EMBEDDED_SUPPORT)
    add_subdirectory(core/embedded_support)
    list(APPEND barelief_core_targets embedded_support)
endif()
include("${CMAKE_CURRENT_LIST_DIR}/portable_compile_profile.cmake")
barelief_configure_portable_targets(${barelief_core_targets})
add_library(barelief_core INTERFACE)
set_target_properties(barelief_core PROPERTIES EXPORT_NAME Core)
add_library(BareliefCore::Core ALIAS barelief_core)
target_link_libraries(barelief_core INTERFACE graph_core dataflow_runtime dsp_graph_adapters portable_numeric_control_session)

if(BUILD_BARELIEF_CORE)
    include("${PROJECT_SOURCE_DIR}/adapters/esp_idf/install_core_sources.cmake")
    set(core_config_path "${CMAKE_INSTALL_LIBDIR}/cmake/BareliefCore")
    install(TARGETS barelief_core ${barelief_core_targets} EXPORT barelief_core_targets
        ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}")
    foreach(module IN ITEMS core domain libs/dataflow_runtime libs/dsp_graph_adapters adapters/control libs/mir_graph_adapters)
        install(DIRECTORY "${PROJECT_SOURCE_DIR}/${module}/include/"
            DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}" PATTERN "DEPS" EXCLUDE)
    endforeach()
    if(TARGET mir_native_runtime)
        install(DIRECTORY "${PROJECT_SOURCE_DIR}/libs/mir_native_runtime/include/"
            DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}" PATTERN "DEPS" EXCLUDE)
    endif()
    if(TARGET embedded_support)
        install(DIRECTORY "${PROJECT_SOURCE_DIR}/core/embedded_support/include/"
            DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}" PATTERN "DEPS" EXCLUDE)
    endif()
    install(FILES "${PROJECT_SOURCE_DIR}/adapters/project_storage/include/project_storage/numeric_array_codec.h"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/project_storage")
    include("${CMAKE_CURRENT_LIST_DIR}/install_mir_core.cmake")
    configure_package_config_file("${CMAKE_CURRENT_LIST_DIR}/BareliefCoreConfig.cmake.in"
        "${CMAKE_BINARY_DIR}/BareliefCoreConfig.cmake" INSTALL_DESTINATION "${core_config_path}")
    write_basic_package_version_file("${CMAKE_BINARY_DIR}/BareliefCoreConfigVersion.cmake"
        VERSION "${PROJECT_VERSION}" COMPATIBILITY ExactVersion)
    install(EXPORT barelief_core_targets NAMESPACE BareliefCore:: DESTINATION "${core_config_path}")
    install(FILES "${CMAKE_BINARY_DIR}/BareliefCoreConfig.cmake"
        "${CMAKE_BINARY_DIR}/BareliefCoreConfigVersion.cmake"
        "${CMAKE_CURRENT_LIST_DIR}/CheckArtifactInventory.cmake" DESTINATION "${core_config_path}")
    set(BARELIEF_INVENTORY_PATH "${CMAKE_INSTALL_DATADIR}/BareliefCore/core-inventory.sha256")
    configure_file("${CMAKE_CURRENT_LIST_DIR}/WriteInstallInventory.cmake.in"
        "${CMAKE_BINARY_DIR}/WriteCoreInventory.cmake" @ONLY)
    install(SCRIPT "${CMAKE_BINARY_DIR}/WriteCoreInventory.cmake")
endif()
