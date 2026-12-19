# Checks the build-script module path selection (cmake/QoreBuildModulePath.cmake, qore#8664):
# 1. When a Qore build tree is selected (QORE_IN_BUILD_TREE=TRUE), QORE_JNI_BUILD_MODULE_DIR uses
#    CMAKE_CURRENT_BINARY_DIR + QORE_BUILDTREE_USER_MODULE_PATH (never the install-prefix dirs), sets
#    QORE_MODULE_DIR_ONLY=1, and QORE_JNI_RUN_QORE loads modules from the build tree rather than the installed prefix.
# 2. When a module is missing from the selected build tree, QORE_JNI_RUN_QORE fails with LOAD-MODULE-ERROR instead of
#    silently falling back to an installed Qore (QORE_MODULE_DIR_ONLY=1).
# 3. Negative case: when an installed Qore is selected (QORE_IN_BUILD_TREE=FALSE), QORE_JNI_BUILD_MODULE_DIR uses
#    CMAKE_CURRENT_BINARY_DIR + QORE_AOT_MODULES_DIR/QORE_MODULES_DIR/QORE_USER_MODULES_VER_DIR/QORE_USER_MODULES_DIR,
#    does not set QORE_MODULE_DIR_ONLY, and QORE_JNI_RUN_QORE loads from the installed prefix as before.
# 4. Broken build-tree QoreConfig.cmake (QORE_IN_BUILD_TREE=TRUE with empty QORE_BUILDTREE_USER_MODULE_PATH) fails
#    configure with a clear FATAL_ERROR instead of silently falling back to installed directories.
#
# Run with: cmake -DHELPER=<cmake/QoreBuildModulePath.cmake> -DQORE_EXECUTABLE=<path/to/qore> -DWORK=<scratch dir>
#     -P test-qore-build-module-path.cmake
#
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

cmake_minimum_required(VERSION 3.13)

foreach(_required IN ITEMS HELPER QORE_EXECUTABLE WORK)
    if(NOT DEFINED ${_required} OR "${${_required}}" STREQUAL "")
        message(FATAL_ERROR "${_required} is required")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY
    "${WORK}/buildtree/qlib-qmod"
    "${WORK}/buildtree/qlib"
    "${WORK}/buildtree/modules/reflection"
    "${WORK}/empty-buildtree/qlib"
    "${WORK}/installed/lib/qore-modules"
    "${WORK}/installed/share/qore-modules/3.0.0"
    "${WORK}/installed/share/qore-modules")

# Sentinel Util.qm modules to distinguish build-tree vs installed module loading deterministically.
file(WRITE "${WORK}/buildtree/qlib/Util.qm"
"%modern
module Util {
    version = \"1.0\";
    desc = \"build-tree sentinel\";
    author = \"test\";
    url = \"https://qore.org\";
    license = \"MIT\";
}
public namespace Util {
    public string sub origin() { return \"BUILDTREE\"; }
}
")

file(WRITE "${WORK}/installed/share/qore-modules/Util.qm"
"%modern
module Util {
    version = \"1.0\";
    desc = \"installed sentinel\";
    author = \"test\";
    url = \"https://qore.org\";
    license = \"MIT\";
}
public namespace Util {
    public string sub origin() { return \"INSTALLED\"; }
}
")

# Write a minimal fixture script that loads Util and prints its origin.
file(WRITE "${WORK}/check-util.qr"
"%requires Util
printf(\"%s\\n\", Util::origin());
")

function(write_fixture _name)
    string(CONCAT _qore_config_body ${ARGN})
    set(_src "${WORK}/src-${_name}")
    file(MAKE_DIRECTORY "${_src}/cmake")
    file(WRITE "${_src}/cmake/QoreConfig.cmake"
        "set(QORE_EXECUTABLE \"${QORE_EXECUTABLE}\")\n"
        "set(QORE_AOT_MODULES_DIR \"${WORK}/installed/lib/qore-modules\")\n"
        "set(QORE_MODULES_DIR \"${WORK}/installed/lib/qore-modules\")\n"
        "set(QORE_USER_MODULES_VER_DIR \"${WORK}/installed/share/qore-modules/3.0.0\")\n"
        "set(QORE_USER_MODULES_DIR \"${WORK}/installed/share/qore-modules\")\n"
        "${_qore_config_body}\n")
    file(WRITE "${_src}/cmake/QoreConfigVersion.cmake"
        "set(PACKAGE_VERSION 3.0.0)\nset(PACKAGE_VERSION_COMPATIBLE TRUE)\n")
    file(WRITE "${_src}/CMakeLists.txt"
        "cmake_minimum_required(VERSION 3.10)\n"
        "project(test-build-module-path-${_name} NONE)\n"
        "find_package(Qore 3.0 REQUIRED)\n"
        "include(\"${HELPER}\")\n"
        "file(WRITE \"\${CMAKE_CURRENT_BINARY_DIR}/result.cmake\"\n"
        "    \"set(RES_MOD_DIR \\\"\${QORE_JNI_BUILD_MODULE_DIR}\\\")\\n\"\n"
        "    \"set(RES_MOD_ENV \\\"\${QORE_JNI_BUILD_MODULE_ENV}\\\")\\n\"\n"
        "    \"set(RES_RUN_QORE \\\"\${QORE_JNI_RUN_QORE}\\\")\\n\")\n")
endfunction()

function(configure_fixture _name)
    cmake_parse_arguments(_arg "EXPECT_FAILURE" "" "" ${ARGN})
    set(_src "${WORK}/src-${_name}")
    set(_bld "${WORK}/bld-${_name}")
    execute_process(
        COMMAND ${CMAKE_COMMAND} -S "${_src}" -B "${_bld}" "-DQore_DIR=${_src}/cmake"
        RESULT_VARIABLE _rc
        OUTPUT_VARIABLE _out
        ERROR_VARIABLE _err)
    set(_combined "${_out}${_err}")
    set(LAST_CONFIG_OUTPUT "${_combined}" PARENT_SCOPE)
    if(_arg_EXPECT_FAILURE)
        if(_rc EQUAL 0)
            message(FATAL_ERROR "case '${_name}': configure succeeded unexpectedly:\n${_combined}")
        endif()
    else()
        if(NOT _rc EQUAL 0)
            message(FATAL_ERROR "case '${_name}': configure failed (${_rc}):\n${_combined}")
        endif()
    endif()
endfunction()

# Case 1: build-tree Qore selected -> uses build-tree module path, omits install dirs, sets QORE_MODULE_DIR_ONLY=1,
# and loads BUILDTREE Util.qm instead of INSTALLED Util.qm.
write_fixture(buildtree
    "set(QORE_IN_BUILD_TREE TRUE)\n"
    "set(QORE_BUILDTREE_USER_MODULE_PATH \"${WORK}/buildtree/qlib-qmod:${WORK}/buildtree/qlib:${WORK}/buildtree/modules/reflection\")")
configure_fixture(buildtree)
include("${WORK}/bld-buildtree/result.cmake")

string(FIND "${RES_MOD_DIR}" "${WORK}/bld-buildtree" _pos_self1)
if(NOT _pos_self1 EQUAL 0)
    message(FATAL_ERROR "case 1: QORE_JNI_BUILD_MODULE_DIR must put CMAKE_CURRENT_BINARY_DIR first: ${RES_MOD_DIR}")
endif()
string(FIND "${RES_MOD_DIR}" "${WORK}/buildtree/qlib" _pos_bt)
if(_pos_bt EQUAL -1)
    message(FATAL_ERROR "case 1: QORE_JNI_BUILD_MODULE_DIR missing build-tree qlib: ${RES_MOD_DIR}")
endif()
string(FIND "${RES_MOD_DIR}" "${WORK}/installed" _pos_inst)
if(NOT _pos_inst EQUAL -1)
    message(FATAL_ERROR "case 1: QORE_JNI_BUILD_MODULE_DIR must not contain install dirs: ${RES_MOD_DIR}")
endif()
if(NOT "QORE_MODULE_DIR_ONLY=1" IN_LIST RES_MOD_ENV)
    message(FATAL_ERROR "case 1: QORE_JNI_BUILD_MODULE_ENV must include QORE_MODULE_DIR_ONLY=1: ${RES_MOD_ENV}")
endif()

execute_process(
    COMMAND ${RES_RUN_QORE} "${WORK}/check-util.qr"
    RESULT_VARIABLE _rc
    OUTPUT_VARIABLE _out
    ERROR_VARIABLE _err)
string(STRIP "${_out}" _out_stripped)
if(NOT _rc EQUAL 0 OR NOT "${_out_stripped}" STREQUAL "BUILDTREE")
    message(FATAL_ERROR "case 1: expected BUILDTREE (rc=0), got rc=${_rc}, stdout='${_out}', stderr='${_err}'")
endif()

# Case 2: build-tree Qore selected, Util missing from build tree -> fails with LOAD-MODULE-ERROR,
# does NOT fall back to INSTALLED or system Util.
write_fixture(buildtree_missing
    "set(QORE_IN_BUILD_TREE TRUE)\n"
    "set(QORE_BUILDTREE_USER_MODULE_PATH \"${WORK}/empty-buildtree/qlib\")")
configure_fixture(buildtree_missing)
include("${WORK}/bld-buildtree_missing/result.cmake")

if(NOT "QORE_MODULE_DIR_ONLY=1" IN_LIST RES_MOD_ENV)
    message(FATAL_ERROR "case 2: QORE_JNI_BUILD_MODULE_ENV must include QORE_MODULE_DIR_ONLY=1: ${RES_MOD_ENV}")
endif()
string(FIND "${RES_MOD_DIR}" "${WORK}/installed" _pos_inst2)
if(NOT _pos_inst2 EQUAL -1)
    message(FATAL_ERROR "case 2: QORE_JNI_BUILD_MODULE_DIR must not contain install dirs: ${RES_MOD_DIR}")
endif()

# Verify the premise: without QORE_MODULE_DIR_ONLY=1, QORE_EXECUTABLE would silently load Util from its default
# installed module path.  If no default Util is installed for QORE_EXECUTABLE, skip only the runtime fallback assertion
# with a clear reason (the env/path checks above still ran).
execute_process(
    COMMAND ${CMAKE_COMMAND} -E env --unset=QORE_MODULE_DIR_ONLY
        "QORE_MODULE_DIR=${WORK}/empty-buildtree/qlib"
        "${QORE_EXECUTABLE}" -e "%modern\n%requires Util\nprintf(\"FALLBACK_OK\\n\");"
    RESULT_VARIABLE _premise_rc
    OUTPUT_VARIABLE _premise_out
    ERROR_VARIABLE _premise_err)
if(_premise_rc EQUAL 0)
    execute_process(
        COMMAND ${RES_RUN_QORE} "${WORK}/check-util.qr"
        RESULT_VARIABLE _rc
        OUTPUT_VARIABLE _out
        ERROR_VARIABLE _err)
    set(_combined "${_out}${_err}")
    if(_rc EQUAL 0)
        message(FATAL_ERROR "case 2: expected failure when Util is missing from build tree, got stdout='${_out}'")
    endif()
    string(FIND "${_combined}" "LOAD-MODULE-ERROR" _pos_err)
    if(_pos_err EQUAL -1)
        message(FATAL_ERROR "case 2: expected LOAD-MODULE-ERROR, got:\n${_combined}")
    endif()
else()
    message(STATUS "case 2: skipping runtime fallback assertion (QORE_EXECUTABLE has no Util on its default module path)")
endif()

# Case 3 (negative): installed Qore selected (QORE_IN_BUILD_TREE=FALSE) -> uses install-prefix dirs,
# does NOT set QORE_MODULE_DIR_ONLY, and loads INSTALLED Util.qm.
write_fixture(installed
    "set(QORE_IN_BUILD_TREE FALSE)\n"
    "set(QORE_BUILDTREE_USER_MODULE_PATH \"\")")
configure_fixture(installed)
include("${WORK}/bld-installed/result.cmake")

string(FIND "${RES_MOD_DIR}" "${WORK}/bld-installed" _pos_self3)
if(NOT _pos_self3 EQUAL 0)
    message(FATAL_ERROR "case 3: QORE_JNI_BUILD_MODULE_DIR must put CMAKE_CURRENT_BINARY_DIR first: ${RES_MOD_DIR}")
endif()
string(FIND "${RES_MOD_DIR}" "${WORK}/installed/share/qore-modules" _pos_inst3)
if(_pos_inst3 EQUAL -1)
    message(FATAL_ERROR "case 3: QORE_JNI_BUILD_MODULE_DIR missing install dir: ${RES_MOD_DIR}")
endif()
if("QORE_MODULE_DIR_ONLY=1" IN_LIST RES_MOD_ENV)
    message(FATAL_ERROR "case 3: QORE_JNI_BUILD_MODULE_ENV must not set QORE_MODULE_DIR_ONLY for installed Qore: ${RES_MOD_ENV}")
endif()

execute_process(
    COMMAND ${RES_RUN_QORE} "${WORK}/check-util.qr"
    RESULT_VARIABLE _rc
    OUTPUT_VARIABLE _out
    ERROR_VARIABLE _err)
string(STRIP "${_out}" _out_stripped)
if(NOT _rc EQUAL 0 OR NOT "${_out_stripped}" STREQUAL "INSTALLED")
    message(FATAL_ERROR "case 3: expected INSTALLED (rc=0), got rc=${_rc}, stdout='${_out}', stderr='${_err}'")
endif()

# Case 4: QORE_IN_BUILD_TREE=TRUE with empty QORE_BUILDTREE_USER_MODULE_PATH -> FATAL_ERROR at configure time.
write_fixture(broken_buildtree
    "set(QORE_IN_BUILD_TREE TRUE)\n"
    "set(QORE_BUILDTREE_USER_MODULE_PATH \"\")")
configure_fixture(broken_buildtree EXPECT_FAILURE)
string(FIND "${LAST_CONFIG_OUTPUT}" "QORE_BUILDTREE_USER_MODULE_PATH" _pos_msg)
if(_pos_msg EQUAL -1)
    message(FATAL_ERROR "case 4: expected error mentioning QORE_BUILDTREE_USER_MODULE_PATH, got:\n${LAST_CONFIG_OUTPUT}")
endif()

message(STATUS "build script module path selection verified (build tree, missing-module isolation, installed, broken config)")
