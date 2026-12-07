include_guard(GLOBAL)

function(barelief_esp_idf_cpp_allocation_options output)
    set(${output} -faligned-new=4
        "SHELL:-include \"${CMAKE_CURRENT_FUNCTION_LIST_DIR}/cxx_allocation_profile.h\"" PARENT_SCOPE)
endfunction()

# ESP-IDF's ordinary allocation guarantees four-byte alignment on this profile.
# Keep the compiler's new-expression/allocator dispatch consistent in every C++
# component, including IDF components that share owning C++ objects with Core.
function(barelief_esp_idf_allocation_profile)
    if(NOT COMMAND idf_build_set_property)
        return() # The host fake-IDF fixture retains its host allocation ABI.
    endif()
    idf_build_get_property(current BARELIEF_CXX_DEFAULT_NEW_ALIGNMENT)
    if(current)
        if(NOT current STREQUAL "4")
            message(FATAL_ERROR "Conflicting ESP C++ allocation profile")
        endif()
        return()
    endif()
    barelief_esp_idf_cpp_allocation_options(options)
    idf_build_set_property(CXX_COMPILE_OPTIONS "${options}" APPEND)
    idf_build_set_property(BARELIEF_CXX_DEFAULT_NEW_ALIGNMENT 4)
endfunction()

function(barelief_esp_idf_cpp_target_allocation_profile target)
    if(NOT COMMAND idf_build_set_property)
        return() # Preserve the fake-IDF fixture's host allocation ABI.
    endif()
    barelief_esp_idf_allocation_profile()
    barelief_esp_idf_cpp_allocation_options(options)
    target_compile_options(${target} PRIVATE ${options})
endfunction()

function(barelief_esp_idf_require_allocation_profile prefix)
    set(profile "${prefix}/share/PortableDSP/esp32/build-profile.txt")
    if(NOT EXISTS "${profile}")
        message(FATAL_ERROR "Installed ESP32 allocation profile is missing")
    endif()
    file(STRINGS "${profile}" alignment REGEX "^cxx_default_new_alignment=")
    if(NOT alignment STREQUAL "cxx_default_new_alignment=4")
        message(FATAL_ERROR "Installed ESP32 allocation profile must declare cxx_default_new_alignment=4")
    endif()
    barelief_esp_idf_allocation_profile()
endfunction()
