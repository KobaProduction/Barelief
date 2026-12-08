if(TARGET mir_reference_inspect)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        foreach(mode IN ITEMS catalogue-and-description complex-nd ragged-and-none reset-eof-events
                              recreated-batch request-errors export-replacement)
            string(REPLACE "-" "_" check "${mode}")
            set(test "mir_reference_cli_${check}")
            add_test(NAME "${test}" COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_LIST_DIR}/mir_reference_cli_tests.py" $<TARGET_FILE:mir_reference_inspect> "${mode}")
            set_tests_properties("${test}" PROPERTIES LABELS "mir;platform;integration;cli" TIMEOUT 30
                BARELIEF_TEST_TARGET mir_reference_inspect)
        endforeach()
    endif()
endif()
