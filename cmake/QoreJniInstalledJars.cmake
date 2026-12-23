# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

option(QORE_JNI_PACKAGE_BUILD "Let the package manager own installed provider JARs" OFF)

# Keep the provider sources, their JARs and the record together under cmake --install --prefix.
# An explicitly configured destination outside the prefix is still an absolute destination.
if(NOT QORE_JNI_PACKAGE_BUILD AND IS_ABSOLUTE "${QORE_USER_MODULES_DIR}")
    file(RELATIVE_PATH _relative "${CMAKE_INSTALL_PREFIX}" "${QORE_USER_MODULES_DIR}")
    if(_relative AND NOT _relative MATCHES "^\\.\\.(/|$)" AND NOT IS_ABSOLUTE "${_relative}")
        set(QORE_USER_MODULES_DIR "${_relative}")
    endif()
endif()

# Check for redirected provider directories before install(FILES) can write through them.
# The list of providers is complete at the end of the configure, when the script is generated.
if(NOT QORE_JNI_PACKAGE_BUILD)
    install(CODE "set(_jni_preflight TRUE)")
    install(SCRIPT "${CMAKE_CURRENT_BINARY_DIR}/ReconcileProviderJars.cmake")
    install(CODE "unset(_jni_preflight)")
endif()

function(qore_jni_finalize_jar_install)
    if(QORE_JNI_PACKAGE_BUILD)
        return()
    endif()
    get_property(providers GLOBAL PROPERTY QORE_JAVA_PROVIDER_PROFILE_MODULES)
    list(APPEND providers SpreadsheetDataProvider)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/cmake/LegacyProviderJars.txt")
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/cmake/LegacyProviderJars.txt" legacy)
    configure_file(cmake/ReconcileProviderJars.cmake.in ReconcileProviderJars.cmake @ONLY)
    install(SCRIPT "${CMAKE_CURRENT_BINARY_DIR}/ReconcileProviderJars.cmake")
endfunction()
