set(desktop_pipeline_sources ${CMAKE_SOURCE_DIR}/adapters/desktop/platform/pipeline/src)
set(desktop_runtime_sources ${CMAKE_SOURCE_DIR}/adapters/desktop/runtime/src)
add_library(desktop_compute_workers STATIC ${desktop_runtime_sources}/compute_workers.cpp)
set_target_properties(desktop_compute_workers PROPERTIES AUTOMOC OFF)
target_include_directories(desktop_compute_workers PUBLIC ${CMAKE_SOURCE_DIR}/adapters/desktop/include)
target_link_libraries(desktop_compute_workers PUBLIC dataflow_runtime qt_engine_ports Qt6::Core)
target_compile_features(desktop_compute_workers PUBLIC cxx_std_20)
add_library(desktop_numeric_dsp STATIC ${desktop_runtime_sources}/numeric_dsp_profile.cpp)
set_target_properties(desktop_numeric_dsp PROPERTIES AUTOMOC OFF)
target_include_directories(desktop_numeric_dsp PUBLIC ${CMAKE_SOURCE_DIR}/adapters/desktop/include)
target_link_libraries(desktop_numeric_dsp PUBLIC dataflow_runtime PRIVATE BareliefCore::HostDspProfile)
add_library(audio_pipeline STATIC ${desktop_runtime_sources}/numeric_engine.cpp ${desktop_pipeline_sources}/audio_source.cpp
    ${desktop_runtime_sources}/numeric_engine_delivery.cpp
    ${desktop_runtime_sources}/numeric_engine_projection.cpp
    ${desktop_runtime_sources}/numeric_engine_ingress.cpp
    ${desktop_runtime_sources}/numeric_engine_staging.cpp
    ${CMAKE_SOURCE_DIR}/adapters/desktop/include/pipeline/audio_source.h
    ${CMAKE_SOURCE_DIR}/adapters/desktop/include/pipeline/numeric_engine.h)
add_library(miniaudio_capture STATIC ${desktop_pipeline_sources}/miniaudio_impl.c)
target_sources(audio_pipeline PRIVATE ${desktop_pipeline_sources}/test_signal.cpp)
set_target_properties(miniaudio_capture PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
target_include_directories(miniaudio_capture SYSTEM PUBLIC ${miniaudio_SOURCE_DIR})
if(WIN32)
    include(${CMAKE_SOURCE_DIR}/cmake/patch_miniaudio_capture.cmake)
    target_include_directories(miniaudio_capture SYSTEM PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/generated)
endif()
target_compile_definitions(miniaudio_capture PUBLIC MA_NO_ENGINE MA_NO_NODE_GRAPH MA_NO_RESOURCE_MANAGER MA_NO_DECODING MA_NO_ENCODING MA_NO_GENERATION)
find_package(Threads REQUIRED)
target_link_libraries(miniaudio_capture PUBLIC Threads::Threads ${CMAKE_DL_LIBS})
if(UNIX AND NOT APPLE)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(PULSE REQUIRED IMPORTED_TARGET libpulse)
    target_link_libraries(audio_pipeline PRIVATE PkgConfig::PULSE)
endif()
target_link_libraries(audio_pipeline PRIVATE miniaudio_capture)
target_link_libraries(audio_pipeline PRIVATE desktop_numeric_dsp)
target_link_libraries(audio_pipeline PRIVATE desktop_wire_bridge)
target_link_libraries(audio_pipeline PUBLIC desktop_source_formats)
if(WIN32)
    target_sources(audio_pipeline PRIVATE ${desktop_pipeline_sources}/default_device_watcher_windows.cpp)
    target_link_libraries(audio_pipeline PRIVATE ole32 uuid)
endif()
target_include_directories(audio_pipeline PUBLIC ${CMAKE_SOURCE_DIR}/adapters/desktop/include)
target_link_libraries(audio_pipeline PUBLIC qt_engine_ports core Qt6::Core Qt6::Network graph_document_adapter dataflow_runtime portable_control_mapper)
target_link_libraries(audio_pipeline PUBLIC aggregator-library)
if(BUILD_QUALITY_HEADER_AUDIT)
    add_library(quality_runtime_headers OBJECT ${CMAKE_SOURCE_DIR}/tools/quality/runtime_headers.cpp)
    target_include_directories(quality_runtime_headers PRIVATE ${desktop_runtime_sources})
    target_link_libraries(quality_runtime_headers PRIVATE audio_pipeline desktop_compute_workers)
    set_target_properties(quality_runtime_headers PROPERTIES AUTOMOC OFF CXX_STANDARD 20)
endif()
add_library(desktop_numeric_remote STATIC ${desktop_runtime_sources}/numeric_remote_endpoint.cpp
    ${desktop_runtime_sources}/numeric_control_server.cpp
    ${CMAKE_SOURCE_DIR}/adapters/desktop/include/control/numeric_remote_endpoint.h
    ${CMAKE_SOURCE_DIR}/adapters/desktop/include/control/numeric_control_server.h)
target_include_directories(desktop_numeric_remote PUBLIC ${CMAKE_SOURCE_DIR}/adapters/desktop/include)
target_link_libraries(desktop_numeric_remote PUBLIC audio_pipeline portable_numeric_control_session core
    graph_document_adapter Qt6::Core Qt6::Network Qt6::SerialPort PRIVATE desktop_wire_bridge)

add_library(desktop_numeric_routing STATIC ${desktop_runtime_sources}/numeric_routing_adapter.cpp
    ${desktop_runtime_sources}/numeric_desktop_host.cpp
    ${CMAKE_SOURCE_DIR}/adapters/desktop/include/control/numeric_desktop_host.h
    ${CMAKE_SOURCE_DIR}/adapters/desktop/include/control/numeric_routing_adapter.h)
target_include_directories(desktop_numeric_routing PUBLIC ${CMAKE_SOURCE_DIR}/adapters/desktop/include)
target_link_libraries(desktop_numeric_routing PUBLIC desktop_numeric_remote aggregator-library PRIVATE desktop_wire_bridge)
