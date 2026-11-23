include("${CMAKE_CURRENT_LIST_DIR}/sources.cmake")
add_library(portable_control_mapper STATIC ${portable_control_mapper_sources})
target_include_directories(portable_control_mapper PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
target_compile_features(portable_control_mapper PUBLIC cxx_std_20)
target_link_libraries(portable_control_mapper PUBLIC graph_core bdsp_protocol numeric_array_codec)

add_library(portable_numeric_control_session STATIC ${portable_numeric_control_session_sources})
target_include_directories(portable_numeric_control_session PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
target_compile_features(portable_numeric_control_session PUBLIC cxx_std_20)
target_link_libraries(portable_numeric_control_session PUBLIC
    portable_control_mapper graph_core bdsp_protocol)
