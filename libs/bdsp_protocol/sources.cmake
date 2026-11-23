set(bdsp_protocol_sources
    "${CMAKE_CURRENT_LIST_DIR}/src/byte_stream.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/src/stream_fragments.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/src/numeric_data_message.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/src/numeric_data_codec.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/src/numeric_control_message.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/src/numeric_control_codec.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/generated/numeric_control.pb.c")
