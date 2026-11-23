include("${CMAKE_CURRENT_LIST_DIR}/sources.cmake")
add_library(graph_core STATIC ${graph_core_sources})
target_include_directories(graph_core PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
target_compile_features(graph_core PUBLIC cxx_std_20)
target_link_libraries(graph_core PUBLIC graph_domain PRIVATE dsp_kernels wled_protocol)

add_library(barelief_core_offline_analysis STATIC
    src/offline_profiles.cpp src/offline_processing.cpp src/preset_configuration.cpp)
set_target_properties(barelief_core_offline_analysis PROPERTIES EXPORT_NAME OfflineAnalysis)
add_library(BareliefCore::OfflineAnalysis ALIAS barelief_core_offline_analysis)
target_include_directories(barelief_core_offline_analysis PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_compile_features(barelief_core_offline_analysis PUBLIC cxx_std_20)
target_link_libraries(barelief_core_offline_analysis PRIVATE dsp_kernels)
if(TARGET desktop_resampling)
    target_link_libraries(barelief_core_offline_analysis PRIVATE desktop_resampling)
    target_compile_definitions(barelief_core_offline_analysis PRIVATE BARELIEF_OFFLINE_HOST_RESAMPLER=1)
endif()
