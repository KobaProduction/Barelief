# Optional public native MIR adapter support; independent from family algorithms.
add_library(mir_native_binding_support STATIC src/support.cpp src/typed_io.cpp)
target_include_directories(mir_native_binding_support PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_compile_features(mir_native_binding_support PUBLIC cxx_std_20)
target_link_libraries(mir_native_binding_support PUBLIC dataflow_runtime signal_contracts graph_domain)
set_target_properties(mir_native_binding_support PROPERTIES AUTOMOC OFF SPDX_LICENSE_IDENTIFIER "AGPL-3.0-or-later")
