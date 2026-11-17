# Explicit research composition only; no application or portable SDK dependency.
add_library(desktop_fourier_backend STATIC EXCLUDE_FROM_ALL
    kiss_backend.cpp
    ooura_backend.cpp
    vendor/kiss_fft130/kiss_fft.c
    vendor/kiss_fft130/tools/kiss_fftr.c)
set_target_properties(desktop_fourier_backend PROPERTIES
    AUTOMOC OFF C_STANDARD 99 CXX_STANDARD 20
    SPDX_LICENSE_IDENTIFIER "GPL-3.0-or-later")
target_include_directories(desktop_fourier_backend
    PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
    PRIVATE vendor/kiss_fft130 vendor/kiss_fft130/tools)
target_link_libraries(desktop_fourier_backend PUBLIC dsp_kernels
    PRIVATE mir_reference_catalogue mir_aubio_ooura_math)
# Keep the optional provider's C symbols private to this adapter's namespace.
target_compile_definitions(desktop_fourier_backend PRIVATE
    kiss_fft_alloc=barelief_kiss130_fft_alloc
    kiss_fft_stride=barelief_kiss130_fft_stride
    kiss_fft=barelief_kiss130_fft
    kiss_fft_cleanup=barelief_kiss130_fft_cleanup
    kiss_fft_next_fast_size=barelief_kiss130_fft_next_fast_size
    kiss_fftr_alloc=barelief_kiss130_fftr_alloc
    kiss_fftr=barelief_kiss130_fftr
    kiss_fftri=barelief_kiss130_fftri)
if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    target_compile_options(desktop_fourier_backend PRIVATE -fstack-usage)
endif()

# PFFFT math from the pinned SoXR source tree. The provider implements the
# existing FourierBackend port and can link independently of KISS and Ooura.
add_library(desktop_pffft_backend STATIC EXCLUDE_FROM_ALL pffft/backend.cpp)
target_include_directories(desktop_pffft_backend PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>)
target_compile_features(desktop_pffft_backend PUBLIC cxx_std_20)
target_link_libraries(desktop_pffft_backend PUBLIC dsp_kernels)
set_target_properties(desktop_pffft_backend PROPERTIES AUTOMOC OFF SPDX_LICENSE_IDENTIFIER "BSD-3-Clause AND LGPL-2.1-or-later")

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(desktop_pffft_backend PRIVATE -fno-fast-math -ffp-contract=off)
endif()
if(BUILD_QUALITY_HEADER_AUDIT)
    add_library(quality_fourier_headers OBJECT "${PROJECT_SOURCE_DIR}/tools/quality/fourier_headers.cpp")
    target_link_libraries(quality_fourier_headers PRIVATE desktop_fourier_backend)
    set_target_properties(quality_fourier_headers PROPERTIES AUTOMOC OFF CXX_STANDARD 20)
endif()
