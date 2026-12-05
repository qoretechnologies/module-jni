# Checks that the Qore build tree selected with QORE_GIT_ROOT stays selected when CMake reconfigures the tree by itself
# without QORE_GIT_ROOT in the environment (as "sudo make install" does), and that the outputs of a rule that runs
# that Qore's scripts are therefore not deleted as stale (qore#8631).
#
# Run with: cmake -DHELPER=<cmake/QoreDirFromGitRoot.cmake> -DWORK=<scratch dir> -P test-qore-dir-from-git-root.cmake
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

# two Qore installations: the build tree under QORE_GIT_ROOT and an installed one that find_package() finds otherwise
foreach(_qore IN ITEMS git installed)
    if(_qore STREQUAL "git")
        set(_dir "${WORK}/gitroot/qore/build/cmake")
    else()
        set(_dir "${WORK}/prefix/lib/cmake/Qore")
    endif()
    file(MAKE_DIRECTORY "${_dir}")
    file(WRITE "${_dir}/QoreConfig.cmake" "set(QORE_TEST_ORIGIN ${_qore})\n")
    file(WRITE "${_dir}/QoreConfigVersion.cmake"
        "set(PACKAGE_VERSION 3.0.0)\nset(PACKAGE_VERSION_COMPATIBLE TRUE)\n")
endforeach()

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

function(run_step _what)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE _rc OUTPUT_VARIABLE _out ERROR_VARIABLE _out)
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "${_what} failed (${_rc}):\n${_out}")
    endif()
endfunction()

function(check_origin _when)
    file(READ "${WORK}/build/origin.txt" _origin)
    if(NOT _origin STREQUAL "git")
        message(FATAL_ERROR "${_when}: the Qore used is the ${_origin} one, not the build tree of QORE_GIT_ROOT")
    endif()
endfunction()

# configured and built with QORE_GIT_ROOT
run_step("configure" ${CMAKE_COMMAND} -E env "QORE_GIT_ROOT=${WORK}/gitroot"
    ${CMAKE_COMMAND} -G "Unix Makefiles" -DCMAKE_MAKE_PROGRAM=${_make} "-DCMAKE_PREFIX_PATH=${WORK}/prefix"
    -S "${WORK}/src" -B "${WORK}/build")
check_origin("first configure")
run_step("build" ${CMAKE_COMMAND} -E env "QORE_GIT_ROOT=${WORK}/gitroot"
    ${CMAKE_COMMAND} --build "${WORK}/build")
if(NOT EXISTS "${WORK}/build/out.jar")
    message(FATAL_ERROR "the build made no out.jar")
endif()

# the build put a jar in the source tree: the next build reconfigures, here without QORE_GIT_ROOT
# reconfigures without QORE_GIT_ROOT, as the "install" target of "sudo make install" does first; like that target, it
# builds nothing, so a deleted out.jar is not made again
run_step("check of the build system without QORE_GIT_ROOT" ${CMAKE_COMMAND} -E env --unset=QORE_GIT_ROOT
    ${_make} -C "${WORK}/build" cmake_check_build_system)
check_origin("reconfigure without QORE_GIT_ROOT")
if(NOT EXISTS "${WORK}/build/out.jar")
    message(FATAL_ERROR "the reconfigure without QORE_GIT_ROOT deleted out.jar as the output of a changed rule")
endif()

message(STATUS "Qore_DIR from QORE_GIT_ROOT survives a reconfigure without it")
