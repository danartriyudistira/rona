# Stages the default showcase project when it exists; silently skips while the demo project
# is being authored/recreated so builds never fail on a missing optional project file.
if(EXISTS "${SRC}")
    get_filename_component(dst_dir "${DST}" DIRECTORY)
    file(MAKE_DIRECTORY "${dst_dir}")
    execute_process(COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${SRC}" "${DST}")
endif()
