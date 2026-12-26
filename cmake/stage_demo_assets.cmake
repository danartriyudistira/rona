# Stages the default/demo asset folder into the app resources (resources/demo) so it is
# installed inside the app bundle/installer instead of as a separate folder.
if(IS_DIRECTORY "${SRC}")
    file(MAKE_DIRECTORY "${DST}")
    execute_process(COMMAND "${CMAKE_COMMAND}" -E copy_directory "${SRC}" "${DST}")
endif()
