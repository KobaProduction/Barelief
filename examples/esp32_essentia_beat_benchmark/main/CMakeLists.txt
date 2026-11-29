idf_component_register(
    SRCS "main.cpp" "../../../adapters/desktop/resampling/speex_bridge.c"
    PRIV_INCLUDE_DIRS "../../../adapters/desktop/resampling"
    REQUIRES portable_sdk esp_timer esp_system heap
)
if(CMAKE_BUILD_EARLY_EXPANSION)
    return()
endif()

idf_component_get_property(portable_sdk_library portable_sdk COMPONENT_LIB)
add_library(dsp_kernels ALIAS ${portable_sdk_library})
add_subdirectory("../../../libs/rhythm_reference_ports" rhythm_reference_ports EXCLUDE_FROM_ALL)
target_link_libraries(${COMPONENT_LIB} PRIVATE rhythm_probabilistic_reference)

target_compile_features(${COMPONENT_LIB} PRIVATE cxx_std_20)
target_compile_definitions(${COMPONENT_LIB} PRIVATE
    BEAT_COMPACT=${BEAT_COMPACT}
    BEAT_NOTES=${BEAT_NOTES}
    BEAT_MINIMAL_FLUX=${BEAT_MINIMAL_FLUX}
    SPEEX_FIXED_POINT=1
)
target_compile_options(${COMPONENT_LIB} PRIVATE -O2)
set_source_files_properties("../../../adapters/desktop/resampling/speex_bridge.c"
    PROPERTIES COMPILE_OPTIONS "-O3;-funroll-loops")
