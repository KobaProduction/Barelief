add_library(mir_librosa_ports STATIC
    src/windows.cpp src/window_contract.cpp src/window_spectral.cpp src/window_dpss.cpp src/framing.cpp src/fft_geometry.cpp src/normalization.cpp src/hpss.cpp
    src/yin.cpp src/piptrack.cpp src/beta.cpp src/pyin_observations.cpp
    src/pyin_transition.cpp src/pyin_decoder.cpp src/pyin.cpp
    src/chroma_filters.cpp src/cq_mapping.cpp src/cq_fft_convolution.cpp src/complex_pitch.cpp src/chroma.cpp src/cens.cpp
    src/cens_smoothing.cpp src/tonnetz.cpp src/spectrogram.cpp src/tuning.cpp
    src/wavelet_geometry.cpp src/wavelet_basis.cpp src/cqt_response.cpp src/cqt.cpp src/hybrid_cqt.cpp)
target_include_directories(mir_librosa_ports PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_include_directories(mir_librosa_ports SYSTEM PRIVATE vendor/boost_math/include)
target_compile_features(mir_librosa_ports PUBLIC cxx_std_20)
target_link_libraries(mir_librosa_ports PUBLIC dsp_kernels)
target_compile_definitions(mir_librosa_ports PRIVATE BOOST_MATH_STANDALONE)
if(TARGET mir_reference_catalogue)
    target_link_libraries(mir_librosa_ports PUBLIC mir_reference_catalogue)
endif()
set_property(TARGET mir_librosa_ports PROPERTY SPDX_LICENSE_IDENTIFIER "ISC AND BSL-1.0 AND BSD-3-Clause")
