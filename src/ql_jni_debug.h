/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    ql_jni_debug.h

    Qore Programming Language JNI Module

    Copyright (C) 2016 - 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.
*/

#ifndef QORE_JNI_QL_JNI_DEBUG_H
#define QORE_JNI_QL_JNI_DEBUG_H

#include <qore/Qore.h>

#include <jni.h>

#include <atomic>
#include <new>

#ifdef DEBUG
//! Registers debug-build-only diagnostic functions in the Jni namespace
/** Mirrors qore's own lib/ql_debug.cpp: these exist so regression tests can assert internal
    invariants that have no observable behaviour otherwise, and they are compiled out of
    release builds.
*/
DLLLOCAL void init_jni_debug_functions(QoreNamespace& ns);

//! True while the gate of Jni::dbg_jni_arm_save_object_gate() is armed; checked inline before it is run
DLLLOCAL extern std::atomic<bool> dbg_jni_save_object_gate_set;

//! Holds the thread that changes a save object callback, once, between its read of the old callback and the change
DLLLOCAL void dbg_jni_run_save_object_gate();

//! True while a class build gate is armed (see Jni::dbg_jni_arm_class_build_gate()); checked inline before
//! dbg_jni_run_class_build_gate()
DLLLOCAL extern std::atomic<bool> dbg_jni_class_build_gate_set;

//! Holds the thread that builds the class with the internal name \a jpath, once, if a gate is armed for it
/** Called by QoreJniClassMap::createClassInNamespace() once the class's marker is installed and its parent classes
    are added, before its members are added, with no class-map lock held, so that a test can make two threads build
    classes at the same time in a given order
*/
DLLLOCAL void dbg_jni_run_class_build_gate(const char* jpath);

//! Records that the calling thread waits for the creation of the class with the internal name \a jpath by another
//! thread (see Jni::dbg_jni_wait_class_create_waiter()); called only while a class build gate is armed
DLLLOCAL void dbg_jni_class_create_waiting(const char* jpath);

//! Counts a wait of a thread for the creation of a class by another thread (qore#7703)
DLLLOCAL void dbg_jni_note_class_create_wait();

//! Counts a wait refused because it would close a cycle of waits (qore#8135)
DLLLOCAL void dbg_jni_note_class_cycle_refusal();

//! Holds the thread that builds the class with the internal name \a jpath once its members are added, before it is
//! published, once, if a publication gate is armed for it (see Jni::dbg_jni_arm_class_publish_gate()); called with no
//! class-map lock held (qore#7703)
DLLLOCAL void dbg_jni_run_class_publish_gate(const char* jpath);

//! Holds the thread that was woken from its wait for the creation of the class with the internal name \a jpath, once,
//! if a wake gate is armed for it (see Jni::dbg_jni_arm_class_wake_gate()), then fails if the \c "class-wake" fail
//! point is set for the thread; called with no lock held
DLLLOCAL void dbg_jni_run_class_wake_gate(const char* jpath);

//! The points of a call at which a gate set with Jni::dbg_jni_set_context_gate() can run
enum class DbgJniGatePoint {
    //! between the lookup of a Program's jni context and its use
    Lookup,
    //! between the check that a Program has jni data and the entry into it
    Entry,
    //! in JniExternalProgramData::getCreateJniProgramData(), between the check that a Program has no jni data and
    //! taking the Program's parse lock to create it (qore#6801)
    Create,
    //! in the byte code generator, once it has accepted a class pointer that the module's own code gave for the call,
    //! while it is issued on the thread (qore#6854)
    IssuedClass,
    //! in JniExternalProgramData::getJavaClassForQoreClass(), while codeGenLock is held, before the generated class
    //! is stored in the compilation cache (qore#6855)
    CodeGenSave,
    //! in Jni::org::qore::jni::CreatorClasspath::equals(), once the classpath given has been found equal to the
    //! creator's, before it returns, so that a test can change the connection's member between the check and the
    //! use (qore#7350)
    CreatorClasspath,
    //! in Jni::org::qore::jni::check_class_option(), once the option has passed every check, before it returns, so
    //! that a test can change a connection's member between the check of the connection's options and their use
    //! (qore#8326)
    ClassOption,
    //! in the byte code generator, before it takes any lock, when Java loads a class without a class pointer, so that
    //! a test can load the class that is being defined in another thread (qore#10387)
    Generate,
    //! in the check whether the owner of a Java closure is sandboxed, before the owner is held against its deletion
    Owner,
    //! in the same check, while the owner is held, before its sandboxes are read
    OwnerHeld,
};

//! Runs the one-shot gate set with Jni::dbg_jni_set_context_gate() if it was set by the current thread for the point
/** Called at the given point of a call (see DbgJniGatePoint, JniExternalProgramData::setContext(),
    jni_enter_call_program() and JniExternalProgramData::getCreateJniProgramData()), so that a test can run code
    exactly in that window; throws jni::XsinkException if the gate's code raises an exception
*/
DLLLOCAL void dbg_jni_run_context_gate(DbgJniGatePoint point);

//! True while a gate is set; checked inline before dbg_jni_run_context_gate(), so that a lookup made with no gate
//! set costs only this load
DLLLOCAL extern std::atomic<bool> dbg_jni_context_gate_set;

//! Records that the teardown of a Program marked the state of its jdbc connections deleted (qore#7665)
/** Called by jni::QoreJdbcProgramState::markDeleted() before it waits; \a waits is true if it waits for the jdbc
    operations of other threads; see Jni::dbg_jni_jdbc_deleted_wait()
*/
DLLLOCAL void dbg_jni_jdbc_deleted_wait_entered(bool waits);

//! True while a class name is set with Jni::dbg_jni_fail_find_class(); checked inline in jni::Env::findClass()
DLLLOCAL extern std::atomic<bool> dbg_jni_find_class_fail_set;

//! Returns true if jni::Env::findClass() of the class must fail (see Jni::dbg_jni_fail_find_class())
/** If it returns true, the Java exception of a failed class lookup (\c NoClassDefFoundError) is pending in \a jenv,
    as when JNI's \c FindClass() fails
*/
DLLLOCAL bool dbg_jni_find_class_fails(JNIEnv* jenv, const char* name);

//! Throws the C++ exception set with Jni::dbg_jni_native_throw() for this thread, if any, once
/** Called at the start of the natives that call %Qore code from Java (see test/jni-native-exception.qtest), so that a
    test can prove that no C++ exception leaves a JNI native method (qore#6739)
*/
DLLLOCAL void dbg_jni_native_throw_point();

//! Prints the number of global context Programs created and deleted in the process on \c stderr, if the environment
//! variable \c QORE_JNI_DBG_CONTEXT_PROGRAM_REPORT is set
/** Called at the end of the module's delete function, so that a test can check that the module's shutdown leaves no
    global context Program behind: each one created must have been deleted (qore#6799); the line printed is
    <tt>jni-dbg: global context Programs created: <created> deleted: <deleted></tt>
*/
DLLLOCAL void dbg_jni_report_context_programs() noexcept;

//! Runs the java.lang.Runnable set with Jni::dbg_jni_set_shutdown_window_hook(), if any, once
/** Called by the module's delete function between Globals::clearGlobalContext() and Jvm::destroyVM(), so that a
    test can make a Java thread call into %Qore exactly in that window (the JVM still runs, and the global context
    Program is gone); an error running it is reported on \c stderr, as no exception can be raised there
*/
DLLLOCAL void dbg_jni_run_shutdown_window_hook() noexcept;

//! True while a hook is set with Jni::dbg_jni_set_context_program_hook(); checked inline before
//! dbg_jni_run_context_program_hook(), so that a lookup made with no hook set costs only this load
DLLLOCAL extern std::atomic<bool> dbg_jni_context_program_hook_set;

//! Runs the java.util.function.BooleanSupplier set with Jni::dbg_jni_set_context_program_hook(), if any
/** Called where a caller has obtained the global context Program and has not used it yet (see
    jni_get_context_or_global()), on any thread, so that a test can hold a thread exactly there while the module's
    shutdown deletes the Program (qore#6829); the hook decides from the thread whether it runs, and returns true if
    it ran, which clears it.  It is not run while a Java exception is pending or from within itself; an error running
    it is reported on \c stderr
*/
DLLLOCAL void dbg_jni_run_context_program_hook() noexcept;

//! True while a hook is set with Jni::dbg_jni_set_java_program_ptr_hook(); checked inline before
//! dbg_jni_run_java_program_ptr_hook(), so that a call made with no hook set costs only this load
DLLLOCAL extern std::atomic<bool> dbg_jni_java_program_ptr_hook_set;

//! Runs the java.util.function.BooleanSupplier set with Jni::dbg_jni_set_java_program_ptr_hook(), if any
/** Called by the natives that receive a Program pointer from Java (ex: the pointer of an
    org.qore.jni.QoreURLClassLoader), once they have received it and before they use it, on any thread, so that a test
    can hold a thread exactly there while the Program is deleted; the hook decides from the thread whether it runs,
    and returns true if it ran, which clears it.  It is not run while a Java exception is pending or from within a
    hook; an error running it is reported on \c stderr
*/
DLLLOCAL void dbg_jni_run_java_program_ptr_hook() noexcept;

//! True while a hook is set with Jni::dbg_jni_set_class_loader_attach_hook(); checked inline before
//! dbg_jni_run_class_loader_attach_hook(), so that a call made with no hook set costs only this load
DLLLOCAL extern std::atomic<bool> dbg_jni_class_loader_attach_hook_set;

//! Runs the java.util.function.BooleanSupplier set with Jni::dbg_jni_set_class_loader_attach_hook(), if any
/** Called by the natives of the creation of an org.qore.jni.QoreURLClassLoader (its access check and the lookup of
    its Program) once they hold the shutdown gate and before they attach the thread to %Qore, on any thread, so that a
    test can hold a check exactly there while the process ends (qore#8228); the hook decides from the thread whether it
    runs, and returns true if it ran, which clears it.  It is not run while a Java exception is pending or from within
    a hook; an error running it is reported on \c stderr
*/
DLLLOCAL void dbg_jni_run_class_loader_attach_hook() noexcept;

//! Runs the java.lang.Runnable set with Jni::dbg_jni_set_context_program_wait_hook(), if any, once
/** Called by Globals::clearGlobalContext() once the module's shutdown has started and has seen that another thread
    holds the global context Program, before it waits for it, so that a test can release that thread there, which
    then uses the Program while the shutdown waits (qore#6829); not called if no other thread holds the Program; an
    error running it is reported on \c stderr, as no exception can be raised there
*/
DLLLOCAL void dbg_jni_run_context_program_wait_hook() noexcept;

//! Runs the java.lang.Runnable set with Jni::dbg_jni_set_shutdown_gate_closing_hook(), if any, once
/** Called by the code that closes the shutdown gate (Globals::closeShutdownGateAtCleanup() at the start of
    qore_cleanup(), or Globals::clearGlobalContext() if that has not run), once it has announced the closing and
    before it waits for the access checks that hold the gate, so that a test can release a check that holds it there,
    which then ends while the closing waits for it (qore#7173); an error running it is reported on \c stderr, as no
    exception can be raised there
*/
DLLLOCAL void dbg_jni_run_shutdown_gate_closing_hook() noexcept;

//! The points at which Jni::dbg_jni_fail_point() can make the module fail with a C++ exception
enum class DbgJniFailPoint {
    //! jni::Env's constructor fails to attach the thread to the JVM (jni::UnableToAttachException)
    Attach,
    //! JniExternalProgramData::getCreateJniProgramData() fails (jni::BasicException)
    ProgramData,
    //! JniExternalProgramData::copy() fails to attach the thread to the JVM (jni::UnableToAttachException)
    ProgramCopy,
    //! Creating the native cleanup thread fails with std::system_error or std::bad_alloc
    NativeCleanupStart,
    NativeCleanupStartOom,
    //! Globals::stopNativeCleanupThread() fails to attach the thread to the JVM (jni::UnableToAttachException)
    NativeCleanupStop,
    //! JniExternalProgramData::addClasspath() or addGlobalClasspath(): the class loader raises a Java exception
    Classpath,
    //! JniExternalProgramData::copy(QoreProgram*, ExceptionSink*) makes the copy and raises an exception with it, so
    //! libqore releases the copy without calling its init() (qore#6917); only with QORE_JNI_PROGRAM_DATA_SINK
    ProgramCopyResult,
    //! the destructor of JniExternalProgramData raises an error (jni::BasicException) once it has cleared the class
    //! loader's pointer to the Program (qore#6917)
    ProgramRelease,
    //! the check that the Java code on the thread's stack reaches a Program (see
    //! jni_check_governed_caller_reaches()): its Java call fails, and leaves its Java exception pending
    //! (jni::JavaException)
    GovernedStack,
    //! QoreJniClassMap::populateQoreClass() fails once the members of the class are added (jni::BasicException;
    //! qore#7985)
    ClassPopulate,
    //! listing the constructors of a class before it is built fails with a Java exception (jni::JavaException;
    //! qore#7985)
    ClassConstructors,
    //! listing the inherited methods of a class with varargs methods fails with a Java exception
    //! (jni::JavaException; qore#7985)
    InheritedMethods,
    //! the initialization of the module fails once its classes are published (jni::BasicException; qore#7985)
    InitTail,
    //! a thread woken from its wait for another thread's creation of a class fails with the class map lock released
    //! (jni::BasicException; qore#8135)
    ClassWake,
    //! the check whether the package of a member with package access is open to its caller
    //! (jni::JavaPackageAccess::isOpenNow()): its Java call fails, and leaves its Java exception pending (qore#8285)
    PackageAccessCheck,
    //! the slot of a converted entry of a java.util.Map converted to a hash cannot be allocated (std::bad_alloc;
    //! qore#8737)
    ConvertMapEntry,
    //! the slot of a converted element of a java.util.List converted to a list cannot be allocated
    //! (std::bad_alloc; qore#8737)
    ConvertListElement,
    //! the slot of the list of a column of a JDBC result in the column format cannot be allocated (std::bad_alloc;
    //! qore#8737)
    JdbcColumnList,
    //! the list of a column of a JDBC result in the column format cannot be added to the result hash, before the
    //! hash takes it (std::bad_alloc; qore#8737)
    JdbcColumnKey,
    //! the slot of a method that a Java class keeps cannot be allocated (std::bad_alloc; qore#8737)
    ClassTrackMethod,
    //! the entry of a new class in a class map cannot be allocated (std::bad_alloc; qore#8737)
    ClassMapAdd,
    //! the entry of the in-progress marker of a class being created cannot be allocated (std::bad_alloc;
    //! qore#8737)
    ClassCreateMarker,
    //! the binary name of a new class cannot be allocated (std::bad_alloc; qore#8737)
    ClassInternalName,
    //! the entry of the class loader of a class in the cache of canonical class loaders cannot be allocated
    //! (std::bad_alloc; qore#8737)
    CanonicalLoaderCache,
    //! the binding of a pending class type to its class fails with the class map lock held, in
    //! QoreJniClassMap::checkBindPending() and then QoreJniClassMap::bindPending() (each reached once per binding;
    //! the skip count selects which); its warning is printed once the lock is released (qore#7703)
    PendingBind,
    //! the abstract-method resolution of a class built outside the module's initialization fails once the class is
    //! built, before it is published (std::bad_alloc; qore#8872)
    ClassResolveAbstract,
    //! the publication of the partial class of a build that failed after the class was given to other code fails
    //! before the class is published, as when its initialization cannot allocate (std::bad_alloc; qore#8872)
    ClassPublishIncomplete,
    //! the entry of a published class in the compilation cache of the Program cannot be allocated
    //! (JniExternalProgramData::saveClass(); std::bad_alloc; qore#8872)
    ClassSave,
    //! the version string of the JNI interface cannot be formatted (Functions::getVersion(); std::bad_alloc;
    //! qore#8872)
    VersionString,
    //! the members of a copy of a class imported into another Program cannot be allocated
    //! (JniQoreClass::copyImport(); std::bad_alloc; qore#8872)
    ClassCopyImport,
    //! an entry of the module's "info" hash cannot be allocated (jni_qore_module_desc(); std::bad_alloc; qore#8872)
    ModuleInfo,
    //! the status string of Jni::dbg_jni_wait_child_status() cannot be formatted (std::bad_alloc; qore#8872)
    WaitChildStatus,
    //! an allocation of the module's initialization fails while it creates its namespaces (std::bad_alloc; the skip
    //! count selects the point: 0 before Jni::java::lang is added to its parent namespace, 1 once the namespaces of
    //! Jni::org::qore::jni have their classes and functions; qore#8872)
    InitNamespace,
    //! the jni data of a Program cannot be attached to the Program (std::bad_alloc; qore#8872)
    ProgramDataAttach,
    //! the error of a class that is marked unusable cannot be allocated, once the class is marked (std::bad_alloc;
    //! qore#8872)
    ClassUnusableError,
    //! the private data of a new Java object cannot be given to its Qore object (std::bad_alloc; qore#8872)
    ObjectSetPrivate,
    //! a new class cannot be added to its namespace, once its entry is in the class map (std::bad_alloc; qore#8872)
    ClassNamespaceAdd,
    //! the sink that converts the error dropped when the partial class of a failed build cannot be published cannot
    //! be allocated (jni_log_dropped_error(); std::bad_alloc; qore#8872)
    DroppedErrorSink,
    //! the buffer of the binary value for a Java byte array cannot be allocated (Array::getBinary(); std::bad_alloc)
    BinaryArray,
    //! the buffer for the byte code of a class embedded in the module cannot be allocated (std::bad_alloc)
    CachedClass,
    //! the thread that releases the state of a native handle cannot be attached to Qore (jni_release_native_state();
    //! jni::UnableToRegisterException)
    NativeStateAttach,
};

//! A JDK feature version that the sandbox check of manifest Class-Path attributes assumes as well as the running
//! JDK's, or 0 for none (qore#6822)
/** Set with Jni::dbg_jni_set_classpath_jdk_feature(), so that a test can check the refusal of manifest Class-Path
    attributes on a JDK version whose class loader has not been verified; it can only make the check stricter, and it
    does not exist in release builds
*/
DLLLOCAL extern std::atomic<int> dbg_jni_classpath_jdk_feature;

//! Sets the fail point named \a name for the calling thread, as Jni::dbg_jni_fail_point() does
/** @param name the name of the fail point
    @param skip the number of times that the point is reached on the calling thread before it fails
    @param then the name of a fail point that is set, to fail the first time that it is reached, once the point
    \a name fails, or nullptr (qore#8872)

    @return 0 if set, -1 if \a name is not the name of a fail point, -2 if \a then is not
*/
DLLLOCAL int dbg_jni_set_fail_point(const char* name, int64 skip = 0, const char* then = nullptr);

//! Sets the fail point named in the \c QORE_JNI_DBG_FAIL_POINT environment variable, if any, for the calling thread
/** Called at the start of the module's initialization, so that a test can make the initialization fail at a point
    that is reached before Jni::dbg_jni_fail_point() can be called (ex: \c "classpath" for the classpath of the
    \c QORE_JNI_CLASSPATH environment variable, qore#6778); the variable is \c "<point>" or \c "<point>:<skip>",
    where \a skip is the number of times the point is passed before it fails, so that a test can make a later step of
    the initialization fail (ex: \c "class-populate:3" for the fourth class whose members are added, qore#7985)

    @return nullptr, or the error if the variable does not name a fail point or gives an invalid skip count, which the
    caller owns
*/
DLLLOCAL QoreStringNode* dbg_jni_set_env_fail_point();

namespace jni {
//! Releases a new native handle of \a call on the calling thread as the NativeCleanup thread does (in Globals.cpp)
DLLLOCAL void dbg_jni_native_cleanup_closure(const ResolvedCallReferenceNode* call);
}

//! True while a fail point is set with Jni::dbg_jni_fail_point(); checked inline in dbg_jni_fail_at()
DLLLOCAL extern std::atomic<bool> dbg_jni_fail_point_set;

//! Returns true once, and clears the fail point, if the fail point set with Jni::dbg_jni_fail_point() is \a point
//! and was set by the calling thread, once the point has been reached on the thread as many times as it was set to skip
DLLLOCAL bool dbg_jni_fail_point_hit(DbgJniFailPoint point);

//! Returns true if the code at \a point must fail with a C++ exception, as set with Jni::dbg_jni_fail_point()
/** The caller throws the C++ exception that the code at the point throws when it fails; a check made with no fail
    point set costs only an atomic load
*/
DLLLOCAL inline bool dbg_jni_fail_at(DbgJniFailPoint point) {
    return dbg_jni_fail_point_set.load(std::memory_order_acquire) && dbg_jni_fail_point_hit(point);
}

//! Throws std::bad_alloc, as the allocation that follows would, if the code at \a point must fail (qore#8737)
DLLLOCAL inline void dbg_jni_alloc_fail_point(DbgJniFailPoint point) {
    if (dbg_jni_fail_at(point)) {
        throw std::bad_alloc();
    }
}

//! Records that a thread found the lock of the abstract-method resolution of the classes held, and waits for it
//! (qore#7993); see Jni::dbg_jni_wait_abstract_resolve_contender()
DLLLOCAL void dbg_jni_abstract_resolve_contended();

//! Records a thread in the abstract-method resolution of a class, and holds it there if the gate of
//! Jni::dbg_jni_arm_abstract_resolve_gate() is armed for \a jpath (qore#7993)
/** @param qc the class resolved: its copies share its ID, as they share its private data
    @param jpath the internal Java name of the class, or nullptr (the gate then does not hold the thread)
    @param copy true for the resolution of a Program's copy of a class, false for that of a class that is created
    @param contended true if dbg_jni_abstract_resolve_contended() was called for this resolution
*/
DLLLOCAL void dbg_jni_abstract_resolve_enter(const QoreClass& qc, const char* jpath, bool copy, bool contended);

//! Records that a thread left the abstract-method resolution of a class entered with dbg_jni_abstract_resolve_enter()
DLLLOCAL void dbg_jni_abstract_resolve_leave(const QoreClass& qc, bool copy) noexcept;

//! Records a thread in the abstract-method resolution of a class for its scope (qore#7993)
class DbgJniAbstractResolveScope {
public:
    DLLLOCAL DbgJniAbstractResolveScope(const QoreClass& qc, const char* jpath, bool copy, bool contended)
            : qc(qc), copy(copy) {
        dbg_jni_abstract_resolve_enter(qc, jpath, copy, contended);
    }

    DLLLOCAL ~DbgJniAbstractResolveScope() {
        dbg_jni_abstract_resolve_leave(qc, copy);
    }

    DbgJniAbstractResolveScope(const DbgJniAbstractResolveScope&) = delete;
    DbgJniAbstractResolveScope& operator=(const DbgJniAbstractResolveScope&) = delete;

private:
    const QoreClass& qc;
    bool copy;
};
#endif

#ifdef DEBUG
//! A test fail point at an allocation (see dbg_jni_alloc_fail_point()); nothing in release builds (qore#8737)
#define DBG_JNI_ALLOC_FAIL_POINT(point) dbg_jni_alloc_fail_point(DbgJniFailPoint::point)

//! Counts the live objects of the class \a T, which has a member of this type (qore#8737)
/** So that a test can check that the objects of a class are neither leaked nor deleted twice without valgrind; see
    Jni::org::qore::jni::dbg_jni_live_count()
*/
template <typename T>
class DbgJniLiveCount {
public:
    DLLLOCAL DbgJniLiveCount() noexcept {
        count.fetch_add(1, std::memory_order_relaxed);
    }

    DLLLOCAL DbgJniLiveCount(const DbgJniLiveCount&) noexcept : DbgJniLiveCount() {
    }

    DLLLOCAL DbgJniLiveCount& operator=(const DbgJniLiveCount&) noexcept {
        return *this;
    }

    DLLLOCAL ~DbgJniLiveCount() {
        count.fetch_sub(1, std::memory_order_relaxed);
    }

    //! Returns the number of live objects of \a T
    DLLLOCAL static int64 get() noexcept {
        return count.load(std::memory_order_relaxed);
    }

private:
    static inline std::atomic<int64> count{0};
};

//! The kind of DbgJniLiveCount of the private data of Jni::org::qore::jni::CreatorClasspath objects, which is
//! declared in QC_CreatorClasspath.qpp only (qore#8872)
struct DbgJniCreatorClasspathData {};

//! The number of lists of the columns of JDBC results in the column format that the array of the lists owns: added
//! when a list is made, subtracted when the result hash takes a list or the array dereferences it; a negative value
//! is a list released twice (qore#8737)
DLLLOCAL extern std::atomic<int64> dbg_jni_jdbc_column_lists;

//! Adds \a n to Jni::org::qore::jni::dbg_jni_live_count("jdbc-column-list"); nothing in release builds
#define DBG_JNI_JDBC_COLUMN_LISTS(n) dbg_jni_jdbc_column_lists.fetch_add(n, std::memory_order_relaxed)
#else
#define DBG_JNI_ALLOC_FAIL_POINT(point)
#define DBG_JNI_JDBC_COLUMN_LISTS(n)
#endif

#endif // QORE_JNI_QL_JNI_DEBUG_H
