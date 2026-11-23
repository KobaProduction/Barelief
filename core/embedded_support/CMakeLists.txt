include("${CMAKE_CURRENT_LIST_DIR}/sources.cmake")
add_library(embedded_support STATIC ${embedded_support_sources})
target_compile_features(embedded_support PUBLIC cxx_std_20)
target_include_directories(embedded_support PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include> $<INSTALL_INTERFACE:include>)
target_link_libraries(embedded_support PUBLIC bdsp_protocol dataflow_runtime portable_control_mapper)
if(PORTABLE_DISABLE_EXCEPTIONS_RTTI AND NOT MSVC)
    target_compile_options(embedded_support PRIVATE -fno-exceptions -fno-rtti)
endif()
