# Qt-facing Application session contract shared by local and remote clients.
add_library(qt_engine_ports STATIC ../../application/src/editor_session.cpp)
add_library(BareliefApplication::Session ALIAS qt_engine_ports)
target_include_directories(qt_engine_ports PUBLIC "${CMAKE_CURRENT_LIST_DIR}/../../application/qt/include")
target_link_libraries(qt_engine_ports PUBLIC Qt6::Core Qt6::Network graph_application
    PRIVATE application_core_bridge numeric_array_codec)
