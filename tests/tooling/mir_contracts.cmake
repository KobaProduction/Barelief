if(TARGET mir_silvet_chordino_native)
    add_executable(mir_observer_group_presence_tests "${CMAKE_CURRENT_LIST_DIR}/mir_observer_group_presence_tests.cpp")
    target_include_directories(mir_observer_group_presence_tests PRIVATE
        "${PROJECT_SOURCE_DIR}/tests/dsp/oracles/mir/silvet" "${PROJECT_SOURCE_DIR}/tests/support/mir")
    target_link_libraries(mir_observer_group_presence_tests PRIVATE mir_silvet_chordino_native)
    add_test(NAME mir_observer_group_presence COMMAND mir_observer_group_presence_tests
        "${CMAKE_CURRENT_BINARY_DIR}/mir-observer-presence")
    set_tests_properties(mir_observer_group_presence PROPERTIES
        BARELIEF_TEST_TARGET mir_observer_group_presence_tests LABELS "mir;tooling;component;quick" TIMEOUT 15)
endif()
