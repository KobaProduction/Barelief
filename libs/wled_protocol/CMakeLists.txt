include("${CMAKE_CURRENT_LIST_DIR}/sources.cmake")
add_library(wled_protocol STATIC ${wled_protocol_sources})
target_compile_features(wled_protocol PUBLIC cxx_std_20)
target_include_directories(wled_protocol PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
install(TARGETS wled_protocol EXPORT portable_sdk_targets ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}")
install(DIRECTORY include/ DESTINATION include)
