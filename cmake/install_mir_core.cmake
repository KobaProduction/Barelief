if(NOT BARELIEF_MIR_NATIVE_REFERENCES)
    return()
endif()
add_custom_target(barelief_core_mir ALL)
add_dependencies(barelief_core_mir ${barelief_mir_core_targets})
foreach(target IN LISTS barelief_mir_core_targets)
    target_include_directories(${target} INTERFACE $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
endforeach()
install(TARGETS ${barelief_mir_core_targets} EXPORT barelief_core_mir_targets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}")
install(EXPORT barelief_core_mir_targets NAMESPACE BareliefCore:: DESTINATION "${core_config_path}")
foreach(module IN ITEMS libs/mir_classical_ports/bindings libs/mir_classical_ports/graph
    adapters/desktop/mir_native_binding_support adapters/desktop/mir_librosa_native
    adapters/desktop/mir_libfmp_native adapters/desktop/mir_silvet_chordino adapters/desktop/mir_native_execution)
    install(DIRECTORY "${PROJECT_SOURCE_DIR}/${module}/include/"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}" PATTERN "DEPS" EXCLUDE)
endforeach()
install(FILES "${PROJECT_SOURCE_DIR}/THIRD_PARTY_NOTICES.md"
    "${PROJECT_SOURCE_DIR}/libs/mir_classical_ports/bindings/COPYING"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/BareliefCore/licenses/MIRBindings")
