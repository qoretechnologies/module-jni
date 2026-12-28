# Generated provider jars in the source tree qlib/<module>/jar/ (qore#8631, qore#9532).
#
# Builds before qore#8631 copied the provider jars that the build generates into the source tree, as
# qlib/<module>/jar/qore-dataprovider-<name>.jar.  Qore's install rules for user modules glob, copy and install every
# jar in the source jar/ directory of a module, so such a stale jar would be installed and shadow the one the build
# makes: the configure refuses them.
#
# - QORE_JNI_GENERATED_PROVIDER_JARS: the jars that the build generates, as <module>/qore-dataprovider-<name>.jar;
#   qore_jni_install_provider_jar() records each one installed and qore_jni_check_provider_jar_list() fails when the
#   build generates another set
# - qore_jni_handle_stale_source_jars(<source dir> <build dir> <quarantine>): with <quarantine> true, moves (never
#   deletes) the stale jars that are safe to move into <build dir>/stale-source-jars/<module>/: only a file with
#   exactly the name of a jar that the build generates in the jar/ directory of its module, that git reports as
#   untracked and ignored, in a source tree that is the top of a git work tree.  Any other qore-dataprovider-*.jar in
#   a qlib/*/jar/ directory is left in place, and the configure fails on it.
#
# The option QORE_JNI_QUARANTINE_STALE_SOURCE_JARS (default ON) gives <quarantine>.  QORE_JNI_GIT_EXECUTABLE, when
# set, is the git used (the tests set it to a missing file).
#
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

set(QORE_JNI_GENERATED_PROVIDER_JARS
    AccessDataProvider/qore-dataprovider-access.jar
    AvroDataProvider/qore-dataprovider-avro.jar
    CamelDataProvider/qore-dataprovider-camel.jar
    EmailDataProvider/qore-dataprovider-email.jar
    ExcelDataProvider/qore-dataprovider-excel.jar
    FlywayDataProvider/qore-dataprovider-flyway.jar
    IcsDataProvider/qore-dataprovider-ics.jar
    JasperReportsDataProvider/qore-dataprovider-jasperreports.jar
    JdbcDataProvider/qore-dataprovider-jdbc.jar
    KafkaDataProvider/qore-dataprovider-kafka.jar
    OdpDataProvider/qore-dataprovider-odp.jar
    OdsDataProvider/qore-dataprovider-ods.jar
    OdtDataProvider/qore-dataprovider-odt.jar
    OpcUaAddressSpace/qore-dataprovider-opcua-address-space.jar
    OpcUaDataProvider/qore-dataprovider-opcua.jar
    PowerPointDataProvider/qore-dataprovider-powerpoint.jar
    TikaDataProvider/qore-dataprovider-tika.jar
    VcfDataProvider/qore-dataprovider-vcf.jar
    VisioDataProvider/qore-dataprovider-visio.jar
    WordDataProvider/qore-dataprovider-word.jar
)

# installs the generated provider jar _jar into <user module dir>/_module/jar and records it for
# qore_jni_check_provider_jar_list()
function(qore_jni_install_provider_jar _jar _module)
    install(FILES "${_jar}" DESTINATION "${QORE_USER_MODULES_DIR}/${_module}/jar")
    get_filename_component(_name "${_jar}" NAME)
    set_property(GLOBAL APPEND PROPERTY QORE_JNI_INSTALLED_PROVIDER_JARS "${_module}/${_name}")
endfunction()

# fails when the provider jars installed with qore_jni_install_provider_jar() are not QORE_JNI_GENERATED_PROVIDER_JARS,
# which then would not name every jar that a build before qore#8631 left in the source tree
function(qore_jni_check_provider_jar_list)
    get_property(_installed GLOBAL PROPERTY QORE_JNI_INSTALLED_PROVIDER_JARS)
    set(_expected ${QORE_JNI_GENERATED_PROVIDER_JARS})
    list(SORT _installed)
    list(SORT _expected)
    if(NOT _installed STREQUAL _expected)
        string(REPLACE ";" "\n  " _installed_list "${_installed}")
        string(REPLACE ";" "\n  " _expected_list "${_expected}")
        message(FATAL_ERROR "the generated provider jars installed:\n  ${_installed_list}\n"
            "are not QORE_JNI_GENERATED_PROVIDER_JARS in cmake/QoreJniStaleSourceJars.cmake:\n  ${_expected_list}")
    endif()
endfunction()

# sets _out_var to the reason why the stale jar _rel (qlib/<module>/jar/<name>, relative to _source_dir) is not moved,
# or to "" when it can be moved; _git is the git executable, _git_ok whether _source_dir is the top of its work tree,
# and _git_reason why not
function(_qore_jni_stale_jar_keep_reason _out_var _source_dir _rel _git _git_ok _git_reason)
    if(NOT _rel MATCHES "^qlib/([^/]+)/jar/([^/]+)$")
        set(${_out_var} "not in a qlib/<module>/jar/ directory" PARENT_SCOPE)
        return()
    endif()
    list(FIND QORE_JNI_GENERATED_PROVIDER_JARS "${CMAKE_MATCH_1}/${CMAKE_MATCH_2}" _index)
    if(_index EQUAL -1)
        set(${_out_var} "not a jar that the build generates in this module" PARENT_SCOPE)
        return()
    endif()
    if(NOT _git_ok)
        set(${_out_var} "${_git_reason}" PARENT_SCOPE)
        return()
    endif()
    if(IS_SYMLINK "${_source_dir}/${_rel}" OR NOT EXISTS "${_source_dir}/${_rel}"
        OR IS_DIRECTORY "${_source_dir}/${_rel}")
        set(${_out_var} "not a regular file" PARENT_SCOPE)
        return()
    endif()
    execute_process(COMMAND "${_git}" -C "${_source_dir}" status --porcelain --ignored --untracked-files=all
            -- "${_rel}"
        RESULT_VARIABLE _rc OUTPUT_VARIABLE _status ERROR_VARIABLE _error OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT _rc EQUAL 0)
        string(STRIP "${_error}" _error)
        set(${_out_var} "git status failed (${_rc}): ${_error}" PARENT_SCOPE)
        return()
    endif()
    if(_status STREQUAL "!! ${_rel}")
        set(${_out_var} "" PARENT_SCOPE)
    elseif(_status MATCHES "^\\?\\? ")
        set(${_out_var} "untracked, but not ignored by git" PARENT_SCOPE)
    else()
        set(${_out_var} "tracked by git" PARENT_SCOPE)
    endif()
endfunction()

# moves the file _src to _dst, or to _dst.<n> when _dst exists, never replacing a file; sets _out_var to the
# destination, or to "" when the move failed (the message is in _out_var_error)
function(_qore_jni_move_file _out_var _src _dst)
    set(_target "${_dst}")
    set(_n 0)
    while(EXISTS "${_target}" OR IS_SYMLINK "${_target}")
        math(EXPR _n "${_n} + 1")
        set(_target "${_dst}.${_n}")
    endwhile()
    file(RENAME "${_src}" "${_target}" RESULT _rc)
    if(NOT _rc EQUAL 0)
        # another file system: copy, then remove the source only when the copy is complete
        file(COPY_FILE "${_src}" "${_target}" RESULT _rc)
        if(_rc EQUAL 0)
            file(SHA256 "${_src}" _src_sum)
            file(SHA256 "${_target}" _dst_sum)
            if(_src_sum STREQUAL _dst_sum)
                file(REMOVE "${_src}")
            else()
                set(_rc "the copy differs from the original")
            endif()
        endif()
    endif()
    if(NOT _rc EQUAL 0 OR EXISTS "${_src}")
        set(${_out_var} "" PARENT_SCOPE)
        set(${_out_var}_error "${_rc}" PARENT_SCOPE)
        return()
    endif()
    set(${_out_var} "${_target}" PARENT_SCOPE)
endfunction()

# moves the stale generated provider jars that are safe to move (see above) into _build_dir/stale-source-jars/<module>/
function(qore_jni_quarantine_stale_source_jars _source_dir _build_dir)
    file(GLOB _candidates "${_source_dir}/qlib/*/jar/qore-dataprovider-*.jar")
    if(NOT _candidates)
        return()
    endif()
    list(SORT _candidates)

    # the move needs file(RENAME ... RESULT) of CMake 3.21; QORE_JNI_STALE_JARS_CMAKE_VERSION, for the tests only,
    # stands for the version of CMake
    if(DEFINED QORE_JNI_STALE_JARS_CMAKE_VERSION)
        set(_cmake_version "${QORE_JNI_STALE_JARS_CMAKE_VERSION}")
    else()
        set(_cmake_version "${CMAKE_VERSION}")
    endif()
    if(_cmake_version VERSION_LESS 3.21)
        foreach(_jar IN LISTS _candidates)
            file(RELATIVE_PATH _rel "${_source_dir}" "${_jar}")
            message(STATUS "Stale generated provider jar ${_rel} left in place: CMake ${_cmake_version} is older "
                "than 3.21, which the move needs")
        endforeach()
        return()
    endif()

    # git must be found and the source directory must be the top of a git work tree, whose .gitignore says what
    # was generated
    set(_git_ok FALSE)
    set(_git_ok_reason "")
    if(DEFINED QORE_JNI_GIT_EXECUTABLE)
        set(_git "${QORE_JNI_GIT_EXECUTABLE}")
    else()
        find_package(Git QUIET)
        set(_git "${GIT_EXECUTABLE}")
    endif()
    if(NOT _git OR NOT EXISTS "${_git}")
        set(_git_ok_reason "git is not available")
    else()
        # git refuses a work tree that another user owns ("dubious ownership"): its configuration could run commands;
        # it is not overridden here
        execute_process(COMMAND ${CMAKE_COMMAND} -E env LC_ALL=C
                "${_git}" -C "${_source_dir}" rev-parse --show-toplevel
            RESULT_VARIABLE _rc OUTPUT_VARIABLE _top ERROR_VARIABLE _rev_error OUTPUT_STRIP_TRAILING_WHITESPACE)
        get_filename_component(_source_real "${_source_dir}" REALPATH)
        if(_rc EQUAL 0)
            get_filename_component(_top_real "${_top}" REALPATH)
        endif()
        if(NOT _rc EQUAL 0 AND _rev_error MATCHES "dubious ownership|unsafe repository")
            set(_git_ok_reason "git refuses the source tree, which another user owns (dubious ownership)")
        elseif(NOT _rc EQUAL 0)
            set(_git_ok_reason "the source tree is not a git checkout")
        elseif(NOT _top_real STREQUAL _source_real)
            set(_git_ok_reason "the source tree is not the top of its git work tree (${_top})")
        else()
            set(_git_ok TRUE)
        endif()
    endif()

    foreach(_jar IN LISTS _candidates)
        file(RELATIVE_PATH _rel "${_source_dir}" "${_jar}")
        _qore_jni_stale_jar_keep_reason(_reason "${_source_dir}" "${_rel}" "${_git}" ${_git_ok} "${_git_ok_reason}")
        if(NOT _reason STREQUAL "")
            message(STATUS "Stale generated provider jar ${_rel} left in place: ${_reason}")
            continue()
        endif()
        string(REGEX REPLACE "^qlib/([^/]+)/jar/([^/]+)$" "\\1" _module "${_rel}")
        string(REGEX REPLACE "^qlib/([^/]+)/jar/([^/]+)$" "\\2" _name "${_rel}")
        set(_dst_dir "${_build_dir}/stale-source-jars/${_module}")
        file(MAKE_DIRECTORY "${_dst_dir}")
        _qore_jni_move_file(_moved "${_jar}" "${_dst_dir}/${_name}")
        if(_moved STREQUAL "")
            message(STATUS "Stale generated provider jar ${_rel} left in place: the move failed: ${_moved_error}")
        else()
            message(STATUS "Moved stale generated provider jar ${_rel} (untracked and ignored by git) to ${_moved}")
        endif()
    endforeach()
endfunction()

# fails when the source tree has a generated provider jar in a qlib/*/jar/ directory; _quarantine says whether
# qore_jni_quarantine_stale_source_jars() ran, for the message
function(qore_jni_check_stale_source_jars _source_dir _build_dir _quarantine)
    file(GLOB _stale "${_source_dir}/qlib/*/jar/qore-dataprovider-*.jar")
    if(NOT _stale)
        return()
    endif()
    list(SORT _stale)
    string(REPLACE ";" "\n  " _stale_list "${_stale}")
    if(_quarantine)
        string(CONCAT _why "QORE_JNI_QUARANTINE_STALE_SOURCE_JARS is ON, but these files were not moved "
            "(the reason of each is above): only a file with the name of a jar that the build generates in that module, that git reports "
            "as untracked and ignored in a git checkout, is moved")
    else()
        string(CONCAT _why "QORE_JNI_QUARANTINE_STALE_SOURCE_JARS is OFF; "
            "with -DQORE_JNI_QUARANTINE_STALE_SOURCE_JARS=ON (the default), cmake moves the generated jars that git reports as untracked and ignored")
    endif()
    message(FATAL_ERROR
        "Stale generated provider JAR(s) found in source tree qlib/:\n  ${_stale_list}\n"
        "Generated JARs are staged in the build tree only (qore#8631); a jar here would be installed instead of the "
        "one that the build makes.  ${_why} into ${_build_dir}/stale-source-jars/<module>/ (qore#9532).\n"
        "Move or remove these files (e.g. rm -f qlib/*/jar/qore-dataprovider-*.jar after checking that git does not "
        "track them) and re-run cmake.")
endfunction()

# moves the stale jars that are safe to move when _quarantine is true, then fails on any stale jar left
function(qore_jni_handle_stale_source_jars _source_dir _build_dir _quarantine)
    if(_quarantine)
        qore_jni_quarantine_stale_source_jars("${_source_dir}" "${_build_dir}")
    endif()
    qore_jni_check_stale_source_jars("${_source_dir}" "${_build_dir}" "${_quarantine}")
endfunction()
