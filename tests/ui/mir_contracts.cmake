if(TARGET numeric_project_document_tests AND TARGET mir_reference_prepared_operations)
    mir_add_cases(numeric_project_document_tests "numeric;mir;runtime;integration;project" 20 mir-project-roundtrip)
endif()

if(TARGET numeric_editor_action_tests AND TARGET mir_reference_prepared_operations AND BARELIEF_RHYTHM_REFERENCE_GUI)
    mir_add_cases(numeric_editor_action_tests "numeric;mir;ui;integration" 45 mir-catalogue)
    get_test_property(numeric_editor_action_tests ENVIRONMENT mir_editor_environment)
    set_tests_properties(numeric_editor_action_mir_catalogue PROPERTIES ENVIRONMENT "${mir_editor_environment}")
endif()
