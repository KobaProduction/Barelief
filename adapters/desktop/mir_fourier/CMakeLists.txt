# Compatibility constructor for users of the shared KISS provider.
add_library(mir_native_fourier_backend STATIC EXCLUDE_FROM_ALL native_kiss_backend.cpp)
target_include_directories(mir_native_fourier_backend
    PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
)
target_compile_features(mir_native_fourier_backend PUBLIC cxx_std_20)
target_link_libraries(mir_native_fourier_backend PUBLIC
    desktop_fourier_backend dsp_kernels mir_reference_catalogue)
set_target_properties(mir_native_fourier_backend PROPERTIES
    AUTOMOC OFF SPDX_LICENSE_IDENTIFIER "GPL-3.0-or-later")

# Separately licensed cold f32/f64 real/complex service. No GPL provider linkage.
add_library(mir_native_pocketfft_service STATIC EXCLUDE_FROM_ALL native_pocketfft_service.cpp)
target_include_directories(mir_native_pocketfft_service PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../../../libs/mir_reference_ports/include>)
target_include_directories(mir_native_pocketfft_service SYSTEM PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/../../../libs/dsp_kernels/vendor/pocketfft)
target_compile_features(mir_native_pocketfft_service PUBLIC cxx_std_20)
set_target_properties(mir_native_pocketfft_service PROPERTIES AUTOMOC OFF SPDX_LICENSE_IDENTIFIER "BSD-3-Clause")
