# Keep the same paths as the checked-out components for IDF and host stubs.
set(core_source_destination "${CMAKE_INSTALL_DATADIR}/BareliefCore/embedded")
foreach(module IN ITEMS core domain libs/dataflow_runtime adapters/control
    adapters/project_storage core/embedded_support)
    install(FILES "${PROJECT_SOURCE_DIR}/${module}/sources.cmake"
        DESTINATION "${core_source_destination}/${module}")
    foreach(dir IN ITEMS include src)
        install(DIRECTORY "${PROJECT_SOURCE_DIR}/${module}/${dir}/"
            DESTINATION "${core_source_destination}/${module}/${dir}" PATTERN "DEPS" EXCLUDE)
    endforeach()
endforeach()
foreach(component IN ITEMS barelief_core stream_adapter persistence)
    install(DIRECTORY "${PROJECT_SOURCE_DIR}/adapters/esp_idf/${component}/"
        DESTINATION "${core_source_destination}/adapters/esp_idf/${component}")
endforeach()
install(DIRECTORY "${PROJECT_SOURCE_DIR}/examples/esp32_streamer/"
    DESTINATION "${core_source_destination}/examples/esp32_streamer")
