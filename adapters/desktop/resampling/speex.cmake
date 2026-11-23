# The host kernel adapters have no Qt or Core dependency.
set(host_resampling "${CMAKE_CURRENT_LIST_DIR}")
add_library(desktop_resampling STATIC
    "${host_resampling}/speex_backend.cpp" "${host_resampling}/speex_bridge.c"
    "${host_resampling}/sinc_backend.cpp" "${host_resampling}/speex_q15_backend.cpp"
    "${host_resampling}/speex_q15_bridge.c")
set_target_properties(desktop_resampling PROPERTIES AUTOMOC OFF)
target_compile_features(desktop_resampling PUBLIC cxx_std_20)
target_compile_definitions(desktop_resampling PRIVATE BARELIEF_SPEEX_Q15_ENABLED=1)
target_include_directories(desktop_resampling PUBLIC
    $<BUILD_INTERFACE:${host_resampling}> $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
target_link_libraries(desktop_resampling PUBLIC dsp_kernels)
install(TARGETS desktop_resampling EXPORT portable_sdk_targets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}")
install(FILES "${host_resampling}/speex_backend.h" "${host_resampling}/sinc_backend.h"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
install(FILES "${host_resampling}/vendor/COPYING"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/PortableDSP/licenses" RENAME SpeexDSP-COPYING)
