# Exercise the real Application targets in a separate project through installed Core.
if(TARGET BareliefApplication::Session AND NOT BARELIEF_BUILD_CORE_FROM_SOURCE)
    string(TOUPPER "${CMAKE_BUILD_TYPE}" configuration)
    set(configuration_flags "${CMAKE_CXX_FLAGS_${configuration}}")
    set(forward_msvc_runtime OFF)
    if(DEFINED CMAKE_MSVC_RUNTIME_LIBRARY)
        set(forward_msvc_runtime ON)
    endif()
    configure_file("${CMAKE_CURRENT_LIST_DIR}/build.cmake.in"
        "${CMAKE_CURRENT_BINARY_DIR}/build-application-consumer.cmake" @ONLY)
    add_test(NAME application_public_consumer COMMAND "${CMAKE_COMMAND}"
        "-DTEST_CONFIG=$<CONFIG>" -P "${CMAKE_CURRENT_BINARY_DIR}/build-application-consumer.cmake")
    set_tests_properties(application_public_consumer PROPERTIES LABELS "application;integration" TIMEOUT 180)
endif()
if(TARGET BareliefApplication::Session)
    add_test(NAME application_product_sdk_boundary COMMAND "${CMAKE_COMMAND}"
        "-DSOURCE_ROOT=${CMAKE_SOURCE_DIR}" -P "${CMAKE_CURRENT_LIST_DIR}/check-product-boundaries.cmake")
    set_tests_properties(application_product_sdk_boundary PROPERTIES LABELS "application;quick;architecture")
endif()
