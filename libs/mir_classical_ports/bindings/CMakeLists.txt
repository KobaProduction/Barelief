# Optional cold source-native family factories, outside the portable DSP kernel targets.
add_library(mir_classical_bindings STATIC src/aubio.cpp src/gist.cpp src/libxtract.cpp src/rubber_band.cpp)
target_include_directories(mir_classical_bindings PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_compile_features(mir_classical_bindings PUBLIC cxx_std_20)
target_link_libraries(mir_classical_bindings PUBLIC mir_native_runtime mir_aubio_ports mir_gist_ports mir_libxtract_ports mir_rubber_band_ports)
set_target_properties(mir_classical_bindings PROPERTIES AUTOMOC OFF SPDX_LICENSE_IDENTIFIER "AGPL-3.0-or-later")
