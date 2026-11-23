include_guard(GLOBAL)

function(barelief_compiler_target out_target)
    set(target "${CMAKE_CXX_COMPILER_TARGET}")
    if(NOT target AND CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|Clang|AppleClang)$")
        execute_process(COMMAND "${CMAKE_CXX_COMPILER}" ${CMAKE_CXX_COMPILER_ARG1} -dumpmachine
            RESULT_VARIABLE target_status OUTPUT_VARIABLE target OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        if(NOT target_status EQUAL 0)
            set(target "")
        endif()
    endif()
    if(NOT target)
        set(target "${CMAKE_SYSTEM_NAME}-${CMAKE_CXX_COMPILER_ARCHITECTURE_ID}")
    endif()
    set(${out_target} "${target}" PARENT_SCOPE)
endfunction()

# Compile in the caller's toolchain and selected configuration. The diagnostic
# carries values observed after including the actual C++ standard library.
function(barelief_observe_cxx_abi out_abi out_error)
    set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
    if(CMAKE_BUILD_TYPE)
        set(CMAKE_TRY_COMPILE_CONFIGURATION "${CMAKE_BUILD_TYPE}")
    endif()
    list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES CMAKE_MSVC_RUNTIME_LIBRARY)
    try_compile(compiled SOURCE_FROM_CONTENT portable-abi.cpp [=[
#include <string>
#if defined(__MINGW32__)
#include <_mingw.h>
#endif

#define BARELIEF_STRINGIFY_IMPL(value) #value
#define BARELIEF_STRINGIFY(value) BARELIEF_STRINGIFY_IMPL(value)

#if defined(__GLIBCXX__)
#define BARELIEF_STDLIB "libstdcxx-" BARELIEF_STRINGIFY(__GLIBCXX__) "-cxx11-" BARELIEF_STRINGIFY(_GLIBCXX_USE_CXX11_ABI)
#if defined(_GLIBCXX_DEBUG)
#define BARELIEF_ITERATOR "-debug"
#else
#define BARELIEF_ITERATOR "-release"
#endif
#elif defined(_LIBCPP_VERSION)
#define BARELIEF_STDLIB "libcxx-" BARELIEF_STRINGIFY(_LIBCPP_VERSION) "-abi-" BARELIEF_STRINGIFY(_LIBCPP_ABI_VERSION)
#define BARELIEF_ITERATOR ""
#elif defined(_MSVC_STL_VERSION)
#define BARELIEF_STDLIB "msvc-" BARELIEF_STRINGIFY(_MSVC_STL_VERSION)
#define BARELIEF_ITERATOR "-iterator-" BARELIEF_STRINGIFY(_ITERATOR_DEBUG_LEVEL)
#else
#error Unsupported C++ standard-library ABI
#endif

#if defined(__MINGW32__)
#if defined(_UCRT)
#define BARELIEF_CRT "mingw-ucrt"
#else
#define BARELIEF_CRT "mingw-msvcrt"
#endif
#elif defined(_MSC_VER)
#if defined(_DLL)
#define BARELIEF_CRT_KIND "dynamic"
#else
#define BARELIEF_CRT_KIND "static"
#endif
#if defined(_DEBUG)
#define BARELIEF_CRT "msvc-" BARELIEF_CRT_KIND "-debug"
#else
#define BARELIEF_CRT "msvc-" BARELIEF_CRT_KIND "-release"
#endif
#elif defined(__GLIBC__)
#define BARELIEF_CRT "glibc"
#else
#define BARELIEF_CRT "system"
#endif

#if defined(__x86_64__) || defined(_M_X64)
#define BARELIEF_ARCH "x86_64"
#elif defined(__i386__) || defined(_M_IX86)
#define BARELIEF_ARCH "x86"
#elif defined(__aarch64__) || defined(_M_ARM64)
#define BARELIEF_ARCH "aarch64"
#elif defined(__arm__) || defined(_M_ARM)
#define BARELIEF_ARCH "arm"
#elif defined(__riscv)
#define BARELIEF_ARCH "riscv" BARELIEF_STRINGIFY(__riscv_xlen)
#else
#define BARELIEF_ARCH "other"
#endif
#pragma message("BARELIEF_PORTABLE_ABI=[" BARELIEF_ARCH "/" BARELIEF_STDLIB BARELIEF_ITERATOR "/" BARELIEF_CRT "]")
int barelief_portable_abi_anchor;
]=] NO_CACHE OUTPUT_VARIABLE output)
    if(NOT compiled OR NOT output MATCHES "BARELIEF_PORTABLE_ABI=\\[([A-Za-z0-9_.+/-]+)\\]")
        set(${out_error} "Could not observe the PortableDSP C++/CRT ABI: ${output}" PARENT_SCOPE)
        return()
    endif()
    set(${out_abi} "${CMAKE_MATCH_1}" PARENT_SCOPE)
    set(${out_error} "" PARENT_SCOPE)
endfunction()

function(barelief_validate_portable_abi out_error)
    barelief_compiler_target(observed_target)
    foreach(pair IN ITEMS
        "CXX_COMPILER_ID;CMAKE_CXX_COMPILER_ID"
        "CXX_COMPILER_VERSION;CMAKE_CXX_COMPILER_VERSION"
        "CXX_COMPILER_TARGET;observed_target"
        "SYSTEM_NAME;CMAKE_SYSTEM_NAME"
        "SYSTEM_PROCESSOR;CMAKE_SYSTEM_PROCESSOR"
        "POINTER_SIZE;CMAKE_SIZEOF_VOID_P")
        list(GET pair 0 field)
        list(GET pair 1 consumer)
        if(NOT "${PortableDSP_${field}}" STREQUAL "${${consumer}}")
            set(${out_error} "PortableDSP ${field} mismatch: SDK '${PortableDSP_${field}}', consumer '${${consumer}}'" PARENT_SCOPE)
            return()
        endif()
    endforeach()
    if(CMAKE_BUILD_TYPE AND PortableDSP_BUILD_TYPE AND NOT CMAKE_BUILD_TYPE STREQUAL PortableDSP_BUILD_TYPE)
        set(${out_error} "PortableDSP BUILD_TYPE mismatch: SDK '${PortableDSP_BUILD_TYPE}', consumer '${CMAKE_BUILD_TYPE}'" PARENT_SCOPE)
        return()
    endif()
    get_property(multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
    if(multi_config)
        foreach(configuration IN LISTS CMAKE_CONFIGURATION_TYPES)
            set(CMAKE_BUILD_TYPE "${configuration}")
            barelief_validate_observed_abi(error)
            if(error)
                set(${out_error} "${configuration}: ${error}" PARENT_SCOPE)
                return()
            endif()
        endforeach()
    else()
        barelief_validate_observed_abi(error)
    endif()
    set(${out_error} "${error}" PARENT_SCOPE)
endfunction()

function(barelief_validate_observed_abi out_error)
    barelief_observe_cxx_abi(observed error)
    if(NOT error AND NOT observed STREQUAL PortableDSP_CXX_ABI)
        set(error "PortableDSP CXX_ABI mismatch: SDK '${PortableDSP_CXX_ABI}', consumer '${observed}'")
    endif()
    set(${out_error} "${error}" PARENT_SCOPE)
endfunction()
