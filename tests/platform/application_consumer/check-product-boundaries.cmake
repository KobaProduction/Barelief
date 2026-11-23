# Product Application, platform composition, and presentation source roots.
# Numerical provider targets have their own adapters/desktop siblings. They
# deliberately do not belong to the program-side dependency boundary.
set(product_roots
    application
    presentation/ports
    presentation/qt
    apps/default_graphs
    apps/desktop_core
    apps/desktop_gui
    adapters/desktop/analysis
    adapters/desktop/configuration
    adapters/desktop/include
    adapters/desktop/platform
    adapters/desktop/private
    adapters/desktop/runtime
    adapters/desktop/src
    adapters/esp_idf/stream_adapter
    adapters/esp_idf/persistence
    examples/esp32_streamer/main
)
set(sdk_namespace "signal_contracts|dsp_kernels|bdsp_protocol|wled_protocol|mir_classical_ports|mir_reference_catalogue|BDSP")
set(import_pattern "#[ \t]*include[ \t]*[<\"]((libs/)?(${sdk_namespace})(/|[.])|graph_core/detail/)")
set(symbol_pattern "(^|[^A-Za-z0-9_])(${sdk_namespace})[ \t]*(::|;)")
set(cmake_sdk_target "(PortableDSP::|BDSP::)|[ \t\r\n;](${sdk_namespace}|portable_dsp|window_math)([ \t\r\n;)]|$)")
set(violations "")
foreach(root IN LISTS product_roots)
    file(GLOB_RECURSE sources RELATIVE "${SOURCE_ROOT}"
        "${SOURCE_ROOT}/${root}/*.h" "${SOURCE_ROOT}/${root}/*.hpp"
        "${SOURCE_ROOT}/${root}/*.cc" "${SOURCE_ROOT}/${root}/*.cpp")
    foreach(source IN LISTS sources)
        file(READ "${SOURCE_ROOT}/${source}" content)
        if(content MATCHES "${import_pattern}" OR content MATCHES "${symbol_pattern}")
            string(APPEND violations "\n  ${source}")
        endif()
    endforeach()
    file(GLOB_RECURSE manifests RELATIVE "${SOURCE_ROOT}" "${SOURCE_ROOT}/${root}/CMakeLists.txt")
    foreach(manifest IN LISTS manifests)
        file(READ "${SOURCE_ROOT}/${manifest}" content)
        string(REGEX MATCHALL "target_link_libraries[(][^)]*[)]" direct_links "${content}")
        foreach(link IN LISTS direct_links)
            if(link MATCHES "${cmake_sdk_target}")
                string(APPEND violations "\n  ${manifest}")
                break()
            endif()
        endforeach()
    endforeach()
endforeach()
if(violations)
    message(FATAL_ERROR "Application product sources must access numerical and wire behavior through Core. Direct SDK dependencies or private Core imports:${violations}")
endif()
