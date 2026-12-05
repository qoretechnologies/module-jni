# Module path for the Qore scripts the build runs (qjava2jar, make-jar, make-inc) and ctests that load Qore modules
# (qore_public_method_access, make_inc_reproducibility):
# - this build's jni module (CMAKE_CURRENT_BINARY_DIR) is always first
# - when QORE_IN_BUILD_TREE is true (an uninstalled Qore build tree selected via QORE_GIT_ROOT or -DQore_DIR=...),
#   use QORE_BUILDTREE_USER_MODULE_PATH (never the install-prefix dirs) and set QORE_MODULE_DIR_ONLY=1 so the scripts
#   never silently fall back to modules installed at the prefix; an empty QORE_BUILDTREE_USER_MODULE_PATH in build-tree
#   mode is a configure error
# - otherwise (an installed Qore), use the install-prefix module directories from QoreConfig.cmake without
#   QORE_MODULE_DIR_ONLY, keeping existing behaviour
#
# The caller's QORE_MODULE_DIR is deliberately not used: a configure-time value would be frozen into the rules, and an
# unrelated one (for example a Qorus environment that points at Qorus's test qlib) loads incompatible modules and breaks
# the jar targets.  The rules run the scripts with QORE_JNI_RUN_QORE, which sets the environment and runs
# QORE_EXECUTABLE, so neither a build-time value nor the qore first in PATH has any effect either.
#
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

set(_qore_jni_module_dirs "${CMAKE_CURRENT_BINARY_DIR}")
if(QORE_IN_BUILD_TREE)
    if(NOT DEFINED QORE_BUILDTREE_USER_MODULE_PATH OR "${QORE_BUILDTREE_USER_MODULE_PATH}" STREQUAL "")
        message(FATAL_ERROR
            "QORE_IN_BUILD_TREE is true (Qore_DIR=${Qore_DIR}), but QORE_BUILDTREE_USER_MODULE_PATH is empty: "
            "the Qore build tree's QoreConfig.cmake must export its module directories so build scripts do not "
            "fall back to installed modules")
    endif()
    if(WIN32)
        set(_qore_jni_bt_dirs "${QORE_BUILDTREE_USER_MODULE_PATH}")
    else()
        string(REPLACE ":" ";" _qore_jni_bt_dirs "${QORE_BUILDTREE_USER_MODULE_PATH}")
    endif()
    foreach(_dir IN LISTS _qore_jni_bt_dirs)
        if(NOT "${_dir}" STREQUAL "")
            list(APPEND _qore_jni_module_dirs "${_dir}")
        endif()
    endforeach()
    unset(_qore_jni_bt_dirs)
else()
    foreach(_dir IN ITEMS "${QORE_AOT_MODULES_DIR}" "${QORE_MODULES_DIR}" "${QORE_USER_MODULES_VER_DIR}"
            "${QORE_USER_MODULES_DIR}")
        if(NOT "${_dir}" STREQUAL "")
            list(APPEND _qore_jni_module_dirs "${_dir}")
        endif()
    endforeach()
endif()
list(REMOVE_DUPLICATES _qore_jni_module_dirs)
if(WIN32)
    # the ';'-separated path, as before
    set(QORE_JNI_BUILD_MODULE_DIR "${_qore_jni_module_dirs}")
else()
    string(REPLACE ";" ":" QORE_JNI_BUILD_MODULE_DIR "${_qore_jni_module_dirs}")
endif()
unset(_qore_jni_module_dirs)

if(QORE_IN_BUILD_TREE)
    set(QORE_JNI_BUILD_MODULE_ENV
        "QORE_MODULE_DIR=${QORE_JNI_BUILD_MODULE_DIR}"
        "QORE_MODULE_DIR_ONLY=1")
    message(STATUS "build script module path (build tree, QORE_MODULE_DIR_ONLY=1): ${QORE_JNI_BUILD_MODULE_DIR}")
else()
    set(QORE_JNI_BUILD_MODULE_ENV
        "QORE_MODULE_DIR=${QORE_JNI_BUILD_MODULE_DIR}")
    message(STATUS "build script module path: ${QORE_JNI_BUILD_MODULE_DIR}")
endif()
set(QORE_JNI_RUN_QORE ${CMAKE_COMMAND} -E env ${QORE_JNI_BUILD_MODULE_ENV} ${QORE_EXECUTABLE})
