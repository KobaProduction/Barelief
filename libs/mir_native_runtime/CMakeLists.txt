# Synchronous cold execution only; optional source families are injected explicitly.
add_library(mir_native_runtime STATIC src/value.cpp src/settings.cpp src/validation.cpp src/registry.cpp src/session.cpp)
target_include_directories(mir_native_runtime PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_compile_features(mir_native_runtime PUBLIC cxx_std_20)
target_link_libraries(mir_native_runtime PUBLIC dataflow_runtime signal_contracts mir_reference_catalogue)
set_property(TARGET mir_native_runtime PROPERTY SPDX_LICENSE_IDENTIFIER "MIT")
