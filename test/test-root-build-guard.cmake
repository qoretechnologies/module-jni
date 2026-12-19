# Checks the guard of the build rules against builds run as root in a build tree that another user owns
# (cmake/qore-jni-root-build-guard.sh and qore_jni_setup_root_build_guard() in cmake/QoreJniBuildOwner.cmake,
# qore#9532).  The uid of the user running a step is that of a fake "id" first in the PATH, so that the test runs
# without root:
# 1. the guard script: as root in a tree of another user (also named by a symbolic link), it fails before the command,
#    naming the tree and the fix; as the owner, and as root in a tree of root (also through a link of the owner to
#    it), it runs the command with its arguments
#    and its exit status; as root, it runs the commands that build nothing (the install scripts of CMake, a
#    reconfigure, an echo, a command marked as exempt) without the check; it needs a build directory and a command;
#    the commands that it suggests quote the path for the shell (a path with spaces and single quotes:
#    check-shell-hints.sh)
# 2. qore_jni_root_build_guard_owner(): the owner of a tree of another user, through a link too, and "" for a tree of
#    root; the setup sets no guard for a path with a quote, a dollar sign, a backquote, a number sign, a semicolon or a
#    newline; it puts the guard ahead of the launchers set before, which it keeps
# 3. a small project with a library, a custom command and a custom target that runs on every build (marked as exempt),
#    for the Makefile generator and Ninja (each when it is found): it builds as the owner; an install as root of the
#    up-to-date tree works and runs the exempt target; an install as root fails when a custom command, a compile or
#    only a link is out of date (made so with explicit times, without waiting), before it runs, and leaves the outputs
#    as they were; the owner builds the tree again
#
# Run with: cmake -DHELPER=<cmake/QoreJniBuildOwner.cmake> -DGUARD=<cmake/qore-jni-root-build-guard.sh>
#     -DWORK=<scratch dir> -P test-root-build-guard.cmake
#
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

foreach(_required IN ITEMS HELPER GUARD WORK)
    if(NOT DEFINED ${_required})
        message(FATAL_ERROR "${_required} is required")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")
get_filename_component(WORK "${WORK}" REALPATH)

include("${HELPER}")
include("${CMAKE_CURRENT_LIST_DIR}/check-shell-hints.cmake")

qore_jni_current_uid(_uid)
if(NOT _uid MATCHES "^[0-9]+$")
    message(FATAL_ERROR "the uid of the user running the test is not known: '${_uid}'")
endif()
# the owner of the trees of the test: the user running it, or another uid when that is root (the trees are given to
# it with chown)
if(_uid EQUAL 0)
    set(_owner 54321)
else()
    set(_owner "${_uid}")
endif()

# makes a directory of the owner
function(make_owned_dir _dir)
    file(MAKE_DIRECTORY "${_dir}")
    if(_uid EQUAL 0)
        execute_process(COMMAND chown -R "${_owner}" "${_dir}" RESULT_VARIABLE _rc)
        if(NOT _rc EQUAL 0)
            message(FATAL_ERROR "chown -R ${_owner} ${_dir} failed (${_rc})")
        endif()
    endif()
endfunction()

# fake "id" commands that print uid 0 and the uid of the owner
foreach(_who IN ITEMS root owner)
    if(_who STREQUAL "root")
        set(_print 0)
    else()
        set(_print "${_owner}")
    endif()
    file(MAKE_DIRECTORY "${WORK}/fake-${_who}")
    file(WRITE "${WORK}/fake-${_who}/id" "#!/bin/sh\necho ${_print}\n")
    execute_process(COMMAND chmod 755 "${WORK}/fake-${_who}/id" RESULT_VARIABLE _rc)
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "chmod failed (${_rc})")
    endif()
endforeach()

# runs a command as _who (root or owner), with the further arguments up to EXPECT_FAILURE or ENV; it must succeed
# (or fail with EXPECT_FAILURE); ENV gives more variables of the environment; its output (standard output, then
# standard error) is in _out of the caller, its standard output alone in _stdout, and its exit status in _rc: an exact
# check uses _stdout, since a process may write to standard error what the test does not expect (a preloaded libjsig
# warns there in the JDK 21 image)
function(run_as _who _what)
    cmake_parse_arguments(_run "EXPECT_FAILURE" "" "ENV" ${ARGN})
    execute_process(COMMAND ${CMAKE_COMMAND} -E env "PATH=${WORK}/fake-${_who}:$ENV{PATH}" ${_run_ENV}
            ${_run_UNPARSED_ARGUMENTS}
        RESULT_VARIABLE _rc OUTPUT_VARIABLE _stdout ERROR_VARIABLE _stderr)
    set(_output "${_stdout}${_stderr}")
    if(_run_EXPECT_FAILURE)
        if(_rc EQUAL 0)
            message(FATAL_ERROR "${_what} succeeded, but should have failed:\n${_output}")
        endif()
    elseif(NOT _rc EQUAL 0)
        message(FATAL_ERROR "${_what} failed (${_rc}):\n${_output}")
    endif()
    set(_out "${_output}" PARENT_SCOPE)
    set(_stdout "${_stdout}" PARENT_SCOPE)
    set(_rc "${_rc}" PARENT_SCOPE)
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

function(check_no_output _when)
    string(CONCAT _unexpected ${ARGN})
    string(FIND "${_out}" "${_unexpected}" _pos)
    if(NOT _pos EQUAL -1)
        message(FATAL_ERROR "${_when}: the output has '${_unexpected}':\n${_out}")
    endif()
endfunction()

# a directory that root owns: one of the system when the test does not run as root
if(_uid EQUAL 0)
    set(_root_dir "${WORK}/root-dir")
    file(MAKE_DIRECTORY "${_root_dir}")
else()
    set(_root_dir "")
    foreach(_candidate IN ITEMS "${CMAKE_ROOT}/Templates" "${CMAKE_ROOT}" /etc /usr)
        qore_jni_path_owner_uid(_candidate_owner "${_candidate}")
        if(IS_DIRECTORY "${_candidate}" AND _candidate_owner STREQUAL "0")
            get_filename_component(_root_dir "${_candidate}" REALPATH)
            break()
        endif()
    endforeach()
    if(_root_dir STREQUAL "")
        message(FATAL_ERROR "no directory of root was found")
    endif()
endif()

# 1. the guard script
set(_tree "${WORK}/tree")
make_owned_dir("${_tree}")
set(_tree_link "${WORK}/tree-link")
file(CREATE_LINK "${_tree}" "${_tree_link}" SYMBOLIC)
set(_marker "${WORK}/marker")

foreach(_dir IN ITEMS "${_tree}" "${_tree_link}")
    run_as(root "the guard as root in a tree of uid ${_owner} (${_dir})"
        /bin/sh "${GUARD}" "${_dir}" ${CMAKE_COMMAND} -E touch "${_marker}" EXPECT_FAILURE)
    if(NOT _rc EQUAL 1)
        message(FATAL_ERROR "the guard as root in a tree of another user exited with ${_rc}, not 1:\n${_out}")
    endif()
    check_output("the guard as root (${_dir})"
        "ERROR: the build tree ${_dir} is owned by uid ${_owner}, but this build step runs as root")
    check_output("the guard as root (${_dir})" "cmake --build '${_dir}'")
    check_output("the guard as root (${_dir})" "sudo cmake --install '${_dir}'")
    if(EXISTS "${_marker}")
        message(FATAL_ERROR "the guard as root in a tree of another user ran the command")
    endif()
endforeach()

# the commands that the guard suggests quote the path for the shell: with a path that has spaces and single quotes,
# each one is valid shell syntax and, run with stubs for the commands, names exactly that path
set(_hint_tree "${WORK}/${QORE_JNI_HINT_DIR_NAME}")
make_owned_dir("${_hint_tree}")
run_as(root "the guard as root in a tree with quotes in its path"
    /bin/sh "${GUARD}" "${_hint_tree}" ${CMAKE_COMMAND} -E touch "${_marker}" EXPECT_FAILURE)
check_output("the guard as root in a tree with quotes in its path" "is owned by uid ${_owner}")
check_shell_hints("the guard as root in a tree with quotes in its path" "${_out}" "${_hint_tree}"
    "cmake --build" "sudo cmake --install")
if(EXISTS "${_marker}")
    message(FATAL_ERROR "the guard as root in a tree with quotes in its path ran the command")
endif()

# a link owned by the owner to a directory of root: the guard looks at the directory ("ls -ldn <dir>/"), not at the
# link, so root runs the command there
set(_root_link "${WORK}/root-dir-link")
file(CREATE_LINK "${_root_dir}" "${_root_link}" SYMBOLIC)
if(_uid EQUAL 0)
    execute_process(COMMAND chown -h "${_owner}" "${_root_link}" RESULT_VARIABLE _rc)
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "chown -h ${_owner} ${_root_link} failed (${_rc})")
    endif()
endif()
qore_jni_path_owner_uid(_link_owner "${_root_link}")
if(NOT _link_owner STREQUAL _owner)
    message(FATAL_ERROR "the link ${_root_link} is owned by '${_link_owner}', not ${_owner}")
endif()
run_as(root "the guard as root through a link of uid ${_owner} to a directory of root" /bin/sh "${GUARD}"
    "${_root_link}" ${CMAKE_COMMAND} -E touch "${_marker}")
if(NOT EXISTS "${_marker}")
    message(FATAL_ERROR "the guard as root through a link to a directory of root did not run the command")
endif()
file(REMOVE "${_marker}")

run_as(owner "the guard as the owner" /bin/sh "${GUARD}" "${_tree}" ${CMAKE_COMMAND} -E touch "${_marker}")
if(NOT EXISTS "${_marker}")
    message(FATAL_ERROR "the guard as the owner did not run the command")
endif()
file(REMOVE "${_marker}")
run_as(root "the guard as root in a tree of root" /bin/sh "${GUARD}" "${_root_dir}" ${CMAKE_COMMAND} -E touch
    "${_marker}")
if(NOT EXISTS "${_marker}")
    message(FATAL_ERROR "the guard as root in a tree of root did not run the command")
endif()
# the arguments are passed as they are, and the exit status of the command is the one of the guard
file(WRITE "${WORK}/args.sh" "printf '<%s>' \"\$@\"\nexit 7\n")
run_as(owner "the guard with arguments" /bin/sh "${GUARD}" "${_tree}" /bin/sh "${WORK}/args.sh" "a b" "*" "x'y"
    EXPECT_FAILURE)
if(NOT _rc EQUAL 7)
    message(FATAL_ERROR "the guard exited with ${_rc}, not the 7 of the command:\n${_out}")
endif()
if(NOT _stdout STREQUAL "<a b><*><x'y>")
    message(FATAL_ERROR "the guard changed the arguments: '${_stdout}'\n${_out}")
endif()
# the commands that build nothing run as root without the check: the install scripts, a reconfigure, an echo and a
# command marked as exempt
set(_exempt_n 0)
foreach(_exempt IN ITEMS "-P;cmake_install.cmake" "-DCMAKE_INSTALL_DO_STRIP=1;-P;cmake_install.cmake"
        "--regenerate-during-build;-Sx;-By" "-E;echo;text" "-E;env;QORE_JNI_ROOT_BUILD_GUARD_EXEMPT=1;x")
    math(EXPR _exempt_n "${_exempt_n} + 1")
    # the command (as the cmake of a rule) prints its arguments
    file(WRITE "${WORK}/exempt-${_exempt_n}.sh" "#!/bin/sh\necho \"exempt command ran: \$*\"\n")
    execute_process(COMMAND chmod 755 "${WORK}/exempt-${_exempt_n}.sh" RESULT_VARIABLE _rc)
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "chmod failed (${_rc})")
    endif()
    run_as(root "the guard as root with the command '${_exempt}'" /bin/sh "${GUARD}" "${_tree}"
        "${WORK}/exempt-${_exempt_n}.sh" ${_exempt})
    string(REPLACE ";" " " _args "${_exempt}")
    check_output("the guard as root with the command '${_exempt}'" "exempt command ran: ${_args}")
endforeach()
# ... but not the same words elsewhere, nor another variable
foreach(_checked IN ITEMS "cmake_install.cmake" "-E;env;OTHER=1;x" "-E;copy;a;b" "-D;cmake_install.cmake"
        "-E;env;QORE_JNI_ROOT_BUILD_GUARD_EXEMPT=0;x")
    run_as(root "the guard as root with the command '${_checked}'" /bin/sh "${GUARD}" "${_tree}"
        "${WORK}/exempt-1.sh" ${_checked} EXPECT_FAILURE)
    check_output("the guard as root with the command '${_checked}'"
        "ERROR: the build tree ${_tree} is owned by uid ${_owner}, but this build step runs as root")
endforeach()

run_as(owner "the guard without a command" /bin/sh "${GUARD}" "${_tree}" EXPECT_FAILURE)
if(NOT _rc EQUAL 2)
    message(FATAL_ERROR "the guard without a command exited with ${_rc}, not 2:\n${_out}")
endif()
check_output("the guard without a command" "usage:")

# 2. the owner of a tree that the guard applies to
qore_jni_root_build_guard_owner(_found "${_tree}")
qore_jni_root_build_guard_owner(_found_link "${_tree_link}")
qore_jni_root_build_guard_owner(_found_root "${_root_dir}")
if(NOT _found STREQUAL _owner OR NOT _found_link STREQUAL _owner OR NOT _found_root STREQUAL "")
    message(FATAL_ERROR "the guard owners are '${_found}', '${_found_link}' and '${_found_root}', not '${_owner}', "
        "'${_owner}' and ''")
endif()

# 2b. the guard is not set when the path of the build tree has a character that would break the launcher: a quote, a
# dollar sign, a backquote, a number sign, a semicolon (which splits the launcher lists) or a newline; it
# is set for a plain path (the setup as a project with the Makefile generator would call it, with the path in the
# environment, so that no CMake list or quoting changes it)
file(WRITE "${WORK}/setup.cmake" "set(CMAKE_GENERATOR \"Unix Makefiles\")
include(\"${HELPER}\")
qore_jni_setup_root_build_guard(\"\$ENV{QORE_JNI_GUARD_TEST_DIR}\" \"${GUARD}\")
if(QORE_JNI_ROOT_BUILD_GUARD STREQUAL \"\")
    message(STATUS \"guard: none\")
else()
    message(STATUS \"guard: set\")
endif()
")
set(_special_names "")
# (no backslash: CMake turns a backslash in a path into a slash, so a build tree path never has one)
foreach(_char IN ITEMS "plain" "semicolon" "newline" "quote" "dollar" "backquote" "hash")
    if(_char STREQUAL "plain")
        set(_name "plain-dir")
    elseif(_char STREQUAL "semicolon")
        string(ASCII 59 _semicolon)
        set(_name "a${_semicolon}b")
    elseif(_char STREQUAL "newline")
        set(_name "a\nb")
    elseif(_char STREQUAL "quote")
        set(_name "a\"b")
    elseif(_char STREQUAL "dollar")
        set(_name "a\$b")
    elseif(_char STREQUAL "backquote")
        set(_name "a`b")
    else()
        set(_name "a#b")
    endif()
    set(_dir "${WORK}/special/${_name}")
    make_owned_dir("${_dir}")
    if(NOT IS_DIRECTORY "${_dir}")
        message(FATAL_ERROR "cannot make the directory for the ${_char} case")
    endif()
    set(ENV{QORE_JNI_GUARD_TEST_DIR} "${_dir}")
    execute_process(COMMAND ${CMAKE_COMMAND} -P "${WORK}/setup.cmake" RESULT_VARIABLE _rc OUTPUT_VARIABLE _out
        ERROR_VARIABLE _out)
    unset(ENV{QORE_JNI_GUARD_TEST_DIR})
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "the setup of the guard for the ${_char} case failed (${_rc}):\n${_out}")
    endif()
    if(_char STREQUAL "plain")
        check_output("the setup of the guard for a plain path" "guard: set")
        check_output("the setup of the guard for a plain path"
            "Root build guard: a build step run as root in this build tree, which uid ${_owner} owns, fails")
    else()
        check_output("the setup of the guard for a path with a ${_char}" "guard: none")
        check_output("the setup of the guard for a path with a ${_char}" "Root build guard: not set, as the path")
    endif()
endforeach()

# 2c. the guard comes before the launchers set before it, which it keeps: of the compiles and links (lists) and of the
# custom rules (command-line text)
set(_kept_dir "${WORK}/kept-launchers")
make_owned_dir("${_kept_dir}")
file(WRITE "${WORK}/setup-kept.cmake" "set(CMAKE_GENERATOR \"Unix Makefiles\")
set(CMAKE_C_COMPILER_LAUNCHER previous-c-launcher --c-option)
set(CMAKE_CXX_COMPILER_LAUNCHER previous-cxx-launcher)
set(CMAKE_CXX_LINKER_LAUNCHER previous-link-launcher)
set_property(GLOBAL PROPERTY RULE_LAUNCH_CUSTOM \"previous-custom-launcher --custom-option\")
include(\"${HELPER}\")
qore_jni_setup_root_build_guard(\"${_kept_dir}\" \"${GUARD}\")
set(_guard /bin/sh \"${GUARD}\" \"${_kept_dir}\")
if(NOT QORE_JNI_ROOT_BUILD_GUARD STREQUAL \"\${_guard}\")
    message(FATAL_ERROR \"the guard is '\${QORE_JNI_ROOT_BUILD_GUARD}'\")
endif()
if(NOT CMAKE_C_COMPILER_LAUNCHER STREQUAL \"\${_guard};previous-c-launcher;--c-option\")
    message(FATAL_ERROR \"the C compiler launcher is '\${CMAKE_C_COMPILER_LAUNCHER}'\")
endif()
if(NOT CMAKE_CXX_COMPILER_LAUNCHER STREQUAL \"\${_guard};previous-cxx-launcher\")
    message(FATAL_ERROR \"the C++ compiler launcher is '\${CMAKE_CXX_COMPILER_LAUNCHER}'\")
endif()
if(NOT CMAKE_VERSION VERSION_LESS 3.21)
    if(NOT CMAKE_CXX_LINKER_LAUNCHER STREQUAL \"\${_guard};previous-link-launcher\")
        message(FATAL_ERROR \"the C++ linker launcher is '\${CMAKE_CXX_LINKER_LAUNCHER}'\")
    endif()
    if(NOT CMAKE_C_LINKER_LAUNCHER STREQUAL \"\${_guard}\")
        message(FATAL_ERROR \"the C linker launcher is '\${CMAKE_C_LINKER_LAUNCHER}'\")
    endif()
endif()
get_property(_custom GLOBAL PROPERTY RULE_LAUNCH_CUSTOM)
set(_expected \"\\\"/bin/sh\\\" \\\"${GUARD}\\\" \\\"${_kept_dir}\\\" previous-custom-launcher --custom-option\")
if(NOT _custom STREQUAL _expected)
    message(FATAL_ERROR \"the launcher of the custom rules is '\${_custom}', not '\${_expected}'\")
endif()
message(STATUS \"launchers kept\")
")
execute_process(COMMAND ${CMAKE_COMMAND} -P "${WORK}/setup-kept.cmake" RESULT_VARIABLE _rc OUTPUT_VARIABLE _out
    ERROR_VARIABLE _out)
if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "the guard with launchers set before failed (${_rc}):\n${_out}")
endif()
check_output("the guard with launchers set before" "launchers kept")

# 3. small projects
set(_project "${WORK}/project")
file(MAKE_DIRECTORY "${_project}")
file(WRITE "${_project}/CMakeLists.txt" "cmake_minimum_required(VERSION 3.10)
project(root_build_guard_test CXX)
include(\"${HELPER}\")
qore_jni_setup_root_build_guard(\"\${CMAKE_BINARY_DIR}\" \"${GUARD}\")
add_library(guarded SHARED lib.cpp)
add_custom_command(OUTPUT \${CMAKE_BINARY_DIR}/generated.txt
    COMMAND \${CMAKE_COMMAND} -E copy \${CMAKE_SOURCE_DIR}/input.txt \${CMAKE_BINARY_DIR}/generated.txt
    DEPENDS \${CMAKE_SOURCE_DIR}/input.txt
    VERBATIM)
add_custom_target(generated ALL DEPENDS \${CMAKE_BINARY_DIR}/generated.txt)
add_custom_target(every-build ALL COMMAND \${QORE_JNI_ROOT_BUILD_GUARD_EXEMPT} \${CMAKE_COMMAND} -E touch
    \${CMAKE_BINARY_DIR}/every-build-target-ran VERBATIM)
install(TARGETS guarded LIBRARY DESTINATION lib)
install(FILES \${CMAKE_BINARY_DIR}/generated.txt DESTINATION share)
")
file(WRITE "${_project}/lib.cpp" "int root_build_guard_test() { return 1; }\n")
file(WRITE "${_project}/input.txt" "first\n")

set(_generators "")
find_program(_make NAMES gmake make)
if(_make)
    list(APPEND _generators "Unix Makefiles")
endif()
find_program(_ninja NAMES ninja ninja-build)
if(_ninja)
    list(APPEND _generators "Ninja")
endif()
if(NOT _generators)
    message(FATAL_ERROR "neither make nor ninja was found")
endif()

# sets the modification time of the files to 2000-01-01 00:00 (local time) with "touch -t" (POSIX), so that the
# outputs of a build are older than their inputs without waiting
function(make_old)
    execute_process(COMMAND touch -t 200001010000.00 ${ARGN} RESULT_VARIABLE _rc)
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "touch -t 200001010000.00 ${ARGN} failed (${_rc})")
    endif()
endfunction()

# the content of a file of a build tree
function(check_content _file _expected _when)
    file(READ "${_file}" _content)
    if(NOT _content STREQUAL _expected)
        message(FATAL_ERROR "${_when}: ${_file} has '${_content}', not '${_expected}'")
    endif()
endfunction()

set(_n 0)
foreach(_generator IN LISTS _generators)
    math(EXPR _n "${_n} + 1")
    set(_b "${WORK}/build-${_n}")
    set(_dest "${WORK}/destdir-${_n}")
    make_owned_dir("${_b}")
    file(WRITE "${_project}/input.txt" "first\n")
    set(_what "${_generator}:")

    run_as(owner "${_what} configure" ${CMAKE_COMMAND} -G "${_generator}" -S "${_project}" -B "${_b}"
        -DCMAKE_INSTALL_PREFIX=/usr)
    check_output("${_what} configure"
        "Root build guard: a build step run as root in this build tree, which uid ${_owner} owns, fails")
    run_as(owner "${_what} build as the owner" ${CMAKE_COMMAND} --build "${_b}")
    check_content("${_b}/generated.txt" "first\n" "${_what} build as the owner")

    # an install as root of the up-to-date tree works, and runs the target that runs on every build
    run_as(root "${_what} install as root of an up-to-date tree" ${CMAKE_COMMAND} --build "${_b}" --target install
        ENV "DESTDIR=${_dest}")
    if(NOT EXISTS "${_b}/every-build-target-ran")
        message(FATAL_ERROR "${_what} the install as root of an up-to-date tree did not run the exempt target:\n"
            "${_out}")
    endif()
    check_no_output("${_what} install as root of an up-to-date tree" "ERROR: the build tree")
    file(GLOB _installed "${_dest}/usr/lib/*guarded*")
    if(NOT _installed OR NOT EXISTS "${_dest}/usr/share/generated.txt")
        message(FATAL_ERROR "${_what} the install as root of an up-to-date tree installed nothing:\n${_out}")
    endif()

    # a custom command out of date
    file(WRITE "${_project}/input.txt" "second\n")
    make_old("${_b}/generated.txt")
    run_as(root "${_what} install as root with a custom command out of date" ${CMAKE_COMMAND} --build "${_b}"
        --target install ENV "DESTDIR=${_dest}" EXPECT_FAILURE)
    check_output("${_what} install as root with a custom command out of date"
        "ERROR: the build tree ${_b} is owned by uid ${_owner}, but this build step runs as root")
    check_content("${_b}/generated.txt" "first\n" "${_what} install as root with a custom command out of date")
    run_as(owner "${_what} build as the owner after a change" ${CMAKE_COMMAND} --build "${_b}")
    check_content("${_b}/generated.txt" "second\n" "${_what} build as the owner after a change")

    # a compile out of date: the object and the library are older than the source
    file(GLOB_RECURSE _libs LIST_DIRECTORIES false "${_b}/*guarded*.so*")
    list(GET _libs 0 _lib)
    file(GLOB_RECURSE _objects LIST_DIRECTORIES false "${_b}/*lib.cpp.o")
    list(LENGTH _objects _count)
    if(NOT _count EQUAL 1)
        message(FATAL_ERROR "${_what} no single object of lib.cpp: '${_objects}'")
    endif()
    make_old("${_lib}" "${_objects}")
    file(TOUCH "${_project}/lib.cpp")
    file(TIMESTAMP "${_lib}" _lib_time "%s")
    run_as(root "${_what} install as root with a compile out of date" ${CMAKE_COMMAND} --build "${_b}"
        --target install ENV "DESTDIR=${_dest}" EXPECT_FAILURE)
    check_output("${_what} install as root with a compile out of date"
        "ERROR: the build tree ${_b} is owned by uid ${_owner}, but this build step runs as root")
    file(TIMESTAMP "${_lib}" _lib_time_after "%s")
    if(NOT _lib_time_after STREQUAL _lib_time)
        message(FATAL_ERROR "${_what} the install as root with a compile out of date linked the library")
    endif()
    run_as(owner "${_what} build as the owner after touching the source" ${CMAKE_COMMAND} --build "${_b}")

    # only the link out of date: the library is older than the object, which is up to date
    make_old("${_lib}")
    file(TIMESTAMP "${_lib}" _lib_time "%s")
    run_as(root "${_what} install as root with the link out of date" ${CMAKE_COMMAND} --build "${_b}"
        --target install ENV "DESTDIR=${_dest}" EXPECT_FAILURE)
    check_output("${_what} install as root with the link out of date"
        "ERROR: the build tree ${_b} is owned by uid ${_owner}, but this build step runs as root")
    file(TIMESTAMP "${_lib}" _lib_time_after "%s")
    if(NOT _lib_time_after STREQUAL _lib_time)
        message(FATAL_ERROR "${_what} the install as root with the link out of date linked the library")
    endif()
    run_as(owner "${_what} build as the owner after touching the object" ${CMAKE_COMMAND} --build "${_b}")
    # the install compares the times of the files in seconds, and the first install can be in the second of the
    # change: the file installed then is removed, so that it is installed again
    file(REMOVE "${_dest}/usr/share/generated.txt")
    run_as(root "${_what} install as root of the tree built again" ${CMAKE_COMMAND} --build "${_b}"
        --target install ENV "DESTDIR=${_dest}")
    check_content("${_dest}/usr/share/generated.txt" "second\n" "${_what} install as root of the tree built again")
endforeach()

# the trees given to another uid would make the build check of the build tree that runs the test fail
if(_uid EQUAL 0)
    file(REMOVE_RECURSE "${WORK}")
endif()

message(STATUS "the root build guard works as documented (generators: ${_generators})")
