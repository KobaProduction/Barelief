include_guard(GLOBAL)

# Names follow the existing desktop case convention.
function(mir_add_cases target labels timeout)
    string(REGEX REPLACE "_tests$" "" suite "${target}")
    foreach(mode IN LISTS ARGN)
        string(REPLACE "-" "_" check "${mode}")
        set(name "${suite}_${check}")
        add_test(NAME "${name}" COMMAND ${target} "--${mode}")
        set_tests_properties("${name}" PROPERTIES BARELIEF_TEST_TARGET "${target}" LABELS "${labels}" TIMEOUT "${timeout}")
    endforeach()
endfunction()
