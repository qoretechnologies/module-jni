# Selects the QoreConfig.cmake of a Qore build tree when QORE_GIT_ROOT is set in the environment:
# $QORE_GIT_ROOT/qore/build/cmake, for local debug builds against an uninstalled Qore.
#
# The choice is cached (Qore_DIR, and the root it came from in QORE_JNI_QORE_DIR_GIT_ROOT).  CMake reconfigures a tree
# by itself when one of its inputs changes, for example when a jar copied into the source qlib changes a
# CONFIGURE_DEPENDS glob, and that reconfigure can run with another environment: "sudo make install" resets it, so
# QORE_GIT_ROOT is not set there.  A Qore_DIR that was only a normal variable would then fall back to the installed
# Qore, which changes the rules of the targets that run that Qore's scripts, and the Makefile generator deletes the
# outputs of a rule that changed as stale: the jars were deleted before they were installed (qore#8631).
#
# - without QORE_GIT_ROOT, the cached choice stays
# - a Qore_DIR that is not set, or Qore_DIR-NOTFOUND (left by a configure that did not find Qore), is replaced
# - a Qore_DIR that this file selected is selected again when QORE_GIT_ROOT names another root
# - a Qore_DIR given otherwise (-DQore_DIR=...) is never replaced; -UQore_DIR clears it and the choice
# - a QORE_GIT_ROOT without qore/build/cmake/QoreConfig.cmake is a warning, and changes nothing
# - a relative QORE_GIT_ROOT is relative to the source directory, so that it means the same in every configure,
#   whatever directory CMake runs in (the reconfigures that make runs by itself run in the build directory)
#
# The root and Qore_DIR are compared in the form of get_filename_component(... ABSOLUTE): absolute, without "." and
# ".." components, repeated or trailing slashes, the spelling that the cache keeps for a PATH entry (set(CACHE PATH
# FORCE) stores a Qore_DIR set with a trailing slash without it).  get_filename_component(... REALPATH) and
# file(REAL_PATH) (CMake 3.19) would also resolve symbolic links, which the cache does not, so a root through a link
# would not match the Qore_DIR kept.
#
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# a Qore_DIR that is not the one selected from the root recorded was given by the user: forget the root
# (get_property(... SET) rather than DEFINED CACHE{}, which needs CMake 3.14)
set(_qore_dir_normalized "")
if(Qore_DIR)
    # a relative Qore_DIR is relative to the source directory for find_package()
    get_filename_component(_qore_dir_normalized "${Qore_DIR}" ABSOLUTE BASE_DIR "${CMAKE_SOURCE_DIR}")
endif()
get_property(_qore_dir_from_git_root CACHE QORE_JNI_QORE_DIR_GIT_ROOT PROPERTY VALUE SET)
if(_qore_dir_from_git_root
        AND NOT "${_qore_dir_normalized}" STREQUAL "${QORE_JNI_QORE_DIR_GIT_ROOT}/qore/build/cmake")
    unset(QORE_JNI_QORE_DIR_GIT_ROOT CACHE)
    set(_qore_dir_from_git_root FALSE)
endif()

if(NOT "$ENV{QORE_GIT_ROOT}" STREQUAL "")
    get_filename_component(_qore_git_root "$ENV{QORE_GIT_ROOT}" ABSOLUTE BASE_DIR "${CMAKE_SOURCE_DIR}")
    set(_qore_build_cmake "${_qore_git_root}/qore/build/cmake")
    if(NOT Qore_DIR OR _qore_dir_from_git_root)
        if(EXISTS "${_qore_build_cmake}/QoreConfig.cmake")
            if(NOT "${_qore_dir_normalized}" STREQUAL "${_qore_build_cmake}")
                message(STATUS "Qore_DIR: the Qore build tree of QORE_GIT_ROOT: ${_qore_build_cmake}")
            endif()
            # FORCE replaces a Qore_DIR-NOTFOUND, and the choice from an earlier root
            set(Qore_DIR "${_qore_build_cmake}" CACHE PATH "The directory of the QoreConfig.cmake of the Qore used"
                FORCE)
            set(QORE_JNI_QORE_DIR_GIT_ROOT "${_qore_git_root}" CACHE INTERNAL
                "The QORE_GIT_ROOT that Qore_DIR was selected from")
        elseif(Qore_DIR)
            message(WARNING "QORE_GIT_ROOT is '${_qore_git_root}', but ${_qore_build_cmake}/QoreConfig.cmake does "
                "not exist: keeping the Qore build tree selected before (Qore_DIR=${Qore_DIR})")
        else()
            message(WARNING "QORE_GIT_ROOT is '${_qore_git_root}', but ${_qore_build_cmake}/QoreConfig.cmake does "
                "not exist: using the Qore that find_package() finds")
        endif()
    elseif(NOT "${_qore_dir_normalized}" STREQUAL "${_qore_build_cmake}")
        message(STATUS "QORE_GIT_ROOT is ignored: Qore_DIR was given (${Qore_DIR}); -UQore_DIR clears it")
    endif()
    unset(_qore_build_cmake)
    unset(_qore_git_root)
endif()
unset(_qore_dir_from_git_root)
unset(_qore_dir_normalized)

# Prints the directory of the QoreConfig.cmake used, and the commit of its Git checkout if it is in one
function(qore_jni_report_qore dir)
    set(commit)
    find_program(QORE_JNI_GIT_EXECUTABLE git)
    mark_as_advanced(QORE_JNI_GIT_EXECUTABLE)
    if(QORE_JNI_GIT_EXECUTABLE)
        execute_process(COMMAND "${QORE_JNI_GIT_EXECUTABLE}" -C "${dir}" rev-parse HEAD
            OUTPUT_VARIABLE hash ERROR_QUIET RESULT_VARIABLE rc OUTPUT_STRIP_TRAILING_WHITESPACE)
        if(rc EQUAL 0)
            set(commit " (commit ${hash})")
        endif()
    endif()
    message(STATUS "Using Qore: ${dir}${commit}")
endfunction()
