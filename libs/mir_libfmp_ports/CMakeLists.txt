add_library(mir_libfmp_ports STATIC
    src/normalization.cpp src/templates.cpp src/transitions.cpp
    src/viterbi.cpp src/chord_pipeline.cpp)
target_include_directories(mir_libfmp_ports PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_compile_features(mir_libfmp_ports PUBLIC cxx_std_20)
target_link_libraries(mir_libfmp_ports PRIVATE dsp_kernels)
