# Coordinator may include this from the SDK composition root. Source package
# keeps relative topology so the same component manifest remains usable.
get_filename_component(embedded_source_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
set(embedded_destination "share/PortableDSP/embedded")
foreach(component IN ITEMS bdsp portable_sdk library)
    install(DIRECTORY "${embedded_source_root}/adapters/esp_idf/${component}/"
        DESTINATION "${embedded_destination}/adapters/esp_idf/${component}")
endforeach()
install(FILES "${embedded_source_root}/adapters/esp_idf/cxx_allocation_profile.cmake"
    "${embedded_source_root}/adapters/esp_idf/cxx_allocation_profile.h"
    DESTINATION "${embedded_destination}/adapters/esp_idf")
install(DIRECTORY "${embedded_source_root}/examples/esp32_fft_benchmark/"
    DESTINATION "${embedded_destination}/examples/esp32_fft_benchmark")
foreach(module IN ITEMS libs/signal_contracts libs/bdsp_protocol libs/wled_protocol libs/dsp_kernels)
    install(FILES "${embedded_source_root}/${module}/sources.cmake"
        DESTINATION "${embedded_destination}/${module}")
    foreach(dir IN ITEMS include src)
        install(DIRECTORY "${embedded_source_root}/${module}/${dir}/"
            DESTINATION "${embedded_destination}/${module}/${dir}" PATTERN "DEPS" EXCLUDE)
    endforeach()
endforeach()
# Original licensed ANSI dependency, used only by the ANSI source profile.
install(DIRECTORY "${embedded_source_root}/libs/bdsp_protocol/generated/"
    DESTINATION "${embedded_destination}/libs/bdsp_protocol/generated")
install(DIRECTORY "${embedded_source_root}/libs/bdsp_protocol/vendor/tinycbor/"
    DESTINATION "${embedded_destination}/libs/bdsp_protocol/vendor/tinycbor")
install(DIRECTORY "${embedded_source_root}/libs/bdsp_protocol/vendor/nanopb/"
    DESTINATION "${embedded_destination}/libs/bdsp_protocol/vendor/nanopb"
    PATTERN "generator" EXCLUDE)
install(DIRECTORY "${embedded_source_root}/libs/dsp_kernels/vendor/esp_dsp/"
    DESTINATION "${embedded_destination}/libs/dsp_kernels/vendor/esp_dsp")
install(DIRECTORY "${embedded_source_root}/libs/dsp_kernels/vendor/pocketfft/"
    DESTINATION "${embedded_destination}/libs/dsp_kernels/vendor/pocketfft")
# Keep the documentation topology: the SDK guide links to sibling reference
# and architecture pages, and to the installed examples two levels above it.
install(DIRECTORY "${embedded_source_root}/docs/"
    DESTINATION "${embedded_destination}/docs"
    COMPONENT Documentation
    FILES_MATCHING PATTERN "*.md")
