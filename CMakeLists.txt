cmake_minimum_required(VERSION 3.10)

if(POLICY CMP0177)
    cmake_policy(SET CMP0177 NEW)
endif()

set(module_name "jni")

project(qore-jni-module)

set (VERSION_MAJOR 3)
set (VERSION_MINOR 0)
set (VERSION_PATCH 2)

set (BYTE_BUDDY_JAR ${CMAKE_SOURCE_DIR}/byte-buddy/byte-buddy-1.18.10.jar)

set(PROJECT_VERSION "${VERSION_MAJOR}.${VERSION_MINOR}.${VERSION_PATCH}")

# enable RPATH in macos bins (OS requires this in any case)
if (POLICY CMP0042)
    cmake_policy(SET CMP0042 NEW)
endif()

# a configure run as root in a build tree that another user owns would leave root-owned files there (qore#9532)
include(${CMAKE_SOURCE_DIR}/cmake/QoreJniBuildOwner.cmake)
qore_jni_current_uid(_qore_jni_configure_uid)
if(NOT _qore_jni_configure_uid STREQUAL "")
    qore_jni_check_configure_owner("${_qore_jni_configure_uid}" "${CMAKE_BINARY_DIR}")
endif()
# the install target installs the outputs of the last build without building, so that "sudo make install" cannot
# rebuild the tree as root (as the Qore CMake macros of recent Qore versions also set for a standalone module); an
# explicit -DCMAKE_SKIP_INSTALL_ALL_DEPENDENCY=OFF is kept (qore#9532)
if (NOT DEFINED CMAKE_SKIP_INSTALL_ALL_DEPENDENCY)
    set(CMAKE_SKIP_INSTALL_ALL_DEPENDENCY ON CACHE BOOL "Install built module files without rebuilding all")
endif()
# and a build step run as root in a build tree that another user owns, as "sudo make install" of a tree that is not up
# to date runs with CMAKE_SKIP_INSTALL_ALL_DEPENDENCY=OFF, fails before its command (qore#9532); set before any target
# is added
if (UNIX)
    qore_jni_setup_root_build_guard("${CMAKE_BINARY_DIR}" "${CMAKE_SOURCE_DIR}/cmake/qore-jni-root-build-guard.sh")
endif()

# a Qore build tree named by QORE_GIT_ROOT, if any (cached: see the helper)
include(${CMAKE_SOURCE_DIR}/cmake/QoreDirFromGitRoot.cmake)
# accessor-backed static class variables (QoreClass::addBuiltinStaticVarWithAccessors()) and union types are
# required to mirror mutable Java static fields
find_package(Qore 3.0 REQUIRED)
# names the Qore used in each configure: its path, and the commit if it is a build tree in a Git checkout
qore_jni_report_qore("${Qore_DIR}")
# Module path for the Qore scripts the build runs (qjava2jar, make-jar, make-inc) and ctests that load Qore modules
include(${CMAKE_SOURCE_DIR}/cmake/QoreBuildModulePath.cmake)
# Public Qore indexes used by the Java wrappers and provider documentation.
list(APPEND QORE_DOXYGEN_MODULES AsyncApi ConnectionProvider CsvUtil DataProvider FileLocationHandler
    HttpClientIo MailMessage Mapper Mime RestClient RestSchemaValidator SmtpClient SqlUtil
    Swagger TableMapper Util ValueMask reflection)
option(QORE_JNI_STRICT_DOCS "Fail JNI documentation builds on warnings" OFF)
# The bridge uses JNI's JVM API, not the native AWT drawing interface.
# Older CMake releases do not support FindJNI components.
if(CMAKE_VERSION VERSION_LESS 3.24)
    find_package(JNI REQUIRED)
else()
    find_package(JNI REQUIRED COMPONENTS JVM)
endif()
find_package(Java REQUIRED)
if (${Java_VERSION_MAJOR} LESS 21)
    message(FATAL_ERROR "This module requires Java 21+; the current Java version is ${Java_VERSION}.")
endif()
add_definitions(-DJAVA_VERSION_MAJOR=${Java_VERSION_MAJOR})
include(UseJava)
include(cmake/JavaProviderProfiles.cmake)

# Find Kotlin compiler for QoreKotlinCompiler support
set(KOTLIN_HOME "$ENV{KOTLIN_HOME}")
set(KOTLIN_COMPILER_JAR "")
set(_kotlin_candidates "")
if (KOTLIN_HOME)
    list(APPEND _kotlin_candidates "${KOTLIN_HOME}")
else()
    list(APPEND _kotlin_candidates "/opt/kotlin" "/opt/kotlinc" "/usr/share/qore/java/kotlin")
endif()
foreach (_kotlin_dir IN LISTS _kotlin_candidates)
    if (EXISTS "${_kotlin_dir}/lib/kotlin-compiler.jar")
        set(KOTLIN_HOME "${_kotlin_dir}")
        set(KOTLIN_COMPILER_JAR "${_kotlin_dir}/lib/kotlin-compiler.jar")
        break()
    endif()
endforeach()
if (KOTLIN_COMPILER_JAR)
    message(STATUS "Found Kotlin compiler: ${KOTLIN_COMPILER_JAR}")
    set(HAVE_KOTLIN_COMPILER TRUE)
else()
    message(STATUS "Kotlin compiler not found - QoreKotlinCompiler will not be built")
    set(HAVE_KOTLIN_COMPILER FALSE)
endif()

find_package(BZip2 REQUIRED)

# Check for C++17
include(CheckCXXCompilerFlag)
CHECK_CXX_COMPILER_FLAG("-std=c++17" COMPILER_SUPPORTS_CXX17)
if(COMPILER_SUPPORTS_CXX17)
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -std=c++17")
else()
    message(FATAL_ERROR "The compiler ${CMAKE_CXX_COMPILER} has no C++17 support. Please use a different C++ compiler.")
endif()

if(DEFINED QORE_HAVE_GENERIC_CLASSES)
    set(QORE_JNI_HAVE_GENERIC_CLASS_TYPES ${QORE_HAVE_GENERIC_CLASSES})
else()
    include(CheckCXXSourceCompiles)
    set(_save_CMAKE_REQUIRED_INCLUDES "${CMAKE_REQUIRED_INCLUDES}")
    set(_save_CMAKE_REQUIRED_LIBRARIES "${CMAKE_REQUIRED_LIBRARIES}")
    set(CMAKE_REQUIRED_INCLUDES ${QORE_INCLUDE_DIRS})
    set(CMAKE_REQUIRED_LIBRARIES ${QORE_LIBRARY})
    check_cxx_source_compiles("
#include <qore/Qore.h>

#ifndef QORE_HAVE_GENERIC_CLASSES
#error missing QORE_HAVE_GENERIC_CLASSES
#endif

int main() {
    const QoreTypeInfo* ti = nullptr;
    (void)qore_type_is_type_parameter(ti);
    (void)qore_type_get_type_parameter_owner_class(ti);
    (void)qore_type_get_type_parameter_index(ti);
    (void)qore_type_get_type_parameter_name(ti);

    const QoreClass* cls = nullptr;
    (void)cls->getTypeParameterCount();
    (void)cls->getTypeParameterName(0);

    const QoreParentClassIterator* parent = nullptr;
    (void)parent->getTypeInfo();
    return 0;
}
" QORE_JNI_HAVE_GENERIC_CLASS_TYPES)
    set(CMAKE_REQUIRED_INCLUDES "${_save_CMAKE_REQUIRED_INCLUDES}")
    set(CMAKE_REQUIRED_LIBRARIES "${_save_CMAKE_REQUIRED_LIBRARIES}")
endif()

if(QORE_JNI_HAVE_GENERIC_CLASS_TYPES)
    add_definitions(-DQORE_JNI_HAVE_GENERIC_CLASS_TYPES=1)
endif()
message(STATUS "Qore generic class type API support: ${QORE_JNI_HAVE_GENERIC_CLASS_TYPES}")

# Qore #6419 changed qore_type_get_type_arguments() within the unreleased module API 2.3 from returning a
# "const type_vec_t*" to copying the arguments to a caller's type_vec_t and returning bool; the module API version
# is the same for both forms and Qore defines no feature macro, so the form is detected by compiling a call
if(QORE_JNI_HAVE_GENERIC_CLASS_TYPES)
    include(CheckCXXSourceCompiles)
    set(_save_CMAKE_REQUIRED_INCLUDES "${CMAKE_REQUIRED_INCLUDES}")
    set(_save_CMAKE_REQUIRED_LIBRARIES "${CMAKE_REQUIRED_LIBRARIES}")
    set(CMAKE_REQUIRED_INCLUDES ${QORE_INCLUDE_DIRS})
    set(CMAKE_REQUIRED_LIBRARIES ${QORE_LIBRARY})
    # check again on every configure, so a build directory reconfigured against another Qore gets the right form
    unset(QORE_JNI_TYPE_ARGS_BY_REF CACHE)
    check_cxx_source_compiles("
#include <qore/Qore.h>

int main() {
    const QoreTypeInfo* ti = nullptr;
    type_vec_t args;
    bool rv = qore_type_get_type_arguments(ti, args);
    return rv ? 0 : 1;
}
" QORE_JNI_TYPE_ARGS_BY_REF)
    set(CMAKE_REQUIRED_INCLUDES "${_save_CMAKE_REQUIRED_INCLUDES}")
    set(CMAKE_REQUIRED_LIBRARIES "${_save_CMAKE_REQUIRED_LIBRARIES}")
    if(QORE_JNI_TYPE_ARGS_BY_REF)
        add_definitions(-DQORE_JNI_TYPE_ARGS_BY_REF=1)
    endif()
    message(STATUS "Qore type arguments copied to a caller's vector (#6419): ${QORE_JNI_TYPE_ARGS_BY_REF}")
endif()

if(DEFINED QORE_HAVE_COLUMNAR_RESULT_V2)
    set(QORE_JNI_HAVE_COLUMNAR_RESULT_V2 ${QORE_HAVE_COLUMNAR_RESULT_V2})
else()
    include(CheckCXXSourceCompiles)
    set(_save_CMAKE_REQUIRED_INCLUDES "${CMAKE_REQUIRED_INCLUDES}")
    set(_save_CMAKE_REQUIRED_LIBRARIES "${CMAKE_REQUIRED_LIBRARIES}")
    set(CMAKE_REQUIRED_INCLUDES ${QORE_INCLUDE_DIRS})
    set(CMAKE_REQUIRED_LIBRARIES ${QORE_LIBRARY})
    check_cxx_source_compiles("
#include <qore/Qore.h>
#include <qore/QoreColumnarResult.h>

#ifndef QORE_HAVE_COLUMNAR_RESULT_V2
#error missing QORE_HAVE_COLUMNAR_RESULT_V2
#endif

int main() {
    QoreColumnarTypeDescriptor desc;
    desc.kind = QoreColumnarTypeKind::Int;
    desc.buffer_type = QoreBufferElementType::Int64;
    return qore_columnar_type_kind_name(desc.kind) ? 0 : 1;
}
" QORE_JNI_HAVE_COLUMNAR_RESULT_V2)
    set(CMAKE_REQUIRED_INCLUDES "${_save_CMAKE_REQUIRED_INCLUDES}")
    set(CMAKE_REQUIRED_LIBRARIES "${_save_CMAKE_REQUIRED_LIBRARIES}")
endif()

if(QORE_JNI_HAVE_COLUMNAR_RESULT_V2)
    add_definitions(-DQORE_JNI_HAVE_COLUMNAR_RESULT_V2=1)
endif()
message(STATUS "Qore columnar result v2 API support: ${QORE_JNI_HAVE_COLUMNAR_RESULT_V2}")

if(DEFINED QORE_HAVE_DECIMAL128_BUFFER)
    set(QORE_JNI_HAVE_DECIMAL128_BUFFER ${QORE_HAVE_DECIMAL128_BUFFER})
else()
    include(CheckCXXSourceCompiles)
    set(_save_CMAKE_REQUIRED_INCLUDES "${CMAKE_REQUIRED_INCLUDES}")
    set(_save_CMAKE_REQUIRED_LIBRARIES "${CMAKE_REQUIRED_LIBRARIES}")
    set(CMAKE_REQUIRED_INCLUDES ${QORE_INCLUDE_DIRS})
    set(CMAKE_REQUIRED_LIBRARIES ${QORE_LIBRARY})
    check_cxx_source_compiles("
#include <qore/Qore.h>
#include <qore/QoreBufferNode.h>

#ifndef QORE_HAVE_DECIMAL128_BUFFER
#error missing QORE_HAVE_DECIMAL128_BUFFER
#endif

int main() {
    QoreBufferDecimal128 value{0, 0};
    (void)value;
    return qore_buffer_element_type_is_decimal(QoreBufferElementType::Decimal128) ? 0 : 1;
}
" QORE_JNI_HAVE_DECIMAL128_BUFFER)
    set(CMAKE_REQUIRED_INCLUDES "${_save_CMAKE_REQUIRED_INCLUDES}")
    set(CMAKE_REQUIRED_LIBRARIES "${_save_CMAKE_REQUIRED_LIBRARIES}")
endif()

if(QORE_JNI_HAVE_DECIMAL128_BUFFER)
    add_definitions(-DQORE_JNI_HAVE_DECIMAL128_BUFFER=1)
endif()
message(STATUS "Qore decimal128 buffer API support: ${QORE_JNI_HAVE_DECIMAL128_BUFFER}")

# QoreObject::getReferencedPrivateDataIfExists(), which has no feature macro, tells whether an object took private
# data whose QoreObject::setPrivate() failed (qore#8872)
include(CheckCXXSourceCompiles)
set(_save_CMAKE_REQUIRED_INCLUDES "${CMAKE_REQUIRED_INCLUDES}")
set(_save_CMAKE_REQUIRED_LIBRARIES "${CMAKE_REQUIRED_LIBRARIES}")
set(CMAKE_REQUIRED_INCLUDES ${QORE_INCLUDE_DIRS})
set(CMAKE_REQUIRED_LIBRARIES ${QORE_LIBRARY})
check_cxx_source_compiles("
#include <qore/Qore.h>

int main() {
    AbstractPrivateData* (QoreObject::*get)(qore_classid_t) const = &QoreObject::getReferencedPrivateDataIfExists;
    return get ? 0 : 1;
}
" QORE_JNI_HAVE_PRIVATE_DATA_IF_EXISTS)
set(CMAKE_REQUIRED_INCLUDES "${_save_CMAKE_REQUIRED_INCLUDES}")
set(CMAKE_REQUIRED_LIBRARIES "${_save_CMAKE_REQUIRED_LIBRARIES}")
if(QORE_JNI_HAVE_PRIVATE_DATA_IF_EXISTS)
    add_definitions(-DQORE_JNI_HAVE_PRIVATE_DATA_IF_EXISTS=1)
endif()
message(STATUS "Qore getReferencedPrivateDataIfExists() support: ${QORE_JNI_HAVE_PRIVATE_DATA_IF_EXISTS}")

SET(_qore_jni_sentinel ${CMAKE_CURRENT_BINARY_DIR}/qore-jni.sentinel)
# javac writes the classes of qore-jni-qore.jar into a directory of their own, and the jar is made of the whole
# directory: its rule does not depend on what an earlier build left in the build tree, so a reconfigure does not
# change it (qore#9532)
SET(QORE_JNI_CLASS_DIR ${CMAKE_CURRENT_BINARY_DIR}/qore-jni-classes)
# and the classes of the compiler that the module embeds into one of their own: no rule writes a class file into the
# build directory itself, which add_jar() puts on the classpath of every jar without an OUTPUT_DIR, so a jar can only
# compile against the classes of the jars that it names in INCLUDE_JARS (qore#9532)
SET(QORE_JNI_COMPILER_CLASS_DIR ${CMAKE_CURRENT_BINARY_DIR}/qore-jni-compiler-classes)
SET(_qore_jni_compiler_sentinel ${CMAKE_CURRENT_BINARY_DIR}/qore-jni-compiler.sentinel)
# the classes that builds before qore#9532 compiled into the build directory itself would still be on the classpath
# of those jars, so that a missing INCLUDE_JARS would not fail in such a build tree; nothing makes them anymore, and
# they are removed when that is safe (see the helper)
include(${CMAKE_SOURCE_DIR}/cmake/QoreJniBuildDirClasses.cmake)
qore_jni_remove_build_dir_classes(_qore_jni_removed_org "${CMAKE_SOURCE_DIR}" "${CMAKE_BINARY_DIR}")
if (NOT _qore_jni_removed_org STREQUAL "")
    message(STATUS "Removed the classes of an earlier build in ${_qore_jni_removed_org} (qore#9532)")
elseif (EXISTS ${CMAKE_BINARY_DIR}/org)
    message(STATUS "Left ${CMAKE_BINARY_DIR}/org in place: ${_qore_jni_removed_org_reason} (qore#9532)")
endif()

# adds a make rule for java -> class generation annd class -> inc generation
MACRO(GENERATE_JAVA _input)
    GET_FILENAME_COMPONENT(_base ${_input} NAME_WE)
    GET_FILENAME_COMPONENT(_pkgdir ${_input} PATH)
    SET(_class_file ${_pkgdir}/${_base}.class)

    # generate rules to generate include files for primary classes
    SET(_inc_outfile ${CMAKE_CURRENT_BINARY_DIR}/JavaClass${_base}.inc)
    add_custom_command(
        OUTPUT ${_inc_outfile}
        COMMAND ${QORE_JNI_RUN_QORE} ${CMAKE_SOURCE_DIR}/make-inc ${QORE_JNI_CLASS_DIR}/${_class_file} ${_inc_outfile}
        DEPENDS jni-sentinel ${QORE_JNI_CLASS_DIR}/${_class_file}
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
        VERBATIM
    )

    SET(JAVA_JAR_CLASSES ${JAVA_JAR_CLASSES} ${QORE_JNI_CLASS_DIR}/${_class_file})
    SET(JAVA_JAR_SRC ${JAVA_JAR_SRC} ${CMAKE_SOURCE_DIR}/src/java/${_input})
    SET(QORE_INC_FILES ${QORE_INC_FILES} ${_inc_outfile})

    # issue #3019: get list of source files for documentation
    string (REPLACE ";" " " JAVA_JAR_SRC_STR "${JAVA_JAR_SRC}")

    # generate rules for include files for inner classes (if any)
    # - numeric args (1, 2, etc.) are anonymous inner classes
    # - args starting with $ are named inner classes (e.g., $CleanupState)
    # - other args are separate top-level classes in the same file
    foreach (it ${ARGN})
        #message(STATUS "IT: ${it}")
        if (${it} MATCHES "^[0-9]+$")
            # Anonymous inner class (e.g., Hash$1)
            SET(_inc_infile ${_pkgdir}/${_base}$${it}.class)
            SET(_inc_outfile ${CMAKE_CURRENT_BINARY_DIR}/JavaClass${_base}_${it}.inc)
        elseif (${it} MATCHES "^\\$")
            # Named inner class (e.g., QoreObjectBase$CleanupState) - strip leading $
            string(SUBSTRING ${it} 1 -1 _inner_name)
            SET(_inc_infile ${_pkgdir}/${_base}$${_inner_name}.class)
            SET(_inc_outfile ${CMAKE_CURRENT_BINARY_DIR}/JavaClass${_base}_${_inner_name}.inc)
        else()
            # Separate top-level class in the same file (e.g., StaticEntry)
            SET(_inc_infile ${_pkgdir}/${it}.class)
            SET(_inc_outfile ${CMAKE_CURRENT_BINARY_DIR}/JavaClass${it}.inc)
        endif()
        add_custom_command(
            OUTPUT ${_inc_outfile}
            COMMAND ${QORE_JNI_RUN_QORE} ${CMAKE_SOURCE_DIR}/make-inc ${QORE_JNI_CLASS_DIR}/${_inc_infile}
                ${_inc_outfile}
            DEPENDS jni-sentinel ${QORE_JNI_CLASS_DIR}/${_inc_infile}
            WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
            VERBATIM
        )

        SET(JAVA_JAR_CLASSES ${JAVA_JAR_CLASSES} ${QORE_JNI_CLASS_DIR}/${_inc_infile})
        SET(QORE_INC_FILES ${QORE_INC_FILES} ${_inc_outfile})
    endforeach()
ENDMACRO(GENERATE_JAVA)

# adds a make rule for jar -> inc generation
MACRO(GENERATE_JAR _input _output)
    GET_FILENAME_COMPONENT(_base ${_input} NAME_WE)
    GET_FILENAME_COMPONENT(_pkgdir ${_input} PATH)

    # generate rules to generate include files for primary classes
    SET(_inc_outfile ${CMAKE_CURRENT_BINARY_DIR}/${_output}.inc)
    add_custom_command(
        OUTPUT ${_inc_outfile}
        COMMAND ${QORE_JNI_RUN_QORE} ${CMAKE_SOURCE_DIR}/make-inc --jar=${Java_JAR_EXECUTABLE}
            ${_input} ${_inc_outfile}
        DEPENDS jni-sentinel jni-compiler-sentinel ${_input}
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
        VERBATIM
    )

    SET(QORE_INC_FILES ${QORE_INC_FILES} ${_inc_outfile})
ENDMACRO(GENERATE_JAR)

# Shared spreadsheet display format code parser, column types and worksheet name rules (compiled into the Excel
# and ODS data provider jars)
set(SPREADSHEET_FORMAT_SOURCES
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/format/OdsSheetFill.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/format/SpreadsheetFormatCode.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/format/SpreadsheetColumnType.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/format/SpreadsheetSheetName.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/format/XmlDocuments.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/format/XmlText.java
)

# Shared Qore stream adapter sources (compiled into each data provider jar)
set(QORE_STREAM_SOURCES
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/jni/QoreInputStreamWrapper.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/jni/QoreOutputStreamWrapper.java
)

# Shared sources with the limits of documents read in memory (compiled into the jars of the providers that use them)
set(INPUT_LIMIT_SOURCES
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/jni/InputLimits.java
)

# Shared sources with the reader of OpenDocument packages and the text of written ones (compiled into the ODT and ODP
# provider jars)
set(ODF_READER_SOURCES
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/format/OdfArchive.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/format/OdfPart.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/format/OdfTable.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/format/OdfText.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/format/XmlText.java
)

# Build-tree home of the AOT-compiled qlib modules; qore_external_user_module() emits each
# split-dir module as ${QORE_AOT_QMOD_DIR}/<module>/<module>.qmod.
set(QORE_AOT_QMOD_DIR ${CMAKE_BINARY_DIR}/qlib-qmod)
# Build-tree home of the complete loadable source module tree (for AOT-off and source-mode loading)
set(QORE_STAGED_QLIB_DIR ${CMAKE_BINARY_DIR}/qlib)

# Refuse stale generated provider JARs left in the source tree by pre-#8631 builds: they would
# shadow build-tree JARs during qcc/AOT copy_directory staging and install(FILES ...) globs.  By default, the ones that
# git reports as untracked and ignored are moved into ${CMAKE_BINARY_DIR}/stale-source-jars/ first (qore#9532).
option(QORE_JNI_QUARANTINE_STALE_SOURCE_JARS
    "Move stale generated provider jars that git reports as untracked and ignored out of the source qlib/" ON)
include(${CMAKE_SOURCE_DIR}/cmake/QoreJniInstalledJars.cmake)
include(${CMAKE_SOURCE_DIR}/cmake/QoreJniStaleSourceJars.cmake)
qore_jni_handle_stale_source_jars("${CMAKE_SOURCE_DIR}" "${CMAKE_BINARY_DIR}" ${QORE_JNI_QUARANTINE_STALE_SOURCE_JARS})

# Every data provider jar generated below stays in the build tree: it is emitted as
# ${CMAKE_CURRENT_BINARY_DIR}/qore-dataprovider-<name>.jar and staged into
# ${QORE_AOT_QMOD_DIR}/<module>/jar/ next to the AOT qmod that references it (qore#8631 part B).
# Nothing is written into the source tree qlib/<module>/jar/ directory (which would trigger
# CMake CONFIGURE_DEPENDS glob reconfigures on fresh builds/installs).
#
# During AOT compilation (qcc), the .qm sources' `%module-cmd(jni) add-relative-classpath ./jar/<jar>`
# resolves against the source directory; configure_jni_qlib_jar_compile() passes the build-tree JAR(s)
# via QORE_QMOD_COMPILE_ENV_<module> (QORE_JNI_CLASSPATH) and QORE_QMOD_COMPILE_DEPENDS_<module>
# (qore#8654).  At runtime from the build tree (QORE_MODULE_DIR=build/qlib-qmod), JNI resolves
# `./jar/<jar>` against ${QORE_AOT_QMOD_DIR}/<module>/jar/; at install time, each install(FILES ...)
# rule places the JAR into ${QORE_USER_MODULES_DIR}/<module>/jar.

set(EXCEL_JAR ${CMAKE_CURRENT_BINARY_DIR}/qore-dataprovider-excel.jar)
set(EXCEL_CLASSPATH ${CMAKE_SOURCE_DIR}/qlib/ExcelDataProvider/jar/poi-ooxml-full-5.5.0.jar:${CMAKE_SOURCE_DIR}/qlib/ExcelDataProvider/jar/poi-5.5.0.jar:${CMAKE_SOURCE_DIR}/qlib/ExcelDataProvider/jar/poi-ooxml-5.5.0.jar:${CMAKE_SOURCE_DIR}/qlib/ExcelDataProvider/jar/xmlbeans-5.3.0.jar)
set(EXCEL_ROOT ${CMAKE_SOURCE_DIR}/src/java)
set(EXCEL_SOURCES_DIR ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/excel/)
set(EXCEL_SOURCES
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/excel/ExcelIterator.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/excel/ExcelGridReader.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/excel/ExcelWriter.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/excel/ExcelTemplate.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/excel/ExcelTestHelper.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/excel/SheetSource.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/excel/MergedCellSheetSource.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/excel/WorkbookSheetSource.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/excel/XlsxSheetSource.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/excel/ExcelFile.java
)

# Each data provider jar uses its own output subdirectory (-d jar-<name>) so that the shared
# QoreInputStream/OutputStreamWrapper class files don't collide between parallel builds.
# This eliminates the need for file-level cross-dependencies between jar custom commands,
# which caused cmake's Makefile generator to duplicate the build rule in each dependent
# target's build.make — leading to the same jar being built multiple times under make -jN.
add_custom_command(
    OUTPUT ${EXCEL_JAR}
    COMMAND ${QORE_JNI_RUN_QORE} -l jni ${CMAKE_SOURCE_DIR}/bin/qjava2jar
        --root=${EXCEL_ROOT} -d ${CMAKE_CURRENT_BINARY_DIR}/jar-excel ${EXCEL_JAR} ${EXCEL_SOURCES_DIR}
        ${SPREADSHEET_FORMAT_SOURCES} ${INPUT_LIMIT_SOURCES} ${QORE_STREAM_SOURCES} -cp ${EXCEL_CLASSPATH}
    DEPENDS ${module_name} ${EXCEL_SOURCES} ${SPREADSHEET_FORMAT_SOURCES} ${INPUT_LIMIT_SOURCES} ${QORE_STREAM_SOURCES}
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    VERBATIM
)

add_custom_target(qore-excel-jar
    DEPENDS ${EXCEL_JAR}
)

# install the Excel jar file manually
qore_jni_install_provider_jar(${EXCEL_JAR} ExcelDataProvider)

# Word data provider jar
set(WORD_JAR ${CMAKE_CURRENT_BINARY_DIR}/qore-dataprovider-word.jar)
set(WORD_CLASSPATH ${CMAKE_SOURCE_DIR}/qlib/ExcelDataProvider/jar/poi-ooxml-full-5.5.0.jar:${CMAKE_SOURCE_DIR}/qlib/ExcelDataProvider/jar/poi-5.5.0.jar:${CMAKE_SOURCE_DIR}/qlib/ExcelDataProvider/jar/poi-ooxml-5.5.0.jar:${CMAKE_SOURCE_DIR}/qlib/ExcelDataProvider/jar/commons-compress-1.28.0.jar:${CMAKE_SOURCE_DIR}/qlib/ExcelDataProvider/jar/commons-io-2.20.0.jar)
set(WORD_ROOT ${CMAKE_SOURCE_DIR}/src/java)
set(WORD_SOURCES_DIR ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/word/)
set(WORD_SOURCES
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/word/WordIterator.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/word/WordWriter.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/word/WordTemplate.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/word/WordTemplatePackage.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/word/WordTestHelper.java
)

add_custom_command(
    OUTPUT ${WORD_JAR}
    COMMAND ${QORE_JNI_RUN_QORE} -l jni ${CMAKE_SOURCE_DIR}/bin/qjava2jar
        --root=${WORD_ROOT} -d ${CMAKE_CURRENT_BINARY_DIR}/jar-word ${WORD_JAR} ${WORD_SOURCES_DIR}
        ${INPUT_LIMIT_SOURCES} ${QORE_STREAM_SOURCES} -cp ${WORD_CLASSPATH}
    DEPENDS ${module_name} ${WORD_SOURCES} ${INPUT_LIMIT_SOURCES} ${QORE_STREAM_SOURCES}
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    VERBATIM
)

add_custom_target(qore-word-jar
    DEPENDS ${WORD_JAR}
)

# install the Word jar file manually
qore_jni_install_provider_jar(${WORD_JAR} WordDataProvider)

# Visio data provider jar
set(VISIO_JAR ${CMAKE_CURRENT_BINARY_DIR}/qore-dataprovider-visio.jar)
set(VISIO_CLASSPATH ${CMAKE_SOURCE_DIR}/qlib/ExcelDataProvider/jar/poi-ooxml-full-5.5.0.jar:${CMAKE_SOURCE_DIR}/qlib/ExcelDataProvider/jar/poi-5.5.0.jar:${CMAKE_SOURCE_DIR}/qlib/ExcelDataProvider/jar/poi-ooxml-5.5.0.jar)
set(VISIO_ROOT ${CMAKE_SOURCE_DIR}/src/java)
set(VISIO_SOURCES_DIR ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/visio/)
set(VISIO_SOURCES
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/visio/VisioIterator.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/visio/VisioTestHelper.java
)

add_custom_command(
    OUTPUT ${VISIO_JAR}
    COMMAND ${QORE_JNI_RUN_QORE} -l jni ${CMAKE_SOURCE_DIR}/bin/qjava2jar
        --root=${VISIO_ROOT} -d ${CMAKE_CURRENT_BINARY_DIR}/jar-visio ${VISIO_JAR} ${VISIO_SOURCES_DIR}
        ${QORE_STREAM_SOURCES} -cp ${VISIO_CLASSPATH}
    DEPENDS ${module_name} ${VISIO_SOURCES} ${QORE_STREAM_SOURCES}
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    VERBATIM
)

add_custom_target(qore-visio-jar
    DEPENDS ${VISIO_JAR}
)

# install the Visio jar file manually
qore_jni_install_provider_jar(${VISIO_JAR} VisioDataProvider)

# Access data provider jar
set(ACCESS_JAR ${CMAKE_CURRENT_BINARY_DIR}/qore-dataprovider-access.jar)
set(ACCESS_CLASSPATH ${CMAKE_SOURCE_DIR}/qlib/AccessDataProvider/jar/jackcess-4.0.7.jar:${CMAKE_SOURCE_DIR}/qlib/AccessDataProvider/jar/commons-lang3-3.22.0.jar:${CMAKE_SOURCE_DIR}/qlib/AccessDataProvider/jar/commons-logging-1.2.jar)
set(ACCESS_ROOT ${CMAKE_SOURCE_DIR}/src/java)
set(ACCESS_SOURCES_DIR ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/access/)
set(ACCESS_SOURCES
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/access/AccessIterator.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/access/AccessTestHelper.java
)

add_custom_command(
    OUTPUT ${ACCESS_JAR}
    COMMAND ${QORE_JNI_RUN_QORE} -l jni ${CMAKE_SOURCE_DIR}/bin/qjava2jar
        --root=${ACCESS_ROOT} -d ${CMAKE_CURRENT_BINARY_DIR}/jar-access ${ACCESS_JAR} ${ACCESS_SOURCES_DIR}
        ${QORE_STREAM_SOURCES} -cp ${ACCESS_CLASSPATH}
    DEPENDS ${module_name} ${ACCESS_SOURCES} ${QORE_STREAM_SOURCES}
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    VERBATIM
)

add_custom_target(qore-access-jar
    DEPENDS ${ACCESS_JAR}
)

# install the Access jar file manually
qore_jni_install_provider_jar(${ACCESS_JAR} AccessDataProvider)

# Email data provider jar
set(EMAIL_JAR ${CMAKE_CURRENT_BINARY_DIR}/qore-dataprovider-email.jar)
set(EMAIL_CLASSPATH ${CMAKE_SOURCE_DIR}/qlib/EmailDataProvider/jar/jakarta.mail-api-2.1.5.jar:${CMAKE_SOURCE_DIR}/qlib/EmailDataProvider/jar/angus-mail-2.0.5.jar:${CMAKE_SOURCE_DIR}/qlib/EmailDataProvider/jar/jakarta.activation-api-2.1.4.jar:${CMAKE_SOURCE_DIR}/qlib/EmailDataProvider/jar/angus-activation-2.0.3.jar:${CMAKE_SOURCE_DIR}/qlib/EmailDataProvider/jar/poi-scratchpad-5.5.0.jar:${CMAKE_SOURCE_DIR}/qlib/ExcelDataProvider/jar/poi-5.5.0.jar:${CMAKE_SOURCE_DIR}/qlib/ExcelDataProvider/jar/poi-ooxml-5.5.0.jar:${CMAKE_SOURCE_DIR}/qlib/ExcelDataProvider/jar/poi-ooxml-full-5.5.0.jar)
set(EMAIL_ROOT ${CMAKE_SOURCE_DIR}/src/java)
set(EMAIL_SOURCES_DIR ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/email/)
set(EMAIL_SOURCES
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/email/EmlIterator.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/email/EmlWriter.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/email/MsgIterator.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/email/MboxIterator.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/email/EmailTestHelper.java
)

add_custom_command(
    OUTPUT ${EMAIL_JAR}
    COMMAND ${QORE_JNI_RUN_QORE} -l jni ${CMAKE_SOURCE_DIR}/bin/qjava2jar
        --root=${EMAIL_ROOT} -d ${CMAKE_CURRENT_BINARY_DIR}/jar-email ${EMAIL_JAR} ${EMAIL_SOURCES_DIR}
        ${QORE_STREAM_SOURCES} -cp ${EMAIL_CLASSPATH}
    DEPENDS ${module_name} ${EMAIL_SOURCES} ${QORE_STREAM_SOURCES}
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    VERBATIM
)

add_custom_target(qore-email-jar
    DEPENDS ${EMAIL_JAR}
)

# install the Email jar file manually
qore_jni_install_provider_jar(${EMAIL_JAR} EmailDataProvider)

# OPC UA address-space jar: the parser and exporter of the OpcUaAddressSpace module.  It is compiled without the Milo
# jars, so it cannot name a class of an OPC UA client or server (qore#10252)
set(OPCUA_ADDRESS_SPACE_JAR ${CMAKE_CURRENT_BINARY_DIR}/qore-dataprovider-opcua-address-space.jar)
set(OPCUA_ADDRESS_SPACE_SOURCES_DIR ${CMAKE_SOURCE_DIR}/src/java/org/qore/opcua/addressspace/)
set(OPCUA_ADDRESS_SPACE_SOURCES
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/opcua/addressspace/AddressSpaceDataTypes.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/opcua/addressspace/AddressSpaceLimits.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/opcua/addressspace/AddressSpaceSchema.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/opcua/addressspace/NodeSet2Importer.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/opcua/addressspace/OpcUaNodeId.java
)

add_custom_command(
    OUTPUT ${OPCUA_ADDRESS_SPACE_JAR}
    COMMAND ${QORE_JNI_RUN_QORE} -l jni ${CMAKE_SOURCE_DIR}/bin/qjava2jar
        --root=${CMAKE_SOURCE_DIR}/src/java -d ${CMAKE_CURRENT_BINARY_DIR}/jar-opcua-address-space
        ${OPCUA_ADDRESS_SPACE_JAR} ${OPCUA_ADDRESS_SPACE_SOURCES_DIR}
    DEPENDS ${module_name} ${OPCUA_ADDRESS_SPACE_SOURCES}
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    VERBATIM
)

add_custom_target(qore-opcua-address-space-jar
    DEPENDS ${OPCUA_ADDRESS_SPACE_JAR}
)

# install the OPC UA address-space jar file manually
qore_jni_install_provider_jar(${OPCUA_ADDRESS_SPACE_JAR} OpcUaAddressSpace)

# OPC UA data provider jar (first-party schema resolver and server runtime compiled against the bundled Milo and
# Netty jars; GenericServer serves an OS-assigned port through a Netty channel)
set(OPCUA_JAR ${CMAKE_CURRENT_BINARY_DIR}/qore-dataprovider-opcua.jar)
set(OPCUA_CLASSPATH ${CMAKE_SOURCE_DIR}/qlib/OpcUaDataProvider/jar/milo-sdk-client-1.1.8.jar:${OPCUA_ADDRESS_SPACE_JAR}:${CMAKE_SOURCE_DIR}/qlib/OpcUaDataProvider/jar/milo-sdk-core-1.1.8.jar:${CMAKE_SOURCE_DIR}/qlib/OpcUaDataProvider/jar/milo-sdk-server-1.1.8.jar:${CMAKE_SOURCE_DIR}/qlib/OpcUaDataProvider/jar/milo-stack-core-1.1.8.jar:${CMAKE_SOURCE_DIR}/qlib/OpcUaDataProvider/jar/milo-transport-1.1.8.jar:${CMAKE_SOURCE_DIR}/qlib/OpcUaDataProvider/jar/netty-buffer-4.1.142.Final.jar:${CMAKE_SOURCE_DIR}/qlib/OpcUaDataProvider/jar/netty-codec-4.1.142.Final.jar:${CMAKE_SOURCE_DIR}/qlib/OpcUaDataProvider/jar/netty-common-4.1.142.Final.jar:${CMAKE_SOURCE_DIR}/qlib/OpcUaDataProvider/jar/netty-transport-4.1.142.Final.jar)
set(OPCUA_ROOT ${CMAKE_SOURCE_DIR}/src/java)
set(OPCUA_SOURCES_DIR ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/opcua/)
set(OPCUA_SOURCES
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/opcua/SchemaResolver.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/opcua/DataTypeNames.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/opcua/ValueCodec.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/opcua/GenericServer.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/opcua/OpcUaEndpointSelector.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/opcua/OpcUaDiscovery.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/opcua/OpcUaSecurity.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/opcua/OpcUaDataChangeListener.java
)

add_custom_command(
    OUTPUT ${OPCUA_JAR}
    COMMAND ${QORE_JNI_RUN_QORE} -l jni ${CMAKE_SOURCE_DIR}/bin/qjava2jar
        --root=${OPCUA_ROOT} -d ${CMAKE_CURRENT_BINARY_DIR}/jar-opcua ${OPCUA_JAR} ${OPCUA_SOURCES_DIR}
        ${QORE_STREAM_SOURCES} -cp ${OPCUA_CLASSPATH}
    DEPENDS ${module_name} ${OPCUA_SOURCES} ${QORE_STREAM_SOURCES} ${OPCUA_ADDRESS_SPACE_JAR}
        qore-opcua-address-space-jar
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    VERBATIM
)

add_custom_target(qore-opcua-jar
    DEPENDS ${OPCUA_JAR}
)

# install the OPC UA jar file manually
qore_jni_install_provider_jar(${OPCUA_JAR} OpcUaDataProvider)

# PowerPoint data provider jar
set(POWERPOINT_JAR ${CMAKE_CURRENT_BINARY_DIR}/qore-dataprovider-powerpoint.jar)
set(POWERPOINT_CLASSPATH ${CMAKE_SOURCE_DIR}/qlib/ExcelDataProvider/jar/poi-ooxml-full-5.5.0.jar:${CMAKE_SOURCE_DIR}/qlib/ExcelDataProvider/jar/poi-5.5.0.jar:${CMAKE_SOURCE_DIR}/qlib/ExcelDataProvider/jar/poi-ooxml-5.5.0.jar)
set(POWERPOINT_ROOT ${CMAKE_SOURCE_DIR}/src/java)
set(POWERPOINT_SOURCES_DIR ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/powerpoint/)
set(POWERPOINT_SOURCES
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/powerpoint/PowerPointIterator.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/powerpoint/PowerPointWriter.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/powerpoint/PowerPointTestHelper.java
)

add_custom_command(
    OUTPUT ${POWERPOINT_JAR}
    COMMAND ${QORE_JNI_RUN_QORE} -l jni ${CMAKE_SOURCE_DIR}/bin/qjava2jar
        --root=${POWERPOINT_ROOT} -d ${CMAKE_CURRENT_BINARY_DIR}/jar-powerpoint ${POWERPOINT_JAR} ${POWERPOINT_SOURCES_DIR}
        ${QORE_STREAM_SOURCES} -cp ${POWERPOINT_CLASSPATH}
    DEPENDS ${module_name} ${POWERPOINT_SOURCES} ${QORE_STREAM_SOURCES}
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    VERBATIM
)

add_custom_target(qore-powerpoint-jar
    DEPENDS ${POWERPOINT_JAR}
)

# install the PowerPoint jar file manually
qore_jni_install_provider_jar(${POWERPOINT_JAR} PowerPointDataProvider)

# Shared by the providers that write ODF documents with ODFDOM (.ods, .odt and .odp)
set(ODF_WRITER_SOURCES
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/format/OdfContent.java
)

# ODS data provider jar
set(ODS_JAR ${CMAKE_CURRENT_BINARY_DIR}/qore-dataprovider-ods.jar)
set(ODS_CLASSPATH ${CMAKE_SOURCE_DIR}/qlib/OdsDataProvider/jar/odfdom-java-0.13.0.jar:${CMAKE_SOURCE_DIR}/qlib/OdsDataProvider/jar/xercesImpl-2.12.2.jar:${CMAKE_SOURCE_DIR}/qlib/OdsDataProvider/jar/serializer-2.7.3.jar:${CMAKE_SOURCE_DIR}/qlib/OdsDataProvider/jar/commons-lang3-3.22.0.jar)
set(ODS_ROOT ${CMAKE_SOURCE_DIR}/src/java)
set(ODS_SOURCES_DIR ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/ods/)
set(ODS_SOURCES
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/ods/OdsIterator.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/ods/OdsGridReader.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/ods/OdsWriter.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/ods/OdsTestHelper.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/ods/OdsSheetReader.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/ods/OdsCell.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/ods/OdsFile.java
)

add_custom_command(
    OUTPUT ${ODS_JAR}
    COMMAND ${QORE_JNI_RUN_QORE} -l jni ${CMAKE_SOURCE_DIR}/bin/qjava2jar
        --root=${ODS_ROOT} -d ${CMAKE_CURRENT_BINARY_DIR}/jar-ods ${ODS_JAR} ${ODS_SOURCES_DIR}
        ${SPREADSHEET_FORMAT_SOURCES} ${ODF_WRITER_SOURCES} ${INPUT_LIMIT_SOURCES} ${QORE_STREAM_SOURCES}
        -cp ${ODS_CLASSPATH}
    DEPENDS ${module_name} ${ODS_SOURCES} ${SPREADSHEET_FORMAT_SOURCES} ${ODF_WRITER_SOURCES} ${INPUT_LIMIT_SOURCES}
        ${QORE_STREAM_SOURCES}
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    VERBATIM
)

add_custom_target(qore-ods-jar
    DEPENDS ${ODS_JAR}
)

# install the ODS jar file manually
qore_jni_install_provider_jar(${ODS_JAR} OdsDataProvider)

# Spreadsheet data provider jar: reads and writes .xlsx, .xls and .ods workbooks in memory (sandbox-safe); it uses
# the Apache POI jars of the ExcelDataProvider module, and the JDK only for .ods workbooks
set(SPREADSHEET_JAR ${CMAKE_CURRENT_BINARY_DIR}/qore-dataprovider-spreadsheet.jar)
set(SPREADSHEET_CLASSPATH ${CMAKE_SOURCE_DIR}/qlib/ExcelDataProvider/jar/poi-ooxml-full-5.5.0.jar:${CMAKE_SOURCE_DIR}/qlib/ExcelDataProvider/jar/poi-5.5.0.jar:${CMAKE_SOURCE_DIR}/qlib/ExcelDataProvider/jar/poi-ooxml-5.5.0.jar:${CMAKE_SOURCE_DIR}/qlib/ExcelDataProvider/jar/xmlbeans-5.3.0.jar:${CMAKE_SOURCE_DIR}/qlib/ExcelDataProvider/jar/commons-compress-1.28.0.jar:${CMAKE_SOURCE_DIR}/qlib/ExcelDataProvider/jar/commons-io-2.20.0.jar)
set(SPREADSHEET_ROOT ${CMAKE_SOURCE_DIR}/src/java)
set(SPREADSHEET_SOURCES_DIR ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/spreadsheet/)
set(SPREADSHEET_SOURCES
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/spreadsheet/BoundedOutputStream.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/spreadsheet/FormulaText.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/spreadsheet/InMemoryZip.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/spreadsheet/OdsSink.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/spreadsheet/OdsSource.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/spreadsheet/Poi.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/spreadsheet/SheetSink.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/spreadsheet/SheetSource.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/spreadsheet/SpreadsheetLimits.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/spreadsheet/SpreadsheetReader.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/spreadsheet/SpreadsheetTestHelper.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/spreadsheet/SpreadsheetWriter.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/spreadsheet/FormatCode.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/spreadsheet/StrictFormat.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/spreadsheet/StrictSheetReader.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/spreadsheet/XlsSink.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/spreadsheet/XlsSource.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/spreadsheet/XlsxSink.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/spreadsheet/XlsxSource.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/spreadsheet/Xml.java
)

add_custom_command(
    OUTPUT ${SPREADSHEET_JAR}
    COMMAND ${QORE_JNI_RUN_QORE} -l jni ${CMAKE_SOURCE_DIR}/bin/qjava2jar
        --root=${SPREADSHEET_ROOT} -d ${CMAKE_CURRENT_BINARY_DIR}/jar-spreadsheet ${SPREADSHEET_JAR}
        ${SPREADSHEET_SOURCES_DIR} ${SPREADSHEET_FORMAT_SOURCES} ${INPUT_LIMIT_SOURCES} -cp ${SPREADSHEET_CLASSPATH}
    DEPENDS ${module_name} ${SPREADSHEET_SOURCES} ${SPREADSHEET_FORMAT_SOURCES} ${INPUT_LIMIT_SOURCES}
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    VERBATIM
)

add_custom_target(qore-spreadsheet-jar
    DEPENDS ${SPREADSHEET_JAR}
)

# install the spreadsheet jar file manually
install(FILES ${SPREADSHEET_JAR} DESTINATION ${QORE_USER_MODULES_DIR}/SpreadsheetDataProvider/jar)

# ODT data provider jar
set(ODT_JAR ${CMAKE_CURRENT_BINARY_DIR}/qore-dataprovider-odt.jar)
set(ODT_CLASSPATH ${CMAKE_SOURCE_DIR}/qlib/OdsDataProvider/jar/odfdom-java-0.13.0.jar:${CMAKE_SOURCE_DIR}/qlib/OdsDataProvider/jar/xercesImpl-2.12.2.jar:${CMAKE_SOURCE_DIR}/qlib/OdsDataProvider/jar/serializer-2.7.3.jar:${CMAKE_SOURCE_DIR}/qlib/OdsDataProvider/jar/commons-lang3-3.22.0.jar:${CMAKE_SOURCE_DIR}/qlib/OdsDataProvider/jar/commons-compress-1.28.0.jar:${CMAKE_SOURCE_DIR}/qlib/OdsDataProvider/jar/commons-io-2.20.0.jar)
set(ODT_ROOT ${CMAKE_SOURCE_DIR}/src/java)
set(ODT_SOURCES_DIR ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/odt/)
set(ODT_SOURCES
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/odt/OdtIterator.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/odt/OdtWriter.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/odt/OdtTestHelper.java
)

add_custom_command(
    OUTPUT ${ODT_JAR}
    COMMAND ${QORE_JNI_RUN_QORE} -l jni ${CMAKE_SOURCE_DIR}/bin/qjava2jar
        --root=${ODT_ROOT} -d ${CMAKE_CURRENT_BINARY_DIR}/jar-odt ${ODT_JAR} ${ODT_SOURCES_DIR}
        ${ODF_READER_SOURCES} ${ODF_WRITER_SOURCES} ${INPUT_LIMIT_SOURCES} ${QORE_STREAM_SOURCES}
        -cp ${ODT_CLASSPATH}
    DEPENDS ${module_name} ${ODT_SOURCES} ${ODF_READER_SOURCES} ${ODF_WRITER_SOURCES} ${INPUT_LIMIT_SOURCES}
        ${QORE_STREAM_SOURCES}
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    VERBATIM
)

add_custom_target(qore-odt-jar
    DEPENDS ${ODT_JAR}
)

# install the ODT jar file manually
qore_jni_install_provider_jar(${ODT_JAR} OdtDataProvider)

# ODP data provider jar
set(ODP_JAR ${CMAKE_CURRENT_BINARY_DIR}/qore-dataprovider-odp.jar)
set(ODP_CLASSPATH ${CMAKE_SOURCE_DIR}/qlib/OdsDataProvider/jar/odfdom-java-0.13.0.jar:${CMAKE_SOURCE_DIR}/qlib/OdsDataProvider/jar/xercesImpl-2.12.2.jar:${CMAKE_SOURCE_DIR}/qlib/OdsDataProvider/jar/serializer-2.7.3.jar:${CMAKE_SOURCE_DIR}/qlib/OdsDataProvider/jar/commons-lang3-3.22.0.jar:${CMAKE_SOURCE_DIR}/qlib/OdsDataProvider/jar/commons-compress-1.28.0.jar:${CMAKE_SOURCE_DIR}/qlib/OdsDataProvider/jar/commons-io-2.20.0.jar)
set(ODP_ROOT ${CMAKE_SOURCE_DIR}/src/java)
set(ODP_SOURCES_DIR ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/odp/)
set(ODP_SOURCES
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/odp/OdpIterator.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/odp/OdpWriter.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/odp/OdpTestHelper.java
)

add_custom_command(
    OUTPUT ${ODP_JAR}
    COMMAND ${QORE_JNI_RUN_QORE} -l jni ${CMAKE_SOURCE_DIR}/bin/qjava2jar
        --root=${ODP_ROOT} -d ${CMAKE_CURRENT_BINARY_DIR}/jar-odp ${ODP_JAR} ${ODP_SOURCES_DIR}
        ${ODF_READER_SOURCES} ${ODF_WRITER_SOURCES} ${INPUT_LIMIT_SOURCES} ${QORE_STREAM_SOURCES}
        -cp ${ODP_CLASSPATH}
    DEPENDS ${module_name} ${ODP_SOURCES} ${ODF_READER_SOURCES} ${ODF_WRITER_SOURCES} ${INPUT_LIMIT_SOURCES}
        ${QORE_STREAM_SOURCES}
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    VERBATIM
)

add_custom_target(qore-odp-jar
    DEPENDS ${ODP_JAR}
)

# install the ODP jar file manually
qore_jni_install_provider_jar(${ODP_JAR} OdpDataProvider)

# ICS (iCalendar) data provider jar
set(ICS_JAR ${CMAKE_CURRENT_BINARY_DIR}/qore-dataprovider-ics.jar)
set(ICS_CLASSPATH ${CMAKE_SOURCE_DIR}/qlib/IcsDataProvider/jar/ical4j-4.5.2.jar:${CMAKE_SOURCE_DIR}/qlib/IcsDataProvider/jar/commons-codec-1.17.0.jar:${CMAKE_SOURCE_DIR}/qlib/IcsDataProvider/jar/commons-lang3-3.22.0.jar:${CMAKE_SOURCE_DIR}/qlib/IcsDataProvider/jar/slf4j-api-2.0.20.jar:${CMAKE_SOURCE_DIR}/qlib/IcsDataProvider/jar/threeten-extra-1.8.0.jar)
set(ICS_ROOT ${CMAKE_SOURCE_DIR}/src/java)
set(ICS_SOURCES_DIR ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/ical/)
set(ICS_SOURCES
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/ical/IcsContentHandler.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/ical/IcsIterator.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/ical/IcsTimeZoneRegistry.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/ical/IcsWriter.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/ical/IcsTestHelper.java
)

add_custom_command(
    OUTPUT ${ICS_JAR}
    COMMAND ${QORE_JNI_RUN_QORE} -l jni ${CMAKE_SOURCE_DIR}/bin/qjava2jar
        --root=${ICS_ROOT} -d ${CMAKE_CURRENT_BINARY_DIR}/jar-ics ${ICS_JAR} ${ICS_SOURCES_DIR}
        ${QORE_STREAM_SOURCES} -cp ${ICS_CLASSPATH}
    DEPENDS ${module_name} ${ICS_SOURCES} ${QORE_STREAM_SOURCES}
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    VERBATIM
)

add_custom_target(qore-ics-jar
    DEPENDS ${ICS_JAR}
)

# install the ICS jar file manually
qore_jni_install_provider_jar(${ICS_JAR} IcsDataProvider)

# VCF (vCard) data provider jar
set(VCF_JAR ${CMAKE_CURRENT_BINARY_DIR}/qore-dataprovider-vcf.jar)
set(VCF_CLASSPATH ${CMAKE_SOURCE_DIR}/qlib/VcfDataProvider/jar/ez-vcard-0.12.3.jar:${CMAKE_SOURCE_DIR}/qlib/VcfDataProvider/jar/vinnie-3.0.0.jar:${CMAKE_SOURCE_DIR}/qlib/VcfDataProvider/jar/jsoup-1.24.1.jar:${CMAKE_SOURCE_DIR}/qlib/VcfDataProvider/jar/freemarker-2.3.35.jar:${CMAKE_SOURCE_DIR}/qlib/VcfDataProvider/jar/jackson-core-2.23.1.jar)
set(VCF_ROOT ${CMAKE_SOURCE_DIR}/src/java)
set(VCF_SOURCES_DIR ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/vcard/)
set(VCF_SOURCES
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/vcard/VcfIterator.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/vcard/VcfWriter.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/vcard/VcfTestHelper.java
)

add_custom_command(
    OUTPUT ${VCF_JAR}
    COMMAND ${QORE_JNI_RUN_QORE} -l jni ${CMAKE_SOURCE_DIR}/bin/qjava2jar
        --root=${VCF_ROOT} -d ${CMAKE_CURRENT_BINARY_DIR}/jar-vcf ${VCF_JAR} ${VCF_SOURCES_DIR}
        ${QORE_STREAM_SOURCES} -cp ${VCF_CLASSPATH}
    DEPENDS ${module_name} ${VCF_SOURCES} ${QORE_STREAM_SOURCES}
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    VERBATIM
)

add_custom_target(qore-vcf-jar
    DEPENDS ${VCF_JAR}
)

# install the VCF jar file manually
qore_jni_install_provider_jar(${VCF_JAR} VcfDataProvider)

# Apache Avro data provider jar
set(AVRO_JAR ${CMAKE_CURRENT_BINARY_DIR}/qore-dataprovider-avro.jar)
set(AVRO_CLASSPATH ${CMAKE_SOURCE_DIR}/qlib/AvroDataProvider/jar/avro-1.12.2.jar:${CMAKE_SOURCE_DIR}/qlib/AvroDataProvider/jar/jackson-core-2.23.1.jar:${CMAKE_SOURCE_DIR}/qlib/AvroDataProvider/jar/jackson-databind-2.23.1.jar:${CMAKE_SOURCE_DIR}/qlib/AvroDataProvider/jar/jackson-annotations-2.23.jar:${CMAKE_SOURCE_DIR}/qlib/AvroDataProvider/jar/commons-compress-1.26.2.jar:${CMAKE_SOURCE_DIR}/qlib/AvroDataProvider/jar/commons-codec-1.17.0.jar:${CMAKE_SOURCE_DIR}/qlib/AvroDataProvider/jar/commons-io-2.16.1.jar:${CMAKE_SOURCE_DIR}/qlib/AvroDataProvider/jar/commons-lang3-3.22.0.jar:${CMAKE_SOURCE_DIR}/qlib/AvroDataProvider/jar/slf4j-api-2.0.20.jar)
set(AVRO_ROOT ${CMAKE_SOURCE_DIR}/src/java)
set(AVRO_SOURCES_DIR ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/avro/)
set(AVRO_SOURCES
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/avro/AvroContainerReader.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/avro/AvroIterator.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/avro/AvroValueReader.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/avro/AvroWriter.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/avro/AvroTestHelper.java
)

add_custom_command(
    OUTPUT ${AVRO_JAR}
    COMMAND ${QORE_JNI_RUN_QORE} -l jni ${CMAKE_SOURCE_DIR}/bin/qjava2jar
        --root=${AVRO_ROOT} -d ${CMAKE_CURRENT_BINARY_DIR}/jar-avro ${AVRO_JAR} ${AVRO_SOURCES_DIR}
        ${INPUT_LIMIT_SOURCES} ${QORE_STREAM_SOURCES} -cp ${AVRO_CLASSPATH}
    DEPENDS ${module_name} ${AVRO_SOURCES} ${INPUT_LIMIT_SOURCES} ${QORE_STREAM_SOURCES}
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    VERBATIM
)

add_custom_target(qore-avro-jar
    DEPENDS ${AVRO_JAR}
)

# install the Avro jar file manually
qore_jni_install_provider_jar(${AVRO_JAR} AvroDataProvider)

# JasperReports data provider jar
set(JASPER_JAR ${CMAKE_CURRENT_BINARY_DIR}/qore-dataprovider-jasperreports.jar)
set(JASPER_CLASSPATH ${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/batik-anim-1.20.jar:${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/batik-awt-util-1.20.jar:${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/batik-bridge-1.20.jar:${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/batik-constants-1.20.jar:${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/batik-css-1.20.jar:${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/batik-dom-1.20.jar:${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/batik-ext-1.20.jar:${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/batik-gvt-1.20.jar:${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/batik-i18n-1.20.jar:${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/batik-parser-1.20.jar:${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/batik-script-1.20.jar:${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/batik-shared-resources-1.20.jar:${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/batik-svg-dom-1.20.jar:${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/batik-svggen-1.20.jar:${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/batik-util-1.20.jar:${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/batik-xml-1.20.jar:${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/commons-beanutils2-2.0.0-M2.jar:${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/commons-collections4-4.5.0.jar:${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/commons-lang3-3.22.0.jar:${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/commons-logging-1.3.5.jar:${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/ecj-3.21.0.jar:${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/jackson-annotations-2.23.jar:${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/jackson-core-2.23.1.jar:${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/jackson-databind-2.23.1.jar:${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/jackson-dataformat-xml-2.23.1.jar:${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/jasperreports-7.1.1.jar:${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/jasperreports-charts-7.1.1.jar:${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/jasperreports-data-adapters-7.1.1.jar:${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/jasperreports-jdt-7.1.1.jar:${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/jasperreports-json-7.1.1.jar:${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/jasperreports-pdf-7.1.1.jar:${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/jasperreports-pdf-core-7.1.1.jar:${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/jfreechart-1.5.6.jar:${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/openpdf-1.3.43.jar:${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/stax2-api-4.3.1.jar:${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/woodstox-core-7.3.0.jar:${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/xml-apis-ext-1.3.04.jar:${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jar/xmlgraphics-commons-2.12.jar)
set(JASPER_ROOT ${CMAKE_SOURCE_DIR}/src/java)
set(JASPER_SOURCES_DIR ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/jasperreports/)
set(JASPER_SOURCES
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/jasperreports/JasperHtmlMarkup.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/jasperreports/JasperLiterals.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/jasperreports/JasperPdfExporter.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/jasperreports/JasperReportGenerator.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/jasperreports/JasperRepository.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/jasperreports/JasperSourceCompiler.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/jasperreports/JasperTemplateException.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/jasperreports/JasperTemplateSource.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/jasperreports/JasperReportTestHelper.java
)

add_custom_command(
    OUTPUT ${JASPER_JAR}
    COMMAND ${QORE_JNI_RUN_QORE} -l jni ${CMAKE_SOURCE_DIR}/bin/qjava2jar
        --root=${JASPER_ROOT} -d ${CMAKE_CURRENT_BINARY_DIR}/jar-jasper ${JASPER_JAR} ${JASPER_SOURCES_DIR}
        ${INPUT_LIMIT_SOURCES} ${QORE_STREAM_SOURCES} -cp ${JASPER_CLASSPATH}
    DEPENDS ${module_name} ${JASPER_SOURCES} ${INPUT_LIMIT_SOURCES} ${QORE_STREAM_SOURCES}
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    VERBATIM
)

add_custom_target(qore-jasper-jar
    DEPENDS ${JASPER_JAR}
)

# install the JasperReports jar file manually
qore_jni_install_provider_jar(${JASPER_JAR} JasperReportsDataProvider)

# Flyway data provider jar
set(FLYWAY_JAR ${CMAKE_CURRENT_BINARY_DIR}/qore-dataprovider-flyway.jar)
set(FLYWAY_CLASSPATH ${CMAKE_SOURCE_DIR}/qlib/FlywayDataProvider/jar/flyway-core-10.20.0.jar:${CMAKE_SOURCE_DIR}/qlib/FlywayDataProvider/jar/flyway-database-postgresql-10.20.0.jar:${CMAKE_SOURCE_DIR}/qlib/FlywayDataProvider/jar/jackson-annotations-2.23.jar:${CMAKE_SOURCE_DIR}/qlib/FlywayDataProvider/jar/jackson-core-2.23.1.jar:${CMAKE_SOURCE_DIR}/qlib/FlywayDataProvider/jar/jackson-databind-2.23.1.jar:${CMAKE_SOURCE_DIR}/qlib/FlywayDataProvider/jar/jackson-dataformat-toml-2.23.1.jar:${CMAKE_SOURCE_DIR}/qlib/FlywayDataProvider/jar/jackson-datatype-jsr310-2.23.1.jar)
set(FLYWAY_ROOT ${CMAKE_SOURCE_DIR}/src/java)
set(FLYWAY_SOURCES_DIR ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/flyway/)
# the jar is rebuilt when one of these files changes (a directory dependency only changes when files are added)
set(FLYWAY_SOURCES
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/flyway/QoreFlywayRunner.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/flyway/OwnValuesDataSource.java
)

add_custom_command(
    OUTPUT ${FLYWAY_JAR}
    COMMAND ${QORE_JNI_RUN_QORE} -l jni ${CMAKE_SOURCE_DIR}/bin/qjava2jar
        --root=${FLYWAY_ROOT} -d ${CMAKE_CURRENT_BINARY_DIR}/jar-flyway ${FLYWAY_JAR} ${FLYWAY_SOURCES_DIR} -cp ${FLYWAY_CLASSPATH}
    DEPENDS ${module_name} ${FLYWAY_SOURCES}
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    VERBATIM
)

add_custom_target(qore-flyway-jar
    DEPENDS ${FLYWAY_JAR}
)

# install the Flyway jar file manually
qore_jni_install_provider_jar(${FLYWAY_JAR} FlywayDataProvider)

# Apache Tika data provider jar
set(TIKA_JAR ${CMAKE_CURRENT_BINARY_DIR}/qore-dataprovider-tika.jar)
file(GLOB TIKA_DEPENDENCIES "${CMAKE_SOURCE_DIR}/qlib/TikaDataProvider/jar/*.jar")
list(REMOVE_ITEM TIKA_DEPENDENCIES "${CMAKE_SOURCE_DIR}/qlib/TikaDataProvider/jar/qore-dataprovider-tika.jar")
list(JOIN TIKA_DEPENDENCIES ":" TIKA_CLASSPATH)
set(TIKA_ROOT ${CMAKE_SOURCE_DIR}/src/java)
set(TIKA_SOURCES_DIR ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/tika/)
set(TIKA_SOURCES
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/tika/TikaExtractor.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/tika/TikaTestHelper.java
)

add_custom_command(
    OUTPUT ${TIKA_JAR}
    COMMAND ${QORE_JNI_RUN_QORE} -l jni ${CMAKE_SOURCE_DIR}/bin/qjava2jar
        --root=${TIKA_ROOT} -d ${CMAKE_CURRENT_BINARY_DIR}/jar-tika ${TIKA_JAR} ${TIKA_SOURCES_DIR}
        ${QORE_STREAM_SOURCES} -cp ${TIKA_CLASSPATH}
    DEPENDS ${module_name} ${TIKA_SOURCES} ${QORE_STREAM_SOURCES} ${TIKA_DEPENDENCIES}
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    VERBATIM
)

add_custom_target(qore-tika-jar
    DEPENDS ${TIKA_JAR}
)

# install the Tika jar file manually
qore_jni_install_provider_jar(${TIKA_JAR} TikaDataProvider)

# JDBC generic data provider jar (no external deps — JDBC is JDK built-in)
set(JDBC_DP_JAR ${CMAKE_CURRENT_BINARY_DIR}/qore-dataprovider-jdbc.jar)
set(JDBC_DP_ROOT ${CMAKE_SOURCE_DIR}/src/java)
set(JDBC_DP_SOURCES_DIR ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/jdbc/)
# the jar is rebuilt when one of these files changes (a directory dependency only changes when files are added)
set(JDBC_DP_SOURCES
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/jdbc/JdbcQueryExecutor.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/jdbc/JdbcSchemaIntrospector.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/jdbc/JdbcTypeMapper.java
)

add_custom_command(
    OUTPUT ${JDBC_DP_JAR}
    COMMAND ${QORE_JNI_RUN_QORE} -l jni ${CMAKE_SOURCE_DIR}/bin/qjava2jar
        --root=${JDBC_DP_ROOT} -d ${CMAKE_CURRENT_BINARY_DIR}/jar-jdbc-dp ${JDBC_DP_JAR} ${JDBC_DP_SOURCES_DIR}
    DEPENDS ${module_name} ${JDBC_DP_SOURCES}
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    VERBATIM
)

add_custom_target(qore-jdbc-dp-jar
    DEPENDS ${JDBC_DP_JAR}
)

# install the JDBC data provider jar file manually
qore_jni_install_provider_jar(${JDBC_DP_JAR} JdbcDataProvider)

# Apache Camel data provider jar
set(CAMEL_JAR ${CMAKE_CURRENT_BINARY_DIR}/qore-dataprovider-camel.jar)
set(CAMEL_CLASSPATH ${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/angus-activation-2.0.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-api-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-base-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-base-engine-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-bean-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-browse-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-cluster-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-controlbus-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-core-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-core-catalog-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-core-engine-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-core-languages-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-core-model-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-core-processor-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-core-reifier-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-dataformat-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-dataset-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-direct-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-file-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-health-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-language-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-log-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-main-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-management-api-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-mock-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-ref-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-rest-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-saga-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-scheduler-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-seda-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-stub-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-support-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-timer-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-tooling-model-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-util-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-util-json-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-validator-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-xml-io-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-xml-io-util-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-xml-jaxb-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-xml-jaxp-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-xml-jaxp-util-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-xpath-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-xslt-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/camel-yaml-io-4.22.3.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/istack-commons-runtime-4.1.2.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/jackson-annotations-2.23.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/jackson-core-2.23.1.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/jackson-databind-2.23.1.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/jackson-dataformat-yaml-2.23.1.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/jakarta.activation-api-2.1.4.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/jakarta.xml.bind-api-4.0.5.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/jaxb-core-4.0.9.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/jaxb-runtime-4.0.9.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/slf4j-api-2.0.20.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/snakeyaml-2.5.jar:${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/jar/txw2-4.0.9.jar)
set(CAMEL_ROOT ${CMAKE_SOURCE_DIR}/src/java)
set(CAMEL_SOURCES_DIR ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/camel/)
# the jar is rebuilt when one of these files changes (a directory dependency only changes when files are added)
set(CAMEL_SOURCES
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/camel/CamelTestHelper.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/camel/QoreCamelContext.java
)

add_custom_command(
    OUTPUT ${CAMEL_JAR}
    COMMAND ${QORE_JNI_RUN_QORE} -l jni ${CMAKE_SOURCE_DIR}/bin/qjava2jar
        --root=${CAMEL_ROOT} -d ${CMAKE_CURRENT_BINARY_DIR}/jar-camel ${CAMEL_JAR} ${CAMEL_SOURCES_DIR} -cp ${CAMEL_CLASSPATH}
    DEPENDS ${module_name} ${CAMEL_SOURCES}
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    VERBATIM
)

add_custom_target(qore-camel-jar
    DEPENDS ${CAMEL_JAR}
)

# install the Camel jar file manually
qore_jni_install_provider_jar(${CAMEL_JAR} CamelDataProvider)

set(KAFKA_JAR ${CMAKE_CURRENT_BINARY_DIR}/qore-dataprovider-kafka.jar)
set(KAFKA_CLASSPATH ${CMAKE_SOURCE_DIR}/qlib/KafkaDataProvider/jar/zstd-jni-1.6.0-2.jar:${CMAKE_SOURCE_DIR}/qlib/KafkaDataProvider/jar/lz4-java-1.16.0.jar:${CMAKE_SOURCE_DIR}/qlib/KafkaDataProvider/jar/slf4j-api-2.0.20.jar:${CMAKE_SOURCE_DIR}/qlib/KafkaDataProvider/jar/snappy-java-1.1.10.13.jar:${CMAKE_SOURCE_DIR}/qlib/KafkaDataProvider/jar/kafka-clients-4.3.2-qore1.jar)
set(KAFKA_ROOT ${CMAKE_SOURCE_DIR}/src/java)
set(KAFKA_SOURCES_DIR ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/kafka/)
# the jar is rebuilt when one of these files changes (a directory dependency only changes when files are added)
set(KAFKA_SOURCES
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/kafka/QoreJavaConfig.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/kafka/QoreKafkaConsumer.java
    ${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/kafka/QoreKafkaProducer.java
)

add_custom_command(
    OUTPUT ${KAFKA_JAR}
    COMMAND ${QORE_JNI_RUN_QORE} -l jni ${CMAKE_SOURCE_DIR}/bin/qjava2jar
        --root=${KAFKA_ROOT} -d ${CMAKE_CURRENT_BINARY_DIR}/jar-kafka ${KAFKA_JAR} ${KAFKA_SOURCES_DIR} -cp ${KAFKA_CLASSPATH}
    DEPENDS ${module_name} ${KAFKA_SOURCES}
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    VERBATIM
)

#${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/kafka/QoreJavaConfig.java
#${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/kafka/QoreKafkaConsumer.java
#${CMAKE_SOURCE_DIR}/src/java/org/qore/dataprovider/kafka/QoreKafkaProducer.java

add_custom_target(qore-kafka-jar
    DEPENDS ${KAFKA_JAR}
)

# install the Kafka jar file manually
qore_jni_install_provider_jar(${KAFKA_JAR} KafkaDataProvider)

# the jars installed above are the ones that a build before qore#8631 left in the source tree
qore_jni_check_provider_jar_list()

# adds a make rule for java -> class generation
MACRO(ADD_JAVA_SOURCE _input)
    GET_FILENAME_COMPONENT(_base ${_input} NAME_WE)
    GET_FILENAME_COMPONENT(_pkgdir ${_input} PATH)
    SET(_class_file ${_pkgdir}/${_base}.class)
    SET(JAVA_JAR_CLASSES ${JAVA_JAR_CLASSES} ${QORE_JNI_CLASS_DIR}/${_class_file})
    SET(JAVA_JAR_SRC ${JAVA_JAR_SRC} ${CMAKE_SOURCE_DIR}/src/java/${_input})

    # issue #3158: get list of source files for documentation
    string (REPLACE ";" " " JAVA_JAR_SRC_STR "${JAVA_JAR_SRC}")

    # generate rules for inner classes (if any)
    foreach (it ${ARGN})
        SET(_inc_infile ${_pkgdir}/${_base}$${it}.class)
        SET(JAVA_JAR_CLASSES ${JAVA_JAR_CLASSES} ${QORE_JNI_CLASS_DIR}/${_inc_infile})
    endforeach()
ENDMACRO(ADD_JAVA_SOURCE)

# adds a make rule for java -> class generation for the compiler
MACRO(ADD_JAVA_COMPILER_SOURCE _input)
    GET_FILENAME_COMPONENT(_base ${_input} NAME_WE)
    GET_FILENAME_COMPONENT(_pkgdir ${_input} PATH)
    SET(_class_file ${_pkgdir}/${_base}.class)

    # generate rules to generate include files for compiler classes
    SET(_inc_outfile ${CMAKE_CURRENT_BINARY_DIR}/JavaClass${_base}.inc)
    add_custom_command(
        OUTPUT ${_inc_outfile}
        COMMAND ${QORE_JNI_RUN_QORE} ${CMAKE_SOURCE_DIR}/make-inc ${QORE_JNI_COMPILER_CLASS_DIR}/${_class_file}
            ${_inc_outfile}
        DEPENDS jni-compiler-sentinel ${QORE_JNI_COMPILER_CLASS_DIR}/${_class_file}
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
        VERBATIM
    )
    SET(QORE_INC_FILES ${QORE_INC_FILES} ${_inc_outfile})
    SET(JAVA_JAR_COMPILER_CLASSES ${JAVA_JAR_COMPILER_CLASSES} ${QORE_JNI_COMPILER_CLASS_DIR}/${_class_file})
    SET(JAVA_JAR_COMPILER_SRC ${JAVA_JAR_COMPILER_SRC} ${CMAKE_SOURCE_DIR}/src/java/${_input})

    # issue #3158: get list of source files for documentation
    string (REPLACE ";" " " JAVA_JAR_COMPILER_SRC_STR "${JAVA_JAR_COMPILER_SRC}")

    # generate rules for inner classes (if any)
    foreach (it ${ARGN})
        if (${it} MATCHES "^[0-9]+$")
            # Anonymous inner class (numbered): e.g., "1" -> BaseClass$1.class
            SET(_inc_infile ${_pkgdir}/${_base}$${it}.class)
            SET(_inc_outfile ${CMAKE_CURRENT_BINARY_DIR}/JavaClass${_base}_${it}.inc)
        elseif (${it} MATCHES "^\\$")
            # Named inner class (starts with $): e.g., "$SafeDiagnostic" -> BaseClass$SafeDiagnostic.class
            SET(_inc_infile ${_pkgdir}/${_base}${it}.class)
            string(SUBSTRING ${it} 1 -1 _inner_name)
            SET(_inc_outfile ${CMAKE_CURRENT_BINARY_DIR}/JavaClass${_base}_${_inner_name}.inc)
        else()
            # Standalone package-private class in the same source file
            SET(_inc_infile ${_pkgdir}/${it}.class)
            SET(_inc_outfile ${CMAKE_CURRENT_BINARY_DIR}/JavaClass${it}.inc)
        endif()

        add_custom_command(
            OUTPUT ${_inc_outfile}
            COMMAND ${QORE_JNI_RUN_QORE} ${CMAKE_SOURCE_DIR}/make-inc ${QORE_JNI_COMPILER_CLASS_DIR}/${_inc_infile}
                ${_inc_outfile}
            DEPENDS jni-compiler-sentinel ${QORE_JNI_COMPILER_CLASS_DIR}/${_inc_infile}
            WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
            VERBATIM
        )
        SET(JAVA_JAR_COMPILER_CLASSES ${JAVA_JAR_COMPILER_CLASSES} ${QORE_JNI_COMPILER_CLASS_DIR}/${_inc_infile})
        SET(QORE_INC_FILES ${QORE_INC_FILES} ${_inc_outfile})
    endforeach()
ENDMACRO(ADD_JAVA_COMPILER_SOURCE)

# binaries to install
set (JNI_BIN_FILES
    bin/qjava2jar
    bin/qjava-migrate-imports
    bin/qjavac
    bin/qkotlinc
    bin/download-kotlin-scripting-jars
)

# Java sources built in to the binary module with an indication of inner classes, if any
generate_java(org/qore/jni/QoreJavaApi.java)
generate_java(org/qore/jni/QoreSandbox.java $Policy $ClasspathPolicy)
generate_java(org/qore/jni/QoreClasspathGuard.java)
generate_java(org/qore/jni/QoreCompilerClasspath.java $Budget $Copy $PrivateParent)
generate_java(org/qore/jni/QoreTempDirs.java)
generate_java(org/qore/jni/JavaCollectionTypes.java)
generate_java(org/qore/jni/QoreExceptionWrapper.java)
generate_java(org/qore/jni/QoreException.java)
generate_java(org/qore/jni/QoreObjectBase.java)
generate_java(org/qore/jni/QoreJavaClassBase.java)
generate_java(org/qore/jni/QoreObject.java)
generate_java(org/qore/jni/QoreClosure.java)
generate_java(org/qore/jni/QoreObjectWrapper.java)
generate_java(org/qore/jni/QoreInvocationHandler.java)
generate_java(org/qore/jni/NativeCleanup.java $Ref)
generate_java(org/qore/jni/BooleanWrapper.java)
generate_java(org/qore/jni/ClassModInfo.java)
generate_java(org/qore/jni/QoreURLClassLoader.java 1 2 $ResolvedClasspath $ProgramDeletedException
    $ClasspathEntry)
generate_java(org/qore/jni/QoreRelativeTime.java)
generate_java(org/qore/jni/JdbcColumnarBatch.java)
generate_java(org/qore/jni/QoreClosureMarker.java)
generate_java(org/qore/jni/QoreClosureMarkerImpl.java)
generate_java(org/qore/jni/QoreJavaDynamicApi.java $AccessibleMethods)
generate_java(org/qore/jni/Hash.java 1 2 3 4 5 6 7 8 9 10)
generate_java(org/qore/jni/JavaClassBuilder.java 1 2 StaticEntry)
generate_java(org/qore/jni/QoreClassFileLocator.java)
generate_java(org/qore/jni/QoreJavaFileObject.java)
generate_java(org/qore/jni/QoreJavaObjectPtr.java)
add_java_source(org/qore/jni/KotlinMetadataHelper.java)
add_java_source(org/qore/jni/KotlinScriptEngine.java)
generate_jar(${BYTE_BUDDY_JAR} JavaJarByteBuddy)

# add Java sources without native methods
add_java_source(org/qore/lang/AbstractIterator.java)
add_java_source(org/qore/lang/HashListIterator.java)
add_java_source(org/qore/lang/reflection/Type.java)
add_java_source(org/qore/lang/sqlutil/Table.java)
add_java_source(org/qore/lang/sqlutil/AbstractTable.java 1 2 3 4 5)
add_java_source(org/qore/lang/sqlutil/AbstractSqlUtilBase.java)
add_java_source(org/qore/lang/AbstractDatasource.java)
add_java_source(org/qore/lang/mapper/Mapper.java)
add_java_source(org/qore/lang/mapper/MapperOutputRecordIterator.java)
add_java_source(org/qore/lang/tablemapper/RawSqlStatementOutboundMapper.java)
add_java_source(org/qore/lang/tablemapper/InboundIdentityTableMapper.java)
add_java_source(org/qore/lang/tablemapper/AbstractSqlStatementOutboundMapper.java)
add_java_source(org/qore/lang/tablemapper/InboundTableMapper.java)
add_java_source(org/qore/lang/tablemapper/SqlStatementOutboundMapper.java)
add_java_source(org/qore/lang/bulksqlutil/AbstractBulkOperation.java)
add_java_source(org/qore/lang/bulksqlutil/BulkRowCallback.java)
add_java_source(org/qore/lang/bulksqlutil/BulkInsertOperation.java)
add_java_source(org/qore/lang/bulksqlutil/BulkUpsertOperation.java)
add_java_source(org/qore/lang/dataprovider/AbstractDataProvider.java)
add_java_source(org/qore/lang/dataprovider/AbstractDataProviderType.java)
add_java_source(org/qore/lang/dataprovider/AbstractDataProviderRecordIterator.java)
add_java_source(org/qore/lang/dataprovider/AbstractDataProviderBulkRecordInterface.java)
add_java_source(org/qore/lang/dataprovider/AbstractDataField.java)
add_java_source(org/qore/lang/dataprovider/AbstractDataProviderBulkOperation.java)
add_java_source(org/qore/lang/dataprovider/AbstractDataProcessor.java)
add_java_source(org/qore/lang/qunit/Test.java)
add_java_source(org/qore/lang/qunit/TestCode.java)
add_java_source(org/qore/lang/qunit/TestCodeArgs.java)
add_java_source(org/qore/lang/qunit/TestCondition.java)
add_java_source(org/qore/lang/qunit/TestConditionArgs.java)
add_java_source(org/qore/lang/qunit/AbstractTestResult.java)
add_java_source(org/qore/lang/qunit/TestResultValue.java)
add_java_source(org/qore/lang/qunit/TestResultSuccess.java)
add_java_source(org/qore/lang/qunit/TestResultFailure.java)
add_java_source(org/qore/lang/qunit/TestResultExceptionType.java)
add_java_source(org/qore/lang/qunit/TestResultExceptionDetail.java)
add_java_source(org/qore/lang/qunit/TestResultExceptionRegexp.java)
add_java_source(org/qore/lang/qunit/TestResultExceptionSubstring.java)
add_java_source(org/qore/lang/LogCallback.java)
add_java_source(org/qore/lang/DatasourcePool.java)
add_java_source(org/qore/lang/AbstractSQLStatement.java)
add_java_source(org/qore/lang/HTTPClient.java)
add_java_source(org/qore/lang/soapclient/SoapClient.java)
add_java_source(org/qore/lang/restclient/RestClient.java)
add_java_source(org/qore/lang/mailmessage/Message.java)
add_java_source(org/qore/lang/mailmessage/Attachment.java)
add_java_source(org/qore/lang/mailmessage/Part.java)
add_java_source(org/qore/lang/smtpclient/SmtpClient.java)

add_java_compiler_source(org/qore/jni/compiler/CustomJavaFileObject.java)
add_java_compiler_source(org/qore/jni/compiler/PackageInternalsFinder.java)
add_java_compiler_source(org/qore/jni/compiler/QoreJavaClassObject.java)
add_java_compiler_source(org/qore/jni/compiler/QoreJavaCompiler.java JavaFileObjectImpl FileManagerImpl)
add_java_compiler_source(org/qore/jni/compiler/QoreJavaCompilerException.java $SafeDiagnostic)
add_java_compiler_source(org/qore/jni/compiler/QoreJavaFileManager.java)
add_java_compiler_source(org/qore/jni/compiler/CompilerOutput.java)
add_java_compiler_source(org/qore/jni/compiler/QoreCompilerPolicy.java)
add_java_compiler_source(org/qore/jni/compiler/QoreDynamicImportStubs.java $DynamicImport)
if (HAVE_KOTLIN_COMPILER)
    add_java_compiler_source(org/qore/jni/compiler/QoreKotlinCompiler.java 1 2)
    add_java_compiler_source(org/qore/jni/compiler/QoreKotlinCompilerException.java)
endif()

#message(STATUS "MESSAGE Src: ${JAVA_JAR_SRC}")
#message(STATUS "STR: ${JAVA_JAR_SRC_STR}")
#message(STATUS "MESSAGE Classes: ${JAVA_JAR_CLASSES}")
#message(STATUS "MESSAGE Inc: ${QORE_INC_FILES}")

set(CMAKE_JAVA_COMPILE_FLAGS -Xlint:unchecked -Xlint:deprecation -Xdiags:verbose --release 21)

add_custom_target(jni-sentinel
    DEPENDS ${JAVA_JAR_SRC} ${_qore_jni_sentinel}
)

# fails before the Java chain, naming a file of the build tree that the user building it does not own (for example
# one left by "sudo make install"), instead of failing in its middle with "permission denied" (qore#9532)
if (UNIX)
    # it runs on every build, also in an install as root, for which it returns at once: the root build guard does not
    # check it
    add_custom_target(jni-build-owner-check
        COMMAND ${QORE_JNI_ROOT_BUILD_GUARD_EXEMPT} ${CMAKE_COMMAND} -DQORE_JNI_BUILD_DIR=${CMAKE_BINARY_DIR}
            -P ${CMAKE_SOURCE_DIR}/cmake/QoreJniBuildOwner.cmake
        VERBATIM
    )
    add_dependencies(jni-sentinel jni-build-owner-check)
endif()

# the class directory is emptied first, so that the jar made of it has no class of a removed source
add_custom_command(
    OUTPUT ${JAVA_JAR_CLASSES} ${_qore_jni_sentinel}
    COMMAND ${CMAKE_COMMAND} -E remove_directory ${QORE_JNI_CLASS_DIR}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${QORE_JNI_CLASS_DIR}
    COMMAND ${Java_JAVAC_EXECUTABLE} ${CMAKE_JAVA_COMPILE_FLAGS} -d ${QORE_JNI_CLASS_DIR} ${JAVA_JAR_SRC}
        -cp ${BYTE_BUDDY_JAR}
    COMMAND ${CMAKE_COMMAND} -E touch ${_qore_jni_sentinel}
    DEPENDS ${JAVA_JAR_SRC}
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    VERBATIM
)

# Set up classpath for compiler jar - include kotlin-compiler.jar if available
set(COMPILER_CLASSPATH "${CMAKE_CURRENT_BINARY_DIR}/qore-jni.jar")
if (HAVE_KOTLIN_COMPILER)
    set(COMPILER_CLASSPATH "${COMPILER_CLASSPATH}:${KOTLIN_COMPILER_JAR}")
endif()

# the compiler classes that the module embeds (see ADD_JAVA_COMPILER_SOURCE); qore-jni-compiler.jar is made by the
# add_jar() below
add_custom_command(
    OUTPUT ${_qore_jni_compiler_sentinel} ${JAVA_JAR_COMPILER_CLASSES}
    COMMAND ${CMAKE_COMMAND} -E remove_directory ${QORE_JNI_COMPILER_CLASS_DIR}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${QORE_JNI_COMPILER_CLASS_DIR}
    COMMAND ${Java_JAVAC_EXECUTABLE} ${CMAKE_JAVA_COMPILE_FLAGS} -d ${QORE_JNI_COMPILER_CLASS_DIR}
        ${JAVA_JAR_COMPILER_SRC} -cp ${COMPILER_CLASSPATH}
    COMMAND ${CMAKE_COMMAND} -E touch ${_qore_jni_compiler_sentinel}
    DEPENDS ${JAVA_JAR_COMPILER_SRC} ${CMAKE_CURRENT_BINARY_DIR}/qore-jni.jar
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    VERBATIM
)

add_custom_target(jni-compiler-sentinel
    DEPENDS ${JAVA_JAR_COMPILER_SRC} ${CMAKE_CURRENT_BINARY_DIR}/qore-jni.jar ${_qore_jni_compiler_sentinel}
)
# Ensure qore-jni.jar is built before compiling the compiler sources
add_dependencies(jni-compiler-sentinel qore-jni-jar)

# generate jar manually: every class that javac wrote (also the anonymous and inner classes that the lists above do
# not name), and nothing else, in the sorted order of a list of the files, not in the order of the directory listing
# (qore#9532)
add_custom_command(
    OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/qore-jni-qore.jar
    COMMAND ${CMAKE_COMMAND} -DDIR=${QORE_JNI_CLASS_DIR} -DOUT=${CMAKE_CURRENT_BINARY_DIR}/qore-jni-qore.jar.files
        -P ${CMAKE_SOURCE_DIR}/cmake/QoreJniJarFileList.cmake
    COMMAND ${Java_JAR_EXECUTABLE} cf ${CMAKE_CURRENT_BINARY_DIR}/qore-jni-qore.jar
        @${CMAKE_CURRENT_BINARY_DIR}/qore-jni-qore.jar.files
    DEPENDS ${_qore_jni_sentinel} jni-sentinel ${CMAKE_SOURCE_DIR}/cmake/QoreJniJarFileList.cmake
    BYPRODUCTS ${CMAKE_CURRENT_BINARY_DIR}/qore-jni-qore.jar.files
    WORKING_DIRECTORY ${QORE_JNI_CLASS_DIR}
    VERBATIM
)

add_custom_target(qore-jni-qore-jar
    DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/qore-jni-qore.jar
)

# combine jars into final jar; the rule depends on the qore-jni-qore-jar target, not on its jar, so that the jar's
# rule is in that target only and cannot run in several targets at once; the sentinel, which is newer than
# qore-jni.jar exactly when qore-jni-qore.jar is made again, is the file dependency (qore#9532)
add_custom_command(
    OUTPUT qore-jni.jar
    COMMAND ${QORE_JNI_RUN_QORE} ${CMAKE_SOURCE_DIR}/make-jar --jar=${Java_JAR_EXECUTABLE} -o qore-jni.jar
        ${BYTE_BUDDY_JAR}
        ${CMAKE_CURRENT_BINARY_DIR}/qore-jni-qore.jar
    DEPENDS ${BYTE_BUDDY_JAR} ${_qore_jni_sentinel} qore-jni-qore-jar
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    VERBATIM
)

add_custom_target(qore-jni-jar
    DEPENDS qore-jni.jar
)

# build and install this jar file so that java code using native classes can be compiled
add_custom_target(qore-jni ALL DEPENDS qore-jni-jar qore-jni-compiler.jar qore-excel-jar qore-kafka-jar qore-word-jar qore-powerpoint-jar qore-ods-jar qore-spreadsheet-jar qore-odt-jar qore-odp-jar qore-email-jar qore-ics-jar qore-vcf-jar qore-visio-jar qore-access-jar qore-avro-jar qore-jasper-jar qore-flyway-jar qore-tika-jar qore-jdbc-dp-jar qore-camel-jar qore-opcua-jar qore-opcua-address-space-jar)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/qore-jni.jar DESTINATION ${CMAKE_INSTALL_PREFIX}/share/qore/java)

# add_jar() runs javac in the source directory, so a jar of the build tree is given with its absolute path; it is not
# given as the qore-jni-jar target, which add_jar() cannot use, as it is not an add_jar() target (qore#9532)
if (HAVE_KOTLIN_COMPILER)
    add_jar(qore-jni-compiler ${JAVA_JAR_COMPILER_SRC}
        INCLUDE_JARS ${CMAKE_CURRENT_BINARY_DIR}/qore-jni.jar ${KOTLIN_COMPILER_JAR}
    )
else()
    add_jar(qore-jni-compiler ${JAVA_JAR_COMPILER_SRC}
        INCLUDE_JARS ${CMAKE_CURRENT_BINARY_DIR}/qore-jni.jar
    )
endif()

# qore-jni.jar is made before the compiler classes are compiled against it
add_dependencies(qore-jni-compiler qore-jni)

install(FILES ${CMAKE_CURRENT_BINARY_DIR}/qore-jni-compiler.jar DESTINATION ${CMAKE_INSTALL_PREFIX}/share/qore/java)

install(PROGRAMS ${JNI_BIN_FILES}
    TYPE BIN
)

set(JAVA_TEST_JAR_SRC
    test/JavaMethodAccessTest.java
    test/java/src/org/qore/jni/NativeCleanupLifecycleTest.java
    test/java/src/org/qore/jni/ExceptionConversionFixture.java
    test/java/src/org/qore/jni/test/JavaTimeTypes.java
    test/java/src/org/qore/jni/test/JdbcCursorTest.java
    test/java/src/org/qore/jni/test/ObjectHolder.java
    test/java/src/org/qore/jni/test/JdbcTransactionDriver.java
    test/java/src/org/qore/jni/test/JdbcConnectionDriver.java
    test/java/src/org/qore/jni/test/JdbcRestrictedUrlDriver.java
    test/java/src/org/qore/jni/test/Callbacks.java
    test/java/src/org/qore/jni/test/ClassPtrProbe.java
    test/java/src/org/qore/jni/test/ClasspathUrlProbe.java
    test/java/src/org/qore/jni/test/GovernedProgramProbe.java
    test/java/src/org/qore/jni/test/HostObjectProbe.java
    test/java/src/org/qore/jni/test/SuppliedClosureProbe.java
    test/java/src/org/qore/jni/test/SuppliedFunction.java
    test/java/src/org/qore/jni/test/SuppliedTask.java
    test/java/src/org/qore/jni/test/LibraryFieldHolder.java
    test/java/src/org/qore/jni/test/NativeHandleProbe.java
    test/java/src/org/qore/jni/test/SandboxIo.java
    test/java/src/org/qore/jni/test/CrossProgramCalls.java
    test/java/src/org/qore/jni/test/CrossProgramStatic.java
    test/java/src/org/qore/jni/test/ContextProbe.java
    test/java/src/org/qore/jni/test/ContextProbeInit.java
    test/java/src/org/qore/jni/test/ContextProbeInvokeInit.java
    test/java/src/org/qore/jni/test/ContextProbeInvokeNvInit.java
    test/java/src/org/qore/jni/test/ContextProbeList.java
    test/java/src/org/qore/jni/test/ContextProbeMap.java
    test/java/src/org/qore/jni/test/ContextProbeSysInit.java
    test/java/src/org/qore/jni/test/ExceptionLocations.java
    test/java/src/org/qore/jni/test/Fields.java
    test/java/src/org/qore/jni/test/FinalFields.java
    test/java/src/org/qore/jni/test/FloatConversions.java
    test/java/src/org/qore/jni/test/ListConversions.java
    test/java/src/org/qore/jni/test/VarargsCalls.java
    test/java/src/org/qore/jni/test/VarargsIface.java
    test/java/src/org/qore/jni/test/VarargsImpl.java
    test/java/src/org/qore/jni/test/VarargsBase.java
    test/java/src/org/qore/jni/test/VarargsChild.java
    test/java/src/org/qore/jni/test/VarargsProtectedBase.java
    test/java/src/org/qore/jni/test/VarargsProtectedChild.java
    test/java/src/org/qore/jni/test/VarargsBaseIface.java
    test/java/src/org/qore/jni/test/VarargsSubIface.java
    test/java/src/org/qore/jni/test/VarargsAbsBase.java
    test/java/src/org/qore/jni/test/VarargsMid.java
    test/java/src/org/qore/jni/test/VarargsLeaf.java
    test/java/src/org/qore/jni/test/VarargsFixedBase.java
    test/java/src/org/qore/jni/test/VarargsBoth.java
    test/java/src/org/qore/jni/test/VarargsGrand.java
    test/java/src/org/qore/jni/test/VarargsGenBase.java
    test/java/src/org/qore/jni/test/VarargsGenMid.java
    test/java/src/org/qore/jni/test/VarargsGenLeaf.java
    test/java/src/org/qore/jni/test/VarargsListMid.java
    test/java/src/org/qore/jni/test/VarargsListLeaf.java
    test/java/src/org/qore/jni/test/CollectionTypes.java
    test/java/src/org/qore/jni/test/ConvertedValueFields.java
    test/java/src/org/qore/jni/test/ConvertedValueReturns.java
    test/java/src/org/qore/jni/test/HandlerReturnTypes.java
    test/java/src/org/qore/jni/test/InvokeReturnTypes.java
    test/java/src/org/qore/jni/test/Methods.java
    test/java/src/org/qore/jni/test/ModuleLayerLoader.java
    test/java/src/org/qore/jni/test/NullableFields.java
    test/java/src/org/qore/jni/test/PackageAccess.java
    test/java/src/org/qore/jni/test/OverloadChoices.java
    test/java/src/org/qore/jni/test/A.java
    test/java/src/org/qore/jni/test/B.java
    test/java/src/org/qore/jni/test/C.java
    test/java/src/org/qore/jni/test/QoreJavaApiTest.java
    test/java/src/org/qore/jni/test/ClosureArguments.java
    test/java/src/org/qore/jni/test/ClosureTest1.java
    test/java/src/org/qore/jni/test/ClosureTest2.java
    test/java/src/org/qore/jni/test/ClosureTest3.java
    test/java/src/org/qore/jni/test/StaticFields.java
    test/java/src/org/qore/jni/test/FailedParentBase.java
    test/java/src/org/qore/jni/test/FailedParentChild.java
    test/java/src/org/qore/jni/test/CycleBase.java
    test/java/src/org/qore/jni/test/CycleChild.java
    test/java/src/org/qore/jni/test/CycleOther.java
    test/java/src/org/qore/jni/test/CycleMap.java
    test/java/src/org/qore/jni/test/NestedParentBase.java
    test/java/src/org/qore/jni/test/NestedParentMid.java
    test/java/src/org/qore/jni/test/NestedParentLeaf.java
    test/java/src/org/qore/jni/test/NestedParentSibling.java
    test/java/src/org/qore/jni/test/IncompleteSuper.java
    test/java/src/org/qore/jni/test/IncompleteBroken.java
    test/java/src/org/qore/jni/test/IncompleteChild.java
    test/java/src/org/qore/jni/test/BrokenConstant.java
    test/java/src/org/qore/jni/test/SelfRefClass.java
    test/java/src/org/qore/jni/test/MutualA.java
    test/java/src/org/qore/jni/test/MutualB.java
    test/java/src/org/qore/jni/test/CrossZ.java
    test/java/src/org/qore/jni/test/CrossC.java
    test/java/src/org/qore/jni/test/CrossA.java
    test/java/src/org/qore/jni/test/HandoffX.java
    test/java/src/org/qore/jni/test/PtOp.java
    test/java/src/org/qore/jni/test/PtIface.java
    test/java/src/org/qore/jni/test/PtValA.java
    test/java/src/org/qore/jni/test/PtValB.java
    test/java/src/org/qore/jni/test/PtDep.java
    test/java/src/org/qore/jni/test/PtUseA.java
    test/java/src/org/qore/jni/test/PtUseB.java
    test/java/src/org/qore/jni/test/PtCbOuter.java
    test/java/src/org/qore/jni/test/PtCbSub.java
    test/java/src/org/qore/jni/test/PtNestOuter.java
    test/java/src/org/qore/jni/test/PtNestOuterDep.java
    test/java/src/org/qore/jni/test/InitSelf.java
    test/java/src/org/qore/jni/test/HandOutParent.java
    test/java/src/org/qore/jni/test/HandOutChild.java
    test/java/src/org/qore/jni/test/HandOutFailParent.java
    test/java/src/org/qore/jni/test/HandOutFailChild.java
    test/java/src/org/qore/jni/test/HandOutFailUser.java
    test/java/src/org/qore/jni/test/CopyHandOutBase.java
    test/java/src/org/qore/jni/test/CopyHandOutChild.java
    test/java/src/org/qore/jni/test/CopyHandOutIface.java
    test/java/src/org/qore/jni/test/HandOutTypeClass.java
    test/java/src/org/qore/jni/test/HandOutTypeUser.java
    test/java/src/org/qore/jni/test/HandOutTypeImpl.java
    test/java/src/org/qore/jni/test/PlainColor.java
    test/java/src/org/qore/jni/test/ValueA.java
    test/java/src/org/qore/jni/test/ValueB.java
    test/java/src/org/qore/jni/test/CycleInit.java
    test/java/src/org/qore/jni/test/HandoffY.java
    test/java/src/org/qore/jni/test/HandedS.java
    test/java/src/org/qore/jni/test/HandedB.java
    test/java/src/org/qore/jni/test/HandedA.java
    test/java/src/org/qore/jni/test/DefaultMethodBase.java
    test/java/src/org/qore/jni/test/DefaultMethodDefault.java
    test/java/src/org/qore/jni/test/DefaultMethodAbstract.java
    test/java/src/org/qore/jni/test/DefaultMethodConcrete.java
    test/java/src/org/qore/jni/test/DefaultMethodOverride.java
    test/java/src/org/qore/jni/test/DefaultMethodDirect.java
    test/java/src/org/qore/jni/test/GenericDefaultBase.java
    test/java/src/org/qore/jni/test/GenericDefaultImpl.java
    test/java/src/org/qore/jni/test/GenericDefaultAbstract.java
    test/java/src/org/qore/jni/test/GenericDefaultConcrete.java
    test/java/src/org/qore/jni/test/DiamondA.java
    test/java/src/org/qore/jni/test/DiamondJ1.java
    test/java/src/org/qore/jni/test/DiamondJ2.java
    test/java/src/org/qore/jni/test/DiamondK.java
    test/java/src/org/qore/jni/test/DiamondS.java
    test/java/src/org/qore/jni/test/Diamond.java
    test/java/src/org/qore/jni/test/DiamondMulti.java
    test/java/src/org/qore/jni/test/DiamondSub.java
    test/java/src/org/qore/jni/test/DiamondOver.java
    test/java/src/org/qore/jni/test/StaticMethods.java
    test/java/src/org/qore/jni/test/ValueTypeMapping.java
    test/java/src/org/qore/jni/test/StringFactory.java
    test/java/src/org/qore/jni/test/QoreCallback.java
    test/java/src/org/qore/jni/test/OverloadedMethods.java
    test/java/src/org/qore/jni/test/PartialArgs.java
    test/java/src/org/qore/jni/test/PartialArgsBase.java
    test/java/src/org/qore/jni/test/PartialArgsChild.java
    test/java/src/org/qore/jni/test/PartialArgsDefault.java
    test/java/src/org/qore/jni/test/PartialArgsDefaultImpl.java
    test/java/src/org/qore/jni/test/PartialArgsFactory.java
    test/java/src/org/qore/jni/test/PartialArgsFactoryChild.java
    test/java/src/org/qore/jni/test/PartialArgsIface.java
    test/java/src/org/qore/jni/test/PartialArgsProtected.java
    test/java/src/org/qore/jni/test/PartialArgsVarargs.java
    test/java/src/org/qore/jni/test/PartialArgsVarargsOnly.java
    test/java/src/org/qore/jni/test/ExtraArgsDefault.java
    test/java/src/org/qore/jni/test/ExtraArgsDefaultImpl.java
    test/java/src/org/qore/jni/test/ExtraArgsBase.java
    test/java/src/org/qore/jni/test/ExtraArgsSub.java
    test/java/src/org/qore/jni/test/JvmPrimaryReaperExit.java
    test/java/src/org/qore/jni/test/JvmPrimarySandboxTrust.java
    test/java/src/org/qore/jni/test/ClassLoaderAccessProbe.java
    test/java/src/org/qore/jni/test/KotlinCompileExitProbe.java
    test/java/src/org/qore/jni/test/ClasspathLookupProbe.java
    test/java/src/org/qore/jni/test/ClassOrderProbe.java
    test/java/src/qore/JniClassLoaderAccessFixture.java
    test/java/src/org/qore/jni/test/GeneratedBindings.java
    test/java/src/org/qore/jni/test/CachedProgramPtrProbe.java
    test/java/src/org/qore/jni/test/ClassLoaderAttachProbe.java
    test/java/src/org/qore/jni/test/ContextProgramLifetimeProbe.java
    test/java/src/org/qore/jni/test/ExceptionWrapperRelease.java
    test/java/src/org/qore/jni/test/GlobalContextTeardownFixture.java
    test/java/src/org/qore/jni/test/JvmSignals.java
    test/java/src/org/qore/jni/test/NativeExceptionProbe.java
    test/java/src/org/qore/jni/test/ProcessEndGateProbe.java
    test/java/src/org/qore/jni/test/ReleasedHandleCalls.java
    test/java/src/org/qore/jni/test/ShutdownWindowProbe.java
    test/java/src/org/qore/jni/test/Utf8Boundary.java
    test/java/src/org/qore/jni/test/Utf8Driver.java
    test/java/src/org/qore/jni/test/UnattachedThreadCalls.java
    test/java/src/org/qore/lang/test/QoreJavaLangApiTest.java
)

# the tests also use the compiler classes (org.qore.jni.compiler.QoreJavaCompiler)
add_jar(qore-jni-test ${JAVA_TEST_JAR_SRC}
    INCLUDE_JARS ${CMAKE_CURRENT_BINARY_DIR}/qore-jni.jar qore-jni-compiler
)

add_dependencies(qore-jni-test qore-jni)

# the POST_BUILD commands of an add_jar() target, a custom target, run on every build of the Makefile generator, and
# copy the same jar in an up-to-date tree: the root build guard does not check them
add_custom_command(
    TARGET qore-jni-test
    POST_BUILD
    COMMAND ${QORE_JNI_ROOT_BUILD_GUARD_EXEMPT} ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_BINARY_DIR}/qore-jni-test.jar ${CMAKE_SOURCE_DIR}/test
)

# an interface in a jar that is on no classpath, which test/jni-implement-interface-call.qtest loads through an
# isolated class loader (qore#7739)
add_jar(jni-isolated-iface test/java/isolated/src/org/qore/jni/test/isolated/IsoSupplier.java
    test/java/isolated/src/org/qore/jni/test/isolated/IsoSupplierImpl.java
    OUTPUT_DIR ${CMAKE_CURRENT_BINARY_DIR}/jni-isolated-jar
)
add_custom_command(
    TARGET jni-isolated-iface
    POST_BUILD
    COMMAND ${QORE_JNI_ROOT_BUILD_GUARD_EXEMPT} ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_BINARY_DIR}/jni-isolated-jar/jni-isolated-iface.jar
        ${CMAKE_SOURCE_DIR}/test
)

# a modular jar whose module exports its package but does not open it, which test/jni-conditional-access.qtest loads
# in a module layer of its own (qore#8285)
add_jar(jni-modfix test/java/modfix/src/module-info.java
    test/java/modfix/src/org/qore/jni/test/modfix/ModFixture.java
    test/java/modfix/src/org/qore/jni/test/modfix/AbstractFixture.java
    test/java/modfix/src/org/qore/jni/test/modfix/AbstractFixtureImpl.java
    OUTPUT_DIR ${CMAKE_CURRENT_BINARY_DIR}/jni-modfix-jar
)
add_custom_command(
    TARGET jni-modfix
    POST_BUILD
    COMMAND ${QORE_JNI_ROOT_BUILD_GUARD_EXEMPT}
        ${CMAKE_COMMAND} -E copy ${CMAKE_CURRENT_BINARY_DIR}/jni-modfix-jar/jni-modfix.jar ${CMAKE_SOURCE_DIR}/test
)

# the jars of the manifest Class-Path tests (test/jni-classpath-manifest-sandbox.qtest): each has one class, and
# most have a manifest with a Class-Path attribute; they are copied to test/jni-classpath-manifest-jars
set(CPMAN_JAR_DIR ${CMAKE_CURRENT_BINARY_DIR}/jni-classpath-manifest-jars)
set(CPMAN_SRC_DIR test/java/cpman/src/org/qore/jni/test/cpman)
set(CPMAN_MF_DIR ${CMAKE_CURRENT_SOURCE_DIR}/test/java/cpman/manifest)
set(CPMAN_JARS)
function(add_cpman_jar name class)
    if (ARGC GREATER 2)
        add_jar(${name} ${CPMAN_SRC_DIR}/${class}.java MANIFEST ${CPMAN_MF_DIR}/${ARGV2} OUTPUT_DIR ${CPMAN_JAR_DIR})
    else()
        add_jar(${name} ${CPMAN_SRC_DIR}/${class}.java OUTPUT_DIR ${CPMAN_JAR_DIR})
    endif()
    set(CPMAN_JARS ${CPMAN_JARS} ${name} PARENT_SCOPE)
endfunction()
add_cpman_jar(cp-ref CpRef cp-ref.mf)
add_cpman_jar(cp-target CpTarget)
add_cpman_jar(cp-http CpHttp cp-http.mf)
add_cpman_jar(cp-up CpUp cp-up.mf)
add_cpman_jar(cp-upref CpUpRef cp-upref.mf)
add_cpman_jar(cp-cyca CycA cp-cyca.mf)
add_cpman_jar(cp-cycb CycB cp-cycb.mf)
add_cpman_jar(cp-nesta NestA cp-nesta.mf)
add_cpman_jar(cp-nestb NestB cp-nestb.mf)
add_cpman_jar(cp-nestc NestC)
# (it runs on every build, also in an install as root, and copies the same files in an up-to-date tree: the root build
# guard does not check it)
add_custom_target(jni-classpath-manifest-jars ALL
    COMMAND ${QORE_JNI_ROOT_BUILD_GUARD_EXEMPT}
        ${CMAKE_COMMAND} -E copy_directory ${CPMAN_JAR_DIR} ${CMAKE_SOURCE_DIR}/test/jni-classpath-manifest-jars
)
add_dependencies(jni-classpath-manifest-jars ${CPMAN_JARS})

# the jars of the provider path tests (test/jni-provider-path-restricted.qtest): on no classpath, they are given to
# the classpath options of the JDBC and JMS data providers; each has one class of its own, generated from
# test/java/provpath/PathMarker.java.in, so that each test case uses a jar that no other case loads; they are copied
# to test/jni-provider-path-jars
set(PROVPATH_JAR_DIR ${CMAKE_CURRENT_BINARY_DIR}/jni-provider-path-jars)
set(PROVPATH_JARS)
foreach(_provpath_name Refused JdbcUnrestricted JmsUnrestricted JdbcLent JmsLent JdbcLibrary JmsLibrary JdbcDatabase
        JdbcLentSandboxed JmsLentSandboxed JdbcCreatorDenied JmsCreatorDenied CreatorHost)
    set(PROVPATH_CLASS ${_provpath_name}Marker)
    set(_provpath_src ${CMAKE_CURRENT_BINARY_DIR}/provpath-src/${_provpath_name}/org/qore/jni/test/provpath)
    configure_file(test/java/provpath/PathMarker.java.in ${_provpath_src}/${PROVPATH_CLASS}.java @ONLY)
    string(TOLOWER ${_provpath_name} _provpath_lower)
    add_jar(jni-provider-path-${_provpath_lower} ${_provpath_src}/${PROVPATH_CLASS}.java
        OUTPUT_DIR ${PROVPATH_JAR_DIR})
    list(APPEND PROVPATH_JARS jni-provider-path-${_provpath_lower})
endforeach()
# (it runs on every build, also in an install as root, and copies the same files in an up-to-date tree: the root build
# guard does not check it)
add_custom_target(jni-provider-path-jars ALL
    COMMAND ${QORE_JNI_ROOT_BUILD_GUARD_EXEMPT}
        ${CMAKE_COMMAND} -E copy_directory ${PROVPATH_JAR_DIR} ${CMAKE_SOURCE_DIR}/test/jni-provider-path-jars
)
add_dependencies(jni-provider-path-jars ${PROVPATH_JARS})

# the jar of the provider credentials tests (test/jni-provider-credentials-restricted.qtest and, for its connection
# factories that fail with the broker URL, test/ConnectionUrlMasking.qtest): JMS connection factories and a JDBC
# driver that need no broker or database, given to the classpath options of the JMS and JDBC data
# providers; it is on no classpath, and it is copied to test/jni-provider-credentials-jars
set(PROVCRED_JAR_DIR ${CMAKE_CURRENT_BINARY_DIR}/jni-provider-credentials-jars)
add_jar(jni-provider-credentials
    test/java/provcred/StubConnectionFactory.java
    test/java/provcred/StubDriver.java
    test/java/provcred/UrlEchoConnectionFactory.java
    test/java/provcred/UrlEchoLateConnectionFactory.java
    INCLUDE_JARS ${CMAKE_CURRENT_SOURCE_DIR}/qlib/JakartaJmsDataProvider/jar/jakarta.jms-api-3.1.0.jar
    OUTPUT_DIR ${PROVCRED_JAR_DIR})
# (it runs on every build, also in an install as root, and copies the same files in an up-to-date tree: the root build
# guard does not check it)
add_custom_target(jni-provider-credentials-jars ALL
    COMMAND ${QORE_JNI_ROOT_BUILD_GUARD_EXEMPT}
        ${CMAKE_COMMAND} -E copy_directory ${PROVCRED_JAR_DIR} ${CMAKE_SOURCE_DIR}/test/jni-provider-credentials-jars
)
add_dependencies(jni-provider-credentials-jars jni-provider-credentials)

set(QPP_SRC
    src/ql_jni.qpp
    src/QC_JavaArray.qpp
    src/QC_QoreInvocationHandler.qpp
    src/QC_CreatorClasspath.qpp
)

set(CPP_SRC
    src/jni-module.cpp
    src/QoreJniClassMap.cpp
    src/defs.cpp
    src/Env.cpp
    src/GlobalReference.cpp
    src/Jvm.cpp
    src/Array.cpp
    src/Class.cpp
    src/Dispatcher.cpp
    src/Field.cpp
    src/Globals.cpp
    src/JavaSandbox.cpp
    src/GeneratedBinding.cpp
    src/JniHandleRegistry.cpp
    src/ql_jni_debug.cpp
    src/InvocationHandler.cpp
    src/Method.cpp
    src/JavaToQore.cpp
    src/QoreToJava.cpp
    src/QoreJniFunctionalInterface.cpp
    src/JniQoreClass.cpp
    src/QoreJdbcDriver.cpp
    src/QoreJdbcConnection.cpp
    src/QoreJdbcUrlPolicy.cpp
    src/QoreJdbcStatement.cpp
    src/QoreJdbcPreparedStatement.cpp
)

# The optional Log4j 2 adapter is loaded by the application that owns Log4j Core.
# Its backend is a build input only and is never added to the JNI or provider classpaths.
set(LOG4Q_LOG4J_CORE_JAR "" CACHE FILEPATH "Log4j 2 Core JAR for building the optional log4q appender")
set(LOG4Q_LOG4J_API_JAR "${CMAKE_CURRENT_SOURCE_DIR}/qlib/ExcelDataProvider/jar/log4j-api-2.26.1.jar"
    CACHE FILEPATH "Log4j 2 API JAR matching LOG4Q_LOG4J_CORE_JAR")
if(LOG4Q_LOG4J_CORE_JAR)
    add_jar(qore-log4q src/java/org/qore/log4q/Log4qAppender.java
        INCLUDE_JARS "${LOG4Q_LOG4J_CORE_JAR}" "${LOG4Q_LOG4J_API_JAR}")
    add_jar(qore-log4q-test test/log4q/Log4qFixture.java test/log4q/Log4qLifecycleTest.java
        test/log4q/Log4qJavaCaller.java
        INCLUDE_JARS qore-log4q "${CMAKE_CURRENT_BINARY_DIR}/qore-jni.jar" "${LOG4Q_LOG4J_CORE_JAR}" "${LOG4Q_LOG4J_API_JAR}")
    add_dependencies(qore-log4q-test qore-jni-jar)
    install_jar(qore-log4q DESTINATION share/qore/java)
endif()

set(QMOD
    qlib/Log4q
    qlib/BusyLightDataProvider
    qlib/MqttDataProvider
    qlib/OpcUaAddressSpace
    qlib/OpcUaDataProvider
    qlib/ExcelDataProvider
    qlib/KafkaDataProvider
    qlib/JakartaJmsDataProvider
    qlib/WordDataProvider
    qlib/VisioDataProvider
    qlib/AccessDataProvider
    qlib/EmailDataProvider
    qlib/PowerPointDataProvider
    qlib/OdsDataProvider
    qlib/DocumentInputLimits
    qlib/SpreadsheetJavaBridge
    qlib/SpreadsheetDataProvider
    qlib/OdtDataProvider
    qlib/OdpDataProvider
    qlib/VcfDataProvider
    qlib/IcsDataProvider
    qlib/AvroDataProvider
    qlib/JasperReportsDataProvider
    qlib/FlywayDataProvider
    qlib/TikaDataProvider
    qlib/JdbcDataProvider
    qlib/CamelDataProvider
)

qore_wrap_qpp_value(QPP_SOURCES METALIST QPP_META_SRC ${QPP_SRC})

foreach (it ${QPP_SOURCES})
    GET_FILENAME_COMPONENT(_outfile ${it} NAME_WE)
    set(QPP_DOX ${QPP_DOX} ${CMAKE_CURRENT_BINARY_DIR}/${_outfile}.dox.h)
endforeach()

set(QORE_DOX_TMPL_SRC
    docs/mainpage.dox.tmpl
    docs/guide-jdbc_driver.dox.tmpl
    docs/guide-jni_compat.dox.tmpl
    docs/guide-jni_examples.dox.tmpl
    docs/guide-jni_from_java.dox.tmpl
    docs/guide-jni_qore_object_lifecycle_management.dox.tmpl
    docs/guide-jni_thread_stacks.dox.tmpl
    docs/guide-jni_types.dox.tmpl
    docs/guide-jni_use_java_in_qore.dox.tmpl
    docs/guide-jniinit.dox.tmpl
    docs/guide-jnireleasenotes.dox.tmpl
)

add_library(${module_name} MODULE ${CPP_SRC} ${QPP_SOURCES})
include_directories(${JNI_INCLUDE_DIRS})
include_directories(${CMAKE_SOURCE_DIR}/src)
target_include_directories(${module_name} PRIVATE $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>)

# add include file dependencies to Globals.cpp
set_source_files_properties(${CMAKE_SOURCE_DIR}/src/Globals.cpp
    PROPERTIES OBJECT_DEPENDS "${QORE_INC_FILES}"
)
# add include file dependencies to QoreJniClassMap.cpp
set(QORE_DYNAMIC_API_INC_FILES
    ${CMAKE_CURRENT_BINARY_DIR}/JavaClassQoreJavaDynamicApi.inc
    ${CMAKE_CURRENT_BINARY_DIR}/JavaClassQoreJavaDynamicApi_AccessibleMethods.inc
)
set_source_files_properties(${CMAKE_SOURCE_DIR}/src/QoreJniClassMap.cpp
    PROPERTIES OBJECT_DEPENDS "${QORE_DYNAMIC_API_INC_FILES}"
)

target_link_libraries(${module_name} ${JNI_LIBRARIES} ${BZIP2_LIBRARIES} ${QORE_LIBRARY})

# Use generated QPP documentation, not the generated C++ implementation files.
set(MODULE_DOX_INPUT ${CMAKE_CURRENT_BINARY_DIR}/mainpage.dox ${JAVA_JAR_SRC}
    ${JAVA_JAR_COMPILER_SRC} ${QPP_DOX})

if (DEFINED ENV{DOXYGEN_EXECUTABLE})
    set(DOXYGEN_EXECUTABLE $ENV{DOXYGEN_EXECUTABLE})
endif()

list(APPEND MODULE_DOX_INPUT
    ${CMAKE_CURRENT_BINARY_DIR}/guide-jdbc_driver.dox
    ${CMAKE_CURRENT_BINARY_DIR}/guide-jni_compat.dox
    ${CMAKE_CURRENT_BINARY_DIR}/guide-jni_examples.dox
    ${CMAKE_CURRENT_BINARY_DIR}/guide-jni_from_java.dox
    ${CMAKE_CURRENT_BINARY_DIR}/guide-jni_qore_object_lifecycle_management.dox
    ${CMAKE_CURRENT_BINARY_DIR}/guide-jni_thread_stacks.dox
    ${CMAKE_CURRENT_BINARY_DIR}/guide-jni_types.dox
    ${CMAKE_CURRENT_BINARY_DIR}/guide-jni_use_java_in_qore.dox
    ${CMAKE_CURRENT_BINARY_DIR}/guide-jniinit.dox
    ${CMAKE_CURRENT_BINARY_DIR}/guide-jnireleasenotes.dox
)
set(QORE_DOXYGEN_IMAGES
    "${CMAKE_SOURCE_DIR}/docs/java_horizontal_logo.svg"
    "${CMAKE_SOURCE_DIR}/qlib/AccessDataProvider/access-logo.svg"
    "${CMAKE_SOURCE_DIR}/qlib/AvroDataProvider/avro-logo.svg"
    "${CMAKE_SOURCE_DIR}/qlib/BusyLightDataProvider/busylight-logo.svg"
    "${CMAKE_SOURCE_DIR}/qlib/CamelDataProvider/camel-logo.svg"
    "${CMAKE_SOURCE_DIR}/qlib/EmailDataProvider/email-logo.svg"
    "${CMAKE_SOURCE_DIR}/qlib/ExcelDataProvider/excel-logo.svg"
    "${CMAKE_SOURCE_DIR}/qlib/FlywayDataProvider/flyway-logo.svg"
    "${CMAKE_SOURCE_DIR}/qlib/IcsDataProvider/ics-logo.svg"
    "${CMAKE_SOURCE_DIR}/qlib/JakartaJmsDataProvider/jms-logo.svg"
    "${CMAKE_SOURCE_DIR}/qlib/JasperReportsDataProvider/jasperreports-logo.svg"
    "${CMAKE_SOURCE_DIR}/qlib/JdbcDataProvider/jdbc-dp-logo.svg"
    "${CMAKE_SOURCE_DIR}/qlib/KafkaDataProvider/kafka-logo.svg"
    "${CMAKE_SOURCE_DIR}/qlib/MqttDataProvider/mqtt-logo.svg"
    "${CMAKE_SOURCE_DIR}/qlib/OdpDataProvider/odp-logo.svg"
    "${CMAKE_SOURCE_DIR}/qlib/OdsDataProvider/ods-logo.svg"
    "${CMAKE_SOURCE_DIR}/qlib/OdtDataProvider/odt-logo.svg"
    "${CMAKE_SOURCE_DIR}/qlib/OpcUaDataProvider/opc-ua-logo.svg"
    "${CMAKE_SOURCE_DIR}/qlib/PowerPointDataProvider/powerpoint-logo.svg"
    "${CMAKE_SOURCE_DIR}/qlib/SpreadsheetDataProvider/spreadsheet-logo.svg"
    "${CMAKE_SOURCE_DIR}/qlib/TikaDataProvider/tika-logo.svg"
    "${CMAKE_SOURCE_DIR}/qlib/VcfDataProvider/vcf-logo.svg"
    "${CMAKE_SOURCE_DIR}/qlib/VisioDataProvider/visio-logo.svg"
    "${CMAKE_SOURCE_DIR}/qlib/WordDataProvider/word-logo.svg"
)
qore_external_binary_module(${module_name} ${PROJECT_VERSION})

# Pass build-tree generated provider JARs to qcc AOT compilation via QORE_QMOD_COMPILE_ENV_<module>
# and QORE_QMOD_COMPILE_DEPENDS_<module> (qore#8654), so qcc resolves first-party Java classes
# without copying generated JARs into the source tree (qore#8631 part B).
# For a sibling bridge module whose .qm references ../<Provider>/jar/qore-dataprovider-<x>.jar,
# call configure_jni_qlib_jar_compile(<Bridge> ${<PROVIDER>_JAR} <provider-jar-target> ...) before qore_external_user_module()
# and add_jni_qlib_jar_dependency(<Bridge> <jar-target>) after it.
if (QORE_BUILD_AOT_MODULES AND NOT QORE_HAVE_QMOD_COMPILE_ENV)
    message(FATAL_ERROR "QORE_BUILD_AOT_MODULES=ON requires Qore with QORE_HAVE_QMOD_COMPILE_ENV (qore#8654) "
        "to compile Java provider qmods without writing generated JARs into the source tree")
endif()
# configure_jni_qlib_jar_compile(<module> <jar> <jar-target> [<jar> <jar-target>...]): each generated JAR is given
# with the target that writes it.  The JARs form the compile's QORE_JNI_CLASSPATH; the JARs and their targets are
# QORE_QMOD_COMPILE_DEPENDS_<module>, so the qmod is rebuilt when a JAR changes and every target that compiles the
# qmod (<module>-qmod-main, <module>-qmod-optional-check) is ordered after the JAR's target.  Without the target, the
# JAR's custom command is copied into each of those targets, which a parallel build then runs concurrently with the
# JAR's own target, into the same class directory (one run deletes the classes that the other is packing).
function(configure_jni_qlib_jar_compile _module)
    set(_args ${ARGN})
    list(LENGTH _args _n)
    if (_n EQUAL 0)
        return()
    endif()
    math(EXPR _odd "${_n} % 2")
    if (_odd)
        message(FATAL_ERROR "configure_jni_qlib_jar_compile(${_module}): expected <jar> <jar-target> pairs, got: ${_args}")
    endif()
    set(_jars "")
    set(_depends "")
    math(EXPR _last "${_n} - 1")
    foreach(_i RANGE 0 ${_last} 2)
        math(EXPR _j "${_i} + 1")
        list(GET _args ${_i} _jar)
        list(GET _args ${_j} _jar_target)
        if (NOT IS_ABSOLUTE "${_jar}")
            message(FATAL_ERROR "configure_jni_qlib_jar_compile(${_module}): JAR ${_jar} is not an absolute path")
        endif()
        if (IS_ABSOLUTE "${_jar_target}" OR NOT TARGET ${_jar_target})
            message(FATAL_ERROR "configure_jni_qlib_jar_compile(${_module}): ${_jar_target} (for ${_jar}) is not a target")
        endif()
        list(APPEND _jars "${_jar}")
        list(APPEND _depends "${_jar}" ${_jar_target})
    endforeach()
    string(JOIN ":" _cp ${_jars})
    set(QORE_QMOD_COMPILE_ENV_${_module} "QORE_JNI_CLASSPATH=${_cp}" PARENT_SCOPE)
    set(QORE_QMOD_COMPILE_DEPENDS_${_module} ${_depends} PARENT_SCOPE)
endfunction()

configure_jni_qlib_jar_compile(ExcelDataProvider ${EXCEL_JAR} qore-excel-jar)
configure_jni_qlib_jar_compile(KafkaDataProvider ${KAFKA_JAR} qore-kafka-jar)
configure_jni_qlib_jar_compile(WordDataProvider ${WORD_JAR} qore-word-jar ${EXCEL_JAR} qore-excel-jar)
configure_jni_qlib_jar_compile(VisioDataProvider ${VISIO_JAR} qore-visio-jar ${EXCEL_JAR} qore-excel-jar)
configure_jni_qlib_jar_compile(AccessDataProvider ${ACCESS_JAR} qore-access-jar)
configure_jni_qlib_jar_compile(EmailDataProvider ${EMAIL_JAR} qore-email-jar ${EXCEL_JAR} qore-excel-jar)
configure_jni_qlib_jar_compile(PowerPointDataProvider ${POWERPOINT_JAR} qore-powerpoint-jar ${EXCEL_JAR} qore-excel-jar)
configure_jni_qlib_jar_compile(OdsDataProvider ${ODS_JAR} qore-ods-jar)
# the spreadsheet bridge imports the classes of the spreadsheet jar (../SpreadsheetDataProvider/jar/) and adds the
# Apache POI jars that the Excel jar's target stages (../ExcelDataProvider/jar/)
configure_jni_qlib_jar_compile(SpreadsheetJavaBridge ${SPREADSHEET_JAR} qore-spreadsheet-jar ${EXCEL_JAR} qore-excel-jar)
# the provider loads the bridge, which needs the same jars (as WordDataProvider needs the jar of ExcelDataProvider)
configure_jni_qlib_jar_compile(SpreadsheetDataProvider ${SPREADSHEET_JAR} qore-spreadsheet-jar ${EXCEL_JAR} qore-excel-jar)
configure_jni_qlib_jar_compile(OdtDataProvider ${ODT_JAR} qore-odt-jar ${ODS_JAR} qore-ods-jar)
configure_jni_qlib_jar_compile(OdpDataProvider ${ODP_JAR} qore-odp-jar ${ODS_JAR} qore-ods-jar)
configure_jni_qlib_jar_compile(VcfDataProvider ${VCF_JAR} qore-vcf-jar)
configure_jni_qlib_jar_compile(IcsDataProvider ${ICS_JAR} qore-ics-jar)
configure_jni_qlib_jar_compile(AvroDataProvider ${AVRO_JAR} qore-avro-jar)
configure_jni_qlib_jar_compile(JasperReportsDataProvider ${JASPER_JAR} qore-jasper-jar)
configure_jni_qlib_jar_compile(FlywayDataProvider ${FLYWAY_JAR} qore-flyway-jar)
configure_jni_qlib_jar_compile(TikaDataProvider ${TIKA_JAR} qore-tika-jar)
configure_jni_qlib_jar_compile(JdbcDataProvider ${JDBC_DP_JAR} qore-jdbc-dp-jar)
configure_jni_qlib_jar_compile(CamelDataProvider ${CAMEL_JAR} qore-camel-jar)
configure_jni_qlib_jar_compile(OpcUaAddressSpace ${OPCUA_ADDRESS_SPACE_JAR} qore-opcua-address-space-jar)
# the provider loads OpcUaAddressSpace, which needs its own jar
configure_jni_qlib_jar_compile(OpcUaDataProvider ${OPCUA_JAR} qore-opcua-jar ${OPCUA_ADDRESS_SPACE_JAR} qore-opcua-address-space-jar)

# the API metadata of each user module is installed in a directory of its own, as several of them have a file of the
# same name (ConnectionUrlMasker.qc); a Qore that does not read the variable installs all files in one directory
set(QORE_EXTERNAL_USER_MODULE_METADATA_LAYOUT per-module)
qore_external_user_module("qlib/MqttDataProvider" "")
qore_external_user_module("qlib/OpcUaAddressSpace" "")
qore_external_user_module("qlib/OpcUaDataProvider" "OpcUaAddressSpace")
qore_external_user_module("qlib/BusyLightDataProvider" "MqttDataProvider")
qore_external_user_module("qlib/ExcelDataProvider" "")
qore_external_user_module("qlib/Log4q" "")
qore_external_user_module("qlib/KafkaDataProvider" "")
qore_external_user_module("qlib/JakartaJmsDataProvider" "")
qore_external_user_module("qlib/WordDataProvider" "ExcelDataProvider")
qore_external_user_module("qlib/VisioDataProvider" "ExcelDataProvider")
qore_external_user_module("qlib/AccessDataProvider" "")
qore_external_user_module("qlib/EmailDataProvider" "ExcelDataProvider")
qore_external_user_module("qlib/PowerPointDataProvider" "ExcelDataProvider")
qore_external_user_module("qlib/OdsDataProvider" "")
qore_external_user_module("qlib/SpreadsheetJavaBridge" "ExcelDataProvider")
qore_external_user_module("qlib/SpreadsheetDataProvider" "ExcelDataProvider;SpreadsheetJavaBridge")
qore_external_user_module("qlib/DocumentInputLimits" "")
qore_external_user_module("qlib/OdtDataProvider" "DocumentInputLimits;OdsDataProvider")
qore_external_user_module("qlib/OdpDataProvider" "DocumentInputLimits;OdsDataProvider")
qore_external_user_module("qlib/VcfDataProvider" "")
qore_external_user_module("qlib/IcsDataProvider" "")
qore_external_user_module("qlib/AvroDataProvider" "DocumentInputLimits")
qore_external_user_module("qlib/JasperReportsDataProvider" "")
qore_external_user_module("qlib/FlywayDataProvider" "")
qore_external_user_module("qlib/TikaDataProvider" "")
qore_external_user_module("qlib/JdbcDataProvider" "")
qore_external_user_module("qlib/CamelDataProvider" "")

# Runtime JARs come from the module directives parsed by the profile helper;
# only the classloader-local logging policy is declared here.
qore_java_provider_profile(AccessDataProvider none)
qore_java_provider_profile(AvroDataProvider slf4j-nop)
qore_java_provider_profile(CamelDataProvider slf4j-nop)
qore_java_provider_profile(EmailDataProvider slf4j-nop)
qore_java_provider_profile(ExcelDataProvider slf4j-nop)
qore_java_provider_profile(FlywayDataProvider none)
qore_java_provider_profile(IcsDataProvider slf4j-nop)
qore_java_provider_profile(JakartaJmsDataProvider none)
qore_java_provider_profile(JasperReportsDataProvider none)
qore_java_provider_profile(JdbcDataProvider none)
qore_java_provider_profile(KafkaDataProvider slf4j-nop)
qore_java_provider_profile(MqttDataProvider none)
qore_java_provider_profile(OdpDataProvider slf4j-nop)
qore_java_provider_profile(OdsDataProvider slf4j-nop)
qore_java_provider_profile(OdtDataProvider slf4j-nop)
qore_java_provider_profile(OpcUaAddressSpace none)
qore_java_provider_profile(OpcUaDataProvider slf4j-nop)
qore_java_provider_profile(PowerPointDataProvider slf4j-nop)
qore_java_provider_profile(SpreadsheetJavaBridge slf4j-nop)
qore_java_provider_profile(TikaDataProvider slf4j-nop)
qore_java_provider_profile(VcfDataProvider none)
qore_java_provider_profile(VisioDataProvider slf4j-nop)
qore_java_provider_profile(WordDataProvider slf4j-nop)

# Reconcile the installed i18n catalog root against the fragments these modules
# currently own.  Installing catalogs is otherwise additive: a fragment installed by
# an earlier generation of these sources survives every later install, is still
# discovered, and makes catalog composition fail as soon as the current generation
# describes the same app differently.
#
# This must come after every call above that installs catalogs, both because those
# calls record the fragment set and because install() rules run in declaration order,
# which is what publishes the manifest after the fragments it describes.  Removals are
# scoped to this project, so fragments Qore and other products install into the same
# shared catalog root are untouched.  Guarded because the helper arrived in Qore 2.3.
if (COMMAND qore_finalize_catalog_install)
    qore_finalize_catalog_install()
endif()

# Stage a complete loadable source module tree under ${QORE_STAGED_QLIB_DIR} (build/qlib/) so
# non-AOT builds (-DQORE_BUILD_AOT_MODULES=OFF) and source-mode callers can load every provider
# directly with QORE_JNI_CLASSPATH unset and without writing anything into the source tree.
# Every staged file is a declared OUTPUT so deleting a staged file is recovered on rebuild.
set(_jni_staged_source_outputs "")
function(stage_jni_qlib_source_module _module)
    set(_src_dir "${CMAKE_SOURCE_DIR}/qlib/${_module}")
    set(_dst_dir "${QORE_STAGED_QLIB_DIR}/${_module}")
    file(GLOB_RECURSE _rel_files RELATIVE "${_src_dir}" CONFIGURE_DEPENDS "${_src_dir}/*")
    set(_outs "")
    foreach(_rel IN LISTS _rel_files)
        get_filename_component(_fname "${_rel}" NAME)
        # Never stage AOT .qmod symlinks or any generated qore-dataprovider-*.jar from the source tree
        if (_fname MATCHES "\\.qmod$" OR _fname MATCHES "^qore-dataprovider-.*\\.jar$")
            continue()
        endif()
        set(_src "${_src_dir}/${_rel}")
        if (IS_DIRECTORY "${_src}")
            continue()
        endif()
        set(_dst "${_dst_dir}/${_rel}")
        get_filename_component(_dst_parent "${_dst}" DIRECTORY)
        add_custom_command(
            OUTPUT "${_dst}"
            COMMAND ${CMAKE_COMMAND} -E make_directory "${_dst_parent}"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_src}" "${_dst}"
            DEPENDS "${_src}"
            VERBATIM
        )
        list(APPEND _outs "${_dst}")
    endforeach()
    set(_jni_staged_source_outputs "${_jni_staged_source_outputs};${_outs}" PARENT_SCOPE)
endfunction()

foreach(_jni_qlib_mod IN ITEMS
    MqttDataProvider OpcUaAddressSpace OpcUaDataProvider BusyLightDataProvider ExcelDataProvider Log4q
    KafkaDataProvider JakartaJmsDataProvider WordDataProvider VisioDataProvider
    AccessDataProvider EmailDataProvider PowerPointDataProvider OdsDataProvider
    OdtDataProvider OdpDataProvider SpreadsheetJavaBridge SpreadsheetDataProvider VcfDataProvider IcsDataProvider
    AvroDataProvider DocumentInputLimits
    JasperReportsDataProvider FlywayDataProvider TikaDataProvider JdbcDataProvider
    CamelDataProvider
)
    stage_jni_qlib_source_module(${_jni_qlib_mod})
endforeach()

# Stage each generated provider JAR as declared OUTPUTs in both ${QORE_AOT_QMOD_DIR} (build/qlib-qmod)
# and ${QORE_STAGED_QLIB_DIR} (build/qlib), depending on the binary-root JAR.  Because the configure-time
# stale-JAR guard ensures no generated JAR exists in source qlib/, QoreMacros's jar/ copy only copies
# third-party JARs and cannot overwrite staged generated JARs; making <Provider>-qmod depend on
# stage-jni-jar-<Provider> keeps the graph cycle-free and ensures direct provider builds (e.g.
# cmake --build build --target VcfDataProvider-qmod) always stage and recover their generated JARs.
set(_jni_staged_jar_targets "")
function(stage_jni_provider_jar _provider _jar_path _jar_target)
    get_filename_component(_jar_name "${_jar_path}" NAME)
    set(_aot_jar "${QORE_AOT_QMOD_DIR}/${_provider}/jar/${_jar_name}")
    set(_src_jar "${QORE_STAGED_QLIB_DIR}/${_provider}/jar/${_jar_name}")
    add_custom_command(
        OUTPUT "${_aot_jar}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${QORE_AOT_QMOD_DIR}/${_provider}/jar"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_jar_path}" "${_aot_jar}"
        DEPENDS "${_jar_path}"
        VERBATIM
    )
    add_custom_command(
        OUTPUT "${_src_jar}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${QORE_STAGED_QLIB_DIR}/${_provider}/jar"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${_jar_path}" "${_src_jar}"
        DEPENDS "${_jar_path}"
        VERBATIM
    )
    set(_tgt "stage-jni-jar-${_provider}")
    add_custom_target(${_tgt} ALL DEPENDS "${_aot_jar}" "${_src_jar}")
    add_dependencies(${_tgt} ${_jar_target})
    list(APPEND _jni_staged_jar_targets ${_tgt})
    set(_jni_staged_jar_targets "${_jni_staged_jar_targets}" PARENT_SCOPE)
endfunction()

stage_jni_provider_jar(ExcelDataProvider "${EXCEL_JAR}" qore-excel-jar)
stage_jni_provider_jar(KafkaDataProvider "${KAFKA_JAR}" qore-kafka-jar)
stage_jni_provider_jar(WordDataProvider "${WORD_JAR}" qore-word-jar)
stage_jni_provider_jar(VisioDataProvider "${VISIO_JAR}" qore-visio-jar)
stage_jni_provider_jar(AccessDataProvider "${ACCESS_JAR}" qore-access-jar)
stage_jni_provider_jar(EmailDataProvider "${EMAIL_JAR}" qore-email-jar)
stage_jni_provider_jar(PowerPointDataProvider "${POWERPOINT_JAR}" qore-powerpoint-jar)
stage_jni_provider_jar(OdsDataProvider "${ODS_JAR}" qore-ods-jar)
stage_jni_provider_jar(OdtDataProvider "${ODT_JAR}" qore-odt-jar)
stage_jni_provider_jar(OdpDataProvider "${ODP_JAR}" qore-odp-jar)
stage_jni_provider_jar(SpreadsheetDataProvider "${SPREADSHEET_JAR}" qore-spreadsheet-jar)
stage_jni_provider_jar(VcfDataProvider "${VCF_JAR}" qore-vcf-jar)
stage_jni_provider_jar(IcsDataProvider "${ICS_JAR}" qore-ics-jar)
stage_jni_provider_jar(AvroDataProvider "${AVRO_JAR}" qore-avro-jar)
stage_jni_provider_jar(JasperReportsDataProvider "${JASPER_JAR}" qore-jasper-jar)
stage_jni_provider_jar(FlywayDataProvider "${FLYWAY_JAR}" qore-flyway-jar)
stage_jni_provider_jar(TikaDataProvider "${TIKA_JAR}" qore-tika-jar)
stage_jni_provider_jar(JdbcDataProvider "${JDBC_DP_JAR}" qore-jdbc-dp-jar)
stage_jni_provider_jar(CamelDataProvider "${CAMEL_JAR}" qore-camel-jar)
stage_jni_provider_jar(OpcUaAddressSpace "${OPCUA_ADDRESS_SPACE_JAR}" qore-opcua-address-space-jar)
stage_jni_provider_jar(OpcUaDataProvider "${OPCUA_JAR}" qore-opcua-jar)

# orders <module>-qmod after the given targets (staged JARs, sibling qmods) and, with a Qore that compiles the .qmod
# in <module>-qmod-main and checks optional modules in <module>-qmod-optional-check (qore#9306), those targets after
# the staged JARs; a sibling's <sibling>-qmod is left to <module>-qmod there, since QoreMacros already orders the
# compile after <sibling>-qmod-main and <sibling>-qmod would also wait for the sibling's optional-module variants
function(add_jni_qlib_jar_dependency _module)
    foreach(_suffix IN ITEMS -qmod -qmod-main -qmod-optional-check)
        if (TARGET ${_module}${_suffix})
            foreach(_dep IN LISTS ARGN)
                if (NOT TARGET ${_dep})
                    continue()
                endif()
                if (NOT _suffix STREQUAL "-qmod" AND _dep MATCHES "-qmod$")
                    continue()
                endif()
                add_dependencies(${_module}${_suffix} ${_dep})
            endforeach()
        endif()
    endforeach()
endfunction()

add_jni_qlib_jar_dependency(ExcelDataProvider stage-jni-jar-ExcelDataProvider)
add_jni_qlib_jar_dependency(KafkaDataProvider stage-jni-jar-KafkaDataProvider)
add_jni_qlib_jar_dependency(WordDataProvider stage-jni-jar-WordDataProvider stage-jni-jar-ExcelDataProvider ExcelDataProvider-qmod)
add_jni_qlib_jar_dependency(VisioDataProvider stage-jni-jar-VisioDataProvider stage-jni-jar-ExcelDataProvider ExcelDataProvider-qmod)
add_jni_qlib_jar_dependency(AccessDataProvider stage-jni-jar-AccessDataProvider)
add_jni_qlib_jar_dependency(EmailDataProvider stage-jni-jar-EmailDataProvider stage-jni-jar-ExcelDataProvider ExcelDataProvider-qmod)
add_jni_qlib_jar_dependency(PowerPointDataProvider stage-jni-jar-PowerPointDataProvider stage-jni-jar-ExcelDataProvider ExcelDataProvider-qmod)
add_jni_qlib_jar_dependency(OdsDataProvider stage-jni-jar-OdsDataProvider)
add_jni_qlib_jar_dependency(OdtDataProvider stage-jni-jar-OdtDataProvider stage-jni-jar-OdsDataProvider OdsDataProvider-qmod)
add_jni_qlib_jar_dependency(OdpDataProvider stage-jni-jar-OdpDataProvider stage-jni-jar-OdsDataProvider OdsDataProvider-qmod)
# the spreadsheet bridge and provider use the Apache POI jars of ExcelDataProvider and the spreadsheet jar
add_jni_qlib_jar_dependency(SpreadsheetJavaBridge stage-jni-jar-SpreadsheetDataProvider stage-jni-jar-ExcelDataProvider
    ExcelDataProvider-qmod)
add_jni_qlib_jar_dependency(SpreadsheetDataProvider stage-jni-jar-SpreadsheetDataProvider stage-jni-jar-ExcelDataProvider
    ExcelDataProvider-qmod SpreadsheetJavaBridge-qmod)
add_jni_qlib_jar_dependency(VcfDataProvider stage-jni-jar-VcfDataProvider)
add_jni_qlib_jar_dependency(IcsDataProvider stage-jni-jar-IcsDataProvider)
add_jni_qlib_jar_dependency(AvroDataProvider stage-jni-jar-AvroDataProvider)
add_jni_qlib_jar_dependency(JasperReportsDataProvider stage-jni-jar-JasperReportsDataProvider)
add_jni_qlib_jar_dependency(FlywayDataProvider stage-jni-jar-FlywayDataProvider)
add_jni_qlib_jar_dependency(TikaDataProvider stage-jni-jar-TikaDataProvider)
add_jni_qlib_jar_dependency(JdbcDataProvider stage-jni-jar-JdbcDataProvider)
add_jni_qlib_jar_dependency(CamelDataProvider stage-jni-jar-CamelDataProvider)
add_jni_qlib_jar_dependency(OpcUaAddressSpace stage-jni-jar-OpcUaAddressSpace)
add_jni_qlib_jar_dependency(OpcUaDataProvider stage-jni-jar-OpcUaDataProvider stage-jni-jar-OpcUaAddressSpace
    OpcUaAddressSpace-qmod)

add_custom_target(stage-jni-qlib ALL DEPENDS ${_jni_staged_source_outputs} ${_jni_staged_jar_targets})

qore_finalize_java_provider_profiles()

qore_dist(${PROJECT_VERSION})

# install qpp metadata files
if (COMMAND qore_install_qpp_metadata)
    qore_install_qpp_metadata(${module_name} ${QPP_META_SRC})
else()
    install(FILES ${QPP_META_SRC}
            DESTINATION ${CMAKE_INSTALL_DATADIR}/qore/metadata)
endif()

qore_config_info()

if (DOXYGEN_FOUND)
    qore_wrap_dox(QORE_DOX_SRC ${QORE_DOX_TMPL_SRC})
    add_custom_target(QORE_MOD_DOX_FILES DEPENDS ${QORE_DOX_SRC})
    add_dependencies(docs-module QORE_MOD_DOX_FILES)
    if (COMMAND qore_binary_module_two_phase_docs)
        set(_jni_doc_modules "")
        foreach(_jni_module IN LISTS QMOD)
            get_filename_component(_jni_module_name "${_jni_module}" NAME)
            list(APPEND _jni_doc_modules "${_jni_module_name}")
        endforeach()
        qore_binary_module_two_phase_docs(${module_name} "${_jni_doc_modules}")
    endif()
    if (QORE_JNI_STRICT_DOCS)
        file(GLOB _jni_doxyfiles "${CMAKE_BINARY_DIR}/doxygen/Doxyfile.*")
        if (EXISTS "${CMAKE_BINARY_DIR}/Doxyfile.final")
            list(APPEND _jni_doxyfiles "${CMAKE_BINARY_DIR}/Doxyfile.final")
        else()
            list(APPEND _jni_doxyfiles "${CMAKE_BINARY_DIR}/Doxyfile")
        endif()
        foreach(_jni_doxyfile IN LISTS _jni_doxyfiles)
            file(APPEND "${_jni_doxyfile}" "\nWARN_AS_ERROR = FAIL_ON_WARNINGS\n")
        endforeach()
    endif()
endif()

# C++ regression test for the NativeCleanup foreign-thread deref crash: a Qore
# value deref'd on a thread with no Qore thread context (as the NativeCleanup
# daemon thread does in native_cleanup_dispatch()) must not crash.  See
# src/Globals.cpp (QoreForeignThreadHelper).
enable_testing()
if(TARGET qore-log4q)
    set(_log4q_cp "${CMAKE_CURRENT_BINARY_DIR}/qore-log4q-test.jar" "${CMAKE_CURRENT_BINARY_DIR}/qore-log4q.jar"
        "${LOG4Q_LOG4J_CORE_JAR}" "${LOG4Q_LOG4J_API_JAR}")
    set(_log4q_java_cp ${_log4q_cp} "${CMAKE_CURRENT_BINARY_DIR}/qore-jni.jar")
    if(WIN32)
        set(_log4q_sep ";")
    else()
        set(_log4q_sep ":")
        string(REPLACE ";" ":" _log4q_java_cp "${_log4q_java_cp}")
        string(REPLACE ";" ":" _log4q_cp "${_log4q_cp}")
    endif()
    # the AOT-compiled Log4q first, then the module path of the build's scripts (cmake/QoreBuildModulePath.cmake):
    # this build's jni module and the found Qore's modules
    set(_log4q_module_env ${QORE_JNI_BUILD_MODULE_ENV})
    list(TRANSFORM _log4q_module_env REPLACE "^QORE_MODULE_DIR="
        "QORE_MODULE_DIR=${CMAKE_CURRENT_BINARY_DIR}/qlib-qmod/Log4q${_log4q_sep}")
    add_test(NAME log4q_java_caller COMMAND ${CMAKE_COMMAND} -E env "QORE_LIBRARY=${QORE_LIBRARY}"
        ${_log4q_module_env} ${Java_JAVA_EXECUTABLE} --enable-native-access=ALL-UNNAMED
        -Djava.system.class.loader=org.qore.jni.QoreURLClassLoader -cp "${_log4q_java_cp}"
        org.qore.log4q.test.Log4qJavaCaller)
    set_tests_properties(log4q_java_caller PROPERTIES TIMEOUT 60)
    add_test(NAME log4q_lifecycle COMMAND ${Java_JAVA_EXECUTABLE} -cp "${_log4q_cp}"
        org.qore.log4q.test.Log4qLifecycleTest)
    set_tests_properties(log4q_lifecycle PROPERTIES TIMEOUT 30)
    add_test(NAME log4q_forwarding COMMAND ${CMAKE_COMMAND} -E env "QORE_JNI_CLASSPATH=${_log4q_cp}"
        ${_log4q_module_env} ${QORE_EXECUTABLE} -DLOG4Q_TEST_AOT
        ${CMAKE_CURRENT_SOURCE_DIR}/test/log4q/forwarding.qtest)
    set_tests_properties(log4q_forwarding PROPERTIES TIMEOUT 60)
    # the sandbox cases with the AOT-compiled module (qore#8888)
    add_test(NAME log4q_sandboxed COMMAND ${CMAKE_COMMAND} -E env "QORE_JNI_CLASSPATH=${_log4q_cp}"
        ${_log4q_module_env} ${QORE_EXECUTABLE} --enable-debug -DLOG4Q_TEST_AOT
        ${CMAKE_CURRENT_SOURCE_DIR}/test/log4q/sandboxed.qtest)
    set_tests_properties(log4q_sandboxed PROPERTIES TIMEOUT 120)
    # registrations still attached when the process ends, with the AOT-compiled module (qore#8888)
    add_test(NAME log4q_shutdown COMMAND ${CMAKE_COMMAND} -E env "QORE_JNI_CLASSPATH=${_log4q_cp}"
        ${_log4q_module_env} ${QORE_EXECUTABLE} --enable-debug -DLOG4Q_TEST_AOT
        ${CMAKE_CURRENT_SOURCE_DIR}/test/log4q/shutdown.qtest)
    set_tests_properties(log4q_shutdown PROPERTIES TIMEOUT 300)
endif()
add_test(NAME java_public_method_access COMMAND ${Java_JAVA_EXECUTABLE}
    -cp ${CMAKE_CURRENT_BINARY_DIR}/qore-jni.jar:${CMAKE_CURRENT_BINARY_DIR}/qore-jni-test.jar
    JavaMethodAccessTest)
set_tests_properties(java_public_method_access PROPERTIES TIMEOUT 30)
add_test(NAME qore_public_method_access COMMAND ${QORE_JNI_RUN_QORE}
    -b --enable-debug ${CMAKE_SOURCE_DIR}/test/JniPublicInterfaceMethod.qtest)
set_tests_properties(qore_public_method_access PROPERTIES TIMEOUT 30)
add_test(NAME make_inc_reproducibility COMMAND ${CMAKE_COMMAND} -E env ${QORE_JNI_BUILD_MODULE_ENV}
    ${QORE_JAVA_PROVIDER_PYTHON}
    ${CMAKE_SOURCE_DIR}/test/test-make-inc.py
    --qore ${QORE_EXECUTABLE} --make-inc ${CMAKE_SOURCE_DIR}/make-inc)
set_tests_properties(make_inc_reproducibility PROPERTIES TIMEOUT 120)
add_test(NAME make_jar COMMAND ${CMAKE_COMMAND} -E env ${QORE_JNI_BUILD_MODULE_ENV}
    ${QORE_JAVA_PROVIDER_PYTHON}
    ${CMAKE_SOURCE_DIR}/test/test-make-jar.py
    --qore ${QORE_EXECUTABLE} --source ${CMAKE_SOURCE_DIR} --jar ${Java_JAR_EXECUTABLE})
set_tests_properties(make_jar PROPERTIES TIMEOUT 120)
add_test(NAME jni_native_catch COMMAND ${QORE_JAVA_PROVIDER_PYTHON}
    ${CMAKE_SOURCE_DIR}/test/test-jni-native-catch.py ${CMAKE_SOURCE_DIR})
set_tests_properties(jni_native_catch PROPERTIES TIMEOUT 30)
# the bundled Paho client queues an acknowledgment only while it is connected, with the locks that make it atomic
# with a disconnect (qore#9471, qore#9551); a static check of its classes, as the race cannot be tested
# deterministically (see the test)
add_test(NAME paho_ack_locking COMMAND ${QORE_JAVA_PROVIDER_PYTHON}
    ${CMAKE_SOURCE_DIR}/test/test-paho-ack-locking.py
    --jar ${CMAKE_SOURCE_DIR}/qlib/MqttDataProvider/jar/org.eclipse.paho.mqttv5.client-1.2.5-qore1.jar
    --javac ${Java_JAVAC_EXECUTABLE})
set_tests_properties(paho_ack_locking PROPERTIES TIMEOUT 60)
# sandboxed code can use the OpcUaAddressSpace module, so its jar has no class that connects or opens files (qore#10252)
add_test(NAME opcua_address_space_jar COMMAND ${QORE_JAVA_PROVIDER_PYTHON}
    ${CMAKE_SOURCE_DIR}/test/test-opcua-address-space-jar.py ${OPCUA_ADDRESS_SPACE_JAR})
add_test(NAME opcua_address_space_jar_check COMMAND ${QORE_JAVA_PROVIDER_PYTHON}
    ${CMAKE_SOURCE_DIR}/test/test-opcua-address-space-jar.py --self-test)
set_tests_properties(opcua_address_space_jar opcua_address_space_jar_check PROPERTIES TIMEOUT 30)
add_test(NAME headless_class_import COMMAND ${QORE_JAVA_PROVIDER_PYTHON}
    ${CMAKE_SOURCE_DIR}/test/test-headless-class-import.py
    --qore ${QORE_EXECUTABLE} --module $<TARGET_FILE:jni>)
set_tests_properties(headless_class_import PROPERTIES TIMEOUT 40)
add_test(NAME native_cleanup_shutdown COMMAND ${QORE_JAVA_PROVIDER_PYTHON}
    ${CMAKE_SOURCE_DIR}/test/test-native-cleanup-shutdown.py
    --qore ${QORE_EXECUTABLE} --module $<TARGET_FILE:jni>)
set_tests_properties(native_cleanup_shutdown PROPERTIES TIMEOUT 40)
add_test(NAME global_context_teardown COMMAND ${QORE_JAVA_PROVIDER_PYTHON}
    ${CMAKE_SOURCE_DIR}/test/test-global-context-teardown.py
    --qore ${QORE_EXECUTABLE} --module $<TARGET_FILE:jni>)
set_tests_properties(global_context_teardown PROPERTIES TIMEOUT 70)
foreach(_cleanup_case IN ITEMS empty live claim_race registration_race)
    add_test(NAME native_cleanup_${_cleanup_case} COMMAND ${Java_JAVA_EXECUTABLE}
        -cp ${CMAKE_CURRENT_BINARY_DIR}/qore-jni.jar:${CMAKE_CURRENT_BINARY_DIR}/qore-jni-test.jar
        org.qore.jni.NativeCleanupLifecycleTest ${_cleanup_case})
    set_tests_properties(native_cleanup_${_cleanup_case} PROPERTIES TIMEOUT 30)
endforeach()
find_package(Threads REQUIRED)
add_executable(generated_binding_registry test/generated_binding_registry.cpp src/GeneratedBinding.cpp)
target_include_directories(generated_binding_registry PRIVATE ${QORE_INCLUDE_DIRS} ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(generated_binding_registry ${QORE_LIBRARY} Threads::Threads)
add_test(NAME generated_binding_registry COMMAND generated_binding_registry)
set_tests_properties(generated_binding_registry PROPERTIES TIMEOUT 30)
add_executable(jni_handle_registry test/jni_handle_registry.cpp src/JniHandleRegistry.cpp)
target_include_directories(jni_handle_registry PRIVATE ${QORE_INCLUDE_DIRS} ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(jni_handle_registry ${QORE_LIBRARY} Threads::Threads)
add_test(NAME jni_handle_registry COMMAND jni_handle_registry)
set_tests_properties(jni_handle_registry PROPERTIES TIMEOUT 60)
add_executable(foreign_thread_deref_crash test/foreign_thread_deref_crash.cpp)
target_include_directories(foreign_thread_deref_crash PRIVATE ${QORE_INCLUDE_DIRS})
target_link_libraries(foreign_thread_deref_crash ${QORE_LIBRARY} Threads::Threads)
add_test(NAME foreign_thread_deref_crash COMMAND foreign_thread_deref_crash)
add_test(NAME jvm_primary_reaper_exit COMMAND ${CMAKE_COMMAND} -E env
    QORE_LIBRARY=${QORE_LIBRARY}
    QORE_MODULE_DIR=${CMAKE_CURRENT_BINARY_DIR}
    ${Java_JAVA_EXECUTABLE}
    --enable-native-access=ALL-UNNAMED
    -Djava.system.class.loader=org.qore.jni.QoreURLClassLoader
    -cp ${CMAKE_CURRENT_BINARY_DIR}/qore-jni.jar:${CMAKE_CURRENT_BINARY_DIR}/qore-jni-test.jar
    org.qore.jni.test.JvmPrimaryReaperExit)
set_tests_properties(jvm_primary_reaper_exit PROPERTIES TIMEOUT 10)
add_test(NAME jvm_primary_sandbox_trust COMMAND ${CMAKE_COMMAND} -E env
    QORE_LIBRARY=${QORE_LIBRARY}
    QORE_MODULE_DIR=${CMAKE_CURRENT_BINARY_DIR}
    ${Java_JAVA_EXECUTABLE}
    --enable-native-access=ALL-UNNAMED
    -Djava.system.class.loader=org.qore.jni.QoreURLClassLoader
    -cp ${CMAKE_CURRENT_BINARY_DIR}/qore-jni.jar:${CMAKE_CURRENT_BINARY_DIR}/qore-jni-test.jar
    org.qore.jni.test.JvmPrimarySandboxTrust)
set_tests_properties(jvm_primary_sandbox_trust PROPERTIES TIMEOUT 30)
add_test(NAME jvm_primary_new_class_loader COMMAND ${CMAKE_COMMAND} -E env
    QORE_LIBRARY=${QORE_LIBRARY}
    QORE_MODULE_DIR=${CMAKE_CURRENT_BINARY_DIR}
    ${Java_JAVA_EXECUTABLE}
    --enable-native-access=ALL-UNNAMED
    -Djava.system.class.loader=org.qore.jni.QoreURLClassLoader
    -cp ${CMAKE_CURRENT_BINARY_DIR}/qore-jni.jar:${CMAKE_CURRENT_BINARY_DIR}/qore-jni-test.jar
    org.qore.jni.test.JvmPrimarySandboxTrust new-loader)
set_tests_properties(jvm_primary_new_class_loader PROPERTIES TIMEOUT 30)
add_test(NAME jvm_primary_close_after_shutdown COMMAND ${CMAKE_COMMAND} -E env
    QORE_LIBRARY=${QORE_LIBRARY}
    QORE_MODULE_DIR=${CMAKE_CURRENT_BINARY_DIR}
    ${Java_JAVA_EXECUTABLE}
    --enable-native-access=ALL-UNNAMED
    -Djava.system.class.loader=org.qore.jni.QoreURLClassLoader
    -cp ${CMAKE_CURRENT_BINARY_DIR}/qore-jni.jar:${CMAKE_CURRENT_BINARY_DIR}/qore-jni-test.jar
    org.qore.jni.test.JvmPrimarySandboxTrust close-after-shutdown)
set_tests_properties(jvm_primary_close_after_shutdown PROPERTIES TIMEOUT 30)
add_test(NAME jvm_primary_close_during_shutdown COMMAND ${CMAKE_COMMAND} -E env
    QORE_LIBRARY=${QORE_LIBRARY}
    QORE_MODULE_DIR=${CMAKE_CURRENT_BINARY_DIR}
    ${Java_JAVA_EXECUTABLE}
    --enable-native-access=ALL-UNNAMED
    -Djava.system.class.loader=org.qore.jni.QoreURLClassLoader
    -cp ${CMAKE_CURRENT_BINARY_DIR}/qore-jni.jar:${CMAKE_CURRENT_BINARY_DIR}/qore-jni-test.jar
    org.qore.jni.test.JvmPrimarySandboxTrust close-during-shutdown)
set_tests_properties(jvm_primary_close_during_shutdown PROPERTIES TIMEOUT 30)
# Kotlin scripts in a JVM-primary process: without the Kotlin scripting JARs, the test is not registered, except in CI,
# where it fails
set(JVM_PRIMARY_KOTLIN_CP "")
foreach(kotlin_dir "$ENV{KOTLIN_SCRIPTING_JARS}" "$ENV{KOTLIN_HOME}/lib/scripting"
        "/usr/share/qore/java/kotlin/lib/scripting" "/opt/kotlin/lib/scripting")
    file(GLOB kotlin_jsr223 "${kotlin_dir}/kotlin-scripting-jsr223*.jar")
    if(kotlin_jsr223)
        file(GLOB kotlin_jars "${kotlin_dir}/*.jar")
        get_filename_component(kotlin_lib "${kotlin_dir}" DIRECTORY)
        foreach(kotlin_jar kotlin-stdlib.jar kotlin-reflect.jar)
            if(EXISTS "${kotlin_lib}/${kotlin_jar}")
                list(APPEND kotlin_jars "${kotlin_lib}/${kotlin_jar}")
            endif()
        endforeach()
        string(REPLACE ";" ":" JVM_PRIMARY_KOTLIN_CP "${kotlin_jars}")
        break()
    endif()
endforeach()
if(JVM_PRIMARY_KOTLIN_CP)
    add_test(NAME jvm_primary_kotlin_script COMMAND ${CMAKE_COMMAND} -E env
        QORE_LIBRARY=${QORE_LIBRARY}
        QORE_MODULE_DIR=${CMAKE_CURRENT_BINARY_DIR}
        ${Java_JAVA_EXECUTABLE}
        --enable-native-access=ALL-UNNAMED
        -Djava.system.class.loader=org.qore.jni.QoreURLClassLoader
        -cp ${CMAKE_CURRENT_BINARY_DIR}/qore-jni.jar:${CMAKE_CURRENT_BINARY_DIR}/qore-jni-test.jar:${JVM_PRIMARY_KOTLIN_CP}
        org.qore.jni.test.JvmPrimarySandboxTrust kotlin)
    set_tests_properties(jvm_primary_kotlin_script PROPERTIES TIMEOUT 120)
elseif(DEFINED ENV{CI})
    add_test(NAME jvm_primary_kotlin_script COMMAND ${CMAKE_COMMAND} -E false)
endif()
# the scheduled comparison of the shipped Java libraries with Maven Central and osv.dev, with a service on 127.0.0.1
add_test(NAME java_dependency_check COMMAND ${QORE_JAVA_PROVIDER_PYTHON}
    ${CMAKE_SOURCE_DIR}/test/test-java-dependency-check.py ${CMAKE_SOURCE_DIR})
set_tests_properties(java_dependency_check PROPERTIES TIMEOUT 120)
# the copies of the files that several modules have
add_test(NAME shared_module_files COMMAND ${QORE_JAVA_PROVIDER_PYTHON}
    ${CMAKE_SOURCE_DIR}/test/test-shared-module-files.py ${CMAKE_SOURCE_DIR})
# the decision of a develop pipeline that a tree was tested already, with a service on 127.0.0.1
add_test(NAME tree_already_tested COMMAND ${QORE_JAVA_PROVIDER_PYTHON}
    ${CMAKE_SOURCE_DIR}/test/docker_test/test_tree_already_tested.py)
set_tests_properties(tree_already_tested PROPERTIES TIMEOUT 120)
add_test(NAME java_provider_profile_validator
    COMMAND ${QORE_JAVA_PROVIDER_PYTHON}
        ${CMAKE_SOURCE_DIR}/test/test-java-provider-profiles.py
        ${CMAKE_SOURCE_DIR}/test/docker_test/validate-java-provider-profiles.py)
add_test(NAME java_provider_profile_build
    COMMAND ${QORE_JAVA_PROVIDER_PYTHON}
        ${CMAKE_SOURCE_DIR}/test/test-java-provider-profile-build.py
        ${CMAKE_SOURCE_DIR} ${CMAKE_COMMAND})
foreach(_java_profile_boundary_case IN ITEMS undeclared duplicate)
    add_test(NAME java_provider_profile_${_java_profile_boundary_case}
        COMMAND ${CMAKE_COMMAND}
            -DCASE=${_java_profile_boundary_case}
            -DHELPER=${CMAKE_SOURCE_DIR}/cmake/JavaProviderProfiles.cmake
            -DWORK=${CMAKE_CURRENT_BINARY_DIR}/java-provider-profile-${_java_profile_boundary_case}
            -P ${CMAKE_SOURCE_DIR}/test/test-java-provider-profile-boundary.cmake)
endforeach()
# the Qore build tree selected with QORE_GIT_ROOT stays selected when the tree reconfigures without it (qore#8631)
add_test(NAME qore_dir_from_git_root
    COMMAND ${CMAKE_COMMAND}
        -DHELPER=${CMAKE_SOURCE_DIR}/cmake/QoreDirFromGitRoot.cmake
        -DWORK=${CMAKE_CURRENT_BINARY_DIR}/qore-dir-from-git-root
        -P ${CMAKE_SOURCE_DIR}/test/test-qore-dir-from-git-root.cmake)
# the build scripts and module-loading ctests use a selected Qore build tree's modules, not the install prefix (qore#8664)
add_test(NAME qore_build_module_path
    COMMAND ${CMAKE_COMMAND}
        -DHELPER=${CMAKE_SOURCE_DIR}/cmake/QoreBuildModulePath.cmake
        -DQORE_EXECUTABLE=${QORE_EXECUTABLE}
        -DWORK=${CMAKE_CURRENT_BINARY_DIR}/qore-build-module-path
        -P ${CMAKE_SOURCE_DIR}/test/test-qore-build-module-path.cmake)
add_test(NAME java_provider_profile_installed_jars
    COMMAND ${CMAKE_COMMAND}
        -DHELPERS=${CMAKE_SOURCE_DIR}/cmake
        -DWORK=${CMAKE_CURRENT_BINARY_DIR}/installed-provider-jars-test
        -P ${CMAKE_SOURCE_DIR}/test/test-installed-provider-jars.cmake)
# stale generated provider jars in the source qlib/ are moved into the build tree only when that is safe, and the
# configure fails on the others (qore#9532)
add_test(NAME stale_source_jars
    COMMAND ${CMAKE_COMMAND}
        -DHELPER=${CMAKE_SOURCE_DIR}/cmake/QoreJniStaleSourceJars.cmake
        -DWORK=${CMAKE_CURRENT_BINARY_DIR}/stale-source-jars-test
        -P ${CMAKE_SOURCE_DIR}/test/test-stale-source-jars.cmake)
# the test needs CMake 3.21 (file(RENAME ... RESULT)), and says that it is skipped with an older one
set_tests_properties(stale_source_jars PROPERTIES SKIP_REGULAR_EXPRESSION "QORE_JNI_TEST_SKIPPED")
# a configure as root in a tree of another user, and a build by a user who does not own every file of the tree, fail
# early (qore#9532)
add_test(NAME build_tree_owner
    COMMAND ${CMAKE_COMMAND}
        -DHELPER=${CMAKE_SOURCE_DIR}/cmake/QoreJniBuildOwner.cmake
        -DWORK=${CMAKE_CURRENT_BINARY_DIR}/build-tree-owner-test
        -P ${CMAKE_SOURCE_DIR}/test/test-build-tree-owner.cmake)
# a build step run as root in a build tree that another user owns fails, but an install of an up-to-date tree works;
# with a fake "id", in small projects of each generator found (qore#9532)
add_test(NAME root_build_guard
    COMMAND ${CMAKE_COMMAND}
        -DHELPER=${CMAKE_SOURCE_DIR}/cmake/QoreJniBuildOwner.cmake
        -DGUARD=${CMAKE_SOURCE_DIR}/cmake/qore-jni-root-build-guard.sh
        -DWORK=${CMAKE_CURRENT_BINARY_DIR}/root-build-guard-test
        -P ${CMAKE_SOURCE_DIR}/test/test-root-build-guard.cmake)
# the list of the files of qore-jni-qore.jar is sorted (qore#9532)
add_test(NAME jar_file_list
    COMMAND ${CMAKE_COMMAND}
        -DHELPER=${CMAKE_SOURCE_DIR}/cmake/QoreJniJarFileList.cmake
        -DWORK=${CMAKE_CURRENT_BINARY_DIR}/jar-file-list-test
        -DJAR=${Java_JAR_EXECUTABLE}
        -P ${CMAKE_SOURCE_DIR}/test/test-jar-file-list.cmake)
# the org/ classes of an earlier build are removed from the build directory only (qore#9532)
add_test(NAME build_dir_classes
    COMMAND ${CMAKE_COMMAND}
        -DHELPER=${CMAKE_SOURCE_DIR}/cmake/QoreJniBuildDirClasses.cmake
        -DWORK=${CMAKE_CURRENT_BINARY_DIR}/build-dir-classes-test
        -P ${CMAKE_SOURCE_DIR}/test/test-build-dir-classes.cmake)
# every Java provider's .qmod compile is ordered after the targets that write its generated JARs (qore#9306)
add_test(NAME jni_qlib_jar_dependencies
    COMMAND ${CMAKE_COMMAND}
        -DPROJECT_LISTS=${CMAKE_SOURCE_DIR}/CMakeLists.txt
        -DQLIB_DIR=${CMAKE_SOURCE_DIR}/qlib
        -DBUILD_DIR=${CMAKE_BINARY_DIR}
        "-DGENERATOR=${CMAKE_GENERATOR}"
        -P ${CMAKE_SOURCE_DIR}/test/test-jni-qlib-jar-dependencies.cmake)

# Keep this after every install rule so a failed catalog, profile or metadata
# install leaves the previous JARs and ownership record available for retry.
qore_jni_finalize_jar_install()
