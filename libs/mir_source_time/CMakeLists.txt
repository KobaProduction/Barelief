add_library(mir_source_time INTERFACE)
target_include_directories(mir_source_time INTERFACE $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_compile_features(mir_source_time INTERFACE cxx_std_20)
set_property(TARGET mir_source_time PROPERTY SPDX_LICENSE_IDENTIFIER "MIT")
