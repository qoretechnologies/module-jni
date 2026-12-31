//--------------------------------------------------------------------*- C++ -*-
//
//  Qore Programming Language
//
//  Copyright (C) 2016 - 2026 Qore Technologies, s.r.o.
//
//  Permission is hereby granted, free of charge, to any person obtaining a
//  copy of this software and associated documentation files (the "Software"),
//  to deal in the Software without restriction, including without limitation
//  the rights to use, copy, modify, merge, publish, distribute, sublicense,
//  and/or sell copies of the Software, and to permit persons to whom the
//  Software is furnished to do so, subject to the following conditions:
//
//  The above copyright notice and this permission notice shall be included in
//  all copies or substantial portions of the Software.
//
//  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
//  IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
//  FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
//  AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
//  LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
//  FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
//  DEALINGS IN THE SOFTWARE.
//
//------------------------------------------------------------------------------
///
/// \file
/// \brief TODO file description
///
//------------------------------------------------------------------------------

#include "Globals.h"
#include "Env.h"
#include "Dispatcher.h"
#include "InvocationHandler.h"
#include "Utf8String.h"
#include "Array.h"
#include "QoreToJava.h"
#include "QoreJniClassMap.h"
#include "GeneratedBinding.h"
#include "JavaSandbox.h"
#include "ql_jni_debug.h"

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <future>
#include <mutex>
#include <set>
#include <new>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <unistd.h>

#include <qore/ModuleManager.h>

#include <bzlib.h>
#include <dlfcn.h>
#include <mutex>
#include <optional>
#include <string>
#include <stdexcept>

namespace jni {

// Qore initialization flag
bool jni_qore_init = false;
bool jni_qore_init_done = false;

std::unique_ptr<QoreProgramHelper> Globals::qph;

ExceptionSink& Globals::getGlobalXsink() {
    // deliberately never destroyed (see the declaration)
    static ExceptionSink* xsink = new ExceptionSink;
    return *xsink;
}

bool Globals::already_initialized = false;
std::atomic<bool> Globals::jni_shutting_down{false};
std::atomic<QoreProgram*> Globals::context_pgm{nullptr};
std::atomic<bool> Globals::shutdown_gate_closing{false};
std::atomic<int> Globals::context_holders{0};
// the number of JniContextProgramHolder objects that hold the global context Program in this thread
static thread_local int context_holders_in_thread = 0;
#ifdef DEBUG
std::atomic<int> Globals::dbg_context_programs_created{0};
std::atomic<int> Globals::dbg_context_programs_deleted{0};
#endif

GlobalReference<jobject> Globals::syscl;
bool Globals::bootstrap = false;

GlobalReference<jclass> Globals::classPrimitiveVoid;
GlobalReference<jclass> Globals::classPrimitiveBoolean;
GlobalReference<jclass> Globals::classPrimitiveByte;
GlobalReference<jclass> Globals::classPrimitiveChar;
GlobalReference<jclass> Globals::classPrimitiveShort;
GlobalReference<jclass> Globals::classPrimitiveInt;
GlobalReference<jclass> Globals::classPrimitiveLong;
GlobalReference<jclass> Globals::classPrimitiveFloat;
GlobalReference<jclass> Globals::classPrimitiveDouble;
GlobalReference<jclass> Globals::arrayClassByte;
GlobalReference<jclass> Globals::arrayClassObject;

GlobalReference<jclass> Globals::classSystem;
jmethodID Globals::methodSystemSetProperty;
jmethodID Globals::methodSystemGetProperty;
jmethodID Globals::methodSystemGC;

GlobalReference<jclass> Globals::classObject;
jmethodID Globals::methodObjectClone;
jmethodID Globals::methodObjectGetClass;
jmethodID Globals::methodObjectEquals;
jmethodID Globals::methodObjectHashCode;
jmethodID Globals::methodObjectToString;

GlobalReference<jclass> Globals::classClass;
jmethodID Globals::methodClassIsArray;
jmethodID Globals::methodClassIsInterface;
jmethodID Globals::methodClassGetComponentType;
jmethodID Globals::methodClassGetClassLoader;
jmethodID Globals::methodClassGetName;
jmethodID Globals::methodClassGetDeclaredFields;
jmethodID Globals::methodClassGetSuperClass;
jmethodID Globals::methodClassGetInterfaces;
jmethodID Globals::methodClassGetDeclaredConstructors;
jmethodID Globals::methodClassGetDeclaredConstructor;
jmethodID Globals::methodClassGetModifiers;
jmethodID Globals::methodClassIsPrimitive;
jmethodID Globals::methodClassGetDeclaredMethods;
jmethodID Globals::methodClassGetMethods;
jmethodID Globals::methodClassGetCanonicalName;
jmethodID Globals::methodClassGetDeclaredField;
jmethodID Globals::methodClassIsAssignableFrom;
jmethodID Globals::methodClassGetMethod;

GlobalReference<jclass> Globals::classThrowable;
std::atomic<jclass> Globals::classError{nullptr};
std::atomic<jclass> Globals::classRuntimeException{nullptr};
std::atomic<jclass> Globals::classOutOfMemoryError{nullptr};
std::atomic<jclass> Globals::classClassNotFoundException{nullptr};
jmethodID Globals::methodThrowableGetMessage;
jmethodID Globals::methodThrowableGetStackTrace;
jmethodID Globals::methodThrowableGetCause;

GlobalReference<jclass> Globals::classStackTraceElement;
jmethodID Globals::methodStackTraceElementGetClassName;
jmethodID Globals::methodStackTraceElementGetFileName;
jmethodID Globals::methodStackTraceElementGetLineNumber;
jmethodID Globals::methodStackTraceElementGetMethodName;
jmethodID Globals::methodStackTraceElementIsNativeMethod;

GlobalReference<jclass> Globals::classString;

GlobalReference<jclass> Globals::classField;
jmethodID Globals::methodFieldGetDeclaringClass;
jmethodID Globals::methodFieldGetType;
jmethodID Globals::methodFieldGetModifiers;
jmethodID Globals::methodFieldGetName;
jmethodID Globals::methodFieldGet;
jmethodID Globals::methodFieldGetLong;
jmethodID Globals::methodFieldSetAccessible;

GlobalReference<jclass> Globals::classMethod;
jmethodID Globals::methodMethodGetReturnType;
jmethodID Globals::methodMethodGetParameterTypes;
jmethodID Globals::methodMethodGetDeclaringClass;
jmethodID Globals::methodMethodGetModifiers;
jmethodID Globals::methodMethodIsVarArgs;
jmethodID Globals::methodMethodGetName;
jmethodID Globals::methodMethodToGenericString;

GlobalReference<jclass> Globals::classConstructor;
jmethodID Globals::methodConstructorGetParameterTypes;
jmethodID Globals::methodConstructorToString;
jmethodID Globals::methodConstructorGetModifiers;
jmethodID Globals::methodConstructorIsVarArgs;
jmethodID Globals::methodConstructorNewInstance;

GlobalReference<jclass> Globals::classQoreInvocationHandler;
jmethodID Globals::ctorQoreInvocationHandler;
jmethodID Globals::methodQoreInvocationHandlerDestroy;

GlobalReference<jclass> Globals::classQoreJavaApi;
GlobalReference<jclass> Globals::classQoreSandbox;
jmethodID Globals::methodQoreSandboxResolveClasspath;
jmethodID Globals::methodQoreSandboxExpandClasspath;
jmethodID Globals::methodQoreJavaApiGetStackTrace;
jmethodID Globals::methodQoreJavaApiGetDirectExecutor;
jmethodID Globals::methodQoreJavaApiGetStackProgramPtrs;
jmethodID Globals::methodQoreJavaApiSetOrigin;
jmethodID Globals::methodQoreJavaApiGetOrigin;
GlobalReference<jclass> Globals::classJavaCollectionTypes;
jmethodID Globals::methodJavaCollectionTypesIsStringKeyMap;
jmethodID Globals::methodJavaCollectionTypesMayBeListOrMap;
jmethodID Globals::methodJavaCollectionTypesGetDepth;
jmethodID Globals::methodJavaCollectionTypesGetAbstractImplementingDefaults;
jmethodID Globals::methodJavaCollectionTypesGetMinOverloadArities;

GlobalReference<jclass> Globals::classQoreExceptionWrapper;
jmethodID Globals::ctorQoreExceptionWrapper;
jmethodID Globals::methodQoreExceptionWrapperGet;

GlobalReference<jclass> Globals::classQoreException;
jmethodID Globals::methodQoreExceptionGetErr;
jmethodID Globals::methodQoreExceptionGetDesc;
jmethodID Globals::methodQoreExceptionGetArg;

GlobalReference<jclass> Globals::classQoreObjectBase;

GlobalReference<jclass> Globals::classQoreJavaClassBase;
jmethodID Globals::methodQoreObjectBaseGet;
jmethodID Globals::methodQoreObjectBaseEnterHandle;
jmethodID Globals::methodQoreObjectBaseExitHandle;

GlobalReference<jclass> Globals::classQoreObject;
jmethodID Globals::ctorQoreObject;

GlobalReference<jclass> Globals::classQoreClosure;
jmethodID Globals::ctorQoreClosure;
jmethodID Globals::methodQoreClosureGet;
jmethodID Globals::methodQoreClosureEnterHandle;
jmethodID Globals::methodQoreClosureExitHandle;

GlobalReference<jclass> Globals::classQoreObjectWrapper;

GlobalReference<jclass> Globals::classQoreClosureMarker;
GlobalReference<jclass> Globals::classQoreClosureMarkerImpl;

GlobalReference<jclass> Globals::classQoreJavaObjectPtr;
jmethodID Globals::ctorQoreJavaObjectPtr;

GlobalReference<jclass> Globals::classProxy;
jmethodID Globals::methodProxyNewProxyInstance;

GlobalReference<jclass> Globals::classClassLoader;
jmethodID Globals::methodClassLoaderLoadClass;
jmethodID Globals::methodClassLoaderGetUnnamedModule;

GlobalReference<jclass> Globals::classModule;
jmethodID Globals::methodClassGetModule;
jmethodID Globals::methodClassGetPackageName;
jmethodID Globals::methodModuleIsOpen;
GlobalReference<jobject> Globals::allUnnamedModule;
GlobalReference<jobject> Globals::platformClassLoader;

GlobalReference<jclass> Globals::classQoreURLClassLoader;
jmethodID Globals::ctorQoreURLClassLoader;
jmethodID Globals::methodQoreURLClassLoaderAddPath;
jmethodID Globals::methodQoreURLClassLoaderAddResolvedPath;
GlobalReference<jclass> Globals::classQoreURLClassLoaderResolvedClasspath;
jmethodID Globals::methodResolvedClasspathSize;
jmethodID Globals::methodResolvedClasspathEncodedPath;
jmethodID Globals::methodResolvedClasspathIsWildcardMatch;
jmethodID Globals::methodResolvedClasspathManifestReferrer;
jmethodID Globals::methodResolvedClasspathGivenEntry;
jmethodID Globals::methodResolvedClasspathRefusal;
jmethodID Globals::methodResolvedClasspathBindPolicy;
jmethodID Globals::methodQoreURLClassLoaderAddGlobalPath;
jmethodID Globals::methodQoreURLClassLoaderLoadClass;
jmethodID Globals::methodQoreURLClassLoaderLoadClassWithPtr;
jmethodID Globals::methodQoreURLClassLoaderLoadResolveClass;
jmethodID Globals::methodQoreURLClassLoaderSetContext;
jmethodID Globals::methodQoreURLClassLoaderGetProgramPtr;
jmethodID Globals::methodQoreURLClassLoaderAddPendingClass;
jmethodID Globals::methodQoreURLClassLoaderDefineResolveClass;
jmethodID Globals::methodQoreURLClassLoaderGetResolveClass;
jmethodID Globals::methodQoreURLClassLoaderClearCache;
jmethodID Globals::methodQoreURLClassLoaderDefineClassUnconditional;
jmethodID Globals::methodQoreURLClassLoaderGetPtr;
jmethodID Globals::methodQoreURLClassLoaderGetCurrent;
jmethodID Globals::methodQoreURLClassLoaderCheckInProgress;
jmethodID Globals::methodQoreURLClassLoaderClearProgramPtr;
jmethodID Globals::methodQoreURLClassLoaderClearContext;
jmethodID Globals::methodQoreURLClassLoaderIsClassOfDeletedProgram;
jmethodID Globals::methodQoreURLClassLoaderGetDeletedParentCount;
jmethodID Globals::methodQoreURLClassLoaderRegisterSharedDynamicClass;

GlobalReference<jclass> Globals::classJavaClassBuilder;
jmethodID Globals::methodJavaClassBuilderGetClassBuilder;
jmethodID Globals::methodJavaClassBuilderGetFunctionConstantClassBuilder;
jmethodID Globals::methodJavaClassBuilderAddFunction;
jmethodID Globals::methodJavaClassBuilderAddStaticField;
jmethodID Globals::methodJavaClassBuilderCreateStaticInitializer;
jmethodID Globals::methodJavaClassBuilderAddConstructor;
jmethodID Globals::methodJavaClassBuilderAddNormalMethod;
jmethodID Globals::methodJavaClassBuilderAddStaticMethod;
jmethodID Globals::methodJavaClassBuilderGetByteCodeFromBuilder;
jmethodID Globals::methodJavaClassBuilderGetTypeDescriptionCls;
jmethodID Globals::methodJavaClassBuilderGetTypeDescriptionStr;
jmethodID Globals::methodJavaClassBuilderGetTypeDescriptionGenericStr;
jmethodID Globals::methodJavaClassBuilderGetTypeVariable;
jmethodID Globals::methodJavaClassBuilderGetParameterizedType;
jmethodID Globals::methodJavaClassBuilderFindBaseClassMethodConflict;
jmethodID Globals::methodJavaClassBuilderGetOverridableMethods;
jmethodID Globals::methodJavaClassBuilderAddOverridingMethod;
jmethodID Globals::methodJavaClassBuilderIsFinalBaseClassMethod;

GlobalReference<jclass> Globals::classKotlinMetadataHelper;
jmethodID Globals::methodKotlinMetadataHelperIsKotlinClass;
jmethodID Globals::methodKotlinMetadataHelperGetKotlinKind;
jmethodID Globals::methodKotlinMetadataHelperIsCompanionObject;
jmethodID Globals::methodKotlinMetadataHelperIsDataClass;
jmethodID Globals::methodKotlinMetadataHelperIsFileFacade;
jmethodID Globals::methodKotlinMetadataHelperIsKotlinRuntimeAvailable;

GlobalReference<jclass> Globals::classKotlinScriptEngine;
jmethodID Globals::methodKotlinScriptEngineIsAvailable;
jmethodID Globals::methodKotlinScriptEngineGetInitError;
jmethodID Globals::methodKotlinScriptEngineEval;
jmethodID Globals::methodKotlinScriptEngineEvalWithBindings;
jmethodID Globals::methodKotlinScriptEngineRetryInit;

GlobalReference<jclass> Globals::classGraphicsEnvironment;
jmethodID Globals::methodGraphicsEnvironmentIsHeadless;

GlobalReference<jclass> Globals::classThread;
jmethodID Globals::methodThreadCurrentThread;
jmethodID Globals::methodThreadGetContextClassLoader;

GlobalReference<jclass> Globals::classHashMap;
GlobalReference<jclass> Globals::classHash;
jmethodID Globals::ctorHash;
jmethodID Globals::methodHashPut;

GlobalReference<jclass> Globals::classMap;
jmethodID Globals::methodMapEntrySet;

GlobalReference<jclass> Globals::classList;
jmethodID Globals::methodListSize;
jmethodID Globals::methodListGet;

GlobalReference<jclass> Globals::classArrayList;
jmethodID Globals::ctorArrayList;
jmethodID Globals::methodArrayListAdd;
jmethodID Globals::methodArrayListGet;
jmethodID Globals::methodArrayListRemove;
jmethodID Globals::methodArrayListSize;
jmethodID Globals::methodArrayListToArray;

GlobalReference<jclass> Globals::classSet;
jmethodID Globals::methodSetIterator;

GlobalReference<jclass> Globals::classEntry;
jmethodID Globals::methodEntryGetKey;
jmethodID Globals::methodEntryGetValue;

GlobalReference<jclass> Globals::classIterator;
jmethodID Globals::methodIteratorHasNext;
jmethodID Globals::methodIteratorNext;

GlobalReference<jclass> Globals::classZonedDateTime;
jmethodID Globals::methodZonedDateTimeToOffsetDateTime;
jmethodID Globals::methodZonedDateTimeToLocalDateTime;
jmethodID Globals::methodZonedDateTimeToLocalDate;
jmethodID Globals::methodZonedDateTimeToLocalTime;
jmethodID Globals::methodZonedDateTimeToInstant;
GlobalReference<jclass> Globals::classOffsetDateTime;
jmethodID Globals::methodOffsetDateTimeFormat;
jmethodID Globals::methodOffsetDateTimeToOffsetTime;
GlobalReference<jclass> Globals::classOffsetTime;
jmethodID Globals::methodOffsetTimeFormat;
GlobalReference<jobject> Globals::isoOffsetTimeFormatter;
GlobalReference<jclass> Globals::classLocalDate;
jmethodID Globals::methodLocalDateToString;
GlobalReference<jclass> Globals::classLocalTime;
jmethodID Globals::methodLocalTimeFormat;
GlobalReference<jobject> Globals::isoLocalTimeFormatter;
jmethodID Globals::methodTimestampFrom;
jmethodID Globals::methodDateValueOf;
jmethodID Globals::methodTimeValueOf;
jmethodID Globals::methodZonedDateTimeParse;
jmethodID Globals::methodZonedDateTimeToString;
jmethodID Globals::methodZonedDateTimeFormat;
GlobalReference<jobject> Globals::isoOffsetDateTimeFormatter;

GlobalReference<jclass> Globals::classLocalDateTime;
jmethodID Globals::methodLocalDateTimeToString;

GlobalReference<jclass> Globals::classInstant;
jmethodID Globals::methodInstantToString;

GlobalReference<jclass> Globals::classQoreRelativeTime;
jmethodID Globals::ctorQoreRelativeTime;
jfieldID Globals::fieldQoreRelativeTimeYear;
jfieldID Globals::fieldQoreRelativeTimeMonth;
jfieldID Globals::fieldQoreRelativeTimeDay;
jfieldID Globals::fieldQoreRelativeTimeHour;
jfieldID Globals::fieldQoreRelativeTimeMinute;
jfieldID Globals::fieldQoreRelativeTimeSecond;
jfieldID Globals::fieldQoreRelativeTimeUs;

GlobalReference<jclass> Globals::classBigDecimal;
jmethodID Globals::ctorBigDecimal;
jmethodID Globals::methodBigDecimalToString;

GlobalReference<jclass> Globals::classArrays;
jmethodID Globals::methodArraysToString;
jmethodID Globals::methodArraysDeepToString;

GlobalReference<jclass> Globals::classBoolean;
jmethodID Globals::ctorBoolean;
jmethodID Globals::methodBooleanBooleanValue;

GlobalReference<jclass> Globals::classInteger;
jmethodID Globals::ctorInteger;
jmethodID Globals::methodIntegerIntValue;

GlobalReference<jclass> Globals::classLong;
jmethodID Globals::ctorLong;
jmethodID Globals::methodLongLongValue;

GlobalReference<jclass> Globals::classShort;
jmethodID Globals::ctorShort;
jmethodID Globals::methodShortShortValue;

GlobalReference<jclass> Globals::classByte;
jmethodID Globals::ctorByte;
jmethodID Globals::methodByteByteValue;

GlobalReference<jclass> Globals::classDouble;
jmethodID Globals::ctorDouble;
jmethodID Globals::methodDoubleDoubleValue;

GlobalReference<jclass> Globals::classFloat;
jmethodID Globals::ctorFloat;
jmethodID Globals::methodFloatFloatValue;

GlobalReference<jclass> Globals::classCharacter;
jmethodID Globals::ctorCharacter;
jmethodID Globals::methodCharacterCharValue;

GlobalReference<jclass> Globals::classCharSequence;

GlobalReference<jclass> Globals::classBooleanWrapper;
jmethodID Globals::methodBooleanWrapperSetTrue;

GlobalReference<jclass> Globals::classProperties;
jmethodID Globals::ctorProperties;
jmethodID Globals::methodPropertiesSetProperty;

GlobalReference<jclass> Globals::classDriverManager;
jmethodID Globals::methodDriverManagerGetConnection;

GlobalReference<jclass> Globals::classConnection;
jmethodID Globals::methodConnectionAbort;
jmethodID Globals::methodConnectionClose;
jmethodID Globals::methodConnectionCommit;
jmethodID Globals::methodConnectionRollback;
jmethodID Globals::methodConnectionCreateArrayOf;
jmethodID Globals::methodConnectionGetMetaData;
jmethodID Globals::methodConnectionCreateStatement;
jmethodID Globals::methodConnectionPrepareStatement;
jmethodID Globals::methodConnectionPrepareStatementArray;
jmethodID Globals::methodConnectionSetAutoCommit;
jmethodID Globals::methodConnectionIsValid;
jmethodID Globals::methodConnectionIsClosed;

GlobalReference<jclass> Globals::classDatabaseMetaData;
jmethodID Globals::methodDatabaseMetaDataGetDatabaseMajorVersion;
jmethodID Globals::methodDatabaseMetaDataGetDatabaseMinorVersion;
jmethodID Globals::methodDatabaseMetaDataGetDatabaseProductName;
jmethodID Globals::methodDatabaseMetaDataGetDatabaseProductVersion;
jmethodID Globals::methodDatabaseMetaDataGetDriverMajorVersion;
jmethodID Globals::methodDatabaseMetaDataGetDriverMinorVersion;
jmethodID Globals::methodDatabaseMetaDataGetDriverName;
jmethodID Globals::methodDatabaseMetaDataGetDriverVersion;

GlobalReference<jclass> Globals::classStatement;
jmethodID Globals::methodStatementClose;
jmethodID Globals::methodStatementExecute;
jmethodID Globals::methodStatementGetResultSet;
jmethodID Globals::methodStatementGetMoreResults;
jmethodID Globals::methodStatementGetUpdateCount;

GlobalReference<jclass> Globals::classPreparedStatement;
jmethodID Globals::methodPreparedStatementAddBatch;
jmethodID Globals::methodPreparedStatementClearBatch;
jmethodID Globals::methodPreparedStatementGetMetaData;
jmethodID Globals::methodPreparedStatementExecute;
jmethodID Globals::methodPreparedStatementExecuteBatch;
jmethodID Globals::methodPreparedStatementSetArray;
jmethodID Globals::methodPreparedStatementSetBigDecimal;
jmethodID Globals::methodPreparedStatementSetBoolean;
jmethodID Globals::methodPreparedStatementSetBytes;
jmethodID Globals::methodPreparedStatementSetDouble;
jmethodID Globals::methodPreparedStatementSetInt;
jmethodID Globals::methodPreparedStatementSetLong;
jmethodID Globals::methodPreparedStatementSetNull;
jmethodID Globals::methodPreparedStatementSetString;
jmethodID Globals::methodPreparedStatementSetTimestamp;

GlobalReference<jclass> Globals::classTimestamp;
jmethodID Globals::ctorTimestamp;
jmethodID Globals::methodTimestampSetNanos;
jmethodID Globals::methodTimestampToString;

GlobalReference<jclass> Globals::classDate;
jmethodID Globals::methodDateToString;

GlobalReference<jclass> Globals::classTime;
jmethodID Globals::methodTimeToString;

GlobalReference<jclass> Globals::classResultSet;
jmethodID Globals::methodResultSetClose;
jmethodID Globals::methodResultSetNext;
jmethodID Globals::methodResultSetWasNull;
jmethodID Globals::methodResultSetGetMetaData;
jmethodID Globals::methodResultSetGetArray;
jmethodID Globals::methodResultSetGetBigDecimal;
jmethodID Globals::methodResultSetGetBoolean;
jmethodID Globals::methodResultSetGetByte;
jmethodID Globals::methodResultSetGetDouble;
jmethodID Globals::methodResultSetGetFloat;
jmethodID Globals::methodResultSetGetInt;
jmethodID Globals::methodResultSetGetLong;
jmethodID Globals::methodResultSetGetObject;
jmethodID Globals::methodResultSetGetShort;
jmethodID Globals::methodResultSetGetString;
jmethodID Globals::methodResultSetGetTimestamp;
jmethodID Globals::methodResultSetGetObjectAs;

GlobalReference<jclass> Globals::classResultSetMetaData;
jmethodID Globals::methodResultSetMetaDataGetColumnClassName;
jmethodID Globals::methodResultSetMetaDataGetColumnCount;
jmethodID Globals::methodResultSetMetaDataGetColumnLabel;
jmethodID Globals::methodResultSetMetaDataGetColumnType;
jmethodID Globals::methodResultSetMetaDataGetColumnTypeName;
jmethodID Globals::methodResultSetMetaDataGetPrecision;
jmethodID Globals::methodResultSetMetaDataGetScale;
jmethodID Globals::methodResultSetMetaDataIsNullable;

GlobalReference<jclass> Globals::classJdbcColumnarBatch;
jmethodID Globals::methodJdbcColumnarBatchRead;
jfieldID Globals::fieldJdbcColumnarBatchRows;
jfieldID Globals::fieldJdbcColumnarBatchData;
jfieldID Globals::fieldJdbcColumnarBatchValidity;
jfieldID Globals::fieldJdbcColumnarBatchNullCounts;

GlobalReference<jclass> Globals::classBlob;
jmethodID Globals::methodBlobLength;
jmethodID Globals::methodBlobGetBytes;
jmethodID Globals::methodBlobFree;
GlobalReference<jclass> Globals::classClob;
jmethodID Globals::methodClobLength;
jmethodID Globals::methodClobGetSubString;
jmethodID Globals::methodClobFree;
GlobalReference<jclass> Globals::classSQLRecoverableException;
GlobalReference<jclass> Globals::classSQLNonTransientConnectionException;
GlobalReference<jclass> Globals::classSQLTransientConnectionException;
GlobalReference<jclass> Globals::classSQLTimeoutException;
jmethodID Globals::methodSQLExceptionGetSQLState;
GlobalReference<jclass> Globals::classUtilDate;
jmethodID Globals::methodUtilDateGetTime;
jmethodID Globals::methodTimestampGetNanos;

GlobalReference<jclass> Globals::classArray;
jmethodID Globals::methodArrayGetArray;

GlobalReference<jclass> Globals::classSQLException;

GlobalReference<jclass> Globals::classServiceLoader;
jmethodID Globals::methodServiceLoaderIterator;

GlobalReference<jclass> Globals::classDriver;

int Globals::typeBigInt;
int Globals::typeBinary;
int Globals::typeBit;
int Globals::typeBoolean;
int Globals::typeChar;
int Globals::typeDate;
int Globals::typeDecimal;
int Globals::typeDouble;
int Globals::typeFloat;
int Globals::typeInteger;
int Globals::typeLongNVarchar;
int Globals::typeLongVarbinary;
int Globals::typeLongVarchar;
int Globals::typeNChar;
int Globals::typeNull;
int Globals::typeNumeric;
int Globals::typeNVarchar;
int Globals::typeReal;
int Globals::typeSmallInt;
int Globals::typeTime;
int Globals::typeTimeWithTimezone;
int Globals::typeTimestamp;
int Globals::typeTimestampWithTimezone;
int Globals::typeTinyInt;
int Globals::typeVarbinary;
int Globals::typeVarchar;
int Globals::typeRowId;
int Globals::typeBlob;
int Globals::typeClob;
int Globals::typeNClob;

GlobalReference<jstring> Globals::javaQoreClassField;
GlobalReference<jstring> Globals::javaQoreClassPgmIdField;
GlobalReference<jstring> Globals::javaQoreClassPathField;

std::string QoreJniStackLocationHelper::jni_no_call_name = "<jni_module_java_no_runtime_stack_info>";
QoreExternalProgramLocationWrapper QoreJniStackLocationHelper::jni_loc_builtin("<jni_module_unknown>", -1, -1);

// for the module namespace cache
typedef std::map<std::string, const QoreNamespace*> qmnc_t;
typedef std::map<QoreProgram*, qmnc_t> qmnpc_t;

// The lock and the cache are allocated once and deliberately never destroyed.  This module's
// program-cleanup callback calls purge_module_root_ns_cache(), and that callback runs from
// ~QoreProgramHelper() in the destructor of Globals::qph - an object with static storage duration
// declared at the top of this file.  Statics are destroyed in reverse order of construction, so a
// lock and a container defined here would be destroyed first and then used by that later
// destructor.  glibc silently tolerates locking a destroyed pthread mutex, which hid this; on
// macOS pthread_mutex_lock() returns EINVAL, libc++ turns that into an uncaught std::system_error
// and the process aborts during exit() - "qore -l jni -e 'exit(0);'" exited 134 on macOS while
// succeeding on Linux.  Immortal objects keep both usable for the entire life of the process.
static QoreThreadLock& qmnc_lock_ref() {
    static QoreThreadLock* l = new QoreThreadLock;
    return *l;
}

static qmnpc_t& qmnc_ref() {
    static qmnpc_t* m = new qmnpc_t;
    return *m;
}

// how many times the current thread holds the module namespace cache lock
static thread_local unsigned qmnc_lock_depth = 0;

//! Holds the module namespace cache lock; the lock is never held while calling the module manager
/** libqore holds its module manager mutex while it destroys a module that failed to load, which runs
    purge_module_root_ns_cache() and so takes this lock: calling the module manager with this lock held would be a
    lock-order inversion.
*/
class QmncLocker {
public:
    DLLLOCAL QmncLocker() {
        qmnc_lock_ref().lock();
        ++qmnc_lock_depth;
    }

    DLLLOCAL ~QmncLocker() {
        --qmnc_lock_depth;
        qmnc_lock_ref().unlock();
    }

private:
    QmncLocker(const QmncLocker&) = delete;
    QmncLocker& operator=(const QmncLocker&) = delete;
};

#ifdef DEBUG
// module root namespace searches made, and those made while the cache lock was held by the searching thread (see
// dbg_jni_module_root_ns_search_count())
static std::atomic<size_t> qmnc_searches(0);
static std::atomic<size_t> qmnc_locked_searches(0);
#endif

//! Throws a new Java exception with \a throw_new, which takes the class; see jni_throw_new()
/** @param fatal_msg the message for JNI's FatalError(), if no Java exception can be made pending
*/
template <typename F>
static void jni_throw_new_intern(JNIEnv* jenv, jclass cls, const char* cls_name, const char* fatal_msg,
        F throw_new) noexcept {
    jclass local = nullptr;
    if (!cls) {
        // the module is not initialized, or has been cleaned up: the class is looked up
        jenv->ExceptionClear();
        local = jenv->FindClass(cls_name);
        if (!local) {
            // the Java exception of the failed lookup is pending, and reports the error
            if (!jenv->ExceptionCheck()) {
                jenv->FatalError(fatal_msg);
            }
            return;
        }
        cls = local;
    }
    jint rc = throw_new(cls);
    if (local) {
        // allowed with an exception pending
        jenv->DeleteLocalRef(local);
    }
    // on failure, the Java exception of the failure (ex: an OutOfMemoryError) is pending
    if (rc && !jenv->ExceptionCheck()) {
        jenv->FatalError(fatal_msg);
    }
}

void jni_throw_new(JNIEnv* jenv, jclass cls, const char* cls_name, const char* msg, size_t len) noexcept {
    jni_throw_new_intern(jenv, cls, cls_name, "cannot raise a Java exception in a JNI native method",
        [&](jclass c) -> jint { return Env::throwNew(jenv, c, msg, len); });
}

void jni_throw_new(JNIEnv* jenv, jclass cls, const char* cls_name, const QoreString& msg) noexcept {
    jni_throw_new_intern(jenv, cls, cls_name, "cannot raise a Java exception in a JNI native method",
        [&](jclass c) -> jint { return Env::throwNew(jenv, c, msg); });
}

void Globals::cacheErrorClass(Env& env, std::atomic<jclass>& cls, const char* name) {
    if (cls.load(std::memory_order_acquire)) {
        return;
    }
    LocalReference<jclass> local = env.findClass(name);
    jclass global = static_cast<jclass>((*env)->NewGlobalRef(local));
    if (!global) {
        throw JavaException();
    }
    cls.store(global, std::memory_order_release);
}

//! Leaves the %Qore exception of a jni::XsinkException unfreed, where it cannot be freed safely
/** The %Qore exception of a jni::XsinkException is freed with the C++ exception; where the thread cannot be attached
    to %Qore, or %Qore is shut down, it would be reported as an unhandled exception and freed in that state
*/
static void jni_native_leak_qore_exception(AbstractException& e) noexcept {
    XsinkException* xe = dynamic_cast<XsinkException*>(&e);
    if (xe) {
        xe->leak();
    }
}

//! Raises a %Qore exception (a jni::Exception other than jni::JavaException) in Java, without C++ exceptions
/** The %Qore exception is raised as an \c org.qore.jni.QoreExceptionWrapper.  The locals of the native method,
    including the helper that attached the thread to %Qore, have been destroyed, so the thread is attached here for the
    conversion if it is not attached.

    The catch blocks of native methods that convert a jni::Exception themselves while the thread is attached (ex:
    generated_native_call(), qore_object_closure_call_internal(), the java_api_* natives) do not check for the
    module's shutdown, and do not use this function, deliberately (qore#6864): in the window of the module's delete
    function between Globals::clearGlobalContext() and Jvm::destroyVM(), q_libqore_shutdown() is already true while
    the Qore library is still alive, so the check here cannot tell that window from a library that has been torn
    down, and leaks the Qore exception of a jni::XsinkException; routing those catch blocks here would add that leak
    in the window only to change the type of the Java exception (a QoreExceptionWrapper there, whose Qore exception
    the module's shutdown releases, instead of a java.lang.Error).
*/
static void jni_native_raise_qore_exception(JNIEnv* jenv, AbstractException& e) noexcept {
    // the C++ exception replaces a pending Java exception
    jenv->ExceptionClear();
    // no Qore API may be used once the library or the module is shut down
    if (q_libqore_shutdown() || Globals::isShuttingDown()) {
        jni_native_leak_qore_exception(e);
        jni_throw_error(jenv, "cannot raise the Qore exception of a JNI native method in Java; the Qore library or "
            "the jni module has been shut down");
        return;
    }
    QoreThreadAttacher attacher;
    try {
        attacher.attach();
    } catch (...) {
        jni_native_leak_qore_exception(e);
        jni_throw_error(jenv, "cannot raise the Qore exception of a JNI native method in Java; the thread cannot be "
            "attached to Qore");
        return;
    }
    try {
        // destroyed before the thread is detached
        ExceptionSink xsink;
        try {
            e.convert(&xsink);
            Env env(jenv);
            QoreToJava::wrapException(env, xsink);
            return;
        } catch (...) {
            // the exceptions are freed while the thread is attached
            xsink.clear();
            jni::Exception* je = dynamic_cast<jni::Exception*>(&e);
            if (je) {
                je->ignore();
            }
            throw;
        }
    } catch (JavaException&) {
        // the wrapper could not be made: the Java exception of the failure is pending, and is raised instead
        if (jenv->ExceptionCheck()) {
            return;
        }
        jni_throw_error(jenv, "cannot raise the Qore exception of a JNI native method in Java");
    } catch (const std::bad_alloc& oom) {
        jni_throw_out_of_memory(jenv, oom.what());
    } catch (...) {
        // any other error converting the exception (ex: a jni::Exception from the wrapper)
        jni_throw_error(jenv, "cannot raise the Qore exception of a JNI native method in Java");
    }
}

void jni_native_exception(JNIEnv* jenv) noexcept {
    try {
        throw;
    } catch (JavaException&) {
        // the Java exception is pending
        if (!jenv->ExceptionCheck()) {
            jni_throw_error(jenv, "internal error: a JNI call failed with no Java exception pending");
        }
    } catch (AbstractException& e) {
        // a jni::Exception other than jni::JavaException, or another Qore exception (ex: QoreStandardException)
        jni_native_raise_qore_exception(jenv, e);
    } catch (const JniInvalidHandle& e) {
        // a value from Java that is not a live handle
        jni_throw_runtime_exception(jenv, e.what());
    } catch (const std::bad_alloc& e) {
        jni_throw_out_of_memory(jenv, e.what());
    } catch (const std::exception& e) {
        jni_throw_error(jenv, e.what());
    } catch (...) {
        jni_throw_error(jenv, "Unknown exception type");
    }
}

void jni_release_native_state(void (*release)(void*), void* state) noexcept {
    JNIEnv* env = nullptr;
    // Java cannot be used in a child process created with fork()
    JavaVM* vm = Jvm::isForkedChild() ? nullptr : Jvm::getVm();
    if (vm && vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_8) != JNI_OK) {
        env = nullptr;
    }
    // Qore code that the release runs can call Java, which requires that no exception is pending
    jthrowable pending = env ? env->ExceptionOccurred() : nullptr;
    if (pending) {
        env->ExceptionClear();
    }
    try {
        // raises an exception if the thread cannot be attached: the release needs a Qore thread state
        QoreThreadAttachHelper attach_helper;
#ifdef DEBUG
        if (dbg_jni_fail_at(DbgJniFailPoint::NativeStateAttach)) {
            throw UnableToRegisterException();
        }
#endif
        attach_helper.attach();
        JniJavaCallerScope caller_clear(JniJavaCallerScope::Clear);
        release(state);
    } catch (...) {
        // the state of a release that failed is left to the exit of the process
    }
    if (pending) {
        if (!env->ExceptionCheck()) {
            env->Throw(pending);
        }
        env->DeleteLocalRef(pending);
    }
}

static void JNICALL invocation_handler_finalize(JNIEnv* jenv, jclass, jlong ptr) try {
    // Qore code called by Java code is not part of the conversion of a constant's value (qore#7703)
    JniConstantScopeSuspend constant_scope_suspend;
    std::shared_ptr<Dispatcher> dispatcher = jni_handle_consume<Dispatcher>(ptr);
    if (!dispatcher) {
        throw JniInvalidHandle();
    }
    // the thread is attached before the exception sink is created, so that an error of the release is handled while
    // the thread has a Qore thread state
    // declared first: a Java exception is raised after everything below has been released
    JniJavaExceptionHolder java_ex(jenv);
    QoreThreadAttachHelper attach_helper;
    try {
        attach_helper.attach();
    } catch (Exception& e) {
        jni_throw_runtime_exception(jenv, "Unable to attach thread to Qore");
        return;
    }
    ExceptionSink xsink;
    JniJavaExceptionTaker java_ex_attach(java_ex);
    try {
        // a call in progress holds the dispatcher, and the last reference destroys it: its errors are reported here
        // if that is this one
        {
            DispatcherReleaseScope release_scope(dispatcher.get(), xsink);
            dispatcher.reset();
        }
        if (xsink) {
            Env env(jenv);
            QoreToJava::wrapException(env, xsink);
        }
    } catch (JavaException&) {
        // Preserve the JVM exception raised while constructing the error wrapper.
        xsink.clear();
    } catch (const std::bad_alloc& e) {
        xsink.clear();
        jni_throw_out_of_memory(jenv, e.what());
    } catch (const std::exception& e) {
        xsink.clear();
        jni_throw_runtime_exception(jenv, e.what());
    } catch (...) {
        xsink.clear();
        jni_throw_runtime_exception(jenv, "Native invocation handler cleanup failed");
    }
} JNI_NATIVE_CATCH(jenv)

static jobject JNICALL invocation_handler_invoke(JNIEnv* jenv, jobject, jlong ptr, jobject proxy, jobject method,
        jobjectArray args) try {
    // Qore code called by Java code is not part of the conversion of a constant's value (qore#7703)
    JniConstantScopeSuspend constant_scope_suspend;
    Env env(jenv);
    std::shared_ptr<Dispatcher> dispatcher = jni_handle_get<Dispatcher>(ptr);
    // InvocationHandler.invoke() is public
    if (!method) {
        jni_throw_runtime_exception(jenv, "the method of a Qore invocation handler call is null");
        return nullptr;
    }
    return dispatcher->dispatch(env, proxy, method, args);
} JNI_NATIVE_CATCH(jenv, nullptr)

static int save_object_thread(Env& env, const QoreValue& rv, QoreProgram* pgm, ExceptionSink& xsink) {
    QoreHashNode* data = pgm->getThreadData();
    assert(data);
    const char* domain_name;
    std::string domain_storage;
    // get key name where to save the data if possible
    QoreValue v = data->getKeyValue("_jni_save");
    if (v.getType() != NT_STRING) {
        domain_name = "_jni_save";
    } else {
        QoreStringValueHelper domain(v);
        domain_storage.assign(domain->c_str(), domain->size());
        domain_name = domain_storage.c_str();
    }

    QoreValue kv = data->getKeyValue(domain_name);
    // ignore operation if domain exists but is not a list
    if (!kv || kv.getType() == NT_LIST) {
        QoreListNode* list;
        ReferenceHolder<QoreListNode> list_holder(&xsink);
        if (!kv) {
            // we need to assign list in data *after* we prepend the object to the list
            // in order to manage object counts
            list = new QoreListNode(autoTypeInfo);
            list_holder = list;
        } else {
            list = kv.get<QoreListNode>();
        }

        // prepend to list to ensure FILO destruction order
        list->splice(0, 0, rv, &xsink);
        if (!xsink && list_holder) {
             data->setKeyValue(domain_name, list_holder.release(), &xsink);
        }
        if (xsink) {
            QoreToJava::wrapException(env, xsink);
            return -1;
        }
#ifdef DEBUG
        const QoreObject* obj = rv.get<QoreObject>();
        printd(5, "save_object() domain: '%s' obj: %p %s (refs: %d)\n", domain_name, obj, obj->getClassName(), obj->reference_count());
#endif
    } else {
        printd(5, "save_object() NOT SAVING domain: '%s' HAS KEY v: %s (kv: %s)\n", domain_name, rv.getFullTypeName(), kv.getFullTypeName());
    }
    return 0;
}

static int save_object(Env& env, const QoreValue& rv, QoreProgram* pgm, ExceptionSink& xsink) {
    // save object in thread-local data if relevant
    if (rv.getType() != NT_OBJECT) {
        return 0;
    }

    JniExternalProgramData* jpc = static_cast<JniExternalProgramData*>(pgm->getExternalData("jni"));
    if (jpc) {
        // the callback runs through a reference, as it can be replaced or removed while it runs, by another thread or
        // by the callback itself, which releases the Program's reference to it (qore#6790)
        ReferenceHolder<ResolvedCallReferenceNode> save_object_callback(jpc->getSaveObjectCallbackRef(), &xsink);
        if (save_object_callback) {
            printd(5, "save_object() running callback %p\n", *save_object_callback);
            {
                ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), &xsink);
                args->push(rv.refSelf(), &xsink);
                save_object_callback->execValue(*args, &xsink);
            }
            // the reference is released before the exception check, as releasing the last reference to the callback
            // can raise an exception, for example in the destructor of an object that only the callback holds
            save_object_callback = nullptr;
            if (xsink) {
                QoreToJava::wrapException(env, xsink);
                return -1;
            }
            return 0;
        }
    }

    return save_object_thread(env, rv, pgm, xsink);
}

//! QoreJavaApi.initQore0(): makes the global Java context Program the context of a thread that has none
/** Java's QoreJavaApi.initQore() calls it when the thread has no class loader context (QoreURLClassLoader.getProgramPtr()
    throws): a thread that Java started with no context to inherit, or one whose context Java code cleared with the
    public QoreURLClassLoader.clearCurrentContext() or clearContext().  This happens in a process that Java started
    (where the module bootstraps the Qore library) and in a process that Qore started alike (qore#9419): in both, the
    system class loader (Globals::syscl) is a QoreURLClassLoader whose Program is the global Java context Program; it
    is made the thread's context, and the Program is returned for initQore() to set as the context's Program.

    The global Java context Program is a trusted Program, which no sandbox governs: code that cannot reach it (code
    that a sandbox governs, a thread that Java started once such code has called Java in the process or once the
    strict Java thread policy has been set, Java code whose origin is not known once such code has called Java) is
    refused here with the rule that refuses a class loader of that Program to it
    (qore_url_classloader_get_context_program_intern(), qore#7023), before the context of the thread is changed, so
    that such code cannot get the global Java context Program by clearing its own context (qore#9419).  This applies
    in a process that Java started as well: there, a Java thread is refused once the policy is strict, as Java's calls
    into Qore through the Program's pointer already were

    @return the global Java context Program, or 0 with a pending Java exception
*/
static jlong JNICALL java_api_init_qore(JNIEnv* jenv, jobject obj) try {
    Env env(jenv);
    QoreThreadAttachHelper attach_helper;
    try {
        attach_helper.attach();
    } catch (Exception& e) {
        jni_throw_runtime_exception(*env, "Unable to attach thread to Qore");
        return 0;
    }
    // the system class loader exists in a process that Qore started as well as in one that Java started; the latter
    // (Globals::bootstrap) is not required (qore#9419)
    assert(Globals::syscl);
    // the Program is held while this call uses it; the pointer returned is kept by the Java context
    // (QoreURLClassLoader), as the pointer of each Program with jni data is
    JniContextProgramHolder ctx_holder;
    QoreProgram* pgm = Globals::getJavaContextProgram(ctx_holder);
    if (!pgm) {
        // no global context Program exists during the module's shutdown
        jni_throw_runtime_exception(*env, "the jni module is being shut down; no Program context is available");
        return 0;
    }
    // code that cannot reach the global context Program is refused before the thread's context is set to its class
    // loader; the refusal is raised as a Java exception by JNI_NATIVE_CATCH (qore#9419)
    jni_check_governed_caller_reaches(pgm);
    // set the current classloader
    env.callVoidMethod(Globals::syscl, Globals::methodQoreURLClassLoaderSetContext, nullptr);
    return reinterpret_cast<jlong>(pgm);
} JNI_NATIVE_CATCH(jenv, 0)

//! Raises a Qore exception in Java for a native method; no C++ exception is raised other than std::bad_alloc
static void jni_raise_in_java(Env& env, ExceptionSink& xsink) {
    try {
        QoreToJava::wrapException(env, xsink);
    } catch (jni::Exception&) {
        // the wrapper could not be made: the Java exception of the failure is pending, and is raised instead
        xsink.clear();
    }
}

//! Gets a name that Java passes to a native method (ex: the name of a Qore function to call), with no C++ exception
/** A name is a NUL-terminated string in %Qore, at whose first NUL character it would be cut, so a name with a NUL
    character is refused with \c JNI-ERROR (qore#6738; see jni_check_name())

    @param env the JNI environment
    @param str set to the name in UTF-8
    @param name the name from Java
    @param what what the name is, in the singular, for the error (ex: \c "function name")
    @param what_plural what the name is, in the plural, for the error (ex: \c "function names")

    @return 0 if the name was got, -1 if a Java exception was raised
*/
static int jni_get_java_name(Env& env, Env::GetStringUtfChars& str, jstring name, const char* what,
        const char* what_plural) {
    if (str.set(name)) {
        // the Java exception of the failure is pending
        return -1;
    }
    if (str.hasNul()) {
        ExceptionSink xsink;
        jni_check_name(str.c_str(), str.size(), what, what_plural, &xsink);
        jni_raise_in_java(env, xsink);
        return -1;
    }
    return 0;
}

//! Converts the arguments that Java passes to a native method that calls Qore code, with no C++ exception
/** No C++ exception may leave a JNI native method: an error of the conversion (ex: a Java Map key with a NUL
    character, which a Qore hash key cannot have) is raised in Java (qore#6738).

    @return 0 if the arguments were converted, -1 if a Java exception was raised
*/
static int jni_get_java_args(Env& env, ReferenceHolder<QoreListNode>& qore_args, jobjectArray args, QoreProgram* pgm,
        bool varargs = false) {
    try {
        Array::getArgList(qore_args, env, args, pgm, varargs);
        return 0;
    } catch (jni::Exception& e) {
        ExceptionSink xsink;
        e.convert(&xsink);
        jni_raise_in_java(env, xsink);
        return -1;
    }
}

static jobject java_api_call_function_internal(JNIEnv* jenv, jobject obj, jlong ptr, jboolean save, jstring name,
        jobjectArray args) {
#ifdef DEBUG
    // a test can throw a C++ exception here, before the thread is attached to Qore (see Jni::dbg_jni_native_throw())
    dbg_jni_native_throw_point();
#endif
    Env env(jenv);
    // declared first: a Java exception is raised after everything below has been released
    JniJavaExceptionHolder java_ex(jenv);
    QoreThreadAttachHelper attach_helper;
    try {
        attach_helper.attach();
    } catch (Exception& e) {
        jni_throw_runtime_exception(*env, "Unable to attach thread to Qore");
        return nullptr;
    }
    // the Program of the pointer that Java passed is validated and held, as it can have been deleted; declared before
    // the other entries, so that it is left last
    ExceptionSink java_pgm_xsink;
    JniJavaProgramRef java_pgm(env, java_pgm_xsink, ptr);
    QoreProgram* pgm = java_pgm.get();
    // holds the global context Program, if the call is made in it; declared before the entry, so that the entry is
    // left first (qore#6829)
    JniContextProgramHolder ctx_holder;
    JniExternalProgramData* jpc = jni_get_context_unconditional(pgm, ctx_holder);

    ExceptionSink xsink;
    JniProgramEntryHelper pch(&xsink, pgm);
    JniJavaExceptionTaker java_ex_entry(java_ex);
    if (xsink) {
        QoreToJava::wrapException(env, xsink);
        return nullptr;
    }

    jsize len = args ? env.getArrayLength(args) : 0;
    ReferenceHolder<QoreListNode> qore_args(&xsink);
    JniJavaExceptionTaker java_ex_args(java_ex);

    if (len && jni_get_java_args(env, qore_args, args, pgm)) {
        return nullptr;
    }

    Env::GetStringUtfChars fname(env);
    if (jni_get_java_name(env, fname, name, "function name", "function names")) {
        return nullptr;
    }
    //printd(LogLevel, "java_api_call_function() '%s()' args: %p %d\n", fname.c_str(), *qore_args, len);

    // the Program of the fallback below, decided before the caller of the call into Java is cleared for the Qore code
    // that runs: for code that a sandbox governs, only the Program of the calling code (qore#7023)
    QoreProgram* fallback_pgm = jni_java_api_fallback_program(pgm);

    QoreJniStackLocationHelper slh;

    ValueHolder rv(pgm->callFunction(fname.c_str(), *qore_args, &xsink), &xsink);
    JniJavaExceptionTaker java_ex_rv(java_ex);

    // Fall back to the caller's program context if the function isn't in pgm — for
    // Qorus Java workflow steps, the loader's pgm is the step's parsing-time program
    // (DataProvider, SqlUtil, ...) which lacks the Qorus runtime functions, but the
    // workflow's program (the caller) has them.  Stays anchored to the loader's pgm in
    // the common case (kotlin.qtest etc).
    if (xsink) {
        QoreProgram* call_pgm = fallback_pgm;
        if (call_pgm) {
            ExceptionSink fallback_xsink;
            ValueHolder fallback_rv(call_pgm->callFunction(fname.c_str(), *qore_args, &fallback_xsink),
                &fallback_xsink);
            if (!fallback_xsink) {
                xsink.clear();
                rv = fallback_rv.release();
                pgm = call_pgm;
                jpc = jni_get_context_unconditional(pgm, ctx_holder);
            } else {
                fallback_xsink.clear();
            }
        }
    }
    if (xsink) {
        QoreToJava::wrapException(env, xsink);
        return nullptr;
    }

    if (save && save_object(env, *rv, pgm, xsink)) {
        return nullptr;
    }

    try {
        return QoreToJava::toAnyObject(env, *rv, jpc);
    } catch (jni::Exception& e) {
        e.convert(&xsink);
        QoreToJava::wrapException(env, xsink);
        return nullptr;
    }
}

static jobject JNICALL java_api_call_function(JNIEnv* jenv, jobject obj, jlong ptr, jstring name,
    jobjectArray args) try {
    // Qore code called by Java code is not part of the conversion of a constant's value (qore#7703)
    JniConstantScopeSuspend constant_scope_suspend;
    return java_api_call_function_internal(jenv, obj, ptr, false, name, args);
} JNI_NATIVE_CATCH(jenv, nullptr)

static jobject JNICALL java_api_call_function_save(JNIEnv* jenv, jobject obj, jlong ptr, jstring name,
    jobjectArray args) try {
    // Qore code called by Java code is not part of the conversion of a constant's value (qore#7703)
    JniConstantScopeSuspend constant_scope_suspend;
    return java_api_call_function_internal(jenv, obj, ptr, true, name, args);
} JNI_NATIVE_CATCH(jenv, nullptr)

// \a java_ptr: \a ptr is a Program pointer that Java passed, which is validated (see JniJavaProgramRef); otherwise it
// is the Program of a generated binding, which the caller holds
static jobject java_api_call_static_method_internal(JNIEnv* jenv, jobject obj, jlong ptr, bool java_ptr,
        jboolean save, jstring class_name, jstring method_name, jobjectArray args, const QoreClass* cls = nullptr,
        const QoreMethod* m = nullptr, const QoreExternalMethodVariant* v = nullptr) {
    Env env(jenv);
    // declared first: a Java exception is raised after everything below has been released
    JniJavaExceptionHolder java_ex(jenv);
    QoreThreadAttachHelper attach_helper;
    try {
        attach_helper.attach();
    } catch (Exception& e) {
        jni_throw_runtime_exception(*env, "Unable to attach thread to Qore");
        return nullptr;
    }

    // the Program of a pointer that Java passed is validated and held, as it can have been deleted; declared before
    // the other entries, so that it is left last
    ExceptionSink java_pgm_xsink;
    std::optional<JniJavaProgramRef> java_pgm;
    QoreProgram* pgm;
    if (java_ptr) {
        java_pgm.emplace(env, java_pgm_xsink, ptr);
        pgm = java_pgm->get();
    } else {
        pgm = reinterpret_cast<QoreProgram*>(ptr);
    }
    // holds the global context Program, if the call is made in it; declared before the entry, so that the entry is
    // left first (qore#6829)
    JniContextProgramHolder ctx_holder;
    JniExternalProgramData* jpc = jni_get_context_unconditional(pgm, ctx_holder);

    // the Program of the class lookup fallback below, decided before the caller of the call into Java is cleared for
    // the Qore code that runs: for code that a sandbox governs, only the Program of the calling code (qore#7023)
    QoreProgram* fallback_pgm = jni_java_api_fallback_program(pgm);

    QoreJniStackLocationHelper slh;

    ExceptionSink xsink;
    JniProgramEntryHelper epch(&xsink, pgm);
    JniJavaExceptionTaker java_ex_entry(java_ex);
    if (xsink) {
        QoreToJava::wrapException(env, xsink);
        return nullptr;
    }

    jsize len = args ? env.getArrayLength(args) : 0;
    ReferenceHolder<QoreListNode> qore_args(&xsink);
    JniJavaExceptionTaker java_ex_args(java_ex);

    if (len && jni_get_java_args(env, qore_args, args, pgm,
            (v && v->getCodeFlags() & QCF_USES_EXTRA_ARGS) ? true : false)) {
        return nullptr;
    }

    if (!m) {
        if (!method_name) {
            jni_throw_runtime_exception(*env, "the name of the Qore static method to call is null");
            return nullptr;
        }
        Env::GetStringUtfChars mname(env);
        if (jni_get_java_name(env, mname, method_name, "method name", "method names")) {
            return nullptr;
        }
        if (!cls) {
            Env::GetStringUtfChars cname(env);
            if (jni_get_java_name(env, cname, class_name, "class name", "class names")) {
                return nullptr;
            }
            //printd(LogLevel, "java_api_call_function() '%s()' args: %p %d\n", fname.c_str(), *qore_args, len);

            // grab the current Program's parse lock before calling QoreProgram::findClass()
            CurrentProgramRuntimeExternalParseContextHelper pch;

            cls = pgm->findClass(cname.c_str(), &xsink);
            if (!cls && !xsink) {
                // Fall back to the caller's program context — for Qorus Java workflow
                // steps, the loader's pgm is the step's parsing-time program (DataProvider,
                // SqlUtil, ... but NOT the Qorus runtime / OMQ namespace), and a
                // UserApi.logInfo() call needs to find OMQ::UserApi via the workflow's
                // program (the caller).  We only do this on miss so the lookup remains
                // anchored to the loader's pgm in the common case (e.g. kotlin.qtest's
                // KotlinQoreApiTest tests, where the loader's pgm IS the right one).
                QoreProgram* call_pgm = fallback_pgm;
                if (call_pgm) {
                    cls = call_pgm->findClass(cname.c_str(), &xsink);
                    if (cls) {
                        // re-anchor pgm + jpc so subsequent calls (method dispatch, arg
                        // marshalling) see the program that actually owns the class
                        pgm = call_pgm;
                        jpc = jni_get_context_unconditional(pgm, ctx_holder);
                    }
                }
            }
            if (!cls) {
                if (!xsink) {
                    // the class name from Java is UTF-8
                    SimpleRefHolder<QoreStringNode> desc(new QoreStringNode(QCS_UTF8));
                    desc->sprintf("cannot resolve class '%s'", cname.c_str());
                    xsink.raiseException("UNKNOWN-CLASS", desc.release());
                }
                QoreToJava::wrapException(env, xsink);
                return nullptr;
            }
        }

        m = cls->findLocalStaticMethod(mname.c_str());
        if (!m) {
            xsink.raiseException("UNKNOWN-METHOD", "cannot resolve static method '%s::%s()'", cls->getName(),
                mname.c_str());
            QoreToJava::wrapException(env, xsink);
            return nullptr;
        }
    }

    ValueHolder rv(QoreObject::evalStaticMethodVariant(*m, m->getClass(), v, *qore_args, &xsink), &xsink);
    JniJavaExceptionTaker java_ex_rv(java_ex);
    if (xsink) {
        QoreToJava::wrapException(env, xsink);
        return nullptr;
    }

    if (save && save_object(env, *rv, pgm, xsink)) {
        return nullptr;
    }

    try {
        return QoreToJava::toAnyObject(env, *rv, jpc);
    } catch (jni::Exception& e) {
        e.convert(&xsink);
        QoreToJava::wrapException(env, xsink);
        return nullptr;
    }
}

static jobject JNICALL java_api_call_static_method(JNIEnv* jenv, jobject obj, jlong ptr, jstring class_name,
    jstring method_name, jobjectArray args) try {
    // Qore code called by Java code is not part of the conversion of a constant's value (qore#7703)
    JniConstantScopeSuspend constant_scope_suspend;
    return java_api_call_static_method_internal(jenv, obj, ptr, true, false, class_name, method_name, args);
} JNI_NATIVE_CATCH(jenv, nullptr)

static jobject JNICALL java_api_call_static_method_save(JNIEnv* jenv, jobject obj, jlong ptr, jstring class_name,
    jstring method_name, jobjectArray args) try {
    // Qore code called by Java code is not part of the conversion of a constant's value (qore#7703)
    JniConstantScopeSuspend constant_scope_suspend;
    return java_api_call_static_method_internal(jenv, obj, ptr, true, true, class_name, method_name, args);
} JNI_NATIVE_CATCH(jenv, nullptr)

// private native static QoreObject newObjectSave0(long pgm_ptr, String class_name, Object...args);
static jobject JNICALL java_api_new_object_save(JNIEnv* jenv, jobject obj, jlong ptr, jstring cname,
        jobjectArray args) try {
    // Qore code called by Java code is not part of the conversion of a constant's value (qore#7703)
    JniConstantScopeSuspend constant_scope_suspend;
    Env env(jenv);
    // declared first: a Java exception is raised after everything below has been released
    JniJavaExceptionHolder java_ex(jenv);
    QoreThreadAttachHelper attach_helper;
    try {
        attach_helper.attach();
    } catch (Exception& e) {
        jni_throw_runtime_exception(*env, "Unable to attach thread to Qore");
        return nullptr;
    }

    // the object is created in the current program context if possible; otherwise, the Program of the pointer that
    // Java passed is validated and held, as it can have been deleted; declared before the other entries, so that it is
    // left last
    ExceptionSink java_pgm_xsink;
    std::optional<JniJavaProgramRef> java_pgm;
    // for library code that a sandbox governs, the Program of the code that it serves, never the library's shared
    // Program (qore#7394)
    QoreProgram* call_pgm = qore_get_call_program_context();
    QoreProgram* pgm = jni_calling_code_program_for_state(call_pgm);
    if (pgm) {
        // for code that a sandbox governs, the object is created only in the Program of the calling code: a call of a
        // Java method of an object of another Program has the object's Program as its Program context (qore#7023)
        jni_check_governed_caller_reaches(pgm);
        printd(5, "java_api_new_object_save() using call context for new object: %p (ptr: %p)\n", pgm, (void*)ptr);
    } else {
        java_pgm.emplace(env, java_pgm_xsink, ptr);
        pgm = java_pgm->get();
        printd(5, "java_api_new_object_save() using pgm: %p current: %p\n", pgm, getProgram());
    }

    // holds the global context Program, if the object is created in it; declared before the entry, so that the
    // entry is left first (qore#6829)
    JniContextProgramHolder ctx_holder;
    JniExternalProgramData* jpc = jni_get_context_unconditional(pgm, ctx_holder);

    printd(5, "java_api_new_object_save() pgm: %p\n", pgm);

    ExceptionSink xsink;
    JniProgramEntryHelper pch(&xsink, pgm);
    JniJavaExceptionTaker java_ex_entry(java_ex);
    if (xsink) {
        QoreToJava::wrapException(env, xsink);
        return nullptr;
    }
    // the Program of the code that library code serves is also the Program context of the creation, so that Java's
    // calls into Qore that it makes (ex: for the Java class of the object) are judged with that Program (qore#7394)
    std::optional<QoreExternalProgramCallContextHelper> call_ctx;
    if (call_pgm && pgm != call_pgm) {
        call_ctx.emplace(pgm);
    }

    QoreJniStackLocationHelper slh;

    jsize len = args ? env.getArrayLength(args) : 0;
    ReferenceHolder<QoreListNode> qore_args(&xsink);
    JniJavaExceptionTaker java_ex_args(java_ex);

    if (len && jni_get_java_args(env, qore_args, args, pgm)) {
        return nullptr;
    }

    Env::GetStringUtfChars clsname(env);
    if (jni_get_java_name(env, clsname, cname, "class name", "class names")) {
        return nullptr;
    }
    printd(5, "java_api_new_object() class '%s' args: %p %d\n", clsname.c_str(), *qore_args, len);

    const QoreClass* cls = pgm->findClass(clsname.c_str(), &xsink);
    if (cls && !xsink) {
        if (pgm->getParseOptions() & cls->getDomain()) {
            xsink.raiseException("CREATE-OBJECT-ERROR", "Program sandboxing restrictions do not allow access to " \
                "the '%s' class", cls->getName());
        } else {
            cls->runtimeCheckInstantiateClass(&xsink);
        }
    }

    if (!cls && !xsink) {
        // the class name from Java is UTF-8
        SimpleRefHolder<QoreStringNode> desc(new QoreStringNode(QCS_UTF8));
        desc->sprintf("class '%s' cannot be found", clsname.c_str());
        xsink.raiseException("CREATE-OBJECT-ERROR", desc.release());
    }

    if (xsink) {
        QoreToJava::wrapException(env, xsink);
        return nullptr;
    }

    printd(5, "instantiating Qore class '%s' with args: %p (%d)\n", cls->getName(), *qore_args, *qore_args ? (int)qore_args->size() : 0);
    ValueHolder rv(cls->execConstructor(*qore_args, &xsink), &xsink);
    JniJavaExceptionTaker java_ex_rv(java_ex);
    printd(5, "got rv: %s\n", rv->getFullTypeName());
    if (xsink) {
        QoreToJava::wrapException(env, xsink);
        return nullptr;
    }

    if (save_object(env, *rv, pgm, xsink)) {
        return nullptr;
    }

    try {
        return QoreToJava::toAnyObject(env, *rv, jpc);
    } catch (jni::Exception& e) {
        e.convert(&xsink);
        QoreToJava::wrapException(env, xsink);
        return nullptr;
    }
} JNI_NATIVE_CATCH(jenv, nullptr)

static jboolean JNICALL java_api_register_java_thread(JNIEnv* jenv, jobject obj) try {
    int rc = q_register_foreign_thread();
    jboolean rv;
    if (rc == QFT_OK) {
        printd(5, "java_api_register_java_thread(): thread attached to Qore\n");
        // a thread that Java started (qore#7023)
        jni_java_thread_attached(true);
        rv = true;
    } else {
        printd(5, "java_api_register_java_thread(): thread not attached to Qore (rc: %d)\n", rc);
        rv = false;
    }
    return rv;
} JNI_NATIVE_CATCH(jenv, JNI_FALSE)

static void JNICALL java_api_deregister_java_thread(JNIEnv* jenv, jobject obj) try {
    if (!q_deregister_foreign_thread()) {
        jni_java_thread_attached(false);
    }
} JNI_NATIVE_CATCH(jenv)

namespace {
// The Java caller owns this state until its connection worker has been joined. The worker only
// signals it; it never accesses a Qore program, exception sink or value on its virtual thread.
struct JdbcConnectionWaiter {
    QoreThreadLock lock;
    QoreCondition condition;
    bool complete = false;
};
}

template <>
struct JniHandleTraits<JdbcConnectionWaiter> {
    static constexpr JniHandleKind kind = JniHandleKind::ConnectionWaiter;
};

static jlong JNICALL java_api_new_connection_waiter(JNIEnv* jenv, jclass) try {
    try {
        return jni_handle_add(std::make_shared<JdbcConnectionWaiter>());
    } catch (const std::bad_alloc&) {
        jni_throw_out_of_memory(jenv, "cannot allocate JDBC connection waiter");
        return 0;
    }
} JNI_NATIVE_CATCH(jenv, 0)

static void JNICALL java_api_complete_connection_waiter(JNIEnv* jenv, jclass, jlong ptr) try {
    std::shared_ptr<JdbcConnectionWaiter> waiter = jni_handle_get<JdbcConnectionWaiter>(ptr);
    AutoLocker lock(waiter->lock);
    waiter->complete = true;
    waiter->condition.signal();
} JNI_NATIVE_CATCH(jenv)

static void JNICALL java_api_await_connection_waiter(JNIEnv* jenv, jclass, jlong ptr) try {
    std::shared_ptr<JdbcConnectionWaiter> waiter = jni_handle_get<JdbcConnectionWaiter>(ptr);
    // QoreJavaApi.openJdbcConnection() is public, and can be called on a Java thread that Java started, which is not
    // attached to Qore: the cancellable wait registers the thread's wait under its Qore thread ID, which is 0 on such
    // a thread, and a cancellation raises a Qore exception, so the thread is attached first; the exception sink is
    // destroyed while the thread is attached (qore#6828)
    // declared first: a Java exception is raised after everything below has been released
    JniJavaExceptionHolder java_ex(jenv);
    QoreThreadAttachHelper attach_helper;
    try {
        attach_helper.attach();
    } catch (Exception& e) {
        jni_throw_runtime_exception(jenv, "Unable to attach thread to Qore");
        return;
    }
    ExceptionSink xsink;
    JniJavaExceptionTaker java_ex_attach(java_ex);
    {
        AutoLocker lock(waiter->lock);
        while (!waiter->complete) {
            if (waiter->condition.waitWithInterrupt(waiter->lock, &xsink) == QORE_COND_RESULT_INTERRUPTED) {
                break;
            }
        }
    }
    if (!xsink) {
        qore_check_cancel(&xsink, "connecting to the JDBC server");
    }
    if (xsink) {
        QoreCancelDeferralHelper cancel_deferral;
        Env env(jenv);
        try {
            QoreToJava::wrapException(env, xsink);
        } catch (JavaException&) {
            // A failure allocating the wrapper has already raised a Java exception.
        } catch (const std::bad_alloc&) {
            jni_throw_out_of_memory(jenv, "cannot wrap JDBC connection cancellation");
        }
    }
} JNI_NATIVE_CATCH(jenv)

static void JNICALL java_api_delete_connection_waiter(JNIEnv* jenv, jclass, jlong ptr) try {
    if (!jni_handle_consume<JdbcConnectionWaiter>(ptr)) {
        throw JniInvalidHandle();
    }
} JNI_NATIVE_CATCH(jenv)

static jstring JNICALL qore_exception_wrapper_get_message(JNIEnv* jenv, jclass, jlong ptr) try {
    // Qore code called by Java code is not part of the conversion of a constant's value (qore#7703)
    JniConstantScopeSuspend constant_scope_suspend;
    if (!ptr) {
        // the exception has been released; QoreExceptionWrapper.getMessage() does not call the method then, and
        // returns this message itself (QoreExceptionWrapper.RELEASED_MESSAGE, which this text must match)
        return jenv->NewStringUTF("Qore exception (the message is unavailable: the exception has been taken by Qore, "
            "or released by the shutdown of the jni module)");
    }
    std::shared_ptr<JniExceptionHandle> handle = jni_handle_get<JniExceptionHandle>(ptr);
    ExceptionSink* xsink = &handle->sink;

    // Java can get the message on any thread, also one that Java started, which is not attached to Qore: the thread
    // is attached for the conversion of the code and the description, as a description that cannot be converted to
    // UTF-8 raises a Qore exception, which uses the Qore thread state of the thread (qore#6828)
    QoreThreadAttachHelper attach_helper;
    try {
        attach_helper.attach();
    } catch (Exception& e) {
        // Throwable.getMessage() is called by uncaught exception handlers and loggers, also after the Qore library
        // has been shut down: a fixed message is returned instead of raising an exception
        return jenv->NewStringUTF("Qore exception (the message is unavailable: the thread cannot be attached to "
            "Qore)");
    }

    // no C++ exception may leave a JNI native method
    try {
        // the exception cannot be taken while it is read
        std::lock_guard<std::mutex> guard(handle->lock);
        if (!*xsink) {
            // taken after the handle was looked up
            return jenv->NewStringUTF("Qore exception (the message is unavailable: the exception has been taken by "
                "Qore, or released by the shutdown of the jni module)");
        }
        // the message in UTF-8: the code and the description can be in any encoding, and have NUL characters
        QoreString err_str(QCS_UTF8);
        jni_append_utf8(err_str, xsink->getExceptionErr());
        QoreString desc_str(QCS_UTF8);
        jni_append_utf8(desc_str, xsink->getExceptionDesc());

        QoreString jstr(QCS_UTF8);
        if (!err_str.empty()) {
            jstr.concat(err_str.c_str(), err_str.size());
            if (!desc_str.empty()) {
                jstr.concat(": ");
                jstr.concat(desc_str.c_str(), desc_str.size());
            }
        } else if (!desc_str.empty()) {
            jstr.concat(desc_str.c_str(), desc_str.size());
        } else {
            jstr.concat("No message");
        }

        //printd(LogLevel, "qore_exception_wrapper_get_message() xsink: %p %s\n", xsink, jstr.c_str());

        Env env(jenv);
        return env.newString(jstr.c_str(), jstr.size()).release();
    } catch (JavaException&) {
        // the Java exception (ex: an OutOfMemoryError) is pending
    } catch (const std::bad_alloc&) {
        jni_throw_out_of_memory(jenv, "cannot allocate the message of a Qore exception");
    }
    return nullptr;
} JNI_NATIVE_CATCH(jenv, nullptr)

static jstring JNICALL qore_object_class_name(JNIEnv* jenv, jclass, jlong ptr) try {
    // Qore code called by Java code is not part of the conversion of a constant's value (qore#7703)
    JniConstantScopeSuspend constant_scope_suspend;
    std::shared_ptr<JniObjectHandle> handle = jni_handle_get<JniObjectHandle>(ptr);
    QoreObject* obj = handle->getObject();

    Env env(jenv);
    return env.newString(obj->getClassName()).release();
} JNI_NATIVE_CATCH(jenv, nullptr)

static jboolean JNICALL qore_object_instance_of(JNIEnv* jenv, jclass, jlong ptr, jstring cname) try {
    // Qore code called by Java code is not part of the conversion of a constant's value (qore#7703)
    JniConstantScopeSuspend constant_scope_suspend;
    std::shared_ptr<JniObjectHandle> handle = jni_handle_get<JniObjectHandle>(ptr);
    QoreObject* obj = handle->getObject();

    Env env(jenv);
    // a Java thread that Java started is not attached to Qore, and has no Qore thread state: it is attached before
    // the Program context of the thread is looked up (qore#6828)
    QoreThreadAttachHelper attach_helper;
    try {
        attach_helper.attach();
    } catch (Exception& e) {
        jni_throw_runtime_exception(*env, "Unable to attach thread to Qore");
        return false;
    }

    Env::GetStringUtfChars class_name(env);
    if (class_name.set(cname)) {
        // the Java exception of the failure is pending
        return false;
    }
    // a name with a NUL character, which a class name cannot have, is the name of no class (qore#6738)
    if (class_name.hasNul()) {
        return false;
    }

    // it can happen that no Program in the context has jni data, as in a child Program that does not inherit the jni
    // data of its parent (qore#6801): the class is then looked up in the current Program, as the lookup needs no jni
    // data, or, with no current Program, in the global Java context Program, as for other calls from Java without a
    // Program context
    QoreProgram* pgm = jni_get_program_context();
    if (!pgm) {
        pgm = ::getProgram();
    }
    // a Java thread that Java started has no Program context: the class is looked up in the Program of the object,
    // where the object's own class is defined, before the global Java context Program, where a class of the object's
    // Program cannot be found (qore#6828); the object holds a dependency reference to its Program, which keeps it
    // valid as long as the weak reference of the handle keeps the object, and the lookup refuses a
    // Program that is being deleted
    if (!pgm) {
        pgm = obj->getProgram();
    }
    // holds the global context Program while the class is looked up in it (qore#6829)
    JniContextProgramHolder ctx_holder;
    if (!pgm) {
        pgm = Globals::getJavaContextProgram(ctx_holder);
        if (!pgm) {
            // the module is being shut down
            return false;
        }
    }
    ExceptionSink xsink;
    const QoreClass* cls = pgm->findClass(class_name.c_str(), &xsink);
    //printd(5, "qore_object_instance_of() cls: %p (%s) xsink: %d\n", cls, class_name.c_str(), (bool)xsink);
    if (!cls) {
        xsink.clear();
        return false;
    }
    assert(!xsink);
    return obj->validInstanceOf(*cls);
} JNI_NATIVE_CATCH(jenv, JNI_FALSE)

static bool jni_method_takes_extra_args(const QoreClass& cls, const char* name);

// exactly one of \a object_handle and \a closure_handle is set; the caller holds it for the call
static jobject qore_object_closure_call_internal(JNIEnv* jenv, jclass, QoreProgram* pgm,
        const JniObjectHandle* object_handle, const JniClosureHandle* closure_handle, jboolean save,
        jstring mname, jobjectArray args, const QoreMethod* m = nullptr,
        const QoreExternalMethodVariant* v = nullptr, bool flatten = false, bool call_bound_name = false,
        const JniSharedClassMatch* shared_match = nullptr) {
    assert(!object_handle != !closure_handle);
    assert(!call_bound_name || (m && !v));
    assert(!shared_match || (object_handle && call_bound_name));
    // must ensure that the thread is attached before executing Qore code, and before the Program context of the
    // thread is looked up: with no Program, or a Program with no jni data, the lookup uses the Qore thread state of
    // the thread, which a Java thread that Java started does not have until it is attached (qore#6828)
    Env env(jenv);
    // declared first: a Java exception is raised after everything below has been released
    JniJavaExceptionHolder java_ex(jenv);
    QoreThreadAttachHelper attach_helper;
    try {
        attach_helper.attach();
    } catch (Exception& e) {
        jni_throw_runtime_exception(*env, "Unable to attach thread to Qore");
        return nullptr;
    }
    // holds the global context Program, if the call is made in it (qore#6829); declared after the attachment, so that
    // it is released before the thread is detached, and before the entry below, so that the entry is left first
    JniContextProgramHolder ctx_holder;
    JniExternalProgramData* jpc = jni_get_context_unconditional(pgm, ctx_holder);

    QoreJniStackLocationHelper slh;

    // a method or closure runs under the sandbox of the code that handed the object or the closure to Java,
    // whatever thread Java calls it on
    std::optional<QoreSandboxCaptureHelper> sch;
    if (object_handle) {
        sch.emplace(object_handle->getSandbox());
    } else {
        sch.emplace(closure_handle->getSandbox());
    }

    ExceptionSink xsink;
    JniJavaExceptionTaker java_ex_context(java_ex);
    try {
        // raised before the handlers below run
        JniJavaExceptionHolder call_ex(jenv);
        // set program context before converting arguments
        std::optional<JniProgramEntryHelper> pch;
        JniJavaExceptionTaker java_ex_entry(call_ex);
        pch.emplace(&xsink, pgm);
        if (xsink) {
            throw XsinkException(xsink);
        }
        // the class of a registered shared class is compared within this entry of the receiver's Program, which keeps
        // its namespace, before any of the call's code: a call that is refused here has run the Program's entry and exit
        // handlers once, as any call into the Program does, and nothing else of it.  The entry is left before the
        // refusal is raised in Java, so that the exit handler runs with no Java exception pending; the refusal is the
        // error of the call, and an error of the exit handler is dropped
        if (shared_match && !jni_shared_class_matches(*object_handle->getObject()->getClass(), pgm, *shared_match)) {
            pch.reset();
            xsink.clear();
            jni_throw_runtime_exception(*env, "Invalid object in generated Qore method call: the object is not an "
                "instance of the class of the method");
            return nullptr;
        }
        // the Java varargs array of a variadic method bound to another class than the object's is passed as separate
        // arguments only if the object's own method of the name takes them (see java_class_builder_do_normal_call());
        // decided here, within the entry of the object's Program, which keeps its classes' data
        if (call_bound_name && flatten) {
            flatten = jni_method_takes_extra_args(*object_handle->getObject()->getClass(), m->getName());
        }

#ifdef DEBUG
        // a test can throw a C++ exception here, in the Program's context (see Jni::dbg_jni_native_throw())
        dbg_jni_native_throw_point();
#endif

        jsize len = args ? env.getArrayLength(args) : 0;
        ReferenceHolder<QoreListNode> qore_args(&xsink);
        JniJavaExceptionTaker java_ex_args(call_ex);

        if (len) {
            Array::getArgList(qore_args, env, args, pgm,
                (flatten || (v && (v->getCodeFlags() & QCF_USES_EXTRA_ARGS))) ? true : false);
        }

        QoreObject* obj;

        ValueHolder val(&xsink);
        JniJavaExceptionTaker java_ex_rv(call_ex);
        if (object_handle) {
            // this is a method call
            obj = object_handle->getObject();
            if (!m) {
                Env::GetStringUtfChars method_name(env, mname);
                // a method name is a NUL-terminated string, so a name with a NUL character is refused (qore#6738)
                val = obj->evalMethod(method_name.name("method name", "method names"), *qore_args, &xsink);
                printd(5, "qore_object_closure_call_internal() %s::%s() (v: %p) %d arg(s) obj: %p pgm: %p cpgm: %p " \
                    "opgm: %p\n", obj->getClassName(), method_name.c_str(), v, (int)len, obj, pgm,
                    obj->getClass()->getProgram(), obj->getProgram());
            } else {
                printd(5, "qore_object_closure_call_internal() %s::%s() (v: %p id: %d) %d arg(s) obj: %p\n",
                    m->getClassName(), m->getName(), v, m->getClass()->getID(), (int)len, obj);
                if (call_bound_name) {
                    // the object's class stands in for the method's class: its own method of the bound name is called
                    val = obj->evalMethod(m->getName(), *qore_args, &xsink);
                } else {
                    val = obj->evalMethodVariant(*m, v, *qore_args, &xsink);
                }
            }
        } else {
            obj = nullptr;
            // otherwise must be a closure / call reference
            const ResolvedCallReferenceNode* call = closure_handle->getCall();
            val = call->execValue(*qore_args, &xsink);
        }

        if (xsink) {
            throw XsinkException(xsink);
        }

        //printd(5, "qore_object_closure_call_internal() method: '%s::%s()' rv: %s\n", obj->getClassName(),
        //  method_name.c_str(), val->getFullTypeName());

        if (save && save_object(env, *val, pgm, xsink)) {
            return nullptr;
        }

        return QoreToJava::toAnyObject(env, *val, jpc);
    } catch (jni::Exception& e) {
        e.convert(&xsink);
        QoreToJava::wrapException(env, xsink);
    } catch (const std::bad_alloc& e) {
        // translate OOM C++ exception to a Java exception
        jni_throw_out_of_memory(*env, e.what());
    } catch (const std::exception& e) {
        // translate unknown C++ exceptions to a Java exception
        jni_throw_error(*env, e.what());
    } catch (...) {
        // translate unknown C++ exception to a Java exception
        jni_throw_error(*env, "Unknown exception type");
    }
    return nullptr;
}

// calls a method of a Qore object or a closure in the Program of the pointer that Java passed
// (QoreObject.callMethod0(), QoreClosure.call0() and their variants, which pass QoreURLClassLoader.getProgramPtr()),
// which is validated and held, as it can have been deleted (see JniJavaProgramRef)
static jobject qore_object_closure_call_java_ptr(JNIEnv* jenv, jclass jcls, jlong ptr, jlong obj_ptr, bool is_method,
        jboolean save, jstring mname, jobjectArray args) {
    Env env(jenv);
    // the thread is attached before the Program is entered
    // declared first: a Java exception is raised after everything below has been released
    JniJavaExceptionHolder java_ex(jenv);
    QoreThreadAttachHelper attach_helper;
    try {
        attach_helper.attach();
    } catch (Exception& e) {
        jni_throw_runtime_exception(*env, "Unable to attach thread to Qore");
        return nullptr;
    }
    // the handle is validated and held for the call, whichever kind the native method takes
    std::shared_ptr<JniObjectHandle> object_handle;
    std::shared_ptr<JniClosureHandle> closure_handle;
    if (is_method) {
        object_handle = jni_handle_get<JniObjectHandle>(obj_ptr);
        if (!mname) {
            jni_throw_runtime_exception(*env, "the name of the Qore method to call is null");
            return nullptr;
        }
    } else {
        closure_handle = jni_handle_get<JniClosureHandle>(obj_ptr);
    }
    ExceptionSink java_pgm_xsink;
    // the method of an existing object, or the closure, is a callback, which runs in its own Program: a Program that
    // Java names and that the calling code cannot reach is not used (qore#7023)
    JniJavaProgramRef java_pgm(env, java_pgm_xsink, ptr, true);
    QoreProgram* pgm = java_pgm.get();
    // a refused Program is not used: the call is made in the context of the callback's own Program, which is entered
    // first (see jni_enter_call_program()), so that its jni data cannot be destroyed during the call; a Program with no
    // jni data, or one that has been deleted, leaves the context of the calling code
    ExceptionSink entry_xsink;
    std::optional<JniProgramEntryHelper> epch;
    JniJavaExceptionTaker java_ex_entry(java_ex);
    if (!pgm && ptr) {
        pgm = object_handle ? object_handle->getObject()->getProgram() : closure_handle->getCall()->getProgram();
        if (pgm && pgm != ::getProgram() && jni_enter_call_program(epch, pgm, &entry_xsink)) {
            QoreToJava::wrapException(env, entry_xsink);
            return nullptr;
        }
    }
    return qore_object_closure_call_internal(jenv, jcls, pgm, object_handle.get(), closure_handle.get(), save, mname,
        args);
}

static jobject JNICALL qore_object_call_method(JNIEnv* jenv, jclass jcls, jlong ptr, jlong obj_ptr,
        jstring mname, jobjectArray args) try {
    // Qore code called by Java code is not part of the conversion of a constant's value (qore#7703)
    JniConstantScopeSuspend constant_scope_suspend;
    return qore_object_closure_call_java_ptr(jenv, jcls, ptr, obj_ptr, true, false, mname, args);
} JNI_NATIVE_CATCH(jenv, nullptr)

static jobject JNICALL qore_object_call_method_save(JNIEnv* jenv, jclass jcls, jlong ptr, jlong obj_ptr,
        jstring mname, jobjectArray args) try {
    // Qore code called by Java code is not part of the conversion of a constant's value (qore#7703)
    JniConstantScopeSuspend constant_scope_suspend;
    return qore_object_closure_call_java_ptr(jenv, jcls, ptr, obj_ptr, true, true, mname, args);
} JNI_NATIVE_CATCH(jenv, nullptr)

static jobject JNICALL qore_closure_call(JNIEnv* jenv, jclass jcls, jlong ptr, jlong obj_ptr,
        jobjectArray args) try {
    // Qore code called by Java code is not part of the conversion of a constant's value (qore#7703)
    JniConstantScopeSuspend constant_scope_suspend;
    return qore_object_closure_call_java_ptr(jenv, jcls, ptr, obj_ptr, false, false, nullptr, args);
} JNI_NATIVE_CATCH(jenv, nullptr)

static jobject JNICALL qore_closure_call_save(JNIEnv* jenv, jclass jcls, jlong ptr, jlong obj_ptr,
        jobjectArray args) try {
    // Qore code called by Java code is not part of the conversion of a constant's value (qore#7703)
    JniConstantScopeSuspend constant_scope_suspend;
    return qore_object_closure_call_java_ptr(jenv, jcls, ptr, obj_ptr, false, true, nullptr, args);
} JNI_NATIVE_CATCH(jenv, nullptr)

static jobject JNICALL qore_object_get_member_value(JNIEnv* jenv, jobject jobj, jlong obj_ptr,
        jstring member) try {
    // Qore code called by Java code is not part of the conversion of a constant's value (qore#7703)
    JniConstantScopeSuspend constant_scope_suspend;
    Env env(jenv);

    // declared first: a Java exception is raised after everything below has been released
    JniJavaExceptionHolder java_ex(jenv);
    QoreThreadAttachHelper attach_helper;
    try {
        attach_helper.attach();
    } catch (Exception& e) {
        jni_throw_runtime_exception(*env, "Unable to attach thread to Qore");
        return nullptr;
    }

    QoreJniStackLocationHelper slh;

    std::shared_ptr<JniObjectHandle> handle = jni_handle_get<JniObjectHandle>(obj_ptr);
    QoreObject* obj = handle->getObject();
    // the member is read (a memberGate() method can run) under the sandbox of the code that handed the object to Java
    QoreSandboxCaptureHelper sch(handle->getSandbox());

    QoreProgram* pgm = obj->getProgram();

    ExceptionSink xsink;
    ValueHolder rv(&xsink);
    JniJavaExceptionTaker java_ex_rv(java_ex);
    {
        JniProgramEntryHelper epch(&xsink, pgm);
        JniJavaExceptionTaker java_ex_entry(java_ex);
        if (xsink) {
            QoreToJava::wrapException(env, xsink);
            return nullptr;
        }

        Env::GetStringUtfChars mem(env);
        if (jni_get_java_name(env, mem, member, "member name", "member names")) {
            return nullptr;
        }
        rv = obj->evalMember(mem.c_str(), &xsink);
    }
    if (xsink) {
        QoreToJava::wrapException(env, xsink);
        return nullptr;
    }

    // holds the global context Program, if the value is converted in it (qore#6829)
    JniContextProgramHolder ctx_holder;
    JniJavaExceptionTaker java_ex_context(java_ex);
    JniExternalProgramData* jpc = jni_get_context_unconditional(pgm, ctx_holder);

    if (save_object(env, *rv, pgm, xsink)) {
        return nullptr;
    }

    try {
        return QoreToJava::toAnyObject(env, *rv, jpc);
    } catch (jni::Exception& e) {
        e.convert(&xsink);
        QoreToJava::wrapException(env, xsink);
        return nullptr;
    }
} JNI_NATIVE_CATCH(jenv, nullptr)

struct class_info_t {
    unsigned compressed_len;
    unsigned len;
    unsigned char* byte_code;
};

typedef std::map<const char*, class_info_t, ltstr> cmap_t;

DLLLOCAL extern cmap_t jar_cmap;

static jbyteArray JNICALL qore_url_classloader_get_cached_class(JNIEnv* jenv, jclass jcls, jstring bin_name) try {
    // Qore code called by Java code is not part of the conversion of a constant's value (qore#7703)
    JniConstantScopeSuspend constant_scope_suspend;
    Env env(jenv);
    Env::GetStringUtfChars bname(env, bin_name);
    // a name with a NUL character, which a class name in the cache cannot have, is not found; it would be cut at the
    // NUL character (qore#6738)
    if (bname.hasNul()) {
        return nullptr;
    }

    cmap_t::const_iterator i = jar_cmap.find(bname.c_str());
    if (i == jar_cmap.end()) {
        //printd(LogLevel, "qore_url_classloader_get_cached_class() '%s' not found\n", bname.c_str());
        return nullptr;
    }

    // decompress class data
    SimpleRefHolder<BinaryNode> b(new BinaryNode);
    DBG_JNI_ALLOC_FAIL_POINT(CachedClass);
    // not jni_preallocate(): the JVM calls this also on threads that are not attached to Qore, where no Qore exception
    // can be raised; Java gets an OutOfMemoryError
    if (b->preallocate(i->second.len)) {
        throw std::bad_alloc();
    }
    unsigned size = i->second.len;
    [[maybe_unused]] int rc = BZ2_bzBuffToBuffDecompress((char*)b->getPtr(), &size, (char*)i->second.byte_code,
        i->second.compressed_len, 0, 0);
    assert(!rc);
    assert(size == i->second.len);

    LocalReference<jbyteArray> array = env.newByteArray(b->size()).as<jbyteArray>();
    for (jsize j = 0; j < static_cast<jsize>(i->second.len); ++j) {
        env.setByteArrayElement(array, j, ((const char*)b->getPtr())[j]);
    }

    //printd(LogLevel, "qore_url_classloader_get_cached_class() FOUND '%s'\n", bname.c_str());
    return array.release();
} JNI_NATIVE_CATCH(jenv, nullptr)

// No C++ exception may cross a JNI boundary, including failures while resolving
// a generated handle, attaching a foreign thread, or converting arguments.
template <typename Result, typename Callback>
static Result generated_native_call(JNIEnv* jenv, Callback&& callback) {
    Env env(jenv);
    // the thread is attached before the exception sink is created, so that the sink is destroyed while the thread is
    // attached, and a failure to attach it is raised without a Qore exception, which needs the Qore thread state of
    // the thread (qore#6828)
    // declared first: a Java exception is raised after everything below has been released
    JniJavaExceptionHolder java_ex(jenv);
    QoreThreadAttachHelper attach_helper;
    try {
        attach_helper.attach();
    } catch (Exception& e) {
        jni_throw_runtime_exception(jenv, "Unable to attach thread to Qore");
        return Result{};
    }
    ExceptionSink xsink;
    JniJavaExceptionTaker java_ex_attach(java_ex);
    try {
        return callback(env, xsink);
    } catch (jni::Exception& e) {
        e.convert(&xsink);
        QoreToJava::wrapException(env, xsink);
    } catch (const std::bad_alloc& e) {
        jni_throw_out_of_memory(jenv, e.what());
    } catch (const std::exception& e) {
        jni_throw_runtime_exception(jenv, e.what());
    } catch (...) {
        jni_throw_runtime_exception(jenv, "Unknown exception in generated Qore binding");
    }
    return Result{};
}

static JniExternalProgramData* generated_program_context(QoreProgram* pgm, jlong program_id,
        JniExternalProgramData* caller_context = nullptr) {
    if (program_id != static_cast<jlong>(pgm->getProgramId())) {
        throw std::runtime_error("Invalid Qore Program ID in generated binding; regenerate the class");
    }
    auto* jpc = static_cast<JniExternalProgramData*>(pgm->getExternalData("jni"));
    if (!jpc) {
        // A Qore-only module can own constants without loading JNI itself. Its
        // metadata remains protected by the binding lease; conversion uses the
        // already-active caller's loader, as it did before entering the owner.
        jpc = caller_context;
    }
    if (!jpc) {
        throw std::runtime_error("The Qore Program that generated this class has no JNI context");
    }
    return jpc;
}

//! Calls the function with each class that the class was injected in place of, following the chain of injections
/** A class appears at most once, so that a chain that returns to a class it has visited ends
*/
static void jni_for_injected_as(const QoreClass& cls, std::set<qore_classid_t>& visited,
        const std::function<void(const QoreClass&)>& f) {
    for (const QoreClass* i = cls.getInjectedAsClass(); i && visited.insert(i->getID()).second;
            i = i->getInjectedAsClass()) {
        f(*i);
    }
}

//! Returns true if a class injection relates the receiver's class to the class of a method
/** Only a declared injection counts (Program::importClass() with injection, which needs \c PO_ALLOW_INJECTION): either
    the receiver's class, or a parent of it, was injected in place of the method's class or of a class that has the
    method's class in its hierarchy, or the method's class was injected in place of a class of the receiver.  A class
    that merely has the same name and signature does not.  The hierarchy is walked with libqore's flat view of it, as
    its depth and shape are not bounded.
*/
static bool jni_is_injected_receiver(const QoreClass& receiver, const QoreClass& method_class) {
    const qore_classid_t method_id = method_class.getID();
    bool found = false;
    std::set<qore_classid_t> visited;
    jni_for_injected_as(method_class, visited, [&] (const QoreClass& target) {
        if (!found && receiver.getClass(target.getID())) {
            found = true;
        }
    });
    if (found) {
        return true;
    }
    // the classes that the receiver's class, or a parent of it, stands in for: the method's class, or a class that
    // inherits it
    visited.clear();
    auto check = [&] (const QoreClass& target) {
        if (!found && (target.getID() == method_id || target.getClass(method_id))) {
            found = true;
        }
    };
    jni_for_injected_as(receiver, visited, check);
    QoreClassHierarchyIterator ci(receiver);
    while (!found && ci.next()) {
        jni_for_injected_as(ci.get(), visited, check);
    }
    return found;
}

//! Returns true if the class has a variant that takes variable arguments of a method of the given name
static bool jni_local_method_takes_extra_args(const QoreClass& cls, const char* name) {
    for (const QoreMethod* method : {cls.findLocalMethod(name), cls.findLocalStaticMethod(name)}) {
        if (!method) {
            continue;
        }
        QoreExternalFunctionIterator i(*method->getFunction());
        while (i.next()) {
            if (i.getVariant()->getCodeFlags() & QCF_USES_EXTRA_ARGS) {
                return true;
            }
        }
    }
    return false;
}

//! Returns true if the class or a parent of it has a variant that takes variable arguments of a normal or static method
//! of the given name, which a call of the method by name can select
static bool jni_method_takes_extra_args(const QoreClass& cls, const char* name) {
    if (jni_local_method_takes_extra_args(cls, name)) {
        return true;
    }
    QoreClassHierarchyIterator ci(cls);
    while (ci.next()) {
        if (jni_local_method_takes_extra_args(ci.get(), name)) {
            return true;
        }
    }
    return false;
}

static jobject JNICALL java_class_builder_do_normal_call(JNIEnv* jenv, jclass jcls, jstring mname, jlong qobj,
        jlong method_handle, jlong reserved, jobjectArray args) try {
    // Qore code called by Java code is not part of the conversion of a constant's value (qore#7703)
    JniConstantScopeSuspend constant_scope_suspend;
    return generated_native_call<jobject>(jenv, [&](Env& env, ExceptionSink& xsink) -> jobject {
        GeneratedBindingContext binding(method_handle, GeneratedBindingKind::Method, &xsink);
        if (!qobj || reserved) {
            throw std::runtime_error("Invalid object or variant in generated Qore method call");
        }
        std::shared_ptr<JniObjectHandle> handle = jni_handle_get<JniObjectHandle>(qobj);
        QoreObject* obj = handle->getObject();
        // the method is only called on an object of its class, also if the object has been deleted, which raises its
        // own error in the call
        const QoreMethod* method = binding->method;
        const QoreExternalMethodVariant* variant = static_cast<const QoreExternalMethodVariant*>(binding->variant);
        bool call_bound_name = false;
        bool flatten = false;
        // by class ID: libqore's instance checks also accept a class of the same name and signature in another
        // namespace or Program; copies of a class imported into another Program have the same ID
        // a registered shared class: the registrations are checked here, outside any entry of the object's Program, so
        // that a call on the object of a Program that did not register runs no code of that Program; the class itself
        // is compared within the call's entry of the receiver's Program (see qore_object_closure_call_internal())
        std::optional<JniSharedClassMatch> shared_match;
        if (!obj->getClass()->getClass(method->getClass()->getID())) {
            if (!jni_is_injected_receiver(*obj->getClass(), *method->getClass())) {
                JniSharedClassMatch match;
                if (!jni_shared_class_registered(env, obj->getProgram(), *method->getClass(), binding->pgm, match)) {
                    throw std::runtime_error("Invalid object in generated Qore method call: the object is not an "
                        "instance of the class of the method");
                }
                shared_match.emplace(std::move(match));
            }
            // a class injected for the method's class, or the same registered shared class of another Program: the
            // object's own method of the bound name is called, never the body of the method of the other class, and
            // never a name that the caller gives; the Java varargs array of the bound variant is passed as separate
            // arguments if the object's own method takes them, and otherwise as the list that it declares, which is
            // decided within the call's entry of the receiver's Program
            flatten = variant && (variant->getCodeFlags() & QCF_USES_EXTRA_ARGS);
            call_bound_name = true;
            variant = nullptr;
        }
        QoreProgram* pgm = obj->getProgram();
        if (!pgm) {
            // Builtin objects (for example reflection::Type) need not have an
            // object Program. Their registered binding supplies a live context.
            pgm = binding->pgm;
        }
        return qore_object_closure_call_internal(jenv, jcls, pgm, handle.get(), nullptr, true, mname, args,
            method, variant, flatten, call_bound_name, shared_match ? &*shared_match : nullptr);
    });
} JNI_NATIVE_CATCH(jenv, nullptr)

// the call of a generated method with the wrapper: its handle is held for the call
static jobject JNICALL java_class_builder_do_normal_call_held(JNIEnv* jenv, jclass jcls, jstring mname, jobject self,
        jlong method_handle, jlong reserved, jobjectArray args) try {
    // Qore code called by Java code is not part of the conversion of a constant's value (qore#7703)
    JniConstantScopeSuspend constant_scope_suspend;
    Env env(jenv);
    if (!self) {
        jni_throw_runtime_exception(jenv, "the Qore object of a generated method call is null");
        return nullptr;
    }
    // raises an IllegalStateException if the handle has been released
    jlong handle = env.callLongMethod(self, Globals::methodQoreObjectBaseEnterHandle, nullptr);
    JniHandleUseHelper use(env, self, Globals::methodQoreObjectBaseExitHandle);
    return java_class_builder_do_normal_call(jenv, jcls, mname, handle, method_handle, reserved, args);
} JNI_NATIVE_CATCH(jenv, nullptr)

static jobject JNICALL java_class_builder_do_static_call(JNIEnv* jenv, jclass jcls, jstring mname, jlong class_handle,
        jlong program_id, jlong method_handle, jlong reserved, jobjectArray args) try {
    // Qore code called by Java code is not part of the conversion of a constant's value (qore#7703)
    JniConstantScopeSuspend constant_scope_suspend;
    return generated_native_call<jobject>(jenv, [&](Env& env, ExceptionSink& xsink) -> jobject {
        // a static method is called in the Program of the class (qore#7023)
        GeneratedBindingContext binding(method_handle, GeneratedBindingKind::StaticMethod, &xsink, jni_check_governed_caller_reaches);
        GeneratedBindingContext cls(class_handle, GeneratedBindingKind::Class, &xsink, jni_check_governed_caller_reaches);
        generated_program_context(binding->pgm, program_id);
        if (reserved || cls->cls != binding->cls) {
            throw std::runtime_error("Invalid class or variant in generated Qore static method call");
        }
        return java_api_call_static_method_internal(jenv, nullptr, reinterpret_cast<jlong>(binding->pgm), false,
            true, nullptr, mname, args, binding->cls, binding->method,
            static_cast<const QoreExternalMethodVariant*>(binding->variant));
    });
} JNI_NATIVE_CATCH(jenv, nullptr)

static jobject JNICALL java_class_builder_do_function_call(JNIEnv* jenv, jclass jcls, jlong program_id,
        jlong function_handle, jlong reserved, jobjectArray args) try {
    // Qore code called by Java code is not part of the conversion of a constant's value (qore#7703)
    JniConstantScopeSuspend constant_scope_suspend;
    return generated_native_call<jobject>(jenv, [&](Env& env, ExceptionSink& xsink) -> jobject {
        // raised before generated_native_call() handles the errors
        JniJavaExceptionHolder call_ex(*env);
        // a function is called in the Program of the function (qore#7023)
        GeneratedBindingContext binding(function_handle, GeneratedBindingKind::Function, &xsink, jni_check_governed_caller_reaches);
        QoreProgram* pgm = binding->pgm;
        JniExternalProgramData* jpc = generated_program_context(pgm, program_id);
        if (reserved) {
            throw std::runtime_error("Invalid variant in generated Qore function call");
        }
        QoreJniStackLocationHelper slh;
        ReferenceHolder<QoreListNode> qore_args(&xsink);
        JniJavaExceptionTaker java_ex_args(call_ex);
        if (args && env.getArrayLength(args)) {
            Array::getArgList(qore_args, env, args, pgm, true);
        }
        ValueHolder rv(binding->function->evalFunction(binding->variant, *qore_args, pgm, &xsink), &xsink);
        JniJavaExceptionTaker java_ex_rv(call_ex);
        if (xsink) {
            throw XsinkException(xsink);
        }
        if (save_object(env, *rv, pgm, xsink)) {
            return nullptr;
        }
        return QoreToJava::toAnyObject(env, *rv, jpc);
    });
} JNI_NATIVE_CATCH(jenv, nullptr)

static jobject JNICALL java_class_builder_get_constant_value(JNIEnv* jenv, jclass jcls, jlong program_id,
        jlong constant_handle) try {
    // Qore code called by Java code is not part of the conversion of a constant's value (qore#7703)
    JniConstantScopeSuspend constant_scope_suspend;
    return generated_native_call<jobject>(jenv, [&](Env& env, ExceptionSink& xsink) -> jobject {
        // raised before generated_native_call() handles the errors
        JniJavaExceptionHolder call_ex(*env);
        JniExternalProgramData* caller_context = jni_get_context();
        // the value of a constant of the Program of the class or namespace (qore#7023); read by the static initializer
        // of the generated class, which the JDK's code runs for the code that first uses the class: the rule of class
        // loading (qore#7081)
        GeneratedBindingContext binding(constant_handle, GeneratedBindingKind::Constant, &xsink,
            jni_check_governed_caller_reaches_for_class_loading);
        JniExternalProgramData* jpc = generated_program_context(binding->pgm, program_id, caller_context);
        ValueHolder val(binding->constant->getReferencedValue(), &xsink);
        JniJavaExceptionTaker java_ex_rv(call_ex);
        return QoreToJava::toAnyObject(env, *val, jpc);
    });
} JNI_NATIVE_CATCH(jenv, nullptr)

static int load_module(Env& env, Env::GetStringUtfChars& mod_str, QoreProgram* pgm) {
    ExceptionSink xsink;
    if (ModuleManager::runTimeLoadModule(mod_str.c_str(), pgm, &xsink)) {
        // the code and the description can be in any encoding
        QoreString errdesc(QCS_UTF8);
        jni_append_utf8(errdesc, xsink.getExceptionErr());
        errdesc.concat(": ");
        jni_append_utf8(errdesc, xsink.getExceptionDesc());
        // the error is raised in Java only: the exception sink would report it as an unhandled exception
        xsink.clear();
        jni_throw_class_not_found(*env, errdesc);
        //printd(5, "load_module() '%s': %s\n", mod_str.c_str(), errdesc.c_str());
        return -1;
    }

    //printd(5, "load_module() '%s': OK\n", mod_str.c_str());
    return 0;
}

typedef int (*python_module_import_t)(ExceptionSink* xsink, QoreProgram* pgm, const char* module,
    const char* symbol);
//! the python module's import function, set once the module is loaded (see load_python_module())
static std::atomic<python_module_import_t> python_module_import_ptr{nullptr};
//! serializes the loading of the python module, which Java threads can do at the same time
static std::mutex python_module_load_lock;

// calls the python module's import function; load_python_module() must have succeeded first
static int python_module_import(ExceptionSink* xsink, QoreProgram* pgm, const char* module, const char* symbol) {
    python_module_import_t f = python_module_import_ptr.load(std::memory_order_acquire);
    assert(f);
    return f(xsink, pgm, module, symbol);
}

// throws a Java exception and return -1 on failure
/** The module is loaded once: threads that need it at the same time wait for the first one, and the import function
    is published only once it is resolved.  The lock cannot be held against Python's GIL: the only work done with it
    that can take time is the loading of the python module when it is not loaded, and then no thread holds the GIL;
    when the module is loaded already (ex: with \c %requires), loading it again only finds it.
*/
int load_python_module(Env& env, QoreProgram* pgm) {
    if (python_module_import_ptr.load(std::memory_order_acquire)) {
        return 0;
    }

    std::lock_guard<std::mutex> guard(python_module_load_lock);
    if (python_module_import_ptr.load(std::memory_order_relaxed)) {
        return 0;
    }
    ExceptionSink xsink;
    if (ModuleManager::runTimeLoadModule("python", pgm, &xsink)) {
        QoreToJava::wrapException(env, xsink);
        return -1;
    }
    printd(5, "load_python_module() python module loaded\n");

    python_module_import_t f = (python_module_import_t)dlsym(RTLD_DEFAULT, "python_module_import");
    if (!f) {
        jni_throw_runtime_exception(*env, "python_module_import() symbol not found");
        return -1;
    }
    printd(5, "load_python_module() python_module_import symbol resolved\n");
    python_module_import_ptr.store(f, std::memory_order_release);
    return 0;
}

// Imports the Python module of the class of a pythonmod.<module>.<path> Java name into the Program
/** @param pymod the first segment of the module (after \c pythonmod.)
    @param qpath the rest of the name as a Qore path (\c "::" separators): the module's further segments and the class

    The module is everything between \c pythonmod. and the last segment, as for the listing of a package (see
    qore_url_classloader_get_classes_in_namespace()): \c pythonmod.json.encoder.JSONEncoder imports \c json.encoder.

    @return 0 for OK, -1 if a Java exception was raised
*/
static int import_python_module_for_class(Env& env, QoreProgram* pgm, const char* pymod, const QoreString& qpath) {
    QoreString lang_path(pymod);
    qore_offset_t last = qpath.rfind("::");
    if (last > 0) {
        lang_path.concat('.');
        lang_path.concat(qpath.c_str(), last);
        lang_path.replaceAll("::", ".");
    }

    ExceptionSink xsink;
    try {
        if (load_python_module(env, pgm)) {
            return -1;
        }
        printd(5, "import_python_module_for_class() python import path: '%s'\n", lang_path.c_str());
        if (python_module_import(&xsink, pgm, lang_path.c_str(), nullptr)) {
            QoreToJava::wrapException(env, xsink);
            return -1;
        }
    } catch (AbstractException& e) {
        e.convert(&xsink);
        QoreToJava::wrapException(env, xsink);
        return -1;
    }
    return 0;
}

static jbyteArray JNICALL qore_url_classloader_generate_byte_code(JNIEnv* jenv, jobject class_loader, jlong ptr,
        jstring nspath, jstring jname, jstring module, jboolean python, jboolean kotlin, jlong class_ptr) try {
    // Qore code called by Java code is not part of the conversion of a constant's value (qore#7703)
    JniConstantScopeSuspend constant_scope_suspend;
    Env env(jenv);
    if (!ptr) {
        jni_throw_runtime_exception(*env, "the class loader has no Qore Program");
        return nullptr;
    }
    // a class pointer is accepted only if the module's own code gave it for the innermost call that runs on this
    // thread: Java code must never supply a native class pointer, which would be used as a class of any Program, or
    // freed memory (qore#6854); this only compares pointers, it dereferences none; the Program that it was given for
    // is checked once the Program is validated, below
    if (class_ptr && !JniIssuedClassHelper::isIssued(reinterpret_cast<const void*>(class_ptr))) {
        jni_throw_runtime_exception(*env, "a Qore class pointer can only be given by the jni module's own code");
        return nullptr;
    }
    QoreString qpath;
    if (nspath) {
        Env::GetStringUtfChars jqpath(env, nspath);
        // with its length, so that a NUL character is refused below
        qpath.concat(jqpath.c_str(), jqpath.size());
    }

    // declared first: a Java exception is raised after everything below has been released
    JniJavaExceptionHolder java_ex(jenv);
    // must ensure that the thread is attached before calling Qore APIs
    QoreThreadAttachHelper attach_helper;
    try {
        attach_helper.attach();
    } catch (Exception& e) {
        jni_throw_runtime_exception(*env, "Unable to attach thread to Qore");
        return nullptr;
    }

    ExceptionSink xsink;
    JniJavaExceptionTaker java_ex_attach(java_ex);
    try {
        // raised before the handlers below run
        JniJavaExceptionHolder call_ex(jenv);
#ifdef DEBUG
        // a test runs code here while the class pointer is issued on this thread (qore#6854)
        if (class_ptr && dbg_jni_context_gate_set.load(std::memory_order_acquire)) {
            dbg_jni_run_context_gate(DbgJniGatePoint::IssuedClass);
        }
        // a test loads the class that is being defined in another thread (qore#10387)
        if (!class_ptr && dbg_jni_context_gate_set.load(std::memory_order_acquire)) {
            dbg_jni_run_context_gate(DbgJniGatePoint::Generate);
        }
#endif
        // the namespace path, the Java name and the module name are NUL-terminated strings in Qore, at whose first NUL
        // character they would be cut: a name with one is refused (qore#6738)
        jni_check_name(qpath.c_str(), qpath.size(), "Qore namespace path", "Qore namespace paths");
        if (jname) {
            Env::GetStringUtfChars jname_str(env, jname);
            jname_str.name("Java class name", "Java class names");
        }

        // generating the byte code of a Java class for a Qore class reads the Program's definitions under its parse
        // lock and runs none of its code, so the Program is not entered when it is current: a module command that
        // defines or imports a Java class that extends a Qore class generates the byte code of its superclass while
        // the Program can have code pending, which no runtime entry is allowed into (qore#6785); see
        // jni_enter_program_for_class_add().  xsink, declared above, outlives the entry, which uses it when it is left.
        // The Program pointer is the class loader's, which Java passed: the Program can have been deleted, and is
        // validated and held, and entered as above (see JniJavaProgramRef)
        JniJavaProgramRef java_pgm(env, xsink, ptr, class_loader, JniOriginRule::ClassLoading);
        JniJavaExceptionTaker java_ex_entry(call_ex);
        QoreProgram* pgm = java_pgm.get();
        // the class pointer was given for this Program: one given for another Program is refused (qore#6854)
        if (class_ptr && !JniIssuedClassHelper::isIssued(reinterpret_cast<const void*>(class_ptr), pgm)) {
            jni_throw_runtime_exception(*env, "a Qore class pointer can only be given by the jni module's own code");
            return nullptr;
        }
        // the parse lock is taken immediately after: when the Program is current and not entered, it is what keeps
        // the Program from being torn down while its definitions are read; it is re-entrant, and the byte code
        // generation below takes it again
        CurrentProgramRuntimeExternalParseContextHelper parse_lock;
        if (!parse_lock) {
            throw BasicException("could not attach to deleted Qore Program during Java byte code generation");
        }

        JniExternalProgramData* jpc = static_cast<JniExternalProgramData*>(pgm->getExternalData("jni"));
        if (!jpc) {
            //printd(5, "pgm: %p\n", pgm);
            jni_throw_runtime_exception(*env, "No JNI context for Qore Program");
            return nullptr;
        }

        if (!Globals::classJavaClassBuilder) {
            jni_throw_runtime_exception(*env, "bytecode generation unavailable; cannot " \
                "perform dynamic imports in Java");
            return nullptr;
        }

        QoreString modstr;
        if (module) {
            Env::GetStringUtfChars mod_str(env, module);
            mod_str.name("module name", "module names");
            printd(5, "qore_url_classloader_generate_byte_code() mod: '%s' python: %d kotlin: %d\n", mod_str.c_str(),
                python, kotlin);
            modstr = mod_str.c_str();
            if (!python && !kotlin) {
                if (load_module(env, mod_str, pgm)) {
                    return nullptr;
                }
            } else if (python) {
                qpath.insert("::", 0);
                qpath.insert(mod_str.c_str(), 0);
                qpath.insert("::Python::", 0);
            } else {
                // kotlin
                qpath.insert("::", 0);
                qpath.insert(mod_str.c_str(), 0);
                qpath.insert("::Kotlin::", 0);
            }
        }
        printd(5, "qore_url_classloader_generate_byte_code() p: %p path: '%s' (mod: %p) class_loader: %x\n", pgm,
            qpath.c_str(), modstr.c_str(),
            env.callIntMethod(class_loader, jni::Globals::methodObjectHashCode, nullptr));

        return jpc->generateByteCode(env, class_loader, qpath, jname, modstr.empty() ? nullptr : modstr.c_str(),
            reinterpret_cast<const QoreClass*>(class_ptr)).release();
    } catch (jni::JavaException& e) {
        e.convert(&xsink);
        QoreToJava::wrapException(env, xsink);
    } catch (jni::Exception& e) {
        e.convert(&xsink);
        QoreToJava::wrapException(env, xsink);
    } catch (const std::bad_alloc& e) {
        // translate OOM C++ exception to a Java exception
        jni_throw_out_of_memory(*env, e.what());
    } catch (const std::exception& e) {
        // translate unknown C++ exceptions to a Java exception
        jni_throw_error(*env, e.what());
    } catch (...) {
        // translate unknown C++ exception to a Java exception
        jni_throw_error(*env, "Unknown exception type");
    }
    return nullptr;
} JNI_NATIVE_CATCH(jenv, nullptr)

static void JNICALL qore_url_classloader_import_python_module(JNIEnv* jenv, jobject class_loader, jlong ptr,
        jstring nspath, jstring module) try {
    // Qore code called by Java code is not part of the conversion of a constant's value (qore#7703)
    JniConstantScopeSuspend constant_scope_suspend;
    Env env(jenv);
    if (!ptr) {
        jni_throw_runtime_exception(*env, "the class loader has no Qore Program");
        return;
    }
    // must ensure that the thread is attached before calling Qore APIs
    QoreThreadAttachHelper attach_helper;
    try {
        attach_helper.attach();
    } catch (Exception& e) {
        jni_throw_runtime_exception(*env, "Unable to attach thread to Qore");
        return;
    }

    ExceptionSink xsink;
    try {
        QoreString qpath;
        {
            Env::GetStringUtfChars jqpath(env, nspath);
            // with its length, so that a NUL character is refused
            qpath.concat(jqpath.c_str(), jqpath.size());
        }
        jni_check_name(qpath.c_str(), qpath.size(), "Qore namespace path", "Qore namespace paths");
        Env::GetStringUtfChars pymod(env, module);
        pymod.name("module name", "module names");
        // the Program pointer is the class loader's, which Java passed: the Program can have been deleted, and is
        // validated, held and entered (see JniJavaProgramRef)
        JniJavaProgramRef java_pgm(env, xsink, ptr, class_loader, JniOriginRule::ClassLoading);
        // the Program's parse lock is not taken here, as Python code runs while the module is imported (a module
        // command or a compile in the Program that generates the class can hold that lock already, as for the listing
        // of a package)
        import_python_module_for_class(env, java_pgm.get(), pymod.c_str(), qpath);
    } catch (jni::JavaException& e) {
        e.convert(&xsink);
        QoreToJava::wrapException(env, xsink);
    } catch (jni::Exception& e) {
        e.convert(&xsink);
        QoreToJava::wrapException(env, xsink);
    } catch (const std::bad_alloc& e) {
        // translate OOM C++ exception to a Java exception
        jni_throw_out_of_memory(*env, e.what());
    } catch (const std::exception& e) {
        // translate unknown C++ exceptions to a Java exception
        jni_throw_error(*env, e.what());
    } catch (...) {
        // translate unknown C++ exception to a Java exception
        jni_throw_error(*env, "Unknown exception type");
    }
} JNI_NATIVE_CATCH(jenv)

typedef std::map<const char*, const QoreListNode*, ltstr> mod_dep_map_t;
static bool is_module(const QoreNamespace* parent, const char* name, const QoreHashNode* all_mod_info,
        mod_dep_map_t& mod_dep_map) {
    // Direct membership: parent namespace was contributed to by `name`.  Use
    // QoreNamespace::isFromModule() so namespaces with multiple contributors
    // (e.g. ::HttpServer fed by HttpServerUtil and qorus's HttpServer module)
    // are attributed to every contributor — the old single-string getModuleName()
    // check missed all but the canonical first contributor.
    if (parent->isFromModule(name)) {
        return true;
    }
    const char* mod = parent->getModuleName();
    if (!mod) {
        return false;
    }

    if (!all_mod_info) {
        return false;
    }

    const QoreListNode* reexport_list = nullptr;

    // see if we have the reexport list already
    mod_dep_map_t::iterator i = mod_dep_map.lower_bound(mod);
    if (i == mod_dep_map.end() || !strcmp(i->first, mod)) {
        const QoreHashNode* mod_info = all_mod_info->getKeyValue(name).get<QoreHashNode>();
        if (!mod_info) {
            return false;
        }
        reexport_list = mod_info->getKeyValue("reexported-modules").get<QoreListNode>();
        if (!reexport_list) {
            return false;
        }
        mod_dep_map.insert(i, mod_dep_map_t::value_type(mod, reexport_list));
    } else {
        reexport_list = i->second;
    }

    ConstListIterator li(reexport_list);
    while (li.next()) {
        const QoreValue v = li.getValue();
        if (v.getType() == NT_STRING) {
            QoreStringValueHelper str(v);
            if (mod && !strcmp(str->c_str(), mod)) {
                return true;
            }
        }
    }

    //printd(5, "is_module() NOT parent: '%s' mod: %s; not in reexport list\n", parent->getName(), mod ? mod : "n/a");
    return false;
}

static const QoreNamespace* get_module_root_ns_intern(const char* name, QoreProgram* mod_pgm,
        const QoreHashNode* all_mod_info, mod_dep_map_t& mod_dep_map, bool check_mod) {
    // try to find the namespace immediately
    {
        QoreString n(name);
        if (islower(*name)) {
            char* p = (char*)n.c_str();
            // convert first letter to upper case
            *p = *p - 32;
        }
        const QoreNamespace* ns = mod_pgm->findNamespace(n);
        if (ns && ns->isFromModule(name)) {
            return ns;
        }
    }

    const QoreNamespace* root_ns = mod_pgm->getRootNS();
    QoreNamespaceConstIterator i(*root_ns);
    while (i.next()) {
        const QoreNamespace* ns = &i.get();
        if (!check_mod) {
            if (!strcmp(ns->getName(), name)) {
                return ns;
            }
            continue;
        }

        // Use isFromModule() membership test so namespaces with multiple module
        // contributors are matched on any contributor, not just the canonical first.
        if (!ns->isFromModule(name)) {
            continue;
        }
        //printd(5, "get_module_root_ns_intern('%s') found\n", name);
        // try to find parent ns
        while (true) {
            const QoreNamespace* parent = ns->getParent();
            if (!is_module(parent, name, all_mod_info, mod_dep_map)) {
                //printd(5, "get_module_root_ns_intern('%s') invalid parent '%s'\n", name, parent->getName());
                break;
            }
            ns = parent;
            //printd(5, "get_module_root_ns_intern('%s') got parent '%s'\n", name, ns->getName());
        }
        //printd(5, "get_module_root_ns_intern('%s') returning '%s'\n", name, ns->getName());
        return ns;
    }
    return nullptr;
}

const QoreNamespace* get_class_module_root_ns(const QoreClass& qc, const char* name) {
    const QoreNamespace* ns = qc.getNamespace();
    // a class declared outside any namespace contributed to by its module (a shadow / injection
    // module class) has no module root namespace; the legacy qore.<class-path> form is correct there
    if (!ns || !ns->isFromModule(name)) {
        return nullptr;
    }

    ReferenceHolder<QoreHashNode> all_mod_info(MM.getModuleHash(), nullptr);
    mod_dep_map_t mod_dep_map;

    // walk up to the earliest ancestor still provided by the module, exactly as
    // get_module_root_ns_intern() does once it has found a namespace from the module
    while (true) {
        const QoreNamespace* parent = ns->getParent();
        if (!parent || !is_module(parent, name, *all_mod_info, mod_dep_map)) {
            break;
        }
        ns = parent;
    }
    //printd(5, "get_class_module_root_ns('%s', '%s') -> '%s'\n", qc.getName(), name, ns->getPath(true).c_str());
    return ns;
}

// count of teardown notifications received for Programs; also tells get_module_root_ns() whether a Program was torn
// down while it searched without the cache lock
static size_t qmnc_purge_count = 0;

const QoreNamespace* get_module_root_ns(const char* name, QoreProgram* mod_pgm) {
    size_t purges;
    {
        QmncLocker al;
        purges = qmnc_purge_count;
        qmnpc_t::const_iterator pi = qmnc_ref().find(mod_pgm);
        if (pi != qmnc_ref().end()) {
            qmnc_t::const_iterator i = pi->second.find(name);
            if (i != pi->second.end()) {
                return i->second;
            }
        }
    }

    // The namespace is searched without the cache lock, as the search calls the module manager, which takes its own
    // mutex: libqore holds that mutex while it destroys a module that failed to load, which runs this module's
    // program cleanup callback and so purge_module_root_ns_cache(), which takes the cache lock.  Holding the cache
    // lock here made a lock-order inversion that deadlocked both threads (qorus-core: a service's module that failed
    // to load against a service's Java class being generated) and then every thread that loaded a module.
#ifdef DEBUG
    ++qmnc_searches;
    if (qmnc_lock_depth) {
        ++qmnc_locked_searches;
    }
#endif
    ReferenceHolder<QoreHashNode> all_mod_info(MM.getModuleHash(), nullptr);
    mod_dep_map_t mod_dep_map;

    // look for a public namespace and then find the earliest ancestor provided by the module
    const QoreNamespace* rv = get_module_root_ns_intern(name, mod_pgm, *all_mod_info, mod_dep_map, true);
    if (!rv) {
        rv = get_module_root_ns_intern(name, mod_pgm, *all_mod_info, mod_dep_map, false);
    }
    // mod_pgm may be a consumer Program that loaded the module via a non-reexporting
    // dependency chain (e.g. mod_pgm `%requires Foo` and Foo `%requires Bar` without
    // reexport — Bar's namespace doesn't reach mod_pgm).  Fall back to any user-module
    // Program that has the module's namespace registered, so emission stays consistent
    // regardless of which consumer is currently driving codegen.  Without this the same
    // class can be emitted under two different binary names depending on context (legacy
    // qore.<class-path> vs. canonical qoremod.<mod>.<rest>), and JVM later rejects the
    // mismatch with NoClassDefFoundError on cross-loader resolution.
    if (!rv && all_mod_info) {
        ConstHashIterator hi(*all_mod_info);
        while (hi.next()) {
            QoreProgram* probe = ModuleManager::findUserModuleProgram(hi.getKey());
            if (!probe || probe == mod_pgm) {
                continue;
            }
            mod_dep_map_t probe_dep_map;
            rv = get_module_root_ns_intern(name, probe, *all_mod_info, probe_dep_map, true);
            if (!rv) {
                rv = get_module_root_ns_intern(name, probe, *all_mod_info, probe_dep_map, false);
            }
            if (rv) {
                break;
            }
        }
    }
    if (rv) {
        QmncLocker al;
        // a Program torn down during the search can be mod_pgm or the Program owning rv, whose entries are gone: the
        // answer is not cached then, as an entry added now would outlive its Program; another thread can also have
        // cached the same answer in the meantime, and the first one is kept
        if (qmnc_purge_count == purges) {
            qmnc_ref()[mod_pgm].emplace(name, rv);
        }
    }
    return rv;
}

void purge_module_root_ns_cache(QoreProgram* mod_pgm) {
    if (jni::Jvm::isForkedChild()) {
        // a child process created with fork() after the JVM was started: the cache is used only for Java, which
        // cannot be used here, and a thread of the parent can have held its lock when the process was created
        return;
    }
    QmncLocker al;
    ++qmnc_purge_count;
    qmnc_ref().erase(mod_pgm);
}

size_t get_module_root_ns_cache_purge_count() {
    QmncLocker al;
    return qmnc_purge_count;
}

#ifdef DEBUG
size_t get_module_root_ns_search_count(bool locked) {
    return locked ? qmnc_locked_searches.load() : qmnc_searches.load();
}
#endif

size_t get_module_root_ns_cache_program_count() {
    QmncLocker al;
    return qmnc_ref().size();
}

static void get_java_pfx(QoreString& java_pfx, jboolean python, jboolean kotlin, const char* mod_str,
        QoreString& lang_path, const char* qname) {
    assert(java_pfx.empty());
    if (*mod_str) {
        if (python) {
            java_pfx = "pythonmod.";
        } else if (kotlin) {
            java_pfx = "kotlinmod.";
        } else {
            java_pfx = "qoremod.";
        }
        if (python || kotlin) {
            if (!lang_path.empty()) {
                java_pfx.concat(lang_path.c_str());
                java_pfx.concat('.');
            }
        } else {
            java_pfx.concat(mod_str);
            java_pfx.concat('.');
        }
    } else {
        if (python) {
            java_pfx = "python.";
            java_pfx += lang_path.c_str();
            java_pfx += ".";
        } else if (kotlin) {
            java_pfx = "kotlin.";
            java_pfx += lang_path.c_str();
            java_pfx += ".";
        } else {
            java_pfx = "qore.";
        }
    }

    if (!python && !kotlin && *qname) {
        if (!strncmp(qname, "::", 2)) {
            if (*(qname + 2)) {
                java_pfx.concat(qname + 2);
                java_pfx.replaceAll("::", ".");
                java_pfx.concat('.');
            }
        } else {
            java_pfx.concat(qname);
            java_pfx.replaceAll("::", ".");
            java_pfx.concat('.');
        }
    }
    assert(java_pfx.find("::") == -1);
    printd(5, "get_java_pfx() '%s' mod_str: '%s'\n", java_pfx.c_str(), mod_str ? mod_str : "n/a");
}

typedef std::vector<std::string> strlist_t;
static void get_string_list(strlist_t& l, std::string str, std::string separator = "::") {
    size_t start = 0;
    size_t len = separator.size();
    while (true) {
        size_t sep = str.find(separator, start);
        if (sep == std::string::npos) {
            break;
        }
        std::string element(str, start, sep - start);
        l.push_back(element);
        start = sep + len;
    }

    std::string element(str, start);
    l.push_back(element);
}

const QoreNamespace* find_ns_path(const QoreNamespace* ns, const char* ns_path) {
    strlist_t nslist;
    get_string_list(nslist, ns_path);
    for (std::string& i : nslist) {
        const QoreNamespace* nns = ns->findLocalNamespace(i.c_str());
        if (!nns) {
            printd(5, "find_ns_path() could not find ns '%s' in '%s'\n", i.c_str(), ns->getPath(true).c_str());
            return nullptr;
        }
        ns = nns;
    }
    printd(5, "find_ns_path() resolved '%s' -> %p (%s)\n", ns_path, ns, ns->getPath(true).c_str());
    return ns;
}

//! Returns true if \a ns declares any class, function, or constant that \a mod did not provide
/** Used to tell a namespace that a module *owns* from one that a module merely *publishes into*.
    A module that adds symbols to a namespace declared by the host program (or by another module)
    leaves the host's own symbols in that namespace with no module attribution; those symbols have
    no canonical \c qoremod.<mod>.<rest> name, so the legacy \c qore.<X> form is the only Java name
    they will ever have.

    @param ns the namespace to scan
    @param mod the module name to compare against; must not be nullptr

    @return true if at least one member of \a ns came from somewhere other than \a mod
*/
static bool ns_has_foreign_members(const QoreNamespace& ns, const char* mod) {
    assert(mod);
    {
        QoreNamespaceClassIterator i(ns);
        while (i.next()) {
            const char* m = i.get().getModuleName();
            if (!m || strcmp(m, mod)) {
                return true;
            }
        }
    }
    {
        QoreNamespaceFunctionIterator i(ns);
        while (i.next()) {
            const char* m = i.get().getModuleName();
            if (!m || strcmp(m, mod)) {
                return true;
            }
        }
    }
    {
        QoreNamespaceConstantIterator i(ns);
        while (i.next()) {
            const char* m = i.get().getModuleName();
            if (!m || strcmp(m, mod)) {
                return true;
            }
        }
    }
    return false;
}

static jobject JNICALL qore_url_classloader_get_classes_in_namespace(JNIEnv* jenv, jobject class_loader, jlong ptr,
        jstring qname, jstring module, jboolean python, jboolean kotlin, jboolean submodules, jobject arraylist) try {
    // Qore code called by Java code is not part of the conversion of a constant's value (qore#7703)
    JniConstantScopeSuspend constant_scope_suspend;
    Env env(jenv);
    // declared first: a Java exception is raised after everything below has been released
    JniJavaExceptionHolder java_ex(jenv);
    QoreThreadAttachHelper attach_helper;
    try {
        attach_helper.attach();
    } catch (Exception& e) {
        jni_throw_runtime_exception(*env, "Unable to attach thread to Qore");
        return nullptr;
    }
    JniJavaExceptionTaker java_ex_attach(java_ex);

    if (!ptr) {
        jni_throw_runtime_exception(*env, "the class loader has no Qore Program");
        return nullptr;
    }
    // the Program pointer is the class loader's, which Java passed: the Program can have been deleted, and is
    // validated, held and entered (see JniJavaProgramRef); declared before the other entries, so that it is left last
    ExceptionSink java_pgm_xsink;
    JniJavaProgramRef java_pgm(env, java_pgm_xsink, ptr, class_loader, JniOriginRule::ClassLoading);
    JniJavaExceptionTaker java_ex_entry(java_ex);
    QoreProgram* pgm = java_pgm.get();

    JniExternalProgramData* jpc = static_cast<JniExternalProgramData*>(pgm->getExternalData("jni"));
    if (!jpc) {
        jni_throw_runtime_exception(*env, "No JNI context for Qore Program");
        return nullptr;
    }

    ExceptionSink xsink;

    Env::GetStringUtfChars mod_str(env);
    std::string mod_str_storage;
    if (module) {
        if (mod_str.set(module)) {
            return nullptr;
        }
    }
    Env::GetStringUtfChars nsname(env);
    if (qname) {
        if (nsname.set(qname)) {
            return nullptr;
        }
    }
    // the module name and the namespace path are NUL-terminated strings in Qore, at whose first NUL character they
    // would be cut: a name with one is refused (qore#6738)
    if (jni_check_name(mod_str.c_str(), mod_str.size(), "module name", "module names", &xsink)
        || jni_check_name(nsname.c_str(), nsname.size(), "Qore namespace path", "Qore namespace paths", &xsink)) {
        jni_raise_in_java(env, xsink);
        return nullptr;
    }

    QoreString lang_path;

    if (python || kotlin) {
        if (module) {
            printd(5, "ms: '%s'\n", mod_str.c_str());
            lang_path.concat(mod_str.c_str());
            if (qname) {
                lang_path.concat('.');
            }
        }
        if (qname) {
            printd(5, "q: '%s'\n", nsname.c_str());
            if (python && !strncmp(nsname.c_str(), "::Python::", 10)) {
                lang_path.concat(nsname.c_str() + 10);
            } else if (kotlin && !strncmp(nsname.c_str(), "::Kotlin::", 10)) {
                lang_path.concat(nsname.c_str() + 10);
            } else {
                lang_path.concat(nsname.c_str());
            }
            if (lang_path.find("::") >= 0) {
                lang_path.replaceAll("::", ".");
            }
        }
    }

    printd(5, "qore_url_classloader_get_classes_in_namespace() qname: '%s' (%p) module: '%s' (%p) python: %d "
        "kotlin: %d lang_path: '%s' pgm: %p jpc: %p\n", nsname.c_str(), qname, mod_str.c_str(), module, python,
        kotlin, lang_path.c_str(), pgm, jpc);

    if (python) {
        try {
            if (load_python_module(env, pgm)) {
                return nullptr;
            }
            printd(5, "qore_url_classloader_get_classes_in_namespace() python import path: '%s'\n", lang_path.c_str());
            if (python_module_import(&xsink, pgm, lang_path.c_str(), nullptr)) {
                QoreToJava::wrapException(env, xsink);
                return nullptr;
            }
        } catch (AbstractException& e) {
            e.convert(&xsink);
            QoreToJava::wrapException(env, xsink);
            return nullptr;
        }
    }

    // Note: kotlin classes are already Java classes, no special module loading needed for pre-compiled JARs
    if (module && !python && !kotlin && load_module(env, mod_str, pgm)) {
        return nullptr;
    }

    try {
        // listing the classes of a namespace reads the Program's definitions under its parse lock and runs none of
        // its code, so the Program is not entered when it is current already, as it can have code pending, which no
        // runtime entry is allowed into (qore#6785); see jni_enter_program_for_class_add().  xsink, declared above,
        // outlives the entry, which uses it when it is left
        std::optional<JniProgramEntryHelper> epch;
        jni_enter_program_for_class_add(epch, pgm, xsink);
        // the parse lock is taken immediately after: when the Program is current and not entered, it is what keeps
        // the Program from being torn down while its namespaces are read
        CurrentProgramRuntimeExternalParseContextHelper parse_lock;
        if (!parse_lock) {
            throw BasicException("could not attach to deleted Qore Program to list the classes of a namespace");
        }

        const QoreNamespace* ns;
        if (python || kotlin) {
            QoreString ns_path = lang_path;
            ns_path.replaceAll(".", "::");
            ns = pgm->findNamespace(ns_path.c_str());
#if QORE_VERSION_CODE >= 10013
            // importing a Python module without public symbols creates no namespace: there are no classes to list
            if (ns && python && !module) {
                ValueHolder pm(ns->getReferencedKeyValue("python_module"), nullptr);
                std::string python_module;
                if (pm && pm->getType() == NT_STRING) {
                    QoreStringValueHelper pm_str(*pm);
                    python_module.assign(pm_str->c_str(), pm_str->size());
                    mod_str_storage = python_module;
                    mod_str = mod_str_storage.c_str();
                }
                printd(5, "python_module: '%s'\n", python_module.empty() ? "n/a" : python_module.c_str());
            }
#endif
            printd(5, "qore_url_classloader_get_classes_in_namespace() lang_path: '%s' => '%s' ns: %p\n",
                lang_path.c_str(), ns_path.c_str(), ns);
        } else if (qname) {
            ns = pgm->findNamespace(nsname.c_str());
            printd(5, "qore_url_classloader_get_classes_in_namespace() qname: '%s' ns: %p\n", nsname.c_str(), ns);
        } else {
            assert(module);
            ns = get_module_root_ns(mod_str.c_str(), pgm);
            printd(5, "qore_url_classloader_get_classes_in_namespace() loaded module mod_str: '%s' ns: %p (%s)\n",
                mod_str.c_str(), ns, ns ? ns->getPath(true).c_str() : "n/a");
            if (nsname) {
                ns = find_ns_path(ns, nsname.c_str());
            }
        }

#ifdef DEBUG
        {
            QoreStringNodeHolder name(pgm->getScriptPath());
            printd(5, "qore_url_classloader_get_classes_in_namespace() pgm: %p (%s) naname: '%s' " \
                "mod_str: '%s': ns: %p ('%s')\n", pgm,
                name ? name->c_str() : "n/a", nsname.c_str(), mod_str.c_str(), ns,
                ns ? ns->getPath(true).c_str() : "n/a");
        }
#endif
        if (ns) {
            QoreString java_pfx;

            // when set, members provided by this module are withheld from the legacy `qore.<X>`
            // listing while the rest of the namespace is still published; see below
            const char* skip_mod = nullptr;

            if (!mod_str && !ns->isRoot()) {
                // The lookup arrived via the legacy `qore.<X>` form (no module
                // qualifier).  Skip the rejection for multi-contributor
                // namespaces — if more than one module declared/extended the
                // namespace, no single module "owns" it and there is no
                // unambiguous canonical `qoremod.<mod>.<rest>` form to enforce.
                // Single-contributor namespaces still must be reached via the
                // canonical form unless the contributor was marked injected
                // with the `mark-module-injected` parse command.
                if (ns->getModuleCount() == 1) {
                    const char* mod = ns->getModuleName();
                    if (mod && !jpc->isInjectedModule(mod)) {
                        // A namespace has exactly one contributing module both when the module
                        // declared it and when the module merely published into a namespace the
                        // host program owns - Qore attributes a namespace to whichever module
                        // first creates the node in a Program, so a module loaded before the host
                        // declares its own symbols claims the host's namespace.  Rejecting the
                        // whole namespace in that case hides the host's own symbols, which have no
                        // module and therefore no canonical `qoremod.<mod>.<rest>` name: the legacy
                        // form is the only Java name they have.  Withhold just the module's own
                        // members instead, and keep the blanket rejection for a namespace whose
                        // every member really did come from the module.
                        if (ns_has_foreign_members(*ns, mod)) {
                            printd(5, "qore_url_classloader_get_classes_in_namespace() scanning ns %p "
                                "(single module %s, not injected, but namespace has foreign members; "
                                "withholding only %s's members)\n", ns, mod, mod);
                            skip_mod = mod;
                        } else {
                            printd(5, "qore_url_classloader_get_classes_in_namespace() not scanning ns %p "
                                "(from single module %s, not injected)\n", ns, mod);
                            return nullptr;
                        }
                    }
                }
            }

            // A re-exported Python class has a single wrapper, in its defining module. Collect the names
            // already imported below this package for compiler diagnostics without loading more modules.
            if (python && module && submodules) {
                size_t offset = ns->getPath(true).size() + 2;
                QoreNamespaceConstIterator child(*ns);
                while (child.next()) {
                    if (*child == ns) {
                        continue;
                    }
                    QoreString path(child->getPath(true).substr(offset).c_str());
                    path.replaceAll("::", ".");
                    QoreNamespaceClassIterator classes(child.get());
                    while (classes.next()) {
                        QoreStringMaker name("pythonmod.%s.%s.%s", lang_path.c_str(), path.c_str(),
                            classes.get().getName());
                        LocalReference<jstring> bin_name = env.newString(name.c_str());
                        jvalue arg;
                        arg.l = bin_name;
                        env.callBooleanMethod(arraylist, Globals::methodArrayListAdd, &arg);
                    }
                }
            }
            QoreNamespaceClassIterator i(*ns);
            while (i.next()) {
                const QoreClass& qc = i.get();
                const char* cls_name = qc.getName();

                // reachable only as `qoremod.<skip_mod>.<rest>`; see skip_mod above
                if (skip_mod) {
                    const char* cls_mod = qc.getModuleName();
                    if (cls_mod && !strcmp(cls_mod, skip_mod)) {
                        printd(5, "+ withholding class %s (from module %s)\n", cls_name, cls_mod);
                        continue;
                    }
                }

                // Skip Kotlin companion object inner classes (ending with $Companion or __Companion)
                // Only filter when processing Kotlin classes to avoid affecting other languages
                if (kotlin && (strstr(cls_name, "$Companion") || strstr(cls_name, "__Companion"))) {
                    printd(5, "+ skipping Kotlin companion object class %s\n", cls_name);
                    continue;
                }

                std::string pname;
                if (java_pfx.empty()) {
                    get_java_pfx(java_pfx, python, kotlin, mod_str.c_str(), lang_path, nsname.c_str());
                }
                pname = java_pfx.c_str();
                pname += cls_name;
                printd(5, "pname: '%s'\n", pname.c_str());

#ifdef DEBUG
                std::string cnsn = qc.getNamespacePath();
                printd(5, "CLASS %s (%p) nsp: '%s' (%s)\n", cls_name, &qc, cnsn.c_str(), pname.c_str());
#endif
                printd(5, "qore_url_classloader_get_classes_in_namespace() pgm: %p '%s': qc: %p (%s -> %s)\n",
                    pgm, nsname.c_str(), &qc, cls_name, pname.c_str());
                assert(pname.find("::") == std::string::npos);

                // add to the ArrayList<String> var
                LocalReference<jstring> bin_name = env.newString(pname.c_str());

                jvalue jarg;
                jarg.l = bin_name;
                env.callBooleanMethod(arraylist, Globals::methodArrayListAdd, &jarg);
            }
            QoreNamespaceFunctionIterator fi(*ns);
            while (fi.next()) {
                if (skip_mod) {
                    const char* f_mod = fi.get().getModuleName();
                    if (f_mod && !strcmp(f_mod, skip_mod)) {
                        continue;
                    }
                }
                // if there is at least one, then create the special "$Functions" class
                if (java_pfx.empty()) {
                    get_java_pfx(java_pfx, python, kotlin, mod_str.c_str(), lang_path, nsname.c_str());
                }
                std::string pname = java_pfx.c_str();
                pname += JniImportedFunctionClassName;

                printd(5, "function pname: '%s'\n", pname.c_str());
                LocalReference<jstring> bin_name = env.newString(pname.c_str());

                jvalue jarg;
                jarg.l = bin_name;
                env.callBooleanMethod(arraylist, Globals::methodArrayListAdd, &jarg);

                break;
            }
            QoreNamespaceConstantIterator ci(*ns);
            while (ci.next()) {
                if (skip_mod) {
                    const char* c_mod = ci.get().getModuleName();
                    if (c_mod && !strcmp(c_mod, skip_mod)) {
                        continue;
                    }
                }
                // if there is at least one, then create the special "$Constants" class
                if (java_pfx.empty()) {
                    get_java_pfx(java_pfx, python, kotlin, mod_str.c_str(), lang_path, nsname.c_str());
                }
                std::string pname = java_pfx.c_str();
                pname += JniImportedConstantClassName;

                printd(5, "qore_url_classloader_get_classes_in_namespace() pgm: %p '%s' (%s)\n",
                    pgm, nsname.c_str(), pname.c_str());

                LocalReference<jstring> bin_name = env.newString(pname.c_str());

                jvalue jarg;
                jarg.l = bin_name;
                env.callBooleanMethod(arraylist, Globals::methodArrayListAdd, &jarg);

                break;
            }
            printd(5, "qore_url_classloader_get_classes_in_namespace() %s: DONE\n", nsname.c_str());
        }
    } catch (jni::Exception& e) {
        ExceptionSink xsink;
        e.convert(&xsink);
        QoreToJava::wrapException(env, xsink);
    } catch (const std::bad_alloc& e) {
        // translate OOM C++ exception to a Java exception
        jni_throw_out_of_memory(*env, e.what());
    } catch (const std::exception& e) {
        // translate unknown C++ exceptions to a Java exception
        jni_throw_error(*env, e.what());
    } catch (...) {
        // translate unknown C++ exception to a Java exception
        jni_throw_error(*env, "Unknown exception type");
    }
    return nullptr;
} JNI_NATIVE_CATCH(jenv, nullptr)

//! True once the JVM shutdown hook running the %Qore cleanup sequence has been requested
/** See qore_url_classloader_get_context_program() and qore_url_classloader_shutdown_context().
*/
static std::atomic<bool> context_shutdown_hook_registered{false};

//! Returns true if the %Qore library teardown must be driven from a JVM shutdown hook
/** True only in JVM-primary mode - the JVM owns main() and libqore was initialized from its
    JNI_OnLoad() - where nothing else ever calls qore_cleanup().

    When %Qore owns the process the hook must not be used: there qore_cleanup() itself calls
    jni_module_delete() -> Jvm::destroyVM() -> DestroyJavaVM(), which is what runs the JVM
    shutdown hooks, so tearing the library down from a hook would re-enter qore_cleanup().
*/
static bool qore_cleanup_needs_jvm_shutdown_hook() {
    return Globals::getAlreadyInitialized();
}

//! True once the class loader that the JVM creates at its start has initialized the module (qore#7131)
static std::atomic<bool> bootstrap_finalized{false};

#ifdef DEBUG
//! Runs the test hook of the attach point of a class loader's creation (see dbg_jni_run_class_loader_attach_hook())
static void dbg_class_loader_attach_point() {
    if (dbg_jni_class_loader_attach_hook_set.load(std::memory_order_acquire)) {
        dbg_jni_run_class_loader_attach_hook();
    }
}
#else
#define dbg_class_loader_attach_point()
#endif

//! Refuses a new class loader to code that cannot reach the global Java context Program, before the object exists
/** The class loader that the JVM creates at its start runs before any Qore code; with no global context Program yet,
    no code that a sandbox governs exists either.  Once the closing of the shutdown gate has been announced (when the
    process ends) no Qore API is used and the thread is not attached: the constructor then gets no Program (qore#7131).
    The check holds the gate while it attaches the thread and uses Qore APIs, so that the process end waits for it
    and does not tear the library down under it (qore#8228)
*/
static void JNICALL qore_url_classloader_check_new_loader(JNIEnv* jenv, jclass jcls, jboolean bootstrap) try {
    if (bootstrap && !bootstrap_finalized.load(std::memory_order_acquire)) {
        return;
    }
    std::shared_lock<std::shared_mutex> gate;
    if (!Globals::enterShutdownGate(gate)) {
        return;
    }
    const QoreProgram* pgm = Globals::peekContextProgram();
    if (!pgm) {
        return;
    }
    // a test can hold the check here, where it holds the gate and has not attached the thread yet
    dbg_class_loader_attach_point();
    // a refusal is raised while the gate is held, as raising it uses Qore APIs
    try {
        QoreThreadAttachHelper attach_helper;
        attach_helper.attach();
        jni_check_governed_caller_reaches(pgm);
    } catch (...) {
        jni_native_exception(jenv);
    }
} JNI_NATIVE_CATCH(jenv)

//! Checks that the calling code can reach the Program \a ptr, unless the module's shutdown has started
/** Holds the shutdown gate while it uses Qore APIs, also to raise a refusal, so that the module's teardown does not
    start under it (qore#7131)

    @return JNI_TRUE if the code can reach the Program; JNI_FALSE, with no Qore API used, if the shutdown has started,
    or with a pending Java exception if it is refused
*/
static jboolean JNICALL qore_url_classloader_check_unless_shut_down(JNIEnv* jenv, jclass jcls, jlong ptr) try {
    std::shared_lock<std::shared_mutex> gate;
    if (!Globals::enterShutdownGate(gate)) {
        return JNI_FALSE;
    }
    try {
        QoreThreadAttachHelper attach_helper;
        attach_helper.attach();
        // closing runs no Qore code: the JDK's code closes the class loaders that it is given (qore#7081)
        jni_check_class_loader_reach(reinterpret_cast<const QoreProgram*>(ptr));
    } catch (...) {
        jni_native_exception(jenv);
        return JNI_FALSE;
    }
    return JNI_TRUE;
} JNI_NATIVE_CATCH(jenv, JNI_FALSE)

//! Returns the global context Program for a new class loader, finalizing the module's initialization for the first one
/** A class loader created by Java code once the closing of the shutdown gate has been announced (when the process
    ends) gets no Program (0), and the thread is not attached to %Qore: the gate is held while the thread is attached
    and Qore APIs are used, so that the process end waits for the call and does not tear the library down under it
    (qore#8228).  The system class loader that the JVM creates at its start, which finalizes the module's
    initialization, runs before any Qore code, so the gate is not taken for it
*/
static jlong qore_url_classloader_get_context_program_intern(JNIEnv* jenv, jobject new_syscl, jobject created,
        jboolean finalize_init);

static jlong JNICALL qore_url_classloader_get_context_program(JNIEnv* jenv, jclass jcls, jobject new_syscl,
        jobject created, jboolean finalize_init) try {
    std::shared_lock<std::shared_mutex> gate;
    if (!finalize_init || bootstrap_finalized.load(std::memory_order_acquire)) {
        if (!Globals::enterShutdownGate(gate)) {
            return 0;
        }
        // a test can hold the call here, where it holds the gate and has not attached the thread yet
        dbg_class_loader_attach_point();
    }
    // an exception is raised while the gate is held, as raising it uses Qore APIs
    try {
        return qore_url_classloader_get_context_program_intern(jenv, new_syscl, created, finalize_init);
    } catch (...) {
        jni_native_exception(jenv);
        return 0;
    }
} JNI_NATIVE_CATCH(jenv, 0)

//! The body of qore_url_classloader_get_context_program(), which the caller runs under the shutdown gate
static jlong qore_url_classloader_get_context_program_intern(JNIEnv* jenv, jobject new_syscl, jobject created,
        jboolean finalize_init) {
    Env env(jenv);
    // declared first: a Java exception is raised after everything below has been released
    JniJavaExceptionHolder java_ex(jenv);
    QoreThreadAttachHelper attach_helper;
    try {
        attach_helper.attach();
    } catch (Exception& e) {
        jni_throw_runtime_exception(*env, "Unable to attach thread to Qore");
        return 0;
    }
    JniJavaExceptionTaker java_ex_attach(java_ex);

    printd(5, "qore_url_classloader_get_context_program() new_syscl: %p finalize_init: %d\n", new_syscl, finalize_init);
    // the Java flag stays set for the life of a JVM that uses this class as its system class loader: only the first
    // class loader, which the JVM creates at its start, is the system class loader and initializes the module; a later
    // one is an ordinary class loader, which changes neither and is checked below (qore#7131)
    const bool finalize = finalize_init && !bootstrap_finalized.exchange(true, std::memory_order_acq_rel);
    if (finalize) {
        Globals::syscl = GlobalReference<jobject>::fromLocal(new_syscl);
        Globals::bootstrap = true;
        jni_module_init_finalize(true);
    }

    // Globals::getContextProgram() reports whether it created the global context Program; that
    // is not what "created" means to the caller here - see below.
    bool ignored_created;
    jlong rv = Globals::getContextProgram(finalize ? nullptr : new_syscl, ignored_created);
    // a class loader for the global Java context Program is not created for code that cannot reach it (code that a
    // sandbox governs, a thread that Java started once such code has called Java): its classes would be attributed
    // to that trusted Program (qore#7023)
    if (!finalize) {
        jni_check_governed_caller_reaches(reinterpret_cast<const QoreProgram*>(rv));
    }

    // "created" tells Java to register the shutdown hook that runs the Qore library teardown.
    // getContextProgram() only reports creation when it makes the global context Program itself,
    // which never happens in JVM-primary mode: jni_module_init_finalize() - called above, or from
    // jni_module_init() - has already created it.  That mode is exactly the one that needs the
    // hook, so decide here instead, and register it exactly once per process (the Java flag
    // driving finalize_init stays set for the life of the JVM, so later QoreURLClassLoader
    // instances reach this code with finalize_init still true).
    const bool pcreated = qore_cleanup_needs_jvm_shutdown_hook()
        && !context_shutdown_hook_registered.exchange(true, std::memory_order_acq_rel);
    if (pcreated) {
        env.callVoidMethod(created, Globals::methodBooleanWrapperSetTrue, nullptr);
    }
    printd(5, "qore_url_classloader_get_context_program() rv: %p created: %d\n",
        reinterpret_cast<void*>(static_cast<intptr_t>(rv)), pcreated);
    return rv;
}

//! Checks the access of the calling code to \a origin_ptr and clears the compilation cache of the Program \a ptr
/** Both are made under the shutdown gate, as they use Qore APIs (qore#7131)

    @return JNI_TRUE if the access was granted; JNI_FALSE if the module's shutdown has started (nothing is done), or
    with a pending Java exception if it was refused
*/
static jboolean JNICALL qore_url_classloader_clear_compilation_cache(JNIEnv* jenv, jobject class_loader,
        jlong origin_ptr, jlong ptr) try {
    std::shared_lock<std::shared_mutex> gate;
    if (!Globals::enterShutdownGate(gate)) {
        return JNI_FALSE;
    }
    try {
        Env env(jenv);
        // the thread is attached before the Program is entered
        QoreThreadAttachHelper attach_helper;
        attach_helper.attach();
        jni_check_governed_caller_reaches(reinterpret_cast<const QoreProgram*>(origin_ptr));
        if (!ptr) {
            return JNI_TRUE;
        }
        // the Program pointer is the class loader's, which Java passed: the Program can have been deleted, and is
        // validated and held; it is not entered, as a Java compiler can run on another thread than the one parsing the
        // Program, and its jni data is kept alive by the lock that its destructor takes (see JniJavaProgramRef).  A
        // Program deleted meanwhile has no cache left to clear: as for a class loader whose pointer has been cleared,
        // nothing is done, and no exception is raised, as the caller clears the cache in a finally block, where an
        // exception would replace the result of the compilation
        std::optional<JniJavaProgramRef> java_pgm;
        try {
            java_pgm.emplace(env, ptr, class_loader);
        } catch (JavaProgramDeletedException& e) {
            static_cast<Exception&>(e).ignore();
            // the class loader now names another Program, which the access check was not made for; a refusal of the
            // Program is not caught here, and stays a refusal
            jlong current = env.callLongMethod(class_loader, Globals::methodQoreURLClassLoaderGetPtr, nullptr);
            if (current && current != ptr) {
                throw BasicException("the Qore Program of the Java class loader changed while its compilation cache "
                    "was being cleared");
            }
            // the Program has been deleted
            return JNI_TRUE;
        }
        if (java_pgm->get()) {
            JniExternalProgramData::clearCompilationCache(java_pgm->get());
        }
        return JNI_TRUE;
    } catch (...) {
        // raised while the gate is held, as raising it uses Qore APIs
        jni_native_exception(jenv);
        return JNI_FALSE;
    }
} JNI_NATIVE_CATCH(jenv, JNI_FALSE)

//! Runs the %Qore library cleanup sequence from a JVM shutdown hook
/** Registered by QoreURLClassLoader.setContextProgram() on the loader that established the
    process-wide %Qore context - including the JVM-primary case, where the JVM owns main() and
    libqore is initialized from its JNI_OnLoad().

    A JVM-primary process never calls qore_cleanup() on its own: the %Qore module manager
    teardown is only driven by qore_main_intern() or the %Qore exit() builtin, neither of which
    runs when Java owns the process.  Reaching C++ static destruction without it aborts the
    process, because libqore's external-thread reaper refuses to shut down while
    QTF_EXTERNAL_LIFECYCLE threads - ThreadPool workers and the process-wide async I/O
    controller's workers - are still running.

    qore_cleanup() is the documented embedder teardown and runs the whole sequence in order: it
    releases the async I/O controller, runs module del handlers (stopping ThreadPools), stops the
    controller, waits for the external thread counter to reach zero and stops the reaper.  It must
    run here, in a shutdown hook, rather than from an atexit() handler: the module teardown it
    triggers (jni_module_delete()) releases global JNI references and so needs a live JVM, while
    by the time atexit() handlers run the host's DestroyJavaVM() has already completed.
*/
static jobject JNICALL qore_url_classloader_shutdown_context(JNIEnv* jenv, jclass jcls) try {
    Env env(jenv);

    // Defensive: the hook is only registered in JVM-primary mode, and running it when %Qore owns
    // the process would re-enter qore_cleanup() - see qore_cleanup_needs_jvm_shutdown_hook().
    if (!qore_cleanup_needs_jvm_shutdown_hook()) {
        return nullptr;
    }

    // JVM shutdown hooks run concurrently and a host may register more than one loader; the
    // library can only be torn down once.
    static std::atomic<bool> shutdown_done{false};
    if (shutdown_done.exchange(true, std::memory_order_acq_rel)) {
        return nullptr;
    }

    // Register this thread with %Qore for the teardown; unlike every other JNI entry point this
    // must NOT use QoreThreadAttachHelper, because qore_cleanup() destroys the thread
    // infrastructure that deregistration would need.  The registration is deliberately leaked;
    // the process is exiting.
    int rc = q_register_foreign_thread();
    if (rc != QFT_OK && rc != QFT_REGISTERED) {
        shutdown_done.store(false, std::memory_order_release);
        jni_throw_runtime_exception(*env, "Unable to attach thread to Qore");
        return nullptr;
    }

    try {
        // Drop the global context Program (and with it the Java references it owns) before the
        // library teardown, mirroring the QoreProgramHelper scope that qore_main_intern() closes
        // before calling qore_cleanup().  jni_module_delete() repeats this call harmlessly.
        Globals::clearGlobalContext();

        qore_cleanup();
    } catch (...) {
        // Report a fixed message rather than describing the exception: %Qore state is
        // half-destroyed at this point, so neither jni::Exception::convert() nor
        // QoreToJava::wrapException() can be relied on to run.  Nothing may propagate out of a
        // JNI native method.
        jni_throw_error(*env, "Qore library cleanup failed");
    }
    return nullptr;
} JNI_NATIVE_CATCH(jenv, nullptr)

static jobject JNICALL qore_url_classloader_dummy(JNIEnv* jenv, jclass jcls) try {
    return nullptr;
} JNI_NATIVE_CATCH(jenv, nullptr)

// Returns the canonical "system" QoreURLClassLoader.
//
// Syscl is now used only as the fallback home for `qore.Qore.*` built-in classes and for
// module classes whose owning Program cannot be resolved (binary modules, modules not yet
// loaded under their canonical name).  `qoremod.<mod>.*` classes route to the owning user
// module's Program loader instead — see qore_url_classloader_get_module_loader().
static jobject JNICALL qore_url_classloader_get_syscl(JNIEnv* jenv, jclass jcls) try {
    return Globals::syscl ? (jobject)Globals::syscl : nullptr;
} JNI_NATIVE_CATCH(jenv, nullptr)

// Returns the QoreURLClassLoader of the named user module's owning Program, or null.
//
// Used by QoreURLClassLoader.loadClass / loadClassWithPtr (and by the C++ `define-class`
// module command) to route every reference to `qoremod.<mod>.*` through a single loader so
// all consumer Programs see the same Class object.  Returns null for unknown modules and
// for binary modules that don't have an owning user Program — callers fall back to syscl.
// raises the error of getModuleLoader0() as a java.lang.RuntimeException with the error's code and description, if
// any; it raises no C++ exception (a failure to make the message gives a fixed one)
static void jni_throw_module_loader_error(JNIEnv* jenv, jni::Exception* e) {
    if (jenv->ExceptionCheck()) {
        return;
    }
    static const char* fixed = "getModuleLoader() failed";
    try {
        // the message in UTF-8: the code and the description can be in any encoding
        QoreString msg(fixed, QCS_UTF8);
        if (e) {
            ExceptionSink xsink;
            e->convert(&xsink);
            if (xsink) {
                QoreValue err = xsink.getExceptionErr();
                QoreValue desc = xsink.getExceptionDesc();
                if (err.getType() == NT_STRING) {
                    msg.concat(": ");
                    jni_append_utf8(msg, err);
                }
                if (desc.getType() == NT_STRING) {
                    msg.concat(": ");
                    jni_append_utf8(msg, desc);
                }
                xsink.clear();
            }
        }
        jni_throw_runtime_exception(jenv, msg);
    } catch (...) {
        jni_throw_runtime_exception(jenv, fixed);
    }
}

static jobject JNICALL qore_url_classloader_get_module_loader(JNIEnv* jenv, jclass jcls, jstring jname) try {
    // Qore code called by Java code is not part of the conversion of a constant's value (qore#7703)
    JniConstantScopeSuspend constant_scope_suspend;
    if (!jname) {
        return nullptr;
    }
    // declared first: a Java exception is raised after everything below has been released
    JniJavaExceptionHolder java_ex(jenv);
    // a class is loaded on any thread, also one that Java started, which is not attached to Qore: the thread is
    // attached before the module manager is used, and is attached while an error is raised (qore#6828)
    QoreThreadAttachHelper attach_helper;
    try {
        attach_helper.attach();
    } catch (Exception& e) {
        jni_throw_runtime_exception(jenv, "Unable to attach thread to Qore");
        return nullptr;
    }
    JniJavaExceptionTaker java_ex_attach(java_ex);
    // no C++ exception may leave a JNI native method: a failure is raised as a Java exception
    try {
        Env::JniUtfChars utf(jenv, jname);
        if (!utf.get()) {
            return nullptr;
        }
        Env::ModifiedUtf8 name(utf.get());
        // a module name with a NUL character, at which it would be cut, is the name of no module (qore#6738)
        if (jni_has_nul(name.c_str(), name.size())) {
            return nullptr;
        }
        return Globals::getModuleClassLoader(name.c_str());
    } catch (JavaException&) {
        // the Java exception of a JNI call is pending: it is raised to the caller
        assert(jenv->ExceptionCheck());
    } catch (jni::Exception& e) {
        // any other error (ex: a Qore exception) is raised as a Java exception with its description
        jni_throw_module_loader_error(jenv, &e);
    } catch (...) {
        jni_throw_module_loader_error(jenv, nullptr);
    }
    return nullptr;
} JNI_NATIVE_CATCH(jenv, nullptr)

// Instance native: returns the canonical owning loader for `bin_name` from the
// perspective of `jthis` (the calling QoreURLClassLoader).  See
// Globals::getCanonicalLoader() for the dispatch rules.
static jobject JNICALL qore_url_classloader_get_canonical_loader(JNIEnv* jenv, jobject jthis, jstring jname) try {
    if (!jname) {
        return nullptr;
    }
    Env::JniUtfChars utf(jenv, jname);
    if (!utf.get()) {
        return nullptr;
    }
    // a class is loaded on any thread, also one that Java started, which is not attached to Qore: the thread is
    // attached before the module manager and the Programs are used (qore#6828); if it cannot be attached, null is
    // returned, which tells the Java caller to fall back to local generation, as for any other error here; the
    // attachment also covers the release of the Program that the lookup holds for the class loader's pointer (see
    // getClassLoaderProgram()), which destroys the Program on this thread if it has been deleted meanwhile
    QoreThreadAttachHelper attach_helper;
    try {
        attach_helper.attach();
    } catch (Exception& e) {
        return nullptr;
    }
    jobject loader = nullptr;
    try {
        Env env(jenv);
        Env::ModifiedUtf8 name(utf.get());
        // a class name with a NUL character, at which it would be cut, has no canonical loader (qore#6738)
        if (jni_has_nul(name.c_str(), name.size())) {
            return nullptr;
        }
        loader = Globals::getCanonicalLoader(env, jthis, name.c_str());
    } catch (...) {
        // swallow; null tells the Java caller to fall back to local generation
    }
    return loader;
} JNI_NATIVE_CATCH(jenv, nullptr)

// tells a class loader whether its Program has a Qore class for a Java name; false in case of an error, so that the class
// of the parent class loader is used
static jboolean JNICALL qore_url_classloader_has_own_class(JNIEnv* jenv, jobject jthis, jstring jname) try {
    if (!jname) {
        return JNI_FALSE;
    }
    Env::JniUtfChars utf(jenv, jname);
    if (!utf.get()) {
        return JNI_FALSE;
    }
    // as in qore_url_classloader_get_canonical_loader()
    QoreThreadAttachHelper attach_helper;
    try {
        attach_helper.attach();
    } catch (Exception& e) {
        return JNI_FALSE;
    }
    try {
        Env env(jenv);
        Env::ModifiedUtf8 name(utf.get());
        if (!jni_has_nul(name.c_str(), name.size()) && Globals::hasOwnClass(env, jthis, name.c_str())) {
            return JNI_TRUE;
        }
    } catch (...) {
        // the class of the parent is used
    }
    return JNI_FALSE;
} JNI_NATIVE_CATCH(jenv, JNI_FALSE)

// tells a class loader whether the code that calls it can reach the Program \a ptr, the Program of the class loader
// or of its parent: for code that a sandbox governs, only if that is the Program of the calling code (qore#6845).  A
// class load that the calling code did not direct at that Program then makes no native call with its pointer, which
// would be refused (qore#7015; see QoreURLClassLoader.parentProgramReachable() and kotlinProgramReachable()).  The
// pointer is only compared, never used.
static jboolean JNICALL qore_url_classloader_program_reachable(JNIEnv* jenv, jclass jcls, jlong ptr) try {
    // the sandbox of the calling code is read from the thread's Qore data
    QoreThreadAttachHelper attach_helper;
    try {
        attach_helper.attach();
    } catch (Exception& e) {
        // a thread that cannot be attached runs no Qore code: the class loader proceeds as before, and the native
        // methods that it calls report the error
        return JNI_TRUE;
    }
    // a lookup that only asks: the class generation or listing that follows is checked with its origin (qore#7081)
    if (jni_class_loader_reachable(reinterpret_cast<const QoreProgram*>(ptr))) {
        return JNI_TRUE;
    }
    printd(5, "qore_url_classloader_program_reachable() the Program %p cannot be reached by code that a sandbox "
        "governs: a dynamic class is not looked up in it (qore#7015)\n", reinterpret_cast<const void*>(ptr));
    return JNI_FALSE;
} JNI_NATIVE_CATCH(jenv, JNI_FALSE)

// refuses an operation on a class loader of the Program \a ptr (its classpath, its classes, its pointer) or the creation
// of a class loader for it to code that cannot reach that Program (qore#7023; QoreURLClassLoader.checkAccess())
static void JNICALL qore_url_classloader_check_program_access(JNIEnv* jenv, jclass jcls, jlong ptr) try {
    // the calling code is read from the thread's Qore data; a thread that Java started is attached for the check, and
    // its Qore caller is not known
    QoreThreadAttachHelper attach_helper;
    attach_helper.attach();
    jni_check_governed_caller_reaches(reinterpret_cast<const QoreProgram*>(ptr));
} JNI_NATIVE_CATCH(jenv)

static jobject JNICALL qore_url_classloader_debug(JNIEnv* jenv, jclass jcls, jlong ptr) try {
    return nullptr;
} JNI_NATIVE_CATCH(jenv, nullptr)

static jlong JNICALL qore_object_create(JNIEnv* jenv, jclass ignore, jlong class_handle, jlong reserved_method,
        jlong reserved_variant, jobject java_this, jobjectArray args) try {
    // Qore code called by Java code is not part of the conversion of a constant's value (qore#7703)
    JniConstantScopeSuspend constant_scope_suspend;
    return generated_native_call<jlong>(jenv, [&](Env& env, ExceptionSink& xsink) -> jlong {
        // raised before generated_native_call() handles the errors
        JniJavaExceptionHolder call_ex(*env);
        // Capture the caller before entering the generating Program's context: the
        // caller's loader is needed when constructing Java subclasses of Qore classes.
        QoreProgram* pgm = jni_get_program_context();
        // holds the global context Program, if the object is created in it (qore#6829)
        JniContextProgramHolder ctx_holder;
        if (!pgm) {
            // raises an exception during the module's shutdown, when no global context Program exists
            jni_get_context_unconditional(pgm, ctx_holder);
        }
        // an object of a class of another Program, or created in another Program, is not created for code that a
        // sandbox governs (qore#7023)
        jni_check_governed_caller_reaches(pgm);
        GeneratedBindingContext binding(class_handle, GeneratedBindingKind::Class, &xsink, jni_check_governed_caller_reaches);
        if (reserved_method || reserved_variant) {
            throw std::runtime_error("Invalid context or constructor binding; regenerate the class");
        }
        // the constructor's Qore code records its own Program when it calls Java (see QoreJniStackLocationHelper)
        JniJavaCallerScope caller_clear(JniJavaCallerScope::Clear);
        const QoreClass* qc = binding->cls;
        // the native method is reachable by reflection, with any value
        if (!java_this) {
            throw std::runtime_error("Invalid construction of a Qore object: the Java object is null");
        }
        // see if "this" (in Java) is being instantiated for the Qore class directly or a child class; if it's a child
        // class, then create a new Qore class for the Java class
        LocalReference<jclass> jcls = env.callObjectMethod(java_this, Globals::methodObjectGetClass, nullptr).as<jclass>();
        // only look for a Qore class in the immediate local class
        auto java_class_binding = JniExternalProgramData::tryGetQoreClass(env, jcls);
        const QoreClass* jqc = java_class_binding ? (*java_class_binding)->cls : nullptr;
        if (!jqc) {
            jqc = qjcm.findCreateQoreClass(env, jcls, pgm);
            // a Java subclass runs the constructor of its nearest generated superclass, and no other: the constructor
            // of an ancestor would leave the private data of the classes between them missing or of another type.
            // The superclass is the one recorded when the Qore class was made, which describes its hierarchy
            qore_classid_t ctor_cid;
            if (!jni_get_java_subclass_ctor_class(jqc->getID(), ctor_cid) || ctor_cid != qc->getID()) {
                throw std::runtime_error("Invalid class binding in the construction of a Qore object: the Qore class "
                    "of the constructor is not the nearest generated superclass of the Java class");
            }
        } else if (jqc->getID() != qc->getID()) {
            // a class with its own class binding is a generated class, which constructs its own Qore class; the field
            // that holds the binding can be declared by any Java class, so it does not prove the class's identity
            throw std::runtime_error("Invalid class binding in the construction of a Qore object: the Java class is "
                "bound to another Qore class");
        } else {
            // the same class: no Java subclass data is attached, whichever Program's copy of the class the field names
            jqc = qc;
        }

        // the Java object of an object that Qore code creates (ex: new JavaChild()) is bound to that Qore object: its
        // Qore class has already run the constructor of the Qore superclass, and Qore's references to it manage its
        // lifetime, so it is not saved; Java holds a weak reference to it, as to any Qore object (qore#8753).  The
        // Qore class of a Java class that extends the generated class directly or through other Java classes has its
        // Qore class as a base class that is not virtual (see QoreJniClassMap::addIndirectQoreBaseClass())
        if (jqc != qc) {
            QoreObject* self = JniQoreConstructionFrame::bind(jqc->getID(), java_this);
            if (self) {
                if (args && env.getArrayLength(args)) {
                    // the constructor of the Qore superclass ran without arguments when the object was created
                    throw QoreJniException("JNI-ERROR", "cannot pass arguments to the constructor of Qore class '%s' "
                        "from the constructor of Java class '%s' for an object that Qore code creates: the "
                        "constructor of the Qore class has already been run without arguments", qc->getName(),
                        jqc->getName());
                }
                // the Java object is attached now, so that the rest of the Java constructor can call its methods
                JniQoreConstructionFrame::attach(self, jqc->getID(), java_this);
                return jni_handle_add(jni_make_native_state(new JniObjectHandle(self)));
            }
        }

        // ensure class can be instantiated
        if (jqc->runtimeCheckInstantiateClass(&xsink)) {
            QoreToJava::wrapException(env, xsink);
            return 0;
        }

        // set program context before converting arguments
        JniProgramEntryHelper pch(&xsink, pgm);
        JniJavaExceptionTaker java_ex_entry(call_ex);
        if (xsink) {
            throw XsinkException(xsink);
        }

        jsize len = args ? env.getArrayLength(args) : 0;
        ReferenceHolder<QoreListNode> qore_args(&xsink);
        JniJavaExceptionTaker java_ex_args(call_ex);
        if (len) {
            Array::getArgList(qore_args, env, args, pgm, true);
        }

        ValueHolder obj(qc->execConstructor(*jqc, *qore_args, true, &xsink), &xsink);
        JniJavaExceptionTaker java_ex_rv(call_ex);
        if (xsink) {
            QoreToJava::wrapException(env, xsink);
            return 0;
        }

        printd(5, "qore_object_create() created %s: %p (%s)\n", jqc->getName(), obj->get<const QoreObject>(),
            obj->getFullTypeName());

        assert(obj);
        QoreObject* qobj = obj->get<QoreObject>();
        if (jqc != qc) {
            // the object takes the data, which is released if it cannot be given to it, unless the object stored it
            // before the failure (qore#8872)
            jni_set_private_data(*qobj, jqc->getID(), new QoreJniPrivateData(java_this));
        }
        if (save_object(env, *obj, pgm, xsink)) {
            return 0;
        }

        // Publish a weak reference only after every fallible construction step.
        // QoreObjectBase leaves its cleanup pointer zero when create0 throws.  The handle captures the sandbox of
        // the code that runs the Java constructor, which governs the calls that Java makes on the object.
        return jni_handle_add(jni_make_native_state(new JniObjectHandle(qobj)));
    });
} JNI_NATIVE_CATCH(jenv, 0)

static void JNICALL qore_object_release(JNIEnv* jenv, jclass, jlong ptr) try {
    // Qore code called by Java code is not part of the conversion of a constant's value (qore#7703)
    JniConstantScopeSuspend constant_scope_suspend;
    // Java can release the object on any thread, also one that Java started, which is not attached to Qore: the
    // release of the last weak reference frees the object, which releases its references to its class and its
    // Program, and the release of the captured sandbox can free it too, so the thread is attached, as for the release
    // by the NativeCleanup thread (see native_cleanup_dispatch()) (qore#6828)
    QoreThreadAttachHelper attach_helper;
    try {
        attach_helper.attach();
    } catch (Exception& e) {
        // the handle is not released: a release without a Qore thread state could crash the process
        jni_throw_runtime_exception(jenv, "Unable to attach thread to Qore");
        return;
    }
    // releasing the last reference can run the object's destructor, Qore code that records its own Program when it
    // calls Java (qore#7023)
    JniJavaCallerScope caller_clear(JniJavaCallerScope::Clear);
    // releases the weak reference, once any call in progress has returned; only one release gets the handle
    if (!jni_handle_consume<JniObjectHandle>(ptr)) {
        throw JniInvalidHandle();
    }
} JNI_NATIVE_CATCH(jenv)

static void JNICALL qore_object_destroy(JNIEnv* jenv, jclass, jlong ptr) try {
    // Qore code called by Java code is not part of the conversion of a constant's value (qore#7703)
    JniConstantScopeSuspend constant_scope_suspend;
    // must ensure that the thread is attached before executing Qore code
    Env env(jenv);
    // declared first: a Java exception is raised after everything below has been released
    JniJavaExceptionHolder java_ex(jenv);
    QoreThreadAttachHelper attach_helper;
    try {
        attach_helper.attach();
    } catch (Exception& e) {
        // NOTE: this results in a memory leak
        jni_throw_runtime_exception(*env, "Unable to attach thread to Qore");
        return;
    }

    // the destructor is Qore code that records its own Program when it calls Java (qore#7023)
    JniJavaCallerScope caller_clear(JniJavaCallerScope::Clear);
    // only one release gets the handle
    std::shared_ptr<JniObjectHandle> handle = jni_handle_consume<JniObjectHandle>(ptr);
    if (!handle) {
        throw JniInvalidHandle();
    }
    ExceptionSink xsink;
    JniJavaExceptionTaker java_ex_handle(java_ex);
    try {
        {
            // the destructor runs under the sandbox of the code that handed the object to Java
            QoreSandboxCaptureHelper sch(handle->getSandbox());
            handle->getObject()->doDelete(&xsink);
        }
        handle.reset();
        if (xsink) {
            throw XsinkException(xsink);
        }
    } catch (jni::Exception& e) {
        e.convert(&xsink);
        QoreToJava::wrapException(env, xsink);
    } catch (const std::bad_alloc& e) {
        // translate OOM C++ exception to a Java exception
        jni_throw_out_of_memory(*env, e.what());
    } catch (const std::exception& e) {
        // translate unknown C++ exceptions to a Java exception
        jni_throw_error(*env, e.what());
    } catch (...) {
        // translate unknown C++ exception to a Java exception
        jni_throw_error(*env, "Unknown exception type");
    }
} JNI_NATIVE_CATCH(jenv)

static GlobalReference<jclass> getPrimitiveClass(Env& env, const char* wrapperName) {
    LocalReference<jclass> wrapperClass = env.findClass(wrapperName);
    jfieldID typeFieldId = env.getStaticField(wrapperClass, "TYPE", "Ljava/lang/Class;");
    return env.getStaticObjectField(wrapperClass, typeFieldId).as<jclass>().makeGlobal();
}

#include "JavaClassQoreInvocationHandler.inc"
#include "JavaClassQoreExceptionWrapper.inc"
#include "JavaClassQoreException.inc"
#include "JavaClassQoreObjectBase.inc"
#include "JavaClassQoreObject.inc"
#include "JavaClassQoreJavaClassBase.inc"
#include "JavaClassQoreClosure.inc"
#include "JavaClassNativeCleanup.inc"
#include "JavaClassNativeCleanup_Ref.inc"
#include "JavaClassQoreObjectWrapper.inc"
#include "JavaClassQoreClosureMarker.inc"
#include "JavaClassQoreClosureMarkerImpl.inc"
#include "JavaClassBooleanWrapper.inc"
#include "JavaClassClassModInfo.inc"
#include "JavaClassQoreURLClassLoader.inc"
#include "JavaClassQoreURLClassLoader_1.inc"
#include "JavaClassQoreURLClassLoader_2.inc"
#include "JavaClassQoreURLClassLoader_ResolvedClasspath.inc"
#include "JavaClassQoreURLClassLoader_ProgramDeletedException.inc"
#include "JavaClassQoreURLClassLoader_ClasspathEntry.inc"
#include "JavaClassQoreJavaFileObject.inc"
#include "JavaClassQoreJavaObjectPtr.inc"
#include "JavaClassJavaClassBuilder.inc"
#include "JavaClassJavaClassBuilder_1.inc"
#include "JavaClassJavaClassBuilder_2.inc"
#include "JavaClassStaticEntry.inc"
#include "JavaClassQoreClassFileLocator.inc"
#include "JavaClassQoreJavaApi.inc"
#include "JavaClassQoreSandbox.inc"
#include "JavaClassQoreSandbox_Policy.inc"
#include "JavaClassQoreSandbox_ClasspathPolicy.inc"
#include "JavaClassQoreClasspathGuard.inc"
#include "JavaClassQoreCompilerClasspath.inc"
#include "JavaClassQoreCompilerClasspath_Budget.inc"
#include "JavaClassQoreCompilerClasspath_Copy.inc"
#include "JavaClassQoreCompilerClasspath_PrivateParent.inc"
#include "JavaClassQoreTempDirs.inc"
#include "JavaClassJavaCollectionTypes.inc"
#include "JavaClassQoreRelativeTime.inc"
#include "JavaClassJdbcColumnarBatch.inc"
#include "JavaClassQoreJavaDynamicApi.inc"
#include "JavaClassQoreJavaDynamicApi_AccessibleMethods.inc"
#include "JavaClassHash.inc"
#include "JavaClassHash_1.inc"
#include "JavaClassHash_2.inc"
#include "JavaClassHash_3.inc"
#include "JavaClassHash_4.inc"
#include "JavaClassHash_5.inc"
#include "JavaClassHash_6.inc"
#include "JavaClassHash_7.inc"
#include "JavaClassHash_8.inc"
#include "JavaClassHash_9.inc"
#include "JavaClassHash_10.inc"

// compiler: org.qore.jni.compiler
#include "JavaClassCompilerOutput.inc"
#include "JavaClassCustomJavaFileObject.inc"
#include "JavaClassPackageInternalsFinder.inc"
#include "JavaClassQoreJavaClassObject.inc"
#include "JavaClassQoreJavaCompiler.inc"
#include "JavaClassQoreJavaCompilerException.inc"
#include "JavaClassJavaFileObjectImpl.inc"
#include "JavaClassFileManagerImpl.inc"
#include "JavaClassQoreJavaFileManager.inc"
#include "JavaClassQoreCompilerPolicy.inc"
#include "JavaClassQoreDynamicImportStubs.inc"
#include "JavaClassQoreDynamicImportStubs_DynamicImport.inc"

#include "JavaJarByteBuddy.inc"

// to repopulate list:
// ls *inc | grep -v ByteBuddy| while read a; do c=`echo $a|sed -e s/JavaClass// -e s/.inc$//`;
//   b=`echo $c|sed s/_/$/`;
//   printf "    {\"org.qore.jni.%s\", {java_org_qore_jni_%s_class_len, java_org_qore_jni_%s_class}},\n" "$b" "$c" "$c"; done

struct uncompressed_class_info_t {
    unsigned len;
    unsigned char* byte_code;
};

typedef std::map<const char*, uncompressed_class_info_t, ltstr> ucmap_t;
static ucmap_t ucmap = {
    {"org.qore.jni.BooleanWrapper", {java_org_qore_jni_BooleanWrapper_class_len, java_org_qore_jni_BooleanWrapper_class}},
    {"org.qore.jni.ClassModInfo", {java_org_qore_jni_ClassModInfo_class_len, java_org_qore_jni_ClassModInfo_class}},
    {"org.qore.jni.Hash", {java_org_qore_jni_Hash_class_len, java_org_qore_jni_Hash_class}},
    {"org.qore.jni.Hash$1", {java_org_qore_jni_Hash_1_class_len, java_org_qore_jni_Hash_1_class}},
    {"org.qore.jni.Hash$10", {java_org_qore_jni_Hash_10_class_len, java_org_qore_jni_Hash_10_class}},
    {"org.qore.jni.Hash$2", {java_org_qore_jni_Hash_2_class_len, java_org_qore_jni_Hash_2_class}},
    {"org.qore.jni.Hash$3", {java_org_qore_jni_Hash_3_class_len, java_org_qore_jni_Hash_3_class}},
    {"org.qore.jni.Hash$4", {java_org_qore_jni_Hash_4_class_len, java_org_qore_jni_Hash_4_class}},
    {"org.qore.jni.Hash$5", {java_org_qore_jni_Hash_5_class_len, java_org_qore_jni_Hash_5_class}},
    {"org.qore.jni.Hash$6", {java_org_qore_jni_Hash_6_class_len, java_org_qore_jni_Hash_6_class}},
    {"org.qore.jni.Hash$7", {java_org_qore_jni_Hash_7_class_len, java_org_qore_jni_Hash_7_class}},
    {"org.qore.jni.Hash$8", {java_org_qore_jni_Hash_8_class_len, java_org_qore_jni_Hash_8_class}},
    {"org.qore.jni.Hash$9", {java_org_qore_jni_Hash_9_class_len, java_org_qore_jni_Hash_9_class}},
    {"org.qore.jni.JavaClassBuilder", {java_org_qore_jni_JavaClassBuilder_class_len, java_org_qore_jni_JavaClassBuilder_class}},
    {"org.qore.jni.JavaClassBuilder$1", {java_org_qore_jni_JavaClassBuilder_1_class_len, java_org_qore_jni_JavaClassBuilder_1_class}},
    {"org.qore.jni.JavaClassBuilder$2", {java_org_qore_jni_JavaClassBuilder_2_class_len, java_org_qore_jni_JavaClassBuilder_2_class}},
    {"org.qore.jni.JdbcColumnarBatch", {java_org_qore_jni_JdbcColumnarBatch_class_len, java_org_qore_jni_JdbcColumnarBatch_class}},
    {"org.qore.jni.StaticEntry", {java_org_qore_jni_StaticEntry_class_len, java_org_qore_jni_StaticEntry_class}},
    {"org.qore.jni.QoreClassFileLocator", {java_org_qore_jni_QoreClassFileLocator_class_len,
        java_org_qore_jni_QoreClassFileLocator_class}},
    {"org.qore.jni.QoreClosure", {java_org_qore_jni_QoreClosure_class_len, java_org_qore_jni_QoreClosure_class}},
    {"org.qore.jni.QoreClosureMarker", {java_org_qore_jni_QoreClosureMarker_class_len, java_org_qore_jni_QoreClosureMarker_class}},
    {"org.qore.jni.QoreClosureMarkerImpl", {java_org_qore_jni_QoreClosureMarkerImpl_class_len, java_org_qore_jni_QoreClosureMarkerImpl_class}},
    {"org.qore.jni.QoreException", {java_org_qore_jni_QoreException_class_len, java_org_qore_jni_QoreException_class}},
    {"org.qore.jni.QoreExceptionWrapper", {java_org_qore_jni_QoreExceptionWrapper_class_len, java_org_qore_jni_QoreExceptionWrapper_class}},
    {"org.qore.jni.QoreInvocationHandler", {java_org_qore_jni_QoreInvocationHandler_class_len, java_org_qore_jni_QoreInvocationHandler_class}},
    {"org.qore.jni.NativeCleanup", {java_org_qore_jni_NativeCleanup_class_len, java_org_qore_jni_NativeCleanup_class}},
    {"org.qore.jni.NativeCleanup$Ref", {java_org_qore_jni_NativeCleanup_Ref_class_len, java_org_qore_jni_NativeCleanup_Ref_class}},
    {"org.qore.jni.QoreJavaApi", {java_org_qore_jni_QoreJavaApi_class_len, java_org_qore_jni_QoreJavaApi_class}},
    {"org.qore.jni.JavaCollectionTypes", {java_org_qore_jni_JavaCollectionTypes_class_len,
        java_org_qore_jni_JavaCollectionTypes_class}},
    {"org.qore.jni.QoreJavaClassBase", {java_org_qore_jni_QoreJavaClassBase_class_len, java_org_qore_jni_QoreJavaClassBase_class}},
    {"org.qore.jni.QoreJavaDynamicApi", {java_org_qore_jni_QoreJavaDynamicApi_class_len, java_org_qore_jni_QoreJavaDynamicApi_class}},
    {"org.qore.jni.QoreJavaDynamicApi$AccessibleMethods", {java_org_qore_jni_QoreJavaDynamicApi_AccessibleMethods_class_len, java_org_qore_jni_QoreJavaDynamicApi_AccessibleMethods_class}},
    {"org.qore.jni.QoreJavaFileObject", {java_org_qore_jni_QoreJavaFileObject_class_len, java_org_qore_jni_QoreJavaFileObject_class}},
    {"org.qore.jni.QoreJavaObjectPtr", {java_org_qore_jni_QoreJavaObjectPtr_class_len, java_org_qore_jni_QoreJavaObjectPtr_class}},
    {"org.qore.jni.QoreObject", {java_org_qore_jni_QoreObject_class_len, java_org_qore_jni_QoreObject_class}},
    {"org.qore.jni.QoreObjectBase", {java_org_qore_jni_QoreObjectBase_class_len, java_org_qore_jni_QoreObjectBase_class}},
    {"org.qore.jni.QoreObjectWrapper", {java_org_qore_jni_QoreObjectWrapper_class_len, java_org_qore_jni_QoreObjectWrapper_class}},
    {"org.qore.jni.QoreRelativeTime", {java_org_qore_jni_QoreRelativeTime_class_len, java_org_qore_jni_QoreRelativeTime_class}},
    {"org.qore.jni.QoreSandbox", {java_org_qore_jni_QoreSandbox_class_len, java_org_qore_jni_QoreSandbox_class}},
    {"org.qore.jni.QoreSandbox$Policy", {java_org_qore_jni_QoreSandbox_Policy_class_len,
        java_org_qore_jni_QoreSandbox_Policy_class}},
    {"org.qore.jni.QoreSandbox$ClasspathPolicy", {java_org_qore_jni_QoreSandbox_ClasspathPolicy_class_len,
        java_org_qore_jni_QoreSandbox_ClasspathPolicy_class}},
    {"org.qore.jni.QoreClasspathGuard", {java_org_qore_jni_QoreClasspathGuard_class_len,
        java_org_qore_jni_QoreClasspathGuard_class}},
    {"org.qore.jni.QoreTempDirs", {java_org_qore_jni_QoreTempDirs_class_len,
        java_org_qore_jni_QoreTempDirs_class}},
    {"org.qore.jni.QoreCompilerClasspath", {java_org_qore_jni_QoreCompilerClasspath_class_len,
        java_org_qore_jni_QoreCompilerClasspath_class}},
    {"org.qore.jni.QoreCompilerClasspath$Budget", {java_org_qore_jni_QoreCompilerClasspath_Budget_class_len,
        java_org_qore_jni_QoreCompilerClasspath_Budget_class}},
    {"org.qore.jni.QoreCompilerClasspath$Copy", {java_org_qore_jni_QoreCompilerClasspath_Copy_class_len,
        java_org_qore_jni_QoreCompilerClasspath_Copy_class}},
    {"org.qore.jni.QoreCompilerClasspath$PrivateParent", {java_org_qore_jni_QoreCompilerClasspath_PrivateParent_class_len,
        java_org_qore_jni_QoreCompilerClasspath_PrivateParent_class}},
    {"org.qore.jni.QoreURLClassLoader", {java_org_qore_jni_QoreURLClassLoader_class_len, java_org_qore_jni_QoreURLClassLoader_class}},
    {"org.qore.jni.QoreURLClassLoader$1", {java_org_qore_jni_QoreURLClassLoader_1_class_len, java_org_qore_jni_QoreURLClassLoader_1_class}},
    {"org.qore.jni.QoreURLClassLoader$2", {java_org_qore_jni_QoreURLClassLoader_2_class_len, java_org_qore_jni_QoreURLClassLoader_2_class}},
    {"org.qore.jni.QoreURLClassLoader$ResolvedClasspath", {java_org_qore_jni_QoreURLClassLoader_ResolvedClasspath_class_len,
        java_org_qore_jni_QoreURLClassLoader_ResolvedClasspath_class}},
    {"org.qore.jni.QoreURLClassLoader$ProgramDeletedException",
        {java_org_qore_jni_QoreURLClassLoader_ProgramDeletedException_class_len,
        java_org_qore_jni_QoreURLClassLoader_ProgramDeletedException_class}},
    {"org.qore.jni.QoreURLClassLoader$ClasspathEntry", {java_org_qore_jni_QoreURLClassLoader_ClasspathEntry_class_len,
        java_org_qore_jni_QoreURLClassLoader_ClasspathEntry_class}},
    {"org.qore.jni.compiler.CompilerOutput", {java_org_qore_jni_CompilerOutput_class_len, java_org_qore_jni_CompilerOutput_class}},
    {"org.qore.jni.compiler.CustomJavaFileObject", {java_org_qore_jni_CustomJavaFileObject_class_len, java_org_qore_jni_CustomJavaFileObject_class}},
    {"org.qore.jni.compiler.PackageInternalsFinder", {java_org_qore_jni_PackageInternalsFinder_class_len, java_org_qore_jni_PackageInternalsFinder_class}},
    {"org.qore.jni.compiler.QoreJavaClassObject", {java_org_qore_jni_QoreJavaClassObject_class_len, java_org_qore_jni_QoreJavaClassObject_class}},
    {"org.qore.jni.compiler.QoreJavaCompiler", {java_org_qore_jni_QoreJavaCompiler_class_len, java_org_qore_jni_QoreJavaCompiler_class}},
    {"org.qore.jni.compiler.QoreJavaCompilerException", {java_org_qore_jni_QoreJavaCompilerException_class_len, java_org_qore_jni_QoreJavaCompilerException_class}},
    {"org.qore.jni.compiler.JavaFileObjectImpl", {java_org_qore_jni_JavaFileObjectImpl_class_len, java_org_qore_jni_JavaFileObjectImpl_class}},
    {"org.qore.jni.compiler.FileManagerImpl", {java_org_qore_jni_FileManagerImpl_class_len, java_org_qore_jni_FileManagerImpl_class}},
    {"org.qore.jni.compiler.QoreJavaFileManager", {java_org_qore_jni_QoreJavaFileManager_class_len, java_org_qore_jni_QoreJavaFileManager_class}},
    {"org.qore.jni.compiler.QoreCompilerPolicy", {java_org_qore_jni_QoreCompilerPolicy_class_len, java_org_qore_jni_QoreCompilerPolicy_class}},
    {"org.qore.jni.compiler.QoreDynamicImportStubs", {java_org_qore_jni_QoreDynamicImportStubs_class_len,
        java_org_qore_jni_QoreDynamicImportStubs_class}},
    {"org.qore.jni.compiler.QoreDynamicImportStubs$DynamicImport",
        {java_org_qore_jni_QoreDynamicImportStubs_DynamicImport_class_len,
        java_org_qore_jni_QoreDynamicImportStubs_DynamicImport_class}},
};

// returns byte[] of class data if found
static jbyteArray qore_url_classloader_get_internal_class(JNIEnv* jenv, jclass jcls, jstring bin_name) try {
    Env env(jenv);
    Env::GetStringUtfChars bname(env, bin_name);
    // a name with a NUL character, which the name of an internal class cannot have, is not found; it would be cut at
    // the NUL character (qore#6738)
    if (bname.hasNul()) {
        return nullptr;
    }

    ucmap_t::const_iterator i = ucmap.find(bname.c_str());
    if (i == ucmap.end()) {
        //printd(LogLevel, "qore_url_classloader_get_internal_class() '%s' not found\n", bname.c_str());
        return nullptr;
    }

    LocalReference<jbyteArray> array = env.newByteArray(i->second.len).as<jbyteArray>();
    for (jsize j = 0; j < static_cast<jsize>(i->second.len); ++j) {
        env.setByteArrayElement(array, j, i->second.byte_code[j]);
    }

    //printd(LogLevel, "qore_url_classloader_get_internal_class() FOUND '%s'\n", bname.c_str());
    return array.release();
} JNI_NATIVE_CATCH(jenv, nullptr)

static jobject JNICALL qore_url_classloader_get_internal_classes_for_package(JNIEnv* jenv, jobject class_loader,
        jlong ptr, jstring pkg, jobject arraylist) try {
    // Qore code called by Java code is not part of the conversion of a constant's value (qore#7703)
    JniConstantScopeSuspend constant_scope_suspend;
    Env env(jenv);
    // declared first: a Java exception is raised after everything below has been released
    JniJavaExceptionHolder java_ex(jenv);
    QoreThreadAttachHelper attach_helper;
    try {
        attach_helper.attach();
    } catch (Exception& e) {
        jni_throw_runtime_exception(*env, "Unable to attach thread to Qore");
        return nullptr;
    }
    JniJavaExceptionTaker java_ex_attach(java_ex);

    if (!ptr) {
        jni_throw_runtime_exception(*env, "the class loader has no Qore Program");
        return nullptr;
    }
    // the Program pointer is the class loader's, which Java passed: the Program can have been deleted, and is
    // validated, which also checks that it has jni data; the Program is not entered, as the classes listed are the
    // module's own, and a Java compiler can list them on its own threads while the Program is parsed (see
    // JniJavaProgramRef)
    JniJavaProgramRef java_pgm(env, ptr, class_loader, JniOriginRule::ClassLoading);
    JniJavaExceptionTaker java_ex_ref(java_ex);

    try {
        Env::GetStringUtfChars pname(env, pkg);
        // a package name with a NUL character has no internal classes; it would be cut at the NUL character
        // (qore#6738)
        if (pname.hasNul()) {
            return nullptr;
        }
        unsigned len = strlen(pname.c_str());
        for (auto& i : ucmap) {
            unsigned plen = strlen(i.first);
            if (plen < len || i.first[len] != '.') {
                continue;
            }
            if (strncmp(pname.c_str(), i.first, len) || strchr(i.first + len + 1, '.')) {
                continue;
            }

            LocalReference<jstring> bin_name = env.newString(i.first);

            jvalue jarg;
            jarg.l = bin_name;
            env.callBooleanMethod(arraylist, Globals::methodArrayListAdd, &jarg);
        }
    } catch (jni::Exception& e) {
        ExceptionSink xsink;
        e.convert(&xsink);
        QoreToJava::wrapException(env, xsink);
    } catch (const std::bad_alloc& e) {
        // translate OOM C++ exception to a Java exception
        jni_throw_out_of_memory(*env, e.what());
    } catch (const std::exception& e) {
        // translate unknown C++ exceptions to a Java exception
        jni_throw_error(*env, e.what());
    } catch (...) {
        // translate unknown C++ exception to a Java exception
        jni_throw_error(*env, "Unknown exception type");
    }

    return nullptr;
} JNI_NATIVE_CATCH(jenv, nullptr)

// the test hook of a release that waits for a use of a handle exists only in a debug build
static jboolean JNICALL native_cleanup_release_wait_hook_enabled(JNIEnv* jenv, jclass) try {
#ifdef DEBUG
    return JNI_TRUE;
#else
    return JNI_FALSE;
#endif
} JNI_NATIVE_CATCH(jenv, JNI_FALSE)

static JNINativeMethod nativeCleanupNativeMethods[1] = {
    {
        const_cast<char*>("releaseWaitHookEnabled0"),
        const_cast<char*>("()Z"),
        reinterpret_cast<void*>(native_cleanup_release_wait_hook_enabled)
    },
};

static JNINativeMethod invocationHandlerNativeMethods[2] = {
    {
        const_cast<char*>("release0"),
        const_cast<char*>("(J)V"),
        reinterpret_cast<void*>(invocation_handler_finalize)
    },
    {
        const_cast<char*>("invoke0"),
        const_cast<char*>("(JLjava/lang/Object;Ljava/lang/reflect/Method;[Ljava/lang/Object;)Ljava/lang/Object;"),
        reinterpret_cast<void*>(invocation_handler_invoke)
    }
};

static JNINativeMethod qoreJavaApiNativeMethods[] = {
    {const_cast<char*>("newConnectionWaiter0"), const_cast<char*>("()J"),
        reinterpret_cast<void*>(java_api_new_connection_waiter)},
    {const_cast<char*>("completeConnectionWaiter0"), const_cast<char*>("(J)V"),
        reinterpret_cast<void*>(java_api_complete_connection_waiter)},
    {const_cast<char*>("awaitConnectionWaiter0"), const_cast<char*>("(J)V"),
        reinterpret_cast<void*>(java_api_await_connection_waiter)},
    {const_cast<char*>("deleteConnectionWaiter0"), const_cast<char*>("(J)V"),
        reinterpret_cast<void*>(java_api_delete_connection_waiter)},
    {
        const_cast<char*>("initQore0"),
        const_cast<char*>("()J"),
        reinterpret_cast<void*>(java_api_init_qore)
    },
    {
        const_cast<char*>("initQoreBootstrap0"),
        const_cast<char*>("()V"),
        reinterpret_cast<void*>(qore_url_classloader_dummy)
    },
    {
        const_cast<char*>("callFunction0"),
        const_cast<char*>("(JLjava/lang/String;[Ljava/lang/Object;)Ljava/lang/Object;"),
        reinterpret_cast<void*>(java_api_call_function)
    },
    {
        const_cast<char*>("callFunctionSave0"),
        const_cast<char*>("(JLjava/lang/String;[Ljava/lang/Object;)Ljava/lang/Object;"),
        reinterpret_cast<void*>(java_api_call_function_save)
    },
    {
        const_cast<char*>("callStaticMethod0"),
        const_cast<char*>("(JLjava/lang/String;Ljava/lang/String;[Ljava/lang/Object;)Ljava/lang/Object;"),
        reinterpret_cast<void*>(java_api_call_static_method)
    },
    {
        const_cast<char*>("callStaticMethodSave0"),
        const_cast<char*>("(JLjava/lang/String;Ljava/lang/String;[Ljava/lang/Object;)Ljava/lang/Object;"),
        reinterpret_cast<void*>(java_api_call_static_method_save)
    },
    {
        // private native static QoreObject newObjectSave0(long pgm_ptr, String key, String class_name, Object...args);
        const_cast<char*>("newObjectSave0"),
        const_cast<char*>("(JLjava/lang/String;[Ljava/lang/Object;)Lorg/qore/jni/QoreObject;"),
        reinterpret_cast<void*>(java_api_new_object_save)
    },
    {
        // private native static boolean registerJavaThread0();
        const_cast<char*>("registerJavaThread0"),
        const_cast<char*>("()Z"),
        reinterpret_cast<void*>(java_api_register_java_thread)
    },
    {
        // private native static void deregisterJavaThread0();
        const_cast<char*>("deregisterJavaThread0"),
        const_cast<char*>("()V"),
        reinterpret_cast<void*>(java_api_deregister_java_thread)
    },
};

static JNINativeMethod qoreExceptionWrapperNativeMethods[] = {
    // The release path runs directly in module-jni's NativeCleanup C++ thread without a JNI native-method binding.
    {
        const_cast<char*>("getMessage0"),
        const_cast<char*>("(J)Ljava/lang/String;"),
        reinterpret_cast<void*>(qore_exception_wrapper_get_message)
    }
};

static JNINativeMethod qoreObjectBaseNativeMethods[] = {
    {
        const_cast<char*>("create0"),
        const_cast<char*>("(JJJLjava/lang/Object;[Ljava/lang/Object;)J"),
        reinterpret_cast<void*>(qore_object_create)
    },
    {
        const_cast<char*>("release0"),
        const_cast<char*>("(J)V"),
        reinterpret_cast<void*>(qore_object_release)
    },
    {
        const_cast<char*>("destroy0"),
        const_cast<char*>("(J)V"),
        reinterpret_cast<void*>(qore_object_destroy)
    },
    // pointerRelease0 is gone: the weak-reference release path now runs directly in module-jni's NativeCleanup C++
    // thread without going through a JNI native-method invocation adapter. See native_cleanup_thread_main below.
};

static JNINativeMethod qoreObjectNativeMethods[] = {
    {
        const_cast<char*>("className0"),
        const_cast<char*>("(J)Ljava/lang/String;"),
        reinterpret_cast<void*>(qore_object_class_name)
    },
    {
        const_cast<char*>("instanceOf0"),
        const_cast<char*>("(JLjava/lang/String;)Z"),
        reinterpret_cast<void*>(qore_object_instance_of)
    },
    {
        const_cast<char*>("callMethod0"),
        const_cast<char*>("(JJLjava/lang/String;[Ljava/lang/Object;)Ljava/lang/Object;"),
        reinterpret_cast<void*>(qore_object_call_method)
    },
    {
        const_cast<char*>("callMethodSave0"),
        const_cast<char*>("(JJLjava/lang/String;[Ljava/lang/Object;)Ljava/lang/Object;"),
        reinterpret_cast<void*>(qore_object_call_method_save)
    },
    {
        const_cast<char*>("getMemberValue0"),
        const_cast<char*>("(JLjava/lang/String;)Ljava/lang/Object;"),
        reinterpret_cast<void*>(qore_object_get_member_value)
    },
};

static JNINativeMethod qoreClosureNativeMethods[] = {
    {
        const_cast<char*>("call0"),
        const_cast<char*>("(JJ[Ljava/lang/Object;)Ljava/lang/Object;"),
        reinterpret_cast<void*>(qore_closure_call)
    },
    {
        const_cast<char*>("callSave0"),
        const_cast<char*>("(JJ[Ljava/lang/Object;)Ljava/lang/Object;"),
        reinterpret_cast<void*>(qore_closure_call_save)
    },
    // The release path runs directly in module-jni's NativeCleanup C++ thread without a JNI native-method binding.
};

static JNINativeMethod qoreURLClassLoaderNativeMethods[] = {
    {
        const_cast<char*>("getCachedClass0"),
        const_cast<char*>("(Ljava/lang/String;)[B"),
        reinterpret_cast<void*>(qore_url_classloader_get_cached_class),
    },
    {
        const_cast<char*>("getInternalClass0"),
        const_cast<char*>("(Ljava/lang/String;)[B"),
        reinterpret_cast<void*>(qore_url_classloader_get_internal_class),
    },
    {
        const_cast<char*>("generateByteCode0"),
        const_cast<char*>("(JLjava/lang/String;Ljava/lang/String;Ljava/lang/String;ZZJ)[B"),
        reinterpret_cast<void*>(qore_url_classloader_generate_byte_code),
    },
    {
        const_cast<char*>("importPythonModule0"),
        const_cast<char*>("(JLjava/lang/String;Ljava/lang/String;)V"),
        reinterpret_cast<void*>(qore_url_classloader_import_python_module),
    },
    {
        const_cast<char*>("getClassesInNamespace0"),
        const_cast<char*>("(JLjava/lang/String;Ljava/lang/String;ZZZLjava/util/ArrayList;)V"),
        reinterpret_cast<void*>(qore_url_classloader_get_classes_in_namespace),
    },
    {
        const_cast<char*>("getInternalClassesForPackage0"),
        const_cast<char*>("(JLjava/lang/String;Ljava/util/ArrayList;)V"),
        reinterpret_cast<void*>(qore_url_classloader_get_internal_classes_for_package),
    },
    {
        const_cast<char*>("getContextProgram0"),
        const_cast<char*>("(Lorg/qore/jni/QoreURLClassLoader;Lorg/qore/jni/BooleanWrapper;Z)J"),
        reinterpret_cast<void*>(qore_url_classloader_get_context_program),
    },
    {
        const_cast<char*>("clearCompilationCache0"),
        const_cast<char*>("(JJ)Z"),
        reinterpret_cast<void*>(qore_url_classloader_clear_compilation_cache),
    },
    {
        const_cast<char*>("shutdownContext0"),
        const_cast<char*>("()V"),
        reinterpret_cast<void*>(qore_url_classloader_shutdown_context),
    },
    {
        const_cast<char*>("dummy0"),
        const_cast<char*>("()V"),
        reinterpret_cast<void*>(qore_url_classloader_dummy),
    },
    {
        const_cast<char*>("debug0"),
        const_cast<char*>("(J)V"),
        reinterpret_cast<void*>(qore_url_classloader_debug),
    },
    {
        const_cast<char*>("checkProgramAccess0"),
        const_cast<char*>("(J)V"),
        reinterpret_cast<void*>(qore_url_classloader_check_program_access),
    },
    {
        const_cast<char*>("checkNewLoader0"),
        const_cast<char*>("(Z)V"),
        reinterpret_cast<void*>(qore_url_classloader_check_new_loader),
    },
    {
        const_cast<char*>("checkAccessUnlessShutDown0"),
        const_cast<char*>("(J)Z"),
        reinterpret_cast<void*>(qore_url_classloader_check_unless_shut_down),
    },
    {
        const_cast<char*>("programReachable0"),
        const_cast<char*>("(J)Z"),
        reinterpret_cast<void*>(qore_url_classloader_program_reachable),
    },
    {
        const_cast<char*>("getSyscl0"),
        const_cast<char*>("()Lorg/qore/jni/QoreURLClassLoader;"),
        reinterpret_cast<void*>(qore_url_classloader_get_syscl),
    },
    {
        const_cast<char*>("getModuleLoader0"),
        const_cast<char*>("(Ljava/lang/String;)Lorg/qore/jni/QoreURLClassLoader;"),
        reinterpret_cast<void*>(qore_url_classloader_get_module_loader),
    },
    {
        const_cast<char*>("getCanonicalLoader0"),
        const_cast<char*>("(Ljava/lang/String;)Lorg/qore/jni/QoreURLClassLoader;"),
        reinterpret_cast<void*>(qore_url_classloader_get_canonical_loader),
    },
    {
        const_cast<char*>("hasOwnClass0"),
        const_cast<char*>("(Ljava/lang/String;)Z"),
        reinterpret_cast<void*>(qore_url_classloader_has_own_class),
    },
};

static JNINativeMethod javaClassBuilderNativeMethods[] = {
    {
        const_cast<char*>("doStaticCall0"),
        const_cast<char*>("(Ljava/lang/String;JJJJ[Ljava/lang/Object;)Ljava/lang/Object;"),
        reinterpret_cast<void*>(java_class_builder_do_static_call),
    },
    {
        const_cast<char*>("doNormalCallHeld0"),
        const_cast<char*>("(Ljava/lang/String;Lorg/qore/jni/QoreObjectBase;JJ[Ljava/lang/Object;)Ljava/lang/Object;"),
        reinterpret_cast<void*>(java_class_builder_do_normal_call_held),
    },
    {
        const_cast<char*>("doNormalCall0"),
        const_cast<char*>("(Ljava/lang/String;JJJ[Ljava/lang/Object;)Ljava/lang/Object;"),
        reinterpret_cast<void*>(java_class_builder_do_normal_call),
    },
    {
        const_cast<char*>("doFunctionCall0"),
        const_cast<char*>("(JJJ[Ljava/lang/Object;)Ljava/lang/Object;"),
        reinterpret_cast<void*>(java_class_builder_do_function_call),
    },
    {
        const_cast<char*>("getConstantValue0"),
        const_cast<char*>("(JJ)Ljava/lang/Object;"),
        reinterpret_cast<void*>(java_class_builder_get_constant_value),
    },
};

// process-wide cache of canonical-loader resolutions: binary-name -> jobject (global ref).
// Once a name is resolved, every subsequent caller gets the SAME loader, regardless of
// which Program drove the first lookup.  Without this, MM.getModuleHash() iteration order
// is non-deterministic and consumer Programs that locate a binary-module class via the
// user-module fallback can land on different user-module Programs (and thus different
// loaders) for the same name, which JVM later rejects with "different Class objects"
// loader-constraint violations.  Each cached value is an independent JNI global reference
// (created via NewGlobalRef) so the classloader stays alive even after its owning
// JniExternalProgramData is destroyed — this prevents dangling-pointer crashes in the
// JVM's Dictionary::find / findLoadedClass0.
static ForkAbandonedContainer<std::unordered_map<std::string, jobject>> canonical_loader_cache;
static QoreThreadLock canonical_loader_cache_lock;

#ifdef DEBUG
//! the global references made for the cache of canonical class loaders that are not deleted yet (qore#8737)
static std::atomic<int64> dbg_canonical_loader_refs{0};
#define DBG_CANONICAL_LOADER_REFS(n) dbg_canonical_loader_refs.fetch_add(n, std::memory_order_relaxed)
#else
#define DBG_CANONICAL_LOADER_REFS(n)
#endif

// Helper: cache a loader, creating an independent global ref to keep it alive.
static void cacheCanonicalLoader(const char* bin_name, jobject loader) {
    JNIEnv* jenv = jni::Jvm::getEnv();
    jobject global = jenv->NewGlobalRef(loader);
    if (!global) {
        return;
    }
    AutoLocker al(canonical_loader_cache_lock);
    // counted with the lock held, so that the count of leaked references read with the lock is exact
    DBG_CANONICAL_LOADER_REFS(1);
    bool inserted;
    try {
        DBG_JNI_ALLOC_FAIL_POINT(CanonicalLoaderCache);
        inserted = canonical_loader_cache.emplace(bin_name, global).second;
    } catch (...) {
        // the entry cannot be allocated: the reference is deleted, as the cache does not have it (qore#8737)
        jenv->DeleteGlobalRef(global);
        DBG_CANONICAL_LOADER_REFS(-1);
        throw;
    }
    if (!inserted) {
        // Already cached by another thread; release our extra ref
        jenv->DeleteGlobalRef(global);
        DBG_CANONICAL_LOADER_REFS(-1);
    }
}

// RAII helper: snapshots the calling thread's QoreURLClassLoader.current at
// construction and restores it at destruction.  Used to wrap canonical-loader
// resolution so that lazily creating a JEPD for a module Program (whose
// QoreURLClassLoader constructor calls `setContext()` on itself) does not
// displace the parser's classloader from the thread-local — which would
// otherwise reroute later JNI-driven Qore API calls (notably the
// `QoreJavaApi.callFunction("load_module", ...)` invocations from Java
// wrapper class static initializers like `org.qore.lang.mailmessage.Message`)
// into the wrong Program, breaking parse-time resolution of symbols defined
// by the loaded Qore module (e.g. `MailMessage::ContentEncoding`).
class QoreUrlClassLoaderContextSaver {
public:
    DLLLOCAL QoreUrlClassLoaderContextSaver(Env& env) : env(env) {
        try {
            LocalReference<jobject> current = env.callStaticObjectMethod(Globals::classQoreURLClassLoader,
                Globals::methodQoreURLClassLoaderGetCurrent, nullptr);
            // QoreURLClassLoader.getCurrent() returns null when no thread-
            // local context has been set on this thread; LocalReference::
            // makeGlobal() asserts on null, so guard explicitly.
            if (current) {
                saved = current.makeGlobal();
            }
        } catch (jni::Exception& e) {
            e.ignore();
        }
    }

    DLLLOCAL ~QoreUrlClassLoaderContextSaver() {
        try {
            if (saved) {
                env.callVoidMethod(saved, Globals::methodQoreURLClassLoaderSetContext, nullptr);
            }
            // If saved was null, leave the (possibly newly-set) context in
            // place — there is no prior context to restore, and clearing
            // here could regress callers that genuinely needed the new
            // context to take effect.
        } catch (jni::Exception& e) {
            e.ignore();
        }
    }

private:
    Env& env;
    GlobalReference<jobject> saved;
};

// Returns the cached canonical loader for bin_name, or nullptr if there is no usable entry.
/** Entries whose owning Program has been destroyed (pgm_ptr cleared by the JEPD destructor) are
    stale: classes loaded through them would call into freed program data.  Such entries are
    evicted here so the caller re-resolves.
*/
static jobject lookupCanonicalLoaderCache(Env& env, const char* bin_name) {
    AutoLocker al(canonical_loader_cache_lock);
    auto it = canonical_loader_cache.find(bin_name);
    if (it == canonical_loader_cache.end()) {
        return nullptr;
    }
    jobject cached = it->second;
    long pgm_ptr = 0;
    try {
        pgm_ptr = env.callLongMethod(cached, Globals::methodQoreURLClassLoaderGetPtr, nullptr);
    } catch (jni::Exception& e) {
        e.ignore();
    }
    if (!pgm_ptr) {
        JNIEnv* jenv = jni::Jvm::getEnv();
        jenv->DeleteGlobalRef(cached);
        DBG_CANONICAL_LOADER_REFS(-1);
        canonical_loader_cache.erase(it);
        return nullptr;
    }
    return cached;
}

// Returns the QoreProgram owning the given QoreURLClassLoader, held by \a holder, or nullptr, also if it has been
// deleted: the class loader's Program pointer is validated (see JniJavaProgramRef); the Program is not entered, as
// the lookups are made by class loads, which a Java compiler can make on its own threads while the Program is parsed
static QoreProgram* getClassLoaderProgram(Env& env, jobject loader, std::optional<JniJavaProgramRef>& holder) {
    if (!loader) {
        return nullptr;
    }
    try {
        jlong ptr = env.callLongMethod(loader, Globals::methodQoreURLClassLoaderGetPtr, nullptr);
        holder.emplace(env, ptr, loader);
        return holder->get();
    } catch (jni::Exception& e) {
        e.ignore();
    }
    return nullptr;
}

jobject Globals::getCanonicalLoader(Env& env, jobject this_loader, const char* bin_name) {
    if (!bin_name || !*bin_name) {
        return nullptr;
    }
    // Preserve the calling thread's QoreURLClassLoader across this lookup.
    // See QoreUrlClassLoaderContextSaver above for why.
    QoreUrlClassLoaderContextSaver ctx_saver(env);

    // Module-owned: qoremod.<mod>.<X>.  For user modules we use the module's own Program.
    // For binary modules (no user-module Program) we fall through to the qpath-search
    // path below — a binary-module class like `qoremod.logger_bin.LoggerInterface` lives
    // in `Qore::Logger::LoggerInterface` (logger_bin's root ns) and the QoreClass lookup
    // finds it in any Program that has the module's parent module loaded.
    bool tried_qpath_via_qoremod = false;
    std::string qoremod_qpath;
    if (!strncmp(bin_name, "qoremod.", 8)) {
        const char* p = bin_name + 8;
        const char* dot = strchr(p, '.');
        if (!dot || dot == p) {
            return nullptr;
        }
        std::string mod(p, dot - p);
        // the module name alone determines the answer here, so a cached entry is always valid
        jobject cached = lookupCanonicalLoaderCache(env, bin_name);
        if (cached) {
            return cached;
        }
        jobject user_loader = getModuleClassLoader(mod.c_str());
        if (user_loader) {
            cacheCanonicalLoader(bin_name, user_loader);
            return user_loader;
        }
        // binary module: build qpath = <module-root-ns>::<rest-with-dots-as-::>
        std::optional<JniJavaProgramRef> probe_holder;
        QoreProgram* probe_pgm = getClassLoaderProgram(env, this_loader, probe_holder);
        if (probe_pgm) {
            const QoreNamespace* ns = get_module_root_ns(mod.c_str(), probe_pgm);
            if (ns) {
                qoremod_qpath = ns->getPath(true);
                qoremod_qpath.append("::");
                for (const char* q = dot + 1; *q; ++q) {
                    if (*q == '.') {
                        qoremod_qpath.append("::");
                    } else {
                        qoremod_qpath.push_back(*q);
                    }
                }
                tried_qpath_via_qoremod = true;
            }
        }
        if (!tried_qpath_via_qoremod) {
            return nullptr;
        }
    }

    // Legacy / shadow form: qore.X.Y.Z corresponds to QoreClass ::X::Y::Z.
    //
    // A class declared in a user Program is resolved from the calling Program's own view
    // (see below); everything else picks a stable canonical owner from the user-module
    // Programs registered with ModuleManager (held alive by MM, so they outlive transient
    // validator/sandbox/side Programs that often initiate these lookups).
    //
    // Cross-program class-identity used to be a concern here (validators
    // need their getClass() result to match the Java wrapper's parent).
    // That invariant is now preserved at the bytecode level: $qore_cls_pgm_id
    // + $qore_cls_path embed (programId, qpath) and tryGetQoreClass resolves
    // them via QoreProgram::resolveProgramId() + findClass() at access time,
    // yielding a current QoreClass in the canonical owner's namespace tree
    // whose classID matches every importer (preserved across importClass).
    //
    // qore.Python.<X>... — Python module classes are emitted under qore.Python.<...> for
    // shadow / per-Program forms, but a QoreProgram->findClass("Python::...") call has
    // side effects on the python module's namespace (lazy class registration on lookup)
    // that mutate the program's namespace mid-execution and break in-flight Java
    // compilation.  Skip routing for these names; they go through local generation in
    // the calling loader, which mirrors the pre-canonicalization behaviour.
    if (!strncmp(bin_name, "qore.Python.", 12)) {
        return nullptr;
    }
    if (tried_qpath_via_qoremod || !strncmp(bin_name, "qore.", 5)) {
        std::string qpath;
        if (tried_qpath_via_qoremod) {
            qpath = std::move(qoremod_qpath);
        } else {
            for (const char* p = bin_name + 5; *p; ++p) {
                if (*p == '.') {
                    qpath.append("::");
                } else {
                    qpath.push_back(*p);
                }
            }
        }

        // Resolve from the calling Program's own view first.
        //
        // `qore.<X>.<Y>...` addresses a namespace path, and two Programs in one process can
        // legitimately hold *different* classes at the same path.  Qorus is the canonical
        // example: qorus-core declares the server-side ::OMQ::UserApi::UserApi in its own
        // Program, while the QorusClientBase module Program holds the client-side variant of
        // the same class.  The class the calling Program can see is the one its Java code
        // means, so the caller's view is authoritative here; the module walk below is only a
        // fallback for callers that cannot see the class at all.  Without this, the walk
        // below picks whichever module Program happens to be iterated first (it hit an
        // unrelated connection module that merely `%requires` the Qorus client), and every
        // Java caller in the process is then bound to that Program's class.
        //
        // Routing to the class's *source* Program (preserved across importClass) rather than
        // to the caller keeps Class identity canonical: every consumer Program that imports
        // the same class resolves to the same owner, and so to a single Java Class object.
        // Classes with no source Program - built-in and binary-module classes such as
        // qore.Qore.SQL.AbstractDatasource - are left to the module walk, which is what keeps
        // them on a single shared loader across Programs.
        //
        // The result is deliberately NOT stored in canonical_loader_cache: that cache is keyed
        // by binary name alone, so caching a caller-dependent answer would hand the first
        // caller's class to every other Program in the process - which is the bug this
        // resolution order fixes.
        //
        // Only the legacy qore.<X>.<Y> form is ambiguous this way.  A qoremod.<mod>.<rest>
        // name states its owning module outright, so the module is always the canonical
        // owner; resolving those from the caller instead hands every consumer Program its own
        // Java Class and the JVM then rejects cross-loader use with a LinkageError.
        std::optional<JniJavaProgramRef> caller_holder;
        QoreProgram* caller_pgm = getClassLoaderProgram(env, this_loader, caller_holder);
        const QoreClass* caller_qc = nullptr;
        if (caller_pgm) {
            ExceptionSink xsink;
            caller_qc = caller_pgm->findClass(qpath.c_str(), &xsink);
            xsink.clear();
        }
        if (caller_qc && !tried_qpath_via_qoremod) {
            QoreProgram* owner_pgm = caller_qc->getSourceProgram();
            if (!owner_pgm && !caller_qc->isSystem() && !caller_qc->getModuleName()) {
                // A class declared natively in the calling Program itself has no source
                // Program recorded; the calling Program is then its only owner.  This is how
                // host applications provide their API (qorus-core, qwf, qsvc and qjob parse
                // OMQ::UserApi::UserApi and friends into each interface Program).  Built-in
                // classes and module-provided classes are excluded: they are shared across
                // Programs and must stay on the single loader the module walk below picks,
                // or the JVM rejects their use across loaders with a LinkageError.
                owner_pgm = caller_pgm;
            }
            if (owner_pgm) {
                JniExternalProgramData* jpc = nullptr;
                try {
                    jpc = JniExternalProgramData::getCreateJniProgramData(owner_pgm);
                } catch (jni::Exception& e) {
                    // the owning Program is being deleted: the module programs below are searched instead
                    e.ignore();
                }
                if (jpc) {
                    return jpc->getClassLoader();
                }
            }
        }

        // Walk module programs to find one with the class.  These are stable
        // (held by ModuleManager) so they're safe canonical owners.
        jobject cached = lookupCanonicalLoaderCache(env, bin_name);
        if (cached) {
            return cached;
        }
        const QoreClass* qc = nullptr;
        QoreProgram* finder_pgm = nullptr;
        ReferenceHolder<QoreHashNode> mod_hash(MM.getModuleHash(), nullptr);
        if (mod_hash) {
            ConstHashIterator i(*mod_hash);
            while (i.next()) {
                QoreProgram* mod_pgm = ModuleManager::findUserModuleProgram(i.getKey());
                if (!mod_pgm) {
                    continue;
                }
                ExceptionSink xsink;
                qc = mod_pgm->findClass(qpath.c_str(), &xsink);
                xsink.clear();
                if (qc) {
                    finder_pgm = mod_pgm;
                    break;
                }
            }
        }
        if (!qc && caller_qc) {
            // Fallback: use the class the calling loader's Program sees.  Reaching here with
            // a class the caller can see means it is a built-in or module-provided class with
            // no source Program (the caller-first resolution above returned for everything
            // else) that no user-module Program surfaces — so the calling Program is the only
            // canonical owner available.  Without this, two loaders (e.g. qwf-main and
            // per-workflow) each generate their own Java class for it and the JVM rejects use
            // across them with a LinkageError.
            qc = caller_qc;
            finder_pgm = caller_pgm;
        }
        if (!qc) {
            return nullptr;
        }
        // Prefer the source program (where the class was originally declared,
        // preserved across imports).  Fall back to the finder program when
        // the class has no source program recorded (binary-module classes
        // typically lack an spgm and must be canonicalised on the program
        // that surfaces them).
        QoreProgram* owner_pgm = qc->getSourceProgram();
        if (!owner_pgm) {
            owner_pgm = finder_pgm;
        }
        if (!owner_pgm) {
            return nullptr;
        }
        JniExternalProgramData* jpc = JniExternalProgramData::getCreateJniProgramData(owner_pgm);
        if (!jpc) {
            return nullptr;
        }
        jobject loader = jpc->getClassLoader();
        cacheCanonicalLoader(bin_name, loader);
        return loader;
    }

    return nullptr;
}

bool Globals::hasOwnClass(Env& env, jobject this_loader, const char* bin_name) {
    if (strncmp(bin_name, "qore.", 5)) {
        return false;
    }
    std::string qpath;
    for (const char* p = bin_name + 5; *p; ++p) {
        if (*p == '.') {
            qpath.append("::");
        } else {
            qpath.push_back(*p);
        }
    }

    std::optional<JniJavaProgramRef> holder;
    QoreProgram* pgm = getClassLoaderProgram(env, this_loader, holder);
    if (!pgm) {
        return false;
    }

    size_t pos = qpath.rfind("::");
    std::string name = pos == std::string::npos ? qpath : qpath.substr(pos + 2);
    bool functions = name == JniImportedFunctionClassName;
    if (functions || name == JniImportedConstantClassName) {
        // the functions and constants of the Qore namespace are the same in all Programs
        if (!qpath.compare(0, 6, "Qore::")) {
            return false;
        }
        const QoreNamespace* ns = pos == std::string::npos
            ? pgm->getRootNS()
            : const_cast<const QoreProgram*>(pgm)->findNamespace(QoreString(qpath.substr(0, pos)));
        if (!ns) {
            return false;
        }
        return functions ? QoreNamespaceFunctionIterator(*ns).next() : QoreNamespaceConstantIterator(*ns).next();
    }

    ExceptionSink xsink;
    const QoreClass* cls = pgm->findClass(qpath.c_str(), &xsink);
    xsink.clear();
    return cls;
}

jobject Globals::getModuleClassLoader(const char* name) {
    if (!name || !*name) {
        return nullptr;
    }
#ifdef DEBUG
    // a test hook (debug builds): a failure of the named module's lookup, raised as a Qore exception
    if (const char* fail = getenv("QORE_JNI_TEST_MODULE_LOADER_FAIL")) {
        if (!strcmp(fail, name)) {
            ExceptionSink xsink;
            xsink.raiseException("JNI-TEST-ERROR", "injected module loader failure for module '%s'", name);
            throw XsinkException(xsink);
        }
    }
#endif
    QoreProgram* pgm = ModuleManager::findUserModuleProgram(name);
    if (!pgm) {
        return nullptr;
    }
    // Lazily attach JniExternalProgramData (and thus a QoreURLClassLoader) to the module's
    // Program if it doesn't already have one — modules that don't `%requires jni` themselves
    // still need a single canonical loader to host their `qoremod.<mod>.*` Java classes for
    // every consumer Program that references them.
    JniExternalProgramData* jpc = JniExternalProgramData::getCreateJniProgramData(pgm);
    if (!jpc) {
        return nullptr;
    }
    return jpc->getClassLoader();
}

#ifdef DEBUG
int64 Globals::dbgCanonicalLoaderLeakedRefs() {
    AutoLocker al(canonical_loader_cache_lock);
    return dbg_canonical_loader_refs.load(std::memory_order_relaxed)
        - static_cast<int64>(canonical_loader_cache.size());
}
#endif

void Globals::removeCanonicalLoaderCacheEntries(jobject loader) {
    JNIEnv* jenv = nullptr;
    try {
        jenv = jni::Jvm::getEnv();
    } catch (...) {
        return;
    }
    AutoLocker al(canonical_loader_cache_lock);
    auto it = canonical_loader_cache.begin();
    while (it != canonical_loader_cache.end()) {
        if (jenv->IsSameObject(it->second, loader)) {
            jenv->DeleteGlobalRef(it->second);
            DBG_CANONICAL_LOADER_REFS(-1);
            it = canonical_loader_cache.erase(it);
        } else {
            ++it;
        }
    }
}

LocalReference<jclass> Globals::findDefineClass(Env& env, const char* name, jobject loader, const unsigned char* buf,
    jsize bufLen) {
    if (!loader) {
        QoreString jname(name);
        jname.replaceAll(".", "/");
        if (already_initialized) {
            // During bootstrap, classes from qore-jni.jar are already loaded by the app classloader
            // We MUST use FindClass to get those classes so native methods are registered correctly
            // If FindClass fails (class not found), fall back to DefineClass
            return env.findDefineClass(jname.c_str(), nullptr, buf, bufLen);
        } else {
            return env.defineClass(jname.c_str(), nullptr, buf, bufLen);
        }
    } else {
        std::vector<jvalue> jargs(2);
        LocalReference<jbyteArray> jbyte_code = env.newByteArray(bufLen).as<jbyteArray>();
        for (jsize i = 0; i < static_cast<jsize>(bufLen); ++i) {
            env.setByteArrayElement(jbyte_code, i, ((const char*)buf)[i]);
        }

        LocalReference<jstring> bname = env.newString(name);
        jargs[0].l = bname;
        jargs[1].l = jbyte_code;
        return env.callObjectMethod(loader, Globals::methodQoreURLClassLoaderDefineClassUnconditional, &jargs[0]).as<jclass>();
    }
}

static bool digits_only(const char* s) {
    while (*s) {
        if (!isdigit(*s++)) {
            return false;
        }
    }

    return true;
}

static void check_java_version() {
    jni::Env env;
    LocalReference<jstring> jprop = env.newString("java.version");

    std::vector<jvalue> jargs(1);
    jargs[0].l = jprop;

    LocalReference<jstring> str = env.callStaticObjectMethod(Globals::classSystem,
        Globals::methodSystemGetProperty, &jargs[0]).as<jstring>();

    int mver = -1;
    Env::GetStringUtfChars jver(env, str);
    const char* p = strchr(jver.c_str(), '.');
    if (p) {
        QoreString maj(jver.c_str(), p - jver.c_str());
        mver = atoi(maj.c_str());
    } else {
        p = strchr(jver.c_str(), '-');
        if (p || digits_only(jver.c_str())) {
            mver = atoi(jver.c_str());
        } else {
            mver = atoi(jver.c_str());
            throw QoreStandardException("JAVA-VERSION-ERROR", "the jni module was compiled with Java %d, but runtime " \
                "Java version cannot be determined from '%s'; please install the correct version of Java and try again (%d)",
                JAVA_VERSION_MAJOR, jver.c_str());
        }
    }
    if (JAVA_VERSION_MAJOR != mver) {
        throw QoreStandardException("JAVA-VERSION-ERROR", "the jni module was compiled with Java %d; the runtime " \
            "Java version is %s; please install the correct version of Java and try again", JAVA_VERSION_MAJOR,
            jver.c_str());
    }
}

constexpr const char* INIT_PROP_NAME = "qore.QoreURLClassLoader.init";

void Globals::defineQoreURLClassLoader(Env& env) {
    printd(5, "defineQoreURLClassLoader() starting\n");

    findDefineClass(env, "org.qore.jni.QoreJavaFileObject", nullptr,
        java_org_qore_jni_QoreJavaFileObject_class, java_org_qore_jni_QoreJavaFileObject_class_len).makeGlobal();

    classBooleanWrapper = findDefineClass(env, "org.qore.jni.BooleanWrapper", nullptr,
        java_org_qore_jni_BooleanWrapper_class, java_org_qore_jni_BooleanWrapper_class_len).makeGlobal();
    methodBooleanWrapperSetTrue = env.getMethod(classBooleanWrapper, "setTrue", "()V");
    // NativeCleanup must be defined in the same loader as the wrapper classes
    // (QoreInvocationHandler, QoreClosure, QoreExceptionWrapper, QoreObjectBase) since
    // their constructors call NativeCleanup.register(); the inner Ref class also needs
    // to be available because we read its `ptr` and `kind` fields from the C++ cleanup
    // thread.  See native_cleanup_thread_main in Jvm.cpp.
    {
        LocalReference<jclass> native_cleanup = findDefineClass(env, "org.qore.jni.NativeCleanup", nullptr,
            java_org_qore_jni_NativeCleanup_class, java_org_qore_jni_NativeCleanup_class_len);
        env.registerNatives(native_cleanup, nativeCleanupNativeMethods,
            sizeof(nativeCleanupNativeMethods) / sizeof(JNINativeMethod));
    }
    findDefineClass(env, "org.qore.jni.NativeCleanup$Ref", nullptr,
        java_org_qore_jni_NativeCleanup_Ref_class, java_org_qore_jni_NativeCleanup_Ref_class_len).makeGlobal();
    findDefineClass(env, "org.qore.jni.ClassModInfo", nullptr,
        java_org_qore_jni_ClassModInfo_class, java_org_qore_jni_ClassModInfo_class_len).makeGlobal();
    findDefineClass(env, "org.qore.jni.QoreURLClassLoader$1", nullptr, java_org_qore_jni_QoreURLClassLoader_1_class,
        java_org_qore_jni_QoreURLClassLoader_1_class_len);
    findDefineClass(env, "org.qore.jni.QoreURLClassLoader$2", nullptr, java_org_qore_jni_QoreURLClassLoader_2_class,
        java_org_qore_jni_QoreURLClassLoader_2_class_len);
    // a call into Qore through a class loader whose Program has been deleted (qore#6845)
    findDefineClass(env, "org.qore.jni.QoreURLClassLoader$ProgramDeletedException", nullptr,
        java_org_qore_jni_QoreURLClassLoader_ProgramDeletedException_class,
        java_org_qore_jni_QoreURLClassLoader_ProgramDeletedException_class_len);
    findDefineClass(env, "org.qore.jni.QoreURLClassLoader$ClasspathEntry", nullptr,
        java_org_qore_jni_QoreURLClassLoader_ClasspathEntry_class,
        java_org_qore_jni_QoreURLClassLoader_ClasspathEntry_class_len);
    // a classpath resolved once for its sandbox check and its use (qore#6818)
    classQoreURLClassLoaderResolvedClasspath = findDefineClass(env, "org.qore.jni.QoreURLClassLoader$ResolvedClasspath",
        nullptr, java_org_qore_jni_QoreURLClassLoader_ResolvedClasspath_class,
        java_org_qore_jni_QoreURLClassLoader_ResolvedClasspath_class_len).makeGlobal();
    methodResolvedClasspathSize = env.getMethod(classQoreURLClassLoaderResolvedClasspath, "size", "()I");
    methodResolvedClasspathEncodedPath = env.getMethod(classQoreURLClassLoaderResolvedClasspath, "encodedPath",
        "(I)[B");
    methodResolvedClasspathIsWildcardMatch = env.getMethod(classQoreURLClassLoaderResolvedClasspath,
        "isWildcardMatch", "(I)Z");
    methodResolvedClasspathManifestReferrer = env.getMethod(classQoreURLClassLoaderResolvedClasspath,
        "manifestReferrer", "(I)Ljava/lang/String;");
    methodResolvedClasspathGivenEntry = env.getMethod(classQoreURLClassLoaderResolvedClasspath,
        "givenEntry", "(I)Ljava/lang/String;");
    methodResolvedClasspathRefusal = env.getMethod(classQoreURLClassLoaderResolvedClasspath, "refusal",
        "(I)Ljava/lang/String;");
    methodResolvedClasspathBindPolicy = env.getMethod(classQoreURLClassLoaderResolvedClasspath, "bindPolicy",
        "(J)V");

    // the compiler classpath: every class loader has a reference to the budget of its Program's copies
    findDefineClass(env, "org.qore.jni.QoreCompilerClasspath", nullptr, java_org_qore_jni_QoreCompilerClasspath_class,
        java_org_qore_jni_QoreCompilerClasspath_class_len);
    findDefineClass(env, "org.qore.jni.QoreCompilerClasspath$Budget", nullptr,
        java_org_qore_jni_QoreCompilerClasspath_Budget_class, java_org_qore_jni_QoreCompilerClasspath_Budget_class_len);
    findDefineClass(env, "org.qore.jni.QoreCompilerClasspath$Copy", nullptr,
        java_org_qore_jni_QoreCompilerClasspath_Copy_class, java_org_qore_jni_QoreCompilerClasspath_Copy_class_len);
    findDefineClass(env, "org.qore.jni.QoreCompilerClasspath$PrivateParent", nullptr,
        java_org_qore_jni_QoreCompilerClasspath_PrivateParent_class,
        java_org_qore_jni_QoreCompilerClasspath_PrivateParent_class_len);

    // create our class loader to load module classes
    classQoreURLClassLoader = findDefineClass(env, "org.qore.jni.QoreURLClassLoader", nullptr,
        java_org_qore_jni_QoreURLClassLoader_class, java_org_qore_jni_QoreURLClassLoader_class_len).makeGlobal();

    env.registerNatives(classQoreURLClassLoader, qoreURLClassLoaderNativeMethods,
        sizeof(qoreURLClassLoaderNativeMethods) / sizeof(JNINativeMethod));

    ctorQoreURLClassLoader = env.getMethod(classQoreURLClassLoader, "<init>", "(JLjava/lang/ClassLoader;)V");
    methodQoreURLClassLoaderAddPath = env.getMethod(classQoreURLClassLoader, "addPathIntern", "(Ljava/lang/String;)V");
    methodQoreURLClassLoaderAddResolvedPath = env.getMethod(classQoreURLClassLoader, "addResolvedPath",
        "(Lorg/qore/jni/QoreURLClassLoader$ResolvedClasspath;)V");
    methodQoreURLClassLoaderAddGlobalPath = env.getMethod(classQoreURLClassLoader, "addGlobalPathIntern",
        "(Ljava/lang/String;)V");
    methodQoreURLClassLoaderLoadClass = env.getMethod(classQoreURLClassLoader, "loadClass",
        "(Ljava/lang/String;)Ljava/lang/Class;");
    methodQoreURLClassLoaderLoadClassWithPtr = env.getMethod(classQoreURLClassLoader, "loadClassWithPtr",
        "(Ljava/lang/String;J)Ljava/lang/Class;");
    methodQoreURLClassLoaderLoadResolveClass = env.getMethod(classQoreURLClassLoader, "loadResolveClass",
        "(Ljava/lang/String;)Ljava/lang/Class;");
    methodQoreURLClassLoaderSetContext = env.getMethod(classQoreURLClassLoader, "setContext", "()V");
    methodQoreURLClassLoaderGetProgramPtr = env.getStaticMethod(classQoreURLClassLoader, "getProgramPtr", "()J");
    methodQoreURLClassLoaderAddPendingClass = env.getMethod(classQoreURLClassLoader, "addPendingClassIntern",
        "(Ljava/lang/String;[B)V");
    methodQoreURLClassLoaderDefineResolveClass = env.getMethod(classQoreURLClassLoader, "defineResolveClassIntern",
        "(Ljava/lang/String;[BII)Ljava/lang/Class;");
    methodQoreURLClassLoaderGetResolveClass = env.getMethod(classQoreURLClassLoader, "getResolveClass",
        "(Ljava/lang/String;)Ljava/lang/Class;");
    methodQoreURLClassLoaderClearCache = env.getMethod(classQoreURLClassLoader, "clearCacheIntern", "()V");
    methodQoreURLClassLoaderDefineClassUnconditional = env.getMethod(classQoreURLClassLoader, "defineClassUnconditionalIntern",
        "(Ljava/lang/String;[B)Ljava/lang/Class;");
    methodQoreURLClassLoaderGetPtr = env.getMethod(classQoreURLClassLoader, "getPtrIntern", "()J");
    methodQoreURLClassLoaderGetCurrent = env.getStaticMethod(classQoreURLClassLoader, "getCurrent",
        "()Lorg/qore/jni/QoreURLClassLoader;");
    methodQoreURLClassLoaderCheckInProgress = env.getMethod(classQoreURLClassLoader, "checkInProgress",
        "(Ljava/lang/String;)Z");
    methodQoreURLClassLoaderClearProgramPtr = env.getMethod(classQoreURLClassLoader, "clearProgramPtrIntern", "()V");
    methodQoreURLClassLoaderClearContext = env.getMethod(classQoreURLClassLoader, "clearContext", "()V");
    methodQoreURLClassLoaderIsClassOfDeletedProgram = env.getStaticMethod(classQoreURLClassLoader,
        "isClassOfDeletedProgramIntern", "(Ljava/lang/Class;)Z");
    methodQoreURLClassLoaderGetDeletedParentCount = env.getMethod(classQoreURLClassLoader,
        "getDeletedParentCountIntern", "()I");
    methodQoreURLClassLoaderRegisterSharedDynamicClass = env.getMethod(classQoreURLClassLoader,
        "registerSharedDynamicClassIntern", "(Ljava/lang/String;)V");

    //printd(5, "defineQoreURLClassLoader() done\n");
}

bool Globals::init() {
    Env env(false);

    // check version first
    classSystem = env.findClass("java/lang/System").makeGlobal();
    methodSystemSetProperty = env.getStaticMethod(classSystem, "setProperty",
        "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;");
    methodSystemGetProperty = env.getStaticMethod(classSystem, "getProperty",
        "(Ljava/lang/String;)Ljava/lang/String;");
    methodSystemGC = env.getStaticMethod(classSystem, "gc", "()V");
    check_java_version();

    // check for bootstrap initialization
    bool bootstrap = false;
    {
        jvalue jarg;
        LocalReference<jstring> jprop = env.newString(INIT_PROP_NAME);
        jarg.l = jprop;
        LocalReference<jstring> val = env.callStaticObjectMethod(classSystem, methodSystemGetProperty,
            &jarg).as<jstring>();
        if (val) {
            Env::GetStringUtfChars strval(env, val);
            if (!strcmp(strval.c_str(), "true")) {
                bootstrap = true;
                // Set the static bootstrap flag early so findDefineClass() can use it
                // During bootstrap, FindClass() for our classes will fail because the system
                // classloader (QoreURLClassLoader) is still being initialized
                Globals::bootstrap = true;
                printd(5, "Globals::init() %s = %s\n", INIT_PROP_NAME, strval.c_str());
            }
        }

        printd(5, "Globals::init() %sbootstrap init\n", bootstrap ? "" : "non-");
    }

    // get exception info second
    classThrowable = env.findClass("java/lang/Throwable").makeGlobal();
    // the classes of the Java exceptions that native methods raise, before any native method is registered
    cacheErrorClass(env, classError, "java/lang/Error");
    cacheErrorClass(env, classRuntimeException, "java/lang/RuntimeException");
    cacheErrorClass(env, classOutOfMemoryError, "java/lang/OutOfMemoryError");
    cacheErrorClass(env, classClassNotFoundException, "java/lang/ClassNotFoundException");
    methodThrowableGetMessage = env.getMethod(classThrowable, "getMessage", "()Ljava/lang/String;");
    methodThrowableGetStackTrace = env.getMethod(classThrowable, "getStackTrace", "()[Ljava/lang/StackTraceElement;");
    methodThrowableGetCause = env.getMethod(classThrowable, "getCause", "()Ljava/lang/Throwable;");

    classStackTraceElement = env.findClass("java/lang/StackTraceElement").makeGlobal();
    methodStackTraceElementGetClassName = env.getMethod(classStackTraceElement, "getClassName",
        "()Ljava/lang/String;");
    methodStackTraceElementGetFileName = env.getMethod(classStackTraceElement, "getFileName", "()Ljava/lang/String;");
    methodStackTraceElementGetLineNumber = env.getMethod(classStackTraceElement, "getLineNumber", "()I");
    methodStackTraceElementGetMethodName = env.getMethod(classStackTraceElement, "getMethodName",
        "()Ljava/lang/String;");
    methodStackTraceElementIsNativeMethod = env.getMethod(classStackTraceElement, "isNativeMethod", "()Z");

    classQoreExceptionWrapper = findDefineClass(env, "org.qore.jni.QoreExceptionWrapper", nullptr,
        java_org_qore_jni_QoreExceptionWrapper_class, java_org_qore_jni_QoreExceptionWrapper_class_len).makeGlobal();
    env.registerNatives(classQoreExceptionWrapper, qoreExceptionWrapperNativeMethods,
        sizeof(qoreExceptionWrapperNativeMethods) / sizeof(JNINativeMethod));
    // QoreExceptionWrapper no longer has a CleanupState inner class — phantom-driven
    // release runs in the NativeCleanup C++ thread; see Jvm.cpp.
    ctorQoreExceptionWrapper = env.getMethod(classQoreExceptionWrapper, "<init>", "(J)V");
    methodQoreExceptionWrapperGet = env.getMethod(classQoreExceptionWrapper, "get", "()J");

    classQoreException = findDefineClass(env, "org.qore.jni.QoreException", nullptr,
        java_org_qore_jni_QoreException_class, java_org_qore_jni_QoreException_class_len).makeGlobal();
    methodQoreExceptionGetErr = env.getMethod(classQoreException, "getErr", "()Ljava/lang/String;");
    methodQoreExceptionGetDesc = env.getMethod(classQoreException, "getDesc", "()Ljava/lang/String;");
    methodQoreExceptionGetArg = env.getMethod(classQoreException, "getArg", "()Ljava/lang/Object;");

    // needed for exception handling
    classClass = env.findClass("java/lang/Class").makeGlobal();
    methodClassIsArray = env.getMethod(classClass, "isArray", "()Z");
    methodClassIsInterface = env.getMethod(classClass, "isInterface", "()Z");
    methodClassGetComponentType = env.getMethod(classClass, "getComponentType", "()Ljava/lang/Class;");
    methodClassGetClassLoader = env.getMethod(classClass, "getClassLoader", "()Ljava/lang/ClassLoader;");
    methodClassGetName = env.getMethod(classClass, "getName", "()Ljava/lang/String;");
    methodClassGetDeclaredFields = env.getMethod(classClass, "getDeclaredFields", "()[Ljava/lang/reflect/Field;");
    methodClassGetSuperClass = env.getMethod(classClass, "getSuperclass", "()Ljava/lang/Class;");
    methodClassGetInterfaces = env.getMethod(classClass, "getInterfaces", "()[Ljava/lang/Class;");
    methodClassGetDeclaredConstructors = env.getMethod(classClass, "getDeclaredConstructors",
        "()[Ljava/lang/reflect/Constructor;");
    methodClassGetDeclaredConstructor = env.getMethod(classClass, "getDeclaredConstructor",
        "([Ljava/lang/Class;)Ljava/lang/reflect/Constructor;");
    methodClassGetModifiers = env.getMethod(classClass, "getModifiers", "()I");
    methodClassIsPrimitive = env.getMethod(classClass, "isPrimitive", "()Z");
    methodClassGetDeclaredMethods = env.getMethod(classClass, "getDeclaredMethods", "()[Ljava/lang/reflect/Method;");
    methodClassGetMethods = env.getMethod(classClass, "getMethods", "()[Ljava/lang/reflect/Method;");
    methodClassGetCanonicalName = env.getMethod(classClass, "getCanonicalName", "()Ljava/lang/String;");
    methodClassGetDeclaredField = env.getMethod(classClass, "getDeclaredField",
        "(Ljava/lang/String;)Ljava/lang/reflect/Field;");
    methodClassIsAssignableFrom = env.getMethod(classClass, "isAssignableFrom", "(Ljava/lang/Class;)Z");
    methodClassGetMethod = env.getMethod(classClass, "getMethod",
        "(Ljava/lang/String;[Ljava/lang/Class;)Ljava/lang/reflect/Method;");

    classClassLoader = env.findClass("java/lang/ClassLoader").makeGlobal();
    methodClassLoaderLoadClass = env.getMethod(classClassLoader, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
    methodClassLoaderGetUnnamedModule = env.getMethod(classClassLoader, "getUnnamedModule", "()Ljava/lang/Module;");

    // the access of the members with package access (qore#8285): see BaseMethod::initPackageAccess()
    classModule = env.findClass("java/lang/Module").makeGlobal();
    methodClassGetModule = env.getMethod(classClass, "getModule", "()Ljava/lang/Module;");
    methodClassGetPackageName = env.getMethod(classClass, "getPackageName", "()Ljava/lang/String;");
    methodModuleIsOpen = env.getMethod(classModule, "isOpen", "(Ljava/lang/String;Ljava/lang/Module;)Z");
    {
        // a class loader that loads nothing (no URLs and no parent), which no code is given: its unnamed module is
        // the module that no package is opened to by name
        LocalReference<jclass> url_cls = env.findClass("java/net/URL");
        LocalReference<jobjectArray> urls = env.newObjectArray(0, url_cls);
        LocalReference<jclass> ucl_cls = env.findClass("java/net/URLClassLoader");
        jmethodID ucl_ctor = env.getMethod(ucl_cls, "<init>", "([Ljava/net/URL;Ljava/lang/ClassLoader;)V");
        std::vector<jvalue> jargs(2);
        jargs[0].l = urls;
        jargs[1].l = nullptr;
        LocalReference<jobject> loader = env.newObject(ucl_cls, ucl_ctor, &jargs[0]);
        allUnnamedModule = env.callObjectMethod(loader, methodClassLoaderGetUnnamedModule, nullptr).makeGlobal();
    }
    platformClassLoader = env.callStaticObjectMethod(classClassLoader, env.getStaticMethod(classClassLoader,
        "getPlatformClassLoader", "()Ljava/lang/ClassLoader;"), nullptr).makeGlobal();

    classQoreObjectBase = findDefineClass(env, "org.qore.jni.QoreObjectBase", nullptr,
        java_org_qore_jni_QoreObjectBase_class, java_org_qore_jni_QoreObjectBase_class_len).makeGlobal();
    env.registerNatives(classQoreObjectBase, qoreObjectBaseNativeMethods,
        sizeof(qoreObjectBaseNativeMethods) / sizeof(JNINativeMethod));
    // QoreObjectBase no longer has a CleanupState inner class — phantom-driven release
    // runs in the NativeCleanup C++ thread; see Jvm.cpp.
    //printd(5, "QoreObjectBase: %p\n", (jclass)classQoreObjectBase);

    classQoreObject = findDefineClass(env, "org.qore.jni.QoreObject", nullptr, java_org_qore_jni_QoreObject_class,
        java_org_qore_jni_QoreObject_class_len).makeGlobal();
    env.registerNatives(classQoreObject, qoreObjectNativeMethods,
        sizeof(qoreObjectNativeMethods) / sizeof(JNINativeMethod));
    ctorQoreObject = env.getMethod(classQoreObject, "<init>", "(J)V");

    classQoreJavaClassBase = findDefineClass(env, "org.qore.jni.QoreJavaClassBase", nullptr,
        java_org_qore_jni_QoreJavaClassBase_class, java_org_qore_jni_QoreJavaClassBase_class_len).makeGlobal();
    methodQoreObjectBaseGet = env.getMethod(classQoreObjectBase, "get", "()J");
    methodQoreObjectBaseEnterHandle = env.getMethod(classQoreObjectBase, "qoreJniEnterHandle", "()J");
    methodQoreObjectBaseExitHandle = env.getMethod(classQoreObjectBase, "qoreJniExitHandle", "()V");

    classQoreClosureMarker = findDefineClass(env, "org.qore.jni.QoreClosureMarker", nullptr,
        java_org_qore_jni_QoreClosureMarker_class, java_org_qore_jni_QoreClosureMarker_class_len).makeGlobal();
    classQoreClosureMarkerImpl = findDefineClass(env, "org.qore.jni.QoreClosureMarkerImpl", nullptr,
        java_org_qore_jni_QoreClosureMarkerImpl_class,
        java_org_qore_jni_QoreClosureMarkerImpl_class_len).makeGlobal();

    classQoreClosure = findDefineClass(env, "org.qore.jni.QoreClosure", nullptr, java_org_qore_jni_QoreClosure_class,
        java_org_qore_jni_QoreClosure_class_len).makeGlobal();
    env.registerNatives(classQoreClosure, qoreClosureNativeMethods,
        sizeof(qoreClosureNativeMethods) / sizeof(JNINativeMethod));
    // QoreClosure no longer has a CleanupState inner class — phantom-driven release
    // runs in the NativeCleanup C++ thread; see Jvm.cpp.
    ctorQoreClosure = env.getMethod(classQoreClosure, "<init>", "(J)V");
    methodQoreClosureGet = env.getMethod(classQoreClosure, "get", "()J");
    methodQoreClosureEnterHandle = env.getMethod(classQoreClosure, "qoreJniEnterHandle", "()J");
    methodQoreClosureExitHandle = env.getMethod(classQoreClosure, "qoreJniExitHandle", "()V");

    classQoreObjectWrapper = findDefineClass(env, "org.qore.jni.QoreObjectWrapper", nullptr,
        java_org_qore_jni_QoreObjectWrapper_class, java_org_qore_jni_QoreObjectWrapper_class_len).makeGlobal();

    classQoreJavaObjectPtr = findDefineClass(env, "org.qore.jni.QoreJavaObjectPtr", nullptr,
        java_org_qore_jni_QoreJavaObjectPtr_class, java_org_qore_jni_QoreJavaObjectPtr_class_len).makeGlobal();
    ctorQoreJavaObjectPtr = env.getMethod(classQoreJavaObjectPtr, "<init>", "(J)V");

    classPrimitiveVoid = getPrimitiveClass(env, "java/lang/Void");
    classPrimitiveBoolean = getPrimitiveClass(env, "java/lang/Boolean");
    classPrimitiveByte = getPrimitiveClass(env, "java/lang/Byte");
    classPrimitiveChar = getPrimitiveClass(env, "java/lang/Character");
    classPrimitiveShort = getPrimitiveClass(env, "java/lang/Short");
    classPrimitiveInt = getPrimitiveClass(env, "java/lang/Integer");
    classPrimitiveLong = getPrimitiveClass(env, "java/lang/Long");
    classPrimitiveFloat = getPrimitiveClass(env, "java/lang/Float");
    classPrimitiveDouble = getPrimitiveClass(env, "java/lang/Double");

    arrayClassByte = env.findClass("[B").makeGlobal();
    arrayClassObject = env.findClass("[Ljava/lang/Object;").makeGlobal();

    classObject = env.findClass("java/lang/Object").makeGlobal();
    methodObjectClone = env.getMethod(classObject, "clone", "()Ljava/lang/Object;");
    methodObjectGetClass = env.getMethod(classObject, "getClass", "()Ljava/lang/Class;");
    methodObjectEquals = env.getMethod(classObject, "equals", "(Ljava/lang/Object;)Z");
    methodObjectHashCode = env.getMethod(classObject, "hashCode", "()I");
    methodObjectToString = env.getMethod(classObject, "toString", "()Ljava/lang/String;");

    classString = env.findClass("java/lang/String").makeGlobal();

    classField = env.findClass("java/lang/reflect/Field").makeGlobal();
    methodFieldGetType = env.getMethod(classField, "getType", "()Ljava/lang/Class;");
    methodFieldGetDeclaringClass = env.getMethod(classField, "getDeclaringClass", "()Ljava/lang/Class;");
    methodFieldGetModifiers = env.getMethod(classField, "getModifiers", "()I");
    methodFieldGetName = env.getMethod(classField, "getName", "()Ljava/lang/String;");
    methodFieldGet = env.getMethod(classField, "get", "(Ljava/lang/Object;)Ljava/lang/Object;");
    methodFieldGetLong = env.getMethod(classField, "getLong", "(Ljava/lang/Object;)J");
    methodFieldSetAccessible = env.getMethod(classField, "setAccessible", "(Z)V");

    classMethod = env.findClass("java/lang/reflect/Method").makeGlobal();
    methodMethodGetReturnType = env.getMethod(classMethod, "getReturnType", "()Ljava/lang/Class;");
    methodMethodGetParameterTypes = env.getMethod(classMethod, "getParameterTypes", "()[Ljava/lang/Class;");
    methodMethodGetDeclaringClass = env.getMethod(classMethod, "getDeclaringClass", "()Ljava/lang/Class;");
    methodMethodGetModifiers = env.getMethod(classMethod, "getModifiers", "()I");
    methodMethodIsVarArgs = env.getMethod(classMethod, "isVarArgs", "()Z");
    methodMethodGetName = env.getMethod(classMethod, "getName", "()Ljava/lang/String;");
    methodMethodToGenericString = env.getMethod(classMethod, "toGenericString", "()Ljava/lang/String;");

    classConstructor = env.findClass("java/lang/reflect/Constructor").makeGlobal();
    methodConstructorGetParameterTypes = env.getMethod(classConstructor, "getParameterTypes", "()[Ljava/lang/Class;");
    methodConstructorToString = env.getMethod(classConstructor, "toString", "()Ljava/lang/String;");
    methodConstructorGetModifiers = env.getMethod(classConstructor, "getModifiers", "()I");
    methodConstructorIsVarArgs = env.getMethod(classConstructor, "isVarArgs", "()Z");
    methodConstructorNewInstance = env.getMethod(classConstructor, "newInstance",
        "([Ljava/lang/Object;)Ljava/lang/Object;");

    classQoreInvocationHandler = findDefineClass(env, "org.qore.jni.QoreInvocationHandler", nullptr,
        java_org_qore_jni_QoreInvocationHandler_class, java_org_qore_jni_QoreInvocationHandler_class_len).makeGlobal();
    env.registerNatives(classQoreInvocationHandler, invocationHandlerNativeMethods, 2);
    // QoreInvocationHandler has no inner class: its calls hold its handle with NativeCleanup.Ref (qore#6864), and
    // phantom-driven release runs in the NativeCleanup C++ thread (see Jvm.cpp)
    ctorQoreInvocationHandler = env.getMethod(classQoreInvocationHandler, "<init>", "(J)V");
    methodQoreInvocationHandlerDestroy = env.getMethod(classQoreInvocationHandler, "destroy", "()V");

    classQoreJavaApi = findDefineClass(env, "org.qore.jni.QoreJavaApi", nullptr, java_org_qore_jni_QoreJavaApi_class,
        java_org_qore_jni_QoreJavaApi_class_len).makeGlobal();
    env.registerNatives(classQoreJavaApi, qoreJavaApiNativeMethods,
        sizeof(qoreJavaApiNativeMethods) / sizeof(JNINativeMethod));
    methodQoreJavaApiGetStackTrace = env.getStaticMethod(classQoreJavaApi, "getStackTrace",
        "()[Ljava/lang/StackTraceElement;");
    methodQoreJavaApiGetDirectExecutor = env.getStaticMethod(classQoreJavaApi, "getDirectExecutor",
        "()Ljava/util/concurrent/Executor;");
    methodQoreJavaApiGetStackProgramPtrs = env.getStaticMethod(classQoreJavaApi, "getStackProgramPtrs", "()[J");
    methodQoreJavaApiSetOrigin = env.getStaticMethod(classQoreJavaApi, "setOrigin", "(Ljava/lang/Object;J)V");
    methodQoreJavaApiGetOrigin = env.getStaticMethod(classQoreJavaApi, "getOrigin", "(Ljava/lang/Object;)J");

    // the sandbox policy of Qore code for the I/O of Java code
    classQoreSandbox = findDefineClass(env, "org.qore.jni.QoreSandbox", nullptr, java_org_qore_jni_QoreSandbox_class,
        java_org_qore_jni_QoreSandbox_class_len).makeGlobal();
    findDefineClass(env, "org.qore.jni.QoreSandbox$Policy", nullptr, java_org_qore_jni_QoreSandbox_Policy_class,
        java_org_qore_jni_QoreSandbox_Policy_class_len);
    // the policies bound to classpath entries, and the check of each lookup below them
    findDefineClass(env, "org.qore.jni.QoreSandbox$ClasspathPolicy", nullptr,
        java_org_qore_jni_QoreSandbox_ClasspathPolicy_class, java_org_qore_jni_QoreSandbox_ClasspathPolicy_class_len);
    findDefineClass(env, "org.qore.jni.QoreClasspathGuard", nullptr, java_org_qore_jni_QoreClasspathGuard_class,
        java_org_qore_jni_QoreClasspathGuard_class_len);
    jni_register_qore_sandbox_natives(env, classQoreSandbox);
    methodQoreSandboxResolveClasspath = env.getStaticMethod(classQoreSandbox, "resolveClasspath",
        "(Ljava/lang/String;IZZ)Lorg/qore/jni/QoreURLClassLoader$ResolvedClasspath;");
    methodQoreSandboxExpandClasspath = env.getStaticMethod(classQoreSandbox, "expandClasspath",
        "(Lorg/qore/jni/QoreURLClassLoader$ResolvedClasspath;I)V");

    classJavaCollectionTypes = findDefineClass(env, "org.qore.jni.JavaCollectionTypes", nullptr,
        java_org_qore_jni_JavaCollectionTypes_class, java_org_qore_jni_JavaCollectionTypes_class_len).makeGlobal();
    methodJavaCollectionTypesIsStringKeyMap = env.getStaticMethod(classJavaCollectionTypes, "isStringKeyMap",
        "(Ljava/lang/Object;)Z");
    methodJavaCollectionTypesMayBeListOrMap = env.getStaticMethod(classJavaCollectionTypes, "mayBeListOrMap",
        "(Ljava/lang/Class;)Z");
    methodJavaCollectionTypesGetDepth = env.getStaticMethod(classJavaCollectionTypes, "getDepth",
        "(Ljava/lang/reflect/Executable;)I");
    methodJavaCollectionTypesGetAbstractImplementingDefaults = env.getStaticMethod(classJavaCollectionTypes,
        "getAbstractImplementingDefaults", "(Ljava/lang/Class;)[Ljava/lang/reflect/Method;");
    methodJavaCollectionTypesGetMinOverloadArities = env.getStaticMethod(classJavaCollectionTypes,
        "getMinOverloadArities", "(Ljava/lang/Class;[Ljava/lang/String;)[I");

    classProxy = env.findClass("java/lang/reflect/Proxy").makeGlobal();
    methodProxyNewProxyInstance = env.getStaticMethod(classProxy, "newProxyInstance",
        "(Ljava/lang/ClassLoader;[Ljava/lang/Class;Ljava/lang/reflect/InvocationHandler;)Ljava/lang/Object;");

    classThread = env.findClass("java/lang/Thread").makeGlobal();
    methodThreadCurrentThread = env.getStaticMethod(classThread, "currentThread", "()Ljava/lang/Thread;");
    methodThreadGetContextClassLoader = env.getMethod(classThread, "getContextClassLoader",
        "()Ljava/lang/ClassLoader;");

    classHashMap = env.findClass("java/util/HashMap").makeGlobal();

    classHash = findDefineClass(env, "org.qore.jni.Hash", nullptr, java_org_qore_jni_Hash_class,
        java_org_qore_jni_Hash_class_len).makeGlobal();
    ctorHash = env.getMethod(classHash, "<init>", "()V");
    methodHashPut = env.getMethod(classHash, "put", "(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;");

    findDefineClass(env, "org.qore.jni.Hash$1", nullptr, java_org_qore_jni_Hash_1_class,
        java_org_qore_jni_Hash_1_class_len).makeGlobal();
    findDefineClass(env, "org.qore.jni.Hash$2", nullptr, java_org_qore_jni_Hash_2_class,
        java_org_qore_jni_Hash_2_class_len).makeGlobal();
    findDefineClass(env, "org.qore.jni.Hash$3", nullptr, java_org_qore_jni_Hash_3_class,
        java_org_qore_jni_Hash_3_class_len).makeGlobal();
    findDefineClass(env, "org.qore.jni.Hash$4", nullptr, java_org_qore_jni_Hash_4_class,
        java_org_qore_jni_Hash_4_class_len).makeGlobal();
    findDefineClass(env, "org.qore.jni.Hash$5", nullptr, java_org_qore_jni_Hash_5_class,
        java_org_qore_jni_Hash_5_class_len).makeGlobal();
    findDefineClass(env, "org.qore.jni.Hash$6", nullptr, java_org_qore_jni_Hash_6_class,
        java_org_qore_jni_Hash_6_class_len).makeGlobal();
    findDefineClass(env, "org.qore.jni.Hash$7", nullptr, java_org_qore_jni_Hash_7_class,
        java_org_qore_jni_Hash_7_class_len).makeGlobal();
    findDefineClass(env, "org.qore.jni.Hash$8", nullptr, java_org_qore_jni_Hash_8_class,
        java_org_qore_jni_Hash_8_class_len).makeGlobal();
    findDefineClass(env, "org.qore.jni.Hash$9", nullptr, java_org_qore_jni_Hash_9_class,
        java_org_qore_jni_Hash_9_class_len).makeGlobal();
    findDefineClass(env, "org.qore.jni.Hash$10", nullptr, java_org_qore_jni_Hash_10_class,
        java_org_qore_jni_Hash_10_class_len).makeGlobal();

    classMap = env.findClass("java/util/Map").makeGlobal();
    methodMapEntrySet = env.getMethod(classMap, "entrySet", "()Ljava/util/Set;");

    classList = env.findClass("java/util/List").makeGlobal();
    methodListSize = env.getMethod(classList, "size", "()I");
    methodListGet = env.getMethod(classList, "get", "(I)Ljava/lang/Object;");

    classArrayList = env.findClass("java/util/ArrayList").makeGlobal();
    ctorArrayList = env.getMethod(classArrayList, "<init>", "()V");
    methodArrayListAdd = env.getMethod(classArrayList, "add", "(Ljava/lang/Object;)Z");
    methodArrayListGet = env.getMethod(classArrayList, "get", "(I)Ljava/lang/Object;");
    methodArrayListRemove = env.getMethod(classArrayList, "remove", "(I)Ljava/lang/Object;");
    methodArrayListSize = env.getMethod(classArrayList, "size", "()I");
    methodArrayListToArray = env.getMethod(classArrayList, "toArray", "()[Ljava/lang/Object;");

    classSet = env.findClass("java/util/Set").makeGlobal();
    methodSetIterator = env.getMethod(classSet, "iterator", "()Ljava/util/Iterator;");

    classEntry = env.findClass("java/util/Map$Entry").makeGlobal();
    methodEntryGetKey = env.getMethod(classEntry, "getKey", "()Ljava/lang/Object;");
    methodEntryGetValue = env.getMethod(classEntry, "getValue", "()Ljava/lang/Object;");

    classIterator = env.findClass("java/util/Iterator").makeGlobal();
    methodIteratorHasNext = env.getMethod(classIterator, "hasNext", "()Z");
    methodIteratorNext = env.getMethod(classIterator, "next", "()Ljava/lang/Object;");

    classZonedDateTime = env.findClass("java/time/ZonedDateTime").makeGlobal();
    methodZonedDateTimeParse = env.getStaticMethod(classZonedDateTime, "parse",
        "(Ljava/lang/CharSequence;)Ljava/time/ZonedDateTime;");
    methodZonedDateTimeToString = env.getMethod(classZonedDateTime, "toString", "()Ljava/lang/String;");
    methodZonedDateTimeFormat = env.getMethod(classZonedDateTime, "format",
        "(Ljava/time/format/DateTimeFormatter;)Ljava/lang/String;");
    {
        LocalReference<jclass> formatter_class = env.findClass("java/time/format/DateTimeFormatter");
        jfieldID iso_field = env.getStaticField(formatter_class, "ISO_OFFSET_DATE_TIME",
            "Ljava/time/format/DateTimeFormatter;");
        isoOffsetDateTimeFormatter = env.getStaticObjectField(formatter_class, iso_field).makeGlobal();
    }

    // issue #4892: LocalDateTime support for Kotlin/Java date conversion
    classLocalDateTime = env.findClass("java/time/LocalDateTime").makeGlobal();
    methodLocalDateTimeToString = env.getMethod(classLocalDateTime, "toString", "()Ljava/lang/String;");

    // issue #4892: Instant support for Kotlin/Java date conversion
    classInstant = env.findClass("java/time/Instant").makeGlobal();
    methodInstantToString = env.getMethod(classInstant, "toString", "()Ljava/lang/String;");

    // a Qore date passed for a parameter of one of the java.time classes is converted from a ZonedDateTime
    methodZonedDateTimeToOffsetDateTime = env.getMethod(classZonedDateTime, "toOffsetDateTime",
        "()Ljava/time/OffsetDateTime;");
    methodZonedDateTimeToLocalDateTime = env.getMethod(classZonedDateTime, "toLocalDateTime",
        "()Ljava/time/LocalDateTime;");
    methodZonedDateTimeToLocalDate = env.getMethod(classZonedDateTime, "toLocalDate", "()Ljava/time/LocalDate;");
    methodZonedDateTimeToLocalTime = env.getMethod(classZonedDateTime, "toLocalTime", "()Ljava/time/LocalTime;");
    methodZonedDateTimeToInstant = env.getMethod(classZonedDateTime, "toInstant", "()Ljava/time/Instant;");

    classOffsetDateTime = env.findClass("java/time/OffsetDateTime").makeGlobal();
    methodOffsetDateTimeFormat = env.getMethod(classOffsetDateTime, "format",
        "(Ljava/time/format/DateTimeFormatter;)Ljava/lang/String;");
    methodOffsetDateTimeToOffsetTime = env.getMethod(classOffsetDateTime, "toOffsetTime",
        "()Ljava/time/OffsetTime;");

    classOffsetTime = env.findClass("java/time/OffsetTime").makeGlobal();
    methodOffsetTimeFormat = env.getMethod(classOffsetTime, "format",
        "(Ljava/time/format/DateTimeFormatter;)Ljava/lang/String;");

    classLocalDate = env.findClass("java/time/LocalDate").makeGlobal();
    methodLocalDateToString = env.getMethod(classLocalDate, "toString", "()Ljava/lang/String;");

    classLocalTime = env.findClass("java/time/LocalTime").makeGlobal();
    methodLocalTimeFormat = env.getMethod(classLocalTime, "format",
        "(Ljava/time/format/DateTimeFormatter;)Ljava/lang/String;");
    {
        LocalReference<jclass> formatter_class = env.findClass("java/time/format/DateTimeFormatter");
        // both always write the seconds
        jfieldID iso_field = env.getStaticField(formatter_class, "ISO_OFFSET_TIME",
            "Ljava/time/format/DateTimeFormatter;");
        isoOffsetTimeFormatter = env.getStaticObjectField(formatter_class, iso_field).makeGlobal();
        iso_field = env.getStaticField(formatter_class, "ISO_LOCAL_TIME", "Ljava/time/format/DateTimeFormatter;");
        isoLocalTimeFormatter = env.getStaticObjectField(formatter_class, iso_field).makeGlobal();
    }

    classQoreRelativeTime = findDefineClass(env, "org.qore.jni.QoreRelativeTime", nullptr,
        java_org_qore_jni_QoreRelativeTime_class, java_org_qore_jni_QoreRelativeTime_class_len).makeGlobal();
    ctorQoreRelativeTime = env.getMethod(classQoreRelativeTime, "<init>", "(IIIIIII)V");
    fieldQoreRelativeTimeYear = env.getField(classQoreRelativeTime, "year", "I");
    fieldQoreRelativeTimeMonth = env.getField(classQoreRelativeTime, "month", "I");
    fieldQoreRelativeTimeDay = env.getField(classQoreRelativeTime, "day", "I");
    fieldQoreRelativeTimeHour = env.getField(classQoreRelativeTime, "hour", "I");
    fieldQoreRelativeTimeMinute = env.getField(classQoreRelativeTime, "minute", "I");
    fieldQoreRelativeTimeSecond = env.getField(classQoreRelativeTime, "second", "I");
    fieldQoreRelativeTimeUs = env.getField(classQoreRelativeTime, "us", "I");

    classBigDecimal = env.findClass("java/math/BigDecimal").makeGlobal();
    ctorBigDecimal = env.getMethod(classBigDecimal, "<init>", "(Ljava/lang/String;)V");
    methodBigDecimalToString = env.getMethod(classBigDecimal, "toString", "()Ljava/lang/String;");

    classArrays = env.findClass("java/util/Arrays").makeGlobal();
    methodArraysToString = env.getStaticMethod(classArrays, "toString", "([Ljava/lang/Object;)Ljava/lang/String;");
    methodArraysDeepToString = env.getStaticMethod(classArrays, "deepToString",
        "([Ljava/lang/Object;)Ljava/lang/String;");

    classBoolean = env.findClass("java/lang/Boolean").makeGlobal();
    ctorBoolean = env.getMethod(classBoolean, "<init>", "(Z)V");
    methodBooleanBooleanValue = env.getMethod(classBoolean, "booleanValue", "()Z");

    classInteger = env.findClass("java/lang/Integer").makeGlobal();
    ctorInteger = env.getMethod(classInteger, "<init>", "(I)V");
    methodIntegerIntValue = env.getMethod(classInteger, "intValue", "()I");

    classDouble = env.findClass("java/lang/Double").makeGlobal();
    ctorDouble = env.getMethod(classDouble, "<init>", "(D)V");
    methodDoubleDoubleValue = env.getMethod(classDouble, "doubleValue", "()D");

    classLong = env.findClass("java/lang/Long").makeGlobal();
    ctorLong = env.getMethod(classLong, "<init>", "(J)V");
    methodLongLongValue = env.getMethod(classLong, "longValue", "()J");

    classShort = env.findClass("java/lang/Short").makeGlobal();
    ctorShort = env.getMethod(classShort, "<init>", "(S)V");
    methodShortShortValue = env.getMethod(classShort, "shortValue", "()S");

    classByte = env.findClass("java/lang/Byte").makeGlobal();
    ctorByte = env.getMethod(classByte, "<init>", "(B)V");
    methodByteByteValue = env.getMethod(classByte, "byteValue", "()B");

    classFloat = env.findClass("java/lang/Float").makeGlobal();
    ctorFloat = env.getMethod(classFloat, "<init>", "(F)V");
    methodFloatFloatValue = env.getMethod(classFloat, "floatValue", "()F");

    classCharacter = env.findClass("java/lang/Character").makeGlobal();
    ctorCharacter = env.getMethod(classCharacter, "<init>", "(C)V");
    methodCharacterCharValue = env.getMethod(classCharacter, "charValue", "()C");

    classCharSequence = env.findClass("java/lang/CharSequence").makeGlobal();

    classProperties = env.findClass("java/util/Properties").makeGlobal();
    ctorProperties = env.getMethod(classProperties, "<init>", "()V");
    methodPropertiesSetProperty = env.getMethod(classProperties, "setProperty",
        "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/Object;");

    classDriverManager = env.findClass("java/sql/DriverManager").makeGlobal();
    methodDriverManagerGetConnection = env.getStaticMethod(classDriverManager, "getConnection",
        "(Ljava/lang/String;Ljava/util/Properties;)Ljava/sql/Connection;");

    classConnection = env.findClass("java/sql/Connection").makeGlobal();
    methodConnectionAbort = env.getMethod(classConnection, "abort", "(Ljava/util/concurrent/Executor;)V");
    methodConnectionClose = env.getMethod(classConnection, "close", "()V");
    methodConnectionCommit = env.getMethod(classConnection, "commit", "()V");
    methodConnectionRollback = env.getMethod(classConnection, "rollback", "()V");
    methodConnectionCreateArrayOf = env.getMethod(classConnection, "createArrayOf",
        "(Ljava/lang/String;[Ljava/lang/Object;)Ljava/sql/Array;");
    methodConnectionGetMetaData = env.getMethod(classConnection, "getMetaData", "()Ljava/sql/DatabaseMetaData;");
    methodConnectionCreateStatement = env.getMethod(classConnection, "createStatement", "()Ljava/sql/Statement;");
    methodConnectionPrepareStatement = env.getMethod(classConnection, "prepareStatement",
        "(Ljava/lang/String;)Ljava/sql/PreparedStatement;");
    methodConnectionPrepareStatementArray = env.getMethod(classConnection, "prepareStatement",
        "(Ljava/lang/String;[Ljava/lang/String;)Ljava/sql/PreparedStatement;");
    methodConnectionSetAutoCommit = env.getMethod(classConnection, "setAutoCommit", "(Z)V");
    methodConnectionIsValid = env.getMethod(classConnection, "isValid", "(I)Z");
    methodConnectionIsClosed = env.getMethod(classConnection, "isClosed", "()Z");

    classDatabaseMetaData = env.findClass("java/sql/DatabaseMetaData").makeGlobal();
    methodDatabaseMetaDataGetDatabaseMajorVersion = env.getMethod(classDatabaseMetaData, "getDatabaseMajorVersion",
        "()I");
    methodDatabaseMetaDataGetDatabaseMinorVersion = env.getMethod(classDatabaseMetaData, "getDatabaseMinorVersion",
        "()I");
    methodDatabaseMetaDataGetDatabaseProductName = env.getMethod(classDatabaseMetaData, "getDatabaseProductName",
        "()Ljava/lang/String;");
    methodDatabaseMetaDataGetDatabaseProductVersion = env.getMethod(classDatabaseMetaData,
        "getDatabaseProductVersion", "()Ljava/lang/String;");
    methodDatabaseMetaDataGetDriverMajorVersion = env.getMethod(classDatabaseMetaData, "getDriverMajorVersion",
        "()I");
    methodDatabaseMetaDataGetDriverMinorVersion = env.getMethod(classDatabaseMetaData, "getDriverMinorVersion",
        "()I");
    methodDatabaseMetaDataGetDriverName = env.getMethod(classDatabaseMetaData, "getDriverName",
        "()Ljava/lang/String;");
    methodDatabaseMetaDataGetDriverVersion = env.getMethod(classDatabaseMetaData, "getDriverVersion",
        "()Ljava/lang/String;");

    classStatement = env.findClass("java/sql/Statement").makeGlobal();
    methodStatementClose = env.getMethod(classStatement, "close", "()V");
    methodStatementExecute = env.getMethod(classStatement, "execute", "(Ljava/lang/String;)Z");
    methodStatementGetResultSet = env.getMethod(classStatement, "getResultSet", "()Ljava/sql/ResultSet;");
    methodStatementGetMoreResults = env.getMethod(classStatement, "getMoreResults", "()Z");
    methodStatementGetUpdateCount = env.getMethod(classStatement, "getUpdateCount", "()I");

    classPreparedStatement = env.findClass("java/sql/PreparedStatement").makeGlobal();
    methodPreparedStatementAddBatch = env.getMethod(classPreparedStatement, "addBatch", "()V");
    methodPreparedStatementClearBatch = env.getMethod(classPreparedStatement, "clearBatch", "()V");
    methodPreparedStatementGetMetaData = env.getMethod(classPreparedStatement, "getMetaData",
        "()Ljava/sql/ResultSetMetaData;");
    methodPreparedStatementExecute = env.getMethod(classPreparedStatement, "execute", "()Z");
    methodPreparedStatementExecuteBatch = env.getMethod(classPreparedStatement, "executeBatch", "()[I");
    methodPreparedStatementSetArray = env.getMethod(classPreparedStatement, "setArray", "(ILjava/sql/Array;)V");
    methodPreparedStatementSetBigDecimal = env.getMethod(classPreparedStatement, "setBigDecimal",
        "(ILjava/math/BigDecimal;)V");
    methodPreparedStatementSetBoolean = env.getMethod(classPreparedStatement, "setBoolean", "(IZ)V");
    methodPreparedStatementSetBytes = env.getMethod(classPreparedStatement, "setBytes", "(I[B)V");
    methodPreparedStatementSetDouble = env.getMethod(classPreparedStatement, "setDouble", "(ID)V");
    methodPreparedStatementSetInt = env.getMethod(classPreparedStatement, "setInt", "(II)V");
    methodPreparedStatementSetLong = env.getMethod(classPreparedStatement, "setLong", "(IJ)V");
    methodPreparedStatementSetNull = env.getMethod(classPreparedStatement, "setNull", "(II)V");
    methodPreparedStatementSetString = env.getMethod(classPreparedStatement, "setString", "(ILjava/lang/String;)V");
    methodPreparedStatementSetTimestamp = env.getMethod(classPreparedStatement, "setTimestamp",
        "(ILjava/sql/Timestamp;)V");

    classTimestamp = env.findClass("java/sql/Timestamp").makeGlobal();
    ctorTimestamp = env.getMethod(classTimestamp, "<init>", "(J)V");
    methodTimestampSetNanos = env.getMethod(classTimestamp, "setNanos", "(I)V");
    methodTimestampToString = env.getMethod(classTimestamp, "toString", "()Ljava/lang/String;");
    methodTimestampFrom = env.getStaticMethod(classTimestamp, "from", "(Ljava/time/Instant;)Ljava/sql/Timestamp;");

    classDate = env.findClass("java/sql/Date").makeGlobal();
    methodDateToString = env.getMethod(classDate, "toString", "()Ljava/lang/String;");
    methodDateValueOf = env.getStaticMethod(classDate, "valueOf", "(Ljava/time/LocalDate;)Ljava/sql/Date;");

    classTime = env.findClass("java/sql/Time").makeGlobal();
    methodTimeToString = env.getMethod(classTime, "toString", "()Ljava/lang/String;");
    methodTimeValueOf = env.getStaticMethod(classTime, "valueOf", "(Ljava/time/LocalTime;)Ljava/sql/Time;");

    classResultSet = env.findClass("java/sql/ResultSet").makeGlobal();
    methodResultSetClose = env.getMethod(classResultSet, "close", "()V");
    methodResultSetNext = env.getMethod(classResultSet, "next", "()Z");
    methodResultSetWasNull = env.getMethod(classResultSet, "wasNull", "()Z");
    methodResultSetGetMetaData = env.getMethod(classResultSet, "getMetaData", "()Ljava/sql/ResultSetMetaData;");
    methodResultSetGetArray = env.getMethod(classResultSet, "getArray", "(I)Ljava/sql/Array;");
    methodResultSetGetBigDecimal = env.getMethod(classResultSet, "getBigDecimal", "(I)Ljava/math/BigDecimal;");
    methodResultSetGetBoolean = env.getMethod(classResultSet, "getBoolean", "(I)Z");
    methodResultSetGetByte = env.getMethod(classResultSet, "getByte", "(I)B");
    methodResultSetGetDouble = env.getMethod(classResultSet, "getDouble", "(I)D");
    methodResultSetGetFloat = env.getMethod(classResultSet, "getFloat", "(I)F");
    methodResultSetGetInt = env.getMethod(classResultSet, "getInt", "(I)I");
    methodResultSetGetLong = env.getMethod(classResultSet, "getLong", "(I)J");
    methodResultSetGetObject = env.getMethod(classResultSet, "getObject", "(I)Ljava/lang/Object;");
    methodResultSetGetShort = env.getMethod(classResultSet, "getShort", "(I)S");
    methodResultSetGetString = env.getMethod(classResultSet, "getString", "(I)Ljava/lang/String;");
    methodResultSetGetTimestamp = env.getMethod(classResultSet, "getTimestamp", "(I)Ljava/sql/Timestamp;");
    methodResultSetGetObjectAs = env.getMethod(classResultSet, "getObject",
        "(ILjava/lang/Class;)Ljava/lang/Object;");

    classResultSetMetaData = env.findClass("java/sql/ResultSetMetaData").makeGlobal();
    methodResultSetMetaDataGetColumnClassName = env.getMethod(classResultSetMetaData, "getColumnClassName",
        "(I)Ljava/lang/String;");
    methodResultSetMetaDataGetColumnCount = env.getMethod(classResultSetMetaData, "getColumnCount", "()I");
    methodResultSetMetaDataGetColumnLabel = env.getMethod(classResultSetMetaData, "getColumnLabel",
        "(I)Ljava/lang/String;");
    methodResultSetMetaDataGetColumnType = env.getMethod(classResultSetMetaData, "getColumnType",
        "(I)I");
    methodResultSetMetaDataGetColumnTypeName = env.getMethod(classResultSetMetaData, "getColumnTypeName",
        "(I)Ljava/lang/String;");
    methodResultSetMetaDataGetPrecision = env.getMethod(classResultSetMetaData, "getPrecision", "(I)I");
    methodResultSetMetaDataGetScale = env.getMethod(classResultSetMetaData, "getScale", "(I)I");
    methodResultSetMetaDataIsNullable = env.getMethod(classResultSetMetaData, "isNullable", "(I)I");

    classArray = env.findClass("java/sql/Array").makeGlobal();
    methodArrayGetArray = env.getMethod(classArray, "getArray", "()Ljava/lang/Object;");

    classSQLException = env.findClass("java/sql/SQLException").makeGlobal();

    classServiceLoader = env.findClass("java/util/ServiceLoader").makeGlobal();
    methodServiceLoaderIterator = env.getMethod(classServiceLoader, "iterator",
        "()Ljava/util/Iterator;");

    classDriver = env.findClass("java/sql/Driver").makeGlobal();

    {
        LocalReference<jclass> classTypes = env.findClass("java/sql/Types");
        jfieldID field = env.getStaticField(classTypes, "NULL", "I");
        typeNull = env.getStaticIntField(classTypes, field);
        field = env.getStaticField(classTypes, "BIGINT", "I");
        typeBigInt = env.getStaticIntField(classTypes, field);
        field = env.getStaticField(classTypes, "BINARY", "I");
        typeBinary = env.getStaticIntField(classTypes, field);
        field = env.getStaticField(classTypes, "BIT", "I");
        typeBit = env.getStaticIntField(classTypes, field);
        field = env.getStaticField(classTypes, "BOOLEAN", "I");
        typeBoolean = env.getStaticIntField(classTypes, field);
        field = env.getStaticField(classTypes, "CHAR", "I");
        typeChar = env.getStaticIntField(classTypes, field);
        field = env.getStaticField(classTypes, "DATE", "I");
        typeDate = env.getStaticIntField(classTypes, field);
        field = env.getStaticField(classTypes, "DECIMAL", "I");
        typeDecimal = env.getStaticIntField(classTypes, field);
        field = env.getStaticField(classTypes, "DOUBLE", "I");
        typeDouble = env.getStaticIntField(classTypes, field);
        field = env.getStaticField(classTypes, "FLOAT", "I");
        typeFloat = env.getStaticIntField(classTypes, field);
        field = env.getStaticField(classTypes, "INTEGER", "I");
        typeInteger = env.getStaticIntField(classTypes, field);
        field = env.getStaticField(classTypes, "LONGNVARCHAR", "I");
        typeLongNVarchar = env.getStaticIntField(classTypes, field);
        field = env.getStaticField(classTypes, "LONGVARBINARY", "I");
        typeLongVarbinary = env.getStaticIntField(classTypes, field);
        field = env.getStaticField(classTypes, "LONGVARCHAR", "I");
        typeLongVarchar = env.getStaticIntField(classTypes, field);
        field = env.getStaticField(classTypes, "NCHAR", "I");
        typeNChar = env.getStaticIntField(classTypes, field);
        field = env.getStaticField(classTypes, "NUMERIC", "I");
        typeNumeric = env.getStaticIntField(classTypes, field);
        field = env.getStaticField(classTypes, "NVARCHAR", "I");
        typeNVarchar = env.getStaticIntField(classTypes, field);
        field = env.getStaticField(classTypes, "REAL", "I");
        typeReal = env.getStaticIntField(classTypes, field);
        field = env.getStaticField(classTypes, "SMALLINT", "I");
        typeSmallInt = env.getStaticIntField(classTypes, field);
        field = env.getStaticField(classTypes, "TIME", "I");
        typeTime = env.getStaticIntField(classTypes, field);
        field = env.getStaticField(classTypes, "TIME_WITH_TIMEZONE", "I");
        typeTimeWithTimezone = env.getStaticIntField(classTypes, field);
        field = env.getStaticField(classTypes, "TIMESTAMP", "I");
        typeTimestamp = env.getStaticIntField(classTypes, field);
        field = env.getStaticField(classTypes, "TIMESTAMP_WITH_TIMEZONE", "I");
        typeTimestampWithTimezone = env.getStaticIntField(classTypes, field);
        field = env.getStaticField(classTypes, "TINYINT", "I");
        typeTinyInt = env.getStaticIntField(classTypes, field);
        field = env.getStaticField(classTypes, "VARBINARY", "I");
        typeVarbinary = env.getStaticIntField(classTypes, field);
        field = env.getStaticField(classTypes, "VARCHAR", "I");
        typeVarchar = env.getStaticIntField(classTypes, field);
        field = env.getStaticField(classTypes, "ROWID", "I");
        typeRowId = env.getStaticIntField(classTypes, field);
        field = env.getStaticField(classTypes, "BLOB", "I");
        typeBlob = env.getStaticIntField(classTypes, field);
        field = env.getStaticField(classTypes, "CLOB", "I");
        typeClob = env.getStaticIntField(classTypes, field);
        field = env.getStaticField(classTypes, "NCLOB", "I");
        typeNClob = env.getStaticIntField(classTypes, field);
    }

    assert(!classQoreURLClassLoader);
    defineQoreURLClassLoader(env);

    javaQoreClassField = env.newString(JAVA_QORE_CLASS_FIELD).makeGlobal();
    javaQoreClassPgmIdField = env.newString(JAVA_QORE_CLASS_PGM_ID_FIELD).makeGlobal();
    javaQoreClassPathField = env.newString(JAVA_QORE_CLASS_PATH_FIELD).makeGlobal();

    if (bootstrap) {
        classJavaClassBuilder = env.findClass("org/qore/jni/JavaClassBuilder").makeGlobal();

        // check if we are using QoreURLClassLoader as the system class loader
        LocalReference<jstring> jprop = env.newString("java.system.class.loader");
        std::vector<jvalue> jargs(1);
        jargs[0].l = jprop;
        LocalReference<jstring> str = env.callStaticObjectMethod(Globals::classSystem,
            Globals::methodSystemGetProperty, &jargs[0]).as<jstring>();
        if (!str) {
            bootstrap = false;
        } else {
            Env::GetStringUtfChars val(env, str);
            if (val != "org.qore.jni.QoreURLClassLoader") {
                bootstrap = false;
            }
        }
        // the bootstrap class loader will assign itself when it is created
    }

    if (!bootstrap) {
        printd(5, "Globals::init() creating syscl\n");
        jmethodID ctorQoreURLClassLoaderSys = env.getMethod(classQoreURLClassLoader, "<init>", "(J)V");
        jvalue jarg;
        QoreProgram* pgm = Globals::createJavaContextProgram();
        if (!pgm) {
            // no global context Program is created once the module's shutdown has started
            throw BasicException("the jni module is being shut down; it cannot be initialized");
        }
        jarg.j = (jlong)pgm;
        printd(5, "Global syscl pgm: %p\n", pgm);
        syscl = env.newObject(classQoreURLClassLoader, ctorQoreURLClassLoaderSys, &jarg).makeGlobal();

        {
            std::vector<jvalue> jargs(2);
            LocalReference<jbyteArray> jbyte_code =
                env.newByteArray(java_org_qore_jni_JavaClassBuilder_1_class_len).as<jbyteArray>();
            for (jsize i = 0; i < static_cast<jsize>(java_org_qore_jni_JavaClassBuilder_1_class_len); ++i) {
                env.setByteArrayElement(jbyte_code, i, ((const char*)java_org_qore_jni_JavaClassBuilder_1_class)[i]);
            }
            LocalReference<jstring> bname = env.newString("org.qore.jni.JavaClassBuilder$1");
            jargs[0].l = bname;
            jargs[1].l = jbyte_code;
            env.callVoidMethod(syscl, Globals::methodQoreURLClassLoaderAddPendingClass, &jargs[0]);
            env.callObjectMethod(syscl, Globals::methodQoreURLClassLoaderGetResolveClass,
                &jargs[0]).as<jclass>().makeGlobal();
        }
        {
            std::vector<jvalue> jargs(2);
            LocalReference<jbyteArray> jbyte_code =
                env.newByteArray(java_org_qore_jni_JavaClassBuilder_class_len).as<jbyteArray>();
            for (jsize i = 0; i < static_cast<jsize>(java_org_qore_jni_JavaClassBuilder_class_len); ++i) {
                env.setByteArrayElement(jbyte_code, i, ((const char*)java_org_qore_jni_JavaClassBuilder_class)[i]);
            }
            LocalReference<jstring> bname = env.newString("org.qore.jni.JavaClassBuilder");
            jargs[0].l = bname;
            jargs[1].l = jbyte_code;
            env.callVoidMethod(syscl, Globals::methodQoreURLClassLoaderAddPendingClass, &jargs[0]);
        }
        {
            std::vector<jvalue> jargs(1);
            LocalReference<jstring> bname = env.newString("org.qore.jni.JavaClassBuilder");
            jargs[0].l = bname;
            classJavaClassBuilder = env.callObjectMethod(syscl, Globals::methodQoreURLClassLoaderGetResolveClass,
                &jargs[0]).as<jclass>().makeGlobal();

#ifdef DEBUG
            LocalReference<jobject> cl = env.callObjectMethod(classJavaClassBuilder,
                Globals::methodClassGetClassLoader, nullptr);
            assert(env.isSameObject(cl, syscl));
#endif
        }
    }

    classJdbcColumnarBatch = findDefineClass(env, "org.qore.jni.JdbcColumnarBatch", syscl,
        java_org_qore_jni_JdbcColumnarBatch_class, java_org_qore_jni_JdbcColumnarBatch_class_len).makeGlobal();
    methodJdbcColumnarBatchRead = env.getStaticMethod(classJdbcColumnarBatch, "read",
        "(Ljava/sql/ResultSet;[I[I[ZI)Lorg/qore/jni/JdbcColumnarBatch;");
    fieldJdbcColumnarBatchRows = env.getField(classJdbcColumnarBatch, "rows", "I");
    fieldJdbcColumnarBatchData = env.getField(classJdbcColumnarBatch, "data", "[Ljava/lang/Object;");
    fieldJdbcColumnarBatchValidity = env.getField(classJdbcColumnarBatch, "validity", "[[B");
    fieldJdbcColumnarBatchNullCounts = env.getField(classJdbcColumnarBatch, "nullCounts", "[J");

    classBlob = env.findClass("java/sql/Blob").makeGlobal();
    methodBlobLength = env.getMethod(classBlob, "length", "()J");
    methodBlobGetBytes = env.getMethod(classBlob, "getBytes", "(JI)[B");
    methodBlobFree = env.getMethod(classBlob, "free", "()V");
    classClob = env.findClass("java/sql/Clob").makeGlobal();
    methodClobLength = env.getMethod(classClob, "length", "()J");
    methodClobGetSubString = env.getMethod(classClob, "getSubString", "(JI)Ljava/lang/String;");
    methodClobFree = env.getMethod(classClob, "free", "()V");
    classSQLRecoverableException = env.findClass("java/sql/SQLRecoverableException").makeGlobal();
    classSQLNonTransientConnectionException = env.findClass("java/sql/SQLNonTransientConnectionException")
        .makeGlobal();
    classSQLTransientConnectionException = env.findClass("java/sql/SQLTransientConnectionException").makeGlobal();
    classSQLTimeoutException = env.findClass("java/sql/SQLTimeoutException").makeGlobal();
    methodSQLExceptionGetSQLState = env.getMethod(classSQLException, "getSQLState", "()Ljava/lang/String;");
    classUtilDate = env.findClass("java/util/Date").makeGlobal();
    methodUtilDateGetTime = env.getMethod(classUtilDate, "getTime", "()J");
    methodTimestampGetNanos = env.getMethod(classTimestamp, "getNanos", "()I");

    env.registerNatives(classJavaClassBuilder, javaClassBuilderNativeMethods,
        sizeof(javaClassBuilderNativeMethods) / sizeof(JNINativeMethod));

    methodJavaClassBuilderGetClassBuilder = env.getStaticMethod(classJavaClassBuilder, "getClassBuilder",
        "(Ljava/lang/String;Ljava/lang/Class;Lnet/bytebuddy/description/type/TypeDefinition;" \
        "Ljava/util/ArrayList;Ljava/util/ArrayList;ZJJLjava/lang/String;Ljava/lang/ClassLoader;)" \
        "Lnet/bytebuddy/dynamic/DynamicType$Builder;");
    methodJavaClassBuilderGetFunctionConstantClassBuilder = env.getStaticMethod(classJavaClassBuilder,
        "getFunctionConstantClassBuilder",
        "(Ljava/lang/String;)Lnet/bytebuddy/dynamic/DynamicType$Builder;");
    methodJavaClassBuilderAddFunction = env.getStaticMethod(classJavaClassBuilder, "addFunction",
        "(Lnet/bytebuddy/dynamic/DynamicType$Builder;Ljava/lang/String;JJJ" \
        "Lnet/bytebuddy/description/type/TypeDefinition;Ljava/util/List;Z)" \
        "Lnet/bytebuddy/dynamic/DynamicType$Builder;");
    methodJavaClassBuilderAddStaticField = env.getStaticMethod(classJavaClassBuilder, "addStaticField",
        "(Lnet/bytebuddy/dynamic/DynamicType$Builder;Ljava/lang/String;I" \
        "Lnet/bytebuddy/description/type/TypeDescription;JLjava/util/ArrayList;)" \
        "Lnet/bytebuddy/dynamic/DynamicType$Builder;");
    methodJavaClassBuilderCreateStaticInitializer = env.getStaticMethod(classJavaClassBuilder,
        "createStaticInitializer",
        "(Lnet/bytebuddy/dynamic/DynamicType$Builder;Ljava/lang/String;JLjava/util/ArrayList;)" \
        "Lnet/bytebuddy/dynamic/DynamicType$Builder;");
    methodJavaClassBuilderAddConstructor = env.getStaticMethod(classJavaClassBuilder, "addConstructor",
        "(Lnet/bytebuddy/dynamic/DynamicType$Builder;Ljava/lang/Class;" \
            "JJILjava/util/List;Z)Lnet/bytebuddy/dynamic/DynamicType$Builder;");
    methodJavaClassBuilderAddNormalMethod = env.getStaticMethod(classJavaClassBuilder, "addNormalMethod",
        "(Lnet/bytebuddy/dynamic/DynamicType$Builder;Ljava/lang/String;JJI" \
        "Lnet/bytebuddy/description/type/TypeDefinition;Ljava/util/List;ZZ)" \
        "Lnet/bytebuddy/dynamic/DynamicType$Builder;");
    methodJavaClassBuilderGetOverridableMethods = env.getStaticMethod(classJavaClassBuilder, "getOverridableMethods",
        "(Ljava/lang/Class;Ljava/lang/String;I)[Ljava/lang/reflect/Method;");
    methodJavaClassBuilderAddOverridingMethod = env.getStaticMethod(classJavaClassBuilder, "addOverridingMethod",
        "(Lnet/bytebuddy/dynamic/DynamicType$Builder;JJILjava/lang/reflect/Method;)" \
        "Lnet/bytebuddy/dynamic/DynamicType$Builder;");
    methodJavaClassBuilderAddStaticMethod = env.getStaticMethod(classJavaClassBuilder, "addStaticMethod",
        "(Lnet/bytebuddy/dynamic/DynamicType$Builder;Ljava/lang/String;JJJI" \
        "Lnet/bytebuddy/description/type/TypeDefinition;Ljava/util/List;Z)" \
        "Lnet/bytebuddy/dynamic/DynamicType$Builder;");
    methodJavaClassBuilderGetByteCodeFromBuilder = env.getStaticMethod(classJavaClassBuilder,
        "getByteCodeFromBuilder",
        "(Lnet/bytebuddy/dynamic/DynamicType$Builder;Lorg/qore/jni/QoreURLClassLoader;)[B");
    methodJavaClassBuilderGetTypeDescriptionCls = env.getStaticMethod(classJavaClassBuilder, "getTypeDescription",
        "(Ljava/lang/Class;)Lnet/bytebuddy/description/type/TypeDescription;");
    methodJavaClassBuilderGetTypeDescriptionStr = env.getStaticMethod(classJavaClassBuilder, "getTypeDescription",
        "(Ljava/lang/String;)Lnet/bytebuddy/description/type/TypeDescription;");
    methodJavaClassBuilderGetTypeDescriptionGenericStr = env.getStaticMethod(classJavaClassBuilder,
        "getTypeDescription", "(Ljava/lang/String;Ljava/util/ArrayList;)" \
        "Lnet/bytebuddy/description/type/TypeDescription;");
    methodJavaClassBuilderGetTypeVariable = env.getStaticMethod(classJavaClassBuilder, "getTypeVariable",
        "(Ljava/lang/String;)Lnet/bytebuddy/description/type/TypeDefinition;");
    methodJavaClassBuilderGetParameterizedType = env.getStaticMethod(classJavaClassBuilder, "getParameterizedType",
        "(Lnet/bytebuddy/description/type/TypeDescription;Ljava/util/List;)" \
        "Lnet/bytebuddy/description/type/TypeDefinition;");
    methodJavaClassBuilderFindBaseClassMethodConflict = env.getStaticMethod(classJavaClassBuilder,
        "findBaseClassMethodConflict", "(Ljava/lang/Class;Ljava/lang/String;Ljava/util/List;Z)Z");
    methodJavaClassBuilderIsFinalBaseClassMethod = env.getStaticMethod(classJavaClassBuilder,
        "isFinalBaseClassMethod", "(Ljava/lang/Class;Ljava/lang/String;Ljava/util/List;)Z");


    // Note: KotlinMetadataHelper is lazily initialized by initKotlinMetadataHelper() when first needed
    // This is because we can't load it until the classloader has access to qore-jni.jar

    // NOTE: GraphicsEnvironment is loaded lazily (in ensureGraphicsEnvironment()) to avoid
    // spawning a subprocess during init, which triggers a StackOverflowError on the JVM's
    // "process reaper" thread (hardcoded 32KB stack in JDK 25)

    return bootstrap;
}

static std::once_flag graphicsEnvironmentInitFlag;

void Globals::ensureGraphicsEnvironment() {
    std::call_once(graphicsEnvironmentInitFlag, []() {
        Env env;
        classGraphicsEnvironment = env.findClass("java/awt/GraphicsEnvironment").makeGlobal();
        methodGraphicsEnvironmentIsHeadless = env.getStaticMethod(classGraphicsEnvironment, "isHeadless", "()Z");
    });
}

static std::once_flag kotlinMetadataHelperInitFlag;

static void doInitKotlinMetadataHelper() {
    Env env;
    // Try to find the class - it should be available through the classloader now
    try {
        Globals::classKotlinMetadataHelper = env.findClass("org/qore/jni/KotlinMetadataHelper").makeGlobal();
        Globals::methodKotlinMetadataHelperIsKotlinClass = env.getStaticMethod(Globals::classKotlinMetadataHelper,
            "isKotlinClass", "(Ljava/lang/Class;)Z");
        Globals::methodKotlinMetadataHelperGetKotlinKind = env.getStaticMethod(Globals::classKotlinMetadataHelper,
            "getKotlinKind", "(Ljava/lang/Class;)I");
        Globals::methodKotlinMetadataHelperIsCompanionObject = env.getStaticMethod(Globals::classKotlinMetadataHelper,
            "isCompanionObject", "(Ljava/lang/Class;)Z");
        Globals::methodKotlinMetadataHelperIsDataClass = env.getStaticMethod(Globals::classKotlinMetadataHelper,
            "isDataClass", "(Ljava/lang/Class;)Z");
        Globals::methodKotlinMetadataHelperIsFileFacade = env.getStaticMethod(Globals::classKotlinMetadataHelper,
            "isFileFacade", "(Ljava/lang/Class;)Z");
        Globals::methodKotlinMetadataHelperIsKotlinRuntimeAvailable = env.getStaticMethod(Globals::classKotlinMetadataHelper,
            "isKotlinRuntimeAvailable", "()Z");
    } catch (jni::Exception& e) {
        // KotlinMetadataHelper not available - this is fine, Kotlin support will be limited
        printd(5, "KotlinMetadataHelper not available\n");
        e.ignore();
    }
}

void Globals::initKotlinMetadataHelper() {
    std::call_once(kotlinMetadataHelperInitFlag, doInitKotlinMetadataHelper);
}

static std::mutex kotlinScriptEngineMutex;
static bool kotlinScriptEngineInitAttempted = false;

void Globals::initKotlinScriptEngine() {
    std::lock_guard<std::mutex> lock(kotlinScriptEngineMutex);

    // If already initialized successfully, nothing to do
    if (classKotlinScriptEngine) {
        return;
    }

    // If we've already attempted and failed, don't retry automatically
    // The user can call retryInit() to force a retry
    if (kotlinScriptEngineInitAttempted) {
        return;
    }

    kotlinScriptEngineInitAttempted = true;

    Env env;
    // Try to find the class - first try the builtin classloader, then the program classloader
    try {
        classKotlinScriptEngine = env.findClass("org/qore/jni/KotlinScriptEngine").makeGlobal();
    } catch (jni::Exception& e) {
        e.ignore();
        // Try with the program classloader
        JniExternalProgramData* jpc = jni_get_context();
        if (jpc) {
            try {
                LocalReference<jstring> jname = env.newString("org.qore.jni.KotlinScriptEngine");
                jvalue jarg;
                jarg.l = jname;
                classKotlinScriptEngine = env.callObjectMethod(jpc->getClassLoader(),
                    methodQoreURLClassLoaderLoadClass, &jarg).as<jclass>().makeGlobal();
            } catch (jni::Exception& e2) {
                printd(5, "KotlinScriptEngine not available via program classloader\n");
                e2.ignore();
                kotlinScriptEngineInitAttempted = false;
                return;
            }
        } else {
            printd(5, "KotlinScriptEngine not available - no program context\n");
            kotlinScriptEngineInitAttempted = false;
            return;
        }
    }

    try {
        methodKotlinScriptEngineIsAvailable = env.getStaticMethod(classKotlinScriptEngine,
            "isAvailable", "()Z");
        methodKotlinScriptEngineGetInitError = env.getStaticMethod(classKotlinScriptEngine,
            "getInitError", "()Ljava/lang/String;");
        methodKotlinScriptEngineEval = env.getStaticMethod(classKotlinScriptEngine,
            "eval", "(Ljava/lang/String;)Ljava/lang/Object;");
        methodKotlinScriptEngineEvalWithBindings = env.getStaticMethod(classKotlinScriptEngine,
            "evalWithBindings", "(Ljava/lang/String;Ljava/util/HashMap;)Ljava/lang/Object;");
        methodKotlinScriptEngineRetryInit = env.getStaticMethod(classKotlinScriptEngine,
            "retryInit", "()Z");
    } catch (jni::Exception& e) {
        // Failed to get methods - reset
        printd(5, "KotlinScriptEngine method lookup failed\n");
        e.ignore();
        classKotlinScriptEngine = nullptr;
        kotlinScriptEngineInitAttempted = false;
    }
}

// ---------------- NativeCleanup C++ background thread ---------------------
//
// Replaces the legacy java.lang.ref.Cleaner-driven release0 dispatch (which races
// against JIT codecache reorganisation and class-unloading-driven adapter eviction)
// with a dedicated C++ thread that polls org.qore.jni.NativeCleanup.queue and
// dispatches the native release directly in C++ — no JNI native-method invocation
// adapter on the path, so SIGSEGV in the daemon Common-Cleaner thread cannot
// happen.
//
// Lifecycle:
//   - startNativeCleanupThread(): called by jni_module_init after Globals::init.
//     Caches NativeCleanup / Ref class refs, the queue static, the markProcessed
//     and shutdown methods, and Ref's atomic acquire method/kind field. Spawns the thread.
//   - The thread main loop calls queue.remove() (blocking). On each Ref it claims
//     the pointer with acquireAndClear(), dispatches by kind, then calls back into
//     NativeCleanup.markProcessed(ref) so Java can drop the strong ref.
//   - stopNativeCleanupThread(): called from Jvm::destroyVM before DestroyJavaVM.
//     Closes registration, snapshots live handles, enqueues a sentinel, then joins
//     and releases outstanding handles, including wrappers not yet collected by Java.

namespace {

GlobalReference<jclass> nativeCleanupClass;
GlobalReference<jclass> nativeCleanupRefClass;
GlobalReference<jobject> nativeCleanupQueue;     // global ref to ReferenceQueue
jmethodID methodReferenceQueueRemove = nullptr;
jmethodID methodNativeCleanupMarkProcessed = nullptr;
jmethodID methodNativeCleanupShutdown = nullptr;
jmethodID methodNativeCleanupAcquire = nullptr;
jfieldID fieldNativeCleanupRefKind = nullptr;

// Heap-allocated so we don't trigger std::terminate on abnormal exit.  A
// std::thread destructor on a joinable thread aborts the process with
// "terminate called without an active exception".  The common exit-without-
// Jvm::destroyVM case — the external `oload --compile-java` worker spawned by
// qorus-core calling the Qore exit() builtin — is now handled by the atexit
// handler registered in jni_module_init() (jni_atexit_destroy_vm), which runs
// destroyVM() -> stopNativeCleanupThread() before static destructors run.  This
// heap allocation remains a safety net for truly abnormal exits that bypass
// atexit entirely (_Exit(), fatal signals); leaking the pointer there is benign
// — the kernel reaps the thread when the process is torn down.
std::thread* native_cleanup_thread = nullptr;
std::atomic<bool> native_cleanup_thread_started{false};
// set when Globals::stopNativeCleanupThread() fails in the module's teardown, which continues without the worker
// having been stopped (qore#6788): a reference that wakes the worker afterwards is dropped instead of dispatched, as
// the module and libqore are being torn down, and the worker stops; a dispatch already in progress when the stop
// failed still runs
std::atomic<bool> native_cleanup_abandoned{false};

void native_cleanup_dispatch(jlong ptr, jint kind) {
    if (!ptr) {
        return;
    }
    // The cleanup actions below release Qore values, which can run Qore code (ex: an
    // object's destructor) and so require a Qore thread context.  This dedicated cleanup
    // thread is attached to the JVM but is not a registered Qore thread, so it is
    // registered as a foreign Qore thread for the duration of the dispatch only (never
    // across the blocking queue.remove() wait in native_cleanup_thread_main), and one
    // registration covers the whole dispatch.
    // Qore can refuse the registration (ex: once the process has started to exit), so the
    // actions do not rely on it: they only take the handle out of the registry, and its
    // state is released by jni_release_native_state(), which attaches the thread itself
    // and leaves the state to the exit of the process if the thread cannot be attached.
    QoreForeignThreadHelper qfth;
    // on the NativeCleanup thread, which attached itself to the JVM and which no Java code calls: when the first jni
    // use of the dispatch sets no Java context (ex: the teardown of a Program), the next one that sets the context
    // sets it (qore#8285); the helper ends before qfth deregisters the thread, so jni uses in that deregistration are
    // not covered, where a context is not needed; it has no effect when the module's teardown calls this function,
    // as that thread's environment is already set
    jni::Jvm::KnownThreadContextHelper ktch;
    switch (kind) {
        case 0: {  // NativeCleanup.KIND_INVOCATION_HANDLER
            jni_handle_consume<Dispatcher>(ptr);
            break;
        }
        case 1: {  // NativeCleanup.KIND_CLOSURE
            // the closure is released under the sandbox of the code that handed it to Java; any exception is
            // unrecoverable at this point and is dropped
            jni_handle_consume<JniClosureHandle>(ptr);
            break;
        }
        case 2: {  // NativeCleanup.KIND_EXCEPTION_WRAPPER
            jni_handle_consume<JniExceptionHandle>(ptr);
            break;
        }
        case 3: {  // NativeCleanup.KIND_OBJECT_BASE_WEAK
            // releases the weak reference
            jni_handle_consume<JniObjectHandle>(ptr);
            break;
        }
        case 4: {  // NativeCleanup.KIND_SANDBOX_POLICY
            // a QoreSandbox.Policy that was not closed
            jni_release_sandbox_policy(ptr);
            break;
        }
        case 5: {  // NativeCleanup.KIND_CLASSPATH_POLICY
            // the policy that is bound to classpath entries of a class loader
            jni_release_classpath_policy(ptr);
            break;
        }
        default:
            // unknown kind — silently ignore
            break;
    }
}

void native_cleanup_thread_main(JavaVM* vm) {
    JNIEnv* env;
    JavaVMAttachArgs args = {JNI_VERSION_21, const_cast<char*>("QoreNativeCleanup"), nullptr};
    if (vm->AttachCurrentThreadAsDaemon(reinterpret_cast<void**>(&env), &args) != JNI_OK) {
        return;
    }

    while (true) {
        // native_cleanup_dispatch() below runs Qore-level derefs inside a
        // QoreForeignThreadHelper.  Once such a deref touches Java it sets this
        // thread's thread-local Jvm::env, so when the foreign Qore thread is
        // deregistered the jni module's Qore thread-cleanup hook (Jvm::threadCleanup)
        // calls DetachCurrentThread() — detaching THIS daemon thread from the JVM and
        // leaving our `env` (and any local refs) stale.  A subsequent JNI call would
        // then crash dereferencing a null JavaThread.  Re-establish the daemon
        // attachment at the top of every iteration so the JNI calls below always run
        // on a valid env.
        if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_21) != JNI_OK
                && vm->AttachCurrentThreadAsDaemon(reinterpret_cast<void**>(&env), &args) != JNI_OK) {
            break;
        }

        // Block on queue.remove(); returns when a Ref has been enqueued (either by
        // GC of its referent, or by NativeCleanup.shutdown() for the sentinel).
        jobject ref = env->CallObjectMethod(static_cast<jobject>(nativeCleanupQueue),
            methodReferenceQueueRemove);
        if (env->ExceptionCheck()) {
            env->ExceptionDescribe();
            env->ExceptionClear();
            break;
        }
        if (!ref) {
            // remove() with no timeout shouldn't return null; defensive break
            break;
        }
        if (native_cleanup_abandoned.load(std::memory_order_acquire)) {
            // the teardown continued without stopping this thread (see Globals::stopNativeCleanupThread()): the
            // native object is leaked, as the code that releases it can no longer run safely
            env->DeleteLocalRef(ref);
            break;
        }

        jlong ptr = env->CallLongMethod(ref, methodNativeCleanupAcquire);
        if (env->ExceptionCheck()) {
            env->ExceptionDescribe();
            env->ExceptionClear();
            env->DeleteLocalRef(ref);
            break;
        }
        jint kind = env->GetIntField(ref, fieldNativeCleanupRefKind);

        if (kind == -1) {  // NativeCleanup.KIND_SENTINEL
            // Notify Java side to release the sentinel ref, then exit.
            env->CallStaticVoidMethod(static_cast<jclass>(nativeCleanupClass),
                methodNativeCleanupMarkProcessed, ref);
            if (env->ExceptionCheck()) {
                env->ExceptionClear();
            }
            env->DeleteLocalRef(ref);
            break;
        }

        // Complete ALL JNI work for this ref BEFORE the C++ dispatch: native_cleanup_dispatch()
        // can detach this thread's JVM env (see above), which would invalidate both `env` and
        // the local `ref` for any later JNI call on the same iteration.
        env->CallStaticVoidMethod(static_cast<jclass>(nativeCleanupClass),
            methodNativeCleanupMarkProcessed, ref);
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
        }
        env->DeleteLocalRef(ref);

        // Dispatch native cleanup directly in C++ — no JNI adapter on the call path.
        native_cleanup_dispatch(ptr, kind);
    }

    vm->DetachCurrentThread();
}

}  // anonymous namespace

#ifdef DEBUG
void dbg_jni_native_cleanup_closure(const ResolvedCallReferenceNode* call) {
    native_cleanup_dispatch(jni_handle_add(jni_make_native_state(new JniClosureHandle(call))), 1);
}
#endif

void Globals::startNativeCleanupThread() {
    // Module initialization serializes startup. Teardown must only see a successfully created thread.
    if (native_cleanup_thread_started.load()) {
        return;
    }

    Env env;
    nativeCleanupClass = env.findClass("org/qore/jni/NativeCleanup").makeGlobal();
    nativeCleanupRefClass = env.findClass("org/qore/jni/NativeCleanup$Ref").makeGlobal();

    methodNativeCleanupAcquire = env.getMethod(nativeCleanupRefClass, "acquireForCleanup", "()J");
    fieldNativeCleanupRefKind = env.getField(nativeCleanupRefClass, "kind", "I");

    jfieldID fieldQueue = env.getStaticField(nativeCleanupClass, "queue", "Ljava/lang/ref/ReferenceQueue;");
    nativeCleanupQueue = env.getStaticObjectField(nativeCleanupClass, fieldQueue).makeGlobal();

    LocalReference<jclass> refQueueCls = env.findClass("java/lang/ref/ReferenceQueue");
    methodReferenceQueueRemove = env.getMethod(refQueueCls, "remove", "()Ljava/lang/ref/Reference;");

    methodNativeCleanupMarkProcessed = env.getStaticMethod(nativeCleanupClass, "markProcessed",
        "(Lorg/qore/jni/NativeCleanup$Ref;)V");
    methodNativeCleanupShutdown = env.getStaticMethod(nativeCleanupClass, "shutdown",
        "()[Lorg/qore/jni/NativeCleanup$Ref;");

    JavaVM* vm = Jvm::getVm();
#ifdef DEBUG
    if (dbg_jni_fail_at(DbgJniFailPoint::NativeCleanupStart)) {
        throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again));
    }
    if (dbg_jni_fail_at(DbgJniFailPoint::NativeCleanupStartOom)) {
        throw std::bad_alloc();
    }
#endif
    native_cleanup_thread = new std::thread([vm]() { native_cleanup_thread_main(vm); });
    native_cleanup_thread_started.store(true);
}

void Globals::stopNativeCleanupThread() {
    if (!native_cleanup_thread_started.load()) {
        return;
    }
    assert(native_cleanup_thread);
    // the teardown is completed also if a cancellation of the thread is pending
    QoreCancelDeferralHelper cancel_deferral;
    try {
        stopNativeCleanupThreadIntern();
    } catch (...) {
        // the teardown continues without the worker having been stopped (qore#6788); if it was not woken, it stays
        // blocked in the JVM, and a reference that wakes it afterwards is dropped (a dispatch already in progress
        // still runs)
        native_cleanup_abandoned.store(true, std::memory_order_release);
        throw;
    }
}

void Globals::stopNativeCleanupThreadIntern() {
#ifdef DEBUG
    // a test fail point: the thread cannot be attached to the JVM to stop the worker
    if (dbg_jni_fail_at(DbgJniFailPoint::NativeCleanupStop)) {
        throw UnableToAttachException(JNI_ERR);
    }
#endif
    // Capture all registered handles before waking the worker. The sentinel may
    // overtake queued references, and live wrappers may never have been enqueued.
    // The module's teardown needs no Java context: it is not set (qore#8285)
    Env env(false);
    LocalReference<jobjectArray> pending = env.callStaticObjectMethod(nativeCleanupClass,
        methodNativeCleanupShutdown, nullptr).as<jobjectArray>();

    if (native_cleanup_thread && native_cleanup_thread->joinable()) {
        native_cleanup_thread->join();
    }
    delete native_cleanup_thread;
    native_cleanup_thread = nullptr;

    // Shutdown cleanup must complete even if cancellation is pending. Explicit
    // releases and the worker use the same atomic claim, so each pointer is freed once.
    for (jsize i = 0, size = env.getArrayLength(pending); i < size; ++i) {
        LocalReference<jobject> ref = env.getObjectArrayElement(pending, i);
        jint kind = env.getIntField(ref, fieldNativeCleanupRefKind);
        jvalue arg;
        arg.l = ref;
        env.callStaticVoidMethod(nativeCleanupClass, methodNativeCleanupMarkProcessed, &arg);
        jlong ptr = env.callLongMethod(ref, methodNativeCleanupAcquire, nullptr);
        ref = nullptr;
        native_cleanup_dispatch(ptr, kind);
    }

    nativeCleanupQueue = nullptr;
    nativeCleanupClass = nullptr;
    nativeCleanupRefClass = nullptr;
    native_cleanup_thread_started.store(false);
}

void Globals::cleanup() {
    // delete classes
    classThrowable = nullptr;
    // the classes of the Java exceptions that native methods raise are not deleted (see Globals::classError)
    classStackTraceElement = nullptr;
    classPrimitiveVoid = nullptr;
    classPrimitiveBoolean = nullptr;
    classPrimitiveByte = nullptr;
    classPrimitiveChar = nullptr;
    classPrimitiveShort = nullptr;
    classPrimitiveInt = nullptr;
    classPrimitiveLong = nullptr;
    classPrimitiveFloat = nullptr;
    classPrimitiveDouble = nullptr;
    arrayClassByte = nullptr;
    arrayClassObject = nullptr;
    classSystem = nullptr;
    classObject = nullptr;
    classClass = nullptr;
    classString = nullptr;
    classField = nullptr;
    classMethod = nullptr;
    classConstructor = nullptr;
    classQoreInvocationHandler = nullptr;
    // the class of the Java exception of a Qore exception is not deleted either: Java threads still run until the JVM
    // is destroyed (ex: a JVM shutdown hook), and a native method that they call raises a Qore exception as a
    // QoreExceptionWrapper (QoreToJava::newExceptionWrapper()), whose constructor then raises an
    // IllegalStateException, as NativeCleanup has shut down; a deleted reference crashed the process (qore#6864)
    classQoreException = nullptr;
    classQoreObjectBase = nullptr;
    classQoreJavaClassBase = nullptr;
    classQoreJavaObjectPtr = nullptr;
    classQoreObject = nullptr;
    classQoreClosure = nullptr;
    classQoreObjectWrapper = nullptr;
    classQoreClosureMarker = nullptr;
    classQoreClosureMarkerImpl = nullptr;
    classQoreJavaApi = nullptr;
    classQoreSandbox = nullptr;
    classJavaCollectionTypes = nullptr;
    classProxy = nullptr;
    classClassLoader = nullptr;
    allUnnamedModule = nullptr;
    platformClassLoader = nullptr;
    classModule = nullptr;
    classQoreURLClassLoader = nullptr;
    classQoreURLClassLoaderResolvedClasspath = nullptr;
    classJavaClassBuilder = nullptr;
    classKotlinMetadataHelper = nullptr;
    classKotlinScriptEngine = nullptr;
    classGraphicsEnvironment = nullptr;
    classThread = nullptr;
    classHashMap = nullptr;
    classHash = nullptr;
    classMap = nullptr;
    classList = nullptr;
    classArrayList = nullptr;
    classSet = nullptr;
    classEntry = nullptr;
    classIterator = nullptr;
    classZonedDateTime = nullptr;
    isoOffsetDateTimeFormatter = nullptr;
    classLocalDateTime = nullptr;
    classInstant = nullptr;
    classOffsetDateTime = nullptr;
    classOffsetTime = nullptr;
    isoOffsetTimeFormatter = nullptr;
    classLocalDate = nullptr;
    classLocalTime = nullptr;
    isoLocalTimeFormatter = nullptr;
    classQoreRelativeTime = nullptr;
    classBigDecimal = nullptr;
    classArrays = nullptr;
    classBoolean = nullptr;
    classInteger = nullptr;
    classLong = nullptr;
    classShort = nullptr;
    classByte = nullptr;
    classDouble = nullptr;
    classFloat = nullptr;
    classCharacter = nullptr;
    classCharSequence = nullptr;
    classBooleanWrapper = nullptr;
    classProperties = nullptr;
    classDriverManager = nullptr;
    classConnection = nullptr;
    classDatabaseMetaData = nullptr;
    classStatement = nullptr;
    classPreparedStatement = nullptr;
    classTimestamp = nullptr;
    classDate = nullptr;
    classTime = nullptr;
    classResultSet = nullptr;
    classResultSetMetaData = nullptr;
    classJdbcColumnarBatch = nullptr;
    classBlob = nullptr;
    classClob = nullptr;
    classSQLRecoverableException = nullptr;
    classSQLNonTransientConnectionException = nullptr;
    classSQLTransientConnectionException = nullptr;
    classSQLTimeoutException = nullptr;
    classUtilDate = nullptr;
    classArray = nullptr;
    classSQLException = nullptr;
    classServiceLoader = nullptr;
    classDriver = nullptr;
    javaQoreClassField = nullptr;
    javaQoreClassPgmIdField = nullptr;
    javaQoreClassPathField = nullptr;
}

GlobalReference<jclass> Globals::getQoreJavaClassBase(Env& env, jobject classLoader) {
    return Globals::findDefineClass(env, "org.qore.jni.QoreJavaClassBase", classLoader,
        java_org_qore_jni_QoreJavaClassBase_class, java_org_qore_jni_QoreJavaClassBase_class_len).makeGlobal();
}

Type Globals::getType(jclass cls) {
    Env env;
    if (env.isSameObject(cls, classPrimitiveInt)) {
        return Type::Int;
    }
    if (env.isSameObject(cls, classPrimitiveVoid)) {
        return Type::Void;
    }
    if (env.isSameObject(cls, classPrimitiveBoolean)) {
        return Type::Boolean;
    }
    if (env.isSameObject(cls, classPrimitiveByte)) {
        return Type::Byte;
    }
    if (env.isSameObject(cls, classPrimitiveChar)) {
        return Type::Char;
    }
    if (env.isSameObject(cls, classPrimitiveShort)) {
        return Type::Short;
    }
    if (env.isSameObject(cls, classPrimitiveLong)) {
        return Type::Long;
    }
    if (env.isSameObject(cls, classPrimitiveFloat)) {
        return Type::Float;
    }
    if (env.isSameObject(cls, classPrimitiveDouble)) {
        return Type::Double;
    }
    return Type::Reference;
}

std::recursive_mutex& Globals::getContextLock() {
    static std::recursive_mutex* lock = new std::recursive_mutex;
    return *lock;
}

jlong Globals::getContextProgram(jobject new_syscl, bool& created) {
    created = false;

    std::lock_guard<std::recursive_mutex> guard(getContextLock());
    if (!qph) {
        QoreProgram* pgm = createJavaContextProgram();
        if (!pgm) {
            // the module is being shut down
            return 0;
        }

        printd(5, "Globals::getContextProgram() new_sycl: %p syscl: %p pgm: %p\n", new_syscl, (jobject)syscl, pgm);
        if (new_syscl && !syscl) {
            syscl = GlobalReference<jobject>::fromLocal(new_syscl);
            created = true;
        }
    }

    return reinterpret_cast<jlong>(**qph);
}

QoreProgram* Globals::createJavaContextProgram() {
    // no Program can be created in a child process created with fork(), as the JVM cannot be used there, and a thread
    // of the parent can have held the lock; the Program is missing there only if the fork interrupted the module's
    // initialization, and libqore then fails the load of the module in the child, so no jni API reaches this
    if (jni::Jvm::isForkedChild()) {
        return context_pgm.load(std::memory_order_acquire);
    }
    std::lock_guard<std::recursive_mutex> guard(getContextLock());
    if (!qph) {
        // the global context Program is deleted when the module's shutdown starts (clearGlobalContext()), and a
        // Program created after that would never be deleted
        if (isShuttingDown()) {
            return nullptr;
        }
        try {
            // create global QoreProgram object
            qph.reset(new QoreProgramHelper(PO_NEW_STYLE, getGlobalXsink()));

            QoreNamespace* jnins = qjcm.copyProgramJniNs();
            RootQoreNamespace* rns = (*qph)->getRootNS();
            rns->addNamespace(jnins);
            // the data is released if the Program cannot take it (qore#8872)
            JniExternalProgramData::attach(**qph, new JniExternalProgramData(jnins, **qph));
            (*qph)->setScriptPath("Qore jni module global Program context");
            context_pgm.store(**qph, std::memory_order_release);
#ifdef DEBUG
            dbg_context_programs_created.fetch_add(1, std::memory_order_relaxed);
#endif
            printd(5, "Globals::createJavaContextProgram() created %p\n", **qph);
        } catch (jni::JavaException& e) {
#ifdef DEBUG
            SimpleRefHolder<QoreStringNode> err(e.toString());
            printd(5, "Globals::createJavaContextProgram(): %s\n", err->c_str());
#endif
            context_pgm.store(nullptr, std::memory_order_release);
            qph.reset();
            throw;
        } catch (...) {
            context_pgm.store(nullptr, std::memory_order_release);
            qph.reset();
            throw;
        }
    }
    printd(5, "Globals::createJavaContextProgram() pgm: %p jpc: %p\n", **qph, (**qph)->getExternalData("jni"));
    assert((**qph)->getExternalData("jni"));
    return **qph;
}

QoreProgram* Globals::getJavaContextProgram(JniContextProgramHolder& holder) {
    return holder.acquire();
}

std::mutex& Globals::getContextHolderLock() {
    static std::mutex* lock = new std::mutex;
    return *lock;
}

std::condition_variable& Globals::getContextHolderCond() {
    static std::condition_variable* cond = new std::condition_variable;
    return *cond;
}

void Globals::holdContextProgram() noexcept {
    ++context_holders_in_thread;
    context_holders.fetch_add(1, std::memory_order_seq_cst);
}

void Globals::releaseContextProgram() noexcept {
    assert(context_holders_in_thread > 0);
    --context_holders_in_thread;
    context_holders.fetch_sub(1, std::memory_order_seq_cst);
    // clearGlobalContext() reads the count after it has set the flag: if the flag is not set here, it sees this
    // release; if it is, it is woken, the lock making sure that it either has not checked the count yet or waits; in a
    // child process created with fork(), no thread waits, and a thread of the parent can have held the lock
    if (jni_shutting_down.load(std::memory_order_seq_cst) && !jni::Jvm::isForkedChild()) {
        // std::mutex::lock() throws only for a system error (ex: EDEADLK, which this lock cannot raise, as it is never
        // taken recursively), which ends the process here, as the release is noexcept
        std::lock_guard<std::mutex> guard(getContextHolderLock());
        getContextHolderCond().notify_all();
    }
}

int Globals::waitForContextHolders() {
    int own = context_holders_in_thread;
    std::unique_lock<std::mutex> lock(getContextHolderLock());
#ifdef DEBUG
    // a test can release a thread that holds the Program here, once the shutdown has seen that another thread holds it
    // and before it waits for it (qore#6829); run without the lock, as the thread released can release the Program
    if (context_holders.load(std::memory_order_seq_cst) != own) {
        lock.unlock();
        dbg_jni_run_context_program_wait_hook();
        lock.lock();
    }
#endif
    while (context_holders.load(std::memory_order_seq_cst) != own) {
        getContextHolderCond().wait(lock);
    }
    return own;
}

QoreProgram* JniContextProgramHolder::acquire() {
    if (pgm) {
        return pgm;
    }
    // counted before the shutdown flag is checked: clearGlobalContext() sets the flag before it reads the count, so
    // either the flag is seen here, and nothing is held, or the shutdown waits for this holder (see
    // Globals::context_holders)
    Globals::holdContextProgram();
    QoreProgram* rv = nullptr;
    try {
        if (!Globals::jni_shutting_down.load(std::memory_order_seq_cst)) {
            rv = Globals::context_pgm.load(std::memory_order_seq_cst);
            if (!rv) {
                // created under the lock, which serializes the creation with the start of the shutdown
                rv = Globals::createJavaContextProgram();
            }
        }
    } catch (...) {
        Globals::releaseContextProgram();
        throw;
    }
    if (!rv) {
        // the module's shutdown has started (see createJavaContextProgram() for a child process created with fork())
        Globals::releaseContextProgram();
        return nullptr;
    }
    pgm = rv;
    return rv;
}

#ifdef DEBUG
namespace {
//! A thread that holds the context lock or the global context Program; see Globals::dbgHoldContext()
struct DbgContextHold {
    std::thread thread;
    std::promise<void> held;
    std::promise<void> release;
};

//! Never destroyed: in a child process created with fork(), the thread of the hold does not exist
DbgContextHold* dbg_context_hold = nullptr;

//! Writes a marker of the module's shutdown to stderr, if QORE_JNI_DBG_FORK_MARKERS is set
void dbg_context_marker(const char* marker) {
    if (getenv("QORE_JNI_DBG_FORK_MARKERS")) {
        ssize_t rc = write(STDERR_FILENO, marker, strlen(marker));
        (void)rc;
    }
}
}

void Globals::dbgContextMarker(const char* marker) {
    dbg_context_marker(marker);
}

bool Globals::dbgHoldContext(DbgContextHoldKind kind) {
    if (dbg_context_hold) {
        return false;
    }
    QoreThreadLock* save_object_lock = nullptr;
    if (kind == DbgContextHoldKind::SaveObject) {
        JniExternalProgramData* jpc = jni_get_context();
        if (!jpc) {
            return false;
        }
        save_object_lock = &jpc->dbgSaveObjectLock();
    }
    std::unique_ptr<DbgContextHold> hold(new DbgContextHold);
    std::future<void> held = hold->held.get_future();
    std::future<void> release = hold->release.get_future();
    hold->thread = std::thread([p = hold.get(), kind, save_object_lock, release = std::move(release)] () {
        switch (kind) {
            case DbgContextHoldKind::Lock: {
                std::lock_guard<std::recursive_mutex> guard(getContextLock());
                p->held.set_value();
                release.wait();
                break;
            }
            case DbgContextHoldKind::Program: {
                holdContextProgram();
                p->held.set_value();
                release.wait();
                releaseContextProgram();
                break;
            }
            case DbgContextHoldKind::Registry: {
                std::lock_guard<std::mutex> guard(jni_dbg_program_registry_lock());
                p->held.set_value();
                release.wait();
                break;
            }
            case DbgContextHoldKind::SaveObject: {
                AutoLocker guard(*save_object_lock);
                p->held.set_value();
                release.wait();
                break;
            }
            case DbgContextHoldKind::ShutdownGate: {
                std::shared_lock<std::shared_mutex> guard(getShutdownGate());
                p->held.set_value();
                release.wait();
                break;
            }
        }
    });
    held.wait();
    dbg_context_hold = hold.release();
    return true;
}

void Globals::dbgReleaseContextHold() {
    if (!dbg_context_hold) {
        return;
    }
    std::unique_ptr<DbgContextHold> hold(dbg_context_hold);
    dbg_context_hold = nullptr;
    hold->release.set_value();
    hold->thread.join();
}
#else
#define dbg_context_marker(marker)
#endif

void Globals::clearGlobalContextInForkedChild() {
    // called when the module is deleted, after qore_cleanup() has waited for the child's Qore threads, so no lock is
    // needed; one that a thread of the parent held is never released
    jni_shutting_down.store(true, std::memory_order_seq_cst);
    context_pgm.store(nullptr, std::memory_order_seq_cst);
    std::unique_ptr<QoreProgramHelper> old = std::move(qph);
    if (old) {
        if (context_holders_in_thread) {
            // this thread uses the Program: it is not deleted under the caller
            old.release();
            dbg_context_marker("jni-dbg: clearGlobalContext: forked child: kept the Program for this thread\n");
        } else {
            old.reset();
#ifdef DEBUG
            dbg_context_programs_deleted.fetch_add(1, std::memory_order_relaxed);
#endif
            dbg_context_marker("jni-dbg: clearGlobalContext: forked child: deleted the Program\n");
        }
    }
    getGlobalXsink().handleExceptions();
}

std::shared_mutex& Globals::getShutdownGate() {
    static std::shared_mutex* gate = new std::shared_mutex;
    return *gate;
}

bool Globals::enterShutdownGate(std::shared_lock<std::shared_mutex>& lock) {
    // a child process created with fork() cannot use the JVM, and the gate can be held by a thread that it does not have
    if (jni::Jvm::isForkedChild() || shutdown_gate_closing.load(std::memory_order_seq_cst)) {
        return false;
    }
    lock = std::shared_lock<std::shared_mutex>(getShutdownGate());
    return !shutdown_gate_closing.load(std::memory_order_seq_cst) && !q_libqore_shutdown() && !isShuttingDown();
}

#ifdef DEBUG
//! Writes the marker \a shut_down or \a not_shut_down for the state of libqore's shutdown flag (debug builds only)
static void dbg_shutdown_gate_marker(const char* shut_down, const char* not_shut_down) {
    dbg_context_marker(q_libqore_shutdown() ? shut_down : not_shut_down);
}
#endif

void Globals::closeShutdownGateAtCleanup() noexcept {
    // announced before the wait, so that new checks do not take the gate and only those running are waited for
    shutdown_gate_closing.store(true, std::memory_order_seq_cst);
    // a child process created with fork() runs no process-end callback, and the gate can be held there by a thread of
    // the parent, which it does not have
    if (jni::Jvm::isForkedChild()) {
        return;
    }
#ifdef DEBUG
    dbg_shutdown_gate_marker("jni-dbg: process end: closing the shutdown gate; libqore shut down: yes\n",
        "jni-dbg: process end: closing the shutdown gate; libqore shut down: no\n");
    // a test can release a check that holds the gate here, once the closing is announced and before the wait for it
    dbg_jni_run_shutdown_gate_closing_hook();
#endif
    try {
        // waits for the checks that run; released at once, as the announcement keeps every later check out
        std::unique_lock<std::shared_mutex> gate(getShutdownGate());
#ifdef DEBUG
        dbg_shutdown_gate_marker("jni-dbg: process end: closed the shutdown gate; libqore shut down: yes\n",
            "jni-dbg: process end: closed the shutdown gate; libqore shut down: no\n");
#endif
    } catch (...) {
        // std::shared_mutex::lock() throws only for a system error (ex: EDEADLK, which this thread cannot raise, as
        // it holds the gate in no mode here); the announcement stays, and clearGlobalContext() waits for the checks
    }
}

void Globals::announceShutdownGateClosing() noexcept {
    shutdown_gate_closing.store(true, std::memory_order_seq_cst);
}

bool Globals::tryCloseShutdownGate() noexcept {
    shutdown_gate_closing.store(true, std::memory_order_seq_cst);
    if (jni::Jvm::isForkedChild()) {
        return false;
    }
    try {
        std::unique_lock<std::shared_mutex> gate(getShutdownGate(), std::try_to_lock);
        return gate.owns_lock();
    } catch (...) {
        // a system error; the check that holds the gate, if any, runs on
        return false;
    }
}

void Globals::clearGlobalContext() {
    // first, before the shutdown gate: a child takes neither the gate nor any lock here, and clears the Program
    if (jni::Jvm::isForkedChild()) {
        clearGlobalContextInForkedChild();
        return;
    }
    std::unique_ptr<QoreProgramHelper> old;
    {
        // announced before the wait, so that new checks do not take the gate and only those running are waited for;
        // the process-end callback of qore_cleanup() has normally announced it and waited for the checks already
        // (closeShutdownGateAtCleanup()), and the gate is then taken here with no check left to wait for
        shutdown_gate_closing.store(true, std::memory_order_seq_cst);
#ifdef DEBUG
        dbg_shutdown_gate_marker("jni-dbg: clearGlobalContext: closing the shutdown gate; libqore shut down: yes\n",
            "jni-dbg: clearGlobalContext: closing the shutdown gate; libqore shut down: no\n");
        // as in closeShutdownGateAtCleanup(), if the callback did not run it (a one-shot hook)
        dbg_jni_run_shutdown_gate_closing_hook();
#endif
        // taken first and released before the Program is deleted: an access check that runs ends before
        // jni_shutting_down is set, and takes neither of the other locks while this thread waits for it
        std::unique_lock<std::shared_mutex> gate(getShutdownGate());
        dbg_context_marker("jni-dbg: clearGlobalContext: taking the context lock\n");
        std::lock_guard<std::recursive_mutex> guard(getContextLock());
        dbg_context_marker("jni-dbg: clearGlobalContext: has the context lock\n");
        // sequentially consistent, as the holders of the Program check it (see context_holders)
        jni_shutting_down.store(true, std::memory_order_seq_cst);
        context_pgm.store(nullptr, std::memory_order_seq_cst);
        old = std::move(qph);
    }
    if (old) {
        // a thread that obtained the Program before the shutdown started can still be using it (qore#6829)
        dbg_context_marker("jni-dbg: clearGlobalContext: waiting for the holders\n");
        int own_holders = waitForContextHolders();
        dbg_context_marker("jni-dbg: clearGlobalContext: no other holders\n");
        if (own_holders) {
            // this thread holds the Program, and cannot wait for itself: it is left allocated, as
            // abandonGlobalContext() leaves it, as deleting it would free it under the caller
            printd(5, "Globals::clearGlobalContext(): the thread holds the global context Program; it is not "
                "deleted\n");
            old.release();
        } else {
            old.reset();
#ifdef DEBUG
            dbg_context_programs_deleted.fetch_add(1, std::memory_order_relaxed);
#endif
        }
    }
    getGlobalXsink().handleExceptions();
}

void Globals::abandonGlobalContext() {
    // in a child process created with fork(), the lock can be held by a thread of the parent, which does not exist
    // there; this runs in the exit handler, which exit() runs only when no other Qore thread is left, and the Program is
    // only forgotten
    std::unique_lock<std::recursive_mutex> guard(getContextLock(), std::defer_lock);
    if (jni::Jvm::isForkedChild()) {
        if (qph) {
            dbg_context_marker("jni-dbg: abandonGlobalContext: forked child: left the Program allocated\n");
        }
    } else {
        guard.lock();
    }
    jni_shutting_down.store(true, std::memory_order_seq_cst);
    context_pgm.store(nullptr, std::memory_order_seq_cst);
    qph.release();
}

QoreJniStackLocationHelper::QoreJniStackLocationHelper() {
}

const std::string& QoreJniStackLocationHelper::getCallName() const {
    if (tid != q_gettid()) {
        return jni_no_call_name;
    }
    checkInit();
    return stack_call.empty() ? jni_no_call_name : stack_call[0];
}

qore_call_t QoreJniStackLocationHelper::getCallType() const {
    if (tid != q_gettid()) {
        return CT_BUILTIN;
    }
    checkInit();
    return stack_native.empty() || stack_native[0] ? CT_BUILTIN : CT_USER;
}

const QoreProgramLocation& QoreJniStackLocationHelper::getLocation() const {
    if (tid != q_gettid()) {
        return jni_loc_builtin.get();
    }
    checkInit();
    return stack_loc.empty() ? jni_loc_builtin.get() : stack_loc[0].get();
}

const QoreStackLocation* QoreJniStackLocationHelper::getNext() const {
    // another thread walking this thread's stack sees only the first Java frame
    if (tid != q_gettid()) {
        return stack_next;
    }
    checkInit();
    return frames.empty() ? stack_next : frames[0].get();
}

QoreProgram* QoreJniJavaFrameLocation::getProgram() const {
    return helper.getProgram();
}

const AbstractStatement* QoreJniJavaFrameLocation::getStatement() const {
    return helper.getStatement();
}

const std::string& QoreJniJavaFrameLocation::getCallName() const {
    return helper.stack_call[index];
}

qore_call_t QoreJniJavaFrameLocation::getCallType() const {
    return helper.stack_native[index] ? CT_BUILTIN : CT_USER;
}

const QoreProgramLocation& QoreJniJavaFrameLocation::getLocation() const {
    return helper.stack_loc[index].get();
}

const QoreStackLocation* QoreJniJavaFrameLocation::getNext() const {
    // frames[i] is the frame with index i + 1
    return index < helper.frames.size() ? helper.frames[index].get() : helper.getStackNext();
}

void QoreJniStackLocationHelper::checkInit() const {
    assert(tid == q_gettid());
    if (init) {
        return;
    }
    // set first: a stack location that is read while the Java stack is read finds an empty Java stack
    init = true;

    // the location of an exception is read without a check of the limits: a request that is pending is raised by the
    // next check that the code makes
    QoreCancelDeferralHelper cancel_deferral;

    // the Java stack is complete when it is stored; if it cannot be read, it stays empty
    try {
        std::vector<std::string> new_call;
        std::vector<bool> new_native;
        std::vector<QoreExternalProgramLocationWrapper> new_loc;
        std::vector<std::unique_ptr<QoreJniJavaFrameLocation>> new_frames;

        Env env;
        LocalReference<jobjectArray> jstack = env.callStaticObjectMethod(Globals::classQoreJavaApi,
            Globals::methodQoreJavaApiGetStackTrace, nullptr).as<jobjectArray>();

        if (jstack) {
            jsize len = env.getArrayLength(jstack);
            new_loc.reserve(len);
            new_native.reserve(len);
            new_call.reserve(len);
            for (jsize i = 0; i < len; ++i) {
                LocalReference<jobject> jste = env.getObjectArrayElement(jstack, i);

                LocalReference<jstring> jcls = env.callObjectMethod(jste, Globals::methodStackTraceElementGetClassName, nullptr).as<jstring>();
                jni::Env::GetStringUtfChars cname(env, jcls);
                LocalReference<jstring> jmethod = env.callObjectMethod(jste, Globals::methodStackTraceElementGetMethodName, nullptr).as<jstring>();
                jni::Env::GetStringUtfChars mname(env, jmethod);
                LocalReference<jstring> jfilename = env.callObjectMethod(jste, Globals::methodStackTraceElementGetFileName, nullptr).as<jstring>();
                jni::Env::GetStringUtfChars file(env, jfilename);
                jint line = env.callIntMethod(jste, Globals::methodStackTraceElementGetLineNumber, nullptr);
                // StackTraceElement.getLineNumber() returns a negative value when no line number is
                // available: -1 if it is simply unknown, and -2 if the frame is a native method.
                // Qore program locations only accept line numbers >= -1 (-1 meaning "unknown"), so
                // map the native-method sentinel onto "unknown" rather than passing it through
                if (line < -1) {
                    line = -1;
                }
                jboolean native = env.callBooleanMethod(jste, Globals::methodStackTraceElementIsNativeMethod, nullptr);

                QoreStringMaker code("%s.%s", cname.c_str(), mname.c_str());

                QoreExternalProgramLocationWrapper loc(file.c_str(), line, line, nullptr, 0, "Java");
                //printd(5, "QoreJniStackLocationHelper::checkInit() %d/%d %s:%d %s::%s()\n", (int)i, (int)len,
                //    file.c_str(), line, cname.c_str(), mname.c_str());
                new_loc.push_back(loc);
                new_call.push_back(code.c_str());
                new_native.push_back(native);
            }
        }

        // frames[i] is the frame with index i + 1
        for (size_t i = 1; i < new_call.size(); ++i) {
            new_frames.push_back(std::make_unique<QoreJniJavaFrameLocation>(*this, i));
        }

        stack_call.swap(new_call);
        stack_native.swap(new_native);
        stack_loc.swap(new_loc);
        frames.swap(new_frames);
    } catch (jni::Exception& e) {
        e.ignore();
    } catch (...) {
        // no exception may leave this function: it is called while another one is raised
    }
}

namespace {
//! a class pointer that the module's own code gave to loadClassWithPtr(), with the Program it was given for
struct JniIssuedClass {
    const QoreClass* cls;
    const QoreProgram* pgm;
};
}

//! the class pointers that the module's own code gave to loadClassWithPtr() on this thread, innermost last
static thread_local std::vector<JniIssuedClass> jni_issued_classes;

JniIssuedClassHelper::JniIssuedClassHelper(const QoreClass* cls, const QoreProgram* pgm) {
    jni_issued_classes.push_back({cls, pgm});
}

JniIssuedClassHelper::~JniIssuedClassHelper() {
    jni_issued_classes.pop_back();
}

bool JniIssuedClassHelper::isIssued(const void* cls) {
    return !jni_issued_classes.empty() && jni_issued_classes.back().cls == cls;
}

bool JniIssuedClassHelper::isIssued(const void* cls, const QoreProgram* pgm) {
    return isIssued(cls) && jni_issued_classes.back().pgm == pgm;
}

} // namespace jni
