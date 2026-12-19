# check_shell_hints(<when> <output> <expected path> <prefix>...): the commands that the output of a check suggests and
# that start with one of the prefixes (such as "sudo rm -r") are valid shell syntax and name exactly the expected path
# when they are run (see check-shell-hints.sh, which needs bash); the output is written to a file in ${WORK}
#
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

set(QORE_JNI_CHECK_SHELL_HINTS "${CMAKE_CURRENT_LIST_DIR}/check-shell-hints.sh")

# a path with a space and a single quote, which the suggested commands must quote
set(QORE_JNI_HINT_DIR_NAME "a dir with 'quotes'")

function(check_shell_hints _when _output _path)
    find_program(_bash NAMES bash)
    if(NOT _bash)
        message(FATAL_ERROR "${_when}: bash is needed to check the suggested commands")
    endif()
    string(MAKE_C_IDENTIFIER "${_when}" _name)
    set(_file "${WORK}/hints-${_name}.txt")
    file(WRITE "${_file}" "${_output}")
    execute_process(COMMAND "${_bash}" "${QORE_JNI_CHECK_SHELL_HINTS}" "${_file}" "${_path}" ${ARGN}
        RESULT_VARIABLE _rc OUTPUT_VARIABLE _result ERROR_VARIABLE _result)
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "${_when}: the suggested commands do not name exactly '${_path}' (${_rc}):\n${_result}\n"
            "the output was:\n${_output}")
    endif()
endfunction()
