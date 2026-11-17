# Explicit optional research composition; never linked by the default SDK.
add_library(mir_chordino_ports STATIC
    src/parameters.cpp src/log_kernel.cpp src/log_spectrum.cpp src/whitening.cpp src/chroma.cpp
    src/chord_dictionary.cpp src/chord_decoder.cpp src/chord_events.cpp src/pipeline.cpp src/spectrum_input.cpp)
target_include_directories(mir_chordino_ports PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_compile_features(mir_chordino_ports PUBLIC cxx_std_20)
target_link_libraries(mir_chordino_ports PUBLIC mir_source_time mir_reference_catalogue PRIVATE mir_nnls_math dsp_kernels)
set_property(TARGET mir_chordino_ports PROPERTY SPDX_LICENSE_IDENTIFIER "GPL-2.0-or-later")
