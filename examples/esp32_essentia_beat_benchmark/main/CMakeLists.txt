idf_component_register(
    SRCS
        "main.cpp" "dsp_bitrev_iram.c"
        "../../../libs/dsp_kernels/src/dsp.cpp"
        "../../../libs/dsp_kernels/src/rfft_split.cpp"
        "../../../libs/dsp_kernels/src/backend_tables.cpp"
        "../../../libs/dsp_kernels/src/backend_esp_dsp.cpp"
        "../../../libs/dsp_kernels/src/fourier_storage.cpp"
        "../../../libs/dsp_kernels/src/prepared_resampler.cpp"
        "../../../libs/dsp_kernels/src/resampling_window.cpp"
        "../../../libs/dsp_kernels/src/recursive_filter.cpp"
        "../../../libs/dsp_kernels/src/spectral_descriptors.cpp"
        "../../../libs/dsp_kernels/src/complex_values.cpp"
        "../../../libs/dsp_kernels/src/temporal_window.cpp"
        "../../../libs/dsp_kernels/src/correlation.cpp"
        "../../../libs/dsp_kernels/src/value_histogram.cpp"
        "../../../libs/rhythm_reference_ports/src/period_beat_tracker.cpp"
        "../../../libs/rhythm_reference_ports/src/beat_tracking_storage.cpp"
        "../../../libs/rhythm_reference_ports/src/period_path.cpp"
        "../../../libs/rhythm_reference_ports/src/renewal_beat_decoder.cpp"
        "../../../libs/rhythm_reference_ports/src/causal_average.cpp"
        "../../../libs/rhythm_reference_ports/src/periodic_comb.cpp"
        "../../../libs/rhythm_reference_ports/src/beat_interval_summary.cpp"
        "../../../libs/rhythm_reference_ports/src/lag_tempo_vote.cpp"
        "../../../adapters/desktop/resampling/speex_bridge.c"
        "../../../adapters/esp_idf/portable_sdk/fft_ae32.S"
        "../../../adapters/esp_idf/portable_sdk/fft4r_rfft_ae32.S"
        "../../../adapters/esp_idf/portable_sdk/fft2r_rfft_ae32.S"
    INCLUDE_DIRS
        "../../../libs/dsp_kernels/include"
        "../../../libs/signal_contracts/include"
        "../../../libs/rhythm_reference_ports/include"
        "../../../adapters/desktop/resampling"
    REQUIRES esp-dsp esp_timer esp_system heap
)
target_compile_features(${COMPONENT_LIB} PRIVATE cxx_std_20)
target_compile_definitions(${COMPONENT_LIB} PRIVATE
    BEAT_COMPACT=${BEAT_COMPACT} BEAT_NOTES=${BEAT_NOTES}
    BEAT_MINIMAL_FLUX=${BEAT_MINIMAL_FLUX}
    SPEEX_FIXED_POINT=1
    PORTABLE_DSP_MAX_FFT_SIZE=4096 DSP_FFT_USE_C_ALIGNED_STORAGE=1
    DSP_FFT_AE32=1 DSP_FFT_EXTRA=1 DSP_FFT_FUSED=1 DSP_RFFT_HOT_IRAM=1
)
target_compile_options(${COMPONENT_LIB} PRIVATE -O2)
# Isolated firmware harness: inherited legacy source has misleading-indentation warnings.
# Keep the repository sources intact; treat this as a build limitation, not quality acceptance.
set_source_files_properties(
    "../../../libs/rhythm_reference_ports/src/beat_tracking_storage.cpp"
    "../../../libs/dsp_kernels/src/prepared_resampler.cpp"
    "../../../libs/dsp_kernels/src/fourier_storage.cpp"
    PROPERTIES COMPILE_OPTIONS "-Wno-error=misleading-indentation")
set_source_files_properties("../../../adapters/desktop/resampling/speex_bridge.c"
    PROPERTIES COMPILE_OPTIONS "-O3;-funroll-loops")
