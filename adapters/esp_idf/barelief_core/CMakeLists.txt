if(CMAKE_BUILD_EARLY_EXPANSION)
    idf_component_register(REQUIRES portable_sdk)
    return()
endif()
get_filename_component(core_root "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
# The device graph profile includes the prepared executor and gateways.
# Optional host offline fitting and reference bindings use separate targets.
set(core_includes)
foreach(module IN ITEMS core core/embedded_support domain libs/dataflow_runtime adapters/control adapters/project_storage)
    include("${core_root}/${module}/sources.cmake")
    list(APPEND core_includes "${core_root}/${module}/include")
endforeach()
idf_component_register(SRCS ${graph_core_sources} ${domain_model_sources} ${domain_numeric_sources}
    ${domain_signal_sources} ${domain_music_sources} ${graph_domain_sources} ${dataflow_runtime_sources}
    ${portable_control_mapper_sources} ${portable_numeric_control_session_sources} ${numeric_array_codec_sources}
    ${embedded_support_sources}
    INCLUDE_DIRS ${core_includes} REQUIRES portable_sdk)
set_target_properties(${COMPONENT_LIB} PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)
target_compile_options(${COMPONENT_LIB} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions;-fno-rtti>)
