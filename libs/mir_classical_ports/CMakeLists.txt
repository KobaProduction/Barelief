# Local family targets: no installed upstream MIR library dependency.
add_library(mir_aubio_ports STATIC
    src/aubio/aubio_level_lin.cpp
    src/aubio/aubio_miditofreq.cpp
    src/aubio/aubio_unwrap2pi.cpp
    src/aubio/fourier.cpp
    src/aubio/fvec_adapt_thres.cpp
    src/aubio/fvec_add.cpp
    src/aubio/fvec_alpha_norm.cpp
    src/aubio/fvec_alpha_normalise.cpp
    src/aubio/fvec_copy.cpp
    src/aubio/fvec_local_hfc.cpp
    src/aubio/fvec_median.cpp
    src/aubio/fvec_min.cpp
    src/aubio/fvec_min_elem.cpp
    src/aubio/fvec_min_removal.cpp
    src/aubio/fvec_moving_thres.cpp
    src/aubio/fvec_peakpick.cpp
    src/aubio/fvec_quadratic_peak_pos.cpp
    src/aubio/fvec_rev.cpp
    src/aubio/fvec_set_all.cpp
    src/aubio/fvec_sum.cpp
    src/aubio/fvec_weighted_copy.cpp
    src/aubio/fvec_zeros.cpp
    src/aubio/native_buffers.cpp
    src/aubio/notes.cpp
    src/aubio/onset.cpp
    src/aubio/pitch_kernel.cpp
    src/aubio/pitch_pipeline.cpp
    src/aubio/pitchfcomb.cpp
    src/aubio/pitchmcomb.cpp
    src/aubio/pitchschmitt.cpp
    src/aubio/pitchspecacf.cpp
    src/aubio/pitchyin.cpp
    src/aubio/pitchyinfast.cpp
    src/aubio/pitchyinfft.cpp
    src/aubio/spectral.cpp
    src/aubio/statistics.cpp
)
target_include_directories(mir_aubio_ports PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_compile_features(mir_aubio_ports PUBLIC cxx_std_20)
target_link_libraries(mir_aubio_ports PUBLIC rhythm_reference_ports mir_reference_catalogue dsp_kernels PRIVATE mir_aubio_ooura_math)
set_target_properties(mir_aubio_ports PROPERTIES AUTOMOC OFF)
add_library(mir_gist_ports STATIC
    src/gist/CoreFrequencyDomainFeatures.cpp
    src/gist/CoreTimeDomainFeatures.cpp
    src/gist/OnsetDetectionFunction.cpp
    src/gist/pipeline.cpp
    src/gist/WindowFunctions.cpp
    src/gist/Yin.cpp
)
target_include_directories(mir_gist_ports PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_compile_features(mir_gist_ports PUBLIC cxx_std_20)
target_link_libraries(mir_gist_ports PUBLIC mir_reference_catalogue dsp_kernels)
set_target_properties(mir_gist_ports PROPERTIES AUTOMOC OFF)
add_library(mir_libxtract_ports STATIC
    src/libxtract/f0.cpp
    src/libxtract/failsafe_f0.cpp
    src/libxtract/flatness.cpp
    src/libxtract/flatness_db.cpp
    src/libxtract/harmonic_spectrum.cpp
    src/libxtract/hps.cpp
    src/libxtract/lowest_value.cpp
    src/libxtract/mcleod_f0.cpp
    src/libxtract/noisiness.cpp
    src/libxtract/peak_spectrum.cpp
    src/libxtract/pitch_helpers.cpp
    src/libxtract/rolloff.cpp
    src/libxtract/smoothness.cpp
    src/libxtract/spectral_centroid.cpp
    src/libxtract/spectral_entropy.cpp
    src/libxtract/spectral_inharmonicity.cpp
    src/libxtract/spectral_slope.cpp
    src/libxtract/spectral_variance.cpp
    src/libxtract/spectrum_plan.cpp
    src/libxtract/spread.cpp
    src/libxtract/tonality.cpp
    src/libxtract/tristimulus_1.cpp
    src/libxtract/tristimulus_2.cpp
    src/libxtract/tristimulus_3.cpp
    src/libxtract/wavelet.cpp
    src/libxtract/wavelet_f0.cpp
)
target_include_directories(mir_libxtract_ports PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_compile_features(mir_libxtract_ports PUBLIC cxx_std_20)
target_link_libraries(mir_libxtract_ports PUBLIC dsp_kernels PRIVATE mir_xtract_ooura_math)
set_target_properties(mir_libxtract_ports PROPERTIES AUTOMOC OFF)
add_library(mir_rubber_band_ports STATIC
    src/rubber_band/analysis.cpp
)
target_include_directories(mir_rubber_band_ports PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_compile_features(mir_rubber_band_ports PUBLIC cxx_std_20)
target_link_libraries(mir_rubber_band_ports PUBLIC dsp_kernels)
set_target_properties(mir_rubber_band_ports PROPERTIES AUTOMOC OFF)
add_library(mir_classical_ports INTERFACE)
target_link_libraries(mir_classical_ports INTERFACE mir_aubio_ports mir_gist_ports mir_libxtract_ports mir_rubber_band_ports)
