# Writes the files of a directory of classes, sorted, one per line, as the @argfile of "jar" (qore#9532): run in that
# directory, "jar cf <jar> @<list>" then adds them in a deterministic order, which "jar cf <jar> -C <dir> ." does not
# (it takes the order of the directory listing).  Directories are not listed, so the jar has no directory entries
# (as with the explicit list of classes that the build used before), and each file is added once.
#
# Run with: cmake -DDIR=<class dir> -DOUT=<list file> -P QoreJniJarFileList.cmake
#
# The names are relative to DIR and sorted by their bytes (list(SORT), as "LC_ALL=C sort"); a name with a whitespace
# character, a quote or a backslash, which the argfile would split or change, is an error.  The list is written to a
# temporary file first and renamed over OUT.
#
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

foreach(_required IN ITEMS DIR OUT)
    if(NOT DEFINED ${_required} OR "${${_required}}" STREQUAL "")
        message(FATAL_ERROR "${_required} is required")
    endif()
endforeach()
if(NOT IS_DIRECTORY "${DIR}")
    message(FATAL_ERROR "${DIR} is not a directory")
endif()

file(GLOB_RECURSE _files LIST_DIRECTORIES false RELATIVE "${DIR}" "${DIR}/*")
if(NOT _files)
    message(FATAL_ERROR "${DIR} has no files")
endif()
list(SORT _files)
set(_content "")
foreach(_file IN LISTS _files)
    if(_file MATCHES "[ \t\r\n\"'\\\\]")
        message(FATAL_ERROR "the name '${_file}' in ${DIR} cannot be given in an argfile of jar")
    endif()
    string(APPEND _content "${_file}\n")
endforeach()
file(WRITE "${OUT}.tmp" "${_content}")
file(RENAME "${OUT}.tmp" "${OUT}")
