# Checks qore_jni_remove_build_dir_classes() (cmake/QoreJniBuildDirClasses.cmake, qore#9532): the org/ classes that
# an earlier build compiled into the build directory are removed, and nothing else:
# - removed: <build>/org with org/qore/jni/QoreJavaApi.class, in a build directory next to the sources, inside them
#   (<source>/build), or named by a symbolic link
# - kept: an in-source build, also when -B names a link to the source directory (-S /real -B /link-to-real); an org/
#   without the marker class; an org/ that is a link (to the source tree, or to a directory elsewhere); a build
#   directory whose org/ is the source directory itself; a file named org
# - kept: a source checkout inside org/; an org/ with a CMakeLists.txt, another file that is not a class, a .git
#   directory, a symbolic link (also one named like a class), a named pipe, or a name with a bracket or a semicolon
#   (which a CMake list cannot hold: "[a.class", "notes.txt", "z].class")
# - an error, naming a file and the fix, when the user does not own every file under org/; the commands of the fix
#   quote the path for the shell
# - nothing to do without org/
#
# Run with: cmake -DHELPER=<cmake/QoreJniBuildDirClasses.cmake> -DWORK=<scratch dir> -P test-build-dir-classes.cmake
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
get_filename_component(WORK "${WORK}" REALPATH)

include("${HELPER}")
include("${CMAKE_CURRENT_LIST_DIR}/check-shell-hints.cmake")

set(_marker qore/jni/QoreJavaApi.class)

# a source tree with the Java sources of the module and an org/ directory of its own, as a source tree can have
function(make_source _dir)
    file(MAKE_DIRECTORY "${_dir}/src/java/org/qore/jni")
    file(WRITE "${_dir}/src/java/org/qore/jni/QoreJavaApi.java" "class QoreJavaApi {}\n")
    file(WRITE "${_dir}/CMakeLists.txt" "project(x)\n")
    file(MAKE_DIRECTORY "${_dir}/org/qore/jni")
    file(WRITE "${_dir}/org/${_marker}" "source tree class\n")
endfunction()

# the classes of an earlier build in _dir/org
function(make_classes _dir)
    file(MAKE_DIRECTORY "${_dir}/org/qore/jni" "${_dir}/org/qore/lang")
    file(WRITE "${_dir}/org/${_marker}" "class\n")
    file(WRITE "${_dir}/org/qore/lang/QoreClosure.class" "class\n")
endfunction()

# runs the removal; _expect is REMOVED (the directory _expected must be gone, and a path removed reported) or KEPT
# (the reason must have the text _expected)
function(check_removal _what _src _bin _expect _expected)
    qore_jni_remove_build_dir_classes(_removed "${_src}" "${_bin}")
    if(_expect STREQUAL "REMOVED")
        if(_removed STREQUAL "")
            message(FATAL_ERROR "${_what}: removed nothing, not ${_expected} (${_removed_reason})")
        endif()
        if(EXISTS "${_expected}")
            message(FATAL_ERROR "${_what}: ${_expected} still exists")
        endif()
    else()
        if(NOT _removed STREQUAL "")
            message(FATAL_ERROR "${_what}: removed '${_removed}', but should have kept it")
        endif()
        string(FIND "${_removed_reason}" "${_expected}" _pos)
        if(_pos EQUAL -1)
            message(FATAL_ERROR "${_what}: the reason '${_removed_reason}' does not have '${_expected}'")
        endif()
    endif()
endfunction()

function(check_exists _what)
    foreach(_path IN LISTS ARGN)
        if(NOT EXISTS "${_path}")
            message(FATAL_ERROR "${_what}: ${_path} was removed")
        endif()
    endforeach()
endfunction()

# 1. a build directory next to the sources
make_source("${WORK}/s1")
make_classes("${WORK}/b1")
check_removal("a build directory next to the sources" "${WORK}/s1" "${WORK}/b1" REMOVED "${WORK}/b1/org")
check_exists("a build directory next to the sources" "${WORK}/s1/org/${_marker}"
    "${WORK}/s1/src/java/org/qore/jni/QoreJavaApi.java")

# 2. a build directory inside the sources (<source>/build)
make_source("${WORK}/s2")
make_classes("${WORK}/s2/build")
check_removal("a build directory inside the sources" "${WORK}/s2" "${WORK}/s2/build" REMOVED "${WORK}/s2/build/org")
check_exists("a build directory inside the sources" "${WORK}/s2/org/${_marker}")

# 3. a build directory named by a link
make_source("${WORK}/s3")
make_classes("${WORK}/b3-real")
file(CREATE_LINK "${WORK}/b3-real" "${WORK}/b3-link" SYMBOLIC)
check_removal("a build directory named by a link" "${WORK}/s3" "${WORK}/b3-link" REMOVED "${WORK}/b3-real/org")

# 4. an in-source build
make_source("${WORK}/s4")
check_removal("an in-source build" "${WORK}/s4" "${WORK}/s4" KEPT "the build directory is the source directory")
check_exists("an in-source build" "${WORK}/s4/org/${_marker}")

# 5. an in-source build with -B naming a link to the source directory (-S /real -B /link-to-real), and with -S naming
# a link to it
make_source("${WORK}/s5")
file(CREATE_LINK "${WORK}/s5" "${WORK}/s5-link" SYMBOLIC)
check_removal("-S <real> -B <link to real>" "${WORK}/s5" "${WORK}/s5-link" KEPT
    "the build directory is the source directory")
check_removal("-S <link to real> -B <real>" "${WORK}/s5-link" "${WORK}/s5" KEPT
    "the build directory is the source directory")
check_exists("-S <real> -B <link to real>" "${WORK}/s5/org/${_marker}")

# 6. org/ without the marker class
make_source("${WORK}/s6")
file(MAKE_DIRECTORY "${WORK}/b6/org/example")
file(WRITE "${WORK}/b6/org/example/Other.class" "class\n")
check_removal("org/ without the marker" "${WORK}/s6" "${WORK}/b6" KEPT "has no ${_marker}")
check_exists("org/ without the marker" "${WORK}/b6/org/example/Other.class")

# 7. org/ that is a link: to the org/ of the source tree, and to classes elsewhere
make_source("${WORK}/s7")
file(MAKE_DIRECTORY "${WORK}/b7")
file(CREATE_LINK "${WORK}/s7/org" "${WORK}/b7/org" SYMBOLIC)
check_removal("org/ linked to the source tree" "${WORK}/s7" "${WORK}/b7" KEPT "is not a directory of the build tree")
check_exists("org/ linked to the source tree" "${WORK}/s7/org/${_marker}")
if(NOT IS_SYMLINK "${WORK}/b7/org")
    message(FATAL_ERROR "org/ linked to the source tree: the link was removed")
endif()
make_classes("${WORK}/elsewhere")
file(MAKE_DIRECTORY "${WORK}/b7b")
file(CREATE_LINK "${WORK}/elsewhere/org" "${WORK}/b7b/org" SYMBOLIC)
check_removal("org/ linked elsewhere" "${WORK}/s7" "${WORK}/b7b" KEPT "is not a directory of the build tree")
check_exists("org/ linked elsewhere" "${WORK}/elsewhere/org/${_marker}")

# 8. the source directory is the org/ of the build directory
file(MAKE_DIRECTORY "${WORK}/b8")
make_source("${WORK}/b8/org")
file(MAKE_DIRECTORY "${WORK}/b8/org/qore/jni")
file(WRITE "${WORK}/b8/org/${_marker}" "source tree file\n")
check_removal("the source directory is org/ of the build directory" "${WORK}/b8/org" "${WORK}/b8" KEPT
    "${WORK}/b8/org is in")
check_exists("the source directory is org/ of the build directory" "${WORK}/b8/org/${_marker}"
    "${WORK}/b8/org/src/java/org/qore/jni/QoreJavaApi.java")

# 9. a file named org, and no org/
make_source("${WORK}/s9")
file(MAKE_DIRECTORY "${WORK}/b9")
file(WRITE "${WORK}/b9/org" "file\n")
check_removal("a file named org" "${WORK}/s9" "${WORK}/b9" KEPT "is not a directory of the build tree")
check_exists("a file named org" "${WORK}/b9/org")
file(MAKE_DIRECTORY "${WORK}/b9b")
check_removal("no org/" "${WORK}/s9" "${WORK}/b9b" KEPT "there is no ${WORK}/b9b/org")

# 10. a source checkout inside org/ of the build directory, next to the classes of an earlier build
make_classes("${WORK}/b10")
make_source("${WORK}/b10/org/src-checkout")
file(WRITE "${WORK}/b10/org/src-checkout/user-file.txt" "work of the user\n")
check_removal("a source checkout inside org/" "${WORK}/b10/org/src-checkout" "${WORK}/b10" KEPT
    "the source directory ${WORK}/b10/org/src-checkout is in ${WORK}/b10/org")
check_exists("a source checkout inside org/" "${WORK}/b10/org/src-checkout/user-file.txt" "${WORK}/b10/org/${_marker}")

# 11. org/ with the marker, but also with something that a build never compiles there: a CMakeLists.txt, any other
# file, a .git directory, a symbolic link
make_source("${WORK}/s11")
set(_n11 0)
foreach(_extra IN ITEMS CMakeLists.txt qore/notes.txt .git qore/link)
    math(EXPR _n11 "${_n11} + 1")
    set(_b "${WORK}/b11-${_n11}")
    make_classes("${_b}")
    if(_extra STREQUAL ".git")
        file(MAKE_DIRECTORY "${_b}/org/.git/objects")
        set(_expected "it has a .git directory: ${_b}/org/.git")
    elseif(_extra STREQUAL "qore/link")
        file(CREATE_LINK "${_b}/org/qore/jni" "${_b}/org/qore/link" SYMBOLIC)
        set(_expected "it has a symbolic link: ${_b}/org/qore/link")
    else()
        file(WRITE "${_b}/org/${_extra}" "not a class\n")
        set(_expected "it has a file that is not a class: ${_b}/org/${_extra}")
    endif()
    check_removal("org/ with ${_extra}" "${WORK}/s11" "${_b}" KEPT "${_expected}")
    check_exists("org/ with ${_extra}" "${_b}/org/${_extra}" "${_b}/org/${_marker}")
endforeach()

# 11b. names that a CMake list cannot hold, which the content check must not miss: a bracket joins the names up to the
# next bracket into one list element (here "[a.class", "notes.txt" and "z].class", which ends in .class), a single
# "[" joins all the names after it (the non-class file is hidden when the last name is a class), and a semicolon
# splits a name; also a link named like a class, and a named pipe named like a class
# (each path is checked on its own: a list of these paths would be split and joined the same way)
function(check_kept_path _what _path)
    if(NOT EXISTS "${_path}" AND NOT IS_SYMLINK "${_path}")
        message(FATAL_ERROR "${_what}: ${_path} was removed")
    endif()
endfunction()
make_source("${WORK}/s11b")
set(_b "${WORK}/b11b-brackets")
make_classes("${_b}")
file(WRITE "${_b}/org/[a.class" "class\n")
file(WRITE "${_b}/org/notes.txt" "work of the user\n")
file(WRITE "${_b}/org/z].class" "class\n")
check_removal("org/ with [a.class, notes.txt and z].class" "${WORK}/s11b" "${_b}" KEPT
    "it has a name with a bracket or a semicolon: ${_b}/org/")
check_kept_path("org/ with [a.class, notes.txt and z].class" "${_b}/org/notes.txt")
check_kept_path("org/ with [a.class, notes.txt and z].class" "${_b}/org/[a.class")
check_kept_path("org/ with [a.class, notes.txt and z].class" "${_b}/org/${_marker}")

set(_b "${WORK}/b11b-open-bracket")
make_classes("${_b}")
file(MAKE_DIRECTORY "${_b}/org/a")
file(WRITE "${_b}/org/a/[x.class" "class\n")
file(WRITE "${_b}/org/a/notes.txt" "work of the user\n")
check_removal("org/ with a single [x.class before a file that is not a class" "${WORK}/s11b" "${_b}" KEPT
    "it has a name with a bracket or a semicolon: ${_b}/org/a/[x.class")
check_kept_path("org/ with a single [x.class before a file that is not a class" "${_b}/org/a/notes.txt")

string(ASCII 59 _semicolon)
set(_b "${WORK}/b11b-semicolon")
make_classes("${_b}")
file(WRITE "${_b}/org/x${_semicolon}y.class" "class\n")
check_removal("org/ with a name with a semicolon" "${WORK}/s11b" "${_b}" KEPT
    "it has a name with a bracket or a semicolon: ${_b}/org/x${_semicolon}y.class")
check_kept_path("org/ with a name with a semicolon" "${_b}/org/x${_semicolon}y.class")

set(_b "${WORK}/b11b-class-link")
make_classes("${_b}")
file(WRITE "${WORK}/s11b/outside.txt" "work of the user\n")
file(CREATE_LINK "${WORK}/s11b/outside.txt" "${_b}/org/qore/linked.class" SYMBOLIC)
check_removal("org/ with a link named like a class" "${WORK}/s11b" "${_b}" KEPT
    "it has a symbolic link: ${_b}/org/qore/linked.class")
check_kept_path("org/ with a link named like a class" "${_b}/org/qore/linked.class")
check_kept_path("org/ with a link named like a class" "${WORK}/s11b/outside.txt")

find_program(_mkfifo NAMES mkfifo)
if(_mkfifo)
    set(_b "${WORK}/b11b-fifo")
    make_classes("${_b}")
    execute_process(COMMAND "${_mkfifo}" "${_b}/org/qore/pipe.class" RESULT_VARIABLE _rc)
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "mkfifo failed (${_rc})")
    endif()
    check_removal("org/ with a named pipe named like a class" "${WORK}/s11b" "${_b}" KEPT
        "it has a file that is not a regular file: ${_b}/org/qore/pipe.class")
    check_kept_path("org/ with a named pipe named like a class" "${_b}/org/qore/pipe.class")
endif()

# 12. classes that the user running CMake does not own (as root leaves them): an error that names a file and the fix,
# and nothing is removed; a uid that owns no file of the test stands for the user
make_source("${WORK}/s12")
make_classes("${WORK}/b12")
qore_jni_current_uid(_me)
if(_me EQUAL 54321)
    set(_stranger 54322)
else()
    set(_stranger 54321)
endif()
file(WRITE "${WORK}/call-12.cmake" "include(\"${HELPER}\")
qore_jni_remove_build_dir_classes(_r \"${WORK}/s12\" \"${WORK}/b12\" UID ${_stranger})
message(STATUS \"removed '\${_r}'\")
")
execute_process(COMMAND ${CMAKE_COMMAND} -P "${WORK}/call-12.cmake" RESULT_VARIABLE _rc OUTPUT_VARIABLE _out
    ERROR_VARIABLE _out)
if(_rc EQUAL 0)
    message(FATAL_ERROR "classes of another user: the removal did not fail:\n${_out}")
endif()
string(REGEX REPLACE "[ \t\r\n]+" " " _flat "${_out}")
foreach(_text IN ITEMS "${WORK}/b12/org has the classes of an earlier build, which must be removed"
        "that the user running CMake (uid ${_stranger}) does not own, for example:" "(owned by uid ${_me})"
        "sudo chown -R ${_stranger}:" "sudo rm -r '${WORK}/b12/org'")
    string(FIND "${_flat}" "${_text}" _pos)
    if(_pos EQUAL -1)
        message(FATAL_ERROR "classes of another user: the error does not have '${_text}':\n${_out}")
    endif()
endforeach()
check_exists("classes of another user" "${WORK}/b12/org/${_marker}")
# ... and the classes of the user are removed
check_removal("classes of the user" "${WORK}/s12" "${WORK}/b12" REMOVED "${WORK}/b12/org")

# 12b. the commands of that error quote the path for the shell: with a path that has spaces and single quotes, each
# one is valid shell syntax and, run with stubs for the commands, names exactly org/ of that build directory
set(_b "${WORK}/${QORE_JNI_HINT_DIR_NAME}")
make_classes("${_b}")
file(WRITE "${WORK}/call-12b.cmake" "include([==[${HELPER}]==])
qore_jni_remove_build_dir_classes(_r [==[${WORK}/s12]==] [==[${_b}]==] UID ${_stranger})
")
execute_process(COMMAND ${CMAKE_COMMAND} -P "${WORK}/call-12b.cmake" RESULT_VARIABLE _rc OUTPUT_VARIABLE _out
    ERROR_VARIABLE _out)
if(_rc EQUAL 0)
    message(FATAL_ERROR "classes of another user in a path with quotes: the removal did not fail:\n${_out}")
endif()
check_shell_hints("classes of another user in a path with quotes" "${_out}" "${_b}/org" "sudo chown -R" "sudo rm -r")
check_kept_path("classes of another user in a path with quotes" "${_b}/org/${_marker}")

message(STATUS "the classes of an earlier build are removed from the build directory only")
