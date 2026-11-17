# Optional GPL research target; default MIT SDK never links this composition.
add_library(mir_silvet_ports STATIC
    src/native_stages.cpp src/Instruments.cpp src/LiveInstruments.cpp src/flatten_dynamics.cpp
    src/em_state.cpp src/em_expectation.cpp src/em_maximisation.cpp src/cq_fourier.cpp
    src/pipeline_lifecycle.cpp src/pipeline_audio.cpp src/pipeline_transcription.cpp
    src/pipeline_preprocessing.cpp src/pipeline_note_tracking.cpp src/pipeline_events.cpp
    src/cq/src/CQKernel.cpp src/cq/src/ConstantQ.cpp src/cq/src/CQSpectrogram.cpp
    src/cq/src/dsp/Resampler.cpp src/cq/src/dsp/KaiserWindow.cpp
    src/cq/src/dsp/SincWindow.cpp src/cq/src/dsp/MathUtilities.cpp)
target_include_directories(mir_silvet_ports PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_include_directories(mir_silvet_ports PRIVATE src src/cq/cq src/cq/src)
target_compile_features(mir_silvet_ports PUBLIC cxx_std_20)
target_link_libraries(mir_silvet_ports PUBLIC mir_source_time mir_reference_catalogue PRIVATE dsp_kernels)
set_property(TARGET mir_silvet_ports PROPERTY SPDX_LICENSE_IDENTIFIER "GPL-2.0-or-later")
