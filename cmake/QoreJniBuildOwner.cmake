# Checks that the user who configures or builds the tree can write it (qore#9532).
#
# A build or configure run as root in a build tree that another user owns leaves root-owned files there (as
# "sudo make install" did when it reconfigured the tree and rebuilt the Java chain); the owner's next build then fails
# in the middle with "permission denied" when it replaces one of them.
#
# - qore_jni_check_configure_owner(<uid> <build dir>): a configure run as root (uid 0) in a build tree that another
#   user owns is an error: build as the owner, and install with "sudo cmake --install <build dir>"
# - qore_jni_check_build_owner(<uid> <build dir>): the build of a user who does not own every file of the build tree
#   stops before the Java chain, naming a file that the user does not own; uid 0 can replace any file, so the check
#   passes for it; the install manifests that a "sudo cmake --install" writes in the build tree are not checked
#
# The uid is a parameter, so the checks can be tested without root.  In script mode, this file runs the build check:
#
#     cmake -DQORE_JNI_BUILD_DIR=<build dir> [-DQORE_JNI_BUILD_UID=<uid>] -P QoreJniBuildOwner.cmake
#
# QORE_JNI_BUILD_UID defaults to the uid of the user running the build ("id -u").
#
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# CMakeLists.txt includes it, and so does QoreJniBuildDirClasses.cmake: the variables that the guard set are kept
include_guard(GLOBAL)

# sets _out_var to the uid of the user running CMake, or to "" when it cannot be found (not a POSIX system)
function(qore_jni_current_uid _out_var)
    set(_uid "")
    execute_process(COMMAND id -u
        RESULT_VARIABLE _rc OUTPUT_VARIABLE _output ERROR_QUIET OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(_rc EQUAL 0 AND _output MATCHES "^[0-9]+$")
        set(_uid "${_output}")
    endif()
    set(${_out_var} "${_uid}" PARENT_SCOPE)
endfunction()

# sets _out_var to the uid that owns _path (not following a symbolic link), or to "" when it cannot be found
function(qore_jni_path_owner_uid _out_var _path)
    set(_uid "")
    # "ls -ldn" prints the numeric owner as the third field with GNU and BSD ls alike, unlike stat
    execute_process(COMMAND ls -ldn "${_path}"
        RESULT_VARIABLE _rc OUTPUT_VARIABLE _output ERROR_QUIET OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(_rc EQUAL 0 AND _output MATCHES "^[^ \t]+[ \t]+[0-9]+[ \t]+([0-9]+)[ \t]")
        set(_uid "${CMAKE_MATCH_1}")
    endif()
    set(${_out_var} "${_uid}" PARENT_SCOPE)
endfunction()

# sets _out_var to _string quoted for a POSIX shell, for the commands that the messages suggest: in single quotes, with
# each single quote in it written as '\'' (so a path with spaces, quotes, dollar signs or backquotes stays one word)
function(qore_jni_shell_quote _out_var _string)
    string(REPLACE "'" "'\\''" _quoted "${_string}")
    set(${_out_var} "'${_quoted}'" PARENT_SCOPE)
endfunction()

function(_qore_jni_require_uid _what _uid)
    if(NOT _uid MATCHES "^[0-9]+$")
        message(FATAL_ERROR "${_what}: the uid '${_uid}' is not a number")
    endif()
endfunction()

# a configure run by root (uid 0) in a build tree that another user owns is an error
function(qore_jni_check_configure_owner _uid _build_dir)
    _qore_jni_require_uid("qore_jni_check_configure_owner()" "${_uid}")
    if(NOT _uid EQUAL 0)
        return()
    endif()
    # the owner of the directory, not of a symbolic link to it (CMAKE_BINARY_DIR keeps the spelling of -B)
    get_filename_component(_build_dir "${_build_dir}" REALPATH)
    qore_jni_path_owner_uid(_owner "${_build_dir}")
    if(_owner STREQUAL "" OR _owner EQUAL 0)
        return()
    endif()
    qore_jni_shell_quote(_quoted_dir "${_build_dir}")
    message(FATAL_ERROR
        "The build tree ${_build_dir} is owned by uid ${_owner}, but CMake runs as root: the files that root writes "
        "there cannot be replaced by the next build of the owner (qore#9532).\n"
        "Configure and build as the owner of the build tree, then install as root without building:\n"
        "  cmake --build ${_quoted_dir}\n"
        "  sudo cmake --install ${_quoted_dir}\n"
        "(\"sudo make install\" reconfigures and rebuilds the tree as root when one of its inputs changed.)")
endfunction()

# the install manifests, which "sudo cmake --install" and "sudo make install" write as root in the build tree, and
# which the build never writes
set(QORE_JNI_BUILD_OWNER_IGNORED install_manifest*.txt install_local_manifest.txt)

# sets _out_var to the path of the first line of _ls_output ("ls -ldn" lines of files under _build_dir) whose owner is
# not _uid, and _out_var_owner to its owner, or both to "" when there is none; the lines are not split into a CMake
# list, whose separators and brackets file names can have
function(qore_jni_first_not_owned _out_var _uid _build_dir _ls_output)
    set(_rest "${_ls_output}")
    while(NOT _rest STREQUAL "")
        string(FIND "${_rest}" "\n" _end)
        if(_end EQUAL -1)
            set(_line "${_rest}")
            set(_rest "")
        else()
            string(SUBSTRING "${_rest}" 0 ${_end} _line)
            math(EXPR _end "${_end} + 1")
            string(SUBSTRING "${_rest}" ${_end} -1 _rest)
        endif()
        if(NOT _line MATCHES "^[^ \t]+[ \t]+[0-9]+[ \t]+([0-9]+)[ \t]")
            continue()
        endif()
        set(_owner "${CMAKE_MATCH_1}")
        if(_owner STREQUAL _uid)
            continue()
        endif()
        string(FIND "${_line}" "${_build_dir}" _start)
        if(_start EQUAL -1)
            continue()
        endif()
        string(SUBSTRING "${_line}" ${_start} -1 _path)
        # a symbolic link: "<path> -> <target>"
        string(FIND "${_path}" " -> " _arrow REVERSE)
        if(NOT _arrow EQUAL -1)
            string(SUBSTRING "${_path}" 0 ${_arrow} _path)
        endif()
        set(${_out_var} "${_path}" PARENT_SCOPE)
        set(${_out_var}_owner "${_owner}" PARENT_SCOPE)
        return()
    endwhile()
    set(${_out_var} "" PARENT_SCOPE)
    set(${_out_var}_owner "" PARENT_SCOPE)
endfunction()

# the build of a user (_uid) who does not own every file of the build tree fails, naming a file the user does not own;
# uid 0 can replace any file
function(qore_jni_check_build_owner _uid _build_dir)
    _qore_jni_require_uid("qore_jni_check_build_owner()" "${_uid}")
    if(_uid EQUAL 0)
        return()
    endif()
    if(NOT IS_DIRECTORY "${_build_dir}")
        message(FATAL_ERROR "qore_jni_check_build_owner(): ${_build_dir} is not a directory")
    endif()
    # find does not descend into a start point that is a symbolic link (CMAKE_BINARY_DIR keeps the spelling of -B):
    # the files of the directory that it names are checked
    get_filename_component(_build_dir "${_build_dir}" REALPATH)
    # a numeric -user argument is a uid with GNU and BSD find; the files listed are checked again, since other
    # targets of a parallel build delete and write files while find runs
    set(_ignored "")
    foreach(_name IN LISTS QORE_JNI_BUILD_OWNER_IGNORED)
        list(APPEND _ignored ! -name "${_name}")
    endforeach()
    # "ls -ldn" gives the owner of each file listed when it is listed: other targets of a parallel build delete and
    # write files while find runs, and a file deleted meanwhile is an error of ls (LC_ALL=C: the error text is checked)
    execute_process(COMMAND ${CMAKE_COMMAND} -E env LC_ALL=C
            find "${_build_dir}" ! -user "${_uid}" ${_ignored} -exec ls -ldn {} +
        RESULT_VARIABLE _rc OUTPUT_VARIABLE _listed ERROR_VARIABLE _error)
    qore_jni_first_not_owned(_found "${_uid}" "${_build_dir}" "${_listed}")
    if(_found STREQUAL "")
        if(NOT _rc EQUAL 0)
            # a file that was deleted while find ran is not an error of the check; a directory that the user cannot
            # read is listed itself before find tries to read it
            string(REGEX REPLACE "[^\n]*No such file or directory[^\n]*\n?" "" _other_errors "${_error}")
            string(STRIP "${_other_errors}" _other_errors)
            if(NOT _other_errors STREQUAL "" OR _error STREQUAL "")
                message(FATAL_ERROR "cannot check the owner of the files in ${_build_dir}: find failed (${_rc}):\n"
                    "${_error}")
            endif()
        endif()
        return()
    endif()
    set(_owner "${_found_owner}")
    execute_process(COMMAND id -g
        RESULT_VARIABLE _rc OUTPUT_VARIABLE _gid ERROR_QUIET OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT _rc EQUAL 0 OR NOT _gid MATCHES "^[0-9]+$")
        set(_gid "<your group>")
    endif()
    qore_jni_shell_quote(_quoted_dir "${_build_dir}")
    message(FATAL_ERROR
        "The build tree ${_build_dir} has files that the user building it (uid ${_uid}) does not own, for example:\n"
        "  ${_found} (owned by uid ${_owner})\n"
        "The build cannot replace them; they are usually left by a build or configure run as root, such as "
        "\"sudo make install\" after a source change (qore#9532).  Either give the files back to the owner:\n"
        "  sudo chown -R ${_uid}:${_gid} ${_quoted_dir}\n"
        "or configure a fresh build directory.  Afterwards, build as the owner of the build tree and install as root "
        "without building:\n"
        "  cmake --build ${_quoted_dir}\n"
        "  sudo cmake --install ${_quoted_dir}")
endfunction()

# the launcher of the rules set by qore_jni_setup_root_build_guard(), empty when there is none
set(QORE_JNI_ROOT_BUILD_GUARD "")
# the prefix of a command of a custom target that runs on every build and leaves an up-to-date tree as it is: the guard
# of the rules runs it without the check
set(QORE_JNI_ROOT_BUILD_GUARD_EXEMPT ${CMAKE_COMMAND} -E env QORE_JNI_ROOT_BUILD_GUARD_EXEMPT=1)

# sets _out_var to the uid that owns the build tree _build_dir that the guard of the rules applies to, or to "" when
# the rules need no guard: the tree is owned by root (as in CI containers, where root configures and builds) or its
# owner cannot be found
function(qore_jni_root_build_guard_owner _out_var _build_dir)
    get_filename_component(_real "${_build_dir}" REALPATH)
    qore_jni_path_owner_uid(_owner "${_real}")
    if(_owner STREQUAL "" OR _owner EQUAL 0)
        set(_owner "")
    endif()
    set(${_out_var} "${_owner}" PARENT_SCOPE)
endfunction()

# a rule (a compile, a link or a custom command) that runs as root in the build tree _build_dir, which another user
# owns, fails before its command runs, naming the build tree and the fix; a rule runs only when its outputs are out of
# date, so "sudo make install" of an up-to-date tree is not affected, but one that would rebuild a part of the tree as
# root, and leave root-owned files there, fails (qore#9532).  _guard_script is qore-jni-root-build-guard.sh.
#
# The guard is the launcher of the rules: CMAKE_<LANG>_COMPILER_LAUNCHER and CMAKE_<LANG>_LINKER_LAUNCHER (CMake 3.21
# and later; the global property RULE_LAUNCH_LINK before) of C and C++, and the global property RULE_LAUNCH_CUSTOM,
# ahead of any launcher set before.  The Makefile and Ninja generators have these launchers; the guard is not set with
# other generators, nor when the build tree is owned by root.  RULE_LAUNCH_CUSTOM is also the launcher of the install
# targets, which the guard runs without the check (see the script).  Call it before the targets are added; the
# commands of a custom target that runs on every build start with ${QORE_JNI_ROOT_BUILD_GUARD_EXEMPT}.
macro(qore_jni_setup_root_build_guard _build_dir _guard_script)
    set(QORE_JNI_ROOT_BUILD_GUARD "")
    qore_jni_root_build_guard_owner(_qore_jni_guard_owner "${_build_dir}")
    get_filename_component(_qore_jni_guard_dir "${_build_dir}" REALPATH)
    if(NOT CMAKE_GENERATOR MATCHES "Makefiles|Ninja")
        message(STATUS "Root build guard: not set with the ${CMAKE_GENERATOR} generator, which has no rule launchers")
    elseif(_qore_jni_guard_owner STREQUAL "")
        message(STATUS "Root build guard: not needed, the build tree is owned by root or its owner is not known")
    elseif("${_qore_jni_guard_dir}${_guard_script}" MATCHES "[\"$`\\#;\n]")
        # RULE_LAUNCH_CUSTOM is command-line text, which such characters would break, and a semicolon would split
        # the launcher lists
        message(STATUS "Root build guard: not set, as the path of the build tree or of the guard has a quote, a "
            "dollar sign, a backquote, a backslash, a number sign, a semicolon or a newline")
    else()
        set(QORE_JNI_ROOT_BUILD_GUARD /bin/sh "${_guard_script}" "${_qore_jni_guard_dir}")
        foreach(_qore_jni_guard_lang C CXX)
            set(CMAKE_${_qore_jni_guard_lang}_COMPILER_LAUNCHER
                ${QORE_JNI_ROOT_BUILD_GUARD} ${CMAKE_${_qore_jni_guard_lang}_COMPILER_LAUNCHER})
            if(NOT CMAKE_VERSION VERSION_LESS 3.21)
                set(CMAKE_${_qore_jni_guard_lang}_LINKER_LAUNCHER
                    ${QORE_JNI_ROOT_BUILD_GUARD} ${CMAKE_${_qore_jni_guard_lang}_LINKER_LAUNCHER})
            endif()
        endforeach()
        set(_qore_jni_guard_text "\"/bin/sh\" \"${_guard_script}\" \"${_qore_jni_guard_dir}\"")
        if(CMAKE_VERSION VERSION_LESS 3.21)
            get_property(_qore_jni_guard_previous GLOBAL PROPERTY RULE_LAUNCH_LINK)
            set_property(GLOBAL PROPERTY RULE_LAUNCH_LINK "${_qore_jni_guard_text} ${_qore_jni_guard_previous}")
        endif()
        get_property(_qore_jni_guard_previous GLOBAL PROPERTY RULE_LAUNCH_CUSTOM)
        set_property(GLOBAL PROPERTY RULE_LAUNCH_CUSTOM "${_qore_jni_guard_text} ${_qore_jni_guard_previous}")
        message(STATUS "Root build guard: a build step run as root in this build tree, which uid "
            "${_qore_jni_guard_owner} owns, fails")
    endif()
endmacro()

if(CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
    if(NOT DEFINED QORE_JNI_BUILD_DIR OR QORE_JNI_BUILD_DIR STREQUAL "")
        message(FATAL_ERROR "QORE_JNI_BUILD_DIR is required")
    endif()
    if(NOT DEFINED QORE_JNI_BUILD_UID OR QORE_JNI_BUILD_UID STREQUAL "")
        qore_jni_current_uid(QORE_JNI_BUILD_UID)
        if(QORE_JNI_BUILD_UID STREQUAL "")
            # no "id": not a POSIX system, where files have no owner uid to check
            return()
        endif()
    endif()
    qore_jni_check_build_owner("${QORE_JNI_BUILD_UID}" "${QORE_JNI_BUILD_DIR}")
endif()
