include("${CMAKE_CURRENT_LIST_DIR}/sources.cmake")
add_library(domain_model STATIC ${domain_model_sources})
add_library(domain_numeric STATIC ${domain_numeric_sources})
add_library(domain_signal STATIC ${domain_signal_sources})
add_library(domain_music STATIC ${domain_music_sources})
add_library(graph_domain STATIC ${graph_domain_sources})
foreach(module IN ITEMS domain_model domain_numeric domain_signal domain_music graph_domain)
    target_include_directories(${module} PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>)
    target_compile_features(${module} PUBLIC cxx_std_20)
endforeach()
# The parameter registry calls numeric catalogs; declare the existing static
# link component centrally so every consumer gets CMake archive rescanning.
target_link_libraries(domain_model PUBLIC signal_contracts PRIVATE domain_numeric)
target_link_libraries(domain_numeric PUBLIC domain_model PRIVATE dsp_kernels)
target_link_libraries(domain_signal PUBLIC domain_model PRIVATE window_math)
target_link_libraries(domain_music PUBLIC domain_model domain_signal)
target_link_libraries(graph_domain PUBLIC domain_model domain_numeric domain_signal domain_music)
