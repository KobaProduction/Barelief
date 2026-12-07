# Opt-in offline measurement composition. Uses the production graph and decoder;
# no audio device, GUI, alternate executor or DSP implementation.
add_library(rhythm_replay_support STATIC
    src/replay.cpp src/beat_comparison.cpp src/observations.cpp src/output.cpp src/tempograms.cpp src/tempo_candidates.cpp src/reference_recording.cpp
    src/window_timing.cpp src/streaming_ingress_ledger.cpp src/streaming_timing_adapter.cpp src/streaming_pcm_cohort.cpp
    src/streaming_pcm_evidence.cpp src/streaming_pcm_evidence_json.cpp src/streaming_energy_phase.cpp src/streaming_retry_diagnostics.cpp
    src/streaming_capacity.cpp src/streaming_capacity_report.cpp)
set_target_properties(rhythm_replay_support PROPERTIES AUTOMOC OFF)
target_include_directories(rhythm_replay_support PUBLIC include PRIVATE src)
target_compile_features(rhythm_replay_support PUBLIC cxx_std_20)
target_link_libraries(rhythm_replay_support PUBLIC Qt6::Core signal_contracts PRIVATE
    desktop_analysis desktop_source_formats desktop_numeric_defaults
    dataflow_runtime desktop_compute_workers desktop_numeric_dsp desktop_resampling graph_document_adapter rhythm_process_resources)
add_executable(rhythm_replay EXCLUDE_FROM_ALL src/main.cpp)
target_link_libraries(rhythm_replay PRIVATE rhythm_replay_support)
deploy_desktop_runtime(rhythm_replay)
