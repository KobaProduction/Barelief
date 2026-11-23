include("${CMAKE_CURRENT_LIST_DIR}/sources.cmake")
add_library(signal_contracts STATIC ${signal_contracts_sources})
target_compile_features(signal_contracts PUBLIC cxx_std_20)
target_include_directories(signal_contracts PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
install(TARGETS signal_contracts EXPORT portable_sdk_targets ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}")
install(DIRECTORY include/ DESTINATION include)
