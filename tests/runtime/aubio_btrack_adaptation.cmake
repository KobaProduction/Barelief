add_executable(aubio_btrack_adaptation_tests EXCLUDE_FROM_ALL
    ${PROJECT_SOURCE_DIR}/tests/runtime/aubio_btrack_adaptation_tests.cpp
    ${PROJECT_SOURCE_DIR}/tests/runtime/aubio_partial_acf_tests.cpp)
target_link_libraries(aubio_btrack_adaptation_tests PRIVATE rhythm_reference_graphs desktop_resampling)
set_target_properties(aubio_btrack_adaptation_tests PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
foreach(area modes boundaries profiles tracking lifecycle acf-plan acf-due acf-progressive)
    add_test(NAME aubio_btrack_adaptation_${area}_tests COMMAND aubio_btrack_adaptation_tests ${area})
    set_tests_properties(aubio_btrack_adaptation_${area}_tests PROPERTIES TIMEOUT 180
        LABELS "numeric;reference;adapted;aubio;btrack;long" BARELIEF_TEST_TARGET aubio_btrack_adaptation_tests)
endforeach()
