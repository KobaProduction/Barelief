# Source-profile SoXR decimation for the existing finite-window resampler port.
add_library(desktop_soxr_backend STATIC EXCLUDE_FROM_ALL
    soxr/backend.cpp soxr/bessel.cpp soxr/quality.cpp soxr/filter_design.cpp
    soxr/halfband.cpp soxr/dft_decimator.cpp)
target_include_directories(desktop_soxr_backend PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>)
target_compile_features(desktop_soxr_backend PUBLIC cxx_std_20)
target_link_libraries(desktop_soxr_backend PUBLIC dsp_kernels PRIVATE desktop_pffft_backend)
set_target_properties(desktop_soxr_backend PROPERTIES AUTOMOC OFF SPDX_LICENSE_IDENTIFIER "LGPL-2.1-or-later")

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(desktop_soxr_backend PRIVATE -fno-fast-math -ffp-contract=off)
endif()
