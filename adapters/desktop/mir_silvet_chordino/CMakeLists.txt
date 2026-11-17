# Optional GPL research composition only, never a transitive default SDK dependency.
add_library(mir_silvet_chordino_native STATIC settings.cpp pipeline.cpp factory.cpp schema.cpp silvet_stages.cpp chordino_stages.cpp)
target_include_directories(mir_silvet_chordino_native PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_compile_features(mir_silvet_chordino_native PUBLIC cxx_std_20)
target_link_libraries(mir_silvet_chordino_native PUBLIC mir_native_runtime mir_silvet_ports mir_chordino_ports mir_nnls_math)
set_property(TARGET mir_silvet_chordino_native PROPERTY SPDX_LICENSE_IDENTIFIER "GPL-2.0-or-later")
