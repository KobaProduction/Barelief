include("${CMAKE_CURRENT_LIST_DIR}/sources.cmake")
add_library(application_core_bridge INTERFACE)
target_include_directories(application_core_bridge INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/private")
target_link_libraries(application_core_bridge INTERFACE BareliefCore::Core)

add_library(graph_application STATIC ${graph_application_sources})
target_include_directories(graph_application PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>)
target_compile_features(graph_application PUBLIC cxx_std_20)
target_link_libraries(graph_application PRIVATE application_core_bridge BareliefCore::OfflineAnalysis)
