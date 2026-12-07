# Example/startup composition belongs to applications, never to a device adapter.
add_library(desktop_numeric_defaults STATIC
    src/editor_example_graph.cpp
    src/example_builder.cpp
    src/numeric_default_graph.cpp
    src/numeric_reference_beat_graph.cpp
    src/numeric_rhythm_graph.cpp
    src/numeric_music_graph.cpp)
target_sources(desktop_numeric_defaults PRIVATE src/numeric_compact_spectrogram_graph.cpp)
target_sources(desktop_numeric_defaults PRIVATE
    src/numeric_shared_rhythm_frontend.cpp src/numeric_shared_rhythm_observer.cpp src/numeric_streaming_rhythm.cpp)
set_target_properties(desktop_numeric_defaults PROPERTIES
    AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
target_compile_features(desktop_numeric_defaults PUBLIC cxx_std_20)
target_include_directories(desktop_numeric_defaults PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include PRIVATE ${CMAKE_SOURCE_DIR}/adapters/desktop/include)
target_link_libraries(desktop_numeric_defaults PUBLIC graph_application BareliefCore::Core
    PRIVATE application_core_bridge BareliefCore::OfflineAnalysis)
target_sources(desktop_numeric_defaults PRIVATE src/numeric_librosa_rhythm.cpp)
target_sources(desktop_numeric_defaults PRIVATE src/numeric_madmom_unified_graph.cpp)
