# Checks the owner checks of the build tree (cmake/QoreJniBuildOwner.cmake, qore#9532), with the uid passed in, so
# that they are tested without root:
# - the configure check passes for a user who is not root, and for root in a tree that root owns; it fails for root
#   (uid 0) in a tree that another user owns, and says to build as the owner and install with "sudo cmake --install"
# - the build check passes for the owner of every file and for root; it fails for another uid, naming a file of the
#   tree and how to fix it ("sudo chown -R", or a fresh build directory), also when the file is deep in the tree; it
#   does not check the install manifests that root writes there, and skips a file deleted while find runs
# - the script mode that the build runs does the same, with the uid of the user running it by default
# - a uid that is not a number and a build directory that does not exist (for a user who is not root, as root
#   returns at once) are errors
# - a build tree named by a symbolic link is checked through the link: the files and the owner of the directory that
#   it names, not of the link (a link to a directory of root, as the test cannot make files of another user unless it
#   runs as root)
#
# The cases with files of another user (a file of root deep in a tree of another user, the install manifests that root
# writes, a link owned by another user) need root to make such files: when the test does not run as root, it runs
# itself again as root of a user namespace ("podman unshare", with subordinate uids for the other users), in which
# they run; without podman, it says that they were skipped.  A shell in the namespace removes the scratch directory of
# that run after it, whether it passed or failed; the test checks this with a run that fails on purpose.
#
# The commands that the messages suggest quote the path for the shell: with a path that has spaces and single quotes,
# each one is valid shell syntax and names exactly that path (check-shell-hints.sh).
#
# Run with: cmake -DHELPER=<cmake/QoreJniBuildOwner.cmake> -DWORK=<scratch dir> -P test-build-tree-owner.cmake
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

include("${HELPER}")
include("${CMAKE_CURRENT_LIST_DIR}/check-shell-hints.cmake")

qore_jni_current_uid(_uid)
if(NOT _uid MATCHES "^[0-9]+$")
    message(FATAL_ERROR "the uid of the user running the test is not known: '${_uid}'")
endif()

# not root: the cases as root run in a user namespace (see above), in a scratch directory of their own; it has files of
# subordinate uids that the user cannot remove, so the root of the namespace removes it after the run, whether the run
# passed or failed (or was killed): a shell in the namespace runs the test and then removes the directory
#
# QORE_JNI_TEST_FORCE_USERNS_FAILURE=1 (a -D of the run as root of the namespace) makes that run fail after it gave
# files to another uid: the test runs it once to check that the directory is removed after a failure too
set(_userns_result "the cases as root ran natively")
if(_uid EQUAL 0 AND QORE_JNI_TEST_FORCE_USERNS_FAILURE)
    set(_force_failure TRUE)
else()
    set(_force_failure FALSE)
endif()
if(NOT _uid EQUAL 0)
    find_program(_podman NAMES podman)
    set(_userns_work "${WORK}-userns")
    if(_podman)
        execute_process(COMMAND "${_podman}" unshare true RESULT_VARIABLE _rc OUTPUT_QUIET ERROR_QUIET)
    endif()
    if(NOT _podman OR NOT _rc EQUAL 0)
        set(_userns_result "the cases as root were SKIPPED: no root, and no working \"podman unshare\"")
    else()
        # $1: cmake, $2: the scratch directory, then the arguments of the test; the lines are separate commands
        set(_userns_script [=[
cmake=$1
work=$2
shift 2
"$cmake" "$@"
rc=$?
if ! "$cmake" -E remove_directory "$work" || [ -e "$work" ]; then
    echo "ERROR: cannot remove $work" >&2
    rc=1
fi
exit $rc
]=])
        # runs the test as root of the namespace (with the further -D arguments) and sets _rc and _userns_out
        macro(run_userns)
            execute_process(COMMAND "${_podman}" unshare /bin/sh -c "${_userns_script}" sh
                    "${CMAKE_COMMAND}" "${_userns_work}"
                    "-DHELPER=${HELPER}" "-DWORK=${_userns_work}" ${ARGN} -P "${CMAKE_CURRENT_LIST_FILE}"
                RESULT_VARIABLE _rc OUTPUT_VARIABLE _userns_out ERROR_VARIABLE _userns_out)
        endmacro()
        # a failed run leaves no files behind
        run_userns(-DQORE_JNI_TEST_FORCE_USERNS_FAILURE=1)
        if(_rc EQUAL 0)
            message(FATAL_ERROR "the forced failure of the test in a user namespace did not fail:\n${_userns_out}")
        endif()
        string(FIND "${_userns_out}" "the forced failure of the cases as root" _pos)
        if(_pos EQUAL -1)
            message(FATAL_ERROR "the test in a user namespace did not fail where it was forced to:\n${_userns_out}")
        endif()
        if(EXISTS "${_userns_work}" OR IS_SYMLINK "${_userns_work}")
            message(FATAL_ERROR "the failed test in a user namespace left ${_userns_work}:\n${_userns_out}")
        endif()
        run_userns()
        if(NOT _rc EQUAL 0)
            message(FATAL_ERROR "the test as root of a user namespace failed (${_rc}):\n${_userns_out}")
        endif()
        string(FIND "${_userns_out}" "the cases as root ran natively" _pos)
        if(_pos EQUAL -1)
            message(FATAL_ERROR "the test in a user namespace did not run as root:\n${_userns_out}")
        endif()
        if(EXISTS "${_userns_work}" OR IS_SYMLINK "${_userns_work}")
            message(FATAL_ERROR "the test in a user namespace left ${_userns_work}:\n${_userns_out}")
        endif()
        set(_userns_result "the cases as root ran as root of a user namespace (podman unshare)")
    endif()
endif()
# a uid that owns nothing in the trees of the test
if(_uid EQUAL 54321)
    set(_other 54322)
else()
    set(_other 54321)
endif()

# a build tree owned by the user running the test, with a file deep in it
set(_tree "${WORK}/tree")
file(MAKE_DIRECTORY "${_tree}/CMakeFiles/jni.dir/src")
file(WRITE "${_tree}/CMakeFiles/jni.dir/src/Globals.cpp.o" "object\n")
file(WRITE "${_tree}/JavaClassCompilerOutput.inc" "inc\n")

qore_jni_path_owner_uid(_owner "${_tree}")
if(NOT _owner STREQUAL _uid)
    message(FATAL_ERROR "the owner of ${_tree} is '${_owner}', not ${_uid}")
endif()
qore_jni_path_owner_uid(_owner "${WORK}/no-such-file")
if(NOT _owner STREQUAL "")
    message(FATAL_ERROR "a missing file has the owner '${_owner}'")
endif()

# runs a check in a CMake of its own: the function call _call with the helper included, or the script mode of the
# helper with the further -D arguments when _call is SCRIPT; it must succeed (or fail with EXPECT_FAILURE); its output
# is in _out of the caller
set(_n 0)
function(run_check _what _call)
    cmake_parse_arguments(_chk "EXPECT_FAILURE" "" "" ${ARGN})
    if(_call STREQUAL "SCRIPT")
        set(_cmd ${CMAKE_COMMAND} ${_chk_UNPARSED_ARGUMENTS} -P "${HELPER}")
    else()
        math(EXPR _n "${_n} + 1")
        set(_n "${_n}" PARENT_SCOPE)
        file(WRITE "${WORK}/call-${_n}.cmake" "include(\"${HELPER}\")\n${_call}\nmessage(STATUS \"check passed\")\n")
        set(_cmd ${CMAKE_COMMAND} -P "${WORK}/call-${_n}.cmake")
    endif()
    execute_process(COMMAND ${_cmd} RESULT_VARIABLE _rc OUTPUT_VARIABLE _output ERROR_VARIABLE _output)
    if(_chk_EXPECT_FAILURE)
        if(_rc EQUAL 0)
            message(FATAL_ERROR "${_what} succeeded, but should have failed:\n${_output}")
        endif()
    elseif(NOT _rc EQUAL 0)
        message(FATAL_ERROR "${_what} failed (${_rc}):\n${_output}")
    endif()
    set(_out "${_output}" PARENT_SCOPE)
endfunction()

# the output of the last check has the text of the further arguments, with any whitespace for a space
function(check_output _when)
    string(CONCAT _expected ${ARGN})
    string(REGEX REPLACE "[ \t\r\n]+" " " _flat "${_out}")
    string(FIND "${_flat}" "${_expected}" _pos)
    if(_pos EQUAL -1)
        message(FATAL_ERROR "${_when}: the output does not have '${_expected}':\n${_out}")
    endif()
endfunction()

# 1. configure check
if(NOT _uid EQUAL 0)
    run_check("configure check of the owner" "qore_jni_check_configure_owner(${_uid} \"${_tree}\")")
    check_output("configure check of the owner" "check passed")
    run_check("configure check of another user who is not root"
        "qore_jni_check_configure_owner(${_other} \"${_tree}\")")
    # root in a tree that the user running the test owns
    set(_root_tree "${_tree}")
    set(_root_tree_owner "${_uid}")
else()
    # running as root: a tree that root owns passes, and one owned by another uid is made with chown
    run_check("configure check of root in a tree that root owns" "qore_jni_check_configure_owner(0 \"${_tree}\")")
    set(_root_tree "${WORK}/other-tree")
    file(MAKE_DIRECTORY "${_root_tree}")
    execute_process(COMMAND chown "${_other}" "${_root_tree}" RESULT_VARIABLE _rc)
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "chown ${_other} ${_root_tree} failed (${_rc})")
    endif()
    set(_root_tree_owner "${_other}")
    if(_force_failure)
        message(FATAL_ERROR "the forced failure of the cases as root (QORE_JNI_TEST_FORCE_USERNS_FAILURE), after "
            "${_root_tree} was given to uid ${_other}")
    endif()
endif()
run_check("configure check of root in a tree that another user owns"
    "qore_jni_check_configure_owner(0 \"${_root_tree}\")" EXPECT_FAILURE)
check_output("configure check of root in a tree that another user owns"
    "The build tree ${_root_tree} is owned by uid ${_root_tree_owner}, but CMake runs as root")
check_output("configure check of root in a tree that another user owns" "sudo cmake --install '${_root_tree}'")
check_output("configure check of root in a tree that another user owns" "cmake --build '${_root_tree}'")
run_check("configure check with a uid that is not a number" "qore_jni_check_configure_owner(root \"${_tree}\")"
    EXPECT_FAILURE)
check_output("configure check with a uid that is not a number" "the uid 'root' is not a number")

# 2. build check
run_check("build check of the owner" "qore_jni_check_build_owner(${_uid} \"${_tree}\")")
check_output("build check of the owner" "check passed")
run_check("build check of root" "qore_jni_check_build_owner(0 \"${_tree}\")")
run_check("build check of another user" "qore_jni_check_build_owner(${_other} \"${_tree}\")" EXPECT_FAILURE)
check_output("build check of another user"
    "The build tree ${_tree} has files that the user building it (uid ${_other}) does not own, for example:")
check_output("build check of another user" "(owned by uid ${_uid})")
check_output("build check of another user" "sudo chown -R ${_other}:")
check_output("build check of another user" " '${_tree}' or configure a fresh build directory")
check_output("build check of another user" "sudo cmake --install '${_tree}'")
# the file named is one of the tree
string(REGEX MATCH "for example:[ \t\r\n]+([^ \t\r\n]+) \\(owned by" _match "${_out}")
set(_named "${CMAKE_MATCH_1}")
if(NOT _named STREQUAL "${_tree}" AND NOT EXISTS "${_named}")
    message(FATAL_ERROR "the build check named '${_named}', which is not a file of ${_tree}:\n${_out}")
endif()
string(FIND "${_named}" "${_tree}" _pos)
if(NOT _pos EQUAL 0)
    message(FATAL_ERROR "the build check named '${_named}', which is not in ${_tree}:\n${_out}")
endif()

if(_uid EQUAL 0)
    # running as root: a tree that another user owns, but for one file deep in it that root owns, as a build of the
    # owner sees a tree after "sudo make install"; the check of the owner names that file
    set(_deep "${WORK}/deep-tree")
    file(MAKE_DIRECTORY "${_deep}/a/b/c")
    file(WRITE "${_deep}/a/b/c/root-owned.inc" "inc\n")
    file(WRITE "${_deep}/a/other.inc" "inc\n")
    execute_process(COMMAND chown -R "${_other}" "${_deep}" RESULT_VARIABLE _rc)
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "chown -R ${_other} ${_deep} failed (${_rc})")
    endif()
    execute_process(COMMAND chown 0 "${_deep}/a/b/c/root-owned.inc" RESULT_VARIABLE _rc)
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "chown 0 failed (${_rc})")
    endif()
    run_check("build check of the owner of a tree with a file of root"
        "qore_jni_check_build_owner(${_other} \"${_deep}\")" EXPECT_FAILURE)
    check_output("build check of the owner of a tree with a file of root"
        "${_deep}/a/b/c/root-owned.inc (owned by uid 0)")
    run_check("build check of root in a tree of another user" "qore_jni_check_build_owner(0 \"${_deep}\")")

    # the install manifests that "sudo cmake --install" writes in the tree of another user are not checked
    set(_manifest_tree "${WORK}/manifest-tree")
    file(MAKE_DIRECTORY "${_manifest_tree}/sub")
    file(WRITE "${_manifest_tree}/sub/built.o" "object\n")
    execute_process(COMMAND chown -R "${_other}" "${_manifest_tree}" RESULT_VARIABLE _rc)
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "chown -R ${_other} ${_manifest_tree} failed (${_rc})")
    endif()
    file(WRITE "${_manifest_tree}/install_manifest.txt" "/usr/lib/x\n")
    file(WRITE "${_manifest_tree}/install_manifest_runtime.txt" "/usr/lib/x\n")
    file(WRITE "${_manifest_tree}/install_local_manifest.txt" "/usr/lib/x\n")
    run_check("build check of a tree with install manifests of root"
        "qore_jni_check_build_owner(${_other} \"${_manifest_tree}\")")
    # ... but any other file of root is, also with separators of CMake lists and brackets in its name
    file(WRITE "${_manifest_tree}/sub/x;y[z].inc" "inc\n")
    run_check("build check of a tree with a file of root with an unusual name"
        "qore_jni_check_build_owner(${_other} \"${_manifest_tree}\")" EXPECT_FAILURE)
    # (check_output() joins its arguments, a CMake list, so the name is checked without its semicolon in one string)
    string(FIND "${_out}" "${_manifest_tree}/sub/x;y[z].inc (owned by uid 0)" _pos)
    if(_pos EQUAL -1)
        message(FATAL_ERROR "build check of a tree with a file of root with an unusual name: the output does not "
            "name ${_manifest_tree}/sub/x;y[z].inc:\n${_out}")
    endif()
    file(REMOVE "${_manifest_tree}/sub/x;y[z].inc")
    file(WRITE "${_manifest_tree}/sub/install_manifest.inc" "inc\n")
    run_check("build check of a tree with another file of root"
        "qore_jni_check_build_owner(${_other} \"${_manifest_tree}\")" EXPECT_FAILURE)
    check_output("build check of a tree with another file of root"
        "${_manifest_tree}/sub/install_manifest.inc (owned by uid 0)")
endif()

# 2a. the commands that the messages suggest quote the path for the shell: with a path that has spaces and single
# quotes, each one is valid shell syntax and, run with stubs for the commands, names exactly that path
set(_hint_tree "${WORK}/${QORE_JNI_HINT_DIR_NAME}")
file(MAKE_DIRECTORY "${_hint_tree}/sub")
file(WRITE "${_hint_tree}/sub/built.o" "object\n")
if(_uid EQUAL 0)
    execute_process(COMMAND chown -R "${_other}" "${_hint_tree}" RESULT_VARIABLE _rc)
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "chown -R ${_other} ${_hint_tree} failed (${_rc})")
    endif()
    set(_hint_owner "${_other}")
    # a third uid, as root can replace any file
    math(EXPR _hint_stranger "${_other} + 2")
else()
    set(_hint_owner "${_uid}")
    set(_hint_stranger "${_other}")
endif()
# (the tree is owned by another user than root: the user running the test, or the other uid when it runs as root)
run_check("configure check of root in a tree with quotes in its path"
    "qore_jni_check_configure_owner(0 [==[${_hint_tree}]==])" EXPECT_FAILURE)
check_output("configure check of root in a tree with quotes in its path" "is owned by uid ${_hint_owner}")
check_shell_hints("configure check of root in a tree with quotes in its path" "${_out}" "${_hint_tree}"
    "cmake --build" "sudo cmake --install")
run_check("build check of another user in a tree with quotes in its path"
    "qore_jni_check_build_owner(${_hint_stranger} [==[${_hint_tree}]==])" EXPECT_FAILURE)
check_output("build check of another user in a tree with quotes in its path" "(owned by uid ${_hint_owner})")
check_shell_hints("build check of another user in a tree with quotes in its path" "${_out}" "${_hint_tree}"
    "sudo chown -R" "cmake --build" "sudo cmake --install")

# 2b. the "ls -ldn" lines of the files that find listed: the first one whose owner is not the uid is named, also with
# separators of CMake lists, brackets, spaces and a link target in its name; a file deleted meanwhile has no line
run_check("first file not owned"
    "qore_jni_first_not_owned(_p 1000 /b \"drwxr-xr-x 2 1000 1000 4096 Dec 19 10:00 /b
-rw-r--r-- 1 1000 1000 1 Dec 19 10:00 /b/mine.o
-rw-r--r--. 1 0 0 1 Dec 19 10:00 /b/x;y[z] w.inc
-rw-r--r-- 1 0 0 1 Dec 19 10:00 /b/later.inc
\")
if(NOT _p STREQUAL \"/b/x;y[z] w.inc\" OR NOT _p_owner STREQUAL \"0\")
    message(FATAL_ERROR \"found '\${_p}' of '\${_p_owner}'\")
endif()")
run_check("first file not owned, a link"
    "qore_jni_first_not_owned(_p 1000 /b \"lrwxrwxrwx 1 0 0 3 Dec 19 10:00 /b/link -> /elsewhere\")
if(NOT _p STREQUAL \"/b/link\")
    message(FATAL_ERROR \"found '\${_p}'\")
endif()")
run_check("first file not owned, of files owned and no lines"
    "qore_jni_first_not_owned(_p 1000 /b \"-rw-r--r-- 1 1000 1000 1 Dec 19 10:00 /b/mine.o\n\")
qore_jni_first_not_owned(_q 1000 /b \"\")
if(NOT _p STREQUAL \"\" OR NOT _q STREQUAL \"\")
    message(FATAL_ERROR \"found '\${_p}' '\${_q}'\")
endif()")

run_check("build check with a uid that is not a number" "qore_jni_check_build_owner(\"\" \"${_tree}\")"
    EXPECT_FAILURE)
check_output("build check with a uid that is not a number" "the uid '' is not a number")
run_check("build check of a missing directory" "qore_jni_check_build_owner(${_other} \"${WORK}/no-such-dir\")"
    EXPECT_FAILURE)
check_output("build check of a missing directory" "${WORK}/no-such-dir is not a directory")

# 3. the script mode that the build runs
run_check("script check of the user running the test" SCRIPT "-DQORE_JNI_BUILD_DIR=${_tree}")
run_check("script check of the owner" SCRIPT "-DQORE_JNI_BUILD_DIR=${_tree}" "-DQORE_JNI_BUILD_UID=${_uid}")
run_check("script check of another user" SCRIPT "-DQORE_JNI_BUILD_DIR=${_tree}" "-DQORE_JNI_BUILD_UID=${_other}"
    EXPECT_FAILURE)
check_output("script check of another user" "does not own, for example:")
run_check("script check without a build directory" SCRIPT EXPECT_FAILURE)
check_output("script check without a build directory" "QORE_JNI_BUILD_DIR is required")

# 4. a build tree named by a symbolic link, as CMAKE_BINARY_DIR is when -B names one: the checks look at the directory
# that the link names (find does not descend into a start point that is a link, and "ls -ldn" of a link gives the
# owner of the link)
if(NOT _uid EQUAL 0)
    # a directory that root owns, with a file that root owns: one of the system, as the test cannot make one
    set(_foreign "")
    foreach(_candidate IN ITEMS "${CMAKE_ROOT}/Templates" "${CMAKE_ROOT}/include" "${CMAKE_ROOT}/Modules" /etc/skel
            /usr/share/misc)
        if(NOT IS_DIRECTORY "${_candidate}")
            continue()
        endif()
        qore_jni_path_owner_uid(_owner "${_candidate}")
        file(GLOB _files LIST_DIRECTORIES false "${_candidate}/*")
        if(_owner STREQUAL "0" AND _files)
            list(GET _files 0 _file)
            qore_jni_path_owner_uid(_file_owner "${_file}")
            if(_file_owner STREQUAL "0")
                set(_foreign "${_candidate}")
                break()
            endif()
        endif()
    endforeach()
    if(_foreign STREQUAL "")
        message(FATAL_ERROR "no directory of root with a file of root was found for the symbolic link cases")
    endif()
    get_filename_component(_foreign_real "${_foreign}" REALPATH)
    set(_foreign_link "${WORK}/link-to-root-dir")
    file(CREATE_LINK "${_foreign}" "${_foreign_link}" SYMBOLIC)
    # the build check of the owner of the link finds the files of root in the directory that it names
    run_check("build check of a link to a directory of root"
        "qore_jni_check_build_owner(${_uid} \"${_foreign_link}\")" EXPECT_FAILURE)
    check_output("build check of a link to a directory of root"
        "The build tree ${_foreign_real} has files that the user building it (uid ${_uid}) does not own")
    check_output("build check of a link to a directory of root" "(owned by uid 0)")
    run_check("script check of a link to a directory of root" SCRIPT "-DQORE_JNI_BUILD_DIR=${_foreign_link}"
        EXPECT_FAILURE)
    check_output("script check of a link to a directory of root" "(owned by uid 0)")
    # root configures in a directory that it owns, through a link that another user owns
    run_check("configure check of root through a link to a directory of root"
        "qore_jni_check_configure_owner(0 \"${_foreign_link}\")")
    # and not in a tree of another user through a link
    set(_tree_link "${WORK}/link-to-tree")
    file(CREATE_LINK "${_tree}" "${_tree_link}" SYMBOLIC)
    run_check("configure check of root through a link to a tree of another user"
        "qore_jni_check_configure_owner(0 \"${_tree_link}\")" EXPECT_FAILURE)
    check_output("configure check of root through a link to a tree of another user"
        "The build tree ${_tree} is owned by uid ${_uid}, but CMake runs as root")
    run_check("build check of the owner through a link to the tree"
        "qore_jni_check_build_owner(${_uid} \"${_tree_link}\")")
else()
    # running as root: a tree of another user with a file of root deep in it, named by a link that the other user owns
    set(_link_real "${WORK}/link-real")
    file(MAKE_DIRECTORY "${_link_real}/a/b")
    file(WRITE "${_link_real}/a/b/root-owned.inc" "inc\n")
    file(WRITE "${_link_real}/a/other.inc" "inc\n")
    execute_process(COMMAND chown -R "${_other}" "${_link_real}" RESULT_VARIABLE _rc)
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "chown -R ${_other} ${_link_real} failed (${_rc})")
    endif()
    execute_process(COMMAND chown 0 "${_link_real}/a/b/root-owned.inc" RESULT_VARIABLE _rc)
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "chown 0 failed (${_rc})")
    endif()
    set(_link "${WORK}/link")
    file(CREATE_LINK "${_link_real}" "${_link}" SYMBOLIC)
    execute_process(COMMAND chown -h "${_other}" "${_link}" RESULT_VARIABLE _rc)
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "chown -h ${_other} ${_link} failed (${_rc})")
    endif()
    run_check("build check of the owner through a link to the tree"
        "qore_jni_check_build_owner(${_other} \"${_link}\")" EXPECT_FAILURE)
    check_output("build check of the owner through a link to the tree"
        "${_link_real}/a/b/root-owned.inc (owned by uid 0)")
    run_check("script check of the owner through a link to the tree" SCRIPT "-DQORE_JNI_BUILD_DIR=${_link}"
        "-DQORE_JNI_BUILD_UID=${_other}" EXPECT_FAILURE)
    check_output("script check of the owner through a link to the tree"
        "${_link_real}/a/b/root-owned.inc (owned by uid 0)")
    # root configures through a link of root to a tree of another user
    set(_root_link "${WORK}/root-link")
    file(CREATE_LINK "${_link_real}" "${_root_link}" SYMBOLIC)
    run_check("configure check of root through a link to a tree of another user"
        "qore_jni_check_configure_owner(0 \"${_root_link}\")" EXPECT_FAILURE)
    check_output("configure check of root through a link to a tree of another user"
        "The build tree ${_link_real} is owned by uid ${_other}, but CMake runs as root")
endif()

# the trees given to another uid would make the build check of the build tree that runs the test fail
if(_uid EQUAL 0)
    file(REMOVE_RECURSE "${_root_tree}" "${_deep}" "${_manifest_tree}" "${_link_real}" "${_hint_tree}")
    file(REMOVE "${_link}" "${_root_link}")
endif()

message(STATUS "${_userns_result}")
message(STATUS "the owner checks of the build tree work as documented")
