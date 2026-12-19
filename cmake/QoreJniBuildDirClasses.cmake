# Removes the classes that builds before qore#9532 compiled into the build directory itself (qore#9532).
#
# add_jar() puts the build directory on the classpath of every jar without an OUTPUT_DIR, so classes left in
# <build dir>/org would let such a jar compile without the jars that it needs in INCLUDE_JARS; no rule makes them
# anymore.
#
# qore_jni_remove_build_dir_classes(<out var> <source dir> <binary dir> [UID <uid>]) removes <binary dir>/org only
# when all of these hold, with the symbolic links in the paths resolved (CMAKE_SOURCE_DIR and CMAKE_BINARY_DIR keep the
# spelling of -S and -B):
# - the binary directory is not the source directory (an in-source build, also when -B names a link to the source
#   directory): there, org/ could be a directory of the sources
# - org/ is a directory, and it is <binary dir>/org itself, not a link to a directory elsewhere
# - org/ is not in the source tree but through the binary directory: with the binary directory inside the source
#   tree (<source dir>/build), <source dir>/build/org is removed; with the source tree inside the binary directory,
#   <binary dir>/org is not in it (this follows from the other conditions: it could only be the source directory
#   itself)
# - the source directory is not org/ nor inside it (a checkout in <binary dir>/org/<dir>)
# - org/qore/jni/QoreJavaApi.class exists: the class that every such build compiled there
# - org/ holds only directories and regular .class files: no link, no other file (such as a CMakeLists.txt), no
#   directory named .git, and no name with a bracket or a semicolon
# Otherwise it sets _out_var to "" and _out_var_reason to the reason (logged).  When all of these hold, but the user
# running CMake (the uid UID, by default the one of "id -u"; root can remove any file) does not own every file under
# org/, as when a configure or build as root left them, it fails, naming a file and the fix, instead of failing in
# file(REMOVE_RECURSE).  Else it removes org/ and sets _out_var to its path.
#
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

include("${CMAKE_CURRENT_LIST_DIR}/QoreJniBuildOwner.cmake")

set(QORE_JNI_BUILD_DIR_CLASSES_MARKER qore/jni/QoreJavaApi.class)

# true when _path is _dir or inside it (both resolved)
function(_qore_jni_path_in_dir _out_var _path _dir)
    string(LENGTH "${_dir}/" _len)
    string(LENGTH "${_path}" _plen)
    set(_in FALSE)
    if(_path STREQUAL _dir)
        set(_in TRUE)
    elseif(NOT _plen LESS _len)
        string(SUBSTRING "${_path}" 0 ${_len} _prefix)
        if(_prefix STREQUAL "${_dir}/")
            set(_in TRUE)
        endif()
    endif()
    set(${_out_var} ${_in} PARENT_SCOPE)
endfunction()

# sets _out_var to the reason why the tree _org holds something else than directories and .class files, or to "";
# find lists the entries, not a CMake list, in which a bracket in a name would join the names up to the next bracket
# into one (a file "[a.class" would hide the files after it, up to one ending in "].class"), and a semicolon would
# split one; such names are refused as well, as are links, files that are not regular files, a directory named .git,
# and an error of find (such as a directory that cannot be read)
function(_qore_jni_build_dir_classes_content _out_var _org)
    set(${_out_var} "" PARENT_SCOPE)
    string(ASCII 59 _semicolon)
    foreach(_check IN ITEMS link special git name file)
        # find does not follow links; -mindepth 1: the entries under org/, not org/ itself
        if(_check STREQUAL "link")
            set(_what "a symbolic link")
            execute_process(COMMAND ${CMAKE_COMMAND} -E env LC_ALL=C find "${_org}" -mindepth 1 -type l -print
                RESULT_VARIABLE _rc OUTPUT_VARIABLE _found ERROR_VARIABLE _error)
        elseif(_check STREQUAL "special")
            set(_what "a file that is not a regular file")
            execute_process(COMMAND ${CMAKE_COMMAND} -E env LC_ALL=C
                    find "${_org}" -mindepth 1 ! -type d ! -type f -print
                RESULT_VARIABLE _rc OUTPUT_VARIABLE _found ERROR_VARIABLE _error)
        elseif(_check STREQUAL "git")
            set(_what "a .git directory")
            execute_process(COMMAND ${CMAKE_COMMAND} -E env LC_ALL=C
                    find "${_org}" -mindepth 1 -type d -name .git -print
                RESULT_VARIABLE _rc OUTPUT_VARIABLE _found ERROR_VARIABLE _error)
        elseif(_check STREQUAL "name")
            set(_what "a name with a bracket or a semicolon")
            # "[[]" matches a "[" in a pattern of find; a quoted argument is not split at its semicolon
            execute_process(COMMAND ${CMAKE_COMMAND} -E env LC_ALL=C
                    find "${_org}" -mindepth 1 "(" -name "*[[]*" -o -name "*]*" -o -name "*${_semicolon}*" ")" -print
                RESULT_VARIABLE _rc OUTPUT_VARIABLE _found ERROR_VARIABLE _error)
        else()
            set(_what "a file that is not a class")
            execute_process(COMMAND ${CMAKE_COMMAND} -E env LC_ALL=C
                    find "${_org}" -mindepth 1 -type f ! -name "*.class" -print
                RESULT_VARIABLE _rc OUTPUT_VARIABLE _found ERROR_VARIABLE _error)
        endif()
        if(NOT _rc EQUAL 0)
            string(STRIP "${_error}" _error)
            set(${_out_var} "its content cannot be checked: find failed (${_rc}): ${_error}" PARENT_SCOPE)
            return()
        endif()
        if(NOT _found STREQUAL "")
            # the first entry found (a line of the output, not split into a CMake list)
            string(FIND "${_found}" "\n" _end)
            if(NOT _end EQUAL -1)
                string(SUBSTRING "${_found}" 0 ${_end} _found)
            endif()
            set(${_out_var} "it has ${_what}: ${_found}" PARENT_SCOPE)
            return()
        endif()
    endforeach()
endfunction()

function(qore_jni_remove_build_dir_classes _out_var _source_dir _binary_dir)
    cmake_parse_arguments(_rm "" "UID" "" ${ARGN})
    set(${_out_var} "" PARENT_SCOPE)
    get_filename_component(_src "${_source_dir}" REALPATH)
    get_filename_component(_bin "${_binary_dir}" REALPATH)
    set(_org "${_bin}/org")
    set(_reason "")
    if(NOT EXISTS "${_org}" AND NOT IS_SYMLINK "${_org}")
        set(_reason "there is no ${_org}")
    elseif(_src STREQUAL _bin)
        set(_reason "the build directory is the source directory")
    elseif(IS_SYMLINK "${_org}" OR NOT IS_DIRECTORY "${_org}")
        set(_reason "${_org} is not a directory of the build tree")
    else()
        # org/ is not a link and the binary directory is resolved, so the first refusal below applies only to a binary
        # directory "/" (whose org/ is spelled "//org")
        get_filename_component(_org_real "${_org}" REALPATH)
        _qore_jni_path_in_dir(_org_in_bin "${_org_real}" "${_bin}")
        _qore_jni_path_in_dir(_src_in_org "${_src}" "${_org_real}")
        # org/ (<binary dir>/org) in the source tree, but not through a binary directory inside it, would need the
        # source directory to be org/ itself, which the second refusal below covers (the source directory in org/)
        if(NOT _org_real STREQUAL _org OR NOT _org_in_bin)
            set(_reason "${_org} is not in the build directory")
        elseif(_src_in_org)
            set(_reason "the source directory ${_src} is in ${_org}")
        elseif(NOT EXISTS "${_org}/${QORE_JNI_BUILD_DIR_CLASSES_MARKER}")
            set(_reason "${_org} has no ${QORE_JNI_BUILD_DIR_CLASSES_MARKER}: it is not the classes of an earlier build")
        else()
            _qore_jni_build_dir_classes_content(_content "${_org}")
            if(NOT _content STREQUAL "")
                set(_reason "${_org} is not only the classes of an earlier build: ${_content}")
            endif()
        endif()
    endif()
    if(NOT _reason STREQUAL "")
        set(${_out_var}_reason "${_reason}" PARENT_SCOPE)
        return()
    endif()

    # the files must be the user's: classes that root left there cannot be removed
    if(DEFINED _rm_UID)
        set(_uid "${_rm_UID}")
    else()
        qore_jni_current_uid(_uid)
    endif()
    if(_uid MATCHES "^[0-9]+$" AND NOT _uid EQUAL 0)
        execute_process(COMMAND ${CMAKE_COMMAND} -E env LC_ALL=C find "${_org}" ! -user "${_uid}" -exec ls -ldn {} +
            RESULT_VARIABLE _rc OUTPUT_VARIABLE _listed ERROR_VARIABLE _error)
        qore_jni_first_not_owned(_found "${_uid}" "${_org}" "${_listed}")
        if(_found STREQUAL "" AND NOT _rc EQUAL 0)
            message(FATAL_ERROR "cannot check the owner of the files in ${_org}: find failed (${_rc}):\n${_error}")
        endif()
        if(NOT _found STREQUAL "")
            execute_process(COMMAND id -g
                RESULT_VARIABLE _rc OUTPUT_VARIABLE _gid ERROR_QUIET OUTPUT_STRIP_TRAILING_WHITESPACE)
            if(NOT _rc EQUAL 0 OR NOT _gid MATCHES "^[0-9]+$")
                set(_gid "<your group>")
            endif()
            qore_jni_shell_quote(_quoted_org "${_org}")
            message(FATAL_ERROR
                "${_org} has the classes of an earlier build, which must be removed (qore#9532), but it has files "
                "that the user running CMake (uid ${_uid}) does not own, for example:\n"
                "  ${_found} (owned by uid ${_found_owner})\n"
                "They are usually left by a build or configure run as root.  Either give the files back to the owner:\n"
                "  sudo chown -R ${_uid}:${_gid} ${_quoted_org}\n"
                "or remove them:\n"
                "  sudo rm -r ${_quoted_org}\n"
                "and run cmake again.")
        endif()
    endif()
    file(REMOVE_RECURSE "${_org}")
    set(${_out_var} "${_org}" PARENT_SCOPE)
    set(${_out_var}_reason "the classes of an earlier build" PARENT_SCOPE)
endfunction()
