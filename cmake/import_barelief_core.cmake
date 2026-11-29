if(BARELIEF_MIR_NATIVE_REFERENCES)
    find_package(BareliefCore "${PROJECT_VERSION}" EXACT CONFIG REQUIRED COMPONENTS MIRBindings)
    if((BARELIEF_MIR_ESSENTIA_REFERENCES AND NOT BareliefCore_HAS_ESSENTIA_BINDINGS) OR
       (NOT BARELIEF_MIR_ESSENTIA_REFERENCES AND BareliefCore_HAS_ESSENTIA_BINDINGS))
        message(FATAL_ERROR "Installed Core Essentia bindings do not match BARELIEF_MIR_ESSENTIA_REFERENCES")
    endif()
else()
    find_package(BareliefCore "${PROJECT_VERSION}" EXACT CONFIG REQUIRED)
endif()
if(NOT BareliefCore_BUILD_ID STREQUAL BARELIEF_BUILD_ID)
    message(FATAL_ERROR "BareliefCore source identity differs from this checkout")
endif()
foreach(target IN ITEMS graph_core graph_domain domain_model domain_numeric domain_signal domain_music
    dataflow_runtime dsp_graph_adapters portable_control_mapper portable_numeric_control_session numeric_array_codec mir_native_runtime mir_graph_adapters embedded_support
    mir_native_binding_support mir_classical_bindings mir_classical_graph
    mir_librosa_native mir_libfmp_native mir_silvet_chordino_native mir_native_publication
    mir_classical_native_registry mir_reference_prepared_operations mir_reference_native_registry mir_essentia_native_execution)
    if(TARGET BareliefCore::${target})
        add_library(${target} ALIAS BareliefCore::${target})
    endif()
endforeach()
string(JSON BARELIEF_IDENTITY_JSON SET "${BARELIEF_IDENTITY_JSON}" coreArtifactSha256
    "\"${BareliefCore_ARTIFACT_SHA256}\"")
set(BARELIEF_LOCAL_CORE_PREFIX "${BareliefCore_PREFIX}" CACHE INTERNAL "Resolved Barelief Core installation")
set(BARELIEF_LOCAL_CORE_INVENTORY "${BareliefCore_ARTIFACT_INVENTORY}" CACHE INTERNAL "Resolved Barelief Core inventory")
file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/build-identity.json" CONTENT "${BARELIEF_IDENTITY_JSON}\n" @ONLY)
