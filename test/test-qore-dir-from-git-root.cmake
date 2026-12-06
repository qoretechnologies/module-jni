# Checks the selection of the Qore build tree of QORE_GIT_ROOT (cmake/QoreDirFromGitRoot.cmake, qore#8631):
# - it stays selected when CMake reconfigures the tree by itself without QORE_GIT_ROOT in the environment (as
#   "sudo make install" does), and the outputs of a rule that runs that Qore's scripts are therefore not deleted as
#   stale
# - it replaces the Qore_DIR-NOTFOUND that a configure that found no Qore left in the cache
# - it never replaces a Qore_DIR that the user gave, also after it selected one itself
# - it is selected again when QORE_GIT_ROOT names another root, stays when that root has no Qore build tree, with a
#   warning, and -UQore_DIR clears it
# - a QORE_GIT_ROOT without a Qore build tree is a warning
#
# Run with: cmake -DHELPER=<cmake/QoreDirFromGitRoot.cmake> -DWORK=<scratch dir> [-DCASE=<n>]
#     -P test-qore-dir-from-git-root.cmake
# CASE runs only the numbered case (1-7) below, the default all of them.
#
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

foreach(_required IN ITEMS HELPER WORK)
    if(NOT DEFINED ${_required})
        message(FATAL_ERROR "${_required} is required")
    endif()
endforeach()

find_program(_make NAMES make gmake)
if(NOT _make)
    message(FATAL_ERROR "the test needs make: the Makefile generator deletes the outputs of changed rules")
endif()

file(REMOVE_RECURSE "${WORK}")

# three Qore installations: the build trees under two roots and an installed one that find_package() finds otherwise
foreach(_qore IN ITEMS git git2 installed)
    if(_qore STREQUAL "git")
        set(_dir "${WORK}/gitroot/qore/build/cmake")
    elseif(_qore STREQUAL "git2")
        set(_dir "${WORK}/gitroot2/qore/build/cmake")
    else()
        set(_dir "${WORK}/prefix/lib/cmake/Qore")
    endif()
    file(MAKE_DIRECTORY "${_dir}")
    file(WRITE "${_dir}/QoreConfig.cmake" "set(QORE_TEST_ORIGIN ${_qore})\n")
    file(WRITE "${_dir}/QoreConfigVersion.cmake"
        "set(PACKAGE_VERSION 3.0.0)\nset(PACKAGE_VERSION_COMPATIBLE TRUE)\n")
endforeach()
# a root without a Qore build tree
file(MAKE_DIRECTORY "${WORK}/emptyroot/qore")

# a project that, like module-jni, puts the Qore found into the rule of a generated file, and whose source
# directory has a CONFIGURE_DEPENDS glob that the build changes
file(MAKE_DIRECTORY "${WORK}/src/jar")
file(WRITE "${WORK}/src/CMakeLists.txt"
    "cmake_minimum_required(VERSION 3.16)\n"
    "project(QoreDirFromGitRoot NONE)\n"
    "include(\"${HELPER}\")\n"
    "find_package(Qore 3.0 REQUIRED CONFIG)\n"
    "file(WRITE \"\${CMAKE_BINARY_DIR}/origin.txt\" \"\${QORE_TEST_ORIGIN}\")\n"
    "file(GLOB _jars CONFIGURE_DEPENDS \"\${CMAKE_SOURCE_DIR}/jar/*.jar\")\n"
    "add_custom_command(OUTPUT \${CMAKE_BINARY_DIR}/out.jar\n"
    "    COMMAND \${CMAKE_COMMAND} -E echo \${QORE_TEST_ORIGIN}\n"
    "    COMMAND \${CMAKE_COMMAND} -E touch \${CMAKE_BINARY_DIR}/out.jar\n"
    "    COMMAND \${CMAKE_COMMAND} -E touch \${CMAKE_SOURCE_DIR}/jar/out.jar)\n"
    "add_custom_target(jars ALL DEPENDS \${CMAKE_BINARY_DIR}/out.jar)\n")

# find_package() searches only the paths that a step gives it, never a Qore installed on the system, nor one that
# the environment of the test names
foreach(_var IN ITEMS QORE_GIT_ROOT Qore_DIR Qore_ROOT QORE_ROOT CMAKE_PREFIX_PATH CMAKE_FIND_ROOT_PATH)
    unset(ENV{${_var}})
endforeach()
set(_hermetic
    -DCMAKE_FIND_USE_PACKAGE_ROOT_PATH=OFF
    -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF
    -DCMAKE_FIND_USE_SYSTEM_PACKAGE_REGISTRY=OFF
    -DCMAKE_FIND_USE_CMAKE_SYSTEM_PATH=OFF
    -DCMAKE_FIND_USE_SYSTEM_ENVIRONMENT_PATH=OFF
    -DCMAKE_FIND_USE_CMAKE_ENVIRONMENT_PATH=OFF)

# runs a command in WORK (or in the directory of CWD), which must succeed (or fail with EXPECT_FAILURE); its output is
# in _out of the caller
function(run_step _what)
    cmake_parse_arguments(_step "EXPECT_FAILURE" "CWD" "" ${ARGN})
    if(NOT _step_CWD)
        set(_step_CWD "${WORK}")
    endif()
    execute_process(COMMAND ${_step_UNPARSED_ARGUMENTS} WORKING_DIRECTORY "${_step_CWD}"
        RESULT_VARIABLE _rc OUTPUT_VARIABLE _output
        ERROR_VARIABLE _output)
    if(_step_EXPECT_FAILURE)
        if(_rc EQUAL 0)
            message(FATAL_ERROR "${_what} succeeded, but should have failed:\n${_output}")
        endif()
    elseif(NOT _rc EQUAL 0)
        message(FATAL_ERROR "${_what} failed (${_rc}):\n${_output}")
    endif()
    set(_out "${_output}" PARENT_SCOPE)
endfunction()

# configures the tree \a _build with QORE_GIT_ROOT=\a _root (none if empty) and the further cmake arguments; with
# EXPECT_FAILURE, the configure must fail; CWD <dir> runs it in that directory
function(configure _what _build _root)
    cmake_parse_arguments(_cfg "EXPECT_FAILURE" "CWD" "" ${ARGN})
    if(_root STREQUAL "")
        set(_env --unset=QORE_GIT_ROOT)
    else()
        set(_env "QORE_GIT_ROOT=${_root}")
    endif()
    set(_expect "")
    if(_cfg_EXPECT_FAILURE)
        set(_expect EXPECT_FAILURE)
    endif()
    if(_cfg_CWD)
        list(APPEND _expect CWD "${_cfg_CWD}")
    endif()
    run_step("${_what}" ${_expect} ${CMAKE_COMMAND} -E env ${_env}
        ${CMAKE_COMMAND} -G "Unix Makefiles" -DCMAKE_MAKE_PROGRAM=${_make} ${_hermetic} ${_cfg_UNPARSED_ARGUMENTS}
        -S "${WORK}/src" -B "${WORK}/${_build}")
    set(_out "${_out}" PARENT_SCOPE)
endfunction()

function(check_origin _when _build _expected)
    file(READ "${WORK}/${_build}/origin.txt" _origin)
    if(NOT _origin STREQUAL _expected)
        message(FATAL_ERROR "${_when}: the Qore used is the ${_origin} one, not the ${_expected} one")
    endif()
endfunction()

# the output of the last step has the text of the further arguments, with any whitespace for a space
function(check_output _when)
    string(CONCAT _expected ${ARGN})
    string(REGEX REPLACE "[ \t\r\n]+" " " _flat "${_out}")
    string(FIND "${_flat}" "${_expected}" _pos)
    if(_pos EQUAL -1)
        message(FATAL_ERROR "${_when}: the output does not have '${_expected}':\n${_out}")
    endif()
endfunction()

foreach(_case RANGE 1 7)
    if(NOT DEFINED CASE OR CASE STREQUAL "" OR CASE EQUAL _case)
        set(_run_${_case} TRUE)
    else()
        set(_run_${_case} FALSE)
    endif()
endforeach()

set(_prefix "-DCMAKE_PREFIX_PATH=${WORK}/prefix")
set(_installed "${WORK}/prefix/lib/cmake/Qore")

# 1. configured and built with QORE_GIT_ROOT
if(_run_1)
    configure("configure" build "${WORK}/gitroot" ${_prefix})
    check_origin("first configure" build git)
    run_step("build" ${CMAKE_COMMAND} -E env "QORE_GIT_ROOT=${WORK}/gitroot"
        ${CMAKE_COMMAND} --build "${WORK}/build")
    if(NOT EXISTS "${WORK}/build/out.jar")
        message(FATAL_ERROR "the build made no out.jar")
    endif()
    # the build put a jar in the source tree, so the next build reconfigures; here without QORE_GIT_ROOT, as the
    # "install" target of "sudo make install" does first; like that target, it builds nothing, so a deleted out.jar
    # is not made again
    run_step("check of the build system without QORE_GIT_ROOT" ${CMAKE_COMMAND} -E env --unset=QORE_GIT_ROOT
        ${_make} -C "${WORK}/build" cmake_check_build_system)
    check_origin("reconfigure without QORE_GIT_ROOT" build git)
    if(NOT EXISTS "${WORK}/build/out.jar")
        message(FATAL_ERROR "the reconfigure without QORE_GIT_ROOT deleted out.jar as the output of a changed rule")
    endif()
    # the user gives another Qore_DIR: it is used, and QORE_GIT_ROOT does not replace it afterwards
    configure("configure with -DQore_DIR after the selection" build "${WORK}/gitroot" "-DQore_DIR=${_installed}")
    check_origin("-DQore_DIR after the selection" build installed)
    configure("reconfigure with QORE_GIT_ROOT after -DQore_DIR" build "${WORK}/gitroot")
    check_origin("reconfigure with QORE_GIT_ROOT after -DQore_DIR" build installed)
    check_output("reconfigure with QORE_GIT_ROOT after -DQore_DIR" "QORE_GIT_ROOT is ignored: Qore_DIR was given")
endif()

# 2. a configure that found no Qore left Qore_DIR-NOTFOUND in the cache; QORE_GIT_ROOT replaces it
if(_run_2)
    configure("configure without any Qore" notfound "" EXPECT_FAILURE)
    configure("configure with QORE_GIT_ROOT after Qore_DIR-NOTFOUND" notfound "${WORK}/gitroot")
    check_origin("configure with QORE_GIT_ROOT after Qore_DIR-NOTFOUND" notfound git)
endif()

# 3. a Qore_DIR that the user gives in the first configure is never replaced
if(_run_3)
    configure("configure with -DQore_DIR and QORE_GIT_ROOT" explicit "${WORK}/gitroot" "-DQore_DIR=${_installed}")
    check_origin("configure with -DQore_DIR and QORE_GIT_ROOT" explicit installed)
    configure("reconfigure with QORE_GIT_ROOT" explicit "${WORK}/gitroot")
    check_origin("reconfigure with QORE_GIT_ROOT" explicit installed)
endif()

# 4. another QORE_GIT_ROOT selects its build tree; one without a build tree keeps the selection, with a warning;
# -UQore_DIR clears the selection
if(_run_4)
    configure("configure with the first root" changed "${WORK}/gitroot" ${_prefix})
    check_origin("configure with the first root" changed git)
    configure("configure with the second root" changed "${WORK}/gitroot2")
    check_origin("configure with the second root" changed git2)
    configure("reconfigure without QORE_GIT_ROOT" changed "")
    check_origin("reconfigure without QORE_GIT_ROOT after the second root" changed git2)
    configure("configure with a root without a Qore build tree" changed "${WORK}/emptyroot")
    check_origin("configure with a root without a Qore build tree" changed git2)
    check_output("configure with a root without a Qore build tree"
        "QORE_GIT_ROOT is '${WORK}/emptyroot', but ${WORK}/emptyroot/qore/build/cmake/QoreConfig.cmake does not exist: "
        "keeping the Qore build tree selected before")
    configure("configure with -UQore_DIR" changed "" -UQore_DIR)
    check_origin("configure with -UQore_DIR" changed installed)
endif()

# 5. a QORE_GIT_ROOT without a Qore build tree is a warning; the Qore that find_package() finds is used
if(_run_5)
    configure("configure with a root without a Qore build tree" warn "${WORK}/emptyroot" ${_prefix})
    check_origin("configure with a root without a Qore build tree" warn installed)
    check_output("configure with a root without a Qore build tree"
        "QORE_GIT_ROOT is '${WORK}/emptyroot', but ${WORK}/emptyroot/qore/build/cmake/QoreConfig.cmake does not exist: "
        "using the Qore that find_package() finds")
endif()

# 6. a root with a trailing slash is the same root: a later root still selects its build tree, and the same root
# written otherwise changes nothing
if(_run_6)
    configure("configure with a root with a trailing slash" slash "${WORK}/gitroot/" ${_prefix})
    check_origin("configure with a root with a trailing slash" slash git)
    configure("configure with another root with a trailing slash" slash "${WORK}/gitroot2/")
    check_origin("configure with another root with a trailing slash" slash git2)
    configure("configure with the same root written otherwise" slash "${WORK}/gitroot2//qore/..")
    check_origin("configure with the same root written otherwise" slash git2)
    string(FIND "${_out}" "QORE_GIT_ROOT is ignored" _pos)
    if(NOT _pos EQUAL -1)
        message(FATAL_ERROR "the root that selected Qore_DIR was taken for a Qore_DIR that the user gave:\n${_out}")
    endif()
endif()

# 7. a relative root is relative to the source directory, whatever directory CMake runs in: here src/jar
# for the configure, and the build directory for the reconfigure that make runs
if(_run_7)
    configure("configure with a relative root" rel/build "../gitroot" ${_prefix} CWD "${WORK}/src/jar")
    check_origin("configure with a relative root" rel/build git)
    file(TOUCH "${WORK}/src/jar/rel.jar")
    run_step("check of the build system with a relative root" ${CMAKE_COMMAND} -E env "QORE_GIT_ROOT=../gitroot"
        ${_make} -C "${WORK}/rel/build" cmake_check_build_system CWD "${WORK}/rel/build")
    check_origin("reconfigure with a relative root" rel/build git)
    string(FIND "${_out}" "does not exist" _pos)
    if(NOT _pos EQUAL -1)
        message(FATAL_ERROR "the relative root was not found in the reconfigure:\n${_out}")
    endif()
endif()

message(STATUS "the Qore build tree of QORE_GIT_ROOT is selected as documented")
