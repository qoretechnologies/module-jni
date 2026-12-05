# Selects the QoreConfig.cmake of a Qore build tree when QORE_GIT_ROOT is set in the environment and Qore_DIR is not
# given: $QORE_GIT_ROOT/qore/build/cmake, for local debug builds against an uninstalled Qore.
#
# The choice is cached.  CMake reconfigures a tree by itself when one of its inputs changes, for example when a jar
# copied into the source qlib changes a CONFIGURE_DEPENDS glob, and that reconfigure can run with another environment:
# "sudo make install" resets it, so QORE_GIT_ROOT is not set there.  A Qore_DIR that was only a normal variable would
# then fall back to the installed Qore, which changes the rules of the targets that run that Qore's scripts, and the
# Makefile generator deletes the outputs of a rule that changed as stale: the jars were deleted before they were
# installed (qore#8631).
#
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

if(NOT Qore_DIR AND DEFINED ENV{QORE_GIT_ROOT})
    set(_qore_build_cmake "$ENV{QORE_GIT_ROOT}/qore/build/cmake")
    if(EXISTS "${_qore_build_cmake}/QoreConfig.cmake")
        set(Qore_DIR "${_qore_build_cmake}" CACHE PATH "The directory of the QoreConfig.cmake of the Qore used")
    endif()
    unset(_qore_build_cmake)
endif()
