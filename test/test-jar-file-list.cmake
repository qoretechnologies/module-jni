# Checks cmake/QoreJniJarFileList.cmake (qore#9532): the list of the files of a directory of classes is sorted by
# bytes, has no directories, and is the same whatever order the files were made in; a jar made from it (when JAR is
# given) has the entries in that order; a name that an argfile would split, a missing directory and an empty one are
# errors.
#
# Run with: cmake -DHELPER=<cmake/QoreJniJarFileList.cmake> -DWORK=<scratch dir> [-DJAR=<jar>]
#     -P test-jar-file-list.cmake
#
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

foreach(_required IN ITEMS HELPER WORK)
    if(NOT DEFINED ${_required})
        message(FATAL_ERROR "${_required} is required")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")

# runs the helper for _dir into _out; it must succeed (or fail with EXPECT_FAILURE); its output is in _log of the
# caller
function(run_list _what _dir _list)
    cmake_parse_arguments(_run "EXPECT_FAILURE" "" "" ${ARGN})
    execute_process(COMMAND ${CMAKE_COMMAND} "-DDIR=${_dir}" "-DOUT=${_list}" -P "${HELPER}"
        RESULT_VARIABLE _rc OUTPUT_VARIABLE _output ERROR_VARIABLE _output)
    if(_run_EXPECT_FAILURE)
        if(_rc EQUAL 0)
            message(FATAL_ERROR "${_what} succeeded, but should have failed:\n${_output}")
        endif()
    elseif(NOT _rc EQUAL 0)
        message(FATAL_ERROR "${_what} failed (${_rc}):\n${_output}")
    endif()
    set(_log "${_output}" PARENT_SCOPE)
endfunction()

# the files, in two orders of making them; an empty directory too
set(_sorted "A.class" "a/B$1.class" "a/B.class" "a/b/C.class" "b/Z.class")
set(_order1 "b/Z.class" "a/b/C.class" "a/B.class" "A.class" "a/B$1.class")
set(_order2 "a/B$1.class" "A.class" "b/Z.class" "a/B.class" "a/b/C.class")
string(REPLACE ";" "\n" _expected "${_sorted}")
string(APPEND _expected "\n")
foreach(_n IN ITEMS 1 2)
    set(_dir "${WORK}/classes${_n}")
    file(MAKE_DIRECTORY "${_dir}/empty/dir")
    foreach(_file IN LISTS _order${_n})
        file(WRITE "${_dir}/${_file}" "${_file}\n")
    endforeach()
    run_list("the list of the files made in order ${_n}" "${_dir}" "${WORK}/list${_n}")
    file(READ "${WORK}/list${_n}" _content)
    if(NOT _content STREQUAL _expected)
        message(FATAL_ERROR "the list of the files made in order ${_n} is:\n${_content}\nnot:\n${_expected}")
    endif()
    if(EXISTS "${WORK}/list${_n}.tmp")
        message(FATAL_ERROR "the temporary list ${WORK}/list${_n}.tmp was left")
    endif()
endforeach()

# a jar made from the list has its entries in that order, after the manifest
if(DEFINED JAR AND NOT JAR STREQUAL "")
    execute_process(COMMAND "${JAR}" cf "${WORK}/test.jar" "@${WORK}/list1" WORKING_DIRECTORY "${WORK}/classes1"
        RESULT_VARIABLE _rc OUTPUT_VARIABLE _output ERROR_VARIABLE _output)
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "jar cf failed (${_rc}):\n${_output}")
    endif()
    execute_process(COMMAND "${JAR}" tf "${WORK}/test.jar" RESULT_VARIABLE _rc OUTPUT_VARIABLE _entries
        ERROR_VARIABLE _error)
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "jar tf failed (${_rc}):\n${_error}")
    endif()
    string(REPLACE "\r" "" _entries "${_entries}")
    if(NOT _entries STREQUAL "META-INF/\nMETA-INF/MANIFEST.MF\n${_expected}")
        message(FATAL_ERROR "the entries of the jar are:\n${_entries}\nnot the manifest and:\n${_expected}")
    endif()
    set(_jar_checked "and a jar made from it has its order")
else()
    set(_jar_checked "(no jar given: the order of a jar was not checked)")
endif()

# errors
file(MAKE_DIRECTORY "${WORK}/space/a")
file(WRITE "${WORK}/space/a/B C.class" "x\n")
run_list("a name with a space" "${WORK}/space" "${WORK}/list-space" EXPECT_FAILURE)
string(REGEX REPLACE "[ \t\r\n]+" " " _flat "${_log}")
string(FIND "${_flat}" "cannot be given in an argfile of jar" _pos)
if(_pos EQUAL -1)
    message(FATAL_ERROR "a name with a space: the error does not say why:\n${_log}")
endif()
if(EXISTS "${WORK}/list-space")
    message(FATAL_ERROR "a name with a space: a list was written")
endif()
run_list("a missing directory" "${WORK}/no-such-dir" "${WORK}/list-missing" EXPECT_FAILURE)
file(MAKE_DIRECTORY "${WORK}/nofiles/dir")
run_list("a directory without files" "${WORK}/nofiles" "${WORK}/list-nofiles" EXPECT_FAILURE)

message(STATUS "the list of the files of a jar is sorted ${_jar_checked}")
