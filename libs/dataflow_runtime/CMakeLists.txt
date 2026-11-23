include("${CMAKE_CURRENT_LIST_DIR}/sources.cmake")
add_library(dataflow_runtime STATIC ${dataflow_runtime_sources})
target_include_directories(dataflow_runtime PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
target_compile_features(dataflow_runtime PUBLIC cxx_std_20)
target_link_libraries(dataflow_runtime PUBLIC graph_core dsp_kernels wled_protocol)
