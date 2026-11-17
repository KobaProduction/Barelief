# Optional source-native AGPL graph composition; never a default MIT SDK link.
add_library(mir_classical_graph STATIC src/plan.cpp src/kernel.cpp src/operation.cpp src/factory.cpp)
target_include_directories(mir_classical_graph PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_link_libraries(mir_classical_graph PUBLIC mir_aubio_ports mir_graph_adapters mir_native_binding_support)
target_compile_features(mir_classical_graph PUBLIC cxx_std_20)
set_target_properties(mir_classical_graph PROPERTIES AUTOMOC OFF SPDX_LICENSE_IDENTIFIER "AGPL-3.0-or-later")
