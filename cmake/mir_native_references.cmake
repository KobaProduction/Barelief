# Registered CLI scenarios invoke the actual public executable from the ordinary opt-in test build.
if(BUILD_TESTING)
    add_subdirectory(apps/mir_reference_cli)
else()
    add_subdirectory(apps/mir_reference_cli EXCLUDE_FROM_ALL)
endif()
