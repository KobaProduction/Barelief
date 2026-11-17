# Optional host reference runner; the executable links local ports and the shared CBOR codec.
add_executable(mir_reference_inspect
    main.cpp cbor_document.cpp value_codec.cpp runner_request.cpp runner_export.cpp)
target_compile_features(mir_reference_inspect PRIVATE cxx_std_20)
target_link_libraries(mir_reference_inspect PRIVATE
    mir_reference_native_registry tinycbor_runtime)
set_property(TARGET mir_reference_inspect PROPERTY SPDX_LICENSE_IDENTIFIER "AGPL-3.0-or-later")
