add_library(desktop_wire_bridge INTERFACE)
target_include_directories(desktop_wire_bridge INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/private")
target_link_libraries(desktop_wire_bridge INTERFACE application_core_bridge)

add_library(graph_document_adapter STATIC src/numeric_project_document.cpp)
target_compile_definitions(graph_document_adapter PRIVATE BARELIEF_DEV_TELEMETRY=$<BOOL:${BARELIEF_DEV_TELEMETRY}>)
target_include_directories(graph_document_adapter PUBLIC include)
target_link_libraries(graph_document_adapter PUBLIC graph_application project_storage Qt6::Core BareliefCore::Core
    PRIVATE application_core_bridge numeric_array_codec)
add_library(desktop_source_formats STATIC runtime/src/numeric_source_format.cpp)
target_include_directories(desktop_source_formats PUBLIC include)
target_link_libraries(desktop_source_formats PUBLIC graph_application Qt6::Core BareliefCore::Core
    PRIVATE application_core_bridge)
if(NOT TARGET desktop_resampling)
    message(FATAL_ERROR "The desktop build requires a PortableDSP host resampler profile")
endif()
install(FILES resampling/vendor/COPYING DESTINATION share/licenses/Barelief RENAME SpeexDSP-COPYING)
install(FILES ${PROJECT_SOURCE_DIR}/packaging/licenses/libsamplerate.txt DESTINATION share/licenses/Barelief)
