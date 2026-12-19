# Checks the handling of stale generated provider jars in the source tree qlib/ (cmake/QoreJniStaleSourceJars.cmake,
# qore#9532):
# - with the quarantine OFF, the configure fails on a stale jar, names the option, and leaves the jar in place
# - with the quarantine ON (the default), a jar with exactly the name of a jar that the build generates in the jar/
#   directory of its module, that git reports as untracked and ignored, is moved (not copied, never deleted) into
#   <build>/stale-source-jars/<module>/, logged, and the configure succeeds
# - a tracked jar, an untracked jar that is not ignored, a similar but unknown name, a known name in another module,
#   a jar in a source tree that is not a git checkout, or that is not the top of its git work tree, and a jar when git
#   is not available are left in place, and the configure fails on them
# - a jar moved again does not replace the one moved before
# - the list of generated jars has the 19 jars that the build generates
# - with CMake older than 3.21, which cannot move them, each jar is left in place with that reason, and the configure
#   fails on them
#
# Run with: cmake -DHELPER=<cmake/QoreJniStaleSourceJars.cmake> -DWORK=<scratch dir> [-DCASE=<n>]
#     -P test-stale-source-jars.cmake
# CASE runs only the numbered case (1-12) below, the default all of them.
#
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

foreach(_required IN ITEMS HELPER WORK)
    if(NOT DEFINED ${_required})
        message(FATAL_ERROR "${_required} is required")
    endif()
endforeach()

# the quarantine needs CMake 3.21 or later (file(RENAME ... RESULT)): with an older one, only case 12 runs (with the
# version of this CMake), and the test says that it skipped the others with QORE_JNI_TEST_SKIPPED, which the
# SKIP_REGULAR_EXPRESSION of the ctest matches
set(_old_cmake FALSE)
if(CMAKE_VERSION VERSION_LESS 3.21)
    set(_old_cmake TRUE)
    set(CASE 12)
endif()

find_program(_git NAMES git)
if(NOT _git)
    message(FATAL_ERROR "the test needs git")
endif()

file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}")

# git uses only the configuration of the test repositories, never one of the user or the system, nor a repository
# that the environment names
foreach(_var IN ITEMS GIT_DIR GIT_WORK_TREE GIT_INDEX_FILE GIT_OBJECT_DIRECTORY GIT_CEILING_DIRECTORIES
        GIT_ALTERNATE_OBJECT_DIRECTORIES GIT_COMMON_DIR)
    unset(ENV{${_var}})
endforeach()
file(WRITE "${WORK}/gitconfig" "")
set(ENV{GIT_CONFIG_GLOBAL} "${WORK}/gitconfig")
set(ENV{GIT_CONFIG_NOSYSTEM} 1)

include("${HELPER}")
list(LENGTH QORE_JNI_GENERATED_PROVIDER_JARS _count)
if(NOT _count EQUAL 19)
    message(FATAL_ERROR "QORE_JNI_GENERATED_PROVIDER_JARS has ${_count} jars, not 19")
endif()

# the configure step of the module, in a CMake of its own: qore_jni_handle_stale_source_jars() as CMakeLists.txt
# calls it
file(WRITE "${WORK}/driver.cmake"
    "include(\"${HELPER}\")\n"
    "qore_jni_handle_stale_source_jars(\"\${SRC}\" \"\${BLD}\" \${QUARANTINE})\n"
    "message(STATUS \"configure passed\")\n")

# runs a command, which must succeed (or fail with EXPECT_FAILURE); its output (standard output, then standard error)
# is in _out of the caller, and its standard output alone in _stdout: an exact check uses _stdout, since a process may
# write to standard error what the test does not expect (a preloaded libjsig warns there in the JDK 21 image)
function(run_step _what)
    cmake_parse_arguments(_step "EXPECT_FAILURE" "CWD" "" ${ARGN})
    if(NOT _step_CWD)
        set(_step_CWD "${WORK}")
    endif()
    execute_process(COMMAND ${_step_UNPARSED_ARGUMENTS} WORKING_DIRECTORY "${_step_CWD}"
        RESULT_VARIABLE _rc OUTPUT_VARIABLE _stdout ERROR_VARIABLE _stderr)
    set(_output "${_stdout}${_stderr}")
    if(_step_EXPECT_FAILURE)
        if(_rc EQUAL 0)
            message(FATAL_ERROR "${_what} succeeded, but should have failed:\n${_output}")
        endif()
    elseif(NOT _rc EQUAL 0)
        message(FATAL_ERROR "${_what} failed (${_rc}):\n${_output}")
    endif()
    set(_out "${_output}" PARENT_SCOPE)
    set(_stdout "${_stdout}" PARENT_SCOPE)
endfunction()

# runs git in _repo; its output is in _out of the caller, and its standard output alone in _stdout
function(git _repo)
    run_step("git ${ARGN}" "${_git}" -C "${_repo}" ${ARGN})
    set(_out "${_out}" PARENT_SCOPE)
    set(_stdout "${_stdout}" PARENT_SCOPE)
endfunction()

# makes a git repository in WORK/_name like the module's: qlib/<module>/jar/ with a tracked dependency jar, and the
# .gitignore of the module for generated jars (unless NO_IGNORE)
function(make_repo _name)
    cmake_parse_arguments(_repo "NO_IGNORE" "" "" ${ARGN})
    set(_dir "${WORK}/${_name}")
    file(MAKE_DIRECTORY "${_dir}/qlib/ExcelDataProvider/jar" "${_dir}/qlib/WordDataProvider/jar")
    file(WRITE "${_dir}/qlib/ExcelDataProvider/jar/poi-5.5.0.jar" "dependency\n")
    if(_repo_NO_IGNORE)
        file(WRITE "${_dir}/.gitignore" "build/\n")
    else()
        file(WRITE "${_dir}/.gitignore" "build/\nqlib/*/jar/qore-dataprovider-*.jar\n")
    endif()
    git("${_dir}" init -q)
    git("${_dir}" add -A)
    git("${_dir}" -c user.name=test -c user.email=test@example.invalid -c commit.gpgsign=false
        commit -q -m init)
endfunction()

# writes a stale jar (a file whose content names it) at qlib/_rel of the source tree _src
function(stale_jar _src _rel)
    get_filename_component(_dir "${_src}/qlib/${_rel}" DIRECTORY)
    file(MAKE_DIRECTORY "${_dir}")
    file(WRITE "${_src}/qlib/${_rel}" "stale ${_rel}\n")
endfunction()

# configures the source tree _src with the build tree _bld and the quarantine ON or OFF (_quarantine); the further
# arguments are EXPECT_FAILURE and -D options for the driver
function(configure _what _src _bld _quarantine)
    cmake_parse_arguments(_cfg "EXPECT_FAILURE" "" "" ${ARGN})
    set(_expect "")
    if(_cfg_EXPECT_FAILURE)
        set(_expect EXPECT_FAILURE)
    endif()
    run_step("${_what}" ${_expect} ${CMAKE_COMMAND} "-DSRC=${_src}" "-DBLD=${_bld}" "-DQUARANTINE=${_quarantine}"
        ${_cfg_UNPARSED_ARGUMENTS} -P "${WORK}/driver.cmake")
    set(_out "${_out}" PARENT_SCOPE)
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
    string(REGEX REPLACE "[ \t\r\n]+" " " _flat "${_out}")
    string(FIND "${_flat}" "${_unexpected}" _pos)
    if(NOT _pos EQUAL -1)
        message(FATAL_ERROR "${_when}: the output has '${_unexpected}':\n${_out}")
    endif()
endfunction()

# the stale jar qlib/_rel is still in the source tree _src, unchanged, and the build tree _bld has no copy of it
function(check_left _when _src _bld _rel)
    if(NOT EXISTS "${_src}/qlib/${_rel}")
        message(FATAL_ERROR "${_when}: qlib/${_rel} was moved or deleted")
    endif()
    file(READ "${_src}/qlib/${_rel}" _content)
    if(NOT _content STREQUAL "stale ${_rel}\n")
        message(FATAL_ERROR "${_when}: qlib/${_rel} was changed: '${_content}'")
    endif()
    string(REGEX REPLACE "/jar/" "/" _dst "${_rel}")
    file(GLOB _copies "${_bld}/stale-source-jars/${_dst}*")
    if(_copies)
        message(FATAL_ERROR "${_when}: qlib/${_rel} was copied into the build tree: ${_copies}")
    endif()
endfunction()

# the stale jar qlib/<_module>/jar/<_name> was moved from the source tree _src to _dst (relative to the build tree
# _bld), with its content
function(check_moved _when _src _bld _module _name _dst)
    if(EXISTS "${_src}/qlib/${_module}/jar/${_name}")
        message(FATAL_ERROR "${_when}: qlib/${_module}/jar/${_name} is still in the source tree")
    endif()
    if(NOT EXISTS "${_bld}/${_dst}")
        message(FATAL_ERROR "${_when}: ${_bld}/${_dst} does not exist")
    endif()
    file(READ "${_bld}/${_dst}" _content)
    if(NOT _content STREQUAL "stale ${_module}/jar/${_name}\n")
        message(FATAL_ERROR "${_when}: ${_bld}/${_dst} has '${_content}'")
    endif()
    check_output("${_when}" "Moved stale generated provider jar qlib/${_module}/jar/${_name} (untracked and ignored "
        "by git) to ${_bld}/${_dst}")
endfunction()

foreach(_case RANGE 1 12)
    if(NOT DEFINED CASE OR CASE STREQUAL "" OR CASE EQUAL _case)
        set(_run_${_case} TRUE)
    else()
        set(_run_${_case} FALSE)
    endif()
endforeach()

set(_excel ExcelDataProvider/jar/qore-dataprovider-excel.jar)
set(_word WordDataProvider/jar/qore-dataprovider-word.jar)

# 1. no stale jar: the configure passes with the quarantine ON and OFF, and makes no stale-source-jars directory
if(_run_1)
    make_repo(clean)
    configure("configure of a clean tree with the quarantine ON" "${WORK}/clean" "${WORK}/clean-build" ON)
    check_output("configure of a clean tree with the quarantine ON" "configure passed")
    configure("configure of a clean tree with the quarantine OFF" "${WORK}/clean" "${WORK}/clean-build" OFF)
    if(EXISTS "${WORK}/clean-build/stale-source-jars")
        message(FATAL_ERROR "a configure without stale jars made ${WORK}/clean-build/stale-source-jars")
    endif()
endif()

# 2. quarantine OFF: the guard fails on an untracked, ignored stale jar, names it and the option, and moves nothing
if(_run_2)
    make_repo(off)
    stale_jar("${WORK}/off" "${_excel}")
    configure("configure with the quarantine OFF" "${WORK}/off" "${WORK}/off-build" OFF EXPECT_FAILURE)
    check_output("configure with the quarantine OFF" "Stale generated provider JAR(s) found in source tree qlib/:")
    check_output("configure with the quarantine OFF" "${WORK}/off/qlib/${_excel}")
    check_output("configure with the quarantine OFF" "QORE_JNI_QUARANTINE_STALE_SOURCE_JARS is OFF")
    check_output("configure with the quarantine OFF" "with -DQORE_JNI_QUARANTINE_STALE_SOURCE_JARS=ON (the default), "
        "cmake moves the generated jars that git reports as untracked and ignored into ${WORK}/off-build/"
        "stale-source-jars/<module>/")
    check_no_output("configure with the quarantine OFF" "Moved stale generated provider jar")
    check_left("configure with the quarantine OFF" "${WORK}/off" "${WORK}/off-build" "${_excel}")
endif()

# 3. quarantine ON: untracked, ignored jars with known names are moved into the build tree and logged, the configure
# passes, and git still has the tracked dependency jar
if(_run_3)
    make_repo(on)
    stale_jar("${WORK}/on" "${_excel}")
    stale_jar("${WORK}/on" "${_word}")
    configure("configure with the quarantine ON" "${WORK}/on" "${WORK}/on-build" ON)
    check_output("configure with the quarantine ON" "configure passed")
    check_moved("configure with the quarantine ON" "${WORK}/on" "${WORK}/on-build" ExcelDataProvider
        qore-dataprovider-excel.jar stale-source-jars/ExcelDataProvider/qore-dataprovider-excel.jar)
    check_moved("configure with the quarantine ON" "${WORK}/on" "${WORK}/on-build" WordDataProvider
        qore-dataprovider-word.jar stale-source-jars/WordDataProvider/qore-dataprovider-word.jar)
    if(NOT EXISTS "${WORK}/on/qlib/ExcelDataProvider/jar/poi-5.5.0.jar")
        message(FATAL_ERROR "the quarantine moved the tracked dependency jar")
    endif()
    git("${WORK}/on" status --porcelain --ignored --untracked-files=all)
    if(NOT _stdout STREQUAL "")
        message(FATAL_ERROR "the source tree is not clean after the quarantine:\n${_out}")
    endif()
endif()

# 4. a tracked jar with a known name (force-added past .gitignore) is left in place, and the configure fails on it
if(_run_4)
    make_repo(tracked)
    stale_jar("${WORK}/tracked" "${_excel}")
    git("${WORK}/tracked" add -f "qlib/${_excel}")
    git("${WORK}/tracked" -c user.name=test -c user.email=test@example.invalid -c commit.gpgsign=false
        commit -q -m tracked)
    configure("configure with a tracked jar" "${WORK}/tracked" "${WORK}/tracked-build" ON EXPECT_FAILURE)
    check_output("configure with a tracked jar" "Stale generated provider jar qlib/${_excel} left in place: "
        "tracked by git")
    check_output("configure with a tracked jar" "QORE_JNI_QUARANTINE_STALE_SOURCE_JARS is ON, but these files were "
        "not moved (the reason of each is above): only a file with the name of a jar that the build generates in "
        "that module, that git reports as untracked and ignored in a git checkout, is moved into "
        "${WORK}/tracked-build/stale-source-jars/<module>/")
    check_left("configure with a tracked jar" "${WORK}/tracked" "${WORK}/tracked-build" "${_excel}")
    # also when it is changed in the work tree
    file(APPEND "${WORK}/tracked/qlib/${_excel}" "changed\n")
    configure("configure with a changed tracked jar" "${WORK}/tracked" "${WORK}/tracked-build" ON EXPECT_FAILURE)
    check_output("configure with a changed tracked jar" "qlib/${_excel} left in place: tracked by git")
    if(NOT EXISTS "${WORK}/tracked/qlib/${_excel}")
        message(FATAL_ERROR "the quarantine moved a changed tracked jar")
    endif()
endif()

# 5. similar but unknown names, and a known name in the jar/ directory of another module, are left in place; a known
# one next to them is moved, and the configure fails on the others only
if(_run_5)
    make_repo(similar)
    set(_similar
        ExcelDataProvider/jar/qore-dataprovider-excel2.jar
        ExcelDataProvider/jar/qore-dataprovider-excel-old.jar
        ExcelDataProvider/jar/qore-dataprovider-.jar
        WordDataProvider/jar/qore-dataprovider-excel.jar
        NewDataProvider/jar/qore-dataprovider-new.jar)
    foreach(_rel IN LISTS _similar)
        stale_jar("${WORK}/similar" "${_rel}")
    endforeach()
    stale_jar("${WORK}/similar" "${_excel}")
    configure("configure with similar names" "${WORK}/similar" "${WORK}/similar-build" ON EXPECT_FAILURE)
    foreach(_rel IN LISTS _similar)
        check_output("configure with similar names" "Stale generated provider jar qlib/${_rel} left in place: "
            "not a jar that the build generates in this module")
        check_output("configure with similar names" "${WORK}/similar/qlib/${_rel}")
        check_left("configure with similar names" "${WORK}/similar" "${WORK}/similar-build" "${_rel}")
    endforeach()
    check_moved("configure with similar names" "${WORK}/similar" "${WORK}/similar-build" ExcelDataProvider
        qore-dataprovider-excel.jar stale-source-jars/ExcelDataProvider/qore-dataprovider-excel.jar)
    # the jar moved is not in the list of the error (the flattened output has a space for its line break)
    check_no_output("configure with similar names" "${WORK}/similar/qlib/${_excel} ")
endif()

# 6. an untracked jar that git does not ignore is left in place
if(_run_6)
    make_repo(noignore NO_IGNORE)
    stale_jar("${WORK}/noignore" "${_excel}")
    configure("configure with a jar that is not ignored" "${WORK}/noignore" "${WORK}/noignore-build" ON
        EXPECT_FAILURE)
    check_output("configure with a jar that is not ignored" "qlib/${_excel} left in place: untracked, but not "
        "ignored by git")
    check_left("configure with a jar that is not ignored" "${WORK}/noignore" "${WORK}/noignore-build" "${_excel}")
endif()

# 7. a source tree that is not a git checkout: nothing is moved
if(_run_7)
    file(MAKE_DIRECTORY "${WORK}/nogit")
    stale_jar("${WORK}/nogit" "${_excel}")
    # a .git file in WORK would make WORK a work tree; GIT_CEILING_DIRECTORIES keeps git from finding a repository
    # above WORK, such as the checkout the test runs in
    set(ENV{GIT_CEILING_DIRECTORIES} "${WORK}")
    configure("configure of a tree that is not a git checkout" "${WORK}/nogit" "${WORK}/nogit-build" ON
        EXPECT_FAILURE)
    unset(ENV{GIT_CEILING_DIRECTORIES})
    check_output("configure of a tree that is not a git checkout" "qlib/${_excel} left in place: the source tree is "
        "not a git checkout")
    check_left("configure of a tree that is not a git checkout" "${WORK}/nogit" "${WORK}/nogit-build" "${_excel}")
endif()

# 8. a source tree in a subdirectory of a git work tree: nothing is moved
if(_run_8)
    make_repo(outer)
    file(MAKE_DIRECTORY "${WORK}/outer/module")
    file(WRITE "${WORK}/outer/.gitignore" "build/\nqlib/*/jar/qore-dataprovider-*.jar\n*.jar\n")
    stale_jar("${WORK}/outer/module" "${_excel}")
    configure("configure of a subdirectory of a work tree" "${WORK}/outer/module" "${WORK}/outer-build" ON
        EXPECT_FAILURE)
    check_output("configure of a subdirectory of a work tree" "qlib/${_excel} left in place: the source tree is not "
        "the top of its git work tree")
    check_left("configure of a subdirectory of a work tree" "${WORK}/outer/module" "${WORK}/outer-build" "${_excel}")
endif()

# 9. git is not available: nothing is moved
if(_run_9)
    make_repo(nogitexe)
    stale_jar("${WORK}/nogitexe" "${_excel}")
    configure("configure without git" "${WORK}/nogitexe" "${WORK}/nogitexe-build" ON EXPECT_FAILURE
        "-DQORE_JNI_GIT_EXECUTABLE=${WORK}/no-such-git")
    check_output("configure without git" "qlib/${_excel} left in place: git is not available")
    check_left("configure without git" "${WORK}/nogitexe" "${WORK}/nogitexe-build" "${_excel}")
endif()

# 10. a jar moved again does not replace the one moved before
if(_run_10)
    make_repo(again)
    stale_jar("${WORK}/again" "${_excel}")
    configure("first configure" "${WORK}/again" "${WORK}/again-build" ON)
    check_moved("first configure" "${WORK}/again" "${WORK}/again-build" ExcelDataProvider qore-dataprovider-excel.jar
        stale-source-jars/ExcelDataProvider/qore-dataprovider-excel.jar)
    stale_jar("${WORK}/again" "${_excel}")
    configure("second configure" "${WORK}/again" "${WORK}/again-build" ON)
    check_moved("second configure" "${WORK}/again" "${WORK}/again-build" ExcelDataProvider qore-dataprovider-excel.jar
        stale-source-jars/ExcelDataProvider/qore-dataprovider-excel.jar.1)
    file(READ "${WORK}/again-build/stale-source-jars/ExcelDataProvider/qore-dataprovider-excel.jar" _first)
    if(NOT _first STREQUAL "stale ${_excel}\n")
        message(FATAL_ERROR "the second move replaced the jar moved first: '${_first}'")
    endif()
endif()

# 11. a directory and a symbolic link with a known name are left in place
if(_run_11)
    make_repo(notfile)
    file(MAKE_DIRECTORY "${WORK}/notfile/qlib/${_excel}")
    file(WRITE "${WORK}/target.jar" "target\n")
    file(CREATE_LINK "${WORK}/target.jar" "${WORK}/notfile/qlib/${_word}" SYMBOLIC)
    configure("configure with a directory and a link" "${WORK}/notfile" "${WORK}/notfile-build" ON EXPECT_FAILURE)
    check_output("configure with a directory and a link" "qlib/${_excel} left in place: not a regular file")
    check_output("configure with a directory and a link" "qlib/${_word} left in place: not a regular file")
    if(NOT IS_DIRECTORY "${WORK}/notfile/qlib/${_excel}" OR NOT IS_SYMLINK "${WORK}/notfile/qlib/${_word}")
        message(FATAL_ERROR "the quarantine moved a directory or a link")
    endif()
endif()

# 12. CMake older than 3.21 (this one, or 3.20 for the helper): each jar is left in place with that reason, which the
# error refers to
if(_run_12)
    if(_old_cmake)
        set(_version "${CMAKE_VERSION}")
        set(_version_arg "")
    else()
        set(_version 3.20)
        set(_version_arg -DQORE_JNI_STALE_JARS_CMAKE_VERSION=3.20)
    endif()
    make_repo(oldcmake)
    stale_jar("${WORK}/oldcmake" "${_excel}")
    stale_jar("${WORK}/oldcmake" "${_word}")
    configure("configure with CMake ${_version}" "${WORK}/oldcmake" "${WORK}/oldcmake-build" ON EXPECT_FAILURE
        ${_version_arg})
    foreach(_rel IN ITEMS "${_excel}" "${_word}")
        check_output("configure with CMake ${_version}" "Stale generated provider jar qlib/${_rel} left in place: "
            "CMake ${_version} is older than 3.21, which the move needs")
        check_left("configure with CMake ${_version}" "${WORK}/oldcmake" "${WORK}/oldcmake-build" "${_rel}")
    endforeach()
    check_output("configure with CMake ${_version}" "QORE_JNI_QUARANTINE_STALE_SOURCE_JARS is ON, but these files "
        "were not moved (the reason of each is above)")
endif()

if(_old_cmake)
    message(STATUS "QORE_JNI_TEST_SKIPPED: cases 1-11 need CMake 3.21 or later (file(RENAME ... RESULT)); this is "
        "${CMAKE_VERSION}, and only case 12 ran")
    return()
endif()

message(STATUS "stale generated provider jars in the source tree are handled as documented")
