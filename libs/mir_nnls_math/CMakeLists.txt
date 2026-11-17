add_library(mir_nnls_math STATIC src/nnls.cpp src/nnls_in_place.cpp src/nnls_admission.cpp)
target_include_directories(mir_nnls_math PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_compile_features(mir_nnls_math PUBLIC cxx_std_20)
set_property(TARGET mir_nnls_math PROPERTY SPDX_LICENSE_IDENTIFIER "GPL-2.0-or-later")
