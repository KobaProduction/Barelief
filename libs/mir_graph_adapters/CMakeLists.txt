# The dispatcher itself is MIT and does not implicitly link optional families.
add_library(mir_graph_adapters STATIC src/factory.cpp src/profile.cpp src/placement.cpp)
target_include_directories(mir_graph_adapters PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_compile_features(mir_graph_adapters PUBLIC cxx_std_20)
target_link_libraries(mir_graph_adapters PUBLIC
    dataflow_runtime graph_domain signal_contracts mir_reference_catalogue)
set_property(TARGET mir_graph_adapters PROPERTY SPDX_LICENSE_IDENTIFIER "MIT")
