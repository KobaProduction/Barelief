add_library(mir_librosa_native STATIC
    src/config_values.cpp src/config_pitch.cpp src/config_features.cpp src/config_mapping.cpp
    src/compute_real.cpp src/compute_hpss.cpp src/factory.cpp)
target_include_directories(mir_librosa_native PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_compile_features(mir_librosa_native PUBLIC cxx_std_20)
target_link_libraries(mir_librosa_native PUBLIC mir_librosa_ports mir_native_runtime)
set_property(TARGET mir_librosa_native PROPERTY SPDX_LICENSE_IDENTIFIER "ISC")
