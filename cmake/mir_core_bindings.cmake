add_subdirectory(adapters/desktop/mir_native_binding_support EXCLUDE_FROM_ALL)
add_subdirectory(libs/mir_classical_ports/bindings EXCLUDE_FROM_ALL)
add_subdirectory(libs/mir_classical_ports/graph EXCLUDE_FROM_ALL)
add_subdirectory(adapters/desktop/mir_librosa_native EXCLUDE_FROM_ALL)
add_subdirectory(adapters/desktop/mir_libfmp_native EXCLUDE_FROM_ALL)
add_subdirectory(adapters/desktop/mir_silvet_chordino EXCLUDE_FROM_ALL)
add_subdirectory(adapters/desktop/mir_native_execution EXCLUDE_FROM_ALL)
# Core owns typed MIR sessions and graph bindings. Their numerical providers
# are supplied by the installed SDK or the developer quality context.
set(barelief_mir_core_targets mir_native_binding_support mir_classical_bindings mir_classical_graph
    mir_librosa_native mir_libfmp_native mir_silvet_chordino_native mir_native_publication
    mir_classical_native_registry mir_reference_prepared_operations mir_reference_native_registry)
if(TARGET mir_essentia_native_execution)
    list(APPEND barelief_mir_core_targets mir_essentia_native_execution)
endif()
